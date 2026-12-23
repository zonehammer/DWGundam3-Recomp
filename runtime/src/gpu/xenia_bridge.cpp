// Hosts Xenia's GPU emulation (Vulkan backend) inside the runtime.
//
// Xenia's command processor, shader translator, texture / render-target caches
// and presenter are used unchanged. This file provides the few emulator
// services they expect (see runtime/xenia_shim): guest memory, host threads
// that can run the title's interrupt callback, and the "processor" that runs it.
//
// The renderer reads and writes physical memory through its own mapping, which is
// never protected. Pages it caches are write-watched in the title's views: the
// first CPU write invalidates the GPU copy (Xenia's scheme, see xe::Memory).
#include "dwg3_version.h"
#include "gpu/renderer.h"
#include "game.h"
#include "options.h"
#include "os.h"
#include "input.h"
#include "achievements.h"
#include "keybinds.h"
#include "gpu_info.h"
#include "factions.h"
#include "photo.h"
#include "textentry.h"
#include "music.h"
#include <map>
#include <ctime>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG   // (the splash picture)
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <functional>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <psapi.h>
#endif

#include "xenia/base/cvar.h"
#include "xenia/gpu/render_target_cache.h"
#include "third_party/cpptoml/include/cpptoml.h"
#include <sstream>
#include "xenia/base/logging.h"
#include "xenia/base/system.h"
#include "xenia/cpu/processor.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/vulkan/vulkan_graphics_system.h"
#if DWG3_HAVE_D3D12
#include "xenia/gpu/d3d12/d3d12_graphics_system.h"
#include "xenia/gpu/d3d12/pipeline_cache.h"
#include "xenia/gpu/d3d12/dwg3_colour.h"
#include "xenia/gpu/d3d12/dwg3_readback.h"
#endif
#include "xenia/kernel/kernel_state.h"
#include "xenia/memory.h"
#include "xenia/ui/presenter.h"
#if XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"
#include "xenia/ui/window.h"
#include "xenia/ui/window_listener.h"
#include "xenia/ui/windowed_app_context_win.h"
#include "xenia/ui/window_win.h"
#include "xenia/ui/imgui_dialog.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/immediate_drawer.h"
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_internal.h"
#endif

DECLARE_bool(log_to_stdout);
DECLARE_bool(host_present_from_non_ui_thread);
DECLARE_int32(log_level);
DECLARE_bool(gpu_allow_invalid_fetch_constants);
DECLARE_int32(draw_resolution_scale_x);
DECLARE_int32(draw_resolution_scale_y);
#if DWG3_HAVE_D3D12
DECLARE_bool(d3d12_allow_variable_refresh_rate_and_tearing);
DECLARE_string(render_target_path_d3d12);
#endif
DECLARE_bool(vulkan_allow_present_mode_immediate);
DECLARE_uint32(texture_cache_memory_limit_soft);
DECLARE_uint32(texture_cache_memory_limit_hard);
DECLARE_uint32(texture_cache_memory_limit_render_to_texture);
DECLARE_path(dump_shaders);
DECLARE_path(log_file);

// ---------------------------------------------------------------------------
// Shim implementations
// ---------------------------------------------------------------------------
namespace
{
    struct Watch
    {
        xe::Memory::PhysicalMemoryInvalidationCallback callback;
        void* context;
    };
    std::mutex s_watchLock;
    std::vector<std::unique_ptr<Watch>> s_watches;

    thread_local xe::kernel::XThread* t_xthread = nullptr;

    void OnPhysicalWrite(uint32_t physStart, uint32_t length)
    {
        // Like Xenia's PhysicalHeap::TriggerCallbacks: the callbacks may invalidate
        // a wider range than the written page (up to 256 KB around it); unwatching
        // what all of them invalidated saves a fault per neighbouring page.
        // All under s_watchLock, which EnablePhysicalMemoryAccessCallbacks takes
        // too: otherwise the GPU thread could upload a neighbouring page again and
        // watch it between the callbacks and the unwatch below, which then removed
        // that new watch. The GPU kept that page as valid with nothing watching
        // it, so the game's later writes never reached the GPU (NeverDead: models
        // drawn from stale data after pausing until a restart, mostly on Proton).
        std::lock_guard lock(s_watchLock);
        if (s_watches.empty())
            return;
        uint64_t first = 0, last = UINT32_MAX;
        for (auto& w : s_watches)
        {
            auto r = w->callback(w->context, physStart, length, false);
            first = std::max<uint64_t>(first, r.first);
            last = std::min<uint64_t>(last, uint64_t(r.first) + std::max<uint32_t>(r.second, 1) - 1);
        }
        uint64_t reqLast = uint64_t(physStart) + length - 1;
        first = std::min<uint64_t>(first, physStart);
        last = std::max<uint64_t>(last, reqLast);
        constexpr uint64_t kMaxExcess = 4 * 1024 * 1024;
        first = std::max<uint64_t>(first, physStart & ~(kMaxExcess - 1));
        last = std::min<uint64_t>(last, reqLast | (kMaxExcess - 1));
        if (first < physStart || last > reqLast)
            dwg3::renderer_host::UnwatchPhysical(uint32_t(first), uint32_t(last - first + 1));
    }
}

#if GAME_DS
namespace dwg3::gamesettings
{
    int SwitchCount();
    const char* SwitchLabel(int i);
    const char* SwitchHelp(int i);
    bool SwitchOn(int i);
    void SetSwitch(int i, bool on);
    bool SwitchesNeedRestart();
}
#endif

namespace xe
{
    void* Memory::RegisterPhysicalMemoryInvalidationCallback(PhysicalMemoryInvalidationCallback callback,
                                                             void* callback_context)
    {
        std::lock_guard lock(s_watchLock);
        s_watches.push_back(std::make_unique<Watch>(Watch{ callback, callback_context }));
        return s_watches.back().get();
    }

    void Memory::UnregisterPhysicalMemoryInvalidationCallback(void* callback_handle)
    {
        std::lock_guard lock(s_watchLock);
        for (auto it = s_watches.begin(); it != s_watches.end(); ++it)
            if (it->get() == callback_handle)
            {
                s_watches.erase(it);
                return;
            }
    }

    void Memory::EnablePhysicalMemoryAccessCallbacks(uint32_t physical_address, uint32_t length,
                                                     bool enable_invalidation_notifications, bool)
    {
        if (enable_invalidation_notifications)
        {
            std::lock_guard lock(s_watchLock);   // see OnPhysicalWrite
            dwg3::renderer_host::WatchPhysical(physical_address, length);
        }
    }

    // No native message boxes: log and carry on (FatalError aborts afterwards).
    void ShowSimpleMessageBox(SimpleMessageBoxType type, std::string_view message)
    {
        std::string text = "Xenia GPU: ";
        text.append(message);
        dwg3::renderer_host::Log(text.c_str());
    }
    void LaunchWebBrowser(const std::string_view) {}
    void LaunchFileExplorer(const std::filesystem::path&) {}

    namespace cpu
    {
        uint64_t Processor::ExecuteInterrupt(ThreadState* thread_state, uint32_t address, uint64_t args[],
                                             size_t arg_count)
        {
            return dwg3::renderer_host::CallInterrupt(thread_state, address, args, arg_count);
        }
    }

    namespace kernel
    {
        XThread* XThread::GetCurrentThread() { return t_xthread; }

        void XThread::SetActiveCpu(uint32_t cpu)
        {
            if (thread_state_)
                dwg3::renderer_host::SetActiveCpu(thread_state_, cpu);
        }

        struct XHostThread::Impl
        {
            std::mutex lock;
            std::condition_variable cv;
            bool done = false;
        };

        XHostThread::~XHostThread() = default;

        void XHostThread::Entry(void* p)
        {
            auto* self = static_cast<XHostThread*>(p);
            auto impl = self->impl_;
            self->thread_state_ = static_cast<cpu::ThreadState*>(dwg3::renderer_host::AdoptThread(self->name_.c_str()));
            t_xthread = self;
            self->host_fn_();
            t_xthread = nullptr;
            std::lock_guard lock(impl->lock);
            impl->done = true;
            impl->cv.notify_all();
        }

        X_STATUS XHostThread::Create()
        {
            impl_ = std::make_shared<Impl>();
            dwg3::renderer_host::StartThread(&XHostThread::Entry, this, name_.c_str());
            return X_STATUS_SUCCESS;
        }

        X_STATUS XHostThread::Wait(uint32_t, uint32_t, uint32_t, uint64_t*)
        {
            if (!impl_)
                return X_STATUS_SUCCESS;
            std::unique_lock lock(impl_->lock);
            impl_->cv.wait(lock, [&] { return impl_->done; });
            return X_STATUS_SUCCESS;
        }
    }
}

// ---------------------------------------------------------------------------
// The renderer
// ---------------------------------------------------------------------------
namespace
{
    std::unique_ptr<xe::Memory> s_memory;
    std::unique_ptr<xe::cpu::Processor> s_processor;
    std::unique_ptr<xe::kernel::KernelState> s_kernel;
    std::unique_ptr<xe::gpu::GraphicsSystem> s_graphics;
    uint32_t s_resolutionScale = 1;   // rendering resolution = 1280x720 x this

    // Width / height of the main monitor (16:9 if unknown).
    float ScreenAspect()
    {
#if XE_PLATFORM_WIN32
        int x, y, w, h;
        if (!dwg3::os::GameDisplayRect(x, y, w, h))
            w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
        if (w > 0 && h > 0)
            return float(w) / float(h);
#endif
        return 16.0f / 9.0f;
    }
    const char* s_backend = "Vulkan";
    std::atomic<bool> s_running{ false };

#if XE_PLATFORM_WIN32
    HWND s_windowHwnd = nullptr;   // the game window (WindowPictureThread)
    // The game window: Xenia's Win32 window and app context, on their own UI thread.
    struct GameWindow : xe::ui::WindowListener
    {
        std::unique_ptr<xe::ui::Win32WindowedAppContext> app;
        std::unique_ptr<xe::ui::Window> window;
        std::mutex lock;
        std::condition_variable cv;
        bool ready = false, ok = false;

        void OnClosing(xe::ui::UIEvent&) override
        {
            dwg3::renderer_host::Log("Window closed: exiting");
            dwg3::renderer_host::ExitProcess();
        }

        static void Thread(void* p)
        {
            auto* self = static_cast<GameWindow*>(p);
            self->app = std::make_unique<xe::ui::Win32WindowedAppContext>(GetModuleHandleW(nullptr), SW_SHOWNORMAL);
            bool ok = self->app->Initialize();
            if (ok)
            {
                uint32_t height = s_resolutionScale >= 2 ? 1080 : 720;
                float aspect = dwg3::options::Widescreen() ? std::max(16.0f / 9.0f, ScreenAspect()) : 16.0f / 9.0f;
                self->window = xe::ui::Window::Create(*self->app, "Dynasty Warriors: Gundam 3 (recompiled)", uint32_t(height * aspect + 0.5f),
                                                      height);
                ok = self->window && (self->window->AddListener(self), self->window->Open());
                if (ok)
                    s_windowHwnd = static_cast<xe::ui::Win32Window*>(self->window.get())->hwnd();
                // On the chosen display (dwg3.ini monitor): centred there, so
                // fullscreen (which uses the window's display) goes there too.
                int mx, my, mw, mh;
                if (ok && !dwg3::options::Monitor().empty() && dwg3::os::GameDisplayRect(mx, my, mw, mh))
                {
                    HWND hwnd = static_cast<xe::ui::Win32Window*>(self->window.get())->hwnd();
                    RECT r;
                    GetWindowRect(hwnd, &r);
                    int ww = std::min<int>(r.right - r.left, mw), wh = std::min<int>(r.bottom - r.top, mh);
                    SetWindowPos(hwnd, nullptr, mx + (mw - ww) / 2, my + (mh - wh) / 2, ww, wh,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            {
                std::lock_guard l(self->lock);
                self->ready = true;
                self->ok = ok;
                self->cv.notify_all();
            }
            if (ok)
                self->app->RunMainMessageLoop();
            dwg3::renderer_host::ExitProcess();
        }

        // Repaints the window at 60 Hz from its own thread (WM_PAINT), so presentation
        // never depends on a single paint request getting through.
        static void RepaintThread(void* p)
        {
            auto* self = static_cast<GameWindow*>(p);
            // Repaint at (a little above) the guest vblank rate, so the window
            // shows every frame at 120/144 FPS too (it was a fixed 16 ms).
            auto next = std::chrono::steady_clock::now();
            for (;;)
            {
                uint32_t hz = std::max<uint32_t>(xe::gpu::dwg3_vsync_hz.load(), 60);
                // A frame held for many refreshes must be queued while the one before
                // is still up: look for it more often (nothing is drawn without one).
                if (xe::ui::dwg3_present_interval.load() > 4)
                    hz = std::max<uint32_t>(hz, 240);
                next += std::chrono::microseconds(1000000 / (hz + hz / 8));
                auto now = std::chrono::steady_clock::now();
                if (next < now)
                    next = now;
                else
                    std::this_thread::sleep_until(next);
                if (self->window)
                    self->window->RequestPaint();
#if DWG3_HAVE_D3D12
                // Every 10 s: draws skipped while their shader was compiling.
                static auto lastReport = std::chrono::steady_clock::now();
                static uint64_t reported = 0;
                if (now - lastReport > std::chrono::seconds(10))
                {
                    lastReport = now;
                    uint64_t skipped = xe::gpu::d3d12::dwg3_skipped_draws.load();
                    if (skipped != reported)
                    {
                        char text[128];
                        std::snprintf(text, sizeof(text), "Renderer: %llu draws skipped while their shaders compiled (%llu in total)",
                                      (unsigned long long)(skipped - reported), (unsigned long long)skipped);
                        dwg3::renderer_host::Log(text);
                        reported = skipped;
                    }
                }
#endif
            }
        }

        bool Open()
        {
            dwg3::renderer_host::StartThread(&GameWindow::Thread, this, "UI");
            std::unique_lock l(lock);
            cv.wait(l, [&] { return ready; });
            return ok;
        }
    };
    GameWindow* s_window = nullptr;

    // ---- Settings overlay (F1) and FPS counter, drawn with Xenia's Dear ImGui ----
    std::unique_ptr<xe::ui::ImmediateDrawer> s_immediateDrawer;
    std::unique_ptr<xe::ui::ImGuiDrawer> s_imgui;

    // The settings overlay's fonts: a real UI font rasterised large (Xenia's
    // own is a 10 px bitmap font, blurry when scaled up), regular + bold.
    constexpr float kOverlayFontPx = 32.0f;
    ImFont* s_fontRegular = nullptr;
    ImFont* s_fontBold = nullptr;
    ImFont* s_fontTitle = nullptr;   // headings and labels (DIN, close to the game's own)
    ImFont* s_fontGame = nullptr;    // the game's menu lettering: heavy italic (Segoe UI Bold Italic)
    bool s_fontGameItalic = false;   // true when s_fontGame is a real italic (else it is sheared)
    void LoadOverlayFonts(ImGuiIO& io)
    {
        static const char* kRegular[] = {
            "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf", "C:\\Windows\\Fonts\\tahoma.ttf",
            "/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        };
        static const char* kBold[] = {
            "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf", "C:\\Windows\\Fonts\\tahomabd.ttf",
            "/usr/share/fonts/google-noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        };
        static const ImWchar kRanges[] = { 0x0020, 0x00FF, 0x2013, 0x2026, 0x2190, 0x2193, 0 };
        auto load = [&](const char* const* list, size_t n, int detail = 1) -> ImFont* {
            for (size_t i = 0; i < n; i++)
                if (std::filesystem::exists(list[i]))
                {
                    ImFontConfig cfg;
                    cfg.OversampleH = 2;
                    cfg.OversampleV = 1;
                    if (ImFont* f = io.Fonts->AddFontFromFileTTF(list[i], kOverlayFontPx * detail, &cfg, kRanges))
                    {
                        f->Scale = 1.0f / detail;   // the same size, sharper when drawn large
                        return f;
                    }
                }
            return nullptr;
        };
        s_fontRegular = load(kRegular, sizeof(kRegular) / sizeof(kRegular[0]));
        s_fontBold = load(kBold, sizeof(kBold) / sizeof(kBold[0]));
        if (!s_fontBold)
            s_fontBold = s_fontRegular;
        static const char* kTitle[] = { "C:\\Windows\\Fonts\\bahnschrift.ttf" };
        s_fontTitle = load(kTitle, 1, 2);
        if (!s_fontTitle)
            s_fontTitle = s_fontBold;
        static const char* kGame[] = { "C:\\Windows\\Fonts\\segoeuiz.ttf" };
        s_fontGame = load(kGame, 1, 2);
        s_fontGameItalic = s_fontGame != nullptr;
        if (!s_fontGame)
            s_fontGame = s_fontBold;
        dwg3::renderer_host::Log(s_fontRegular ? "Overlay: UI font loaded" : "Overlay: no UI font found - Xenia's bitmap font");
    }
    std::atomic<bool> s_overlayOpen{ false };
    std::atomic<float> s_quitHold{ -1.0f };   // pause menu quit hint (SetQuitHold)
    class OverlayDialog;
    OverlayDialog* s_overlay = nullptr;   // UI thread only
    bool s_nisUnsupported = false;        // UI thread only

    // Achievement pop-ups and icons (UI thread only).
    constexpr double kPopupSeconds = 6.0;
    bool s_popupActive = false;
    dwg3::achievements::Achievement s_popup;
    std::chrono::steady_clock::time_point s_popupStart;
    std::map<uint32_t, std::unique_ptr<xe::ui::ImmediateTexture>> s_icons;

    xe::ui::ImmediateTexture* AchievementIcon(uint32_t imageId)
    {
        auto it = s_icons.find(imageId);
        if (it != s_icons.end())
            return it->second.get();
        std::unique_ptr<xe::ui::ImmediateTexture> texture;
        auto png = dwg3::achievements::Image(imageId);
        int w = 0, h = 0, n = 0;
        if (!png.empty() && s_immediateDrawer)
            if (stbi_uc* rgba = stbi_load_from_memory(png.data(), int(png.size()), &w, &h, &n, 4))
            {
                texture = s_immediateDrawer->CreateTexture(uint32_t(w), uint32_t(h),
                                                           xe::ui::ImmediateTextureFilter::kLinear, false, rgba);
                stbi_image_free(rgba);
            }
        auto* raw = texture.get();
        s_icons[imageId] = std::move(texture);
        return raw;
    }

    // The splash picture (splash.jpg next to the exe): faded in from black, held,
    // faded out, then the black lifts off the game - 4.5 s from the first frame
    // the window shows, while the game starts behind it (UI thread only).
    std::string s_splashPath;
    std::unique_ptr<xe::ui::ImmediateTexture> s_splash;
    int s_splashW = 0, s_splashH = 0;
    bool s_splashDone = true;
    std::chrono::steady_clock::time_point s_splashStart;
    bool s_splashStarted = false;
    constexpr float kSplashIn = 0.8f, kSplashHold = 2.6f, kSplashOut = 0.8f, kSplashLift = 0.3f;

    void LoadSplash()
    {
        if (s_splashPath.empty() || !s_immediateDrawer)
            return;
        int n = 0;
        std::ifstream f(std::filesystem::u8path(s_splashPath), std::ios::binary);
        std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (stbi_uc* rgba = file.empty() ? nullptr
                                         : stbi_load_from_memory(file.data(), int(file.size()), &s_splashW, &s_splashH, &n, 4))
        {
            s_splash = s_immediateDrawer->CreateTexture(uint32_t(s_splashW), uint32_t(s_splashH),
                                                       xe::ui::ImmediateTextureFilter::kLinear, false, rgba);
            stbi_image_free(rgba);
        }
        s_splashDone = !s_splash;
        char text[400];
        std::snprintf(text, sizeof(text), "Renderer: splash picture %s (%dx%d)%s", s_splashPath.c_str(), s_splashW, s_splashH,
                      s_splash ? "" : " - couldn't be read, not shown");
        dwg3::renderer_host::Log(text);
    }

    bool SplashActive() { return !s_splashDone; }

    void DrawSplash(ImGuiIO& io)
    {
        if (s_splashDone)
            return;
        auto now = std::chrono::steady_clock::now();
        if (!s_splashStarted)
        {
            s_splashStarted = true;
            s_splashStart = now;
        }
        float t = std::chrono::duration<float>(now - s_splashStart).count();
        const float out = kSplashIn + kSplashHold, black = out + kSplashOut;
        if (t >= black + kSplashLift)
        {
            s_splashDone = true;
            s_splash.reset();
            dwg3::renderer_host::Log("Renderer: splash picture done");
            return;
        }
        float picture = t < kSplashIn ? t / kSplashIn : t < out ? 1.0f : t < black ? 1.0f - (t - out) / kSplashOut : 0.0f;
        float backdrop = t < black ? 1.0f : 1.0f - (t - black) / kSplashLift;
        picture = picture * picture * (3 - 2 * picture);   // eased
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 size = io.DisplaySize;
        dl->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, int(backdrop * 255 + 0.5f)));
        if (picture > 0 && s_splash && s_splashW > 0 && s_splashH > 0)
        {
            // The whole picture, as large as fits, centred.
            float k = std::min(size.x / s_splashW, size.y / s_splashH);
            ImVec2 wh(s_splashW * k, s_splashH * k), p0((size.x - wh.x) * 0.5f, (size.y - wh.y) * 0.5f);
            dl->AddImage(reinterpret_cast<ImTextureID>(s_splash.get()), p0, ImVec2(p0.x + wh.x, p0.y + wh.y), ImVec2(0, 0),
                         ImVec2(1, 1), IM_COL32(255, 255, 255, int(picture * 255 + 0.5f)));
        }
    }

    bool PopupPending()
    {
        return s_popupActive || (dwg3::options::AchievementPopups() && dwg3::achievements::HasPopup());
    }

    // Post-processing from the options (UI thread).
    void ApplyPostProcessing()
    {
        xe::gpu::dwg3_film_grain = float(dwg3::options::FilmGrain()) / 100.0f;
        xe::gpu::dwg3_force_aniso = dwg3::options::AnisotropicFiltering();
#if DWG3_HAVE_D3D12
        xe::gpu::d3d12::dwg3_async_pipelines = dwg3::options::AsyncShaders();
        xe::gpu::d3d12::dwg3_brightness = dwg3::options::Brightness();
        xe::gpu::d3d12::dwg3_contrast = dwg3::options::Contrast();
        xe::gpu::d3d12::dwg3_gamma = dwg3::options::Gamma();
        xe::gpu::d3d12::dwg3_saturation = dwg3::options::Saturation();
        xe::gpu::d3d12::dwg3_screen_filter = dwg3::options::ScreenFilter();
        xe::gpu::d3d12::dwg3_screen_filter_strength = dwg3::options::ScreenFilterStrength();
#endif
        if (!s_graphics)
            return;
        if (auto* cp = s_graphics->command_processor())
            cp->SetDesiredSwapPostEffect(xe::gpu::CommandProcessor::SwapPostEffect(dwg3::options::Antialiasing()));
        if (auto* presenter = s_graphics->presenter())
        {
            auto config = presenter->GetGuestOutputPaintConfigFromUIThread();
            config.SetEffect(xe::ui::Presenter::GuestOutputPaintConfig::Effect(dwg3::options::Filter()));
            config.SetNisSharpness(float(dwg3::options::Sharpness()) / 100.0f);
            presenter->SetGuestOutputPaintConfigFromUIThread(config);
            s_nisUnsupported = !presenter->IsNisSupported();
        }
    }

    class OverlayDialog final : public xe::ui::ImGuiDialog
    {
    public:
        explicit OverlayDialog(xe::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

    protected:
        void OnClose() override { s_overlay = nullptr; }

        void OnDraw(ImGuiIO& io) override
        {
            // Readable at any window size (Xenia's font is 10 px).
            float scale = std::max(1.5f, io.DisplaySize.y / 540.0f);
            // Text the size Xenia's 10 px font had at this scale (a touch larger
            // for the UI font's shorter letters).
            io.FontGlobalScale = s_fontRegular ? scale * 11.0f / kOverlayFontPx : scale;
            if (s_fontRegular)
                io.FontDefault = s_fontRegular;

            UpdateFps();
            DrawSplash(io);
            if (dwg3::options::ShowFps())
            {
                ImGui::SetNextWindowPos(ImVec2(8 * scale, 8 * scale));
                ImGui::SetNextWindowBgAlpha(0.45f);
                ImGui::Begin("##fps", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav);
                ImGui::TextColored(ImVec4(0.15f, 0.75f, 0.80f, 1.0f), "%.0f FPS", fps_);   // teal, as the launcher
                ImGui::End();
            }

            DrawPopup(io, scale);

            if (dwg3::textentry::Active())
            {
                FeedPad(io, false);
                DrawTextEntry(io, scale);
            }
            else if (s_overlayOpen)
            {
                FeedPad(io);
                DrawSettings(io, scale);
            }
            else
            {
                s_settingsShown = false;
                DrawQuitHint(io, scale);
                DrawPhoto(io, scale);
            }

            // The chosen faction's colours: every corner of everything just drawn (pictures are white: they stay).
            if (dwg3::factions::Current())
                for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
                    if (w->Active)
                        for (ImDrawVert& v : w->DrawList->VtxBuffer)
                            v.col = dwg3::factions::Map(v.col);

            if (!dwg3::textentry::Active() && !s_overlayOpen && !dwg3::options::ShowFps() && !PopupPending() && s_quitHold < 0 &&
                !SplashActive() &&
                !dwg3::photo::Active() && dwg3::photo::Toast().empty())
                Close();
        }

    private:
        // Controller navigation for the F1 menu: every connected controller drives it
        // (d-pad or left stick move; left / right change the lit option, as in the
        // game's menus; right or A goes from the ring to the options, B back to the
        // ring, then closes; down past the last one reaches the buttons at the foot;
        // LB / RB change section; right stick scrolls). Back +
        // Start opens and closes it (input.cpp).
        static inline int s_tabCurrent = 0, s_tabRequest = -1, s_tabCount = 1;
        static inline uint16_t s_padPrev = 0;
        static inline bool s_padFocus = false, s_settingsShown = false;
        static inline int s_rowStep = 0;            // left / right on the lit option, this frame
        static inline int s_focusRow = 0, s_focusSection = 0;   // frames left to move the cursor there
        static inline int s_sectionLit = -1;        // the ring's section under the cursor
        static inline bool s_inOptions = false;     // the cursor is in the options panel
        // The stops the controller makes going down: each option (and each line of the
        // key list), then the buttons at the foot. A stop can hold several items side by side.
        static inline int s_stopNow = -1, s_stopCount = 0;      // being drawn; last frame's number of them
        static inline int s_stopOn = -1, s_colOn = 0, s_colsOn = 1;   // where the cursor is
        static inline int s_stopWant = -1, s_colWant = 0;       // where it goes this frame
        static inline int s_pendingVert = 0;
        static inline bool s_footFromRing = false;
        static inline float s_padScroll = 0;

        static inline uint16_t s_entryPressed = 0;   // buttons just pressed, for the text entry screen
        static inline bool s_entryArmed = false;     // false until the button that opened it is let go

        // menu = false: the text entry screen, which has its own buttons.
        static void FeedPad(ImGuiIO& io, bool menu = true)
        {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
            io.KeyRepeatDelay = 0.45f;   // a slow tap moves one row, not two
            dwg3::HostPadState p;
            if (dwg3::OverlayPadState(p))
                io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
            else
                io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
            if (menu)
                s_entryArmed = false;
            else if (!s_entryArmed)
            {
                s_entryArmed = p.buttons == 0;
                p = {};
            }
            // Which way the d-pad or the left stick points: one axis at a time, so pushing
            // the stick down a little crooked doesn't also change an option.
            static int s_side = 0, s_vert = 0;
            static double s_sideNext = 0, s_vertNext = 0;
            const int reachX = s_side ? 11000 : 17000, reachY = s_vert ? 11000 : 17000;
            const bool mostlyX = std::abs(int(p.lx)) > std::abs(int(p.ly));
            int vert = (p.buttons & 0x0002) ? 1 : (p.buttons & 0x0001) ? -1
                       : !mostlyX && p.ly < -reachY ? 1 : !mostlyX && p.ly > reachY ? -1 : 0;
            int side = vert ? 0 : (p.buttons & 0x0004) ? -1 : (p.buttons & 0x0008) ? 1
                       : mostlyX && p.lx < -reachX ? -1 : mostlyX && p.lx > reachX ? 1 : 0;
            // One step when it is pressed, then repeats while held.
            const double time = ImGui::GetTime();
            auto step = [time](int now, int& before, double& next, double repeat) {
                bool fresh = now != before, go = now && (fresh || time >= next);
                if (go || fresh)
                    next = time + (fresh ? 0.4 : repeat);
                before = now;
                return go ? now : 0;
            };
            const bool sideFresh = side != s_side;
            const int goSide = step(side, s_side, s_sideNext, 0.09), goVert = step(vert, s_vert, s_vertNext, 0.12);

            // The menu has its own order: the ring, the options from top to bottom, the
            // buttons at the foot. ImGui picks whatever is nearest on the screen, which
            // jumped between them; it only moves inside an open list, a pop-up, a slider
            // being dragged and the text entry screen.
            const bool free = menu && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
            s_rowStep = 0;
            if (free && (goSide || goVert || p.buttons))
            {
                ImGui::GetCurrentContext()->NavDisableHighlight = false;   // the controller's cursor, not the mouse's
                ImGui::GetCurrentContext()->NavDisableMouseHover = true;
            }
            if (free && s_focusRow > 0)
            {
                if (goVert)
                    s_pendingVert = goVert;   // still on its way into the options: move once there
            }
            else if (free)
            {
                const int down = goVert ? goVert : s_pendingVert, foot = s_stopCount - 1;
                s_pendingVert = 0;
                if (s_sectionLit >= 0 || s_focusSection > 0 || s_stopOn < 0)   // the ring (or nowhere: back to it)
                {
                    if (s_sectionLit < 0 && !s_focusSection)
                    {
                        if (down || goSide)
                            s_focusSection = 2;
                    }
                    else if (down > 0 && s_tabCurrent == s_tabCount - 1)
                    {
                        s_focusSection = 0;
                        s_stopWant = foot, s_colWant = 0, s_footFromRing = true;
                    }
                    else if (down && s_tabCurrent + down >= 0)
                    {
                        s_tabCurrent += down;
                        s_focusSection = 2;
                    }
                    else if (goSide > 0 && sideFresh)
                        s_focusRow = 2;
                }
                else if (down)
                {
                    if (down < 0 && s_stopOn == foot && (s_footFromRing || foot == 0))
                        s_focusSection = 2;
                    else if (s_stopOn + down >= 0 && s_stopOn + down <= foot)
                    {
                        s_stopWant = s_stopOn + down, s_colWant = s_stopOn == foot ? 0 : s_colOn;
                        s_footFromRing = false;
                    }
                }
                else if (goSide && s_rowFocusNext)
                    s_rowStep = goSide;
                else if (goSide)
                    s_stopWant = s_stopOn, s_colWant = std::clamp(s_colOn + goSide, 0, s_colsOn - 1);
            }
            const bool guided = menu && !free;
            io.AddKeyEvent(ImGuiKey_GamepadFaceDown, (p.buttons & 0x1000) != 0);
            io.AddKeyEvent(ImGuiKey_GamepadFaceRight, menu && (p.buttons & 0x2000) != 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (guided || !menu) && goVert < 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (guided || !menu) && goVert > 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (guided || !menu) && goSide < 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (guided || !menu) && goSide > 0);
            // The right stick scrolls the options (a list that is open: as the mouse wheel).
            s_padScroll = free && std::abs(int(p.ry)) > 9000 ? -p.ry / 32767.0f * ImGui::GetFontSize() * 40 * io.DeltaTime : 0.0f;
            if (!free && std::abs(int(p.ry)) > 9000)
                io.AddMouseWheelEvent(0, p.ry / 32767.0f * 0.35f);

            uint16_t pressed = p.buttons & ~s_padPrev;
            s_padPrev = p.buttons;
            s_entryPressed = menu ? 0 : pressed;
            if (!menu)
                return;
            if (pressed & 0x0100)   // LB
                s_tabRequest = (s_tabCurrent + s_tabCount - 1) % s_tabCount;
            if (pressed & 0x0200)   // RB
                s_tabRequest = (s_tabCurrent + 1) % s_tabCount;
            if (pressed & 0x0300)
                s_focusSection = 2;
            // B with nothing open or being edited: back to the ring, or close the menu.
            if ((pressed & 0x2000) && free)
            {
                if (s_inOptions || s_stopOn >= 0)
                    s_focusSection = 2;
                else
                    dwg3::renderer::ToggleOverlay();
            }
            if (pressed)
                s_padFocus = true;
        }

        void UpdateFps()
        {
            auto now = std::chrono::steady_clock::now();
            uint32_t frames = s_graphics && s_graphics->command_processor() ? s_graphics->command_processor()->dwg3_swap_count() : 0;
            double dt = std::chrono::duration<double>(now - fpsStart_).count();
            if (dt >= 0.5)
            {
                fps_ = (frames - fpsFrames_) / dt;
                fpsFrames_ = frames;
                fpsStart_ = now;
            }
        }

        void DrawPopup(ImGuiIO& io, float scale)
        {
            if (!s_popupActive)
            {
                if (!dwg3::options::AchievementPopups())
                {
                    dwg3::achievements::Achievement skip;
                    while (dwg3::achievements::PopPopup(skip)) {}
                    return;
                }
                if (!dwg3::achievements::PopPopup(s_popup))
                    return;
                s_popupActive = true;
                s_popupStart = std::chrono::steady_clock::now();
            }
            double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_popupStart).count();
            if (t >= kPopupSeconds)
            {
                s_popupActive = false;
                return;
            }
            float alpha = float(std::min({ t / 0.3, (kPopupSeconds - t) / 0.5, 1.0 }));
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2 * scale);   // a teal edge (as the launcher)
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.15f, 0.75f, 0.80f, 0.9f));
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 24 * scale), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
            ImGui::SetNextWindowBgAlpha(0.85f);
            ImGui::Begin("##achievement", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoSavedSettings);
            if (auto* icon = AchievementIcon(s_popup.imageId))
            {
                float size = 40 * scale;
                ImGui::Image(reinterpret_cast<ImTextureID>(icon), ImVec2(size, size));
                ImGui::SameLine();
            }
            ImGui::BeginGroup();
            ImGui::TextColored(ImVec4(0.15f, 0.75f, 0.80f, 1.0f), "Achievement unlocked - %uG", s_popup.gamerscore);
            ImGui::TextUnformatted(s_popup.name.c_str());
            if (!s_popup.description.empty())
                ImGui::TextDisabled("%s", s_popup.description.c_str());
            ImGui::EndGroup();
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(3);
        }

