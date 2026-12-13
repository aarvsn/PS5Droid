// PS5Droid - ELF dynamic loader tests (synthetic AArch64/x86_64 images).
#include "test_framework.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "compat/elf_dynamic.h"
#include "elf_fixture.h"

using namespace ps5droid::compat;
using elf_fixture::Builder;

namespace {

using Files = std::map<std::string, std::vector<uint8_t>>;

DynamicLoader make_loader(const Files& files) {
    return DynamicLoader([&files](const std::string& path, std::vector<uint8_t>* out) {
        auto it = files.find(path);
        if (it == files.end())
            return false;
        *out = it->second;
        return true;
    });
}

uint64_t read_u64_at(uint64_t address) {
    uint64_t value = 0;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

std::vector<uint8_t> bytes_of(uint64_t value) {
    std::vector<uint8_t> out(8);
    std::memcpy(out.data(), &value, 8);
    return out;
}

void put64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

struct FixtureSet {
    Files files;
    uint64_t bar_value = 0;
    uint64_t bar_func_marker = 0;
    uint64_t foo_value = 0;
};

FixtureSet build_dependency_set() {
    FixtureSet set;
    const uint64_t bar_value = 0x1122334455667788ull;
    const uint64_t foo_value = 0x0102030405060708ull;

    Builder bar(elf_fixture::kMachineAArch64);
    bar.set_soname("libbar.so");
    bar.add_data_symbol("bar_value", bytes_of(bar_value), 8);
    bar.add_func_symbol("bar_func");
    set.bar_value = bar_value;
    set.files["libbar.so"] = bar.build();

    Builder foo(elf_fixture::kMachineAArch64);
    foo.set_soname("libfoo.so");
    foo.add_needed("libbar.so");
    foo.add_data_symbol("foo_value", bytes_of(foo_value), 8);
    foo.add_data_symbol("foo_slot", {}, 8);
    foo.add_reloc("foo_slot", kRaarch64GlobDat, "bar_value");
    foo.add_data_symbol("foo_js", {}, 8);
    foo.add_reloc("foo_js", kRaarch64JumpSlot, "bar_func", 0, true);
    foo.add_relative("foo_rel", "foo_value");
    set.foo_value = foo_value;
    set.files["libfoo.so"] = foo.build();

    Builder main(elf_fixture::kMachineAArch64);
    main.set_soname("main");
    main.add_needed("libfoo.so");
    main.add_data_symbol("main_slot", {}, 8);
    main.add_reloc("main_slot", kRaarch64GlobDat, "foo_value");
    main.add_data_symbol("main_bar", {}, 8);
    main.add_reloc("main_bar", kRaarch64GlobDat, "bar_value");
    set.files["main"] = main.build();
    return set;
}

} // namespace

PS5DROID_TEST(elf_parse_validates_and_describes) {
    Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("libparse.so");
    lib.add_needed("libdep.so");
    lib.add_data_symbol("exported", bytes_of(7), 8);
    lib.add_func_symbol("function");
    lib.add_data_symbol("slot", {}, 8);
    lib.add_reloc("slot", kRaarch64GlobDat, "exported");
    std::vector<uint8_t> bytes = lib.build();

    ElfFile file;
    std::string error;
    CHECK_MSG(ElfFile::parse(bytes, &file, &error), error.c_str());
    CHECK_MSG(file.machine() == elf_fixture::kMachineAArch64, "machine mismatch");
    CHECK_MSG(file.soname() == "libparse.so", "soname mismatch");
    CHECK_MSG(file.needed().size() == 1 && file.needed()[0] == "libdep.so", "needed mismatch");
    CHECK_MSG(file.symbols().size() >= 4, "dynamic symbol table missing entries");
    CHECK_MSG(file.find_symbol("exported") != nullptr, "exported symbol missing");
    CHECK_MSG(file.find_symbol("function") != nullptr, "function symbol missing");
    CHECK_MSG(file.relocations().size() == 1, "relocation missing");
    CHECK_MSG(file.relocations()[0].type == kRaarch64GlobDat, "relocation type mismatch");
    CHECK_MSG(file.max_vaddr() > file.min_vaddr(), "empty virtual range");
    CHECK_MSG(file.phdr_vaddr() != 0, "AT_PHDR address must be derived from PT_LOAD");
}

PS5DROID_TEST(elf_parse_rejects_malformed_images) {
    Builder lib(elf_fixture::kMachineAArch64);
    lib.add_data_symbol("value", bytes_of(1), 8);
    std::vector<uint8_t> valid = lib.build();
    std::string error;
    ElfFile file;

    std::vector<uint8_t> bad = valid;
    bad[0] = 0;
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "bad magic accepted");

