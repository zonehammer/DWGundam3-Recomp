#include "game.h"
#include "options.h"
#include "factions.h"
#include "photo.h"
#include "keybinds.h"
#include "gpu_info.h"
#include "log.h"
#include "gpu/renderer.h"
#include "memory.h"
#include "os.h"
#include "ppc_context.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace dwg3::options
{
    namespace
    {
        // F6 cycles through these; 0 = the monitor's refresh rate.
#if GAME_DWG3
        constexpr int kRates[] = { 30, 40, 60 };
#else
        constexpr int kRates[] = { 30, 40, 60, 120, 144, 165, 240, 0 };
#endif
        constexpr int kMaxFps = 360;
        std::atomic<int> s_monitorHz{ 0 };   // read once, when "match monitor" is first used
        std::atomic<bool> s_vsyncRunning{ false };   // V-Sync as this run started (a change needs a restart)
        std::atomic<float> s_pacedFps{ 0 };   // the frame limiter's target when frames are paced to the display (0: none)
        std::atomic<int> s_fps{ GAME_DWG3 ? 60 : 30 };
        std::atomic<int> s_fpsOverride{ 0 };   // video mode: temporary 30 FPS (not saved)
        std::atomic<int> s_cutsceneFps{ 1 };   // in-game cutscenes at 30 FPS
        std::atomic<bool> s_inCutscene{ false };
        std::atomic<int> s_videoMode{ 1 };
        int s_scale = 1, s_scaleRunning = 1;
        std::atomic<int> s_aa{ 0 }, s_filter{ 0 }, s_fullscreen{ 0 }, s_showFps{ 0 }, s_sharpness{ 50 }, s_filmGrain{ 100 }, s_fov{ 90 }, s_widescreen{ 0 }, s_widescreenHud{ 1 }, s_hideBorders{ 0 }, s_vsync{ 0 }, s_buttonPrompts{ 0 }, s_mouseAim{ 1 }, s_mouseSens{ 50 }, s_mouseInvert{ 0 }, s_mouseDirect{ 1 }, s_mouseNative{ 1 }, s_skipIntro{ 1 }, s_musicMode{ 0 }, s_musicVolume{ 80 }, s_musicShuffle{ 1 }, s_outfit{ 0 }, s_hair{ 0 }, s_skin{ 0 }, s_brightness{ 0 }, s_contrast{ 100 }, s_gamma{ 100 }, s_saturation{ 100 }, s_aniso{ 1 }, s_hdMap{ 1 }, s_voices{ 0 }, s_godMode2{ 0 }, s_infiniteSp2{ 0 }, s_boost{ 0 }, s_boost2{ 0 }, s_splitScreen{ 0 }, s_deadzoneLeft{ 0 }, s_deadzoneRight{ 0 }, s_autoBackup{ 1 }, s_shaderCache{ 1 }, s_asyncShaders{ 1 }, s_shaderPreload{ 0 }, s_adaptiveWatch{ 1 }, s_refreshGpuMemory{ 0 }, s_gpuWait{ 1 }, s_rov{ 0 }, s_vibration{ 1 }, s_achievementPopups{ 1 }, s_godMode{ 0 }, s_infiniteAmmo{ 0 }, s_infiniteEnergy{ 0 }, s_infiniteGauge{ 0 }, s_oneHitKills{ 0 }, s_infiniteTequila{ 0 }, s_fastBombs{ 0 }, s_cameraFov{ kGameCameraFov }, s_effects30{ 1 }, s_motionBlur{ 1 }, s_depthOfField{ 1 }, s_cameraShake{ 1 }, s_language{ 0 }, s_screenFilter{ 0 }, s_screenFilterStrength{ 100 };
        // dwg3.ini lives next to the exe, where the launcher edits it - not in
        // whatever folder the game was started from (two copies drifted apart:
        // launcher settings "not saving"). An older copy in the current folder
        // is taken over once if there's none next to the exe yet.
        const char* IniFile()
        {
            static const std::string path = [] {
                std::string dir = dwg3::os::ExeDir();
                std::string next = dir + "dwg3.ini";
                if (dir.empty())
                    return std::string("dwg3.ini");
                if (FILE* f = std::fopen(next.c_str(), "r"))
                {
                    std::fclose(f);
                    return next;
                }
                if (FILE* in = std::fopen("dwg3.ini", "rb"))
                {
                    if (FILE* out = std::fopen(next.c_str(), "wb"))
                    {
                        char buf[4096];
                        size_t got;
                        while ((got = std::fread(buf, 1, sizeof(buf), in)) > 0)
                            std::fwrite(buf, 1, got, out);
                        std::fclose(out);
                    }
                    std::fclose(in);
                }
                return next;
            }();
            return path.c_str();
        }
#define kFile IniFile()
        // Mouse button bindings: left, right, middle, back (X1), forward (X2).
        constexpr const char* kMouseKeys[5] = { "mouse_left", "mouse_right", "mouse_middle", "mouse_back", "mouse_forward" };
        std::string s_mouseBind[5] = { keybinds::kMouseButtons[0].fallback, keybinds::kMouseButtons[1].fallback,
                                       keybinds::kMouseButtons[2].fallback, keybinds::kMouseButtons[3].fallback,
                                       keybinds::kMouseButtons[4].fallback };
        std::mutex s_monitorLock;
        std::string s_monitor;   // display device name (\\.\DISPLAY2), empty = the main display
        std::string s_musicFolder;   // your music (empty = "music" next to the game)

        // Keyboard bindings (keybinds.h), key_<action> = KEY[, KEY].
        std::mutex s_keyLock;
        std::string s_keyBind[keybinds::kActionCount];
        [[maybe_unused]] bool s_keyBindLoaded = [] {
            for (int i = 0; i < keybinds::kActionCount; i++)
                s_keyBind[i] = keybinds::kActions[i].fallback;
            return true;
        }();
        std::atomic<int> s_keyVersion{ 0 };

        std::string Upper(std::string s)
        {
            for (auto& c : s)
                c = char(std::toupper((unsigned char)c));
            size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        }

        int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

        // Any rate from 30 to 360, or 0 (match the monitor).
        int Valid(int fps)
        {
#if GAME_DWG3
            return fps <= 0 || fps >= 50 ? 60 : fps >= 35 ? 40 : 30;   // 60 is the game's own
#else
            if (fps == 0)
                return 0;
            return Clamp(fps, 30, kMaxFps);
#endif
        }

        int MonitorHz()
        {
            int hz = s_monitorHz.load(std::memory_order_relaxed);
            if (!hz)
            {
                // Rounded from the exact rate: Windows calls 119.88 Hz "119".
                hz = Clamp(int(std::lround(os::DisplayRefreshRateExact())), 30, kMaxFps);
                s_monitorHz = hz;
            }
            return hz;
        }

        int CurrentFps();
        void ApplyFps()
        {
            int fps = CurrentFps();
#if GAME_WET
            // Above 60 the guest's vblank runs faster too (one present per vblank,
            // FrPresentIntervalHook).
            renderer::SetVsyncRate(fps > 60 ? uint32_t(fps) : 60u);
#elif GAME_DWG3
            // Dynasty Warriors: Gundam 3 presents once per guest vblank and moves its world
            // a fixed 1/60 s per update, so the vblank is 60, always. 30 and 40 are a
            // wait before each swap, with more updates per frame (dwg3_fps.cpp).
            renderer::SetVsyncRate(60u);
#elif GAME_DS
            // Fracture presents on every vblank, as fast as it can draw (about
            // 30 FPS on the console; 60 on a PC with 60 Hz vblanks), and times its
            // world from the clock. The vblank rate is the cap: 30 by default.
            renderer::SetVsyncRate(uint32_t(fps));
#else
            // Conan presents every second vblank (its 30 FPS on the console), so the
            // guest vblank runs at twice the frame rate. Its game timing follows
            // elapsed time, not the vblank count.
            renderer::SetVsyncRate(fps > 30 ? uint32_t(fps) * 2 : 60u);
#endif
            // Frame pacing: with V-Sync on and a frame rate that divides the
            // display's refresh rate (40 at 120 Hz, 30 or 60 at 60 Hz), every
            // frame is shown for the same number of refreshes. Otherwise a
            // frame goes out at the next refresh after it is ready, and frames
            // that took slightly different times stay on screen for 2, 3 or 4
            // refreshes: uneven pacing that VRR screens hide but fixed-refresh
            // screens (handhelds, TVs) show. The frame rate then
            // aims at the display's exact rate (39.96 FPS at 119.88 Hz), a
            // hair faster so a frame is always waiting: at a plain 40 the
            // screen would fall a frame behind every 25 s.
            // DWG3_PRESENT_INTERVAL=0..8 forces the interval (a test).
            uint32_t interval = 0;
            float paced = 0;
            double hz = os::DisplayRefreshRateExact();
            if (const char* v = std::getenv("DWG3_PRESENT_INTERVAL"))
                interval = uint32_t(std::clamp(std::atoi(v), 0, 8));
            else if (s_vsyncRunning && fps > 0)
            {
                for (uint32_t n = 1; n <= 8; n++)
                    if (std::abs(hz / n - fps) < fps * 0.005)
                    {
                        interval = n;
                        break;
                    }
            }
            if (interval && std::abs(hz / interval - fps) < fps * 0.005)
                paced = float(hz / interval * 1.0002);
            s_pacedFps = paced;
            renderer::SetPresentInterval(interval, hz);
            // Fracture has no frame limiter of its own: it presents every second guest vblank,
            // so pacing runs the vblank at the paced rate instead.
            // Games with one present per vblank (above) run it at the paced rate itself.
            constexpr double kVblanksPerFrame = GAME_DS ? 1.0 : 2.0;
#if GAME_DWG3
            // The vblank keeps the game's 60, at the display's exact 60th with V-Sync.
            if (paced > 0 && std::abs(hz / std::round(hz / 60) - 60) < 0.3)
            {
                double v = hz / std::round(hz / 60) * 1.0002;
                renderer::SetVsyncRate(v);
                Log("Frame pacing: %d FPS, guest vblank %.3f Hz (display %.3f Hz, %u refreshes a frame)", fps, v, hz, interval);
            }
            else if (paced > 0)
                Log("Frame pacing: %d FPS, guest vblank 60 Hz (display %.3f Hz, %u refreshes a frame)", fps, hz, interval);
            if (false)
#else
            if (paced > 0)
#endif
            {
                renderer::SetVsyncRate(double(paced) * kVblanksPerFrame);
                Log("Frame pacing: guest vblank %.3f Hz (display %.3f Hz, %u refreshes a frame)", double(paced) * kVblanksPerFrame, hz,
                    interval);
            }
        }
    }

    static void WriteTo(FILE* f)
    {
        std::fprintf(f, "# Dynasty Warriors: Gundam 3 Recomp options (F1 in game opens the settings overlay)\n");
#if GAME_DWG3
        std::fprintf(f, "# fps: 60 (the game's own), 40 or 30, in missions and menus alike, always at the right speed - F6 cycles in game\n");
#else
        std::fprintf(f, "# fps: 30 (the game's own) up to 360, or 0 = match the monitor's refresh rate - F6 cycles in game\n");
#endif
        std::fprintf(f, "fps = %d\n", s_fps.load());
        std::fprintf(f, "# resolution_scale: 1 = 720p (the game's own), 2 = 1440p, 3 = 2160p (4K); needs a restart\n");
        std::fprintf(f, "resolution_scale = %d\n", s_scale);
        std::fprintf(f, "# antialiasing: 0 = off, 1 = FXAA, 2 = FXAA extreme, 3 = SMAA (sharper, best with Direct3D 12)\n");
        std::fprintf(f, "antialiasing = %d\n", s_aa.load());
        std::fprintf(f, "# filter (scaling to the window): 0 = bilinear, 1 = AMD CAS sharpening, 2 = AMD FSR, 3 = NVIDIA Image Scaling (D3D12)\n");
        std::fprintf(f, "filter = %d\n", s_filter.load());
        std::fprintf(f, "# sharpness (NVIDIA Image Scaling): 0 to 100\n");
        std::fprintf(f, "sharpness = %d\n", s_sharpness.load());
#if !(GAME_FNC || GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3)
        std::fprintf(f, "# adaptive_watch: 1 = skip write traps on memory the game rewrites every frame (faster), 0 = trap every write\n");
        std::fprintf(f, "adaptive_watch = %d\n", s_adaptiveWatch.load());
#endif
#if GAME_WET
        std::fprintf(f, "# refresh_gpu_memory: 1 = upload buffers to the GPU again every frame (testing graphics glitches; slower)\n");
        std::fprintf(f, "refresh_gpu_memory = %d\n", s_refreshGpuMemory.load());
#endif
#if GAME_WET
        std::fprintf(f, "# gpu_wait: 1 = the render thread sleeps while waiting for the GPU (less CPU), 0 = spins like the console\n");
        std::fprintf(f, "gpu_wait = %d\n", s_gpuWait.load());
#endif
#if GAME_WET
        std::fprintf(f, "# rov: 1 = emulate the console's EDRAM with rasterizer-ordered views (no render target copies; may be faster or slower), 0 = render targets; needs a restart\n");
        std::fprintf(f, "rov = %d\n", s_rov.load());
#endif
        std::fprintf(f, "# vibration: controller rumble on (1) or off (0)\n");
        std::fprintf(f, "vibration = %d\n", s_vibration.load());
        std::fprintf(f, "# stick_deadzone_left / _right: 0-50, in %% of the stick's travel, on top of the game's own (for sticks that drift)\n");
        std::fprintf(f, "stick_deadzone_left = %d\n", s_deadzoneLeft.load());
        std::fprintf(f, "stick_deadzone_right = %d\n", s_deadzoneRight.load());
#if GAME_JWSH
        std::fprintf(f, "# cheats (take effect at the next start): god_mode = no damage, one_hit_kills, infinite_tequila = Tequila Time never runs out, fast_bombs = Tequila Bombs fill fast\n");
        std::fprintf(f, "one_hit_kills = %d\n", s_oneHitKills.load());
        std::fprintf(f, "infinite_tequila = %d\n", s_infiniteTequila.load());
        std::fprintf(f, "fast_bombs = %d\n", s_fastBombs.load());
#endif
#if GAME_LP2
        std::fprintf(f, "# cheats: god_mode = no damage, infinite_ammo = weapons and grenades, infinite_energy = thermal energy, infinite_gauge = dying costs no Battle Gauge\n");
        std::fprintf(f, "infinite_energy = %d\n", s_infiniteEnergy.load());
        std::fprintf(f, "infinite_gauge = %d\n", s_infiniteGauge.load());
#endif
#if GAME_DWG3
        std::fprintf(f, "# cheats (work at once, mid-mission too): god_mode = your armor never drops, infinite_sp = the SP gauge stays full\n");
        std::fprintf(f, "infinite_sp = %d\n", s_infiniteGauge.load());
        std::fprintf(f, "# the boost (thruster) gauge stays full\ninfinite_boost = %d\n", s_boost.load());
        std::fprintf(f, "# player 2's, in split screen\n");
        std::fprintf(f, "god_mode_p2 = %d\ninfinite_sp_p2 = %d\ninfinite_boost_p2 = %d\n", s_godMode2.load(), s_infiniteSp2.load(), s_boost2.load());
#endif
        std::fprintf(f, "god_mode = %d\n", s_godMode.load());
        std::fprintf(f, "infinite_ammo = %d\n", s_infiniteAmmo.load());
#if GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3   // the launcher's key
        std::fprintf(f, "# field_of_view: horizontal field of view in degrees at 16:9, %d-%d (%d = the game's own)\n", kMinCameraFov, kMaxCameraFov, kGameCameraFov);
        std::fprintf(f, "field_of_view = %d\n", s_cameraFov.load());
#else
        std::fprintf(f, "camera_fov = %d\n", s_cameraFov.load());
#endif
        std::fprintf(f, "# effects_30fps: 1 = above 30 FPS, update particle effects (sparks, glaive hits) 30 times a second, as the game expects\n");
        std::fprintf(f, "effects_30fps = %d\n", s_effects30.load());
        std::fprintf(f, "# achievement_popups: show \"Achievement unlocked\" pop-ups (1) or not (0)\n");
        std::fprintf(f, "achievement_popups = %d\n", s_achievementPopups.load());
        std::fprintf(f, "# video_mode: 1 = while a video plays, run at 30 FPS with the slower thread wake-ups (avoids video flicker)\n");
        std::fprintf(f, "video_mode = %d\n", s_videoMode.load());
#if GAME_WET
        std::fprintf(f, "# cutscene_30fps: 1 = in-game cutscenes run at 30 FPS, as on the console (keeps speech in sync)\n");
        std::fprintf(f, "cutscene_30fps = %d\n", s_cutsceneFps.load());
#endif
        std::fprintf(f, "# brightness: -50 to 50 (0 = as the game has it); contrast and gamma 50-150, saturation (colour) 0-200: percent, 100 = as the game has it (the middle of each slider)\n");
        std::fprintf(f, "brightness = %d\n", s_brightness.load());
        std::fprintf(f, "contrast = %d\n", s_contrast.load());
        std::fprintf(f, "gamma = %d\n", s_gamma.load());
        std::fprintf(f, "saturation = %d\n", s_saturation.load());
        std::fprintf(f, "# screen_filter: 0 off, 1 Film Grit (grain), 2 Cold Front (drained, red kept), 3 Comic Ink, 5 Arcade (CRT), 9 Vivid; strength 0-100\n");
        std::fprintf(f, "screen_filter = %d\nscreen_filter_strength = %d\n", s_screenFilter.load(), s_screenFilterStrength.load());
#if GAME_WET
        std::fprintf(f, "# film_grain: the game's film grain, 0 (off) to 100 (as designed)\n");
        std::fprintf(f, "film_grain = %d\n", s_filmGrain.load());
#endif
#if GAME_WET
        std::fprintf(f, "# fov: horizontal field of view in degrees at 16:9, 60-130 (90 = the game's own)\n");
        std::fprintf(f, "fov = %d\n", s_fov.load());
#endif
#if GAME_WET || GAME_DS || GAME_FR
        std::fprintf(f, "# widescreen: 1 = fill wider screens and windows (21:9, 32:9) instead of 16:9 with bars\n");
        std::fprintf(f, "widescreen = %d\n", s_widescreen.load());
#endif
#if GAME_WET || GAME_DS || GAME_FR
        std::fprintf(f, "# widescreen_hud: 1 = keep the HUD and menus 16:9 in the middle of a wider screen, 0 = stretch them\n");
        std::fprintf(f, "widescreen_hud = %d\n", s_widescreenHud.load());
#endif
#if GAME_WET
        std::fprintf(f, "# hide_borders: 1 = don't draw the dark frame at the screen edges (vignette / cinematic borders)\n");
        std::fprintf(f, "hide_borders = %d\n", s_hideBorders.load());
#endif
        std::fprintf(f, "# vsync: 1 = never tear (frames wait for the screen's refresh); 0 = present at once (best with G-Sync / FreeSync); restart\n");
        std::fprintf(f, "vsync = %d\n", s_vsync.load());
#if !GAME_FNC
        std::fprintf(f, "# button_prompts: 0 = automatic (keyboard / mouse with no controller connected, PlayStation symbols with a PlayStation controller, else Xbox), 1 = Xbox, 2 = PlayStation, 3 = keyboard / mouse\n");
        std::fprintf(f, "button_prompts = %d\n", s_buttonPrompts.load());
#endif
        std::fprintf(f, "# mouse_aim: 1 = the mouse turns the camera / aims (right stick) while the game window is active\n");
        std::fprintf(f, "mouse_aim = %d\n", s_mouseAim.load());
        std::fprintf(f, "# mouse_sensitivity: 1-200; mouse_invert_y: 1 = up/down inverted\n");
        std::fprintf(f, "mouse_sensitivity = %d\n", s_mouseSens.load());
        std::fprintf(f, "mouse_invert_y = %d\n", s_mouseInvert.load());
#if GAME_WET
        std::fprintf(f, "# mouse_direct: 1 = the mouse turns the camera by how far it moves (no stick speed limit); 0 = the mouse acts as a stick\n");
        std::fprintf(f, "mouse_direct = %d\n", s_mouseDirect.load());
#endif
#if GAME_WET || GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2
        std::fprintf(f, "# mouse_native: 1 = the mouse turns the third-person camera directly (native mouse look); 0 = through the right stick\n");
        std::fprintf(f, "mouse_native = %d\n", s_mouseNative.load());
#endif
#if GAME_WET
        std::fprintf(f, "# outfit_colour: Rubi's top and trousers - 0 original, 1 red, 2 blue, 3 black, 4 white, 5 green, 6 purple, 7 pink\n");
        std::fprintf(f, "outfit_colour = %d\n", s_outfit.load());
#endif
#if GAME_WET
        std::fprintf(f, "# hair_colour: Rubi's hair - 0 original, 1 blonde, 2 platinum, 3 red, 4 pink, 5 blue, 6 purple, 7 green, 8 brown\n");
        std::fprintf(f, "hair_colour = %d\n", s_hair.load());
#endif
#if GAME_FR
        std::fprintf(f, "# suit_colour: Jet Brody's red armour panels - 0 original, 1 red, 2 blue, 3 black, 4 white, 5 green, 6 purple, 7 pink, 8 fire\n");
        std::fprintf(f, "suit_colour = %d\n", s_outfit.load());
        std::fprintf(f, "# plate_shade: his grey armour plates - 0 original, 1 darker, 2 lighter\n");
        std::fprintf(f, "plate_shade = %d\n", s_hair.load());
        std::fprintf(f, "# skin_colour: Jet's skin - 0 original, 1 pale, 2 tan, 3 brown, 4 dark, 5 alien green, 6 alien blue, 7 alien grey, 8 alien purple, 9 alien red, 10 gold, 11 inferno\n");
        std::fprintf(f, "skin_colour = %d\n", s_skin.load());
#endif
        std::fprintf(f, "# skip_intro: 1 = straight to the title screen (no logo / legal movies at startup)\n");
        std::fprintf(f, "skip_intro = %d\n", s_skipIntro.load());
        std::fprintf(f, "# anisotropic_filtering: 1 = 16x (sharper floors and walls at an angle), 0 = as the game sets it\n");
        std::fprintf(f, "anisotropic_filtering = %d\n", s_aniso.load());
#if GAME_DWG3
        std::fprintf(f, "# split_screen: 1 = a second controller is player 2 (press Start on it in the mission menu), 0 = every controller is player 1\n");
        std::fprintf(f, "split_screen = %d\n", s_splitScreen.load());
        std::fprintf(f, "# menu_colours: the launcher's and the F1 menu's: 0 = Gundam, 1 = Earth Federation, 2 = Zeon, 3 = Red Comet, 4 = Titans, 5 = Celestial Being, 6 = Newtype\n");
        std::fprintf(f, "menu_colours = %d\n", factions::Current());
        std::fprintf(f, "# voices: 0 = as set in the game (Options, Audio Language), 1 = English, 2 = Japanese\n");
        std::fprintf(f, "voices = %d\n", s_voices.load());
        std::fprintf(f, "# hd_map: 1 = the mission map and its icons redrawn in high resolution, 0 = as the game has them\n");
        std::fprintf(f, "hd_map = %d\n", s_hdMap.load());
#endif
        std::fprintf(f, "# save_backups: 1 = copy the saves to game\\hdd\\save-backups at each start (the last 10 are kept)\n");
        std::fprintf(f, "save_backups = %d\n", s_autoBackup.load());
        std::fprintf(f, "# controls: the version of the default keys (leave it)\n");
        std::fprintf(f, "controls = %d\n", keybinds::kControlsVersion);
        std::fprintf(f, "# mouse buttons: A B X Y LB RB LT RT LTHUMB RTHUMB START BACK UP DOWN LEFT RIGHT or NONE\n");
        for (int i = 0; i < 5; i++)
            std::fprintf(f, "%s = %s\n", kMouseKeys[i], s_mouseBind[i].c_str());
        std::fprintf(f, "# keyboard: key_<action> = KEY or KEY, KEY or NONE. Keys: A-Z 0-9 SPACE ENTER ESC BACKSPACE TAB LSHIFT RSHIFT\n"
                        "# LCTRL RCTRL LALT RALT CAPSLOCK UP DOWN LEFT RIGHT INSERT DELETE HOME END PAGEUP PAGEDOWN NUM0-NUM9\n"
                        "# F2-F5 F12 MINUS EQUALS LBRACKET RBRACKET SEMICOLON APOSTROPHE COMMA PERIOD SLASH BACKSLASH GRAVE\n");
        {
            std::lock_guard lock(s_keyLock);
            for (int i = 0; i < keybinds::kActionCount; i++)
                std::fprintf(f, "key_%s = %s\n", keybinds::kActions[i].id, s_keyBind[i].c_str());
        }
        std::fprintf(f, "# shader_cache: 1 = save compiled shaders and rebuild them at startup (no stutter the second time), 0 = off (restart)\n");
        std::fprintf(f, "shader_cache = %d\n", s_shaderCache.load());
        std::fprintf(f, "# async_shaders: 1 = don't wait for new shaders (an object may appear a frame or two late instead of a stutter), 0 = wait\n");
        std::fprintf(f, "async_shaders = %d\n", s_asyncShaders.load());
#if GAME_WET
        std::fprintf(f, "# motion_blur, depth_of_field, camera_shake: the game's effects (1 = on, as designed; 0 = off, also a little faster)\n");
        std::fprintf(f, "motion_blur = %d\ndepth_of_field = %d\ncamera_shake = %d\n", s_motionBlur.load(), s_depthOfField.load(),
                     s_cameraShake.load());
#endif
        std::fprintf(f, "# language: 0 = Windows' language if the game has it, else English; 1 = English, 3 = German, 4 = French, 5 = Spanish, 6 = Italian (text and speech; restart)\n");
        std::fprintf(f, "language = %d\n", s_language.load());
        std::fprintf(f, "# shader_preload: 1 = build every cached shader before the first frame (slower start, no pop-in); 0 = build them in the background while the game starts\n");
        std::fprintf(f, "shader_preload = %d\n", s_shaderPreload.load());
        {
            std::lock_guard lock(s_monitorLock);
            std::fprintf(f, "# monitor: the display the game opens on (as the launcher lists it, e.g. \\\\.\\DISPLAY2); empty = the main display\n");
            std::fprintf(f, "monitor = %s\n", s_monitor.c_str());
        }
#if GAME_WET
        {
            std::lock_guard lock(s_monitorLock);
            std::fprintf(f, "# music_mode: your own music instead of the game's - 0 = off, 1 = a song when the game's music plays, 2 = all the time\n");
            std::fprintf(f, "music_mode = %d\n", s_musicMode.load());
            std::fprintf(f, "# music_folder: where your songs are (MP3, M4A/AAC, FLAC, WAV, WMA); empty = the music folder next to the game\n");
            std::fprintf(f, "music_folder = %s\n", s_musicFolder.c_str());
            std::fprintf(f, "music_volume = %d\nmusic_shuffle = %d\n", s_musicVolume.load(), s_musicShuffle.load());
        }
#endif
        std::fprintf(f, "fullscreen = %d\n", s_fullscreen.load());
        std::fprintf(f, "show_fps = %d\n", s_showFps.load());
    }

    void Save()
    {
        if (FILE* f = std::fopen(kFile, "w"))
        {
            WriteTo(f);
            std::fclose(f);
        }
    }

    namespace
    {
        std::string s_defaults;   // the options as written before dwg3.ini is read

        std::string WrittenText()
        {
            std::string text;
            if (FILE* t = std::tmpfile())
            {
                WriteTo(t);
                std::rewind(t);
                char buf[1024];
                size_t n;
                while ((n = std::fread(buf, 1, sizeof(buf), t)) > 0)
                    text.append(buf, n);
                std::fclose(t);
            }
            return text;
        }

        std::vector<std::string> Lines(const std::string& text)
        {
            std::vector<std::string> out;
            size_t at = 0;
            while (at < text.size())
            {
                size_t nl = text.find('\n', at);
                if (nl == std::string::npos)
                    nl = text.size();
                out.push_back(text.substr(at, nl - at));
                at = nl + 1;
            }
            return out;
        }
    }

    // F1 "Reset to defaults" (as NeverDead): every option back to its default, except
    // key bindings, the window / display and the graphics card's resolution,
    // anti-aliasing and filter (chosen for it at the first start).
    void ResetDefaults()
    {
        if (s_defaults.empty())
            return;
        std::vector<std::string> def = Lines(s_defaults), cur = Lines(WrittenText());
        if (def.size() != cur.size())
        {
            Log("Options: reset to defaults skipped (%zu / %zu lines)", def.size(), cur.size());
            return;
        }
        static const char* kKeep[] = { "key_", "monitor", "music_folder", "fullscreen", "remember_window", "window_",
                                       "resolution_scale", "antialiasing", "filter " , "filter=" };
        std::string text;
        for (size_t i = 0; i < def.size(); i++)
        {
            bool keep = false;
            for (const char* k : kKeep)
                keep |= cur[i].rfind(k, 0) == 0;
            text += (keep ? cur[i] : def[i]) + "\n";
        }
        if (FILE* f = std::fopen(kFile, "w"))
        {
            std::fputs(text.c_str(), f);
            std::fclose(f);
        }
        Load();
        ApplyFps();
        Save();
        Log("Options: reset to defaults");
    }

    // Handheld PCs (Ryzen Z1 Extreme class: ROG Ally, Legion Go): 720p upscaled
    // with FSR, FXAA, 40 FPS (divides evenly into 120 Hz screens), shaders built
    // before play. A button in the launcher and F1; never applied by itself.
    void ApplyHandheldPreset()
    {
        s_scale = 1;
        s_aa = 1;
        s_filter = 2;
        s_fps = 40;
        s_shaderCache = 1;
        s_asyncShaders = 1;
        s_shaderPreload = 1;
        s_gpuWait = 1;
        s_vsync = 1;   // frame pacing: each frame shown for exactly 3 refreshes at 120 Hz (from the next start)
        ApplyFps();
        Save();
        Log("Options: handheld preset");
    }

    void Load()
    {
        if (s_defaults.empty())
            s_defaults = WrittenText();
        FILE* f = std::fopen(kFile, "r");
        if (!f)
        {
            // First start (no dwg3.ini): resolution and anti-aliasing to suit the
            // graphics card instead of 720p for everyone.
            gpu_info::Info gpu = gpu_info::Query();
            gpu_info::Recommended r = gpu_info::Recommend(gpu);
            s_scale = r.scale;
            s_aa = r.aa;
            s_filter = r.filter;
            if (gpu.found)
                Log("Options: first start - %s with %llu MB is %s: resolution scale %d, antialiasing %d, filter %d",
                    gpu.name.c_str(), (unsigned long long)gpu.dedicatedMB, r.tier, r.scale, r.aa, r.filter);
        }
        if (f)
        {
            char line[1024];
            int controls = 1;
            while (std::fgets(line, sizeof(line), f))
            {
                char key[64], text[64], rest[192];
                int value;
                if (std::sscanf(line, " key_%63[a-z0-9_] = %191[^\r\n]", key, rest) == 2)
                {
                    for (int i = 0; i < keybinds::kActionCount; i++)
                        if (!std::strcmp(key, keybinds::kActions[i].id))
                        {
                            std::lock_guard lock(s_keyLock);
                            s_keyBind[i] = Upper(rest);
                        }
                    s_keyVersion++;
                    continue;
                }
                if (const char* m = std::strstr(line, "music_folder"); m && std::strspn(line, " \t") == size_t(m - line))
                {
                    const char* eq = std::strchr(m, '=');
                    std::string v = eq ? eq + 1 : "";
                    size_t x = v.find_first_not_of(" \t"), y = v.find_last_not_of(" \t\r\n");
                    v = x == std::string::npos ? std::string() : v.substr(x, y - x + 1);
                    std::lock_guard lock(s_monitorLock);
                    s_musicFolder = v;
                    continue;
                }
                if (const char* m = std::strstr(line, "monitor"); m && std::strspn(line, " \t") == size_t(m - line) && (m[7] == ' ' || m[7] == '='))
                {
                    const char* eq = std::strchr(m, '=');
                    std::string v = eq ? eq + 1 : "";
                    size_t x = v.find_first_not_of(" \t"), y = v.find_last_not_of(" \t\r\n");
                    v = x == std::string::npos ? std::string() : v.substr(x, y - x + 1);
                    std::lock_guard lock(s_monitorLock);
                    s_monitor = v.find("DISPLAY") != std::string::npos ? v : std::string();
                    continue;
                }
                if (std::sscanf(line, " %63[a-z0-9_] = %63s", key, text) == 2)
                    for (int i = 0; i < 5; i++)
                        if (!std::strcmp(key, kMouseKeys[i]))
                        {
                            s_mouseBind[i] = text;
                            for (auto& c : s_mouseBind[i])
                                c = char(std::toupper((unsigned char)c));
                        }
                if (std::sscanf(line, " %63[a-z0-9_] = %d", key, &value) != 2)
                    continue;
                if (!std::strcmp(key, "controls")) controls = value;
                else if (!std::strcmp(key, "fps")) s_fps = Valid(value);
                else if (!std::strcmp(key, "resolution_scale")) s_scale = Clamp(value, 1, 3);
                else if (!std::strcmp(key, "antialiasing")) s_aa = Clamp(value, 0, 3);
                else if (!std::strcmp(key, "filter")) s_filter = Clamp(value, 0, 3);
                else if (!std::strcmp(key, "achievement_popups")) s_achievementPopups = value != 0;
                else if (!std::strcmp(key, "video_mode")) s_videoMode = value != 0;
                else if (!std::strcmp(key, "cutscene_30fps")) s_cutsceneFps = value != 0;
                else if (!std::strcmp(key, "async_shaders")) s_asyncShaders = value != 0;
                else if (!std::strcmp(key, "shader_preload")) s_shaderPreload = value != 0;
                else if (!std::strcmp(key, "motion_blur")) s_motionBlur = value != 0;
                else if (!std::strcmp(key, "language")) s_language = (value == 1 || (value >= 3 && value <= 6)) ? value : 0;
                else if (!std::strcmp(key, "depth_of_field")) s_depthOfField = value != 0;
                else if (!std::strcmp(key, "camera_shake")) s_cameraShake = value != 0;
                else if (!std::strcmp(key, "shader_cache")) s_shaderCache = value != 0;
                else if (!std::strcmp(key, "mouse_aim")) s_mouseAim = value != 0;
                else if (!std::strcmp(key, "mouse_sensitivity")) s_mouseSens = Clamp(value, 1, 200);
                else if (!std::strcmp(key, "mouse_invert_y")) s_mouseInvert = value != 0;
                else if (!std::strcmp(key, "mouse_direct")) s_mouseDirect = value != 0;
                else if (!std::strcmp(key, "mouse_native")) s_mouseNative = value != 0;
                else if (!std::strcmp(key, "skip_intro")) s_skipIntro = value != 0;
                else if (!std::strcmp(key, "music_mode")) s_musicMode = Clamp(value, 0, 2);
                else if (!std::strcmp(key, "outfit_colour")) s_outfit = Clamp(value, 0, 7);
                else if (!std::strcmp(key, "hair_colour")) s_hair = Clamp(value, 0, 8);
                else if (!std::strcmp(key, "suit_colour")) s_outfit = Clamp(value, 0, 8);
                else if (!std::strcmp(key, "skin_colour")) s_skin = Clamp(value, 0, 11);
                else if (!std::strcmp(key, "plate_shade")) s_hair = Clamp(value, 0, 2);
                else if (!std::strcmp(key, "music_volume")) s_musicVolume = Clamp(value, 0, 100);
                else if (!std::strcmp(key, "music_shuffle")) s_musicShuffle = value != 0;
                else if (!std::strcmp(key, "anisotropic_filtering")) s_aniso = value != 0;
                else if (!std::strcmp(key, "god_mode_p2")) s_godMode2 = value != 0;
                else if (!std::strcmp(key, "infinite_boost")) s_boost = value != 0;
                else if (!std::strcmp(key, "infinite_boost_p2")) s_boost2 = value != 0;
                else if (!std::strcmp(key, "infinite_sp_p2")) s_infiniteSp2 = value != 0;
                else if (!std::strcmp(key, "split_screen")) s_splitScreen = value != 0;
                else if (!std::strcmp(key, "menu_colours")) factions::Set(value);
                else if (!std::strcmp(key, "voices")) s_voices = Clamp(value, 0, 2);
                else if (!std::strcmp(key, "hd_map")) s_hdMap = value != 0;
                else if (!std::strcmp(key, "save_backups")) s_autoBackup = value != 0;
                else if (!std::strcmp(key, "film_grain")) s_filmGrain = Clamp(value, 0, 100);
                else if (!std::strcmp(key, "brightness")) s_brightness = Clamp(value, -50, 50);
                else if (!std::strcmp(key, "contrast")) s_contrast = Clamp(value, 50, 150);
                else if (!std::strcmp(key, "gamma")) s_gamma = Clamp(value, 50, 150);
                else if (!std::strcmp(key, "saturation")) s_saturation = Clamp(value, 0, 200);
                else if (!std::strcmp(key, "screen_filter")) s_screenFilter = (value == 4 || (value >= 6 && value <= 8)) ? 0 : Clamp(value, 0, 9);   // 4, 6-8: not offered
                else if (!std::strcmp(key, "screen_filter_strength")) s_screenFilterStrength = Clamp(value, 0, 100);
                else if (!std::strcmp(key, "fov")) s_fov = Clamp(value, 60, 130);
                else if (!std::strcmp(key, "widescreen")) s_widescreen = value != 0;
                else if (!std::strcmp(key, "widescreen_hud")) s_widescreenHud = value != 0;
                else if (!std::strcmp(key, "hide_borders")) s_hideBorders = value != 0;
                else if (!std::strcmp(key, "vsync")) s_vsync = value != 0;
                else if (!std::strcmp(key, "button_prompts")) s_buttonPrompts = Clamp(value, 0, 3);
                else if (!std::strcmp(key, "stick_deadzone_left")) s_deadzoneLeft = Clamp(value, 0, 50);
                else if (!std::strcmp(key, "stick_deadzone_right")) s_deadzoneRight = Clamp(value, 0, 50);
                else if (!std::strcmp(key, "vibration")) s_vibration = value != 0;
                else if (!std::strcmp(key, "god_mode")) s_godMode = value != 0;
                else if (!std::strcmp(key, "infinite_ammo")) s_infiniteAmmo = value != 0;
                else if (!std::strcmp(key, "infinite_energy")) s_infiniteEnergy = value != 0;
                else if (!std::strcmp(key, "infinite_gauge")) s_infiniteGauge = value != 0;
                else if (!std::strcmp(key, "infinite_sp")) s_infiniteGauge = value != 0;   // DWG3: the SP gauge
                else if (!std::strcmp(key, "one_hit_kills")) s_oneHitKills = value != 0;
                else if (!std::strcmp(key, "infinite_tequila")) s_infiniteTequila = value != 0;
                else if (!std::strcmp(key, "fast_bombs")) s_fastBombs = value != 0;
#if GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3
                else if (!std::strcmp(key, "field_of_view")) s_cameraFov = Clamp(value, kMinCameraFov, kMaxCameraFov);
#else
                else if (!std::strcmp(key, "camera_fov")) s_cameraFov = Clamp(value, kMinCameraFov, kMaxCameraFov);
#endif
                else if (!std::strcmp(key, "effects_30fps")) s_effects30 = value != 0;
                else if (!std::strcmp(key, "gpu_wait")) s_gpuWait = value != 0;
                else if (!std::strcmp(key, "rov")) s_rov = value != 0;
                else if (!std::strcmp(key, "adaptive_watch")) s_adaptiveWatch = value != 0;
                else if (!std::strcmp(key, "refresh_gpu_memory")) s_refreshGpuMemory = value != 0;
                else if (!std::strcmp(key, "sharpness")) s_sharpness = Clamp(value, 0, 100);
                else if (!std::strcmp(key, "fullscreen")) s_fullscreen = value != 0;
                else if (!std::strcmp(key, "show_fps")) s_showFps = value != 0;
                else if (!std::strcmp(key, "fps60")) s_fps = value ? 60 : 30;   // earlier versions
            }
            if (controls < keybinds::kControlsVersion)
            {
                std::lock_guard lock(s_keyLock);
                for (int i = 0; i < keybinds::kActionCount; i++)
                    if (s_keyBind[i] == keybinds::kOldKeys[i])
                        s_keyBind[i] = keybinds::kActions[i].fallback;
                for (int i = 0; i < 5; i++)
                    if (s_mouseBind[i] == keybinds::kOldMouse[i])
                        s_mouseBind[i] = keybinds::kMouseButtons[i].fallback;
                s_keyVersion++;
                Log("Options: the new default keys replace the old defaults");
            }
            std::fclose(f);
        }
#if !GAME_WET
        // Settings that only do something in WET (its game hooks, shaders and
        // textures): off, whatever an older dwg3.ini says. Direct / native
        // mouse look would take the mouse away from the right stick with no
        // hook to give it to.
        s_mouseDirect = false;
#if !(GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2)
        s_mouseNative = false;   // Dark Sector: ds_mouselook.cpp; Fracture: mouselook.cpp; Lost Planet 2: lp2_mouselook.cpp
#endif
        s_musicMode = 0;
#if !GAME_FR
        s_outfit = 0;
        s_hair = 0;
#endif
#if !(GAME_DS || GAME_FR)
        s_widescreen = false;
#endif
        s_hideBorders = false;
        s_filmGrain = 100;
        s_fov = 90;
        s_refreshGpuMemory = false;
        s_rov = false;
        s_gpuWait = false;
#endif
        if (const char* v = std::getenv("DWG3_FPS"))
            s_fps = Valid(std::atoi(v));
        if (const char* v = std::getenv("DWG3_RES_SCALE"))
            s_scale = Clamp(std::atoi(v), 1, 3);
        s_scaleRunning = s_scale;
        s_vsyncRunning = s_vsync != 0;
        renderer::SetResolutionScale(uint32_t(s_scale));
        if (const char* v = std::getenv("DWG3_GPU_WAIT"))
            s_gpuWait = std::atoi(v) != 0;
        if (const char* v = std::getenv("DWG3_ADAPTIVE_WATCH"))
            s_adaptiveWatch = std::atoi(v) != 0;
#if GAME_FNC || GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3
        // Fight Night, Fracture and every recomp since: always off, and not offered. Skipping
        // write traps on pages the game rewrites every frame left the GPU
        // drawing from stale copies now and then (Fight Night: flicker on the
        // fighters that the Xbox and other ports don't have).
        s_adaptiveWatch = false;
#endif
        SetAdaptiveWatch(s_adaptiveWatch != 0);
        Save();
        ApplyFps();
        Log("Options: %d FPS, rendering at %dx%d (resolution_scale %d), antialiasing %d, filter %d; saved in %s",
            s_fps.load(), 1280 * s_scale, 720 * s_scale, s_scale, s_aa.load(), s_filter.load(), kFile);
    }

    int Fps()
    {
        int o = s_fpsOverride.load(std::memory_order_relaxed);
        if (o)
            return o;
        if (s_inCutscene.load(std::memory_order_relaxed) && s_cutsceneFps.load(std::memory_order_relaxed))
            return 30;
        int f = s_fps.load(std::memory_order_relaxed);
#if GAME_DWG3
        return std::clamp(f, 30, 60);
#else
        return f ? f : MonitorHz();
#endif
    }
    int MonitorRefreshRate() { return MonitorHz(); }
    int ConfiguredFps() { return s_fps; }
    namespace { int CurrentFps() { return Fps(); } }
    int ScreenFilter() { return s_screenFilter.load(std::memory_order_relaxed); }
    int ScreenFilterStrength() { return s_screenFilterStrength.load(std::memory_order_relaxed); }
    void SetScreenFilter(int filter, int strength)
    {
        s_screenFilter = Clamp(filter, 0, 9);
        s_screenFilterStrength = Clamp(strength, 0, 100);
        Log("Options: screen filter %d at %d%%", s_screenFilter.load(), s_screenFilterStrength.load());
        Save();
    }
    bool VideoMode() { return GAME_JWSH || s_videoMode != 0; }   // Lost Planet 2: always (no option), as NeverDead
    bool CutsceneFps30() { return s_cutsceneFps != 0; }
    void SetCutsceneFps30(bool v)
    {
        s_cutsceneFps = v;
        ApplyFps();
        Save();
    }
    void SetInCutscene(bool v)
    {
        if (s_inCutscene.exchange(v) == v)
            return;
        ApplyFps();
        if (s_cutsceneFps.load())
            Log(v ? "Cutscene: 30 FPS until it ends" : "Cutscene over: back to %d FPS", Fps());
    }
    void SetVideoMode(bool v) { s_videoMode = v; Save(); }
    void SetFpsOverride(int fps)
    {
        s_fpsOverride = fps;
        ApplyFps();
    }
    void SetFps(int fps)
    {
        s_fps = Valid(fps);
        ApplyFps();
        if (s_fps.load())
            Log("Options: %d FPS", s_fps.load());
        else
            Log("Options: %d FPS (the monitor's refresh rate)", MonitorHz());
        Save();
    }
    void CycleFps()
    {
        int cur = s_fps, next = kRates[0];
        for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); i++)
            if (kRates[i] == cur)
                next = kRates[(i + 1) % (sizeof(kRates) / sizeof(kRates[0]))];
        SetFps(next);
    }

    int ResolutionScale() { return s_scale; }
    int RunningResolutionScale() { return s_scaleRunning; }
    void SetResolutionScale(int scale) { s_scale = Clamp(scale, 1, 3); Save(); }

    int Antialiasing() { return s_aa; }
    void SetAntialiasing(int v) { s_aa = Clamp(v, 0, 3); Save(); }
    int Filter() { return s_filter; }
    void SetFilter(int v) { s_filter = Clamp(v, 0, 3); Save(); }
    int FilmGrain() { return s_filmGrain; }
    bool AsyncShaders() { return s_asyncShaders != 0; }
    bool ShaderPreload() { return s_shaderPreload != 0; }
    void SetAsyncShaders(bool v) { s_asyncShaders = v; Save(); }
    bool ShaderCache() { return s_shaderCache != 0; }
    bool MouseAim() { return s_mouseAim.load(std::memory_order_relaxed) != 0; }
    void SetMouseAim(bool v) { s_mouseAim = v; Save(); }
    int MouseSensitivity() { return s_mouseSens.load(std::memory_order_relaxed); }
    void SetMouseSensitivity(int v) { s_mouseSens = Clamp(v, 1, 200); Save(); }
    bool MouseInvertY() { return s_mouseInvert.load(std::memory_order_relaxed) != 0; }
    void SetMouseInvertY(bool v) { s_mouseInvert = v; Save(); }
    bool MouseDirect() { return s_mouseDirect.load(std::memory_order_relaxed) != 0; }
    void SetMouseDirect(bool v) { s_mouseDirect = v; Save(); }
    bool MouseNative() { return s_mouseNative.load(std::memory_order_relaxed) != 0; }
    bool SkipIntro()
    {
        // The soak test's recordings and script expect the movies (DWG3_NO_SKIP_INTRO).
        static const bool forcedOff = std::getenv("DWG3_NO_SKIP_INTRO") != nullptr;
        return !forcedOff && s_skipIntro.load(std::memory_order_relaxed) != 0;
    }
    void SetSkipIntro(bool v) { s_skipIntro = v; Save(); }
    int OutfitColour() { return s_outfit.load(std::memory_order_relaxed); }
    void SetOutfitColour(int v) { s_outfit = Clamp(v, 0, GAME_FR ? 8 : 7); Save(); }
    int SkinColour() { return s_skin.load(std::memory_order_relaxed); }
    void SetSkinColour(int v) { s_skin = Clamp(v, 0, 11); Save(); }
    int HairColour() { return s_hair.load(std::memory_order_relaxed); }
    void SetHairColour(int v) { s_hair = Clamp(v, 0, 8); Save(); }
    int MusicMode() { return s_musicMode.load(std::memory_order_relaxed); }
    void SetMusicMode(int v) { s_musicMode = Clamp(v, 0, 2); Save(); }
    int MusicVolume() { return s_musicVolume.load(std::memory_order_relaxed); }
    void SetMusicVolume(int v) { s_musicVolume = Clamp(v, 0, 100); Save(); }
    bool MusicShuffle() { return s_musicShuffle.load(std::memory_order_relaxed) != 0; }
    void SetMusicShuffle(bool v) { s_musicShuffle = v; Save(); }
    std::string MusicFolder()
    {
        std::lock_guard lock(s_monitorLock);
        return s_musicFolder;
    }
    void SetMusicFolder(const std::string& v)
    {
        {
            std::lock_guard lock(s_monitorLock);
            s_musicFolder = v;
        }
        Save();
    }
    static std::atomic<int>& CheatOf(int player, int cheat)
    {
        if (cheat == kCheatBoost)
            return player ? s_boost2 : s_boost;
        return cheat == kCheatGod ? (player ? s_godMode2 : s_godMode) : (player ? s_infiniteSp2 : s_infiniteGauge);
    }
    bool PlayerCheat(int player, int cheat) { return CheatOf(player, cheat).load(std::memory_order_relaxed) != 0; }
    void SetPlayerCheat(int player, int cheat, bool v) { CheatOf(player, cheat) = v; Save(); }
    bool SplitScreen() { return s_splitScreen.load(std::memory_order_relaxed) != 0; }
    void SetSplitScreen(bool v) { s_splitScreen = v; Save(); }
    int MenuColours() { return factions::Current(); }
    void SetMenuColours(int v) { factions::Set(v); Save(); }
    int Voices() { return s_voices.load(std::memory_order_relaxed); }
    void SetVoices(int v) { s_voices = Clamp(v, 0, 2); Save(); }
    bool HdMap() { return s_hdMap.load(std::memory_order_relaxed) != 0; }
    void SetHdMap(bool v) { s_hdMap = v; Save(); }
    bool AnisotropicFiltering() { return s_aniso.load(std::memory_order_relaxed) != 0; }
    void SetAnisotropicFiltering(bool v) { s_aniso = v; Save(); }
    bool SaveBackups() { return s_autoBackup.load(std::memory_order_relaxed) != 0; }
    void SetSaveBackups(bool v) { s_autoBackup = v; Save(); }
    void SetMouseNative(bool v) { s_mouseNative = v; Save(); }
    std::string KeyBinding(int action)
    {
        if (action < 0 || action >= keybinds::kActionCount)
            return {};
        std::lock_guard lock(s_keyLock);
        return s_keyBind[action];
    }
    void SetKeyBinding(int action, const std::string& keys)
    {
        if (action < 0 || action >= keybinds::kActionCount)
            return;
        {
            std::lock_guard lock(s_keyLock);
            s_keyBind[action] = Upper(keys);
        }
        s_keyVersion++;
        Save();
    }
    int KeyBindingsVersion() { return s_keyVersion.load(std::memory_order_relaxed); }
    std::string MouseBinding(int button) { return button >= 0 && button < 5 ? s_mouseBind[button] : std::string(); }
    void SetMouseBinding(int button, const std::string& pad)
    {
        if (button < 0 || button >= 5)
            return;
        s_mouseBind[button] = pad.empty() ? "NONE" : pad;
        Save();
    }
    void SetFilmGrain(int v) { s_filmGrain = Clamp(v, 0, 100); Save(); }
    int Brightness() { return s_brightness.load(std::memory_order_relaxed); }
    int Contrast() { return s_contrast.load(std::memory_order_relaxed); }
    int Gamma() { return s_gamma.load(std::memory_order_relaxed); }
    int Saturation() { return s_saturation.load(std::memory_order_relaxed); }
    void SetColour(int brightness, int contrast, int gamma, int saturation)
    {
        s_brightness = Clamp(brightness, -50, 50);
        s_contrast = Clamp(contrast, 50, 150);
        s_gamma = Clamp(gamma, 50, 150);
        s_saturation = Clamp(saturation, 0, 200);
        Save();
    }
    int Fov() { return s_fov.load(std::memory_order_relaxed); }
    bool Widescreen() { return s_widescreen.load(std::memory_order_relaxed) != 0; }
    void SetWidescreen(bool v) { s_widescreen = v; Save(); }
    bool WidescreenHud() { return s_widescreenHud.load(std::memory_order_relaxed) != 0; }
    void SetWidescreenHud(bool v) { s_widescreenHud = v; Save(); }
    bool HideBorders() { return s_hideBorders.load(std::memory_order_relaxed) != 0; }
    bool Vsync() { return s_vsync.load(std::memory_order_relaxed) != 0; }
    bool UnevenPacing() { return s_vsyncRunning && PacedFps() <= 0; }
    float PacedFps() { return s_pacedFps.load(std::memory_order_relaxed); }
    int ButtonPrompts() { return s_buttonPrompts.load(std::memory_order_relaxed); }
    void SetButtonPrompts(int v) { s_buttonPrompts = Clamp(v, 0, 3); Save(); }
    void SetVsync(bool v) { s_vsync = v; Save(); }
    void SetHideBorders(bool v) { s_hideBorders = v; Save(); }
    int Language()
    {
        int v = s_language.load(std::memory_order_relaxed);
        if (v)
            return v;
        // Automatic: the Windows display language, when the game has it.
        int windows = os::UserLanguageId();   // primary language id (LANG_*)
        switch (windows)
        {
        case 0x07: return 3;   // German
        case 0x0C: return 4;   // French
        case 0x0A: return 5;   // Spanish
        case 0x10: return 6;   // Italian
        default: return 1;     // English
        }
    }
    int LanguageSetting() { return s_language.load(std::memory_order_relaxed); }
    void SetLanguage(int v) { s_language = (v == 1 || (v >= 3 && v <= 6)) ? v : 0; Save(); }
    bool MotionBlur() { return s_motionBlur.load(std::memory_order_relaxed) != 0; }
    void SetMotionBlur(bool v) { s_motionBlur = v; Save(); }
    bool DepthOfField() { return s_depthOfField.load(std::memory_order_relaxed) != 0; }
    void SetDepthOfField(bool v) { s_depthOfField = v; Save(); }
    bool CameraShake() { return s_cameraShake.load(std::memory_order_relaxed) != 0; }
    void SetCameraShake(bool v) { s_cameraShake = v; Save(); }
    void SetFov(int v) { s_fov = Clamp(v, 60, 130); Save(); }
    int Sharpness() { return s_sharpness; }
    void SetSharpness(int v) { s_sharpness = Clamp(v, 0, 100); Save(); }
    std::string Monitor()
    {
        std::lock_guard lock(s_monitorLock);
        return s_monitor;
    }
    bool Fullscreen() { return s_fullscreen; }
    void SetFullscreen(bool v) { s_fullscreen = v; Save(); }
    bool AchievementPopups() { return s_achievementPopups.load() != 0; }
    void SetAchievementPopups(bool v) { s_achievementPopups = v; Save(); }
    int StickDeadzoneLeft() { return s_deadzoneLeft.load(std::memory_order_relaxed); }
    int StickDeadzoneRight() { return s_deadzoneRight.load(std::memory_order_relaxed); }
    void SetStickDeadzoneLeft(int v) { s_deadzoneLeft = Clamp(v, 0, 50); Save(); }
    void SetStickDeadzoneRight(int v) { s_deadzoneRight = Clamp(v, 0, 50); Save(); }
    bool Vibration() { return s_vibration.load(std::memory_order_relaxed) != 0; }
    void SetVibration(bool v) { s_vibration = v; Save(); }
    bool GodMode() { return s_godMode.load(std::memory_order_relaxed) != 0; }
    void SetGodMode(bool v) { s_godMode = v; Save(); }
    bool InfiniteAmmo() { return s_infiniteAmmo.load(std::memory_order_relaxed) != 0; }
    void SetInfiniteAmmo(bool v) { s_infiniteAmmo = v; Save(); }
    bool InfiniteEnergy() { return s_infiniteEnergy.load(std::memory_order_relaxed) != 0; }
    void SetInfiniteEnergy(bool v) { s_infiniteEnergy = v; Save(); }
    bool InfiniteGauge() { return s_infiniteGauge.load(std::memory_order_relaxed) != 0; }
    void SetInfiniteGauge(bool v) { s_infiniteGauge = v; Save(); }
    bool OneHitKills() { return s_oneHitKills.load(std::memory_order_relaxed) != 0; }
    void SetOneHitKills(bool v) { s_oneHitKills = v; Save(); }
    bool InfiniteTequila() { return s_infiniteTequila.load(std::memory_order_relaxed) != 0; }
    void SetInfiniteTequila(bool v) { s_infiniteTequila = v; Save(); }
    bool FastBombs() { return s_fastBombs.load(std::memory_order_relaxed) != 0; }
    void SetFastBombs(bool v) { s_fastBombs = v; Save(); }
    bool Effects30() { return s_effects30.load(std::memory_order_relaxed) != 0; }
    void SetEffects30(bool v) { s_effects30 = v; Save(); }
    int CameraFov() { return s_cameraFov.load(std::memory_order_relaxed); }
    void SetCameraFov(int v) { s_cameraFov = Clamp(v, kMinCameraFov, kMaxCameraFov); Log("Options: field of view %d", s_cameraFov.load()); Save(); }
    bool GpuWait() { return s_gpuWait.load(std::memory_order_relaxed) != 0; }
    void SetGpuWait(bool v) { s_gpuWait = v; Save(); }
    bool Rov() { return s_rov.load(std::memory_order_relaxed) != 0; }
    void SetRov(bool v) { s_rov = v; Save(); }
    bool AdaptiveWatch() { return s_adaptiveWatch; }
    bool RefreshGpuMemory() { return s_refreshGpuMemory; }
    void SetRefreshGpuMemory(bool v) { s_refreshGpuMemory = v; Save(); }
    void SetAdaptiveWatchOption(bool v) { s_adaptiveWatch = v; SetAdaptiveWatch(v); Save(); }
    bool ShowFps() { return s_showFps; }
    void SetShowFps(bool v) { s_showFps = v; Save(); }
}