        void DrawAchievements(float scale)
        {
            auto list = dwg3::achievements::List();
            if (list.empty())
            {
                ImGui::TextDisabled("No achievement data found in default.xex");
                return;
            }
            uint32_t unlocked = 0, score = 0, total = 0;
            for (auto& a : list)
            {
                total += a.gamerscore;
                if (a.unlocked)
                {
                    unlocked++;
                    score += a.gamerscore;
                }
            }
            BeginRows("achievements");
            char summary[64];
            std::snprintf(summary, sizeof(summary), "%u of %zu   %u / %uG", unlocked, list.size(), score, total);
            Row("Unlocked");
            {
                // A bar for the score under the count.
                ImVec2 at(s_valueX, s_rowAt.y - ImGui::GetFontSize() * 0.12f);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddText(ImVec2(s_valueX + (s_valueW - ImGui::CalcTextSize(summary).x) * 0.5f, s_rowAt.y - ImGui::GetFontSize() * 1.48f),
                            kWhite, summary);
                if (total)
                    dl->AddLine(at, ImVec2(at.x + s_valueW * score / total, at.y), kTealLit, std::max(2.0f, ImGui::GetFontSize() * 0.15f));
            }
            bool popups = dwg3::options::AchievementPopups();
            if (RowCheck("Pop-ups", &popups, "Shows a pop-up when you unlock an achievement."))
                dwg3::options::SetAchievementPopups(popups);
            EndRows();
            ImGui::Spacing();
            ImGui::BeginChild("##achievements", ImVec2(0, 0), true, ImGuiWindowFlags_NoNav);
            Scroll();
            for (auto& a : list)
            {
                if (auto* icon = AchievementIcon(a.imageId))
                {
                    ImVec4 tint = a.unlocked ? ImVec4(1, 1, 1, 1) : ImVec4(0.35f, 0.35f, 0.35f, 1);
                    ImGui::Image(reinterpret_cast<ImTextureID>(icon), ImVec2(28 * scale, 28 * scale), ImVec2(0, 0),
                                 ImVec2(1, 1), tint);
                    ImGui::SameLine();
                }
                ImGui::BeginGroup();
                bool hide = !a.unlocked && a.secret;
                if (a.unlocked)
                    ImGui::Text("%s  (%uG)", a.name.c_str(), a.gamerscore);
                else
                    ImGui::TextDisabled("%s  (%uG)", hide ? "Secret achievement" : a.name.c_str(), a.gamerscore);
                const std::string& text = a.unlocked ? a.description : a.lockedDescription;
                if (!hide && !text.empty())
                    ImGui::TextDisabled("%s", text.c_str());
                if (a.unlocked && a.unlockTime)
                {
                    std::time_t t = std::time_t(a.unlockTime);
                    char when[32] = {};
                    if (std::tm* tm = std::localtime(&t))
                        std::strftime(when, sizeof(when), "%d %b %Y %H:%M", tm);
                    ImGui::TextDisabled("Unlocked %s", when);
                }
                ImGui::EndGroup();
            }
            ImGui::EndChild();
        }

