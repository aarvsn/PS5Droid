#pragma once

#include "android/activity_host.h"
#include "platform/display.h"

namespace ps5droid::ui {

// Keep the pad state across screens and callbacks so a held Cross activates once.
class ActivityScreen {
  public:
    ActivityScreen(platform::DisplayBackend& display, platform::InputBackend& input,
                   platform::PadState& previous)
        : display_(display), input_(input), previous_(previous) {}

    unsigned interact(const android::ActivityResult& frame);
    bool exiting() const { return exiting_; }

  private:
    platform::DisplayBackend& display_;
    platform::InputBackend& input_;
    platform::PadState& previous_;
    size_t selected_ = 0;
    bool exiting_ = false;
};

} // namespace ps5droid::ui
