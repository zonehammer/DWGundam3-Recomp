// Changes to the game's own settings (Coalesced.ini), for cheats.
//
// The game reads its settings from Lost Planet 2Game\Config\Xenon\Cooked\Coalesced.ini:
// a list of big-endian length-prefixed strings, (file name, file text) pairs. At start
// we make a changed copy of the player's own file in game\hdd\ini-override, fs.cpp
// opens that copy instead, and the SHA-1 the executable keeps of the file (a table of
// file name + hash in .rdata) is replaced with the copy's, or the game shows the
// damaged disc screen. With nothing to change the original is used as it is.

#include "game.h"
#include "log.h"
#include "memory.h"
#include "module.h"
#include "options.h"
#include <TinySHA1.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace dwg3::ini_override
{
    namespace
    {
        fs::path s_override;

        struct Change
        {
            std::string section, key, value;
        };

        uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
        void PutBe32(std::string& out, uint32_t v)
        {
            for (int s = 24; s >= 0; s -= 8)
                out.push_back(char((v >> s) & 0xFF));
        }

        std::string Lower(std::string s)
        {
            for (auto& c : s)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        // Sets key=value in [section] of one ini file's text; returns how many lines changed.
        int Apply(std::string& text, const Change& c)
        {
            int changed = 0;
            std::string header = Lower("[" + c.section + "]"), key = Lower(c.key) + "=";
            size_t pos = 0;
            while (pos < text.size())
            {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos)
                    eol = text.size();
                std::string line = text.substr(pos, eol - pos);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (Lower(line) == header)
                {
                    // Look through the section for the key.
                    size_t p = eol + 1;
                    bool found = false;
                    while (p < text.size() && text[p] != '[')
                    {
                        size_t e = text.find('\n', p);
                        if (e == std::string::npos)
                            e = text.size();
                        if (Lower(text.substr(p, key.size())) == key)
                        {
                            size_t valueStart = p + key.size(), valueEnd = e;
                            if (valueEnd > valueStart && text[valueEnd - 1] == '\r')
                                valueEnd--;
                            text.replace(valueStart, valueEnd - valueStart, c.value);
                            found = true;
                            changed++;
                            break;
                        }
                        p = e + 1;
                    }
                    if (!found)
                    {
                        text.insert(eol + 1, c.key + "=" + c.value + "\r\n");
                        changed++;
                    }
                    eol = text.find('\n', pos);
                }
                pos = eol + 1;
            }
            return changed;
        }

        std::vector<Change> WantedChanges()
        {
            std::vector<Change> list;
            const char* sp = "Lost Planet 2Game.Lost Planet 2GameInfoSinglePlayer";
            auto all = [](const char* v) {
                return std::string("(Easy=") + v + ", Medium=" + v + ", Hard=" + v + ", ExtremelyHard=" + v + ")";
            };
            if (options::GodMode())
            {
                list.push_back({ sp, "DifficultyMultiplier_DamageToPlayer", all("0.0") });
                list.push_back({ sp, "DifficultyMultiplier_MsoDamageToPlayer", all("0.0") });
            }
            if (options::OneHitKills())
                list.push_back({ sp, "DifficultyMultiplier_DamageToEnemies", all("100.0") });
            if (options::InfiniteTequila())
            {
                list.push_back({ sp, "DifficultyMultiplier_DrainAbilityMeter", all("0.0") });
                list.push_back({ "Lost Planet 2Game.Lost Planet 2Inventory_TequilaTime", "TequilaTimeReplenishRate", "1000.0f" });
            }
            if (options::FastBombs())
                list.push_back({ sp, "DifficultyMultiplier_StarsPerTequilaBombEarned", all("1") });
            // For tests: DWG3_INI_SET="Section:Key=Value;Section:Key=Value"
            if (const char* env = std::getenv("DWG3_INI_SET"))
            {
                std::string s = env;
                size_t i = 0;
                while (i < s.size())
                {
                    size_t j = s.find(';', i);
                    if (j == std::string::npos)
                        j = s.size();
                    std::string item = s.substr(i, j - i);
                    size_t colon = item.find(':'), eq = item.find('=');
                    if (colon != std::string::npos && eq != std::string::npos && eq > colon)
                        list.push_back({ item.substr(0, colon), item.substr(colon + 1, eq - colon - 1), item.substr(eq + 1) });
                    i = j + 1;
                }
            }
            return list;
        }
    }

    void Prepare(const fs::path& gameDir, const fs::path& hddDir)
    {
        if (!GAME_JWSH)
            return;
        std::vector<Change> changes = WantedChanges();
        if (changes.empty())
            return;
        fs::path source = gameDir / "Lost Planet 2Game" / "Config" / "Xenon" / "Cooked" / "Coalesced.ini";
        std::ifstream in(source, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (data.size() < 4)
        {
            dwg3::Log("[ini] Coalesced.ini not found; game settings not changed");
            return;
        }
        // The executable's hash of the original file: find it to replace it.
        sha1::SHA1::digest8_t oldHash, newHash;
        {
            sha1::SHA1 sha;
            sha.processBytes(data.data(), data.size());
            sha.finalize(oldHash);
        }
        static const char kName[] = "..\\Lost Planet 2Game\\Config\\Xenon\\Cooked\\Coalesced.ini";
        uint32_t hashAddr = 0;
        uint32_t start = g_module.imageBase, end = g_module.imageBase + g_module.imageSize - 0x80;
        for (uint32_t a = start; a < end; a += 2)
        {
            const uint8_t* p = g_mem.Host<uint8_t>(a);
            if (p[0] == '.' && std::memcmp(p, kName, sizeof(kName)) == 0 &&
                std::memcmp(p + sizeof(kName), oldHash, 20) == 0)
            {
                hashAddr = a + uint32_t(sizeof(kName));
                break;
            }
        }
        if (!hashAddr)
        {
            dwg3::Log("[ini] the game's hash of Coalesced.ini wasn't found; game settings not changed");
            return;
        }

        std::string out;
        const uint8_t* d = reinterpret_cast<const uint8_t*>(data.data());
        uint32_t count = Be32(d);
        size_t o = 4;
        PutBe32(out, count);
        int total = 0;
        for (uint32_t i = 0; i < count; i++)
        {
            if (o + 4 > data.size())
                return;
            uint32_t len = Be32(d + o);
            if (o + 4 + len > data.size())
                return;
            std::string s = data.substr(o + 4, len);
            o += 4 + len;
            if (i & 1)   // file text (ends with a terminator)
            {
                bool nul = !s.empty() && s.back() == '\0';
                if (nul)
                    s.pop_back();
                for (const auto& c : changes)
                    total += Apply(s, c);
                if (nul)
                    s.push_back('\0');
            }
            PutBe32(out, uint32_t(s.size()));
            out += s;
        }

        std::error_code ec;
        fs::path dir = hddDir / "ini-override";
        fs::create_directories(dir, ec);
        fs::path file = dir / "Coalesced.ini";
        {
            std::ofstream o2(file, std::ios::binary | std::ios::trunc);
            o2.write(out.data(), std::streamsize(out.size()));
            if (!o2)
            {
                dwg3::Log("[ini] couldn't write %s", file.string().c_str());
                return;
            }
        }
        sha1::SHA1 sha;
        sha.processBytes(out.data(), out.size());
        sha.finalize(newHash);
        std::memcpy(g_mem.Host<uint8_t>(hashAddr), newHash, 20);
        s_override = file;
        for (const auto& c : changes)
            dwg3::Log("[ini] [%s] %s=%s", c.section.c_str(), c.key.c_str(), c.value.c_str());
        dwg3::Log("[ini] %d line(s) changed; Coalesced.ini replaced (hash at %08X)", total, hashAddr);
    }

    // fs.cpp: the file to open in place of the game's Coalesced.ini (empty = the original).
    const fs::path& OverridePath() { return s_override; }
}
