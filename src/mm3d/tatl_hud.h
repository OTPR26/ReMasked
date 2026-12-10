// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mm3d/dpad_cross_atlas.h"
#include "mm3d/native_inventory.h"
#include "mm3d/tatl_reminders.h"
#include "mm3d/touch_hud.h"

namespace MM3D::TatlHud {
using NativeInventory::U32;
using NativeInventory::Named;
using NativeInventory::Pointer;

template<class M, class PlayerHud, class Bounds>
void PlaceCue(M& m, PlayerHud& player_hud, Bounds& right_slot, const std::vector<U32>& nodes,
              bool hud, bool hud2, const TouchHud::State& touch) {
    auto& helper = player_hud.helper;
    using Write = NativeInventory::Hook::Write;
    if (!hud && !hud2) return;
    const auto calling = TatlReminders::Calling(m);
    if (!calling) return;
    const auto find = [&](const char* name) {
        for (auto n : nodes) if (Named(m, n, name)) return n;
        return U32{0};
    };
    const auto geometry = [&](U32 node) -> U32 {
        const auto geo = m.Read(node + 0x28);
        const auto kind = geo && Pointer(*geo, 0x38) ? m.Read(*geo + 4) : std::nullopt;
        return kind && (*kind & 0xffff) == 6 ? *geo : 0;
    };
    std::vector<Write> writes;
    const auto word = [](float value) { return std::bit_cast<U32>(value); };
    const auto stage = [&](U32 at, float value) {
        return helper.Stage(m, writes, at, word(value));
    };
    if (hud2) {
        const auto right = find("icon_r_container");
        right_slot = {};
        if (right) {
            // ItemIcon's image is centered on its slot origin. This stays
            // valid while the call hides the instrument or its art is absent.
            const auto x = m.Read(right + 0xec), y = m.Read(right + 0xfc);
            if (x && y) {
                const float cx = std::bit_cast<float>(*x), cy = std::bit_cast<float>(*y);
                if (std::isfinite(cx) && std::isfinite(cy)) right_slot.Add(cx, cy);
            }
        }
        if (!*calling) {
            using namespace DpadCrossAtlas;
#ifdef IOS
            // The separate iOS/tvOS renderer uses the original atlas tile.
            constexpr auto quiet_x = AuthoredQuietX;
            constexpr auto quiet_y = AuthoredQuietY;
#else
            constexpr auto quiet_x = QuietX;
            constexpr auto quiet_y = QuietY;
#endif
            for (const char* name : {"always_dpad_outline", "pane_dpad"}) {
                const auto node = find(name);
                const auto geo = node ? geometry(node) : 0;
                if (!geo || m.Read(geo + 0x28) != word(float(CrossX) / Width) ||
                    m.Read(geo + 0x2c) != word(float(CrossY) / Height) ||
                    m.Read(geo + 0x30) != word(float(CrossSize) / Width) ||
                    m.Read(geo + 0x34) != word(float(CrossSize) / Height)) continue;
                if (!stage(geo + 0x28, float(quiet_x) / Width) ||
                    !stage(geo + 0x2c, float(quiet_y) / Height))
                    return;
            }
        } else if (right) {
            // Hide the artwork without collapsing the slot. The TV
            // renderer measures both slots to center the D-pad cross.
            const auto flags = m.Read(right + 0xd4);
            if (!flags || !helper.Stage(m, writes, right + 0xd4, *flags & ~1u)) return;
        }
    } else if (*calling) {
        const auto anchor = touch.anchors[9];
        const bool touch_art = touch.enabled && anchor.Valid();
        if (const auto fairy = find("icon_chat00")) {
            Bounds art;
            if (player_hud.Measure(m, fairy, art) && (touch_art || right_slot.Valid())) {
                const float width = art.right - art.left;
                const float height = art.bottom - art.top;
                if (width > .01f && height > .01f) {
                    const auto& slot = right_slot;
                    const float x = touch_art ? anchor.x : (slot.left + slot.right) * .5f;
                    const float y = touch_art ? anchor.y : (slot.top + slot.bottom) * .5f;
                    const float scale = touch_art ? anchor.diameter * .5f / std::max(width, height) : 1.f;
                    std::vector<U32> seen;
                    if (!helper.Transform(m, fairy, writes, seen, {scale,0,0,scale,
                        x - (art.left + art.right) * .5f * scale,
                        y - (art.top + art.bottom) * .5f * scale})) return;
                }
            }
        }
        if (const auto label = find("hud_chat_text")) {
            std::vector<U32> seen;
            if (touch_art) {
                const auto geo = geometry(label);
                if (!geo) return;
                // Touch controls draw their own cross. Sample the existing
                // red indicator over the inner side of the right arm.
                const float dot = anchor.diameter * .13f;
                if (!helper.Transform(m, label, writes, seen, {0,0,0,0,0,0}) ||
                    !stage(label+0xe0, 1.f) || !stage(label+0xf4, 1.f) ||
                    !stage(label+0xec, anchor.x-anchor.diameter*.37f-dot*.5f) ||
                    !stage(label+0xfc, anchor.y-dot*.5f)) return;
                const std::array<float,9> quad{0,0,0,dot,dot,58.f/512,51.f/256,3.f/512,3.f/256};
                for (unsigned i = 0; i < quad.size(); ++i)
                    if (!stage(geo + 0x14 + 4*i, quad[i])) return;
            } else if (!helper.Transform(m, label, writes, seen, {0,0,0,0,0,0})) {
                return;
            }
        }
    }
    for (const auto& write : writes) m.Write(write.address, write.after);
    player_hud.frames.back().insert(player_hud.frames.back().end(), writes.begin(), writes.end());
}
}
