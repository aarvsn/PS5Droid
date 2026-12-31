// PS5Droid - official Vulkan driver support tests (v1.0.9).
//
// Pins the PS5_Vulkan integration: driver metadata, the honest
// per-build classification, the runtime-manager probe, the status
// screen line, the blocker split, and the release version itself.
// The test binary is host-only by construction, so the classification
// asserted here is the host one; payload classifications are exercised
// by the PS5 cross-build (compile-time) and stay untested on console.
#include "test_framework.h"

#include <cstring>
#include <string>
#include <vector>

#include "android/runtime_manager.h"
#include "android/vulkan_driver.h"
#include "ui/screens.h"
#include "version.h"

using namespace ps5droid;
using android::vulkan::DriverReport;
using android::vulkan::DriverStatus;

PS5DROID_TEST(version_is_1_10_0_release) {
    CHECK_MSG(std::strcmp(ps5droid::kVersion, "1.10.0") == 0,
              "src/version.h must pin the v1.0.9 release");
}

PS5DROID_TEST(official_driver_metadata_is_pinned) {
    const android::vulkan::DriverSpec& primary = android::vulkan::primary_driver();
    const android::vulkan::DriverSpec& legacy = android::vulkan::legacy_driver();

    CHECK_MSG(std::strcmp(primary.name, "RADV (PS5 winsys)") == 0,
              "primary driver is RADV on the PS5 winsys");
    CHECK_MSG(std::strcmp(primary.api_version, "1.4") == 0, "RADV reports Vulkan 1.4");
    CHECK_MSG(std::strcmp(primary.role, "primary") == 0, "RADV is the primary driver");
    CHECK_MSG(std::strcmp(legacy.name, "ps5vk") == 0, "legacy driver is ps5vk");
    CHECK_MSG(std::strcmp(legacy.api_version, "1.1") == 0, "ps5vk reports Vulkan 1.1");
    CHECK_MSG(std::strcmp(legacy.role, "legacy") == 0, "ps5vk is the legacy driver");

    DriverReport report = android::vulkan::probe_driver();
    CHECK_MSG(std::strcmp(report.upstream, "https://github.com/mihawk-99/PS5_Vulkan") == 0,
              "upstream must be the official PS5_Vulkan repository");
    CHECK_MSG(std::strcmp(report.license, "GPL-3.0-or-later") == 0,
              "driver license must be reported exactly");
    CHECK_MSG(report.primary == &primary && report.legacy == &legacy,
              "report must reference the pinned specs");
}

PS5DROID_TEST(host_classification_is_honest) {
    DriverReport report = android::vulkan::probe_driver();
    CHECK_MSG(report.status == DriverStatus::kHostBackend,
              "the host research binary carries no PS5 driver, by design");
    CHECK_MSG(std::strstr(report.detail, "payload builds only") != nullptr,
              "the host note must say the driver links into payload builds only");
    CHECK_MSG(
        std::strcmp(android::vulkan::status_name(DriverStatus::kHostBackend), "host backend") == 0,
        "status name must be stable for reports and docs");
}

PS5DROID_TEST(link_recipe_describes_the_official_path) {
    const android::vulkan::LinkRecipe& recipe = android::vulkan::link_recipe();
    CHECK_MSG(std::strstr(recipe.recipe_script, "tools/radv-link.sh") != nullptr,
              "the recipe is PS5_Vulkan's own tools/radv-link.sh");
    CHECK_MSG(std::strstr(recipe.archive, "libvulkan_radeon.ps5.a") != nullptr,
              "the archive is the RADV release archive");
    CHECK_MSG(std::strstr(recipe.archive, "radv-release") != nullptr,
              "the archive path is the radv-release install");
    CHECK_MSG(std::strstr(recipe.link_style, "whole") != nullptr,
              "the recipe links the archive whole");
    CHECK_MSG(std::strstr(recipe.link_style, "libps5platform") != nullptr,
              "the recipe links the SDK fork platform layer");
}

