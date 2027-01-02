// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>
#include "../ios/remasked/oot3d_menu_model.h"
namespace MM3D::SaveTools {
namespace Menu = Oot3dNativeGame::Menu;
using Bytes = std::vector<uint8_t>;
inline int word(const Bytes& b, int at) {
    return b[at] | (b[at + 1] << 8);
}
inline void put(Bytes& b, int at, int n) {
    b[at] = n & 255;
    b[at + 1] = n >> 8;
}
constexpr int NameOffset = 0x128;
constexpr int NameLength = 8;
// Three lottery draws and the spider house sequence precede the five digits.
constexpr int BombersOffset = 0x138f;
constexpr size_t LiveSize = BombersOffset + 5;
constexpr size_t LiveSnapshotSize = LiveSize + 1;
inline bool decodeUtf8PlayerName(const std::string& utf8, std::vector<uint16_t>& units) {
    units.clear();
    bool has_text = false;
    size_t i = 0;
    while (i < utf8.size()) {
        const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
        uint32_t cp = 0;
        if (b0 < 0x80) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xe0) == 0xc0) {
            if (i + 1 >= utf8.size()) return false;
            const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            if ((b1 & 0xc0) != 0x80) return false;
            cp = ((b0 & 0x1fu) << 6) | (b1 & 0x3fu);
            if (cp < 0x80) return false;
            i += 2;
        } else if ((b0 & 0xf0) == 0xe0) {
            if (i + 2 >= utf8.size()) return false;
            const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
            if ((b1 & 0xc0) != 0x80 || (b2 & 0xc0) != 0x80) return false;
            cp = ((b0 & 0x0fu) << 12) | ((b1 & 0x3fu) << 6) | (b2 & 0x3fu);
            if (cp < 0x800) return false;
            i += 3;
        } else {
            return false;
        }
        if (cp < 32 || (cp >= 127 && cp <= 159) || (cp >= 0xd800 && cp <= 0xdfff) ||
            cp == 0x2028 || cp == 0x2029 || cp >= 0xfffe)
            return false;
        if (units.size() >= NameLength) return false;
        if (cp != ' ') has_text = true;
        units.push_back(static_cast<uint16_t>(cp));
    }
    return has_text;
}
inline std::string playerName(const Bytes& b) {
    if (b.size() < static_cast<size_t>(NameOffset + NameLength * 2)) return {};
    std::string out;
    for (int i = 0; i < NameLength; ++i) {
        const uint16_t ch = static_cast<uint16_t>(word(b, NameOffset + i * 2));
        if (ch == 0 || ch == 0xffff) break;
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3f)));
        } else {
            out.push_back(static_cast<char>(0xe0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3f)));
        }
    }
    return out;
}
inline bool validPlayerName(const std::string& utf8) {
    std::vector<uint16_t> units;
    return decodeUtf8PlayerName(utf8, units);
}
inline bool setPlayerName(Bytes& b, const std::string& utf8) {
    if (b.size() < static_cast<size_t>(NameOffset + NameLength * 2)) return false;
    std::vector<uint16_t> units;
    if (!decodeUtf8PlayerName(utf8, units)) return false;
    for (int i = 0; i < NameLength; ++i)
        put(b, NameOffset + i * 2, i < static_cast<int>(units.size()) ? units[i] : 0);
    return true;
}
inline std::string bombersCode(const Bytes& b) {
    if (b.size() < LiveSize) return {};
    std::string code;
    code.reserve(5);
    unsigned seen = 0;
    for (int i = 0; i < 5; ++i) {
        const int digit = b[BombersOffset + i];
        if (digit < 1 || digit > 5 || (seen & (1u << digit))) return {};
        seen |= 1u << digit;
        code.push_back(static_cast<char>('0' + digit));
    }
    return code;
}
inline bool validBombersCode(const std::string& code) {
    if (code.size() != 5) return false;
    unsigned seen = 0;
    for (char ch : code) {
        if (ch < '1' || ch > '5') return false;
        seen |= 1u << (ch - '0');
    }
    return seen == 0x3e;
}
inline bool setBombersCode(Bytes& b, const std::string& code) {
    if (!validBombersCode(code) || bombersCode(b).empty()) return false;
    for (int i = 0; i < 5; ++i) b[BombersOffset + i] = static_cast<uint8_t>(code[i] - '0');
    return true;
}
struct TextPrompt {
    std::string title;
    std::string current;
    std::string hint;
    bool digits_only = false;
    std::function<bool(const std::string&)> validate;
    std::function<Menu::WriteResult(const std::string&)> commit;
};
using PromptText = std::function<void(TextPrompt)>;
inline uint16_t checksum(const Bytes& b) {
    uint16_t crc = 0x1017;
    for (size_t i = 0; i < b.size(); ++i) {
        if (i != 0x1a88 && i != 0x1a89)
            crc ^= b[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
    }
    return crc;
}
inline bool owns(const Bytes& b, int start, int id) {
    return std::find(b.begin() + start, b.begin() + start + 24, id) != b.begin() + start + 24;
}
inline void setOwned(Bytes& b, int start, int id, int preferred, bool on) {
    auto begin = b.begin() + start, end = begin + 24;
    if (!on) {
        std::replace(begin, end, uint8_t(id), uint8_t(255));
        return;
    }
    if (owns(b, start, id))
        return;
    auto dest = begin + preferred;
    if (*dest != 255)
        dest = std::find(begin, end, 255);
    if (dest != end)
        *dest = id;
}
struct Entry {
    const char* name;
    int id, tile;
};
constexpr Entry items[] = {
    {"Ocarina", 0, 0},         {"Bow", 1, 1},          {"Fire Arrow", 2, 2},
    {"Ice Arrow", 3, 3},       {"Light Arrow", 4, 4},  {"Bomb", 6, 5},
    {"Bombchu", 7, 6},         {"Deku Stick", 8, 7},   {"Deku Nut", 9, 8},
    {"Magic Bean", 10, 9},     {"Powder Keg", 12, 10}, {"Pictograph Box", 13, 11},
    {"Lens of Truth", 14, 12}, {"Hookshot", 15, 13},   {"Great Fairy’s Sword", 16, 14}};
constexpr Entry songs[] = {
    {"Sonata of Awakening", 6, 0}, {"Goron Lullaby", 7, 0},  {"New Wave Bossa Nova", 8, 0},
    {"Elegy of Emptiness", 9, 0},  {"Oath to Order", 10, 0}, {"Song of Time", 12, 0},
    {"Song of Healing", 13, 0},    {"Epona’s Song", 14, 0},  {"Song of Soaring", 15, 0},
    {"Song of Storms", 16, 0},     {"Lullaby Intro", 24, 0}};
constexpr const char* masks[] = {
    "Deku",      "Goron",      "Zora",        "Fierce Deity", "Truth",    "Kafei",
    "All-Night", "Bunny Hood", "Keaton",      "Garo",         "Romani",   "Circus Leader",
    "Postman",   "Couple",     "Great Fairy", "Gibdo",        "Don Gero", "Kamaro",
    "Captain",   "Stone",      "Bremen",      "Blast",        "Scents",   "Giant"};
constexpr const char* remains[] = {"Odolwa", "Goht", "Gyorg", "Twinmold"};
constexpr const char* temples[] = {"Woodfall", "Snowhead", "Great Bay", "Stone Tower"};
constexpr const char* houses[] = {"Swamp", "Oceanside"};
inline const std::vector<std::string> bottles = {
    "Empty bottle",  "Red potion", "Green potion", "Blue potion",  "Fairy",
    "Deku Princess", "Milk",       "Half milk",    "Fish",         "Bugs",
    "Blue fire",     "Poe",        "Big Poe",      "Spring water", "Hot spring water",
    "Zora egg",      "Gold dust",  "Mushroom",     "Seahorse",     "Chateau Romani"};
using Getter = std::function<int(const Bytes&)>;
using Setter = std::function<void(Bytes&, int)>;
inline int flag(const Bytes& b, int bit) {
    return (b[0x1f8 + bit / 8] >> (bit % 8)) & 1;
}
inline int wallet(const Bytes& b) {
    constexpr int caps[] = {99, 200, 500, 999};
    return caps[(word(b, 0x1f4) >> 12) & 3];
}
inline std::string ratio(int n, int total) {
    return std::to_string(n) + " / " + std::to_string(total);
}

template<class Session>
inline void populate(Menu::Tab& editor, Menu::Tab& progress, std::shared_ptr<Session> s,
                     std::function<void()> confirm, std::function<bool()> idle,
                     PromptText promptText = {}) {
    auto heading = [](Menu::Tab& tab, std::string text) {
        Menu::Row row;
        row.Key = text;
        row.Kind = Menu::RowKind::Heading;
        tab.Rows.push_back(std::move(row));
    };
    auto button = [](std::string key, std::string help, std::function<Menu::WriteResult()> run) {
        Menu::Row row;
        row.Key = key;
        row.Help = help;
        row.Kind = Menu::RowKind::Action;
        row.Activate = run;
        return row;
    };
    for (auto* tab : {&editor, &progress}) {
        if (s->live) continue;
        heading(*tab, "Save file");
        Menu::Row file;
        file.Key = s->live ? "Active file" : "File";
        file.Kind = s->live ? Menu::RowKind::Info : Menu::RowKind::Choice;
        file.Choices = {"File 1", "File 2", "File 3"};
        file.Read = [s] { return s->slot; };
        file.DynamicText = [s] {
            return s->original.empty() ? "Load a supported save."
                                       : "File " + std::to_string(s->slot + 1);
        };
        file.Write = [s, idle](int n) {
            if (!idle() || n < 0 || n > 2 || s->draft != s->original)
                return Menu::WriteResult{"Apply or discard pending edits before switching files.",
                                         true};
            s->load(n);
            return Menu::WriteResult{};
        };
        file.Help = s->live ? "Reads the active game while paused."
                            : "Reads the last permanent save in the selected slot.";
        if(tab==&progress) {
            tab->Rows.pop_back();
            auto group=button("Save file",file.Help,[]{return Menu::WriteResult{};});
            group.Children.push_back(std::move(file));
            tab->Rows.push_back(std::move(group));
        } else tab->Rows.push_back(std::move(file));
    }
    const std::string warning =
        s->live
            ? "Edits take effect immediately. Save in game to keep them, or quit without saving to "
              "discard them. Changing quest items or dungeon progress can affect story events."
            : "Applying changes overwrites the selected save file. Changing quest items or dungeon "
              "progress can affect story events.";
    if (!s->live) {
        auto apply = button("Apply changes", warning, [confirm] {
            confirm();
            return Menu::WriteResult{};
        });
        apply.Available = [s, idle] { return idle() && s->writable() && s->draft != s->original; };
        editor.Rows.push_back(std::move(apply));
        auto discard = button("Discard edits", "Reload this file from disk.", [s] {
            s->load(s->slot);
            return Menu::WriteResult{};
        });
        discard.Available = [s] { return s->draft != s->original; };
        editor.Rows.push_back(std::move(discard));
    }
    auto field = [&](std::string name, Menu::RowKind kind, int lo, int hi, Getter get, Setter set,
                     std::vector<std::string> choices = {}) {
        Menu::Row row;
        row.Key = name;
        row.Kind = kind;
        row.Minimum = lo;
        row.Maximum = hi;
        row.Choices = choices;
        row.Help = warning;
        row.Available = [s, idle] { return s->writable() && (s->live || idle()); };
        row.UnavailableReason =
            "Load a supported save. Classic Saving checkpoints can be edited during gameplay.";
        row.Read = [s, get, lo] { return s->draft.empty() ? lo : get(s->draft); };
        row.Write = [s, set, lo, hi, idle](int v) {
            if (v < lo || v > hi || (!s->live && !idle()))
                return Menu::WriteResult{"The save is busy.", true};
            return s->edit([&](Bytes& b) { set(b, v); });
        };
        editor.Rows.push_back(std::move(row));
    };
    using K = Menu::RowKind;
    auto textField = [&](std::string label, std::string hint, bool digitsOnly,
                         std::function<std::string(const Bytes&)> readText,
                         std::function<bool(const std::string&)> validateText,
                         std::function<bool(Bytes&, const std::string&)> writeText,
                         std::function<bool(const Bytes&)> ready = nullptr,
                         std::string unavailableText = {}) {
        Menu::Row row;
        row.Key = label;
        row.Kind = K::Action;
        row.Help = warning;
        row.DynamicText = [s, readText, unavailableText] {
            if (s->draft.empty()) return std::string{};
            auto text = readText(s->draft);
            return text.empty() ? unavailableText : text;
        };
        row.Available = [s, idle, ready, promptText] {
            return static_cast<bool>(promptText) && s->writable() && (s->live || idle()) &&
                   (!ready || ready(s->draft));
        };
        row.UnavailableReason = unavailableText.empty()
                                    ? "Load a supported save. Classic Saving checkpoints can be edited during gameplay."
                                    : "Unavailable for this save file.";
        row.Activate = [s, idle, promptText, label, hint, digitsOnly, readText, validateText, writeText]() -> Menu::WriteResult {
            if (!promptText || !s->writable() || (!s->live && !idle()))
                return Menu::WriteResult{"The save is busy.", true};
            promptText(TextPrompt{
                label,
                readText(s->draft),
                hint,
                digitsOnly,
                validateText,
                [s, idle, validateText, writeText](const std::string& next) -> Menu::WriteResult {
                    if (!validateText(next))
                        return Menu::WriteResult{"Invalid value.", true};
                    if (!s->live && !idle())
                        return Menu::WriteResult{"The save is busy.", true};
                    return s->edit([&](Bytes& b) { writeText(b, next); });
                }});
            return Menu::WriteResult{};
        };
        editor.Rows.push_back(std::move(row));
    };
    heading(editor, "Stats & meters");
    textField(
        "Player name", "Enter a name of 1 to 8 characters.", false,
        [](const Bytes& b) { return playerName(b); }, validPlayerName,
        [](Bytes& b, const std::string& next) { return setPlayerName(b, next); });
    field(
        "Heart capacity", K::Number, 3, 20, [](auto& b) { return word(b, 0x13a) / 16; },
        [](auto& b, int v) {
            put(b, 0x13a, v * 16);
            put(b, 0x13c, std::min(v * 16, word(b, 0x13c)));
        });
    field(
        "Current health", K::Number, 1, 80,
        [](auto& b) { return word(b, 0x13c) / 4; },
        [](auto& b, int v) { put(b, 0x13c, std::min(v * 4, word(b, 0x13a))); });
    field(
        "Rupees", K::Number, 0, 999, [](auto& b) { return word(b, 0x140); },
        [](auto& b, int v) {
            put(b, 0x140, std::min(v, wallet(b)));
            put(b, 0x24, 0);
        });
    field(
        "Magic", K::Number, 0, 96, [](auto& b) { return b[0x13f]; },
        [](auto& b, int v) { b[0x13f] = std::min(v, b[0x147] ? 96 : 48); });
    editor.Rows.back().Available = [s, idle] {
        return s->writable() && (s->live || idle()) && s->draft[0x146];
    };
    for (auto& row : editor.Rows) {
        if (row.Key=="Current health") {
            row.UpperLimit=[s]{return s->draft.empty()?1:word(s->draft,0x13a)/4;};
            row.Format=[](int n){char text[32];snprintf(text,sizeof(text),"%.2f hearts",n/4.0);return std::string(text);};
        }
        if (row.Key=="Rupees") row.UpperLimit=[s]{return s->draft.empty()?99:wallet(s->draft);};
        if (row.Key=="Magic") {
            row.Shown=[s]{return !s->draft.empty() && s->draft[0x146]!=0;};
            row.UpperLimit=[s]{return s->draft.empty()||!s->draft[0x147]?48:96;};
        }
    }
    heading(editor, "Equipment & upgrades");
    field(
        "Sword", K::Choice, 0, 3, [](auto& b) { return b[0x17a] & 15; },
        [](auto& b, int v) { b[0x17a] = (b[0x17a] & 240) | v; },
        {"None", "Kokiri Sword", "Razor Sword", "Gilded Sword"});
    field(
        "Shield", K::Choice, 0, 2, [](auto& b) { return b[0x17a] >> 4; },
        [](auto& b, int v) { b[0x17a] = (b[0x17a] & 15) | (v << 4); },
        {"None", "Hero’s Shield", "Mirror Shield"});
    for (int bombs : {0, 1}) {
        int shift = bombs * 3;
        field(
            bombs ? "Bomb bag" : "Quiver", K::Choice, 0, 3,
            [shift](auto& b) { return (b[0x1f4] >> shift) & 7; },
            [bombs, shift](auto& b, int v) {
                if (v == 0)
                    return;
                b[0x1f4] = (b[0x1f4] & ~(7 << shift)) | (v << shift);
                int id = bombs ? 6 : 1;
                setOwned(b, 0x17c, id, id, true);
                auto& ammo = b[bombs ? 0x1be : 0x1b9];
                ammo = std::min(int(ammo), (bombs ? 10 : 20) + v * 10);
            },
            bombs ? std::vector<std::string>{"Current upgrade unchanged","20 bombs","30 bombs","40 bombs"} : std::vector<std::string>{"Current upgrade unchanged","30 arrows","40 arrows","50 arrows"});
        editor.Rows.back().ChoiceAvailable = [](int v) { return v > 0; };
    }
    heading(editor, "Inventory & bottles");
    for (auto e : items)
        field(
            e.name, K::Toggle, 0, 1, [e](auto& b) { return owns(b, 0x17c, e.id); },
            [e](auto& b, int v) { setOwned(b, 0x17c, e.id, e.id, v); });
    auto contents = bottles;
    contents.insert(contents.begin(), "Current slot unchanged");
    for (int i = 0; i < 7; ++i)
        field(
            "Bottle " + std::to_string(i + 1), K::Choice, 0, 20,
            [i](auto& b) {
                int n = b[0x1ac + i] - 0x11;
                return n > 0 && n <= 20 ? n : 0;
            },
            [i](auto& b, int n) {
                if (n)
                    b[0x1ac + i] = 0x11 + n;
            },
            contents);
    heading(editor, "Masks");
    for (int i = 0; i < 24; ++i)
        field(
            masks[i], K::Toggle, 0, 1, [i](auto& b) { return owns(b, 0x194, 0x32 + i); },
            [i](auto& b, int v) { setOwned(b, 0x194, 0x32 + i, i, v); });
    auto quest = [&](std::string name, int bit) {
        field(
            name, K::Toggle, 0, 1, [bit](auto& b) { return flag(b, bit); },
            [bit](auto& b, int on) {
                auto& byte = b[0x1f8 + bit / 8];
                int mask = 1 << (bit % 8);
                byte = on ? byte | mask : byte & ~mask;
            });
    };
    heading(editor, "Quest & dungeons");
    textField(
        "Bombers’ code", "Use each digit from 1 to 5 exactly once.", true,
        [](const Bytes& b) { return bombersCode(b); }, validBombersCode,
        [](Bytes& b, const std::string& next) { return setBombersCode(b, next); },
        [](const Bytes& b) { return !bombersCode(b).empty(); }, "Unavailable");
    for (auto e : songs)
        quest(e.name, e.id);
    for (int i = 0; i < 4; ++i)
        quest(std::string(remains[i])+"’s Remains", i);
    for (int i = 0; i < 4; ++i) {
        heading(editor, temples[i]);
        for (int bit = 0; bit < 3; ++bit)
            field(
                std::array{"Boss key", "Compass", "Map"}[bit], K::Toggle, 0, 1,
                [=](auto& b) { return (b[0x1fc + i] >> bit) & 1; },
                [=](auto& b, int on) {
                    auto& n = b[0x1fc + i];
                    n = on ? n | (1 << bit) : n & ~(1 << bit);
                });
        field(
            "Small keys", K::Number, 0, 9,
            [i](auto& b) { return b[0x206 + i] == 255 ? 0 : b[0x206 + i]; },
            [i](auto& b, int v) { b[0x206 + i] = v; });
        field(
            "Stray fairies", K::Number, 0, 15, [i](auto& b) { return b[0x210 + i]; },
            [i](auto& b, int v) { b[0x210 + i] = v; });
    }
    for (int i = 0; i < 2; ++i)
        field(
            std::string(houses[i]) + " Skulltula tokens", K::Number, 0, 30,
            [i](auto& b) { return word(b, 0x1210 + i * 2); },
            [i](auto& b, int v) { put(b, 0x1210 + i * 2, v); });
    if (s->live) {
        heading(editor, "Warp & position");
        for (int action : {1, 2}) {
            auto row = button(
                action == 1 ? "Bookmark current position" : "Return to bookmarked position",
                "Available within the same room.", [s,action] {
                    bool ok = s->bookmark(action);
                    return Menu::WriteResult{ok ? "Done" : "No matching active position.", !ok};
                });
            editor.Rows.push_back(std::move(row));
        }
    }
    struct Objective {
        std::string name;
        int icon;
        Getter have;
    };
    using Group = std::vector<Objective>;
    Group inventory, maskList, bosses, melodies;
    for (auto e : items)
        inventory.push_back({e.name, e.tile, [e](auto& b) { return owns(b, 0x17c, e.id); }});
    for (auto e : songs)
        melodies.push_back({e.name, 0, [e](auto& b) { return flag(b, e.id); }});
    for (int i = 0; i < 4; ++i)
        bosses.push_back({remains[i], 89 + i, [i](auto& b) { return flag(b, i); }});
    for (int i = 0; i < 24; ++i)
        maskList.push_back({masks[i], 48 + i, [i](auto& b) { return owns(b, 0x194, 0x32 + i); }});
    Group equipment = {
        {"Gilded Sword", 77, [](auto& b) { return (b[0x17a] & 15) == 3; }},
        {"Mirror Shield", 80, [](auto& b) { return (b[0x17a] >> 4) == 2; }},
        {"Largest quiver", 83, [](auto& b) { return (b[0x1f4] & 7) == 3; }},
        {"Largest bomb bag", 86, [](auto& b) { return ((b[0x1f4] >> 3) & 7) == 3; }}};
    std::vector<std::pair<std::string, Group>> groups = {{"Boss remains", bosses},
                                                         {"Ocarina songs", melodies},
                                                         {"Inventory", inventory},
                                                         {"Equipment", equipment},
                                                         {"Masks", maskList}};
    auto count = [](const Group& g, const Bytes& b) {
        return int(std::count_if(g.begin(), g.end(), [&](auto& e) { return e.have(b); }));
    };
    using Lines = std::vector<Menu::ReportLine>;
    auto report = [&](std::string key, std::function<Lines(const Bytes&)> list) {
        auto row = button(key, "", [] { return Menu::WriteResult{}; });
        row.DynamicText = [s] {
            if(s->original.empty()) return std::string("Load a supported save.");
            return std::string(s->live?"Live progress from active File ":"Last saved progress for File ")+std::to_string(s->slot+1)+".";
        };
        row.Report = [s, list] {
            if (s->original.empty())
                return Lines{{s->live ? "Load a supported game file." : "This file has no supported save.", "", -1}};
            return list(s->original);
        };
        progress.Rows.push_back(std::move(row));
    };
    heading(progress, "Completion");
    auto tokens = [](const Bytes& b) {
        return std::min(30, word(b, 0x1210)) + std::min(30, word(b, 0x1212));
    };
    auto hearts = [](const Bytes& b) {
        return std::clamp((word(b, 0x13a) / 16 - 3) * 4 + (b[0x1fb] >> 4), 0, 68);
    };
    report("Overall completion", [=](auto& b) {
        int have = tokens(b) + hearts(b), total = 128;
        Lines lines;
        for (auto& [name, g] : groups) {
            auto n = count(g, b);
            have += n;
            total += g.size();
            lines.push_back({name, ratio(n, g.size()), g.front().icon});
        }
        lines.insert(lines.begin(),
                     {"Overall completion", std::to_string(100 * have / total) + "%", 89});
        lines.push_back({"Skulltula tokens", ratio(tokens(b), 60), 94});
        lines.push_back({"Heart upgrades (quarters)", ratio(hearts(b), 68), 95});
        return lines;
    });
    progress.Rows.back().ReportMeter=[s,groups,count,tokens,hearts]{
        int have=0,total=128;
        if(!s->original.empty()) have=tokens(s->original)+hearts(s->original);
        for(auto& [name,g]:groups){total+=g.size();if(!s->original.empty()) have+=count(g,s->original);}
        return std::pair{have,total};
    };
    auto missing = std::make_shared<bool>(false);
    Menu::Row filter;
    filter.Key = "Show only missing";
    filter.Read = [missing] { return *missing; };
    filter.Write = [missing](int n) {
        *missing = n;
        return Menu::WriteResult{};
    };
    heading(progress,"Checklist");
    for (auto& [name, g] : groups) {
        auto entries = g;
        auto title = name;
        report(title, [entries, title, missing, count](auto& b) {
            Lines lines{{title, ratio(count(entries, b), entries.size()), entries.front().icon}};
            for (auto& e : entries)
                if (!*missing || !e.have(b))
                    lines.push_back({e.name, e.have(b) ? "COLLECTED" : "MISSING", e.icon});
            return lines;
        });
        progress.Rows.back().Children.push_back(filter);
        progress.Rows.back().ReportMeter=[s,entries,count]{return std::pair{s->original.empty()?0:count(entries,s->original),int(entries.size())};};
    }
    report("Collectibles", [](auto& b) {
        Lines lines;
        for (int i = 0; i < 2; ++i)
            lines.push_back({std::string(houses[i]) + " Skulltula tokens",
                             ratio(word(b, 0x1210 + 2 * i), 30), 94});
        for (int i = 0; i < 4; ++i)
            lines.push_back(
                {std::string(temples[i]) + " stray fairies", ratio(b[0x210 + i], 15), 100});
        return lines;
    });
    report("This cycle", [](auto& b) {
        Lines lines = {{"Day", std::to_string(b[0x14]), 0},
                       {"Heart containers", ratio(word(b, 0x13a) / 16, 20), 95},
                       {"Pieces toward next container", ratio(b[0x1fb] >> 4, 4), 95},
                       {"Carried rupees", std::to_string(word(b, 0x140)), -1}};
        for (int i = 0; i < 7; ++i) {
            int n = b[0x1ac + i] - 0x12;
            lines.push_back({"Bottle " + std::to_string(i + 1),
                             n >= 0 && n < int(bottles.size()) ? bottles[n]
                             : n == 255 - 0x12                 ? "No bottle"
                                                               : "Other contents",
                             -1});
        }
        return lines;
    });
}
}
