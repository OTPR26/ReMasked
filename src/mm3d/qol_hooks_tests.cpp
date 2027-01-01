// SPDX-License-Identifier: GPL-2.0-or-later
#include "mm3d/fast_time.h"
#include "mm3d/dialogue_speed.h"
#include "mm3d/arrow_cycle.h"
#include "mm3d/movement_assists.h"
#include "mm3d/movement_speed.h"

#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace {
using U32 = std::uint32_t;

void Require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

struct Memory {
    std::unordered_map<U32, U32> words;
    std::optional<U32> Read(U32 at) const {
        const auto it = words.find(at);
        return it == words.end() ? std::nullopt : std::optional<U32>(it->second);
    }
    void Write(U32 at, U32 value) { words[at] = value; }
};

void WriteByte(Memory& m, U32 at, U32 value) {
    const U32 aligned = at & ~3u;
    const unsigned shift = (at & 3u) * 8u;
    const U32 prev = m.Read(aligned).value_or(0);
    m.Write(aligned, (prev & ~(0xffu << shift)) | ((value & 0xffu) << shift));
}

void WriteHalf(Memory& m, U32 at, U32 value) {
    const U32 aligned = at & ~3u;
    const unsigned shift = (at & 2u) * 8u;
    const U32 prev = m.Read(aligned).value_or(0);
    m.Write(aligned, (prev & ~(0xffffu << shift)) | ((value & 0xffffu) << shift));
}

void TestFreezeTimeInTemples() {
    using namespace MM3D::FastTime;
    constexpr U32 Static = 0x20000, Play = 0x30000;
    for (U32 scene : {0x1bu, 0x1fu, 0x21u, 0x44u, 0x49u, 0x5fu, 0x16u, 0x18u, 0x36u}) {
        Require(TempleScene(scene), "temple/boss scene should freeze");
        Memory m;
        m.words[StaticPointer] = Static;
        WriteHalf(m, Static + 0x32, 2);
        WriteHalf(m, Play + SceneSpeedOffset, 3);
        WriteHalf(m, Play + 0x148, scene);
        m.words[ExtraTimeSpeed] = 0;
        std::array<U32, 16> r{};
        r[0] = Static; r[4] = Play;
        Update(m, r, FirstSVC, false, true);
        Require(r[15] == AfterClockTick, "clock tick must skip inside temple/boss");
        Require(Half(m, Static + 0x32) == 2u, "rate must stay intact when frozen");
        // Inverted Song of Time inside temple also freezes cleanly.
        m.words[ExtraTimeSpeed] = 0xffffffffu;
        r[15] = 0;
        Update(m, r, FirstSVC, true, true);
        Require(r[15] == AfterClockTick, "inverted clock tick must skip inside temple/boss");
        // Turning option off resumes immediately.
        Update(m, r, FirstSVC, false, false);
        Require(r[15] == UpdatePC + 4, "disabling temple freeze must resume immediately");
    }
    // Non-temple scenes (e.g. Clock Town 0x6c, Termina Field 0x2d) advance normally.
    for (U32 scene : {0x00u, 0x2du, 0x6cu, 0x6du}) {
        Require(!TempleScene(scene), "overworld/town scene must not freeze");
        Memory m;
        WriteHalf(m, Static + 0x32, 2);
        WriteHalf(m, Play + SceneSpeedOffset, 3);
        WriteHalf(m, Play + 0x148, scene);
        m.words[ExtraTimeSpeed] = 0;
        std::array<U32, 16> r{};
        r[0] = Static; r[4] = Play;
        Update(m, r, FirstSVC, false, true);
        Require(r[15] == UpdatePC + 4, "non-temple scene must advance normally");
    }
}

