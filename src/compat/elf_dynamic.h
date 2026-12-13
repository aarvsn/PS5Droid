// PS5Droid - ELF64 dynamic linking foundation.
//
// This module parses and loads dynamically linked ELF64 images (AArch64 and
// x86_64), resolves DT_NEEDED dependency graphs, resolves dynamic symbols and
// applies RELA/REL/RELR relocations against host mappings.
//
// SCOPE: it is a deterministic, bounds-checked loader used to validate the
// runtime infrastructure on the host. It is NOT Android's bionic linker: it
// implements no namespaces, no symbol versioning, no ELF TLS descriptors and
// no ifunc execution (IRELATIVE reports an explicit error). See
// docs/elf-loader.md for the exact supported set.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ps5droid {
namespace compat {

enum ElfMachine : uint16_t {
    kElfMachineNone = 0,
    kElfMachineX86_64 = 62,
    kElfMachineAArch64 = 183,
};

enum ElfType : uint16_t {
    kElfTypeNone = 0,
    kElfTypeExec = 2,
    kElfTypeDyn = 3,
};

struct ElfSegment {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t offset = 0;
    uint64_t vaddr = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint64_t align = 0;
};

struct ElfSymbol {
    std::string name;
    uint8_t info = 0;
    uint8_t other = 0;
    uint16_t shndx = 0;
    uint64_t value = 0;
    uint64_t size = 0;

    bool defined() const { return shndx != 0; }
    uint8_t bind() const { return static_cast<uint8_t>(info >> 4); }
    uint8_t type() const { return static_cast<uint8_t>(info & 0x0f); }
    bool is_weak() const { return bind() == 2; }
};

// ELF symbol binding/type values used by the loader.
enum ElfSymbolBind : uint8_t {
    kStbLocal = 0,
    kStbGlobal = 1,
    kStbWeak = 2,
};
enum ElfSymbolType : uint8_t {
    kSttNotype = 0,
    kSttObject = 1,
    kSttFunc = 2,
    kSttSection = 3,
    kSttFile = 4,
    kSttTls = 6,
};

struct ElfRelocation {
    uint64_t offset = 0; // virtual address inside the image
    uint32_t type = 0;
    uint32_t symbol = 0; // index into the dynamic symbol table (0 = none)
    int64_t addend = 0;
    bool has_addend = false;
    bool from_relr = false;
};

struct ElfDynamicEntry {
    int64_t tag = 0;
    uint64_t value = 0;
};

struct ElfTlsInfo {
    bool present = false;
    uint64_t vaddr = 0;
    uint64_t file_offset = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint64_t align = 1;
};

class ElfFile {
  public:
    ElfFile() = default;

    // Parses and validates an ELF64 image. Returns false and fills *error
    // with a precise diagnostic on any malformed input.
    static bool parse(std::vector<uint8_t> bytes, ElfFile* out, std::string* error);

    const std::vector<uint8_t>& bytes() const { return bytes_; }
    uint16_t machine() const { return machine_; }
    uint16_t type() const { return type_; }
    uint64_t entry() const { return entry_; }
    uint64_t min_vaddr() const { return min_vaddr_; }
    uint64_t max_vaddr() const { return max_vaddr_; }
    uint64_t phdr_vaddr() const { return phdr_vaddr_; }
    uint16_t phnum() const { return phnum_; }
    bool has_dynamic() const { return has_dynamic_; }

    const std::vector<ElfSegment>& segments() const { return segments_; }
    const std::vector<ElfDynamicEntry>& dynamic() const { return dynamic_; }
    const std::vector<ElfSymbol>& symbols() const { return symbols_; }
    const std::vector<ElfRelocation>& relocations() const { return relocations_; }
    const std::vector<std::string>& needed() const { return needed_; }
    const std::vector<std::string>& runpaths() const { return runpaths_; }
    const std::string& soname() const { return soname_; }
    const ElfTlsInfo& tls() const { return tls_; }
    const std::string& interp() const { return interp_; }

    // Returns the first defined dynamic symbol with this name, or nullptr.
    const ElfSymbol* find_symbol(const std::string& name) const;
    // Returns the dynamic symbol at index, or nullptr.
    const ElfSymbol* symbol_at(uint32_t index) const;

    // Translates an image virtual address to a file offset.
    bool vaddr_to_offset(uint64_t vaddr, uint64_t* offset) const;

