// Video (Vd*), audio (XAudio/XMA), network (NetDll) and crypto (XeCrypt/XeKeys) imports.
#include "../game.h"
#include "kernel.h"
#include "threads.h"
#include "objects.h"
#include "xma.h"
#include "apu/apu.h"
#include "gpu/renderer.h"
#include "os.h"
#include "memory.h"

#include <algorithm>
#include <TinySHA1.hpp>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <atomic>
#include <chrono>
#include <random>

using namespace dwg3;

// ---------------------------------------------------------------------------
// Video. Mode: 1280x720p60 widescreen.
// The GPU-facing entry points (ring buffer, interrupts, swap) live in gpu.cpp.
// ---------------------------------------------------------------------------
// VdQueryVideoMode(X_VIDEO_MODE*)
GUEST_IMPORT(VdQueryVideoMode)
{
    uint32_t m = Arg(ctx, 0);
    float refresh = 60.0f;
    uint32_t refreshBits;
    std::memcpy(&refreshBits, &refresh, 4);
    Zero(m, 0x30);
    St32(m + 0x00, 1280);       // display_width
    St32(m + 0x04, 720);        // display_height
    St32(m + 0x08, 0);          // is_interlaced
    St32(m + 0x0C, 1);          // is_widescreen
    St32(m + 0x10, 1);          // is_hi_def
    St32(m + 0x14, refreshBits);// refresh_rate (float)
    St32(m + 0x18, 1);          // video_standard (NTSC)
    St32(m + 0x1C, 0x4A);       // unknown_0x8a
    St32(m + 0x20, 0x01);       // unknown_0x01
}

GUEST_IMPORT(VdQueryVideoFlags) { Ret(ctx, 0x3); } // widescreen | hi-def

// VdGetCurrentDisplayGamma(u32* type, float* power)
GUEST_IMPORT(VdGetCurrentDisplayGamma)
{
    float power = 2.22222233f;
    uint32_t bits;
    std::memcpy(&bits, &power, 4);
    St32(Arg(ctx, 0), 1);
    St32(Arg(ctx, 1), bits);
}

// VdGetCurrentDisplayInformation(X_DISPLAY_INFO*): only the front-buffer size is filled.
GUEST_IMPORT(VdGetCurrentDisplayInformation)
{
    uint32_t p = Arg(ctx, 0);
    Zero(p, 0x58);
    St16(p + 0, 1280);
    St16(p + 2, 720);
    TraceCall("VdGetCurrentDisplayInformation", ctx, "partially filled");
}

#if GAME_DS
namespace dwg3::gamesettings { void ApplyAtStartup(); }
#endif
GUEST_IMPORT(VdInitializeEngines)
{
    TraceCall("VdInitializeEngines", ctx);
#if GAME_DS
    gamesettings::ApplyAtStartup();   // the game's own settings, before it sets up its graphics
#endif
    Ret(ctx, 1);
}
GUEST_IMPORT(VdShutdownEngines) {}
GUEST_IMPORT(VdIsHSIOTrainingSucceeded) { Ret(ctx, 1); }
GUEST_IMPORT(VdRetrainEDRAM) { Ret(ctx, 0); }
GUEST_IMPORT(VdRetrainEDRAMWorker) { Ret(ctx, 0); }
GUEST_IMPORT(VdEnableDisableClockGating) { Ret(ctx, 0); }

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------
GUEST_IMPORT(XAudioGetSpeakerConfig)
{
    St32(Arg(ctx, 0), 0x00010001);
    Ret(ctx, ERROR_SUCCESS);
}

// XAudioGetVoiceCategoryVolume(category, float* volume)
GUEST_IMPORT(XAudioGetVoiceCategoryVolume)
{
    float v = 1.0f;
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    St32(Arg(ctx, 1), bits);
    Ret(ctx, ERROR_SUCCESS);
}

