// Lost Planet 2: field of view (field_of_view in dwg3.ini, horizontal degrees at 16:9).
//
// The game has no such option. Every camera keeps a vertical angle (+48 mFov, with +36 mFarPlane,
// +40 mNearPlane and +44 mAspect; names from its property table, sub_8293FD20) and everything that
// needs the picture's projection - drawing, culling, the HUD's markers - asks the camera for it
// through one virtual function (vtable +60). There are three versions of it:
//   sub_834D1FF8  the general one (uCamera, uPlanetCamera: play)
//   sub_834D2330, sub_82963070  cameras that add an animated angle to mFov
// The matrix that comes back is widened here, so the camera's own angle stays as the game set it:
// aiming keeps its zoom relative to the wider view, and nothing can add up from frame to frame.
#include "game.h"

#if GAME_LP2
#include "log.h"
#include "options.h"

#include "ppc_context.h"

#include <atomic>
#include <cmath>
#include <cstring>

extern "C" void __imp__sub_834D1FF8(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_834D2330(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_82963070(PPCContext& ctx, uint8_t* base);

namespace
{
    constexpr double kHalfRad = 3.14159265358979 / 360.0;
    // The play camera is 45 degrees high: 72.7 wide at 16:9, shown as 73 (kGameCameraFov).
    const double kGameTan = std::tan(45.0 * kHalfRad) * 16.0 / 9.0;

    float LoadFloat(uint8_t* base, uint32_t address)
    {
        uint32_t v = PPC_LOAD_U32(address);
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    void StoreFloat(uint8_t* base, uint32_t address, float f)
    {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        PPC_STORE_U32(address, v);
    }

    // One line for each kind of camera, and for each angle the play cameras take.
    void Note(const char* kind, uint8_t* base, uint32_t camera, uint32_t matrix, uint32_t lr, bool widened)
    {
        static std::atomic<uint32_t> s_seen[64];
        static std::atomic<int> s_lines{ 0 };
        float y = LoadFloat(base, matrix + 20);
        int degrees = int(std::atan(1.0 / y) / kHalfRad + 0.5);
        uint32_t key = PPC_LOAD_U32(camera) * 31 + (widened ? uint32_t(degrees) : 0) + 1;
        auto& slot = s_seen[key % 64];
        if (slot.exchange(key, std::memory_order_relaxed) == key || s_lines.fetch_add(1) >= 60)
            return;
        dwg3::Log("FOV: %s camera %08X (vtable %08X) asked from %08X: %.2f vertical, %.2f horizontal%s", kind, camera,
                 PPC_LOAD_U32(camera), lr, std::atan(1.0 / y) / kHalfRad,
                 std::atan(1.0 / LoadFloat(base, matrix)) / kHalfRad, widened ? ", before the slider" : "");
    }

    void Widen(uint8_t* base, uint32_t matrix)
    {
        int fov = dwg3::options::CameraFov();
        if (fov == dwg3::options::kGameCameraFov)
            return;
        float scale = float(kGameTan / std::tan(fov * kHalfRad));
        StoreFloat(base, matrix, LoadFloat(base, matrix) * scale);
        StoreFloat(base, matrix + 20, LoadFloat(base, matrix + 20) * scale);
    }
}

PPC_FUNC(sub_834D1FF8)
{
    uint32_t matrix = ctx.r3.u32, camera = ctx.r4.u32, lr = uint32_t(ctx.lr);
    __imp__sub_834D1FF8(ctx, base);
    Note("play", base, camera, matrix, lr, true);
    Widen(base, matrix);
}
PPC_FUNC(sub_834D2330)
{
    uint32_t matrix = ctx.r3.u32, camera = ctx.r4.u32, lr = uint32_t(ctx.lr);
    __imp__sub_834D2330(ctx, base);
    Note("scene A", base, camera, matrix, lr, false);
}
PPC_FUNC(sub_82963070)
{
    uint32_t matrix = ctx.r3.u32, camera = ctx.r4.u32, lr = uint32_t(ctx.lr);
    __imp__sub_82963070(ctx, base);
    Note("scene B", base, camera, matrix, lr, false);
}
#endif
