#include "game.h"
#include "cheats.h"
#include "input.h"
#include "textentry.h"
#include "log.h"
#include "memory.h"
#include "gpu/renderer.h"
#include "profiler.h"
#include "options.h"
#include "stick.h"
#include "camscan.h"
#include "keybinds.h"
#include "photo.h"
#include "music.h"

#include <atomic>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#endif
#if DWG3_HAVE_SDL
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <thread>
#endif

// Controllers: with SDL2 (Windows builds), any pad SDL knows - PlayStation 4/5,
// Xbox, Switch Pro and others - through one input thread that owns SDL, with
// hot-plugging and rumble; pads take guest users 0-3 in the order they connect.
// Without SDL, or if it fails to start, XInput pads (Xbox-compatible only).
//
// Pad 0 is the union of: the first controller, the keyboard
// (Windows, keybinds.h and dwg3.ini key_*) and DWG3_AUTOPRESS (any platform), so the game can be
// driven with no controller attached and in automated test runs.
//
// DWG3_AUTOPRESS: a script of steps, run in turn from DWG3_AUTOPRESS_DELAY seconds
// after launch (default 50, i.e. after the intro videos), repeated forever
// unless it ends with EXIT. Steps, separated by commas:
//   A, START, ...       tap the button (held 0.2 s; the step takes 2 s); A+B taps both
//   TAP:DOWN:0.3        a quick tap (0.08 s), the next step 0.3 s after it
//   WAIT:5              nothing for 5 s
//   HOLD:RT:3           hold a button (or LT / RT) for 3 s
//   MOVE:UP:3           left stick UP / DOWN / LEFT / RIGHT for 3 s
//   LOOK:LEFT:1         right stick likewise
//   MENU                open or close the F1 menu
//   FPS:n               change the frame rate option (0 = match the monitor)
//   FOV:n               change the field of view (degrees)
//   PROMPTS:n           change the button prompts option (0-3)
//   CHEATS:n            god mode 1 + infinite ammo 2 + thermal energy 4 + Battle Gauge 8
//   HURT:n SPEND:n GAUGE:n   take life, thermal energy or Battle Gauge (lp2_cheats.cpp)
//   MOUSE:x:y           move the mouse by that many counts (native mouse look only)
//   KEYBOARD            open the text entry screen (XamShowKeyboardUI's) as a test
//   EXIT                quit cleanly (logs "Autopress: script finished")
// tools/soak_test.py uses this to play through the menus and the first level.
//
// DWG3_RECORD_INPUT=<file> records controller 0 (pads, keyboard and mouse, as the
// game sees them) to a file; DWG3_REPLAY=<file> plays such a recording back, at
// the same times after launch (tools/soak_test.py --record).

// DWG3_AUTOPRESS MOUSE steps, for TakeLookDelta.
static std::atomic<int> s_testMouseX{ 0 }, s_testMouseY{ 0 };

namespace dwg3
{
    void RequestMemoryDump();   // memdump.cpp
#if GAME_DWG3
    namespace fps { extern std::atomic<int> g_slowMs; }   // dwg3_fps.cpp
#endif
    namespace
    {
        constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008,
                           kStart = 0x0010, kBack = 0x0020, kLThumb = 0x0040, kRThumb = 0x0080,
                           kLB = 0x0100, kRB = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000;

        struct NamedButton { const char* name; uint16_t bit; };
        constexpr NamedButton kNames[] = {
            { "UP", kUp }, { "DOWN", kDown }, { "LEFT", kLeft }, { "RIGHT", kRight },
            { "START", kStart }, { "BACK", kBack }, { "LTHUMB", kLThumb }, { "RTHUMB", kRThumb },
            { "LB", kLB }, { "RB", kRB }, { "A", kA }, { "B", kB }, { "X", kX }, { "Y", kY },
        };

        const auto s_start = std::chrono::steady_clock::now();

        struct AutoPress
        {
            enum class Kind { Prompts, Mouse, Tap, QuickTap, Wait, Hold, Move, Look, Menu, TexDump, MemDump, Shot, Slow, Keyboard, Fps, Fov, Cheats, Hurt, Spend, Gauge, Exit };
            struct Step { Kind kind; uint16_t bits; int trigger; int dx, dy; double seconds; int mouseX = 0, mouseY = 0; };
            std::vector<Step> steps;
            double delay = 50.0, total = 0;
            bool once = false;

            // A button, LT / RT, or several at once: "LTHUMB+RTHUMB".
            static bool Button(const std::string& name, uint16_t& bits, int& trigger)
            {
                bits = 0;
                trigger = 0;
                size_t p = 0;
                while (p <= name.size())
                {
                    size_t e = name.find('+', p);
                    if (e == std::string::npos) e = name.size();
                    std::string one = name.substr(p, e - p);
                    p = e + 1;
                    bool found = false;
                    if (one == "LT") trigger |= 1, found = true;
                    if (one == "RT") trigger |= 2, found = true;
                    for (auto& n : kNames)
                        if (one == n.name)
                            bits |= n.bit, found = true;
                    if (!found)
                        return false;
                }
                return bits || trigger;
            }

            static bool Direction(const std::string& name, int& dx, int& dy)
            {
                dx = name == "LEFT" ? -1 : name == "RIGHT" ? 1 : 0;
                dy = name == "DOWN" ? -1 : name == "UP" ? 1 : 0;
                return dx || dy;
            }

            AutoPress()
            {
                const char* env = std::getenv("DWG3_AUTOPRESS");
                if (!env || !*env)
                    return;
                if (const char* d = std::getenv("DWG3_AUTOPRESS_DELAY"))
                    delay = std::atof(d);
                std::string s(env);
                for (auto& c : s) c = char(std::toupper((unsigned char)c));
                size_t p = 0;
                while (p <= s.size())
                {
                    size_t e = s.find(',', p);
                    if (e == std::string::npos) e = s.size();
                    std::string tok = s.substr(p, e - p);
                    p = e + 1;
                    tok.erase(std::remove(tok.begin(), tok.end(), ' '), tok.end());
                    if (tok.empty())
                        continue;
                    std::vector<std::string> part;
                    for (size_t q = 0;;)
                    {
                        size_t c = tok.find(':', q);
                        part.push_back(tok.substr(q, c == std::string::npos ? std::string::npos : c - q));
                        if (c == std::string::npos) break;
                        q = c + 1;
                    }
                    Step step{ Kind::Tap, 0, 0, 0, 0, 2.0 };
                    bool ok = false;
                    if (part[0] == "EXIT")
                        step.kind = Kind::Exit, step.seconds = 0, ok = true;
                    else if (part[0] == "MENU")
                        step.kind = Kind::Menu, ok = true;
                    else if (part[0] == "SHOT")   // the window, menus included, to screenshots\\window_<n>.png
                        step.kind = Kind::Shot, ok = true;
                    else if (part[0] == "MEMDUMP")   // the game's memory to frames\memdump_<n>.bin (as F3)
                        step.kind = Kind::MemDump, ok = true;
                    else if (part[0] == "TEXDUMP")   // this frame's textures to texdump\ (as Ctrl+F9)
                        step.kind = Kind::TexDump, ok = true;
                    else if (part[0] == "SLOW" && part.size() == 2)   // DWG3: every frame n ms longer
                        step.kind = Kind::Slow, step.trigger = std::atoi(part[1].c_str()), ok = true;
                    else if (part[0] == "FPS" && part.size() == 2)
                        step.kind = Kind::Fps, step.trigger = std::atoi(part[1].c_str()), ok = true;
                    else if (part[0] == "FOV" && part.size() == 2)
                        step.kind = Kind::Fov, step.trigger = std::atoi(part[1].c_str()), ok = true;
                    else if (part[0] == "PROMPTS" && part.size() == 2)
                        step.kind = Kind::Prompts, step.trigger = std::atoi(part[1].c_str()), ok = true;
#if GAME_LP2
                    else if (part.size() == 2 && (part[0] == "CHEATS" || part[0] == "HURT" || part[0] == "SPEND" || part[0] == "GAUGE"))
                        step.kind = part[0] == "CHEATS" ? Kind::Cheats : part[0] == "HURT" ? Kind::Hurt : part[0] == "SPEND" ? Kind::Spend : Kind::Gauge,
                        step.trigger = std::atoi(part[1].c_str()), ok = true;
#endif
                    else if (part[0] == "MOUSE" && part.size() == 3)
                        step.kind = Kind::Mouse, step.mouseX = std::atoi(part[1].c_str()),
                        step.mouseY = std::atoi(part[2].c_str()), ok = true;
                    else if (part[0] == "KEYBOARD")
                        step.kind = Kind::Keyboard, ok = true;
                    else if (part[0] == "WAIT" && part.size() == 2)
                        step.kind = Kind::Wait, step.seconds = std::atof(part[1].c_str()), ok = true;
                    else if (part[0] == "TAP" && part.size() == 3)
                    {
                        step.kind = Kind::QuickTap;
                        step.seconds = std::atof(part[2].c_str());
                        ok = Button(part[1], step.bits, step.trigger);
                    }
                    else if (part[0] == "HOLD" && part.size() == 3)
                    {
                        step.kind = Kind::Hold;
                        step.seconds = std::atof(part[2].c_str());
                        ok = Button(part[1], step.bits, step.trigger);
                    }
                    else if ((part[0] == "MOVE" || part[0] == "LOOK") && part.size() == 3)
                    {
                        step.kind = part[0] == "MOVE" ? Kind::Move : Kind::Look;
                        step.seconds = std::atof(part[2].c_str());
                        ok = Direction(part[1], step.dx, step.dy);
                    }
                    else if (part.size() == 1)
                        ok = Button(part[0], step.bits, step.trigger);
                    if (!ok)
                    {
                        Log("Input: DWG3_AUTOPRESS step \"%s\" not understood; skipped", tok.c_str());
                        continue;
                    }
                    if (step.kind == Kind::Exit)
                        once = true;
                    total += step.seconds;
                    steps.push_back(step);
                }
                Log("Input: DWG3_AUTOPRESS with %zu steps (%.0f s), starting after %.0f s%s", steps.size(), total, delay,
                    once ? ", then exiting" : "");
            }