// The audio "driver": the title's XAudio2 mixes in a callback the system calls
// once per 256-sample frame (48 kHz, 5.33 ms) and hands the result back with
// XAudioSubmitRenderDriverFrame. Nothing is played yet, but the callback has to
// run at the real rate - without it XAudio2 never processes its voices, so
// sounds never finish and the title's heap fills with them.
namespace
{
    struct AudioClient
    {
        uint32_t callback = 0, argPtr = 0;
        bool active = false;
        bool triedOutput = false;
        apu::Output* output = nullptr;  // XAudio2 voice; null = timer-paced, silent
        uint64_t next = 0;
    };
    constexpr int kMaxAudioClients = 8;
    AudioClient s_audioClients[kMaxAudioClients];
    std::mutex s_audioLock;
    std::timed_mutex s_callbackLock;            // held while a render callback runs
    std::atomic<uint32_t> s_audioThreadId{0};
    std::once_flag s_audioThreadOnce;

    // Calls each client back once per 256-sample frame: when its output has room
    // for another frame (so the title's mixing follows the sound card's clock),
    // or every 5.33 ms when there is no output.
    void AudioThreadMain(void*)
    {
        PPCContext& ctx = AdoptHostThread(0x10000);
        SetThreadName(0xFFFFFFFF, "Audio driver (host)");
        s_audioThreadId = os::CurrentHostThreadId();
        constexpr uint64_t kFrameNs = 256ull * 1000000000ull / 48000ull;
        for (;;)
        {
            bool called = false;
            for (int i = 0; i < kMaxAudioClients; i++)
            {
                AudioClient c;
                {
                    std::lock_guard lock(s_audioLock);
                    c = s_audioClients[i];
                }
                if (!c.active)
                    continue;
                // Xenia's audio driver logs through the renderer's log, so wait
                // for the renderer (it starts within the first second).
                if (!c.triedOutput && renderer::Running())
                {
                    c.triedOutput = true;
                    c.output = apu::OpenOutput(g_mem.base, PhysicalHostView());
                    Log("Audio client %d: %s", i, c.output ? "playing through XAudio2" : "no output device - silent");
                }
                uint64_t now = os::MonotonicNs();
                bool due;
                if (c.output)
                    due = apu::WaitForFrameSlot(c.output, 0);
                else
                {
                    if (!c.next)
                        c.next = now;
                    due = now >= c.next;
                    if (due)
                        c.next = (now - c.next > 8 * kFrameNs) ? now + kFrameNs : c.next + kFrameNs;
                }
                {
                    std::lock_guard lock(s_audioLock);
                    if (s_audioClients[i].active && s_audioClients[i].callback == c.callback)
                    {
                        s_audioClients[i].triedOutput = c.triedOutput;
                        s_audioClients[i].output = c.output;
                        s_audioClients[i].next = c.next;
                    }
                }
                if (!due)
                    continue;
                {
                    // Held across the call so unregistering can wait for a callback in
                    // progress; still registered is checked again under it.
                    std::lock_guard callLock(s_callbackLock);
                    bool still;
                    {
                        std::lock_guard lock(s_audioLock);
                        still = s_audioClients[i].active && s_audioClients[i].callback == c.callback;
                    }
                    if (!still)
                        continue;
                    ctx.r3.u64 = c.argPtr;
                    CallGuest(ctx, c.callback);
                }
                called = true;
            }
            if (!called)
                os::SleepNs(500000);
        }
    }

    apu::Output* OutputForDriver(uint32_t driver)
    {
        uint32_t index = driver & 0xFFFF;
        if ((driver & 0xFFFF0000) != 0x41550000 || index >= kMaxAudioClients)
            return nullptr;
        std::lock_guard lock(s_audioLock);
        return s_audioClients[index].active ? s_audioClients[index].output : nullptr;
    }
}

