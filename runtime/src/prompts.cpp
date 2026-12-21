// PlayStation button prompts.
//
// Every button icon the game shows - menus, HUD, tutorials - is one of a set of
// small DDS textures in global.lu (button_A_b.dds, button_3.dds, button_a.dds,
// ...), created through the HUD's image creator (A2MImageCreator, slot 1 =
// sub_82BA0318), which reads each one from the archive with a memory stream and
// the DDS loader sub_82B9AC80(stream). The Xbox disc has no PlayStation art
// (the movies' consoleType / the scripts' GetCurrentPlateform only change key
// handling, TRC messages and rendering paths), so the art is redrawn: as the
// loader is about to read one of the button textures, its pixels in the
// archive are replaced by the PlayStation version (prompt_art.h) - same shape,
// tint and size, a cross / circle / square / triangle or L1 / R1 / L2 / R2.
// Each texture is only redrawn the first time it is read: the game then
// converts it to the GPU's layout in place, so the choice is made at startup.
//
// The stream (sub_82B9C1A8): +16 the archive entry { +0 name, +8 data, +12 size }.
//
// Setting button_prompts: 0 = automatic (keyboard / mouse art with no
// controller connected as the images load, PlayStation art with a PlayStation
// controller, Xbox otherwise), 1 = Xbox, 2 = PlayStation, 3 = keyboard / mouse
// (each button shows the key or mouse button it is bound to).
#include "game.h"
#include "input.h"
#include "keybinds.h"
#include "log.h"
#include "memory.h"
#include "options.h"
#include "ppc_context.h"
#include "prompt_art.h"
#include "prompt_art_ps.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace
{
    enum class Art { Xbox, PlayStation, Keyboard };

    // Decided as each texture loads; Lost Planet 2 loads them again when it changes (OnFrame).
    Art WantedArt()
    {
        switch (dwg3::options::ButtonPrompts())
        {
        case 1: return Art::Xbox;
        case 2: return Art::PlayStation;
        case 3: return Art::Keyboard;
        default:
        {
            bool any = false;
            for (auto& name : dwg3::ConnectedControllers())
                any |= !name.empty();
            if (!any)
                return Art::Keyboard;
            return dwg3::PlayStationControllerConnected() ? Art::PlayStation : Art::Xbox;
        }
        }
    }

    // The first key bound to a keybinds action ("" if none).
    std::string FirstKey(const char* action)
    {
        for (int i = 0; i < dwg3::keybinds::kActionCount; i++)
        {
            if (std::strcmp(action, dwg3::keybinds::kActions[i].id))
                continue;
            std::string keys = dwg3::options::KeyBinding(i);
            std::string first = keys.substr(0, keys.find(','));
            size_t a = first.find_first_not_of(" \t"), z = first.find_last_not_of(" \t");
            first = a == std::string::npos ? std::string() : first.substr(a, z - a + 1);
            return first == "NONE" ? std::string() : first;
        }
        return {};
    }

    // What a pad button is bound to on the keyboard / mouse: a mouse button
    // (with mouse aim on) first, otherwise the first key. False if neither.
    bool KeyboardLabel(dwg3::prompt_art::Symbol sym, dwg3::prompt_art::Label& label)
    {
        using dwg3::prompt_art::Symbol;
        const char* pad = nullptr;
        switch (sym)
        {
        case Symbol::Cross: pad = "A"; break;
        case Symbol::Circle: pad = "B"; break;
        case Symbol::Square: pad = "X"; break;
        case Symbol::Triangle: pad = "Y"; break;
        case Symbol::L1: pad = "LB"; break;
        case Symbol::R1: pad = "RB"; break;
        case Symbol::L2: pad = "LT"; break;
        case Symbol::R2: pad = "RT"; break;
        case Symbol::Start: pad = "START"; break;
        case Symbol::Back: pad = "BACK"; break;
        case Symbol::LPress: pad = "LTHUMB"; break;
        case Symbol::RPress: pad = "RTHUMB"; break;
        case Symbol::Up: pad = "DPAD_UP"; break;
        case Symbol::Down: pad = "DPAD_DOWN"; break;
        case Symbol::Left: pad = "DPAD_LEFT"; break;
        case Symbol::Right: pad = "DPAD_RIGHT"; break;
        case Symbol::LStick:   // moving: the movement keys
            label.kind = dwg3::prompt_art::Label::Kind::Text;
            label.text = dwg3::prompt_art::ShortKeyName(FirstKey("move_up")) + dwg3::prompt_art::ShortKeyName(FirstKey("move_left")) +
                         dwg3::prompt_art::ShortKeyName(FirstKey("move_down")) + dwg3::prompt_art::ShortKeyName(FirstKey("move_right"));
            if (label.text.size() > 4)
                label.text = "MOVE";
            return true;
        case Symbol::RStick:   // looking: the mouse
            if (!dwg3::options::MouseAim())
                return false;
            label.kind = dwg3::prompt_art::Label::Kind::Mouse;
            label.mouseButton = -1;
            return true;
        default: return false;
        }
        if (dwg3::options::MouseAim())
            for (int b = 0; b < 5; b++)
                if (dwg3::options::MouseBinding(b) == (std::strncmp(pad, "DPAD_", 5) == 0 ? pad + 5 : pad))
                {
                    if (b < 3)
                    {
                        label.kind = dwg3::prompt_art::Label::Kind::Mouse;
                        label.mouseButton = b;
                    }
                    else
                    {
                        label.kind = dwg3::prompt_art::Label::Kind::Text;
                        label.text = b == 3 ? "M4" : "M5";
                    }
                    return true;
                }
        std::string id = pad;
        for (auto& c : id)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        std::string first = FirstKey(id.c_str());
        if (first.empty())
            return false;
        label.kind = dwg3::prompt_art::Label::Kind::Text;
        label.text = dwg3::prompt_art::ShortKeyName(first);
        return true;
    }

    std::mutex s_lock;
    std::unordered_map<uint32_t, uint64_t> s_seen;   // data address -> hash of its DDS header
    int s_logged = 0, s_redrawn = 0;

    uint64_t Hash(const uint8_t* p, size_t n)
    {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; i++)
            h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }

    bool Valid(uint32_t a) { return a >= 0x10000 && a < 0xFFFF0000u; }

    void Redraw(uint8_t* base, uint32_t stream)
    {
        uint32_t entry = PPC_LOAD_U32(stream + 16);
        if (!Valid(entry))
            return;
        uint32_t namePtr = PPC_LOAD_U32(entry + 0), data = PPC_LOAD_U32(entry + 8), size = PPC_LOAD_U32(entry + 12);
        if (!Valid(namePtr) || !Valid(data) || size < 128 || size > (1u << 20) || data + size < data)
            return;
        std::string name(reinterpret_cast<const char*>(base + namePtr), strnlen(reinterpret_cast<const char*>(base + namePtr), 128));
        bool orb, flatten;
        bool button = dwg3::prompt_art::ForName(name, orb, flatten) != dwg3::prompt_art::Symbol::None;

        std::lock_guard lock(s_lock);
        // DWG3_TEXTURE_LIST=1: every image this loader reads, once each, to
        // textures.txt (finding prompt images that aren't redrawn yet).
        {
            static std::unordered_map<std::string, int> s_names;
            static FILE* s_list = (std::getenv("DWG3_TEXTURE_LIST") || std::getenv("DWG3_DUMP_HUD_IMAGES"))
                                      ? std::fopen("textures.txt", "w")
                                      : nullptr;
            if (s_list && s_names.size() < 20000 && s_names.emplace(name, 1).second)
            {
                // DWG3_DUMP_HUD_IMAGES=<folder>: also the DDS files themselves.
                static const char* s_dump = std::getenv("DWG3_DUMP_HUD_IMAGES");
                if (s_dump && *s_dump)
                    if (FILE* f = std::fopen((std::string(s_dump) + "/" + name).c_str(), "wb"))
                    {
                        std::fwrite(base + data, 1, size, f);
                        std::fclose(f);
                    }
                std::fprintf(s_list, "%s\t%u bytes%s\n", name.c_str(), size, button ? "\tbutton" : "");
                std::fflush(s_list);
            }
        }
        if (s_logged < 6 || (button && s_logged < 12))
        {
            s_logged++;
            dwg3::Log("Prompts: image \"%s\" (%u bytes at %08X)%s", name.c_str(), size, data, button ? " - a button" : "");
        }
        if (!button)
            return;
        // Only the first time a texture is read: after that the game has
        // converted its pixels to the GPU's layout in place (redrawing those
        // gave garbage when the setting changed mid-game).
        uint8_t* dds = base + data;
        auto it = s_seen.find(data);
        if (it != s_seen.end() && it->second == Hash(dds, 128))
            return;
        Art art = WantedArt();
        dwg3::prompt_art::Label label;
        bool orbUnused, flattenUnused;
        dwg3::prompt_art::Symbol sym = dwg3::prompt_art::ForName(name, orbUnused, flattenUnused);
        if (art == Art::Keyboard && !KeyboardLabel(sym, label))
            art = Art::Xbox;   // not bound to anything: keep the pad button
        if (art == Art::PlayStation && sym > dwg3::prompt_art::Symbol::R2)
            art = Art::Xbox;   // start, stick and d-pad icons have no PlayStation version
        if (art == Art::Xbox)
        {
            s_seen[data] = Hash(dds, 128);
            return;
        }
        if (data >= 0xA0000000u)
            dwg3::PrepareHostWrite(data, size);
        if (!dwg3::prompt_art::RedrawDds(name, dds, size, art == Art::Keyboard ? &label : nullptr))
        {
            dwg3::Log("Prompts: \"%s\" isn't in a format the button art handles", name.c_str());
            return;
        }
        s_seen[data] = Hash(dds, 128);
        if (++s_redrawn <= 3 || s_redrawn % 20 == 0)
            dwg3::Log("Prompts: \"%s\" redrawn with %s art (%d so far)", name.c_str(),
                     art == Art::Keyboard ? "keyboard / mouse" : "PlayStation", s_redrawn);
    }
}

