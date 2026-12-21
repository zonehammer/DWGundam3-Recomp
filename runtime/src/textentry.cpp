#include "textentry.h"

#include "gpu/renderer.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace dwg3::textentry
{
    static std::mutex s_lock;
    static Request s_request;
    static std::atomic<bool> s_active{ false };

    bool Active() { return s_active; }

    bool Current(Request& out)
    {
        std::lock_guard lock(s_lock);
        if (!s_active)
            return false;
        out = s_request;
        return true;
    }

    static Request Take(uint32_t id)
    {
        std::lock_guard lock(s_lock);
        if (!s_active || s_request.id != id)
            return {};
        s_active = false;
        return std::exchange(s_request, {});
    }

    void Open(Request r)
    {
        std::function<void(bool, const std::u16string&)> replaced;
        {
            std::lock_guard lock(s_lock);
            if (s_active)
                replaced = std::move(s_request.done);
            static uint32_t serial = 0;
            s_request = std::move(r);
            s_request.serial = ++serial;
            s_active = true;
        }
        if (replaced)
            replaced(false, {});
        renderer::RefreshOverlay();
    }

    void Finish(uint32_t id, bool ok, const std::u16string& text)
    {
        if (Request r = Take(id); r.done)
            r.done(ok, text);
    }

    void Cancel(uint32_t id) { Take(id); }
}
