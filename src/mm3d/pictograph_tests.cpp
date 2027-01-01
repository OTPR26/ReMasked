// SPDX-License-Identifier: GPL-2.0-or-later
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include "mm3d/native_item_present.h"
#include "mm3d/pictograph.h"
namespace {
void Check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
struct Memory {
    std::map<std::uint32_t, std::uint32_t> words;
    std::optional<std::uint32_t> Read(std::uint32_t at) const {
        auto i=words.find(at);
        return i==words.end()?std::nullopt:std::optional(i->second);
    }
    void Write(std::uint32_t at,std::uint32_t value) { words[at]=value; }
    void Zero(std::uint32_t at, std::uint32_t bytes) {
        for (std::uint32_t i = 0; i < bytes; i += 4) words[at + i] = 0;
    }
    void Str(std::uint32_t at, const char* s) {
        const std::size_t n = std::strlen(s) + 1;
        for (std::size_t i = 0; i < n + 4; i += 4) {
            std::uint32_t v = 0;
            for (std::size_t b = 0; b < 4 && i + b < n; ++b)
                v |= std::uint32_t(static_cast<unsigned char>(s[i + b])) << (8 * b);
            words[at + std::uint32_t(i)] = v;
        }
    }
    void InitNode(std::uint32_t node, std::uint32_t name_ptr, float x, float y) {
        Zero(node, 0x140);
        words[node + 0x10] = name_ptr;
        words[node + 0x24] = 0xffff;
        words[node + 0x3c] = std::bit_cast<std::uint32_t>(x);
        words[node + 0x40] = std::bit_cast<std::uint32_t>(y);
        words[node + 0xd4] = 15;
        words[node + 0xe0] = std::bit_cast<std::uint32_t>(1.f);
        words[node + 0xec] = std::bit_cast<std::uint32_t>(x);
        words[node + 0xf4] = std::bit_cast<std::uint32_t>(1.f);
        words[node + 0xfc] = std::bit_cast<std::uint32_t>(y);
    }
    void InitLayout(std::uint32_t layout, std::uint32_t res, std::uint32_t name_ptr, const char* name) {
        Zero(layout, 0x16c);
        Zero(res, 0x20);
        Str(name_ptr, name);
        words[res + 0x18] = name_ptr;
        words[layout + 4] = res;
        InitNode(layout + 8, name_ptr, 0.f, 0.f);
    }
    void PushQueue(std::uint32_t q, std::uint32_t prio, std::uint32_t entry) {
        std::uint32_t cnt = words[q + 0x804 + prio * 4];
        words[q + 4 + prio * 0x80 + cnt * 4] = entry;
        words[q + 0x804 + prio * 4] = cnt + 1;
        words[q + 0x844] += 1;
    }
};

void CheckMenuPhotoPresen() {
    using U32 = std::uint32_t;
    Memory m;
    const U32 mgr = 0x200000;
    m.Zero(mgr, 0x40);
    for (U32 s = 0; s < 6; ++s) {
        const U32 q = 0x210000 + s * 0x1000;
        m.Zero(q, 0x848);
        m.words[mgr + 8 + s * 4] = q;
    }
    const U32 panel = 0x220000, bg = 0x230000, cursor = 0x240000, npc_msg = 0x250000, other_ui = 0x260000;
    m.InitLayout(panel, 0x221000, 0x221100, "MenuPhotoPresen");
    m.InitLayout(bg, 0x231000, 0x231100, "CommonBottomBg");
    m.InitLayout(cursor, 0x241000, 0x241100, "CursorItemCollect");
    m.InitLayout(npc_msg, 0x251000, 0x251100, "MessageWindow");
    m.InitLayout(other_ui, 0x261000, 0x261100, "Hud2");
    m.words[npc_msg + 0x3f4] = 0x1705;

    const U32 all = 0x222000, root_list = 0x222200, all_list = 0x222300;
    m.InitNode(all, 0x222180, 0.f, 0.f);
    m.Str(0x222180, "all");
    m.words[panel + 8 + 0x14] = root_list;
    m.words[panel + 8 + 0x18] = 1;
    m.words[root_list] = all;
    const char* cnames[5] = {"dotted_line_g", "presen_photo", "disp_photo_name", "btn_return_l", "btn_decide_g"};
    const float cx[5] = {160.f, 160.f, 160.f, 0.f, 0.f};
    const float cy[5] = {100.f, 100.f, 224.f, 202.f, 0.f};
    m.words[all + 0x14] = all_list;
    m.words[all + 0x18] = 5;
    for (U32 i = 0; i < 5; ++i) {
        const U32 child = 0x223000 + i * 0x200;
        const U32 nptr = 0x223180 + i * 0x200;
        m.InitNode(child, nptr, cx[i], cy[i]);
        m.Str(nptr, cnames[i]);
        m.words[all_list + i * 4] = child;
    }

    m.PushQueue(m.words[mgr + 8 + 4 * 4], 0, bg);
    m.PushQueue(m.words[mgr + 8 + 5 * 4], 2, panel);
    m.PushQueue(m.words[mgr + 8 + 5 * 4], 6, cursor);
    m.PushQueue(m.words[mgr + 8 + 5 * 4], 8, other_ui);

    // Disabled state (e.g. dual-screen / toggle off) must leave bottom queues intact.
    MM3D::NativeItemPresent::enabled.store(false);
    {
        Memory disabled = m;
        MM3D::NativeItemPresent::Hook hook;
        hook.Pass(disabled, mgr, 4);
        hook.Pass(disabled, mgr, 5);
        Check(disabled.words == m.words, "disabled MenuPhotoPresen modified queues");
    }
    MM3D::NativeItemPresent::enabled.store(true);

    MM3D::NativeItemPresent::Hook hook;
    hook.Pass(m, mgr, 4);
    Check(hook.photo_menu && hook.panel == panel && hook.cursor == cursor, "MenuPhotoPresen not discovered");
    Check(m.words[m.words[mgr + 8 + 4 * 4] + 0x844] == 0, "CommonBottomBg not removed from bottom queue 4");
    Check(m.words[m.words[mgr + 8 + 1 * 4] + 0x844] == 0, "CommonBottomBg unexpectedly copied to top queue 1");

    hook.Pass(m, mgr, 5);
    Check(m.words[m.words[mgr + 8 + 5 * 4] + 0x844] == 1, "unrelated bottom layout should stay in queue 5");
    Check(m.words[m.words[mgr + 8 + 3 * 4] + 0x844] == 2, "MenuPhotoPresen and cursor not routed to top queue 3");
    Check(!hook.IsDescription(m, npc_msg), "NPC dialogue window must not be treated as item description");

    hook.pass = 3;
    const auto before = m.words;
    hook.Begin(m, panel);
    const U32 photo_node = 0x223000 + 1 * 0x200;
    Check(std::abs(std::bit_cast<float>(m.words[photo_node + 0xec]) - 200.f) < 0.01f, "photo X not centered");
    Check(std::abs(std::bit_cast<float>(m.words[photo_node + 0xfc]) - 82.f) < 0.01f, "photo Y not placed above dialogue");
    Check(std::abs(std::bit_cast<float>(m.words[photo_node + 0xe0]) - 0.72f) < 0.001f, "photo scale mismatch");
    const U32 title_node = 0x223000 + 2 * 0x200;
    Check(std::abs(std::bit_cast<float>(m.words[title_node + 0xec]) - 200.f) < 0.01f, "title X not centered");
    Check(std::abs(std::bit_cast<float>(m.words[title_node + 0xfc]) - 16.f) < 0.01f, "title Y not above photo");
    Check((m.words[0x223000 + 3 * 0x200 + 0xd4] & 1u) == 0, "btn_return_l not hidden on top screen");
    Check((m.words[0x223000 + 4 * 0x200 + 0xd4] & 1u) == 0, "btn_decide_g not hidden on top screen");
    hook.End(m);
    Check(m.words == before, "MenuPhotoPresen Begin/End did not restore guest memory");
}
}
int main() {
    using namespace MM3D::Pictograph;
    try {
        Memory m;
        std::array<U32,16> r{};
        r[4]=0x72a000; r[5]=0x202; r[6]=0x800;
        Cancel(); Update(m,r,1000);
        Check(r[5]==0x202 && m.words[0x72a008]==0x800, "unbound input or original store changed");
        requested=900; Update(m,r,1000);
        Check(r[5]==0x606 && r[6]==0x800 && m.words.size()==1, "Pictograph changed item buttons");
        Check(r[15]==PC+4, "incorrect return address");
        r[5]=0; Update(m,r,1001);
        Check(r[5]==0, "one press repeated across frames");
        requested=700; Update(m,r,1000);
        Check(r[5]==0 && requested==0, "stale request survived pause");
        requested=1100; Update(m,r,1000);
        Check(r[5]==0, "future request accepted");
        r[4]=0x1000; requested=900; Update(m,r,1000);
        Check(r[5]==0 && requested==0 && m.words[0x1008]==r[6], "unexpected pad state modified");
        Check(Instruction(PC,Word)==(0xef000000u|SVC), "hook missing");
        Check(Instruction(PC,0)==0 && Instruction(PC+4,Word)==Word, "unrelated instruction intercepted");
        Check(!CodeMatches(m), "unsupported code accepted");
        CheckMenuPhotoPresen();
        std::cout<<"Pictograph input and MenuPhotoPresen routing checks passed\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
