// PS5Droid - Bionic runtime foundation tests.
#include "test_framework.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "android/bionic_runtime.h"
#include "compat/elf_dynamic.h"
#include "elf_fixture.h"

using namespace ps5droid::android;
using ps5droid::compat::LoadedSymbol;

namespace {

std::vector<uint8_t> u64_bytes(uint64_t value) {
    std::vector<uint8_t> out(8);
    std::memcpy(out.data(), &value, 8);
    return out;
}

} // namespace

PS5DROID_TEST(guest_environment_set_get_unset) {
    GuestEnvironment env;
    CHECK_MSG(env.size() == 0, "new environment must be empty");
    CHECK_MSG(env.set("ANDROID_ROOT", "/system"), "set failed");
    CHECK_MSG(env.set("ANDROID_DATA", "/data"), "set failed");
    const std::string* root = env.get("ANDROID_ROOT");
    CHECK_MSG(root != nullptr && *root == "/system", "get mismatch");
    CHECK_MSG(env.set("ANDROID_ROOT", "/system2"), "replace failed");
    root = env.get("ANDROID_ROOT");
    CHECK_MSG(root != nullptr && *root == "/system2", "replace mismatch");
    auto snapshot = env.snapshot();
    CHECK_MSG(snapshot.size() == 2, "snapshot size mismatch");
    CHECK_MSG(snapshot[0] == "ANDROID_ROOT=/system2", "snapshot order/content mismatch");
    CHECK_MSG(env.unset("ANDROID_ROOT"), "unset failed");
    CHECK_MSG(env.get("ANDROID_ROOT") == nullptr, "unset did not remove");
    CHECK_MSG(!env.unset("ANDROID_ROOT"), "unset of absent key must fail");

    CHECK_MSG(!env.set("", "x"), "empty key must be rejected");
    CHECK_MSG(!env.set("A=B", "x"), "key with '=' must be rejected");
    CHECK_MSG(!env.set("A", std::string("x\0y", 3)), "value with NUL must be rejected");
}

PS5DROID_TEST(bionic_allocator_alignment_zeroing_and_reuse) {
    BionicAllocator alloc(4096, 16);
    CHECK_MSG(alloc.bytes_mapped() == 4096, "mapped size mismatch");
    CHECK_MSG(alloc.alloc(0) == nullptr, "zero-size allocation must fail");

    void* first = alloc.alloc(100);
    CHECK_MSG(first != nullptr, "alloc failed");
    CHECK_MSG(reinterpret_cast<uintptr_t>(first) % 16 == 0, "alignment mismatch");
    CHECK_MSG(alloc.owns(first), "owns(first) must be true");
    CHECK_MSG(alloc.bytes_in_use() >= 100, "in-use accounting mismatch");
    CHECK_MSG(alloc.allocation_count() == 1, "allocation count mismatch");
    uint8_t* bytes = static_cast<uint8_t*>(first);
    for (size_t i = 0; i < 100; ++i)
        CHECK_MSG(bytes[i] == 0, "allocation must be zeroed");
    std::memset(first, 0x5a, 100);

    void* second = alloc.alloc(200);
    CHECK_MSG(second != nullptr, "second alloc failed");
    CHECK_MSG(alloc.allocation_count() == 2, "allocation count mismatch");

    alloc.free(first);
    CHECK_MSG(alloc.allocation_count() == 1, "free accounting mismatch");
    void* third = alloc.alloc(64);
    CHECK_MSG(third != nullptr, "reuse allocation failed");
    CHECK_MSG(reinterpret_cast<uintptr_t>(third) % 16 == 0, "reuse alignment mismatch");
    CHECK_MSG(alloc.owns(third), "owns(third) must be true");

    alloc.free(second);
    alloc.free(third);
    CHECK_MSG(alloc.bytes_in_use() == 0, "all memory must be released");
    CHECK_MSG(alloc.peak_bytes_in_use() >= 300, "peak accounting mismatch");

    int local = 0;
    alloc.free(&local);
    alloc.free(third); // double free is ignored, never corrupts the region
    CHECK_MSG(alloc.bytes_in_use() == 0, "invalid/double free changed accounting");
}

