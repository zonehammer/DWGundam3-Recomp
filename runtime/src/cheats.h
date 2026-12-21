#pragma once

// lp2_cheats.cpp: DWG3_AUTOPRESS test steps, run on the game's own thread.
namespace dwg3::cheats
{
    void TestHurt(int n);    // take n life from the player
    void TestSpend(int n);   // take n thermal energy
    void TestGauge(int n);   // take n from the Battle Gauge
}
