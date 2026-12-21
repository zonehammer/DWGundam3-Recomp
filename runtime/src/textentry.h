// The text entry screen: what the console's on-screen keyboard (XamShowKeyboardUI) is
// to the game. One at a time; drawn by the overlay (gpu/xenia_bridge.cpp).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace dwg3::textentry
{
    struct Request
    {
        uint32_t id = 0;            // names it for Cancel and Finish
        uint32_t serial = 0;        // set by Open: a new one for every screen
        uint32_t maxLength = 0;     // characters, without a terminator
        std::u16string title, description, text;
        std::function<void(bool ok, const std::u16string& text)> done;   // not called after Cancel
    };

    void Open(Request r);           // a screen already open is answered as cancelled
    bool Active();
    bool Current(Request& out);
    void Finish(uint32_t id, bool ok, const std::u16string& text);
    void Cancel(uint32_t id);
}
