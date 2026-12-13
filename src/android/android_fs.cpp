// PS5Droid - Android filesystem abstraction (implementation).
#include "android/android_fs.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/platform.h"

namespace ps5droid {
namespace android {

namespace {

constexpr uint32_t kExt4Magic = 0xef53;
constexpr uint32_t kExt4ExtentsFlag = 0x80000;
constexpr uint32_t kExt4ExtentMagic = 0xf30a;
constexpr uint32_t kFeatureIncompatFiletype = 0x2;
constexpr uint32_t kFeatureIncompatExtents = 0x40;
constexpr uint32_t kFeatureIncompat64bit = 0x80;
constexpr uint32_t kFeatureIncompatFlexBg = 0x200;
constexpr uint32_t kFeatureIncompatRecover = 0x4;
constexpr uint32_t kFeatureIncompatJournalDev = 0x8;
constexpr uint32_t kFeatureIncompatMetaBg = 0x10;
constexpr uint32_t kFeatureIncompatInlineData = 0x8000;
constexpr uint32_t kFeatureIncompatEncrypt = 0x10000;
constexpr uint32_t kFeatureIncompatCompression = 0x1;
constexpr uint32_t kMaxDirectorySize = 16u * 1024 * 1024;
constexpr uint32_t kMaxSymlinkHops = 40;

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

bool normalize_host_path(const std::string& input, std::string* out) {
    if (input.empty() || input[0] != '/')
        return false;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= input.size()) {
        size_t slash = input.find('/', start);
        std::string part =
            input.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty() && part != ".") {
            if (part == "..") {
                if (parts.empty())
                    return false;
                parts.pop_back();
            } else {
                parts.push_back(part);
            }
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    std::string result = "/";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i)
            result += "/";
        result += parts[i];
    }
    *out = result;
    return true;
}

bool canonicalize(const std::string& path, std::string* out) {
    char* resolved = ::realpath(path.c_str(), nullptr);
    if (!resolved)
        return false;
    *out = resolved;
    std::free(resolved);
    return true;
}

std::string errno_text() {
    return std::strerror(errno);
}

} // namespace

// ---------------------------------------------------------------------------
// Path and permission helpers
// ---------------------------------------------------------------------------

PathError normalize_guest_path(const std::string& input, std::string* out) {
    if (!out)
        return PathError::kEmpty;
    if (input.empty())
        return PathError::kEmpty;
    if (input.size() > 4096)
        return PathError::kTooLong;
    if (input[0] != '/')
        return PathError::kNotAbsolute;
    if (input.find('\0') != std::string::npos)
        return PathError::kInvalidComponent;

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= input.size()) {
        size_t slash = input.find('/', start);
        std::string part =
            input.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty() && part != ".") {
            if (part == "..") {
                if (parts.empty())
                    return PathError::kTraversal;
                parts.pop_back();
            } else {
                if (part.size() > 255)
                    return PathError::kInvalidComponent;
                parts.push_back(part);
            }
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    std::string result = "/";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i)
            result += "/";
        result += parts[i];
    }
    *out = result;
    return PathError::kNone;
}

bool guest_path_is_within(const std::string& root, const std::string& path) {
    if (root == "/")
        return path.size() >= 1 && path[0] == '/';
    if (path == root)
        return true;
    return path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
           path[root.size()] == '/';
}

bool check_permission(uint32_t mode, uint32_t file_uid, uint32_t file_gid, uint32_t uid,
                      uint32_t gid, int access_mode, bool* allowed) {
    if (!allowed)
        return false;
    if ((access_mode & ~7) != 0)
        return false;
    *allowed = false;
    if (access_mode == 0) {
        *allowed = true;
        return true;
    }
    const bool is_regular = (mode & 0170000) == 0100000;
    if (uid == 0) {
        if ((access_mode & 1) != 0 && is_regular && (mode & 0111) == 0) {
            *allowed = false;
            return true;
        }
        *allowed = true;
        return true;
    }
    uint32_t bits = 0;
    if (uid == file_uid)
        bits = (mode >> 6) & 7;
    else if (gid == file_gid)
        bits = (mode >> 3) & 7;
    else
        bits = mode & 7;
    *allowed = (bits & static_cast<uint32_t>(access_mode)) == static_cast<uint32_t>(access_mode);
    return true;
}

// ---------------------------------------------------------------------------
// ext4 reader
// ---------------------------------------------------------------------------

struct Ext4Image::Impl {
    struct Inode {
        uint32_t number = 0;
        uint16_t mode = 0;
        uint32_t uid = 0;
        uint32_t gid = 0;
        uint64_t size = 0;
        uint32_t flags = 0;
        uint32_t mtime = 0;
        uint16_t links = 0;
        uint8_t block[60] = {0};
    };

