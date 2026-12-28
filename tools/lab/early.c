/*
 * Offline J516c lab entry only. Uses the production driver's objects and the
 * public IOCTL contract before desktop PnP. Never linked into GXP.SYS.
 */
#include <ddk/ntifs.h>
#include "../../include/gxp.h"
#include "../../include/gxp_boards.h"
#include "../../drivers/graphics/gxp_gpu_abi.h"
#include "protocol.h"

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT, PUNICODE_STRING);

/* ASCII literals only, after DriverEntry verified the Aurora ROM and board. */
static void log_line(const char *s) {
    while (*s) WRITE_PORT_UCHAR((PUCHAR)0xe9, (UCHAR)*s++);
}
#define REPORT(text) log_line("[GXPEARLY] " text "\r\n")
#define HDR(op) {GXP_GPU_ABI_VERSION, GXP_GPU_OP_##op, 0, 0}
/* Same biased Q4 wire encoding as fixed_q4 in the Win32 transport. */
#define COORD(n) (G9_POINT_BIAS + (n) * 16u)

static BOOLEAN call(HANDLE h, ULONG code, PVOID request, ULONG n,
                    PVOID answer, ULONG size) {
    IO_STATUS_BLOCK io = {0};
    NTSTATUS status = ZwDeviceIoControlFile(h, NULL, NULL, NULL, &io, code,
                                            request, n, answer, size);
    /* The bridge and the opened file are synchronous. */
    return status == STATUS_SUCCESS && io.Status == STATUS_SUCCESS && io.Information == size;
}

static BOOLEAN pixel(HANDLE h, ULONG x, ULONG y, ULONG expected) {
    GXP_GPU_READ_REQ request = {HDR(READ_PIXELS), x, y, 1};
    ULONG got = 0;
    return call(h, GXP_IOCTL_GPU, &request, sizeof request, &got, sizeof got)
        && got == expected;
}

static BOOLEAN render(HANDLE h) {
    GXP_GPU_REQ_HDR probe = HDR(PROBE), close = HDR(CLOSE);
    GXP_GPU_PROBE_RESP caps;
    GXP_GPU_OPEN_REQ open = {HDR(OPEN), 64, 64};
    GXP_GPU_OPEN_RESP result;
    GXP_GPU_CLEAR_REQ clear = {HDR(CLEAR), 0xff0e1632};
    /* Integer Q4 coordinates. Test two regions far from the shared edge. */
    GXP_GPU_DRAW_REQ triangle = {HDR(DRAW), {
        COORD(0), COORD(0), 0xffe73b4b,
        COORD(64), COORD(0), 0xffe73b4b,
        COORD(0), COORD(64), 0xffe73b4b}};
    BOOLEAN pass;
    if (!call(h, GXP_IOCTL_GPU, &probe, sizeof probe, &caps, sizeof caps) ||
        caps.version != GXP_GPU_ABI_VERSION || caps.magic != G9_MAGIC ||
        caps.adapter != G9_T6031 ||
        !(caps.flags & GXP_GPU_PROBE_HW_T6031) ||
        (caps.flags & (GXP_GPU_PROBE_COMPARATOR | GXP_GPU_PROBE_SESSION_OPEN)))
        return FALSE;
    REPORT("adapter=T6031");
    if (!call(h, GXP_IOCTL_GPU, &open, sizeof open, &result, sizeof result))
        return FALSE;
    pass = result.version == GXP_GPU_ABI_VERSION && result.adapter == G9_T6031 &&
           result.width == 64 && result.height == 64 &&
           call(h, GXP_IOCTL_GPU, &clear, sizeof clear, NULL, 0) &&
           pixel(h, 7, 7, clear.argb);
    if (pass) {
        REPORT("clear=pass");
        pass = call(h, GXP_IOCTL_GPU, &triangle, sizeof triangle, NULL, 0) &&
               pixel(h, 7, 7, 0xffe73b4b) && pixel(h, 56, 56, clear.argb);
        if (pass) REPORT("pixels=pass");
    }
    return call(h, GXP_IOCTL_GPU, &close, sizeof close, NULL, 0) && pass;
}

static VOID NTAPI exercise(PDRIVER_OBJECT driver, PVOID ignored, ULONG count) {
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Device\\GlassXP");
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    GXP_INFO info;
    ULONG power[8], input[4];
    HANDLE h;
    BOOLEAN passed;
    if (count != 1 || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    InitializeObjectAttributes(&attr, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                               &attr, &io, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        REPORT("open=failed");
        return;
    }
    if (!call(h, GXP_IOCTL_INFO, NULL, 0, &info, sizeof info) ||
        info.version != GXP_VERSION || info.size != sizeof info ||
        !GxpBridgeBoard(info.chip, info.board) ||
        info.capabilities != (GXP_CAP_SMC | GXP_CAP_TRACKPAD | GXP_CAP_GPU)) {
        REPORT("offline=failed");
        ZwClose(h);
        return;
    }
    REPORT("offline=verified");
    if (call(h, GXP_IOCTL_SMC, NULL, 0, power, sizeof power) &&
        power[0] == 0x4d533947 && power[2] && !(power[2] & 1u))
        REPORT("power=sample");
    else REPORT("power=failed");
    if (call(h, GXP_IOCTL_TRACKPAD, NULL, 0, input, sizeof input) &&
        input[0] == 0x50543947)
        REPORT("input=sample");
    else REPORT("input=failed");
    passed = render(h);
    if (ZwClose(h) == STATUS_SUCCESS && passed) REPORT("triangle=pass");
    else REPORT("triangle=failed");
    REPORT("end");
}

NTSTATUS NTAPI LabEntry(PDRIVER_OBJECT driver, PUNICODE_STRING key) {
    NTSTATUS status = DriverEntry(driver, key);
    if (NT_SUCCESS(status)) {
        REPORT("driver=loaded");
        IoRegisterDriverReinitialization(driver, exercise, NULL);
    }
    return status;
}
