// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <span>
#include "mm3d/rom_region.h"
namespace MM3D::PlayerSettings {
// Render thread requests; the frontend applies/saves through its settings API.
inline std::atomic<int> resolution{4}, volume{100}, vsync{1}, cache{1};
inline std::atomic<int> set_resolution{-1}, set_volume{-1}, set_vsync{-1}, set_cache{-1};
inline std::atomic<int> hardware_shaders{0}, set_hardware_shaders{-1};
inline std::atomic<int> async_shaders{0}, set_async_shaders{-1};
inline std::atomic<int> textures{0}, set_textures{-1};
inline std::atomic<bool> open_textures{false};
// Frontend signals after the shader/loading screen has faded away.
inline std::atomic<bool> startup_hint_requested{false};
// Native CFG language IDs; requests are applied on the emulation thread.
inline std::atomic<int> game_language{1}, set_game_language{-1};
inline std::atomic<int> game_language_status{0}; // 0 idle, 1 pending, 2 saved, 3 failed
struct GameLanguageOption {
    int id;
    const char* name;
};
inline constexpr std::array game_language_options{
    GameLanguageOption{1, "English"}, GameLanguageOption{2, "Français"},
    GameLanguageOption{5, "Español"}, GameLanguageOption{3, "Deutsch"},
    GameLanguageOption{4, "Italiano"},
};
inline std::span<const GameLanguageOption> GameLanguageOptions() {
    const std::span<const GameLanguageOption> options{game_language_options};
    return RomRegion::EuropeanPreview() ? options : options.first(3);
}
inline bool SupportedLanguage(int value) {
    return std::ranges::any_of(GameLanguageOptions(),
                               [value](const auto& option) { return option.id == value; });
}
inline std::atomic<bool> fullscreen_shortcut{false}, textures_shortcut{false};
inline std::atomic<bool> mod_setup_requested{false};
inline std::atomic<bool> controls{false}, fullscreen{false}, quit{false}, about{false};
}
