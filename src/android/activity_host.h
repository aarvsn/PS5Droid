#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <string>
#include <vector>

namespace ps5droid::android {

struct ActivityWidget {
    std::string text;
    unsigned action = 0; // One-based visible button number, zero for passive content.
    bool button = false;
};

struct ActivityResult {
    std::string activity, title, text, error;
    std::vector<ActivityWidget> widgets;
    bool vertical = false;
    // Diagnostic channels filled by the interpreter. They are part of the
    // observable result so the host CLI and the tests can assert on them.
    std::vector<std::string> log;     // android.util.Log output
    std::vector<std::string> toasts;  // android.widget.Toast.show() messages
    std::vector<std::string> trace;   // lifecycle and callback trace
    std::vector<std::pair<std::string, std::string>> saved_state;
    std::string exception;            // uncaught Java exception, when any
};

// Called after a completed lifecycle event. Return a button number or zero to exit.
using ActivityInput = std::function<unsigned(const ActivityResult&)>;

// Everything the interpreter needs for one APK: binary manifest, one or more
// DEX files (classes.dex, classes2.dex, ...) and an optional resources.arsc.
struct ActivityBundle {
    std::vector<uint8_t> manifest;
    std::vector<std::vector<uint8_t>> dex_files;
    std::vector<uint8_t> resources;
};

ActivityResult run_activity_bundle(const ActivityBundle& bundle, const ActivityInput& input = {});
#ifdef PS5DROID_EMBED_ACTIVITY
// Defined by the build-generated source for the selected APK.
ActivityResult run_bundled_activity(const ActivityInput& input);
#endif
ActivityResult run_activity_data(const std::vector<uint8_t>& xml, const std::vector<uint8_t>& dex,
                                 const ActivityInput& input = {});
ActivityResult run_activity(const std::string& apk_path, const ActivityInput& input = {});
ActivityResult interpret_activity(const std::vector<uint8_t>& dex, const std::string& class_name,
                                  const ActivityInput& input = {});

} // namespace ps5droid::android