        static void Scroll()   // the right stick, in the window being drawn
        {
            if (s_padScroll != 0)
                ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + s_padScroll, 0.0f, ImGui::GetScrollMaxY()));
        }

        // Keyboard bindings: click an action, press a key. Right click clears it.
        static void DrawKeyboard()
        {
            namespace kb = dwg3::keybinds;
            static int capture = -1;
            static bool held[kb::kKeyCount];
            const bool openKeys = ImGui::CollapsingHeader("Keyboard and mouse bindings");
            Stop();
            if (!openKeys)
            {
                capture = -1;
                return;
            }
#if XE_PLATFORM_WIN32
            if (capture >= 0)
            {
                // The first key that goes down after the click (keys already held,
                // like the Enter that pressed the button, don't count).
                for (int k = 0; k < kb::kKeyCount; k++)
                {
                    bool down = (GetAsyncKeyState(kb::kKeys[k].vk) & 0x8000) != 0;
                    if (down && !held[k] && capture >= 0)
                    {
                        dwg3::options::SetKeyBinding(capture, kb::kKeys[k].name);
                        capture = -1;
                    }
                    held[k] = down;
                }
            }
#endif
            if (ImGui::BeginTable("keys", 4, ImGuiTableFlags_SizingFixedFit))
            {
                for (int i = 0; i < kb::kActionCount; i++)
                {
                    if (i % 2 == 0)
                        ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(kb::kActions[i].label);
                    ImGui::TableNextColumn();
                    std::string keys = dwg3::options::KeyBinding(i);
                    std::string text = capture == i ? "Press a key..." : keys.empty() ? "NONE" : keys;
                    text += "##key" + std::to_string(i);
                    if (ImGui::Button(text.c_str(), ImVec2(ImGui::GetFontSize() * 9, 0)))
                    {
                        capture = capture == i ? -1 : i;
#if XE_PLATFORM_WIN32
                        for (int k = 0; k < kb::kKeyCount; k++)
                            held[k] = (GetAsyncKeyState(kb::kKeys[k].vk) & 0x8000) != 0;
#endif
                    }
                    Stop(i % 2);
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                    {
                        dwg3::options::SetKeyBinding(i, "NONE");
                        capture = -1;
                    }
                }
                ImGui::EndTable();
            }
            // Mouse buttons: each presses a controller button.
            ImGui::Spacing();
            ImGui::TextDisabled("Mouse buttons");
            if (ImGui::BeginTable("mouse", 4, ImGuiTableFlags_SizingFixedFit))
            {
                for (int b = 0; b < 5; b++)
                {
                    if (b % 2 == 0)
                        ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(kb::kMouseButtons[b].label);
                    ImGui::TableNextColumn();
                    std::string bound = dwg3::options::MouseBinding(b);
                    int pick = 0;
                    for (int c = 0; c < kb::kPadChoiceCount; c++)
                        if (bound == kb::kPadChoices[c].name)
                            pick = c;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
                    std::string id = "##mouse" + std::to_string(b);
                    const bool openList = ImGui::BeginCombo(id.c_str(), kb::kPadChoices[pick].label);
                    if (!openList)
                        Stop(b % 2);
                    else
                    {
                        if (b % 2 == 0)
                            s_stopNow++;   // counted, so the order doesn't shift while the list is open
                        for (int c = 0; c < kb::kPadChoiceCount; c++)
                            if (ImGui::Selectable(kb::kPadChoices[c].label, c == pick))
                                dwg3::options::SetMouseBinding(b, kb::kPadChoices[c].name);
                        ImGui::EndCombo();
                    }
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Reset keyboard and mouse to defaults"))
            {
                for (int i = 0; i < kb::kActionCount; i++)
                    dwg3::options::SetKeyBinding(i, kb::kActions[i].fallback);
                for (int b = 0; b < 5; b++)
                    dwg3::options::SetMouseBinding(b, kb::kMouseButtons[b].fallback);
                capture = -1;
            }
            Stop();
            ImGui::SameLine();
            ImGui::TextDisabled("Click, then press a key; right click clears. Two keys: dwg3.ini key_* = Q, F");
        }

        // Photo mode's controls (bottom left) and messages such as "Screenshot saved"
        // (top middle). Screenshots are taken from the game's output, without these.
        static void DrawPhoto(ImGuiIO& io, float scale)
        {
            std::string toast = dwg3::photo::Toast();
            auto st = dwg3::photo::GetStatus();
            if (!st.active && toast.empty())
                return;
            ApplyStyle(scale);
            float em = ImGui::GetFontSize();
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
            if (!toast.empty())
            {
                ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, em * 1.5f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
                ImGui::SetNextWindowBgAlpha(0.85f);
                ImGui::Begin("##toast", nullptr, flags);
                ImGui::TextUnformatted(toast.c_str());
                ImGui::End();
            }
            if (!st.active)
                return;
            ImGui::SetNextWindowPos(ImVec2(em, io.DisplaySize.y - em), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
            ImGui::SetNextWindowBgAlpha(0.55f);
            ImGui::Begin("##photo", nullptr, flags);
            ImGui::TextColored(ImVec4(0.15f, 0.75f, 0.80f, 1.0f), "PHOTO MODE");
            ImGui::SameLine();
            ImGui::TextDisabled("  FOV %.0f%s", st.fov, st.fast ? "  - fast" : "");
            ImGui::Spacing();
            auto row = [](const char* what, const char* keys, const char* pad) {
                ImGui::TextUnformatted(what);
                ImGui::SameLine(ImGui::GetFontSize() * 7);
                ImGui::TextDisabled("%s", keys);
                ImGui::SameLine(ImGui::GetFontSize() * 17);
                ImGui::TextDisabled("%s", pad);
            };
            row("Move", "WASD", "Left stick");
            row("Look", "Mouse", "Right stick");
            row("Up / down", "E / Q", "RB / LB");
            row("Faster", "Hold Shift", "Hold L3");
            row("Zoom in / out", "Left / right click", "RT / LT");
            row(st.hudHidden ? "Show HUD" : "Hide HUD", "Y", "Y");
            row("Screenshot", "Space or F12", "A");
            row("Reset camera", "X", "X");
            row("Exit", "Esc or F5", "B or L3 + R3");
            ImGui::End();
        }

        // Pause menu: "Hold Back to quit to desktop", with the hold's progress.
        static void DrawQuitHint(ImGuiIO& io, float scale)
        {
            float progress = s_quitHold;
            if (progress < 0)
                return;
            ApplyStyle(scale);
            float em = ImGui::GetFontSize();
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - em * 2.5f), ImGuiCond_Always,
                                    ImVec2(0.5f, 1.0f));
            ImGui::SetNextWindowBgAlpha(progress > 0 ? 0.9f : 0.6f);
            ImGui::Begin("##quit", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
            // A small "exit door" icon: a frame with an arrow out of it.
            ImDrawList* draw = ImGui::GetWindowDrawList();
            ImVec2 p = ImGui::GetCursorScreenPos();
            float s = em, t = std::max(1.0f, em * 0.09f);
            ImU32 col = ImGui::GetColorU32(progress > 0 ? ImVec4(0.15f, 0.75f, 0.80f, 1.0f) : ImVec4(0.92f, 0.92f, 0.93f, 1.0f));
            draw->AddLine(ImVec2(p.x + s * 0.55f, p.y + s * 0.1f), ImVec2(p.x + s * 0.1f, p.y + s * 0.1f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.1f, p.y + s * 0.1f), ImVec2(p.x + s * 0.1f, p.y + s * 0.9f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.1f, p.y + s * 0.9f), ImVec2(p.x + s * 0.55f, p.y + s * 0.9f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.38f, p.y + s * 0.5f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.75f, p.y + s * 0.3f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.75f, p.y + s * 0.7f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            ImGui::Dummy(ImVec2(s, s));
            ImGui::SameLine();
            auto pads = dwg3::ConnectedControllers();
            bool keyboard = std::all_of(pads.begin(), pads.end(), [](const std::string& n) { return n.empty(); });
            ImGui::Text("Hold %s to quit to desktop", keyboard ? "Backspace" : "Back");
            if (progress > 0)
            {
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.15f, 0.75f, 0.80f, 1.0f));
                ImGui::ProgressBar(std::min(progress, 1.0f), ImVec2(-FLT_MIN, em * 0.3f), "");
                ImGui::PopStyleColor();
            }
            ImGui::End();
        }

        // ---- Settings window (F1) ----
        // Tabs of label / control rows; longer explanations are in (?) tooltips.

        // The overlay's look; sizes follow the font scale (the text is scaled
        // with FontGlobalScale, which leaves padding and rounding alone).
        static void ApplyStyle(float scale)
        {
            static float applied = 0;
            if (applied == scale)
                return;
            applied = scale;
            ImGuiStyle& st = ImGui::GetStyle();
            st = ImGuiStyle();
            // Square and thin-lined, as the game's own menus.
            st.WindowRounding = 0;
            st.ChildRounding = 0;
            st.FrameRounding = 0;
            st.PopupRounding = 0;
            st.GrabRounding = 0;
            st.TabRounding = 0;
            st.ScrollbarRounding = 0;
            st.ScrollbarSize = 8;
            st.PopupBorderSize = 1;
            st.WindowBorderSize = 0;
            st.FrameBorderSize = 0;
            st.WindowPadding = ImVec2(14, 12);
            st.FramePadding = ImVec2(8, 4);
            st.ItemSpacing = ImVec2(10, 6);
            st.ItemInnerSpacing = ImVec2(6, 4);
            st.WindowTitleAlign = ImVec2(0.0f, 0.5f);
            ImVec4* c = st.Colors;
            // Navy panels, silver-blue frames, the red of the game's chosen item (as launcher/theme.h).
            auto rgb = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
            const ImVec4 bg = rgb(12, 22, 54, 0.98f), panel = rgb(24, 40, 84), panelHi = rgb(128, 30, 52),
                         accent = rgb(228, 38, 76), accentHi = rgb(255, 112, 140), text = rgb(244, 246, 248),
                         dim = rgb(168, 186, 220),   // as launcher/theme.h
                         deep = rgb(150, 20, 50);    // dark red: light text stays readable on it
            c[ImGuiCol_Text] = text;
            c[ImGuiCol_TextDisabled] = dim;
            c[ImGuiCol_WindowBg] = bg;
            c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_PopupBg] = rgb(14, 26, 62, 0.98f);
            c[ImGuiCol_Border] = rgb(150, 184, 244, 0.85f);
            c[ImGuiCol_FrameBg] = panel;
            c[ImGuiCol_FrameBgHovered] = panelHi;
            c[ImGuiCol_FrameBgActive] = panelHi;
            c[ImGuiCol_TitleBg] = bg;
            c[ImGuiCol_TitleBgActive] = bg;
            c[ImGuiCol_TitleBgCollapsed] = bg;
            c[ImGuiCol_CheckMark] = accentHi;
            c[ImGuiCol_SliderGrab] = accent;
            c[ImGuiCol_SliderGrabActive] = accentHi;
            c[ImGuiCol_Button] = panel;
            c[ImGuiCol_ButtonHovered] = panelHi;
            c[ImGuiCol_ButtonActive] = deep;
            c[ImGuiCol_Header] = panel;
            c[ImGuiCol_HeaderHovered] = panelHi;
            c[ImGuiCol_HeaderActive] = deep;
            c[ImGuiCol_Separator] = rgb(60, 92, 160);
            c[ImGuiCol_Tab] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_TabHovered] = panelHi;
            c[ImGuiCol_TabActive] = deep;
            c[ImGuiCol_TabUnfocused] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_TabUnfocusedActive] = deep;
            c[ImGuiCol_PlotHistogram] = accent;
            c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_ScrollbarGrab] = panel;
            c[ImGuiCol_ScrollbarGrabHovered] = panelHi;
            c[ImGuiCol_ScrollbarGrabActive] = accent;
            c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
            c[ImGuiCol_NavHighlight] = accentHi;   // the controller's cursor
            st.ScaleAllSizes(scale / 1.5f);
        }

        // ---- Drawing in the style of the game's Briefing and Load screens ----
        // Brushed silver pages, dark slanted bands, bold italic outlined lettering, a red
        // glowing blade on the chosen item and dark pills for the help line and prompts.
        // (kTeal / kTealLit are the accent: here the game's red.)
        static constexpr ImU32 kTeal = IM_COL32(228, 38, 76, 255), kTealLit = IM_COL32(255, 112, 140, 255),
                               kWhite = IM_COL32(244, 246, 248, 255), kGrey = IM_COL32(186, 190, 196, 255),
                               kInk = IM_COL32(36, 38, 44, 255), kInkSoft = IM_COL32(58, 62, 70, 255),
                               kSilverHi = IM_COL32(240, 244, 250, 255), kSilverLo = IM_COL32(172, 184, 204, 255),
                               kPanel = IM_COL32(10, 17, 38, 255), kPanelHi = IM_COL32(26, 44, 88, 255),
                               // The Gundam's own colours, and the gold of the game's pilot names and stat bars.
                               kBlue = IM_COL32(36, 92, 200, 255), kNavy = IM_COL32(12, 22, 54, 255),
                               kGold = IM_COL32(255, 208, 64, 255), kGreen = IM_COL32(70, 226, 132, 255);
        // Each section has a colour of its own (as the launcher's, launcher/menu_ui.h).
        static inline ImU32 s_accent = IM_COL32(58, 134, 255, 255);   // the open section's
        static ImU32 Accent(const char* section)
        {
            static const std::pair<const char*, ImU32> kColours[] = {
                { "General", IM_COL32(58, 134, 255, 255) },     { "Display", IM_COL32(28, 200, 220, 255) },
                { "Graphics", IM_COL32(170, 100, 255, 255) },   { "Performance", IM_COL32(255, 150, 36, 255) },
                { "Controls", IM_COL32(62, 210, 116, 255) },    { "Cheats", IM_COL32(255, 74, 110, 255) },
                { "Achievements", IM_COL32(255, 208, 64, 255) },
            };
            for (auto& [name, colour] : kColours)
                if (!std::strcmp(section, name))
                    return colour;
            return kColours[0].second;
        }
        // A slanted stripe, leaning as the heading's band does.
        static void Slash(ImDrawList* dl, float x, float y, float w, float h, float lean, ImU32 col)
        {
            ImVec2 p[4] = { ImVec2(x + lean, y), ImVec2(x + lean + w, y), ImVec2(x + w, y + h), ImVec2(x, y + h) };
            dl->AddConvexPolyFilled(p, 4, col);
        }
        // Warning stripes, as on a hangar's floor.
        static void Hazard(ImDrawList* dl, ImVec2 lo, ImVec2 hi)
        {
            float h = hi.y - lo.y;
            dl->PushClipRect(lo, hi, true);
            dl->AddRectFilled(lo, hi, IM_COL32(24, 24, 28, 255));
            for (float x = lo.x - h; x < hi.x + h; x += h * 2.4f)
                Slash(dl, x, lo.y, h * 1.2f, h, h, kGold);
            dl->PopClipRect();
        }
        // The game's stat bar: a slanted trough, filled from yellow to orange.
        static void Gauge(ImDrawList* dl, float x0, float x1, float y, float h, float full, bool lit)
        {
            const float lean = h * 0.9f, w = x1 - x0, top = y - h * 0.5f;
            Slash(dl, x0 - lean * 0.5f, top, w, h, lean, IM_COL32(0, 0, 0, 160));
            if (full > 0.001f)
            {
                int v0 = dl->VtxBuffer.Size;
                Slash(dl, x0 - lean * 0.5f, top, w * full, h, lean, IM_COL32_WHITE);
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(x0, y), ImVec2(x1, y),
                                                              IM_COL32(255, 236, 120, 255), IM_COL32(255, 112, 24, 255));
                dl->AddLine(ImVec2(x0 + lean * 0.4f, top + h * 0.24f), ImVec2(x0 + w * full + lean * 0.2f, top + h * 0.24f),
                            IM_COL32(255, 255, 255, 140), std::max(1.0f, h * 0.16f));
            }
            for (int i = 1; i < 10; i++)
                dl->AddLine(ImVec2(x0 + w * i / 10 + lean * 0.5f, top), ImVec2(x0 + w * i / 10 - lean * 0.5f, top + h), IM_COL32(0, 0, 0, 70), 1);
            ImVec2 p[4] = { ImVec2(x0 + lean * 0.5f, top), ImVec2(x1 + lean * 0.5f, top), ImVec2(x1 - lean * 0.5f, top + h), ImVec2(x0 - lean * 0.5f, top + h) };
            dl->AddPolyline(p, 4, lit ? IM_COL32(255, 214, 224, 230) : IM_COL32(96, 122, 176, 230), ImDrawFlags_Closed, std::max(1.0f, h * 0.08f));
        }
        // A lamp before On / Off, as on a cockpit's panel.
        static void Lamp(ImDrawList* dl, ImVec2 c, float r, bool on)
        {
            for (int i = 3; on && i > 0; i--)
                dl->AddCircleFilled(c, r * (1 + i * 0.5f), Fade(kGreen, 0.14f), 32);
            dl->AddCircleFilled(c, r, on ? kGreen : IM_COL32(40, 52, 84, 255), 32);
            dl->AddCircle(c, r, on ? IM_COL32(220, 255, 232, 255) : IM_COL32(100, 118, 160, 255), 32, std::max(1.0f, r * 0.24f));
        }
        static ImU32 Fade(ImU32 c, float a)
        {
            return (c & ~IM_COL32_A_MASK) | (ImU32(((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f)) << IM_COL32_A_SHIFT);
        }
        static ImFont* GameFont() { return s_fontGame ? s_fontGame : ImGui::GetFont(); }
        // Lean everything drawn since v0 to the right (italic) about the baseline.
        static void Lean(ImDrawList* dl, int v0, float baseY, float k)
        {
            for (int i = v0; i < dl->VtxBuffer.Size; i++)
                dl->VtxBuffer[i].pos.x += (baseY - dl->VtxBuffer[i].pos.y) * k;
        }
        // The game's lettering: bold italic, a dark outline, and a glow when chosen.
        static void GameText(ImDrawList* dl, float size, ImVec2 at, ImU32 fill, const char* text, ImU32 outline = 0,
                             ImU32 glow = 0)
        {
            ImFont* font = GameFont();
            const float k = s_fontGameItalic ? 0.0f : 0.2f, base = at.y + size, u = std::max(1.0f, size / 22.0f);
            int v0 = dl->VtxBuffer.Size;
            if (glow)
                for (int g = 0; g < 12; g++)
                {
                    float a = g * 3.14159265f / 6;
                    dl->AddText(font, size, ImVec2(at.x + std::cos(a) * 3.2f * u, at.y + std::sin(a) * 3.2f * u), Fade(glow, 0.16f), text);
                }
            if (outline)
                for (int g = 0; g < 8; g++)
                {
                    float a = g * 3.14159265f / 4;
                    dl->AddText(font, size, ImVec2(at.x + std::cos(a) * 1.6f * u, at.y + std::sin(a) * 1.6f * u), outline, text);
                }
            dl->AddText(font, size, at, fill, text);
            if (k)
                Lean(dl, v0, base, k);
        }
        // The red blade behind a chosen item: a point at the left, a slanted right end,
        // bright at the top edge and fading into the glow around it.
        static void Blade(ImDrawList* dl, ImVec2 lo, ImVec2 hi, float a = 1.0f)
        {
            float h = hi.y - lo.y, tip = h * 0.55f, mid = (lo.y + hi.y) * 0.5f;
            for (int g = 3; g > 0; g--)
            {
                float e = h * 0.16f * g;
                ImVec2 q[5] = { ImVec2(lo.x - e, mid), ImVec2(lo.x + tip - e * 0.5f, lo.y - e), ImVec2(hi.x + e, lo.y - e),
                                ImVec2(hi.x - tip * 0.6f + e, hi.y + e), ImVec2(lo.x + tip - e * 0.5f, hi.y + e) };
                dl->AddConvexPolyFilled(q, 5, Fade(kTeal, 0.10f * a));
            }
            ImVec2 p[5] = { ImVec2(lo.x, mid), ImVec2(lo.x + tip, lo.y), ImVec2(hi.x, lo.y), ImVec2(hi.x - tip * 0.6f, hi.y),
                            ImVec2(lo.x + tip, hi.y) };
            int v0 = dl->VtxBuffer.Size;
            dl->AddConvexPolyFilled(p, 5, Fade(IM_COL32_WHITE, a));   // (the shading keeps this alpha)
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(lo.x, lo.y), ImVec2(lo.x, hi.y),
                                                          Fade(IM_COL32(255, 96, 128, 255), a), Fade(IM_COL32(196, 18, 58, 255), a));
            dl->AddLine(ImVec2(lo.x + tip, lo.y + 1), ImVec2(hi.x, lo.y + 1), Fade(IM_COL32(255, 200, 212, 255), a), 1.5f);
            Slash(dl, hi.x - tip * 0.6f - h * 0.22f, lo.y, h * 0.22f, h, tip * 0.6f, Fade(kGold, a));   // a gold tip
        }
        // The thin rule under an item: along, a short step down, then on.
        static void Kinked(ImDrawList* dl, float x0, float x1, float y, float em, ImU32 col)
        {
            float k0 = x0 + (x1 - x0) * 0.18f;
            ImVec2 p[4] = { ImVec2(x0, y - em * 0.28f), ImVec2(k0, y - em * 0.28f), ImVec2(k0 + em * 0.28f, y), ImVec2(x1, y) };
            dl->AddPolyline(p, 4, col, 0, std::max(1.0f, em / 13.0f));
        }
        // A flat-topped hexagon outline, for the page's faint pattern.
        static void Hexagon(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float t)
        {
            ImVec2 p[6];
            for (int i = 0; i < 6; i++)
                p[i] = ImVec2(c.x + std::cos(i * 3.14159265f / 3) * r, c.y + std::sin(i * 3.14159265f / 3) * r);
            dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, t);
        }
        // A dark pill with pointed ends (the game's help line and prompts).
        static void Pill(ImDrawList* dl, ImVec2 lo, ImVec2 hi)
        {
            float h = hi.y - lo.y, mid = (lo.y + hi.y) * 0.5f, t = h * 0.42f;
            ImVec2 p[6] = { ImVec2(lo.x, mid), ImVec2(lo.x + t, lo.y), ImVec2(hi.x - t, lo.y), ImVec2(hi.x, mid), ImVec2(hi.x - t, hi.y),
                            ImVec2(lo.x + t, hi.y) };
            int v0 = dl->VtxBuffer.Size;
            dl->AddConvexPolyFilled(p, 6, IM_COL32_WHITE);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, lo, ImVec2(lo.x, hi.y), IM_COL32(44, 78, 156, 250),
                                                          IM_COL32(12, 24, 62, 250));
            dl->AddPolyline(p, 6, IM_COL32(150, 184, 244, 255), ImDrawFlags_Closed, std::max(1.0f, h / 22.0f));
        }
        static ImFont* TitleFont() { return s_fontTitle ? s_fontTitle : ImGui::GetFont(); }
        static std::string Upper(const char* text)
        {
            std::string out(text);
            for (auto& c : out)
                if (c >= 'a' && c <= 'z')
                    c -= 32;
            return out;
        }
        static ImVec2 Measure(ImFont* font, float size, const char* text, float wrap = 0)
        {
            return font->CalcTextSizeA(size, FLT_MAX, wrap, text);
        }
        // Letter-spaced text; returns its width.
        static float Spaced(ImDrawList* dl, ImFont* font, float size, ImVec2 at, ImU32 col, const char* text, float gap)
        {
            float x = at.x;
            for (const char* p = text; *p; p++)
            {
                char ch[2] = { *p, 0 };
                dl->AddText(font, size, ImVec2(x, at.y), col, ch);
                x += Measure(font, size, ch).x + gap;
            }
            return x - at.x;
        }
        // The game's double arrow at either side of a value.
        static void Chevrons(ImDrawList* dl, ImVec2 c, float s, int dir, ImU32 col)
        {
            for (int i = 0; i < 2; i++)
            {
                float x = c.x + (i - 0.5f) * s * 0.8f;
                ImVec2 p[3] = { ImVec2(x - dir * s * 0.35f, c.y - s * 0.75f), ImVec2(x + dir * s * 0.35f, c.y),
                                ImVec2(x - dir * s * 0.35f, c.y + s * 0.75f) };
                dl->AddPolyline(p, 3, col, 0, std::max(1.5f, s * 0.26f));
            }
        }
        static void Node(ImDrawList* dl, ImVec2 c, float r, bool lit)
        {
            if (lit)
                for (int i = 3; i > 0; i--)
                    dl->AddCircleFilled(c, r * (1 + i * 0.45f), Fade(IM_COL32_WHITE, 0.12f), 32);
            dl->AddCircleFilled(c, r, kSilverHi, 32);
            dl->AddCircleFilled(c, r * 0.5f, lit ? kTeal : kInkSoft, 32);
            dl->AddCircle(c, r, kInk, 32, std::max(1.0f, r * 0.2f));
        }

        // ---- Option rows: label, thin rule, centred value; the selected row lights up ----
        static inline ImVec2 s_rowAt;            // the next row's top left
        static inline float s_rowWidth = 0, s_valueX = 0, s_valueW = 0;
        static inline bool s_rowLit = false;
        static inline ImGuiID s_rowId = 0, s_rowFocus = 0, s_rowFocusNext = 0, s_rowFirst = 0;
        static inline bool s_rowSeen = false;   // an option was drawn this frame
        static inline const char* s_rowLabel = "";      // the option being drawn
        static inline std::string s_cursorOn;           // the option under the cursor, for the trace
        static inline const char* s_hint = nullptr;   // the lit row's help, for the hint bar

        static bool BeginRows(const char* id)
        {
            ImGui::PushID(id);
            s_rowAt = ImGui::GetCursorScreenPos();
            s_rowWidth = ImGui::GetContentRegionAvail().x;
            return true;
        }
        static void EndRows()
        {
            ImGui::SetCursorScreenPos(s_rowAt);
            ImGui::Dummy(ImVec2(1, 1));
            ImGui::PopID();
        }

        // A row: the label, then the control drawn at the cursor this leaves.
        static void Row(const char* label, const char* help = nullptr)
        {
            float em = ImGui::GetFontSize(), h = em * 1.9f, u = std::max(1.0f, em / 16.0f);
            ImVec2 lo = s_rowAt, hi(lo.x + s_rowWidth, lo.y + h);
            s_rowId = ImGui::GetID(label);
            s_rowLabel = label;
            // One lit row: the controller's, or the mouse's once the mouse moves.
            s_rowLit = ImGui::GetCurrentContext()->NavDisableMouseHover
                           ? s_rowFocus == s_rowId
                           : ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(lo, hi);
            if (s_rowLit && help)
                s_hint = help;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            float split = lo.x + s_rowWidth * 0.42f;
            if (s_rowLit)   // the game's red blade, as on its menus
                Blade(dl, ImVec2(lo.x + em * 0.2f, lo.y + h * 0.12f), ImVec2(hi.x - em * 0.2f, hi.y - h * 0.12f));
            else
                Kinked(dl, lo.x + em * 0.4f, hi.x, hi.y - u, em, Fade(s_accent, 0.5f));
            float size = em * 1.0f;
            GameText(dl, size, ImVec2(lo.x + em * 1.3f, lo.y + (h - size * 1.3f) * 0.5f), s_rowLit ? IM_COL32_WHITE : IM_COL32(214, 226, 246, 255), label,
                     s_rowLit ? IM_COL32(110, 10, 34, 255) : 0);
            s_valueX = split + em * 0.4f;
            s_valueW = hi.x - s_valueX - em * 0.2f;
            ImGui::SetCursorScreenPos(ImVec2(s_valueX, lo.y + (h - ImGui::GetFrameHeight()) * 0.5f));
            s_rowAt.y = hi.y + u;
        }
        static void FocusItem()   // the controller's cursor to the item just drawn
        {
            ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
            ImGui::GetCurrentContext()->NavDisableHighlight = false;
            ImGui::GetCurrentContext()->NavDisableMouseHover = true;
        }
        // After an item the controller can stop at; col > 0 is beside the one before.
        static void Stop(int col = 0)
        {
            if (col == 0)
                s_stopNow++;
            if (s_stopWant == s_stopNow && (col == 0 || col == s_colWant))
            {
                FocusItem();
                ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
            }
            if (ImGui::IsItemFocused())
                s_stopOn = s_stopNow, s_colOn = col, s_colsOn = col + 1;
            else if (s_stopOn == s_stopNow)
                s_colsOn = std::max(s_colsOn, col + 1);
        }
        static void RowItem()   // after a row's control: follow the controller's cursor
        {
            Stop();
            if (!s_rowSeen)
            {
                s_rowSeen = true;
                s_rowFirst = s_rowId;
                if (s_focusRow > 0)
                {
                    s_focusRow--;
                    FocusItem();
                }
            }
            if (ImGui::IsItemFocused())
            {
                s_rowFocusNext = s_rowId;
                s_cursorOn = s_rowLabel;
            }
        }
        static int RowStep() { return s_rowFocus == s_rowId ? s_rowStep : 0; }
        // lamp: -1 none, 0 off, 1 on.
        static void RowValue(const char* text, bool dimmed = false, int lamp = -1)
        {
            float em = ImGui::GetFontSize();
            float y = s_rowAt.y - em * 1.9f + em * 0.42f, arrow = em * 1.4f;
            float w = ImGui::CalcTextSize(text).x, room = s_valueW - arrow * 2;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 lo(s_valueX + arrow, y - em * 0.4f), hi(s_valueX + s_valueW - arrow, y + em * 1.5f);
            dl->PushClipRect(lo, hi, true);
            dl->AddText(ImVec2(lo.x + std::max(0.0f, (room - w) * 0.5f), y),
                        dimmed ? (s_rowLit ? IM_COL32(255, 210, 220, 255) : IM_COL32(126, 142, 176, 255))
                               : s_rowLit ? IM_COL32_WHITE : lamp == 1 ? kGreen : kGold, text);
            if (lamp >= 0)
                Lamp(dl, ImVec2(lo.x + (room - w) * 0.5f - em * 0.85f, y + em * 0.55f), em * 0.24f, lamp == 1);
            dl->PopClipRect();
            ImU32 col = s_rowLit ? IM_COL32_WHITE : s_accent;
            Chevrons(dl, ImVec2(s_valueX + arrow * 0.5f, y + em * 0.55f), em * 0.38f, -1, col);
            Chevrons(dl, ImVec2(s_valueX + s_valueW - arrow * 0.5f - em * 0.5f, y + em * 0.55f), em * 0.38f, 1, col);
        }

        static bool RowCheck(const char* label, bool* v, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            bool changed = ImGui::InvisibleButton("##v", ImVec2(s_valueW, ImGui::GetFrameHeight()));
            RowItem();
            changed |= RowStep() != 0;
            if (changed)
                *v = !*v;
            RowValue(*v ? "On" : "Off", !*v, *v ? 1 : 0);
            ImGui::PopID();
            return changed;
        }

        // The arrows step through the choices; the value itself opens the list.
        static bool RowCombo(const char* label, int* index, const char* const* items, int count, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            float arrow = ImGui::GetFontSize() * 1.4f, h = ImGui::GetFrameHeight();
            ImVec2 at = ImGui::GetCursorScreenPos();
            int pick = *index;
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            if (ImGui::InvisibleButton("##prev", ImVec2(arrow, h)))
                pick = (pick + count - 1) % count;
            ImGui::SetCursorScreenPos(ImVec2(at.x + s_valueW - arrow, at.y));
            if (ImGui::InvisibleButton("##next", ImVec2(arrow, h)))
                pick = (pick + 1) % count;
            ImGui::PopItemFlag();
            ImGui::SetCursorScreenPos(ImVec2(at.x + arrow, at.y));
            ImGui::SetNextItemWidth(s_valueW - arrow * 2);
            for (int c : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavHighlight })
                ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
            bool open = ImGui::BeginCombo("##v", "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge);
            if (!open)
            {
                RowItem();
                if (int step = RowStep())
                    pick = (pick + count + step) % count;
            }
            else
            {
                s_rowFocusNext = s_rowId;
                s_stopOn = ++s_stopNow, s_colOn = 0, s_colsOn = 1;
            }
            ImGui::PopStyleColor(4);
            if (open)
            {
                for (int i = 0; i < count; i++)
                {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(items[i], i == *index))
                        pick = i;
                    if (i == *index)
                        ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            bool changed = pick != *index;
            *index = pick;
            RowValue(items[std::clamp(pick, 0, count - 1)]);
            ImGui::PopID();
            return changed;
        }

        // A thin line with a glowing node, the number at its right.
        static bool Slider(const char* id, int* v, int lo, int hi, const char* format = "%d")
        {
            float em = ImGui::GetFontSize(), w = s_valueW - em * 4.2f;
            ImGui::SetNextItemWidth(w);
            for (int c : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavHighlight,
                           ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive })
                ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
            bool changed = ImGui::SliderInt(id, v, lo, hi, "", ImGuiSliderFlags_NoInput);
            ImGui::PopStyleColor(6);
            RowItem();
            if (int step = RowStep())
            {
                *v = std::clamp(*v + step * std::max(1, (hi - lo) / 100), lo, hi);
                changed = true;
            }
            // Where the (hidden) grab is: as SliderBehavior places it.
            ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            float inner = b.x - a.x - 4, grab = std::min(std::max(inner / (hi - lo + 1), ImGui::GetStyle().GrabMinSize), inner);
            float x0 = a.x + 2 + grab * 0.5f, x1 = b.x - 2 - grab * 0.5f, y = (a.y + b.y) * 0.5f;
            float x = x0 + (x1 - x0) * float(*v - lo) / float(hi - lo), u = std::max(1.0f, em / 16.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            (void)u;
            Gauge(dl, x0, x1, y, em * 0.62f, (x - x0) / (x1 - x0), s_rowLit);
            Node(dl, ImVec2(x, y), em * (s_rowLit ? 0.42f : 0.36f), s_rowLit);
            char text[32];
            std::snprintf(text, sizeof(text), format, *v);
            float tw = ImGui::CalcTextSize(text).x;
            dl->AddText(ImVec2(s_valueX + s_valueW - em * 0.95f - tw, y - em * 0.5f), s_rowLit ? IM_COL32_WHITE : kGold, text);
            return changed;
        }

        // A slanted silver plate with the game's italic lettering; it turns red when chosen.
        // quit: a dark red edge (leaving the game).
        static bool CutButton(const char* label, bool quit = false)
        {
            float em = ImGui::GetFontSize(), size = em * 0.95f, h = em * 1.7f, lean = h * 0.35f;
            float tw = Measure(GameFont(), size, label).x;
            ImVec2 lo = ImGui::GetCursorScreenPos(), sz(tw + em * 1.6f + lean, h), hi(lo.x + sz.x, lo.y + h);
            bool pressed = ImGui::InvisibleButton(label, sz);
            bool hot = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 p[4] = { ImVec2(lo.x + lean, lo.y), ImVec2(hi.x, lo.y), ImVec2(hi.x - lean, hi.y), ImVec2(lo.x, hi.y) };
            int v0 = dl->VtxBuffer.Size;
            dl->AddConvexPolyFilled(p, 4, IM_COL32_WHITE);
            if (hot)
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, lo, ImVec2(lo.x, hi.y), IM_COL32(255, 96, 128, 255),
                                                              IM_COL32(196, 18, 58, 255));
            else
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, lo, ImVec2(lo.x, hi.y), kSilverHi, kSilverLo);
            ImU32 edge = quit ? IM_COL32(176, 24, 52, 255) : hot ? kGold : kBlue;
            dl->AddPolyline(p, 4, edge, ImDrawFlags_Closed, std::max(1.0f, em / (quit ? 9.0f : 14.0f)));
            GameText(dl, size, ImVec2(lo.x + (sz.x - tw) * 0.5f, lo.y + (h - size * 1.3f) * 0.5f),
                     hot ? IM_COL32_WHITE : quit ? IM_COL32(150, 18, 44, 255) : kNavy, label, hot ? IM_COL32(110, 10, 34, 255) : 0);
            return pressed;
        }
        static bool RowButton(const char* label, const char* button, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            bool pressed = CutButton(button);
            RowItem();
            ImGui::PopID();
            return pressed;
        }

        static void Note(const char* text)
        {
            float em = ImGui::GetFontSize();
            ImGui::SetCursorScreenPos(ImVec2(s_rowAt.x + em * 0.4f, s_rowAt.y + em * 0.25f));
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(ImVec4(0.98f, 0.66f, 0.30f, 1.0f), "%s", text);   // thermal orange: needs attention
            ImGui::PopTextWrapPos();
            s_rowAt.y = ImGui::GetItemRectMax().y + em * 0.35f;
        }

        // The game's pop-up frame: bright brackets at the corners.
        static void Brackets()
        {
            ImVec2 a = ImGui::GetWindowPos(), s = ImGui::GetWindowSize(), b(a.x + s.x, a.y + s.y);
            float l = ImGui::GetFontSize() * 0.9f, t = std::max(2.0f, ImGui::GetFontSize() / 7);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRectFullScreen();
            for (int i = 0; i < 4; i++)
            {
                float x = i & 1 ? b.x : a.x, y = i & 2 ? b.y : a.y, dx = i & 1 ? -l : l, dy = i & 2 ? -l : l;
                ImVec2 p[3] = { ImVec2(x + dx, y), ImVec2(x, y), ImVec2(x, y + dy) };
                dl->AddPolyline(p, 3, kTeal, 0, t);
            }
            dl->PopClipRect();
        }

        // The console's keyboard (XamShowKeyboardUI), in the F1 menu's style: typed on a
        // real keyboard, or picked with a controller or the mouse.
        static void DrawTextEntry(ImGuiIO& io, float scale)
        {
            static uint32_t s_serial = 0;
            static std::u16string s_text;
            static bool s_shift = false;
            dwg3::textentry::Request r;
            if (!dwg3::textentry::Current(r))
                return;
            if (s_serial != r.serial)
            {
                s_serial = r.serial;
                s_entryArmed = false;
                s_text = r.text.substr(0, r.maxLength);
                s_shift = s_text.empty();
                s_focusRow = 3;
                s_entryPressed = 0;
                io.InputQueueCharacters.resize(0);
            }
            auto narrow = [](const std::u16string& s) {
                std::string o;
                for (char16_t c : s)
                {
                    char b[5] = {};
                    ImTextCharToUtf8(b, c);
                    o += b;
                }
                return o;
            };
            auto add = [&](char16_t c) {
                if (s_text.size() < r.maxLength)
                    s_text += c;
                if (s_shift && c != u' ')
                    s_shift = false;
            };
            auto erase = [&] { if (!s_text.empty()) s_text.pop_back(); };
            int finish = 0;   // 1 done, -1 cancelled
            for (ImWchar c : io.InputQueueCharacters)
            {
                if (c == 8) erase();
                else if (c == 13) finish = 1;
                else if (c == 27) finish = -1;
                else if (c >= 32 && c != 127) add(char16_t(c));
            }
            if (s_entryPressed & 0x4000) erase();          // X
            if (s_entryPressed & 0x8000) add(u' ');        // Y
            if (s_entryPressed & 0x0300) s_shift = !s_shift;   // LB / RB
            if (s_entryPressed & 0x0010) finish = 1;       // Start
            if (s_entryPressed & 0x2000) finish = -1;      // B

            ImGuiStyle saved = ImGui::GetStyle();
            ApplyStyle(scale);
            ImGui::GetStyle().WindowBorderSize = 0;
            const float em = ImGui::GetFontSize();
            const ImVec2 size(em * 33, em * 21.5f);
            ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - size.x) * 0.5f, (io.DisplaySize.y - size.y) * 0.5f));
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::Begin("##textentry", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();
            Brackets();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos(), we(wp.x + size.x, wp.y + size.y);
            dl->AddRectFilledMultiColor(ImVec2(wp.x, wp.y + em * 2.9f), we, IM_COL32(66, 70, 72, 255), IM_COL32(66, 70, 72, 255),
                                        IM_COL32(30, 33, 34, 255), IM_COL32(30, 33, 34, 255));   // as the F1 menu's page
            dl->AddRectFilled(wp, ImVec2(we.x, wp.y + em * 2.9f), IM_COL32(4, 6, 8, 255));
            dl->AddLine(ImVec2(wp.x, wp.y + em * 2.9f), ImVec2(we.x, wp.y + em * 2.9f), kTeal, std::max(1.0f, em / 9));
            std::string title = narrow(r.title);
            Spaced(dl, TitleFont(), em * 1.5f, ImVec2(wp.x + em * 1.5f, wp.y + em * 0.7f), kWhite,
                   title.empty() ? "ENTER TEXT" : Upper(title.c_str()).c_str(), em * 0.06f);
            std::string description = narrow(r.description);
            dl->AddText(ImGui::GetFont(), em * 0.95f, ImVec2(wp.x + em * 1.5f, wp.y + em * 3.5f), kGrey, description.c_str(), nullptr, em * 30);
            // What has been typed, and how much fits.
            ImVec2 a(wp.x + em * 1.5f, wp.y + em * 5.9f), b(we.x - em * 1.5f, wp.y + em * 8.0f);
            dl->AddRectFilled(a, b, IM_COL32(30, 42, 46, 255));
            dl->AddLine(ImVec2(a.x, b.y), b, kTeal, std::max(1.0f, em / 9));
            std::string text = narrow(s_text);
            dl->PushClipRect(a, b, true);
            float tw = Measure(ImGui::GetFont(), em * 1.25f, text.c_str()).x, room = b.x - a.x - em * 5;
            float tx = a.x + em * 0.6f - std::max(0.0f, tw - room);
            dl->AddText(ImGui::GetFont(), em * 1.25f, ImVec2(tx, a.y + em * 0.35f), kWhite, text.c_str());
            if (std::fmod(ImGui::GetTime(), 1.0) < 0.6)
                dl->AddRectFilled(ImVec2(tx + tw + em * 0.1f, a.y + em * 0.4f), ImVec2(tx + tw + em * 0.2f, b.y - em * 0.4f), kTealLit);
            dl->PopClipRect();
            char count[32];
            std::snprintf(count, sizeof(count), "%zu / %u", s_text.size(), r.maxLength);
            dl->AddText(ImGui::GetFont(), em * 0.85f, ImVec2(b.x - Measure(ImGui::GetFont(), em * 0.85f, count).x - em * 0.5f, a.y + em * 0.6f), kGrey, count);

            static const char* kRows[2][4] = { { "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm,.'" },
                                               { "!@#$%&*()?", "QWERTYUIOP", "ASDFGHJKL_", "ZXCVBNM:;/" } };
            const float kw = (b.x - a.x - em * 0.35f * 9) / 10, kh = em * 1.75f;
            for (int row = 0; row < 4; row++)
                for (int col = 0; col < 10; col++)
                {
                    char key[2] = { kRows[s_shift][row][col], 0 };
                    ImGui::SetCursorScreenPos(ImVec2(a.x + col * (kw + em * 0.35f), b.y + em * 0.8f + row * (kh + em * 0.35f)));
                    ImGui::PushID(row * 10 + col);
                    ImVec2 lo = ImGui::GetCursorScreenPos(), hi(lo.x + kw, lo.y + kh);
                    bool hit = ImGui::InvisibleButton("key", ImVec2(kw, kh));
                    if (s_focusRow > 0 && row == 1 && col == 0)
                    {
                        s_focusRow--;
                        FocusItem();
                    }
                    bool hot = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && io.NavVisible);
                    dl->AddRectFilled(lo, hi, hot ? Fade(kTeal, 0.55f) : IM_COL32(40, 46, 48, 255));
                    dl->AddLine(ImVec2(lo.x, hi.y), hi, hot ? kTealLit : Fade(kTeal, 0.45f), std::max(1.0f, em / 14));
                    ImVec2 ks = Measure(TitleFont(), em * 1.1f, key);
                    dl->AddText(TitleFont(), em * 1.1f, ImVec2((lo.x + hi.x - ks.x) * 0.5f, (lo.y + hi.y - ks.y) * 0.5f), kWhite, key);
                    if (hit)
                        add(char16_t(key[0]));
                    ImGui::PopID();
                }
            ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + em * 9.45f));
            if (CutButton("Shift")) s_shift = !s_shift;
            ImGui::SameLine(0, em * 0.5f);
            if (CutButton("Space")) add(u' ');
            ImGui::SameLine(0, em * 0.5f);
            if (CutButton("Delete")) erase();
            ImGui::SameLine(0, em * 0.5f);
            if (CutButton("Done")) finish = 1;
            ImGui::SameLine(0, em * 0.5f);
            if (CutButton("Cancel", true)) finish = -1;
            bool pad = false, ps = dwg3::options::ButtonPrompts() == 2;
            for (auto& name : dwg3::ConnectedControllers())
                if (!name.empty())
                {
                    pad = true;
                    if (dwg3::options::ButtonPrompts() == 0 && (name.find("PS") != std::string::npos || name.find("Dual") != std::string::npos))
                        ps = true;
                }
            const char* hint = !pad ? "Type, then Enter for done or Esc to cancel"
                               : ps ? "Square Delete    Triangle Space    L1 Shift    Options Done    Circle Cancel"
                                    : "X Delete    Y Space    LB Shift    Start Done    B Cancel";
            dl->AddText(ImGui::GetFont(), em * 0.85f, ImVec2(a.x, we.y - em * 1.5f), kGrey, hint);
            ImGui::End();
            ImGui::GetStyle() = saved;
            if (finish)
                dwg3::textentry::Finish(r.id, finish > 0, s_text);
        }

