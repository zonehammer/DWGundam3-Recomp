// Dynasty Warriors: Gundam 3's cheats: god mode (armor never drops) and
// infinite SP (the SP gauge stays full).
//
// Your unit's armor and SP live in a small record of its own, found with memory
// snapshots taken while playing (armor 3900 -> 2521 -> 1972 -> 1860, SP 0 -> 740 ->
// 1030 -> 1456):
//   +0x00  0x827C9510 (the same in every mission: an address in the game's data)
//   +0x10  max armor     +0x14  armor
//   +0x18  max SP        +0x1C  SP
// (all big-endian u32). No other unit has one, so it is found by that layout -
// a search of the game's memory on a thread of its own, at most every 2 s while
// a cheat is on and no record is known - and checked again each frame before
// anything is written. Each frame (VdSwap) the armor and SP are set to their
// maximums while the cheats are on.
#include "game.h"
#include "log.h"
#include "memory.h"
#include "options.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#if GAME_DWG3
namespace dwg3::cheats
{
    namespace
    {
        constexpr uint32_t kTag = 0x827C9510u;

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
        bool Looks(const uint8_t* p)
        {
            auto be = [&](int o) { return uint32_t(p[o]) << 24 | uint32_t(p[o + 1]) << 16 | uint32_t(p[o + 2]) << 8 | p[o + 3]; };
            const uint32_t maxArmor = be(0x10), armor = be(0x14), maxSp = be(0x18), sp = be(0x1C);
            return be(0) == kTag && maxArmor >= 100 && maxArmor <= 1000000 && armor <= maxArmor && maxSp >= 100 &&
                   maxSp <= 100000 && sp <= maxSp;
        }

        std::atomic<uint32_t> s_record{ 0 };   // guest address of the record, 0 = not known
        std::atomic<bool> s_searching{ false };

        // The search: every committed range of the game's heaps, 4-byte steps.
        void Search()
        {
            uint32_t found = 0;
#ifdef _WIN32
            uint8_t* base = g_mem.base;
            uint64_t a = 0x40000000ull;
            while (a < 0x7F000000ull && !found)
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
                {
                    const uint8_t tag[4] = { 0x82, 0x7C, 0x95, 0x10 };
                    for (uint64_t o = start; o + 32 <= end; o += 4)
                    {
                        const uint8_t* p = base + o;
                        if (p[0] == tag[0] && p[1] == tag[1] && p[2] == tag[2] && p[3] == tag[3] && Looks(p))
                        {
                            found = uint32_t(o);
                            break;
                        }
                    }
                }
                if (end <= a)
                    break;
                a = end;
            }
#endif
            if (found)
            {
                s_record = found;
                Log("Cheats: your unit's armor and SP found at %08X (armor %u of %u, SP %u of %u)", found, Ld(found + 0x14),
                    Ld(found + 0x10), Ld(found + 0x1C), Ld(found + 0x18));
            }
            s_searching = false;
        }
    }

    // Each frame (VdSwap).
    void OnFrame()
    {
        const bool god = options::GodMode(), sp = options::InfiniteGauge();
        static bool wasGod = false, wasSp = false;
        if (god != wasGod || sp != wasSp)
        {
            Log("Cheats: god mode %s, infinite SP %s", god ? "on" : "off", sp ? "on" : "off");
            wasGod = god;
            wasSp = sp;
        }
        if (!god && !sp)
            return;
        uint32_t r = s_record;
        if (r && !Looks(g_mem.base + r))
        {
            s_record = 0;   // the mission ended (or the memory went to something else)
            r = 0;
            Log("Cheats: your unit's record is gone (end of the mission)");
        }
        if (!r)
        {
            using clock = std::chrono::steady_clock;
            static clock::time_point s_next;
            if (clock::now() >= s_next && !s_searching.exchange(true))
            {
                s_next = clock::now() + std::chrono::seconds(2);
                std::thread(Search).detach();
            }
            return;
        }
        if (god)
            St(r + 0x14, Ld(r + 0x10));
        if (sp)
            St(r + 0x1C, Ld(r + 0x18));
    }
}
#endif
