// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include "mm3d/rom_region.h"
#include "mm3d/simple_cheats.h"

namespace MM3D::Presence {
enum class Phase { Unknown, MainMenu, FileSelect, Playing, Paused };
struct Snapshot {
    Phase phase = Phase::Unknown;
    std::optional<unsigned> scene, form, day, time, health, capacity, rupees;
    std::chrono::steady_clock::time_point captured{};
};

// Only the emulation callback reads guest memory. The frontend receives a copy.
inline std::mutex snapshot_mutex;
inline Snapshot snapshot;
// Set on every EUR boot, before the emulation callback starts. Only accept the
// exact Restoration binary already fingerprinted by the loader for high refresh.
inline std::atomic_bool european_binary_matches{false};
inline bool entered_file_select = false; // owned by the emulation thread
inline void Publish(Snapshot value) {
    value.captured = std::chrono::steady_clock::now();
    std::lock_guard lock(snapshot_mutex);
    snapshot = value;
}
inline Snapshot Latest() {
    std::lock_guard lock(snapshot_mutex);
    return snapshot;
}
inline void Reset() {
    entered_file_select = false;
    Publish({});
}

inline bool Pointer(std::uint32_t at) {
    return at >= 0x100000 && at <= 0x3ff00000 && !(at & 3);
}

// Verified Restoration layout. Sources: simple_cheats.h, death_penalties.h,
// form_camera.h and the bundled Restoration game/{context,common_data,player}.h.
// No EUR address translation is assumed. Every unsupported layout fails closed.
template <class Memory>
Snapshot Read(Memory& memory, std::uint64_t title) {
    Snapshot result;
    const bool supported =
        title == RomRegion::USA ||
        (title == RomRegion::EUR && RomRegion::EuropeanPreview() && european_binary_matches.load());
    if (!supported || !SimpleCheats::CodeMatches(memory)) {
        entered_file_select = false;
        return result;
    }
    const auto context = memory.Read(0x72f5c0);
    if (!context || !Pointer(*context))
        return result;
    const auto game = memory.Read(*context + 0x16c);
    if (!game || !Pointer(*game))
        return result;
    const auto state = memory.Read(*game + 0x13c);
    if (!state || (*state & 255) != 2)
        return result;
    const auto type = (*state >> 8) & 255;
    if (type == 3 || type == 5) {
        entered_file_select = false;
        result.phase = Phase::MainMenu;
        return result;
    }
    if (type == 6) {
        entered_file_select = true;
        result.phase = Phase::FileSelect;
        return result;
    }
    if (type != 4)
        return result;
    // The title-screen attract sequence also uses Play. Never expose its fake save.
    if (!entered_file_select) {
        result.phase = Phase::MainMenu;
        return result;
    }
    result.phase = Phase::Playing;
    const auto pause = SimpleCheats::Get(memory, *game + 0xaac, 2);
    if (pause && (*pause & 3))
        result.phase = Phase::Paused;
    const auto scene = SimpleCheats::Get(memory, *game + 0x148, 2);
    if (scene && *scene <= 0x74)
        result.scene = *scene;
    const auto actor = memory.Read(*game + 0x20dc);
    if (actor && Pointer(*actor)) {
        const auto id = memory.Read(*actor);
        const auto form = memory.Read(*actor + 0x1fc);
        if (id && (*id & 0xffffff) == 0x020000 && form && (*form >> 24) <= 4)
            result.form = *form >> 24;
    }
    const auto day = memory.Read(0x7751ec);
    if (day && *day >= 1 && *day <= 3) {
        result.day = *day;
        result.time = SimpleCheats::Get(memory, 0x7751f8, 2);
    }
    const auto capacity = SimpleCheats::Get(memory, 0x775312, 2);
    const auto health = SimpleCheats::Get(memory, 0x775314, 2);
    if (capacity && *capacity >= 16 && *capacity <= 320 && !(*capacity % 16) && health &&
        *health <= *capacity) {
        result.capacity = *capacity;
        result.health = *health;
    }
    const auto rupees = SimpleCheats::Get(memory, 0x775318, 2);
    if (rupees && *rupees <= 999)
        result.rupees = *rupees;
    return result;
}
} // namespace MM3D::Presence
