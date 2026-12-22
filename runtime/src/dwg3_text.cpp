// Dynasty Warriors: Gundam 3: "Xbox" in the game's text becomes "Device", "Xbox LIVE" "Online".
//
// The menus' text is in Data\LINKDATA.BNS, plain and uncompressed. The archive
// starts with { u32 ?, u32 count, u32 alignment (0x800), u32 0 } and then, per
// entry, { u32 offset in alignment units, u32 size }. A text entry is
// { u16 flags, u16 count, u32 offsets[count] (from the end of that table) }
// followed by its lines, each { u16 length, the text, a NUL, zeros to 4 bytes },
// and a short tail (zeros, 0x1a). "Xbox" is in 45 lines across 15 entries (three
// per language); the new words have other lengths, so those entries are rebuilt with new
// offsets - each still fits in the sectors it has - and the index gives their
// new size. Nothing on disc changes: the reads of LINKDATA.BNS are patched as
// they come in (kernel/fs.cpp). The save devices' names ("Xbox 360 Hard Drive" and
// "Xbox 360 Memory Unit", in each language) are lines of their own and, for the messages
// that name the device ("Checking the DEVICE..."), strings in the game's program: those
// become plain "Device". Leftover bytes between entries (old copies of
// some lines, never read) are left alone.
#include "game.h"
#include "log.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#if GAME_DWG3
namespace dwg3
{
    uint8_t* GuestHostPtr(uint32_t guest);   // kernel/fs.cpp
}

namespace dwg3::text
{
    namespace
    {
        // The entries holding "Xbox" (the 2 save / online message lists and the
        // online menu, for English, Spanish, French, German and Italian).
        constexpr int kEntries[] = { 135, 154, 157, 176, 195, 198, 217, 236, 239, 258, 277, 280, 299, 318, 321 };

        std::mutex s_lock;
        bool s_built = false;
        std::map<uint64_t, std::vector<uint8_t>> s_patches;   // file offset -> bytes read there instead

        uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
        uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
        void Put32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
        void Put16(std::vector<uint8_t>& out, uint16_t v) { out.push_back(uint8_t(v >> 8)); out.push_back(uint8_t(v)); }

        // The entry rebuilt with "Xbox" -> "Device"; empty if it isn't a text
        // entry as expected (then it's read as it is).
        std::vector<uint8_t> Rebuild(const std::vector<uint8_t>& d, int& replaced)
        {
            replaced = 0;
            if (d.size() < 8)
                return {};
            const uint32_t count = Be16(&d[2]), base = 4 + 4 * count;
            if (count == 0 || base > d.size())
                return {};
            std::vector<std::string> lines;
            size_t end = base;
            for (uint32_t i = 0; i < count; i++)
            {
                size_t p = base + Be32(&d[4 + 4 * i]);
                if (p + 2 > d.size())
                    return {};
                size_t len = Be16(&d[p]);
                if (p + 2 + len > d.size())
                    return {};
                lines.emplace_back(reinterpret_cast<const char*>(&d[p + 2]), len);
                end = std::max(end, p + 2 + len);
            }
            // The layout must be exactly the one rebuilt (else leave it alone).
            auto build = [&](const std::vector<std::string>& ls) {
                std::vector<uint8_t> out(d.begin(), d.begin() + 4);
                out.resize(base);
                std::vector<uint8_t> body;
                for (uint32_t i = 0; i < count; i++)
                {
                    Put32(&out[4 + 4 * i], uint32_t(body.size()));
                    Put16(body, uint16_t(ls[i].size()));
                    body.insert(body.end(), ls[i].begin(), ls[i].end());
                    body.push_back(0);
                    while (body.size() % 4)
                        body.push_back(0);
                }
                out.insert(out.end(), body.begin(), body.end());
                return out;
            };
            std::vector<uint8_t> same = build(lines);
            if (same.size() > d.size() || std::memcmp(same.data(), d.data(), same.size()) != 0)
                return {};
            const std::vector<uint8_t> tail(d.begin() + same.size(), d.end());
            for (auto& l : lines)
                if (l.find("Xbox 360") != std::string::npos)   // a save device's name
                {
                    l = "Device";
                    replaced++;
                }
            // Xbox LIVE is "Online", with the lines it would read oddly in put another way
            // (\xAB is the game's a-grave).
            static const std::pair<const char*, const char*> kOnline[] = {
                { "Connect to Xbox LIVE and play an online mission", "Go online and play a mission" },
                { "Conecta a Xbox LIVE y juega", "Conecta online y juega" },
                { "Se connecter \xAB Xbox LIVE", "Se connecter online" },
                { "d'utiliser le Xbox LIVE", "d'utiliser le mode online" },
                { "Mit Xbox LIVE verbinden", "Online verbinden" },
                { "Connetti a Xbox LIVE.", "Connettiti online." },
                { "Xbox LIVE", "Online" },
            };
            for (auto& l : lines)
                for (auto& [from, to] : kOnline)
                    for (size_t at = l.find(from); at != std::string::npos; at = l.find(from, at + std::strlen(to)))
                    {
                        l.replace(at, std::strlen(from), to);
                        replaced++;
                    }
            for (auto& l : lines)
                for (size_t at = l.find("Xbox"); at != std::string::npos; at = l.find("Xbox", at + 6))
                {
                    l.replace(at, 4, "Device");
                    replaced++;
                }
            if (!replaced)
                return {};
            for (auto& l : lines)
                if (l.size() > 0xFFFF)
                    return {};
            std::vector<uint8_t> out = build(lines);
            out.insert(out.end(), tail.begin(), tail.end());
            return out;
        }