            // What the script holds now; false when it isn't running.
            bool Now(uint16_t& bits, uint8_t& lt, uint8_t& rt, int16_t& lx, int16_t& ly, int16_t& rx, int16_t& ry) const
            {
                if (steps.empty())
                    return false;
                double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count() - delay;
                if (t < 0 || total <= 0)
                    return false;
                if (!once)
                    t = std::fmod(t, total);
                static size_t s_logged = SIZE_MAX;
                for (size_t i = 0; i < steps.size(); i++)
                {
                    const Step& st = steps[i];
                    if (st.kind == Kind::Exit && t >= 0)
                    {
                        Log("Autopress: script finished");
                        LogFlush();
                        renderer_host::ExitProcess();
                    }
                    if (t >= st.seconds)
                    {
                        t -= st.seconds;
                        continue;
                    }
                    if (s_logged != i)
                    {
                        s_logged = i;
                        Log("Autopress: step %zu of %zu", i + 1, steps.size());
                        if (st.kind == Kind::Menu)
                            renderer::ToggleOverlay();
#if GAME_DWG3
                        if (st.kind == Kind::Slow)
                            fps::g_slowMs = st.trigger;
#endif
                        if (st.kind == Kind::Shot)
                            renderer::SaveWindowPicture();
                        if (st.kind == Kind::MemDump)
                        {
                            Log("Autopress: memory dump at the next frame");
                            RequestMemoryDump();
                        }
                        if (st.kind == Kind::TexDump)
                        {
                            Log("Autopress: saving this frame's textures to texdump");
                            renderer::RequestTextureDump();
                        }
                        if (st.kind == Kind::Fps)
                            options::SetFps(st.trigger);
                        if (st.kind == Kind::Fov)
                            options::SetCameraFov(st.trigger);
#if GAME_LP2
                        if (st.kind == Kind::Cheats)
                        {
                            options::SetGodMode(st.trigger & 1);
                            options::SetInfiniteAmmo(st.trigger & 2);
                            options::SetInfiniteEnergy(st.trigger & 4);
                            options::SetInfiniteGauge(st.trigger & 8);
                        }
                        if (st.kind == Kind::Hurt)
                            cheats::TestHurt(st.trigger);
                        if (st.kind == Kind::Spend)
                            cheats::TestSpend(st.trigger);
                        if (st.kind == Kind::Gauge)
                            cheats::TestGauge(st.trigger);
#endif
                        if (st.kind == Kind::Mouse)
                        {
                            s_testMouseX += st.mouseX;
                            s_testMouseY += st.mouseY;
                        }
                        if (st.kind == Kind::Prompts)
                            options::SetButtonPrompts(st.trigger);
                        if (st.kind == Kind::Keyboard)
                        {
                            textentry::Request r;
                            r.id = 1;
                            r.title = u"My page";
                            r.description = u"Test of the text entry screen.";
                            r.maxLength = 8;
                            r.done = [](bool done, const std::u16string& text) {
                                Log("Autopress: text entry %s: \"%s\"", done ? "done" : "cancelled", std::string(text.begin(), text.end()).c_str());
                            };
                            textentry::Open(std::move(r));
                        }
                    }
                    bool down = st.kind == Kind::Hold || (st.kind == Kind::Tap && t < 0.2) || (st.kind == Kind::QuickTap && t < 0.08);
                    if (down)
                    {
                        bits |= st.bits;
                        if (st.trigger & 1) lt = 255;
                        if (st.trigger & 2) rt = 255;
                    }
                    if (st.kind == Kind::Move)
                        lx = int16_t(st.dx * 32767), ly = int16_t(st.dy * 32767);
                    if (st.kind == Kind::Look)
                        rx = int16_t(st.dx * 20000), ry = int16_t(st.dy * 20000);
                    return true;
                }
                return false;
            }
        };
        const AutoPress& Auto() { static AutoPress a; return a; }
        std::atomic<bool> s_scriptRunning{ false };
        std::atomic<uint16_t> s_scriptButtons{ 0 };   // what the script holds now
        std::atomic<int16_t> s_scriptLx{ 0 }, s_scriptLy{ 0 };

        // ---- Recording and replay (DWG3_RECORD_INPUT / DWG3_REPLAY) ----
        // One line per change: seconds since launch, buttons (hex), LT, RT, LX, LY, RX, RY.
        struct InputEvent { double t; uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };

        double SinceStart()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count();
        }

        struct Recorder
        {
            std::FILE* file = nullptr;
            InputEvent last{};
            std::mutex lock;
            Recorder()
            {
                const char* path = std::getenv("DWG3_RECORD_INPUT");
                if (!path || !*path)
                    return;
                file = std::fopen(path, "w");
                Log(file ? "Input: recording controller 0 to %s" : "Input: can't write the recording %s", path);
                if (file)
                    std::fprintf(file, "# FR input recording: seconds buttons lt rt lx ly rx ry\n");
            }
            // Sticks are rounded so a resting stick's noise isn't recorded.
            static int16_t Round(int16_t v)
            {
                int r = (int(v) + (v >= 0 ? 1024 : -1024)) / 2048 * 2048;
                return int16_t(std::clamp(r, -32768, 32767));
            }
            void Note(const HostPadState& s)
            {
                if (!file)
                    return;
                InputEvent e{ SinceStart(), s.buttons, s.leftTrigger, s.rightTrigger,
                              Round(s.lx), Round(s.ly), Round(s.rx), Round(s.ry) };
                std::lock_guard g(lock);
                if (e.buttons == last.buttons && e.lt == last.lt && e.rt == last.rt && e.lx == last.lx &&
                    e.ly == last.ly && e.rx == last.rx && e.ry == last.ry)
                    return;
                last = e;
                std::fprintf(file, "%.3f %04X %u %u %d %d %d %d\n", e.t, e.buttons, e.lt, e.rt, e.lx, e.ly, e.rx, e.ry);
                std::fflush(file);
            }
        };
        Recorder& Recording() { static Recorder r; return r; }