    int fd = -1;
    uint64_t block_size = 0;
    uint64_t block_count = 0;
    uint32_t inodes_count = 0;
    uint32_t inode_size = 0;
    uint32_t inodes_per_group = 0;
    uint32_t blocks_per_group = 0;
    uint32_t first_data_block = 0;
    uint16_t desc_size = 32;
    uint64_t gdt_offset = 0;
    bool has_64bit = false;
    std::string label;

    ~Impl() {
        if (fd >= 0)
            ::close(fd);
    }

    bool read_block(uint64_t block, std::vector<uint8_t>* out, std::string* error) const {
        if (block >= block_count) {
            *error = "ext4 block number outside the filesystem";
            return false;
        }
        out->resize(static_cast<size_t>(block_size));
        if (!read_exact(fd, block * block_size, out->data(), out->size())) {
            *error = "short read from ext4 image";
            return false;
        }
        return true;
    }

    bool read_inode(uint32_t inode_no, Inode* out, std::string* error) const {
        if (inode_no == 0 || inode_no > inodes_count) {
            *error = "ext4 inode number outside the filesystem";
            return false;
        }
        uint32_t group = (inode_no - 1) / inodes_per_group;
        uint32_t index = (inode_no - 1) % inodes_per_group;
        std::vector<uint8_t> desc(desc_size, 0);
        if (!read_exact(fd, gdt_offset + static_cast<uint64_t>(group) * desc_size, desc.data(),
                        desc.size())) {
            *error = "short read from the ext4 group descriptor table";
            return false;
        }
        uint64_t inode_table = rd32(desc.data() + 8);
        if (desc_size >= 64 && has_64bit)
            inode_table |= static_cast<uint64_t>(rd32(desc.data() + 40)) << 32;
        if (inode_table == 0 || inode_table >= block_count) {
            *error = "invalid ext4 inode table block";
            return false;
        }
        std::vector<uint8_t> raw(inode_size, 0);
        uint64_t offset = inode_table * block_size + static_cast<uint64_t>(index) * inode_size;
        if (!read_exact(fd, offset, raw.data(), raw.size())) {
            *error = "short read from the ext4 inode table";
            return false;
        }
        out->number = inode_no;
        out->mode = rd16(raw.data() + 0);
        uint32_t uid_low = rd16(raw.data() + 2);
        uint64_t size = rd32(raw.data() + 4);
        out->mtime = rd32(raw.data() + 16);
        uint32_t gid_low = rd16(raw.data() + 24);
        out->links = rd16(raw.data() + 26);
        out->flags = rd32(raw.data() + 32);
        std::memcpy(out->block, raw.data() + 40, sizeof(out->block));
        uint32_t uid_high = rd16(raw.data() + 120);
        uint32_t gid_high = rd16(raw.data() + 122);
        out->uid = uid_low | (uid_high << 16);
        out->gid = gid_low | (gid_high << 16);
        if ((out->mode & 0170000) != 0040000)
            size |= static_cast<uint64_t>(rd32(raw.data() + 108)) << 32;
        out->size = size;
        return true;
    }

    bool map_indirect(uint64_t block, int level, uint64_t index, uint64_t* physical,
                      std::string* error) const {
        if (block == 0) {
            *physical = 0;
            return true;
        }
        std::vector<uint8_t> data;
        if (!read_block(block, &data, error))
            return false;
        uint64_t entries = block_size / 4;
        if (level == 1) {
            if (index >= entries) {
                *error = "ext4 indirect block index outside the block";
                return false;
            }
            *physical = rd32(data.data() + index * 4);
            return true;
        }
        uint64_t divisor = 1;
        for (int i = 1; i < level; ++i)
            divisor *= entries;
        uint64_t outer = index / divisor;
        uint64_t inner = index % divisor;
        if (outer >= entries) {
            *error = "ext4 indirect block index outside the block";
            return false;
        }
        uint64_t next = rd32(data.data() + outer * 4);
        return map_indirect(next, level - 1, inner, physical, error);
    }

