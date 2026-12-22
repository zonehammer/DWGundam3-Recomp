// Dynasty Warriors: Gundam 3: the mission map and its icons in high resolution
// (hd_map in dwg3.ini, F1 > Graphics and the launcher). How they are drawn: dwg3_hdmap.h.
//
// The renderer asks (Replace, from xe::gpu::dwg3_texture_replace) as it creates and loads
// a texture; a map or the icon sheet gets a host texture 2-4 times the size. Both are
// known by what is in them, so every mission's map is found. With the option off the
// same host texture holds the game's own picture, enlarged as the graphics card would.
#include "game.h"

#if GAME_DWG3
#include "dwg3_hdmap.h"
#include "log.h"
#include "options.h"
#include "prompt_art.h"

#include <chrono>
#include <deque>
#include <mutex>

namespace dwg3::renderer { void RecheckTextures(); }

namespace
{
    constexpr uint32_t kDxt5 = 20, k8888 = 6;
    constexpr uint64_t kIconBand = 0x8309D8E54D6DF197ull;

    enum class Kind { None, Map, Icons };

    uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = 0xcbf29ce484222325ull)
    {
        for (size_t i = 0; i < n; i++)
            h = (h ^ p[i]) * 0x100000001b3ull;
        return h;
    }

    // Rows of blocks, byte-swapped, one after the other.
    std::vector<uint8_t> Blocks(const uint8_t* data, uint32_t pitch, uint32_t w, uint32_t row, uint32_t rows)
    {
        std::vector<uint8_t> out(size_t(w / 4) * rows * 16);
        for (uint32_t y = 0; y < rows; y++)
        {
            const uint8_t* s = data + size_t(row + y) * pitch * 16;
            uint8_t* d = &out[size_t(y) * (w / 4) * 16];
            for (uint32_t i = 0; i < w / 4 * 16; i++)
                d[i] = s[i ^ 1];
        }
        return out;
    }

    bool Clear(const uint8_t* data, uint32_t pitch, uint32_t w, uint32_t row)
    {
        auto b = Blocks(data, pitch, w, row, 1);
        std::vector<dwg3::prompt_art::Rgba> px(size_t(w) * 4);
        dwg3::prompt_art::DecodeDxt5(b.data(), int(w), 4, px.data());
        return std::all_of(px.begin(), px.end(), [](auto& p) { return p.a < 16; });
    }

    struct Picture
    {
        Kind kind = Kind::None;
        uint64_t hash = 0;
        std::vector<uint8_t> px;   // 4 bytes a texel, alpha last
    };

    Picture Look(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch, const uint8_t* data)
    {
        Picture p;
        if (tiled || !data)
            return p;
        if (format == kDxt5 && w == 512 && h == 512 && endian == 1 && pitch >= 128)
        {
            // (Most 512x512 textures are the world's: out at the first row.)
            if (!Clear(data, pitch, w, 0) || !Clear(data, pitch, w, h / 4 - 1))
                return p;
            auto b = Blocks(data, pitch, w, 0, h / 4);
            p.px.resize(size_t(w) * h * 4);
            static_assert(sizeof(dwg3::prompt_art::Rgba) == 4);
            dwg3::prompt_art::DecodeDxt5(b.data(), int(w), int(h), reinterpret_cast<dwg3::prompt_art::Rgba*>(p.px.data()));
            p.hash = Fnv(b.data(), b.size());
            if (dwg3::hdmap::IsMap(p.px.data(), int(w), int(h)))
                p.kind = Kind::Map;
        }
        else if (format == k8888 && w == 512 && h == 256 && endian == 2 && pitch >= 512)
        {
            uint64_t band = 0xcbf29ce484222325ull;   // the row of eight icons
            for (uint32_t y = 220; y < 252; y += 4)
                band = Fnv(data + size_t(y) * pitch * 4, 320 * 4, band);
            if (band != kIconBand)
                return p;
            p.px.resize(size_t(w) * h * 4);
            for (uint32_t y = 0; y < h; y++)
                for (uint32_t x = 0; x < w * 4; x++)
                    p.px[size_t(y) * w * 4 + x] = data[size_t(y) * pitch * 4 + (x ^ 3)];
            p.hash = Fnv(p.px.data(), p.px.size());
            p.kind = Kind::Icons;
        }
        return p;
    }

    // The game's own picture at a larger size, as the graphics card enlarges it.
    std::vector<uint8_t> Plain(const std::vector<uint8_t>& px, int w, int h, int scale)
    {
        std::vector<uint8_t> out(size_t(w) * h * scale * scale * 4);
        for (int y = 0; y < h * scale; y++)
        {
            const float fy = (y + 0.5f) / scale - 0.5f;
            const int y0 = int(std::floor(fy)), a = std::clamp(y0, 0, h - 1), b = std::clamp(y0 + 1, 0, h - 1);
            const int ty = int((fy - y0) * 256);
            for (int x = 0; x < w * scale; x++)
            {
                const float fx = (x + 0.5f) / scale - 0.5f;
                const int x0 = int(std::floor(fx)), c = std::clamp(x0, 0, w - 1), d = std::clamp(x0 + 1, 0, w - 1);
                const int tx = int((fx - x0) * 256);
                for (int i = 0; i < 4; i++)
                {
                    const int t = px[(size_t(a) * w + c) * 4 + i] * (256 - tx) + px[(size_t(a) * w + d) * 4 + i] * tx;
                    const int u = px[(size_t(b) * w + c) * 4 + i] * (256 - tx) + px[(size_t(b) * w + d) * 4 + i] * tx;
                    out[(size_t(y) * w * scale + x) * 4 + i] = uint8_t((t * (256 - ty) + u * ty + 32768) >> 16);
                }
            }
        }
        return out;
    }

    struct Kept
    {
        uint64_t key;
        std::vector<uint8_t> rgba;
    };
    std::mutex s_lock;
    std::deque<Kept> s_kept;   // the last few drawn: a map is loaded again now and then
}