        struct Replay
        {
            std::vector<InputEvent> events;
            Replay()
            {
                const char* path = std::getenv("DWG3_REPLAY");
                if (!path || !*path)
                    return;
                if (std::FILE* f = std::fopen(path, "r"))
                {
                    char line[160];
                    while (std::fgets(line, sizeof(line), f))
                    {
                        InputEvent e{};
                        unsigned b, lt, rt;
                        int lx, ly, rx, ry;
                        if (line[0] == '#' ||
                            std::sscanf(line, "%lf %x %u %u %d %d %d %d", &e.t, &b, &lt, &rt, &lx, &ly, &rx, &ry) != 8)
                            continue;
                        e.buttons = uint16_t(b), e.lt = uint8_t(lt), e.rt = uint8_t(rt);
                        e.lx = int16_t(lx), e.ly = int16_t(ly), e.rx = int16_t(rx), e.ry = int16_t(ry);
                        events.push_back(e);
                    }
                    std::fclose(f);
                }
                Log("Input: replaying %zu input changes from %s (%.0f s)", events.size(), path,
                    events.empty() ? 0.0 : events.back().t);
            }
            // The recorded state now; after the end, waits 10 s and exits cleanly.
            void Now(uint16_t& bits, uint8_t& lt, uint8_t& rt, int16_t& lx, int16_t& ly, int16_t& rx, int16_t& ry) const
            {
                if (events.empty())
                    return;
                double t = SinceStart();
                // DWG3_REPLAY_STAY=1: at the end, control goes back to the player
                // (a recording that gets you somewhere, e.g. a fight to test).
                static const bool stay = [] {
                    const char* v = std::getenv("DWG3_REPLAY_STAY");
                    return v && v[0] == '1';
                }();
                if (stay && t > events.back().t + 0.5)
                {
                    static bool said = false;
                    if (!said)
                    {
                        said = true;
                        Log("Input: end of the recording; the controls are yours");
                    }
                    return;
                }
                if (t > events.back().t + 10)
                {
                    Log("Autopress: script finished (end of the recording)");
                    LogFlush();
                    renderer_host::ExitProcess();
                }
                auto it = std::upper_bound(events.begin(), events.end(), t,
                                           [](double v, const InputEvent& e) { return v < e.t; });
                if (it == events.begin())
                    return;
                const InputEvent& e = *(it - 1);
                bits |= e.buttons;
                lt = std::max(lt, e.lt), rt = std::max(rt, e.rt);
                lx = e.lx, ly = e.ly, rx = e.rx, ry = e.ry;
            }
        };
        const Replay& Replaying() { static Replay r; return r; }

#ifdef _WIN32
        // keybinds::kActions order: 4 move directions, then these buttons
        // (0 = a trigger: lt, rt).
        constexpr uint16_t kActionBits[keybinds::kActionCount] = {
            0, 0, 0, 0, kA, kB, kX, kY, kLB, kRB, 0, 0, kLThumb, kRThumb, kStart, kBack, kUp, kDown, kLeft, kRight,
        };
        enum { kMoveUp, kMoveDown, kMoveLeft, kMoveRight, kTriggerL = 10, kTriggerR = 11 };

        // Parsed bindings, rebuilt when dwg3.ini / the overlay changes one.
        std::vector<int> s_keys[keybinds::kActionCount];
        int s_keysVersion = -1;

        bool ActionHeld(int action)
        {
            for (int vk : s_keys[action])
                if (GetAsyncKeyState(vk) & 0x8000)
                    return true;
            return false;
        }

        // The keyboard only counts while this process's console (or, later, window)
        // is in the foreground, so typing elsewhere doesn't drive the game.
        bool OurWindowFocused()
        {
            HWND fg = GetForegroundWindow();
            if (!fg)
                return false;
            // (The console counts only before the game window opens: with the game
            // started from a command prompt, switching to it no longer drives the game.)
            if (fg == GetConsoleWindow())
                return !renderer::Running();
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            return pid == GetCurrentProcessId();
        }

        // ---- Mouse aim: mouse movement drives the right stick ----
        // While the game window is in front (and the F1 overlay closed) the cursor
        // is hidden, kept in the window and re-centred after every read; the
        // movement since the last read, as a speed, becomes a stick deflection.
        struct MouseState
        {
            bool captured = false;
            POINT center{};
            double accX = 0, accY = 0;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
            double stickX = 0, stickY = 0;
            double directX = 0, directY = 0;   // pixels not yet taken by the pad hook (direct aim)
            double lookX = 0, lookY = 0;       // pixels not yet taken by the camera hook (mouselook.cpp)
            std::chrono::steady_clock::time_point lastLook{};   // the camera hook's last call
        };
        MouseState s_mouse;
        std::mutex s_mouseLock;

        uint16_t BindingBits(const std::string& name, uint8_t& lt, uint8_t& rt)
        {
            if (name == "LT") { lt = 255; return 0; }
            if (name == "RT") { rt = 255; return 0; }
            for (auto& n : kNames)
                if (name == n.name)
                    return n.bit;
            return 0;
        }

        void ReleaseMouse()
        {
            if (!s_mouse.captured)
                return;
            ClipCursor(nullptr);
            renderer::SetCursorHidden(false);
            s_mouse.captured = false;
            s_mouse.stickX = s_mouse.stickY = 0;
            s_mouse.directX = s_mouse.directY = 0;
            s_mouse.lookX = s_mouse.lookY = 0;
        }

        // The third-person camera takes the mouse itself (mouselook.cpp) while its
        // hook keeps asking; elsewhere the mouse goes to the right stick.
        bool NativeLookActive()
        {
            return options::MouseAim() && options::MouseNative() &&
                   std::chrono::steady_clock::now() - s_mouse.lastLook < std::chrono::milliseconds(300);
        }

        void AddMouseButtons(uint16_t& buttons, uint8_t& lt, uint8_t& rt)
        {
            static constexpr int kButtons[5] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
            for (int i = 0; i < 5; i++)
                if (GetAsyncKeyState(kButtons[i]) & 0x8000)
                    buttons |= BindingBits(options::MouseBinding(i), lt, rt);
        }