// ---- In-world prompts ----
// The button over an enemy to finish (and on usable objects) is a texture in the
// level's data, not the HUD's: an opaque 64x64 DXT1 disc in the button's colour
// (prompt_art::FindWorldOrb). The GPU emulation shows the runtime each small
// texture a draw reads, before it loads it (Xenia's FrCheckTextures); the disc
// is redrawn there, in guest memory (tiled, 8-in-16 byte order).
namespace
{
    // texture_address::Tiled2D: byte offset of block (x, y), pitch in blocks.
    uint32_t Tiled2D(uint32_t x, uint32_t y, uint32_t pitch, unsigned bpbLog2)
    {
        uint32_t outer = ((y >> 5) * (pitch >> 5) + (x >> 5)) << 6;
        uint32_t inner = (((y >> 1) & 7) << 3) | (x & 7);
        uint32_t oib = (outer | inner) << bpbLog2;
        uint32_t bank = (y >> 4) & 1, pipe = ((x >> 3) & 3) ^ (((y >> 3) & 1) << 1);
        return ((y & 1) << 4) | (pipe << 6) | (bank << 11) | (oib & 15) | (((oib >> 4) & 1) << 5) |
               (((oib >> 5) & 7) << 8) | (oib >> 8 << 12);
    }

    std::mutex s_worldLock;
    int s_worldRedrawn = 0;
}

namespace dwg3::renderer
{
    bool DecodePng(const std::vector<uint8_t>& png, int& w, int& h, std::vector<uint8_t>& rgba);   // xenia_bridge.cpp
}
namespace dwg3::os
{
    std::string ExeDir();
}
namespace dwg3::prompts
{
    // HD replacements for small DXT textures (the button icons): the base level
    // untiled and byte-swapped into blocks, hashed as the UI texture dump names
    // it (DWG3_DUMP_UI_TEXTURES), and looked up as hd_textures/<set>/<HASH>.png
    // next to the exe, where <set> follows the button prompt option. The PNG is
    // the texture at 2-8x its size; the renderer creates the host texture at
    // that size. overlay_<HASH>.png instead is drawn over the guest texture
    // (enlarged): where its alpha is not 0 it replaces the texel (alpha 1 means
    // a cleared texel) - the font page, whose letters stay the game's own.
    namespace
    {
        bool LinearBlocks(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch,
                          const uint8_t* data, std::vector<uint8_t>& lin, uint64_t& hash)
        {
            if (data && tiled && format == 6 && w <= 128 && h <= 64)   // k_8_8_8_8: bytes B G R A
            {
                uint32_t pitchTexels = (w + 31) & ~31u;
                lin.resize(size_t(w) * h * 4);
                for (uint32_t y = 0; y < h; y++)
                    for (uint32_t x = 0; x < w; x++)
                    {
                        const uint8_t* s = data + Tiled2D(x, y, pitchTexels, 2);
                        uint8_t* d = &lin[(size_t(y) * w + x) * 4];
                        for (uint32_t i = 0; i < 4; i++)
                            d[i] = s[endian == 2 ? 3 - i : endian == 1 ? i ^ 1 : i];
                    }
                hash = 0xcbf29ce484222325ull;
                for (uint8_t b : lin)
                    hash = (hash ^ b) * 0x100000001b3ull;
                return true;
            }
            if (!data || !tiled || w > 1024 || h > 1024 || w % 4 || h % 4 || (format != 18 && format != 20))
                return false;
            unsigned bpbLog2 = format == 18 ? 3 : 4;
            uint32_t bs = 1u << bpbLog2, bw = w / 4, bh = h / 4;
            lin.resize(size_t(bw) * bh * bs);
            for (uint32_t y = 0; y < bh; y++)
                for (uint32_t x = 0; x < bw; x++)
                {
                    const uint8_t* s = data + Tiled2D(x, y, pitch, bpbLog2);
                    uint8_t* d = &lin[(y * bw + x) * bs];
                    for (uint32_t i = 0; i < bs; i += 2)
                    {
                        d[i] = endian == 1 ? s[i + 1] : s[i];
                        d[i + 1] = endian == 1 ? s[i] : s[i + 1];
                    }
                }
            hash = 0xcbf29ce484222325ull;
            for (uint8_t b : lin)
                hash = (hash ^ b) * 0x100000001b3ull;
            return true;
        }

        struct HdImage
        {
            int w = 0, h = 0;
            bool overlay = false;   // overlay_<HASH>.png: drawn over the guest texture
            std::vector<uint8_t> rgba;
        };
        std::mutex s_hdLock;
        std::unordered_map<std::string, std::unordered_map<uint64_t, HdImage>> s_hdSets;

        const char* HdSetName()
        {
            switch (WantedArt())
            {
            case Art::PlayStation: return "playstation";
            case Art::Keyboard: return "keyboard";
            default: return "xbox";
            }
        }

