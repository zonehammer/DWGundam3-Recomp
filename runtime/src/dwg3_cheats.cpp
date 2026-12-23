// Dynasty Warriors: Gundam 3's cheats: god mode (armor never drops) and
// infinite SP (the SP gauge stays full).
//
// Every unit in a mission is an entry of one array at 0x827C9510, 0x180 bytes each, and
// the players' are its first ones (sub_82393570: player n -> entry n): player 1's is
// 0x827C9510, player 2's (split screen) 0x827C9690. A player's armor, SP and boost live in a small
// record of its own on the heap, found with memory snapshots taken while playing (armor
// 3900 -> 2521 -> 1972 -> 1860, SP 0 -> 740 -> 1030 -> 1456):
//   +0x00  the player's entry in that array
//   +0x10  max armor     +0x14  armor
//   +0x18  max SP        +0x1C  SP
//   +0x2E  boost (u16)   +0x30  max boost (u16): the thruster gauge
// (big-endian, u32 but for the boost; the record is the pilot object's +0x110). The boost is
// worked out once per update by sub_8230C288: +1/50 of the maximum (1/200 after it ran out,
// until it is full again), or minus the cost of the move being made.
// It is found by that layout - a search of the game's memory on a
// thread of its own, at most every 2 s while a cheat is on and its record isn't known -
// and checked again each frame before anything is written. Each frame (VdSwap) each gauge
// whose cheat is on is set to its maximum. Each player has their own.
#include "game.h"
#include "log.h"
#include "memory.h"
#include "options.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#if GAME_DWG3
namespace dwg3::cheats
{
    namespace
    {
        constexpr uint32_t kUnits = 0x827C9510u, kUnitSize = 0x180, kPlayers = 0x82678BF4u;   // the array; how many players
        constexpr uint32_t Unit(int player) { return kUnits + uint32_t(player) * kUnitSize; }

        uint32_t Ld(uint32_t a)
        {
            const uint8_t* p = g_mem.base + a;
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }
        void St(uint32_t a, uint32_t v)
        {
            uint8_t* p = g_mem.base + a;
            p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
        }

        // The record's layout, read from the host bytes `p` (big-endian).
        bool Looks(const uint8_t* p, int player)
        {
            auto be = [&](int o) { return uint32_t(p[o]) << 24 | uint32_t(p[o + 1]) << 16 | uint32_t(p[o + 2]) << 8 | p[o + 3]; };
            const uint32_t maxArmor = be(0x10), armor = be(0x14), maxSp = be(0x18), sp = be(0x1C);
            return be(0) == Unit(player) && maxArmor >= 100 && maxArmor <= 1000000 && armor <= maxArmor && maxSp >= 100 &&
                   maxSp <= 100000 && sp <= maxSp;
        }

        std::atomic<uint32_t> s_record[2] = {};   // guest addresses of the players' records, 0 = not known
        std::atomic<bool> s_searching{ false };

        // The search: every committed range of the game's heaps, 4-byte steps, for the records not known yet.
        void Search()
        {
            uint32_t found[2] = { s_record[0], s_record[1] };
            const bool had[2] = { found[0] != 0, found[1] != 0 };
#ifdef _WIN32
            uint8_t* base = g_mem.base;
            uint64_t a = 0x40000000ull;
            while (a < 0x7F000000ull && !(found[0] && found[1]))
            {
                MEMORY_BASIC_INFORMATION mbi{};
                if (!VirtualQuery(base + a, &mbi, sizeof(mbi)))
                    break;
                uint64_t start = uint64_t(static_cast<uint8_t*>(mbi.BaseAddress) - base);
                uint64_t end = std::min<uint64_t>(start + mbi.RegionSize, 0x7F000000ull);
                if (start < a)
                    start = a;
                const bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
                if (readable && end > start + 32)
                    for (uint64_t o = start; o + 32 <= end; o += 4)
                    {
                        const uint8_t* p = base + o;
                        if (p[0] != 0x82 || p[1] != 0x7C)
                            continue;
                        for (int n = 0; n < 2; n++)
                            if (!found[n] && Looks(p, n))
                                found[n] = uint32_t(o);
                    }
                if (end <= a)
                    break;
                a = end;
            }
#endif
            for (int n = 0; n < 2; n++)
                if (found[n] && !had[n])
                {
                    s_record[n] = found[n];
                    Log("Cheats: player %d's gauges found at %08X (armor %u of %u, SP %u of %u, boost %u of %u; %u players)", n + 1, found[n],
                        Ld(found[n] + 0x14), Ld(found[n] + 0x10), Ld(found[n] + 0x1C), Ld(found[n] + 0x18),
                        Ld(found[n] + 0x2C) & 0xFFFF, Ld(found[n] + 0x30) >> 16, Ld(kPlayers));
                }
            s_searching = false;
        }
    }

    // Each frame (VdSwap).
    void OnFrame()
    {
        bool wanted = false;
        for (int n = 0; n < 2; n++)
        {
            const bool god = options::PlayerCheat(n, options::kCheatGod), sp = options::PlayerCheat(n, options::kCheatSp),
                       boost = options::PlayerCheat(n, options::kCheatBoost);
            static int s_was[2] = {};
            if (const int now = god | sp << 1 | boost << 2; now != s_was[n])
            {
                Log("Cheats: player %d - god mode %s, infinite SP %s, infinite boost %s", n + 1, god ? "on" : "off", sp ? "on" : "off",
                    boost ? "on" : "off");
                s_was[n] = now;
            }
            uint32_t r = s_record[n];
            if (r && !Looks(g_mem.base + r, n))
            {
                s_record[n] = 0;   // the mission ended (or the memory went to something else)
                r = 0;
                Log("Cheats: player %d's record is gone (end of the mission)", n + 1);
            }
            if (!r && (god || sp || boost) && (n == 0 || Ld(kPlayers) >= 2))
                wanted = true;
            if (r && god)
                St(r + 0x14, Ld(r + 0x10));
            if (r && sp)
                St(r + 0x1C, Ld(r + 0x18));
            if (r && boost)
            {
                uint8_t* p = g_mem.base + r;
                const int now = int16_t(p[0x2E] << 8 | p[0x2F]), most = int16_t(p[0x30] << 8 | p[0x31]);
                if (most > 0 && now < most)
                {
                    static bool s_said[2] = {};
                    if (!s_said[n])
                        Log("Cheats: player %d's boost was %d of %d, filled up", n + 1, now, most);
                    s_said[n] = true;
                    p[0x2E] = p[0x30];
                    p[0x2F] = p[0x31];
                }
            }
        }
        if (wanted)
        {
            using clock = std::chrono::steady_clock;
            static clock::time_point s_next;
            if (clock::now() >= s_next && !s_searching.exchange(true))
            {
                s_next = clock::now() + std::chrono::seconds(2);
                std::thread(Search).detach();
            }
        }
    }
}
#endif
