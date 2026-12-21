// Sampling profiler (Windows; no-op elsewhere). See profiler.cpp.
#pragma once

namespace dwg3::profiler
{
    void Start(double seconds);     // 0 = until Toggle()
    void Toggle();                  // F10
    void StartFromEnv();            // DWG3_PROFILE=<seconds>[,<delay>]
}