    bool map_extent_node(const uint8_t* node, uint64_t logical, uint64_t* physical,
                         std::string* error) const {
        if (rd16(node) != kExt4ExtentMagic) {
            *error = "invalid ext4 extent header magic";
            return false;
        }
        uint16_t entries = rd16(node + 2);
        uint16_t max_entries = rd16(node + 4);
        uint16_t depth = rd16(node + 6);
        if (depth > 5) {
            *error = "ext4 extent tree is too deep";
            return false;
        }
        if (entries > max_entries) {
            *error = "ext4 extent entry count exceeds the node capacity";
            return false;
        }
        if (depth == 0) {
            if (static_cast<uint64_t>(entries) * 12 > block_size) {
                *error = "ext4 extent leaf exceeds the block";
                return false;
            }
            for (uint16_t i = 0; i < entries; ++i) {
                const uint8_t* entry = node + 12 + static_cast<uint64_t>(i) * 12;
                uint32_t ee_block = rd32(entry);
                uint16_t ee_len = rd16(entry + 4);
                uint64_t start = rd32(entry + 8);
                start |= static_cast<uint64_t>(rd16(entry + 6)) << 32;
                uint32_t len = ee_len;
                bool uninitialized = false;
                if (ee_len > 32768) {
                    len = ee_len - 32768;
                    uninitialized = true;
                }
                if (len == 0)
                    continue;
                if (logical >= ee_block && logical < static_cast<uint64_t>(ee_block) + len) {
                    *physical = uninitialized ? 0 : start + (logical - ee_block);
                    return true;
                }
            }
            *physical = 0;
            return true;
        }
        for (uint16_t i = 0; i < entries; ++i) {
            const uint8_t* entry = node + 12 + static_cast<uint64_t>(i) * 12;
            uint32_t ei_block = rd32(entry);
            uint32_t next_block = 0xffffffffu;
            if (i + 1 < entries)
                next_block = rd32(entry + 12);
            if (logical >= ei_block && logical < next_block) {
                uint64_t leaf = rd32(entry + 4);
                leaf |= static_cast<uint64_t>(rd16(entry + 8)) << 32;
                if (leaf == 0 || leaf >= block_count) {
                    *error = "ext4 extent index points outside the filesystem";
                    return false;
                }
                std::vector<uint8_t> child;
                if (!read_block(leaf, &child, error))
                    return false;
                return map_extent_node(child.data(), logical, physical, error);
            }
        }
        *physical = 0;
        return true;
    }

    bool map_block(const Inode& inode, uint64_t logical, uint64_t* physical,
                   std::string* error) const {
        if ((inode.flags & kExt4ExtentsFlag) != 0) {
            return map_extent_node(inode.block, logical, physical, error);
        }
        uint64_t entries = block_size / 4;
        if (logical < 12) {
            *physical = rd32(inode.block + logical * 4);
            return true;
        }
        logical -= 12;
        if (logical < entries) {
            return map_indirect(rd32(inode.block + 12 * 4), 1, logical, physical, error);
        }
        logical -= entries;
        if (logical < entries * entries) {
            return map_indirect(rd32(inode.block + 13 * 4), 2, logical, physical, error);
        }
        logical -= entries * entries;
        if (logical < entries * entries * entries) {
            return map_indirect(rd32(inode.block + 14 * 4), 3, logical, physical, error);
        }
        *error = "ext4 file offset exceeds the supported block map";
        return false;
    }

    bool read_inode_data(const Inode& inode, uint64_t offset, size_t size, uint8_t* out,
                         std::string* error) const {
        if (offset >= inode.size)
            return true;
        uint64_t available = inode.size - offset;
        size_t len = static_cast<size_t>(std::min<uint64_t>(size, available));
        size_t done = 0;
        while (done < len) {
            uint64_t logical = (offset + done) / block_size;
            size_t in_block = static_cast<size_t>((offset + done) % block_size);
            size_t chunk =
                static_cast<size_t>(std::min<uint64_t>(block_size - in_block, len - done));
            uint64_t physical = 0;
            if (!map_block(inode, logical, &physical, error))
                return false;
            if (physical == 0) {
                std::memset(out + done, 0, chunk);
            } else {
                if (physical >= block_count) {
                    *error = "ext4 data block outside the filesystem";
                    return false;
                }
                if (!read_exact(fd, physical * block_size + in_block, out + done, chunk)) {
                    *error = "short read from an ext4 data block";
                    return false;
                }
            }
            done += chunk;
        }
        return true;
    }

    bool read_symlink(const Inode& inode, std::string* target, std::string* error) const {
        if ((inode.mode & 0170000) != 0120000) {
            *error = "inode is not a symlink";
            return false;
        }
        if (inode.size > 4096) {
            *error = "symlink target exceeds 4096 bytes";
            return false;
        }
        if (inode.size < 60) {
            target->assign(reinterpret_cast<const char*>(inode.block),
                           static_cast<size_t>(inode.size));
            return true;
        }
        std::vector<uint8_t> data(static_cast<size_t>(inode.size));
        if (!read_inode_data(inode, 0, data.size(), data.data(), error))
            return false;
        target->assign(reinterpret_cast<const char*>(data.data()), data.size());
        return true;
    }

