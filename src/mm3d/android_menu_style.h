// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mm3d/android_menu.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <imgui.h>

// Shared presentation matching Ocarina ReTuned 1.2.0 in Majora ReMasked's
// ReFramed purple theme. Setting storage and game actions stay in overlay.cpp.
namespace MM3D::AndroidMenuStyle {
inline bool highContrast=false;
inline constexpr ImVec4 Accent{.725f, .490f, .949f, 1.f};
inline constexpr ImVec4 AccentTitle{.788f, .596f, 1.000f, 1.f};
inline constexpr ImVec4 AccentBright{.855f, .722f, 1.000f, 1.f};

inline void Theme(ImGuiStyle& s) {
    s.WindowPadding = {22, 18};
    s.FramePadding = {16, 10};
    s.ItemSpacing = {12, 11};
    s.ItemInnerSpacing = {10, 8};
    s.ScrollbarSize = 10;
    s.GrabMinSize = 20;
    s.WindowRounding = 0;
    s.ChildRounding = 14;
    s.FrameRounding = 10;
    s.PopupRounding = 12;
    s.ScrollbarRounding = 6;
    s.GrabRounding = 9;
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 1;
    s.FrameBorderSize = 0;
    auto& c = s.Colors;
    c[ImGuiCol_Text] = {.949f, .937f, .973f, 1.f};
    c[ImGuiCol_TextDisabled] = {.690f, .643f, .769f, 1.f};
    c[ImGuiCol_WindowBg] = {.031f, .027f, .051f, 1.f};
    c[ImGuiCol_ChildBg] = {.047f, .035f, .078f, 1.f};
    c[ImGuiCol_PopupBg] = {.090f, .067f, .141f, 1.f};
    c[ImGuiCol_Border] = {.580f, .424f, .769f, .50f};
    c[ImGuiCol_FrameBg] = {.106f, .078f, .169f, 1.f};
    c[ImGuiCol_FrameBgHovered] = {.208f, .114f, .333f, 1.f};
    c[ImGuiCol_FrameBgActive] = {.263f, .137f, .424f, 1.f};
    c[ImGuiCol_Button] = {.118f, .086f, .188f, 1.f};
    c[ImGuiCol_ButtonHovered] = {.224f, .125f, .361f, 1.f};
    c[ImGuiCol_ButtonActive] = {.290f, .157f, .467f, 1.f};
    c[ImGuiCol_Header] = {.192f, .106f, .314f, 1.f};
    c[ImGuiCol_HeaderHovered] = {.259f, .133f, .420f, 1.f};
    c[ImGuiCol_HeaderActive] = {.310f, .165f, .498f, 1.f};
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = Accent;
    c[ImGuiCol_SliderGrabActive] = AccentBright;
    c[ImGuiCol_Separator] = {.580f, .424f, .769f, .45f};
    c[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    c[ImGuiCol_ScrollbarGrab] = {.44f, .33f, .58f, .70f};
    c[ImGuiCol_ScrollbarGrabHovered] = {.58f, .42f, .78f, .90f};
    c[ImGuiCol_ScrollbarGrabActive] = {.72f, .50f, .95f, 1.f};
    c[ImGuiCol_NavCursor] = AccentBright;
}

inline float ControlWidth() {
    return ImGui::GetContentRegionAvail().x;
}

// ReTuned flat top tab button with transparent-to-purple fade glow and active underline.
inline bool TopTabButton(const char* label, bool selected, float width, float height) {
    const auto p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, {width, height}, ImGuiButtonFlags_EnableNav);
    auto* draw = ImGui::GetWindowDrawList();
    const bool focused = ImGui::IsItemFocused();
    const bool hovered = ImGui::IsItemHovered();
    if (selected || hovered || focused) {
        const ImU32 topCol = IM_COL32(185, 125, 242, 0);
        const ImU32 botCol = selected ? IM_COL32(185, 125, 242, 64) : IM_COL32(185, 125, 242, 36);
        draw->AddRectFilledMultiColor(p, {p.x + width, p.y + height}, topCol, topCol, botCol, botCol);
    }
    if (selected) {
        draw->AddRectFilled({p.x + 8.f, p.y + height - 3.5f}, {p.x + width - 8.f, p.y + height},
                            IM_COL32(185, 125, 242, 255), 2.f);
    } else if (focused) {
        draw->AddRectFilled({p.x + 12.f, p.y + height - 2.5f}, {p.x + width - 12.f, p.y + height},
                            IM_COL32(185, 125, 242, 170), 2.f);
    }
    const ImVec2 sz = ImGui::CalcTextSize(label);
    const ImU32 fg = selected ? IM_COL32(250, 247, 255, 255)
        : (hovered || focused ? IM_COL32(236, 228, 248, 240) : (highContrast?IM_COL32_WHITE:IM_COL32(176, 164, 196, 185)));
    draw->PushClipRect({p.x + 6.f, p.y}, {p.x + width - 6.f, p.y + height}, true);
    draw->AddText({p.x + std::max(6.f, (width - sz.x) * .5f), p.y + (height - sz.y) * .5f - 1.f}, fg, label);
    draw->PopClipRect();
    return pressed;
}

inline void SectionHeading(const char* title, bool first = false) {
    if (!first) ImGui::Dummy({0.f, std::max(10.f, ImGui::GetFontSize() * .65f)});
    ImGui::PushStyleColor(ImGuiCol_Text, highContrast?ImVec4(1,1,1,1):ImVec4(.706f, .573f, .863f, .84f));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::Dummy({0.f, std::max(2.f, ImGui::GetFontSize() * .15f)});
}

// ReTuned OptionBar: outlined 12px card with leading accent stripe and trailing value / chevron.
inline bool OptionBar(const char* id, const char* key, const char* value, bool selected) {
    const float f = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = std::max(f * 2.55f, 46.f);
    const auto p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, {width, height}, ImGuiButtonFlags_EnableNav);
    const bool focused = ImGui::IsItemFocused();
    const bool hovered = ImGui::IsItemHovered();
    auto* draw = ImGui::GetWindowDrawList();
    const ImU32 fill = focused ? IM_COL32(66, 34, 107, 230)
        : (selected ? IM_COL32(49, 27, 80, 215)
        : (hovered ? IM_COL32(56, 30, 92, 185) : IM_COL32(21, 16, 34, 230)));
    const ImU32 border = focused ? IM_COL32(218, 184, 255, 255)
        : (selected ? IM_COL32(185, 125, 242, 230)
        : (hovered ? IM_COL32(185, 125, 242, 165) : IM_COL32(148, 108, 196, 74)));
    draw->AddRectFilled(p, {p.x + width, p.y + height}, fill, 12.f);
    draw->AddRect(p, {p.x + width, p.y + height}, border, 12.f, 0, (focused || selected) ? 2.f : 1.f);
    if (selected || focused) {
        draw->AddRectFilled({p.x + 4.5f, p.y + 9.f}, {p.x + 8.f, p.y + height - 9.f},
                            IM_COL32(201, 152, 255, 255), 2.f);
    }
    const float padX = f * 1.05f;
    const float valueW = (value && *value) ? ImGui::CalcTextSize(value).x : 0.f;
    const float rightLimit = p.x + width - padX - (valueW > 0.f ? valueW + f * .75f : 0.f);
    const ImU32 keyCol = (selected || focused) ? IM_COL32(250, 247, 255, 255) : IM_COL32(230, 223, 240, 242);
    draw->PushClipRect({p.x + padX, p.y}, {std::max(p.x + padX + 4.f, rightLimit), p.y + height}, true);
    draw->AddText({p.x + padX + ((selected || focused) ? f * .28f : 0.f), p.y + (height - f) * .5f}, keyCol, key);
    draw->PopClipRect();
    if (value && *value) {
        const ImU32 valCol = (selected || focused) ? IM_COL32(201, 152, 255, 255) : IM_COL32(176, 164, 196, 220);
        draw->AddText({p.x + width - padX - valueW, p.y + (height - f) * .5f}, valCol, value);
    }
    return pressed;
}

