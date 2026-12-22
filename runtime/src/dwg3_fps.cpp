// Dynasty Warriors: Gundam 3: the frame rate uncoupled from the game's speed.
//
// The main loop (sub_8240E308) is: present (sub_82150B30), draw (sub_82221078), input
// and update (sub_82221388). One update moves the world 1/60 s, whatever time went by,
// so a slow frame used to mean slow motion. The draw code only fills command buffers
// and empties draw queues (nothing in it moves the world), so in a mission the update
// runs as often as the clock asks: twice a frame at 30 FPS, once or twice at 40, and
// again after a late frame at 60. Between two updates with no draw between them,
// SkipDraw does the draw's housekeeping: the queues emptied, the screen fade stepped.
//
// Outside missions (the scene with vtable 0x82002A98) some draw code does move things, so
// nothing is skipped there: the game's loops run as they are, draw and all, and at 30 or
// 40 FPS only one present in every two (or so) goes through (sub_82150B30 below). That
// covers the menus, loading, movies and the message boxes' own loops. At 60 the menus are
// as the game has them.
#include "game.h"

#if GAME_DWG3
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>

extern "C" void __imp__sub_82221388(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_82222A30(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_82150B30(PPCContext& ctx, uint8_t* base);
PPC_EXTERN_FUNC(sub_82260CE0);   // empties a draw queue
PPC_EXTERN_FUNC(sub_8215F9B8);   // the game's clock

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr uint32_t kMissionVtable = 0x82002A98u;
    constexpr double kStep = 1.0 / 60;

    std::atomic<bool> s_mission{ false };
    std::atomic<uint64_t> s_steps{ 0 };       // updates run (for the log's game speed)
    uint64_t s_extra = 0, s_dropped = 0;

    uint32_t Hi(int hi, int lo) { return (uint32_t(hi) << 16) + uint32_t(lo); }

    bool InMission(uint8_t* base, uint32_t self)
    {
        if (PPC_LOAD_U32(self + 84) != 7)
            return false;
        uint32_t scene = PPC_LOAD_U32(self + 20);
        return scene && PPC_LOAD_U32(scene) == kMissionVtable;
    }

    float LoadF(uint8_t* base, uint32_t a)
    {
        uint32_t u = PPC_LOAD_U32(a);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
    void StoreF(uint8_t* base, uint32_t a, float f)
    {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        PPC_STORE_U32(a, u);
    }

    // What sub_82221078 changes besides drawing.
    void SkipDraw(PPCContext& ctx, uint8_t* base)
    {
        // The 3D draw queue (sub_82260CE0 / sub_822610E8).
        ctx.r3.u64 = PPC_LOAD_U32(Hi(-32146, -9644));
        if (ctx.r3.u32)
            sub_82260CE0(ctx, base);
        // The 2D queue (the end of sub_8226B240): count, vertex and batch counters.
        const uint32_t q = Hi(-32140, 7444);
        PPC_STORE_U16(q + 0x20000 - 22504, 0);
        PPC_STORE_U32(q + 0x10000 + 43020, 0);
        PPC_STORE_U16(q + 0x10000 + 43042, 0);
        PPC_STORE_U32(q + 0x10000 + 43012, PPC_LOAD_U32(0x82000000u + 14248 + 24));
        // The screen fade (sub_82261818): one step in or out.
        const uint32_t fade = Hi(-32140, 7400);
        uint32_t flags = PPC_LOAD_U32(fade + 12);
        if (flags & 0x80000000u)
        {
            float v = LoadF(base, fade + 4), step = LoadF(base, fade + 8);
            if (flags & 0x40000000u)
            {
                v -= step;
                if (v <= 0)
                {
                    v = 0;
                    flags &= 0x7FFFFFFFu;
                }
            }
            else
            {
                if (v >= 255)
                    flags &= 0x7FFFFFFFu;
                v = std::min(v + step, 255.0f);
            }
            if (!(flags & 0x80000000u))   // done
            {
                PPC_STORE_U32(fade + 12, flags);
                v = 0;
            }
            StoreF(base, fade + 4, v);
            PPC_STORE_U32(fade + 20, PPC_LOAD_U32(fade + 20) + 1);
        }
        PPC_STORE_U32(Hi(-32140, 7432) + 4, 0);   // sub_82261398: the pause dimming may step again
    }

    // How many updates this frame needs, at most `most` (what is over that is let go).
    struct Schedule
    {
        Clock::time_point last;
        double owed = 0, drift = 0;
        int fpsWas = 0;
        int Now(int fps, int most);
    };
    Schedule s_play, s_menus;
    int Schedule::Now(int fps, int most)
    {
        const Clock::time_point now = Clock::now();
        double dt = std::chrono::duration<double>(now - last).count();
        last = now;
        const double frame = 1.0 / fps;
        if (fpsWas != fps || dt > 1.0)   // a new rate, the start of a mission, a long stop
        {
            fpsWas = fps;
            owed = drift = 0;
            dt = frame;
        }
        // A frame near its slot counts as exactly that, so 60 is one update every
        // frame and 40 is 1, 2, 1, 2; what the slots are off by is added up and paid
        // back a whole update at a time.
        double counted = dt;
        if (std::abs(dt - frame) < frame * 0.4)
        {
            drift += dt - frame;
            counted = frame;
            if (std::abs(drift) >= kStep)
            {
                counted += drift > 0 ? kStep : -kStep;
                drift -= drift > 0 ? kStep : -kStep;
            }
        }
        owed += counted / kStep;
        int steps = int(std::floor(owed + 0.01));
        if (steps > most)
        {
            s_dropped += uint64_t(steps - most);
            steps = most;
            owed = 0;
        }
        else
        {
            steps = std::max(steps, 1);
            owed = std::max(owed - steps, -1.0);
        }
        return steps;
    }

    bool Uncoupled()
    {
        static const bool off = std::getenv("DWG3_COUPLED") != nullptr;   // test: one update a frame
        return !off;
    }
}

// Input and update, once a frame in the game's loop. Returns 0 to quit.
PPC_FUNC(sub_82221388)
{
    const uint32_t self = ctx.r3.u32;
    const bool mission = InMission(base, self);
    if (mission != s_mission.exchange(mission))
    {
        dwg3::Log("Frame rate: %s (%d FPS, %llu extra updates and %llu dropped so far)",
                  mission ? "mission, the world follows the clock" : "outside a mission",
                  dwg3::options::Fps(), (unsigned long long)s_extra, (unsigned long long)s_dropped);
    }
    int steps = 1;
    if (mission && Uncoupled())
    {
        const int fps = dwg3::options::Fps();
        steps = s_play.Now(fps, fps < 45 ? 4 : 3);   // below 15-20 FPS the game slows down after all
    }
    for (int i = 0; i < steps; i++)
    {
        if (i)
        {
            if (!InMission(base, self))
                break;
            SkipDraw(ctx, base);
            s_extra++;
        }
        ctx.r3.u64 = self;
        __imp__sub_82221388(ctx, base);
        s_steps++;
        if (!ctx.r3.u32)
            break;
    }
}

// The scene's update. It measures the time since the last one and hands the scene
// 1/60 to 1/30 s; with the number of updates following the clock, each is 1/60.
PPC_FUNC(sub_82222A30)
{
    const uint32_t self = ctx.r3.u32;
    if (Uncoupled() && (InMission(base, self) || dwg3::options::Fps() < 60))
    {
        const uint32_t clock = PPC_LOAD_U32(Hi(-32091, -19692));
        const uint64_t freq = clock ? PPC_LOAD_U64(clock + 8) : 0;
        if (freq)
        {
            sub_8215F9B8(ctx, base);
            PPC_STORE_U64(self, ctx.r3.u64 - freq / 60);
        }
        ctx.r3.u64 = self;
    }
    __imp__sub_82222A30(ctx, base);
}

// Present. Outside missions at 30 or 40 FPS the game's loops go round 60 times a second
// all the same; the presents in between are left out (the next draw starts afresh).
PPC_FUNC(sub_82150B30)
{
    static int leaveOut = 0;
    const int fps = dwg3::options::Fps();
    if (s_mission || fps >= 60 || !Uncoupled())
        leaveOut = 0;
    else if (leaveOut > 0)
    {
        leaveOut--;
        return;
    }
    __imp__sub_82150B30(ctx, base);
    if (!s_mission && fps < 60 && Uncoupled())
        leaveOut = s_menus.Now(fps, 2) - 1;
}

namespace dwg3::options
{
    // Updates run against the clock (1.00 = the right speed).
    double GameSpeed()
    {
        static Clock::time_point last = Clock::now();
        const Clock::time_point now = Clock::now();
        const double real = std::chrono::duration<double>(now - last).count();
        last = now;
        const double game = double(s_steps.exchange(0)) * kStep;
        return real > 0.5 ? game / real : 0;   // (0: nothing to show yet)
    }
}

namespace dwg3::fps
{
    std::atomic<int> g_slowMs{ 0 };   // a test (DWG3_AUTOPRESS SLOW:n): every frame takes n ms longer

    // Before each swap: below 60 FPS, a wait on an even schedule at the exact (V-Sync
    // paced) rate. The guest vblank stays at 60.
    void CapFrame()
    {
        static Clock::time_point next;
        static int capBefore = 0;
        if (int slow = g_slowMs.load(std::memory_order_relaxed); slow > 0 && s_mission)
            std::this_thread::sleep_for(std::chrono::milliseconds(slow));
        const int fps = dwg3::options::Fps();
        if (fps <= 0 || fps >= 60)
        {
            capBefore = 0;
            return;
        }
        const double rate = dwg3::options::PacedFps() > 0 ? dwg3::options::PacedFps() : double(fps);
        const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / rate));
        const Clock::time_point now = Clock::now();
        if (capBefore != fps || now > next + period * 2)   // a new rate, or far behind: start again
        {
            if (capBefore != fps)
                Log("Frame rate: %d FPS, a wait before each swap (%.3f FPS)", fps, rate);
            capBefore = fps;
            next = now + period;
            return;
        }
        // Sleep to about 1 ms before, then spin: the slot to well under a millisecond.
        if (next - now > std::chrono::milliseconds(2))
            std::this_thread::sleep_for(next - now - std::chrono::milliseconds(1));
        while (Clock::now() < next)
            std::this_thread::yield();
        next += period;
    }
}
#endif