#if GAME_FR
        // Jet's look (outfit.cpp): his armour's panels and plates, his skin.
        void TabCharacter()
        {
            ImGui::TextDisabled("Jet Brody's look - changes straight away.");
            ImGui::Spacing();
            if (!BeginRows("character"))
                return;
            {
                static const char* kColours[] = { "Original", "Red", "Blue", "Black", "White", "Green", "Purple", "Pink", "Fire" };
                int suit = dwg3::options::OutfitColour();
                if (RowCombo("Suit colour", &suit, kColours, 9, "Recolours the red panels on Jet's armour."))
                {
                    dwg3::options::SetOutfitColour(suit);
                    dwg3::renderer::RecheckTextures();
                }
                static const char* kShades[] = { "Original", "Darker", "Lighter" };
                int shade = std::min(dwg3::options::HairColour(), 2);
                if (RowCombo("Plate shade", &shade, kShades, 3, "Darkens or lightens the grey plates of Jet's armour."))
                {
                    dwg3::options::SetHairColour(shade);
                    dwg3::renderer::RecheckTextures();
                }
                static const char* kSkin[] = { "Original", "Pale", "Tan", "Brown", "Dark", "Alien green", "Alien blue",
                                               "Alien grey", "Alien purple", "Alien red", "Gold", "Inferno" };
                int skin = dwg3::options::SkinColour();
                if (RowCombo("Skin colour", &skin, kSkin, 12, "Jet's skin tone (face and head). Inferno: charred, glowing like embers - pairs with the Fire suit."))
                {
                    dwg3::options::SetSkinColour(skin);
                    dwg3::renderer::RecheckTextures();
                }
            }
            EndRows();
        }
#endif

        void TabGeneral()
        {
            if (!BeginRows("general"))
                return;
            {
                static const int kIds[] = { 0, 1, 3, 4, 5, 6 };
                static const char* kNames[] = { "Automatic (Windows)", "English", "Deutsch", "Fran\xC3\xA7" "ais",
                                                "Espa\xC3\xB1" "ol", "Italiano" };
                int setting = dwg3::options::LanguageSetting(), pick = 0;
                for (int i = 0; i < 6; i++)
                    if (kIds[i] == setting)
                        pick = i;
                if (RowCombo("Language", &pick, kNames, 6, "Text in the menus and subtitles. Takes effect at the next start."))
                    dwg3::options::SetLanguage(kIds[pick]);
            }
#if GAME_DWG3
            {
                static const char* kNames[dwg3::factions::kCount];
                for (int i = 0; i < dwg3::factions::kCount; i++)
                    kNames[i] = dwg3::factions::kLooks[i].name;
                int pick = dwg3::options::MenuColours();
                if (RowCombo("Menu colours", &pick, kNames, dwg3::factions::kCount, "The colours of this menu and the launcher."))
                    dwg3::options::SetMenuColours(pick);
            }
            {
                static const char* kNames[] = { "As set in the game", "English", "Japanese" };   // as the launcher
                int pick = dwg3::options::Voices();
                if (RowCombo("Voices", &pick, kNames, 3, "Missions and movies. Changes from the next line spoken; a movie that is playing keeps its own."))
                    dwg3::options::SetVoices(pick);
            }
#endif
#if !GAME_FNC
            {
                static const char* kNames[] = { "Automatic", "Xbox", "PlayStation", "Keyboard / mouse" };
                int pick = dwg3::options::ButtonPrompts();
                if (RowCombo("Button prompts", &pick, kNames, 4,
#if GAME_FR || GAME_LP2
                             "Automatic: keyboard and mouse keys with no controller connected, PlayStation symbols "
                             "with a PlayStation controller, Xbox otherwise. Changes straight away."))
#else
                             "Automatic: keyboard and mouse with no controller connected at startup, PlayStation "
                             "symbols with a PlayStation controller, Xbox otherwise. Takes effect at the next start."))
#endif
                    dwg3::options::SetButtonPrompts(pick);
            }
#endif
            bool showFps = dwg3::options::ShowFps();
            if (RowCheck("FPS counter", &showFps, "Shows the frame rate while you play."))
                dwg3::options::SetShowFps(showFps);
#if GAME_WET
            EndRows();
            TabMusic();
            if (!BeginRows("general2"))
                return;
#endif
            bool skip = dwg3::options::SkipIntro();
            if (RowCheck("Skip intro movies", &skip, "Straight to the title screen at startup (no logo and legal movies)."))
                dwg3::options::SetSkipIntro(skip);
            bool backups = dwg3::options::SaveBackups();
            if (RowCheck("Back up saves at start", &backups,
                         "Each start copies the saves and achievements to game\\hdd\\save-backups; the last 10 are kept."))
                dwg3::options::SetSaveBackups(backups);
            EndRows();
        }

        // Your music (music.cpp), in the General tab.
        void TabMusic()
        {
            ImGui::Spacing();
            ImGui::TextDisabled("Your music");
            if (!BeginRows("music"))
                return;
            static const char* kModes[] = { "Off (the game's music)", "When the game plays music", "All the time" };
            int mode = dwg3::options::MusicMode();
            if (RowCombo("Play your songs", &mode, kModes, 3,
                         "Songs from your music folder instead of the game's: a new one each time the game's music "
                         "starts (fading out when it stops), or one after another all the time. Turn the game's own "
                         "music volume down in its Options menu."))
            {
                dwg3::options::SetMusicMode(mode);
                if (mode)
                    dwg3::music::Start();
            }
            if (mode)
            {
                int volume = dwg3::options::MusicVolume(), pick = volume;
                Row("Volume");
                Slider("##musicvol", &pick, 0, 100, "%d%%");
                if (pick != volume)
                    dwg3::options::SetMusicVolume(pick);
                bool shuffle = dwg3::options::MusicShuffle();
                if (RowCheck("Shuffle", &shuffle))
                {
                    dwg3::options::SetMusicShuffle(shuffle);
                    dwg3::music::Rescan();
                }
                auto st = dwg3::music::GetStatus();
                Row("Now playing", "Media keys work too: next, previous, play / pause.");
                if (st.tracks == 0)
                    ImGui::TextDisabled("No songs yet - add MP3, M4A, FLAC, WAV or WMA files to the folder");
                else
                    ImGui::TextUnformatted(st.playing ? (st.paused ? ("(paused) " + st.title).c_str() : st.title.c_str())
                                                      : "(waiting for the game's music)");
                Row("");
                if (ImGui::Button("Previous"))
                    dwg3::music::Previous();
                ImGui::SameLine();
                if (ImGui::Button(st.paused ? "Play" : "Pause"))
                    dwg3::music::TogglePause();
                ImGui::SameLine();
                if (ImGui::Button("Next"))
                    dwg3::music::Next();
                Row("Folder", "Change it in the launcher or dwg3.ini music_folder.");
                ImGui::TextDisabled("%s (%d songs)", st.folder.c_str(), st.tracks);
                Row("");
                if (ImGui::Button("Open the folder"))
                {
#if XE_PLATFORM_WIN32
                    std::error_code ec;
                    std::filesystem::path folder = std::filesystem::u8path(st.folder);
                    std::filesystem::create_directories(folder, ec);
                    ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
                }
                ImGui::SameLine();
                if (ImGui::Button("Look for new songs"))
                    dwg3::music::Rescan();
            }
            EndRows();
        }

        void TabDisplay()
        {
            if (!BeginRows("display"))
                return;
            bool fullscreen = s_window && s_window->window && s_window->window->IsFullscreen();
            if (RowCheck("Fullscreen", &fullscreen, "Also F11."))
            {
                // Not while painting: switching resizes the swap chain the
                // presenter is drawing into (that crashed in the driver).
                s_window->app->CallInUIThreadDeferred([fullscreen] { s_window->window->SetFullscreen(fullscreen); });
                dwg3::options::SetFullscreen(fullscreen);
            }
            {
                static const char* kNames[] = { "720p (original)", "1440p", "2160p (4K)" };
                int pick = dwg3::options::ResolutionScale() - 1;
                if (RowCombo("Resolution", &pick, kNames, 3, "The game renders at this resolution; takes effect at the next start."))
                    dwg3::options::SetResolutionScale(pick + 1);
                if (dwg3::options::ResolutionScale() != dwg3::options::RunningResolutionScale())
                    Note("Restart the game to change the resolution.");
            }
#if GAME_DS || GAME_FR
            {
                bool wide = dwg3::options::Widescreen();
                if (RowCheck("Widescreen / ultrawide", &wide, "Fills 21:9 and 32:9 screens with a wider view in play. Sharpest after a restart."))
                    dwg3::options::SetWidescreen(wide);
                if (wide)
                {
                    bool hud = dwg3::options::WidescreenHud();
                    if (RowCheck("HUD in the middle", &hud, "Keeps the HUD and menus 16:9 in the middle of a wider screen."))
                        dwg3::options::SetWidescreenHud(hud);
                }
            }
#endif
#if GAME_WET
            bool wide = dwg3::options::Widescreen();
            if (RowCheck("Widescreen / ultrawide", &wide, "Fills 21:9 and 32:9 screens with a wider view. Sharpest after a restart."))
                dwg3::options::SetWidescreen(wide);
            if (wide)
            {
                bool hud = dwg3::options::WidescreenHud();
                if (RowCheck("HUD in the middle", &hud, "Keeps the HUD and menus 16:9 in the middle of a wider screen."))
                    dwg3::options::SetWidescreenHud(hud);
            }
            {
                int fov = dwg3::options::Fov(), pick = fov;
                Row("Field of view", "Horizontal, at 16:9. 90 is the game's own.");
                Slider("##fov", &pick, 60, 130, "%d\xC2\xB0");
                if (pick != fov)
                    dwg3::options::SetFov(pick);
            }
#endif
#if GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3
            {
                int fov = dwg3::options::CameraFov(), pick = fov;
#if GAME_DWG3
                Row("Field of view", "Horizontal, in degrees at 16:9 (wider screens see more at the sides). 59 is the game's own.");
#elif GAME_LP2
                Row("Field of view", "Horizontal, in degrees at 16:9. 73 is the game's own; aiming still zooms in, and cutscenes keep their framing.");
#elif GAME_JWSH
                Row("Field of view", "Horizontal, in degrees. 90 is the game's own; aiming still zooms in from it.");
#elif GAME_FR
                Row("Field of view", "Horizontal, in degrees at 16:9 (wider screens see more at the sides). 52 is the game's own.");
#else
                Row("Field of view", "The game's camera field of view. 65 is the game's own.");
#endif
                Slider("##camfov", &pick, dwg3::options::kMinCameraFov, dwg3::options::kMaxCameraFov, "%d\xC2\xB0");
                if (pick != fov)
                    dwg3::options::SetCameraFov(pick);
            }
#endif

#if GAME_DWG3
            bool hdMap = dwg3::options::HdMap();
            if (RowCheck("HD map", &hdMap, "The mission map and its icons redrawn in high resolution."))
            {
                dwg3::options::SetHdMap(hdMap);
                dwg3::renderer::RecheckTextures();
            }
#endif
            bool vsync = dwg3::options::Vsync();
            if (RowCheck("V-Sync", &vsync, "No tearing. Turn off for G-Sync / FreeSync. Takes effect at the next start."))
                dwg3::options::SetVsync(vsync);
            EndRows();
        }