        HdImage ReadPng(const std::filesystem::path& path)
        {
            HdImage img;
            std::ifstream f(path, std::ios::binary);
            std::vector<uint8_t> png((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (!dwg3::renderer::DecodePng(png, img.w, img.h, img.rgba))
                img = {};
            return img;
        }

        void Resize(HdImage& img, int w, int h)   // bilinear, alpha-weighted
        {
            std::vector<uint8_t> out(size_t(w) * h * 4);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    float fx = (x + 0.5f) * img.w / w - 0.5f, fy = (y + 0.5f) * img.h / h - 0.5f;
                    int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                    float tx = fx - x0, ty = fy - y0, acc[4] = {};
                    for (int j = 0; j < 2; j++)
                        for (int i = 0; i < 2; i++)
                        {
                            int sx = std::clamp(x0 + i, 0, img.w - 1), sy = std::clamp(y0 + j, 0, img.h - 1);
                            const uint8_t* p = &img.rgba[(size_t(sy) * img.w + sx) * 4];
                            float a = p[3] * (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                            acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += a;
                        }
                    uint8_t* d = &out[(size_t(y) * w + x) * 4];
                    for (int c = 0; c < 3; c++)
                        d[c] = acc[3] > 0 ? uint8_t(std::min(255.f, acc[c] / acc[3] + 0.5f)) : 0;
                    d[3] = uint8_t(std::min(255.f, acc[3] + 0.5f));
                }
            img.w = w;
            img.h = h;
            img.rgba = std::move(out);
        }

        // `pic` drawn into (x, y, w, h) of `dst`, keeping its shape, centred
        // (4x4 samples a pixel, alpha-weighted).
        void DrawFitted(HdImage& dst, const HdImage& pic, int x, int y, int w, int h, bool overlay)
        {
            if (pic.w <= 0 || pic.h <= 0)
                return;
            float sc = std::min(float(w) / pic.w, float(h) / pic.h);
            int dw = std::max(1, int(pic.w * sc + 0.5f)), dh = std::max(1, int(pic.h * sc + 0.5f));
            int ox = x + (w - dw) / 2, oy = y + (h - dh) / 2;
            for (int py = 0; py < dh; py++)
                for (int px = 0; px < dw; px++)
                {
                    int tx = ox + px, ty = oy + py;
                    if (tx < 0 || ty < 0 || tx >= dst.w || ty >= dst.h)
                        continue;
                    float acc[4] = {};
                    for (int sy = 0; sy < 4; sy++)
                        for (int sx = 0; sx < 4; sx++)
                        {
                            int u = std::min(pic.w - 1, int((px + (sx + 0.5f) / 4) / sc));
                            int v = std::min(pic.h - 1, int((py + (sy + 0.5f) / 4) / sc));
                            const uint8_t* p = &pic.rgba[(size_t(v) * pic.w + u) * 4];
                            float a = p[3];
                            acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += a;
                        }
                    uint8_t* d = &dst.rgba[(size_t(ty) * dst.w + tx) * 4];
                    uint8_t alpha = uint8_t(std::min(255.f, acc[3] / 16 + 0.5f));
                    if (!alpha)
                        continue;
                    for (int c = 0; c < 3; c++)
                        d[c] = uint8_t(std::min(255.f, acc[c] / acc[3] + 0.5f));
                    d[3] = overlay && alpha == 1 ? 2 : alpha;   // overlay: alpha 1 means cleared
                }
        }

#if GAME_LP2
        bool IconSize(uint32_t w, uint32_t h)   // Icon_360 and sq_btn_360
        {
            return (w == 64 && (h == 64 || h == 32)) || (w == 128 && h == 64) || (w == 32 && (h == 32 || h == 64));
        }

        // A texture one of the sets replaces (they have the same names): it gets its
        // large host texture whichever set is in use, so another can be chosen later.
        bool InASet(uint64_t hash)
        {
            static const std::unordered_set<uint64_t> s_hashes = [] {
                std::unordered_set<uint64_t> all;
                std::error_code ec;
                for (auto& e : std::filesystem::directory_iterator(
                         std::filesystem::path(dwg3::os::ExeDir()) / "hd_textures" / "playstation", ec))
                {
                    std::string stem = e.path().stem().string();
                    if (stem.size() >= 16)
                        all.insert(std::strtoull(stem.substr(stem.size() - 16).c_str(), nullptr, 16));
                }
                return all;
            }();
            return s_hashes.count(hash) != 0;
        }

        // The game's DXT5 interface textures ("_HQ") hold brightness in alpha, how
        // opaque a texel is in green, and the tint (Cr, Cb around 123) in red and
        // blue; its shader puts the colour together.
        void ToHq(uint8_t* d)
        {
            float r = d[0], g = d[1], b = d[2], luma = 0.299f * r + 0.587f * g + 0.114f * b;
            uint8_t opaque = d[3];
            auto byte = [](float v) { return uint8_t(std::clamp(v + 0.5f, 0.f, 255.f)); };
            d[0] = byte(123 + (r - luma) / 1.402f);
            d[1] = opaque;
            d[2] = byte(123 + (b - luma) / 1.772f);
            d[3] = byte(luma);
        }
#endif

        // What a pad button (A ... BACK) is bound to: mouse_<n> (with mouse aim
        // on), key_<NAME>, or pad_<PAD> when nothing is.
        std::string KeyboardPicture(const std::string& pad)
        {
            if (!pad.empty() && pad[0] == '@')   // a fixed picture (the D-pad's disc)
                return pad.substr(1);
            if (pad == "LOOK")   // the right stick: the mouse turns the camera
                return dwg3::options::MouseAim() ? "mouse_move" : "pad_LOOK";
            const bool nav = pad.compare(0, 4, "NAV_") == 0;   // all four directions: only keys
            std::string id = nav ? "dpad_" + pad.substr(4) : pad;
            for (auto& c : id)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            std::string key = FirstKey(id.c_str());
            std::string mousePad = pad.compare(0, 5, "DPAD_") == 0 ? pad.substr(5) : pad;
            if (dwg3::options::MouseAim() && !nav)
                for (int b = 0; b < 5; b++)   // (not every mouse has side buttons: the key first, then)
                    if (dwg3::options::MouseBinding(b) == mousePad && (b < 3 || key.empty()))
                        return "mouse_" + std::to_string(b);
            return key.empty() ? "pad_" + pad : "key_" + key;
        }

        // The keyboard set: hd_textures/keyboard/layout.txt says where each pad
        // button sits in each texture; the bound key's picture is drawn there.
        std::string KeyboardSignature()
        {
            std::string sig = std::to_string(dwg3::options::KeyBindingsVersion()) + (dwg3::options::MouseAim() ? "m" : "-");
            for (int b = 0; b < 5; b++)
                sig += "," + dwg3::options::MouseBinding(b);
            return sig;
        }

        void BuildKeyboardSet(std::unordered_map<uint64_t, HdImage>& set)
        {
            std::filesystem::path dir = std::filesystem::path(dwg3::os::ExeDir()) / "hd_textures" / "keyboard";
            std::ifstream layout(dir / "layout.txt");
            std::unordered_map<std::string, HdImage> pics;
            HdImage* cur = nullptr;
            int margin = 0, outW = 0, outH = 0;
            std::string line;
            // "icon HASH w h 0 outW outH": drawn at w x h, the shape it has on screen,
            // then squeezed into the texture's own shape.
            auto finish = [&] {
                if (cur && outW && (outW != cur->w || outH != cur->h))
                    Resize(*cur, outW, outH);
                outW = outH = 0;
            };
            while (std::getline(layout, line))
            {
                char kind[16] = {}, name[64] = {};
                int x = 0, y = 0, w = 0, h = 0, wide = 100;
                if (std::sscanf(line.c_str(), "%15s", kind) != 1 || kind[0] == '#')
                    continue;
                if (!std::strcmp(kind, "picture"))
                {
                    finish();
                    cur = nullptr;
                    if (std::sscanf(line.c_str(), "%15s %63s", kind, name) == 2)
                        if (HdImage whole = ReadPng(dir / (std::string("picture_") + name + ".png")); whole.w)
                            set[std::strtoull(name, nullptr, 16)] = std::move(whole);
                    continue;
                }
                if (!std::strcmp(kind, "icon") || !std::strcmp(kind, "overlay"))
                {
                    finish();
                    margin = 0;
                    if (std::sscanf(line.c_str(), "%15s %63s %d %d %d %d %d", kind, name, &w, &h, &margin, &outW, &outH) < 4 ||
                        w <= 0 || h <= 0 || w > 4096 || h > 4096 || outW < 0 || outH < 0 || outW > 4096 || outH > 4096)
                    {
                        cur = nullptr;
                        continue;
                    }
                    cur = &set[std::strtoull(name, nullptr, 16)];
                    cur->w = w;
                    cur->h = h;
                    cur->overlay = kind[0] == 'o';
                    cur->rgba.assign(size_t(w) * h * 4, 0);
                }
                else if (!std::strcmp(kind, "clear") && cur && cur->overlay &&
                         std::sscanf(line.c_str(), "%15s %d %d %d %d", kind, &x, &y, &w, &h) == 5)
                {
                    for (int ty = std::max(0, y); ty < std::min(cur->h, y + h); ty++)
                        for (int tx = std::max(0, x); tx < std::min(cur->w, x + w); tx++)
                            cur->rgba[(size_t(ty) * cur->w + tx) * 4 + 3] = 1;
                }
                else if (!std::strcmp(kind, "rect") && cur &&
                         std::sscanf(line.c_str(), "%15s %63s %d %d %d %d %d", kind, name, &x, &y, &w, &h, &wide) >= 6)
                {
                    const bool over = name[0] == '=';   // drawn over what is there
                    if (over)
                        std::memmove(name, name + 1, std::strlen(name));
                    if (cur->overlay && name[0] != '@' && !over)   // clear the game's glyph there
                        for (int ty = std::max(0, y - margin); ty < std::min(cur->h, y + h + margin); ty++)
                            for (int tx = std::max(0, x - margin); tx < std::min(cur->w, x + w + margin); tx++)
                                cur->rgba[(size_t(ty) * cur->w + tx) * 4 + 3] = 1;
                    std::string pic = KeyboardPicture(name);
                    if (!pics.count(pic))
                        pics[pic] = ReadPng(dir / (pic + ".png"));
                    if (pics[pic].w == 0)
                        pic = std::string("pad_") + name, pics[pic] = ReadPng(dir / (pic + ".png"));
                    if (wide > 100 && wide <= 400)   // in a texture the game squeezes
                    {
                        HdImage stretched = pics[pic];
                        Resize(stretched, stretched.w * wide / 100, stretched.h);
                        DrawFitted(*cur, stretched, x, y, w, h, cur->overlay);
                    }
                    else
                        DrawFitted(*cur, pics[pic], x, y, w, h, cur->overlay);
                }
            }
            finish();
        }

        // The set's images, read once (all PNGs in the folder).
        std::unordered_map<uint64_t, HdImage>& HdSet(const char* name)
        {
            static std::string s_keyboardSig;
            bool keyboard = !std::strcmp(name, "keyboard");
            if (keyboard && s_keyboardSig != KeyboardSignature())
            {
                s_keyboardSig = KeyboardSignature();
                s_hdSets.erase(name);
            }
            auto it = s_hdSets.find(name);
            if (it != s_hdSets.end())
                return it->second;
            auto& set = s_hdSets[name];
            if (keyboard)
            {
                BuildKeyboardSet(set);
                dwg3::Log("[hd] keyboard: %zu textures", set.size());
                return set;
            }
            std::error_code ec;
            std::filesystem::path dir = std::filesystem::path(dwg3::os::ExeDir()) / "hd_textures" / name;
            for (auto& e : std::filesystem::directory_iterator(dir, ec))
            {
                std::string stem = e.path().stem().string();
                if (e.path().extension() != ".png" || stem.size() < 16)
                    continue;
                uint64_t hash = std::strtoull(stem.substr(stem.size() - 16).c_str(), nullptr, 16);
                std::ifstream f(e.path(), std::ios::binary);
                std::vector<uint8_t> png((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                HdImage img;
                img.overlay = stem.rfind("overlay_", 0) == 0;
                if (hash && dwg3::renderer::DecodePng(png, img.w, img.h, img.rgba))
                    set[hash] = std::move(img);
            }
            dwg3::Log("[hd] %s: %zu textures", name, set.size());
            return set;
        }
    }

    bool ReplaceTexture(uint32_t format, uint32_t w, uint32_t h, bool tiled, uint32_t endian, uint32_t pitch,
                        const uint8_t* data, uint32_t& scale, std::vector<uint8_t>* rgba)
    {
#if GAME_JWSH || GAME_LP2
        static const bool s_off = std::getenv("DWG3_NO_HD_TEXTURES") != nullptr;
        if (s_off)
            return false;
        std::vector<uint8_t> lin;
        uint64_t hash;
        if (!LinearBlocks(format, w, h, tiled, endian, pitch, data, lin, hash))
            return false;
        std::lock_guard lock(s_hdLock);
        // This set's image, else the Xbox one.
        const HdImage* img = nullptr;
        for (const char* name : { HdSetName(), "xbox" })
        {
            auto& set = HdSet(name);
            auto it = set.find(hash);
            if (it != set.end())
            {
                img = &it->second;
                break;
            }
        }
        if (img && (img->w % w || img->h % h || img->w / w != img->h / h || img->w / w < 2 || img->w / w > 8))
            img = nullptr;
        if (!rgba)
        {
#if GAME_LP2
            // The icons' sizes always get a large host texture, whatever is in them
            // now: the game reuses the memory, and an icon may be loaded there later.
            if (!img && ((format == 6 && IconSize(w, h)) || InASet(hash)))
            {
                scale = w >= 512 ? 2 : 4;   // (the title menu's controller picture: 2)
                return true;
            }
#endif
            if (!img)
                return false;
            scale = uint32_t(img->w) / w;
            return true;
        }
        if (img && uint32_t(img->w) == w * scale && !img->overlay)
        {
            rgba->assign(img->rgba.begin(), img->rgba.end());
            if (format == 6)   // the fetch swizzle expects the guest's order, B G R A
                for (size_t i = 0; i + 3 < rgba->size(); i += 4)
                    std::swap((*rgba)[i], (*rgba)[i + 2]);
#if GAME_LP2
            if (format == 20)
                for (size_t i = 0; i + 3 < rgba->size(); i += 4)
                    ToHq(&(*rgba)[i]);
#endif
            return true;
        }
        if (!(img && uint32_t(img->w) == w * scale))
            img = nullptr;
        // The enlarged picture depends only on what's there now: keep it. The game
        // animates some of these (a 64x64 icon cycling through a dozen frames), and
        // enlarging every frame again cost the GPU thread a third of its time.
        static std::unordered_map<uint64_t, std::vector<uint8_t>> s_enlarged;
        static size_t s_enlargedBytes = 0;
        const uint64_t key = hash ^ (uint64_t(format) << 56) ^ (uint64_t(scale) << 48) ^
                             (uint64_t(w) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(h) << 24);
        if (auto it = s_enlarged.find(key); it != s_enlarged.end())
        {
            *rgba = it->second;
            return true;
        }
        struct Keep
        {
            uint64_t key;
            std::vector<uint8_t>* out;
            ~Keep()
            {
                if (s_enlargedBytes > (64u << 20))
                {
                    s_enlarged.clear();
                    s_enlargedBytes = 0;
                }
                s_enlargedBytes += out->size();
                s_enlarged[key] = *out;
            }
        } keep{ key, rgba };
        // Something else now at this address (or another set's size): the guest
        // texture itself, enlarged (bilinear). With an overlay, drawn over that.
        using namespace dwg3::prompt_art;
        std::vector<Rgba> px(size_t(w) * h);
        if (format == 6)
            for (size_t i = 0; i < px.size(); i++)   // any order: only copied
                px[i] = { lin[i * 4], lin[i * 4 + 1], lin[i * 4 + 2], lin[i * 4 + 3] };
        else if (format == 18)
            DecodeDxt1(lin.data(), int(w), int(h), px.data());
        else
            DecodeDxt5(lin.data(), int(w), int(h), px.data());
#if GAME_LP2
        const bool hq = format == 20;
#else
        const bool hq = false;
#endif
        uint32_t W = w * scale, H = h * scale;
        rgba->resize(size_t(W) * H * 4);
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++)
            {
                uint8_t* d = &(*rgba)[(size_t(y) * W + x) * 4];
                const uint8_t* o = img ? &img->rgba[(size_t(y) * W + x) * 4] : nullptr;
                if (o && o[3] && (!hq || o[3] == 1 || o[3] >= 250))
                {
                    bool cleared = o[3] == 1;
                    d[0] = cleared ? 0 : o[0]; d[1] = cleared ? 0 : o[1];
                    d[2] = cleared ? 0 : o[2]; d[3] = cleared ? 0 : o[3];
#if GAME_LP2
                    if (hq)
                        ToHq(d);
#endif
                    continue;
                }
                float fx = (x + 0.5f) / scale - 0.5f, fy = (y + 0.5f) / scale - 0.5f;
                int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                float tx = fx - x0, ty = fy - y0;
                float acc[4] = {}, acc4 = 0, wsum = 0;
                for (int j = 0; j < 2; j++)
                    for (int i = 0; i < 2; i++)
                    {
                        int sx = std::clamp(x0 + i, 0, int(w) - 1), sy = std::clamp(y0 + j, 0, int(h) - 1);
                        float wt = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                        const Rgba& p = px[size_t(sy) * w + sx];
                        float a = hq ? wt : p.a * wt;   // (alpha is brightness there)
                        if (hq)
                            acc4 += p.a * wt;
                        acc[0] += p.r * a; acc[1] += p.g * a; acc[2] += p.b * a; acc[3] += a;
                        wsum += wt;
                    }
                for (int c = 0; c < 3; c++)
                    d[c] = acc[3] > 0 ? uint8_t(std::min(255.f, acc[c] / acc[3] + 0.5f)) : 0;
                d[3] = uint8_t(std::min(255.f, (hq ? acc4 : acc[3]) / std::max(wsum, 1e-6f) + 0.5f));
#if GAME_LP2
                if (hq && o && o[3])   // the picture's soft edge, over what is there
                {
                    uint8_t e[4] = { o[0], o[1], o[2], 255 };
                    ToHq(e);
                    for (int c = 0; c < 4; c++)
                        d[c] = uint8_t((d[c] * (255 - o[3]) + e[c] * o[3] + 127) / 255);
                }
#endif
            }
        return true;
#else
        return false;
#endif
    }

    void WorldTextureSeen(uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h, bool tiled,
                          uint32_t endian, uint32_t pitch)
    {
#if GAME_JWSH
        // Finding the button icons: DWG3_DUMP_UI_TEXTURES=<folder> writes each
        // small DXT1 / DXT5 texture a draw reads, once, as a .tga named by its
        // address, size and a hash of its blocks.
        static const char* s_dumpDir = std::getenv("DWG3_DUMP_UI_TEXTURES");
        if (s_dumpDir && tiled && w <= 512 && h <= 512 && format == 6)
        {
            // k_8_8_8_8: untile and swap to bytes A R G B (big-endian order).
            uint32_t bw = w;
            std::vector<uint8_t> px(size_t(w) * h * 4);
            for (uint32_t y = 0; y < h; y++)
                for (uint32_t x = 0; x < bw; x++)
                {
                    const uint8_t* src = data + Tiled2D(x, y, pitch, 2);
                    uint8_t b[4] = { src[0], src[1], src[2], src[3] };
                    if (endian == 1) { std::swap(b[0], b[1]); std::swap(b[2], b[3]); }
                    else if (endian == 2) { std::swap(b[0], b[3]); std::swap(b[1], b[2]); }
                    uint8_t* d = &px[(size_t(y) * w + x) * 4];
                    d[0] = b[3]; d[1] = b[2]; d[2] = b[1]; d[3] = b[0];   // tga BGRA from ARGB
                }
            uint64_t hash = 0xcbf29ce484222325ull;
            for (uint8_t v : px)
                hash = (hash ^ v) * 0x100000001b3ull;
            static std::mutex s_dumpLock8;
            static std::unordered_map<uint64_t, bool> s_dumped8;
            std::lock_guard lock(s_dumpLock8);
            if (!s_dumped8[hash])
            {
                s_dumped8[hash] = true;
                char name[512];
                std::snprintf(name, sizeof(name), "%s/%08X_%ux%u_8888_%016llX.tga", s_dumpDir, phys, w, h, (unsigned long long)hash);
                if (FILE* f = std::fopen(name, "wb"))
                {
                    uint8_t hdr[18] = { 0, 0, 2 };
                    hdr[12] = uint8_t(w); hdr[13] = uint8_t(w >> 8);
                    hdr[14] = uint8_t(h); hdr[15] = uint8_t(h >> 8);
                    hdr[16] = 32; hdr[17] = 0x28;
                    std::fwrite(hdr, 1, 18, f);
                    std::fwrite(px.data(), 1, px.size(), f);
                    std::fclose(f);
                }
            }
        }
        if (s_dumpDir && tiled && w <= 512 && h <= 512 && w % 4 == 0 && h % 4 == 0 && (format == 18 || format == 20))
        {
            using namespace dwg3::prompt_art;
            unsigned bpbLog2 = format == 18 ? 3 : 4;
            uint32_t bs = 1u << bpbLog2, bw = w / 4, bh = h / 4;
            std::vector<uint8_t> lin(size_t(bw) * bh * bs);
            for (uint32_t y = 0; y < bh; y++)
                for (uint32_t x = 0; x < bw; x++)
                {
                    const uint8_t* s = data + Tiled2D(x, y, pitch, bpbLog2);
                    uint8_t* d = &lin[(y * bw + x) * bs];
                    for (uint32_t i = 0; i < bs; i += 2)
                    {
                        d[i] = endian == 1 ? s[i + 1] : s[i];
                        d[i + 1] = endian == 1 ? s[i] : s[i + 1];
                    }
                }
            uint64_t hash = 0xcbf29ce484222325ull;
            for (uint8_t b : lin)
                hash = (hash ^ b) * 0x100000001b3ull;
            static std::mutex s_dumpLock;
            static std::unordered_map<uint64_t, bool> s_dumped;
            std::lock_guard lock(s_dumpLock);
            if (!s_dumped[hash])
            {
                s_dumped[hash] = true;
                std::vector<Rgba> px(size_t(w) * h);
                if (format == 18)
                    DecodeDxt1(lin.data(), int(w), int(h), px.data());
                else
                    DecodeDxt5(lin.data(), int(w), int(h), px.data());
                char name[512];
                std::snprintf(name, sizeof(name), "%s/%08X_%ux%u_%s_%016llX.tga", s_dumpDir, phys, w, h,
                              format == 18 ? "dxt1" : "dxt5", (unsigned long long)hash);
                if (FILE* f = std::fopen(name, "wb"))
                {
                    uint8_t hdr[18] = { 0, 0, 2 };
                    hdr[12] = uint8_t(w); hdr[13] = uint8_t(w >> 8);
                    hdr[14] = uint8_t(h); hdr[15] = uint8_t(h >> 8);
                    hdr[16] = 32; hdr[17] = 0x28;   // top-left origin, 8 alpha bits
                    std::fwrite(hdr, 1, 18, f);
                    for (auto& p : px)
                    {
                        uint8_t bgra[4] = { p.b, p.g, p.r, p.a };
                        std::fwrite(bgra, 1, 4, f);
                    }
                    std::fclose(f);
                }
            }
        }
        return;
#endif
#if !GAME_WET
        return;   // WET's in-world button discs; Conan's come from the HUD sheets
#endif
        using namespace dwg3::prompt_art;
        constexpr uint32_t kDxt1 = 18;
        if (format != kDxt1 || w != 64 || h != 64 || !tiled || endian != 1 || dwg3::options::ButtonPrompts() == 1)
            return;
        // Untile and byte-swap the 16x16 blocks.
        constexpr uint32_t kBlocks = 16;
        std::vector<uint8_t> linear(kBlocks * kBlocks * 8);
        for (uint32_t y = 0; y < kBlocks; y++)
            for (uint32_t x = 0; x < kBlocks; x++)
            {
                const uint8_t* src = data + Tiled2D(x, y, pitch, 3);
                uint8_t* dst = &linear[(y * kBlocks + x) * 8];
                for (int i = 0; i < 8; i += 2)
                {
                    dst[i] = src[i + 1];
                    dst[i + 1] = src[i];
                }
            }
        std::vector<Rgba> px(64 * 64);
        DecodeDxt1(linear.data(), 64, 64, px.data());
        float cx, cy, radius;
        Symbol sym = FindWorldOrb(px.data(), 64, 64, cx, cy, radius);
        if (sym == Symbol::None)
            return;
        Art art = WantedArt();
        Label label;
        if (art == Art::Keyboard && !KeyboardLabel(sym, label))
            art = Art::Xbox;
        static const char* kNames[] = { "", "A", "B", "X", "Y" };
        const char* pad = kNames[sym == Symbol::Cross ? 1 : sym == Symbol::Circle ? 2 : sym == Symbol::Square ? 3 : 4];
        std::lock_guard lock(s_worldLock);
        if (art == Art::Xbox)
        {
            dwg3::Log("Prompts: in-world %s button at %08X (left as it is)", pad, phys);
            return;
        }
        RedrawWorldOrb(px.data(), 64, 64, cx, cy, radius, sym, art == Art::Keyboard ? &label : nullptr);
        EncodeDxt1(px.data(), 64, 64, linear.data());
        // The GPU emulation's copy of the old texture goes (the write-watch).
        dwg3::PrepareHostWrite(0xA0000000u + phys, pitch * 32 * 8);
        for (uint32_t y = 0; y < kBlocks; y++)
            for (uint32_t x = 0; x < kBlocks; x++)
            {
                uint8_t* dst = data + Tiled2D(x, y, pitch, 3);
                const uint8_t* src = &linear[(y * kBlocks + x) * 8];
                for (int i = 0; i < 8; i += 2)
                {
                    dst[i] = src[i + 1];
                    dst[i + 1] = src[i];
                }
            }
        ++s_worldRedrawn;
        dwg3::Log("Prompts: in-world %s button at %08X redrawn with %s art (%d so far)", pad, phys,
                 art == Art::Keyboard ? "keyboard / mouse" : "PlayStation", s_worldRedrawn);
    }
}

#if GAME_LP2
namespace dwg3::renderer { void RecheckTextures(); }
namespace dwg3::prompts
{
    // Each frame (VdSwap): twice a second, whether the icons should change - the
    // option, the controller plugged in or a key binding. They change at once.
    void OnFrame()
    {
        static int frames = 0;
        if (++frames % 30)
            return;
        static std::string was;
        std::string set = HdSetName(), now = set == "keyboard" ? set + KeyboardSignature() : set;
        if (was == now)
            return;
        dwg3::Log("Prompts: %s button icons", set.c_str());
        if (!was.empty())
            dwg3::renderer::RecheckTextures();
        was = now;
    }
}
#endif

// The HUD's DDS loader: reads the texture from the stream (r3).
#if GAME_WET
extern "C" void __imp__sub_82B9AC80(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_82B9AC80)
{
    if (ctx.r3.u32 && dwg3::options::ButtonPrompts() != 1)
        Redraw(base, ctx.r3.u32);
    __imp__sub_82B9AC80(ctx, base);
}
#endif

// ---- Conan: the HUD's button sheets ----
// The HUD's button icons are on UI_HUD_Controller_XB.dds and UI_HUD_Sticks_XB.dds,
// the controls screen is UI_SHL_CNTRL_XB.dds - the disc has PlayStation versions
// of all three (_PS) - and the icons inside text ({ok}, {pickup}...) are on
// UI_HUD_RenderText.dds, which has the PlayStation ones beside the Xbox ones. The file system (fs.cpp) asks for a substitute as the game
// opens one: the _PS file for PlayStation art, or for the keyboard a copy of
// the Xbox sheet with the bound keys drawn in (prompt_art_ps.h), written to
// game\hdd\cache\prompts. The controls screen stays the Xbox one for the
// keyboard. The game loads them once, at startup.
namespace dwg3::prompts
{
    namespace
    {
        // A DXT5 DDS file; false unless it is one.
        bool ReadDds(const std::filesystem::path& path, std::vector<uint8_t>& dds, uint32_t& w, uint32_t& h)
        {
            std::ifstream in(path, std::ios::binary);
            dds.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (dds.size() < 128 || std::memcmp(dds.data(), "DDS ", 4) || std::memcmp(&dds[84], "DXT5", 4))
                return false;
            std::memcpy(&h, &dds[12], 4);
            std::memcpy(&w, &dds[16], 4);
            return w && h && w <= 4096 && h <= 4096 && dds.size() >= 128 + size_t(w) * h;
        }
    }

    std::filesystem::path SubstituteTexture(const std::filesystem::path& host, const std::filesystem::path& hddDir)
    {
        namespace fs = std::filesystem;
        std::string name = host.filename().string(), lower = name;
        for (auto& c : lower)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        bool controller = lower == "ui_hud_controller_xb.dds", sticks = lower == "ui_hud_sticks_xb.dds";
        bool screen = lower == "ui_shl_cntrl_xb.dds", text = lower == "ui_hud_rendertext.dds";
        if (!controller && !sticks && !screen && !text)
            return host;
        Art art = WantedArt();
        std::error_code ec;
        if (art == Art::Xbox || (screen && art == Art::Keyboard))
            return host;
        // The controls screen is a whole picture: the PlayStation file as it is.
        fs::path psPath = host.parent_path() / (name.substr(0, name.size() - 6) + "PS.dds");   // "_XB.dds" -> "_PS.dds"
        if (screen)
        {
            if (!fs::exists(psPath, ec))
                return host;
            dwg3::Log("Prompts: %s -> PlayStation art (%s)", name.c_str(), psPath.filename().string().c_str());
            return psPath;
        }

        std::vector<uint8_t> dds;
        uint32_t w = 0, h = 0;
        if (!ReadDds(host, dds, w, h) || (text && (w != 1024 || h != 256)))
            return host;
        std::vector<prompt_art::Rgba> px(size_t(w) * h);
        prompt_art::DecodeDxt5(&dds[128], int(w), int(h), px.data());
        int done = 0;
        size_t total = 0;
        if (art == Art::PlayStation)
        {
            // The PlayStation icons: from the _PS sheet, or for the text icons
            // from the PlayStation cells of the same sheet.
            std::vector<prompt_art::Rgba> ps;
            if (text)
                ps = px;
            else
            {
                std::vector<uint8_t> psDds;
                uint32_t pw = 0, ph = 0;
                if (!ReadDds(psPath, psDds, pw, ph) || pw != w || ph != h)
                    return host;
                ps.resize(size_t(w) * h);
                prompt_art::DecodeDxt5(&psDds[128], int(w), int(h), ps.data());
            }
            auto pairs = text ? prompt_art_ps::RenderTextPlayStationPairs()
                         : controller ? prompt_art_ps::ControllerPlayStationPairs()
                                      : prompt_art_ps::StickPlayStationPairs();
            total = pairs.size();
            // The Xbox Back icon's bounds, before it's replaced.
            prompt_art_ps::Rect back{}, backSearch = text ? prompt_art_ps::Rect{ 131, 59, 196, 115 }
                                                             : prompt_art_ps::Rect{ 77, 418, 136, 480 };
            bool haveBack = !sticks && prompt_art_ps::AlphaBounds(px.data(), int(w), backSearch, back);
            done = prompt_art_ps::FitPlayStationIcons(ps.data(), px.data(), int(w), int(h), pairs);
            if (haveBack)
                prompt_art_ps::DrawSelectButton(px.data(), int(w), back);
        }
        else
        {
            auto icons = text         ? prompt_art_ps::RenderTextIcons()
                         : controller ? prompt_art_ps::ControllerIcons()
                                      : prompt_art_ps::StickIcons();
            total = icons.size();
            done = prompt_art_ps::RedrawSheet(px.data(), int(w), int(h), icons,
                                                 [](prompt_art::Symbol sym, prompt_art::Label& label) {
                                                     return KeyboardLabel(sym, label);
                                                 });
        }
        prompt_art::EncodeDxt5(px.data(), int(w), int(h), &dds[128]);
        fs::path out = hddDir / "cache" / "prompts" / name;
        fs::create_directories(out.parent_path(), ec);
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(dds.data()), std::streamsize(dds.size()));
        if (!file)
        {
            dwg3::Log("Prompts: couldn't write %s", out.string().c_str());
            return host;
        }
        dwg3::Log("Prompts: %s -> %s art, %d of %zu icons", name.c_str(),
                 art == Art::PlayStation ? "PlayStation" : "keyboard / mouse", done, total);
        return out;
    }
}

// For other games' prompt code (ds_keyprompts.cpp): the art wanted (0 Xbox, 1
// PlayStation, 2 keyboard / mouse) and what a pad button is bound to.
namespace dwg3::prompts
{
    int WantedArtIndex()
    {
        Art a = WantedArt();
        return a == Art::Xbox ? 0 : a == Art::PlayStation ? 1 : 2;
    }
    bool KeyboardLabelFor(dwg3::prompt_art::Symbol sym, dwg3::prompt_art::Label& label)
    {
        return KeyboardLabel(sym, label);
    }
}

// ---- Fracture: the button icons are small DXT5 textures in memory ----
// Each icon is its own texture (Ctrl+F9 dumps, 2026-12-04): the shoulder and
// trigger buttons and Back 48x48 (light grey shape, black lettering), LS / RS and
// the D-pad 40x40 (dark disc, light lettering), the face buttons 32x32 glossy
// orbs (X blue; A, B and Y told apart by colour). They're recognised when a draw
// first reads them (the GPU emulation's texture hook) by a hash of the base level
// - or for a face button by its colour - and redrawn in place: the old lettering
// painted over with the shape around it, the new label (L1 / R2 / L3 / a key
// name / a mouse) in the lettering's colour, or a PlayStation symbol on the orb.
// The original is kept, so the art follows the input device: no controller ->
// keyboard / mouse, a PlayStation controller -> PlayStation, else Xbox; checked
// twice a second (OnFrame), and the textures are looked at again when it changes.
#if GAME_FR
#include "gpu/renderer.h"
namespace
{
    using dwg3::prompt_art::Rgba;
    using dwg3::prompt_art::Symbol;

