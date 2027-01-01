// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>

namespace MM3D::MovementAssists {
using U32 = std::uint32_t;
inline std::atomic_bool roll_dash{false};
inline std::atomic_bool swim_burst{false};
inline std::atomic_bool climb_hop{false};

// Restoration US Rev 1 roll-dash sites: engage MM3D's native 1.5x Bunny Hood
// run path when holding A through a human roll into a run.
constexpr U32 FirstSVC = 0xfffba8;
constexpr U32 DashInputPC = 0x1fa0a0;
constexpr U32 DashSpeedPC = 0x23208c;
constexpr U32 DashInputWord = 0xe59f3144; // ldr r3, [pc, #324] -> 0x68d5c4
constexpr U32 DashSpeedWord = 0xe5d4020b; // ldrb r0, [r4, #0x20b]
constexpr U32 DashInputLiteral = 0x68d5c4;
constexpr U32 PadButtonsAddr = 0x7ac234;
constexpr U32 RollAction = 0x20fa40;
constexpr U32 RunAction = 0x231ff4;
constexpr U32 IdleAction = 0x1fcb34;
constexpr U32 ClimbAction = 0x1e5230;
constexpr U32 BlockedFlags = 0x80u | 0x40u | 0x800000u | 0x10000000u | 0x20000000u;

struct Signature { U32 start, size, hash; };
constexpr Signature InputSig{0x1fa080, 0x50, 0x22a3e2fd};
constexpr Signature SpeedSig{0x232074, 0x48, 0x8434082b};

inline U32 Instruction(U32 pc, U32 word) {
    if (pc == DashInputPC && word == DashInputWord) return 0xef000000u | FirstSVC;
    if (pc == DashSpeedPC && word == DashSpeedWord) return 0xef000000u | (FirstSVC + 1);
    return word;
}

template<class M> bool HashMatches(M& m, const Signature& sig) {
    U32 hash = 2166136261u;
    for (U32 off = 0; off < sig.size; off += 4) {
        const auto word = m.Read(sig.start + off);
        if (!word) return false;
        for (unsigned byte = 0; byte < 4; ++byte)
            hash = (hash ^ ((*word >> (byte * 8)) & 255u)) * 16777619u;
    }
    return hash == sig.hash;
}

template<class M> bool CodeMatches(M& m) {
    return m.Read(DashInputPC) == DashInputWord &&
           m.Read(DashSpeedPC) == DashSpeedWord &&
           HashMatches(m, InputSig) &&
           HashMatches(m, SpeedSig);
}

inline bool Pointer(U32 p, U32 size) {
    return p >= 0x08000000u && !(p & 3u) && p < 0x40000000u && size <= 0x40000000u - p;
}

struct RollDashState {
    U32 actor = 0;
    U32 previous = 0;
    bool active = false;

    template<class M> void Observe(M& m, U32 player) {
        if (!roll_dash.load(std::memory_order_relaxed) || !Pointer(player, 0x11e50)) {
            *this = {};
            return;
        }
        if (actor != player) {
            *this = {};
            actor = player;
        }
        const U32 action = m.Read(player + 0xe14).value_or(0);
        const U32 buttons = m.Read(PadButtonsAddr).value_or(0);
        if (!(buttons & 1u)) {
            active = false;
        } else if (action == RollAction) {
            active = (m.Read(player + 0x11e4c).value_or(~0u) >> 16) == 0u;
        } else if (action != RunAction && !(previous == RollAction && action == IdleAction)) {
            active = false;
        }
        previous = action;
    }

    template<class M, class R> void Handle(M& m, R& r, U32 svc) {
        if (svc == FirstSVC) {
            Observe(m, r[4]);
            r[3] = DashInputLiteral;
        } else if (svc == FirstSVC + 1) {
            const U32 addr = r[4] + 0x20bu;
            const U32 word = m.Read(addr & ~3u).value_or(0);
            U32 mask = (word >> ((addr & 3u) * 8u)) & 0xffu;
            if (active && roll_dash.load(std::memory_order_relaxed) && actor == r[4])
                mask = 4u; // Native 1.5x Bunny Hood run speed path.
            r[0] = mask;
        }
    }
};

// Timed bursts for Swim Burst (B while surface swimming) and Climb Hop
// (B while climbing ladders/vines). Consumed by MovementSpeed hooks.
struct BurstInput {
    static constexpr U32 ButtonB = 0x2u;
    static constexpr std::int64_t SwimDurationUs = 360000;
    static constexpr std::int64_t SwimCooldownUs = 420000;
    static constexpr float SwimMultiplier = 1.85f;
    static constexpr std::int64_t ClimbDurationUs = 280000;
    static constexpr std::int64_t ClimbCooldownUs = 340000;
    static constexpr float ClimbMultiplier = 2.25f;

