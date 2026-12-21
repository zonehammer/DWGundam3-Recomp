// Lost Planet 2: frame rates above the game's 30.
//
// Unreal Engine 3's main loop (sub_823F78F8, FEngineLoop::Tick) ends with the
// frame limiter: it takes a maximum tick rate - the constant 30.0 at 0x82002BB8
// on this path, otherwise the engine's GetMaxTickRate (vtable +232) - and sleeps
// (sub_82893978, appSleep(seconds) in f1) for 1 / rate minus the time the frame
// took. A profile of the menu showed the game thread asleep there 85% of the time.
// The 30.0 constant is shared with other code, so it isn't changed; instead the
// wait from that one call site is replaced (below) to give the fps option's
// rate. The engine steps the world by the real time between frames, so game
// speed stays the same.
#include "game.h"

#if GAME_JWSH
#include "log.h"
#include "options.h"

#include "ppc_context.h"

#include <algorithm>
#include <atomic>

#include "os.h"

#include <thread>

extern "C" void __imp__sub_82893978(PPCContext& ctx, uint8_t* base);

// The game's own wait is Sleep(whole milliseconds), truncated, measured from a
// time taken part-way through the frame: it came out about 2 ms short (32 FPS
// at its 30, 43-44 at 40). From this call site the wait is replaced by a paced
// deadline on the host clock: frames leave the limiter exactly 1 / fps apart
// (30 included), sleeping to about 1 ms before and spinning the rest. A frame
// that ran long starts a new schedule instead of rushing to catch up.
PPC_FUNC(sub_82893978)
{
    constexpr uint32_t kLimiterReturn = 0x823F7E90;   // the main loop's frame-limiter call
    if (uint32_t(ctx.lr) != kLimiterReturn)
    {
        __imp__sub_82893978(ctx, base);
        return;
    }
    int fps = dwg3::options::Fps();
    double want = fps > 30 ? double(fps) : 30.0;
    // Paced to the display: its exact rate (39.96 rather than 40 at 119.88 Hz).
    if (float paced = dwg3::options::PacedFps(); paced > 0)
        want = paced;
    static std::atomic<int> s_logged{ 0 };
    if (s_logged.exchange(int(want * 1000)) != int(want * 1000))
        dwg3::Log("Frame rate: game's frame limiter now %.3f FPS", want);

    static uint64_t s_next = 0;   // game thread only
    // A hair faster than the rate, so the frame is always ready and the guest
    // vblank (2 per frame at fps x 2 Hz) sets the exact pace; otherwise the two
    // clocks drift and now and then a frame shows for 1 or 3 vblanks (judder).
    uint64_t period = uint64_t(1e9 / (want * 1.004));
    uint64_t now = dwg3::os::MonotonicNs();
    s_next += period;
    if (s_next < now || s_next > now + period * 2)
    {
        // Late (or the first frame / a rate change): start again from now, with
        // the wait the game asked for as the guide.
        s_next = now + std::min<uint64_t>(period, uint64_t(std::max(0.0, ctx.f1.f64) * 1e9));
    }
    if (s_next > now + 1500000)
        dwg3::os::SleepNs(s_next - now - 1000000);
    while (dwg3::os::MonotonicNs() < s_next)
        std::this_thread::yield();
}

// Field of view. The view setup (sub_82AA0400) asks the player's camera for its
// horizontal FOV in degrees through sub_828E9CA8 (its only caller, returning to
// 0x82AA05F0), then builds the projection (FPerspectiveMatrix, sub_82712F28) and
// everything derived from it - the view frustum the renderer culls with, and the
// level-of-detail scale - from that one value. Changing it there, rather than the
// finished matrix, keeps culling and LOD in step with what's on screen. The
// game's FOV (90 in play; aiming and cut-scenes change it) gets its tan(FOV / 2)
// scaled by tan(slider / 2) / tan(45), so its own zoom stays relative; at 90
// nothing changes. Menus without a player camera use a constant and aren't touched.
#include <cmath>
extern "C" void __imp__sub_828E9CA8(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_828E9CA8)
{
    __imp__sub_828E9CA8(ctx, base);
    int fov = dwg3::options::CameraFov();
    if (uint32_t(ctx.lr) != 0x82AA05F0 || fov == 90 || !(ctx.f1.f64 > 1.0 && ctx.f1.f64 < 179.0))
        return;
    constexpr double kPi = 3.14159265358979;
    double scale = std::tan(fov * kPi / 360.0);   // tan(45) is 1
    double game = ctx.f1.f64;
    double wide = std::atan(std::tan(game * kPi / 360.0) * scale) * 360.0 / kPi;
    wide = std::min(wide, 175.0);
    static std::atomic<int> s_logged{ 0 };
    static std::atomic<int> s_last{ 0 };
    int key = int(game * 1000) ^ (fov << 20);
    if (s_last.exchange(key) != key && s_logged.fetch_add(1) < 20)
        dwg3::Log("FOV: camera %.1f degrees widened to %.1f (slider %d)", game, wide, fov);
    ctx.f1.f64 = double(float(wide));
}
#endif
