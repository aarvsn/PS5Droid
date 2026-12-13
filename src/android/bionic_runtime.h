// PS5Droid - Android Bionic runtime foundation.
//
// This is a re-hosting layer, not a replacement for bionic: it owns the
// process environment, a static TLS module layout, an independent fixed-region
// allocator interface and runtime symbol resolution over the ELF loader. It is
// deliberately separate from the host libc: host thread registers are never
// switched, and no glibc behavior is relabeled as bionic compatibility.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "compat/elf_dynamic.h"

namespace ps5droid {
namespace android {

struct BionicConfig {
    std::string abi = "aarch64";
    uint64_t page_size = 4096;
    int sdk_version = 34;
    std::string library_path;
    std::string runtime_root = "/apex/com.android.runtime";
};

struct BionicAuxvEntry {
    uint64_t type = 0;
    uint64_t value = 0;
};

// Android-compatible environment block (ordered KEY=VALUE pairs).
class GuestEnvironment {
  public:
    bool set(const std::string& key, const std::string& value);
    bool unset(const std::string& key);
    const std::string* get(const std::string& key) const;
    std::vector<std::string> snapshot() const;
    size_t size() const { return vars_.size(); }

  private:
    std::vector<std::pair<std::string, std::string>> vars_;
};

// Static TLS module layout with a DTV-like (module id, offset) index.
struct TlsIndex {
    uint32_t module_id = 0;
    uint64_t offset = 0;
};

struct TlsModule {
    uint32_t module_id = 0;
    std::string name;
    size_t size = 0;
    size_t align = 1;
    uint64_t static_offset = 0;
    std::vector<uint8_t> init_image;
};

class BionicTls {
  public:
    bool register_module(const std::string& name, size_t size, size_t align,
                         const std::vector<uint8_t>& init_image, uint32_t* module_id,
                         std::string* error);
    bool set_static_offset(uint32_t module_id, uint64_t offset, std::string* error);
    const TlsModule* module(uint32_t module_id) const;
    size_t module_count() const { return modules_.size(); }
    size_t static_tls_size() const { return static_tls_size_; }

    std::vector<uint8_t> create_thread_block() const;
    uint8_t* get_addr(std::vector<uint8_t>& block, const TlsIndex& index) const;

  private:
    std::vector<TlsModule> modules_;
    size_t static_tls_size_ = 0;
    uint32_t next_module_id_ = 1;
};

// Independent allocator over one fixed region. It is an Android memory-interface
// foundation (zeroed allocation, alignment, realloc), not bionic's scudo or
// jemalloc: there is no per-thread cache and no page-level release.
class BionicAllocator {
  public:
    explicit BionicAllocator(size_t region_size = 1u << 20, size_t alignment = 16);
    ~BionicAllocator();
    BionicAllocator(const BionicAllocator&) = delete;
    BionicAllocator& operator=(const BionicAllocator&) = delete;

    void* alloc(size_t size);
    void* realloc(void* ptr, size_t size);
    void free(void* ptr);

    size_t bytes_in_use() const { return bytes_in_use_; }
    size_t bytes_mapped() const { return region_size_; }
    size_t peak_bytes_in_use() const { return peak_bytes_in_use_; }
    size_t allocation_count() const { return allocation_count_; }
    size_t alignment() const { return alignment_; }
    bool owns(const void* ptr) const;

  private:
    struct Block {
        size_t offset = 0;
        size_t size = 0;
        bool free = true;
    };

    int find_block(const void* ptr) const;
    void insert_free_block(size_t offset, size_t size);
    void coalesce();
    size_t align_size(size_t size) const;

    std::vector<uint8_t> region_;
    size_t region_size_ = 0;
    size_t alignment_ = 16;
    std::vector<Block> blocks_;
    size_t bump_ = 0;
    size_t bytes_in_use_ = 0;
    size_t peak_bytes_in_use_ = 0;
    size_t allocation_count_ = 0;
};

struct BionicDiagnostics {
    bool initialized = false;
    std::string abi;
    uint64_t page_size = 0;
    int sdk_version = 0;
    size_t environment_variables = 0;
    size_t tls_modules = 0;
    size_t static_tls_size = 0;
    size_t loaded_images = 0;
    size_t allocator_in_use = 0;
    std::string detail;
};

class BionicRuntime {
  public:
    explicit BionicRuntime(BionicConfig config = {}, compat::DynamicLoader::FileReader reader =
                                                         compat::DynamicLoader::default_reader());
    ~BionicRuntime() = default;
    BionicRuntime(const BionicRuntime&) = delete;
    BionicRuntime& operator=(const BionicRuntime&) = delete;

    bool initialize(std::string* error);
    bool initialized() const { return initialized_; }
    const BionicConfig& config() const { return config_; }

    GuestEnvironment& environment() { return environment_; }
    const GuestEnvironment& environment() const { return environment_; }
    BionicTls& tls() { return tls_; }
    const BionicTls& tls() const { return tls_; }
    BionicAllocator& allocator() { return allocator_; }
    const BionicAllocator& allocator() const { return allocator_; }
    compat::DynamicLoader& loader() { return loader_; }
    const compat::DynamicLoader& loader() const { return loader_; }

    // Runtime symbol resolution: explicit runtime hooks win over ELF images.
    bool register_symbol(const std::string& name, uint64_t address);
    compat::LoadedSymbol resolve(const std::string& name) const;

    bool load_library(const std::string& path, std::string* error);
    bool unload_library(const std::string& path, std::string* error);

    // Linux/Bionic-style auxiliary vector for the emulated process.
    std::vector<BionicAuxvEntry> initial_auxv() const;

    BionicDiagnostics diagnostics() const;
    std::string describe() const;
    const std::string& last_error() const { return last_error_; }

  private:
    bool sync_tls_modules(std::string* error);

    BionicConfig config_;
    GuestEnvironment environment_;
    BionicTls tls_;
    BionicAllocator allocator_;
    compat::DynamicLoader loader_;
    std::map<std::string, uint64_t> hooks_;
    bool initialized_ = false;
    std::string last_error_;
};

} // namespace android
} // namespace ps5droid