void TestDialogueSpeed() {
    using namespace MM3D::DialogueSpeed;
    Require(Instruction(PC, Word) == (0xef000000u | SVC), "dialogue hook instruction");
    Require(Instruction(PC, Word ^ 1) == (Word ^ 1), "dialogue guard mismatch");
    std::array<U32, 64> f{};
    // Normal: s2 * s0 unchanged.
    f[0] = std::bit_cast<U32>(0.5f);
    f[2] = std::bit_cast<U32>(0.1f);
    Apply(f, 0);
    Require(std::abs(std::bit_cast<float>(f[0]) - 0.05f) < 1e-6f, "normal speed");
    // 2x: doubled positive delta.
    f[0] = std::bit_cast<U32>(0.5f);
    f[2] = std::bit_cast<U32>(0.1f);
    Apply(f, 1);
    Require(std::abs(std::bit_cast<float>(f[0]) - 0.10f) < 1e-6f, "2x speed");
    // Instant: delta -> 0.0f (triggers native vldrls 99999.0f).
    f[0] = std::bit_cast<U32>(0.5f);
    f[2] = std::bit_cast<U32>(0.1f);
    Apply(f, 2);
    Require(std::bit_cast<float>(f[0]) == 0.0f, "instant speed");
    // Already-zero (native skip/paused) remains zero in all modes.
    f[0] = std::bit_cast<U32>(0.0f);
    f[2] = std::bit_cast<U32>(0.1f);
    Apply(f, 1);
    Require(std::bit_cast<float>(f[0]) == 0.0f, "zero delta must stay zero");
}

void TestArrowCycle() {
    using namespace MM3D::ArrowCycle;
    Require(Instruction(TriggerPC, TriggerWord) == (0xef000000u | FirstSVC), "arrow trigger hook");
    Require(Instruction(StepPC, StepWord) == (0xef000000u | (FirstSVC + 1)), "arrow step hook");
    Hook hook;
    Input in;
    enabled.store(true);
    std::array<U32, 16> r{};
    // Native ZL still steps forward (+1).
    r[3] = 0x4000u; r[5] = 0;
    hook.Handle(r, FirstSVC, in);
    Require(r[15] == EnterSwitchPC, "ZL enters arrow switch");
    hook.Handle(r, FirstSVC + 1, in);
    Require(r[5] == 1u && r[15] == AfterStepMaskPC, "ZL cycles forward");
    // Queued L cycles backward (-1 mod 4 -> 3).
    r[3] = 0; r[5] = 0;
    in.pending.store(-1);
    hook.Handle(r, FirstSVC, in);
    Require(r[15] == EnterSwitchPC, "L enters arrow switch");
    hook.Handle(r, FirstSVC + 1, in);
    Require(r[5] == 3u && r[15] == AfterStepMaskPC, "L cycles backward");
    // Queued R cycles forward (+1).
    r[3] = 0; r[5] = 3;
    in.pending.store(1);
    hook.Handle(r, FirstSVC, in);
    Require(r[15] == EnterSwitchPC, "R enters arrow switch");
    hook.Handle(r, FirstSVC + 1, in);
    Require(r[5] == 0u && r[15] == AfterStepMaskPC, "R wraps 3 -> 0");
    // Idle returns cleanly.
    r[3] = 0;
    hook.Handle(r, FirstSVC, in);
    Require(r[15] == ReturnSwitchPC, "no input skips arrow switch");
    enabled.store(false);
}

void TestMovementAssists() {
    using namespace MM3D::MovementAssists;
    constexpr U32 Root = 0x200000, Play = 0x210000, Player = 0x09000000;
    Memory m;
    m.words[0x72f5c0] = Root;
    m.words[Root + 0x16c] = Play;
    m.words[Play + 0x13c] = 0x0402u;
    m.words[Play + 0x20dc] = Player;
    m.words[Player] = 0x020000u;

    // 1. Roll Dash
    RollDashState rd;
    roll_dash.store(true);
    m.words[PadButtonsAddr] = 1u; // A held
    m.words[Player + 0xe14] = RollAction;
    m.words[Player + 0x11e4c] = 0u; // human forward roll
    WriteByte(m, Player + 0x20b, 0); // no Bunny Hood equipped
    std::array<U32, 16> r{};
    r[4] = Player;
    rd.Handle(m, r, FirstSVC);
    Require(r[3] == DashInputLiteral, "roll dash input literal preserved");
    m.words[Player + 0xe14] = RunAction;
    rd.Handle(m, r, FirstSVC);
    rd.Handle(m, r, FirstSVC + 1);
    Require(r[0] == 4u, "roll dash engages native 1.5x Bunny Hood run");
    // Releasing A immediately cancels dash.
    m.words[PadButtonsAddr] = 0u;
    rd.Handle(m, r, FirstSVC);
    rd.Handle(m, r, FirstSVC + 1);
    Require(r[0] == 0u, "releasing A restores stock mask/speed");
    roll_dash.store(false);

    // 2. Swim Burst & Climb Hop
    BurstInput bi;
    swim_burst.store(true);
    climb_hop.store(true);
    m.words[Player + 0x11db0] = 0x08000000u; // InWater
    m.words[Player + 0x11db4] = 0u;          // !Underwater
    m.words[Player + 0x11db8] = 0u;          // !ZoraFastSwimming
    m.words[Player + 0x94] = 0u;             // !Grounded
    bi.Filter(m, 0x2u, true, 1000000);       // Press B
    Require(bi.SwimFactor(Player, 1100000) > 1.5f, "swim burst active after B tap");
    Require(bi.SwimFactor(Player, 1500000) == 1.f, "swim burst expires after duration");
    // Climb hop
    m.words[Player + 0x11db0] = 0u;
    m.words[Player + 0xe14] = ClimbAction;
    bi.Filter(m, 0u, true, 2000000);         // Release B
    bi.Filter(m, 0x2u, true, 2010000);       // Press B on ladder
    Require(bi.ClimbFactor(Player, 2100000) > 2.f, "climb hop active after B tap");
    Require(bi.ClimbFactor(Player, 2400000) == 1.f, "climb hop expires after duration");
    // MovementSpeed integration with swim_assist & climb_assist
    m.words[Player + 0x11db0] = 0x08000000u;
    m.words[Player + 0x64] = std::bit_cast<U32>(2.0f);
    std::array<U32, 64> f{};
    r[0] = Player;
    MM3D::MovementSpeed::Apply(m, r, f, 0, 1.f, 1.f, 1.f, 1.85f, 1.f);
    Require(std::abs(std::bit_cast<float>(f[2]) - 3.70f) < 1e-4f, "swim burst scales X velocity");
    swim_burst.store(false);
    climb_hop.store(false);
}

