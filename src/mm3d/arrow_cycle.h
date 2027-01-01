// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace MM3D::ArrowCycle {
using U32 = std::uint32_t;
inline std::atomic_bool enabled{false};
constexpr U32 FirstSVC = 0xfffba4;
constexpr U32 TriggerPC = 0x7d4dac; // tst r3, #0x4000 (ZL in Restoration HandleFastArrowSwitch)
constexpr U32 StepPC = 0x7d4dfc;    // add r5, r5, #1
constexpr U32 TriggerWord = 0xe3130901;
constexpr U32 StepWord = 0xe2855001;
constexpr U32 EnterSwitchPC = 0x7d4db4;
constexpr U32 ReturnSwitchPC = 0x7d4f48;
constexpr U32 AfterStepMaskPC = 0x7d4e04; // Skips displaced add + and #3.
constexpr U32 SigStart = 0x7d4d10;
constexpr U32 SigSize = 0x100;
constexpr U32 SigHash = 0xf749f980;
constexpr U32 ButtonR = 0x100;
constexpr U32 ButtonL = 0x200;
constexpr U32 ShoulderMask = ButtonR | ButtonL;

inline U32 Instruction(U32 pc, U32 word) {
    if (pc == TriggerPC && word == TriggerWord) return 0xef000000u | FirstSVC;
    if (pc == StepPC && word == StepWord) return 0xef000000u | (FirstSVC + 1);
    return word;
}

template<class M> bool CodeMatches(M& m) {
    if (m.Read(TriggerPC) != TriggerWord || m.Read(StepPC) != StepWord) return false;
    U32 hash = 2166136261u;
    for (U32 off = 0; off < SigSize; off += 4) {
        const auto word = m.Read(SigStart + off);
        if (!word) return false;
        for (unsigned byte = 0; byte < 4; ++byte)
            hash = (hash ^ ((*word >> (byte * 8)) & 255u)) * 16777619u;
    }
    return hash == SigHash;
}

inline bool Pointer(U32 p, U32 size) {
    return p >= 0x08000000u && !(p & 3u) && p < 0x40000000u && size <= 0x40000000u - p;
}

template<class M> std::optional<unsigned> Byte(M& m, U32 at) {
    const auto w = m.Read(at & ~3u);
    if (!w) return std::nullopt;
    return (*w >> ((at & 3u) * 8u)) & 0xffu;
}

template<class M> bool AimingBow(M& m) {
    const auto root = m.Read(0x72f5c0);
    if (!root || *root < 0x100000u || *root >= 0x3ffffe90u || (*root & 3u)) return false;
    const auto play = m.Read(*root + 0x16c);
    if (!play || *play < 0x100000u || *play >= 0x3fffdf20u || (*play & 3u)) return false;
    const auto state_type = m.Read(*play + 0x13c);
    if (!state_type || (*state_type & 0xffffu) != 0x402u) return false;
    const auto player = m.Read(*play + 0x20dc);
    if (!player || !Pointer(*player, 0x12ccc)) return false;
    const auto actor_id = m.Read(*player);
    if (!actor_id || (*actor_id & 0xffffffu) != 0x020000u) return false;
    const auto flags1 = m.Read(*player + 0x11db0);
    if (!flags1 || (*flags1 & (0x80u | 0x40u | 0x800000u | 0x10000000u | 0x20000000u))) return false;
    const auto current_action = Byte(m, *player + 0x1fb);
    if (!current_action || *current_action < 9u || *current_action > 12u) return false;
    const auto action_type = Byte(m, *player + 0x11df1);
    const auto projectile = m.Read(*player + 0x8e4);
    return (action_type && *action_type == 3u) || (projectile && *projectile != 0u);
}

struct Input {
    U32 previous = 0;
    U32 consumed = 0;
    bool was_enabled = false;
    std::atomic<int> pending{0};

    template<class M> void Filter(M& m, U32& buttons, bool live) {
        const U32 raw = buttons & ShoulderMask;
        const U32 edges = raw & ~previous;
        previous = raw;
        const bool on = enabled.load(std::memory_order_relaxed);
        if (on != was_enabled) consumed |= raw;
        was_enabled = on;
        consumed &= raw;
        if (live && on && AimingBow(m) && CodeMatches(m)) {
            const U32 presses = edges & ~consumed;
            consumed |= raw;
            if (presses && raw != ShoulderMask) {
                pending.store((presses & ButtonL) ? -1 : 1, std::memory_order_relaxed);
            }
        } else {
            pending.store(0, std::memory_order_relaxed);
        }
        // Keep a held cycle shoulder masked so releasing or exiting aim cannot trigger L/R.
        buttons &= ~consumed;
    }

    int TakeDirection() {
        return pending.exchange(0, std::memory_order_relaxed);
    }
};

inline Input input;

struct Hook {
    int direction = 1;

    template<class R> void Handle(R& r, U32 svc, Input& control = input) {
        if (svc == FirstSVC) {
            const bool zl = (r[3] & 0x4000u) != 0u;
            const int queued = enabled.load(std::memory_order_relaxed) ? control.TakeDirection() : 0;
            if (zl) {
                direction = 1;
                r[15] = EnterSwitchPC;
            } else if (queued != 0) {
                direction = queued < 0 ? -1 : 1;
                r[15] = EnterSwitchPC;
            } else {
                direction = 1;
                r[15] = ReturnSwitchPC;
            }
        } else if (svc == FirstSVC + 1) {
            const U32 step = direction < 0 ? 3u : 1u;
            r[5] = (r[5] + step) & 3u;
            r[15] = AfterStepMaskPC;
        }
    }
};
} // namespace MM3D::ArrowCycle