#if GAME_DS
        // Fracture's own settings (ds_cvars.cpp), applied at startup.
        void TabGame()
        {
            if (!BeginRows("game"))
                return;
            bool fx30 = dwg3::options::Effects30();
            if (RowCheck("Effects at 30 FPS", &fx30,
                         "Above 30 FPS: sparks and other particle effects (the glaive hitting walls) update 30 times a second, "
                         "as the game was made for. Off: every frame (can flash on screen at high frame rates)."))
                dwg3::options::SetEffects30(fx30);
            for (int i = 0; i < dwg3::gamesettings::SwitchCount(); i++)
            {
                bool on = dwg3::gamesettings::SwitchOn(i);
                if (RowCheck(dwg3::gamesettings::SwitchLabel(i), &on, dwg3::gamesettings::SwitchHelp(i)))
                    dwg3::gamesettings::SetSwitch(i, on);
            }
            if (dwg3::gamesettings::SwitchesNeedRestart())
                Note("Restart the game to apply these changes.");
            EndRows();
        }
#endif

        void TabGraphics()
        {
            if (!BeginRows("graphics"))
                return;
            int aa = dwg3::options::Antialiasing(), aaPick = aa;
            int filter = dwg3::options::Filter(), filterPick = filter;
            int sharp = dwg3::options::Sharpness(), sharpPick = sharp;
            {
                static const char* kNames[] = { "Off", "FXAA", "FXAA (extreme)", "SMAA (sharper)" };
                RowCombo("Anti-aliasing", &aaPick, kNames, 4, "Smooths jagged edges. SMAA keeps the picture sharpest.");
            }
            {
                static const char* kNames[] = { "Bilinear", "AMD CAS (sharpen)", "AMD FSR (upscale)", "NVIDIA NIS (upscale)" };
                RowCombo("Scaling", &filterPick, kNames, 4, "How the image is scaled to the window or screen.");
            }
            if (filterPick == 3)
            {
                Row("NIS sharpness");
                Slider("##nis", &sharpPick, 0, 100, "%d%%");
                if (s_nisUnsupported)
                    Note("NIS needs the Direct3D 12 renderer; AMD FSR is used instead.");
            }
            if (aaPick != aa || filterPick != filter || sharpPick != sharp)
            {
                dwg3::options::SetAntialiasing(aaPick);
                dwg3::options::SetFilter(filterPick);
                dwg3::options::SetSharpness(sharpPick);
                ApplyPostProcessing();
            }
            {
                int b = dwg3::options::Brightness(), c = dwg3::options::Contrast(), g = dwg3::options::Gamma(),
                    sat = dwg3::options::Saturation();
                int nb = b, nc = c, ng = g, ns = sat;
                Row("Brightness", "0 is the game's own.");
                Slider("##brightness", &nb, -50, 50, "%d");
                Row("Contrast", "100% is the game's own.");
                Slider("##contrast", &nc, 50, 150, "%d%%");
                Row("Gamma", "100% is the game's own.");
                Slider("##gamma", &ng, 50, 150, "%d%%");
                Row("Colour", "100% is the game's own. 0% is black and white.");
                Slider("##saturation", &ns, 0, 200, "%d%%");
                if (nb != b || nc != c || ng != g || ns != sat)
                {
                    dwg3::options::SetColour(nb, nc, ng, ns);
                    ApplyPostProcessing();
                }
                int sf = dwg3::options::ScreenFilter(), sfs = dwg3::options::ScreenFilterStrength();
                int nsf = sf, nsfs = sfs;
                // Ids as in dwg3_colour.h.
                static const int kFilterIds[] = { 0, 1, 2, 3, 5, 9 };
                static const char* kFilters[] = { "Off", "Film Grit (film grain)", "Cold Front (drained, red kept)",
                                                  "Comic Ink", "Arcade (CRT)", "Vivid (rich colour)" };
                int pickIndex = 0;
                for (int i = 0; i < 6; i++)
                    if (kFilterIds[i] == sf)
                        pickIndex = i;
                if (RowCombo("Screen filter", &pickIndex, kFilters, 6, "A look laid over the final picture. The menus here are not affected."))
                    nsf = kFilterIds[std::clamp(pickIndex, 0, 5)];
                if (nsf != 0)
                {
                    Row("Filter strength");
                    Slider("##filterstrength", &nsfs, 0, 100, "%d%%");
                }
                if (nsf != sf || nsfs != sfs)
                {
                    dwg3::options::SetScreenFilter(nsf, nsfs);
                    ApplyPostProcessing();
                }
                if (nb != 0 || nc != 100 || ng != 100 || ns != 100)
                {
                    if (RowButton("Picture", "Reset", "Brightness, contrast, gamma and colour back to the game's own."))
                    {
                        dwg3::options::SetColour(0, 100, 100, 100);
                        ApplyPostProcessing();
                    }
                }
            }
#if GAME_WET
            {
                int grain = dwg3::options::FilmGrain(), pick = grain;
                Row("Film grain");
                Slider("##grain", &pick, 0, 100, "%d%%");
                if (pick != grain)
                {
                    dwg3::options::SetFilmGrain(pick);
                    ApplyPostProcessing();
                }
            }
            {
                int outfit = dwg3::options::OutfitColour();
                static const char* kOutfits[] = { "Original", "Red", "Blue", "Black", "White", "Green", "Purple", "Pink" };
                if (RowCombo("Rubi's outfit", &outfit, kOutfits, 8, "Recolours her top and leather trousers (her skin, tattoos and hair stay as they are)."))
                {
                    dwg3::options::SetOutfitColour(outfit);
                    dwg3::renderer::RecheckTextures();
                }
                int hair = dwg3::options::HairColour();
                static const char* kHair[] = { "Original", "Blonde", "Platinum", "Red", "Pink", "Blue", "Purple", "Green", "Brown" };
                if (RowCombo("Rubi's hair", &hair, kHair, 9, "Recolours her hair."))
                {
                    dwg3::options::SetHairColour(hair);
                    dwg3::renderer::RecheckTextures();
                }
            }
#endif
            bool aniso = dwg3::options::AnisotropicFiltering();
            if (RowCheck("16x texture filtering", &aniso, "Sharper floors and walls seen at an angle; costs very little."))
            {
                dwg3::options::SetAnisotropicFiltering(aniso);
                ApplyPostProcessing();
            }
#if GAME_WET
            bool blur = dwg3::options::MotionBlur(), dof = dwg3::options::DepthOfField(), shake = dwg3::options::CameraShake();
            if (RowCheck("Motion blur", &blur, "Off is also a little faster on slower graphics cards."))
                dwg3::options::SetMotionBlur(blur);
            if (RowCheck("Depth of field", &dof, "Off is also a little faster on slower graphics cards."))
                dwg3::options::SetDepthOfField(dof);
            if (RowCheck("Camera shake", &shake, "Including the shaky film effect that goes with it."))
                dwg3::options::SetCameraShake(shake);
            bool borders = dwg3::options::HideBorders();
            if (RowCheck("Hide screen-edge frame", &borders, "The dark vignette / cinematic frame at the edges of the screen."))
                dwg3::options::SetHideBorders(borders);
#endif
            EndRows();
        }

        void TabPerformance()
        {
            if (!BeginRows("performance"))
                return;
#if GAME_DWG3
            {
                // (dwg3_fps.cpp)
                static const char* names[] = { "30", "40 (handheld)", "60 (the game's own)" };
                static const int rates[] = { 30, 40, 60 };
                int now = dwg3::options::ConfiguredFps(), index = now <= 30 ? 0 : now <= 40 ? 1 : 2;
                if (RowCombo("Frame rate", &index, names, 3, "Missions and menus alike; the game keeps its right speed at any of them."))
                    dwg3::options::SetFps(rates[index]);
                if (dwg3::options::UnevenPacing())
                {
                    char text[120];
                    std::snprintf(text, sizeof(text), "%d FPS doesn't divide into this %d Hz screen: with V-Sync on it won't be perfectly smooth.",
                                  dwg3::options::Fps(), dwg3::options::MonitorRefreshRate());
                    Note(text);
                }
            }
#else
            {
                // Choices, then "Custom" with a slider for any other rate.
                static const int kRates[] = { 30, 40, 60, 120, 144, 165, 240, 360 };
                int fps = dwg3::options::ConfiguredFps();
                char monitor[40];
                std::snprintf(monitor, sizeof(monitor), "Match monitor (%d Hz)", dwg3::options::MonitorRefreshRate());
                const char* names[] = { monitor, "30 (original)", "40 (handheld)", "60", "120", "144", "165", "240", "360", "Custom" };
                static bool custom = false;
                int index = 9;
                if (fps == 0)
                    index = 0;
                for (int i = 0; i < 8; i++)
                    if (fps == kRates[i])
                        index = i + 1;
                if (custom)
                    index = 9;
                if (RowCombo("Frame rate", &index, names, 10, "The game's own speed is 30 FPS; higher rates keep game time correct."))
                {
                    custom = index == 9;
                    if (index == 0)
                        dwg3::options::SetFps(0);
                    else if (index <= 8)
                        dwg3::options::SetFps(kRates[index - 1]);
                }
                if (index == 9)
                {
                    int rate = fps ? fps : dwg3::options::MonitorRefreshRate(), pick = rate;
                    Row("Custom rate");
                    Slider("##rate", &pick, 30, 360, "%d FPS");
                    if (pick != rate)
                        dwg3::options::SetFps(pick);
                }
                int running = dwg3::options::Fps(), wanted = fps ? fps : dwg3::options::MonitorRefreshRate();
                if (running != wanted)
                {
                    char text[80];
                    std::snprintf(text, sizeof(text), "A video or cutscene is playing: %d FPS until it ends.", running);
                    Note(text);
                }
                else if (dwg3::options::UnevenPacing())
                {
                    char text[120];
                    std::snprintf(text, sizeof(text), "%d FPS doesn't divide into this %d Hz screen: with V-Sync on it won't be perfectly smooth.",
                                  running, dwg3::options::MonitorRefreshRate());
                    Note(text);
                }
            }
#endif
#if !GAME_JWSH && !GAME_DWG3
            bool videoMode = dwg3::options::VideoMode();
            if (RowCheck("Videos at 30 FPS", &videoMode, "Avoids flicker in the game's videos."))
                dwg3::options::SetVideoMode(videoMode);
#endif
#if GAME_WET
            bool cutsceneFps = dwg3::options::CutsceneFps30();
            if (RowCheck("Cutscenes at 30 FPS", &cutsceneFps, "In-game cutscenes as on the console, which keeps speech in sync."))
                dwg3::options::SetCutsceneFps30(cutsceneFps);
#endif
            bool asyncShaders = dwg3::options::AsyncShaders();
            if (RowCheck("Don't wait for shaders", &asyncShaders,
                         "Less stutter the first time something is drawn; an object may appear a moment late instead."))
            {
                dwg3::options::SetAsyncShaders(asyncShaders);
                ApplyPostProcessing();
            }
#if GAME_WET
            bool refresh = dwg3::options::RefreshGpuMemory();
            if (RowCheck("Refresh GPU memory every frame", &refresh, "Uploads buffers to the GPU again every frame. Only for testing graphics glitches; costs speed."))
            {
                dwg3::options::SetRefreshGpuMemory(refresh);
                xe::gpu::d3d12::dwg3_refresh_memory_every_frame = refresh;
            }
            bool rov = dwg3::options::Rov();
            if (RowCheck("ROV render path (restart)", &rov,
                         "Emulates the console's video memory without render target copies. Can be faster or slower: compare FPS. Needs a restart."))
                dwg3::options::SetRov(rov);
#endif
#if !(GAME_FNC || GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2 || GAME_DWG3)
            // Fracture: always off (options.cpp - fighter flicker).
            bool adaptive = dwg3::options::AdaptiveWatch();
            if (RowCheck("Fast memory tracking", &adaptive, "Turn off if textures or models glitch."))
                dwg3::options::SetAdaptiveWatchOption(adaptive);
#endif
#if GAME_WET
            bool gpuWait = dwg3::options::GpuWait();
            if (RowCheck("Low-CPU GPU wait", &gpuWait, "The render thread sleeps while it waits for the GPU instead of spinning."))
                dwg3::options::SetGpuWait(gpuWait);
#endif
            EndRows();
        }

        void TabControls()
        {
            auto pads = dwg3::ConnectedControllers();
            bool any = false;
            for (size_t i = 0; i < pads.size(); i++)
                if (!pads[i].empty())
                {
                    ImGui::TextDisabled("Player %zu", i + 1);
                    ImGui::SameLine();
                    ImGui::TextUnformatted(pads[i].c_str());
                    any = true;
                }
            if (!any)
                ImGui::TextDisabled("No controller connected - keyboard and mouse");
            ImGui::Spacing();
            if (BeginRows("controls"))
            {
                bool vibration = dwg3::options::Vibration();
                if (RowCheck("Vibration", &vibration, "Controller rumble."))
                    dwg3::options::SetVibration(vibration);
#if GAME_DWG3
                bool split = dwg3::options::SplitScreen();
                if (RowCheck("Split screen", &split, "A second controller is player 2: press Start on it in the mission menu. Off: every controller is player 1."))
                    dwg3::options::SetSplitScreen(split);
#endif
                int dead = dwg3::options::StickDeadzoneLeft(), deadPick = dead;
                Row("Left stick dead zone", "Turn it up if you drift without touching the stick. 0 is the game's own.");
                Slider("##deadl", &deadPick, 0, 50, "%d%%");
                if (deadPick != dead)
                    dwg3::options::SetStickDeadzoneLeft(deadPick);
                dead = deadPick = dwg3::options::StickDeadzoneRight();
                Row("Right stick dead zone", "Turn it up if the camera turns by itself. 0 is the game's own.");
                Slider("##deadr", &deadPick, 0, 50, "%d%%");
                if (deadPick != dead)
                    dwg3::options::SetStickDeadzoneRight(deadPick);
#if GAME_DS
                bool god = dwg3::options::GodMode();
                if (RowCheck("God mode", &god, "For testing: the game's own cheat - you take no damage."))
                    dwg3::options::SetGodMode(god);
                bool ammo = dwg3::options::InfiniteAmmo();
                if (RowCheck("Infinite ammo", &ammo, "For testing: the game's own cheat."))
                    dwg3::options::SetInfiniteAmmo(ammo);
#endif
                bool aim = dwg3::options::MouseAim();
                if (RowCheck("Mouse aim", &aim, "The mouse turns the camera and aims. F1 or Alt+Tab frees the cursor."))
                    dwg3::options::SetMouseAim(aim);
                int sens = dwg3::options::MouseSensitivity(), pick = sens;
                Row("Mouse sensitivity", "How far the camera turns when the mouse moves.");
                Slider("##sens", &pick, 1, 200);
                if (pick != sens)
                    dwg3::options::SetMouseSensitivity(pick);
                bool invert = dwg3::options::MouseInvertY();
                if (RowCheck("Invert mouse Y", &invert, "Moving the mouse up looks down."))
                    dwg3::options::SetMouseInvertY(invert);
#if GAME_DS || GAME_FR || GAME_JWSH || GAME_LP2
                bool native = dwg3::options::MouseNative();
                if (RowCheck("Native mouse look", &native,
                             "The mouse turns the camera directly by an angle (no stick dead zone, acceleration or "
                             "turn speed limit). Off: the mouse acts as the right stick."))
                    dwg3::options::SetMouseNative(native);
#endif
#if GAME_WET
                bool native = dwg3::options::MouseNative();
                if (RowCheck("Native mouse look", &native,
                             "The mouse turns the third-person camera directly by an angle (no stick dead zone, curve "
                             "or speed limit). Off: the mouse goes through the right stick, as the game's own "
                             "camera expects."))
                    dwg3::options::SetMouseNative(native);
                bool direct = dwg3::options::MouseDirect();
                if (RowCheck("Direct mouse aim", &direct, "Outside the normal third-person camera (turrets, vehicles, menus): turns by how far the mouse moves, with no stick speed limit. Off: the mouse acts as a stick there."))
                    dwg3::options::SetMouseDirect(direct);
#endif
                EndRows();
            }
            ImGui::Spacing();
            DrawKeyboard();
        }

#if GAME_LP2
        // Cheats (lp2_cheats.cpp): they work at once, in the middle of a mission too.
        void TabCheats()
        {
            if (!BeginRows("cheats"))
                return;
            bool god = dwg3::options::GodMode();
            if (RowCheck("God mode", &god, "You and the VS you ride take no damage. Falling out of the level still kills."))
                dwg3::options::SetGodMode(god);
            bool ammo = dwg3::options::InfiniteAmmo();
            if (RowCheck("Infinite ammo", &ammo, "Your weapons never run down or reload, and grenades never run out."))
                dwg3::options::SetInfiniteAmmo(ammo);
            bool energy = dwg3::options::InfiniteEnergy();
            if (RowCheck("Infinite thermal energy", &energy, "Your thermal energy fills up the first time you use some, and stays full."))
                dwg3::options::SetInfiniteEnergy(energy);
            bool gauge = dwg3::options::InfiniteGauge();
            if (RowCheck("Infinite Battle Gauge", &gauge, "Dying costs no Battle Gauge, so you can always come back."))
                dwg3::options::SetInfiniteGauge(gauge);
            EndRows();
        }
#endif

#if GAME_DWG3
        // Cheats (dwg3_cheats.cpp): they work at once, in the middle of a mission too.
        void TabCheats()
        {
            if (!BeginRows("cheats"))
                return;
            static const struct { const char* label; const char* help; int player, cheat; } kRows[] = {
                { "Player 1: God mode", "Player 1's armor never drops.", 0, dwg3::options::kCheatGod },
                { "Player 1: Infinite SP", "Player 1's SP gauge stays full: SP attacks whenever you like.", 0, dwg3::options::kCheatSp },
                { "Player 1: Infinite boost", "Player 1's boost gauge stays full: dash as long as you like.", 0, dwg3::options::kCheatBoost },
                { "Player 2: God mode", "Split screen: player 2's armor never drops.", 1, dwg3::options::kCheatGod },
                { "Player 2: Infinite SP", "Split screen: player 2's SP gauge stays full.", 1, dwg3::options::kCheatSp },
                { "Player 2: Infinite boost", "Split screen: player 2's boost gauge stays full.", 1, dwg3::options::kCheatBoost },
            };
            for (auto& row : kRows)
            {
                bool on = dwg3::options::PlayerCheat(row.player, row.cheat);
                if (RowCheck(row.label, &on, row.help))
                    dwg3::options::SetPlayerCheat(row.player, row.cheat, on);
            }
            EndRows();
        }
#endif

#if GAME_JWSH
        // Cheats: the game's own damage and Tequila settings (ini_override.cpp), read when it starts.
        void TabCheats()
        {
            ImGui::TextDisabled("Cheats take effect the next time the game starts.");
            ImGui::Spacing();
            if (!BeginRows("cheats"))
                return;
            bool god = dwg3::options::GodMode();
            if (RowCheck("God mode", &god, "You take no damage."))
                dwg3::options::SetGodMode(god);
            bool oneHit = dwg3::options::OneHitKills();
            if (RowCheck("One-hit kills", &oneHit, "Enemies go down in one shot (bosses take more)."))
                dwg3::options::SetOneHitKills(oneHit);
            bool tequila = dwg3::options::InfiniteTequila();
            if (RowCheck("Infinite Tequila Time", &tequila, "The slow-motion meter never runs out."))
                dwg3::options::SetInfiniteTequila(tequila);
            bool bombs = dwg3::options::FastBombs();
            if (RowCheck("Fast Tequila Bombs", &bombs, "The Tequila Bomb meter fills after a few stars."))
                dwg3::options::SetFastBombs(bombs);
            EndRows();
        }