PS5DROID_TEST(bionic_allocator_realloc_and_limits) {
    BionicAllocator alloc(1024, 16);
    uint8_t* p = static_cast<uint8_t*>(alloc.alloc(32));
    CHECK_MSG(p != nullptr, "alloc failed");
    for (int i = 0; i < 32; ++i)
        p[i] = static_cast<uint8_t>(i);
    uint8_t* grown = static_cast<uint8_t*>(alloc.realloc(p, 200));
    CHECK_MSG(grown != nullptr, "realloc grow failed");
    for (int i = 0; i < 32; ++i)
        CHECK_MSG(grown[i] == static_cast<uint8_t>(i), "realloc did not preserve data");
    uint8_t* shrunk = static_cast<uint8_t*>(alloc.realloc(grown, 16));
    CHECK_MSG(shrunk == grown, "shrinking realloc must keep the block");
    CHECK_MSG(alloc.realloc(shrunk, 0) == nullptr, "realloc(0) must free and return null");
    CHECK_MSG(alloc.bytes_in_use() == 0, "realloc(0) must release the block");
    CHECK_MSG(alloc.alloc(4096) == nullptr, "allocation larger than the region must fail");
}

PS5DROID_TEST(bionic_tls_module_layout) {
    BionicTls tls;
    std::string error;
    uint32_t first = 0;
    CHECK_MSG(tls.register_module("liba.so", 16, 8, {1, 2, 3, 4}, &first, &error), error.c_str());
    CHECK_MSG(first == 1, "first module id must be 1");
    uint32_t second = 0;
    CHECK_MSG(tls.register_module("libb.so", 8, 16, {}, &second, &error), error.c_str());
    CHECK_MSG(second == 2, "second module id must be 2");
    CHECK_MSG(tls.static_tls_size() == 24, "static TLS layout mismatch");
    const TlsModule* mod = tls.module(second);
    CHECK_MSG(mod != nullptr && mod->static_offset == 16, "second module offset mismatch");

    std::vector<uint8_t> block = tls.create_thread_block();
    CHECK_MSG(block.size() == 24, "thread block size mismatch");
    CHECK_MSG(block[0] == 1 && block[3] == 4, "TLS init image mismatch");
    CHECK_MSG(block[16] == 0, "TLS BSS must be zero");

    TlsIndex index{1, 2};
    uint8_t* addr = tls.get_addr(block, index);
    CHECK_MSG(addr != nullptr && *addr == 3, "TLS get_addr mismatch");
    CHECK_MSG(tls.get_addr(block, TlsIndex{1, 16}) == nullptr, "out-of-range offset must fail");
    CHECK_MSG(tls.get_addr(block, TlsIndex{99, 0}) == nullptr, "unknown module must fail");

    CHECK_MSG(tls.set_static_offset(1, 32, &error), error.c_str());
    CHECK_MSG(tls.static_tls_size() == 48, "moved TLS layout must grow");
    std::vector<uint8_t> moved = tls.create_thread_block();
    CHECK_MSG(moved.size() == 48 && moved[32] == 1, "moved TLS block mismatch");

    CHECK_MSG(!tls.register_module("bad", 0, 8, {}, nullptr, &error), "zero size accepted");
    CHECK_MSG(!tls.register_module("bad", 8, 3, {}, nullptr, &error), "bad alignment accepted");
    CHECK_MSG(!tls.register_module("bad", 8, 8, {1, 2, 3, 4, 5, 6, 7, 8, 9}, nullptr, &error),
              "oversized init image accepted");
}

PS5DROID_TEST(bionic_runtime_config_validation) {
    BionicRuntime bad_abi(BionicConfig{"mips", 4096, 34, "", "/apex/com.android.runtime"});
    std::string error;
    CHECK_MSG(!bad_abi.initialize(&error), "invalid ABI accepted");
    CHECK_MSG(!error.empty(), "invalid ABI must produce a diagnostic");

    BionicConfig config;
    config.page_size = 3000;
    BionicRuntime bad_page(config);
    CHECK_MSG(!bad_page.initialize(&error), "invalid page size accepted");

    config = BionicConfig{};
    config.sdk_version = 0;
    BionicRuntime bad_sdk(config);
    CHECK_MSG(!bad_sdk.initialize(&error), "invalid SDK level accepted");

    config = BionicConfig{};
    config.runtime_root.clear();
    BionicRuntime bad_root(config);
    CHECK_MSG(!bad_root.initialize(&error), "empty runtime root accepted");
}