// ReTuned inline OFF | ON pill toggle bar (or ChoiceBar for radio options).
inline bool Checkbox(const char* label, bool* value, bool radio = false) {
#if defined(__ANDROID__) || defined(ENABLE_MM3D_GAME_FOLDER)
    const float f = ImGui::GetFontSize();
    const float width = ControlWidth();
    const float height = std::max(f * 2.55f, 44.f);
    const auto p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, {width, height}, ImGuiButtonFlags_EnableNav);
    if (clicked) *value = !*value;
    auto* d = ImGui::GetWindowDrawList();
    const bool focused = ImGui::IsItemFocused();
    const bool hovered = ImGui::IsItemHovered();
    const float padX = f * 1.0f;

    if (radio) {
        const ImU32 fill = *value ? IM_COL32(49, 27, 80, 220)
            : (hovered || focused ? IM_COL32(60, 31, 98, 190) : IM_COL32(21, 16, 34, 230));
        const ImU32 border = focused ? IM_COL32(218, 184, 255, 255)
            : (*value ? IM_COL32(185, 125, 242, 235) : IM_COL32(148, 108, 196, 74));
        d->AddRectFilled(p, {p.x + width, p.y + height}, fill, 12.f);
        d->AddRect(p, {p.x + width, p.y + height}, border, 12.f, 0, (focused || *value) ? 2.f : 1.f);
        const char* badge = *value ? "ACTIVE" : nullptr;
        const float badgeW = badge ? ImGui::CalcTextSize(badge).x : 0.f;
        d->PushClipRect({p.x + padX, p.y},
                        {std::max(p.x + padX + 4.f, p.x + width - padX - (badgeW > 0.f ? badgeW + f * .75f : 0.f)),
                         p.y + height},
                        true);
        d->AddText({p.x + padX, p.y + (height - f) * .5f},
                   (*value || focused) ? IM_COL32(250, 247, 255, 255) : IM_COL32(230, 223, 240, 240), label);
        d->PopClipRect();
        if (badge) {
            d->AddText({p.x + width - padX - badgeW, p.y + (height - f) * .5f},
                       IM_COL32(201, 152, 255, 255), badge);
        }
        return clicked;
    }

    const ImU32 fill = (hovered || focused) ? IM_COL32(60, 31, 98, 200) : IM_COL32(21, 16, 34, 230);
    const ImU32 border = focused ? IM_COL32(218, 184, 255, 255) : IM_COL32(148, 108, 196, 74);
    d->AddRectFilled(p, {p.x + width, p.y + height}, fill, 12.f);
    d->AddRect(p, {p.x + width, p.y + height}, border, 12.f, 0, focused ? 2.f : 1.f);

    const float pillW = std::max(f * 4.8f, 78.f), pillH = std::max(f * 1.48f, 26.f);
    const ImVec2 pillA{p.x + width - pillW - padX, p.y + (height - pillH) * .5f};
    const ImVec2 pillB{pillA.x + pillW, pillA.y + pillH};
    const float mid = pillA.x + pillW * .5f;

    d->PushClipRect({p.x + padX, p.y}, {std::max(p.x + padX + 4.f, pillA.x - f * .55f), p.y + height}, true);
    d->AddText({p.x + padX, p.y + (height - f) * .5f}, IM_COL32(242, 239, 248, 255), label);
    d->PopClipRect();

    d->AddRectFilled(pillA, pillB, IM_COL32(10, 7, 18, 235), 7.f);
    d->AddRect(pillA, pillB, IM_COL32(148, 108, 196, 110), 7.f, 0, 1.f);
    const ImU32 activeOn = IM_COL32(143, 78, 230, 245);
    const ImU32 activeOff = IM_COL32(59, 48, 79, 235);
    const ImU32 dimText = IM_COL32(176, 164, 196, 150);
    const ImU32 brightText = IM_COL32(252, 250, 255, 255);
    if (*value) d->AddRectFilled({mid + 1.5f, pillA.y + 2.f}, {pillB.x - 2.f, pillB.y - 2.f}, activeOn, 5.f);
    else d->AddRectFilled({pillA.x + 2.f, pillA.y + 2.f}, {mid - 1.5f, pillB.y - 2.f}, activeOff, 5.f);
    const ImVec2 offSz = ImGui::CalcTextSize("OFF"), onSz = ImGui::CalcTextSize("ON");
    d->AddText({pillA.x + (pillW * .5f - offSz.x) * .5f, pillA.y + (pillH - offSz.y) * .5f},
               *value ? dimText : brightText, "OFF");
    d->AddText({mid + (pillW * .5f - onSz.x) * .5f, pillA.y + (pillH - onSz.y) * .5f},
               *value ? brightText : dimText, "ON");
    return clicked;