// XAudioRegisterRenderDriverClient(callback_info*, driver*)
GUEST_IMPORT(XAudioRegisterRenderDriverClient)
{
    uint32_t info = Arg(ctx, 0);
    uint32_t callback = info ? Ld32(info) : 0, arg = info ? Ld32(info + 4) : 0;
    int index = -1;
    {
        std::lock_guard lock(s_audioLock);
        for (int i = 0; i < kMaxAudioClients && index < 0; i++)
            if (!s_audioClients[i].active)
                index = i;
        if (index >= 0)
        {
            // Like Xenia, the callback gets a pointer to a word holding its argument.
            uint32_t argPtr = s_audioClients[index].argPtr ? s_audioClients[index].argPtr : SystemAlloc(4);
            St32(argPtr, arg);
            apu::Output* keep = s_audioClients[index].output;   // a voice is reused, never closed
            s_audioClients[index] = AudioClient{};
            s_audioClients[index].callback = callback;
            s_audioClients[index].argPtr = argPtr;
            s_audioClients[index].active = true;
            s_audioClients[index].output = keep;
            s_audioClients[index].triedOutput = keep != nullptr;
        }
    }
    if (index < 0)
        return Ret(ctx, 0xC0000017);    // STATUS_NO_MEMORY
    Log("XAudioRegisterRenderDriverClient(callback 0x%08X, arg 0x%08X) -> client %d",
        callback, arg, index);
    St32(Arg(ctx, 1), 0x41550000u | uint32_t(index));
    std::call_once(s_audioThreadOnce, [] { os::StartThread(AudioThreadMain, nullptr, 1 << 20); });
    Ret(ctx, ERROR_SUCCESS);
}

// XAudioUnregisterRenderDriverClient(driver)
GUEST_IMPORT(XAudioUnregisterRenderDriverClient)
{
    uint32_t index = Arg(ctx, 0) & 0xFFFF;
    if (index < kMaxAudioClients)
    {
        {
            std::lock_guard lock(s_audioLock);
            s_audioClients[index].active = false;
        }
        // Like the console, no callback runs after this returns: wait for one in
        // progress. XAudio's shutdown wakes its worker thread once and expects no
        // callback to ask for work at the same moment, or the wake is lost and the
        // shutdown waits forever (Conan froze loading a save). Bounded, in case the
        // caller holds something the callback needs.
        if (os::CurrentHostThreadId() != s_audioThreadId.load())
        {
            if (s_callbackLock.try_lock_for(std::chrono::seconds(2)))
                s_callbackLock.unlock();
            else
                Log("XAudioUnregisterRenderDriverClient: a callback is still running after 2 s; going on");
        }
    }
    Ret(ctx, ERROR_SUCCESS);
}
// XAudioSubmitRenderDriverFrame(driver, samples): 6 channels x 256 big-endian floats.
GUEST_IMPORT(XAudioSubmitRenderDriverFrame)
{
    if (apu::Output* out = OutputForDriver(Arg(ctx, 0)))
        apu::SubmitFrame(out, Arg(ctx, 1));
    // DWG3_AUDIO_DEBUG: log the loudest sample of the mix every ~5 s.
    static const bool debug = std::getenv("DWG3_AUDIO_DEBUG") != nullptr;
    if (debug)
    {
        static uint32_t frames = 0;
        static float peak = 0;
        for (uint32_t i = 0; i < 6 * 256; i++)
        {
            uint32_t bits = Ld32(Arg(ctx, 1) + i * 4);
            float f;
            std::memcpy(&f, &bits, 4);
            peak = std::max(peak, std::fabs(f));
        }
        if (++frames % 1000 == 0)
        {
            Log("Audio: %u frames mixed, peak %.3f in the last 1000", frames, peak);
            peak = 0;
        }
    }
    Ret(ctx, ERROR_SUCCESS);
}

// XMACreateContext(u32* context)
GUEST_IMPORT(XMACreateContext)
{
    uint32_t c = XmaAllocateContext();
    St32(Arg(ctx, 0), c);
    Ret(ctx, c ? ERROR_SUCCESS : 0xC0000017 /* STATUS_NO_MEMORY */);
}