#endif

        // The emblem beside the heading: broken rings and a lit node, as on the game's menu pages.
        static void Emblem(ImDrawList* dl, ImVec2 c, float r)
        {
            constexpr float pi = 3.14159265f;
            float t = std::max(1.5f, r * 0.12f);
            dl->AddCircle(c, r * 0.42f, kTeal, 32, t);
            static constexpr float kArcs[4][3] = { { 0.15f, 0.85f, 0.72f }, { 1.0f, 1.45f, 0.72f },
                                                   { 0.05f, 0.7f, 1.0f }, { 0.85f, 1.3f, 1.0f } };
            for (auto& arc : kArcs)
            {
                dl->PathArcTo(c, r * arc[2], arc[0] * pi, arc[1] * pi, 24);
                dl->PathStroke(kTeal, 0, t);
            }
            Node(dl, ImVec2(c.x + r * 0.72f, c.y - r * 0.72f), r * 0.26f, true);
        }

        void DrawSettings(ImGuiIO& io, float scale)
        {
            // Laid out as the game's Briefing screen: the section's name on a dark slanted
            // band, the help line in a dark pill at the top right, the sections in a list
            // with the chosen one on a red blade (the controller's "ring" in the code
            // below), the options in a dark panel in a silver frame, and the prompts in a
            // dark pill at the bottom right.
            ApplyStyle(scale);
            constexpr float pi = 3.14159265f;
            const float em = ImGui::GetFontSize(), u = std::max(1.0f, em / 16.0f);
            ImVec2 size(std::min(em * 56, io.DisplaySize.x * 0.97f), std::min(em * 33, io.DisplaySize.y * 0.95f));
            // In the middle, on opening and whenever the screen (or the text) changes size.
            static ImVec4 placed;
            bool moved = placed.x != io.DisplaySize.x || placed.y != io.DisplaySize.y || placed.z != size.x || placed.w != size.y;
            placed = ImVec4(io.DisplaySize.x, io.DisplaySize.y, size.x, size.y);
            ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - size.x) * 0.5f, (io.DisplaySize.y - size.y) * 0.5f),
                                    moved ? ImGuiCond_Always : ImGuiCond_Appearing);
            ImGui::SetNextWindowSize(size);
            bool open = true;
            // Focus on opening, and after a controller press only if nothing has focus
            // (taking it every press closed an open drop-down list).
            if (!s_settingsShown || (s_padFocus && !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)))
                ImGui::SetNextWindowFocus();   // so the controller drives this window
            s_padFocus = false;
            if (!s_settingsShown)
            {
                s_focusRow = 0;
                s_focusSection = io.BackendFlags & ImGuiBackendFlags_HasGamepad ? 3 : 0;
            }
            s_settingsShown = true;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            bool visible = ImGui::Begin("Dynasty Warriors: Gundam 3 Recompiled###settings", &open,
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar();
            if (!visible)
            {
                ImGui::End();
                return;
            }

            struct Section { const char* name; const char* hint; std::function<void()> draw; };
            const Section sections[] = {
                { "General", "Language, button prompts and saves.", [&] { TabGeneral(); } },
                { "Display", "Window, resolution and V-Sync.", [&] { TabDisplay(); } },
                { "Graphics", "Anti-aliasing, scaling and the look of the picture.", [&] { TabGraphics(); } },
                { "Performance", "Frame rate and shader loading.", [&] { TabPerformance(); } },
                { "Controls", "Controller, mouse and keyboard.", [&] { TabControls(); } },
#if GAME_LP2
                { "Cheats", "God mode, ammo, thermal energy and the Battle Gauge.", [&] { TabCheats(); } },
#endif
#if GAME_DWG3
                { "Cheats", "God mode, infinite SP and infinite boost, for each player.", [&] { TabCheats(); } },
#endif
                { "Achievements", "What you have unlocked so far.", [&] { DrawAchievements(scale); } },
            };
            constexpr int count = int(std::size(sections));
            s_tabCount = count;
            if (s_tabRequest >= 0)   // LB / RB
                s_tabCurrent = s_tabRequest;
            s_tabRequest = -1;
            s_tabCurrent = std::clamp(s_tabCurrent, 0, count - 1);
            s_hint = nullptr;
            s_rowFocus = s_rowFocusNext;
            s_rowFocusNext = 0;
            s_rowSeen = false;
            s_stopNow = -1;
            s_stopOn = -1;

            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos(), we(wp.x + size.x, wp.y + size.y);
            const float headH = em * 4.3f, hintH = 0.0f, footH = em * 2.7f;
            const ImVec2 bodyLo(wp.x, wp.y + headH), bodyHi(we.x, we.y - footH - hintH);

            // ---- The page: brushed silver with faint hexagons, as the game's menus ----
            const float bandW = std::min(size.x * 0.42f, em * 24.0f);
            {
                int v0 = dl->VtxBuffer.Size;
                dl->AddRectFilled(wp, we, IM_COL32_WHITE);
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, wp, ImVec2(wp.x, we.y), IM_COL32(242, 246, 252, 250),
                                                              IM_COL32(142, 162, 200, 250));
                dl->PushClipRect(wp, we, true);
                for (int i = 0; i < 5; i++)   // soft light streaks across it
                {
                    float x = wp.x + size.x * (0.15f + i * 0.21f);
                    ImVec2 q[4] = { ImVec2(x, wp.y), ImVec2(x + em * 3, wp.y), ImVec2(x - em * 6, we.y), ImVec2(x - em * 9, we.y) };
                    dl->AddConvexPolyFilled(q, 4, IM_COL32(255, 255, 255, 38));
                }
                float r = em * 2.6f;
                for (int row = 0; row < 9; row++)
                    for (int col = 0; col < 12; col++)
                    {
                        ImVec2 c(we.x - em * 34 + col * r * 1.5f, wp.y + em * 4 + row * r * 1.732f + (col & 1) * r * 0.866f);
                        Hexagon(dl, c, r * 0.9f, IM_COL32(255, 255, 255, 56), 1.5f * u);
                        Hexagon(dl, ImVec2(c.x + u, c.y + u), r * 0.9f, IM_COL32(30, 70, 160, 30), u);
                    }
                dl->PopClipRect();
                Hazard(dl, ImVec2(wp.x, we.y - em * 0.4f), we);
                dl->AddRect(wp, we, kNavy, 0, 0, 2 * u);
                s_accent = Accent(sections[s_tabCurrent].name);
            }
            // ---- Heading: the section's name on a dark slanted band (the game's "Briefing") ----
            {
                float y1 = wp.y + headH * 0.84f, slant = (y1 - wp.y) * 0.45f;
                ImVec2 band[4] = { wp, ImVec2(wp.x + bandW, wp.y), ImVec2(wp.x + bandW - slant, y1), ImVec2(wp.x, y1) };
                // Blue, and beside it stripes in white, red and gold.
                {
                    float at = wp.x + bandW - slant;
                    const std::pair<float, ImU32> stripes[] = { { 0.3f, IM_COL32_WHITE }, { 0.85f, kTeal }, { 0.2f, IM_COL32_WHITE }, { 0.4f, kGold } };
                    for (auto& [wide, colour] : stripes)
                    {
                        Slash(dl, at, wp.y, wide * em, y1 - wp.y, slant, colour);
                        at += wide * em;
                    }
                }
                int v0 = dl->VtxBuffer.Size;
                dl->AddConvexPolyFilled(band, 4, IM_COL32_WHITE);
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, wp, ImVec2(wp.x, y1), IM_COL32(48, 112, 224, 255),
                                                              IM_COL32(12, 30, 84, 255));
                dl->PushClipRect(wp, ImVec2(wp.x + bandW - slant - em * 0.2f, y1), true);
                for (int col = 0; col < 8; col++)   // lighter hexagons inside the band
                    for (int row = 0; row < 3; row++)
                        Hexagon(dl, ImVec2(wp.x + bandW * 0.45f + col * em * 1.65f, wp.y + em * 0.2f + row * em * 1.9f + (col & 1) * em * 0.95f), em,
                                IM_COL32(170, 206, 255, 16 + col * 8), u);
                dl->PopClipRect();
                dl->AddRectFilled(ImVec2(wp.x, y1), ImVec2(wp.x + bandW - slant, y1 + em * 0.2f), s_accent);
                dl->AddRectFilled(ImVec2(wp.x + bandW - slant + em * 2.2f, y1), ImVec2(we.x - em * 0.6f, y1 + em * 0.12f), Fade(kBlue, 0.75f));
                Spaced(dl, TitleFont(), em * 0.6f, ImVec2(wp.x + em * 1.3f, wp.y + em * 0.3f), kGold,
                       "DW GUNDAM 3 RECOMPILED", em * 0.12f);
                GameText(dl, em * 2.3f, ImVec2(wp.x + em * 1.2f, wp.y + em * 0.95f), IM_COL32_WHITE, sections[s_tabCurrent].name,
                         IM_COL32(6, 14, 44, 255), IM_COL32(120, 180, 255, 255));
                // The version and the close cross under the help pill, where the game shows the time remaining.
                float vs = em * 0.95f, vw = Measure(GameFont(), vs, DWG3_VERSION).x, close = em * 1.5f, vy = wp.y + em * 2.3f;
                GameText(dl, vs, ImVec2(we.x - close - em * 1.1f - vw, vy), kNavy, DWG3_VERSION);
                ImVec2 cl(we.x - close - em * 0.6f, vy - em * 0.15f);
                ImGui::SetCursorScreenPos(cl);
                ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
                if (ImGui::InvisibleButton("##close", ImVec2(close, close)))
                    open = false;
                ImGui::PopItemFlag();
                ImU32 col = ImGui::IsItemHovered() ? kTeal : kNavy;
                ImVec2 x(cl.x + close * 0.5f, cl.y + close * 0.5f);
                float d = em * 0.32f;
                dl->AddLine(ImVec2(x.x - d, x.y - d), ImVec2(x.x + d, x.y + d), col, 2.5f * u);
                dl->AddLine(ImVec2(x.x + d, x.y - d), ImVec2(x.x - d, x.y + d), col, 2.5f * u);
            }

            // ---- The sections: the game's list, the chosen one on a red blade ----
            const float listR = wp.x + std::min(em * 17.5f, size.x * 0.31f);
            const float pitch = std::min(em * 2.5f, (bodyHi.y - bodyLo.y - em * 1.5f) / count);
            auto itemY = [&](int i) { return bodyLo.y + em * 1.2f + (i + 0.5f) * pitch; };
            const int litBefore = s_sectionLit;
            s_sectionLit = -1;
            for (int i = 0; i < count; i++)
            {
                float y = itemY(i);
                ImGui::SetCursorScreenPos(ImVec2(wp.x, y - pitch * 0.45f));
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("section", ImVec2(listR - wp.x, pitch * 0.9f)))
                {
                    s_tabCurrent = i;
                    if (io.NavVisible)   // picked with a controller: on to its options
                        s_focusRow = 2;
                }
                if (s_focusSection > 0 && i == s_tabCurrent)
                {
                    s_focusSection--;
                    FocusItem();
                }
                if (ImGui::IsItemFocused() && io.NavVisible)
                {
                    // Moving along the ring shows each section; coming back to it from
                    // the options or the foot lands on the one that is showing.
                    s_sectionLit = i;
                    if (i != s_tabCurrent && !s_focusSection)
                    {
                        if (litBefore >= 0)
                            s_tabCurrent = i;
                        else
                            s_focusSection = 1;
                    }
                }
                ImGui::PopID();
                bool on = i == s_tabCurrent, focus = ImGui::IsItemFocused() && io.NavVisible, hot = ImGui::IsItemHovered() || focus;
                if (hot)
                    s_hint = sections[i].hint;
                float top = y - pitch * 0.36f, bottom = y + pitch * 0.36f;
                if (on)
                    Blade(dl, ImVec2(wp.x + em * 0.3f, top), ImVec2(listR, bottom));
                else
                {
                    if (hot)
                        Blade(dl, ImVec2(wp.x + em * 0.3f, top), ImVec2(listR, bottom), 0.35f);
                    Kinked(dl, wp.x, listR - em * 0.4f, bottom, em, Fade(kBlue, 0.75f));
                    const ImU32 own = Accent(sections[i].name);   // its colour, on two slanted chips
                    Slash(dl, wp.x + em * 0.6f, y - em * 0.48f, em * 0.45f, em * 0.96f, em * 0.4f, own);
                    Slash(dl, wp.x + em * 1.2f, y - em * 0.48f, em * 0.17f, em * 0.96f, em * 0.4f, Fade(own, 0.6f));
                }
                float ts = em * 1.3f;
                GameText(dl, ts, ImVec2(wp.x + em * (on ? 1.7f : 2.2f), y - ts * 0.68f), on || hot ? IM_COL32_WHITE : IM_COL32(244, 246, 248, 255),
                         sections[i].name, on || hot ? IM_COL32(110, 10, 34, 255) : kNavy, on ? kTeal : 0);
            }


            // ---- The options: the game's dark data panel in a silver frame ----
            const float panelX = listR + em * 1.9f, panelTop = bodyLo.y + em * 0.9f;
            {
                ImVec2 lo(panelX - em * 0.9f, bodyLo.y + em * 0.45f), hi(we.x - em * 1.0f, bodyHi.y - em * 0.25f);
                float f = 4 * u;
                dl->AddRectFilled(ImVec2(lo.x - f, lo.y - f), ImVec2(hi.x + f, hi.y + f), kSilverLo);
                dl->AddRect(ImVec2(lo.x - f, lo.y - f), ImVec2(hi.x + f, hi.y + f), kSilverHi, 0, 0, 1.5f * u);
                int v0 = dl->VtxBuffer.Size;
                dl->AddRectFilled(lo, hi, IM_COL32_WHITE);
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, lo, ImVec2(lo.x, hi.y), kPanelHi, kPanel);
                dl->PushClipRect(lo, hi, true);
                for (float gx = lo.x + em * 1.2f; gx < hi.x; gx += em * 1.2f)
                    dl->AddLine(ImVec2(gx, lo.y), ImVec2(gx, hi.y), IM_COL32(120, 170, 255, 18), u);
                for (float gy = lo.y + em * 1.2f; gy < hi.y; gy += em * 1.2f)
                    dl->AddLine(ImVec2(lo.x, gy), ImVec2(hi.x, gy), IM_COL32(120, 170, 255, 18), u);
                dl->PopClipRect();
                dl->AddRect(lo, hi, IM_COL32(0, 0, 0, 220), 0, 0, u);
                // In the section's colour: a bar down its left, a glow at its top, brackets at its corners.
                const ImU32 glow = Fade(s_accent, 0.22f), none = Fade(s_accent, 0.0f);
                dl->AddRectFilledMultiColor(lo, ImVec2(hi.x, lo.y + em * 2.5f), glow, glow, none, none);
                dl->AddRectFilled(lo, ImVec2(lo.x + em * 0.22f, hi.y), s_accent);
                const float s = em * 1.5f, t = em * 0.22f;
                for (int cx : { 0, 1 })
                    for (int cy : { 0, 1 })
                    {
                        const ImVec2 c(cx ? hi.x + f : lo.x - f, cy ? hi.y + f : lo.y - f);
                        const float dx = cx ? -s : s, dy = cy ? -s : s;
                        dl->AddRectFilled(ImVec2(std::min(c.x, c.x + dx), c.y - t * 0.5f), ImVec2(std::max(c.x, c.x + dx), c.y + t * 0.5f), s_accent);
                        dl->AddRectFilled(ImVec2(c.x - t * 0.5f, std::min(c.y, c.y + dy)), ImVec2(c.x + t * 0.5f, std::max(c.y, c.y + dy)), s_accent);
                    }
            }
            ImGui::SetCursorScreenPos(ImVec2(panelX, panelTop));
            ImGui::PushID(s_tabCurrent);   // each section keeps its own scroll position
            if (ImGui::BeginChild("options", ImVec2(we.x - panelX - em * 1.9f, bodyHi.y - panelTop - em * 0.7f), false,
                                  ImGuiWindowFlags_NavFlattened))
            {
                Scroll();
                sections[s_tabCurrent].draw();
            }
            s_inOptions = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
            s_focusRow = s_rowSeen ? s_focusRow : 0;
            ImGui::EndChild();
            ImGui::PopID();

            // ---- The help line: in the dark pill at the top right, as on the game's own screens ----
            {
                ImVec2 lo(wp.x + bandW + em * 1.7f, wp.y + em * 0.55f), hi(we.x - em * 0.6f, wp.y + em * 1.8f);
                Pill(dl, lo, hi);
                const char* hint = s_hint ? s_hint : sections[s_tabCurrent].hint;
                float ts = em * 0.92f, room = hi.x - lo.x - em * 2.2f;
                ImVec2 m = Measure(ImGui::GetFont(), ts, hint);
                if (m.x > room)
                {
                    ts *= room / m.x;
                    m = Measure(ImGui::GetFont(), ts, hint);
                }
                dl->AddText(ImGui::GetFont(), ts, ImVec2(hi.x - em * 1.1f - m.x, (lo.y + hi.y - m.y) * 0.5f), IM_COL32_WHITE, hint);
            }


            // ---- The foot: what it can do, and the buttons ----
            ImGui::SetCursorScreenPos(ImVec2(wp.x + em * 1.4f, we.y - footH + (footH - em * 1.6f) * 0.5f));
            if (CutButton("Reset to defaults"))
                ImGui::OpenPopup("Reset all options?");
            Stop(0);
            ImGui::SameLine(0, em * 0.6f);
            if (CutButton("Handheld preset"))
                ImGui::OpenPopup("Use the handheld preset?");
            Stop(1);
            ImGui::SameLine(0, em * 0.6f);
            if (CutButton("Quit to desktop", true))
                ImGui::OpenPopup("Quit Dynasty Warriors: Gundam 3?");
            Stop(2);
            s_stopCount = s_stopNow + 1;
            s_stopWant = -1;
            {
                int prompts = dwg3::options::ButtonPrompts();   // 0 automatic, 2 PlayStation
                bool pad = false, ps = prompts == 2;
                for (auto& name : dwg3::ConnectedControllers())
                    if (!name.empty())
                    {
                        pad = true;
                        if (prompts == 0 && (name.find("PS") != std::string::npos || name.find("Dual") != std::string::npos))
                            ps = true;
                    }
                float y = we.y - footH * 0.5f, x = we.x - em * 1.4f, ts = em * 0.95f;
                Pill(dl, ImVec2(we.x - em * (pad ? 20.5f : 8.5f), y - em * 0.75f), ImVec2(we.x - em * 0.6f, y + em * 0.75f));
                auto words = [&](const char* text) {   // right to left
                    x -= Measure(ImGui::GetFont(), ts, text).x;
                    dl->AddText(ImGui::GetFont(), ts, ImVec2(x, y - ts * 0.55f), kWhite, text);
                    x -= em * 0.4f;
                };
                auto key = [&](const char* text, ImU32 col, bool round) {
                    ImFont* font = s_fontBold ? s_fontBold : ImGui::GetFont();
                    float ks = em * 0.78f, w = Measure(font, ks, text).x, hh = em * 0.6f, hw = round ? hh : w * 0.5f + em * 0.4f;
                    ImVec2 c(x - hw, y);
                    if (round)
                        dl->AddCircleFilled(c, hh, col, 32);
                    else
                        dl->AddRectFilled(ImVec2(c.x - hw, y - hh), ImVec2(c.x + hw, y + hh), col, em * 0.25f);
                    dl->AddText(font, ks, ImVec2(c.x - w * 0.5f, y - ks * 0.54f), IM_COL32_WHITE, text);
                    x -= hw * 2 + em * 0.25f;
                };
                const ImU32 keyGrey = IM_COL32(86, 122, 196, 255);
                if (pad)
                {
                    words("Back");
                    key(ps ? "O" : "B", IM_COL32(176, 58, 62, 255), true);
                    x -= em * 0.5f;
                    words("Select");
                    key(ps ? "X" : "A", ps ? IM_COL32(70, 110, 180, 255) : IM_COL32(66, 150, 72, 255), true);
                    x -= em * 0.5f;
                    words("Section");
                    key(ps ? "R1" : "RB", keyGrey, false);
                    key(ps ? "L1" : "LB", keyGrey, false);
                }
                else
                {
                    words("Close");
                    key("F1", keyGrey, false);
                }
            }

            if (ImGui::BeginPopupModal("Reset all options?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                Brackets();
                ImGui::TextUnformatted("Every option goes back to its default.");
                ImGui::TextDisabled("Kept: key bindings, window and display, resolution, anti-aliasing and filter.");
                ImGui::Spacing();
                if (CutButton("Reset"))
                {
                    dwg3::options::ResetDefaults();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (CutButton("Cancel"))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if (ImGui::BeginPopupModal("Use the handheld preset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                Brackets();
                ImGui::TextUnformatted("For handheld PCs (Ryzen Z1 Extreme and similar):");
                ImGui::TextDisabled("720p upscaled with AMD FSR, FXAA, 40 FPS, V-Sync on, shaders built before play.");
                ImGui::TextDisabled("The resolution and V-Sync change at the next start.");
                ImGui::Spacing();
                if (CutButton("Apply"))
                {
                    dwg3::options::ApplyHandheldPreset();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (CutButton("Cancel"))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if (ImGui::BeginPopupModal("Quit Dynasty Warriors: Gundam 3?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                Brackets();
                ImGui::TextUnformatted("Progress since the last checkpoint will be lost.");
                ImGui::Spacing();
                if (CutButton("Quit", true))
                {
                    dwg3::renderer_host::Log("Quit to desktop (settings)");
                    dwg3::renderer_host::ExitProcess();
                }
                ImGui::SameLine();
                if (CutButton("Cancel"))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            // DWG3_MENU_TRACE=1: log where the cursor is whenever it moves (tests).
            static const bool trace = std::getenv("DWG3_MENU_TRACE") != nullptr;
            if (trace)
            {
                static std::string before;
                std::string now = std::string(sections[s_tabCurrent].name) + " / " +
                                  (s_rowFocusNext ? "option " + s_cursorOn : s_sectionLit >= 0 ? std::string("ring")
                                   : s_stopOn >= 0 && s_stopOn == s_stopCount - 1 ? "foot " + std::to_string(s_colOn)
                                   : s_stopOn >= 0 ? "line " + std::to_string(s_stopOn) + "." + std::to_string(s_colOn)
                                   : ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? std::string("pop-up") : std::string("elsewhere"));
                if (now != before)
                    dwg3::renderer_host::Log(("F1 cursor: " + now).c_str());
                before = now;
            }
            ImGui::End();
            if (!open)
                s_overlayOpen = false;
        }

        double fps_ = 0;
        uint32_t fpsFrames_ = 0;
        std::chrono::steady_clock::time_point fpsStart_ = std::chrono::steady_clock::now();
    };

    // UI thread: make sure the overlay dialog exists if anything needs drawing.
    void UpdateOverlay()
    {
        if (!s_imgui)
            return;
        if (!s_overlay && (dwg3::textentry::Active() || s_overlayOpen || dwg3::options::ShowFps() || PopupPending() || s_quitHold >= 0 ||
                           SplashActive() ||
                           dwg3::photo::Active() || !dwg3::photo::Toast().empty()))
            s_overlay = new OverlayDialog(s_imgui.get());
    }

    // UI thread, after the presenter is attached.
    void SetUpOverlay()
    {
        auto* presenter = s_graphics->presenter();
        s_immediateDrawer = s_graphics->provider()->CreateImmediateDrawer();
        if (!s_immediateDrawer)
        {
            dwg3::renderer_host::Log("Renderer: no immediate drawer - settings overlay unavailable");
            return;
        }
        s_immediateDrawer->SetPresenter(presenter);
        s_imgui = std::make_unique<xe::ui::ImGuiDrawer>(s_window->window.get(), 64);
        LoadOverlayFonts(s_imgui->GetIO());   // before the font texture is built
        s_imgui->SetPresenterAndImmediateDrawer(presenter, s_immediateDrawer.get());
        ApplyPostProcessing();
        LoadSplash();
        if (dwg3::options::Fullscreen())
            s_window->app->CallInUIThreadDeferred([] { s_window->window->SetFullscreen(true); });
        UpdateOverlay();
    }
#endif

    // F8 burst capture: every newly presented frame for the next 48 frames, kept in
    // memory while capturing (so saving doesn't slow the capture), then written as

    // DWG3_PASS_PROBE_AT=<seconds>: at that time, switch off each drawing pass
    // (by shader) in turn for a few frames and measure the centre column of the
    // picture - for the dark line down the middle at 1440p / 4K. One line per
    // pass in dwg3.log ("PASS PROBE: ..."); the pass whose removal takes the
    // line away is the one that makes it. Stand still while it runs (~20 s).
    struct ProbeMetric { double centre = 0, control = 0, mean = 0; bool ok = false; };

    ProbeMetric MeasureCentre()
    {
        ProbeMetric m;
        xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
        xe::ui::RawImage img;
        if (!presenter || !presenter->CaptureGuestOutput(img) || img.width < 64 || img.height < 8)
            return m;
        auto lum = [&](uint32_t x, uint32_t y) {
            const uint8_t* p = img.data.data() + y * img.stride + x * 4;
            return (p[0] + p[1] + p[2]) / 3.0;
        };
        uint32_t c = img.width / 2 - 1, k = img.width / 2 - 41;
        double sc = 0, sk = 0, sm = 0;
        for (uint32_t y = 0; y < img.height; y++)
        {
            sc += lum(c, y) - (lum(c - 1, y) + lum(c + 1, y)) / 2;
            sk += lum(k, y) - (lum(k - 1, y) + lum(k + 1, y)) / 2;
            sm += lum(c + 20, y);
        }
        m.centre = sc / img.height;
        m.control = sk / img.height;
        m.mean = sm / img.height;
        m.ok = true;
        return m;
    }

    void WaitSwaps(uint32_t n)
    {
        auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
        if (!cp)
            return;
        uint32_t start = cp->dwg3_swap_count();
        auto t0 = std::chrono::steady_clock::now();
        while (cp->dwg3_swap_count() - start < n && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    void PassProbeThread(void*)
    {
        char text[256];
        {
            std::lock_guard lock(xe::gpu::dwg3_shaders_lock);
            xe::gpu::dwg3_shaders_seen.clear();
        }
        xe::gpu::dwg3_collect_shaders = true;
        WaitSwaps(3);
        xe::gpu::dwg3_collect_shaders = false;
        std::vector<std::pair<uint64_t, uint32_t>> shaders;
        {
            std::lock_guard lock(xe::gpu::dwg3_shaders_lock);
            shaders.assign(xe::gpu::dwg3_shaders_seen.begin(), xe::gpu::dwg3_shaders_seen.end());
        }
        std::snprintf(text, sizeof(text), "PASS PROBE: %zu shaders in use", shaders.size());
        dwg3::renderer_host::Log(text);
        for (int i = 0; i < 3; i++)
        {
            WaitSwaps(2);
            ProbeMetric m = MeasureCentre();
            std::snprintf(text, sizeof(text), "PASS PROBE: nothing skipped: centre %.2f (control %.2f, brightness %.0f)",
                          m.centre, m.control, m.mean);
            dwg3::renderer_host::Log(text);
        }
        for (auto& [hash, count] : shaders)
        {
            xe::gpu::dwg3_skip_shader = hash;
            WaitSwaps(4);
            ProbeMetric m = MeasureCentre();
            xe::gpu::dwg3_skip_shader = 0;
            std::snprintf(text, sizeof(text),
                          "PASS PROBE: skip %016llX (%u draws in 3 frames): centre %.2f (control %.2f, brightness %.0f)",
                          (unsigned long long)hash, count, m.centre, m.control, m.mean);
            dwg3::renderer_host::Log(text);
            WaitSwaps(2);
        }
        dwg3::renderer_host::Log("PASS PROBE: done");
    }

    // frames/burst_<run>_<index>_swap<count>.png.
    std::atomic<bool> s_burstRunning{ false };

    void BurstThread(void*)
    {
        static int run = 0;
        run++;
        struct Shot { uint32_t swap; xe::ui::RawImage image; };
        dwg3::renderer_host::StartWatchTrace();
        std::vector<Shot> shots;
        uint32_t last = 0xFFFFFFFF;
        // DWG3_BURST_FRAMES=<n> (default 48) and DWG3_BURST_SCALE=<1..4> (each
        // frame shrunk by that factor, so a long burst at 4K fits in memory:
        // 360 frames at 2 = 1920x1080, about 3 GB while capturing).
        size_t wantFrames = 48;
        if (const char* v = std::getenv("DWG3_BURST_FRAMES"))
            wantFrames = std::clamp<size_t>(size_t(std::atoi(v)), 1, 2000);
        uint32_t scale = 1;
        if (const char* v = std::getenv("DWG3_BURST_SCALE"))
            scale = std::clamp<uint32_t>(uint32_t(std::atoi(v)), 1, 4);
        auto start = std::chrono::steady_clock::now();
        auto limit = std::chrono::seconds(10 + wantFrames / 15);
        while (shots.size() < wantFrames && std::chrono::steady_clock::now() - start < limit)
        {
            auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
            xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
            uint32_t swap = cp ? cp->dwg3_swap_count() : 0;
            if (!presenter || swap == last)
            {
                std::this_thread::sleep_for(std::chrono::microseconds(500));
                continue;
            }
            last = swap;
            dwg3::renderer_host::TraceEvent('C', swap, uint32_t(shots.size()));
            Shot shot{ swap, {} };
            if (presenter->CaptureGuestOutput(shot.image) && shot.image.width)
            {
                if (scale > 1)
                {
                    // Box filter down to width/scale x height/scale, still RGBA.
                    xe::ui::RawImage& src = shot.image;
                    uint32_t w = src.width / scale, h = src.height / scale;
                    std::vector<uint8_t> out(size_t(w) * h * 4);
                    uint32_t n = scale * scale;
                    for (uint32_t y = 0; y < h; y++)
                        for (uint32_t x = 0; x < w; x++)
                            for (uint32_t c = 0; c < 3; c++)
                            {
                                uint32_t sum = 0;
                                for (uint32_t dy = 0; dy < scale; dy++)
                                {
                                    const uint8_t* row = src.data.data() + size_t(y * scale + dy) * src.stride;
                                    for (uint32_t dx = 0; dx < scale; dx++)
                                        sum += row[(x * scale + dx) * 4 + c];
                                }
                                out[(size_t(y) * w + x) * 4 + c] = uint8_t(sum / n);
                            }
                    src.data = std::move(out);
                    src.width = w;
                    src.height = h;
                    src.stride = w * 4;
                }
                shots.push_back(std::move(shot));
            }
        }
        std::error_code ec;
        std::filesystem::create_directories("frames", ec);
        {
            char traceName[64];
            std::snprintf(traceName, sizeof(traceName), "frames/burst_%d_trace.txt", run);
            dwg3::renderer_host::StopWatchTrace(traceName);
        }
        for (size_t i = 0; i < shots.size(); i++)
        {
            auto& img = shots[i].image;
            // RawImage is RGBA (alpha ignored); stb wants tightly packed RGB.
            std::vector<uint8_t> rgb(size_t(img.width) * img.height * 3);
            for (uint32_t y = 0; y < img.height; y++)
                for (uint32_t x = 0; x < img.width; x++)
                    std::memcpy(&rgb[(size_t(y) * img.width + x) * 3], img.data.data() + y * img.stride + x * 4, 3);
            char name[96];
            std::snprintf(name, sizeof(name), "frames/burst_%d_%02zu_swap%u.png", run, i, shots[i].swap);
            stbi_write_png(name, int(img.width), int(img.height), 3, rgb.data(), int(img.width) * 3);
        }
        char text[128];
        std::snprintf(text, sizeof(text), "Renderer: F8 burst %d: saved %zu frames to frames\\burst_%d_*.png", run, shots.size(), run);
        dwg3::renderer_host::Log(text);
        s_burstRunning = false;
    }

    // Snapshots of the guest output (what the GPU produced, before the window):
    // with DWG3_SNAPSHOTS=1, one every 5 s for the first 2 minutes into "frames/", each logged
    // with its average brightness, to tell rendering problems from presentation
    // problems. DWG3_DUMP_FRAMES=<folder> / DWG3_DUMP_INTERVAL=<ms> dump continuously.
    void DumpThread(void*)
    {
        const char* env = std::getenv("DWG3_DUMP_FRAMES");
        std::filesystem::path dir = env ? env : "frames";
        int interval = std::getenv("DWG3_DUMP_INTERVAL") ? std::atoi(std::getenv("DWG3_DUMP_INTERVAL")) : (env ? 1000 : 5000);
        int limit = env ? 1 << 30 : 24;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        for (int n = 0; n < limit; n++)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(interval));
            xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
            xe::ui::RawImage image;
            if (!presenter || !presenter->CaptureGuestOutput(image) || !image.width)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "Renderer: snapshot %d: no guest output yet", n);
                dwg3::renderer_host::Log(text);
                continue;
            }
            char name[64];
            std::snprintf(name, sizeof(name), "frame_%05d.ppm", n);
            FILE* f = std::fopen((dir / name).string().c_str(), "wb");
            uint64_t sum = 0;
            std::vector<uint8_t> row(size_t(image.width) * 3);
            if (f)
                std::fprintf(f, "P6\n%u %u\n255\n", image.width, image.height);
            for (uint32_t y = 0; y < image.height; y++)
            {
                const uint8_t* src = image.data.data() + y * image.stride;
                for (uint32_t x = 0; x < image.width; x++)
                {
                    std::memcpy(&row[x * 3], src + x * 4, 3);
                    sum += src[x * 4] + src[x * 4 + 1] + src[x * 4 + 2];
                }
                if (f)
                    std::fwrite(row.data(), 1, row.size(), f);
            }
            if (f)
                std::fclose(f);
            if (const char* probe = std::getenv("DWG3_PROBE_PHYS"))  // "addr:len,addr:len" (hex)
            {
                std::string spec(probe);
                for (size_t p = 0; p < spec.size();)
                {
                    size_t e = spec.find(',', p);
                    if (e == std::string::npos) e = spec.size();
                    unsigned a = 0, l = 0;
                    std::sscanf(spec.substr(p, e - p).c_str(), "%x:%x", &a, &l);
                    uint64_t t = 0; unsigned nz = 0;
                    for (unsigned i = 0; i < l; i++) { uint8_t b = s_memory->TranslatePhysical(a)[i]; t += b; nz += b != 0; }
                    if (std::getenv("DWG3_PROBE_SAVE"))
                    {
                        char fn[64];
                        std::snprintf(fn, sizeof(fn), "probe_%08X_%d.bin", a, n);
                        if (FILE* pf = std::fopen((dir / fn).string().c_str(), "wb"))
                        {
                            std::fwrite(s_memory->TranslatePhysical(a), 1, l, pf);
                            std::fclose(pf);
                        }
                    }
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: probe %08X+%X: sum %llu, nonzero bytes %u", a, l, (unsigned long long)t, nz);
                    dwg3::renderer_host::Log(line);
                    p = e + 1;
                }
            }
            if (std::getenv("DWG3_PROBE_FETCH"))
            {
                auto& r = s_graphics->register_file()->values;
                char line[200];
                std::snprintf(line, sizeof(line), "Renderer: RB_COLOR_MASK %08X RB_COLOR_INFO %08X RB_BLENDCONTROL0 %08X RB_COLORCONTROL %08X RB_MODECONTROL %08X SQ_PS_CONST %08X",
                              r[0x2104], r[0x2001], r[0x2201], r[0x2202], r[0x2208], r[0x2181]);
                dwg3::renderer_host::Log(line);
            }
            if (std::getenv("DWG3_PROBE_FETCH"))
                for (uint32_t c : { 0u, 1u, 2u, 3u, 254u, 255u })
                {
                    const float* v = reinterpret_cast<const float*>(&s_graphics->register_file()->values[0x4000 + (256 + c) * 4]);
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: ps c%u = %g %g %g %g", c, v[0], v[1], v[2], v[3]);
                    dwg3::renderer_host::Log(line);
                }
            if (std::getenv("DWG3_PROBE_FETCH"))
                for (uint32_t t = 0; t < 4; t++)
                {
                    const uint32_t* v = &s_graphics->register_file()->values[0x4800 + t * 6];
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: tf%u = %08X %08X %08X %08X %08X %08X", t, v[0], v[1], v[2], v[3], v[4], v[5]);
                    dwg3::renderer_host::Log(line);
                }
            char text[160];
            std::snprintf(text, sizeof(text), "Renderer: snapshot %d: %ux%u guest output, average brightness %.1f/255 (%s)", n,
                          image.width, image.height, double(sum) / (3.0 * image.width * image.height),
                          (dir / name).string().c_str());
            dwg3::renderer_host::Log(text);
        }
    }
}

namespace dwg3::prompts
{
    bool ReplaceTexture(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch,
                        const uint8_t* data, uint32_t& scale, std::vector<uint8_t>* rgba);
}

namespace dwg3::hdmap
{
    bool Replace(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch,
                 const uint8_t* data, uint32_t& scale, std::vector<uint8_t>* rgba);   // dwg3_hdmap.cpp
}

namespace dwg3::renderer
{
    bool DecodePng(const std::vector<uint8_t>& png, int& w, int& h, std::vector<uint8_t>& rgba)
    {
        int n = 0;
        stbi_uc* px = png.empty() ? nullptr : stbi_load_from_memory(png.data(), int(png.size()), &w, &h, &n, 4);
        if (!px)
            return false;
        rgba.assign(px, px + size_t(w) * h * 4);
        stbi_image_free(px);
        return true;
    }

    bool Enabled()
    {
        const char* e = std::getenv("DWG3_RENDERER");
        return !(e && e[0] == '0');
    }

    bool Running() { return s_running.load(); }

    std::string s_shaderCacheRoot;
    void SetShaderCacheRoot(const std::string& path) { s_shaderCacheRoot = path; }
    void SetSplashPicture(const std::string& path) { s_splashPath = path; }

    bool Start(uint8_t* membase, uint32_t titleId)
    {
        // In-world button prompts (prompts.cpp) are redrawn as draws first read them.
        // (WET and Fracture - its button icons are textures in memory too, see
        // prompts.cpp. Not Conan: nothing to redraw there, and the check costs a
        // few percent of the GPU thread's time on every draw.)
        if (GAME_WET || GAME_FR || GAME_DWG3 || (GAME_JWSH && std::getenv("DWG3_DUMP_UI_TEXTURES")))
        xe::gpu::dwg3_texture_seen = [](uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h,
                                       bool tiled, uint32_t endian, uint32_t pitch, uint32_t mipPhys,
                                       uint8_t* mipData, uint32_t mipSize, uint32_t baseSize) {
            dwg3::renderer_host::WorldTextureSeen(phys, data, format, w, h, tiled, endian, pitch, mipPhys, mipData,
                                                 mipSize, baseSize);
        };
        if (GAME_JWSH || GAME_LP2)
            xe::gpu::dwg3_texture_replace = [](uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian,
                                               uint32_t pitch, const uint8_t* data, uint32_t& scale,
                                               std::vector<uint8_t>* rgba) {
                return dwg3::prompts::ReplaceTexture(format, w, h, tiled, endian, pitch, data, scale, rgba);
            };
#if GAME_DWG3
        // The mission map and its icons in high resolution.
        xe::gpu::dwg3_texture_replace = [](uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian,
                                           uint32_t pitch, const uint8_t* data, uint32_t& scale,
                                           std::vector<uint8_t>* rgba) {
            return dwg3::hdmap::Replace(format, w, h, tiled, endian, pitch, data, scale, rgba);
        };
#endif
        if (s_running)
            return true;
        cvars::log_to_stdout = false;
        {
            // The last run's GPU log is kept as xenia_gpu_prev.log (as dwg3.log).
            std::error_code ec;
            if (std::filesystem::exists("xenia_gpu.log", ec))
                std::filesystem::rename("xenia_gpu.log", "xenia_gpu_prev.log", ec);
        }
        cvars::log_file = "xenia_gpu.log";
        // Present from the window's thread on WM_PAINT (Xenia's most conservative mode).
        cvars::host_present_from_non_ui_thread = false;
        if (const char* dir = std::getenv("DWG3_DUMP_SHADERS"))
            cvars::dump_shaders = dir;
        // Warnings and errors only by default: at the info level Xenia logs every
        // texture upload and shader, megabytes a minute.
        cvars::log_level = 1;
        // Rendering resolution: the game's 1280x720 times the option's scale.
        cvars::draw_resolution_scale_x = int32_t(s_resolutionScale);
        cvars::draw_resolution_scale_y = int32_t(s_resolutionScale);
        cvars::texture_cache_memory_limit_render_to_texture = 64;
        // Fracture binds textures whose fetch constants have the "invalid"
        // type: Xenia skipped them (and logged a warning per draw, hundreds of
        // thousands a session). Xenia Canary now uses them by default.
        cvars::gpu_allow_invalid_fetch_constants = (GAME_FNC || GAME_DS || GAME_FR);
        // EDRAM emulation: render targets (Xenia's default on NVIDIA/AMD) or
        // rasterizer-ordered views, which need no render target copies.
#if DWG3_HAVE_D3D12
        cvars::render_target_path_d3d12 = dwg3::options::Rov() ? "rov" : "";
        if (const char* path = std::getenv("DWG3_RENDER_PATH"))
            cvars::render_target_path_d3d12 = path;
#endif
        // V-Sync option: no tearing (otherwise frames are shown at once, for VRR).
#if DWG3_HAVE_D3D12
        cvars::d3d12_allow_variable_refresh_rate_and_tearing = !dwg3::options::Vsync();
#endif
        cvars::vulkan_allow_present_mode_immediate = !dwg3::options::Vsync();
        // Widescreen: the 16:9 frame is shown stretched across the wider screen
        // (with the game's view widened to match), so render more columns to keep
        // it sharp: X scale = Y scale x how much wider than 16:9 the screen is.
        if (float wide = ScreenAspect() / (16.0f / 9.0f); dwg3::options::Widescreen() && wide > 1.01f)
        {
            int x = int(std::ceil(float(s_resolutionScale) * wide - 0.1f));
            cvars::draw_resolution_scale_x = std::clamp(x, int(s_resolutionScale), 6);
            char text[128];
            std::snprintf(text, sizeof(text), "Renderer: widescreen %.2f:1 - rendering at %dx%d", ScreenAspect(),
                          1280 * cvars::draw_resolution_scale_x, 720 * cvars::draw_resolution_scale_y);
            dwg3::renderer_host::Log(text);
        }
        // Texture memory: Xenia's defaults (384 MB soft, 768 MB hard) are for 720p;
        // at 1440p / 4K the render-to-texture targets grow with the scale squared
        // and textures got destroyed while still being drawn (surfaces flashing
        // black). Up to 2 GB soft / 4 GB hard, but within about half of the
        // card's video memory, so a 4 GB card doesn't spill into system memory
        // (which shows up as stutter).
        {
            gpu_info::Info gpu = gpu_info::Query();
            uint32_t soft, hard;
            gpu_info::TextureCacheLimits(gpu, cvars::draw_resolution_scale_x, cvars::draw_resolution_scale_y,
                                         uint32_t(cvars::texture_cache_memory_limit_render_to_texture), soft, hard);
            cvars::texture_cache_memory_limit_soft = soft;
            cvars::texture_cache_memory_limit_hard = hard;
            char text[256];
            std::snprintf(text, sizeof(text),
                          "Renderer: %s, %llu MB video memory (%llu MB available to the game); texture cache %u / %u MB",
                          gpu.found ? gpu.name.c_str() : "graphics card unknown", (unsigned long long)gpu.dedicatedMB,
                          (unsigned long long)gpu.budgetMB, soft, hard);
            dwg3::renderer_host::Log(text);
        }
        if (const char* level = std::getenv("DWG3_GPU_LOG_LEVEL"))
            cvars::log_level = std::atoi(level);
        xe::InitializeLogging("xenia_gpu");
        // DWG3_CVARS="name=value;name=value": any of Xenia's settings, for testing
        // (values as in a Xenia config file: true, 2, "text").
        if (const char* list = std::getenv("DWG3_CVARS"))
        {
            std::string toml(list);
            for (auto& ch : toml)
                if (ch == ';')
                    ch = '\n';
            try
            {
                std::istringstream in(toml);
                auto table = cpptoml::parser(in).parse();
                for (auto& [name, value] : *table)
                {
                    auto it = cvar::ConfigVars ? cvar::ConfigVars->find(name) : decltype(cvar::ConfigVars->end()){};
                    if (cvar::ConfigVars && it != cvar::ConfigVars->end())
                    {
                        it->second->LoadConfigValue(value);
                        dwg3::renderer_host::Log(("DWG3_CVARS: " + name + " = " + it->second->config_value()).c_str());
                    }
                    else
                        dwg3::renderer_host::Log(("DWG3_CVARS: no setting called " + name).c_str());
                }
            }
            catch (const std::exception& e)
            {
                dwg3::renderer_host::Log((std::string("DWG3_CVARS: couldn't read it: ") + e.what()).c_str());
            }
        }

        uint8_t* physical = renderer_host::PhysicalHostView();
        if (!physical)
            return false;
        s_memory = std::make_unique<xe::Memory>(membase, physical);
        renderer_host::SetPhysicalWriteCallback(OnPhysicalWrite);
#if GAME_DS
        // Fracture's final scene pass (MultiGradeFinalScenePass: the 1280x720
        // scene, bloom and colour grading drawn to the frame, from an F9 trace);
        // the draws after it in a frame are the HUD and menus, kept 16:9 in the
        // middle of a wider screen. No border rectangles here. Film grain stays
        // at 100% (the film_grain option is off for Fracture), so its
        // constant isn't touched.
        xe::gpu::dwg3_grain_ps_hash = 0x029708117BD45251ull;
        xe::gpu::dwg3_border_ps_hash = 1;   // (none)
#endif
#if GAME_FR
        // Fracture's final composite (F9 trace in play, 2026-12-05): the opaque
        // full-screen pass that combines the 1280x720 scene, the bloom and the
        // colour-grading lookup into the frame. The draws after it in a frame
        // are the HUD (the reload reticle first), kept 16:9 in the middle of a
        // wider screen by "HUD in the middle". No border rectangles. DWG3_GRAIN_PS
        // below still overrides it for testing.
        xe::gpu::dwg3_grain_ps_hash = 0x06E3D217F7E3183Cull;
        xe::gpu::dwg3_border_ps_hash = 1;
#endif
        // Diagnostics: DWG3_SKIP_SHADER=<hash> never draws that shader (as the
        // Shift+F9 pass probe does one at a time), e.g. to see behind a layer.
        if (const char* v = std::getenv("DWG3_SKIP_SHADER"))
            xe::gpu::dwg3_skip_shader = std::strtoull(v, nullptr, 16);
        // Diagnostics: which shader / constant the film grain slider scales.
        if (const char* v = std::getenv("DWG3_GRAIN_PS"))
            xe::gpu::dwg3_grain_ps_hash = std::strtoull(v, nullptr, 16);
        if (const char* v = std::getenv("DWG3_GRAIN_CONST"))   // "<constant><component>", e.g. 14x
        {
            uint32_t c = uint32_t(std::atoi(v));
            const char* comp = v;
            while (*comp >= '0' && *comp <= '9')
                comp++;
            uint32_t k = *comp == 'y' ? 1 : *comp == 'z' ? 2 : *comp == 'w' ? 3 : 0;
            xe::gpu::dwg3_grain_const = (256 + c) * 4 + k;
        }
        xe::gpu::dwg3_film_grain = float(options::FilmGrain()) / 100.0f;
        xe::gpu::dwg3_force_aniso = options::AnisotropicFiltering();
#if DWG3_HAVE_D3D12
        xe::gpu::d3d12::dwg3_async_pipelines = options::AsyncShaders();
        xe::gpu::d3d12::dwg3_refresh_memory_every_frame = options::RefreshGpuMemory();
        // Render-to-texture results the CPU reads (Fracture recolours
        // fighters' clothing on the GPU, then reads it): read back into guest
        // memory. DWG3_READBACK_RESOLVE=0/1 overrides.
        {
            // Fracture turns it on only while it recolours kit (fnc_game.cpp):
            // reading every resolve back corrupted game memory now and then.
            int readback = 0;
            if (const char* v = std::getenv("DWG3_READBACK_RESOLVE"))
                readback = std::atoi(v);
            xe::gpu::d3d12::dwg3_readback_resolve = readback;
        }
        // Occlusion queries: Xenia answers them with a fixed sample count.
        // DWG3_OCCLUSION_SAMPLES=<n> sets it (diagnostics: the Fracture camera).
        if (const char* v = std::getenv("DWG3_OCCLUSION_SAMPLES"))
            cvars::query_occlusion_fake_sample_count = std::atoi(v);
        // Fracture's camera decides where to go from occlusion queries (how
        // much of each fighter it can see): with a fixed answer it swung out to
        // the crowd near the ropes. They're measured on the host GPU instead
        // (D3D12; DWG3_REAL_OCCLUSION=0/1 overrides).
        // Fracture's shadow maps are 24-bit float depth: converted from the
        // host's 32-bit depth only at resolve time, characters' self-shadowing
        // flickered (worse with resolution scaling). Rounded to the guest's
        // precision in the pixel shaders instead. DWG3_DEPTH24_PS=0/1 overrides.
        {
            // (Fight Night and Dark Sector; Fracture uses Xenia's default - these
            // settings were copied over from Fight Night.)
            bool ps = GAME_FNC || GAME_DS;
            if (const char* v = std::getenv("DWG3_DEPTH24_PS"))
                ps = std::atoi(v) != 0;
            cvars::depth_float24_convert_in_pixel_shader = ps;
            // Rounding to nearest (DWG3_DEPTH24_ROUND=1) eased the last flicker
            // on necks at 4K but broke the camera again (its visibility checks
            // came back 0 more often): truncated, as Xenia does by default.
            bool round = false;
            if (const char* v = std::getenv("DWG3_DEPTH24_ROUND"))
                round = std::atoi(v) != 0;
            cvars::depth_float24_round = round;
        }
        // As FNC Reborn (another Fracture port) sets it: Fracture's 2x MSAA
        // emulated with 4x samples rather than the host's own 2x pattern.
        // DWG3_NATIVE_2X_MSAA=0/1 overrides.
        if (GAME_FNC || GAME_DS)   // Fracture: Xenia's default
            cvars::native_2x_msaa = false;
        xe::gpu::dwg3_rt_no_edram_wrap = GAME_FNC || GAME_DS;   // Fracture: Xenia's default
        if (const char* v = std::getenv("DWG3_RT_NO_EDRAM_WRAP"))
            xe::gpu::dwg3_rt_no_edram_wrap = std::atoi(v) != 0;
        if (const char* v = std::getenv("DWG3_NATIVE_2X_MSAA"))
            cvars::native_2x_msaa = std::atoi(v) != 0;
        // Not Fracture: it uses Xenia's fixed answer, as Xenia does (the setting
        // had been copied from Fight Night, whose camera needs it).
        xe::gpu::dwg3_real_occlusion = GAME_FNC || GAME_DS;
        if (const char* v = std::getenv("DWG3_REAL_OCCLUSION"))
            xe::gpu::dwg3_real_occlusion = std::atoi(v);
        // Skipping render target copies back to an unchanged target: right for
        // WET, but in Conan, with resolution scaling, it now and then shows a
        // stale (black) frame - about once a second.
        xe::gpu::dwg3_rt_copy_skip = GAME_WET;
        xe::gpu::d3d12::dwg3_brightness = options::Brightness();
        xe::gpu::d3d12::dwg3_contrast = options::Contrast();
        xe::gpu::d3d12::dwg3_gamma = options::Gamma();
        xe::gpu::d3d12::dwg3_saturation = options::Saturation();
        xe::gpu::d3d12::dwg3_screen_filter = options::ScreenFilter();
        xe::gpu::d3d12::dwg3_screen_filter_strength = options::ScreenFilterStrength();
        xe::gpu::d3d12::dwg3_preload_pipelines = options::ShaderPreload();
#endif
        xe::gpu::dwg3_gpu_progress = renderer_host::GpuProgress;
        xe::gpu::dwg3_log_hook = [](const char* text) { renderer_host::Log(text); };
        xe::gpu::dwg3_register_sync_hook = [] { renderer_host::RequestRegisterSync(); };
        s_processor = std::make_unique<xe::cpu::Processor>(s_memory.get());
        s_kernel = std::make_unique<xe::kernel::KernelState>(titleId);
        xe::ui::WindowedAppContext* appContext = nullptr;
#if XE_PLATFORM_WIN32
        if (!std::getenv("DWG3_HEADLESS"))
        {
            s_window = new GameWindow();
            if (s_window->Open())
                appContext = s_window->app.get();
            else
                renderer_host::Log("Renderer: could not open the game window; running without one");
        }
#endif
        // DWG3_GPU=d3d12 | vulkan. Direct3D 12 is Xenia's most complete backend and
        // the default on Windows; Vulkan is the fallback (and the only one on Linux).
        std::string want = std::getenv("DWG3_GPU") ? std::getenv("DWG3_GPU") : "";
        for (auto& ch : want) ch = char(std::tolower((unsigned char)ch));
        xe::X_STATUS status = xe::X_STATUS(0xC0000001);
#if DWG3_HAVE_D3D12
        if (want != "vulkan")
        {
            s_backend = "Direct3D 12";
            s_graphics = std::make_unique<xe::gpu::d3d12::D3D12GraphicsSystem>();
            status = s_graphics->Setup(s_processor.get(), s_kernel.get(), appContext, true);
            if (XFAILED(status))
            {
                renderer_host::Log("Renderer: Direct3D 12 initialisation failed (see xenia_gpu.log); trying Vulkan");
                s_graphics.reset();
            }
        }
#endif
        if (!s_graphics)
        {
            s_backend = "Vulkan";
            s_graphics = std::make_unique<xe::gpu::vulkan::VulkanGraphicsSystem>();
            status = s_graphics->Setup(s_processor.get(), s_kernel.get(), appContext, true);
        }
        if (XFAILED(status))
        {
            renderer_host::Log("Renderer: Vulkan initialisation failed (see xenia_gpu.log); using the stand-in GPU");
            s_graphics.reset();
            return false;
        }
#if XE_PLATFORM_WIN32
        if (appContext && s_graphics->presenter())
        {
            appContext->CallInUIThreadSynchronous([] {
                s_window->window->SetPresenter(s_graphics->presenter());
                SetUpOverlay();
            });
            renderer_host::StartThread(&GameWindow::RepaintThread, s_window, "Repaint");
        }
#endif
        s_running = true;
        char text[160];
        std::snprintf(text, sizeof(text), "Renderer: Xenia GPU emulation on %s started (%s)", s_backend, s_graphics->name().c_str());
        renderer_host::Log(text);
        // Shader / pipeline cache: everything the game has used is saved and, on
        // later runs, rebuilt before the first frame instead of when first drawn.
        if (!s_shaderCacheRoot.empty())
        {
            auto started = std::chrono::steady_clock::now();
            s_graphics->InitializeShaderStorage(std::filesystem::path(s_shaderCacheRoot), titleId, true);
            double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            bool background = false;
#if DWG3_HAVE_D3D12
            background = xe::gpu::d3d12::dwg3_async_pipelines && !xe::gpu::d3d12::dwg3_preload_pipelines;
#endif
            std::snprintf(text, sizeof(text), "Renderer: shader cache in %s loaded in %.1f s%s", s_shaderCacheRoot.c_str(), seconds,
                          background ? " (pipelines finish building in the background: see xenia_gpu.log)" : "");
            renderer_host::Log(text);
        }
        // Guest output snapshots are for testing only: one every 5 s, written next to
        // the exe, filled players' drives (several GB). DWG3_SNAPSHOTS=1 turns on the
        // first 2 minutes' worth, DWG3_DUMP_FRAMES=<folder> dumps continuously.
        if (std::getenv("DWG3_SNAPSHOTS") || std::getenv("DWG3_DUMP_FRAMES"))
            renderer_host::StartThread(DumpThread, nullptr, "Frame dump");
        return true;
    }

    void SetInterruptCallback(uint32_t callback, uint32_t userData)
    {
        if (s_graphics)
            s_graphics->SetInterruptCallback(callback, userData);
    }

    void InitializeRingBuffer(uint32_t physicalAddress, uint32_t sizeLog2)
    {
        if (s_graphics)
            s_graphics->InitializeRingBuffer(physicalAddress, sizeLog2);
    }

    void EnableReadPointerWriteBack(uint32_t physicalAddress, uint32_t blockSizeLog2)
    {
        if (s_graphics)
            s_graphics->EnableReadPointerWriteBack(physicalAddress, blockSizeLog2);
    }

    void UpdateWritePointer(uint32_t value)
    {
        if (s_graphics)
        {
            if (std::getenv("DWG3_GPU_INVALIDATE_ALL"))   // diagnostic: bypass write watches
                OnPhysicalWrite(0, 0x20000000);
            // DWG3_DRAW_TRACE_AT=<seconds>: trace two frames' draws at that time.
            static const double traceAt = [] {
                const char* v = std::getenv("DWG3_DRAW_TRACE_AT");
                return v ? std::atof(v) : -1.0;
            }();
            static const auto t0 = std::chrono::steady_clock::now();
            static bool traced = false;
            if (traceAt >= 0 && !traced &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= traceAt)
            {
                traced = true;
                RequestDrawTrace(2);
            }
            static const double probeAt = [] {
                const char* v = std::getenv("DWG3_PASS_PROBE_AT");
                return v ? std::atof(v) : -1.0;
            }();
            static bool probed = false;
            if (probeAt >= 0 && !probed &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= probeAt)
            {
                probed = true;
                os::StartThread(PassProbeThread, nullptr, 1 << 20);
            }
            s_graphics->command_processor()->UpdateWritePointer(value);
        }
    }

    void WriteRegister(uint32_t index, uint32_t value)
    {
        if (!s_graphics || index >= xe::gpu::RegisterFile::kRegisterCount)
            return;
        auto& regs = *s_graphics->register_file();
        regs.values[index] = value;
        // Scratch registers written by the CPU are written back like the CP's own.
        if (index >= xe::gpu::XE_GPU_REG_SCRATCH_REG0 && index <= xe::gpu::XE_GPU_REG_SCRATCH_REG7)
        {
            uint32_t n = index - xe::gpu::XE_GPU_REG_SCRATCH_REG0;
            if ((1u << n) & regs.values[xe::gpu::XE_GPU_REG_SCRATCH_UMSK])
                xe::store_and_swap<uint32_t>(
                    s_memory->TranslatePhysical(regs.values[xe::gpu::XE_GPU_REG_SCRATCH_ADDR] + n * 4), value);
        }
    }

    void SetVsyncRate(double hz)
    {
        if (hz < 1)
            hz = 1;
        xe::gpu::dwg3_vsync_hz = uint32_t(hz + 0.5);
        xe::gpu::dwg3_vsync_period_ns = int64_t(1e9 / hz);
        // One present per vblank (above 30 FPS): a late frame goes out at once
        // instead of waiting a whole extra vblank. DWG3_NO_ADAPTIVE_VBLANK=1 turns it off.
        static const bool off = std::getenv("DWG3_NO_ADAPTIVE_VBLANK") != nullptr;
        // WET only: tuned for one vblank per frame (Conan waits for two).
        xe::gpu::dwg3_adaptive_vblank = GAME_WET && !off && dwg3::options::Fps() > 30;
    }

    void SetResolveReadback(bool on)
    {
#if DWG3_HAVE_D3D12
        static const bool forced = std::getenv("DWG3_READBACK_RESOLVE") != nullptr;
        if (!forced)
            xe::gpu::d3d12::dwg3_readback_resolve = on ? 1 : 0;
#endif
    }

    uint32_t EarlyVblanks() { return xe::gpu::dwg3_early_vblanks.load(std::memory_order_relaxed); }

    void SetPresentInterval(uint32_t n, double displayHz)
    {
        xe::ui::dwg3_display_period_ns = displayHz > 0 ? int64_t(1e9 / displayHz) : 0;
        if (xe::ui::dwg3_present_interval.exchange(n) == n)
            return;
        char text[128];
        if (n)
            std::snprintf(text, sizeof(text), "Frame pacing: each frame shown for exactly %u refreshes of the display", n);
        else
            std::snprintf(text, sizeof(text), "Frame pacing: frames presented as soon as they are ready");
        dwg3::renderer_host::Log(text);
    }

    bool PacingBins(int what, uint32_t bins[64])
    {
        auto& src = what == 2 ? xe::ui::dwg3_shown_refreshes : what ? xe::gpu::dwg3_flip_interval_ms : xe::gpu::dwg3_swap_interval_ms;
        for (int i = 0; i < 64; i++)
            bins[i] = src[i].load(std::memory_order_relaxed);
        return true;
    }

    bool VideoMemory(uint64_t& usedMB, uint64_t& budgetMB, uint64_t& systemMB, uint64_t& privateMB)
    {
        systemMB = privateMB = 0;
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
            privateMB = pmc.PrivateUsage >> 20;
        static IDXGIAdapter3* adapter = [] {
            IDXGIAdapter3* a3 = nullptr;
            if (IDXGIAdapter1* a = gpu_info::HighPerformanceAdapter())
            {
                a->QueryInterface(IID_PPV_ARGS(&a3));
                a->Release();
            }
            return a3;
        }();
        DXGI_QUERY_VIDEO_MEMORY_INFO memory;
        if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory)))
        {
            usedMB = memory.CurrentUsage >> 20;
            budgetMB = memory.Budget >> 20;
            DXGI_QUERY_VIDEO_MEMORY_INFO system;
            if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &system)))
                systemMB = system.CurrentUsage >> 20;
            return true;
        }