        // Fills the right stick and mouse-button presses; false if not aiming.
        bool MouseAim(int16_t& rx, int16_t& ry, uint16_t& buttons, uint8_t& lt, uint8_t& rt)
        {
            std::lock_guard lock(s_mouseLock);
            HWND fg = GetForegroundWindow();
            bool game = fg && fg != GetConsoleWindow() && (options::MouseAim() || photo::Active()) &&
                        !renderer::OverlayOpen();
            if (game)
            {
                DWORD pid = 0;
                GetWindowThreadProcessId(fg, &pid);
                game = pid == GetCurrentProcessId();
            }
            if (!game)
            {
                ReleaseMouse();
                return false;
            }
            RECT rc;
            GetClientRect(fg, &rc);
            POINT tl{ rc.left, rc.top }, br{ rc.right, rc.bottom };
            ClientToScreen(fg, &tl);
            ClientToScreen(fg, &br);
            RECT clip{ tl.x, tl.y, br.x, br.y };
            POINT center{ (tl.x + br.x) / 2, (tl.y + br.y) / 2 };
            // The cursor outside the window (Windows didn't let us keep it in -
            // another window, a second screen): no mouse aim, or its distance to
            // the centre counted again on every read and the stick stayed held.
            if (POINT now; GetCursorPos(&now) &&
                (now.x < tl.x || now.x >= br.x || now.y < tl.y || now.y >= br.y))
            {
                ReleaseMouse();
                return false;
            }
            if (!s_mouse.captured)
            {
                s_mouse.captured = true;
                renderer::SetCursorHidden(true);
                SetCursorPos(center.x, center.y);
                s_mouse.center = center;
                s_mouse.accX = s_mouse.accY = 0;
                s_mouse.last = std::chrono::steady_clock::now();
            }
            ClipCursor(&clip);
            POINT p;
            if (GetCursorPos(&p))
            {
                s_mouse.accX += p.x - s_mouse.center.x;
                s_mouse.accY += p.y - s_mouse.center.y;
                s_mouse.directX += p.x - s_mouse.center.x;
                s_mouse.directY += p.y - s_mouse.center.y;
            }
            SetCursorPos(center.x, center.y);
            s_mouse.center = center;
            if (photo::Active())
            {
                // Photo mode flies its own camera with the mouse.
                photo::AddMouse(s_mouse.directX, s_mouse.directY);
                s_mouse.directX = s_mouse.directY = s_mouse.lookX = s_mouse.lookY = 0;
                s_mouse.accX = s_mouse.accY = 0;
                s_mouse.stickX = s_mouse.stickY = 0;
                AddMouseButtons(buttons, lt, rt);
                return true;
            }
            if (NativeLookActive())
            {
                s_mouse.lookX += s_mouse.directX;
                s_mouse.lookY += s_mouse.directY;
                s_mouse.directX = s_mouse.directY = 0;
                s_mouse.accX = s_mouse.accY = 0;
                s_mouse.stickX = s_mouse.stickY = 0;
                AddMouseButtons(buttons, lt, rt);
                return true;
            }
            s_mouse.lookX = s_mouse.lookY = 0;
            if (options::MouseDirect())
            {
                // The pad hook takes the movement; the stick is left to the controller.
                s_mouse.accX = s_mouse.accY = 0;
                s_mouse.stickX = s_mouse.stickY = 0;
                AddMouseButtons(buttons, lt, rt);
                return true;
            }
            s_mouse.directX = s_mouse.directY = 0;
            // Turn the movement into a speed every few ms, so several reads in one
            // frame don't see zero and make the stick jitter.
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - s_mouse.last).count();
            if (dt >= 0.004)
            {
                dt = std::min(dt, 0.05);
                double vx = s_mouse.accX / dt, vy = s_mouse.accY / dt;   // pixels per second
                s_mouse.accX = s_mouse.accY = 0;
                s_mouse.last = now;
                // Sensitivity 50: 1200 px/s is a full deflection; 100: 600 px/s.
                double k = options::MouseSensitivity() / 100.0 / 600.0;
                double tx = vx * k, ty = -vy * k;
                if (options::MouseInvertY())
                    ty = -ty;
                double mag = std::sqrt(tx * tx + ty * ty);
                if (mag > 0.002)
                {
                    // Past the game's dead zone (~24%) so slow movements still turn.
                    constexpr double kDeadZone = 0.24;
                    double out = std::min(1.0, kDeadZone + (1.0 - kDeadZone) * mag);
                    tx = tx / mag * out;
                    ty = ty / mag * out;
                }
                else
                    tx = ty = 0;
                s_mouse.stickX = 0.5 * s_mouse.stickX + 0.5 * tx;
                s_mouse.stickY = 0.5 * s_mouse.stickY + 0.5 * ty;
                if (std::abs(s_mouse.stickX) < 0.01) s_mouse.stickX = 0;
                if (std::abs(s_mouse.stickY) < 0.01) s_mouse.stickY = 0;
            }
            rx = int16_t(std::clamp(s_mouse.stickX, -1.0, 1.0) * 32767);
            ry = int16_t(std::clamp(s_mouse.stickY, -1.0, 1.0) * 32767);
            AddMouseButtons(buttons, lt, rt);
            return true;
        }

        uint16_t KeyboardButtons(uint8_t& lt, uint8_t& rt, int16_t& lx, int16_t& ly, int16_t& rx, int16_t& ry)
        {
            // DWG3_PROJSCAN=<seconds>: start the projection finder (Ctrl+F7) that long
            // after launch, for test runs with no keyboard (works without focus).
            static double s_projScanAt = [] {
                const char* e = std::getenv("DWG3_PROJSCAN");
                return e ? std::atof(e) : -1.0;
            }();
            if (s_projScanAt >= 0 &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count() >= s_projScanAt)
            {
                s_projScanAt = -1;
                Log("Input: DWG3_PROJSCAN: starting the projection scan");
                camscan::StartProjScan();
            }
            if (!OurWindowFocused())
            {
                std::lock_guard lock(s_mouseLock);
                ReleaseMouse();
                return 0;
            }
            // F1: settings overlay.
            // Media keys: your music (music.cpp).
            static bool mNext = false, mPrev = false, mPlay = false;
            bool nextNow = (GetAsyncKeyState(VK_MEDIA_NEXT_TRACK) & 0x8000) != 0;
            bool prevNow = (GetAsyncKeyState(VK_MEDIA_PREV_TRACK) & 0x8000) != 0;
            bool playNow = (GetAsyncKeyState(VK_MEDIA_PLAY_PAUSE) & 0x8000) != 0;
            if (options::MusicMode() != 0)
            {
                if (nextNow && !mNext) music::Next();
                if (prevNow && !mPrev) music::Previous();
                if (playNow && !mPlay) music::TogglePause();
            }
            mNext = nextNow, mPrev = prevNow, mPlay = playNow;
            // F5: photo mode; F12: screenshot.
            static bool f5 = false, f12 = false;
            bool f5Now = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
#if GAME_WET
            if (f5Now && !f5)
                photo::RequestToggle();
#endif
            f5 = f5Now;
            bool f12Now = (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
            if (f12Now && !f12)
                renderer::SaveScreenshot();
            f12 = f12Now;
            static bool f1 = false;
            bool f1Now = (GetAsyncKeyState(VK_F1) & 0x8000) != 0;
            if (f1Now && !f1)
                renderer::ToggleOverlay();
            f1 = f1Now;
            if (renderer::OverlayOpen())
            {
                std::lock_guard lock(s_mouseLock);
                ReleaseMouse();
                return 0;
            }
            uint16_t b = 0;
            if (int v = options::KeyBindingsVersion(); v != s_keysVersion)
            {
                s_keysVersion = v;
                for (int i = 0; i < keybinds::kActionCount; i++)
                    s_keys[i] = keybinds::Parse(options::KeyBinding(i));
            }
            for (int i = 0; i < keybinds::kActionCount; i++)
                if (kActionBits[i] && ActionHeld(i))
                    b |= kActionBits[i];
            if (ActionHeld(kTriggerL)) lt = 255;
            if (ActionHeld(kTriggerR)) rt = 255;
            // WASD: left stick.
            int mx = (ActionHeld(kMoveRight) ? 1 : 0) - (ActionHeld(kMoveLeft) ? 1 : 0);
            int my = (ActionHeld(kMoveUp) ? 1 : 0) - (ActionHeld(kMoveDown) ? 1 : 0);
            if (mx || my)
            {
                double scale = (mx && my) ? 0.7071 : 1.0;
                lx = int16_t(mx * 32767 * scale);
                ly = int16_t(my * 32767 * scale);
            }
            MouseAim(rx, ry, b, lt, rt);
            // Diagnostic keys (F3, F7-F10) only with DWG3_DEBUG_KEYS=1: a player
            // pressing one by accident gets a memory dump, a burst of frames or a
            // camera scan that drives the right stick.
            static const bool s_debugKeys = std::getenv("DWG3_DEBUG_KEYS") != nullptr;
            // F9: trace the next two frames' draws to xenia_gpu.log.
            static bool f9 = false;
            bool f9Now = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
            if (s_debugKeys && f9Now && !f9)
            {
                if (GetAsyncKeyState(VK_CONTROL) & 0x8000)
                {
                    // Ctrl+F9: the textures this frame's draws read, to texdump\.
                    Log("Input: Ctrl+F9 - saving this frame's textures to texdump");
                    renderer::RequestTextureDump();
                }
                else if (GetAsyncKeyState(VK_SHIFT) & 0x8000)
                {
                    Log("Input: Shift+F9 - pass probe (about 30 s; the screen flickers)");
                    renderer::RequestPassProbe();
                }
                else
                {
                    Log("Input: F9 - tracing the next 2 frames' draws to xenia_gpu.log");
                    renderer::RequestDrawTrace(2);
                }
            }
            f9 = f9Now;
            // F3: dump the game's memory to frames\memdump_<n>.bin (diagnostics).
            static bool f3 = false;
            bool f3Now = (GetAsyncKeyState(VK_F3) & 0x8000) != 0;
            if (s_debugKeys && f3Now && !f3)
            {
                Log("Input: F3 - memory dump at the next frame");
                RequestMemoryDump();
            }
            f3 = f3Now;
            // F6: 30 / 60 / 120 / 144 / 165 / 240 FPS / the monitor rate.
            static bool f6 = false;
            bool f6Now = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            if (f6Now && !f6)
                options::CycleFps();
            f6 = f6Now;
            // F11: fullscreen.
            static bool f11 = false;
            bool f11Now = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
            if (f11Now && !f11)
                renderer::ToggleFullscreen();
            f11 = f11Now;
            // F7: camera finder (camscan.txt) for direct mouse aim.
            static bool f7 = false;
            bool f7Now = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
            if (s_debugKeys && f7Now && !f7)
            {
                if (GetAsyncKeyState(VK_CONTROL) & 0x8000)
                    camscan::StartProjScan();
                else if (GetAsyncKeyState(VK_SHIFT) & 0x8000)
                    camscan::StartPadReaders();
                else
                    camscan::Start();
            }
            f7 = f7Now;
            // F8: save the next 48 frames (frames/burst_*.png) for diagnosing glitches.
            static bool f8 = false;
            bool f8Now = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
            if (s_debugKeys && f8Now && !f8)
                renderer::RequestBurstCapture();
            f8 = f8Now;
            // F10: start / stop the sampling profiler (profile.txt).
            static bool f10 = false;
            bool f10Now = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
            if (s_debugKeys && f10Now && !f10)
                profiler::Toggle();
            f10 = f10Now;
            return b;
        }
#endif

        void LogButtons(uint16_t buttons)
        {
            static std::mutex lock;
            static uint16_t last = 0;
            static int logged = 0;
            std::lock_guard g(lock);
            if (buttons == last)
                return;
            uint16_t pressed = buttons & ~last;
            last = buttons;
            if (!pressed || logged >= 300)
                return;
            logged++;
            std::string names;
            for (auto& n : kNames)
                if (pressed & n.bit)
                    names += std::string(names.empty() ? "" : "+") + n.name;
            Log("Input: pressed %s%s", names.c_str(), logged == 300 ? " (further presses not logged)" : "");
        }

#if DWG3_HAVE_SDL
        // ---- SDL backend: one thread owns SDL (init, events, reads, rumble) ----
        struct SdlSlot
        {
            SDL_GameController* pad = nullptr;
            SDL_JoystickID id = -1;
            std::string name;
            bool playstation = false;
            HostPadState state;
            uint16_t wantLow = 0, wantHigh = 0;     // rumble the game asked for
            uint16_t sentLow = 0, sentHigh = 0;
            uint64_t sentAt = 0;
            // The same controller seen twice (e.g. an 8BitDo's XInput and HID
            // sides): every press matches one on an earlier controller. Such
            // a mirror is left out, or each press would count twice.
            uint16_t pressBits = 0, pendingBits = 0;
            uint64_t pressAt = 0, pendingAt = 0;
            int matches = 0;
            bool mirror = false;
        };
        std::mutex s_sdlLock;
        SdlSlot s_sdl[4];
        std::atomic<int> s_sdlState{ 0 };   // 0 not started, 1 starting, 2 running, 3 failed

        uint16_t SdlButtons(SDL_GameController* c)
        {
            struct Map { SDL_GameControllerButton b; uint16_t bit; };
            static constexpr Map kMap[] = {
                { SDL_CONTROLLER_BUTTON_DPAD_UP, kUp }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown },
                { SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight },
                { SDL_CONTROLLER_BUTTON_START, kStart }, { SDL_CONTROLLER_BUTTON_BACK, kBack },
                { SDL_CONTROLLER_BUTTON_TOUCHPAD, kBack },      // PlayStation touchpad click
                { SDL_CONTROLLER_BUTTON_LEFTSTICK, kLThumb }, { SDL_CONTROLLER_BUTTON_RIGHTSTICK, kRThumb },
                { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kLB }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kRB },
                // Positional: A = bottom (Cross), B = right (Circle), X = left (Square), Y = top (Triangle).
                { SDL_CONTROLLER_BUTTON_A, kA }, { SDL_CONTROLLER_BUTTON_B, kB },
                { SDL_CONTROLLER_BUTTON_X, kX }, { SDL_CONTROLLER_BUTTON_Y, kY },
            };
            uint16_t b = 0;
            for (auto& m : kMap)
                if (SDL_GameControllerGetButton(c, m.b))
                    b |= m.bit;
            return b;
        }

        int16_t InvertAxis(int16_t v) { return v == -32768 ? 32767 : int16_t(-v); }
        uint8_t TriggerByte(int16_t v) { return uint8_t(v <= 0 ? 0 : (int32_t(v) * 255 + 16383) / 32767); }

        void SdlOpen(int deviceIndex)
        {
            if (!SDL_IsGameController(deviceIndex))
                return;
            SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(deviceIndex);
            std::lock_guard lock(s_sdlLock);
            for (auto& slot : s_sdl)
                if (slot.pad && slot.id == id)
                    return;
            for (int i = 0; i < 4; i++)
            {
                SdlSlot& slot = s_sdl[i];
                if (slot.pad)
                    continue;
                SDL_GameController* c = SDL_GameControllerOpen(deviceIndex);
                if (!c)
                    return;
                slot = SdlSlot{};
                slot.pad = c;
                slot.id = id;
                const char* name = SDL_GameControllerName(c);
                slot.name = name ? name : "Controller";
                SDL_GameControllerType type = SDL_GameControllerGetType(c);
                slot.playstation = type == SDL_CONTROLLER_TYPE_PS3 || type == SDL_CONTROLLER_TYPE_PS4 ||
                                   type == SDL_CONTROLLER_TYPE_PS5;
                SDL_GameControllerSetPlayerIndex(c, i);
                if (SDL_GameControllerHasLED(c))
                    SDL_GameControllerSetLED(c, 0xE0, 0x30, 0x10);   // light bar: orange-red
                Log("Input: controller %d connected: %s", i + 1, slot.name.c_str());
                return;
            }
            Log("Input: a 5th controller was ignored (the game supports 4)");
        }

        void SdlClose(SDL_JoystickID id)
        {
            std::lock_guard lock(s_sdlLock);
            for (int i = 0; i < 4; i++)
                if (s_sdl[i].pad && s_sdl[i].id == id)
                {
                    Log("Input: controller %d disconnected: %s", i + 1, s_sdl[i].name.c_str());
                    SDL_GameControllerClose(s_sdl[i].pad);
                    s_sdl[i] = SdlSlot{};
                }
        }

        void SdlThread()
        {
            SDL_SetMainReady();
            SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
            SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");   // device notifications on SDL's own thread
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED, "1");
            if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0)
            {
                Log("Input: SDL could not start (%s); using XInput (Xbox controllers only)", SDL_GetError());
                s_sdlState = 3;
                return;
            }
            SDL_version v;
            SDL_GetVersion(&v);
            Log("Input: SDL %d.%d.%d controllers (PlayStation, Xbox and others)", v.major, v.minor, v.patch);
            s_sdlState = 2;
            for (;;)
            {
                // Messages for SDL's hidden windows created on this thread.
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                SDL_Event e;
                while (SDL_PollEvent(&e))
                {
                    if (e.type == SDL_CONTROLLERDEVICEADDED)
                        SdlOpen(e.cdevice.which);
                    else if (e.type == SDL_CONTROLLERDEVICEREMOVED)
                        SdlClose(e.cdevice.which);
                }
                uint64_t now = uint64_t(SDL_GetTicks64());
                {
                    std::lock_guard lock(s_sdlLock);
                    for (auto& slot : s_sdl)
                    {
                        if (!slot.pad)
                            continue;
                        HostPadState st;
                        st.buttons = SdlButtons(slot.pad);
                        st.leftTrigger = TriggerByte(SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
                        st.rightTrigger = TriggerByte(SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
                        st.lx = SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_LEFTX);
                        st.ly = InvertAxis(SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_LEFTY));
                        st.rx = SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_RIGHTX);
                        st.ry = InvertAxis(SDL_GameControllerGetAxis(slot.pad, SDL_CONTROLLER_AXIS_RIGHTY));
                        st.packet = slot.state.packet;
                        if (st.buttons != slot.state.buttons || st.leftTrigger != slot.state.leftTrigger ||
                            st.rightTrigger != slot.state.rightTrigger || st.lx != slot.state.lx ||
                            st.ly != slot.state.ly || st.rx != slot.state.rx || st.ry != slot.state.ry)
                            st.packet++;
                        if (uint16_t pressed = st.buttons & ~slot.state.buttons)
                        {
                            slot.pressBits = pressed;
                            slot.pressAt = now;
                            if (!slot.mirror && !slot.pendingBits)
                            {
                                slot.pendingBits = pressed;
                                slot.pendingAt = now;
                            }
                        }
                        slot.state = st;
                        // Rumble: send changes at once, and refresh a running one before
                        // SDL's duration runs out.
                        uint16_t low = options::Vibration() ? slot.wantLow : 0;
                        uint16_t high = options::Vibration() ? slot.wantHigh : 0;
                        if (slot.mirror)
                            low = high = 0;
                        if (low != slot.sentLow || high != slot.sentHigh || ((low || high) && now - slot.sentAt > 500))
                        {
                            SDL_GameControllerRumble(slot.pad, low, high, 1000);
                            slot.sentLow = low;
                            slot.sentHigh = high;
                            slot.sentAt = now;
                        }
                    }
                    // A press is checked 80 ms later against presses on earlier controllers.
                    for (int j = 1; j < 4; j++)
                    {
                        SdlSlot& slot = s_sdl[j];
                        if (!slot.pad || !slot.pendingBits || now - slot.pendingAt < 80)
                            continue;
                        int twin = -1;
                        for (int i = 0; i < j; i++)
                        {
                            const SdlSlot& o = s_sdl[i];
                            uint64_t d = o.pressAt > slot.pendingAt ? o.pressAt - slot.pendingAt : slot.pendingAt - o.pressAt;
                            if (o.pad && !o.mirror && (o.pressBits & slot.pendingBits) && d <= 80)
                                twin = i;
                        }
                        slot.pendingBits = 0;
                        slot.matches = twin >= 0 ? slot.matches + 1 : 0;
                        if (slot.matches >= 3)
                        {
                            slot.mirror = true;
                            Log("Input: controller %d (%s) repeats every press of controller %d - the same controller "
                                "seen twice; ignoring it", j + 1, slot.name.c_str(), twin + 1);
                        }
                    }
                }
                SDL_Delay(2);
            }
        }

        // True once SDL is running (starts it on first use).
        bool SdlReady()
        {
            int expected = 0;
            if (s_sdlState.compare_exchange_strong(expected, 1))
                std::thread(SdlThread).detach();
            while (s_sdlState.load() == 1)
                std::this_thread::yield();
            return s_sdlState.load() == 2;
        }
