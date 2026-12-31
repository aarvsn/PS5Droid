// PS5Droid - host runtime entry point.
//
// This is a HOST-ONLY research binary (ps5droid-host). It is not a PS5
// executable and must never be labeled as one. It runs the platform
// capability probes, demonstrates the Linux ABI dispatch end to end and
// prints the honest compatibility matrix.
//
// The PS5 payload entry point lives in app/ps5_main.cpp and is only built
// with the ps5-payload-sdk toolchain.
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

#include "android/activity_host.h"
#include "android/dex_runtime.h"
#include "android/runtime_manager.h"
#include "android/vulkan_driver.h"
#include "compat/linux_abi.h"
#include "compat/syscall_dispatch.h"
#include "platform/platform.h"
#include "version.h"

using namespace ps5droid;

#ifdef __APPLE__
int run_activity_window(const std::string& path);
#endif

namespace {

const char* support_name(linux_abi::Support s) {
    switch (s) {
    case linux_abi::kEmulated:
        return "EMULATED";
    case linux_abi::kPartial:
        return "PARTIAL";
    case linux_abi::kUnsupported:
        return "UNSUPPORTED";
    }
    return "?";
}

void print_banner() {
    printf("PS5Droid host runtime v%s - research build\n", ps5droid::kVersion);
    printf("  backend      : %s\n", platform::backend_name());
    printf("  page size    : %zu bytes\n", platform::page_size());
    printf("  vulkan driver: PS5_Vulkan (RADV, Vulkan 1.4) - official support\n");
    printf("  NOT a PS5 executable; console builds require ps5-payload-sdk\n");
    printf("\n");
}

void run_probes() {
    android::RuntimeManager manager;
    printf("== Platform capability probes (%s backend) ==\n", platform::backend_name());
    android::CapabilityReport report = manager.probe();
    for (const auto& r : report.results) {
        printf("  [%s] %-16s %s\n", r.passed ? "OK" : "FAIL", r.name.c_str(), r.detail.c_str());
    }
    printf("  all probes passed: %s\n", report.all_passed ? "YES" : "NO");
    printf("\n");
}

void demo_linux_abi() {
    compat::CompatMemory memory;
    compat::SyscallDispatch dispatch(&memory);

    printf("== Linux ABI demonstration (in-process translation) ==\n");

    // mmap(9): anonymous private page.
    compat::SyscallArgs a{};
    a.a[1] = 16384; // length
    a.a[2] = 0x3;   // PROT_READ|PROT_WRITE
    a.a[3] = 0x22;  // MAP_PRIVATE|MAP_ANONYMOUS
    a.a[4] = static_cast<uint64_t>(-1);
    auto r = dispatch.invoke(linux_abi::kMmap, a);
    printf("  mmap(9)    -> ret=%#llx %s (%s)\n", static_cast<unsigned long long>(r.ret),
           r.ret > 0 ? "ok" : "FAILED", r.note);
    if (r.ret > 0) {
        memset(reinterpret_cast<void*>(r.ret), 0x5A, 16384);
        compat::SyscallArgs m{};
        m.a[0] = static_cast<uint64_t>(r.ret);
        m.a[1] = 16384;
        auto r2 = dispatch.invoke(linux_abi::kMunmap, m);
        printf("  munmap(11) -> ret=%lld %s\n", static_cast<long long>(r2.ret), r2.note);
    }

    // brk(12)
    compat::SyscallArgs b{};
    auto br = dispatch.invoke(linux_abi::kBrk, b);
    compat::SyscallArgs b2{};
    b2.a[0] = static_cast<uint64_t>(br.ret) + 4096;
    auto br2 = dispatch.invoke(linux_abi::kBrk, b2);
    printf("  brk(12)    -> %#llx -> %#llx %s\n", static_cast<unsigned long long>(br.ret),
           static_cast<unsigned long long>(br2.ret), br2.note);

    // write(1)
    const char* msg = "  write(1)   -> hello from the Linux ABI layer\n";
    compat::SyscallArgs w{};
    w.a[0] = 1;
    w.a[1] = reinterpret_cast<uint64_t>(msg);
    w.a[2] = strlen(msg);
    auto wr = dispatch.invoke(linux_abi::kWrite, w);
    printf("             -> wrote %lld bytes\n", static_cast<long long>(wr.ret));

    // getpid/gettid
    auto gp = dispatch.invoke(linux_abi::kGetpid, {});
    auto gt = dispatch.invoke(linux_abi::kGettid, {});
    printf("  getpid(39) -> %llu (emulation context)\n", static_cast<unsigned long long>(gp.ret));
    printf("  gettid(186)-> %u (platform thread id)\n", static_cast<uint32_t>(gt.ret));

    // honest failure
    compat::SyscallArgs x{};
    auto ex = dispatch.invoke(linux_abi::kExecve, x);
    printf("  execve(59) -> ret=%lld errno=%d (honest refusal: %s)\n",
           static_cast<long long>(ex.ret), ex.err, ex.note);
    printf("\n");
}

void print_matrix_summary() {
    compat::CompatMemory memory;
    compat::SyscallDispatch dispatch(&memory);
    auto matrix = dispatch.matrix();
    int emulated = 0, partial = 0, unsupported = 0;
    for (const auto& e : matrix) {
        switch (e.support) {
        case linux_abi::kEmulated:
            ++emulated;
            break;
        case linux_abi::kPartial:
            ++partial;
            break;
        case linux_abi::kUnsupported:
            ++unsupported;
            break;
        }
    }
    printf("== Linux ABI compatibility matrix (%d syscalls tracked) ==\n",
           static_cast<int>(matrix.size()));
    printf("  EMULATED=%d PARTIAL=%d UNSUPPORTED=%d\n", emulated, partial, unsupported);
    printf("  full matrix: docs/platform-constraints.md section 6, or use "
           "--matrix\n");
    printf("\n");
}

void print_full_matrix() {
    compat::CompatMemory memory;
    compat::SyscallDispatch dispatch(&memory);
    printf("%-6s %-18s %-12s %s\n", "NR", "NAME", "SUPPORT", "NOTE");
    for (const auto& e : dispatch.matrix()) {
        printf("%-6d %-18s %-12s %s\n", e.number, e.name ? e.name : "?", support_name(e.support),
               e.note ? e.note : "");
    }
    printf("\nLinux->FreeBSD/Orbis numbers verified from ps5-payload-sdk:\n");
    for (int i = 0; i < linux_abi::kFreebsdVerifiedSize; ++i) {
        const auto& m = linux_abi::kFreebsdVerified[i];
        printf("  %s(%d) -> %d  [%s]\n", linux_abi::syscall_name(m.linux_nr), m.linux_nr,
               m.freebsd_nr, m.note);
    }
}

void print_vulkan_support() {
    android::vulkan::DriverReport report = android::vulkan::probe_driver();
    const android::vulkan::DriverSpec& primary = android::vulkan::primary_driver();
    const android::vulkan::DriverSpec& legacy = android::vulkan::legacy_driver();
    const android::vulkan::LinkRecipe& recipe = android::vulkan::link_recipe();

    printf("== Vulkan driver support (official: PS5_Vulkan) ==\n");
    printf("  primary driver : %s (Vulkan %s) [%s]\n", primary.name, primary.api_version,
           primary.role);
    printf("    %s\n", primary.provenance);
    printf("  legacy driver  : %s (Vulkan %s) [%s]\n", legacy.name, legacy.api_version,
           legacy.role);
    printf("    %s\n", legacy.provenance);
    printf("  upstream       : %s\n", report.upstream);
    printf("  license        : %s (linked by reference; no code imported into this MIT tree)\n",
           report.license);
    printf("  this build     : %s\n", android::vulkan::status_name(report.status));
    printf("                  %s\n", report.detail);
    printf("  payload link   : %s\n", recipe.recipe_script);
    printf("    archive      : %s\n", recipe.archive);
    printf("    style        : %s\n", recipe.link_style);
    // Shown with shell line-continuations so the command reads as one.
    printf("  how to enable  : cmake -B build-ps5 \\\n");
    printf("                    -DCMAKE_TOOLCHAIN_FILE=<sdk>/toolchain/prospero.cmake \\\n");
    printf("                    -DPS5DROID_BUILD_PS5=ON \\\n");
    printf("                    -DPS5DROID_VULKAN_ROOT=<PS5_Vulkan checkout>\n");
    printf("  honesty        : the driver is CTS-proven upstream; this PS5Droid\n");
    printf("                  payload+driver link has NOT been exercised on a console\n");
    printf("\n");
}

void attempt_android_start() {
    android::RuntimeManager manager;
    manager.probe();
    android::StartAttempt attempt = manager.attempt_start();
    printf("== Android environment start attempt ==\n");
    printf("  phase after attempt: BLOCKED (expected; see blockers)\n");
    printf("  %s\n", android::vulkan::status_line(manager.last_vulkan_report()).c_str());
    for (const auto& b : attempt.blockers) {
        printf("  [BLOCKED] %s\n            %s\n", b.component.c_str(), b.reason.c_str());
    }
    printf("\n");
}

// Reports the structure of a raw DEX file: id table sizes, classes, methods
// with code units and any opcodes the interpreter does not implement.
int inspect_dex_file(const char* path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    android::dex::ClassPool pool;
    std::string error;
    if (!pool.add_dex(bytes, &error)) {
        fprintf(stderr, "DEX rejected: %s\n", error.c_str());
        return 1;
    }
    printf("DEX report | %s\n", path);
    printf("  size: %zu bytes, classes: %zu\n", bytes.size(), pool.class_count());
    size_t with_code = 0, code_units = 0;
    for (const auto& name : pool.class_names()) {
        const android::dex::ClassDef* cls = pool.find_class(name);
        if (cls == nullptr)
            continue;
        printf("  class %s (super %s)\n", name.c_str(),
               cls->superclass.empty() ? "-" : cls->superclass.c_str());
        for (const auto* list : {&cls->direct_methods, &cls->virtual_methods}) {
            for (const auto& method : *list) {
                if (method.code_offset != 0) {
                    ++with_code;
                    code_units += method.insns_units;
                }
                printf("    %s%s%s%s (%u registers, %u ins, %u code units)\n",
                       method.is_static ? "static " : "", method.name.c_str(),
                       method.signature.c_str(),
                       method.code_offset == 0 ? " [no code]" : "", method.registers, method.ins,
                       method.insns_units);
            }
        }
    }
    printf("  methods with code: %zu, total code units: %zu\n", with_code, code_units);
    printf("  interpreter: %s\n", "documented DEX 035 subset (see docs/dex-runtime.md)");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "--version") == 0) {
        printf("ps5droid-host %s (backend: %s)\n", ps5droid::kVersion, platform::backend_name());
        return 0;
    }