    enum class FrKind { Face, Label };
    struct FrIcon
    {
        Symbol sym = Symbol::None;
        FrKind kind = FrKind::Label;
        uint32_t w = 0, h = 0;
        std::vector<uint8_t> original;   // linear DXT5 blocks, little-endian
        uint64_t written = 0;            // hash of what's in memory now
        int art = -1;
    };
    std::mutex s_frLock;
    std::unordered_map<uint32_t, FrIcon> s_frIcons;   // physical address -> icon
    std::atomic<int> s_frArt{ -1 };

    uint64_t Fnv(const uint8_t* p, size_t n)
    {
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < n; i++)
            h = (h ^ p[i]) * 0x100000001b3ull;
        return h;
    }

    Symbol KnownIcon(uint64_t hash, uint32_t w, uint32_t h)
    {
        static const struct { uint64_t hash; uint32_t w, h; Symbol sym; } kIcons[] = {
            { 0x9c6bfbd938503ef6ull, 48, 48, Symbol::R2 },      // RT
            { 0xb92dfd1b93d970b6ull, 48, 48, Symbol::R1 },      // RB
            { 0xf33913d5275329f6ull, 48, 48, Symbol::L2 },      // LT
            { 0x8a91ee02f6e17fb9ull, 48, 48, Symbol::L1 },      // LB
            { 0x2191fb99fa6ca368ull, 48, 48, Symbol::Back },    // Back (arrow)
            { 0xeed5a4943c4930dbull, 40, 40, Symbol::LPress },  // LS
            { 0x1c45e62520d5b93cull, 40, 40, Symbol::RPress },  // RS
            { 0x6e01160fcc50e6a4ull, 32, 32, Symbol::Square },  // X
        };
        for (auto& i : kIcons)
            if (i.hash == hash && i.w == w && i.h == h)
                return i.sym;
        return Symbol::None;
    }

