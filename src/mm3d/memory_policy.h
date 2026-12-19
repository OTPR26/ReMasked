// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>

namespace MM3D::MemoryPolicy {

inline std::atomic<bool> low_ram_mode{false};

inline void SetLowRamMode(bool enabled) noexcept {
    low_ram_mode.store(enabled, std::memory_order_relaxed);
}

inline bool LowRamMode() noexcept {
    return low_ram_mode.load(std::memory_order_relaxed);
}

// Vulkan host-visible upload staging buffer size.
// On Android, Azahar's desktop default of 512 MiB causes immediate memory
// pressure and OOM crashes on 3-4 GB devices; 128 MiB default (64 MiB in
// Low-RAM mode) handles normal gameplay and texture streaming cleanly.
inline std::uint64_t UploadBufferBytes(bool android_platform, bool low_ram) noexcept {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (android_platform) {
        return (low_ram ? 64ULL : 128ULL) * kMiB;
    }
    return (low_ram ? 128ULL : 512ULL) * kMiB;
}

inline std::uint64_t UploadBufferBytes() noexcept {
#ifdef ANDROID
    return UploadBufferBytes(true, LowRamMode());
#else
    return UploadBufferBytes(false, LowRamMode());
#endif
}

inline std::uint64_t StreamBufferBytes(bool android_platform, bool low_ram) noexcept {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (android_platform) {
        return (low_ram ? 16ULL : 32ULL) * kMiB;
    }
    return (low_ram ? 32ULL : 64ULL) * kMiB;
}

inline std::uint64_t StreamBufferBytes() noexcept {
#ifdef ANDROID
    return StreamBufferBytes(true, LowRamMode());
#else
    return StreamBufferBytes(false, LowRamMode());
#endif
}

// VMA preferredLargeHeapBlockSize (0 keeps VMA's 256 MiB desktop default).
inline std::uint64_t VmaLargeHeapBlockBytes(bool android_platform, bool low_ram) noexcept {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (android_platform) {
        return (low_ram ? 16ULL : 32ULL) * kMiB;
    }
    return low_ram ? 32ULL * kMiB : 0ULL;
}

inline std::uint64_t VmaLargeHeapBlockBytes() noexcept {
#ifdef ANDROID
    return VmaLargeHeapBlockBytes(true, LowRamMode());
#else
    return VmaLargeHeapBlockBytes(false, LowRamMode());
#endif
}

inline std::uint64_t ImageMemoryBlockBytes(bool android_platform, bool low_ram) noexcept {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (android_platform && low_ram) {
        return 32ULL * kMiB;
    }
    return 64ULL * kMiB;
}

inline std::uint64_t ImageMemoryBlockBytes() noexcept {
#ifdef ANDROID
    return ImageMemoryBlockBytes(true, LowRamMode());
#else
    return ImageMemoryBlockBytes(false, LowRamMode());
#endif
}

inline std::uint32_t MaxCustomTextureDimension() noexcept {
    return LowRamMode() ? 2048U : 0U;
}

inline bool AllowHighResPause(bool setting_enabled) noexcept {
    return setting_enabled && !LowRamMode();
}

// Halves an RGBA8 image repeatedly with a 2x2 box filter until both dimensions
// fit within max_dim (power-of-two friendly and preserves transparency cleanly).
inline bool DownscaleRgba8ToMaxDimension(std::vector<std::uint8_t>& rgba,
                                         std::uint32_t& width,
                                         std::uint32_t& height,
                                         std::uint32_t max_dim) {
    if (max_dim == 0U || width == 0U || height == 0U ||
        (width <= max_dim && height <= max_dim)) {
        return false;
    }
    if (rgba.size() < static_cast<std::size_t>(width) * height * 4U) {
        return false;
    }
    bool changed = false;
    while ((width > max_dim || height > max_dim) && (width > 1U || height > 1U)) {
        const std::uint32_t next_w = std::max<std::uint32_t>(1U, width / 2U);
        const std::uint32_t next_h = std::max<std::uint32_t>(1U, height / 2U);
        std::vector<std::uint8_t> dst(static_cast<std::size_t>(next_w) * next_h * 4U);
        for (std::uint32_t y = 0; y < next_h; ++y) {
            const std::uint32_t sy0 = std::min(y * 2U, height - 1U);
            const std::uint32_t sy1 = std::min(sy0 + 1U, height - 1U);
            for (std::uint32_t x = 0; x < next_w; ++x) {
                const std::uint32_t sx0 = std::min(x * 2U, width - 1U);
                const std::uint32_t sx1 = std::min(sx0 + 1U, width - 1U);
                const std::size_t p00 = (static_cast<std::size_t>(sy0) * width + sx0) * 4U;
                const std::size_t p10 = (static_cast<std::size_t>(sy0) * width + sx1) * 4U;
                const std::size_t p01 = (static_cast<std::size_t>(sy1) * width + sx0) * 4U;
                const std::size_t p11 = (static_cast<std::size_t>(sy1) * width + sx1) * 4U;
                const std::size_t out = (static_cast<std::size_t>(y) * next_w + x) * 4U;
                for (std::size_t c = 0; c < 4U; ++c) {
                    const std::uint32_t sum =
                        rgba[p00 + c] + rgba[p10 + c] + rgba[p01 + c] + rgba[p11 + c];
                    dst[out + c] = static_cast<std::uint8_t>((sum + 2U) / 4U);
                }
            }
        }
        rgba = std::move(dst);
        width = next_w;
        height = next_h;
        changed = true;
    }
    return changed;
}

} // namespace MM3D::MemoryPolicy