    bool lookup_child(const Inode& dir, const std::string& name, uint32_t* child,
                      std::string* error) const {
        if ((dir.mode & 0170000) != 0040000) {
            *error = "not a directory";
            return false;
        }
        if (dir.size > kMaxDirectorySize) {
            *error = "directory exceeds the 16 MiB reader ceiling";
            return false;
        }
        std::vector<uint8_t> data(static_cast<size_t>(dir.size));
        if (!data.empty() && !read_inode_data(dir, 0, data.size(), data.data(), error))
            return false;
        size_t off = 0;
        while (off + 8 <= data.size()) {
            uint32_t ino = rd32(data.data() + off);
            uint16_t rec_len = rd16(data.data() + off + 4);
            uint8_t name_len = data[off + 6];
            if (rec_len < 8 || rec_len > data.size() - off || name_len > rec_len - 8) {
                *error = "malformed ext4 directory entry";
                return false;
            }
            if (ino != 0 && name_len > 0 && name.size() == name_len &&
                std::memcmp(data.data() + off + 8, name.data(), name_len) == 0) {
                *child = ino;
                return true;
            }
            off += rec_len;
        }
        *error = "no such file or directory in the ext4 image";
        return false;
    }

    bool walk_components(const std::vector<std::string>& components, size_t index,
                         bool follow_final, Inode* out, uint32_t hops, std::string* error) const {
        Inode current;
        if (!read_inode(2, &current, error))
            return false;
        if (index >= components.size()) {
            *out = current;
            return true;
        }
        std::vector<std::string> base;
        for (size_t i = index; i < components.size(); ++i) {
            if ((current.mode & 0170000) != 0040000) {
                *error = "path component is not a directory";
                return false;
            }
            uint32_t child_no = 0;
            if (!lookup_child(current, components[i], &child_no, error))
                return false;
            Inode child;
            if (!read_inode(child_no, &child, error))
                return false;
            bool is_final = (i + 1 == components.size());
            if ((child.mode & 0170000) == 0120000 && (!is_final || follow_final)) {
                if (++hops > kMaxSymlinkHops) {
                    *error = "too many symlink levels in the ext4 image";
                    return false;
                }
                std::string target;
                if (!read_symlink(child, &target, error))
                    return false;
                std::vector<std::string> combined;
                if (target.empty() || target[0] != '/')
                    combined = base;
                size_t pos = 0;
                while (pos <= target.size()) {
                    size_t slash = target.find('/', pos);
                    std::string part = target.substr(
                        pos, slash == std::string::npos ? std::string::npos : slash - pos);
                    if (!part.empty() && part != ".") {
                        if (part == "..") {
                            if (combined.empty()) {
                                *error = "symlink target escapes the image root";
                                return false;
                            }
                            combined.pop_back();
                        } else {
                            combined.push_back(part);
                        }
                    }
                    if (slash == std::string::npos)
                        break;
                    pos = slash + 1;
                }
                combined.insert(combined.end(), components.begin() + static_cast<long>(i) + 1,
                                components.end());
                return walk_components(combined, 0, follow_final, out, hops, error);
            }
            current = child;
            base.push_back(components[i]);
        }
        *out = current;
        return true;
    }

    bool parse_components(const std::string& path, std::vector<std::string>* out,
                          std::string* error) const {
        out->clear();
        if (path.empty() || path == "/" || path == ".")
            return true;
        if (path[0] == '/') {
            *error = "image paths must be relative";
            return false;
        }
        size_t start = 0;
        while (start <= path.size()) {
            size_t slash = path.find('/', start);
            std::string part =
                path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            if (!part.empty() && part != ".") {
                if (part == "..") {
                    *error = "path traversal is not allowed";
                    return false;
                }
                if (part.size() > 255) {
                    *error = "path component exceeds 255 bytes";
                    return false;
                }
                out->push_back(part);
            }
            if (slash == std::string::npos)
                break;
            start = slash + 1;
        }
        return true;
    }

    bool walk(const std::string& path, bool follow_final, Inode* out, std::string* error) const {
        std::vector<std::string> components;
        if (!parse_components(path, &components, error))
            return false;
        return walk_components(components, 0, follow_final, out, 0, error);
    }
};