    const char* PlayStationName(Symbol s)
    {
        switch (s)
        {
        case Symbol::L1: return "L1";
        case Symbol::R1: return "R1";
        case Symbol::L2: return "L2";
        case Symbol::R2: return "R2";
        case Symbol::LPress: return "L3";
        case Symbol::RPress: return "R3";
        default: return nullptr;
        }
    }

    void FrLinear(const uint8_t* tiled, uint32_t pitch, uint32_t bw, uint32_t bh, std::vector<uint8_t>& out)
    {
        out.resize(size_t(bw) * bh * 16);
        for (uint32_t y = 0; y < bh; y++)
            for (uint32_t x = 0; x < bw; x++)
            {
                const uint8_t* s = tiled + Tiled2D(x, y, pitch, 4);
                uint8_t* d = &out[(y * bw + x) * 16];
                for (int i = 0; i < 16; i += 2)
                {
                    d[i] = s[i + 1];
                    d[i + 1] = s[i];
                }
            }
    }

    void FrStore(uint32_t phys, uint8_t* tiled, uint32_t pitch, uint32_t bw, uint32_t bh, const std::vector<uint8_t>& lin)
    {
        dwg3::PrepareHostWrite(0xA0000000u + phys, pitch * ((bh + 31) & ~31u) * 16);
        for (uint32_t y = 0; y < bh; y++)
            for (uint32_t x = 0; x < bw; x++)
            {
                uint8_t* d = tiled + Tiled2D(x, y, pitch, 4);
                const uint8_t* s = &lin[(y * bw + x) * 16];
                for (int i = 0; i < 16; i += 2)
                {
                    d[i] = s[i + 1];
                    d[i + 1] = s[i];
                }
            }
    }
}

namespace dwg3::prompts
{
    void FrTextureSeen(uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h, bool tiled,
                       uint32_t endian, uint32_t pitch)
    {
        using namespace dwg3::prompt_art;
        constexpr uint32_t kDxt5 = 20;
        if (format != kDxt5 || !tiled || endian != 1 || w != h || (w != 32 && w != 40 && w != 48))
            return;
        uint32_t bw = w / 4, bh = h / 4;
        std::vector<uint8_t> lin;
        FrLinear(data, pitch, bw, bh, lin);
        uint64_t hash = Fnv(lin.data(), lin.size());
        int art = int(WantedArt());
        std::lock_guard lock(s_frLock);
        auto it = s_frIcons.find(phys);
        if (it != s_frIcons.end() && it->second.written == hash)
        {
            if (it->second.art == art)
                return;   // ours, still wanted
        }
        else
        {
            // New here (or the game loaded something else at this address).
            FrIcon icon;
            icon.sym = KnownIcon(hash, w, h);
            icon.kind = FrKind::Label;
            if (icon.sym == Symbol::Square || (icon.sym == Symbol::None && w == 32))
            {
                std::vector<Rgba> px(w * h);
                DecodeDxt5(lin.data(), int(w), int(h), px.data());
                icon.sym = dwg3::prompt_art::FaceByColour(px.data(), int(w), int(h));
                icon.kind = FrKind::Face;
            }
            if (icon.sym == Symbol::None)
            {
                s_frIcons.erase(phys);
                return;
            }
            icon.w = w;
            icon.h = h;
            icon.original = lin;
            icon.written = hash;
            icon.art = int(Art::Xbox);
            it = s_frIcons.insert_or_assign(phys, std::move(icon)).first;
        }
        FrIcon& icon = it->second;
        std::vector<uint8_t> out = icon.original;
        Art want = Art(art);
        bool redrawn = false;
        if (want != Art::Xbox)
        {
            std::vector<Rgba> px(w * h);
            DecodeDxt5(icon.original.data(), int(w), int(h), px.data());
            Label label;
            bool haveKey = want == Art::Keyboard && KeyboardLabel(icon.sym, label);
            if (icon.kind == FrKind::Face)
                redrawn = want == Art::PlayStation ? RedrawOrb(px.data(), int(w), int(h), icon.sym)
                                                   : haveKey && RedrawOrb(px.data(), int(w), int(h), icon.sym, &label);
            else if (want == Art::PlayStation)
            {
                if (const char* name = PlayStationName(icon.sym))
                {
                    label.kind = Label::Kind::Text;
                    label.text = name;
                    redrawn = dwg3::prompt_art::Relabel(px.data(), int(w), int(h), label);
                }
            }
            else if (haveKey)
                redrawn = dwg3::prompt_art::Relabel(px.data(), int(w), int(h), label);
            if (redrawn)
                EncodeDxt5(px.data(), int(w), int(h), out.data());
        }
        uint64_t outHash = Fnv(out.data(), out.size());
        if (outHash != hash)
            FrStore(phys, data, pitch, bw, bh, out);
        icon.written = outHash;
        icon.art = art;
        static const char* kArt[] = { "Xbox", "PlayStation", "keyboard / mouse" };
        dwg3::Log("Prompts: %ux%u button icon at %08X (%d) %s", w, h, phys, int(icon.sym),
                redrawn ? (std::string("redrawn with ") + kArt[art] + " art").c_str()
                        : want == Art::Xbox ? "Xbox art" : "left as it is (nothing to draw for it)");
    }