namespace dwg3::hdmap
{
    // rgba null: should this texture be replaced, and how much larger? Else: its picture.
    bool Replace(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch,
                 const uint8_t* data, uint32_t& scale, std::vector<uint8_t>* rgba)
    {
        const int res = std::max(1, options::RunningResolutionScale());
        if (!rgba)
        {
            const Kind kind = Look(format, w, h, tiled, endian, pitch, data).kind;
            // Icons are drawn texel for pixel at 720p: nothing to gain there.
            scale = kind == Kind::Map ? (res > 1 ? 4u : 2u) : kind == Kind::Icons && res > 1 ? uint32_t(std::min(res, 4)) : 0u;
            return scale != 0;
        }
        const auto start = std::chrono::steady_clock::now();
        Picture p = Look(format, w, h, tiled, endian, pitch, data);
        const bool on = options::HdMap();
        if (p.kind == Kind::None)
        {
            // Something else at this address now (the host texture stays large).
            if (format == kDxt5 && !tiled && data && endian == 1)
            {
                auto b = Blocks(data, pitch, w, 0, h / 4);
                p.px.resize(size_t(w) * h * 4);
                dwg3::prompt_art::DecodeDxt5(b.data(), int(w), int(h), reinterpret_cast<dwg3::prompt_art::Rgba*>(p.px.data()));
            }
            else if (format == k8888 && !tiled && data && endian == 2)
            {
                p.px.resize(size_t(w) * h * 4);
                for (uint32_t y = 0; y < h; y++)
                    for (uint32_t x = 0; x < w * 4; x++)
                        p.px[size_t(y) * w * 4 + x] = data[size_t(y) * pitch * 4 + (x ^ 3)];
            }
            else
                return false;
            *rgba = Plain(p.px, int(w), int(h), int(scale));
            return true;
        }
        const uint64_t key = p.hash ^ (uint64_t(on) << 60) ^ (uint64_t(scale) << 56);
        std::lock_guard lock(s_lock);
        for (const Kept& k : s_kept)
            if (k.key == key)
            {
                *rgba = k.rgba;
                return true;
            }
        if (!on)
            *rgba = Plain(p.px, int(w), int(h), int(scale));
        else if (p.kind == Kind::Map)
            *rgba = DrawMap(p.px.data(), int(w), int(h), int(scale), 1.6f / res);   // (0.57 of a 720p pixel a texel)
        else
            *rgba = EnlargeSharp(p.px.data(), int(w), int(h), int(scale));
        Log("HD map: %s %016llX %s at %ux (%.0f ms)", p.kind == Kind::Map ? "mission map" : "icon sheet",
            (unsigned long long)p.hash, on ? "redrawn" : "as the game has it", scale,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        s_kept.push_back({ key, *rgba });
        if (s_kept.size() > 4)
            s_kept.pop_front();
        return true;
    }

    // A draw is about to read this texture for the first time since it changed: noted in
    // the log, so a map that wasn't redrawn shows (its host texture was there before it).
    void Seen(uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch)
    {
        if (format != kDxt5 || w != 512 || h != 512 || tiled)
            return;
        const Picture p = Look(format, w, h, tiled, endian, pitch, data);
        if (p.kind == Kind::Map)
            Log("HD map: a draw reads mission map %016llX at %08X", (unsigned long long)p.hash, phys);
    }
}
#endif
