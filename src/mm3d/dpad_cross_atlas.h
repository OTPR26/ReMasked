// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace MM3D::DpadCrossAtlas {

constexpr unsigned Width = 512;
constexpr unsigned Height = 256;
constexpr unsigned CrossX = 40;
constexpr unsigned CrossY = 40;
constexpr unsigned CrossSize = 26;
constexpr unsigned QuietX = 301;
constexpr unsigned QuietY = 1;
constexpr unsigned DotX = 58;
constexpr unsigned DotY = 51;
constexpr unsigned DotSize = 3;
constexpr unsigned AuthoredQuietX = 193;
constexpr unsigned AuthoredQuietY = 1;

constexpr bool IsHudAtlas(std::uint64_t hash) {
    return hash == 0x0d012e5ac6d2eb36ULL || hash == 0xa4890349af9fffb4ULL ||
           hash == 0xe2cebcb19da2608fULL;
}

constexpr bool SupportsImage(unsigned width, unsigned height, std::size_t bytes) {
    return width >= Width && width % Width == 0 && height == Height * (width / Width) &&
           bytes >= std::size_t(width) * height * 4;
}

// The quiet cross belongs to the HUD even when replacement textures are off.
// Reserve an empty part of the atlas and derive it from the existing cross.
inline void AddQuietCross(std::span<std::uint8_t> pixels, unsigned width, unsigned height,
                          bool top_down) {
    if (!SupportsImage(width, height, pixels.size())) {
        return;
    }
    const unsigned scale = width / Width;
    const auto pixel = [&](unsigned x, unsigned y) {
        const auto row = top_down ? y : height - 1 - y;
        return pixels.data() + (std::size_t(row) * width + x) * 4;
    };
    const auto is_dot = [&](unsigned x, unsigned y) {
        return x >= (DotX - CrossX) * scale && x < (DotX - CrossX + DotSize) * scale &&
               y >= (DotY - CrossY) * scale && y < (DotY - CrossY + DotSize) * scale;
    };
    // Retain the exact clean artwork when an installed pack already contains it.
    const auto has_authored_quiet = [&] {
        for (unsigned y = 0; y < CrossSize * scale; ++y) {
            for (unsigned x = 0; x < CrossSize * scale; ++x) {
                const auto* calling = pixel(CrossX * scale + x, CrossY * scale + y);
                const auto* quiet = pixel(AuthoredQuietX * scale + x, AuthoredQuietY * scale + y);
                if (is_dot(x, y) ? quiet[3] > calling[3] :
                    (quiet[3] != calling[3] || (quiet[3] && !std::equal(quiet, quiet + 3, calling)))) {
                    return false;
                }
            }
        }
        return pixel((AuthoredQuietX + DotX - CrossX + 1) * scale,
                     (AuthoredQuietY + DotY - CrossY + 1) * scale)[3] == 0;
    }();
    const unsigned source_x = has_authored_quiet ? AuthoredQuietX : CrossX;
    const unsigned source_y = has_authored_quiet ? AuthoredQuietY : CrossY;
    for (unsigned y = 0; y < CrossSize * scale; ++y) {
        std::copy_n(pixel(source_x * scale, source_y * scale + y), CrossSize * scale * 4,
                    pixel(QuietX * scale, QuietY * scale + y));
    }
    if (has_authored_quiet) {
        return;
    }
    // Only the red indicator sits in this transparent part of the cross.
    for (unsigned y = 0; y < DotSize * scale; ++y) {
        std::fill_n(pixel((QuietX + DotX - CrossX) * scale,
                          (QuietY + DotY - CrossY) * scale + y),
                    DotSize * scale * 4, 0);
    }
}

} // namespace MM3D::DpadCrossAtlas