    // Each frame (VdSwap): the device the icons should match, twice a second.
    void OnFrame()
    {
        static int frames = 0;
        if (++frames % 30)
            return;
        int art = int(WantedArt());
        int was = s_frArt.exchange(art);
        if (was != art && was != -1)
        {
            static const char* kArt[] = { "Xbox", "PlayStation", "keyboard / mouse" };
            dwg3::Log("Prompts: %s button art from now on", kArt[art]);
            dwg3::renderer::RecheckTextures();
        }
    }
}
#endif

#if GAME_DWG3
// Dynasty Warriors: Gundam 3: the button icons painted into its interface sheets
// (dwg3_prompt_sheets.h), redrawn in guest memory as a draw first reads a sheet.
#include "dwg3_prompt_sheets.h"
namespace dwg3::renderer { void RecheckTextures(); }
namespace
{
    struct DwSheetSeen
    {
        size_t sheet = 0;
        std::vector<std::vector<uint8_t>> original;   // each cell's blocks as the Xbox drew them
        uint64_t written = 0;                         // hash of cells[0]'s blocks in memory now
        int art = -1;
    };
    std::mutex s_dwLock;
    std::unordered_map<uint32_t, DwSheetSeen> s_dwSheets;   // physical address -> sheet
    std::atomic<int> s_dwArt{ -1 };
}

namespace dwg3::prompts
{
    void DwTextureSeen(uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h, bool tiled,
                       uint32_t endian, uint32_t pitch)
    {
        using namespace dwg3::prompt_art;
        namespace ps = dwg3::prompt_sheets;
        constexpr uint32_t kDxt5 = 20;
        if (format != kDxt5 || tiled || endian != 1 || w != 1024 || h != 1024 || pitch < 256)
            return;
        const auto& sheets = ps::Sheets();
        int art = int(WantedArt());
        std::lock_guard lock(s_dwLock);
        auto it = s_dwSheets.find(phys);
        if (it != s_dwSheets.end())
        {
            auto now = ps::Read(data, pitch, sheets[it->second.sheet].cells[0]);
            if (ps::Fnv(now.data(), now.size()) != it->second.written)
                s_dwSheets.erase(it), it = s_dwSheets.end();   // something else is here now
            else if (it->second.art == art)
                return;                                        // ours, still wanted
        }
        if (it == s_dwSheets.end())
        {
            size_t found = sheets.size();
            for (size_t i = 0; i < sheets.size() && found == sheets.size(); i++)
            {
                auto first = ps::Read(data, pitch, sheets[i].cells[0]);
                if (ps::Fnv(first.data(), first.size()) == sheets[i].hash)
                    found = i;
            }
            if (found == sheets.size())
                return;
            DwSheetSeen seen;
            seen.sheet = found;
            for (auto& c : sheets[found].cells)
                seen.original.push_back(ps::Read(data, pitch, c));
            seen.written = sheets[found].hash;
            seen.art = int(Art::Xbox);
            it = s_dwSheets.insert_or_assign(phys, std::move(seen)).first;
        }
        DwSheetSeen& seen = it->second;
        const ps::Sheet& sheet = sheets[seen.sheet];
        const Art want = Art(art);
        dwg3::PrepareHostWrite(0xA0000000u + phys, pitch * 16 * h / 4);
        int drawn = 0;
        for (size_t i = 0; i < sheet.cells.size(); i++)
        {
            std::vector<uint8_t> blocks = seen.original[i];
            if (want != Art::Xbox)
            {
                Label label;
                bool redrawn = want == Art::PlayStation ? ps::Redraw(sheet.cells[i], blocks, nullptr)
                                                        : KeyboardLabel(sheet.cells[i].sym, label) &&
                                                              ps::Redraw(sheet.cells[i], blocks, &label);
                if (!redrawn)
                    blocks = seen.original[i];
                drawn += redrawn;
            }
            ps::Write(data, pitch, sheet.cells[i], blocks);
            if (i == 0)
                seen.written = ps::Fnv(blocks.data(), blocks.size());
        }
        seen.art = art;
        static const char* kArt[] = { "Xbox", "PlayStation", "keyboard / mouse" };
        dwg3::Log("Prompts: %s at %08X - %s art (%d of %zu icons redrawn)", sheet.name, phys, kArt[art], drawn,
                  sheet.cells.size());
    }

    // Each frame (VdSwap): twice a second, whether the icons should change - the
    // option, the controller plugged in or a key binding.
    void OnFrame()
    {
        static int frames = 0;
        if (++frames % 30)
            return;
        static std::string was;
        int art = int(WantedArt());
        std::string now = std::to_string(art) + (art == int(Art::Keyboard) ? KeyboardSignature() : std::string());
        if (was == now)
            return;
        static const char* kArt[] = { "Xbox", "PlayStation", "keyboard / mouse" };
        dwg3::Log("Prompts: %s button icons", kArt[art]);
        if (!was.empty())
        {
            std::lock_guard lock(s_dwLock);
            for (auto& [phys, seen] : s_dwSheets)
                seen.art = -1;   // redrawn as the sheet is next read
            dwg3::renderer::RecheckTextures();
        }
        was = now;
    }
}
#endif