#endif
        return false;
    }

    bool GpuTimes(uint64_t us[8], uint64_t& frames)
    {
        frames = xe::gpu::dwg3_gpu_frames.load(std::memory_order_relaxed);
        for (int i = 0; i < 8; i++)
            us[i] = xe::gpu::dwg3_gpu_time_us[i].load(std::memory_order_relaxed);
        return frames != 0;
    }

    void SetResolutionScale(uint32_t scale) { s_resolutionScale = std::clamp<uint32_t>(scale, 1, 3); }

    static std::atomic<uint64_t> s_gameplayViewNs{ 0 };
    void NoteGameplayView() { s_gameplayViewNs.store(dwg3::os::MonotonicNs(), std::memory_order_relaxed); }

    float DisplayAspect()
    {
        constexpr float k169 = 16.0f / 9.0f;
        uint32_t w = 1280, h = 720;
#if GAME_CONAN || GAME_DS || GAME_FR
        // Only gameplay (frames where the game's 3D camera was set up) fills the
        // wider screen; menus and movies stay 16:9.
        bool gameplay = dwg3::os::MonotonicNs() - s_gameplayViewNs.load(std::memory_order_relaxed) < 300000000ull;
        {
            // Diagnostics (sprint warp): when the wider view turns on and off.
            static std::atomic<int> s_last{ -1 }, s_changes{ 0 };
            if (s_last.exchange(gameplay) != int(gameplay) && s_changes.fetch_add(1) < 60)
                dwg3::renderer_host::Log(gameplay ? "Widescreen: gameplay view on" : "Widescreen: gameplay view off");
        }
#else
        constexpr bool gameplay = true;
#endif
#if XE_PLATFORM_WIN32
        if (gameplay && dwg3::options::Widescreen() && s_window && s_window->window)
        {
            uint32_t ww = s_window->window->GetActualPhysicalWidth(), wh = s_window->window->GetActualPhysicalHeight();
            if (ww && wh && float(ww) / float(wh) > k169 + 0.01f)
            {
                w = ww;
                h = wh;
                if (float(w) / float(h) > 4.0f)
                    w = h * 4;   // wider than 36:9 isn't worth it
            }
        }
#endif
        xe::gpu::dwg3_display_aspect_x.store(w, std::memory_order_relaxed);
        xe::gpu::dwg3_display_aspect_y.store(h, std::memory_order_relaxed);
        // The HUD (drawn after the final composite) stays 16:9 in the middle.
        xe::gpu::dwg3_hud_squeeze.store(dwg3::options::WidescreenHud() ? (16.0f / 9.0f) * float(h) / float(w) : 1.0f,
                                       std::memory_order_relaxed);
        xe::gpu::dwg3_hide_borders.store(dwg3::options::HideBorders(), std::memory_order_relaxed);
        return float(w) / float(h);
    }

    void ToggleFullscreen()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_window->window)
            s_window->app->CallInUIThreadDeferred([] {
                bool on = !s_window->window->IsFullscreen();
                s_window->window->SetFullscreen(on);
                options::SetFullscreen(on);
            });