// Midasm hook (config/DWG3_config.toml): the present interval D3D's Present has
// just chosen, in vblanks per frame. The game runs at 2 (30 FPS).
void FrPresentIntervalHook(PPCRegister& r11)
{
    if (r11.u32 == 2 && dwg3::options::Fps() > 30)
        r11.u64 = 1;
}

// Effect switches (config/DWG3_config.toml, after the original instruction).
// Motion blur: the patch loads the strength from a field that is zero instead.
void FrMotionBlurHook(PPCRegister& r9, PPCRegister& f31)
{
    if (!dwg3::options::MotionBlur())
    {
        uint8_t* base = dwg3::g_mem.base;
        uint32_t bits = PPC_LOAD_U32(r9.u32 + 10912);
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        f31.f64 = double(value);
    }
}

void FrDepthOfFieldHook(PPCRegister& r11)
{
    if (!dwg3::options::DepthOfField())
        r11.u64 = 0;
}

void FrCameraShakeHook(PPCRegister& r3, PPCRegister& r10)
{
    if (!dwg3::options::CameraShake())
    {
        uint8_t* base = dwg3::g_mem.base;
        PPC_STORE_U8(r3.u32 + 21, r10.u8);
    }
}

void FrFilmShakeHook(PPCRegister& r10)
{
    if (!dwg3::options::CameraShake())
        r10.u64 = 0;
}