#endif

#ifdef _WIN32
        // XInputGetState on an empty slot can take a millisecond or more; look at
        // empty slots again only every second (hot-plugging).
        bool XInputRead(uint32_t user, XINPUT_STATE& s)
        {
            static std::atomic<uint64_t> s_retryAt[4];
            uint64_t now = uint64_t(GetTickCount64());
            if (user >= 4 || now < s_retryAt[user].load(std::memory_order_relaxed))
                return false;
            if (XInputGetState(user, &s) == ERROR_SUCCESS)
                return true;
            s_retryAt[user] = now + 1000;
            return false;
        }
#endif
    }

    bool PlayStationControllerConnected()
    {
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            for (auto& slot : s_sdl)
                if (slot.pad)
                    return slot.playstation;   // the first connected pad decides
        }
#endif
        return false;
    }

    std::vector<std::string> ConnectedControllers()
    {
        std::vector<std::string> out;
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            for (auto& slot : s_sdl)
                out.push_back(slot.pad ? slot.name : std::string());
            return out;
        }
#endif
#ifdef _WIN32
        for (uint32_t i = 0; i < 4; i++)
        {
            XINPUT_STATE s;
            out.push_back(XInputRead(i, s) ? "Xbox controller (XInput)" : "");
        }
#endif
        return out;
    }

    namespace
    {
        std::atomic<bool> s_stickOverride{ false };
        std::atomic<int> s_overrideRx{ 0 }, s_overrideRy{ 0 };
    }

    void SetRightStickOverride(bool on, int16_t rx, int16_t ry)
    {
        s_overrideRx = rx;
        s_overrideRy = ry;
        s_stickOverride = on;
    }

    bool TakeMouseDelta(double& dx, double& dy)
    {
        dx = dy = 0;
#ifdef _WIN32
        std::lock_guard lock(s_mouseLock);
        if (!s_mouse.captured || !options::MouseDirect())
            return false;
        dx = s_mouse.directX;
        dy = s_mouse.directY;
        s_mouse.directX = s_mouse.directY = 0;
        return true;
#else
        return false;
#endif
    }

    namespace
    {
        std::atomic<bool> s_introPlaying{ false };
        std::atomic<double> s_introSince{ 0 };
    }

    void SetIntroMoviePlaying(bool playing)
    {
        if (playing && !s_introPlaying)
            s_introSince = SinceStart();
        if (playing != s_introPlaying.load())
            Log(playing ? "Skip intro: pressing A through the startup logos" : "Skip intro: done");
        s_introPlaying = playing;
    }

