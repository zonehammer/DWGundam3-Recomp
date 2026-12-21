// Kernel variables imported by the title, the KeTimeStampBundle updater and the timebase.
#include "kernel.h"
#include "init.h"
#include "module.h"
#include "os.h"

#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace dwg3
{
    static uint64_t s_timebaseStartNs = 0;
    static uint32_t s_timeStampBundle = 0;

    uint64_t CurrentFileTime() { return os::SystemTimeFileTime(); }

    static uint32_t Block(uint32_t size)
    {
        return SystemAlloc(size, 0x10);
    }

    // The object-type descriptors (ExEventObjectType and so on): the ones the title imports,
    // and zeroed ones made when a native object needs a type the title did not import. Zeroed
    // means DefaultObject (+0x14) = 0: the object itself is what a wait waits on.
    static std::mutex s_objectTypesLock;
    static std::unordered_map<std::string, uint32_t> s_objectTypes;
    uint32_t KernelObjectType(const char* name)
    {
        std::lock_guard lock(s_objectTypesLock);
        uint32_t& t = s_objectTypes[name];
        if (!t)
            t = Block(0x40);
        return t;
    }

    static void UpdateTimeStampBundle()
    {
        // X_TIME_STAMP_BUNDLE { be64 interrupt_time; be64 system_time; be32 tick_count; }
        uint64_t sinceStart = os::MonotonicNs() - s_timebaseStartNs;
        St64(s_timeStampBundle + 0x00, sinceStart / 100);
        St64(s_timeStampBundle + 0x08, CurrentFileTime());
        St32(s_timeStampBundle + 0x10, uint32_t(sinceStart / 1000000));
    }

    void InitKernelVariables()
    {
        s_timebaseStartNs = os::MonotonicNs();

        for (auto& imp : g_module.imports)
        {
            if (!imp.variable)
                continue;
            const std::string& n = imp.name;
            uint32_t value = 0;

            if (n == "XboxHardwareInfo")
            {
                // { be32 Flags; u8 NumberOfProcessors; u8 PCIBridgeRevisionID; u8 Reserved[6]; be16 BldrMagic; be16 BldrFlags; }
                value = Block(0x10);
                St32(value, 0x20);
                St8(value + 4, 6);
            }
            else if (n == "XboxKrnlVersion")
            {
                value = Block(8);
                St16(value + 0, 2);       // major
                St16(value + 2, 0);       // minor
                St16(value + 4, 17559);   // build
                St16(value + 6, 0);       // qfe
            }
            else if (n == "KeTimeStampBundle")
            {
                value = s_timeStampBundle = Block(0x18);
                UpdateTimeStampBundle();
            }
            else if (n == "ExLoadedCommandLine")
            {
                value = Block(0x400);
                WriteCString(value, "\"default.xex\"");
            }
            else if (n == "XexExecutableModuleHandle")
            {
                // Pointer to a cell holding the module handle (the LDR entry).
                value = Block(4);
                St32(value, g_module.ldrEntry);
            }
            else if (n == "VdGpuClockInMHz")
            {
                value = Block(4);
                St32(value, 500);
            }
            else if (n == "ExThreadObjectType" || n == "ExEventObjectType" || n == "ExSemaphoreObjectType" ||
                     n == "ExMutantObjectType" || n == "ExTimerObjectType" || n == "IoFileObjectType")
            {
                value = KernelObjectType(n.c_str());  // object-type descriptor (see KernelObjectType)
            }
            else
            {
                // KeDebugMonitorData, KeCertMonitorData, VdGlobalDevice, VdGlobalXamDevice,
                // VdHSIOCalibrationLock and anything new: zeroed storage.
                value = Block(0x100);
            }

            St32(imp.slot, value);
            Log("Kernel variable %s!%s -> 0x%08X", imp.library.c_str(), n.c_str(), value);
        }

        if (s_timeStampBundle)
        {
            std::thread([] {
                for (;;)
                {
                    UpdateTimeStampBundle();
                    os::SleepNs(1000000);
                }
            }).detach();
        }
    }
}

// The Xbox 360's timebase (mftb), see runtime/include/dwg3_ppc_hooks.h. The kernel calls
// it 50 MHz, but it runs at 49.875: Lost Planet 2 corrects for that (it multiplies
// KeQueryPerformanceFrequency by 0.9975), so at a full 50 its clock was 0.25% fast.
uint64_t FrQueryTimebase()
{
    return (dwg3::os::MonotonicNs() - dwg3::s_timebaseStartNs) * 399 / 8000;
}