// The game world's per-frame update (A2M world, f1 = time step in seconds; it
// stores it at +196 for everything else). The game steps 1/30 s every frame, so
// at higher frame rates everything sped up: the step becomes 1/fps.
#if GAME_WET
extern "C" void __imp__sub_82C32BF8(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_828D5AE0(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82C32BF8)
{
    // GameStateUtil::IsCutsceneActive (sub_828D5AE0): the top game state is
    // GSCutscene. Real-time cutscenes are timed for 30 FPS: their speech
    // drifts out of sync at higher frame rates, so they run at 30 (as videos do).
    if (dwg3::options::CutsceneFps30())
    {
        PPCContext saved = ctx;
        __imp__sub_828D5AE0(ctx, base);
        bool active = ctx.r3.u32 != 0;
        ctx = saved;
        dwg3::options::SetInCutscene(active);
    }
    static uint64_t calls = 0;
    static int lastHalved = -1;
    // Photo mode (F5): starts / stops here on the game thread and freezes time.
    if (double step = dwg3::photo::GameTick(ctx, base, ctx.f1.f64); dwg3::photo::Active())
    {
        ctx.f1.f64 = step;
        __imp__sub_82C32BF8(ctx, base);
        return;
    }
    double dt = ctx.f1.f64;
    int fps = dwg3::options::Fps();
    bool scale = fps > 30 && dt > 1.0 / 30.0 - 1e-4 && dt < 1.0 / 30.0 + 1e-4;
    if (scale)
        ctx.f1.f64 = 1.0 / fps;
    // Diagnostics: the first steps, every change, and one a minute.
    int state = scale ? fps : 30;
    if (calls++ < 3 || state != lastHalved || calls % 3600 == 0)
        dwg3::Log("World update: step %.6f s%s", ctx.f1.f64, scale ? " (scaled for the frame rate option)" : "");
    lastHalved = state;
    __imp__sub_82C32BF8(ctx, base);
}
#endif
