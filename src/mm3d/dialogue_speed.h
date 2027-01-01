// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace MM3D::DialogueSpeed {
using U32 = std::uint32_t;
// 0 = Normal, 1 = 2x, 2 = Instant.
inline std::atomic<int> mode{0};
constexpr U32 SVC = 0xfffba0;
constexpr U32 PC = 0x1d866c;
constexpr U32 Word = 0xee210a00; // vmul.f32 s0, s2, s0
constexpr U32 SigStart = 0x1d8624;
constexpr U32 SigSize = 0x98;
constexpr U32 SigHash = 0xf30a1d23;

inline U32 Instruction(U32 pc, U32 word) {
    return pc == PC && word == Word ? (0xef000000u | SVC) : word;
}

template<class M> bool CodeMatches(M& m) {
    if (m.Read(PC) != Word) return false;
    U32 hash = 2166136261u;
    for (U32 off = 0; off < SigSize; off += 4) {
        const auto word = m.Read(SigStart + off);
        if (!word) return false;
        for (unsigned byte = 0; byte < 4; ++byte)
            hash = (hash ^ ((*word >> (byte * 8)) & 255u)) * 16777619u;
    }
    return hash == SigHash;
}

// Displaced vmul.f32 s0, s2, s0 inside the MessageWindow text parser's
// active reveal case (state == 1). Only positive reveal increments are
// scaled; control codes, waits, choices, and native instant skip stay stock.
template<class F> void Apply(F& f, int speed_mode) {
    const float s0 = std::bit_cast<float>(f[0]);
    const float s2 = std::bit_cast<float>(f[2]);
    float delta = s2 * s0;
    if (std::isfinite(delta) && delta > 0.f && delta < 1000.f) {
        if (speed_mode == 1) {
            delta *= 2.f;
        } else if (speed_mode == 2) {
            // Native instruction 0x1d867c treats delta <= 0 as instant (99999.0f).
            delta = 0.f;
        }
    }
    f[0] = std::bit_cast<U32>(delta);
}
} // namespace MM3D::DialogueSpeed
