// Dynasty Warriors: Gundam 3: a frame rate below the game's own 60.
//
// The game moves its world a fixed 1/60 s per frame and presents once per guest
// vblank, so the vblank stays at 60 Hz (options.cpp ApplyFps). A lower frame rate is
// a wait before each swap, on an even schedule at the exact (V-Sync paced) rate. If
// the game counts the vblanks it missed, its world still keeps time; the mission
// timer tells (docs/HANDOVER.md).
#include "game.h"

#if GAME_DWG3
#include "log.h"
#include "options.h"
#include "os.h"

#include <chrono>
#include <thread>

namespace dwg3::fps
{
    void CapFrame()
    {
        using clock = std::chrono::steady_clock;
        static clock::time_point next;
        static int capBefore = 0;
        int fps = dwg3::options::Fps();
        if (fps <= 0 || fps >= 60)
        {
            capBefore = 0;
            return;
        }
        double rate = dwg3::options::PacedFps() > 0 ? dwg3::options::PacedFps() : double(fps);
        auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / rate));
        clock::time_point now = clock::now();
        if (capBefore != fps || now > next + period * 2)   // a new rate, or far behind: start again
        {
            if (capBefore != fps)
                Log("Frame rate: %d FPS, a wait before each swap (%.3f FPS), the game's vblank stays at 60 Hz", fps, rate);
            capBefore = fps;
            next = now + period;
            return;
        }
        // Sleep to about 1 ms before, then spin: the slot to well under a millisecond.
        if (next - now > std::chrono::milliseconds(2))
            std::this_thread::sleep_for(next - now - std::chrono::milliseconds(1));
        while (clock::now() < next)
            std::this_thread::yield();
        next += period;
    }
}
#endif