Ext4Image::Ext4Image(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Ext4Image::~Ext4Image() = default;

std::unique_ptr<Ext4Image> Ext4Image::open(const std::string& path, std::string* error) {
    auto fail = [&](const std::string& msg) -> std::unique_ptr<Ext4Image> {
        if (error)
            *error = msg;
        return nullptr;
    };
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return fail("cannot open ext4 image: " + errno_text());

    uint8_t sb[1024];
    if (!read_exact(fd, 1024, sb, sizeof(sb))) {
        ::close(fd);
        return fail("cannot read the ext4 superblock");
    }
    if (rd16(sb + 56) != kExt4Magic) {
        ::close(fd);
        return fail("invalid ext4 superblock magic");
    }
    auto impl = std::make_unique<Impl>();
    impl->fd = fd;
    uint32_t log_block = rd32(sb + 24);
    if (log_block > 6) {
        return fail("unsupported ext4 block size");
    }
    impl->block_size = 1024ull << log_block;
    uint32_t incompat = rd32(sb + 96);
    impl->has_64bit = (incompat & kFeatureIncompat64bit) != 0;
    uint32_t supported = kFeatureIncompatFiletype | kFeatureIncompatExtents |
                         kFeatureIncompat64bit | kFeatureIncompatFlexBg;
    uint32_t rejected = kFeatureIncompatRecover | kFeatureIncompatJournalDev |
                        kFeatureIncompatMetaBg | kFeatureIncompatInlineData |
                        kFeatureIncompatEncrypt | kFeatureIncompatCompression;
    if ((incompat & rejected) != 0)
        return fail("ext4 image uses an unsupported incompat feature");
    if ((incompat & ~supported) != 0)
        return fail("ext4 image uses an unknown incompat feature");
    impl->block_count = rd32(sb + 4);
    if (impl->has_64bit)
        impl->block_count |= static_cast<uint64_t>(rd32(sb + 336)) << 32;
    impl->inodes_count = rd32(sb + 0);
    impl->first_data_block = rd32(sb + 20);
    impl->blocks_per_group = rd32(sb + 32);
    impl->inodes_per_group = rd32(sb + 40);
    uint32_t rev_level = rd32(sb + 76);
    impl->inode_size = rev_level == 0 ? 128 : rd16(sb + 88);
    impl->desc_size = 32;
    if (impl->has_64bit)
        impl->desc_size = rd16(sb + 254);
    if (impl->inode_size < 128 || impl->inode_size > impl->block_size ||
        (impl->inode_size & (impl->inode_size - 1)) != 0)
        return fail("invalid ext4 inode size");
    if (impl->desc_size < 32 || impl->desc_size > impl->block_size ||
        (impl->desc_size & (impl->desc_size - 1)) != 0)
        return fail("invalid ext4 group descriptor size");
    if (impl->blocks_per_group == 0 || impl->inodes_per_group == 0)
        return fail("invalid ext4 group geometry");
    if (impl->block_count <= impl->first_data_block)
        return fail("invalid ext4 block count");
    impl->gdt_offset = (impl->block_size == 1024 ? 2ull : 1ull) * impl->block_size;

    char label[17] = {0};
    std::memcpy(label, sb + 120, 16);
    impl->label = label;

    struct stat st{};
    if (::fstat(fd, &st) != 0)
        return fail("cannot stat the ext4 image");
    if (static_cast<uint64_t>(st.st_size) < impl->block_count * impl->block_size)
        return fail("ext4 image is shorter than its block count");

    // Validate the root inode eagerly so broken images fail at open time.
    Impl::Inode root;
    std::string root_error;
    if (!impl->read_inode(2, &root, &root_error))
        return fail("invalid ext4 root inode: " + root_error);
    if ((root.mode & 0170000) != 0040000)
        return fail("ext4 root inode is not a directory");

    if (error)
        error->clear();
    return std::unique_ptr<Ext4Image>(new Ext4Image(std::move(impl)));
}

bool Ext4Image::read_file(const std::string& path, std::vector<uint8_t>* out, size_t max_size,
                          std::string* error) const {
    if (!out)
        return false;
    Impl::Inode inode;
    if (!impl_->walk(path, true, &inode, error))
        return false;
    if ((inode.mode & 0170000) != 0100000) {
        if (error)
            *error = "not a regular file";
        return false;
    }
    if (inode.size > max_size) {
        if (error)
            *error = "file exceeds the configured read ceiling";
        return false;
    }
    out->assign(static_cast<size_t>(inode.size), 0);
    if (!out->empty() && !impl_->read_inode_data(inode, 0, out->size(), out->data(), error))
        return false;
    return true;
}

bool Ext4Image::list_dir(const std::string& path, std::vector<std::string>* names,
                         std::string* error) const {
    if (!names)
        return false;
    Impl::Inode inode;
    if (!impl_->walk(path, true, &inode, error))
        return false;
    if ((inode.mode & 0170000) != 0040000) {
        if (error)
            *error = "not a directory";
        return false;
    }
    if (inode.size > kMaxDirectorySize) {
        if (error)
            *error = "directory exceeds the 16 MiB reader ceiling";
        return false;
    }
    std::vector<uint8_t> data(static_cast<size_t>(inode.size));
    if (!data.empty() && !impl_->read_inode_data(inode, 0, data.size(), data.data(), error))
        return false;
    names->clear();
    size_t off = 0;
    while (off + 8 <= data.size()) {
        uint32_t ino = rd32(data.data() + off);
        uint16_t rec_len = rd16(data.data() + off + 4);
        uint8_t name_len = data[off + 6];
        if (rec_len < 8 || rec_len > data.size() - off || name_len > rec_len - 8) {
            if (error)
                *error = "malformed ext4 directory entry";
            return false;
        }
        if (ino != 0 && name_len > 0) {
            std::string name(reinterpret_cast<const char*>(data.data() + off + 8), name_len);
            if (name != "." && name != "..")
                names->push_back(std::move(name));
        }
        off += rec_len;
    }
    return true;
}

bool Ext4Image::stat(const std::string& path, FileStat* out, std::string* error) const {
    if (!out)
        return false;
    Impl::Inode final_inode;
    if (!impl_->walk(path, false, &final_inode, error))
        return false;
    bool is_symlink = (final_inode.mode & 0170000) == 0120000;
    Impl::Inode inode = final_inode;
    if (is_symlink && !impl_->walk(path, true, &inode, error))
        return false;
    *out = FileStat{};
    out->exists = true;
    out->mode = inode.mode;
    out->uid = inode.uid;
    out->gid = inode.gid;
    out->size = inode.size;
    out->mtime = inode.mtime;
    out->is_file = (inode.mode & 0170000) == 0100000;
    out->is_dir = (inode.mode & 0170000) == 0040000;
    out->is_symlink = is_symlink;
    return true;
}

bool Ext4Image::readlink(const std::string& path, std::string* target, std::string* error) const {
    if (!target)
        return false;
    Impl::Inode inode;
    if (!impl_->walk(path, false, &inode, error))
        return false;
    return impl_->read_symlink(inode, target, error);
}

bool Ext4Image::exists(const std::string& path) const {
    FileStat st{};
    std::string ignored;
    return stat(path, &st, &ignored);
}

uint32_t Ext4Image::block_size() const {
    return static_cast<uint32_t>(impl_->block_size);
}
uint64_t Ext4Image::block_count() const {
    return impl_->block_count;
}
uint32_t Ext4Image::inode_count() const {
    return impl_->inodes_count;
}
const std::string& Ext4Image::volume_label() const {
    return impl_->label;
}

// ---------------------------------------------------------------------------
// AndroidRoot
// ---------------------------------------------------------------------------

bool AndroidRoot::add_directory_mount(const std::string& guest_path, const std::string& host_path,
                                      bool read_only, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error)
            *error = msg;
        return false;
    };
    std::string normalized;
    if (normalize_guest_path(guest_path, &normalized) != PathError::kNone)
        return fail("invalid guest mount path: " + guest_path);
    if (!platform::is_directory(host_path))
        return fail("mount host path is not a directory: " + host_path);
    std::string canonical;
    if (!canonicalize(host_path, &canonical))
        return fail("cannot canonicalize mount host path: " + errno_text());
    for (const auto& mount : mounts_) {
        if (mount.guest_path == normalized)
            return fail("duplicate guest mount: " + normalized);
    }
    MountPoint mount;
    mount.guest_path = normalized;
    mount.host_path = canonical;
    mount.type = MountType::kDirectory;
    mount.read_only = read_only;
    mounts_.push_back(std::move(mount));
    if (error)
        error->clear();
    return true;
}

