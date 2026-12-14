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
ActivityResult run_activity(const std::string& apk_path, const ActivityInput& input = {});
ActivityResult interpret_activity(const std::vector<uint8_t>& dex, const std::string& class_name,
                                  const ActivityInput& input = {});

} // namespace ps5droid::android
