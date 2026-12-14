// PS5Droid - APK archive extraction (implementation).
#include "android/apk_archive.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "android/image_manager.h"
#include "platform/platform.h"

namespace ps5droid {
namespace android {

namespace {

constexpr uint32_t kEocdSignature = 0x06054b50;
constexpr uint32_t kCentralSignature = 0x02014b50;
constexpr uint32_t kLocalSignature = 0x04034b50;
constexpr uint32_t kMaxCentralDirectory = 64u * 1024 * 1024;
constexpr uint32_t kMaxCompressedEntry = 128u * 1024 * 1024;
constexpr uint16_t kMethodStored = 0;
constexpr uint16_t kMethodDeflate = 8;

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool read_exact(int fd, uint64_t offset, void* buf, size_t size) {
    uint8_t* out = static_cast<uint8_t*>(buf);
    size_t done = 0;
    while (done < size) {
        ssize_t n = ::pread(fd, out + done, size - done, static_cast<off_t>(offset + done));
        if (n <= 0)
            return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

uint32_t crc32_bytes(const uint8_t* data, size_t size) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

bool safe_entry_name(const std::string& name) {
    if (name.empty() || name[0] == '/')
        return false;
    if (name.find('\0') != std::string::npos || name.find('\\') != std::string::npos)
        return false;
    size_t start = 0;
    while (start <= name.size()) {
        size_t slash = name.find('/', start);
        std::string part =
            name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (part.size() > 255)
            return false;
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return true;
}

bool ensure_parent_dirs(const std::string& path, std::string* error) {
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0)
        return true;
    std::string prefix;
    for (size_t i = 1; i < slash; ++i) {
        if (path[i] != '/')
            continue;
        prefix = path.substr(0, i);
        if (!platform::make_dir(prefix, 0755) && !platform::is_directory(prefix)) {
            if (error)
                *error = "cannot create extraction directory: " + prefix;
            return false;
        }
    }
    prefix = path.substr(0, slash);
    if (!platform::make_dir(prefix, 0755) && !platform::is_directory(prefix)) {
        if (error)
            *error = "cannot create extraction directory: " + prefix;
        return false;
    }
    return true;
}

bool has_traversal(const std::string& path) {
    size_t start = 0;
    while (start <= path.size()) {
        size_t slash = path.find('/', start);
        std::string part =
            path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part == "..")
            return true;
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return false;
}

} // namespace

ApkArchive::~ApkArchive() {
    if (fd_ >= 0)
        ::close(fd_);
}

std::unique_ptr<ApkArchive> ApkArchive::open(const std::string& path, std::string* error) {
    auto fail = [&](const std::string& msg) -> std::unique_ptr<ApkArchive> {
        if (error)
            *error = msg;
        return nullptr;
    };
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return fail("cannot open APK: " + std::string(std::strerror(errno)));
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size < 22) {
        ::close(fd);
        return fail("APK is too small to contain a ZIP end record");
    }
    uint64_t file_size = static_cast<uint64_t>(st.st_size);
    size_t tail_size = static_cast<size_t>(std::min<uint64_t>(file_size, 65557));
    std::vector<uint8_t> tail(tail_size);
    if (!read_exact(fd, file_size - tail_size, tail.data(), tail.size())) {
        ::close(fd);
        return fail("cannot read the ZIP end record");
    }
    ssize_t eocd = -1;
    for (size_t i = tail_size - 22 + 1; i-- > 0;) {
        if (rd32(tail.data() + i) == kEocdSignature) {
            eocd = static_cast<ssize_t>(i);
            break;
        }
    }
    if (eocd < 0) {
        ::close(fd);
        return fail("ZIP end-of-central-directory record not found");
    }
    const uint8_t* eocd_ptr = tail.data() + eocd;
    uint16_t total_entries = rd16(eocd_ptr + 10);
    uint32_t cd_size = rd32(eocd_ptr + 12);
    uint32_t cd_offset = rd32(eocd_ptr + 16);
    if (total_entries == 0xffff || cd_size == 0xffffffffu || cd_offset == 0xffffffffu) {
        ::close(fd);
        return fail("ZIP64 archives are not supported");
    }
    if (static_cast<uint64_t>(cd_offset) + cd_size > file_size || cd_size > kMaxCentralDirectory) {
        ::close(fd);
        return fail("ZIP central directory exceeds the file");
    }
    std::vector<uint8_t> cd(cd_size);
    if (!cd.empty() && !read_exact(fd, cd_offset, cd.data(), cd.size())) {
        ::close(fd);
        return fail("cannot read the ZIP central directory");
    }

    auto archive = std::unique_ptr<ApkArchive>(new ApkArchive());
    archive->fd_ = fd;
    archive->file_size_ = file_size;
    size_t cursor = 0;
    for (uint16_t i = 0; i < total_entries; ++i) {
        if (cursor + 46 > cd.size() || rd32(cd.data() + cursor) != kCentralSignature) {
            ::close(fd);
            return fail("malformed ZIP central directory entry");
        }
        const uint8_t* entry = cd.data() + cursor;
        uint16_t flags = rd16(entry + 8);
        uint16_t method = rd16(entry + 10);
        uint32_t crc = rd32(entry + 16);
        uint32_t comp_size = rd32(entry + 20);
        uint32_t uncomp_size = rd32(entry + 24);
        uint16_t name_len = rd16(entry + 28);
        uint16_t extra_len = rd16(entry + 30);
        uint16_t comment_len = rd16(entry + 32);
        uint32_t local_offset = rd32(entry + 42);
        size_t entry_size = 46ull + name_len + extra_len + comment_len;
        if (cursor + entry_size > cd.size() || name_len == 0) {
            ::close(fd);
            return fail("malformed ZIP central directory entry bounds");
        }
        std::string name(reinterpret_cast<const char*>(entry + 46), name_len);
        if (comp_size > kMaxCompressedEntry || uncomp_size > kMaxCompressedEntry) {
            ::close(fd);
            return fail("ZIP entry exceeds the extraction ceiling: " + name);
        }
        if (!name.empty() && name.back() != '/') {
            if (!safe_entry_name(name)) {
                ::close(fd);
                return fail("unsafe ZIP entry name: " + name);
            }
            if (archive->index_.count(name) != 0) {
                ::close(fd);
                return fail("duplicate ZIP entry: " + name);
            }
            ApkEntry e;
            e.name = name;
            e.method = method;
            e.flags = flags;
            e.crc32 = crc;
            e.compressed_size = comp_size;
            e.uncompressed_size = uncomp_size;
            e.local_header_offset = local_offset;
            archive->index_[name] = archive->entries_.size();
            archive->entries_.push_back(std::move(e));
        }
        cursor += entry_size;
    }
    if (error)
        error->clear();
    return archive;
}

bool ApkArchive::has_entry(const std::string& name) const {
    return index_.count(name) != 0;
}

bool ApkArchive::read_entry(const std::string& name, std::vector<uint8_t>* out, size_t max_size,
                            std::string* error) const {
    auto fail = [&](const std::string& msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (!out)
        return fail("null output buffer");
    auto it = index_.find(name);
    if (it == index_.end())
        return fail("APK entry not found: " + name);
    const ApkEntry& entry = entries_[it->second];
    if ((entry.flags & 0x1) != 0)
        return fail("encrypted APK entries are not supported: " + name);
    if (entry.method != kMethodStored && entry.method != kMethodDeflate)
        return fail("unsupported APK compression method: " + name);
    if (entry.compressed_size > kMaxCompressedEntry)
        return fail("APK entry is too large: " + name);

    if (entry.uncompressed_size > max_size)
        return fail("APK entry exceeds the configured ceiling: " + name);

    uint8_t local[30];
    if (static_cast<uint64_t>(entry.local_header_offset) + sizeof(local) > file_size_ ||
        !read_exact(fd_, entry.local_header_offset, local, sizeof(local))) {
        return fail("cannot read the local ZIP header: " + name);
    }
    if (rd32(local) != kLocalSignature)
        return fail("invalid local ZIP header signature: " + name);
    uint16_t local_name_len = rd16(local + 26);
    uint16_t local_extra_len = rd16(local + 28);
    uint64_t data_offset =
        static_cast<uint64_t>(entry.local_header_offset) + 30 + local_name_len + local_extra_len;
    if (data_offset + entry.compressed_size > file_size_)
        return fail("ZIP entry data exceeds the file: " + name);
    std::vector<uint8_t> local_name(local_name_len);
    if (local_name_len > 0 &&
        !read_exact(fd_, static_cast<uint64_t>(entry.local_header_offset) + 30, local_name.data(),
                    local_name.size())) {
        return fail("cannot read the local ZIP entry name: " + name);
    }
    if (std::string(reinterpret_cast<const char*>(local_name.data()), local_name.size()) !=
        entry.name) {
        return fail("local and central ZIP entry names disagree: " + name);
    }

    std::vector<uint8_t> compressed(entry.compressed_size);
    if (!compressed.empty() &&
        !read_exact(fd_, data_offset, compressed.data(), compressed.size())) {
        return fail("cannot read ZIP entry data: " + name);
    }
    if (entry.method == kMethodStored) {
        if (entry.compressed_size != entry.uncompressed_size)
            return fail("STORED entry size mismatch: " + name);
        *out = std::move(compressed);
    } else {
        out->clear();
        if (!inflate_deflate(compressed.data(), compressed.size(), out, entry.uncompressed_size))
            return fail("DEFLATE inflate failed: " + name);
        if (out->size() != entry.uncompressed_size)
            return fail("DEFLATE size mismatch: " + name);
    }
    if (out->size() > max_size)
        return fail("APK entry exceeds the configured ceiling: " + name);
    uint32_t actual_crc = crc32_bytes(out->data(), out->size());
    if (actual_crc != entry.crc32)
        return fail("APK entry CRC mismatch: " + name);
    return true;
}

bool ApkArchive::extract_entry(const std::string& name, const std::string& out_path,
                               size_t max_size, std::string* error) const {
    if (has_traversal(out_path)) {
        if (error)
            *error = "extraction path contains '..'";
        return false;
    }
    std::vector<uint8_t> data;
    if (!read_entry(name, &data, max_size, error))
        return false;
    if (!ensure_parent_dirs(out_path, error))
        return false;
    if (!platform::write_file(out_path, data.data(), data.size())) {
        if (error)
            *error = "cannot write extracted APK entry: " + out_path;
        return false;
    }
    return true;
}

bool ApkArchive::extract_native_libs(const std::string& abi, const std::string& out_dir,
                                     std::vector<std::string>* extracted,
                                     std::string* error) const {
    if (abi.empty() || abi.find('/') != std::string::npos || abi == "." || abi == "..") {
        if (error)
            *error = "invalid native ABI name";
        return false;
    }
    if (extracted)
        extracted->clear();
    const std::string prefix = "lib/" + abi + "/";
    for (const auto& entry : entries_) {
        if (entry.name.compare(0, prefix.size(), prefix) != 0)
            continue;
        if (entry.name.size() < 3 || entry.name.compare(entry.name.size() - 3, 3, ".so") != 0)
            continue;
        std::string out_path = out_dir + "/" + entry.name;
        if (!extract_entry(entry.name, out_path, kMaxCompressedEntry, error))
            return false;
        if (extracted)
            extracted->push_back(std::move(out_path));
    }
    return true;
}

AppPackage inspect_and_extract_package(const std::string& apk_path, const std::string& extract_root,
                                       const std::string& abi) {
    AppPackage package;
    package.apk_path = apk_path;
    ApkInspection info = inspect_apk(apk_path);
    if (!info.is_apk) {
        package.failure_note = info.failure_note.empty() ? "not an APK archive" : info.failure_note;
        return package;
    }
    std::string archive_error;
    auto archive = ApkArchive::open(apk_path, &archive_error);
    if (!archive) {
        package.failure_note = archive_error;
        return package;
    }
    package.package_name = info.package_name;
    package.app_label = info.app_label;
    package.version_code = info.version_code;
    package.version_name = info.version_name;
    package.min_sdk_version = info.min_sdk_version;
    package.target_sdk_version = info.target_sdk_version;
    package.permissions = info.permissions;
    package.native_abis = info.native_abis;
    if (!package.package_name.empty())
        package.data_dir = "/data/data/" + package.package_name;
    package.valid = true;

    if (!extract_root.empty()) {
        if (archive->has_entry("AndroidManifest.xml")) {
            std::string manifest = extract_root + "/manifest/AndroidManifest.xml";
            if (!archive->extract_entry("AndroidManifest.xml", manifest, 16u * 1024 * 1024,
                                        &archive_error)) {
                package.valid = false;
                package.failure_note = archive_error;
                return package;
            }
            package.manifest_path = manifest;
        }
        if (!abi.empty()) {
            if (!archive->extract_native_libs(abi, extract_root, &package.extracted_native_libs,
                                              &archive_error)) {
                package.valid = false;
                package.failure_note = archive_error;
                return package;
            }
        }
    }
    if (!info.failure_note.empty())
        package.failure_note = info.failure_note;
    return package;
}

} // namespace android
} // namespace ps5droid
