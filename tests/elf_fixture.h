// PS5Droid - synthetic ELF64 shared-object fixture builder (tests only).
//
// Emits valid, minimal ELF64 ET_DYN images with a program header table, a
// dynamic section, a SysV hash table, a dynamic symbol table, RELA/RELR
// relocations, an optional PT_TLS segment and a section header table. The
// generated images are used to exercise the loader's dependency resolution,
// symbol lookup and relocation application on the host.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace elf_fixture {

constexpr uint16_t kMachineX86_64 = 62;
constexpr uint16_t kMachineAArch64 = 183;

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

struct Sym {
    uint32_t name;
    uint8_t info;
    uint8_t other;
    uint16_t shndx;
    uint64_t value;
    uint64_t size;
};

struct Rela {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
};

struct Dyn {
    int64_t tag;
    uint64_t value;
};

static_assert(sizeof(Ehdr) == 64, "ELF64 Ehdr layout");
static_assert(sizeof(Phdr) == 56, "ELF64 Phdr layout");
static_assert(sizeof(Shdr) == 64, "ELF64 Shdr layout");
static_assert(sizeof(Sym) == 24, "ELF64 Sym layout");
static_assert(sizeof(Rela) == 24, "ELF64 Rela layout");
static_assert(sizeof(Dyn) == 16, "ELF64 Dyn layout");

inline uint64_t align_up(uint64_t value, uint64_t align) {
    if (align <= 1)
        return value;
    return (value + align - 1) & ~(align - 1);
}

