// PS5Droid - Android Bionic runtime foundation (implementation).
#include "android/bionic_runtime.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace ps5droid {
namespace android {

namespace {

bool power_of_two(uint64_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

uint64_t align_up(uint64_t value, uint64_t align) {
    if (align <= 1)
        return value;
    return (value + align - 1) & ~(align - 1);
}

constexpr size_t kMaxTlsModules = 1024;
constexpr size_t kMaxAllocatorRegion = 64ull * 1024 * 1024;

} // namespace

bool GuestEnvironment::set(const std::string& key, const std::string& value) {
    if (key.empty() || key.find('=') != std::string::npos || key.find('\0') != std::string::npos)
        return false;
    if (value.find('\0') != std::string::npos)
        return false;
    for (auto& entry : vars_) {
        if (entry.first == key) {
            entry.second = value;
            return true;
        }
    }
    vars_.emplace_back(key, value);
    return true;
}

bool GuestEnvironment::unset(const std::string& key) {
    for (auto it = vars_.begin(); it != vars_.end(); ++it) {
        if (it->first == key) {
            vars_.erase(it);
            return true;
        }
    }
    return false;
}

const std::string* GuestEnvironment::get(const std::string& key) const {
    for (const auto& entry : vars_) {
        if (entry.first == key)
            return &entry.second;
    }
    return nullptr;
}

std::vector<std::string> GuestEnvironment::snapshot() const {
    std::vector<std::string> out;
    out.reserve(vars_.size());
    for (const auto& entry : vars_)
        out.push_back(entry.first + "=" + entry.second);
    return out;
}

bool BionicTls::register_module(const std::string& name, size_t size, size_t align,
                                const std::vector<uint8_t>& init_image, uint32_t* module_id,
                                std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (name.empty())
        return fail("TLS module name is empty");
    if (size == 0)
        return fail("TLS module size is zero");
    if (!power_of_two(align ? align : 1))
        return fail("TLS module alignment is not a power of two");
    if (init_image.size() > size)
        return fail("TLS init image is larger than the module");
    if (modules_.size() >= kMaxTlsModules)
        return fail("TLS module count exceeds the runtime ceiling");

    TlsModule module;
    module.module_id = next_module_id_++;
    module.name = name;
    module.size = size;
    module.align = align ? align : 1;
    module.static_offset = align_up(static_tls_size_, module.align);
    module.init_image = init_image;
    static_tls_size_ = module.static_offset + size;
    if (module_id)
        *module_id = module.module_id;
    modules_.push_back(std::move(module));
    return true;
}

bool BionicTls::set_static_offset(uint32_t module_id, uint64_t offset, std::string* error) {
    for (auto& module : modules_) {
        if (module.module_id != module_id)
            continue;
        if (offset < module.static_offset) {
            if (error)
                *error = "TLS static offset moves a module backwards";
            return false;
        }
        module.static_offset = offset;
        if (offset + module.size > static_tls_size_)
            static_tls_size_ = static_cast<size_t>(offset + module.size);
        return true;
    }
    if (error)
        *error = "unknown TLS module id";
    return false;
}

const TlsModule* BionicTls::module(uint32_t module_id) const {
    for (const auto& module : modules_) {
        if (module.module_id == module_id)
            return &module;
    }
    return nullptr;
}

std::vector<uint8_t> BionicTls::create_thread_block() const {
    std::vector<uint8_t> block(static_tls_size_, 0);
    for (const auto& module : modules_) {
        if (module.init_image.empty())
            continue;
        if (module.static_offset + module.init_image.size() > block.size())
            continue;
        std::memcpy(block.data() + module.static_offset, module.init_image.data(),
                    module.init_image.size());
    }
    return block;
}

uint8_t* BionicTls::get_addr(std::vector<uint8_t>& block, const TlsIndex& index) const {
    const TlsModule* mod = module(index.module_id);
    if (!mod || index.offset >= mod->size)
        return nullptr;
    uint64_t pos = mod->static_offset + index.offset;
    if (pos >= block.size())
        return nullptr;
    return block.data() + pos;
}

BionicAllocator::BionicAllocator(size_t region_size, size_t alignment) {
    if (!power_of_two(alignment) || alignment < 8)
        alignment = 16;
    if (region_size < alignment)
        region_size = 1u << 20;
    if (region_size > kMaxAllocatorRegion)
        region_size = kMaxAllocatorRegion;
    region_.assign(region_size, 0);
    region_size_ = region_size;
    alignment_ = alignment;
}

BionicAllocator::~BionicAllocator() = default;

size_t BionicAllocator::align_size(size_t size) const {
    if (size == 0)
        return 0;
    if (size > region_size_)
        return 0;
    size_t needed = (size + alignment_ - 1) & ~(alignment_ - 1);
    if (needed < size || needed > region_size_)
        return 0;
    return needed;
}

int BionicAllocator::find_block(const void* ptr) const {
    if (!ptr || !owns(ptr))
        return -1;
    size_t offset = static_cast<const uint8_t*>(ptr) - region_.data();
    for (size_t i = 0; i < blocks_.size(); ++i) {
        if (blocks_[i].offset == offset && !blocks_[i].free)
            return static_cast<int>(i);
    }
    return -1;
}

void BionicAllocator::insert_free_block(size_t offset, size_t size) {
    Block block{offset, size, true};
    auto it = blocks_.begin();
    while (it != blocks_.end() && it->offset < offset)
        ++it;
    blocks_.insert(it, block);
}

void BionicAllocator::coalesce() {
    if (blocks_.empty())
        return;
    std::vector<Block> merged;
    for (const auto& block : blocks_) {
        if (!merged.empty() && merged.back().free && block.free &&
            merged.back().offset + merged.back().size == block.offset) {
            merged.back().size += block.size;
        } else {
            merged.push_back(block);
        }
    }
    blocks_ = std::move(merged);
}

void* BionicAllocator::alloc(size_t size) {
    size_t needed = align_size(size);
    if (needed == 0)
        return nullptr;

    for (size_t i = 0; i < blocks_.size(); ++i) {
        if (!blocks_[i].free || blocks_[i].size < needed)
            continue;
        if (blocks_[i].size - needed >= alignment_) {
            Block remainder{blocks_[i].offset + needed, blocks_[i].size - needed, true};
            blocks_[i].size = needed;
            blocks_.insert(blocks_.begin() + static_cast<long>(i) + 1, remainder);
        }
        blocks_[i].free = false;
        std::memset(region_.data() + blocks_[i].offset, 0, blocks_[i].size);
        bytes_in_use_ += blocks_[i].size;
        peak_bytes_in_use_ = std::max(peak_bytes_in_use_, bytes_in_use_);
        ++allocation_count_;
        return region_.data() + blocks_[i].offset;
    }

    if (bump_ + needed > region_size_)
        return nullptr;
    Block block{bump_, needed, false};
    bump_ += needed;
    blocks_.push_back(block);
    std::memset(region_.data() + block.offset, 0, block.size);
    bytes_in_use_ += block.size;
    peak_bytes_in_use_ = std::max(peak_bytes_in_use_, bytes_in_use_);
    ++allocation_count_;
    return region_.data() + block.offset;
}

void BionicAllocator::free(void* ptr) {
    int index = find_block(ptr);
    if (index < 0)
        return;
    Block& block = blocks_[static_cast<size_t>(index)];
    block.free = true;
    if (bytes_in_use_ >= block.size)
        bytes_in_use_ -= block.size;
    if (allocation_count_ > 0)
        --allocation_count_;
    coalesce();
}

void* BionicAllocator::realloc(void* ptr, size_t size) {
    if (!ptr)
        return alloc(size);
    if (size == 0) {
        free(ptr);
        return nullptr;
    }
    int index = find_block(ptr);
    if (index < 0)
        return nullptr;
    size_t block_index = static_cast<size_t>(index);
    size_t needed = align_size(size);
    if (needed == 0)
        return nullptr;
    if (needed <= blocks_[block_index].size) {
        if (blocks_[block_index].size - needed >= alignment_) {
            size_t old_size = blocks_[block_index].size;
            Block remainder{blocks_[block_index].offset + needed,
                            blocks_[block_index].size - needed, true};
            blocks_[block_index].size = needed;
            blocks_.insert(blocks_.begin() + static_cast<long>(block_index) + 1, remainder);
            if (bytes_in_use_ >= old_size - needed)
                bytes_in_use_ -= old_size - needed;
        }
        std::memset(region_.data() + blocks_[block_index].offset + size, 0,
                    blocks_[block_index].size - size);
        return ptr;
    }
    size_t old_size = blocks_[block_index].size;
    void* next = alloc(size);
    if (!next)
        return nullptr;
    std::memcpy(next, ptr, old_size);
    free(ptr);
    return next;
}

bool BionicAllocator::owns(const void* ptr) const {
    if (!ptr)
        return false;
    const uint8_t* bytes = static_cast<const uint8_t*>(ptr);
    return bytes >= region_.data() && bytes < region_.data() + region_size_;
}

BionicRuntime::BionicRuntime(BionicConfig config, compat::DynamicLoader::FileReader reader)
    : config_(std::move(config)), loader_(std::move(reader)) {}

bool BionicRuntime::initialize(std::string* error) {
    auto fail = [&](const std::string& msg) {
        last_error_ = msg;
        if (error)
            *error = msg;
        return false;
    };
    if (config_.abi != "aarch64" && config_.abi != "x86_64")
        return fail("unsupported Android ABI: " + config_.abi);
    if (!power_of_two(config_.page_size) || config_.page_size < 4096 || config_.page_size > 65536)
        return fail("invalid Android page size");
    if (config_.sdk_version <= 0 || config_.sdk_version > 100)
        return fail("invalid Android SDK level");
    if (config_.runtime_root.empty())
        return fail("Android runtime root is empty");

    if (initialized_)
        return true;

    if (!config_.library_path.empty()) {
        size_t start = 0;
        while (start <= config_.library_path.size()) {
            size_t colon = config_.library_path.find(':', start);
            std::string part = config_.library_path.substr(
                start, colon == std::string::npos ? std::string::npos : colon - start);
            if (!part.empty())
                loader_.add_search_path(part);
            if (colon == std::string::npos)
                break;
            start = colon + 1;
        }
    }

    auto set_default = [&](const std::string& key, const std::string& value) {
        if (!environment_.get(key))
            environment_.set(key, value);
    };
    set_default("ANDROID_ROOT", "/system");
    set_default("ANDROID_DATA", "/data");
    set_default("ANDROID_ART_ROOT", "/apex/com.android.art");
    set_default("ANDROID_TZDATA_ROOT", "/apex/com.android.tzdata");
    set_default("ANDROID_RUNTIME_ROOT", config_.runtime_root);
    set_default("ANDROID_I18N_ROOT", "/apex/com.android.i18n");
    set_default("ANDROID_ABI", config_.abi);
    set_default("ANDROID_SDK_VERSION", std::to_string(config_.sdk_version));
    set_default("PATH", "/system/bin:/system/xbin");
    if (!config_.library_path.empty())
        set_default("LD_LIBRARY_PATH", config_.library_path);

    initialized_ = true;
    last_error_.clear();
    return true;
}

bool BionicRuntime::register_symbol(const std::string& name, uint64_t address) {
    if (name.empty() || address == 0)
        return false;
    hooks_[name] = address;
    return true;
}

compat::LoadedSymbol BionicRuntime::resolve(const std::string& name) const {
    auto it = hooks_.find(name);
    if (it != hooks_.end()) {
        compat::LoadedSymbol result;
        result.name = name;
        result.address = it->second;
        result.found = true;
        return result;
    }
    return loader_.lookup(name);
}

bool BionicRuntime::sync_tls_modules(std::string* error) {
    for (const auto& image : loader_.images()) {
        const compat::ElfTlsInfo& tls = image->file->tls();
        if (!tls.present || tls.memsz == 0)
            continue;
        if (tls_.module(image->tls_module_id))
            continue;
        uint32_t module_id = 0;
        if (!tls_.register_module(image->name, static_cast<size_t>(tls.memsz),
                                  static_cast<size_t>(tls.align ? tls.align : 1), image->tls_init,
                                  &module_id, error)) {
            return false;
        }
        if (module_id != image->tls_module_id) {
            if (error)
                *error = "TLS module id mismatch between loader and Bionic TLS layout";
            return false;
        }
        if (!tls_.set_static_offset(module_id, image->tls_offset, error))
            return false;
    }
    return true;
}

bool BionicRuntime::load_library(const std::string& path, std::string* error) {
    std::string local_error;
    std::string* err = error ? error : &local_error;
    err->clear();
    if (!initialized_) {
        *err = "bionic runtime is not initialized";
        last_error_ = *err;
        return false;
    }
    if (!loader_.load(path, err)) {
        last_error_ = *err;
        return false;
    }
    if (!sync_tls_modules(err)) {
        loader_.unload(path, nullptr);
        last_error_ = *err;
        return false;
    }
    last_error_.clear();
    return true;
}

bool BionicRuntime::unload_library(const std::string& path, std::string* error) {
    std::string local_error;
    std::string* err = error ? error : &local_error;
    err->clear();
    if (!loader_.unload(path, err)) {
        last_error_ = *err;
        return false;
    }
    last_error_.clear();
    return true;
}

std::vector<BionicAuxvEntry> BionicRuntime::initial_auxv() const {
    // Linux x86_64/AArch64 AT_* values. Entries reflect the emulated process,
    // not the host process.
    std::vector<BionicAuxvEntry> auxv;
    auxv.push_back({4, 56});                // AT_PHENT
    auxv.push_back({6, config_.page_size}); // AT_PAGESZ
    auxv.push_back({11, 1000});             // AT_UID
    auxv.push_back({12, 1000});             // AT_EUID
    auxv.push_back({13, 1000});             // AT_GID
    auxv.push_back({14, 1000});             // AT_EGID
    auxv.push_back({16, 0});                // AT_HWCAP
    auxv.push_back({17, 100});              // AT_CLKTCK
    auxv.push_back({23, 0});                // AT_SECURE
    auxv.push_back({26, 0});                // AT_HWCAP2
    auxv.push_back({0, 0});                 // AT_NULL
    return auxv;
}

BionicDiagnostics BionicRuntime::diagnostics() const {
    BionicDiagnostics diag;
    diag.initialized = initialized_;
    diag.abi = config_.abi;
    diag.page_size = config_.page_size;
    diag.sdk_version = config_.sdk_version;
    diag.environment_variables = environment_.size();
    diag.tls_modules = tls_.module_count();
    diag.static_tls_size = tls_.static_tls_size();
    diag.loaded_images = loader_.image_count();
    diag.allocator_in_use = allocator_.bytes_in_use();
    char detail[256];
    std::snprintf(detail, sizeof(detail),
                  "abi=%s page=%llu sdk=%d env=%zu tls_modules=%zu tls_bytes=%zu images=%zu",
                  config_.abi.c_str(), static_cast<unsigned long long>(config_.page_size),
                  config_.sdk_version, environment_.size(), tls_.module_count(),
                  tls_.static_tls_size(), loader_.image_count());
    diag.detail = detail;
    return diag;
}

std::string BionicRuntime::describe() const {
    std::string out;
    char line[256];
    std::snprintf(line, sizeof(line), "bionic runtime: abi=%s page=%llu sdk=%d\n",
                  config_.abi.c_str(), static_cast<unsigned long long>(config_.page_size),
                  config_.sdk_version);
    out += line;
    std::snprintf(line, sizeof(line), "  environment variables: %zu\n", environment_.size());
    out += line;
    std::snprintf(line, sizeof(line), "  TLS modules: %zu (%zu static bytes)\n",
                  tls_.module_count(), tls_.static_tls_size());
    out += line;
    std::snprintf(line, sizeof(line), "  loaded images: %zu\n", loader_.image_count());
    out += line;
    std::snprintf(line, sizeof(line), "  allocator: %zu/%zu bytes in use, %zu live allocations\n",
                  allocator_.bytes_in_use(), allocator_.bytes_mapped(),
                  allocator_.allocation_count());
    out += line;
    return out;
}

} // namespace android
} // namespace ps5droid
