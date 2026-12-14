#include "ui/activity_screen.h"

#include <algorithm>

#include "platform/platform.h"
#include "ui/bitmap_font.h"

namespace ps5droid::ui {
namespace {
constexpr size_t kRows = 13;
constexpr platform::Rgba kNormal{220, 225, 235, 255};
constexpr platform::Rgba kFocus{255, 210, 80, 255};
constexpr platform::Rgba kAccent{90, 200, 250, 255};

// Keep text within the 1080p safe area. Map unsupported code points once per
// character, including common mathematical symbols in Android button labels.
std::string caption(const std::string& text, size_t limit) {
    std::string result;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = text[i];
        if ((c & 0xc0) == 0x80)
            continue;
        if (result.size() == limit) {
            result.replace(limit - 3, 3, "...");
            break;
        }
        if (text.compare(i, 3, "−") == 0 || text.compare(i, 3, "—") == 0)
            result += '-';
        else if (text.compare(i, 2, "×") == 0)
            result += 'X';
        else
            result += font8x8_glyph(text[i]) ? text[i] : '_';
    }
    return result;
}
} // namespace

unsigned ActivityScreen::interact(const android::ActivityResult& frame) {
    const auto& widgets = frame.widgets;
    size_t count = widgets.size();
    if (selected_ >= count)
        selected_ = 0;
    const auto title = caption(
        frame.error.empty() ? (frame.title.empty() ? frame.activity : frame.title) : "APK ERROR",
        46);
    std::vector<std::string> rows;
    if (!frame.error.empty())
        rows.push_back(caption(frame.error, 85));
    else if (widgets.empty())
        rows.emplace_back("EMPTY LAYOUT");
    for (const auto& widget : widgets) {
        auto text = caption(widget.text, 80);
        if (widget.button)
            text = "[ " + text + " ]";
        rows.push_back(text);
    }
    // Present only when the content or selection changes. VideoOut retains
    // the last submitted frame while the controller is idle.
    bool dirty = true;
    for (;;) {
        if (dirty) {
            auto* fb = display_.front_buffer();
            if (!fb) {
                exiting_ = true;
                return 0;
            }
            fb->clear({16, 18, 26, 255});
            render_text_centered(fb, 65, title, kAccent, 4);
            size_t first = selected_ / kRows * kRows;
            for (size_t i = first; i < std::min(first + kRows, rows.size()); ++i) {
                bool focus = i == selected_ && count;
                int y = 190 + static_cast<int>(i - first) * 56;
                render_text(fb, 200, y, rows[i], focus ? kFocus : kNormal, 2);
                if (focus)
                    render_text(fb, 145, y, "+", kFocus, 2);
            }
            if (count > kRows)
                render_text(fb, 145, 930,
                            std::to_string(selected_ + 1) + " / " + std::to_string(count), kAccent,
                            2);
            render_text(fb, 145, 990, "DPAD: MOVE  CROSS: SELECT  CIRCLE: BACK  OPTIONS: EXIT",
                        kNormal, 2);
            if (!display_.present()) {
                exiting_ = true;
                return 0;
            }
            dirty = false;
        }
        platform::PadState pad{};
        if (input_.poll(&pad) && pad.connected) {
            auto last = previous_;
            previous_ = pad;
            if (pad.options && !last.options) {
                exiting_ = true;
                return 0;
            }
            if (pad.circle && !last.circle)
                return 0;
            if (count && pad.cross && !last.cross && widgets[selected_].action)
                return widgets[selected_].action;
            if (count && ((pad.down && !last.down) || (pad.up && !last.up))) {
                selected_ = (selected_ + (pad.down ? 1 : count - 1)) % count;
                dirty = true;
            }
        }
        platform::sleep_ns(8000000);
    }
}
} // namespace ps5droid::ui