inline uint32_t elf_hash(const std::string& name) {
    uint32_t h = 0;
    for (unsigned char c : name) {
        h = (h << 4) + c;
        uint32_t g = h & 0xf0000000u;
        if (g)
            h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

class Builder {
  public:
    explicit Builder(uint16_t machine = kMachineAArch64) : machine_(machine) {}

    void set_soname(const std::string& soname) { soname_ = soname; }
    void add_needed(const std::string& name) { needed_.push_back(name); }
    void add_runpath(const std::string& path) { runpaths_.push_back(path); }
    void set_tls(const std::vector<uint8_t>& tdata, uint64_t tbss, uint64_t align) {
        tdata_ = tdata;
        tbss_ = tbss;
        tls_align_ = align ? align : 1;
    }

    void add_data_symbol(const std::string& name, const std::vector<uint8_t>& init,
                         uint64_t size = 0) {
        Symbol sym;
        sym.name = name;
        sym.type = 1; // STT_OBJECT
        sym.defined = true;
        sym.has_slot = true;
        sym.init = init;
        sym.size = std::max<uint64_t>(size, init.size());
        add_symbol(std::move(sym));
    }

    void add_bss_symbol(const std::string& name, uint64_t size) {
        Symbol sym;
        sym.name = name;
        sym.type = 1;
        sym.defined = true;
        sym.bss = true;
        sym.size = size ? size : 8;
        add_symbol(std::move(sym));
    }

    void add_func_symbol(const std::string& name, uint64_t marker = 0x505344524f4944ull) {
        Symbol sym;
        sym.name = name;
        sym.type = 2; // STT_FUNC
        sym.defined = true;
        sym.has_slot = true;
        sym.size = 8;
        std::vector<uint8_t> init(8);
        std::memcpy(init.data(), &marker, 8);
        sym.init = std::move(init);
        add_symbol(std::move(sym));
    }

    void add_tls_symbol(const std::string& name, uint64_t offset, uint64_t size) {
        Symbol sym;
        sym.name = name;
        sym.type = 6; // STT_TLS
        sym.defined = true;
        sym.value = offset;
        sym.size = size;
        add_symbol(std::move(sym));
    }

    void add_undefined(const std::string& name, uint8_t type = 0) {
        if (symbols_.count(name))
            return;
        Symbol sym;
        sym.name = name;
        sym.type = type;
        sym.defined = false;
        add_symbol(std::move(sym));
    }

    // target_slot is a defined OBJECT slot that receives the relocation.
    void add_reloc(const std::string& target_slot, uint32_t type, const std::string& symbol,
                   int64_t addend = 0, bool plt = false) {
        ensure_slot(target_slot);
        if (!symbol.empty())
            add_undefined(symbol, type == 1026 || type == 7 ? 2 : 0);
        Reloc rel;
        rel.target = target_slot;
        rel.type = type;
        rel.symbol = symbol;
        rel.addend = addend;
        rel.plt = plt;
        relocs_.push_back(std::move(rel));
    }

    // Relative relocation to a defined symbol (addend = symbol value).
    void add_relative(const std::string& target_slot, const std::string& target_symbol) {
        ensure_slot(target_slot);
        if (!symbols_.count(target_symbol))
            add_data_symbol(target_symbol, {}, 8);
        Reloc rel;
        rel.target = target_slot;
        rel.type = machine_ == kMachineAArch64 ? 1027 : 8;
        rel.relative_to = target_symbol;
        relocs_.push_back(std::move(rel));
    }

    // RELR entry: the slot is relocated to its own address.
    void add_relr(const std::string& slot) {
        ensure_slot(slot);
        relr_slots_.push_back(slot);
    }

    std::vector<uint8_t> build() {
        build_strings();
        build_symbol_table();
        build_layout();
        assign_symbol_values();
        return emit();
    }

    uint64_t value(const std::string& name) const {
        auto it = values_.find(name);
        return it == values_.end() ? 0 : it->second;
    }

    uint16_t machine() const { return machine_; }

  private:
    struct Symbol {
        std::string name;
        uint8_t type = 0;
        bool defined = false;
        bool has_slot = false;
        bool bss = false;
        uint64_t value = 0;
        uint64_t size = 0;
        uint64_t slot_size = 8;
        std::vector<uint8_t> init;
    };

    struct Reloc {
        std::string target;
        uint32_t type = 0;
        std::string symbol;
        std::string relative_to;
        int64_t addend = 0;
        bool plt = false;
    };

    void add_symbol(Symbol sym) {
        if (symbols_.count(sym.name))
            return;
        symbols_.emplace(sym.name, sym);
        if (sym.defined)
            defined_.push_back(sym.name);
        else
            undefined_.push_back(sym.name);
    }

    void ensure_slot(const std::string& name) {
        if (symbols_.count(name))
            return;
        add_data_symbol(name, {}, 8);
    }

    uint32_t string_offset(const std::string& str) {
        auto it = string_offsets_.find(str);
        if (it != string_offsets_.end())
            return it->second;
        uint32_t off = static_cast<uint32_t>(dynstr_.size());
        dynstr_.insert(dynstr_.end(), str.begin(), str.end());
        dynstr_.push_back('\0');
        string_offsets_[str] = off;
        return off;
    }

    void build_strings() {
        dynstr_.clear();
        string_offsets_.clear();
        dynstr_.push_back('\0');
        if (!soname_.empty())
            string_offset(soname_);
        for (const auto& n : needed_)
            string_offset(n);
        for (const auto& p : runpaths_)
            string_offset(p);
        for (const auto& name : defined_)
            string_offset(name);
        for (const auto& name : undefined_)
            string_offset(name);
    }

    void build_symbol_table() {
        symbol_index_.clear();
        symbols_out_.clear();
        symbols_out_.push_back(Sym{}); // index 0
        auto add = [&](const std::string& name, bool defined) {
            const Symbol& s = symbols_.at(name);
            Sym out{};
            out.name = string_offset(name);
            out.info = static_cast<uint8_t>((defined ? 1 : 1) << 4 | (s.type & 0xf));
            out.other = 0;
            out.shndx = defined ? 1 : 0;
            out.value = defined ? s.value : 0;
            out.size = s.size;
            symbol_index_[name] = static_cast<uint32_t>(symbols_out_.size());
            symbols_out_.push_back(out);
        };
        for (const auto& name : defined_)
            add(name, true);
        for (const auto& name : undefined_)
            add(name, false);
    }

    void build_layout() {
        const uint64_t phnum = tdata_.empty() && tbss_ == 0 ? 2 : 3;
        header_size_ = align_up(sizeof(Ehdr) + phnum * sizeof(Phdr), 16);

        dynstr_off_ = header_size_;
        dynsym_off_ = align_up(dynstr_off_ + dynstr_.size(), 8);
        dynsym_size_ = symbols_out_.size() * sizeof(Sym);
        nbucket_ = std::max<uint32_t>(1, static_cast<uint32_t>(symbols_out_.size() / 2));
        nchain_ = static_cast<uint32_t>(symbols_out_.size());
        hash_off_ = align_up(dynsym_off_ + dynsym_size_, 8);
        hash_size_ = 8 + (static_cast<uint64_t>(nbucket_) + nchain_) * 4;

        size_t dyn_count = 0, plt_count = 0;
        for (const auto& rel : relocs_) {
            if (rel.plt)
                ++plt_count;
            else
                ++dyn_count;
        }
        rela_dyn_off_ = align_up(hash_off_ + hash_size_, 8);
        rela_dyn_size_ = dyn_count * sizeof(Rela);
        rela_plt_off_ = align_up(rela_dyn_off_ + rela_dyn_size_, 8);
        rela_plt_size_ = plt_count * sizeof(Rela);
        relr_off_ = align_up(rela_plt_off_ + rela_plt_size_, 8);
        relr_size_ = relr_slots_.size() * 8;

        data_off_ = align_up(relr_off_ + relr_size_, 8);
        data_size_ = 0;
        for (const auto& name : defined_) {
            Symbol& s = symbols_[name];
            if (s.has_slot) {
                s.value = data_off_ + data_size_;
                s.slot_size = align_up(std::max<uint64_t>(s.size, 8), 8);
                data_size_ += s.slot_size;
            }
        }

        tdata_off_ = align_up(data_off_ + data_size_, tls_align_);
        tdata_size_ = tdata_.size();

        size_t dyn_entries = 1 /*DT_NULL*/ + needed_.size() + 5 /*strtab/strsz/symtab/syment/hash*/;
        if (!soname_.empty())
            ++dyn_entries;
        if (!runpaths_.empty())
            ++dyn_entries;
        if (rela_dyn_size_)
            dyn_entries += 3;
        if (rela_plt_size_)
            dyn_entries += 3;
        if (relr_size_)
            dyn_entries += 3;
        dynamic_off_ = align_up(tdata_off_ + tdata_size_, 8);
        dynamic_size_ = dyn_entries * sizeof(Dyn);

        build_shstrtab();
        shstr_off_ = align_up(dynamic_off_ + dynamic_size_, 8);
        shnum_ = 11;
        shdr_off_ = align_up(shstr_off_ + shstr_.size(), 8);
        file_size_ = shdr_off_ + shnum_ * sizeof(Shdr);

        // BSS addresses are file_size-relative and do not affect layout.
        uint64_t bss_cursor = 0;
        for (const auto& name : defined_) {
            Symbol& s = symbols_[name];
            if (s.bss) {
                s.value = file_size_ + bss_cursor;
                bss_cursor += align_up(s.size, 8);
            }
        }
        bss_size_ = bss_cursor;
    }

    void build_shstrtab() {
        shstr_.clear();
        shstr_.push_back('\0');
        const char* names[] = {".dynstr",   ".dynsym", ".hash",  ".rela.dyn", ".rela.plt",
                               ".relr.dyn", ".data",   ".tdata", ".dynamic",  ".shstrtab"};
        for (const char* name : names) {
            section_name_offsets_[name] = static_cast<uint32_t>(shstr_.size());
            shstr_.insert(shstr_.end(), name, name + std::strlen(name));
            shstr_.push_back('\0');
        }
    }

    void assign_symbol_values() {
        values_.clear();
        for (const auto& name : defined_) {
            values_[name] = symbols_.at(name).value;
            auto it = symbol_index_.find(name);
            if (it != symbol_index_.end())
                symbols_out_[it->second].value = symbols_.at(name).value;
        }
    }

    void put32(std::vector<uint8_t>& out, uint64_t off, uint32_t value) {
        std::memcpy(out.data() + off, &value, sizeof(value));
    }
    void put64(std::vector<uint8_t>& out, uint64_t off, uint64_t value) {
        std::memcpy(out.data() + off, &value, sizeof(value));
    }

    std::vector<uint8_t> emit() {
        std::vector<uint8_t> out(static_cast<size_t>(file_size_), 0);

        Ehdr eh{};
        eh.ident[0] = 0x7f;
        eh.ident[1] = 'E';
        eh.ident[2] = 'L';
        eh.ident[3] = 'F';
        eh.ident[4] = 2;
        eh.ident[5] = 1;
        eh.ident[6] = 1;
        eh.type = 3; // ET_DYN
        eh.machine = machine_;
        eh.version = 1;
        eh.entry = value("entry");
        eh.phoff = sizeof(Ehdr);
        eh.shoff = shdr_off_;
        eh.ehsize = sizeof(Ehdr);
        eh.phentsize = sizeof(Phdr);
        eh.phnum = tdata_.empty() && tbss_ == 0 ? 2 : 3;
        eh.shentsize = sizeof(Shdr);
        eh.shnum = shnum_;
        eh.shstrndx = 10;
        std::memcpy(out.data(), &eh, sizeof(eh));

        Phdr ph{};
        ph.type = 1; // PT_LOAD
        ph.flags = 7;
        ph.offset = 0;
        ph.vaddr = 0;
        ph.filesz = file_size_;
        ph.memsz = file_size_ + bss_size_;
        ph.align = 0x1000;
        std::memcpy(out.data() + sizeof(Ehdr), &ph, sizeof(ph));

        Phdr dyn_ph{};
        dyn_ph.type = 2; // PT_DYNAMIC
        dyn_ph.flags = 6;
        dyn_ph.offset = dynamic_off_;
        dyn_ph.vaddr = dynamic_off_;
        dyn_ph.filesz = dynamic_size_;
        dyn_ph.align = 8;
        std::memcpy(out.data() + sizeof(Ehdr) + sizeof(Phdr), &dyn_ph, sizeof(dyn_ph));

        if (eh.phnum == 3) {
            Phdr tls_ph{};
            tls_ph.type = 7; // PT_TLS
            tls_ph.flags = 4;
            tls_ph.offset = tdata_off_;
            tls_ph.vaddr = tdata_off_;
            tls_ph.filesz = tdata_.size();
            tls_ph.memsz = tdata_.size() + tbss_;
            tls_ph.align = tls_align_;
            std::memcpy(out.data() + sizeof(Ehdr) + 2 * sizeof(Phdr), &tls_ph, sizeof(tls_ph));
        }

        std::memcpy(out.data() + dynstr_off_, dynstr_.data(), dynstr_.size());
        for (size_t i = 0; i < symbols_out_.size(); ++i)
            std::memcpy(out.data() + dynsym_off_ + i * sizeof(Sym), &symbols_out_[i], sizeof(Sym));

        // SysV hash table.
        put32(out, hash_off_, nbucket_);
        put32(out, hash_off_ + 4, nchain_);
        std::vector<uint32_t> buckets(nbucket_, 0), chains(nchain_, 0);
        for (uint32_t i = 1; i < symbols_out_.size(); ++i) {
            const std::string& name =
                symbols_out_[i].shndx ? defined_[i - 1] : undefined_[i - 1 - defined_.size()];
            uint32_t b = elf_hash(name) % nbucket_;
            if (buckets[b] == 0) {
                buckets[b] = i;
            } else {
                uint32_t cur = buckets[b];
                while (chains[cur] != 0)
                    cur = chains[cur];
                chains[cur] = i;
            }
        }
        for (uint32_t i = 0; i < nbucket_; ++i)
            put32(out, hash_off_ + 8 + i * 4, buckets[i]);
        for (uint32_t i = 0; i < nchain_; ++i)
            put32(out, hash_off_ + 8 + (nbucket_ + i) * 4, chains[i]);

        // Relocations.
        uint64_t dyn_cursor = rela_dyn_off_;
        uint64_t plt_cursor = rela_plt_off_;
        for (const auto& rel : relocs_) {
            Rela r{};
            r.offset = symbols_.at(rel.target).value;
            uint32_t sym_index = 0;
            if (!rel.symbol.empty())
                sym_index = symbol_index_.at(rel.symbol);
            r.info = (static_cast<uint64_t>(sym_index) << 32) | rel.type;
            if (!rel.relative_to.empty())
                r.addend = static_cast<int64_t>(symbols_.at(rel.relative_to).value);
            else
                r.addend = rel.addend;
            uint64_t off = rel.plt ? plt_cursor : dyn_cursor;
            std::memcpy(out.data() + off, &r, sizeof(r));
            if (rel.plt)
                plt_cursor += sizeof(Rela);
            else
                dyn_cursor += sizeof(Rela);
        }

        for (size_t i = 0; i < relr_slots_.size(); ++i)
            put64(out, relr_off_ + i * 8, symbols_.at(relr_slots_[i]).value);

        // Data slots.
        for (const auto& name : defined_) {
            const Symbol& s = symbols_.at(name);
            if (!s.has_slot)
                continue;
            size_t copy = std::min<size_t>(s.init.size(), s.slot_size);
            if (copy)
                std::memcpy(out.data() + s.value, s.init.data(), copy);
        }
        if (!tdata_.empty())
            std::memcpy(out.data() + tdata_off_, tdata_.data(), tdata_.size());

        // Dynamic section.
        std::vector<Dyn> dyn;
        for (const auto& n : needed_)
            dyn.push_back({1, string_offset(n)});
        if (!soname_.empty())
            dyn.push_back({14, string_offset(soname_)});
        if (!runpaths_.empty()) {
            std::string joined;
            for (size_t i = 0; i < runpaths_.size(); ++i) {
                if (i)
                    joined += ":";
                joined += runpaths_[i];
            }
            dyn.push_back({15, string_offset(joined)});
        }
        dyn.push_back({5, dynstr_off_});
        dyn.push_back({10, dynstr_.size()});
        dyn.push_back({6, dynsym_off_});
        dyn.push_back({11, sizeof(Sym)});
        dyn.push_back({4, hash_off_});
        if (rela_dyn_size_) {
            dyn.push_back({7, rela_dyn_off_});
            dyn.push_back({8, rela_dyn_size_});
            dyn.push_back({9, sizeof(Rela)});
        }
        if (rela_plt_size_) {
            dyn.push_back({23, rela_plt_off_});
            dyn.push_back({2, rela_plt_size_});
            dyn.push_back({20, 7});
        }
        if (relr_size_) {
            dyn.push_back({36, relr_off_});
            dyn.push_back({35, relr_size_});
            dyn.push_back({37, 8});
        }
        dyn.push_back({0, 0});
        for (size_t i = 0; i < dyn.size(); ++i)
            std::memcpy(out.data() + dynamic_off_ + i * sizeof(Dyn), &dyn[i], sizeof(Dyn));

        std::memcpy(out.data() + shstr_off_, shstr_.data(), shstr_.size());

        // Section headers.
        std::vector<Shdr> shdrs(shnum_);
        auto section = [&](uint32_t index, const char* name, uint32_t type, uint64_t flags,
                           uint64_t off, uint64_t size, uint32_t link, uint32_t info,
                           uint64_t align, uint64_t entsize) {
            Shdr& s = shdrs[index];
            s.name = section_name_offsets_[name];
            s.type = type;
            s.flags = flags;
            s.addr = off;
            s.offset = off;
            s.size = size;
            s.link = link;
            s.info = info;
            s.addralign = align;
            s.entsize = entsize;
        };
        section(1, ".dynstr", 3, 0, dynstr_off_, dynstr_.size(), 0, 0, 1, 0);
        section(2, ".dynsym", 11, 0, dynsym_off_, dynsym_size_, 1, 1, 8, sizeof(Sym));
        section(3, ".hash", 5, 0, hash_off_, hash_size_, 2, 0, 4, 4);
        section(4, ".rela.dyn", 4, 0, rela_dyn_off_, rela_dyn_size_, 2, 0, 8, sizeof(Rela));
        section(5, ".rela.plt", 4, 0, rela_plt_off_, rela_plt_size_, 2, 0, 8, sizeof(Rela));
        section(6, ".relr.dyn", 19, 0, relr_off_, relr_size_, 2, 0, 8, 8);
        section(7, ".data", 1, 3, data_off_, data_size_, 0, 0, 8, 0);
        section(8, ".tdata", 1, 3, tdata_off_, tdata_size_, 0, 0, tls_align_, 0);
        section(9, ".dynamic", 6, 3, dynamic_off_, dynamic_size_, 1, 0, 8, sizeof(Dyn));
        section(10, ".shstrtab", 3, 0, shstr_off_, shstr_.size(), 0, 0, 1, 0);
        for (size_t i = 0; i < shdrs.size(); ++i)
            std::memcpy(out.data() + shdr_off_ + i * sizeof(Shdr), &shdrs[i], sizeof(Shdr));

        return out;
    }

    uint16_t machine_;
    std::string soname_;
    std::vector<std::string> needed_;
    std::vector<std::string> runpaths_;
    std::vector<uint8_t> tdata_;
    uint64_t tbss_ = 0;
    uint64_t tls_align_ = 1;

    std::map<std::string, Symbol> symbols_;
    std::vector<std::string> defined_;
    std::vector<std::string> undefined_;
    std::vector<Reloc> relocs_;
    std::vector<std::string> relr_slots_;

    std::vector<uint8_t> dynstr_;
    std::map<std::string, uint32_t> string_offsets_;
    std::vector<Sym> symbols_out_;
    std::map<std::string, uint32_t> symbol_index_;
    std::vector<uint8_t> shstr_;
    std::map<std::string, uint32_t> section_name_offsets_;
    std::map<std::string, uint64_t> values_;

    uint64_t header_size_ = 0;
    uint64_t dynstr_off_ = 0;
    uint64_t dynsym_off_ = 0, dynsym_size_ = 0;
    uint32_t nbucket_ = 0, nchain_ = 0;
    uint64_t hash_off_ = 0, hash_size_ = 0;
    uint64_t rela_dyn_off_ = 0, rela_dyn_size_ = 0;
    uint64_t rela_plt_off_ = 0, rela_plt_size_ = 0;
    uint64_t relr_off_ = 0, relr_size_ = 0;
    uint64_t data_off_ = 0, data_size_ = 0;
    uint64_t tdata_off_ = 0, tdata_size_ = 0;
    uint64_t dynamic_off_ = 0, dynamic_size_ = 0;
    uint64_t shstr_off_ = 0;
    uint64_t shdr_off_ = 0;
    uint64_t file_size_ = 0;
    uint64_t bss_size_ = 0;
    uint16_t shnum_ = 0;
};

} // namespace elf_fixture
