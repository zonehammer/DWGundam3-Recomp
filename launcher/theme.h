// The look of Setup and the launcher's smaller windows: the charcoal, teal and
// cut-corner buttons of the F1 menu (runtime/src/gpu/xenia_bridge.cpp, ApplyStyle);
// orange for the main button. Names below still say "lava" for the accent colour
// (kept from the Fracture launcher this comes from).
//
// Plain Win32: dark title bar (DWM), colours for statics / combo lists through
// WM_CTLCOLOR*, buttons, checkboxes and sliders drawn here through NM_CUSTOMDRAW,
// combo boxes in Windows' own dark style. The launcher's main window is drawn by
// menu_ui.h. Nothing here comes from the game.
#pragma once

#include "../runtime/src/factions.h"

#include <windows.h>
#include <commctrl.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <vector>

namespace dwg3::theme
{
    constexpr COLORREF kBg = RGB(12, 22, 54);           // the menus' navy
    constexpr COLORREF kPanel = RGB(24, 40, 84);       // a section's panel
    constexpr COLORREF kEdge = RGB(96, 130, 200);     // borders, slider track
    constexpr COLORREF kHover = RGB(96, 30, 48);
    constexpr COLORREF kText = RGB(244, 246, 248);
    constexpr COLORREF kDim = RGB(168, 186, 220);
    constexpr COLORREF kDisabled = RGB(104, 110, 112);
    constexpr COLORREF kLava = RGB(228, 38, 76);       // the game's menu red (the accent)
    constexpr COLORREF kLavaHot = RGB(255, 112, 140);  // lit red, highlights
    constexpr COLORREF kLavaDeep = RGB(110, 10, 34);    // dark red
    constexpr COLORREF kOnLava = RGB(255, 255, 255);   // text and ticks on the accent colour
    constexpr COLORREF kOnPrimary = RGB(255, 255, 255);  // text on the red Play button

    // The colour as the chosen faction has it (runtime/src/factions.h): for every colour that is drawn.
    inline COLORREF Look(COLORREF c) { return factions::Map(uint32_t(c)); }

    inline HBRUSH Brush(COLORREF c)
    {
        c = Look(c);
        static std::vector<std::pair<COLORREF, HBRUSH>> cache;
        for (auto& [colour, brush] : cache)
            if (colour == c)
                return brush;
        HBRUSH b = CreateSolidBrush(c);
        cache.emplace_back(c, b);
        return b;
    }
    inline HBRUSH BgBrush() { return Brush(kBg); }