GUEST_IMPORT(XMAReleaseContext)
{
    XmaReleaseContext(Arg(ctx, 0));
    Ret(ctx, 0);
}

// ---------------------------------------------------------------------------
// Network: report "no network" cleanly.
// ---------------------------------------------------------------------------

GUEST_IMPORT(NetDll_WSAStartup)
{
    if (Arg(ctx, 2))
        Zero(Arg(ctx, 2), 0x190);
    Ret(ctx, 0);
}
GUEST_IMPORT(NetDll_WSACleanup) { Ret(ctx, 0); }
GUEST_IMPORT(NetDll_XNetStartup) { Ret(ctx, 0); }
GUEST_IMPORT(NetDll_XNetCleanup) { Ret(ctx, 0); }

// NetDll_XNetRandom(caller, buffer, length): random bytes (the title's session nonces).
GUEST_IMPORT(NetDll_XNetRandom)
{
    uint32_t buffer = Arg(ctx, 1), length = Arg(ctx, 2);
    if (buffer && length && length < (1u << 20))
    {
        static std::mutex lock;
        static std::mt19937_64 rng{ std::random_device{}() };
        if (buffer >= 0xA0000000u)
            PrepareHostWrite(buffer, length);
        std::lock_guard guard(lock);
        for (uint32_t i = 0; i < length; i++)
            St8(buffer + i, uint8_t(rng()));
    }
    Ret(ctx, 0);
}

// NetDll_inet_addr(cp): dotted IPv4 -> address in network byte order
// (big-endian, as the guest reads it), INADDR_NONE if it isn't one.
GUEST_IMPORT(NetDll_inet_addr)
{
    uint32_t cp = Arg(ctx, 0), result = 0xFFFFFFFF;
    if (cp)
    {
        char text[64] = {};
        for (uint32_t i = 0; i + 1 < sizeof(text) && Ld8(cp + i); i++)
            text[i] = char(Ld8(cp + i));
        unsigned a, b, c, d;
        char tail;
        if (std::sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 && a < 256 && b < 256 && c < 256 && d < 256)
            result = a << 24 | b << 16 | c << 8 | d;
    }
    Ret(ctx, result);
}