#ifdef _WIN32
    namespace
    {
        // Raw mouse counts (WM_INPUT), read on a hidden message-only window of their
        // own, so the native look gets the mouse's own movement: no Windows pointer
        // speed or "Enhance pointer precision" acceleration, unlike the cursor.
        std::atomic<long long> s_rawX{ 0 }, s_rawY{ 0 };
        std::atomic<bool> s_rawOk{ false };

        LRESULT CALLBACK RawWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
        {
            if (msg == WM_INPUT)
            {
                RAWINPUT ri;
                UINT size = sizeof(ri);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                    ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
                {
                    s_rawX += ri.data.mouse.lLastX;
                    s_rawY += ri.data.mouse.lLastY;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        void StartRawMouse()
        {
            static std::once_flag once;
            std::call_once(once, [] {
                if (std::getenv("DWG3_NO_RAW_MOUSE"))
                    return;
                std::thread([] {
                    WNDCLASSW wc{};
                    wc.lpfnWndProc = RawWndProc;
                    wc.hInstance = GetModuleHandleW(nullptr);
                    wc.lpszClassName = L"Dwg3RawMouse";
                    RegisterClassW(&wc);
                    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
                    RAWINPUTDEVICE rid{ 0x01, 0x02, RIDEV_INPUTSINK, hwnd };   // generic desktop / mouse
                    if (!hwnd || !RegisterRawInputDevices(&rid, 1, sizeof(rid)))
                    {
                        Log("Raw mouse: unavailable (error %lu); native look uses the cursor", GetLastError());
                        return;
                    }
                    s_rawOk = true;
                    Log("Raw mouse: on");
                    MSG m;
                    while (GetMessageW(&m, nullptr, 0, 0) > 0)
                        DispatchMessageW(&m);
                }).detach();
            });
        }
    }
#endif

    bool TakeLookDelta(double& dx, double& dy)
    {
        dx = dy = 0;
#ifdef _WIN32
        StartRawMouse();
        std::lock_guard lock(s_mouseLock);
        auto now = std::chrono::steady_clock::now();
        const bool resumed = now - s_mouse.lastLook > std::chrono::milliseconds(300);
        s_mouse.lastLook = now;
        long long rx = s_rawX.exchange(0), ry = s_rawY.exchange(0);
        if (int tx = s_testMouseX.exchange(0), ty = s_testMouseY.exchange(0); tx || ty)
        {
            dx = tx;
            dy = ty;
            return true;
        }
        if (!s_mouse.captured || !options::MouseAim())
            return false;
        if (resumed)   // what moved while the camera wasn't asking (a menu, a scene) isn't a turn
        {
            s_mouse.lookX = s_mouse.lookY = 0;
            return true;
        }
        if (s_rawOk)
        {
            dx = double(rx);
            dy = double(ry);
        }
        else
        {
            dx = s_mouse.lookX;
            dy = s_mouse.lookY;
        }
        s_mouse.lookX = s_mouse.lookY = 0;
        return true;
#else
        return false;
#endif
    }

    // DWG3_PADS_ALL=1 (diagnostics): controllers 2-4 read as connected and at rest.
    static bool AllPadsConnected()
    {
        static const bool on = std::getenv("DWG3_PADS_ALL") != nullptr;
        return on;
    }

    // The controller last pressed or moved (0-3); 0 until another one is used.
    static uint32_t ActivePad()
    {
        static uint32_t s_active = 0;
        static uint32_t s_lastPacket[4] = {};
        static bool s_seen[4] = {};
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            for (uint32_t i = 0; i < 4; i++)
            {
                auto& slot = s_sdl[i];
                if (!slot.pad || slot.mirror)
                {
                    s_seen[i] = false;
                    continue;
                }
                uint32_t pk = slot.state.packet;
                if (s_seen[i] && pk != s_lastPacket[i] && i != s_active)
                {
                    s_active = i;
                    Log("Input: controller %u (%s) is now player 1", i + 1, slot.name.c_str());
                }
                s_lastPacket[i] = pk;
                s_seen[i] = true;
            }
            if (!s_sdl[s_active].pad || s_sdl[s_active].mirror)
                for (uint32_t i = 0; i < 4; i++)
                    if (s_sdl[i].pad && !s_sdl[i].mirror)
                    {
                        s_active = i;
                        break;
                    }
            return s_active;
        }
#endif
#ifdef _WIN32
        bool activeThere = false;
        for (uint32_t i = 0; i < 4; i++)
        {
            XINPUT_STATE st;
            if (!XInputRead(i, st))
            {
                s_seen[i] = false;
                continue;
            }
            if (i == s_active)
                activeThere = true;
            if (s_seen[i] && st.dwPacketNumber != s_lastPacket[i] && i != s_active)
            {
                s_active = i;
                activeThere = true;
                Log("Input: controller %u is now player 1", i + 1);
            }
            s_lastPacket[i] = st.dwPacketNumber;
            s_seen[i] = true;
        }
        if (!activeThere)
            for (uint32_t i = 0; i < 4; i++)
                if (s_seen[i])
                {
                    s_active = i;
                    break;
                }
#endif
        return s_active;
    }

#if GAME_DWG3
    // Split screen (options::SplitScreen, off by default): a second controller is the
    // game's controller 2, and the game does the rest. Its own table says who plays with
    // what: one word per player, a bit per controller. On the title screen player 1 has all
    // four (15); the first to press Start keeps that one, and the others are player 2's.
    // In the mission menu Start on one of those brings player 2 in (sub_82411178).
    // Until player 1 has been picked every controller is player 1, as without split screen,
    // so either one can start the game.
    static bool PlayerOnePicked()
    {
        const uint8_t* p = g_mem.base + 0x829D83F4u;
        return p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] != 0 && p[3] != 15;
    }

    // Is controller `i` plugged in, and not the same one seen twice? Its buttons too.
    static bool PadThere(uint32_t i, uint16_t& buttons)
    {
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            if (i >= 4 || !s_sdl[i].pad || s_sdl[i].mirror)
                return false;
            buttons = s_sdl[i].state.buttons;
            return true;
        }
#endif
#ifdef _WIN32
        XINPUT_STATE s;
        if (i >= 4 || !XInputRead(i, s))
            return false;
        buttons = s.Gamepad.wButtons;
        return true;
#else
        (void)i; (void)buttons;
        return false;
#endif
    }
