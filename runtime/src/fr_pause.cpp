// Fracture: the pause menu that opened by itself as a new game's intro began and
// stayed over the first level.
//
// PauseMenuComponent::ShowPauseMenu (sub_82E33E78) is an input action's handler:
// it posts PauseMenuMessage(show), which pauses the game (PauseGameMessage,
// ImposePauseMenuShowing). On our runtime the action table fires it once, by
// itself, when the intro movie of a new game starts (found headless: no button,
// no notification, controller connected; with XN_SYS_UI, startup notifications,
// sign-in state, the other controller ports and video mode each ruled out), and
// then every frame of play: the game's action map ("Default") hands every bound
// action to its handler each frame, and other handlers act on the action's value
// while this one doesn't. (The bindings' m_isNewOnOnly-style trigger flags all
// load as false here.) So the handler runs only on the frame the pause action
// goes from up to down - the game's own binding (Start, or its keyboard key).
// DWG3_ALLOW_AUTO_PAUSE=1 lets every call through (diagnostics).
#include "game.h"

#if GAME_FR
#include <ppc_context.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "kernel/kernel.h"
#include "log.h"
#include "os.h"

// Arguments: r3 = the component, r4 = weak_ptr<IActionData> (px, pn). px + 12
// holds the action data object + 8; that object keeps the action's value at
// +12 and the previous frame's at +16 (1.0 / 0.0 for a button).
static bool PauseActionNewlyPressed(PPCContext& ctx)
{
    uint32_t wp = ctx.r4.u32;
    if (!wp)
        return false;
    uint32_t px = dwg3::Ld32(wp);
    if (!px)
        return false;
    uint32_t inner = dwg3::Ld32(px + 12);
    if (!inner)
        return false;
    uint32_t data = inner - 8;
    auto f = [](uint32_t a) { uint32_t v = dwg3::Ld32(a); float x; std::memcpy(&x, &v, 4); return x; };
    return f(data + 12) >= 0.5f && f(data + 16) < 0.5f;
}

extern "C" void __imp__sub_82E33E78(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82E33E78)
{
    static const bool allowAll = std::getenv("DWG3_ALLOW_AUTO_PAUSE") != nullptr;
    if (allowAll || PauseActionNewlyPressed(ctx))
    {
        static int opened = 0;
        if (opened++ < 100)
            dwg3::Log("Pause menu: opened (%s)", allowAll ? "DWG3_ALLOW_AUTO_PAUSE" : "pause pressed");
        __imp__sub_82E33E78(ctx, base);
        return;
    }
    // Called every frame in play with the button up: ignored. Counted, so the
    // log shows play running (calls) or paused (none).
    static uint64_t windowStart = 0, calls = 0;
    static int reports = 0;
    uint64_t now = dwg3::os::MonotonicNs();
    if (!windowStart)
        windowStart = now;
    calls++;
    if (now - windowStart >= 10000000000ull)
    {
        if (reports++ < 60)
            dwg3::Log("Pause menu: %llu calls without a press in the last 10 s, ignored", (unsigned long long)calls);
        calls = 0;
        windowStart = now;
    }
}
#endif


// Fracture's input action maps: the bindings' trigger flags
// (m_isNewOnOnly +132, m_isNewOffOnly +133, m_isOnOnly +134, m_isOffOnly +135)
// all load as false on our runtime, so every bound action goes to its handler
// every frame: Start/Stop pairs (sprint, fire, aim/zoom...) both run each frame.
// sub_827677C8 is the map's per-frame lookup (r3 = the map, bindings vector at
// +32..+36, 168 bytes each, action name std::string at +36).
#if GAME_FR
#include <mutex>
#include <set>
#include <string>

static std::string GuestString(uint32_t s)   // MSVC std::string: buffer/pointer +4, size +20, capacity +24
{
    uint32_t size = dwg3::Ld32(s + 20), cap = dwg3::Ld32(s + 24);
    if (size > 256)
        return {};
    uint32_t p = cap >= 16 ? dwg3::Ld32(s + 4) : s + 4;
    std::string out(size, '\0');
    for (uint32_t i = 0; i < size; i++)
        out[i] = char(dwg3::Ld8(p + i));
    return out;
}

