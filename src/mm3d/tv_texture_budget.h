// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>

namespace MM3D {

struct TVTextureBudget {
    std::uint64_t decoded_mib;
    std::uint64_t resident_mib;
    unsigned idle_frames;
    unsigned uploads_per_frame;
    bool pause_decoding;
};

constexpr TVTextureBudget TextureBudgetForTV(std::uint64_t footprint_mib,
                                             std::uint64_t available_mib) {
    if (footprint_mib >= 1920 || available_mib < 128)
        return {16, 128, 4, 1, true};
    if (footprint_mib >= 1792 || available_mib < 256)
        return {16, 128, 4, 1, false};
    if (footprint_mib >= 1536 || available_mib < 512)
        return {32, 192, 12, 1, false};
    return {96, 256, 45, 2, false};
}

} // namespace MM3D
