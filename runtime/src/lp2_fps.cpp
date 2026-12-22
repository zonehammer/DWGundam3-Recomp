// Lost Planet 2: the game's own frame clock.
//
// The engine's frame timer (sub_82B0FFA0 on its main object, once a frame) measures the
// real time since the last frame and gives every system a step in frames of mFps:
//   +64 mFps  +68 mMaxFps  +112 mDeltaTime  +116 mDeltaTimeBorder  +120 mDeltaTimeLimit
//   +124 mGlobalSpeed  (names from its property table, sub_82B103A0)
// So the world keeps its speed at any frame rate. This adds the steps up to check it.
#include "game.h"

#if GAME_LP2
#include "log.h"
#include "options.h"
#include "os.h"

#include "ppc_context.h"

#include <atomic>
#include <cstring>

extern "C" void __imp__sub_82B0FFA0(PPCContext& ctx, uint8_t* base);

namespace
{
    std::atomic<double> s_gameSeconds{ 0 }, s_realSeconds{ 0 };
}

namespace dwg3::options
{
    double GameSpeed()
    {
        double game = s_gameSeconds.exchange(0), real = s_realSeconds.exchange(0);
        return real > 0 ? game / real : 0;
    }
}

PPC_FUNC(sub_82B0FFA0)
{
    uint32_t timer = ctx.r3.u32;
    __imp__sub_82B0FFA0(ctx, base);
    auto f = [&](uint32_t offset) {
        uint32_t bits = PPC_LOAD_U32(timer + offset);
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return double(v);
    };
    static uint64_t last = 0;   // game thread only
    uint64_t now = dwg3::os::MonotonicNs();
    double fps = f(64), speed = f(124);
    if (last && fps > 0 && speed > 0)
    {
        s_gameSeconds = s_gameSeconds + f(112) / speed / fps;
        s_realSeconds = s_realSeconds + double(now - last) / 1e9;
    }
    last = now;
    static double logged[5] = {};
    double values[5] = { fps, f(68), f(116), f(120), speed };
    static int count = 0;
    if (std::memcmp(values, logged, sizeof(values)) && count < 50)
    {
        count++;
        std::memcpy(logged, values, sizeof(values));
        dwg3::Log("Game timer: %.0f steps a second, at most %.0f FPS, step border %.2f, limit %.2f, speed %.2f (fixed step %u)",
                 fps, values[1], values[2], values[3], speed, PPC_LOAD_U8(timer + 72));
    }
}
#elif !GAME_DWG3   // (dwg3_fps.cpp has its own)
namespace dwg3::options { double GameSpeed() { return 0; } }
#endif
