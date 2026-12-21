// The launcher's window, drawn like the F1 menu in the game (xenia_bridge.cpp,
// DrawSettings): the heading over a black band, the sections in a ring, a lit node
// that joins the ring to the options, a grey hint bar and the buttons under it.
// Positions are in units of a 1920 x 1080 page; K() scales them to the window.
//
// Every option is one child control of the class below, so Tab, the arrow keys and
// the mouse work as in any window. A row answers the messages of the control it
// stands for: CB_* (a list), BM_*CHECK (on / off) and TBM_* (a slider).
#pragma once

#include "theme.h"

#include <objidl.h>

#include <map>
#include <memory>
#include <tuple>
#include <windowsx.h>

#ifdef NOMINMAX
namespace Gdiplus
{
    using std::max;
    using std::min;
}
#endif
#include <gdiplus.h>

namespace dwg3::ui
{
    enum class Kind { Tab, List, Check, Slider, Button, Foot, Play, Help, Note };

    constexpr wchar_t kClass[] = L"DWG3Row";
    constexpr COLORREF kTeal = RGB(38, 210, 214), kTealLit = RGB(150, 246, 244), kWhite = RGB(236, 240, 241), kGrey = RGB(176, 182, 184),
                       kBlack = RGB(4, 6, 7), kOrange = RGB(240, 132, 40), kOff = RGB(112, 118, 120);
    constexpr float kPi = 3.14159265f;

    inline float s_k = 0.5625f;   // pixels per unit of the 1920 x 1080 layout
    inline int K(float v) { return int(std::lround(v * s_k)); }

    inline Gdiplus::Color C(COLORREF c, float a = 1)
    {
        return Gdiplus::Color(BYTE(std::clamp(a, 0.0f, 1.0f) * 255), GetRValue(c), GetGValue(c), GetBValue(c));
    }

    // ---- A picture to draw on (top-down 32-bit DIB with its own DC); positions in pixels ----
    struct Canvas
    {
        int w, h;
        HDC dc;
        HBITMAP bmp;
        HGDIOBJ old;
        uint8_t* bits = nullptr;
        std::unique_ptr<Gdiplus::Graphics> g;
        Canvas(int w_, int h_) : w(std::max(1, w_)), h(std::max(1, h_))
        {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            dc = CreateCompatibleDC(nullptr);
            void* p = nullptr;
            bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
            bits = static_cast<uint8_t*>(p);
            old = SelectObject(dc, bmp);
            g = std::make_unique<Gdiplus::Graphics>(dc);
            g->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        }
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;
        ~Canvas()
        {
            g.reset();
            SelectObject(dc, old);
            DeleteObject(bmp);
            DeleteDC(dc);
        }
        void Finish()   // before the pixels are read or written directly
        {
            g->Flush(Gdiplus::FlushIntentionSync);
            GdiFlush();
        }
        void Copy(const Canvas& from, int x, int y)
        {
            Finish();
            BitBlt(dc, 0, 0, w, h, from.dc, x, y, SRCCOPY);
            GdiFlush();
        }
        void Blend(int x, int y, COLORREF c, float a)
        {
            if (x < 0 || y < 0 || x >= w || y >= h || a <= 0 || !bits)
                return;
            a = std::min(a, 1.0f);
            uint8_t* p = bits + (size_t(y) * w + x) * 4;
            p[0] = uint8_t(p[0] + (GetBValue(c) - p[0]) * a);
            p[1] = uint8_t(p[1] + (GetGValue(c) - p[1]) * a);
            p[2] = uint8_t(p[2] + (GetRValue(c) - p[2]) * a);
        }
        void Line(float x0, float y0, float x1, float y1, float width, COLORREF c, float a = 1)
        {
            Gdiplus::Pen pen(C(c, a), width);
            g->DrawLine(&pen, x0, y0, x1, y1);
        }
        void Rect(float x, float y, float w_, float h_, COLORREF c, float a = 1)
        {
            Gdiplus::SolidBrush brush(C(c, a));
            g->FillRectangle(&brush, x, y, w_, h_);
        }
        void Shade(float x, float y, float w_, float h_, COLORREF c0, float a0, COLORREF c1, float a1)   // top to bottom
        {
            Gdiplus::LinearGradientBrush brush(Gdiplus::PointF(0, y - 0.5f), Gdiplus::PointF(0, y + h_ + 0.5f), C(c0, a0), C(c1, a1));
            g->FillRectangle(&brush, x, y, w_, h_);
        }
        void Disc(float x, float y, float r, COLORREF c, float a = 1)
        {
            Gdiplus::SolidBrush brush(C(c, a));
            g->FillEllipse(&brush, x - r, y - r, r * 2, r * 2);
        }
        // from, to: in half turns, clockwise from the right.
        void Arc(float x, float y, float r, float width, COLORREF c, float a = 1, float from = 0, float to = 2)
        {
            Gdiplus::Pen pen(C(c, a), width);
            if (to - from >= 2)
                g->DrawEllipse(&pen, x - r, y - r, r * 2, r * 2);
            else
                g->DrawArc(&pen, x - r, y - r, r * 2, r * 2, from * 180, (to - from) * 180);
        }
        void Node(float x, float y, float r, bool lit)
        {
            for (int i = 3; lit && i > 0; i--)
                Disc(x, y, r * (1 + i * 0.45f), kTeal, 0.14f);
            Disc(x, y, r, RGB(14, 60, 62));
            Disc(x, y, r * 0.62f, kTealLit);
            Arc(x, y, r, std::max(1.0f, r * 0.2f), kTeal);
        }
        // The game's double arrow at either side of a value.
        void Chevrons(float x, float y, float s, int dir, COLORREF c, float a = 1)
        {
            Gdiplus::Pen pen(C(c, a), std::max(1.2f, s * 0.26f));
            for (int i = 0; i < 2; i++)
            {
                const float at = x + (i - 0.5f) * s * 0.8f;
                const Gdiplus::PointF p[3] = { { at - dir * s * 0.35f, y - s * 0.75f }, { at + dir * s * 0.35f, y }, { at - dir * s * 0.35f, y + s * 0.75f } };
                g->DrawLines(&pen, p, 3);
            }
        }
        // A flat button with a cut corner.
        void Cut(float x, float y, float w_, float h_, float cut, COLORREF line, float fill, float edge)
        {
            const Gdiplus::PointF p[5] = { { x, y }, { x + w_ - cut, y }, { x + w_, y + cut }, { x + w_, y + h_ }, { x, y + h_ } };
            Gdiplus::SolidBrush brush(C(line, fill));
            Gdiplus::Pen pen(C(line, edge), std::max(1.0f, 2 * s_k));
            g->FillPolygon(&brush, p, 5);
            g->DrawPolygon(&pen, p, 5);
        }
    };