#else
    return ImGui::Checkbox(label, value);
#endif
}

inline void Label(const char* label) {
    const float width = ControlWidth();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(label);
    ImGui::PopTextWrapPos();
    ImGui::SetNextItemWidth(width);
}

inline void AfterControl() {
#if !defined(__ANDROID__) && !defined(ENABLE_MM3D_GAME_FOLDER)
    ImGui::SameLine();
#endif
}

inline bool RadioButton(const char* label, int* v, int choice) {
#if defined(__ANDROID__) || defined(ENABLE_MM3D_GAME_FOLDER)
    bool selected = *v == choice;
    if (Checkbox(label, &selected, true)) {
        *v = choice;
        return true;
    }
    return false;
#else
    return ImGui::RadioButton(label, v, choice);
#endif
}

// ReTuned SliderIntRow: label left + accent value right above full-width slider bar.
inline bool SliderInt(const char* label, int* v, int min, int max, const char* format = "%d", ImGuiSliderFlags flags = 0) {
#if defined(__ANDROID__) || defined(ENABLE_MM3D_GAME_FOLDER)
    ImGui::PushID(label);
    const float f = ImGui::GetFontSize();
    const float width = ControlWidth();
    char valBuf[64];
    std::snprintf(valBuf, sizeof(valBuf), format, *v);
    const float valW = ImGui::CalcTextSize(valBuf).x;
    const auto headerP = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(headerP, {std::max(headerP.x + 4.f, headerP.x + width - valW - f * .6f), headerP.y + f * 1.3f}, true);
    draw->AddText(headerP, IM_COL32(230, 223, 240, 245), label);
    draw->PopClipRect();
    draw->AddText({headerP.x + width - valW, headerP.y}, IM_COL32(201, 152, 255, 255), valBuf);
    ImGui::Dummy({width, f * 1.2f});
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::SliderInt("##value", v, min, max, "", flags);
    ImGui::Dummy({0.f, std::max(2.f, f * .15f)});
    ImGui::PopID();
    return changed;
#else
    return ImGui::SliderInt(label, v, min, max, format, flags);
#endif
}

