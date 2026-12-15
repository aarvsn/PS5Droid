#pragma once

#include <cstdint>
#include <functional>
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
};

// Called after a completed lifecycle event. Return a button number or zero to exit.
using ActivityInput = std::function<unsigned(const ActivityResult&)>;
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
