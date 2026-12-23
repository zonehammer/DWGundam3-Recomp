// The menus' colours by faction (dwg3.ini menu_colours), for the launcher and the F1 menu.
//
// Both are drawn in the same few colours: navy and silver-blue pages, the red of the
// chosen item and gold values. Each look below says what those three become; every colour
// drawn goes through Map(), so nothing else in the menus has to know about factions.
// Greens, oranges, greys and white (the ON lamp, bars, controller buttons, text) stay.
// 0 = the menus as they were made.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace dwg3::factions
{
    struct Tone { float hue, sat, val; };   // hue in degrees; saturation and brightness times this
    struct Look
    {
        const char* name;
        Tone base, accent, light;           // what blue, red and gold become
    };
    constexpr Look kLooks[] = {
        { "Gundam", { 0, 1, 1 }, { 0, 1, 1 }, { 0, 1, 1 } },
        { "Earth Federation", { 214, 0.55f, 0.92f }, { 210, 1.05f, 0.92f }, { 46, 1.0f, 1.0f } },
        { "Zeon", { 112, 0.64f, 0.76f }, { 356, 1.0f, 0.86f }, { 44, 1.0f, 1.0f } },
        { "Red Comet", { 354, 0.96f, 0.88f }, { 26, 1.10f, 0.96f }, { 46, 0.95f, 1.0f } },
        { "Titans", { 252, 0.42f, 0.66f }, { 36, 1.10f, 0.83f }, { 42, 0.90f, 1.0f } },
        { "Celestial Being", { 184, 0.84f, 0.78f }, { 158, 1.10f, 0.64f }, { 150, 0.55f, 1.0f } },
        { "Newtype", { 276, 0.72f, 0.94f }, { 322, 0.95f, 0.98f }, { 316, 0.40f, 1.0f } },
    };
    constexpr int kCount = int(sizeof(kLooks) / sizeof(kLooks[0]));

    inline std::atomic<int> s_current{ 0 };
    inline int Current() { return s_current.load(std::memory_order_relaxed); }
    inline void Set(int look) { s_current = std::clamp(look, 0, kCount - 1); }

    // 0xBBGGRR (a COLORREF; also an ImU32 without its alpha).
    inline uint32_t Map(uint32_t c, int look)
    {
        if (look <= 0 || look >= kCount)
            return c;
        const uint32_t rgb = c & 0xFFFFFF;
        // The controller's buttons and the yellow end of the bars keep their own colours.
        for (uint32_t keep : { 0x3E3AB0u, 0x489642u, 0xB46E46u, 0x78ECFFu })
            if (rgb == keep)
                return c;
        const float r = float(rgb & 255) / 255, g = float((rgb >> 8) & 255) / 255, b = float((rgb >> 16) & 255) / 255;
        const float hi = std::max({ r, g, b }), lo = std::min({ r, g, b }), d = hi - lo;
        if (d < 0.008f)
            return c;
        float h = hi == r ? std::fmod((g - b) / d + 6, 6.0f) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
        h *= 60;
        float s = d / hi, v = hi;
        const Look& l = kLooks[look];
        const Tone* to = nullptr;
        if (h >= 198 && h <= 256)
            to = &l.base;
        else if ((h >= 328 || h <= 14) && s > 0.1f)
            to = &l.accent;
        else if (h >= 40 && h <= 56 && s > 0.5f && v > 0.9f)
            to = &l.light;
        if (!to)
            return c;
        h = to->hue;
        s = std::clamp(s * to->sat, 0.0f, 1.0f);
        v = std::clamp(v * (to == &l.base && s < 0.2f ? 1 - (1 - to->val) * s * 3 : to->val), 0.0f, 1.0f);   // the silver stays silver
        const float x = v * s, m = v - x, q = h / 60, y = x * (1 - std::fabs(std::fmod(q, 2.0f) - 1));
        float o[3] = { 0, 0, 0 };
        const int k = int(q) % 6;
        o[k == 0 || k == 5 ? 0 : k < 3 ? 1 : 2] = x;
        o[k == 0 || k == 3 ? 1 : k == 1 || k == 4 ? 0 : 2] = y;
        auto byte = [&](float f) { return uint32_t(std::lround(std::clamp(f + m, 0.0f, 1.0f) * 255)); };
        return (c & 0xFF000000) | byte(o[0]) | byte(o[1]) << 8 | byte(o[2]) << 16;
    }
    inline uint32_t Map(uint32_t c) { return Map(c, Current()); }
}