// ReTuned SliderFloatRow: label left + accent value right above full-width slider bar.
inline bool SliderFloat(const char* label, float* v, float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
#if defined(__ANDROID__) || defined(ENABLE_MM3D_GAME_FOLDER)
    ImGui::PushID(label);
    const float f = ImGui::GetFontSize();
    const float width = ControlWidth();
    char valBuf[64];
    std::snprintf(valBuf, sizeof(valBuf), format, *v);
    const float valW = ImGui::CalcTextSize(valBuf).x;
    const auto headerP = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(headerP, {std::max(headerP.x + 4.f, headerP.x + width - valW - f * .6f), headerP.y + f * 1.3f}, true);
    draw->AddText(headerP, IM_COL32(230, 223, 240, 245), label);
    draw->PopClipRect();
    draw->AddText({headerP.x + width - valW, headerP.y}, IM_COL32(201, 152, 255, 255), valBuf);
    ImGui::Dummy({width, f * 1.2f});
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::SliderFloat("##value", v, min, max, "", flags);
    ImGui::Dummy({0.f, std::max(2.f, f * .15f)});
    ImGui::PopID();
    return changed;
#else
    return ImGui::SliderFloat(label, v, min, max, format, flags);
#endif
}

inline bool Combo(const char* label, int* v, const char* items, int height = -1) {
#if defined(__ANDROID__) || defined(ENABLE_MM3D_GAME_FOLDER)
    ImGui::PushID(label);
    Label(label);
    const bool changed = ImGui::Combo("##value", v, items, height);
    ImGui::PopID();
    return changed;
#else
    return ImGui::Combo(label, v, items, height);
#endif
}

