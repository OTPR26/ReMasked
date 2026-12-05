// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include <optional>

namespace MM3D::SunDepth {

// Verified MM3D US code/framebuffer signature. This is a title-specific
// approximation of depth reads, not a general GPU memory coherency policy.
inline constexpr std::uint32_t depth_paddr = 0x18537fc0;
inline constexpr std::uint32_t depth_vaddr = 0x1f537fc0;
inline constexpr std::uint32_t depth_width = 512;
inline constexpr std::uint32_t depth_height = 400;
inline constexpr std::uint32_t depth_bytes = depth_width * depth_height * 4;
inline constexpr std::uint32_t row_bytes = depth_width * 8 * 4;
inline constexpr std::uint32_t snapshot_bytes = 3 * row_bytes;
inline constexpr std::uint64_t max_age = 2; // Native swaps, not host milliseconds.
inline std::atomic<std::uint64_t> frame{0}, epoch{1};

struct ReadOverride {
    std::uint32_t paddr;
    std::optional<std::uint32_t> value;
};
inline thread_local ReadOverride* active_read = nullptr;

class ReadOverrideScope {
    ReadOverride* previous;
public:
    explicit ReadOverrideScope(ReadOverride& read) : previous(active_read) {
        active_read = &read;
    }
    ~ReadOverrideScope() { active_read = previous; }
    ReadOverrideScope(const ReadOverrideScope&) = delete;
    ReadOverrideScope& operator=(const ReadOverrideScope&) = delete;
};

// Invert the guest Morton-order tile address using the same bottom-up row
// orientation as VideoCore::MortonCopy. The shader returns linear D24S8.
constexpr std::uint32_t LinearWordIndex(std::uint32_t byte_offset, std::uint32_t rows) {
    const auto tile = byte_offset / 256;
    const auto morton = (byte_offset % 256) / 4;
    const auto x = (morton & 1u) | ((morton >> 1) & 2u) | ((morton >> 2) & 4u);
    const auto y = ((morton >> 1) & 1u) | ((morton >> 2) & 2u) | ((morton >> 3) & 4u);
    return (rows * 8 - 1 - ((tile / (depth_width / 8)) * 8 + y)) * depth_width +
           (tile % (depth_width / 8)) * 8 + x;
}

constexpr std::uint32_t GuestDepthWord(std::uint32_t word) {
    return std::rotr(word, 8);
}

} // namespace MM3D::SunDepth