#ifdef __APPLE__
    if (argc > 1 && strcmp(argv[1], "--window") == 0) {
        if (argc != 3) {
            fprintf(stderr, "usage: ps5droid-host --window FILE.apk\n");
            return 2;
        }
        return run_activity_window(argv[2]);
    }
#endif
    if (argc > 1 && strcmp(argv[1], "--run-apk") == 0) {
        if (argc < 3 || (argc - 3) % 2) {
            fprintf(stderr, "usage: ps5droid-host --run-apk FILE.apk [--click NUMBER]...\n");
            return 2;
        }
        std::vector<unsigned> clicks;
        for (int i = 3; i < argc; i += 2) {
            unsigned id = 0;
            const char* end = argv[i + 1] + strlen(argv[i + 1]);
            auto parsed = std::from_chars(argv[i + 1], end, id);
            if (strcmp(argv[i], "--click") || parsed.ec != std::errc{} || parsed.ptr != end ||
                !id || id > 32) {
                fprintf(stderr, "Expected --click followed by a button number from 1 to 32.\n");
                return 2;
            }
            clicks.push_back(id);
        }
        size_t pos = 0;
        auto result = android::run_activity(argv[2], [&](const android::ActivityResult&) {
            return pos < clicks.size() ? clicks[pos++] : 0u;
        });
        if (!result.error.empty()) {
            fprintf(stderr, "Activity failed: %s\n", result.error.c_str());
            return 1;
        }
        printf("Host DEX interpreter | %s\nTitle: %s\nContent:\n%s\n", result.activity.c_str(),
               result.title.c_str(), result.text.c_str());
        for (const auto& widget : result.widgets)
            if (widget.action)
                printf("[%u] %s\n", widget.action, widget.text.c_str());
        if (!result.trace.empty()) {
            printf("Lifecycle:");
            for (const auto& step : result.trace)
                printf(" %s", step.c_str());
            printf("\n");
        }
        for (const auto& line : result.log)
            printf("log: %s\n", line.c_str());
        for (const auto& toast : result.toasts)
            printf("toast: %s\n", toast.c_str());
        for (const auto& entry : result.saved_state)
            printf("saved state: %s = %s\n", entry.first.c_str(), entry.second.c_str());
        return 0;
    }

    if (argc > 1 && strcmp(argv[1], "--dex") == 0) {
        if (argc != 3) {
            fprintf(stderr, "usage: ps5droid-host --dex FILE.dex\n");
            return 2;
        }
        return inspect_dex_file(argv[2]);
    }

    print_banner();
    run_probes();

    if (argc > 1 && strcmp(argv[1], "--matrix") == 0) {
        print_full_matrix();
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "--vulkan") == 0) {
        print_vulkan_support();
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "--start-attempt") == 0) {
        attempt_android_start();
        return 0;
    }

    demo_linux_abi();
    print_matrix_summary();
#ifdef __APPLE__
    printf("macOS window: ps5droid-host --window FILE.apk\n");
#endif
    printf("usage: ps5droid-host [--run-apk FILE.apk [--click NUMBER]... | --matrix | --vulkan | "
           "--start-attempt | "
           "--dex FILE.dex | --version]\n");
    return 0;
}