    inline COLORREF Mix(COLORREF a, COLORREF b, double t)
    {
        t = std::clamp(t, 0.0, 1.0);
        return RGB(int(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t),
                   int(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
                   int(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
    }

    // ---- Sections: stone panels with an orange heading, painted by the window ----
    struct Section
    {
        HWND parent;
        RECT rect;   // client pixels
        std::wstring title;
    };
    inline std::vector<Section>& Sections()
    {
        static std::vector<Section> s;
        return s;
    }

    inline void AddSection(HWND parent, const RECT& r, const wchar_t* title)
    {
        Sections().push_back({ parent, r, title ? title : L"" });
    }

    // The colour behind a control: a section's stone if it sits in one.
    inline COLORREF BackOf(HWND control)
    {
        HWND parent = GetParent(control);
        RECT r;
        GetWindowRect(control, &r);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
        POINT mid{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
        for (const Section& s : Sections())
            if (s.parent == parent && PtInRect(&s.rect, mid))
                return kPanel;
        return kBg;
    }

    // Marks a static as secondary text (status lines).
    inline void SetDim(HWND control) { SetPropW(control, L"frDim", HANDLE(1)); }
    // Marks a static as a title (orange).
    inline void SetAccent(HWND control) { SetPropW(control, L"frAccent", HANDLE(1)); }
    // Marks a push button as the main action (Play, Install): filled with lava.
    inline void SetPrimary(HWND control) { SetPropW(control, L"frPrimary", HANDLE(1)); }

    inline void PaintSections(HWND hwnd, HDC dc, HFONT font, double scale)
    {
        auto S = [&](int v) { return int(v * scale + 0.5); };
        LOGFONTW lf{};
        GetObjectW(font, sizeof(lf), &lf);
        lf.lfWeight = FW_BOLD;
        lf.lfHeight = lf.lfHeight < 0 ? lf.lfHeight : -S(12);
        HFONT bold = CreateFontIndirectW(&lf);
        HGDIOBJ oldFont = SelectObject(dc, bold);
        SetBkMode(dc, TRANSPARENT);
        for (const Section& s : Sections())
        {
            if (s.parent != hwnd)
                continue;
            RECT r = s.rect;
            FillRect(dc, &r, Brush(kPanel));
            // Border, and a lava line along the top that fades out to the right.
            HPEN edge = CreatePen(PS_SOLID, 1, Look(kEdge));
            HGDIOBJ oldPen = SelectObject(dc, edge);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, r.left, r.top, r.right, r.bottom);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(edge);
            int width = r.right - r.left;
            for (int x = 0; x < width; x++)
            {
                double t = double(x) / std::max(1, width - 1);
                SetPixelV(dc, r.left + x, r.top, Look(Mix(kLava, kEdge, t * 1.4)));
                SetPixelV(dc, r.left + x, r.top + 1, Look(Mix(Mix(kLava, kPanel, 0.55), kPanel, t * 1.4)));
            }
            // Heading: small capitals in orange.
            std::wstring upper = s.title;
            for (auto& c : upper)
                c = wchar_t(towupper(c));
            SetTextColor(dc, Look(kLava));
            RECT t{ r.left + S(10), r.top + S(5), r.right - S(8), r.top + S(22) };
            DrawTextW(dc, upper.c_str(), -1, &t, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
        }
        SelectObject(dc, oldFont);
        DeleteObject(bold);
    }

    // ---- The screen ----
    // Everything fits on it, down to 1280 x 720 with a taskbar, whatever Windows' scaling.
    struct Screen
    {
        int w, h;        // room for a window's inside
        double scale;    // Windows' scaling (1 = 100%)
        double fit;      // the same, or less so that a window of needW x needH fits
        HFONT font;      // the message font, to match `fit`
    };
    inline Screen FitScreen(int needW, int needH)
    {
        HDC dc = GetDC(nullptr);
        const double real = GetDeviceCaps(dc, LOGPIXELSY) / 96.0;
        ReleaseDC(nullptr, dc);
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int border = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
        Screen s{ int(work.right - work.left), int(work.bottom - work.top), real, real, nullptr };
        // LAUNCHER_TEST_SCREEN=1280x672@150: as if this were the screen, to check small ones.
        wchar_t test[64] = {};
        int w = 0, h = 0, percent = 0;
        if (GetEnvironmentVariableW(L"LAUNCHER_TEST_SCREEN", test, 64) && std::swscanf(test, L"%dx%d@%d", &w, &h, &percent) == 3 && percent > 0)
            s = { w, h, percent / 100.0, percent / 100.0, nullptr };
        s.w -= int(border * 2 * s.scale / real);
        s.h -= int((GetSystemMetrics(SM_CYCAPTION) + border * 2) * s.scale / real);
        s.fit = std::min({ s.scale, double(s.w) / needW, double(s.h) / needH });
        NONCLIENTMETRICSW ncm{ sizeof(ncm) };
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        ncm.lfMessageFont.lfHeight = LONG(std::lround(ncm.lfMessageFont.lfHeight * s.fit / real));
        s.font = CreateFontIndirectW(&ncm.lfMessageFont);
        return s;
    }

    // ---- Window chrome ----
    inline void DarkTitleBar(HWND hwnd)
    {
        using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        static SetAttr set = [] {
            HMODULE m = LoadLibraryW(L"dwmapi.dll");
            return m ? reinterpret_cast<SetAttr>(reinterpret_cast<void*>(GetProcAddress(m, "DwmSetWindowAttribute")))
                     : nullptr;
        }();
        if (!set)
            return;
        BOOL dark = TRUE;
        set(hwnd, 20, &dark, sizeof(dark));   // DWMWA_USE_IMMERSIVE_DARK_MODE (Windows 10 20H1+)
        set(hwnd, 19, &dark, sizeof(dark));   // the same before 20H1
        COLORREF caption = Look(kBg), border = Look(kLava), text = kText;
        set(hwnd, 35, &caption, sizeof(caption));   // Windows 11: caption colour
        set(hwnd, 34, &border, sizeof(border));     // border colour
        set(hwnd, 36, &text, sizeof(text));         // caption text
    }

    inline void SetTheme(HWND control, const wchar_t* app, const wchar_t* ids)
    {
        using Fn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
        static Fn fn = [] {
            HMODULE m = LoadLibraryW(L"uxtheme.dll");
            return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "SetWindowTheme"))) : nullptr;
        }();
        if (fn)
            fn(control, app, ids);
    }

    // Call on each new control.
    inline void Style(HWND control)
    {
        wchar_t cls[64] = {};
        GetClassNameW(control, cls, 64);
        if (!_wcsicmp(cls, L"ComboBox"))
            SetTheme(control, L"DarkMode_CFD", nullptr);
        else if (!_wcsicmp(cls, WC_LISTVIEWW))
        {
            SetTheme(control, L"DarkMode_Explorer", nullptr);
            ListView_SetBkColor(control, Look(kPanel));
            ListView_SetTextBkColor(control, Look(kPanel));
            ListView_SetTextColor(control, kText);
            if (HWND header = ListView_GetHeader(control))
                SetTheme(header, L"DarkMode_ItemsView", nullptr);
        }
        else if (!_wcsicmp(cls, PROGRESS_CLASSW))
        {
            SetTheme(control, L"", L"");   // the classic bar takes our colours
            SendMessageW(control, PBM_SETBARCOLOR, 0, LPARAM(Look(kLava)));
            SendMessageW(control, PBM_SETBKCOLOR, 0, LPARAM(Look(kPanel)));
        }
        else if (!_wcsicmp(cls, L"Edit") || !_wcsicmp(cls, L"ScrollBar"))
            SetTheme(control, L"DarkMode_Explorer", nullptr);
    }

    // WM_CTLCOLOR*: light text on the stone behind the control.
    inline bool CtlColor(UINT msg, WPARAM wp, LPARAM lp, LRESULT& out)
    {
        if (msg != WM_CTLCOLORSTATIC && msg != WM_CTLCOLORBTN && msg != WM_CTLCOLOREDIT && msg != WM_CTLCOLORLISTBOX)
            return false;
        HDC dc = HDC(wp);
        HWND control = HWND(lp);
        COLORREF back = msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLOREDIT ? kPanel : BackOf(control);
        COLORREF text = !IsWindowEnabled(control)      ? kDisabled
                        : GetPropW(control, L"frAccent") ? kLava
                        : GetPropW(control, L"frDim")    ? kDim
                                                         : kText;
        SetTextColor(dc, Look(text));
        SetBkColor(dc, Look(back));
        SetBkMode(dc, OPAQUE);
        out = LRESULT(Brush(back));
        return true;
    }

    inline void FillGradient(HDC dc, const RECT& r, COLORREF top, COLORREF bottom)
    {
        int h = std::max<int>(1, r.bottom - r.top);
        for (int y = 0; y < h; y++)
        {
            RECT line{ r.left, r.top + y, r.right, r.top + y + 1 };
            FillRect(dc, &line, Brush(Mix(top, bottom, double(y) / std::max(1, h - 1))));
        }
    }

    inline void Frame(HDC dc, const RECT& r, COLORREF c)
    {
        HBRUSH b = Brush(c);
        FrameRect(dc, &r, b);
    }

    inline HFONT BoldOf(HFONT font)
    {
        static HFONT base = nullptr, bold = nullptr;
        if (font != base)
        {
            if (bold)
                DeleteObject(bold);
            LOGFONTW lf{};
            GetObjectW(font, sizeof(lf), &lf);
            lf.lfWeight = FW_BOLD;
            bold = CreateFontIndirectW(&lf);
            base = font;
        }
        return bold;
    }

    inline void DrawPushButton(const NMCUSTOMDRAW& cd, HWND button)
    {
        HDC dc = cd.hdc;
        RECT r = cd.rc;
        bool hot = cd.uItemState & CDIS_HOT, down = cd.uItemState & CDIS_SELECTED,
             focus = cd.uItemState & CDIS_FOCUS, disabled = cd.uItemState & CDIS_DISABLED;
        bool primary = GetPropW(button, L"frPrimary") != nullptr;
        FillRect(dc, &r, Brush(BackOf(button)));
        // Flat, with a cut corner, as in the F1 menu.
        {
            const COLORREF back = BackOf(button), line = disabled ? kEdge : primary ? RGB(196, 18, 58) : kLava;
            const double fill = disabled ? 0.10 : down ? 0.75 : primary ? (hot || focus ? 0.9 : 0.6) : hot || focus ? 0.5 : 0.14;
            const int cut = std::max(4, int(r.bottom - r.top) / 4), x = r.right - 1, y = r.bottom - 1;
            const POINT p[5] = { { r.left, r.top }, { x - cut, r.top }, { x, r.top + cut }, { x, y }, { r.left, y } };
            HPEN pen = CreatePen(PS_SOLID, 1, Look(Mix(back, line, hot || focus ? 1.0 : 0.6)));
            HGDIOBJ oldPen = SelectObject(dc, pen), oldBrush = SelectObject(dc, Brush(Mix(back, line, fill)));
            Polygon(dc, p, 5);
            SelectObject(dc, oldPen);
            SelectObject(dc, oldBrush);
            DeleteObject(pen);
        }
        wchar_t text[128] = {};
        GetWindowTextW(button, text, 128);
        HFONT font = HFONT(SendMessageW(button, WM_GETFONT, 0, 0));
        HGDIOBJ old = SelectObject(dc, primary ? BoldOf(font) : font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? kDisabled : primary ? kOnPrimary : kText);
        RECT t = r;
        if (down)
            OffsetRect(&t, 0, 1);
        DrawTextW(dc, text, -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
        SelectObject(dc, old);
    }

    inline void DrawCheckBox(const NMCUSTOMDRAW& cd, HWND button, bool radio = false)
    {
        HDC dc = cd.hdc;
        RECT r = cd.rc;
        bool hot = cd.uItemState & CDIS_HOT, focus = cd.uItemState & CDIS_FOCUS,
             disabled = cd.uItemState & CDIS_DISABLED;
        bool checked = SendMessageW(button, BM_GETCHECK, 0, 0) == BST_CHECKED;
        COLORREF back = BackOf(button);
        FillRect(dc, &r, Brush(back));
        int h = r.bottom - r.top;
        int box = std::max(12, std::min(h - 4, int(h * 0.7)));
        RECT b{ r.left + 1, r.top + (h - box) / 2, r.left + 1 + box, r.top + (h - box) / 2 + box };
        if (radio)
        {
            HPEN ring = CreatePen(PS_SOLID, 1, Look(disabled ? kEdge : (hot || focus || checked) ? kLava : kEdge));
            HGDIOBJ oldPen = SelectObject(dc, ring), oldBrush = SelectObject(dc, Brush(RGB(18, 20, 21)));
            Ellipse(dc, b.left, b.top, b.right, b.bottom);
            if (checked)
            {
                int in = std::max(3, box / 4);
                SelectObject(dc, Brush(disabled ? kDisabled : kLava));
                SelectObject(dc, GetStockObject(NULL_PEN));
                Ellipse(dc, b.left + in, b.top + in, b.right - in + 1, b.bottom - in + 1);
            }
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(ring);
        }
        else if (checked && !disabled)
            FillGradient(dc, b, kLavaHot, kLava);
        else
            FillRect(dc, &b, Brush(RGB(18, 20, 21)));
        if (!radio)
            Frame(dc, b, disabled ? kEdge : (hot || focus || checked) ? kLava : kEdge);
        if (checked && !radio)
        {
            HPEN pen = CreatePen(PS_SOLID, std::max(2, box / 7), disabled ? kDisabled : kOnLava);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            POINT tick[3] = { { b.left + box * 22 / 100, b.top + box * 52 / 100 },
                              { b.left + box * 42 / 100, b.top + box * 72 / 100 },
                              { b.left + box * 78 / 100, b.top + box * 30 / 100 } };
            Polyline(dc, tick, 3);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        }
        wchar_t text[256] = {};
        GetWindowTextW(button, text, 256);
        HFONT font = HFONT(SendMessageW(button, WM_GETFONT, 0, 0));
        HGDIOBJ old = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? kDisabled : hot ? RGB(255, 255, 255) : kText);
        RECT t{ b.right + box / 2, r.top, r.right, r.bottom };
        DrawTextW(dc, text, -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_HIDEPREFIX);
        SelectObject(dc, old);
    }

    inline LRESULT DrawSlider(NMCUSTOMDRAW& cd)
    {
        HWND slider = cd.hdr.hwndFrom;
        if (cd.dwDrawStage == CDDS_PREPAINT)
            return CDRF_NOTIFYITEMDRAW;
        if (cd.dwDrawStage != CDDS_ITEMPREPAINT)
            return CDRF_DODEFAULT;
        HDC dc = cd.hdc;
        bool disabled = !IsWindowEnabled(slider);
        RECT thumb{};
        SendMessageW(slider, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
        if (cd.dwItemSpec == TBCD_CHANNEL)
        {
            RECT c = cd.rc;
            int mid = (c.top + c.bottom) / 2;
            RECT track{ c.left, mid - 2, c.right, mid + 2 };
            FillRect(dc, &track, Brush(kEdge));
            RECT done{ c.left, mid - 2, (thumb.left + thumb.right) / 2, mid + 2 };
            if (!disabled && done.right > done.left)
                FillGradient(dc, done, kLavaHot, kLava);
            return CDRF_SKIPDEFAULT;
        }
        if (cd.dwItemSpec == TBCD_THUMB)
        {
            RECT t = cd.rc;
            bool hot = cd.uItemState & (CDIS_HOT | CDIS_SELECTED);
            int w = t.right - t.left, h = t.bottom - t.top;
            int size = std::min(w, h) - 2;
            int cx = (t.left + t.right) / 2, cy = (t.top + t.bottom) / 2;
            RECT k{ cx - size / 2, cy - size / 2, cx - size / 2 + size, cy - size / 2 + size };
            HBRUSH fill = Brush(disabled ? kEdge : hot ? kLavaHot : kLava);
            HPEN pen = CreatePen(PS_SOLID, 1, Look(disabled ? kEdge : RGB(255, 200, 212)));
            HGDIOBJ oldBrush = SelectObject(dc, fill), oldPen = SelectObject(dc, pen);
            Ellipse(dc, k.left, k.top, k.right, k.bottom);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            return CDRF_SKIPDEFAULT;
        }
        return CDRF_SKIPDEFAULT;   // no tick marks
    }

    // WM_NOTIFY: buttons, checkboxes and sliders drawn in the theme.
    inline bool Notify(LPARAM lp, LRESULT& out)
    {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (!hdr || hdr->code != NM_CUSTOMDRAW)
            return false;
        wchar_t cls[64] = {};
        GetClassNameW(hdr->hwndFrom, cls, 64);
        auto& cd = *reinterpret_cast<NMCUSTOMDRAW*>(lp);
        if (!_wcsicmp(cls, TRACKBAR_CLASSW))
        {
            out = DrawSlider(cd);
            return true;
        }
        if (_wcsicmp(cls, L"Button"))
            return false;
        if (cd.dwDrawStage != CDDS_PREPAINT)
        {
            out = CDRF_DODEFAULT;
            return true;
        }
        LONG type = GetWindowLongW(hdr->hwndFrom, GWL_STYLE) & BS_TYPEMASK;
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON)
            DrawPushButton(cd, hdr->hwndFrom);
        else if (type == BS_CHECKBOX || type == BS_AUTOCHECKBOX)
            DrawCheckBox(cd, hdr->hwndFrom);
        else if (type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON)
            DrawCheckBox(cd, hdr->hwndFrom, true);
        else
            return false;
        out = CDRF_SKIPDEFAULT;
        return true;
    }

    // The window's client area as a PNG (PrintWindow, then WIC).
    inline bool SaveSnapshot(HWND hwnd, const wchar_t* file)
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC screen = GetDC(hwnd);
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mem, bmp);
        bool ok = PrintWindow(hwnd, mem, 1 | 2);   // PW_CLIENTONLY | PW_RENDERFULLCONTENT
        GdiFlush();
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(hwnd, screen);
        if (ok && bits)
            for (int i = 0; i < w * h; i++)
                static_cast<uint8_t*>(bits)[i * 4 + 3] = 255;
        IWICImagingFactory* wic = nullptr;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* encoder = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        ok = ok && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
             SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(file, GENERIC_WRITE)) &&
             SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
             SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
             SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
             SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
             SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, static_cast<BYTE*>(bits))) && SUCCEEDED(frame->Commit()) &&
             SUCCEEDED(encoder->Commit());
        for (IUnknown* u : std::initializer_list<IUnknown*>{ frame, encoder, stream, wic })
            if (u)
                u->Release();
        DeleteObject(bmp);
        return ok;
    }

}