PS5DROID_TEST(bionic_runtime_initialization_environment_and_auxv) {
    BionicConfig config;
    config.abi = "aarch64";
    config.page_size = 4096;
    config.sdk_version = 34;
    config.library_path = "/system/lib64:/vendor/lib64";
    BionicRuntime runtime(config);
    std::string error;
    CHECK_MSG(runtime.initialize(&error), error.c_str());
    CHECK_MSG(runtime.initialized(), "runtime must be initialized");

    const std::string* root = runtime.environment().get("ANDROID_ROOT");
    CHECK_MSG(root != nullptr && *root == "/system", "ANDROID_ROOT mismatch");
    const std::string* abi = runtime.environment().get("ANDROID_ABI");
    CHECK_MSG(abi != nullptr && *abi == "aarch64", "ANDROID_ABI mismatch");
    const std::string* sdk = runtime.environment().get("ANDROID_SDK_VERSION");
    CHECK_MSG(sdk != nullptr && *sdk == "34", "ANDROID_SDK_VERSION mismatch");
    const std::string* libs = runtime.environment().get("LD_LIBRARY_PATH");
    CHECK_MSG(libs != nullptr && *libs == "/system/lib64:/vendor/lib64",
              "LD_LIBRARY_PATH mismatch");
    CHECK_MSG(runtime.loader().search_paths().size() == 2, "library search paths mismatch");

    auto auxv = runtime.initial_auxv();
    CHECK_MSG(auxv.size() >= 5, "auxv too small");
    CHECK_MSG(auxv.back().type == 0, "auxv must end with AT_NULL");
    bool have_pagesz = false, have_uid = false;
    for (const auto& entry : auxv) {
        if (entry.type == 6)
            have_pagesz = entry.value == 4096;
        if (entry.type == 11)
            have_uid = entry.value == 1000;
    }
    CHECK_MSG(have_pagesz, "AT_PAGESZ mismatch");
    CHECK_MSG(have_uid, "AT_UID mismatch");

    CHECK_MSG(runtime.register_symbol("bionic_malloc", 0x1000), "hook registration failed");
    LoadedSymbol hook = runtime.resolve("bionic_malloc");
    CHECK_MSG(hook.found && hook.address == 0x1000, "hook resolution mismatch");
    CHECK_MSG(!runtime.register_symbol("", 0x1000), "empty hook name accepted");
    CHECK_MSG(!runtime.register_symbol("x", 0), "null hook address accepted");

    BionicDiagnostics diag = runtime.diagnostics();
    CHECK_MSG(diag.initialized && diag.abi == "aarch64" && diag.page_size == 4096,
              "diagnostics mismatch");
    CHECK_MSG(runtime.describe().find("bionic runtime") != std::string::npos,
              "describe must identify the runtime");
}

PS5DROID_TEST(bionic_runtime_loads_images_and_syncs_tls) {
    using Files = std::map<std::string, std::vector<uint8_t>>;
    Files files;
    elf_fixture::Builder lib(elf_fixture::kMachineAArch64);
    lib.set_soname("libruntime.so");
    lib.add_data_symbol("runtime_value", u64_bytes(0x4242), 8);
    lib.set_tls({9, 8, 7, 6}, 8, 8);
    lib.add_tls_symbol("runtime_tls", 0, 8);
    files["libruntime.so"] = lib.build();

    BionicConfig config;
    config.abi = "aarch64";
    BionicRuntime runtime(config, [&files](const std::string& path, std::vector<uint8_t>* out) {
        auto it = files.find(path);
        if (it == files.end())
            return false;
        *out = it->second;
        return true;
    });
    std::string error;
    CHECK_MSG(runtime.initialize(&error), error.c_str());
    CHECK_MSG(!runtime.load_library("missing.so", &error), "missing image must fail");
    CHECK_MSG(!runtime.last_error().empty(), "failed load must record a diagnostic");

    CHECK_MSG(runtime.load_library("libruntime.so", &error), error.c_str());
    CHECK_MSG(runtime.loader().image_count() == 1, "image not loaded");
    CHECK_MSG(runtime.tls().module_count() == 1, "TLS module not synced");
    CHECK_MSG(runtime.tls().static_tls_size() == runtime.loader().static_tls_size(),
              "TLS layouts must agree");
    const TlsModule* module = runtime.tls().module(1);
    CHECK_MSG(module != nullptr && module->static_offset == 0, "TLS module offset mismatch");
    std::vector<uint8_t> block = runtime.tls().create_thread_block();
    CHECK_MSG(block.size() >= 12 && block[0] == 9 && block[3] == 6, "TLS init data mismatch");
    CHECK_MSG(block[4] == 0, "TLS BSS must be zero");

    LoadedSymbol sym = runtime.resolve("runtime_value");
    CHECK_MSG(sym.found, "runtime symbol resolution failed");
    const auto& image = runtime.loader().images()[0];
    CHECK_MSG(sym.address == image->load_bias + image->file->find_symbol("runtime_value")->value,
              "resolved address mismatch");

    BionicDiagnostics diag = runtime.diagnostics();
    CHECK_MSG(diag.tls_modules == 1 && diag.loaded_images == 1, "diagnostics counts mismatch");

    CHECK_MSG(runtime.unload_library("libruntime.so", &error), error.c_str());
    CHECK_MSG(runtime.loader().image_count() == 0, "image not unloaded");
    // Static TLS layout is intentionally never shrunk (see docs/bionic-runtime.md).
    CHECK_MSG(runtime.tls().module_count() == 1, "TLS modules must remain registered");
}
