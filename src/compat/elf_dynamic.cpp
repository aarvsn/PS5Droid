// PS5Droid - ELF64 dynamic linking foundation (implementation).
#include "compat/elf_dynamic.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <utility>

#include "platform/platform.h"

namespace ps5droid {
namespace compat {

namespace {

constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtDynamic = 2;
constexpr uint32_t kPtInterp = 3;
constexpr uint32_t kPtTls = 7;
constexpr uint32_t kShtNobits = 8;

constexpr int64_t kDtNull = 0;
constexpr int64_t kDtNeeded = 1;
constexpr int64_t kDtPltrelsz = 2;
constexpr int64_t kDtHash = 4;
constexpr int64_t kDtStrtab = 5;
constexpr int64_t kDtSymtab = 6;
constexpr int64_t kDtRela = 7;
constexpr int64_t kDtRelasz = 8;
constexpr int64_t kDtRelaent = 9;
constexpr int64_t kDtStrsz = 10;
constexpr int64_t kDtSyment = 11;
constexpr int64_t kDtSoname = 14;
constexpr int64_t kDtRpath = 15;
constexpr int64_t kDtRel = 17;
constexpr int64_t kDtRelsz = 18;
constexpr int64_t kDtRelent = 19;
constexpr int64_t kDtPltrel = 20;
constexpr int64_t kDtJmprel = 23;
constexpr int64_t kDtRunpath = 29;
constexpr int64_t kDtRelrsz = 35;
constexpr int64_t kDtRelr = 36;
constexpr int64_t kDtRelrent = 37;

constexpr uint64_t kMaxImageSize = 256ull * 1024 * 1024;
constexpr size_t kMaxPhnum = 4096;
constexpr size_t kMaxSymbols = 1u << 20;
constexpr size_t kMaxRelocations = 1u << 20;
constexpr uint64_t kMaxStringTable = 64ull * 1024 * 1024;
constexpr size_t kMaxDynamicEntries = 8192;
constexpr uint64_t kMaxCopySize = 1024 * 1024;

struct Ehdr {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct Phdr {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
};

struct Shdr {
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t addr;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t addralign;
    uint64_t entsize;
};

struct RawSym {
    uint32_t name;
    uint8_t info;
    uint8_t other;
    uint16_t shndx;
    uint64_t value;
    uint64_t size;
};

struct RawRela {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
};

struct RawRel {
    uint64_t offset;
    uint64_t info;
};

bool power_of_two(uint64_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

uint64_t align_up(uint64_t value, uint64_t align) {
    if (align <= 1)
        return value;
    return (value + align - 1) & ~(align - 1);
}

uint64_t align_down(uint64_t value, uint64_t align) {
    if (align <= 1)
        return value;
    return value & ~(align - 1);
}

template <typename T>
bool read_at(const std::vector<uint8_t>& bytes, uint64_t offset, T* out) {
    if (offset > bytes.size() || bytes.size() - offset < sizeof(T))
        return false;
    std::memcpy(out, bytes.data() + offset, sizeof(T));
    return true;
}

size_t bounded_strlen(const char* str, size_t max_len) {
    size_t len = 0;
    while (len < max_len && str[len] != '\0')
        ++len;
    return len;
}

uint64_t read_u64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void write_u64(uint8_t* p, uint64_t v) {
    std::memcpy(p, &v, sizeof(v));
}

std::string dir_name(const std::string& path) {
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos)
        return ".";
    if (slash == 0)
        return "/";
    return path.substr(0, slash);
}

bool lookup_dynamic(const std::vector<ElfDynamicEntry>& entries, int64_t tag, uint64_t* value) {
    for (const auto& e : entries) {
        if (e.tag == tag) {
            if (value)
                *value = e.value;
            return true;
        }
    }
    return false;
}

} // namespace

bool ElfFile::vaddr_to_offset(uint64_t vaddr, uint64_t* offset) const {
    if (!offset)
        return false;
    for (const auto& seg : segments_) {
        if (seg.type != kPtLoad)
            continue;
        if (vaddr >= seg.vaddr && vaddr < seg.vaddr + seg.filesz) {
            *offset = seg.offset + (vaddr - seg.vaddr);
            return true;
        }
    }
    return false;
}

const ElfSymbol* ElfFile::symbol_at(uint32_t index) const {
    if (index >= symbols_.size())
        return nullptr;
    return &symbols_[index];
}

const ElfSymbol* ElfFile::find_symbol(const std::string& name) const {
    for (const auto& sym : symbols_) {
        if (sym.defined() && sym.name == name)
            return &sym;
    }
    return nullptr;
}

bool ElfFile::parse(std::vector<uint8_t> bytes, ElfFile* out, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (!out)
        return fail("null ElfFile output");
    if (bytes.size() < sizeof(Ehdr))
        return fail("file smaller than the ELF64 header");
    if (bytes.size() > kMaxImageSize)
        return fail("image exceeds the 256 MiB loader ceiling");

    Ehdr eh{};
    std::memcpy(&eh, bytes.data(), sizeof(eh));
    if (eh.ident[0] != 0x7f || eh.ident[1] != 'E' || eh.ident[2] != 'L' || eh.ident[3] != 'F')
        return fail("invalid ELF magic");
    if (eh.ident[4] != 2)
        return fail("not an ELF64 image");
    if (eh.ident[5] != 1)
        return fail("only little-endian ELF images are supported");
    if (eh.ident[6] != 1)
        return fail("unsupported ELF ident version");
    if (eh.version != 1)
        return fail("unsupported ELF header version");
    if (eh.type != kElfTypeExec && eh.type != kElfTypeDyn)
        return fail("only ET_EXEC and ET_DYN images are supported");
    if (eh.machine != kElfMachineX86_64 && eh.machine != kElfMachineAArch64)
        return fail("unsupported ELF machine (need x86_64 or AArch64)");
    if (eh.ehsize != sizeof(Ehdr))
        return fail("unexpected ELF header size");
    if (eh.phnum == 0)
        return fail("image has no program headers");
    if (eh.phnum > kMaxPhnum)
        return fail("program header count exceeds the loader ceiling");
    if (eh.phentsize != sizeof(Phdr))
        return fail("unexpected program header entry size");
    if (eh.phoff > bytes.size() ||
        bytes.size() - eh.phoff < static_cast<uint64_t>(eh.phnum) * sizeof(Phdr))
        return fail("program header table exceeds the file");

    ElfFile result;
    result.bytes_ = std::move(bytes);
    result.machine_ = eh.machine;
    result.type_ = eh.type;
    result.entry_ = eh.entry;
    result.phnum_ = eh.phnum;

    bool have_load = false;
    result.min_vaddr_ = ~0ull;
    result.max_vaddr_ = 0;

    for (uint16_t i = 0; i < eh.phnum; ++i) {
        Phdr ph{};
        std::memcpy(&ph, result.bytes_.data() + eh.phoff + static_cast<uint64_t>(i) * sizeof(Phdr),
                    sizeof(ph));
        if (ph.align != 0 && !power_of_two(ph.align))
            return fail("program header alignment is not a power of two");
        if (ph.type == kPtLoad) {
            if (ph.filesz > ph.memsz)
                return fail("PT_LOAD filesz exceeds memsz");
            if (ph.offset > result.bytes_.size() || result.bytes_.size() - ph.offset < ph.filesz)
                return fail("PT_LOAD segment exceeds the file");
            if (ph.vaddr + ph.memsz < ph.vaddr)
                return fail("PT_LOAD virtual range overflows");
            if (ph.align > 1 && (ph.offset % ph.align) != (ph.vaddr % ph.align))
                return fail("PT_LOAD offset/vaddr are not congruent modulo alignment");
            have_load = true;
            result.min_vaddr_ = std::min(result.min_vaddr_, ph.vaddr);
            result.max_vaddr_ = std::max(result.max_vaddr_, ph.vaddr + ph.memsz);
            if (eh.phoff >= ph.offset && eh.phoff < ph.offset + ph.filesz)
                result.phdr_vaddr_ = ph.vaddr + (eh.phoff - ph.offset);
        } else if (ph.type == kPtDynamic) {
            if (ph.offset > result.bytes_.size() || result.bytes_.size() - ph.offset < ph.filesz)
                return fail("PT_DYNAMIC exceeds the file");
            if (ph.filesz % 16 != 0)
                return fail("PT_DYNAMIC size is not a multiple of 16");
        } else if (ph.type == kPtInterp) {
            if (ph.filesz == 0 || ph.offset > result.bytes_.size() ||
                result.bytes_.size() - ph.offset < ph.filesz)
                return fail("PT_INTERP exceeds the file");
            const char* str = reinterpret_cast<const char*>(result.bytes_.data() + ph.offset);
            size_t len = bounded_strlen(str, static_cast<size_t>(ph.filesz));
            if (len == ph.filesz)
                return fail("PT_INTERP is not NUL terminated");
            result.interp_.assign(str, len);
        } else if (ph.type == kPtTls) {
            if (ph.filesz > ph.memsz)
                return fail("PT_TLS filesz exceeds memsz");
            if (ph.offset > result.bytes_.size() || result.bytes_.size() - ph.offset < ph.filesz)
                return fail("PT_TLS exceeds the file");
            if (ph.align > 1 && !power_of_two(ph.align))
                return fail("PT_TLS alignment is not a power of two");
            result.tls_.present = true;
            result.tls_.vaddr = ph.vaddr;
            result.tls_.file_offset = ph.offset;
            result.tls_.filesz = ph.filesz;
            result.tls_.memsz = ph.memsz;
            result.tls_.align = ph.align ? ph.align : 1;
        }
        result.segments_.push_back(
            ElfSegment{ph.type, ph.flags, ph.offset, ph.vaddr, ph.filesz, ph.memsz, ph.align});
    }
    if (!have_load)
        return fail("image has no PT_LOAD segment");
    if (result.max_vaddr_ <= result.min_vaddr_)
        return fail("empty PT_LOAD virtual range");

    // Section header validation (optional table, but must be well formed).
    if (eh.shnum != 0) {
        if (eh.shentsize != sizeof(Shdr))
            return fail("unexpected section header entry size");
        if (eh.shoff > result.bytes_.size() ||
            result.bytes_.size() - eh.shoff < static_cast<uint64_t>(eh.shnum) * sizeof(Shdr))
            return fail("section header table exceeds the file");
        if (eh.shstrndx >= eh.shnum)
            return fail("section name string table index is out of range");
        Shdr shstr{};
        std::memcpy(&shstr,
                    result.bytes_.data() + eh.shoff +
                        static_cast<uint64_t>(eh.shstrndx) * sizeof(Shdr),
                    sizeof(shstr));
        if (shstr.offset > result.bytes_.size() || result.bytes_.size() - shstr.offset < shstr.size)
            return fail("section name string table exceeds the file");
        for (uint16_t i = 0; i < eh.shnum; ++i) {
            Shdr sh{};
            std::memcpy(&sh,
                        result.bytes_.data() + eh.shoff + static_cast<uint64_t>(i) * sizeof(Shdr),
                        sizeof(sh));
            if (sh.addralign != 0 && !power_of_two(sh.addralign))
                return fail("section alignment is not a power of two");
            if (sh.type != kShtNobits &&
                (sh.offset > result.bytes_.size() || result.bytes_.size() - sh.offset < sh.size))
                return fail("section exceeds the file");
            if (sh.name >= shstr.size)
                return fail("section name offset exceeds the name table");
        }
    }

    // Dynamic section.
    bool have_dynamic_segment = false;
    for (const auto& seg : result.segments_) {
        if (seg.type == kPtDynamic) {
            have_dynamic_segment = true;
            size_t count = static_cast<size_t>(seg.filesz / 16);
            if (count > kMaxDynamicEntries)
                return fail("dynamic entry count exceeds the loader ceiling");
            bool terminated = false;
            for (size_t i = 0; i < count; ++i) {
                ElfDynamicEntry entry{};
                std::memcpy(&entry, result.bytes_.data() + seg.offset + i * 16, sizeof(entry));
                if (entry.tag == kDtNull) {
                    terminated = true;
                    break;
                }
                result.dynamic_.push_back(entry);
            }
            if (!terminated)
                return fail("dynamic section is not terminated by DT_NULL");
            break;
        }
    }
    result.has_dynamic_ = have_dynamic_segment;
    if (!have_dynamic_segment) {
        *out = std::move(result);
        return true;
    }

    uint64_t strtab_vaddr = 0, strsz = 0, symtab_vaddr = 0, syment = 0;
    if (!lookup_dynamic(result.dynamic_, kDtStrtab, &strtab_vaddr) ||
        !lookup_dynamic(result.dynamic_, kDtStrsz, &strsz) ||
        !lookup_dynamic(result.dynamic_, kDtSymtab, &symtab_vaddr) ||
        !lookup_dynamic(result.dynamic_, kDtSyment, &syment))
        return fail("dynamic section is missing DT_STRTAB/DT_STRSZ/DT_SYMTAB/DT_SYMENT");
    if (syment != sizeof(RawSym))
        return fail("DT_SYMENT is not 24");
    if (strsz > kMaxStringTable)
        return fail("dynamic string table exceeds the loader ceiling");
    uint64_t strtab_off = 0, symtab_off = 0;
    if (!result.vaddr_to_offset(strtab_vaddr, &strtab_off))
        return fail("DT_STRTAB is not inside a PT_LOAD segment");
    if (!result.vaddr_to_offset(symtab_vaddr, &symtab_off))
        return fail("DT_SYMTAB is not inside a PT_LOAD segment");
    if (strtab_off > result.bytes_.size() || result.bytes_.size() - strtab_off < strsz)
        return fail("dynamic string table exceeds the file");
    const char* strtab = reinterpret_cast<const char*>(result.bytes_.data() + strtab_off);

    auto read_string = [&](uint64_t offset, std::string* value) -> bool {
        if (offset >= strsz)
            return false;
        size_t len = bounded_strlen(strtab + offset, static_cast<size_t>(strsz - offset));
        if (len == strsz - offset)
            return false;
        value->assign(strtab + offset, len);
        return true;
    };

    size_t symbol_count = 0;
    uint64_t hash_vaddr = 0, gnu_hash_vaddr = 0;
    bool have_hash = lookup_dynamic(result.dynamic_, kDtHash, &hash_vaddr);
    // DT_GNU_HASH is 0x6ffffef5.
    bool have_gnu_hash = lookup_dynamic(result.dynamic_, 0x6ffffef5, &gnu_hash_vaddr);
    if (have_hash) {
        uint64_t hash_off = 0;
        if (!result.vaddr_to_offset(hash_vaddr, &hash_off))
            return fail("DT_HASH is not inside a PT_LOAD segment");
        if (hash_off > result.bytes_.size() || result.bytes_.size() - hash_off < 8)
            return fail("DT_HASH header exceeds the file");
        uint32_t nbucket = 0, nchain = 0;
        std::memcpy(&nbucket, result.bytes_.data() + hash_off, 4);
        std::memcpy(&nchain, result.bytes_.data() + hash_off + 4, 4);
        uint64_t need = 8ull + (static_cast<uint64_t>(nbucket) + nchain) * 4ull;
        if (hash_off + need > result.bytes_.size())
            return fail("DT_HASH table exceeds the file");
        symbol_count = nchain;
    } else if (have_gnu_hash) {
        uint64_t gh_off = 0;
        if (!result.vaddr_to_offset(gnu_hash_vaddr, &gh_off))
            return fail("DT_GNU_HASH is not inside a PT_LOAD segment");
        if (gh_off > result.bytes_.size() || result.bytes_.size() - gh_off < 16)
            return fail("DT_GNU_HASH header exceeds the file");
        uint32_t nbuckets = 0, symoffset = 0, bloom_size = 0, bloom_shift = 0;
        std::memcpy(&nbuckets, result.bytes_.data() + gh_off, 4);
        std::memcpy(&symoffset, result.bytes_.data() + gh_off + 4, 4);
        std::memcpy(&bloom_size, result.bytes_.data() + gh_off + 8, 4);
        std::memcpy(&bloom_shift, result.bytes_.data() + gh_off + 12, 4);
        (void)bloom_shift;
        uint64_t bloom_bytes = static_cast<uint64_t>(bloom_size) * 8ull;
        uint64_t buckets_off = gh_off + 16 + bloom_bytes;
        uint64_t chains_off = buckets_off + static_cast<uint64_t>(nbuckets) * 4ull;
        if (buckets_off > result.bytes_.size() || chains_off > result.bytes_.size())
            return fail("DT_GNU_HASH tables exceed the file");
        uint32_t max_index = 0;
        for (uint32_t b = 0; b < nbuckets; ++b) {
            uint32_t bucket = 0;
            std::memcpy(&bucket, result.bytes_.data() + buckets_off + static_cast<uint64_t>(b) * 4,
                        4);
            if (bucket == 0)
                continue;
            if (bucket < symoffset)
                return fail("DT_GNU_HASH bucket precedes symoffset");
            uint64_t chain = chains_off + (static_cast<uint64_t>(bucket) - symoffset) * 4ull;
            uint32_t index = bucket;
            while (true) {
                if (chain + 4 > result.bytes_.size() || index >= kMaxSymbols)
                    return fail("DT_GNU_HASH chain exceeds the file");
                uint32_t value = 0;
                std::memcpy(&value, result.bytes_.data() + chain, 4);
                max_index = std::max(max_index, index);
                if ((value & 1u) != 0)
                    break;
                chain += 4;
                ++index;
            }
        }
        symbol_count = max_index + 1;
    } else if (symtab_off < strtab_off) {
        symbol_count = static_cast<size_t>((strtab_off - symtab_off) / sizeof(RawSym));
    } else {
        symbol_count = 1;
    }
    if (symbol_count == 0 || symbol_count > kMaxSymbols)
        return fail("dynamic symbol count is outside the loader limits");
    if (symtab_off > result.bytes_.size() ||
        result.bytes_.size() - symtab_off < symbol_count * sizeof(RawSym))
        return fail("dynamic symbol table exceeds the file");

    result.symbols_.reserve(symbol_count);
    for (size_t i = 0; i < symbol_count; ++i) {
        RawSym raw{};
        std::memcpy(&raw, result.bytes_.data() + symtab_off + i * sizeof(RawSym), sizeof(raw));
        ElfSymbol sym;
        sym.info = raw.info;
        sym.other = raw.other;
        sym.shndx = raw.shndx;
        sym.value = raw.value;
        sym.size = raw.size;
        if (!read_string(raw.name, &sym.name))
            return fail("dynamic symbol name exceeds the string table");
        result.symbols_.push_back(std::move(sym));
    }

    for (const auto& entry : result.dynamic_) {
        if (entry.tag == kDtNeeded) {
            std::string name;
            if (!read_string(entry.value, &name))
                return fail("DT_NEEDED name exceeds the string table");
            result.needed_.push_back(std::move(name));
        } else if (entry.tag == kDtSoname) {
            if (!read_string(entry.value, &result.soname_))
                return fail("DT_SONAME exceeds the string table");
        } else if (entry.tag == kDtRpath || entry.tag == kDtRunpath) {
            std::string paths;
            if (!read_string(entry.value, &paths))
                return fail("DT_RPATH/DT_RUNPATH exceeds the string table");
            size_t start = 0;
            while (start <= paths.size()) {
                size_t colon = paths.find(':', start);
                std::string part = paths.substr(
                    start, colon == std::string::npos ? std::string::npos : colon - start);
                if (!part.empty())
                    result.runpaths_.push_back(part);
                if (colon == std::string::npos)
                    break;
                start = colon + 1;
            }
        }
    }

    auto append_rela = [&](uint64_t vaddr, uint64_t size, uint64_t ent, bool has_addend,
                           std::string* err) -> bool {
        if (size == 0)
            return true;
        if (ent != (has_addend ? sizeof(RawRela) : sizeof(RawRel)))
            return false;
        if (size % ent != 0)
            return false;
        uint64_t off = 0;
        if (!result.vaddr_to_offset(vaddr, &off))
            return false;
        uint64_t count = size / ent;
        if (count > kMaxRelocations || off > result.bytes_.size() ||
            result.bytes_.size() - off < size)
            return false;
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t entry_off = off + i * ent;
            ElfRelocation rel;
            uint64_t info = 0;
            if (has_addend) {
                RawRela raw{};
                std::memcpy(&raw, result.bytes_.data() + entry_off, sizeof(raw));
                rel.offset = raw.offset;
                info = raw.info;
                rel.addend = raw.addend;
                rel.has_addend = true;
            } else {
                RawRel raw{};
                std::memcpy(&raw, result.bytes_.data() + entry_off, sizeof(raw));
                rel.offset = raw.offset;
                info = raw.info;
                rel.has_addend = false;
            }
            rel.type = static_cast<uint32_t>(info & 0xffffffffu);
            rel.symbol = static_cast<uint32_t>(info >> 32);
            if (rel.symbol >= result.symbols_.size())
                return false;
            if (rel.offset < result.min_vaddr_ || rel.offset >= result.max_vaddr_)
                return false;
            result.relocations_.push_back(rel);
        }
        (void)err;
        return true;
    };