bool AndroidRoot::add_image_mount(const std::string& guest_path, const std::string& image_path,
                                  std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error)
            *error = msg;
        return false;
    };
    std::string normalized;
    if (normalize_guest_path(guest_path, &normalized) != PathError::kNone)
        return fail("invalid guest mount path: " + guest_path);
    for (const auto& mount : mounts_) {
        if (mount.guest_path == normalized)
            return fail("duplicate guest mount: " + normalized);
    }
    std::string image_error;
    auto image = Ext4Image::open(image_path, &image_error);
    if (!image)
        return fail("cannot open ext4 image: " + image_error);
    MountPoint mount;
    mount.guest_path = normalized;
    mount.type = MountType::kImage;
    mount.read_only = true;
    mount.image = std::move(image);
    mounts_.push_back(std::move(mount));
    if (error)
        error->clear();
    return true;
}

const MountPoint* AndroidRoot::find_mount(const std::string& guest_path) const {
    const MountPoint* best = nullptr;
    for (const auto& mount : mounts_) {
        if (guest_path_is_within(mount.guest_path, guest_path)) {
            if (!best || mount.guest_path.size() > best->guest_path.size())
                best = &mount;
        }
    }
    return best;
}

bool AndroidRoot::resolve(const std::string& guest_path, ResolvedPath* out,
                          std::string* error) const {
    if (!out)
        return false;
    std::string normalized;
    PathError path_error = normalize_guest_path(guest_path, &normalized);
    if (path_error != PathError::kNone) {
        if (error) {
            *error = path_error == PathError::kTraversal ? "path traversal above the Android root"
                                                         : "invalid Android path";
        }
        return false;
    }
    const MountPoint* mount = find_mount(normalized);
    if (!mount) {
        if (error)
            *error = "no Android mount covers " + normalized;
        return false;
    }
    out->mount = mount;
    out->guest_path = normalized;
    out->relative.clear();
    if (normalized.size() > mount->guest_path.size()) {
        size_t start = mount->guest_path == "/" ? 1 : mount->guest_path.size() + 1;
        out->relative = normalized.substr(start);
    }
    out->host_path.clear();
    if (mount->type == MountType::kDirectory) {
        std::string lexical = mount->host_path;
        if (!out->relative.empty())
            lexical += "/" + out->relative;
        std::string normalized_host;
        if (!normalize_host_path(lexical, &normalized_host) ||
            !guest_path_is_within(mount->host_path, normalized_host)) {
            if (error)
                *error = "resolved host path escapes the mount root";
            return false;
        }
        out->host_path = normalized_host;
    }
    if (error)
        error->clear();
    return true;
}