#endif

    // The controllers of players 1 and 2; false: no player 2 (split screen off, or nothing to play it with).
    static bool SplitPads(uint32_t& one, uint32_t& two)
    {
#if GAME_DWG3
        static std::mutex s_lock;
        static uint32_t s_one = 0;
        static int s_logged = -1;
        std::lock_guard lock(s_lock);
        const bool on = options::SplitScreen();
        // Player 1's stays the same one while both play; unplugged, player 2's isn't taken for it.
        if (!on)
            s_one = ActivePad();
        else if (!PlayerOnePicked())
        {
            // The one whose button was pressed last: a stick that drifts on the other one
            // mustn't take over between Start on the title screen and the game's noting it.
            using clock = std::chrono::steady_clock;
            static clock::time_point s_pressed;
            const uint32_t active = ActivePad();
            uint16_t buttons = 0;
            if (PadThere(active, buttons) && buttons)
                s_one = active, s_pressed = clock::now();
            else if (clock::now() - s_pressed > std::chrono::seconds(1))
                s_one = active;
        }
        one = s_one;
        two = 4;
        if (on)
            for (uint32_t i = 0; i < 4 && two == 4; i++)
                if (uint16_t buttons = 0; i != one && PadThere(i, buttons))
                    two = i;
        const int now = two < 4 ? int(one * 4 + two) : -1;
        if (now != s_logged)
        {
            s_logged = now;
            if (now >= 0)
                Log("Split screen: controller %u is player 1, controller %u player 2", one + 1, two + 1);
            else
                Log("Split screen: %s", on ? "waiting for a second controller" : "off");
        }
        return two < 4;
#else
        one = ActivePad();
        two = 4;
        return false;
#endif
    }

    // One player (from the NeverDead / Splatterhouse recomps): every controller
    // plugged in drives player 1 (the one last used), and players 2-4 read as
    // unplugged. On the ROG Ally under Proton, SDL lists Steam's virtual pad as
    // controller 1 and the real one as controller 2; presses on controller 2
    // made the game treat them as player 2, who was asked to sign in.
    bool HostPadConnected(uint32_t user)
    {
        if (user < 4 && AllPadsConnected())
            return true;
        uint32_t one, two;
        if (user == 1)
            return SplitPads(one, two);
        return user == 0;   // controllers, keyboard and mouse are all player 1
    }

    bool HostPadGetState(uint32_t user, HostPadState& out)
    {
        out = {};
        bool connected = user < 4 && AllPadsConnected();
        uint32_t pad = 0, second = 4;
        const bool split = user < 2 && SplitPads(pad, second);
        if (user == 1 && split)
            pad = second;
        else if (user != 0)
            return connected;   // players 2-4: unplugged (one player)
#if DWG3_HAVE_SDL
        bool viaSdl = SdlReady();
        if (viaSdl)
        {
            std::lock_guard lock(s_sdlLock);
            if (pad < 4 && s_sdl[pad].pad && !s_sdl[pad].mirror)
            {
                connected = true;
                out = s_sdl[pad].state;
            }
        }
#else
        constexpr bool viaSdl = false;
#endif
        (void)viaSdl;
#ifdef _WIN32
        XINPUT_STATE s;
        if (!viaSdl && XInputRead(pad, s))
        {
            connected = true;
            out.packet = s.dwPacketNumber;
            out.buttons = s.Gamepad.wButtons;
            out.leftTrigger = s.Gamepad.bLeftTrigger;
            out.rightTrigger = s.Gamepad.bRightTrigger;
            out.lx = s.Gamepad.sThumbLX;
            out.ly = s.Gamepad.sThumbLY;
            out.rx = s.Gamepad.sThumbRX;
            out.ry = s.Gamepad.sThumbRY;
        }
#endif
        (void)connected;   // player 1 is always there (keyboard / mouse)
        ApplyDeadzone(out.lx, out.ly, options::StickDeadzoneLeft());
        ApplyDeadzone(out.rx, out.ry, options::StickDeadzoneRight());
#if GAME_DWG3
        if (user == 1)
        {
            // Player 2 has the controller alone: no keyboard, mouse, scripts or Back + Start.
            // At rest while the F1 menu or a text box is open (either controller works those),
            // while a button that closed it is still down, and before player 1 has been picked.
            static uint16_t s_held = 0;
            const bool rest = renderer::OverlayOpen() || photo::Active() || !PlayerOnePicked();
            s_held = rest ? out.buttons : uint16_t(s_held & out.buttons);
            out.buttons &= ~s_held;
            if (rest)
            {
                out.leftTrigger = out.rightTrigger = 0;
                out.lx = out.ly = out.rx = out.ry = 0;
            }
            return true;
        }
#endif

        // Back + Start: the F1 menu, so it works from the sofa. The game never sees
        // the pair, nor any button still held when the menu opens or closes (B
        // closing it mustn't also press B in the game).
        static bool s_combo = false, s_wasOpen = false;
        static uint16_t s_hidden = 0;
        bool comboNow = (out.buttons & (kBack | kStart)) == (kBack | kStart);
        if (comboNow && !s_combo)
            renderer::ToggleOverlay();
        s_combo = comboNow;
        bool openNow = renderer::OverlayOpen();
        if (comboNow || openNow != s_wasOpen)
            s_hidden |= out.buttons;
        s_wasOpen = openNow;
        s_hidden &= out.buttons;
        out.buttons &= ~s_hidden;

        uint16_t extra = 0;
        int16_t klx = 0, kly = 0, krx = 0, kry = 0;
        // skip_intro: A taps (0.1 s every 0.4 s) while a startup logo movie plays.
        if (s_introPlaying && options::SkipIntro())
        {
            double t = SinceStart() - s_introSince;
            if (t > 30)   // never longer than any intro (in case the end is never seen)
                s_introPlaying = false;
            if (t > 0.3 && std::fmod(t, 0.4) < 0.1)
                extra |= kA;
        }
        uint16_t scripted = 0;
        s_scriptRunning = Auto().Now(scripted, out.leftTrigger, out.rightTrigger, klx, kly, krx, kry);
        s_scriptButtons = scripted;
        s_scriptLx = s_scriptRunning ? klx : int16_t(0);
        s_scriptLy = s_scriptRunning ? kly : int16_t(0);
        extra |= scripted;
        Replaying().Now(extra, out.leftTrigger, out.rightTrigger, klx, kly, krx, kry);
#ifdef _WIN32
        extra |= KeyboardButtons(out.leftTrigger, out.rightTrigger, klx, kly, krx, kry);
#endif
        // Keyboard / mouse sticks win over a resting controller stick.
        auto merge = [](int16_t& pad, int16_t kb) {
            if (kb && std::abs(int(kb)) > std::abs(int(pad)))
                pad = kb;
        };
        merge(out.lx, klx);
        merge(out.ly, kly);
        merge(out.rx, krx);
        merge(out.ry, kry);
        if (s_stickOverride.load())
        {
            out.rx = krx = int16_t(s_overrideRx.load());   // (krx/kry feed the packet number below)
            out.ry = kry = int16_t(s_overrideRy.load());
        }
        // The packet number must change whenever the state does.
        static std::atomic<uint64_t> s_lastExtra{ 0 };
        static std::atomic<uint32_t> s_extraPackets{ 0 };
        uint64_t extraState = (uint64_t(extra) | uint64_t(uint16_t(klx)) << 16 | uint64_t(uint16_t(kly)) << 32 |
                               uint64_t(uint16_t(krx ^ (kry << 3))) << 48) ^
                              (uint64_t(out.leftTrigger) << 8) ^ (uint64_t(out.rightTrigger) << 24);
        if (s_lastExtra.exchange(extraState) != extraState)
            s_extraPackets++;
        out.packet += s_extraPackets.load() << 20;
        out.buttons |= extra;
        // L3 + R3 together: photo mode.
        static bool thumbs = false;
        bool thumbsNow = (out.buttons & (kLThumb | kRThumb)) == (kLThumb | kRThumb);
#if GAME_WET
        if (thumbsNow && !thumbs)
            photo::RequestToggle();
#endif
        thumbs = thumbsNow;
        if (photo::Active())
        {
            // The camera gets the controls; the game sees a controller at rest.
            photo::NotePad(out);
            out.buttons = 0;
            out.leftTrigger = out.rightTrigger = 0;
            out.lx = out.ly = out.rx = out.ry = 0;
        }
        if (openNow)
        {
            // The menu has the controller; the game sees one at rest.
            out.buttons = 0;
            out.leftTrigger = out.rightTrigger = 0;
            out.lx = out.ly = out.rx = out.ry = 0;
        }
        LogButtons(out.buttons);
        Recording().Note(out);
        return true;
    }

    bool OverlayPadState(HostPadState& out)
    {
        out = {};
        if (s_scriptRunning)   // DWG3_AUTOPRESS drives the menu alone, so a test run is repeatable
        {
            out.buttons = s_scriptButtons;
            out.lx = s_scriptLx;
            out.ly = s_scriptLy;
            return true;
        }
        bool any = false;
        auto add = [&](const HostPadState& s) {
            any = true;
            out.buttons |= s.buttons;
            out.leftTrigger = std::max(out.leftTrigger, s.leftTrigger);
            out.rightTrigger = std::max(out.rightTrigger, s.rightTrigger);
            auto pick = [](int16_t& a, int16_t b) { if (std::abs(int(b)) > std::abs(int(a))) a = b; };
            pick(out.lx, s.lx);
            pick(out.ly, s.ly);
            pick(out.rx, s.rx);
            pick(out.ry, s.ry);
        };
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            for (auto& slot : s_sdl)
                if (slot.pad)
                    add(slot.state);
            return any;
        }
