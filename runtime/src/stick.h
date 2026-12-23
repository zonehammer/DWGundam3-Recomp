// A controller stick's dead zone (dwg3.ini stick_deadzone_left / _right, 0-50%).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dwg3
{
    // Round, not per axis, so diagonals aren't cut into squares. What is left of the stick's
    // travel is stretched over the whole range: no jump at the edge, and still full speed.
    inline void ApplyDeadzone(int16_t& x, int16_t& y, int percent)
    {
        if (percent <= 0)
            return;
        const double zone = std::min(percent, 90) / 100.0 * 32767.0;
        const double size = std::sqrt(double(x) * x + double(y) * y);
        if (size <= zone)
        {
            x = y = 0;
            return;
        }
        const double full = std::max(size, 32767.0);   // a stick's corners reach further than 32767
        const double k = (size - zone) / (full - zone) * full / size;
        auto fit = [](double v) { return int16_t(std::clamp(std::lround(v), -32768L, 32767L)); };
        x = fit(x * k);
        y = fit(y * k);
    }
}
