// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>

namespace MM3D::AndroidCast {
enum Mode { Off, SingleScreen, TopScreen };
inline std::atomic_int mode{Off};
inline std::atomic_bool native_dual_screen{false};
inline std::atomic_bool lower_touch_down{false};
inline std::atomic<std::chrono::steady_clock::time_point> lower_touch_release{};

inline void ObserveLowerTouch(bool down) {
    if (!down) lower_touch_release.store(std::chrono::steady_clock::now());
    lower_touch_down.store(down);
}

inline bool LowerTouchActive() {
    return lower_touch_down.load() ||
           std::chrono::steady_clock::now() - lower_touch_release.load() <
               std::chrono::milliseconds{150};
}

inline void ResetLowerTouch() {
    lower_touch_down.store(false);
    lower_touch_release.store({});
}

inline bool UsesNativeLowerScreen() {
    return native_dual_screen.load() || mode.load() == TopScreen;
}

struct LowerScreen {
    unsigned x, y, width, height;
};

inline constexpr LowerScreen LowerScreenBounds(unsigned width, unsigned height, bool stretch) {
    const bool portrait = height > width;
    const unsigned available_width = portrait ? width : width * 48 / 100;
    const unsigned available_height = height * (portrait ? 48 : 86) / 100;
    const unsigned picture_width = stretch ? available_width :
        std::min(available_width, available_height * 4 / 3);
    const unsigned picture_height = stretch ? available_height : picture_width * 3 / 4;
    const unsigned panel_y = portrait ? 0 : (height - available_height) / 2;
    return {(width - picture_width) / 2, panel_y + (available_height - picture_height) / 2,
            picture_width, picture_height};
}
}
