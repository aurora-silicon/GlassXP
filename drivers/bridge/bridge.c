/* Shared GlassXP kernel bridge for NT 5.0 / 5.1 (x86) and NT 5.2 (XP x64 SP2 AMD64).
 * Only firmware owns real devices. All IOCTL payloads are fixed-size 32-bit
 * METHOD_BUFFERED structs so shared x86 WOW64 and native x64 apps use one ABI. */
#include <ddk/ntifs.h>
#include "../../include/gxp.h"
#include "../../include/gxp_boards.h"

#ifndef VER_NT_WORKSTATION
#define VER_NT_WORKSTATION 1u
#endif

#if defined(_AMD64_) || defined(__x86_64__)
#ifndef _AMD64_
#error "AMD64 kernel builds must define _AMD64_=1 so ddk/wdm.h aligns IO_STACK_LOCATION"
#endif
typedef char gxp_chk_iosl_size[(sizeof(IO_STACK_LOCATION) == 72u) ? 1 : -1];
typedef char gxp_chk_iosl_ioctl[(__builtin_offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode) == 24u) ? 1 : -1];
typedef char gxp_chk_iosl_file[(__builtin_offsetof(IO_STACK_LOCATION, FileObject) == 48u) ? 1 : -1];
#else
typedef char gxp_chk_iosl_size[(sizeof(IO_STACK_LOCATION) == 36u) ? 1 : -1];
#endif

#define GXP_BIOS_START 0x000fd000u
#define GXP_BIOS_SIZE  0x2000u
#define GXP_BANNER     0x1000u
#define GXP_DESCRIPTOR 0x0080u
#define GXP_LINK L"\\DosDevices\\GlassXP"
#define GXP_DEVICE L"\\Device\\GlassXP"

#include "../graphics/gpu_kernel.h"
#include "../graphics/gxp_gpu_abi.h"
#include "../wifi/wifi_kernel.h"
#include "../panel/panel_kernel.h"

typedef struct {
    volatile UCHAR *rom;
    GXP_INFO info;
    KMUTEX lock;
    PFILE_OBJECT gpu, wifi, panel;
} BRIDGE;

static ULONG word(volatile UCHAR *p) {
    /* All fields read here are naturally aligned. */
    return *(volatile ULONG *)p;
}

static BOOLEAN identify(volatile UCHAR *rom, GXP_INFO *info) {
    static const char banner[] = "Aurora CSM Legacy BIOS v1.0";
    ULONG fields[8], sum = 0;
    for (ULONG i = 0; i < sizeof banner; ++i)
        if (rom[GXP_BANNER + i] != (UCHAR)banner[i]) return FALSE;
    for (ULONG i = 0; i < 8; ++i) {
        fields[i] = word(rom + GXP_DESCRIPTOR + 4*i);
        sum += fields[i];
    }
    if (sum || fields[0] != 0x31505847 || fields[1] != GXP_VERSION ||
        fields[2] != sizeof fields || !GxpBridgeBoard(fields[3], fields[4]) ||
        !fields[5] || (fields[5] & ~15u) || fields[6]) return FALSE;
    info->version = fields[1];
    info->size = sizeof *info;
    info->chip = fields[3];
    info->board = fields[4];
    info->capabilities = fields[5];
    return TRUE;
}

static NTSTATUS snapshot(BRIDGE *b, BOOLEAN power, PVOID buffer, ULONG n, PULONG done) {
    ULONG data[8], len = power ? 32u : 16u;
    volatile UCHAR *src = b->rom + (power ? 0 : 0x40);
    if (!(b->info.capabilities & (power ? GXP_CAP_SMC : GXP_CAP_TRACKPAD)))
        return STATUS_NOT_SUPPORTED;
    if (n != len) return STATUS_INFO_LENGTH_MISMATCH;
    for (ULONG t = 0; t < 8; ++t) {
        ULONG seq = word(src+8);
        if (power && (!seq || (seq & 1u))) continue;
        for (ULONG i = 0; i < len / 4; ++i) data[i] = word(src+4*i);
        if (seq != data[2] || seq != word(src+8) || data[1] != word(src+4)) continue;
        if (power) {
            if (data[0] != 0x4d533947 || (data[1] & 0xfc00ffffu) != 0x2001u ||
                data[7]) return STATUS_DEVICE_DATA_ERROR;
        } else if (data[0] != 0x50543947 || (data[1] & 0xfffeffffu) != 0x1001u ||
                   data[3]) return STATUS_DEVICE_DATA_ERROR;
        RtlCopyMemory(buffer, data, len);
        *done = len;
        return STATUS_SUCCESS;
    }
    return STATUS_DEVICE_NOT_READY;
}