    bool prev_b = false;
    std::int64_t last_us = 0;
    std::int64_t swim_reuse_us = 0;
    std::int64_t climb_reuse_us = 0;
    std::atomic<U32> swim_actor{0};
    std::atomic<std::int64_t> swim_until_us{0};
    std::atomic<U32> climb_actor{0};
    std::atomic<std::int64_t> climb_until_us{0};

    void Reset() {
        swim_actor.store(0, std::memory_order_relaxed);
        swim_until_us.store(0, std::memory_order_relaxed);
        climb_actor.store(0, std::memory_order_relaxed);
        climb_until_us.store(0, std::memory_order_relaxed);
    }

    template<class M> void Filter(M& m, U32 buttons, bool live, std::int64_t now_us) {
        const bool down = (buttons & ButtonB) != 0u;
        const bool press = down && !prev_b;
        prev_b = down;
        if (!live || now_us < last_us) {
            Reset();
            swim_reuse_us = 0;
            climb_reuse_us = 0;
            last_us = now_us;
            return;
        }
        last_us = now_us;
        const bool want_swim = swim_burst.load(std::memory_order_relaxed);
        const bool want_climb = climb_hop.load(std::memory_order_relaxed);
        if (!want_swim) swim_until_us.store(0, std::memory_order_relaxed);
        if (!want_climb) climb_until_us.store(0, std::memory_order_relaxed);
        if (!press || (!want_swim && !want_climb)) return;

        const auto root = m.Read(0x72f5c0);
        if (!root || *root < 0x100000u || *root >= 0x3ffffe90u || (*root & 3u)) return;
        const auto play = m.Read(*root + 0x16c);
        if (!play || *play < 0x100000u || *play >= 0x3fffdf20u || (*play & 3u)) return;
        const auto type = m.Read(*play + 0x13c);
        if (!type || (*type & 0xffffu) != 0x402u) return;
        const auto player = m.Read(*play + 0x20dc);
        if (!player || !Pointer(*player, 0x12ccc)) return;
        const auto actor_id = m.Read(*player);
        if (!actor_id || (*actor_id & 0xffffffu) != 0x020000u) return;
        const auto flags1 = m.Read(*player + 0x11db0);
        const auto flags2 = m.Read(*player + 0x11db4);
        const auto flags3 = m.Read(*player + 0x11db8);
        const auto ground = m.Read(*player + 0x94);
        if (!flags1 || !flags2 || !flags3 || !ground || (*flags1 & BlockedFlags)) return;

        if (want_swim && now_us >= swim_reuse_us &&
            (*flags1 & 0x08000000u) && !(*ground & 1u) &&
            !(*flags2 & 0x400u) && !(*flags3 & 0x8000u)) {
            swim_actor.store(*player, std::memory_order_relaxed);
            swim_until_us.store(now_us + SwimDurationUs, std::memory_order_relaxed);
            swim_reuse_us = now_us + SwimCooldownUs;
        }
        if (want_climb && now_us >= climb_reuse_us) {
            const auto action = m.Read(*player + 0xe14);
            if (action && *action == ClimbAction) {
                climb_actor.store(*player, std::memory_order_relaxed);
                climb_until_us.store(now_us + ClimbDurationUs, std::memory_order_relaxed);
                climb_reuse_us = now_us + ClimbCooldownUs;
            }
        }
    }

    float SwimFactor(U32 player, std::int64_t now_us) const {
        if (!swim_burst.load(std::memory_order_relaxed)) return 1.f;
        if (player && swim_actor.load(std::memory_order_relaxed) == player &&
            now_us <= swim_until_us.load(std::memory_order_relaxed))
            return SwimMultiplier;
        return 1.f;
    }

    float ClimbFactor(U32 player, std::int64_t now_us) const {
        if (!climb_hop.load(std::memory_order_relaxed)) return 1.f;
        if (player && climb_actor.load(std::memory_order_relaxed) == player &&
            now_us <= climb_until_us.load(std::memory_order_relaxed))
            return ClimbMultiplier;
        return 1.f;
    }
};

inline BurstInput burst_input;
} // namespace MM3D::MovementAssists