        // The save devices' names in the program (read-only data, 11 strings: Spanish,
        // Italian, French, English / German and Japanese, a memory unit and a hard drive each).
        void RenameDevices()
        {
            constexpr uint32_t kNames[] = { 0x8203C438, 0x8203C454, 0x8203C46C, 0x8203C484, 0x8203C49C, 0x8203C4B8,
                                            0x8203C4CC, 0x8203C4E4, 0x8203C4F8, 0x8203C50C, 0x8203C520 };
            int done = 0;
            for (uint32_t at : kNames)
            {
                char* p = reinterpret_cast<char*>(GuestHostPtr(at));
                const size_t len = strnlen(p, 40);
                if (len >= 40 || !std::strstr(p, "Xbox 360"))
                    continue;
#ifdef _WIN32
                DWORD before = 0;
                if (!VirtualProtect(p, len, PAGE_READWRITE, &before))
                    continue;
#endif
                std::memset(p, 0, len);
                std::memcpy(p, "Device", 6);
#ifdef _WIN32
                VirtualProtect(p, len, before, &before);
#endif
                done++;
            }
            Log("Text: the save device is called \"Device\" (%d of %zu names in the program)", done, sizeof(kNames) / sizeof(kNames[0]));
        }

        void Build(std::FILE* fp)
        {
            s_built = true;
            RenameDevices();
            uint8_t hdr[16];
            std::fseek(fp, 0, SEEK_SET);
            if (std::fread(hdr, 1, 16, fp) != 16)
                return;
            const uint32_t count = Be32(hdr + 4), align = Be32(hdr + 8);
            if (count < 400 || count > 100000 || align != 0x800)
            {
                Log("Text: LINKDATA.BNS isn't laid out as expected - its text is left as it is");
                return;
            }
            std::vector<uint8_t> index(size_t(count) * 8);
            if (std::fread(index.data(), 1, index.size(), fp) != index.size())
                return;
            int entries = 0, total = 0;
            for (int e : kEntries)
            {
                if (e + 1 >= int(count))
                    continue;
                const uint64_t off = uint64_t(Be32(&index[e * 8])) * align;
                const uint32_t size = Be32(&index[e * 8 + 4]);
                const uint64_t room = uint64_t(Be32(&index[(e + 1) * 8])) * align - off;
                if (size == 0 || size > (1u << 20) || room < size)
                    continue;
                std::vector<uint8_t> d(size);
                std::fseek(fp, long(off), SEEK_SET);
                if (std::fread(d.data(), 1, size, fp) != size)
                    continue;
                int replaced = 0;
                std::vector<uint8_t> out = Rebuild(d, replaced);
                if (out.empty() || out.size() > room)
                    continue;
                s_patches[off] = out;
                std::vector<uint8_t> sz(4);
                Put32(sz.data(), uint32_t(out.size()));
                s_patches[16 + uint64_t(e) * 8 + 4] = sz;
                entries++;
                total += replaced;
            }
            Log("Text: \"Xbox\" -> \"Device\" / \"Online\" in %d places (%d of %zu text entries in LINKDATA.BNS)", total, entries,
                sizeof(kEntries) / sizeof(kEntries[0]));
        }
    }

    bool IsLinkData(const std::string& lowerName) { return lowerName == "linkdata.bns"; }

    // After a read of `length` bytes at `fileOffset` into `buffer`: the patched
    // bytes in that range replace what was read.
    void PatchRead(std::FILE* fp, uint64_t fileOffset, uint32_t buffer, uint32_t length)
    {
        std::lock_guard lock(s_lock);
        if (!s_built)
        {
            long at = std::ftell(fp);
            Build(fp);
            std::fseek(fp, at, SEEK_SET);
        }
        const uint64_t end = fileOffset + length;
        auto it = s_patches.upper_bound(fileOffset);
        if (it != s_patches.begin())
            --it;
        for (; it != s_patches.end() && it->first < end; ++it)
        {
            const uint64_t a = std::max(fileOffset, it->first), b = std::min(end, it->first + it->second.size());
            if (a >= b)
                continue;
            std::memcpy(GuestHostPtr(buffer + uint32_t(a - fileOffset)), &it->second[a - it->first], size_t(b - a));
        }
    }
}
#endif