static NTSTATUS control(BRIDGE *b, PIO_STACK_LOCATION s, PVOID buf, PULONG done) {
    ULONG in = s->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out = s->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG code = s->Parameters.DeviceIoControl.IoControlCode;
    PFILE_OBJECT file = s->FileObject;
    if (file->FsContext != b || (in && !buf) || (out && !buf)) return STATUS_INVALID_PARAMETER;
    if (code == GXP_IOCTL_GPU) {
        NTSTATUS status;
        ULONG op;
        if (!(b->info.capabilities & GXP_CAP_GPU)) return STATUS_NOT_SUPPORTED;
        if (in < sizeof(GXP_GPU_REQ_HDR)) return STATUS_INVALID_PARAMETER;
        /* Save before METHOD_BUFFERED replaces the request with the response.
         * A capability query must never acquire or evict the render owner. */
        op = ((const GXP_GPU_REQ_HDR *)buf)->op;
        if (op != GXP_GPU_OP_PROBE && b->gpu && b->gpu != file)
            return STATUS_SHARING_VIOLATION;
        status = GxpGpu(buf, in, out, done);
        if (NT_SUCCESS(status)) {
            if (op == GXP_GPU_OP_OPEN) b->gpu = file;
            if (op == GXP_GPU_OP_CLOSE) b->gpu = NULL;
        }
        return status;
    }
    if (code == GXP_IOCTL_WIFI) {
        NTSTATUS status;
        if (!(b->info.capabilities & GXP_CAP_WIFI) || word(b->rom+0x70) != 0x42573947)
            status = STATUS_NOT_SUPPORTED;
        else if (b->wifi && b->wifi != file) status = STATUS_SHARING_VIOLATION;
        else {
            b->wifi = file;
            status = GxpWifi(buf, in, out, done);
        }
        /* METHOD_BUFFERED aliases the input and output. Keep only the reply. */
        ULONG keep = NT_SUCCESS(status) && *done <= out ? *done : 0;
        if (in > keep) RtlSecureZeroMemory((PUCHAR)buf+keep, in-keep);
        return status;
    }
    if (code == GXP_IOCTL_PANEL_STEP) {
        NTSTATUS status;
        if (!GxpPanelBoard(b->info.chip, b->info.board))
            status = STATUS_NOT_SUPPORTED;
        else if (b->panel && b->panel != file) status = STATUS_SHARING_VIOLATION;
        else {
            status = GxpPanelStep(buf, in, out, done);
            if (NT_SUCCESS(status)) b->panel = file;
        }
        /* METHOD_BUFFERED aliases the input and output. Keep only the reply. */
        ULONG keep = NT_SUCCESS(status) && *done <= out ? *done : 0;
        if (in > keep) RtlSecureZeroMemory((PUCHAR)buf+keep, in-keep);
        return status;
    }
    if (in) return STATUS_INVALID_PARAMETER;
    if (code == GXP_IOCTL_INFO && out == sizeof b->info) {
        RtlCopyMemory(buf, &b->info, out);
        *done = out;
        return STATUS_SUCCESS;
    }
    if (code == GXP_IOCTL_PANEL_STATUS) {
        if (!GxpPanelBoard(b->info.chip, b->info.board))
            return STATUS_NOT_SUPPORTED;
        return GxpPanelStatus(buf, out, done);
    }
    if (code == GXP_IOCTL_SMC || code == GXP_IOCTL_TRACKPAD)
        return snapshot(b, code == GXP_IOCTL_SMC, buf, out, done);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static BOOLEAN administrator(void) {
    SECURITY_SUBJECT_CONTEXT context;
    BOOLEAN admin;
    SeCaptureSubjectContext(&context);
    admin = SeTokenIsAdmin(SeQuerySubjectContextToken(&context));
    SeReleaseSubjectContext(&context);
    return admin;
}

static NTSTATUS NTAPI dispatch(PDEVICE_OBJECT dev, PIRP irp) {
    BRIDGE *b = dev->DeviceExtension;
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(irp);
    PFILE_OBJECT file = s->FileObject;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG bytes = 0;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !file) goto finish;
    if (s->MajorFunction == IRP_MJ_CREATE) {
        if (file->FileName.Length || file->RelatedFileObject || !administrator())
            status = STATUS_ACCESS_DENIED;
        else {
            file->FsContext = b;
            status = STATUS_SUCCESS;
        }
    } else if (s->MajorFunction == IRP_MJ_CLOSE) {
        status = STATUS_SUCCESS;
    } else if (s->MajorFunction == IRP_MJ_DEVICE_CONTROL || s->MajorFunction == IRP_MJ_CLEANUP) {
        status = KeWaitForSingleObject(&b->lock, Executive, KernelMode, FALSE, NULL);
        if (status != STATUS_SUCCESS) goto finish;
        if (s->MajorFunction == IRP_MJ_CLEANUP) {
            file->FsContext = NULL;
            if (b->wifi == file) { GxpWifiClose(); b->wifi = NULL; }
            if (b->gpu == file) { GxpGpuClose(); b->gpu = NULL; }
            if (b->panel == file) { GxpPanelClose(); b->panel = NULL; }
        } else {
            status = control(b, s, irp->AssociatedIrp.SystemBuffer, &bytes);
            if (bytes > s->Parameters.DeviceIoControl.OutputBufferLength)
                status = STATUS_INTERNAL_ERROR;
        }
        KeReleaseMutex(&b->lock, FALSE);
    }
finish:
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = NT_SUCCESS(status) ? bytes : 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static VOID NTAPI unload(PDRIVER_OBJECT driver) {
    UNICODE_STRING link = RTL_CONSTANT_STRING(GXP_LINK);
    PDEVICE_OBJECT dev = driver->DeviceObject;
    BRIDGE *b = dev->DeviceExtension;
    IoDeleteSymbolicLink(&link);
    GxpGpuClose();
    GxpPanelClose();
    MmUnmapIoSpace((PVOID)b->rom, GXP_BIOS_SIZE);
    IoDeleteDevice(dev);
}

#if defined(_AMD64_) || defined(__x86_64__)
/* Emit a genuine DIR64 base relocation entry on pure RIP-relative PE32+ images. */
static const PVOID g_GxpBridgeRelocAnchor __attribute__((used)) = (PVOID)(ULONG_PTR)dispatch;
#endif

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry) {
    UNICODE_STRING name = RTL_CONSTANT_STRING(GXP_DEVICE);
    UNICODE_STRING link = RTL_CONSTANT_STRING(GXP_LINK);
    PHYSICAL_ADDRESS address;
    GXP_INFO info;
    PDEVICE_OBJECT dev;
    BRIDGE *b;
    NTSTATUS status;
    (void)registry;
#if defined(_AMD64_) || defined(__x86_64__)
    {
        RTL_OSVERSIONINFOEXW ver;
        RtlZeroMemory(&ver, sizeof ver);
        ver.dwOSVersionInfoSize = sizeof ver;
        if (!NT_SUCCESS(RtlGetVersion((PRTL_OSVERSIONINFOW)&ver)) ||
            ver.dwMajorVersion != 5u || ver.dwMinorVersion != 2u ||
            ver.dwBuildNumber != 3790u ||
            ver.wProductType != VER_NT_WORKSTATION ||
            ver.wServicePackMajor != 2u)
            return STATUS_NOT_SUPPORTED;
    }
#else
    {
        ULONG major, minor, build;
        PsGetVersion(&major, &minor, &build, NULL);
        if (major != 5 || !((minor == 0 && build == 2195) || (minor == 1 && build == 2600)))
            return STATUS_NOT_SUPPORTED;
    }
#endif
    address.QuadPart = GXP_BIOS_START;
    volatile UCHAR *rom = MmMapIoSpace(address, GXP_BIOS_SIZE, MmNonCached);
    if (!rom) return STATUS_INSUFFICIENT_RESOURCES;
    if (!identify(rom, &info)) {
        MmUnmapIoSpace((PVOID)rom, GXP_BIOS_SIZE);
        return STATUS_NO_SUCH_DEVICE;
    }
    status = IoCreateDevice(driver, sizeof(BRIDGE), &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (!NT_SUCCESS(status)) goto unmap;
    b = dev->DeviceExtension;
    b->rom = rom;
    b->info = info;
    KeInitializeMutex(&b->lock, 0);
    driver->MajorFunction[IRP_MJ_CREATE] = dispatch;
    driver->MajorFunction[IRP_MJ_CLEANUP] = dispatch;
    driver->MajorFunction[IRP_MJ_CLOSE] = dispatch;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = dispatch;
    driver->DriverUnload = unload;
    status = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(status)) { IoDeleteDevice(dev); goto unmap; }
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
unmap:
    MmUnmapIoSpace((PVOID)rom, GXP_BIOS_SIZE);
    return status;
}
