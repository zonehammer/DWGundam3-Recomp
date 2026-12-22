// Imports first needed by Dynasty Warriors: Gundam 3 that have no better place.
#include "kernel.h"
#include "log.h"
#include "memory.h"

#include <mutex>
#include <unordered_map>

using namespace dwg3;

// KeInitializeDpc(KDPC*, routine, context), laid out as Xenia has it: type, list entry,
// routine, context, two arguments. The title fills them in and never queues one.
GUEST_IMPORT(KeInitializeDpc)
{
    uint32_t d = Arg(ctx, 0);
    Zero(d, 0x1C);
    St32(d + 0x00, 19u << 24);   // DpcObject
    St32(d + 0x0C, Arg(ctx, 1));
    St32(d + 0x10, Arg(ctx, 2));
}

// The dashboard's dimming after minutes without input: the host's own screen saver
// settings decide that here.
GUEST_IMPORT(XamResetInactivity) { Ret(ctx, 0); }
GUEST_IMPORT(XamEnableInactivityProcessing) { Ret(ctx, ERROR_SUCCESS); }

// ---------------------------------------------------------------------------
// Disc cache driver. The title's library carries a small file system driver for the
// hard disk's cache partition. Opening that partition fails here (there is none), so
// the driver is never started; these answer as the kernel would if it were.
// ---------------------------------------------------------------------------
constexpr uint32_t STATUS_INVALID_DEVICE_REQUEST = 0xC0000010;
constexpr uint32_t STATUS_SHARING_VIOLATION = 0xC0000043;

// IoCreateDevice(driver, extension_size, name, type, exclusive, DEVICE_OBJECT** out)
GUEST_IMPORT(IoCreateDevice)
{
    constexpr uint32_t kObject = 0x50;
    uint32_t extension = Arg(ctx, 1), size = kObject + extension;
    uint32_t d = SystemAlloc(size);
    if (!d)
        return Ret(ctx, STATUS_NO_MEMORY);
    Zero(d, size);
    St16(d + 0x00, 3);                 // IO_TYPE_DEVICE
    St16(d + 0x02, uint16_t(size));
    St32(d + 0x08, Arg(ctx, 0));
    St32(d + 0x18, extension ? d + kObject : 0);
    St32(Arg(ctx, 5), d);
    Ret(ctx, STATUS_SUCCESS);
}
GUEST_IMPORT(IoDeleteDevice) { SystemFree(Arg(ctx, 0)); }
GUEST_IMPORT(IoInvalidDeviceRequest) { Ret(ctx, STATUS_INVALID_DEVICE_REQUEST); }
GUEST_IMPORT(IoCompleteRequest) { Log("IoCompleteRequest(irp 0x%08X): nothing waits for it", Arg(ctx, 0)); }
GUEST_IMPORT(StfsCreateDevice) { Ret(ctx, STATUS_INVALID_DEVICE_REQUEST); }
GUEST_IMPORT(StfsControlDevice) { Ret(ctx, STATUS_INVALID_DEVICE_REQUEST); }
// Our files are no devices: none of them takes a control request.
GUEST_IMPORT(NtDeviceIoControlFile) { Ret(ctx, STATUS_INVALID_DEVICE_REQUEST); }

// Who has a file open, and with what access. SHARE_ACCESS is seven byte counts: open,
// readers, writers, deleters, shared read, shared write, shared delete.
namespace
{
    struct Access { uint8_t wants, shares; };   // bit 0 read, 1 write, 2 delete
    std::mutex s_shareLock;
    std::unordered_map<uint32_t, Access> s_access;   // by FILE_OBJECT

    void CountAccess(uint32_t sa, Access a, int by)
    {
        St8(sa, uint8_t(Ld8(sa) + by));
        for (int i = 0; i < 3; i++)
        {
            if (a.wants & (1 << i))
                St8(sa + 1 + i, uint8_t(Ld8(sa + 1 + i) + by));
            if (a.shares & (1 << i))
                St8(sa + 4 + i, uint8_t(Ld8(sa + 4 + i) + by));
        }
    }
    Access MakeAccess(uint32_t desired, uint32_t share)
    {
        uint8_t wants = (desired & 0x21 ? 1 : 0) | (desired & 0x06 ? 2 : 0) | (desired & 0x10000 ? 4 : 0);
        return { wants, uint8_t(wants ? share & 7 : 0) };
    }
}

// IoSetShareAccess(desired, share, file, SHARE_ACCESS*): the first one to open it
GUEST_IMPORT(IoSetShareAccess)
{
    Access a = MakeAccess(Arg(ctx, 0), Arg(ctx, 1));
    std::lock_guard lock(s_shareLock);
    Zero(Arg(ctx, 3), 7);
    s_access[Arg(ctx, 2)] = a;
    if (a.wants)
        CountAccess(Arg(ctx, 3), a, 1);
}

// IoCheckShareAccess(desired, share, file, SHARE_ACCESS*, update)
GUEST_IMPORT(IoCheckShareAccess)
{
    Access a = MakeAccess(Arg(ctx, 0), Arg(ctx, 1));
    uint32_t sa = Arg(ctx, 3);
    std::lock_guard lock(s_shareLock);
    if (a.wants)
    {
        uint8_t open = Ld8(sa);
        for (int i = 0; i < 3; i++)
            if (((a.wants & (1 << i)) && Ld8(sa + 4 + i) < open) || (!(a.shares & (1 << i)) && Ld8(sa + 1 + i)))
                return Ret(ctx, STATUS_SHARING_VIOLATION);
    }
    if (Arg(ctx, 4))
    {
        s_access[Arg(ctx, 2)] = a;
        if (a.wants)
            CountAccess(sa, a, 1);
    }
    Ret(ctx, STATUS_SUCCESS);
}

// IoRemoveShareAccess(file, SHARE_ACCESS*)
GUEST_IMPORT(IoRemoveShareAccess)
{
    std::lock_guard lock(s_shareLock);
    auto it = s_access.find(Arg(ctx, 0));
    if (it == s_access.end())
        return;
    if (it->second.wants)
        CountAccess(Arg(ctx, 1), it->second, -1);
    s_access.erase(it);
}