// WSA events: there is no network, so none is ever made (WSA_INVALID_EVENT = 0).
GUEST_IMPORT(NetDll_WSACreateEvent) { Ret(ctx, 0); }
GUEST_IMPORT(NetDll_WSACloseEvent) { Ret(ctx, 1); }
GUEST_IMPORT(NetDll_WSAResetEvent) { Ret(ctx, 1); }
GUEST_IMPORT(NetDll_WSASetEvent) { Ret(ctx, 1); }
// WSAWaitForMultipleEvents(count, events, waitAll, timeout ms, alertable) - no
// caller argument, unlike most NetDll calls (Xenia's signature). Xenia waits on
// the events as kernel objects, and so do we: Fight Night's network thread waits
// on a real kernel event (a wake-up other threads set when they queue work for
// it, which loading a fight does), while holding a lock those threads need.
// Reading the timeout from the wrong argument made it a zero-length wait (a core
// at 100%); a plain sleep instead made it miss the wake-up and loading crawl.
// WSA_INVALID_EVENT (0, what our WSACreateEvent returns) is never signalled.
GUEST_IMPORT(NetDll_WSAWaitForMultipleEvents)
{
    uint32_t count = Arg(ctx, 0), events = Arg(ctx, 1), timeout = Arg(ctx, 3);
    std::vector<ObjectPtr> objs;
    std::vector<uint32_t> index;   // the caller's index of each object waited on
    for (uint32_t i = 0; i < count && i < 64; i++)
        if (auto o = LookupHandle(Ld32(events + i * 4)))
        {
            objs.push_back(o);
            index.push_back(i);
        }
    std::optional<std::chrono::steady_clock::time_point> until;
    if (timeout != 0xFFFFFFFF)
        until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
    if (objs.empty())
    {
        // Nothing that can be signalled: wait out the timeout (an infinite one
        // in steps, so the thread doesn't spin) and report a timeout.
        os::SleepNs(uint64_t(timeout == 0xFFFFFFFF ? 100 : std::min<uint32_t>(timeout, 1000)) * 1000000ull);
        return Ret(ctx, 0x102);   // WSA_WAIT_TIMEOUT
    }
    uint32_t r = WaitForObjects(objs, Arg(ctx, 2) != 0, until, Arg(ctx, 4) != 0);
    if (r < objs.size())
        r = index[r];   // WSA_WAIT_EVENT_0 + i, as STATUS_WAIT_0 + i
    Ret(ctx, r);        // or WSA_WAIT_TIMEOUT (0x102) / WAIT_IO_COMPLETION (0xC0)
}
// XNetDnsLookup(caller, host, event, XNDNS** out): answered at once with a
// failed lookup, as Xenia does - an XNDNS { status != 0, 0 addresses }, and the
// event signalled. Titles wait on the event (or poll the status) and then read
// the result; leaving *out null and the event unset left Fracture on its
// "CONTACT..." screen for 30 s and then stuck after "SERVER UNAVAILABLE".
GUEST_IMPORT(NetDll_XNetDnsLookup)
{
    uint32_t host = Arg(ctx, 1), event = Arg(ctx, 2), out = Arg(ctx, 3);
    static int logged = 0;
    if (logged++ < 10)
    {
        char name[128] = {};
        for (uint32_t i = 0; host && i + 1 < sizeof(name) && Ld8(host + i); i++)
            name[i] = char(Ld8(host + i));
        Log("XNetDnsLookup(\"%s\"): no network, answered with a failed lookup", name);
    }
    if (out)
    {
        uint32_t dns = SystemAlloc(0x28);   // XNDNS: status, address count, 8 addresses (zeroed)
        St32(dns, 1);                        // non-zero: failed
        St32(out, dns);
    }
    if (event)
        SignalEventHandle(event);
    Ret(ctx, 0);
}
GUEST_IMPORT(NetDll_XNetDnsRelease)
{
    if (uint32_t dns = Arg(ctx, 1))
        SystemFree(dns);
    Ret(ctx, 0);
}

// XamGetSystemVersion(): 0, as Xenia reports - the system libraries pick
// their oldest (simplest) code paths for it.
GUEST_IMPORT(XamGetSystemVersion) { Ret(ctx, 0); }

// ---------------------------------------------------------------------------
// Crypto
// ---------------------------------------------------------------------------

// XeCryptSha(in1, len1, in2, len2, in3, len3, out, out_len)
GUEST_IMPORT(XeCryptSha)
{
    sha1::SHA1 sha;
    for (int i = 0; i < 3; i++)
    {
        uint32_t p = Arg(ctx, i * 2), n = Arg(ctx, i * 2 + 1);
        if (p && n)
            sha.processBytes(HostPtr(p), n);
    }
    sha1::SHA1::digest8_t digest;
    sha.finalize(digest);
    uint32_t out = Arg(ctx, 6), outLen = std::min<uint32_t>(Arg(ctx, 7), 20);
    std::memcpy(HostPtr(out), digest, outLen);
}

// Signature checks on content/saves: report success.
GUEST_IMPORT(XeCryptBnQwBeSigVerify) { Ret(ctx, 1); }

// XeKeysConsoleSignatureVerification(hash, signature, BOOL* result)
GUEST_IMPORT(XeKeysConsoleSignatureVerification)
{
    if (Arg(ctx, 2))
        St32(Arg(ctx, 2), 1);
    Ret(ctx, STATUS_SUCCESS);
}

// XeKeysConsolePrivateKeySign(hash, signature_out[0x228])
GUEST_IMPORT(XeKeysConsolePrivateKeySign)
{
    Zero(Arg(ctx, 1), 0x228);
    Ret(ctx, 1);
}
