#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ps5droid::android {

// Host-only, single-Activity experiment. A failed run never publishes partial UI.
struct ActivityResult {
    std::string activity, title, text, error;
};

ActivityResult run_activity(const std::string& apk_path);
ActivityResult interpret_activity(const std::vector<uint8_t>& dex, const std::string& class_name);

} // namespace ps5droid::android
