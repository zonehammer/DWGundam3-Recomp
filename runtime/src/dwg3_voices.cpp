// Dynasty Warriors: Gundam 3: English or Japanese voices, changed at once.
//
// The disc has both (Data\LINKDATA.ANS entries 44-47: voice_JPN / voice_ENG .hed and
// .pac) and the game its own option for it (Options, sound settings, "Audio Language").
// That option is one byte of the game's settings: 0x82677830 + 42, 1 = Japanese, 0 =
// English. Both .hed files are read at startup (sub_8223B230) and the byte is looked at
// again for every line spoken (sub_8223B5F0), every shout in battle (sub_82232128,
// sub_82232708) and every movie (sub_823FB050, sub_823FB7D0: the .wmv files have a
// track for each), so writing it takes effect from the next line on, mid-mission too.
//
// options::Voices(): 0 = leave it to the game's own option, 1 = English, 2 = Japanese.
// A loaded save brings its own setting, so ours is written again each frame. When the
// game's option screen (sub_822C9F50) changes the byte, that is the player's choice
// too: ours follows it rather than putting it back.
#include "game.h"
#include "log.h"
#include "memory.h"
#include "options.h"
#include "ppc_recomp_shared.h"

#include <atomic>
#include <cstdint>

#if GAME_DWG3
namespace dwg3::voices
{
    namespace
    {
        constexpr uint32_t kVoiceByte = 0x82677830u + 42;
        std::atomic<bool> s_inOptions{ false };   // the game's option screen is running

        uint8_t Get() { return g_mem.base[kVoiceByte]; }
    }

    // Each frame (VdSwap).
    void OnFrame()
    {
        static int s_logged = -1;
        const int want = options::Voices();
        if (want && !s_inOptions && Get() != (want == 2 ? 1 : 0))
            g_mem.base[kVoiceByte] = want == 2 ? 1 : 0;
        const int now = Get() == 1 ? 1 : 0;
        if (now != s_logged)
        {
            s_logged = now;
            Log("Voices: %s (%s)", now ? "Japanese" : "English", want ? "picked in the launcher or F1" : "the game's own option");
        }
    }

    void OptionScreen(PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*))
    {
        s_inOptions = true;
        const uint8_t before = Get();
        original(ctx, base);
        const uint8_t after = Get();
        if (after != before && options::Voices())
        {
            Log("Voices: changed in the game's options");
            options::SetVoices(after == 1 ? 2 : 1);
        }
        s_inOptions = false;
    }
}

// The sound settings screen, each frame it is open.
extern "C" void __imp__sub_822C9F50(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_822C9F50)
{
    dwg3::voices::OptionScreen(ctx, base, __imp__sub_822C9F50);
}
#endif
