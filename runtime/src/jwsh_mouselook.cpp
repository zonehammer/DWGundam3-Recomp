// Native mouse look for Lost Planet 2: with mouse aim and native mouse look on,
// the mouse turns the third-person camera by an angle (one mouse count is always
// the same angle: no stick dead zone, ramp or turn speed limit). Where this hook
// doesn't run (menus, cinematics, other camera modes) the mouse goes back to the
// right stick after 300 ms (input.cpp NativeLookActive).
//
// sub_8252CCD8 is UMwyCameraMode_ThirdPerson::UpdateYawAndPitchFromInput(DeltaTime)
// (vtable slot 80, called from AMwyCamera::UpdateCamera each frame for the active
// mode). Its state, the same names as in the PC version's MwyCamera script:
//   this+0xC0  m_qYaw    quaternion (x, y, z, w), a rotation about Z
//   this+0xD0  m_fPitch  radians; the function clamps it to
//              [-(this+0xEC) * k, (this+0xF0) * k] with k the float at 0x8206088C
// The PC game has UpdateYawAndPitchFromMouseInput for this; the Xbox build doesn't,
// so the mouse turn is applied after the stick's update, with the same clamp.
//
// DWG3_NO_NATIVE_LOOK=1 turns it off.
#include "game.h"

#if GAME_JWSH
#include "input.h"
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" void __imp__sub_8252CCD8(PPCContext& ctx, uint8_t* base);

namespace
{
    bool Disabled()
    {
        static const bool off = std::getenv("DWG3_NO_NATIVE_LOOK") != nullptr;
        return off;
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
}

PPC_FUNC(sub_8252CCD8)
{
    uint32_t self = ctx.r3.u32;
    __imp__sub_8252CCD8(ctx, base);
    if (Disabled() || !dwg3::options::MouseAim() || !dwg3::options::MouseNative())
        return;
    double dx = 0, dy = 0;
    if (!dwg3::TakeLookDelta(dx, dy))
        return;

    float qx = LoadF(base, self + 0xC0), qy = LoadF(base, self + 0xC4);
    float qz = LoadF(base, self + 0xC8), qw = LoadF(base, self + 0xCC);
    float pitch = LoadF(base, self + 0xD0);
    // Only a yaw quaternion (about Z) and a sane pitch: anything else isn't this layout.
    if (!std::isfinite(qz) || !std::isfinite(qw) || !std::isfinite(pitch) || std::fabs(qx) > 1e-3f ||
        std::fabs(qy) > 1e-3f || std::fabs(qz * qz + qw * qw - 1.0f) > 0.05f)
        return;

    // Sensitivity 100: 0.035 degrees per mouse count.
    const double radPerCount = dwg3::options::MouseSensitivity() / 100.0 * 0.035 * 3.14159265358979 / 180.0;
    if (dx != 0)
    {
        double half = dx * radPerCount * 0.5;
        float s = float(std::sin(half)), c = float(std::cos(half));
        float z2 = qw * s + qz * c, w2 = qw * c - qz * s;
        float n = std::sqrt(z2 * z2 + w2 * w2);
        StoreF(base, self + 0xC8, z2 / n);
        StoreF(base, self + 0xCC, w2 / n);
    }
    if (dy != 0)
    {
        // Mouse up (dy < 0) looks up, as the stick pushed up lowers m_fPitch.
        double turn = dy * radPerCount;
        if (dwg3::options::MouseInvertY())
            turn = -turn;
        float k = LoadF(base, 0x8206088Cu);
        float lo = -LoadF(base, self + 0xEC) * k, hi = LoadF(base, self + 0xF0) * k;
        float p = float(pitch + turn);
        if (lo < hi)
            p = std::fmin(std::fmax(p, lo), hi);
        StoreF(base, self + 0xD0, p);
    }

    static const bool s_log = std::getenv("DWG3_MLOOK_LOG") != nullptr;
    if (s_log)
    {
        static auto s_last = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        if (now - s_last > std::chrono::milliseconds(250))
        {
            s_last = now;
            float z = LoadF(base, self + 0xC8), w = LoadF(base, self + 0xCC);
            dwg3::Log("MouseLook: self %08X yaw %.1f deg pitch %.1f deg (mouse %+.0f %+.0f)", self,
                      std::atan2(z, w) * 2 * 180 / 3.14159265, LoadF(base, self + 0xD0) * 180 / 3.14159265, dx, dy);
        }
    }
}
#endif