inline constexpr const char* Pages[] = {
    "General", "Controls", "Touch", "Graphics", "Audio", "HUD",
    "Difficulty", "Restoration Fixes", "Quality of life", "Models", "About",
#if defined(ENABLE_MM3D_GAME_FOLDER) && defined(__APPLE__)
    "Data",
#endif
    "Cheats"
};
inline constexpr const char* Descriptions[] = {
    "Make Majora ReMasked comfortable on your screen.",
    "Map your controller, gyro aiming, and game instructions.",
    "Touch controls and the game's touchscreen.",
    "Frame rate, resolution, camera, and custom textures.",
    "Sound, music, and volume.",
    "Adjust the HUD while keeping your chosen layout.",
    "Damage, healing, drops, and world rules.",
    "Classic saving and Project Restoration gameplay fixes.",
    "Small changes for a more comfortable adventure.",
    "Optional character and equipment models.",
    "About Majora ReMasked and its contributors.",
#if defined(ENABLE_MM3D_GAME_FOLDER) && defined(__APPLE__)
    "Sync saves with ReMasked on iPhone and manage translation packs.",
#endif
    "Game modifications and availability."
};

inline int PageIndexOf(const char* name) {
    for (int i = 0; i < int(std::size(Pages)); ++i) {
        if (std::string(Pages[i]) == name) return i;
    }
    return -1;
}

#ifdef ENABLE_MM3D_GAME_FOLDER
inline constexpr std::array<const char*,8> TopTabs{
    "General","Graphics","Audio","Controls","Gameplay","Editor","Progress","Mods"
};
#else
inline constexpr std::array<const char*, 7> TopTabs{
    "General", "Graphics", "Audio", "Controls", "Gameplay", "Mods", "About"
};

#endif
inline int TopTabForPage(int page) {
    if (page < 0 || page >= int(std::size(Pages))) return 0;
    const std::string p = Pages[page];
    if (p == "General" || p == "Data") return 0;
    if (p == "Graphics" || p == "HUD") return 1;
    if (p == "Audio") return 2;
    if (p == "Controls" || p == "Touch") return 3;
    if (p == "Restoration Fixes" || p == "Quality of life" || p == "Difficulty" || p == "Cheats") return 4;
#ifdef ENABLE_MM3D_GAME_FOLDER
    if (p == "Models") return 7;
    return 0;
#else
    if (p == "Models") return 5;
    return 6;
#endif
}

inline int DefaultPageForTopTab(int tab) {
    switch (tab) {
    case 0: return std::max(0, PageIndexOf("General"));
    case 1: return std::max(0, PageIndexOf("Graphics"));
    case 2: return std::max(0, PageIndexOf("Audio"));
    case 3: return std::max(0, PageIndexOf("Controls"));
    case 4: return std::max(0, PageIndexOf("Restoration Fixes"));
#ifdef ENABLE_MM3D_GAME_FOLDER
    case 7:
#else
    case 5:
#endif
        return std::max(0, PageIndexOf("Models"));
    default: return std::max(0, PageIndexOf("About"));
    }
}

// ReTuned unified rounded container, flat top tab strip, 42/58 abutting two-pane split,
// and DetailHeader right pane.
inline void Begin(int& page, int width, int height, bool& resume, bool& quit) {
    static auto savedTabPage=[] {std::array<int,TopTabs.size()> a{};a.fill(-1);return a;}();
    int activeTab = TopTabForPage(page);
    savedTabPage[activeTab] = page;

    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (!popupOpen && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
            activeTab = (activeTab + int(TopTabs.size()) - 1) % int(TopTabs.size());
            page = savedTabPage[activeTab] >= 0 ? savedTabPage[activeTab] : DefaultPageForTopTab(activeTab);
        } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
            activeTab = (activeTab + 1) % int(TopTabs.size());
            page = savedTabPage[activeTab] >= 0 ? savedTabPage[activeTab] : DefaultPageForTopTab(activeTab);
        }
    }

    auto openTools=[&](int tab) {
#ifdef ENABLE_MM3D_GAME_FOLDER
        if(tab==5 || tab==6) {
            AndroidMenu::Request(tab==5?AndroidMenu::SaveEditor:AndroidMenu::ProgressTracker);
            resume=true;
            activeTab=0;page=DefaultPageForTopTab(0);
        }
#endif
    };
    openTools(activeTab);
    const float f = ImGui::GetFontSize();
    const float outerX = std::max(28.f, std::min(float(width) * .03f, 44.f));
    const float outerY = std::max(18.f, std::min(float(height) * .025f, 28.f));
    const float headerH = std::max(f * 1.9f, 34.f);
    const float footerH = std::max(f * 1.55f, 26.f);

    // Align the navigation legend with the available right edge of the header.
    ImGui::SetCursorPos({outerX, outerY});
    ImGui::SetWindowFontScale(1.14f);
    ImGui::TextColored({.949f, .937f, .973f, 1.f}, "Settings");
    ImGui::SetWindowFontScale(1.0f);

    const float btnH = std::max(f * 1.75f, 30.f);
    float legendRight = float(width) - outerX;