    uint64_t v = 0;
    if (lookup_dynamic(result.dynamic_, kDtRela, &v)) {
        uint64_t size = 0, ent = sizeof(RawRela);
        lookup_dynamic(result.dynamic_, kDtRelasz, &size);
        lookup_dynamic(result.dynamic_, kDtRelaent, &ent);
        if (!append_rela(v, size, ent, true, error))
            return fail("malformed DT_RELA table");
    }
    if (lookup_dynamic(result.dynamic_, kDtRel, &v)) {
        uint64_t size = 0, ent = sizeof(RawRel);
        lookup_dynamic(result.dynamic_, kDtRelsz, &size);
        lookup_dynamic(result.dynamic_, kDtRelent, &ent);
        if (!append_rela(v, size, ent, false, error))
            return fail("malformed DT_REL table");
    }
    if (lookup_dynamic(result.dynamic_, kDtJmprel, &v)) {
        uint64_t size = 0, pltrel = 7;
        lookup_dynamic(result.dynamic_, kDtPltrelsz, &size);
        lookup_dynamic(result.dynamic_, kDtPltrel, &pltrel);
        if (!append_rela(v, size, pltrel == 17 ? sizeof(RawRel) : sizeof(RawRela), pltrel != 17,
                         error))
            return fail("malformed DT_JMPREL table");
    }
    if (lookup_dynamic(result.dynamic_, kDtRelr, &v)) {
        uint64_t size = 0, ent = 8;
        lookup_dynamic(result.dynamic_, kDtRelrsz, &size);
        lookup_dynamic(result.dynamic_, kDtRelrent, &ent);
        if (size != 0) {
            if (ent != 8 || size % 8 != 0)
                return fail("malformed DT_RELR entry size");
            uint64_t off = 0;
            if (!result.vaddr_to_offset(v, &off))
                return fail("DT_RELR is not inside a PT_LOAD segment");
            if (off > result.bytes_.size() || result.bytes_.size() - off < size)
                return fail("DT_RELR table exceeds the file");
            uint64_t where = 0;
            uint64_t count = size / 8;
            if (count > kMaxRelocations)
                return fail("DT_RELR count exceeds the loader ceiling");
            uint32_t rel_type =
                result.machine_ == kElfMachineAArch64 ? kRaarch64Relative : kRx86Relative;
            for (uint64_t i = 0; i < count; ++i) {
                uint64_t entry = read_u64(result.bytes_.data() + off + i * 8);
                if ((entry & 1) == 0) {
                    where = entry;
                    ElfRelocation rel;
                    rel.offset = where;
                    rel.type = rel_type;
                    rel.addend = static_cast<int64_t>(where);
                    rel.has_addend = true;
                    rel.from_relr = true;
                    if (rel.offset < result.min_vaddr_ || rel.offset >= result.max_vaddr_)
                        return fail("DT_RELR relocation outside the image");
                    result.relocations_.push_back(rel);
                    where += 8;
                } else {
                    for (unsigned bit = 1; bit < 64; ++bit) {
                        if ((entry & (1ull << bit)) != 0) {
                            uint64_t target = where + (bit - 1) * 8;
                            ElfRelocation rel;
                            rel.offset = target;
                            rel.type = rel_type;
                            rel.addend = static_cast<int64_t>(target);
                            rel.has_addend = true;
                            rel.from_relr = true;
                            if (rel.offset < result.min_vaddr_ || rel.offset >= result.max_vaddr_)
                                return fail("DT_RELR relocation outside the image");
                            result.relocations_.push_back(rel);
                        }
                    }
                    where += 63 * 8;
                }
            }
        }
    }

