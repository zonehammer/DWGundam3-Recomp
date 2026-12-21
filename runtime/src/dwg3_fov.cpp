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
    if (fov == dwg3::options::kGameCameraFov && wide < 1.001f)
    {
        __imp__sub_821289B8(ctx, base);
        return;
    }
    float f0 = LoadF(base, cam + 328), a0 = LoadF(base, cam + 332);
    constexpr double kDegToHalfRad = 3.14159265358979 / 360.0;
    double k = std::tan(fov * kDegToHalfRad) / std::tan(dwg3::options::kGameCameraFov * kDegToHalfRad);
    float f1 = float(2.0 * std::atan(std::tan(f0 * 0.5) * k));
    // Only the 16:9 game cameras: square ones (aspect 1) are shadow / reflection views.
    bool ok = f0 > 0.05f && f0 < 3.0f && a0 > 1.2f && a0 < 2.6f;
    static std::atomic<bool> s_skipLogged{ false };
    if (!ok && !s_skipLogged.exchange(true))
        dwg3::Log("FOV: left alone - camera 0x%08X vertical %.1f degrees, aspect %.4f (not a 16:9 game camera), lr 0x%08X", cam,
                  f0 * 57.29578f, a0, uint32_t(ctx.lr));
    if (ok)
    {
        StoreF(base, cam + 328, f1);
        if (wide >= 1.001f)
            StoreF(base, cam + 332, a0 * wide);
    }
    // Diagnostics: each new camera FOV seen, up to 20 (which cameras go through here).
    static std::atomic<int> s_logged{ 0 };
    static std::atomic<uint32_t> s_last{ 0 };
    uint32_t bits;
    std::memcpy(&bits, &f0, 4);
    if (ok && s_last.exchange(bits) != bits && s_logged.fetch_add(1) < 20)
        dwg3::Log("FOV: applied - camera 0x%08X vertical %.2f -> %.2f degrees (option %d, %.2fx wider), lr 0x%08X", cam,
                  f0 * 57.29578f, f1 * 57.29578f, fov, wide, uint32_t(ctx.lr));
    __imp__sub_821289B8(ctx, base);
    if (ok)
    {
        StoreF(base, cam + 328, f0);
        StoreF(base, cam + 332, a0);
    }
}
#endif
