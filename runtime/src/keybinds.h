// Keyboard bindings shared by the runtime, the F1 overlay and the launcher:
// the actions that can be bound (dwg3.ini key_<action> = KEY[, KEY]) and the key
// names. Plain data, no <windows.h> (the values are Windows virtual-key codes).
#pragma once
#include "game.h"
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dwg3::keybinds
{
    struct Action
    {
        const char* id;        // dwg3.ini: key_<id>
        const char* label;     // shown in the overlay and the launcher
        const char* fallback;  // default key(s)
    };

    // Order matters: input.cpp maps these indices to buttons and stick directions.
    inline constexpr Action kActions[] = {
        { "move_up", "Move forward", "W" },
        { "move_down", "Move back", "S" },
        { "move_left", "Move left", "A" },
        { "move_right", "Move right", "D" },
        // What each does is the game's own control type A:1.
#if GAME_LP2
        { "a", "A: jump", "SPACE" },
        { "b", "B: melee, dash", "LSHIFT, ESC" },
        { "x", "X: anchor", "F" },
        { "y", "Y: swap weapon", "E" },
        { "lb", "LB: turn left", "Z" },
        { "rb", "RB: turn right", "C" },
        { "lt", "LT: grenade", "G" },
        { "rt", "RT: shoot", "RCTRL" },
        { "lthumb", "L3: crouch", "LCTRL" },
        { "rthumb", "R3: reload", "R" },
        { "start", "Start: harmonizer", "ENTER, H" },
        { "back", "Back: PDA", "TAB, BACKSPACE" },
        { "dpad_up", "D-pad up: zoom", "UP, V" },
        { "dpad_down", "D-pad down", "DOWN" },
        { "dpad_left", "Left: night vision", "LEFT, N" },
        { "dpad_right", "D-pad right", "RIGHT" },
#else
        // Plain button names until this game's actions are confirmed in play.
        { "a", "A", "SPACE" },
        { "b", "B", "LSHIFT, ESC" },
        { "x", "X", "F" },
        { "y", "Y", "E" },
        { "lb", "LB", "Z" },
        { "rb", "RB", "C" },
        { "lt", "LT", "G" },
        { "rt", "RT", "RCTRL" },
        { "lthumb", "L3", "LCTRL" },
        { "rthumb", "R3", "R" },
        { "start", "Start: pause", "ENTER, H" },
        { "back", "Back", "TAB, BACKSPACE" },
        { "dpad_up", "D-pad up", "UP, V" },
        { "dpad_down", "D-pad down", "DOWN" },
        { "dpad_left", "D-pad left", "LEFT, N" },
        { "dpad_right", "D-pad right", "RIGHT" },
#endif
    };
    inline constexpr int kActionCount = int(sizeof(kActions) / sizeof(kActions[0]));
    // The defaults before the settings file had "controls = 2" (the list they came
    // from was another game's): a binding still on one moves to the new default.
    inline constexpr int kControlsVersion = 2;
    inline constexpr const char* kOldKeys[kActionCount] = {
        "W", "S", "A", "D", "SPACE", "ESC", "X", "Y", "Q", "E", "Z", "C", "LSHIFT", "V", "ENTER", "BACKSPACE",
        "UP", "DOWN", "LEFT", "RIGHT" };
    inline constexpr const char* kOldMouse[5] = { "RT", "LT", "RTHUMB", "LB", "RB" };

    // Mouse buttons (dwg3.ini mouse_left ... mouse_forward = a controller button).
    struct MouseButton { const char* id; const char* label; const char* fallback; };
    inline constexpr MouseButton kMouseButtons[5] = {
        { "mouse_left", "Left button", "RT" },       { "mouse_right", "Right button", "LT" },
        { "mouse_middle", "Middle button", "UP" },     { "mouse_back", "Back side button", "X" },
        { "mouse_forward", "Forward side button", "Y" },
    };
    // What a mouse button can press, with how it's shown.
    struct PadChoice { const char* name; const char* label; };
    inline constexpr PadChoice kPadChoices[] = {
        { "NONE", "Nothing" }, { "RT", "RT (right trigger)" }, { "LT", "LT (left trigger)" },
        { "A", "A" }, { "B", "B" }, { "X", "X" }, { "Y", "Y" },
        { "LB", "LB (left bumper)" }, { "RB", "RB (right bumper)" },
        { "LTHUMB", "L3 (left stick click)" }, { "RTHUMB", "R3 (right stick click)" },
        { "START", "Start" }, { "BACK", "Back" },
        { "UP", "D-pad up" }, { "DOWN", "D-pad down" }, { "LEFT", "D-pad left" }, { "RIGHT", "D-pad right" },
    };
    inline constexpr int kPadChoiceCount = int(sizeof(kPadChoices) / sizeof(kPadChoices[0]));

    struct Key { const char* name; int vk; };

    // F1 and F6-F11 are the runtime's own keys and can't be bound.
    inline constexpr Key kKeys[] = {
        { "A", 'A' }, { "B", 'B' }, { "C", 'C' }, { "D", 'D' }, { "E", 'E' }, { "F", 'F' }, { "G", 'G' },
        { "H", 'H' }, { "I", 'I' }, { "J", 'J' }, { "K", 'K' }, { "L", 'L' }, { "M", 'M' }, { "N", 'N' },
        { "O", 'O' }, { "P", 'P' }, { "Q", 'Q' }, { "R", 'R' }, { "S", 'S' }, { "T", 'T' }, { "U", 'U' },
        { "V", 'V' }, { "W", 'W' }, { "X", 'X' }, { "Y", 'Y' }, { "Z", 'Z' },
        { "0", '0' }, { "1", '1' }, { "2", '2' }, { "3", '3' }, { "4", '4' },
        { "5", '5' }, { "6", '6' }, { "7", '7' }, { "8", '8' }, { "9", '9' },
        { "SPACE", 0x20 }, { "ENTER", 0x0D }, { "ESC", 0x1B }, { "BACKSPACE", 0x08 }, { "TAB", 0x09 },
        { "LSHIFT", 0xA0 }, { "RSHIFT", 0xA1 }, { "LCTRL", 0xA2 }, { "RCTRL", 0xA3 },
        { "LALT", 0xA4 }, { "RALT", 0xA5 }, { "CAPSLOCK", 0x14 },
        { "UP", 0x26 }, { "DOWN", 0x28 }, { "LEFT", 0x25 }, { "RIGHT", 0x27 },
        { "INSERT", 0x2D }, { "DELETE", 0x2E }, { "HOME", 0x24 }, { "END", 0x23 },
        { "PAGEUP", 0x21 }, { "PAGEDOWN", 0x22 },
        { "NUM0", 0x60 }, { "NUM1", 0x61 }, { "NUM2", 0x62 }, { "NUM3", 0x63 }, { "NUM4", 0x64 },
        { "NUM5", 0x65 }, { "NUM6", 0x66 }, { "NUM7", 0x67 }, { "NUM8", 0x68 }, { "NUM9", 0x69 },
        { "F2", 0x71 }, { "F3", 0x72 }, { "F4", 0x73 }, { "F5", 0x74 }, { "F12", 0x7B },
        { "MINUS", 0xBD }, { "EQUALS", 0xBB }, { "LBRACKET", 0xDB }, { "RBRACKET", 0xDD },
        { "SEMICOLON", 0xBA }, { "APOSTROPHE", 0xDE }, { "COMMA", 0xBC }, { "PERIOD", 0xBE },
        { "SLASH", 0xBF }, { "BACKSLASH", 0xDC }, { "GRAVE", 0xC0 },
    };
    inline constexpr int kKeyCount = int(sizeof(kKeys) / sizeof(kKeys[0]));

    inline const char* KeyName(int vk)
    {
        for (auto& k : kKeys)
            if (k.vk == vk)
                return k.name;
        return nullptr;
    }

    // "Q, F" -> the keys' virtual-key codes (unknown names and NONE are skipped).
    inline std::vector<int> Parse(const std::string& text)
    {
        std::vector<int> out;
        size_t i = 0;
        while (i < text.size())
        {
            size_t j = text.find(',', i);
            if (j == std::string::npos)
                j = text.size();
            std::string name;
            for (size_t k = i; k < j; k++)
                if (!std::isspace(static_cast<unsigned char>(text[k])))
                    name += char(std::toupper(static_cast<unsigned char>(text[k])));
            for (auto& key : kKeys)
                if (name == key.name)
                {
                    out.push_back(key.vk);
                    break;
                }
            i = j + 1;
        }
        return out;
    }
}
