// PS5Droid - official Vulkan driver support (implementation).
//
// Facts cited here come from the PS5_Vulkan repository (checked out
// 2026-11-29, branch main):
//   - README: RADV is built from the PS5_Mesa fork (Mesa 26.2.0 with
//     -Dradv-winsys=ps5), reports Vulkan 1.4, and the second full run
//     of the pinned 1.4 CTS on the console (2026-09-29) ended with
//     1,569,390 pass / 0 fail; ps5vk, the first driver, reports
//     Vulkan 1.1.
//   - tools/build-radv.sh: the release archive titles link is
//     .deps/native/radv-release/lib/libvulkan_radeon.ps5.a.
//   - tools/radv-link.sh: titles link that archive whole, together
//     with the PS5_PayloadSDK fork's libc++/libc++abi/libunwind and
//     platform layer (libps5platform.a), plus its wrap/defsym binds.
// PS5Droid imports none of that code; the payload build links the
// archive through the official recipe when asked to (PS5DROID_VULKAN_ROOT,
// see CMakeLists.txt and docs/development.md).
#include "android/vulkan_driver.h"

#include <cstring>

namespace ps5droid {
namespace android {
namespace vulkan {

namespace {

constexpr const char* kUpstream = "https://github.com/mihawk-99/PS5_Vulkan";
constexpr const char* kLicense = "GPL-3.0-or-later";

const DriverSpec kPrimaryDriver = {
    "RADV (PS5 winsys)", "1.4", "primary",
    "Mesa 26.2.0 fork built with -Dradv-winsys=ps5; second full pinned "
    "1.4 CTS run on console ended 1569390 pass / 0 fail (2026-09-29)"};

const DriverSpec kLegacyDriver = {
    "ps5vk", "1.1", "legacy",
    "first PS5_Vulkan driver; documented by command, limit and format "
    "audits and targeted console probes rather than by the CTS"};

const LinkRecipe kRecipe = {"tools/radv-link.sh in a PS5_Vulkan checkout",
                            ".deps/native/radv-release/lib/libvulkan_radeon.ps5.a",
                            "archive linked whole together with the PS5_PayloadSDK fork "
                            "platform layer (libc++/libc++abi/libunwind + libps5platform.a) "
                            "and the recipe's wrap/defsym symbol binds"};

} // namespace

const DriverSpec& primary_driver() {
    return kPrimaryDriver;
}

const DriverSpec& legacy_driver() {
    return kLegacyDriver;
}

const LinkRecipe& link_recipe() {
    return kRecipe;
}

const char* status_name(DriverStatus status) {
    switch (status) {
    case DriverStatus::kLinkedIntoPayload:
        return "linked into payload";
    case DriverStatus::kNotLinkedPayload:
        return "not linked into payload";
    case DriverStatus::kHostBackend:
        return "host backend";
    }
    return "?";
}

DriverReport probe_driver() {
    DriverReport report;
    report.primary = &primary_driver();
    report.legacy = &legacy_driver();
    report.upstream = kUpstream;
    report.license = kLicense;

#if defined(PS5DROID_PLATFORM_PS5)
#if defined(PS5DROID_VULKAN_DRIVER_LINKED)
    report.status = DriverStatus::kLinkedIntoPayload;
    report.detail = "payload built with the RADV release archive via the "
                    "official PS5_Vulkan link recipe (PS5DROID_VULKAN_ROOT)";
#else
    report.status = DriverStatus::kNotLinkedPayload;
    report.detail = "PS5 payload build without the driver archive; configure "
                    "PS5DROID_VULKAN_ROOT to link the officially supported "
                    "PS5_Vulkan RADV driver";
#endif
#else
    report.status = DriverStatus::kHostBackend;
    report.detail = "host research build: the PS5 Vulkan driver links into "
                    "payload builds only (see --vulkan)";
#endif
    return report;
}

std::string status_line(const DriverReport& report) {
    std::string line = "VULKAN: ";
    if (report.primary != nullptr) {
        line += report.primary->name;
        line += " VULKAN ";
        line += report.primary->api_version;
        line += " - ";
    }
    switch (report.status) {
    case DriverStatus::kLinkedIntoPayload:
        line += "LINKED (PS5_VULKAN)";
        break;
    case DriverStatus::kNotLinkedPayload:
        line += "NOT LINKED (PS5_VULKAN)";
        break;
    case DriverStatus::kHostBackend:
        line += "PAYLOAD BUILDS ONLY (HOST)";
        break;
    }
    return line;
}

SelfCheck self_check() {
    SelfCheck check;
    DriverReport report = probe_driver();
    const DriverSpec& primary = primary_driver();
    const DriverSpec& legacy = legacy_driver();
    const LinkRecipe& recipe = link_recipe();

    const bool metadata_ok =
        report.primary == &primary && report.legacy == &legacy &&
        std::strcmp(report.upstream, "https://github.com/mihawk-99/PS5_Vulkan") == 0 &&
        std::strcmp(report.license, "GPL-3.0-or-later") == 0 &&
        std::strcmp(primary.name, "RADV (PS5 winsys)") == 0 &&
        std::strcmp(primary.api_version, "1.4") == 0 && std::strcmp(primary.role, "primary") == 0 &&
        std::strcmp(legacy.name, "ps5vk") == 0 && std::strcmp(legacy.api_version, "1.1") == 0 &&
        std::strcmp(legacy.role, "legacy") == 0 &&
        std::strstr(recipe.recipe_script, "radv-link.sh") != nullptr &&
        std::strstr(recipe.archive, "libvulkan_radeon.ps5.a") != nullptr &&
        std::strstr(recipe.link_style, "whole") != nullptr;

    check.passed = metadata_ok && !status_line(report).empty();
    if (check.passed) {
        check.detail =
            "layer OK; RADV 1.4 primary (ps5vk 1.1 legacy); " + std::string(report.detail);
    } else {
        check.detail = "driver support metadata inconsistent";
    }
    return check;
}

} // namespace vulkan
} // namespace android
} // namespace ps5droid