    *out = std::move(result);
    return true;
}

// ---------------------------------------------------------------------------
// DynamicLoader
// ---------------------------------------------------------------------------

DynamicLoader::DynamicLoader(FileReader reader) : reader_(std::move(reader)) {}

DynamicLoader::~DynamicLoader() {
    for (auto& image : images_)
        unmap_image(image.get());
    images_.clear();
}

DynamicLoader::FileReader DynamicLoader::default_reader() {
    return [](const std::string& path, std::vector<uint8_t>* out) -> bool {
        FILE* fp = std::fopen(path.c_str(), "rb");
        if (!fp)
            return false;
        if (std::fseek(fp, 0, SEEK_END) != 0) {
            std::fclose(fp);
            return false;
        }
        long size = std::ftell(fp);
        if (size <= 0 || static_cast<uint64_t>(size) > kMaxImageSize) {
            std::fclose(fp);
            return false;
        }
        if (std::fseek(fp, 0, SEEK_SET) != 0) {
            std::fclose(fp);
            return false;
        }
        out->resize(static_cast<size_t>(size));
        size_t got = std::fread(out->data(), 1, out->size(), fp);
        std::fclose(fp);
        return got == out->size();
    };
}

void DynamicLoader::add_search_path(const std::string& path) {
    if (path.empty())
        return;
    if (std::find(search_paths_.begin(), search_paths_.end(), path) == search_paths_.end())
        search_paths_.push_back(path);
}

std::shared_ptr<ElfImage> DynamicLoader::find_loaded(const std::string& name_or_path) const {
    for (const auto& image : images_) {
        if (image->path == name_or_path || image->name == name_or_path)
            return image;
        if (!image->file->soname().empty() && image->file->soname() == name_or_path)
            return image;
    }
    return nullptr;
}

std::string DynamicLoader::resolve_dependency(const std::string& needed,
                                              const std::string& parent_path) const {
    if (needed.empty())
        return {};
    if (needed.find('/') != std::string::npos) {
        std::vector<uint8_t> probe;
        return reader_(needed, &probe) ? needed : std::string{};
    }
    std::vector<std::string> candidates;
    if (!parent_path.empty()) {
        std::string dir = dir_name(parent_path);
        candidates.push_back(dir == "/" ? "/" + needed : dir + "/" + needed);
    }
    for (const auto& path : search_paths_)
        candidates.push_back(path == "/" ? "/" + needed : path + "/" + needed);
    candidates.push_back(needed);
    for (const auto& candidate : candidates) {
        std::vector<uint8_t> probe;
        if (reader_(candidate, &probe))
            return candidate;
    }
    return {};
}

bool DynamicLoader::map_image(ElfImage* image, std::string* error) {
    const uint64_t page = platform::page_size();
    const uint64_t min_aligned = align_down(image->file->min_vaddr(), page);
    const uint64_t max_aligned = align_up(image->file->max_vaddr(), page);
    if (max_aligned <= min_aligned) {
        *error = "empty mapping span";
        return false;
    }
    uint64_t span = max_aligned - min_aligned;
    if (span > kMaxImageSize) {
        *error = "mapping span exceeds the loader ceiling";
        return false;
    }
    void* base = platform::map_anonymous(static_cast<size_t>(span));
    if (!base) {
        *error = "anonymous mapping failed";
        return false;
    }
    std::memset(base, 0, static_cast<size_t>(span));
    for (const auto& seg : image->file->segments()) {
        if (seg.type != kPtLoad)
            continue;
        if (seg.filesz == 0)
            continue;
        uint64_t dst = seg.vaddr - min_aligned;
        if (dst + seg.filesz > span) {
            platform::unmap(base, static_cast<size_t>(span));
            *error = "PT_LOAD destination exceeds the mapping";
            return false;
        }
        std::memcpy(static_cast<uint8_t*>(base) + dst, image->file->bytes().data() + seg.offset,
                    static_cast<size_t>(seg.filesz));
    }
    image->mapping = static_cast<uint8_t*>(base);
    image->mapping_size = static_cast<size_t>(span);
    image->min_vaddr = min_aligned;
    image->max_vaddr = max_aligned;
    image->load_bias = reinterpret_cast<uint64_t>(base) - min_aligned;
    return true;
}

void DynamicLoader::assign_tls(ElfImage* image) {
    const ElfTlsInfo& tls = image->file->tls();
    if (!tls.present || tls.memsz == 0)
        return;
    uint64_t align = tls.align ? tls.align : 1;
    static_tls_size_ = static_cast<size_t>(align_up(static_tls_size_, align));
    image->tls_module_id = next_tls_module_id_++;
    image->tls_offset = static_tls_size_;
    static_tls_size_ += static_cast<size_t>(tls.memsz);
    image->tls_init.resize(static_cast<size_t>(tls.filesz));
    if (tls.filesz > 0) {
        std::memcpy(image->tls_init.data(), image->file->bytes().data() + tls.file_offset,
                    static_cast<size_t>(tls.filesz));
    }
}

const ElfImage* DynamicLoader::find_definition(const std::string& name) const {
    for (const auto& image : images_) {
        if (image->file->find_symbol(name))
            return image.get();
    }
    return nullptr;
}

bool DynamicLoader::resolve_symbol(const ElfImage* from, const ElfSymbol& symbol, uint64_t* address,
                                   const ElfImage** defining, std::string* error) const {
    *defining = nullptr;
    if (symbol.defined()) {
        *defining = from;
        *address = symbol.type() == kSttTls ? symbol.value : from->load_bias + symbol.value;
        return true;
    }
    const ElfImage* def = find_definition(symbol.name);
    if (!def) {
        if (symbol.is_weak()) {
            *address = 0;
            return true;
        }
        *error = "unresolved symbol '" + symbol.name + "'";
        return false;
    }
    const ElfSymbol* def_sym = def->file->find_symbol(symbol.name);
    if (!def_sym) {
        *error = "internal error resolving '" + symbol.name + "'";
        return false;
    }
    *defining = def;
    *address = def_sym->type() == kSttTls ? def_sym->value : def->load_bias + def_sym->value;
    return true;
}

bool DynamicLoader::relocate_image(ElfImage* image, std::string* error) {
    for (const auto& rel : image->file->relocations()) {
        if (rel.offset < image->file->min_vaddr() || rel.offset + 8 > image->file->max_vaddr()) {
            *error = "relocation offset outside the image";
            return false;
        }
        uint64_t target_addr = image->load_bias + rel.offset;
        if (target_addr < reinterpret_cast<uint64_t>(image->mapping) ||
            target_addr + 8 > reinterpret_cast<uint64_t>(image->mapping) + image->mapping_size) {
            *error = "relocation target outside the mapping";
            return false;
        }
        uint8_t* target = reinterpret_cast<uint8_t*>(target_addr);

        const ElfSymbol* symbol = nullptr;
        const ElfImage* defining = nullptr;
        uint64_t S = 0;
        if (rel.symbol != 0) {
            symbol = image->file->symbol_at(rel.symbol);
            if (!symbol) {
                *error = "relocation references an out-of-range symbol index";
                return false;
            }
            if (!resolve_symbol(image, *symbol, &S, &defining, error))
                return false;
        }

        int64_t A = rel.has_addend ? rel.addend : static_cast<int64_t>(read_u64(target));
        const uint16_t machine = image->file->machine();

        auto copy_from_definition = [&](const ElfSymbol* sym, const ElfImage* def,
                                        uint64_t source) -> bool {
            if (!sym || !def) {
                *error = "COPY relocation without a defining symbol";
                return false;
            }
            const ElfSymbol* def_sym = def->file->find_symbol(sym->name);
            uint64_t size = def_sym ? def_sym->size : sym->size;
            if (size == 0 || size > kMaxCopySize ||
                target_addr + size >
                    reinterpret_cast<uint64_t>(image->mapping) + image->mapping_size ||
                source < reinterpret_cast<uint64_t>(def->mapping) ||
                source + size > reinterpret_cast<uint64_t>(def->mapping) + def->mapping_size) {
                *error = "COPY relocation size or source is invalid";
                return false;
            }
            std::memcpy(target, reinterpret_cast<const void*>(source), static_cast<size_t>(size));
            return true;
        };

        auto unsupported = [&](uint32_t type) {
            char msg[96];
            std::snprintf(msg, sizeof(msg), "unsupported relocation type %u for machine %u", type,
                          machine);
            *error = msg;
            return false;
        };

        if (machine == kElfMachineAArch64) {
            switch (rel.type) {
            case kRaarch64None:
                break;
            case kRaarch64Abs64:
                write_u64(target, S + static_cast<uint64_t>(A));
                break;
            case kRaarch64Abs32: {
                uint32_t value = static_cast<uint32_t>(S + static_cast<uint64_t>(A));
                std::memcpy(target, &value, sizeof(value));
                break;
            }
            case kRaarch64GlobDat:
            case kRaarch64JumpSlot:
                write_u64(target, S);
                break;
            case kRaarch64Relative:
                write_u64(target, image->load_bias + static_cast<uint64_t>(A));
                break;
            case kRaarch64Copy:
                if (!copy_from_definition(symbol, defining, S))
                    return false;
                break;
            case kRaarch64TlsDtpmod64:
                write_u64(target, defining ? defining->tls_module_id : 0);
                break;
            case kRaarch64TlsDtpoff64:
                write_u64(target, defining ? S : 0);
                break;
            case kRaarch64TlsTprel64:
                write_u64(target, defining ? defining->tls_offset + S : 0);
                break;
            case kRaarch64Irelative:
                *error = "R_AARCH64_IRELATIVE requires executable mappings (not implemented)";
                return false;
            default:
                return unsupported(rel.type);
            }
        } else if (machine == kElfMachineX86_64) {
            switch (rel.type) {
            case kRx86None:
                break;
            case kRx8664:
                write_u64(target, S + static_cast<uint64_t>(A));
                break;
            case kRx8632:
            case kRx8632s: {
                uint32_t value = static_cast<uint32_t>(S + static_cast<uint64_t>(A));
                std::memcpy(target, &value, sizeof(value));
                break;
            }
            case kRx86GlobDat:
            case kRx86JumpSlot:
                write_u64(target, S);
                break;
            case kRx86Relative:
                write_u64(target, image->load_bias + static_cast<uint64_t>(A));
                break;
            case kRx86Copy:
                if (!copy_from_definition(symbol, defining, S))
                    return false;
                break;
            case kRx86TlsDtpmod64:
                write_u64(target, defining ? defining->tls_module_id : 0);
                break;
            case kRx86TlsDtpoff64:
                write_u64(target, defining ? S : 0);
                break;
            case kRx86TlsTprel64:
                write_u64(target, defining ? defining->tls_offset + S : 0);
                break;
            case kRx86Irelative:
                *error = "R_X86_64_IRELATIVE requires executable mappings (not implemented)";
                return false;
            default:
                return unsupported(rel.type);
            }
        } else {
            *error = "unsupported machine";
            return false;
        }
    }
    image->relocated = true;
    return true;
}

std::shared_ptr<ElfImage> DynamicLoader::load_recursive(const std::string& requested,
                                                        const std::string& parent_path,
                                                        std::vector<std::string>* stack,
                                                        std::string* error) {
    std::string path;
    if (parent_path.empty()) {
        path = requested;
    } else {
        path = resolve_dependency(requested, parent_path);
        if (path.empty()) {
            *error =
                "cannot resolve dependency '" + requested + "' (needed by " + parent_path + ")";
            return nullptr;
        }
    }

    if (std::find(stack->begin(), stack->end(), path) != stack->end()) {
        std::string chain;
        for (const auto& entry : *stack) {
            if (!chain.empty())
                chain += " -> ";
            chain += entry;
        }
        chain += " -> " + path;
        *error = "circular dependency: " + chain;
        return nullptr;
    }

    if (auto existing = find_loaded(path))
        return existing;

    const size_t tls_size_mark = static_tls_size_;
    const uint32_t tls_id_mark = next_tls_module_id_;
    std::vector<uint8_t> bytes;
    if (!reader_(path, &bytes)) {
        *error = "cannot read ELF image '" + path + "'";
        return nullptr;
    }
    auto file = std::make_shared<ElfFile>();
    std::string parse_error;
    if (!ElfFile::parse(std::move(bytes), file.get(), &parse_error)) {
        *error = path + ": " + parse_error;
        return nullptr;
    }
    if (!file->soname().empty()) {
        for (const auto& other : images_) {
            if (other->path != path && other->file->soname() == file->soname()) {
                *error = "duplicate soname '" + file->soname() + "' (" + other->path + " and " +
                         path + ")";
                return nullptr;
            }
        }
    }

    auto image = std::make_shared<ElfImage>();
    image->path = path;
    image->name = file->soname().empty() ? path : file->soname();
    image->file = file;

    std::string map_error;
    if (!map_image(image.get(), &map_error)) {
        *error = path + ": " + map_error;
        return nullptr;
    }
    assign_tls(image.get());

    const size_t mark = images_.size();
    images_.push_back(image);
    stack->push_back(path);

    auto rollback = [&]() {
        std::set<const ElfImage*> added;
        for (size_t i = mark; i < images_.size(); ++i)
            added.insert(images_[i].get());
        for (size_t i = mark; i < images_.size(); ++i) {
            for (const auto& dep_name : images_[i]->deps) {
                auto dep = find_loaded(dep_name);
                if (dep && added.count(dep.get()) == 0 && dep->refcount > 0)
                    dep->refcount--;
            }
            unmap_image(images_[i].get());
        }
        images_.resize(mark);
        static_tls_size_ = tls_size_mark;
        next_tls_module_id_ = tls_id_mark;
    };

    for (const auto& needed : file->needed()) {
        std::shared_ptr<ElfImage> dep = load_recursive(needed, path, stack, error);
        if (!dep) {
            stack->pop_back();
            rollback();
            return nullptr;
        }
        dep->refcount++;
        image->deps.push_back(dep->name);
    }

    stack->pop_back();
    if (!relocate_image(image.get(), error)) {
        rollback();
        return nullptr;
    }
    return image;
}

bool DynamicLoader::load_root(const std::string& path, std::string* error) {
    std::vector<std::string> stack;
    auto image = load_recursive(path, "", &stack, error);
    if (!image) {
        last_error_ = error ? *error : "load failed";
        return false;
    }
    image->refcount++;
    return true;
}

bool DynamicLoader::load(const std::string& path, std::string* error) {
    std::string local_error;
    std::string* err = error ? error : &local_error;
    err->clear();
    if (auto existing = find_loaded(path)) {
        existing->refcount++;
        return true;
    }
    if (!load_root(path, err)) {
        last_error_ = *err;
        return false;
    }
    last_error_.clear();
    return true;
}

void DynamicLoader::unmap_image(ElfImage* image) {
    if (!image)
        return;
    if (image->mapping) {
        platform::unmap(image->mapping, image->mapping_size);
        image->mapping = nullptr;
        image->mapping_size = 0;
    }
}

void DynamicLoader::release_image(const std::shared_ptr<ElfImage>& image) {
    if (!image)
        return;
    auto deps = image->deps;
    for (const auto& dep_name : deps) {
        auto dep = find_loaded(dep_name);
        if (!dep)
            continue;
        if (dep->refcount > 0)
            dep->refcount--;
        if (dep->refcount == 0)
            release_image(dep);
    }
    unmap_image(image.get());
    images_.erase(std::remove(images_.begin(), images_.end(), image), images_.end());
}

bool DynamicLoader::unload(const std::string& path, std::string* error) {
    std::string local_error;
    std::string* err = error ? error : &local_error;
    err->clear();
    auto image = find_loaded(path);
    if (!image) {
        *err = "image is not loaded: " + path;
        last_error_ = *err;
        return false;
    }
    if (image->refcount > 0)
        image->refcount--;
    if (image->refcount == 0)
        release_image(image);
    last_error_.clear();
    return true;
}

LoadedSymbol DynamicLoader::lookup(const std::string& name) const {
    LoadedSymbol result;
    result.name = name;
    const ElfImage* def = find_definition(name);
    if (!def)
        return result;
    const ElfSymbol* sym = def->file->find_symbol(name);
    if (!sym)
        return result;
    result.found = true;
    result.image = def;
    if (sym->type() == kSttTls) {
        result.is_tls = true;
        result.tls_module_id = def->tls_module_id;
        result.tls_offset = sym->value;
        result.address = def->tls_offset + sym->value;
    } else {
        result.address = def->load_bias + sym->value;
    }
    return result;
}

LoadedSymbol DynamicLoader::lookup_in(const std::string& image_name,
                                      const std::string& name) const {
    auto image = find_loaded(image_name);
    if (!image)
        return LoadedSymbol{};
    std::vector<const ElfImage*> queue{image.get()};
    std::set<const ElfImage*> visited;
    while (!queue.empty()) {
        const ElfImage* current = queue.front();
        queue.erase(queue.begin());
        if (!visited.insert(current).second)
            continue;
        const ElfSymbol* sym = current->file->find_symbol(name);
        if (sym) {
            LoadedSymbol result;
            result.name = name;
            result.found = true;
            result.image = current;
            if (sym->type() == kSttTls) {
                result.is_tls = true;
                result.tls_module_id = current->tls_module_id;
                result.tls_offset = sym->value;
                result.address = current->tls_offset + sym->value;
            } else {
                result.address = current->load_bias + sym->value;
            }
            return result;
        }
        for (const auto& dep_name : current->deps) {
            auto dep = find_loaded(dep_name);
            if (dep)
                queue.push_back(dep.get());
        }
    }
    return LoadedSymbol{};
}

std::vector<uint8_t> DynamicLoader::create_tls_block() const {
    std::vector<uint8_t> block(static_tls_size_, 0);
    for (const auto& image : images_) {
        if (image->tls_module_id == 0 || image->tls_init.empty())
            continue;
        if (image->tls_offset + image->tls_init.size() > block.size())
            continue;
        std::memcpy(block.data() + image->tls_offset, image->tls_init.data(),
                    image->tls_init.size());
    }
    return block;
}

uint8_t* DynamicLoader::tls_get_addr(std::vector<uint8_t>& block, uint32_t module_id,
                                     uint64_t offset) const {
    if (module_id == 0)
        return nullptr;
    for (const auto& image : images_) {
        if (image->tls_module_id != module_id)
            continue;
        if (!image->file->tls().present || offset >= image->file->tls().memsz)
            return nullptr;
        uint64_t pos = image->tls_offset + offset;
        if (pos >= block.size())
            return nullptr;
        return block.data() + pos;
    }
    return nullptr;
}

std::string DynamicLoader::describe() const {
    std::string out;
    char line[512];
    for (const auto& image : images_) {
        std::snprintf(line, sizeof(line), "%s (soname=%s) bias=0x%llx deps=%zu tls=%u/%llu/%llu\n",
                      image->path.c_str(), image->file->soname().c_str(),
                      static_cast<unsigned long long>(image->load_bias), image->deps.size(),
                      image->tls_module_id, static_cast<unsigned long long>(image->tls_offset),
                      static_cast<unsigned long long>(image->file->tls().memsz));
        out += line;
    }
    return out;
}

} // namespace compat
} // namespace ps5droid
