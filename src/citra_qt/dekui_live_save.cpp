// SPDX-License-Identifier: GPL-2.0-or-later
#include <cmath>
#include "core/core.h"
#include "core/hle/kernel/process.h"
#include "core/hle/kernel/kernel.h"
#include "core/memory.h"
#include "mm3d/simple_cheats.h"
#include "citra_qt/dekui_save_session.h"
namespace MM3D::DesktopSave {
bool Snapshot(u8* data, size_t size) {
    auto& system = Core::System::GetInstance();
    if (!data || size != LiveSnapshotSize || !system.IsPoweredOn()) return false;
    auto process = system.Kernel().GetCurrentProcess();
    if (!process || !process->codeset || process->codeset->program_id != 0x0004000000125500ULL) return false;
    struct Reader {
        Memory::MemorySystem& memory;
        const Kernel::Process& process;
        std::optional<u32> Read(u32 address) { return memory.Read32OrNullopt(process, address); }
    } reader{system.Memory(), *process};
    if (!MM3D::SimpleCheats::CodeMatches(reader) || !MM3D::SimpleCheats::InGame(reader)) return false;
    const auto slot = reader.memory.Read16(*process, 0x7887f0);
    if (slot >= 3) return false;
    reader.memory.ReadBlock(*process, 0x7751d8, data, size - 1);
    data[size - 1] = static_cast<u8>(slot);
    return true;
}

bool Apply(const u8* before, const u8* edited, size_t size) {
    std::array<u8, LiveSnapshotSize> current{};
    if (!before || !edited || size != LiveSnapshotSize || !Snapshot(current.data(), size) ||
        current.back() != before[size - 1] || current.back() != edited[size - 1]) return false;
    if (!std::equal(before + BombersOffset, before + LiveSize, edited + BombersOffset)) {
        unsigned digits = 0;
        for (size_t i = BombersOffset; i < LiveSize; ++i) {
            if (current[i] != before[i] || edited[i] < 1 || edited[i] > 5) return false;
            digits |= 1u << edited[i];
        }
        if (digits != 0x3e) return false;
    }
    constexpr size_t nameStart = NameOffset, nameEnd = NameOffset + NameLength * 2;
    if (!std::equal(before + nameStart, before + nameEnd, edited + nameStart)) {
        bool padding = false, has_text = false;
        for (size_t i = nameStart; i < nameEnd; i += 2) {
            if (current[i] != before[i] || current[i + 1] != before[i + 1]) return false;
            const unsigned ch = edited[i] | (static_cast<unsigned>(edited[i + 1]) << 8);
            if (!ch) {
                padding = true;
                continue;
            }
            if (padding || ch < 32 || (ch >= 127 && ch <= 159) || (ch >= 0xd800 && ch <= 0xdfff) ||
                ch == 0x2028 || ch == 0x2029 || ch >= 0xfffe) return false;
            has_text |= ch != ' ';
        }
        if (!has_text) return false;
    }
    for (size_t i = 0; i + 1 < size; ++i) {
        if (before[i] == edited[i]) continue;
        const bool editable = (i >= nameStart && i < nameEnd) || (i >= 0x24 && i < 0x26) ||
            (i >= 0x13a && i < 0x13e) || i == 0x13f || (i >= 0x140 && i < 0x142) || i == 0x17a ||
            (i >= 0x17c && i <= 0x1b2) || i == 0x1b9 || i == 0x1be || i == 0x1f4 ||
            (i >= 0x1f8 && i < 0x200) || (i >= 0x206 && i < 0x20a) || (i >= 0x210 && i < 0x214) ||
            (i >= 0x1210 && i < 0x1214) || i >= BombersOffset;
        if (!editable || current[i] != before[i]) return false;
    }
    auto& system = Core::System::GetInstance();
    auto process = system.Kernel().GetCurrentProcess();
    for (size_t i = 0; i + 1 < size; ++i)
        if (before[i] != edited[i]) system.Memory().Write8(*process, 0x7751d8 + i, edited[i]);
    return true;
}

bool Bookmark(int action) {
    struct Position { u32 context,player; u16 scene; u8 slot,room; std::array<float,3> xyz; };
    static std::optional<Position> mark;
    if(action<0) { mark.reset(); return true; }
    std::array<u8, LiveSnapshotSize> snapshot{};
    if(!Snapshot(snapshot.data(),snapshot.size())) return false;
    auto& system=Core::System::GetInstance();
    const auto process=system.Kernel().GetCurrentProcess();
    auto& m=system.Memory();
    auto ptr=[&](u32 addr){return m.Read32OrNullopt(*process,addr).value_or(0);};
    const u32 ctx=ptr(ptr(0x72f5c0)+0x16c), player=ptr(ctx+0x20dc);
    if(player<0x100000 || player>0x3fff0000 || player%4 || (ptr(player)&0xffffff)!=0x20000 ||
       ptr(ctx+0x408+0xa4)!=player) return false;
    Position here{ctx,player,m.Read16(*process,ctx+0x148),snapshot.back(),m.Read8(*process,player+3),{}};
    m.ReadBlock(*process,player+0x24,here.xyz.data(),sizeof(here.xyz));
    for(float v:here.xyz) if(!std::isfinite(v)) return false;
    if(action==1){mark=here;return true;}
    if(!mark || mark->context!=ctx || mark->player!=player || mark->slot!=here.slot ||
        mark->scene!=here.scene || mark->room!=here.room) return false;
    if(action==2) m.WriteBlock(*process,player+0x24,mark->xyz.data(),sizeof(mark->xyz));
    return action==0 || action==2;
}
LiveAccess GuestAccess(){return {Snapshot,Apply,Bookmark};}
}