bool AndroidRoot::secure_directory_path(const MountPoint& mount, const std::string& relative,
                                        bool follow_final, std::string* host_path,
                                        std::string* error) const {
    if (relative.empty()) {
        *host_path = mount.host_path;
        return true;
    }
    std::string lexical = mount.host_path + "/" + relative;
    std::string normalized;
    if (!normalize_host_path(lexical, &normalized) ||
        !guest_path_is_within(mount.host_path, normalized)) {
        if (error)
            *error = "path traversal escapes the mount root";
        return false;
    }
    if (follow_final) {
        std::string resolved;
        if (!canonicalize(normalized, &resolved)) {
            if (error)
                *error = "cannot resolve path: " + errno_text();
            return false;
        }
        if (!guest_path_is_within(mount.host_path, resolved)) {
            if (error)
                *error = "symlink resolution escapes the mount root";
            return false;
        }
        *host_path = resolved;
        return true;
    }
    size_t slash = normalized.find_last_of('/');
    std::string parent = slash == 0 ? "/" : normalized.substr(0, slash);
    std::string name = normalized.substr(slash + 1);
    std::string resolved_parent;
    if (!canonicalize(parent, &resolved_parent)) {
        if (error)
            *error = "cannot resolve parent directory: " + errno_text();
        return false;
    }
    std::string candidate = resolved_parent == "/" ? "/" + name : resolved_parent + "/" + name;
    if (!guest_path_is_within(mount.host_path, candidate)) {
        if (error)
            *error = "symlink parent escapes the mount root";
        return false;
    }
    *host_path = candidate;
    return true;
}

bool AndroidRoot::stat(const std::string& guest_path, FileStat* out, std::string* error) const {
    if (!out)
        return false;
    ResolvedPath resolved;
    if (!resolve(guest_path, &resolved, error))
        return false;
    if (resolved.mount->type == MountType::kImage)
        return resolved.mount->image->stat(resolved.relative, out, error);

    std::string lexical;
    if (!secure_directory_path(*resolved.mount, resolved.relative, false, &lexical, error))
        return false;
    std::string host_path;
    if (!secure_directory_path(*resolved.mount, resolved.relative, true, &host_path, error))
        return false;
    struct stat lst{};
    if (::lstat(lexical.c_str(), &lst) != 0) {
        if (error)
            *error = "stat failed: " + errno_text();
        return false;
    }
    bool is_symlink = S_ISLNK(lst.st_mode);
    struct stat st{};
    if (::stat(host_path.c_str(), &st) != 0) {
        if (error)
            *error = "dangling symlink: " + errno_text();
        return false;
    }
    *out = FileStat{};
    out->exists = true;
    out->is_symlink = is_symlink;
    out->is_file = S_ISREG(st.st_mode);
    out->is_dir = S_ISDIR(st.st_mode);
    out->mode = static_cast<uint32_t>(st.st_mode);
    out->uid = static_cast<uint32_t>(st.st_uid);
    out->gid = static_cast<uint32_t>(st.st_gid);
    out->size = static_cast<uint64_t>(st.st_size);
    out->mtime = static_cast<int64_t>(st.st_mtime);
    return true;
}

