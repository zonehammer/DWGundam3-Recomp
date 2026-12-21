// Lost Planet 2's cheats (F1 > Cheats and the launcher), all off by default and
// all live: god mode, infinite ammo, infinite thermal energy, infinite Battle
// Gauge. Each one sits on the game's single function for that number and only
// turns away the part that takes something from the player:
//
//   sub_831EB198(character, f1 = change)        life; every character class shares it.
//                                               Returns 1 = still alive, 0 = dead.
//   sub_831F4D38(character, f1 = change)        thermal energy (mEnergy +6340, mEnergyMax +6336)
//   sub_82F18028(weapon, r4 = change)           rounds (mBulletNum +8412, mBulletMax +8414);
//                                               grenades are weapons too
//   sub_8246B8A8(game, r4 = team, r5 = change)  Battle Gauge (game +3492 + team * 4), -500 a death,
//                                               -1000 in a VS
//
// Who the player is: the game keeps the local players' bodies at 0x837752F8 (two
// of them, split screen) and sets them every frame in sub_832C7170 from the unit
// control's mpChar (+64). In a VS that is the VS itself, and the pilot is mpSubChar
// (+76); both are covered. Enemies, the other soldiers and parked VSs are not.
//
// The game still has developer switches for some of this in mSystemFlag (bit n is
// 0x80000000 >> n: SYS_NOHIT_PL 3, SYS_PL_NOCALC_ENERGY 10, SYS_BULLET_INFINITY 22).
// They are not used: "no hit" also drops the hits scripted scenes wait for, "no
// energy" also refuses pick-ups, and "bullet infinity" covers the whole team.
//
// Falling out of the level still kills: that never goes through the life function.
//
// Test steps for DWG3_AUTOPRESS (input.cpp): CHEATS:n, HURT:n, SPEND:n, GAUGE:n.
// DWG3_CHEAT_TRACE=1 logs every change the player gets.
#include "game.h"

#if GAME_LP2
#include "cheats.h"
#include "log.h"
#include "options.h"
#include "ppc_recomp_shared.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