void CheckBinary(const char* path) {
    std::ifstream file(path, std::ios::binary);
    Require(bool(file), "cannot open guest code.bin");
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(file), {}};
    Memory m;
    auto load = [&](U32 start, U32 size) {
        Require(start >= 0x100000 && start - 0x100000 + size <= bytes.size(), "range outside code.bin");
        for (U32 p = start; p < start + size; p += 4) {
            const auto i = p - 0x100000;
            m.words[p] = U32(bytes[i]) | (U32(bytes[i + 1]) << 8) |
                         (U32(bytes[i + 2]) << 16) | (U32(bytes[i + 3]) << 24);
        }
    };
    for (const auto& s : MM3D::FastTime::Signatures) load(s.start, s.size);
    load(MM3D::DialogueSpeed::SigStart, MM3D::DialogueSpeed::SigSize);
    load(MM3D::ArrowCycle::SigStart, MM3D::ArrowCycle::SigSize);
    load(MM3D::MovementAssists::InputSig.start, MM3D::MovementAssists::InputSig.size);
    load(MM3D::MovementAssists::SpeedSig.start, MM3D::MovementAssists::SpeedSig.size);

    Require(MM3D::FastTime::CodeMatches(m), "FastTime CodeMatches failed on real binary");
    Require(MM3D::DialogueSpeed::CodeMatches(m), "DialogueSpeed CodeMatches failed on real binary");
    Require(MM3D::ArrowCycle::CodeMatches(m), "ArrowCycle CodeMatches failed on real binary");
    Require(MM3D::MovementAssists::CodeMatches(m), "MovementAssists CodeMatches failed on real binary");

    // Flip 1 bit in each signature to verify rejection.
    m.words[MM3D::DialogueSpeed::SigStart] ^= 1;
    Require(!MM3D::DialogueSpeed::CodeMatches(m), "mutated DialogueSpeed accepted");
    m.words[MM3D::DialogueSpeed::SigStart] ^= 1;
    m.words[MM3D::ArrowCycle::SigStart] ^= 1;
    Require(!MM3D::ArrowCycle::CodeMatches(m), "mutated ArrowCycle accepted");
    m.words[MM3D::ArrowCycle::SigStart] ^= 1;
    m.words[MM3D::MovementAssists::InputSig.start] ^= 1;
    Require(!MM3D::MovementAssists::CodeMatches(m), "mutated MovementAssists accepted");
    m.words[MM3D::MovementAssists::InputSig.start] ^= 1;
}
} // namespace

int main(int argc, char** argv) try {
    TestFreezeTimeInTemples();
    TestDialogueSpeed();
    TestArrowCycle();
    TestMovementAssists();
    if (argc > 1) CheckBinary(argv[1]);
    std::cout << "PASS qol_hooks: temple time freeze, dialogue speed, L/R arrow cycle, roll dash, swim burst, climb hop\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL qol_hooks: " << e.what() << '\n';
    return 1;
}