PS5DROID_TEST(self_check_pins_the_support_layer) {
    auto check = android::vulkan::self_check();
    CHECK_MSG(check.passed, "the driver support layer self-check must pass");
    CHECK_MSG(check.detail.find("RADV 1.4") != std::string::npos,
              "the self-check names the primary driver");
    CHECK_MSG(check.detail.find("ps5vk 1.1") != std::string::npos,
              "the self-check names the legacy driver");
    CHECK_MSG(check.detail.find("payload builds only") != std::string::npos,
              "the self-check carries the honest host classification");
}

PS5DROID_TEST(runtime_probe_covers_vulkan_driver_support) {
    android::RuntimeManager manager;
    android::CapabilityReport report = manager.probe();

    bool found = false;
    for (const auto& r : report.results) {
        if (r.name == "vulkan_driver_support") {
            found = true;
            CHECK_MSG(r.passed, "the vulkan_driver_support probe must pass");
        }
    }
    CHECK_MSG(found, "probe() must run the vulkan_driver_support probe");
    CHECK_MSG(report.results.size() == 9, "v1.0.9 runs nine capability probes");
    CHECK_MSG(report.all_passed, "aggregate must still pass with the driver probe");

    const DriverReport& vulkan = manager.last_vulkan_report();
    CHECK_MSG(vulkan.status == DriverStatus::kHostBackend,
              "the manager exposes the honest driver classification");
}

PS5DROID_TEST(status_screen_lists_vulkan_driver_line) {
    android::RuntimeManager manager;
    manager.probe();
    manager.attempt_start();

    auto lines = ui::status_screen_lines(manager.phase(), manager.last_blockers(), "posix",
                                         ps5droid::kVersion, manager.last_vulkan_report(), 64);
    CHECK_MSG(lines.size() >= 4 + manager.last_blockers().size(),
              "phase/backend/version/vulkan/blockers");

    bool has_vulkan = false, has_compositor = false;
    for (const auto& l : lines) {
        has_vulkan |= l.text.find("VULKAN: RADV") != std::string::npos;
        has_compositor |= l.text.find("[BLOCKED] GRAPHICS_COMPOSITOR") != std::string::npos;
    }
    CHECK_MSG(has_vulkan, "the status screen must show the driver line");
    CHECK_MSG(has_compositor, "the status screen must keep the compositor blocker");
}

PS5DROID_TEST(start_attempt_blocker_split_is_honest) {
    android::RuntimeManager manager;
    manager.probe();
    android::StartAttempt attempt = manager.attempt_start();

    bool has_compositor = false;
    for (const auto& b : attempt.blockers) {
        CHECK_MSG(b.component != "graphics_services",
                  "v1.0.9 replaces graphics_services (driver side is no longer a blocker)");
        has_compositor |= b.component == "graphics_compositor";
        if (b.component == "graphics_compositor") {
            CHECK_MSG(b.reason.find("PS5_Vulkan") != std::string::npos,
                      "the compositor blocker must cite the official driver");
            CHECK_MSG(b.reason.find("untested") != std::string::npos,
                      "the compositor blocker must stay honest about console testing");
        }
    }
    CHECK_MSG(has_compositor, "the graphics_compositor blocker is required");
    CHECK_MSG(attempt.blockers.size() >= 5, "blocker set must stay structured");
}

PS5DROID_TEST(status_line_is_font_safe_and_stable) {
    DriverReport report = android::vulkan::probe_driver();
    std::string line = android::vulkan::status_line(report);
    CHECK_MSG(line.find("VULKAN: RADV (PS5 winsys) VULKAN 1.4 - ") == 0,
              "the line leads with the driver and its version");
    CHECK_MSG(line.find("(HOST)") != std::string::npos,
              "the host classification must be visible in the line");

    // The screens module uppercases the line before the 8x8 font renders
    // it; what the console draws must stay inside the glyph set (A-Z,
    // 0-9 and the supported punctuation).
    std::string drawn = line;
    for (char& c : drawn) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    const std::string allowed = " .:-_()/[]+=%";
    for (char c : drawn) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        allowed.find(c) != std::string::npos;
        char msg[96];
        snprintf(msg, sizeof(msg), "font-unsafe character '%c' in drawn line", c);
        CHECK_MSG(ok, msg);
    }
}