  private:
    std::vector<uint8_t> bytes_;
    uint16_t machine_ = 0;
    uint16_t type_ = 0;
    uint64_t entry_ = 0;
    uint64_t min_vaddr_ = 0;
    uint64_t max_vaddr_ = 0;
    uint64_t phdr_vaddr_ = 0;
    uint16_t phnum_ = 0;
    bool has_dynamic_ = false;
    std::vector<ElfSegment> segments_;
    std::vector<ElfDynamicEntry> dynamic_;
    std::vector<ElfSymbol> symbols_;
    std::vector<ElfRelocation> relocations_;
    std::vector<std::string> needed_;
    std::vector<std::string> runpaths_;
    std::string soname_;
    std::string interp_;
    ElfTlsInfo tls_;
};

// A loaded image: parsed file, host mapping and dynamic-linking state.
struct ElfImage {
    std::string path; // path used to load the image
    std::string name; // soname when present, otherwise the path
    std::shared_ptr<ElfFile> file;
    uint8_t* mapping = nullptr;
    size_t mapping_size = 0;
    uint64_t load_bias = 0;
    uint64_t min_vaddr = 0;
    uint64_t max_vaddr = 0;
    int refcount = 0;
    uint32_t tls_module_id = 0;
    uint64_t tls_offset = 0;
    std::vector<uint8_t> tls_init;
    std::vector<std::string> deps;
    bool relocated = false;
};

struct LoadedSymbol {
    std::string name;
    uint64_t address = 0;
    const ElfImage* image = nullptr;
    bool is_tls = false;
    uint32_t tls_module_id = 0;
    uint64_t tls_offset = 0;
    bool found = false;
};

// Relocation type numbers implemented by the loader.
constexpr uint32_t kRaarch64None = 0;
constexpr uint32_t kRaarch64Abs64 = 257;
constexpr uint32_t kRaarch64Abs32 = 258;
constexpr uint32_t kRaarch64Copy = 1024;
constexpr uint32_t kRaarch64GlobDat = 1025;
constexpr uint32_t kRaarch64JumpSlot = 1026;
constexpr uint32_t kRaarch64Relative = 1027;
constexpr uint32_t kRaarch64TlsDtpmod64 = 1028;
constexpr uint32_t kRaarch64TlsDtpoff64 = 1029;
constexpr uint32_t kRaarch64TlsTprel64 = 1030;
constexpr uint32_t kRaarch64Irelative = 1032;

constexpr uint32_t kRx86None = 0;
constexpr uint32_t kRx8664 = 1;
constexpr uint32_t kRx86Copy = 5;
constexpr uint32_t kRx86GlobDat = 6;
constexpr uint32_t kRx86JumpSlot = 7;
constexpr uint32_t kRx86Relative = 8;
constexpr uint32_t kRx8632 = 10;
constexpr uint32_t kRx8632s = 11;
constexpr uint32_t kRx86TlsDtpmod64 = 16;
constexpr uint32_t kRx86TlsDtpoff64 = 17;
constexpr uint32_t kRx86TlsTprel64 = 18;
constexpr uint32_t kRx86Irelative = 37;

class DynamicLoader {
  public:
    using FileReader = std::function<bool(const std::string& path, std::vector<uint8_t>* out)>;

    explicit DynamicLoader(FileReader reader);
    ~DynamicLoader();
    DynamicLoader(const DynamicLoader&) = delete;
    DynamicLoader& operator=(const DynamicLoader&) = delete;

    // Default reader over the host filesystem (256 MiB ceiling).
    static FileReader default_reader();

    void add_search_path(const std::string& path);
    const std::vector<std::string>& search_paths() const { return search_paths_; }

    // dlopen: loads the image and its DT_NEEDED closure. Refcounts the root.
    bool load(const std::string& path, std::string* error);
    // dlclose: releases one reference; unloads when the count reaches zero.
    bool unload(const std::string& path, std::string* error);

    // dlsym over the global scope (load order).
    LoadedSymbol lookup(const std::string& name) const;
    // dlsym for a specific image and its dependency closure.
    LoadedSymbol lookup_in(const std::string& image, const std::string& name) const;

    // TLS support: a per-thread block over the static TLS layout.
    size_t static_tls_size() const { return static_tls_size_; }
    std::vector<uint8_t> create_tls_block() const;
    // Returns nullptr for an unknown module or an out-of-range offset.
    uint8_t* tls_get_addr(std::vector<uint8_t>& block, uint32_t module_id, uint64_t offset) const;

    const std::vector<std::shared_ptr<ElfImage>>& images() const { return images_; }
    size_t image_count() const { return images_.size(); }
    const std::string& last_error() const { return last_error_; }
    std::string describe() const;

  private:
    bool load_root(const std::string& path, std::string* error);
    std::shared_ptr<ElfImage> load_recursive(const std::string& requested,
                                             const std::string& parent_path,
                                             std::vector<std::string>* stack, std::string* error);
    std::shared_ptr<ElfImage> find_loaded(const std::string& name_or_path) const;
    std::string resolve_dependency(const std::string& needed, const std::string& parent_path) const;
    bool map_image(ElfImage* image, std::string* error);
    bool relocate_image(ElfImage* image, std::string* error);
    bool resolve_symbol(const ElfImage* from, const ElfSymbol& symbol, uint64_t* address,
                        const ElfImage** defining, std::string* error) const;
    const ElfImage* find_definition(const std::string& name) const;
    void assign_tls(ElfImage* image);
    void release_image(const std::shared_ptr<ElfImage>& image);
    void unmap_image(ElfImage* image);

    FileReader reader_;
    std::vector<std::string> search_paths_;
    std::vector<std::shared_ptr<ElfImage>> images_;
    size_t static_tls_size_ = 0;
    uint32_t next_tls_module_id_ = 1;
    std::string last_error_;
};

} // namespace compat
} // namespace ps5droid