extern "C" void __imp__sub_831EB198(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_831F4D38(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_82F18028(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_8246B8A8(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_832C7170(PPCContext& ctx, uint8_t* base);

namespace
{
    constexpr uint32_t kPlayers = 0x837752F8;      // character*[2]
    constexpr uint32_t kGame = 0x837A91DC;         // the object with the Battle Gauges
    constexpr uint32_t kLifeMax = 6324, kLife = 6328, kEnergyMax = 6336, kEnergy = 6340;
    constexpr uint32_t kRounds = 8412, kSpare = 8414, kOwner = 8564;
    constexpr uint32_t kControlBody = 64, kControlPilot = 76;
    constexpr uint32_t kGauges = 3492;

    std::atomic<uint32_t> s_pilots[2]{};           // who sits in each player's VS
    std::atomic<int> s_hurt{ 0 }, s_spend{ 0 }, s_gauge{ 0 };   // test steps

    float LoadFloat(uint8_t* base, uint32_t at)
    {
        uint32_t bits = PPC_LOAD_U32(at);
        float v;
        std::memcpy(&v, &bits, 4);
        return v;
    }

    bool IsPlayer(uint8_t* base, uint32_t character)
    {
        if (!character)
            return false;
        for (uint32_t i = 0; i < 2; i++)
            if (PPC_LOAD_U32(kPlayers + i * 4) == character || s_pilots[i].load(std::memory_order_relaxed) == character)
                return true;
        return false;
    }

    bool Tracing()
    {
        static const bool s_on = std::getenv("DWG3_CHEAT_TRACE") != nullptr;
        return s_on;
    }

    // One line the first time each cheat does something.
    void Once(std::atomic<bool>& said, const char* what)
    {
        if (!said.exchange(true))
            dwg3::Log("Cheats: %s at work", what);
    }
}

namespace dwg3::cheats
{
    void TestHurt(int n) { s_hurt = n; }
    void TestSpend(int n) { s_spend = n; }
    void TestGauge(int n) { s_gauge = n; }
}

PPC_FUNC(sub_831EB198)
{
    const uint32_t body = ctx.r3.u32;
    const double change = ctx.f1.f64;
    const bool player = change < 0 && IsPlayer(base, body);
    if (player && dwg3::options::GodMode())
    {
        static std::atomic<bool> s_said{ false };
        Once(s_said, "god mode");
        if (Tracing())
            dwg3::Log("Cheats: life %.0f, %.1f turned away", LoadFloat(base, body + kLife), change);
        ctx.r3.u64 = 1;
        return;
    }
    const uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_831EB198(ctx, base);
    if (player && Tracing())
        dwg3::Log("Cheats: life %+.1f -> %.0f of %.0f (from %08X, body %08X)", change, LoadFloat(base, body + kLife),
                 LoadFloat(base, body + kLifeMax), lr, body);
}

PPC_FUNC(sub_831F4D38)
{
    const uint32_t body = ctx.r3.u32;
    const double change = ctx.f1.f64;
    const bool player = change < 0 && IsPlayer(base, body);
    if (player && dwg3::options::InfiniteEnergy())
    {
        static std::atomic<bool> s_said{ false };
        Once(s_said, "infinite thermal energy");
        // Full rather than left as it is, so it also works from an empty tank.
        PPC_STORE_U32(body + kEnergy, PPC_LOAD_U32(body + kEnergyMax));
        if (Tracing())
            dwg3::Log("Cheats: energy %.0f, %.1f turned away", LoadFloat(base, body + kEnergy), change);
        ctx.r3.u64 = 1;
        return;
    }
    const uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_831F4D38(ctx, base);
    if (player && Tracing())
        dwg3::Log("Cheats: energy %+.1f -> %.0f of %.0f (from %08X)", change, LoadFloat(base, body + kEnergy),
                 LoadFloat(base, body + kEnergyMax), lr);
}

PPC_FUNC(sub_82F18028)
{
    const uint32_t weapon = ctx.r3.u32;
    const int change = ctx.r4.s16;
    const bool player = change < 0 && IsPlayer(base, PPC_LOAD_U32(weapon + kOwner));
    // An empty weapon is left to the game: it has nothing to fire.
    if (player && dwg3::options::InfiniteAmmo() && int16_t(PPC_LOAD_U16(weapon + kRounds)) > 0)
    {
        static std::atomic<bool> s_said{ false };
        Once(s_said, "infinite ammo");
        if (Tracing())
            dwg3::Log("Cheats: rounds %d, %d turned away", int16_t(PPC_LOAD_U16(weapon + kRounds)), change);
        ctx.r3.u64 = 1;
        return;
    }
    const uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_82F18028(ctx, base);
    if (player && Tracing())
        dwg3::Log("Cheats: rounds %+d -> %d, %d in all (weapon type %u, from %08X)", change,
                 int16_t(PPC_LOAD_U16(weapon + kRounds)), int16_t(PPC_LOAD_U16(weapon + kSpare)),
                 PPC_LOAD_U16(weapon + 28) & 0xFF, lr);
}

PPC_FUNC(sub_8246B8A8)
{
    const uint32_t game = ctx.r3.u32, team = ctx.r4.u32;
    const int change = ctx.r5.s32;
    const bool ours = team == 0 && change < 0;
    if (ours && dwg3::options::InfiniteGauge())
    {
        static std::atomic<bool> s_said{ false };
        Once(s_said, "infinite Battle Gauge");
        if (Tracing())
            dwg3::Log("Cheats: Battle Gauge %d, %d turned away", int(PPC_LOAD_U32(game + kGauges)), change);
        return;
    }
    const uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_8246B8A8(ctx, base);
    if (ours && Tracing())
        dwg3::Log("Cheats: Battle Gauge %+d -> %d (from %08X)", change, int(PPC_LOAD_U32(game + kGauges)), lr);
}

// Every frame, for each unit control: where the game sets the players' bodies.
PPC_FUNC(sub_832C7170)
{
    const uint32_t control = ctx.r3.u32;
    __imp__sub_832C7170(ctx, base);
    const uint32_t body = PPC_LOAD_U32(control + kControlBody);
    if (!body)
        return;
    for (uint32_t i = 0; i < 2; i++)
        if (PPC_LOAD_U32(kPlayers + i * 4) == body)
            s_pilots[i].store(PPC_LOAD_U32(control + kControlPilot), std::memory_order_relaxed);
    if (PPC_LOAD_U32(kPlayers) != body)
        return;

    // The test steps, through the same functions the game uses.
    if (s_hurt.load(std::memory_order_relaxed))
    {
        PPCContext call = ctx;
        call.r3.u64 = body;
        call.r5.u64 = 0;
        call.f1.f64 = -double(s_hurt.exchange(0));
        sub_831EB198(call, base);
        dwg3::Log("Cheats: test, hurt: life is now %.0f", LoadFloat(base, body + kLife));
    }
    if (s_spend.load(std::memory_order_relaxed))
    {
        PPCContext call = ctx;
        call.r3.u64 = body;
        call.f1.f64 = -double(s_spend.exchange(0));
        sub_831F4D38(call, base);
        dwg3::Log("Cheats: test, spend: energy is now %.0f", LoadFloat(base, body + kEnergy));
    }
    if (s_gauge.load(std::memory_order_relaxed))
    {
        const uint32_t game = PPC_LOAD_U32(kGame);
        PPCContext call = ctx;
        call.r3.u64 = game;
        call.r4.u64 = 0;
        call.r5.s64 = -s_gauge.exchange(0);
        sub_8246B8A8(call, base);
        dwg3::Log("Cheats: test, gauge: Battle Gauge is now %d", int(PPC_LOAD_U32(game + kGauges)));
    }
}
#endif
