// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#if defined(__ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__)
#include <TargetConditionals.h>
#include <cstring>
#include <sys/sysctl.h>
#endif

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

// Measure the process limit from footprint plus remaining headroom. Using the
// limit, rather than just free bytes, avoids shrinking as the cache fills.
constexpr TVTextureBudget SampledTVTextureBudget(bool eligible, std::uint64_t footprint,
                                                 std::uint64_t headroom,
                                                 std::uint64_t pressure_floor) {
    const auto limit = footprint + headroom;
    if (!eligible || limit <= 2048)
        return TextureBudgetForTV(std::max(footprint, pressure_floor), headroom);

    const auto extra = limit - 2048;
    const auto relative = footprint - std::min(footprint, extra);
    auto budget = TextureBudgetForTV(std::max(relative, pressure_floor), headroom);
    if (pressure_floor || headroom < 768)
        return budget;

    // Spend at most half of the additional grant across CPU and GPU caches.
    // Leave the rest for the emulator, driver, staging and scene transitions.
    const auto cache_extra = std::min<std::uint64_t>(extra / 2, 2048);
    budget.decoded_mib += cache_extra / 4;
    budget.resident_mib += cache_extra - cache_extra / 4;
    return budget;
}

#if defined(__ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__)
inline bool TVSupportsExpandedTextureCache() {
#if !TARGET_OS_SIMULATOR
    static const bool supported = [] {
        if (__builtin_available(tvOS 27.3, *)) {
            char model[64]{};
            std::size_t length = sizeof(model);
            return sysctlbyname("hw.machine", model, &length, nullptr, 0) == 0 &&
                   std::strcmp(model, "AppleTV18,1") == 0;
        }
        return false;
    }();
    return supported;
#else
    return false;
#endif
}
#endif

constexpr TVTextureBudget TextureBudgetForIOS(std::uint64_t footprint_mib,
                                              std::uint64_t available_mib) {
    if (available_mib < 128)
        return {16, 128, 4, 1, true};
    if (available_mib < 256)
        return {16, 128, 4, 1, false};
    if (available_mib < 512)
        return {32, 192, 12, 1, false};
    if (available_mib < 1024 || footprint_mib >= 2048)
        return {96, 320, 30, 2, false};
    return {192, 512, 90, 4, false};
}

inline TVTextureBudget TextureBudgetForApple(std::uint64_t footprint_mib,
                                                std::uint64_t available_mib) {
#if defined(__ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__)
    return SampledTVTextureBudget(TVSupportsExpandedTextureCache(), footprint_mib, available_mib, 0);
#else
    return TextureBudgetForIOS(footprint_mib, available_mib);
#endif
}

} // namespace MM3D
