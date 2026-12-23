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
    // The game's menus (as the F1 menu): brushed silver, dark slanted bands, the red of the chosen item.
    // kTeal / kTealLit are the accent: the game's red.
    constexpr COLORREF kTeal = RGB(228, 38, 76), kTealLit = RGB(255, 112, 140), kWhite = RGB(244, 246, 248), kGrey = RGB(186, 190, 196),
                       kBlack = RGB(26, 28, 32), kOrange = RGB(228, 38, 76), kOff = RGB(120, 126, 134), kInk = RGB(36, 38, 44),
                       kSilverHi = RGB(240, 244, 250), kSilverLo = RGB(172, 184, 204), kPanel = RGB(10, 17, 38), kPanelHi = RGB(26, 44, 88);
    // The Gundam's own colours, and the gold of the game's pilot names and stat bars.
    constexpr COLORREF kBlue = RGB(36, 92, 200), kBlueDeep = RGB(10, 24, 66), kNavy = RGB(12, 22, 54), kGold = RGB(255, 208, 64),
                       kGreen = RGB(70, 226, 132), kRed = RGB(228, 38, 76);
    // Each section has a colour of its own (as the F1 menu's).
    inline COLORREF Accent(const std::wstring& section)
    {
        static const std::pair<const wchar_t*, COLORREF> kColours[] = {
            { L"General", RGB(58, 134, 255) }, { L"Display", RGB(28, 200, 220) }, { L"Graphics", RGB(170, 100, 255) },
            { L"Performance", RGB(255, 150, 36) }, { L"Controls", RGB(62, 210, 116) }, { L"Cheats", RGB(255, 74, 110) },
            { L"Help", RGB(255, 208, 64) },
        };
        for (auto& [name, colour] : kColours)
            if (section == name)
                return colour;
        return RGB(58, 134, 255);
    }
    inline COLORREF s_accent = RGB(58, 134, 255);   // the open section's
    inline COLORREF Blend2(COLORREF a, COLORREF b, float t)
    {
        auto m = [&](int x, int y) { return int(x + (y - x) * t); };
        return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
    }
    constexpr float kPi = 3.14159265f;

    inline float s_k = 0.5625f;   // pixels per unit of the 1920 x 1080 layout
    inline int K(float v) { return int(std::lround(v * s_k)); }

    inline Gdiplus::Color C(COLORREF c, float a = 1)
    {
        c = theme::Look(c);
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
                Disc(x, y, r * (1 + i * 0.45f), RGB(255, 255, 255), 0.12f);
            Disc(x, y, r, kSilverHi);
            Disc(x, y, r * 0.5f, lit ? kTeal : RGB(58, 62, 70));
            Arc(x, y, r, std::max(1.0f, r * 0.2f), kInk);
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
        void Fill(const Gdiplus::PointF* p, int n, COLORREF top, COLORREF bottom, float y0, float y1, float a = 1)
        {
            Gdiplus::LinearGradientBrush brush(Gdiplus::PointF(0, y0 - 0.5f), Gdiplus::PointF(0, y1 + 0.5f), C(top, a), C(bottom, a));
            g->FillPolygon(&brush, p, n);
        }
        void Outline(const Gdiplus::PointF* p, int n, COLORREF c, float width, float a = 1)
        {
            Gdiplus::Pen pen(C(c, a), width);
            g->DrawPolygon(&pen, p, n);
        }
        // The red blade behind a chosen item: a point at the left, a slanted right end, a glow.
        void Blade(float x, float y, float w_, float h_, float a = 1)
        {
            const float tip = h_ * 0.55f, mid = y + h_ / 2;
            for (int i = 3; i > 0; i--)
            {
                const float e = h_ * 0.16f * i;
                const Gdiplus::PointF q[5] = { { x - e, mid }, { x + tip - e / 2, y - e }, { x + w_ + e, y - e }, { x + w_ - tip * 0.6f + e, y + h_ + e },
                                               { x + tip - e / 2, y + h_ + e } };
                Gdiplus::SolidBrush glow(C(kTeal, 0.10f * a));
                g->FillPolygon(&glow, q, 5);
            }
            const Gdiplus::PointF p[5] = { { x, mid }, { x + tip, y }, { x + w_, y }, { x + w_ - tip * 0.6f, y + h_ }, { x + tip, y + h_ } };
            Fill(p, 5, RGB(255, 96, 128), RGB(196, 18, 58), y, y + h_, a);
            Line(x + tip, y + 1, x + w_, y + 1, 1.5f, RGB(255, 200, 212), a);
            // A gold tip where the blade ends.
            const float s = h_ * 0.22f, sl = tip * 0.6f;
            const Gdiplus::PointF t[4] = { { x + w_ - s, y }, { x + w_, y }, { x + w_ - sl, y + h_ }, { x + w_ - sl - s, y + h_ } };
            Gdiplus::SolidBrush gold(C(kGold, a));
            g->FillPolygon(&gold, t, 4);
        }
        // A slanted stripe (leaning as the header band does) in one colour.
        void Slash(float x, float y, float w_, float h_, float lean, COLORREF col, float a = 1)
        {
            const Gdiplus::PointF p[4] = { { x + lean, y }, { x + lean + w_, y }, { x + w_, y + h_ }, { x, y + h_ } };
            Gdiplus::SolidBrush brush(C(col, a));
            g->FillPolygon(&brush, p, 4);
        }
        // The game's stat bar: a slanted trough, filled from yellow to orange (or white when chosen).
        void Gauge(float x, float y, float w_, float h_, float full, bool lit)
        {
            const float lean = h_ * 0.9f;
            auto shape = [&](float x0, float x1, Gdiplus::PointF* p) {
                p[0] = { x0 + lean, y }, p[1] = { x1 + lean, y }, p[2] = { x1, y + h_ }, p[3] = { x0, y + h_ };
            };
            Gdiplus::PointF p[4];
            shape(x, x + w_, p);
            Gdiplus::SolidBrush trough(C(RGB(0, 0, 0), 0.62f));
            g->FillPolygon(&trough, p, 4);
            Outline(p, 4, lit ? RGB(255, 214, 224) : RGB(96, 122, 176), std::max(1.0f, h_ * 0.08f), 0.9f);
            if (full <= 0.001f)
                return;
            Gdiplus::PointF q[4];
            shape(x, x + w_ * full, q);
            Gdiplus::LinearGradientBrush fill(Gdiplus::PointF(x - 1, 0), Gdiplus::PointF(x + w_ + lean + 1, 0), C(RGB(255, 236, 120)),
                                              C(RGB(255, 112, 24)));
            g->FillPolygon(&fill, q, 4);
            Line(x + lean, y + h_ * 0.22f, x + w_ * full + lean * 0.8f, y + h_ * 0.22f, std::max(1.0f, h_ * 0.16f), RGB(255, 255, 255), 0.55f);
            for (int i = 1; i < 10; i++)   // the bar's ticks
                Line(x + lean + w_ * i / 10, y, x + w_ * i / 10, y + h_, 1, RGB(0, 0, 0), 0.28f);
        }
        // Warning stripes, as on a hangar's floor.
        void Hazard(float x, float y, float w_, float h_, float a = 1)
        {
            g->SetClip(Gdiplus::RectF(x, y, w_, h_));
            Rect(x, y, w_, h_, RGB(24, 24, 28), a);
            for (float at = x - h_; at < x + w_ + h_; at += h_ * 2.4f)
                Slash(at, y, h_ * 1.2f, h_, h_, kGold, a);
            g->ResetClip();
        }
        // A corner of the panel's frame: dx, dy = the way its arms run.
        void Corner(float x, float y, float s, int dx, int dy, float width, COLORREF col)
        {
            const Gdiplus::PointF p[3] = { { x + dx * s, y }, { x, y }, { x, y + dy * s } };
            Gdiplus::Pen pen(C(col), width);
            g->DrawLines(&pen, p, 3);
        }
        // A slanted plate: silver, or red when chosen.
        void Plate(float x, float y, float w_, float h_, bool hot, bool quit = false, bool enabled = true)
        {
            const float lean = h_ * 0.35f;
            const Gdiplus::PointF p[4] = { { x + lean, y }, { x + w_, y }, { x + w_ - lean, y + h_ }, { x, y + h_ } };
            if (hot && enabled)
                Fill(p, 4, RGB(255, 96, 128), RGB(196, 18, 58), y, y + h_);
            else
                Fill(p, 4, kSilverHi, kSilverLo, y, y + h_, enabled ? 1 : 0.6f);
            Outline(p, 4, quit ? RGB(176, 24, 52) : hot ? kGold : kBlue, std::max(1.0f, (quit ? 3.0f : 2.0f) * s_k));
        }
        // A dark pill with pointed ends (the game's help line and prompts).
        void Pill(float x, float y, float w_, float h_)
        {
            const float t = h_ * 0.42f, mid = y + h_ / 2;
            const Gdiplus::PointF p[6] = { { x, mid }, { x + t, y }, { x + w_ - t, y }, { x + w_, mid }, { x + w_ - t, y + h_ }, { x + t, y + h_ } };
            Fill(p, 6, RGB(44, 78, 156), RGB(12, 24, 62), y, y + h_, 0.98f);
            Outline(p, 6, RGB(150, 184, 244), std::max(1.0f, 2 * s_k));
        }
        // The thin rule under an item: along, a short step down, then on.
        void Kinked(float x0, float x1, float y, COLORREF c, float a = 1)
        {
            const float k0 = x0 + (x1 - x0) * 0.18f, d = 9 * s_k;
            const Gdiplus::PointF p[4] = { { x0, y - d }, { k0, y - d }, { k0 + d, y }, { x1, y } };
            Gdiplus::Pen pen(C(c, a), std::max(1.0f, 2 * s_k));
            g->DrawLines(&pen, p, 4);
        }
        void Hexagon(float x, float y, float r, COLORREF c, float a, float width)
        {
            Gdiplus::PointF p[6];
            for (int i = 0; i < 6; i++)
                p[i] = Gdiplus::PointF(x + std::cos(i * kPi / 3) * r, y + std::sin(i * kPi / 3) * r);
            Outline(p, 6, c, width, a);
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

    // The game's lettering: bold italic with a dark outline (and a glow when chosen). y is the middle
    // of the capitals; units as Text (px = size * s_k).
    inline float GameText(Canvas& c, float size, float x, float y, COLORREF fill, const std::wstring& text, UINT align = TA_LEFT,
                          COLORREF outline = CLR_INVALID, COLORREF glow = CLR_INVALID)
    {
        const wchar_t* family = L"Segoe UI";
        Gdiplus::FontFamily fam(family);
        const Gdiplus::FontFamily& use = fam.IsAvailable() ? fam : *Gdiplus::FontFamily::GenericSansSerif();
        const float px = size * s_k;
        Gdiplus::GraphicsPath path;
        path.AddString(text.c_str(), INT(text.size()), &use, Gdiplus::FontStyleBoldItalic, px, Gdiplus::PointF(0, 0), &Format());
        Gdiplus::RectF box;
        path.GetBounds(&box);
        const float ascent = px * use.GetCellAscent(Gdiplus::FontStyleBoldItalic) / std::max<float>(1, use.GetEmHeight(Gdiplus::FontStyleBoldItalic));
        const float left = align == TA_CENTER ? x - box.Width / 2 - box.X : align == TA_RIGHT ? x - box.Width - box.X : x;
        Gdiplus::Matrix move(1, 0, 0, 1, left, std::round(y + px * 0.355f) - ascent);
        path.Transform(&move);
        if (glow != CLR_INVALID)
            for (float wdt : { 12.0f, 8.0f, 5.0f })
            {
                Gdiplus::Pen pen(C(glow, 0.14f), wdt * s_k);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                c.g->DrawPath(&pen, &path);
            }
        if (outline != CLR_INVALID)
        {
            Gdiplus::Pen pen(C(outline), std::max(1.5f, px * 0.11f));
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            c.g->DrawPath(&pen, &path);
        }
        Gdiplus::SolidBrush brush(C(fill));
        c.g->FillPath(&brush, &path);
        return box.Width;
    }

    // ---- The page behind it all ----
    constexpr float kHeadH = 380, kLineY = 172, kHintY = 890, kFootY = 952;
    constexpr float kRingX = 384, kRingY = 563, kRingR = 258, kPitch = 60;
    constexpr float kArtX = 700, kArtW = 1220;
    constexpr float kPanelX = 738, kPanelY = 404, kRowW = 1110, kRowH = 54;
    // Where a row's value starts and how wide it is; how long a slider is.
    constexpr float kValueX = 480, kValueW = 622, kSliderW = 480;

    inline std::unique_ptr<Canvas> s_page, s_wall;   // without / with the open section
    // The sections: the game's list down the left, the chosen one on a red blade.
    constexpr float kListW = 640, kListY = 398, kListPitch = 80;
    // The help line: a dark pill at the top right, over the foot of the picture (as the F1 menu).
    constexpr float kHelpX = 900, kHelpY = 318, kHelpW = 980, kHelpH = 56;
    inline float ItemY(int i, int count) { (void)count; return kListY + (float(i) + 0.5f) * kListPitch; }

    // art: the picture behind the heading (kArtW x kHeadH units), or null.
    inline void PaintPage(HBITMAP art, const std::wstring& version)
    {
        s_page = std::make_unique<Canvas>(K(1920), K(1080));
        s_wall = std::make_unique<Canvas>(K(1920), K(1080));
        Canvas& c = *s_page;
        const float k = s_k, W = float(c.w), H = float(c.h), u = std::max(1.0f, 2 * k);
        // Brushed silver, soft light streaks and faint hexagons, as the game's menus.
        c.Shade(0, 0, W, H, RGB(242, 246, 252), 1, RGB(142, 162, 200), 1);
        for (int i = 0; i < 5; i++)
        {
            const float x = (300 + i * 400) * k;
            const Gdiplus::PointF q[4] = { { x, 0 }, { x + 90 * k, 0 }, { x - 180 * k, H }, { x - 270 * k, H } };
            Gdiplus::SolidBrush streak(C(RGB(255, 255, 255), 0.16f));
            c.g->FillPolygon(&streak, q, 4);
        }
        const float r = 80 * k;
        for (int row = 0; row < 10; row++)
            for (int col = 0; col < 14; col++)
            {
                const float x = (820 + col * 120) * k, y = (400 + row * 138.6f + (col & 1) * 69.3f) * k;
                c.Hexagon(x, y, r * 0.9f, RGB(255, 255, 255), 0.22f, 1.5f * u);
                c.Hexagon(x + u, y + u, r * 0.9f, RGB(30, 70, 160), 0.12f, u);
            }
        DIBSECTION d{};
        if (art && c.bits && GetObjectW(art, sizeof(d), &d) && d.dsBm.bmBits && d.dsBm.bmBitsPixel == 32)
        {
            // Out of the silver at its left and its foot.
            c.Finish();
            const uint8_t* from = static_cast<const uint8_t*>(d.dsBm.bmBits);
            const int w = d.dsBm.bmWidth, h = d.dsBm.bmHeight, x0 = K(kArtX);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    const float t = std::clamp(float(x) / (w * 0.12f), 0.0f, 1.0f), v = float(y) / h;
                    const float a = t * t * (3 - 2 * t) * (1 - std::clamp((v - 0.86f) / 0.14f, 0.0f, 1.0f));
                    const uint8_t* p = from + size_t(y) * d.dsBm.bmWidthBytes + size_t(x) * 4;
                    c.Blend(x0 + x, y, RGB(p[2], p[1], p[0]), a);
                }
        }
        // The foot of the picture: blue, then gold and red, as on the Gundam's chest.
        {
            const float y = kHeadH * k, t = 7 * k;
            c.Rect(kArtX * k, y, W - kArtX * k, t, kBlue);
            c.Slash(1500 * k, y, 60 * k, t, t, kGold);
            c.Slash(1564 * k, y, W, t, t, kRed);
        }
        c.Hazard(0, H - 14 * k, W, 14 * k);
        // The version on a silver tab at the top right.
        {
            const float w = Width(version, { 25, true, 0 }) / k + 80, left = 1920 - w, top = 0, bottom = 52;
            const Gdiplus::PointF q[4] = { { (left + 28) * k, top }, { W, top }, { W, bottom * k }, { left * k, bottom * k } };
            c.Fill(q, 4, kSilverHi, kSilverLo, 0, bottom * k);
            c.Outline(q, 4, kBlue, u);
            Text(c, { 25, true, 0 }, 1890 * k, bottom / 2 * k, 0, kNavy, version, TA_RIGHT);
        }
        // The options: the game's dark data panel in a silver frame.
        {
            const float x = (kPanelX - 30) * k, y = (kPanelY - 8) * k, w = (1890 - kPanelX + 30) * k, h = (948 - kPanelY + 8) * k, f = 7 * k;
            c.Rect(x - f, y - f, w + 2 * f, h + 2 * f, kSilverLo);
            c.Shade(x, y, w, h, kPanelHi, 1, kPanel, 1);
            c.g->SetClip(Gdiplus::RectF(x, y, w, h));
            for (float gx = x + 36 * k; gx < x + w; gx += 36 * k)
                c.Line(gx, y, gx, y + h, u / 2, RGB(120, 170, 255), 0.07f);
            for (float gy = y + 36 * k; gy < y + h; gy += 36 * k)
                c.Line(x, gy, x + w, gy, u / 2, RGB(120, 170, 255), 0.07f);
            c.g->ResetClip();
            Gdiplus::Pen edge(C(RGB(0, 0, 0), 0.85f), u / 2);
            c.g->DrawRectangle(&edge, x, y, w, h);
            Gdiplus::Pen rim(C(kSilverHi), u);
            c.g->DrawRectangle(&rim, x - f, y - f, w + 2 * f, h + 2 * f);
        }
        c.Finish();
    }

    // The page with its section open: the section's name on a dark slanted band (the game's "Briefing").
    inline void PaintSection(const std::wstring& name, int index, int count)
    {
        (void)index;
        (void)count;
        s_accent = Accent(name);
        if (!s_page || !s_wall)
            return;
        Canvas& c = *s_wall;
        c.Copy(*s_page, 0, 0);
        const float k = s_k, u = std::max(1.0f, 2 * k), bandW = 860, y1 = 196, slant = y1 * 0.45f;
        const Gdiplus::PointF band[4] = { { 0, 0 }, { bandW * k, 0 }, { (bandW - slant) * k, y1 * k }, { 0, y1 * k } };
        // Blue, and beside it stripes in white, red and gold.
        {
            float at = bandW - slant;
            const std::pair<float, COLORREF> stripes[] = { { 14, RGB(255, 255, 255) }, { 40, kRed }, { 8, RGB(255, 255, 255) }, { 18, kGold } };
            for (auto& [wide, colour] : stripes)
                c.Slash(at * k, 0, wide * k, y1 * k, slant * k, colour), at += wide;
        }
        c.Fill(band, 4, RGB(48, 112, 224), RGB(12, 30, 84), 0, y1 * k);
        {
            // Lighter hexagons inside the band.
            Gdiplus::GraphicsPath path;
            path.AddPolygon(band, 4);
            c.g->SetClip(&path);
            for (int col = 0; col < 8; col++)
                for (int row = 0; row < 3; row++)
                    c.Hexagon((430 + col * 66) * k, (10 + row * 76 + (col & 1) * 38) * k, 40 * k, RGB(170, 206, 255), 0.05f + col * 0.03f, u);
            c.g->ResetClip();
        }
        c.Rect(0, (y1 + 2) * k, (bandW - slant) * k, 7 * k, s_accent);
        Text(c, { 22, true, 5 }, 44 * k, 34 * k, 0, kGold, L"DW GUNDAM 3 RECOMPILED");
        GameText(c, 92, 40 * k, 118 * k, RGB(255, 255, 255), name, TA_LEFT, RGB(6, 14, 44), RGB(120, 180, 255));
        // The panel in the section's colour: a bar down its left, brackets at its corners.
        {
            const float x = (kPanelX - 30) * k, y = (kPanelY - 8) * k, w = (1890 - kPanelX + 30) * k, h = (948 - kPanelY + 8) * k, f = 7 * k, s = 54 * k;
            c.Rect(x, y, 8 * k, h, s_accent);
            c.Shade(x + 8 * k, y, w - 8 * k, 90 * k, s_accent, 0.20f, s_accent, 0);
            c.Corner(x - f, y - f, s, 1, 1, 8 * k, s_accent);
            c.Corner(x + w + f, y - f, s, -1, 1, 8 * k, s_accent);
            c.Corner(x - f, y + h + f, s, 1, -1, 8 * k, s_accent);
            c.Corner(x + w + f, y + h + f, s, -1, -1, 8 * k, s_accent);
        }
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
            // The game's dark pill; the help in white at its right, one line or two smaller ones.
            c.Pill(u, u, w - 2 * u, h - 2 * u);
            const float room = w - 90 * k;
            if (Style s{ 26, false, 0 }; Width(text, s) <= room)
                Text(c, s, w - 46 * k, mid, 0, RGB(255, 255, 255), text, TA_RIGHT);
            else
            {
                s.size = 20;
                size_t cut = text.rfind(L' ', text.size() / 2 + 8);
                cut = cut == std::wstring::npos ? text.size() : cut;
                Text(c, s, w - 46 * k, mid - 11 * k, room, RGB(255, 255, 255), text.substr(0, cut), TA_RIGHT);
                Text(c, s, w - 46 * k, mid + 11 * k, room, RGB(255, 255, 255), text.substr(std::min(cut + 1, text.size())), TA_RIGHT);
            }
            return;
        }
        if (d.kind == Kind::Note)
        {
            Text(c, { 23, false, 0 }, 0, mid, w, kNavy, text);
            return;
        }
        if (d.kind == Kind::Tab)
        {
            if (d.on)
                c.Blade(12 * k, h * 0.14f, w - 24 * k, h * 0.72f);
            else
            {
                if (lit)
                    c.Blade(12 * k, h * 0.14f, w - 24 * k, h * 0.72f, 0.35f);
                c.Kinked(0, w - 24 * k, h * 0.86f, kBlue, 0.75f);
            }
            // The section's colour on two slanted chips before its name.
            const COLORREF own = Accent(text);
            if (!d.on)
            {
                c.Slash(24 * k, mid - 17 * k, 16 * k, 34 * k, 14 * k, own);
                c.Slash(46 * k, mid - 17 * k, 6 * k, 34 * k, 14 * k, own, 0.6f);
            }
            GameText(c, 46, (d.on ? 66 : 82) * k, mid, RGB(255, 255, 255), text, TA_LEFT, d.on || lit ? RGB(110, 10, 34) : kNavy,
                     d.on ? kTeal : CLR_INVALID);
            return;
        }
        if (d.kind == Kind::Foot || d.kind == Kind::Play)
        {
            const bool play = d.kind == Kind::Play;
            c.Plate(u, u, w - 2 * u, h - 2 * u, (play && enabled) || lit, false, enabled);
            GameText(c, play ? 54.0f : 28.0f, w / 2, mid, !enabled ? kOff : (play || lit) ? RGB(255, 255, 255) : kNavy, text, TA_CENTER,
                     (play || lit) && enabled ? RGB(110, 10, 34) : CLR_INVALID, play && lit ? kTeal : CLR_INVALID);
            return;
        }

        // An option: the label, a thin rule, the value; the chosen one on the game's red blade.
        const float split = (kValueX - 14) * k, vx = kValueX * k, vw = kValueW * k;
        if (lit)
            c.Blade(6 * k, h * 0.14f, w - 12 * k, h * 0.72f);
        else
            c.Kinked(12 * k, w, h - 2, Blend2(s_accent, RGB(120, 150, 210), 0.45f), 0.55f);
        const float y = mid - k;
        GameText(c, 30, 46 * k, y, !enabled ? kOff : lit ? RGB(255, 255, 255) : RGB(214, 226, 246), text, TA_LEFT, lit ? RGB(110, 10, 34) : CLR_INVALID);
        (void)split;
        const COLORREF ink = lit ? RGB(255, 255, 255) : kGold;   // gold, as the game's pilot names
        const Style plain{ 27, false, 0 };
        if (d.kind == Kind::Slider)
        {
            const float x1 = vx + kSliderW * k, x = vx + kSliderW * k * float(d.value - d.lo) / float(std::max(1, d.hi - d.lo));
            const float bar = 20 * k;
            c.Gauge(vx, y - bar / 2, x1 - vx, bar, (x - vx) / (x1 - vx), lit);
            c.Node(x + bar * 0.45f, y, (lit ? 14 : 12) * k, lit);
            Text(c, plain, vx + vw - 34 * k, y, 0, ink, std::to_wstring(d.value) + d.suffix, TA_RIGHT);
            return;
        }
        if (d.kind == Kind::Button)
        {
            const float bw = std::max(150.0f * k, Width(d.button, { 25, true, 1.5f }) + 70 * k), bh = 46 * k;
            c.Plate(vx, y - bh / 2, bw, bh, lit, false, enabled);
            GameText(c, 25, vx + bw / 2, y, !enabled ? kOff : lit ? RGB(255, 255, 255) : kNavy, d.button, TA_CENTER,
                     lit && enabled ? RGB(110, 10, 34) : CLR_INVALID);
            return;
        }
        const bool off = d.kind == Kind::Check && !d.value;
        const std::wstring value = d.kind == Kind::Check ? (d.value ? L"On" : L"Off")
                                   : d.value >= 0 && size_t(d.value) < d.items.size() ? d.items[size_t(d.value)] : L"";
        const bool lamp = d.kind == Kind::Check;
        Text(c, plain, vx + vw / 2, y, vw - 100 * k, off ? (lit ? RGB(255, 210, 220) : RGB(126, 142, 176)) : lamp && !lit ? kGreen : ink, value, TA_CENTER);
        if (lamp)
        {
            // A lamp before On / Off, as on a cockpit's panel.
            const float lx = vx + vw / 2 - 52 * k, lr = 8 * k;
            for (int i = 3; !off && i > 0; i--)
                c.Disc(lx, y, lr * (1 + i * 0.5f), kGreen, 0.14f);
            c.Disc(lx, y, lr, off ? RGB(40, 52, 84) : kGreen);
            c.Arc(lx, y, lr, std::max(1.0f, 2 * k), off ? RGB(100, 118, 160) : RGB(220, 255, 232));
        }
        for (int side : { -1, 1 })
            c.Chevrons(vx + (side < 0 ? 22 * k : vw - 44 * k), y, 12 * k, side, lit ? RGB(255, 255, 255) : s_accent, lit ? 1 : 0.9f);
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
        mi.hbrBack = theme::Brush(kNavy);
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
            FillRect(c.dc, &all, theme::Brush(kNavy));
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
                Text(c, { 27, false, 0 }, float(K(22)), h * 0.5f, float(w - K(30)), hot ? RGB(255, 255, 255) : item.current ? kGold : kWhite, item.text);
            }
            c.Finish();
            BitBlt(d.hDC, d.rcItem.left, d.rcItem.top, w, h, c.dc, 0, 0, SRCCOPY);
            return true;
        }
        return false;
    }

    inline void Clicked(HWND h) { SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), BN_CLICKED), LPARAM(h)); }

    // A list's choice changed (as a combo box tells its window).
    inline void Chosen(HWND h) { SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), CBN_SELCHANGE), LPARAM(h)); }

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
        if (d.kind == Kind::List)
            Chosen(h);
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
            {
                d.value = pick - 1;
                Chosen(h);
            }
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