bool AndroidRoot::read_file(const std::string& guest_path, std::vector<uint8_t>* out,
                            size_t max_size, std::string* error) const {
    if (!out)
        return false;
    ResolvedPath resolved;
    if (!resolve(guest_path, &resolved, error))
        return false;
    if (resolved.mount->type == MountType::kImage)
        return resolved.mount->image->read_file(resolved.relative, out, max_size, error);

    std::string host_path;
    if (!secure_directory_path(*resolved.mount, resolved.relative, true, &host_path, error))
        return false;
    FILE* fp = std::fopen(host_path.c_str(), "rb");
    if (!fp) {
        if (error)
            *error = "open failed: " + errno_text();
        return false;
    }
    if (std::fseek(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        if (error)
            *error = "seek failed";
        return false;
    }
    long size = std::ftell(fp);
    if (size < 0 || static_cast<uint64_t>(size) > max_size) {
        std::fclose(fp);
        if (error)
            *error = "file exceeds the configured read ceiling";
        return false;
    }
    if (std::fseek(fp, 0, SEEK_SET) != 0) {
        std::fclose(fp);
        if (error)
            *error = "seek failed";
        return false;
    }
    out->assign(static_cast<size_t>(size), 0);
    size_t got = out->empty() ? 0 : std::fread(out->data(), 1, out->size(), fp);
    bool ok = got == out->size();
    std::fclose(fp);
    if (!ok && error)
        *error = "short read";
    return ok;
}

bool AndroidRoot::read_text_file(const std::string& guest_path, std::string* out, size_t max_size,
                                 std::string* error) const {
    std::vector<uint8_t> data;
    if (!read_file(guest_path, &data, max_size, error))
        return false;
    out->assign(reinterpret_cast<const char*>(data.data()), data.size());
    return true;
}

bool AndroidRoot::list_dir(const std::string& guest_path, std::vector<std::string>* names,
                           std::string* error) const {
    if (!names)
        return false;
    ResolvedPath resolved;
    if (!resolve(guest_path, &resolved, error))
        return false;
    if (resolved.mount->type == MountType::kImage)
        return resolved.mount->image->list_dir(resolved.relative, names, error);
    std::string host_path;
    if (!secure_directory_path(*resolved.mount, resolved.relative, true, &host_path, error))
        return false;
    if (!platform::is_directory(host_path)) {
        if (error)
            *error = "not a directory";
        return false;
    }
    *names = platform::list_dir(host_path);
    return true;
}

bool AndroidRoot::readlink(const std::string& guest_path, std::string* target,
                           std::string* error) const {
    if (!target)
        return false;
    ResolvedPath resolved;
    if (!resolve(guest_path, &resolved, error))
        return false;
    if (resolved.mount->type == MountType::kImage)
        return resolved.mount->image->readlink(resolved.relative, target, error);
    std::string host_path;
    if (!secure_directory_path(*resolved.mount, resolved.relative, false, &host_path, error))
        return false;
    char buffer[4096];
    ssize_t n = ::readlink(host_path.c_str(), buffer, sizeof(buffer));
    if (n < 0) {
        if (error)
            *error = "readlink failed: " + errno_text();
        return false;
    }
    target->assign(buffer, static_cast<size_t>(n));
    return true;
}

bool AndroidRoot::access(const std::string& guest_path, uint32_t uid, uint32_t gid, int mode,
                         bool* allowed, std::string* error) const {
    if (!allowed)
        return false;
    ResolvedPath resolved;
    if (!resolve(guest_path, &resolved, error))
        return false;
    FileStat st{};
    if (!stat(guest_path, &st, error))
        return false;
    if (!check_permission(st.mode, st.uid, st.gid, uid, gid, mode, allowed))
        return false;
    if (*allowed && resolved.mount->read_only && (mode & 2) != 0)
        *allowed = false;
    return true;
}

AndroidLayout AndroidRoot::layout() const {
    AndroidLayout out;
    for (const auto& mount : mounts_) {
        if (mount.guest_path == "/system")
            out.system = true;
        else if (mount.guest_path == "/vendor")
            out.vendor = true;
        else if (mount.guest_path == "/product")
            out.product = true;
        else if (mount.guest_path == "/data")
            out.data = true;
        else if (mount.guest_path == "/apex")
            out.apex = true;
    }
    return out;
}

std::string AndroidRoot::describe() const {
    std::string out;
    char line[512];
    for (const auto& mount : mounts_) {
        std::snprintf(line, sizeof(line), "%s -> %s (%s%s)\n", mount.guest_path.c_str(),
                      mount.type == MountType::kImage ? "<ext4 image>" : mount.host_path.c_str(),
                      mount.type == MountType::kImage ? "ext4" : "directory",
                      mount.read_only ? ", read-only" : ", read-write");
        out += line;
    }
    return out;
}

} // namespace android
} // namespace ps5droid
