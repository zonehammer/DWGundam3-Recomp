// Dynasty Warriors: Gundam 3: sub_821289B8 (r3 = the camera) builds the camera's
// projection at camera+192..+252 from its vertical field of view in radians at
// camera+328 (35 degrees in play, 30 in some views; halved and passed to the
// vector tan sub_82127ED0) and the aspect at camera+332 (16:9). Ctrl+F7
// (projscan.txt, DWG3_PROJSCAN) showed it writing the 35 / 30-degree matrices;
// everything else copies them. The field_of_view option is horizontal degrees at
// 16:9, 59 being the game's own (35 vertical): for this call only, the camera's
// FOV is widened so tan(half) grows by tan(fov / 2) / tan(59 / 2) - the game's own
// changes stay relative - and put back afterwards. Widescreen (Hor+): with a
// screen wider than 16:9, the aspect passed is widened the same way, so the
// vertical view stays and the sides open up.
#include "game.h"

#if GAME_DWG3
#include "gpu/renderer.h"
#include "log.h"
#include "options.h"
#include "ppc_context.h"

#include <atomic>
#include <mutex>
#include <cmath>
#include <cstring>

namespace
{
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

// The game builds a camera's projection only when the camera asks for it (camera+0x161
// set: at a mission's start and camera cuts; both callers, 0x8223C250 and 0x82128768,
// test it and clear it). So that a change of the field of view (or the window's shape)
// shows at once, the cameras built here are remembered and RefreshFov (VdSwap, every
// frame) sets their flag when the setting changed. A camera is only touched while its
// projection still holds the value written here (else the memory has moved on).
namespace
{
    struct Seen
    {
        uint32_t cam = 0;
        uint32_t yScale = 0;   // the projection's y scale (camera+212) after the build
        int fov = 0;           // the setting it was built with (each camera its own: some are
        float wide = 0;        // rebuilt every frame, the main one only at cuts)
    };
    std::mutex s_seenLock;
    Seen s_seen[16];
    int s_seenNext = 0;
}

extern "C" void __imp__sub_821289B8(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_821289B8)
{
    dwg3::renderer::NoteGameplayView();
    int fov = dwg3::options::CameraFov();
    float wide = dwg3::renderer::DisplayAspect() / (16.0f / 9.0f);
    uint32_t cam = ctx.r3.u32;
    static std::atomic<bool> s_found{ false };
    if (!s_found.exchange(true))
        dwg3::Log("FOV: camera projection builder found (camera 0x%08X, vertical %.1f degrees, aspect %.4f, lr 0x%08X)", cam,
                  LoadF(base, cam + 328) * 57.29578f, LoadF(base, cam + 332), uint32_t(ctx.lr));
    float f0 = LoadF(base, cam + 328), a0 = LoadF(base, cam + 332);
    // Only the 16:9 game cameras: square ones (aspect 1) are shadow / reflection views.
    bool ok = f0 > 0.05f && f0 < 3.0f && a0 > 1.2f && a0 < 2.6f;
    if (dwg3::options::SplitScreen() && f0 > 0.05f && f0 < 3.0f)   // half the screen: one above the other, or side by side
        ok = ok || (a0 >= 2.6f && a0 < 4.2f) || (a0 > 0.8f && a0 < 0.95f);
    static std::atomic<bool> s_skipLogged{ false };
    if (!ok && !s_skipLogged.exchange(true))
        dwg3::Log("FOV: left alone - camera 0x%08X vertical %.1f degrees, aspect %.4f (not a 16:9 game camera), lr 0x%08X", cam,
                  f0 * 57.29578f, a0, uint32_t(ctx.lr));
    bool change = ok && (fov != dwg3::options::kGameCameraFov || wide >= 1.001f);
    constexpr double kDegToHalfRad = 3.14159265358979 / 360.0;
    double k = std::tan(fov * kDegToHalfRad) / std::tan(dwg3::options::kGameCameraFov * kDegToHalfRad);
    float f1 = float(2.0 * std::atan(std::tan(f0 * 0.5) * k));
    if (change)
    {
        StoreF(base, cam + 328, f1);
        if (wide >= 1.001f)
            StoreF(base, cam + 332, a0 * wide);
    }
    // Diagnostics: the shapes of the views seen (split screen's are half a screen).
    if (static std::atomic<float> s_shape{ 0 }; f0 > 0.05f && f0 < 3.0f && s_shape.exchange(a0) != a0)
        if (static std::atomic<int> s_shapes{ 0 }; s_shapes.fetch_add(1) < 12)
            dwg3::Log("FOV: a view of aspect %.4f, vertical %.2f degrees (camera 0x%08X, %s)", a0, f0 * 57.29578f, cam, ok ? "ours" : "left alone");
    // Diagnostics: each new camera FOV seen, up to 20 (which cameras go through here).
    static std::atomic<int> s_logged{ 0 };
    static std::atomic<uint32_t> s_last{ 0 };
    uint32_t bits;
    std::memcpy(&bits, &f0, 4);
    if (change && s_last.exchange(bits) != bits && s_logged.fetch_add(1) < 20)
        dwg3::Log("FOV: applied - camera 0x%08X vertical %.2f -> %.2f degrees (option %d, %.2fx wider), lr 0x%08X", cam,
                  f0 * 57.29578f, f1 * 57.29578f, fov, wide, uint32_t(ctx.lr));
    __imp__sub_821289B8(ctx, base);
    if (change)
    {
        StoreF(base, cam + 328, f0);
        StoreF(base, cam + 332, a0);
    }
    if (ok)
    {
        std::lock_guard lock(s_seenLock);
        Seen* slot = nullptr;
        for (Seen& sn : s_seen)
            if (sn.cam == cam)
                slot = &sn;
        if (!slot)
        {
            slot = &s_seen[s_seenNext];
            s_seenNext = (s_seenNext + 1) % 16;
        }
        slot->cam = cam;
        slot->yScale = PPC_LOAD_U32(cam + 212);
        slot->fov = fov;
        slot->wide = wide;
    }
}

namespace dwg3::fov
{
    void RefreshFov(uint8_t* base)
    {
        int fov = dwg3::options::CameraFov();
        float wide = dwg3::renderer::DisplayAspect() / (16.0f / 9.0f);
        std::lock_guard lock(s_seenLock);
        int marked = 0;
        for (Seen& sn : s_seen)
        {
            if (!sn.cam || (sn.fov == fov && std::abs(sn.wide - wide) < 0.001f))
                continue;
            float a = LoadF(base, sn.cam + 332), f = LoadF(base, sn.cam + 328);
            if (PPC_LOAD_U32(sn.cam + 212) == sn.yScale && f > 0.05f && f < 3.0f && a > 1.2f && a < 2.6f)
            {
                PPC_STORE_U8(sn.cam + 0x161, 1);
                sn.fov = fov;   // asked once; its rebuild records it again
                sn.wide = wide;
                marked++;
                dwg3::Log("FOV: field of view %d (%.2fx wider): camera 0x%08X asked to rebuild", fov, wide, sn.cam);
            }
            else
                sn.cam = 0;   // gone or reused: forget it
        }
        (void)marked;
    }
}
#endif