#ifndef ENABLE_MM3D_GAME_FOLDER
    const float btnW = std::max(f * 5.2f, 84.f);
    const float resumeX = legendRight - btnW;
    const float quitX = resumeX - btnW - 10.f;
    ImGui::SetCursorPos({quitX, outerY});
    quit = ImGui::Button("Quit", {btnW, btnH});
    ImGui::SetCursorPos({resumeX, outerY});
    resume = ImGui::Button("Resume", {btnW, btnH});
    legendRight = quitX - 22.f;
#endif
    const char* hint = "L / R: Tabs   Stick / D-pad: Move   Right / A: Edit   B: Back";
    const float hintX = legendRight - ImGui::CalcTextSize(hint).x;
    if (hintX > outerX + f * 7.5f) {
        ImGui::SetCursorPos({hintX, outerY + (btnH - f) * .5f});
        ImGui::TextDisabled("%s", hint);
    }

    // Outer rounded bordered container
    const float containerY = outerY + headerH + 8.f;
    const float containerW = std::max(200.f, float(width) - outerX * 2.f);
    const float containerH = std::max(160.f, float(height) - containerY - outerY - footerH - 6.f);
    ImGui::SetCursorPos({outerX, containerY});

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.f, 0.f});
    ImGui::BeginChild("##SettingsContainer", {containerW, containerH}, ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // Top flat tab bar
    const float tabH = std::max(f * 2.65f, 50.f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.082f, .063f, .129f, .96f));
    ImGui::BeginChild("##TopTabBar", {0.f, tabH}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float tabW = std::max(44.f, ImGui::GetContentRegionAvail().x / float(TopTabs.size()));
    for (int t = 0; t < int(TopTabs.size()); ++t) {
        if (t > 0) ImGui::SameLine(0.f, 0.f);
        ImGui::PushID(100 + t);
        if (TopTabButton(TopTabs[t], activeTab == t, tabW, tabH)) {
            activeTab = t;
            page = savedTabPage[t] >= 0 ? savedTabPage[t] : DefaultPageForTopTab(t);
            openTools(t);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Subtle divider under tab bar
    {
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        draw->AddLine(p, {p.x + w, p.y}, IM_COL32(148, 108, 196, 125), 1.5f);
        ImGui::Dummy({0.f, 1.5f});
    }

    const float totalW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::clamp(totalW * 0.42f, f * 15.f, f * 26.f);
    const float panePadX = std::max(24.f, f * 1.35f);
    const float panePadY = std::max(20.f, f * 1.15f);
    const float barGap = std::max(10.f, f * 0.52f);

    // Left pane (OptionBars grouped by uppercase SectionHeadings)
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {panePadX, panePadY});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {barGap, barGap});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, highContrast?ImVec4(0,0,0,1):ImVec4(.047f, .035f, .078f, .98f));
#if defined(ENABLE_MM3D_GAME_FOLDER) && !defined(__ANDROID__)
    constexpr auto paneNav = ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened;
#else
    constexpr auto paneNav = ImGuiChildFlags_AlwaysUseWindowPadding;
