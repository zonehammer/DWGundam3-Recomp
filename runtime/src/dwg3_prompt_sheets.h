// Dynasty Warriors: Gundam 3's button icons.
//
// The game doesn't keep its button icons as separate textures: they are painted
// into its 1024x1024 DXT5 interface sheets (untiled, 8-in-16 byte order), next
// to text, numbers and the font. Each sheet is known by a hash of the blocks
// under its first icon; the icons' places in it are listed here. The runtime
// (prompts.cpp, DwTextureSeen) redraws just those places in guest memory as a
// draw first reads the sheet - a PlayStation symbol on the face buttons, L1 / R1
// / L2 / R2 on the shoulder buttons, or the key / mouse button bound to each.
// Kept apart from prompts.cpp so it can be checked offline on a dumped sheet.
#pragma once
#include "prompt_art.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dwg3::prompt_sheets
{
    using dwg3::prompt_art::Label;
    using dwg3::prompt_art::Rgba;
    using dwg3::prompt_art::Symbol;

    struct Cell
    {
        int x, y, w, h;   // the icon, in texels
        Symbol sym;
        bool face;        // a round coloured button (else a shape with letters)
    };
    struct Sheet
    {
        const char* name;
        uint64_t hash;    // FNV-1a of the blocks under cells[0], as the Xbox drew it
        std::vector<Cell> cells;
    };

    inline const std::vector<Sheet>& Sheets()
    {
        static const std::vector<Sheet> kSheets = {
            // Menus and HUD labels: the small icons (and the font, "Time Remaining" ...).
            { "menu sheet", 0xBBFDE8E5C1F15C5Full,
              { { 496, 158, 32, 32, Symbol::Cross, true },
                { 528, 158, 32, 32, Symbol::Square, true },
                { 560, 158, 32, 32, Symbol::Triangle, true },
                { 592, 158, 32, 32, Symbol::Circle, true },
                { 368, 158, 32, 32, Symbol::R2, false },
                { 400, 158, 32, 32, Symbol::R1, false },
                { 432, 158, 32, 32, Symbol::L2, false },
                { 464, 158, 32, 32, Symbol::L1, false },
                { 308, 0, 48, 28, Symbol::R1, false },   // the RB / LB tags
                { 356, 0, 48, 28, Symbol::L1, false } } },
            // The HUD's large buttons ("MISSION COMPLETED", the numbers ...).
            { "HUD sheet", 0x2D69CEE5CDAC90A5ull,
              { { 390, 0, 104, 100, Symbol::Cross, true },
                { 494, 0, 104, 100, Symbol::Square, true },
                { 598, 0, 104, 100, Symbol::Triangle, true },
                { 702, 0, 104, 100, Symbol::Circle, true } } },
        };
        return kSheets;
    }

    // The 4x4 blocks a cell touches.
    inline void Blocks(const Cell& c, int& bx, int& by, int& bw, int& bh)
    {
        bx = c.x / 4;
        by = c.y / 4;
        bw = (c.x + c.w + 3) / 4 - bx;
        bh = (c.y + c.h + 3) / 4 - by;
    }

    // A cell's blocks from the sheet (`pitch` in blocks), little-endian.
    inline std::vector<uint8_t> Read(const uint8_t* sheet, uint32_t pitch, const Cell& c)
    {
        int bx, by, bw, bh;
        Blocks(c, bx, by, bw, bh);
        std::vector<uint8_t> out(size_t(bw) * bh * 16);
        for (int y = 0; y < bh; y++)
        {
            const uint8_t* s = sheet + (size_t(by + y) * pitch + bx) * 16;
            uint8_t* d = &out[size_t(y) * bw * 16];
            for (int i = 0; i < bw * 16; i += 2)
            {
                d[i] = s[i + 1];
                d[i + 1] = s[i];
            }
        }
        return out;
    }

    inline void Write(uint8_t* sheet, uint32_t pitch, const Cell& c, const std::vector<uint8_t>& blocks)
    {
        int bx, by, bw, bh;
        Blocks(c, bx, by, bw, bh);
        for (int y = 0; y < bh; y++)
        {
            uint8_t* d = sheet + (size_t(by + y) * pitch + bx) * 16;
            const uint8_t* s = &blocks[size_t(y) * bw * 16];
            for (int i = 0; i < bw * 16; i += 2)
            {
                d[i] = s[i + 1];
                d[i + 1] = s[i];
            }
        }
    }

    inline uint64_t Fnv(const uint8_t* p, size_t n)
    {
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < n; i++)
            h = (h ^ p[i]) * 0x100000001b3ull;
        return h;
    }

    inline const char* PlayStationName(Symbol s)
    {
        switch (s)
        {
        case Symbol::L1: return "L1";
        case Symbol::R1: return "R1";
        case Symbol::L2: return "L2";
        case Symbol::R2: return "R2";
        default: return nullptr;
        }
    }

    // The shoulder buttons, drawn fresh (relabelling left bits of the game's
    // heavily outlined letters): a light grey plate with a dark rim, the label
    // white with a black outline as the game's are (tag: dark letters, no
    // outline, as on the game's RB / LB tags).
    inline void DrawPlate(Rgba* px, int w, int h, const Label& label, bool tag)
    {
        using namespace dwg3::prompt_art;
        const float x0 = 1.0f, y0 = tag ? 1.0f : 3.0f, x1 = w - 1.0f, y1 = h - (tag ? 4.0f : 3.0f);
        const float r = std::min(x1 - x0, y1 - y0) * 0.28f;
        auto inside = [&](float x, float y) {   // signed distance to the rounded rectangle (< 0 inside)
            float qx = std::max(std::max(x0 + r - x, x - (x1 - r)), 0.0f), qy = std::max(std::max(y0 + r - y, y - (y1 - r)), 0.0f);
            float out = std::sqrt(qx * qx + qy * qy) - r;
            float in = std::min(std::max(x0 + r - x, x - (x1 - r)), 0.0f);
            in = std::max(in, std::min(std::max(y0 + r - y, y - (y1 - r)), 0.0f));
            return qx > 0 || qy > 0 ? out : std::max(in - r, -1e6f) + 0.0f * in;
        };
        const float cx = w * 0.5f, cy = (y0 + y1) * 0.5f;
        std::vector<Seg> segs;
        std::vector<Box> fills;
        float width = 1.5f;
        LabelStrokes(label, cx, cy, (x1 - x0) * 0.78f, (y1 - y0) * (tag ? 0.72f : 0.62f), segs, fills, width);
        width *= tag ? 1.15f : 1.25f;
        const float outline = tag ? 0.0f : 1.6f;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                Rgba& p = px[size_t(y) * w + x];
                // 4x4 samples of the plate's edge.
                int hit = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++)
                        hit += inside(x + (sx + 0.5f) / 4, y + (sy + 0.5f) / 4) < 0;
                float cover = hit / 16.0f;
                float d = inside(x + 0.5f, y + 0.5f);
                float t = std::clamp((y + 0.5f - y0) / std::max(1.0f, y1 - y0), 0.0f, 1.0f);
                float body = 232 - 92 * t;              // lit from above, as the game's
                float rim = std::clamp(1.4f + d, 0.0f, 1.0f);   // a dark rim along the edge
                float v = body * (1 - rim) + 48 * rim;
                float ink = Coverage(float(x), float(y), segs, width, cx, cy, 0, &fills);
                float line = outline > 0 ? Coverage(float(x), float(y), segs, width + 2 * outline, cx, cy, 0, &fills) : 0.0f;
                float fg = tag ? 40.0f : 250.0f;
                v = v * (1 - line) + 16 * line;         // black outline
                v = v * (1 - ink) + fg * ink;           // the letters
                float a = std::max(cover, line);
                p.r = p.g = p.b = uint8_t(std::clamp(v, 0.0f, 255.0f));
                p.a = uint8_t(std::clamp(a * 255.0f, 0.0f, 255.0f));
            }
    }

    // The cell's blocks (as Read gives them, the Xbox art) redrawn: with the
    // PlayStation symbol (label null), or with `label` (a key / mouse button).
    // Only the icon's own texels change; the rest of its blocks are re-encoded
    // as they were. False: nothing drawn (the blocks are left as they are).
    inline bool Redraw(const Cell& c, std::vector<uint8_t>& blocks, const Label* label)
    {
        using namespace dwg3::prompt_art;
        int bx, by, bw, bh;
        Blocks(c, bx, by, bw, bh);
        const int W = bw * 4, H = bh * 4, ox = c.x - bx * 4, oy = c.y - by * 4;
        std::vector<Rgba> region(size_t(W) * H);
        DecodeDxt5(blocks.data(), W, H, region.data());
        std::vector<Rgba> px(size_t(c.w) * c.h);
        for (int y = 0; y < c.h; y++)
            std::memcpy(&px[size_t(y) * c.w], &region[size_t(oy + y) * W + ox], size_t(c.w) * sizeof(Rgba));
        bool drawn = true;
        if (c.face)
            drawn = RedrawOrb(px.data(), c.w, c.h, c.sym, label);
        else if (label)
            DrawPlate(px.data(), c.w, c.h, *label, c.w > c.h + 8);
        else if (const char* name = PlayStationName(c.sym))
        {
            Label ps;
            ps.kind = Label::Kind::Text;
            ps.text = name;
            DrawPlate(px.data(), c.w, c.h, ps, c.w > c.h + 8);
        }
        else
            drawn = false;
        if (!drawn)
            return false;
        for (int y = 0; y < c.h; y++)
            std::memcpy(&region[size_t(oy + y) * W + ox], &px[size_t(y) * c.w], size_t(c.w) * sizeof(Rgba));
        EncodeDxt5(region.data(), W, H, blocks.data());
        return true;
    }
}