    // ---- Lettering: DIN for headings and labels (as F1), Windows' own for values ----
    inline Gdiplus::Font& Font(float px, bool title)
    {
        static std::map<std::pair<int, bool>, std::unique_ptr<Gdiplus::Font>> cache;
        auto& f = cache[{ int(px * 4), title }];
        for (const wchar_t* name : { title ? L"Bahnschrift" : L"Segoe UI", L"Segoe UI", L"Arial" })
            if (!f)
            {
                Gdiplus::FontFamily family(name);
                if (family.IsAvailable())
                    f = std::make_unique<Gdiplus::Font>(&family, px, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            }
        if (!f)
            f = std::make_unique<Gdiplus::Font>(Gdiplus::FontFamily::GenericSansSerif(), px, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        return *f;
    }
    inline Gdiplus::StringFormat& Format()
    {
        static std::unique_ptr<Gdiplus::StringFormat> f;
        if (!f)
        {
            f.reset(Gdiplus::StringFormat::GenericTypographic()->Clone());
            f->SetFormatFlags(f->GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
        }
        return *f;
    }
    struct Style { float size; bool title; float gap; };   // units; gap: between letters
    inline float Width(const std::wstring& text, const Style& s)
    {
        static Canvas c(1, 1);
        Gdiplus::RectF box;
        float w = 0;
        if (s.gap <= 0)
        {
            c.g->MeasureString(text.c_str(), INT(text.size()), &Font(s.size * s_k, s.title), Gdiplus::PointF(0, 0), &Format(), &box);
            return box.Width;
        }
        for (wchar_t ch : text)
        {
            c.g->MeasureString(&ch, 1, &Font(s.size * s_k, s.title), Gdiplus::PointF(0, 0), &Format(), &box);
            w += box.Width + s.gap * s_k;
        }
        return w;
    }
    // y is the middle of the capitals; smaller if it is wider than `room` (0: no limit). Returns the width.
    inline float Text(Canvas& c, Style s, float x, float y, float room, const Gdiplus::Brush& brush, const std::wstring& text, UINT align = TA_LEFT)
    {
        float w = Width(text, s);
        while (room > 0 && w > room && s.size > 15)
            s.size -= 1, s.gap *= 0.95f, w = Width(text, s);
        Gdiplus::Font& font = Font(s.size * s_k, s.title);
        Gdiplus::FontFamily family;
        font.GetFamily(&family);
        const float px = s.size * s_k, ascent = px * family.GetCellAscent(0) / std::max<float>(1, family.GetEmHeight(0));
        const float top = std::round(y + px * 0.355f) - ascent;   // on a whole pixel: crisp feet
        x = align == TA_CENTER ? x - w / 2 : align == TA_RIGHT ? x - w : x;
        if (s.gap <= 0)
            c.g->DrawString(text.c_str(), INT(text.size()), &font, Gdiplus::PointF(x, top), &Format(), &brush);
        else
            for (wchar_t ch : text)
            {
                Gdiplus::RectF box;
                c.g->DrawString(&ch, 1, &font, Gdiplus::PointF(x, top), &Format(), &brush);
                c.g->MeasureString(&ch, 1, &font, Gdiplus::PointF(0, 0), &Format(), &box);
                x += box.Width + s.gap * s_k;
            }
        return w;
    }
    inline float Text(Canvas& c, Style s, float x, float y, float room, COLORREF col, const std::wstring& text, UINT align = TA_LEFT, float a = 1)
    {
        Gdiplus::SolidBrush brush(C(col, a));
        return Text(c, s, x, y, room, brush, text, align);
    }
    inline std::wstring Upper(std::wstring s)
    {
        for (auto& c : s)
            c = wchar_t(towupper(c));
        return s;
    }

    // ---- The page behind it all ----
    constexpr float kHeadH = 236, kLineY = 172, kHintY = 890, kFootY = 952;
    constexpr float kRingX = 384, kRingY = 563, kRingR = 258, kPitch = 60;
    constexpr float kArtX = 700, kArtW = 1220;
    constexpr float kPanelX = 738, kPanelY = 259, kRowW = 1110, kRowH = 61;
    // Where a row's value starts and how wide it is; how long a slider is.
    constexpr float kValueX = 480, kValueW = 622, kSliderW = 480;

    inline std::unique_ptr<Canvas> s_page, s_wall;   // without / with the open section
    inline float ItemY(int i, int count) { return kRingY + (float(i) - float(count - 1) * 0.5f) * kPitch; }

    // art: the picture behind the heading (kArtW x kHeadH units), or null.
    inline void PaintPage(HBITMAP art, const std::wstring& version)
    {
        s_page = std::make_unique<Canvas>(K(1920), K(1080));
        s_wall = std::make_unique<Canvas>(K(1920), K(1080));
        Canvas& c = *s_page;
        const float k = s_k, W = float(c.w), u = std::max(1.0f, 2 * k);
        c.Rect(0, 0, W, float(c.h), kBlack);
        DIBSECTION d{};
        if (art && c.bits && GetObjectW(art, sizeof(d), &d) && d.dsBm.bmBits && d.dsBm.bmBitsPixel == 32)
        {
            // Out of the dark at its left, where the heading is.
            c.Finish();
            const uint8_t* from = static_cast<const uint8_t*>(d.dsBm.bmBits);
            const int w = d.dsBm.bmWidth, h = d.dsBm.bmHeight, x0 = K(kArtX);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    const float t = std::clamp(float(x) / (w * 0.34f), 0.0f, 1.0f), v = float(y) / h;
                    const float a = t * t * (3 - 2 * t) * (1 - 0.55f * std::clamp((v - 0.66f) / 0.34f, 0.0f, 1.0f));
                    const uint8_t* p = from + size_t(y) * d.dsBm.bmWidthBytes + size_t(x) * 4;
                    c.Blend(x0 + x, y, RGB(p[2], p[1], p[0]), a);
                }
        }
        // The white tab at the right: the version.
        {
            const float w = Width(version, { 25, true, 0 }) / k, left = 1920 - w - 100, top = kLineY - 62, bottom = kLineY - 8;
            const Gdiplus::PointF q[4] = { { left * k, bottom * k }, { (left + 54) * k, top * k }, { W, top * k }, { W, bottom * k } };
            Gdiplus::SolidBrush white(C(RGB(226, 230, 231)));
            c.g->FillPolygon(&white, q, 4);
            Text(c, { 25, true, 0 }, 1890 * k, (top + bottom) / 2 * k, 0, RGB(40, 46, 48), version, TA_RIGHT);
        }

        // The body: brushed charcoal, a faint chart grid, contour lines.
        const float top = float(K(kHeadH)), bottom = float(K(kHintY)), mid = float(K(kRingY));
        c.Shade(0, top, W, mid - top, RGB(30, 33, 34), 1, RGB(62, 66, 68), 1);
        c.Shade(0, mid, W, bottom - mid, RGB(62, 66, 68), 1, RGB(30, 33, 34), 1);
        c.g->SetClip(Gdiplus::RectF(0, top, W, bottom - top));
        for (float x = 64; x < 1920; x += 128)
            c.Line(x * k, top, x * k, bottom, u / 2, RGB(255, 255, 255), 0.06f);
        for (float y = kHeadH + 48; y < kHintY; y += 128)
            c.Line(0, y * k, W, y * k, u / 2, RGB(255, 255, 255), 0.06f);
        for (int i = 0; i < 9; i++)
            c.Arc(1792 * k, (kHintY + 160) * k, (288 + i * 70) * k, u / 2, RGB(255, 255, 255), 0.07f);
        c.Arc((1895 - 1290) * k, mid, 1290 * k, u, RGB(210, 218, 220), 0.3f);   // the far rim: the edge of the planet
        c.g->ResetClip();
        c.Line(0, top, W, top, u, RGB(0, 0, 0));

        // The ring.
        const float x = kRingX * k, y = kRingY * k, r = kRingR * k;
        for (int i = 0; i < 72; i++)   // the scale around it
        {
            const float a = i * kPi / 36, r0 = r + 24 * k, r1 = r0 + (i % 6 ? 8 : 16) * k;
            if (std::cos(a) <= 0.55f)
                c.Line(x + std::cos(a) * r0, y + std::sin(a) * r0, x + std::cos(a) * r1, y + std::sin(a) * r1, u / 2, RGB(200, 208, 210), 0.35f);
        }
        c.Arc(x, y, r + 18 * k, 7 * k, RGB(190, 198, 200), 0.27f, 1.08f, 1.42f);
        c.Disc(x, y, r, RGB(52, 56, 58), 0.92f);
        c.Disc(x, y, r * 0.8f, RGB(60, 64, 66), 0.47f);
        c.Arc(x, y, r + 12 * k, u / 2, RGB(150, 158, 160), 0.43f);
        c.Arc(x, y, r, 16 * k, RGB(6, 8, 9));

        // The hint bar, and the foot.
        c.Rect(0, bottom, W, float(c.h) - bottom, kBlack);
        c.Shade(0, float(K(kHintY + 6)), W, float(K(kFootY - 6) - K(kHintY + 6)), RGB(164, 168, 169), 1, RGB(138, 142, 143), 1);
        c.Finish();
    }

    // The page with its section open: the heading, the lit part of the ring, the line to the options.
    inline void PaintSection(const std::wstring& name, int index, int count)
    {
        if (!s_page || !s_wall)
            return;
        Canvas& c = *s_wall;
        c.Copy(*s_page, 0, 0);
        const float k = s_k, u = std::max(1.0f, 2 * k), x = kRingX * k, y = kRingY * k, r = kRingR * k;
        const float at = ItemY(index, count) * k, angle = std::asin(std::clamp((at - y) / r, -0.95f, 0.95f));
        // The lit arc, brightest at the node and fading both ways, with a glow.
        const float reach = kPi * 0.42f, half = 6.5f * k, glow = 17 * k;
        for (int py = int(y - r - glow - 1); py <= int(y + r + glow + 1); py++)
            for (int px = int(x); px <= int(x + r + glow + 1); px++)
            {
                const float dx = px + 0.5f - x, dy = py + 0.5f - y, off = std::abs(std::hypot(dx, dy) - r);
                const float light = 1 - std::abs(std::atan2(dy, dx) - angle) / reach;
                if (light <= 0 || off > glow)
                    continue;
                c.Blend(px, py, kTeal, light * 0.30f * (1 - off / glow));
                c.Blend(px, py, kTeal, light * std::clamp(half + 0.5f - off, 0.0f, 1.0f));
            }
        c.Arc(x, y, r - 8.5f * k, u / 2, RGB(210, 218, 220), 0.47f);
        // The band behind the chosen name.
        const float wide = std::sqrt(std::max(0.0f, r * r - (at - y) * (at - y))) - 10 * k, bh = kPitch * 0.42f * k;
        c.Shade(x - wide, at - bh, wide * 2, bh, kTeal, 0, kTeal, 0.5f);
        c.Shade(x - wide, at, wide * 2, bh, kTeal, 0.5f, kTeal, 0);
        // To the options.
        const float nx = x + std::cos(angle) * r, ny = y + std::sin(angle) * r, px = (kPanelX - 22) * k;
        c.Line(nx, ny, px, ny, 4 * u, kTeal, 0.3f);
        c.Line(nx, ny, px, ny, 1.5f * u, kTealLit);
        c.Line(px, (kPanelY + 4) * k, px, (kHintY - 24) * k, u, kTeal, 0.45f);
        c.Rect(px - u, ny - 28 * k, u * 2, 56 * k, kTealLit);
        c.Node(nx, ny, 17 * k, true);

        // The heading: the emblem, the small title on a line that bends away from it, brushed silver.
        const float line = kLineY * k, ex = 92 * k, er = 42 * k;
        c.Line(0, line, float(c.w), line, u, kTeal, 0.8f);
        c.Disc(ex, line, er * 1.15f, kBlack);
        const float t = std::max(1.5f, er * 0.12f);
        c.Arc(ex, line, er * 0.42f, t, kTeal);
        c.Arc(ex, line, er * 0.72f, t, kTeal, 1, 0.15f, 0.85f);
        c.Arc(ex, line, er * 0.72f, t, kTeal, 1, 1.0f, 1.45f);
        c.Arc(ex, line, er, t, kTeal, 1, 0.05f, 0.7f);
        c.Arc(ex, line, er, t, kTeal, 1, 0.85f, 1.3f);
        const float bx = ex + er * 0.72f, by = line - er * 0.72f;
        c.Node(bx, by, er * 0.26f, true);
        Gdiplus::Pen teal(C(kTeal), 1.5f * u);
        const Gdiplus::PointF bend[3] = { { bx, by }, { bx + 24 * k, by - 26 * k }, { bx + 54 * k, by - 26 * k } };
        c.g->DrawLines(&teal, bend, 3);
        Text(c, { 25, true, 4 }, bx + 64 * k, by - 26 * k, 0, kTeal, L"LOST PLANET 2 RECOMPILED");
        const Style big{ 84, true, 1 };
        const std::wstring title = Upper(name);
        const float tx = 162 * k;
        c.Rect(tx - 8 * k, line - 2 * u, Width(title, big) + 20 * k, 4 * u, kBlack);
        Gdiplus::LinearGradientBrush silver(Gdiplus::PointF(0, line - 40 * k), Gdiplus::PointF(0, line + 42 * k), C(RGB(250, 252, 252)), C(RGB(128, 136, 140)));
        Text(c, big, tx, line, 0, silver, title);
        c.Finish();
    }

    // ---- Rows ----
    struct RowData
    {
        Kind kind = Kind::Button;
        std::wstring button, help, suffix;
        std::vector<std::wstring> items;
        int value = 0, lo = 0, hi = 100;
        bool on = false;   // a tab: its section is the open one
        bool dragging = false;
    };
    inline RowData* Data(HWND h) { return reinterpret_cast<RowData*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

    inline HWND s_lit = nullptr, s_help = nullptr;   // the chosen row; where its help goes
    inline std::wstring s_sectionHelp;

    inline void Light(HWND row)
    {
        if (row == s_lit)
            return;
        HWND before = s_lit;
        s_lit = row;
        for (HWND h : { before, row })
            if (h && IsWindow(h))
                InvalidateRect(h, nullptr, FALSE);
        RowData* d = row ? Data(row) : nullptr;
        if (s_help)
            SetWindowTextW(s_help, d && !d->help.empty() ? d->help.c_str() : s_sectionHelp.c_str());
    }

    inline std::wstring TextOf(HWND h)
    {
        std::wstring s(size_t(GetWindowTextLengthW(h)) + 1, L'\0');
        s.resize(size_t(GetWindowTextW(h, s.data(), int(s.size()))));
        return s;
    }

    inline void PaintRow(HWND hwnd, Canvas& c)
    {
        RowData& d = *Data(hwnd);
        RECT r;
        GetWindowRect(hwnd, &r);
        MapWindowPoints(nullptr, GetParent(hwnd), reinterpret_cast<POINT*>(&r), 2);
        if (s_wall)
            c.Copy(*s_wall, r.left, r.top);
        const bool enabled = IsWindowEnabled(hwnd), lit = hwnd == s_lit && enabled;
        const float k = s_k, u = std::max(1.0f, 2 * k), w = float(c.w), h = float(c.h), mid = h / 2;
        const std::wstring text = TextOf(hwnd);

        if (d.kind == Kind::Help)
        {
            // One line, or two smaller ones.
            const COLORREF ink = RGB(16, 20, 22);
            if (Style s{ 28, false, 0 }; Width(text, s) <= w)
                Text(c, s, w / 2, mid, 0, ink, text, TA_CENTER);
            else
            {
                s.size = 23;
                size_t cut = text.rfind(L' ', text.size() / 2 + 8);
                cut = cut == std::wstring::npos ? text.size() : cut;
                Text(c, s, w / 2, mid - 12.5f * k, w, ink, text.substr(0, cut), TA_CENTER);
                Text(c, s, w / 2, mid + 12.5f * k, w, ink, text.substr(std::min(cut + 1, text.size())), TA_CENTER);
            }
            return;
        }
        if (d.kind == Kind::Note)
        {
            Text(c, { 23, false, 0 }, 0, mid, w, RGB(150, 158, 160), text);
            return;
        }
        if (d.kind == Kind::Tab)
        {
            const Style s{ 36, true, 1 };
            const std::wstring name = Upper(text);
            const float tw = Width(name, s), x = (w - tw) / 2;
            for (int g = 0; d.on && g < 8; g++)   // the glow around the open one
                Text(c, s, x + std::cos(g * kPi / 4) * 1.6f * u, mid + std::round(std::sin(g * kPi / 4) * 1.6f * u), 0, kTeal, name, TA_LEFT, 0.22f);
            Text(c, s, x, mid, 0, d.on ? RGB(222, 255, 253) : lit ? RGB(255, 255, 255) : RGB(164, 171, 174), name);
            if (lit)
            {
                c.Chevrons(x - 26 * k, mid, 11 * k, 1, kTealLit);
                c.Chevrons(x + tw + 26 * k, mid, 11 * k, -1, kTealLit);
            }
            return;
        }
        if (d.kind == Kind::Foot || d.kind == Kind::Play)
        {
            const bool play = d.kind == Kind::Play;
            const COLORREF line = !enabled ? kOff : play ? kOrange : kTeal;
            c.Cut(u / 2, u / 2, w - u, h - u, (play ? 24 : 15) * k, line, play ? (lit ? 0.95f : enabled ? 0.66f : 0.15f) : lit ? 0.55f : 0.14f, lit ? 1 : 0.7f);
            Text(c, { play ? 58.0f : 27.0f, true, play ? 6.0f : 1.5f }, w / 2 + (play ? 3 : 1) * k, mid, w - 30 * k,
                 !enabled ? kOff : lit || play ? RGB(255, 255, 255) : kWhite, Upper(text), TA_CENTER);
            return;
        }

        // An option: the label, a thin rule, the value; the chosen one lights up.
        const float split = (kValueX - 14) * k, rule = h - 2, vx = kValueX * k, vw = kValueW * k;
        if (lit)
        {
            c.Shade(0, h * 0.25f, w, h * 0.75f - 2, kTeal, 0.02f, kTeal, 0.42f);
            c.Rect(0, rule, w, 1, kTeal);
            c.Rect(0, rule - 1, split, 3, kTealLit);
        }
        else
        {
            c.Rect(0, rule, w, 1, RGB(255, 255, 255), 0.18f);
            c.Rect(0, rule, split, 1, RGB(255, 255, 255), 0.22f);
        }
        const float y = mid - k;
        Text(c, { 30, true, 2 }, 12 * k, y, split - 20 * k, !enabled ? kOff : lit ? kWhite : kGrey, Upper(text));
        const COLORREF ink = lit ? RGB(255, 255, 255) : kWhite;
        const Style plain{ 27, false, 0 };
        if (d.kind == Kind::Slider)
        {
            const float x1 = vx + kSliderW * k, x = vx + kSliderW * k * float(d.value - d.lo) / float(std::max(1, d.hi - d.lo));
            c.Line(vx, y, x1, y, 4 * u, RGB(0, 0, 0), 0.5f);
            c.Line(vx, y, x1, y, 1.2f * u, RGB(150, 158, 160), 0.43f);
            c.Line(vx, y, x, y, 2.6f * u, kTeal);
            c.Node(x, y, (lit ? 11 : 9) * k, lit);
            Text(c, plain, vx + vw - 12 * k, y, 0, ink, std::to_wstring(d.value) + d.suffix, TA_RIGHT);
            return;
        }
        if (d.kind == Kind::Button)
        {
            const Style s{ 25, true, 1.5f };
            const std::wstring word = Upper(d.button);
            const float bw = Width(word, s) + 44 * k, bh = 46 * k;
            c.Cut(vx, y - bh / 2, bw, bh, 13 * k, enabled ? kTeal : kOff, lit ? 0.55f : 0.14f, lit ? 1 : 0.6f);
            Text(c, s, vx + bw / 2, y, 0, enabled ? ink : kOff, word, TA_CENTER);
            return;
        }
        const bool off = d.kind == Kind::Check && !d.value;
        const std::wstring value = d.kind == Kind::Check ? (d.value ? L"On" : L"Off")
                                   : d.value >= 0 && size_t(d.value) < d.items.size() ? d.items[size_t(d.value)] : L"";
        Text(c, plain, vx + vw / 2, y, vw - 100 * k, off ? RGB(140, 147, 150) : ink, value, TA_CENTER);
        for (int side : { -1, 1 })
            c.Chevrons(vx + (side < 0 ? 22 * k : vw - 22 * k), y, 12 * k, side, lit ? kTealLit : RGB(150, 158, 160), lit ? 1 : 0.5f);
    }

    // ---- The list that opens from a row (an owner-drawn menu) ----
    struct MenuItem { int id; std::wstring text; bool current; };   // id 0: a line
    inline std::vector<MenuItem> s_menuItems;
    inline int PickFrom(HWND owner, const std::vector<MenuItem>& items, POINT at, UINT align)
    {
        s_menuItems = items;
        HMENU menu = CreatePopupMenu();
        MENUINFO mi{ sizeof(mi) };
        mi.fMask = MIM_BACKGROUND;
        mi.hbrBack = theme::Brush(RGB(10, 14, 15));
        SetMenuInfo(menu, &mi);
        for (size_t i = 0; i < s_menuItems.size(); i++)
            AppendMenuW(menu, MF_OWNERDRAW | (s_menuItems[i].id ? 0 : MF_DISABLED), UINT_PTR(s_menuItems[i].id), LPCWSTR(i));
        const int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_TOPALIGN | align, at.x, at.y, 0, owner, nullptr);
        DestroyMenu(menu);
        return pick;
    }
    inline POINT BelowValue(HWND row)
    {
        RECT r;
        GetWindowRect(row, &r);
        return { r.left + K(kValueX) + (Data(row)->kind == Kind::Button ? 0 : K(kValueW) / 2), r.bottom - K(4) };
    }
    // For the window's WM_MEASUREITEM / WM_DRAWITEM.
    inline bool MenuMessage(UINT msg, LPARAM lp)
    {
        if (msg == WM_MEASUREITEM)
        {
            auto& m = *reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (m.CtlType != ODT_MENU || m.itemData >= s_menuItems.size())
                return false;
            m.itemWidth = UINT(std::max(int(Width(s_menuItems[m.itemData].text, { 27, false, 0 })) + K(30), K(300)));
            m.itemHeight = UINT(s_menuItems[m.itemData].id ? K(48) : K(14));
            return true;
        }
        if (msg == WM_DRAWITEM)
        {
            auto& d = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (d.CtlType != ODT_MENU || d.itemData >= s_menuItems.size())
                return false;
            const MenuItem& item = s_menuItems[d.itemData];
            const int w = d.rcItem.right - d.rcItem.left, h = d.rcItem.bottom - d.rcItem.top;
            Canvas c(w, h);
            RECT all{ 0, 0, w, h };
            FillRect(c.dc, &all, theme::Brush(RGB(10, 14, 15)));
            const bool hot = item.id && (d.itemState & ODS_SELECTED);
            if (!item.id)
                c.Line(float(K(16)), h * 0.5f, float(w - K(16)), h * 0.5f, 1, kTeal, 0.5f);
            else
            {
                if (hot)
                {
                    c.Shade(0, 0, float(w), float(h), kTeal, 0.12f, kTeal, 0.5f);
                    c.Rect(0, h - 2.0f, float(w), 2, kTealLit);
                }
                Text(c, { 27, false, 0 }, float(K(22)), h * 0.5f, float(w - K(30)), hot ? RGB(255, 255, 255) : item.current ? kTeal : kWhite, item.text);
            }
            c.Finish();
            BitBlt(d.hDC, d.rcItem.left, d.rcItem.top, w, h, c.dc, 0, 0, SRCCOPY);
            return true;
        }
        return false;
    }

    inline void Clicked(HWND h) { SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), BN_CLICKED), LPARAM(h)); }

    inline void Change(HWND h, int by)
    {
        RowData& d = *Data(h);
        if (d.kind == Kind::Check)
            d.value = !d.value;
        else if (d.kind == Kind::List && !d.items.empty())
            d.value = (d.value + by + int(d.items.size())) % int(d.items.size());
        else if (d.kind == Kind::Slider)
            d.value = std::clamp(d.value + by * std::max(1, (d.hi - d.lo) / 100), d.lo, d.hi);
        InvalidateRect(h, nullptr, FALSE);
    }
    inline void Press(HWND h)
    {
        RowData& d = *Data(h);
        if (d.kind == Kind::Check)
            Change(h, 1);
        else if (d.kind == Kind::List)
        {
            std::vector<MenuItem> items;
            for (size_t i = 0; i < d.items.size(); i++)
                items.push_back({ int(i) + 1, d.items[i], int(i) == d.value });
            if (int pick = PickFrom(GetParent(h), items, BelowValue(h), TPM_CENTERALIGN))
                d.value = pick - 1;
            InvalidateRect(h, nullptr, FALSE);
        }
        else if (d.kind != Kind::Slider)
            Clicked(h);
    }

    // Between the ring and the options.
    inline void FocusRing(HWND from)
    {
        for (HWND h = GetWindow(GetParent(from), GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
            if (RowData* d = Data(h); d && d->kind == Kind::Tab && d->on)
                SetFocus(h);
    }
    inline void FocusOptions(HWND from)
    {
        for (HWND h = GetWindow(GetParent(from), GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
            if (RowData* d = Data(h); d && d->kind != Kind::Tab && IsWindowVisible(h))
            {
                SetFocus(h);
                return;
            }
    }

    inline LRESULT CALLBACK RowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        RowData* d = Data(h);
        if (!d)
            return DefWindowProcW(h, msg, wp, lp);
        const bool still = d->kind == Kind::Help || d->kind == Kind::Note;
        auto drag = [&](int x) {
            const float w = float(K(kSliderW)), t = std::clamp((x - K(kValueX)) / w, 0.0f, 1.0f);
            d->value = d->lo + int(std::lround(t * float(d->hi - d->lo)));
            InvalidateRect(h, nullptr, FALSE);
        };
        switch (msg)
        {
        case WM_NCDESTROY:
            if (s_lit == h) s_lit = nullptr;
            if (s_help == h) s_help = nullptr;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            delete d;
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            Canvas c(r.right, r.bottom);
            PaintRow(h, c);
            c.Finish();
            BitBlt(dc, 0, 0, r.right, r.bottom, c.dc, 0, 0, SRCCOPY);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_SETTEXT:
        case WM_ENABLE:
            InvalidateRect(h, nullptr, FALSE);
            break;
        case WM_NCHITTEST: return still ? HTTRANSPARENT : HTCLIENT;
        case WM_GETDLGCODE:
        {
            LRESULT code = DLGC_WANTARROWS;
            if (lp && reinterpret_cast<MSG*>(lp)->message == WM_KEYDOWN && wp == VK_RETURN)
                code |= DLGC_WANTMESSAGE;
            return code;
        }
        case WM_SETFOCUS:
            Light(h);
            return 0;
        case WM_MOUSEMOVE:
        {
            // Only when the mouse really moved: a list closing over a row must not choose it.
            static POINT last{ -1, -1 };
            POINT now;
            GetCursorPos(&now);
            if (now.x != last.x || now.y != last.y)
                Light(h);
            last = now;
            if (d->dragging)
                drag(GET_X_LPARAM(lp));
            return 0;
        }
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONDOWN:
        {
            SetFocus(h);
            const int x = GET_X_LPARAM(lp), left = K(kValueX), w = K(kValueW);
            if (d->kind == Kind::Slider)
            {
                if (x >= left - K(16) && x <= left + K(kSliderW) + K(16))
                {
                    d->dragging = true;
                    SetCapture(h);
                    drag(x);
                }
            }
            else if (d->kind == Kind::List && x < left + K(45) && x > left - K(20))
                Change(h, -1);
            else if (d->kind == Kind::List && x > left + w - K(45))
                Change(h, 1);
            else
                Press(h);
            return 0;
        }
        case WM_LBUTTONUP:
            if (d->dragging)
                ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            d->dragging = false;
            return 0;
        case WM_KEYDOWN:
            switch (wp)
            {
            case VK_LEFT:
            case VK_RIGHT:
                if (d->kind == Kind::Tab)
                {
                    if (wp == VK_RIGHT)
                        FocusOptions(h);
                }
                else if (d->kind == Kind::Foot || d->kind == Kind::Play)
                    SetFocus(GetNextDlgTabItem(GetParent(h), h, wp == VK_LEFT));
                else if (d->kind != Kind::Button)
                    Change(h, wp == VK_LEFT ? -1 : 1);
                else if (wp == VK_LEFT)
                    FocusRing(h);
                return 0;
            case VK_UP:
            case VK_DOWN:
            {
                HWND next = GetNextDlgTabItem(GetParent(h), h, wp == VK_UP);
                RowData* n = next ? Data(next) : nullptr;
                if (d->kind == Kind::Tab)   // along the ring, showing each section
                {
                    if (n && n->kind == Kind::Tab)
                    {
                        SetFocus(next);
                        Clicked(next);
                    }
                }
                else if (n && n->kind == Kind::Tab)   // up from the first option
                    FocusRing(h);
                else if (n)
                    SetFocus(next);
                return 0;
            }
            case VK_RETURN:
            case VK_SPACE:
                if (d->kind == Kind::Tab)
                    FocusOptions(h);
                else
                    Press(h);
                return 0;
            }
            break;
        // What the rows stand for.
        case CB_ADDSTRING:
            d->items.push_back(reinterpret_cast<const wchar_t*>(lp));
            return LRESULT(d->items.size()) - 1;
        case CB_GETCURSEL:
        case BM_GETCHECK:
        case TBM_GETPOS: return d->value;
        case CB_SETCURSEL:
        case BM_SETCHECK:
            d->value = int(wp);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case TBM_SETRANGE:
            d->lo = short(LOWORD(lp)), d->hi = short(HIWORD(lp));
            return 0;
        case TBM_SETPOS:
            d->value = std::clamp(int(lp), d->lo, d->hi);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    inline void Register(HINSTANCE instance)
    {
        static ULONG_PTR token;
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = RowProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
    }

    // x, y, w, h: units of the 1920 x 1080 layout.
    inline HWND Make(HWND parent, Kind kind, int id, const wchar_t* text, float x, float y, float w, float h, const wchar_t* help = L"")
    {
        const bool still = kind == Kind::Help || kind == Kind::Note;
        HWND c = CreateWindowExW(0, kClass, text, WS_CHILD | WS_VISIBLE | (still ? 0 : WS_TABSTOP), K(x), K(y), K(x + w) - K(x), K(y + h) - K(y), parent,
                                 reinterpret_cast<HMENU>(intptr_t(id)), GetModuleHandleW(nullptr), nullptr);
        auto* d = new RowData;
        d->kind = kind;
        d->help = help;
        SetWindowLongPtrW(c, GWLP_USERDATA, LONG_PTR(d));
        if (kind == Kind::Help)
            s_help = c;
        return c;
    }
}