#endif
    ImGui::BeginChild("##LeftPane", {leftW, 0.f}, paneNav);

    auto drawLeftItem = [&](const char* pageName) {
        const int idx = PageIndexOf(pageName);
        if (idx < 0) return;
        char idBuf[48];
        std::snprintf(idBuf, sizeof(idBuf), "##LBar_%d", idx);
        const bool selected = (page == idx);
        if (OptionBar(idBuf, Pages[idx], ">", selected)) {
            page = idx;
            savedTabPage[activeTab] = idx;
        }
        if (selected) ImGui::SetItemDefaultFocus();
    };

    switch (activeTab) {
    case 0: // General
        SectionHeading("INTERFACE", true);
        drawLeftItem("General");
#ifdef ENABLE_MM3D_GAME_FOLDER
        drawLeftItem("About");
#endif
        if (PageIndexOf("Data") >= 0) {
            SectionHeading("DATA & SAVES");
            drawLeftItem("Data");
        }
        break;
    case 1: // Graphics
        SectionHeading("DISPLAY & PERFORMANCE", true);
        drawLeftItem("Graphics");
        SectionHeading("HUD");
        drawLeftItem("HUD");
        break;
    case 2: // Audio
        SectionHeading("OUTPUT", true);
        drawLeftItem("Audio");
        break;
    case 3: // Controls
        SectionHeading("CONTROLLER", true);
        drawLeftItem("Controls");
        SectionHeading("TOUCH & SCREENS");
        drawLeftItem("Touch");
        break;
    case 4: // Gameplay
        SectionHeading("ENHANCEMENTS", true);
        drawLeftItem("Restoration Fixes");
        drawLeftItem("Quality of life");
        SectionHeading("RULES & CHEATS");
        drawLeftItem("Difficulty");
        drawLeftItem("Cheats");
        break;
    case 5: // Mods
        SectionHeading("PLAYER MODELS", true);
        drawLeftItem("Models");
        break;
    default: // About
        SectionHeading("SYSTEM", true);
        drawLeftItem("About");
        break;
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    // Vertical divider
    ImGui::SameLine(0.f, 0.f);
    {
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetContentRegionAvail().y;
        draw->AddLine(p, {p.x, p.y + h}, IM_COL32(148, 108, 196, 115), 1.f);
        ImGui::Dummy({1.f, 0.f});
    }
    ImGui::SameLine(0.f, 0.f);

    // Right pane (DetailHeader + page controls)
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {panePadX * 1.2f, panePadY});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {barGap, barGap * 1.05f});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, highContrast?ImVec4(0,0,0,1):ImVec4(.067f, .051f, .106f, .98f));
    ImGui::BeginChild("##RightPane", {0.f, 0.f}, paneNav);

    // ReTuned DetailHeader
    ImGui::SetWindowFontScale(1.16f);
    ImGui::TextColored(AccentTitle, "%s", Pages[page]);
    ImGui::SetWindowFontScale(1.0f);
    if (*Descriptions[page]) {
        ImGui::Dummy({0.f, 4.f});
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.690f, .643f, .769f, .95f));
        ImGui::TextWrapped("%s", Descriptions[page]);
        ImGui::PopStyleColor();
    }
    ImGui::Dummy({0.f, 8.f});
    ImGui::Separator();
    ImGui::Dummy({0.f, 10.f});

    const std::string id = std::string("Page/") + Pages[page];
    ImGui::BeginChild(id.c_str(), {0.f, 0.f}, ImGuiChildFlags_None);
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
}

inline bool Page(int current, const char* name) {
    const std::string n = name;
    return n == Pages[current] || (n == "QOL" && std::string(Pages[current]) == "Quality of life");
}

inline void End(const char* help, int width, int height) {
    ImGui::PopItemWidth();
    ImGui::EndChild(); // Page/...
    ImGui::EndChild(); // ##RightPane
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::EndChild(); // ##SettingsContainer
    ImGui::PopStyleVar(2);

    const float f = ImGui::GetFontSize();
    const float outerX = std::max(28.f, std::min(float(width) * .03f, 44.f));
    const float outerY = std::max(18.f, std::min(float(height) * .025f, 28.f));
    const float footerH = std::max(f * 1.55f, 26.f);
    ImGui::SetCursorPos({outerX, float(height) - outerY - footerH});
    ImGui::BeginChild("Context help", {float(width) - outerX * 2.f, footerH}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::SetWindowFontScale(.82f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.690f, .643f, .769f, .90f));
#ifdef __ANDROID__
    ImGui::TextWrapped("%s", *help ? help : "Swipe from the left for settings. D-pad to navigate, A to select, B to resume.");
#else
    ImGui::TextWrapped("%s", *help ? help : "L / R switches tabs. D-pad or arrow keys navigate; A / Enter edits; B / Esc returns.");
#endif
    ImGui::PopStyleColor();
    ImGui::EndChild();
}
}