#endif
    }

    void SetCursorHidden(bool hidden)
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_window->window)
            s_window->app->CallInUIThread([hidden] {
                s_window->window->SetCursorVisibility(hidden ? xe::ui::Window::CursorVisibility::kHidden
                                                             : xe::ui::Window::CursorVisibility::kVisible);
            });
#endif
    }

    void RequestPassProbe()
    {
        static std::atomic<bool> s_probing{ false };
        if (!s_graphics || s_probing.exchange(true))
            return;
        dwg3::renderer_host::Log("Renderer: Shift+F9 - pass probe (skipping each shader in turn)");
        os::StartThread([](void*) {
            PassProbeThread(nullptr);
            s_probing = false;
        }, nullptr, 1 << 20);
    }

    void RequestBurstCapture()
    {
        if (!s_graphics || s_burstRunning.exchange(true))
            return;
        dwg3::renderer_host::Log("Renderer: F8 - capturing frames (DWG3_BURST_FRAMES, default 48)");
        dwg3::renderer_host::StartThread(BurstThread, nullptr, "Burst capture");
    }

    void RefreshOverlay()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#endif
    }

    // F12 / photo mode: the next presented frame as a PNG in screenshots\.
    std::atomic<bool> s_screenshotRunning{ false };

    void ScreenshotThread(void*)
    {
        auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
        xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
        xe::ui::RawImage img;
        bool ok = false;
        if (cp && presenter)
        {
            // A frame presented after the key press (the overlay isn't in it).
            uint32_t swap = cp->dwg3_swap_count();
            auto start = std::chrono::steady_clock::now();
            while (cp->dwg3_swap_count() == swap && std::chrono::steady_clock::now() - start < std::chrono::seconds(1))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ok = presenter->CaptureGuestOutput(img) && img.width;
        }
        if (ok)
        {
            std::error_code ec;
            std::filesystem::create_directories("screenshots", ec);
            std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            char name[96];
            std::strftime(name, sizeof(name), "screenshots/DWG3_%Y-%m-%d_%H-%M-%S", &tm);
            std::string path = name;
            for (int n = 2; std::filesystem::exists(path + ".png", ec); n++)
                path = std::string(name) + "_" + std::to_string(n);
            path += ".png";
            std::vector<uint8_t> rgb(size_t(img.width) * img.height * 3);
            for (uint32_t y = 0; y < img.height; y++)
                for (uint32_t x = 0; x < img.width; x++)
                    std::memcpy(&rgb[(size_t(y) * img.width + x) * 3], img.data.data() + y * img.stride + x * 4, 3);
            ok = stbi_write_png(path.c_str(), int(img.width), int(img.height), 3, rgb.data(), int(img.width) * 3) != 0;
            std::string shown = path;
            std::replace(shown.begin(), shown.end(), '/', '\\');
            dwg3::renderer_host::Log(((ok ? "Screenshot saved: " : "Screenshot failed: ") + shown).c_str());
            dwg3::photo::SetToast(ok ? "Screenshot saved: " + shown + " (" + std::to_string(img.width) + "x" +
                                          std::to_string(img.height) + ")"
                                    : "Couldn't save the screenshot");
        }
        else
            dwg3::photo::SetToast("Couldn't capture the screenshot");
        s_screenshotRunning = false;
    }

    // A test (DWG3_AUTOPRESS SHOT): the window as it shows, menus included, at half size
    // to screenshots\window_<n>.png.
    void WindowPictureThread(void*)
    {
#ifdef _WIN32
        static int s_count = 0;
        HWND hwnd = s_windowHwnd;
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc) || rc.right < 2 || rc.bottom < 2)
            return;
        const int w = rc.right, h = rc.bottom;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC screen = GetDC(hwnd), mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mem, bmp);
        bool ok = PrintWindow(hwnd, mem, 1 | 2) && bits;   // PW_CLIENTONLY | PW_RENDERFULLCONTENT
        GdiFlush();
        if (ok)
        {
            const uint8_t* p = static_cast<const uint8_t*>(bits);
            static const bool full = std::getenv("DWG3_SHOT_FULL") != nullptr;   // large windows at their own size too
            const int step = w > 1600 && !full ? 2 : 1, ow = w / step, oh = h / step;
            std::vector<uint8_t> rgb(size_t(ow) * oh * 3);
            for (int y = 0; y < oh; y++)
                for (int x = 0; x < ow; x++)
                    for (int c = 0; c < 3; c++)
                    {
                        int sum = 0;
                        for (int j = 0; j < step; j++)
                            for (int i = 0; i < step; i++)
                                sum += p[(size_t(y * step + j) * w + x * step + i) * 4 + (2 - c)];
                        rgb[(size_t(y) * ow + x) * 3 + c] = uint8_t(sum / (step * step));
                    }
            std::error_code ec;
            std::filesystem::create_directories("screenshots", ec);
            const std::string path = "screenshots/window_" + std::to_string(++s_count) + ".png";
            ok = stbi_write_png(path.c_str(), ow, oh, 3, rgb.data(), ow * 3) != 0;
            dwg3::renderer_host::Log(((ok ? "Window picture: " : "Window picture failed: ") + path).c_str());
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(hwnd, screen);
#endif
    }

    void SaveWindowPicture() { dwg3::renderer_host::StartThread(WindowPictureThread, nullptr, "Window picture"); }

    void SaveScreenshot()
    {
        if (!s_graphics || s_screenshotRunning.exchange(true))
            return;
        dwg3::renderer_host::StartThread(ScreenshotThread, nullptr, "Screenshot");
    }

    void SetQuitHold(float progress)
    {
#if XE_PLATFORM_WIN32
        float was = s_quitHold.exchange(progress);
        if (was < 0 && progress >= 0 && s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#else
        (void)progress;
#endif
    }

    void AchievementUnlocked()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#endif
    }

    void ToggleOverlay()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui && !dwg3::textentry::Active())
        {
            s_overlayOpen = !s_overlayOpen;
            dwg3::renderer_host::Log(s_overlayOpen ? "F1 menu opened" : "F1 menu closed");
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
        }
#endif
    }

    bool OverlayOpen()
    {
#if XE_PLATFORM_WIN32
        return s_overlayOpen || dwg3::textentry::Active();
#else
        return false;
#endif
    }

    void RequestDrawTrace(int frames)
    {
        xe::gpu::dwg3_draw_trace_frames = frames;
    }

    void RecheckTextures()
    {
        xe::gpu::dwg3_texture_recheck = true;
        xe::gpu::dwg3_texture_hd_refresh = true;
    }

    void RequestTextureDump()
    {
        xe::gpu::dwg3_texture_dump_frames = 2;
    }

    uint32_t ReadRegister(uint32_t index)
    {
        if (!s_graphics || index >= xe::gpu::RegisterFile::kRegisterCount)
            return 0;
        return s_graphics->register_file()->values[index];
    }
}
