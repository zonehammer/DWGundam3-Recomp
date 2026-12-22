// Built instead of the renderer when DWG3_RENDERER is OFF.
#include "gpu/renderer.h"

namespace dwg3::renderer
{
    bool Enabled() { return false; }
    bool Start(uint8_t*, uint32_t) { return false; }
    bool Running() { return false; }
    void SetInterruptCallback(uint32_t, uint32_t) {}
    void InitializeRingBuffer(uint32_t, uint32_t) {}
    void EnableReadPointerWriteBack(uint32_t, uint32_t) {}
    void UpdateWritePointer(uint32_t) {}
    void WriteRegister(uint32_t, uint32_t) {}
    void RequestDrawTrace(int) {}
    void AchievementUnlocked() {}
    void RequestBurstCapture() {}
    void SetShaderCacheRoot(const std::string&) {}
    void SetSplashPicture(const std::string&) {}
    void SetCursorHidden(bool) {}
    void SetVsyncRate(double) {}
    void SetResolveReadback(bool) {}
    uint32_t EarlyVblanks() { return 0; }
    bool PacingBins(int, uint32_t*) { return false; }
    void SetPresentInterval(uint32_t, double) {}
    bool GpuTimes(uint64_t*, uint64_t& frames) { frames = 0; return false; }
    bool VideoMemory(uint64_t&, uint64_t&) { return false; }
    void SetResolutionScale(uint32_t) {}
    void ToggleFullscreen() {}
    void ToggleOverlay() {}
    bool OverlayOpen() { return false; }
    uint32_t ReadRegister(uint32_t) { return 0; }
    float DisplayAspect() { return 16.0f / 9.0f; }
    void NoteGameplayView() {}
    void SaveScreenshot() {}
    void SaveWindowPicture() {}
    void RefreshOverlay() {}
}
