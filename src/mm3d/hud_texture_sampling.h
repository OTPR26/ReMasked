// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "mm3d/dpad_cross_atlas.h"
#include "video_core/custom_textures/material.h"
#include "video_core/pica/regs_texturing.h"

namespace MM3D {
template <class Surface>
bool ApplyHudTextureSampling(const Surface& surface, Pica::TexturingRegs::TextureConfig& config) {
    if (!surface.IsCustom() || !surface.material ||
        !DpadCrossAtlas::IsHudAtlas(surface.material->hash)) {
        return false;
    }
    using Filter = Pica::TexturingRegs::TextureConfig::TextureFilter;
    config.min_filter.Assign(Filter::Linear);
    config.mag_filter.Assign(Filter::Linear);
    return true;
}
} // namespace MM3D