#endif
#ifdef _WIN32
        for (uint32_t i = 0; i < 4; i++)
        {
            XINPUT_STATE s;
            if (XInputRead(i, s))
            {
                HostPadState h;
                h.buttons = s.Gamepad.wButtons;
                h.leftTrigger = s.Gamepad.bLeftTrigger;
                h.rightTrigger = s.Gamepad.bRightTrigger;
                h.lx = s.Gamepad.sThumbLX;
                h.ly = s.Gamepad.sThumbLY;
                h.rx = s.Gamepad.sThumbRX;
                h.ry = s.Gamepad.sThumbRY;
                add(h);
            }
        }
#endif
        return any;
    }

    bool HostPadSetVibration(uint32_t user, uint16_t left, uint16_t right)
    {
        uint32_t one, two;
        const bool split = SplitPads(one, two);
        if (user != 0 && !(user == 1 && split))
            return false;   // one player
        user = user == 1 ? two : one;   // rumble the controller in use
#if DWG3_HAVE_SDL
        if (SdlReady())
        {
            std::lock_guard lock(s_sdlLock);
            if (user < 4 && s_sdl[user].pad)
            {
                s_sdl[user].wantLow = left;
                s_sdl[user].wantHigh = right;
                return true;
            }
            return user == 0;
        }
#endif
#ifdef _WIN32
        if (!options::Vibration())
            left = right = 0;
        XINPUT_VIBRATION v{ left, right };
        if (user < 4 && XInputSetState(user, &v) == ERROR_SUCCESS)
            return true;
#else
        (void)left; (void)right;
#endif
        return user == 0;
    }
}