    bad = valid;
    bad.resize(40);
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "truncated header accepted");

    bad = valid;
    put64(bad, 32, 0xffffff00ull); // e_phoff
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "bad phoff accepted");

    bad = valid;
    put64(bad, sizeof(elf_fixture::Ehdr) + 32, 0xffffffffull); // PT_LOAD p_filesz
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "oversized PT_LOAD accepted");

    bad = valid;
    put64(bad, sizeof(elf_fixture::Ehdr) + 40, 8); // p_memsz < p_filesz
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "memsz < filesz accepted");

    bad = valid;
    put64(bad, sizeof(elf_fixture::Ehdr) + 48, 3); // p_align not power of two
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "bad alignment accepted");

    bad = valid;
    put64(bad, 40, 0xffffff00ull); // e_shoff
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "bad shoff accepted");

    bad = valid;
    bad[4] = 1; // ELFCLASS32
    CHECK_MSG(!ElfFile::parse(bad, &file, &error), "ELF32 accepted");
}

PS5DROID_TEST(elf_loader_resolves_dependencies_and_relocations) {
    FixtureSet set = build_dependency_set();
    DynamicLoader loader = make_loader(set.files);
    std::string error;
    CHECK_MSG(loader.load("main", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 3, "expected main + libfoo + libbar");

    const auto& images = loader.images();
    CHECK_MSG(images[0]->name == "main", "main must be first");
    CHECK_MSG(images[1]->name == "libfoo.so", "libfoo must be second");
    CHECK_MSG(images[2]->name == "libbar.so", "libbar must be third");

    const ElfImage* main = images[0].get();
    const ElfImage* foo = images[1].get();
    const ElfImage* bar = images[2].get();

    uint64_t foo_value_addr = foo->load_bias + foo->file->find_symbol("foo_value")->value;
    uint64_t bar_value_addr = bar->load_bias + bar->file->find_symbol("bar_value")->value;
    uint64_t bar_func_addr = bar->load_bias + bar->file->find_symbol("bar_func")->value;

    CHECK_MSG(read_u64_at(main->load_bias + main->file->find_symbol("main_slot")->value) ==
                  foo_value_addr,
              "GLOB_DAT foo_value relocation mismatch");
    CHECK_MSG(read_u64_at(main->load_bias + main->file->find_symbol("main_bar")->value) ==
                  bar_value_addr,
              "transitive GLOB_DAT bar_value relocation mismatch");
    CHECK_MSG(read_u64_at(foo->load_bias + foo->file->find_symbol("foo_slot")->value) ==
                  bar_value_addr,
              "libfoo GLOB_DAT bar_value relocation mismatch");
    CHECK_MSG(read_u64_at(foo->load_bias + foo->file->find_symbol("foo_js")->value) ==
                  bar_func_addr,
              "JUMP_SLOT bar_func relocation mismatch");
    CHECK_MSG(read_u64_at(foo->load_bias + foo->file->find_symbol("foo_rel")->value) ==
                  foo_value_addr,
              "RELATIVE relocation mismatch");
    CHECK_MSG(read_u64_at(bar_value_addr) == set.bar_value, "bar_value data mismatch");
    CHECK_MSG(read_u64_at(foo_value_addr) == set.foo_value, "foo_value data mismatch");
    CHECK_MSG(read_u64_at(bar_func_addr) == 0x505344524f4944ull, "bar_func marker mismatch");

    LoadedSymbol sym = loader.lookup("bar_value");
    CHECK_MSG(sym.found && sym.address == bar_value_addr, "dlsym(bar_value) mismatch");
    LoadedSymbol scoped = loader.lookup_in("libfoo.so", "bar_value");
    CHECK_MSG(scoped.found && scoped.address == bar_value_addr, "lookup_in dependency mismatch");
    LoadedSymbol missing = loader.lookup("not_a_symbol");
    CHECK_MSG(!missing.found, "unknown symbol must not resolve");

    CHECK_MSG(loader.unload("main", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 0, "unload must release the dependency closure");
}

PS5DROID_TEST(elf_loader_refcounts_duplicate_loads) {
    FixtureSet set = build_dependency_set();
    DynamicLoader loader = make_loader(set.files);
    std::string error;
    CHECK_MSG(loader.load("main", &error), error.c_str());
    CHECK_MSG(loader.load("main", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 3, "duplicate load must not duplicate images");
    CHECK_MSG(loader.unload("main", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 3, "first unload must keep the images alive");
    CHECK_MSG(loader.unload("main", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 0, "second unload must release everything");
    CHECK_MSG(!loader.unload("main", &error), "unload of an absent image must fail");
}

PS5DROID_TEST(elf_loader_detects_unresolved_symbols) {
    Files files;
    Builder bar(elf_fixture::kMachineAArch64);
    bar.set_soname("libbar.so");
    bar.add_data_symbol("bar_value", bytes_of(1), 8);
    files["libbar.so"] = bar.build();

    Builder bad(elf_fixture::kMachineAArch64);
    bad.set_soname("libbad.so");
    bad.add_needed("libbar.so");
    bad.add_data_symbol("slot", {}, 8);
    bad.add_reloc("slot", kRaarch64GlobDat, "missing_symbol");
    files["libbad.so"] = bad.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(!loader.load("libbad.so", &error), "unresolved symbol must fail the load");
    CHECK_MSG(error.find("unresolved symbol") != std::string::npos,
              "diagnostic must name the symbol");
    CHECK_MSG(loader.image_count() == 0, "failed load must roll back every image");
}

PS5DROID_TEST(elf_loader_detects_circular_dependencies) {
    Files files;
    Builder a(elf_fixture::kMachineAArch64);
    a.set_soname("liba.so");
    a.add_needed("libb.so");
    a.add_data_symbol("a_value", bytes_of(1), 8);
    files["liba.so"] = a.build();

    Builder b(elf_fixture::kMachineAArch64);
    b.set_soname("libb.so");
    b.add_needed("liba.so");
    b.add_data_symbol("b_value", bytes_of(2), 8);
    files["libb.so"] = b.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(!loader.load("liba.so", &error), "circular dependency must fail");
    CHECK_MSG(error.find("circular dependency") != std::string::npos,
              "diagnostic must say circular");
    CHECK_MSG(loader.image_count() == 0, "failed load must roll back every image");
}

PS5DROID_TEST(elf_loader_uses_search_paths) {
    Files files;
    Builder bar(elf_fixture::kMachineAArch64);
    bar.set_soname("libbar.so");
    bar.add_data_symbol("bar_value", bytes_of(0x99), 8);
    files["libs/libbar.so"] = bar.build();

    Builder foo(elf_fixture::kMachineAArch64);
    foo.set_soname("libfoo.so");
    foo.add_needed("libbar.so");
    foo.add_data_symbol("slot", {}, 8);
    foo.add_reloc("slot", kRaarch64GlobDat, "bar_value");
    files["libfoo.so"] = foo.build();

    DynamicLoader loader = make_loader(files);
    loader.add_search_path("libs");
    std::string error;
    CHECK_MSG(loader.load("libfoo.so", &error), error.c_str());
    CHECK_MSG(loader.image_count() == 2, "search path dependency must load");
    CHECK_MSG(loader.images()[1]->path == "libs/libbar.so", "resolved dependency path mismatch");
}

PS5DROID_TEST(elf_loader_rejects_duplicate_sonames) {
    Files files;
    Builder a(elf_fixture::kMachineAArch64);
    a.set_soname("dup.so");
    a.add_data_symbol("a_value", bytes_of(1), 8);
    files["a.so"] = a.build();

    Builder b(elf_fixture::kMachineAArch64);
    b.set_soname("dup.so");
    b.add_data_symbol("b_value", bytes_of(2), 8);
    files["b.so"] = b.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(loader.load("a.so", &error), error.c_str());
    CHECK_MSG(!loader.load("b.so", &error), "duplicate soname must be rejected");
    CHECK_MSG(error.find("duplicate soname") != std::string::npos, "diagnostic mismatch");
}

PS5DROID_TEST(elf_loader_rejects_unknown_relocation_types) {
    Files files;
    Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("libbadreloc.so");
    lib.add_func_symbol("symbol");
    lib.add_data_symbol("slot", {}, 8);
    lib.add_reloc("slot", 9999, "symbol");
    files["libbadreloc.so"] = lib.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(!loader.load("libbadreloc.so", &error), "unknown relocation must fail");
    CHECK_MSG(error.find("unsupported relocation type 9999") != std::string::npos,
              "diagnostic must name the type");
}

PS5DROID_TEST(elf_loader_copy_relocation) {
    Files files;
    Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("libdata.so");
    lib.add_data_symbol("shared_data", bytes_of(0xdeadbeefcafef00dull), 8);
    files["libdata.so"] = lib.build();

    Builder app(elf_fixture::kMachineAArch64);
    app.set_soname("app");
    app.add_needed("libdata.so");
    app.add_data_symbol("copy_slot", {}, 8);
    app.add_reloc("copy_slot", kRaarch64Copy, "shared_data");
    files["app"] = app.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(loader.load("app", &error), error.c_str());
    const ElfImage* main = loader.images()[0].get();
    uint64_t copy_addr = main->load_bias + main->file->find_symbol("copy_slot")->value;
    CHECK_MSG(read_u64_at(copy_addr) == 0xdeadbeefcafef00dull, "COPY relocation data mismatch");
}

PS5DROID_TEST(elf_loader_relr_relocations) {
    Files files;
    Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("librelr.so");
    lib.add_data_symbol("relr_one", {}, 8);
    lib.add_data_symbol("relr_two", {}, 8);
    lib.add_relr("relr_one");
    lib.add_relr("relr_two");
    files["librelr.so"] = lib.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(loader.load("librelr.so", &error), error.c_str());
    const ElfImage* image = loader.images()[0].get();
    for (const char* name : {"relr_one", "relr_two"}) {
        uint64_t slot = image->load_bias + image->file->find_symbol(name)->value;
        CHECK_MSG(read_u64_at(slot) == slot, "RELR slot must point to itself");
    }
}

PS5DROID_TEST(elf_loader_tls_layout_and_access) {
    Files files;
    Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("libtls.so");
    lib.set_tls({0x11, 0x22, 0x33, 0x44}, 16, 16);
    lib.add_tls_symbol("tls_counter", 0, 8);
    lib.add_data_symbol("dtpmod_slot", {}, 8);
    lib.add_reloc("dtpmod_slot", kRaarch64TlsDtpmod64, "tls_counter");
    lib.add_data_symbol("dtpoff_slot", {}, 8);
    lib.add_reloc("dtpoff_slot", kRaarch64TlsDtpoff64, "tls_counter");
    lib.add_data_symbol("tprel_slot", {}, 8);
    lib.add_reloc("tprel_slot", kRaarch64TlsTprel64, "tls_counter");
    files["libtls.so"] = lib.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(loader.load("libtls.so", &error), error.c_str());
    const ElfImage* image = loader.images()[0].get();
    CHECK_MSG(image->tls_module_id == 1, "first TLS module must get id 1");
    CHECK_MSG(image->file->tls().memsz == 20, "TLS memsz mismatch");
    CHECK_MSG(loader.static_tls_size() >= 20, "static TLS size too small");

    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("dtpmod_slot")->value) == 1,
              "TLS_DTPMOD64 must be the module id");
    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("dtpoff_slot")->value) == 0,
              "TLS_DTPOFF64 must be the symbol offset");
    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("tprel_slot")->value) ==
                  image->tls_offset,
              "TLS_TPREL64 must be the static TLS offset");

    std::vector<uint8_t> block = loader.create_tls_block();
    uint8_t* addr = loader.tls_get_addr(block, 1, 0);
    CHECK_MSG(addr != nullptr && addr[0] == 0x11 && addr[3] == 0x44, "TLS init image mismatch");
    uint8_t* zero = loader.tls_get_addr(block, 1, 8);
    CHECK_MSG(zero != nullptr && *zero == 0, "TLS BSS must be zero-filled");
    CHECK_MSG(loader.tls_get_addr(block, 1, 20) == nullptr, "out-of-range TLS offset must fail");
    CHECK_MSG(loader.tls_get_addr(block, 99, 0) == nullptr, "unknown TLS module must fail");

    LoadedSymbol sym = loader.lookup("tls_counter");
    CHECK_MSG(sym.found && sym.is_tls && sym.tls_module_id == 1, "TLS symbol lookup mismatch");
}

