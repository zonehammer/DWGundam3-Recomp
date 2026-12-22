// Dynasty Warriors: Gundam 3: the mission map and its icons in high resolution.
//
// The map in the corner of the screen (and on the Briefing screen) is one 512x512
// DXT5 picture per mission (LINKDATA.BNS entries 4052-4068), drawn with stair-stepped
// edges, and its icons are 37 texels wide on a 512x256 8888 sheet. A higher render
// resolution only shows those texels larger. The map is redrawn from what is in it - a
// light shape, a dark line round it and a soft shadow - with smooth edges as wide as a
// pixel; the icon sheet is enlarged with its edges kept sharp. All from the player's own
// game data as it loads: nothing of it is in this program. No game headers in here, so
// it can be run offline on the textures.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dwg3::hdmap
{
    struct Plane
    {
        int w = 0, h = 0;
        std::vector<float> v;
        Plane(int W, int H) : w(W), h(H), v(size_t(W) * H) {}
        float& at(int x, int y) { return v[size_t(y) * w + x]; }
        float get(int x, int y) const { return v[size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]; }
    };

    inline Plane Blur(const Plane& p, float sigma)
    {
        const int r = int(std::ceil(sigma * 3));
        std::vector<float> k(size_t(r) * 2 + 1);
        float sum = 0;
        for (int i = -r; i <= r; i++)
            sum += k[size_t(i + r)] = std::exp(-float(i * i) / (2 * sigma * sigma));
        for (float& f : k)
            f /= sum;
        Plane t(p.w, p.h), o(p.w, p.h);
        for (int y = 0; y < p.h; y++)
            for (int x = 0; x < p.w; x++)
            {
                float a = 0;
                for (int i = -r; i <= r; i++)
                    a += p.get(x + i, y) * k[size_t(i + r)];
                t.at(x, y) = a;
            }
        for (int y = 0; y < p.h; y++)
            for (int x = 0; x < p.w; x++)
            {
                float a = 0;
                for (int i = -r; i <= r; i++)
                    a += t.get(x, y + i) * k[size_t(i + r)];
                o.at(x, y) = a;
            }
        return o;
    }

    // Uniform cubic B-spline (smooth, for shapes) or Catmull-Rom (through the texels).
    inline void Weights(float t, bool smooth, float w[4])
    {
        const float a = 1 - t;
        if (smooth)
        {
            w[0] = a * a * a / 6;
            w[1] = (3 * t * t * t - 6 * t * t + 4) / 6;
            w[2] = (3 * a * a * a - 6 * a * a + 4) / 6;
            w[3] = t * t * t / 6;
        }
        else
        {
            w[0] = (-t + 2 * t * t - t * t * t) / 2;
            w[1] = (2 - 5 * t * t + 3 * t * t * t) / 2;
            w[2] = (t + 4 * t * t - 3 * t * t * t) / 2;
            w[3] = (-t * t + t * t * t) / 2;
        }
    }
    inline Plane Enlarge(const Plane& p, int scale, bool smooth)
    {
        Plane t(p.w * scale, p.h), o(p.w * scale, p.h * scale);
        for (int x = 0; x < t.w; x++)
        {
            const float f = (x + 0.5f) / scale - 0.5f;
            const int i = int(std::floor(f));
            float w[4];
            Weights(f - i, smooth, w);
            for (int y = 0; y < t.h; y++)
                t.at(x, y) = p.get(i - 1, y) * w[0] + p.get(i, y) * w[1] + p.get(i + 1, y) * w[2] + p.get(i + 2, y) * w[3];
        }
        for (int y = 0; y < o.h; y++)
        {
            const float f = (y + 0.5f) / scale - 0.5f;
            const int i = int(std::floor(f));
            float w[4];
            Weights(f - i, smooth, w);
            for (int x = 0; x < o.w; x++)
                o.at(x, y) = t.get(x, i - 1) * w[0] + t.get(x, i) * w[1] + t.get(x, i + 1) * w[2] + t.get(x, i + 2) * w[3];
        }
        return o;
    }

    // How much of each pixel the shape covers, its edge smoothed and `edge` pixels wide.
    inline Plane Shape(const Plane& mask, int scale, float edge)
    {
        const Plane b = Enlarge(Blur(mask, 1.6f), scale, true);
        Plane o(b.w, b.h);
        for (int y = 0; y < b.h; y++)
            for (int x = 0; x < b.w; x++)
            {
                const float v = b.get(x, y);
                if (v < 0.02f || v > 0.98f)
                {
                    o.at(x, y) = v > 0.5f ? 1.f : 0.f;
                    continue;
                }
                const float gx = (b.get(x + 1, y) - b.get(x - 1, y)) / 2, gy = (b.get(x, y + 1) - b.get(x, y - 1)) / 2;
                const float g = std::max(std::sqrt(gx * gx + gy * gy), 0.02f / scale * 4);
                o.at(x, y) = std::clamp((v - 0.5f) / (g * edge) + 0.5f, 0.f, 1.f);
            }
        return o;
    }

    // Is this 512x512 picture (RGBA8) a mission map? Nothing but the light shape, the
    // dark line and the shadow: no strong colour, and enough of the first two.
    inline bool IsMap(const uint8_t* px, int w, int h)
    {
        int light = 0, dark = 0, other = 0, clear = 0;
        for (int i = 0; i < w * h; i++)
        {
            const uint8_t* p = px + size_t(i) * 4;
            const int hi = std::max({ p[0], p[1], p[2] }), lo = std::min({ p[0], p[1], p[2] });
            if (p[3] < 16)
                clear++;
            else if (hi - lo > 40)
                other++;
            else if (lo > 200 && p[3] > 170 && p[3] < 215)
                light++;
            else if (hi < 100)
                dark++;
        }
        return clear > w * h / 3 && light > w * h / 50 && dark > w * h / 100 && other < w * h / 500;
    }

    // `pixel`: how many of the picture's texels one screen pixel covers.
    inline std::vector<uint8_t> DrawMap(const uint8_t* px, int w, int h, int scale, float pixel)
    {
        Plane fill(w, h), line(w, h), shade(w, h);
        double fc[4] = {}, lc[4] = {}, sc[3] = {};
        int fn = 0, ln = 0, sn = 0;
        for (int i = 0; i < w * h; i++)
        {
            const uint8_t* p = px + size_t(i) * 4;
            const int lum = (p[0] + p[1] + p[2]) / 3;
            // (Where the light shape meets the line, in between is in between.)
            const float light = p[3] > 100 ? std::clamp((lum - 70) / 160.f, 0.f, 1.f) : 0.f;
            const bool solid = p[3] > 150 && lum > 40;
            fill.v[size_t(i)] = light;
            line.v[size_t(i)] = solid || light > 0.3f ? 1.f : 0.f;
            shade.v[size_t(i)] = line.v[size_t(i)] > 0 ? 255.f : float(p[3]);
            if (lum > 215 && p[3] > 170)
            {
                for (int c = 0; c < 4; c++)
                    fc[c] += p[c];
                fn++;
            }
            else if (lum > 50 && lum < 90 && p[3] > 240)
            {
                for (int c = 0; c < 4; c++)
                    lc[c] += p[c];
                ln++;
            }
            else if (lum < 50 && p[3] > 60 && p[3] < 200)
            {
                for (int c = 0; c < 3; c++)
                    sc[c] += p[c];
                sn++;
            }
        }
        for (int c = 0; c < 4; c++)
        {
            fc[c] = fn ? fc[c] / fn : 235;
            lc[c] = ln ? lc[c] / ln : c == 3 ? 255 : 68;
            if (c < 3)
                sc[c] = sn ? sc[c] / sn : 0;
        }
        const float edge = std::max(1.f, pixel * scale);
        const Plane f = Shape(fill, scale, edge), l = Shape(line, scale, edge), s = Enlarge(Blur(shade, 1), scale, true);
        std::vector<uint8_t> out(f.v.size() * 4);
        for (size_t i = 0; i < f.v.size(); i++)
        {
            // The shadow, the line over it, the light shape instead of both.
            const float sa = std::clamp(s.v[i], 0.f, 255.f), L = l.v[i], F = std::min(f.v[i], L);
            const float a = (sa * (1 - L) + float(lc[3]) * L) * (1 - F) + float(fc[3]) * F;
            for (int c = 0; c < 3; c++)
            {
                const float v = (float(sc[c]) * sa * (1 - L) + float(lc[c]) * float(lc[3]) * L) * (1 - F) + float(fc[c]) * float(fc[3]) * F;
                out[i * 4 + size_t(c)] = uint8_t(std::clamp(a > 0 ? v / a : 0.f, 0.f, 255.f) + 0.5f);
            }
            out[i * 4 + 3] = uint8_t(std::clamp(a, 0.f, 255.f) + 0.5f);
        }
        return out;
    }

    // A picture enlarged with its edges kept as steep as they were: each pixel is moved
    // towards the darkest or lightest texel around it, the more the stronger the edge.
    inline std::vector<uint8_t> EnlargeSharp(const uint8_t* px, int w, int h, int scale)
    {
        std::vector<uint8_t> out(size_t(w) * h * scale * scale * 4);
        std::vector<Plane> ch;
        for (int c = 0; c < 4; c++)   // premultiplied, so clear texels add no colour
        {
            Plane p(w, h);
            for (int i = 0; i < w * h; i++)
                p.v[size_t(i)] = c == 3 ? px[size_t(i) * 4 + 3] : px[size_t(i) * 4 + size_t(c)] * px[size_t(i) * 4 + 3] / 255.f;
            Plane big = Enlarge(p, scale, false), lo(w, h), hi(w, h);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    float a = 255, b = 0;
                    for (int j = -1; j <= 1; j++)
                        for (int i = -1; i <= 1; i++)
                            a = std::min(a, p.get(x + i, y + j)), b = std::max(b, p.get(x + i, y + j));
                    lo.at(x, y) = a;
                    hi.at(x, y) = b;
                }
            lo = Enlarge(lo, scale, true);
            hi = Enlarge(hi, scale, true);
            for (size_t i = 0; i < big.v.size(); i++)
            {
                const float range = hi.v[i] - lo.v[i], v = std::clamp(big.v[i], lo.v[i], hi.v[i]);
                if (range < 1)
                {
                    big.v[i] = v;
                    continue;
                }
                const float t = (v - lo.v[i]) / range, steep = t * t * (3 - 2 * t);
                const float much = std::clamp((range - 24) / 96, 0.f, 1.f) * 0.8f;
                big.v[i] = lo.v[i] + range * (t + (steep - t) * much);
            }
            ch.push_back(std::move(big));
        }
        for (size_t i = 0; i < ch[3].v.size(); i++)
        {
            const float a = std::clamp(ch[3].v[i], 0.f, 255.f);
            for (size_t c = 0; c < 3; c++)
                out[i * 4 + c] = uint8_t(a > 0.5f ? std::clamp(ch[c].v[i] * 255 / a, 0.f, 255.f) + 0.5f : 0.f);
            out[i * 4 + 3] = uint8_t(a + 0.5f);
        }
        return out;
    }
}