extern "C" void __imp__sub_827677C8(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_827677C8)
{
    static const bool logNames = std::getenv("DWG3_LOG_BINDINGS") != nullptr;
    if (logNames)
    {
        static std::mutex lock;
        static std::set<std::string> seen;
        uint32_t map = ctx.r3.u32, b = dwg3::Ld32(map + 32), e = dwg3::Ld32(map + 36);
        if (b && e > b && (e - b) % 168 == 0 && (e - b) / 168 < 512)
            for (uint32_t x = b; x < e; x += 168)
            {
                std::string key = GuestString(x + 8) + " | " + GuestString(x + 36);
                std::lock_guard l(lock);
                if (seen.insert(key).second)
                    dwg3::Log("Binding: %s | map %s | flags %02X%02X%02X%02X", key.c_str(), GuestString(map + 4).c_str(),
                            dwg3::Ld8(x + 132), dwg3::Ld8(x + 133), dwg3::Ld8(x + 134), dwg3::Ld8(x + 135));
            }
    }
    // Give bindings whose flags all loaded false the trigger their action names
    // mean: Start.../one-shot actions on press, Stop... on release, the scoreboard
    // while held; the movement and look axes stay unflagged (they read the value
    // each frame). DWG3_KEEP_BINDING_FLAGS=1 leaves them as loaded.
    static const bool keep = std::getenv("DWG3_KEEP_BINDING_FLAGS") != nullptr;
    if (!keep)
    {
        uint32_t map = ctx.r3.u32, b = dwg3::Ld32(map + 32), e = dwg3::Ld32(map + 36);
        if (b && e > b && (e - b) % 168 == 0 && (e - b) / 168 < 512)
            for (uint32_t x = b; x < e; x += 168)
            {
                if (dwg3::Ld32(x + 132) != 0)
                    continue;   // set already (by us, or by the data)
                std::string a = GuestString(x + 36);
                auto starts = [&](const char* p) { return a.rfind(p, 0) == 0; };
                int flag = -1;
                // Crouch: the game tells hold from toggle mode itself, from the
                // button's raw state (on while held, off on release) - left as it
                // is, like the sticks. DWG3_CROUCH_FLAG=132/133/134 to try another.
                static const int crouchFlag = [] {
                    const char* v = std::getenv("DWG3_CROUCH_FLAG");
                    return v ? std::atoi(v) : -1;
                }();
                if (a == "Crouch")
                    flag = crouchFlag;
                // useButton (X): "Hold X to carry ..." needs the button's raw
                // state too (on press only, the hold bar dropped at once).
                else if (a == "useButton")
                    continue;
                else if (starts("Stop") || a == "InputStopUsing")
                    flag = 133;   // m_isNewOffOnly: on release
                else if (a == "ShowScoreboard")
                    flag = 134;   // m_isOnOnly: while held
                else if (starts("Start"))
                {
                    // Start* (fire, aim, sprint, grenade, use): every frame while
                    // the button is held, so holding works; Stop* ends it on
                    // release. DWG3_START_FLAG=132 (press only) / 0 (raw) to compare.
                    static const int startFlag = [] {
                        const char* v = std::getenv("DWG3_START_FLAG");
                        return v ? std::atoi(v) : 134;
                    }();
                    flag = startFlag;
                }
                else if (starts("Switch") || starts("Cycle") || starts("Show") || a == "Jump" ||
                         a == "Melee" || a == "Stomp")
                    flag = 132;   // m_isNewOnOnly: on press
                if (flag < 132 || flag > 135)
                    continue;
                dwg3::St8(x + flag, 1);
                static int logged = 0;
                if (logged++ < 64)
                    dwg3::Log("Binding %s: %s", a.c_str(),
                            flag == 132 ? "on press" : flag == 133 ? "on release" : flag == 134 ? "while held" : "while released");
            }
    }
    __imp__sub_827677C8(ctx, base);
}
#endif

// ---- Black screen after death ----
// The "Screen fade" component (constructor sub_8235C010): its per-frame update
// sub_8235C0F0 runs on the component's second base (this = component + 68:
// duration +144, elapsed +148, alpha out +140, fadeOut +152, bUseGameTime +153).
#if GAME_FR
namespace
{
    float LdF(uint32_t a)
    {
        uint32_t v = dwg3::Ld32(a);
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
}

extern "C" void __imp__sub_8235C0F0(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8235C0F0)
{
    uint32_t s = ctx.r3.u32;
    // After death the game fades out (0.67 s), respawns the player, and never
    // starts the fade-in, so the screen stays black over a running game (fade
    // logs, 2026-12-04). A fade-out that has sat finished for this long is
    // turned into a fade-in from the same colour. DWG3_FADE_LIFT_SECONDS
    // (default 2; 0 = off).
    static const float lift = [] {
        const char* v = std::getenv("DWG3_FADE_LIFT_SECONDS");
        return v ? float(std::atof(v)) : 2.0f;
    }();
    if (s && lift > 0 && dwg3::Ld8(s + 152))
    {
        float elapsed = LdF(s + 148), duration = LdF(s + 144);
        if (elapsed > duration + lift)
        {
            dwg3::St8(s + 152, 0);   // fade in
            uint32_t zero = 0;
            std::memcpy(dwg3::HostPtr(s + 148), &zero, 4);   // elapsed = 0
            dwg3::Log("Fade: fade-out %08X had been black for %.1f s - fading back in (the game didn't)", s - 68,
                    elapsed - duration);
        }
    }
    __imp__sub_8235C0F0(ctx, base);
}
#endif
