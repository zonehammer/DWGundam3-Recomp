// Native mouse look for Lost Planet 2: the mouse turns the play camera by an
// angle (one mouse count is always the same angle: no stick dead zone, ramp-up
// or turn speed limit). Where this doesn't run (menus, scenes, the modes below)
// the mouse goes back to the right stick after 300 ms (input.cpp NativeLookActive).
//
// uPlanetCamera's update (sub_832E1988) calls sub_832DD3F8 in the modes the player
// steers. It reads the right stick, looks up the turn speed (the game's "Aiming
// Speed" tables) and has, at 0x832DD6C4, this frame's turn rates in radians per
// frame unit: f0 = right, f31 = up. They are then multiplied by the frame's length
// and turned into a rotation, with the camera's up / down limits, the reticle
// margin ("Bounding Area") and aim assist after that. The mouse's angle is added
// there, divided by the frame's length, so all of it still applies.
//   r28 = camera, r10 = its mode (camera+564), r11 = the game's timing (+112 = frame length)
//   f28 = how much slower the stick turns while zoomed in (1 = not zoomed)
// Mode 11 (mounted guns) keeps an angle in degrees with its own limits; the same
// rates go in. Mode 12 works its own rates out after this, so it keeps the stick.
//
// DWG3_NO_NATIVE_LOOK=1 turns it off. DWG3_MOUSE_TRACE=1 logs the camera.
#include "game.h"

#if GAME_LP2
#include "input.h"
#include "log.h"
#include "memory.h"
#include "options.h"
#include "ppc_context.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
    // DWG3_MOUSE_TRACE=1: the camera's points, to measure how far it turned.
    void Trace(uint32_t camera, double right, double up)
    {
        static const bool s_on = std::getenv("DWG3_MOUSE_TRACE") != nullptr;
        if (!s_on)
            return;
        static int s_calls = 0, s_after = 0;
        s_after = right != 0 || up != 0 ? 6 : s_after - 1;
        if (++s_calls % 30 && s_after <= 0)
            return;
        uint8_t* base = dwg3::g_mem.base;
        char text[512];
        int n = 0;
        for (uint32_t at : { 176u, 192u, 208u, 224u, 240u, 256u })
        {
            float v[3];
            for (int i = 0; i < 3; i++)
            {
                uint32_t bits = PPC_LOAD_U32(camera + at + i * 4);
                std::memcpy(&v[i], &bits, 4);
            }
            n += std::snprintf(text + n, sizeof(text) - n, " %u(%.2f %.2f %.2f)", at, v[0], v[1], v[2]);
        }
        dwg3::Log("Mouse trace: turn %.2f %.2f%s", right * 57.2958, up * 57.2958, text);
    }
}

void Dwg3MouseLook(PPCRegister& r10, PPCRegister& r11, PPCRegister& r28, PPCRegister& f0, PPCRegister& f28,
                  PPCRegister& f31)
{
    static const bool s_off = std::getenv("DWG3_NO_NATIVE_LOOK") != nullptr;
    constexpr uint32_t kOwnRates = 12;
    if (s_off || !dwg3::options::MouseAim() || !dwg3::options::MouseNative() || r10.u32 == kOwnRates)
        return;
    double dx, dy;
    if (!dwg3::TakeLookDelta(dx, dy) || (dx == 0 && dy == 0))
    {
        Trace(r28.u32, 0, 0);
        return;
    }
    uint8_t* base = dwg3::g_mem.base;
    uint32_t bits = PPC_LOAD_U32(r11.u32 + 112);
    float frame;
    std::memcpy(&frame, &bits, 4);
    if (!(frame > 0.001f) || !std::isfinite(frame))   // the game is paused
        return;
    // Sensitivity 50 (the default) = 0.066 degrees a count, as in our other games.
    double perCount = 0.066 * dwg3::options::MouseSensitivity() / 50.0 * 3.14159265358979 / 180.0;
    double zoom = std::isfinite(f28.f64) ? std::clamp(f28.f64, 0.05, 1.0) : 1.0;
    constexpr double kMax = 1.2;   // radians in one frame (a stall, a jump of the cursor)
    double right = std::clamp(dx * perCount * zoom, -kMax, kMax);
    double up = std::clamp(-dy * perCount * zoom, -kMax, kMax);
    if (dwg3::options::MouseInvertY())
        up = -up;
    Trace(r28.u32, right, up);
    f0.f64 = double(float(f0.f64 + right / frame));
    f31.f64 = double(float(f31.f64 + up / frame));

    static std::atomic<uint32_t> s_modes{ 0 };
    uint32_t bit = 1u << (r10.u32 & 31);
    if (!(s_modes.fetch_or(bit) & bit))
        dwg3::Log("Mouse: turns the camera itself (camera %08X, mode %u, frame %.3f, zoom x%.2f, sensitivity %d)",
                 r28.u32, r10.u32, frame, zoom, dwg3::options::MouseSensitivity());
}
#endif