PS5DROID_TEST(elf_loader_x86_64_relocations) {
    Files files;
    Builder lib(elf_fixture::kMachineX86_64);
    lib.set_soname("libx64.so");
    lib.add_data_symbol("x_value", bytes_of(0xabcdef), 8);
    lib.add_func_symbol("x_func");
    lib.add_data_symbol("x_slot", {}, 8);
    lib.add_reloc("x_slot", kRx86GlobDat, "x_value");
    lib.add_data_symbol("x_js", {}, 8);
    lib.add_reloc("x_js", kRx86JumpSlot, "x_func", 0, true);
    lib.add_relative("x_rel", "x_value");
    files["libx64.so"] = lib.build();

    DynamicLoader loader = make_loader(files);
    std::string error;
    CHECK_MSG(loader.load("libx64.so", &error), error.c_str());
    const ElfImage* image = loader.images()[0].get();
    uint64_t value_addr = image->load_bias + image->file->find_symbol("x_value")->value;
    uint64_t func_addr = image->load_bias + image->file->find_symbol("x_func")->value;
    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("x_slot")->value) ==
                  value_addr,
              "x86_64 GLOB_DAT mismatch");
    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("x_js")->value) == func_addr,
              "x86_64 JUMP_SLOT mismatch");
    CHECK_MSG(read_u64_at(image->load_bias + image->file->find_symbol("x_rel")->value) ==
                  value_addr,
              "x86_64 RELATIVE mismatch");
}

PS5DROID_TEST(elf_loader_describe_reports_images) {
    FixtureSet set = build_dependency_set();
    DynamicLoader loader = make_loader(set.files);
    std::string error;
    CHECK_MSG(loader.load("main", &error), error.c_str());
    std::string text = loader.describe();
    CHECK_MSG(text.find("main") != std::string::npos, "describe must list main");
    CHECK_MSG(text.find("libfoo.so") != std::string::npos, "describe must list libfoo");
    CHECK_MSG(text.find("libbar.so") != std::string::npos, "describe must list libbar");
}
