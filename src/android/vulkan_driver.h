// PS5Droid - official Vulkan driver support (PS5_Vulkan / RADV).
//
// Since v1.0.7 PS5Droid officially supports homebrew Vulkan drivers via
// the open-source PS5_Vulkan project:
// https://github.com/mihawk-99/PS5_Vulkan
//
// That project ships Mesa's RADV with a PS5 winsys (reports Vulkan 1.4;
// its second full run of the pinned 1.4 CTS on the console ended
// 1,569,390 pass / 0 fail on 2026-09-29) plus the legacy ps5vk driver
// (Vulkan 1.1). The v1.0.6 blocker fact "no Vulkan driver for homebrew"
// is obsolete.
//
// Integration model (honesty policy, docs/development.md section 6):
// PS5Droid is MIT and ships no third-party code, so the GPL-3.0 driver
// is integrated BY REFERENCE. Payload builds link the RADV release
// archive through PS5_Vulkan's own link recipe (tools/radv-link.sh)
// when PS5DROID_VULKAN_ROOT is configured (see CMakeLists.txt and
// docs/development.md); this module reports the support honestly.
//
// This layer reports driver *support*, never driver *execution*: no
// PS5Droid payload has run on a console, with or without the driver,
// and nothing here may claim otherwise.
#pragma once

#include <string>

namespace ps5droid {
namespace android {
namespace vulkan {

// One driver of the officially supported family (facts from the
// PS5_Vulkan README, checked out 2026-11-29).
struct DriverSpec {
    const char* name;        // e.g. "RADV (PS5 winsys)"
    const char* api_version; // e.g. "1.4"
    const char* role;        // "primary" or "legacy"
    const char* provenance;  // upstream evidence, one line
};

// Where the driver stands for the running build (compile-time fact).
enum class DriverStatus {
    kLinkedIntoPayload, // PS5 payload built with the RADV archive linked
    kNotLinkedPayload,  // PS5 payload built without the driver archive
    kHostBackend,       // host research binary: no PS5 driver, by design
};

// Official link-recipe facts (from PS5_Vulkan's tools/radv-link.sh and
// tools/build-radv.sh), reported by the host CLI and cited by the docs.
struct LinkRecipe {
    const char* recipe_script; // tools/radv-link.sh in a PS5_Vulkan checkout
    const char* archive;       // .deps/native/radv-release/lib/libvulkan_radeon.ps5.a
    const char* link_style;    // how the recipe links the archive
};

// Per-build driver classification. All strings are static storage or
// point at the pinned DriverSpec/LicenseRecipe constants.
struct DriverReport {
    DriverStatus status = DriverStatus::kHostBackend;
    const DriverSpec* primary = nullptr; // always the RADV entry
    const DriverSpec* legacy = nullptr;  // always the ps5vk entry
    const char* upstream = "";           // the official PS5_Vulkan repository
    const char* license = "";            // "GPL-3.0-or-later"
    const char* detail = "";             // honest per-build note
};

const DriverSpec& primary_driver(); // RADV on the PS5 winsys (Vulkan 1.4)
const DriverSpec& legacy_driver();  // ps5vk (Vulkan 1.1)
const LinkRecipe& link_recipe();

// Short stable name for a status ("linked into payload" / "not linked
// into payload" / "host backend"), for reports and tests.
const char* status_name(DriverStatus status);

// Classifies the driver for the current build. Compile-time facts
// only; never probes hardware and never claims console execution.
DriverReport probe_driver();

// One-line summary for screens and reports, e.g.
// "VULKAN: RADV (PS5 winsys) VULKAN 1.4 - NOT LINKED (PS5_VULKAN)".
std::string status_line(const DriverReport& report);

// Self-check used by the runtime-manager probe: verifies the support
// data is consistent and returns the classification note.
struct SelfCheck {
    bool passed = false;
    std::string detail;
};
SelfCheck self_check();

} // namespace vulkan
} // namespace android
} // namespace ps5droid
