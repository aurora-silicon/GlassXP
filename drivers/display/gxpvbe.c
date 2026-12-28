/*
 * GlassXP Bounded NT 5.0 / NT 5.1 Display Miniport Driver (gxpvbe.sys)
 *
 * Targets: Windows 2000 Pro SP4 x86 (NT 5.0) and Windows XP Pro SP3 x86 (NT 5.1).
 * Pairs with unmodified Microsoft inbox framebuf.dll via opt-in gxpvbe.inf.
 * Never overwrites inbox vga.sys, vgasave.sys, framebuf.dll, or display.inf.
 *
 * Strictly imports Win2K+XP baseline exports from VIDEOPRT.SYS only.
 * Verifies PCI 1234:1111 (class 03/00, Type 0), PnP-assigned BAR0, BGA I/O ports
 * 0x01CE..0x01D0, BGA ID 0xB0C2..0xB0C5, and cross-checks BAR0 vs BGA[10]*64K
 * before exposing bounded 32-bpp/16-bpp linear framebuffer modes.
 */

#ifdef GXP_HOST_TEST
#include "gxpvbe_host_vp.h"
#else
#include <ntdef.h>
#include <devioctl.h>
#include <ddk/miniport.h>
#include <ddk/dderror.h>
#include <ddk/video.h>
#endif

#include "gxpdisp_abi.h"

#ifndef STATUS_REVISION_MISMATCH
#define STATUS_REVISION_MISMATCH ((ULONG)0xC0000059UL)
#endif

#define GXP_MAX_ACCESS_RANGES 16u
#define GXP_PAGE_SIZE         4096u

/* Standard 64-byte PCI Type 0 configuration header (layout-independent of WDK unions) */
typedef struct _GXP_PCI_HEADER {
    USHORT VendorID;
    USHORT DeviceID;
    USHORT Command;
    USHORT Status;
    UCHAR  RevisionID;
    UCHAR  ProgIf;
    UCHAR  SubClass;
    UCHAR  BaseClass;
    UCHAR  CacheLineSize;
    UCHAR  LatencyTimer;
    UCHAR  HeaderType;
    UCHAR  BIST;
    ULONG  Bar[6];
    ULONG  CIS;
    USHORT SubVendorID;
    USHORT SubSystemID;
    ULONG  ROMBaseAddress;
    UCHAR  CapabilitiesPtr;
    UCHAR  Reserved1[3];
    ULONG  Reserved2;
    UCHAR  InterruptLine;
    UCHAR  InterruptPin;
    UCHAR  MinimumGrant;
    UCHAR  MaximumLatency;
} GXP_PCI_HEADER;

typedef char gxp_pci_header_size_check[(sizeof(GXP_PCI_HEADER) == 64u) ? 1 : -1];

typedef struct _GXP_VBE_EXT {
    PHYSICAL_ADDRESS LfbPhysicalBase;
    ULONG            Bar0Length;
    ULONG            BgaMemBytes;
    ULONG            VerifiedApertureBytes;
    USHORT           BgaId;
    USHORT           Reserved0;
    PUCHAR           BgaPortBase;
    ULONG            PowerState;
    ULONG            NumModes;
    ULONG            CurrentModeIndex;
    BOOLEAN          ModeSet;
    BOOLEAN          ReservedPad[3];
    GXP_MODE_DESC    Modes[GXP_MAX_MODES];
} GXP_VBE_EXT, *PGXP_VBE_EXT;

/* Declare Bochs BGA I/O ports 0x01CE..0x01D0 as a legacy PnP resource requirement */
static VIDEO_ACCESS_RANGE g_GxpBgaLegacyRanges[1] = {
    {
        { { GXP_BGA_IO_BASE, 0 } },
        GXP_BGA_IO_LEN,
        1, /* RangeInIoSpace */
        0, /* RangeVisible */
        1, /* RangeShareable */
        0  /* RangePassive */
    }
};

static USHORT
GxpBgaRead(PGXP_VBE_EXT ext, USHORT index)
{
    VideoPortWritePortUshort((PUSHORT)(ext->BgaPortBase + GXP_BGA_OFF_INDEX), index);
    return VideoPortReadPortUshort((PUSHORT)(ext->BgaPortBase + GXP_BGA_OFF_DATA));
}

static VOID
GxpBgaWrite(PGXP_VBE_EXT ext, USHORT index, USHORT value)
{
    VideoPortWritePortUshort((PUSHORT)(ext->BgaPortBase + GXP_BGA_OFF_INDEX), index);
    VideoPortWritePortUshort((PUSHORT)(ext->BgaPortBase + GXP_BGA_OFF_DATA), value);
}

static VOID
GxpBgaDisable(PGXP_VBE_EXT ext)
{
    if (ext && ext->BgaPortBase) {
        GxpBgaWrite(ext, GXP_BGA_REG_ENABLE, GXP_BGA_ENABLE_DISABLED);
    }
}

static BOOLEAN
GxpProgramMode(PGXP_VBE_EXT ext, const GXP_MODE_DESC *mode, BOOLEAN noClear)
{
    USHORT enableFlags;
    USHORT rdX;
    USHORT rdY;
    USHORT rdBpp;
    USHORT rdEn;

    if (!ext || !ext->BgaPortBase || !mode) {
        return FALSE;
    }
    if (!GxpModeAllowedForAperture(mode->Width, mode->Height, mode->Bpp,
                                   ext->VerifiedApertureBytes)) {
        return FALSE;
    }

    /* Always disable BGA before changing resolution or color depth */
    GxpBgaWrite(ext, GXP_BGA_REG_ENABLE, GXP_BGA_ENABLE_DISABLED);
    GxpBgaWrite(ext, GXP_BGA_REG_XRES, mode->Width);
    GxpBgaWrite(ext, GXP_BGA_REG_YRES, mode->Height);
    GxpBgaWrite(ext, GXP_BGA_REG_BPP, mode->Bpp);
    GxpBgaWrite(ext, GXP_BGA_REG_VIRT_W, mode->Width);
    GxpBgaWrite(ext, GXP_BGA_REG_VIRT_H, mode->Height);
    GxpBgaWrite(ext, GXP_BGA_REG_XOFF, 0u);
    GxpBgaWrite(ext, GXP_BGA_REG_YOFF, 0u);
    GxpBgaWrite(ext, GXP_BGA_REG_BANK, 0u);

    enableFlags = (USHORT)(GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB |
                           (noClear ? GXP_BGA_ENABLE_NOCLEAR : 0u));
    GxpBgaWrite(ext, GXP_BGA_REG_ENABLE, enableFlags);

    /* Verify hardware accepted exact geometry and LFB enable */
    rdX   = GxpBgaRead(ext, GXP_BGA_REG_XRES);
    rdY   = GxpBgaRead(ext, GXP_BGA_REG_YRES);
    rdBpp = GxpBgaRead(ext, GXP_BGA_REG_BPP);
    rdEn  = GxpBgaRead(ext, GXP_BGA_REG_ENABLE);

    if (rdX != mode->Width || rdY != mode->Height || rdBpp != mode->Bpp ||
        (rdEn & (GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB)) !=
        (GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB)) {
        GxpBgaDisable(ext);
        return FALSE;
    }
    return TRUE;
}

static VOID
GxpFillModeInfo(ULONG modeIndex, const GXP_MODE_DESC *mode, PVIDEO_MODE_INFORMATION info)
{
    VideoPortZeroMemory(info, sizeof(VIDEO_MODE_INFORMATION));

    info->Length                  = sizeof(VIDEO_MODE_INFORMATION);
    info->ModeIndex               = modeIndex;
    info->VisScreenWidth          = mode->Width;
    info->VisScreenHeight         = mode->Height;
    info->ScreenStride            = mode->Stride;
    info->NumberOfPlanes          = 1u;
    info->BitsPerPlane            = mode->Bpp;
    info->Frequency               = mode->RefreshHz;
    info->XMillimeter             = (ULONG)(((ULONG)mode->Width * 254u + 480u) / 960u);
    info->YMillimeter             = (ULONG)(((ULONG)mode->Height * 254u + 480u) / 960u);
    info->AttributeFlags          = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS |
                                    VIDEO_MODE_NO_OFF_SCREEN | VIDEO_MODE_LINEAR;
    info->VideoMemoryBitmapWidth  = mode->Width;
    info->VideoMemoryBitmapHeight = mode->Height;
    info->DriverSpecificAttributeFlags = 0u;

    if (mode->Bpp == 32u) {
        info->NumberRedBits   = 8u;
        info->NumberGreenBits = 8u;
        info->NumberBlueBits  = 8u;
        info->RedMask         = 0x00FF0000UL;
        info->GreenMask       = 0x0000FF00UL;
        info->BlueMask        = 0x000000FFUL;
    } else {
        /* 16-bpp RGB565 matching AuroraCsmDevices.c and csm_vgabios.asm */
        info->NumberRedBits   = 5u;
        info->NumberGreenBits = 6u;
        info->NumberBlueBits  = 5u;
        info->RedMask         = 0x0000F800UL;
        info->GreenMask       = 0x000007E0UL;
        info->BlueMask        = 0x0000001FUL;
    }
}

static VOID
GxpPublishRegistryInfo(PGXP_VBE_EXT ext)
{
    static WCHAR adapterStr[] = L"AuroraCsm Bochs VBE Display Adapter";
    static WCHAR chipStr[]    = L"Bochs VBE Dispi";
    static WCHAR dacStr[]     = L"Direct Color 32-bit / 16-bit";
    static WCHAR biosStr[]    = L"AuroraCsm VBE 3.0 / GlassXP Miniport";
    static WCHAR verStr[]     = GXP_DRIVER_VERSION_W;

    static WCHAR kAdapter[]  = L"HardwareInformation.AdapterString";
    static WCHAR kChip[]     = L"HardwareInformation.ChipType";
    static WCHAR kDac[]      = L"HardwareInformation.DacType";
    static WCHAR kBios[]     = L"HardwareInformation.BiosString";
    static WCHAR kMemSize[]  = L"HardwareInformation.MemorySize";

    static WCHAR kBgaId[]    = GXP_REG_BGA_ID_W;
    static WCHAR kBar0Base[] = GXP_REG_BAR0_BASE_W;
    static WCHAR kBar0Len[]  = GXP_REG_BAR0_LEN_W;
    static WCHAR kBgaMem[]   = GXP_REG_BGA_MEM_W;
    static WCHAR kAperture[] = GXP_REG_APERTURE_W;
    static WCHAR kModes[]    = GXP_REG_MODE_COUNT_W;
    static WCHAR kDrvVer[]   = GXP_REG_DRV_VER_W;

    ULONG bgaId32  = (ULONG)ext->BgaId;
    ULONG bar0Base = ext->LfbPhysicalBase.LowPart;
    ULONG bar0Len  = ext->Bar0Length;
    ULONG bgaMem   = ext->BgaMemBytes;
    ULONG aperture = ext->VerifiedApertureBytes;
    ULONG modes    = ext->NumModes;

    VideoPortSetRegistryParameters(ext, kAdapter, adapterStr, sizeof(adapterStr));
    VideoPortSetRegistryParameters(ext, kChip, chipStr, sizeof(chipStr));
    VideoPortSetRegistryParameters(ext, kDac, dacStr, sizeof(dacStr));
    VideoPortSetRegistryParameters(ext, kBios, biosStr, sizeof(biosStr));
    VideoPortSetRegistryParameters(ext, kMemSize, &aperture, sizeof(aperture));

    VideoPortSetRegistryParameters(ext, kBgaId, &bgaId32, sizeof(bgaId32));
    VideoPortSetRegistryParameters(ext, kBar0Base, &bar0Base, sizeof(bar0Base));
    VideoPortSetRegistryParameters(ext, kBar0Len, &bar0Len, sizeof(bar0Len));
    VideoPortSetRegistryParameters(ext, kBgaMem, &bgaMem, sizeof(bgaMem));
    VideoPortSetRegistryParameters(ext, kAperture, &aperture, sizeof(aperture));
    VideoPortSetRegistryParameters(ext, kModes, &modes, sizeof(modes));
    VideoPortSetRegistryParameters(ext, kDrvVer, verStr, sizeof(verStr));
}

static VP_STATUS NTAPI
GxpVbeFindAdapter(
    PVOID HwDeviceExtension,
    PVOID HwContext,
    PWSTR ArgumentString,
    PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    PUCHAR Again)
{
    PGXP_VBE_EXT       ext = (PGXP_VBE_EXT)HwDeviceExtension;
    GXP_PCI_HEADER     pciCfg;
    VIDEO_ACCESS_RANGE ranges[GXP_MAX_ACCESS_RANGES];
    VIDEO_ACCESS_RANGE bar0Range;
    PHYSICAL_ADDRESS   bgaPhys;
    ULONG              pciSlot = 0u;
    ULONG              pciReadLen;
    ULONG              bar0Raw;
    ULONG              bar0Base;
    ULONG              bar0Len = 0u;
    ULONG              bgaMemBytes = 0u;
    ULONG              verifiedAperture;
    ULONG              i;
    BOOLEAN            foundBar0 = FALSE;
    BOOLEAN            foundBgaIo = FALSE;
    USHORT             bgaId;
    VP_STATUS          status;

    (void)HwContext;
    (void)ArgumentString;

    if (!ext || !ConfigInfo || !Again) {
        return ERROR_INVALID_PARAMETER;
    }
    *Again = 0u;

    if (ConfigInfo->Length < SIZE_OF_NT4_VIDEO_PORT_CONFIG_INFO) {
        return ERROR_INVALID_PARAMETER;
    }

    VideoPortZeroMemory(ext, sizeof(GXP_VBE_EXT));
    VideoPortZeroMemory(&pciCfg, sizeof(pciCfg));

    /* Step 1: Verify PCI identity before touching any I/O port or MMIO range */
    pciReadLen = VideoPortGetBusData(ext, PCIConfiguration, 0u, &pciCfg, 0u, sizeof(pciCfg));
    if (pciReadLen < sizeof(pciCfg)) {
        return ERROR_DEV_NOT_EXIST;
    }
    if (pciCfg.VendorID != GXP_PCI_VENDOR_BOCHS ||
        pciCfg.DeviceID != GXP_PCI_DEVICE_BOCHS ||
        pciCfg.BaseClass != GXP_PCI_CLASS_DISPLAY ||
        pciCfg.SubClass != GXP_PCI_SUBCLASS_VGA ||
        (pciCfg.HeaderType & 0x7Fu) != 0x00u) {
        return ERROR_DEV_NOT_EXIST;
    }

    /* Require a 32-bit memory BAR0 */
    bar0Raw = pciCfg.Bar[0];
    if ((bar0Raw & 0x01UL) != 0u || (bar0Raw & 0x06UL) != 0u) {
        return ERROR_DEV_NOT_EXIST;
    }
    bar0Base = bar0Raw & ~0x0FUL;
    if (bar0Base < 0x00100000UL) {
        return ERROR_DEV_NOT_EXIST;
    }

    /* Step 2: Obtain PnP-assigned access ranges (no hardcoded/guessed LFB base) */
    VideoPortZeroMemory(ranges, sizeof(ranges));
    VideoPortZeroMemory(&bar0Range, sizeof(bar0Range));
    status = VideoPortGetAccessRanges(
        ext, 0u, NULL, GXP_MAX_ACCESS_RANGES, ranges, NULL, NULL, &pciSlot);
    if (status != NO_ERROR) {
        return ERROR_DEV_NOT_EXIST;
    }

    for (i = 0u; i < GXP_MAX_ACCESS_RANGES; i++) {
        if (ranges[i].RangeLength == 0u) {
            continue;
        }
        /* WinXP videoprt sets VIDEO_MEMORY_SPACE_P6CACHE (0x08) on prefetchable
         * memory BARs, so test bit 0 (VIDEO_MEMORY_SPACE_IO) rather than == 0. */
        if ((ranges[i].RangeInIoSpace & VIDEO_MEMORY_SPACE_IO) == 0u) {
            if (!foundBar0 &&
                ranges[i].RangeStart.HighPart == 0 &&
                ranges[i].RangeStart.LowPart == bar0Base &&
                ranges[i].RangeLength >= GXP_MIN_APERTURE_BYTES &&
                (ranges[i].RangeLength & 0xFFFFUL) == 0u) {
                foundBar0 = TRUE;
                bar0Len   = ranges[i].RangeLength;
                bar0Range = ranges[i];
            }
        } else {
            if (ranges[i].RangeStart.HighPart == 0 &&
                ranges[i].RangeStart.LowPart <= GXP_BGA_IO_BASE &&
                ranges[i].RangeLength <= 0x10000UL &&
                (ranges[i].RangeStart.LowPart + ranges[i].RangeLength) >=
                (GXP_BGA_IO_BASE + GXP_BGA_IO_LEN)) {
                foundBgaIo = TRUE;
            }
        }
    }

    if (!foundBar0) {
        return ERROR_DEV_NOT_EXIST;
    }

    /* Step 3: Verify BAR0 + BGA I/O ranges together if PnP omitted BGA I/O */
    if (!foundBgaIo) {
        VIDEO_ACCESS_RANGE verifyRanges[2];
        VideoPortZeroMemory(verifyRanges, sizeof(verifyRanges));
        verifyRanges[0] = bar0Range;
        verifyRanges[1].RangeStart.LowPart  = GXP_BGA_IO_BASE;
        verifyRanges[1].RangeStart.HighPart = 0;
        verifyRanges[1].RangeLength         = GXP_BGA_IO_LEN;
        verifyRanges[1].RangeInIoSpace      = VIDEO_MEMORY_SPACE_IO;
        verifyRanges[1].RangeVisible        = 0u;
        verifyRanges[1].RangeShareable      = 1u;
        verifyRanges[1].RangePassive        = 0u;
        if (VideoPortVerifyAccessRanges(ext, 2u, verifyRanges) != NO_ERROR) {
            return ERROR_DEV_NOT_EXIST;
        }
    }

    /* Step 4: Map ONLY the 3-byte Bochs BGA I/O range 0x01CE..0x01D0 */
    bgaPhys.LowPart  = GXP_BGA_IO_BASE;
    bgaPhys.HighPart = 0;
    ext->BgaPortBase = (PUCHAR)VideoPortGetDeviceBase(
        ext, bgaPhys, GXP_BGA_IO_LEN, VIDEO_MEMORY_SPACE_IO);
    if (!ext->BgaPortBase) {
        return ERROR_DEV_NOT_EXIST;
    }

    /* Step 5: Verify Bochs VBE Dispi ID */
    bgaId = GxpBgaRead(ext, GXP_BGA_REG_ID);
    if (bgaId < GXP_BGA_ID_MIN || bgaId > GXP_BGA_ID_MAX) {
        VideoPortFreeDeviceBase(ext, ext->BgaPortBase);
        ext->BgaPortBase = NULL;
        return ERROR_DEV_NOT_EXIST;
    }

    /* Step 6: Cross-check BAR0 length against BGA VIDEO_MEMORY_64K (reg 10) */
    verifiedAperture = bar0Len;
    if (verifiedAperture > GXP_MAX_APERTURE_BYTES) {
        verifiedAperture = GXP_MAX_APERTURE_BYTES;
    }
    if (bgaId >= GXP_BGA_ID_MEM_REG) {
        USHORT blocks64k = GxpBgaRead(ext, GXP_BGA_REG_VIDEO_MEM_64K);
        if (blocks64k < 16u || blocks64k > 1024u) {
            VideoPortFreeDeviceBase(ext, ext->BgaPortBase);
            ext->BgaPortBase = NULL;
            return ERROR_DEV_NOT_EXIST;
        }
        bgaMemBytes = (ULONG)blocks64k * 65536UL;
        if (bgaMemBytes < verifiedAperture) {
            verifiedAperture = bgaMemBytes;
        }
    } else {
        bgaMemBytes = verifiedAperture;
    }

    if (verifiedAperture < GXP_MIN_APERTURE_BYTES) {
        VideoPortFreeDeviceBase(ext, ext->BgaPortBase);
        ext->BgaPortBase = NULL;
        return ERROR_DEV_NOT_EXIST;
    }

    ext->LfbPhysicalBase.LowPart  = bar0Base;
    ext->LfbPhysicalBase.HighPart = 0;
    ext->Bar0Length               = bar0Len;
    ext->BgaMemBytes              = bgaMemBytes;
    ext->VerifiedApertureBytes    = verifiedAperture;
    ext->BgaId                    = bgaId;
    ext->PowerState               = VideoPowerOn;
    ext->ModeSet                  = FALSE;
    ext->CurrentModeIndex         = 0u;

    /* Step 7: Build strictly aperture-bounded mode list */
    ext->NumModes = GxpBuildBoundedModeTable(verifiedAperture, ext->Modes, GXP_MAX_MODES);
    if (ext->NumModes == 0u) {
        VideoPortFreeDeviceBase(ext, ext->BgaPortBase);
        ext->BgaPortBase = NULL;
        return ERROR_DEV_NOT_EXIST;
    }

    /* Step 8: Configure VideoPortConfigInfo cleanly (no VDM port traps) */
    ConfigInfo->NumEmulatorAccessEntries        = 0u;
    ConfigInfo->EmulatorAccessEntries           = NULL;
    ConfigInfo->EmulatorAccessEntriesContext    = 0u;
    ConfigInfo->VdmPhysicalVideoMemoryAddress.LowPart  = 0u;
    ConfigInfo->VdmPhysicalVideoMemoryAddress.HighPart = 0;
    ConfigInfo->VdmPhysicalVideoMemoryLength    = 0u;
    ConfigInfo->HardwareStateSize               = 0u;

    /* Step 9: Publish read-only verified adapter & aperture metadata */
    GxpPublishRegistryInfo(ext);

    return NO_ERROR;
}

static BOOLEAN NTAPI
GxpVbeInitialize(PVOID HwDeviceExtension)
{
    PGXP_VBE_EXT ext = (PGXP_VBE_EXT)HwDeviceExtension;
    if (!ext || !ext->BgaPortBase || ext->NumModes == 0u) {
        return FALSE;
    }
    return TRUE;
}

static BOOLEAN NTAPI
GxpVbeResetHw(PVOID HwDeviceExtension, ULONG Columns, ULONG Rows)
{
    PGXP_VBE_EXT ext = (PGXP_VBE_EXT)HwDeviceExtension;
    (void)Columns;
    (void)Rows;

    if (ext) {
        GxpBgaDisable(ext);
        ext->ModeSet = FALSE;
    }
    /* Return FALSE so HAL invokes INT 10h Mode 03h cleanly via AuroraCsm VGA ROM */
    return FALSE;
}

static VP_STATUS NTAPI
GxpVbeSetPowerState(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl)
{
    PGXP_VBE_EXT ext = (PGXP_VBE_EXT)HwDeviceExtension;

    if (!ext || !VideoPowerControl ||
        VideoPowerControl->Length < sizeof(VIDEO_POWER_MANAGEMENT)) {
        return ERROR_INVALID_PARAMETER;
    }
    if (HwId != DISPLAY_ADAPTER_HW_ID) {
        return NO_ERROR;
    }

    switch (VideoPowerControl->PowerState) {
    case VideoPowerOn:
        if (ext->PowerState != VideoPowerOn && ext->ModeSet &&
            ext->CurrentModeIndex < ext->NumModes) {
            if (!GxpProgramMode(ext, &ext->Modes[ext->CurrentModeIndex], TRUE)) {
                return ERROR_INVALID_FUNCTION;
            }
        }
        ext->PowerState = VideoPowerOn;
        return NO_ERROR;

    case VideoPowerStandBy:
    case VideoPowerSuspend:
    case VideoPowerOff:
    case VideoPowerHibernate:
    case VideoPowerShutdown:
        ext->PowerState = VideoPowerControl->PowerState;
        return NO_ERROR;

    default:
        return ERROR_INVALID_PARAMETER;
    }
}

static VP_STATUS NTAPI
GxpVbeGetPowerState(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl)
{
    (void)HwDeviceExtension;

    if (!VideoPowerControl ||
        VideoPowerControl->Length < sizeof(VIDEO_POWER_MANAGEMENT)) {
        return ERROR_INVALID_PARAMETER;
    }
    if (HwId != DISPLAY_ADAPTER_HW_ID) {
        return NO_ERROR;
    }

    switch (VideoPowerControl->PowerState) {
    case VideoPowerOn:
    case VideoPowerStandBy:
    case VideoPowerSuspend:
    case VideoPowerOff:
    case VideoPowerHibernate:
    case VideoPowerShutdown:
        return NO_ERROR;
    default:
        return ERROR_INVALID_FUNCTION;
    }
}

static VP_STATUS NTAPI
GxpVbeGetVideoChildDescriptor(
    PVOID HwDeviceExtension,
    PVIDEO_CHILD_ENUM_INFO ChildEnumInfo,
    PVIDEO_CHILD_TYPE VideoChildType,
    PUCHAR pChildDescriptor,
    PULONG UId,
    PULONG pUnused)
{
    (void)HwDeviceExtension;
    (void)ChildEnumInfo;
    (void)VideoChildType;
    (void)pChildDescriptor;
    (void)UId;
    (void)pUnused;

    /* Return NO_MORE_DEVICES so NT5 binds Default Monitor without EDID mode pruning */
    return VIDEO_ENUM_NO_MORE_DEVICES;
}

static BOOLEAN NTAPI
GxpVbeStartIO(PVOID HwDeviceExtension, PVIDEO_REQUEST_PACKET RequestPacket)
{
    PGXP_VBE_EXT  ext = (PGXP_VBE_EXT)HwDeviceExtension;
    VP_STATUS     status = ERROR_INVALID_FUNCTION;
    ULONG_PTR     info = 0u;

    if (!ext || !RequestPacket || !RequestPacket->StatusBlock) {
        return FALSE;
    }

    switch (RequestPacket->IoControlCode) {
    case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES: {
        PVIDEO_NUM_MODES numModes;
        if (RequestPacket->OutputBufferLength < sizeof(VIDEO_NUM_MODES) ||
            !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        numModes = (PVIDEO_NUM_MODES)RequestPacket->OutputBuffer;
        numModes->NumModes              = ext->NumModes;
        numModes->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
        info   = sizeof(VIDEO_NUM_MODES);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_QUERY_AVAIL_MODES: {
        ULONG needed = ext->NumModes * (ULONG)sizeof(VIDEO_MODE_INFORMATION);
        PVIDEO_MODE_INFORMATION outArr;
        ULONG i;
        if (RequestPacket->OutputBufferLength < needed || !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        outArr = (PVIDEO_MODE_INFORMATION)RequestPacket->OutputBuffer;
        for (i = 0u; i < ext->NumModes; i++) {
            GxpFillModeInfo(i, &ext->Modes[i], &outArr[i]);
        }
        info   = needed;
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_QUERY_CURRENT_MODE: {
        if (RequestPacket->OutputBufferLength < sizeof(VIDEO_MODE_INFORMATION) ||
            !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        if (!ext->ModeSet || ext->CurrentModeIndex >= ext->NumModes) {
            status = ERROR_INVALID_FUNCTION;
            break;
        }
        GxpFillModeInfo(ext->CurrentModeIndex,
                        &ext->Modes[ext->CurrentModeIndex],
                        (PVIDEO_MODE_INFORMATION)RequestPacket->OutputBuffer);
        info   = sizeof(VIDEO_MODE_INFORMATION);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_SET_CURRENT_MODE: {
        PVIDEO_MODE req;
        ULONG       modeIdx;
        BOOLEAN     noClear;

        if (RequestPacket->InputBufferLength < sizeof(VIDEO_MODE) ||
            !RequestPacket->InputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        req     = (PVIDEO_MODE)RequestPacket->InputBuffer;
        noClear = (BOOLEAN)((req->RequestedMode & VIDEO_MODE_NO_ZERO_MEMORY) != 0u);
        modeIdx = req->RequestedMode & ~(ULONG)(VIDEO_MODE_NO_ZERO_MEMORY |
                                                VIDEO_MODE_MAP_MEM_LINEAR);
        if (modeIdx >= ext->NumModes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (!GxpProgramMode(ext, &ext->Modes[modeIdx], noClear)) {
            status = ERROR_INVALID_FUNCTION;
            break;
        }
        ext->CurrentModeIndex = modeIdx;
        ext->ModeSet          = TRUE;
        status                = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_MAP_VIDEO_MEMORY: {
        PVIDEO_MEMORY             vidMem;
        PVIDEO_MEMORY_INFORMATION memInfo;
        ULONG                     origMapLen;
        ULONG                     mapLen;
        ULONG                     reqLen;
        ULONG                     inIoSpace;
        PVOID                     virtAddr;
        VP_STATUS                 mapStatus;

        if (RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY) ||
            RequestPacket->OutputBufferLength < sizeof(VIDEO_MEMORY_INFORMATION) ||
            !RequestPacket->InputBuffer || !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }

        vidMem  = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
        memInfo = (PVIDEO_MEMORY_INFORMATION)RequestPacket->OutputBuffer;

        if (ext->ModeSet && ext->CurrentModeIndex < ext->NumModes) {
            reqLen = ext->Modes[ext->CurrentModeIndex].FrameBytes;
            origMapLen = (reqLen + (GXP_PAGE_SIZE - 1u)) & ~(ULONG)(GXP_PAGE_SIZE - 1u);
            if (origMapLen > ext->VerifiedApertureBytes) {
                origMapLen = ext->VerifiedApertureBytes;
            }
        } else {
            reqLen = GXP_PAGE_SIZE;
            origMapLen = ext->VerifiedApertureBytes;
        }

        if (origMapLen < reqLen || origMapLen > ext->VerifiedApertureBytes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }

        /* Try write-combining (P6CACHE) first; retry plain memory if rejected or short */
        virtAddr  = vidMem->RequestedVirtualAddress;
        mapLen    = origMapLen;
        inIoSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE;
        mapStatus = VideoPortMapMemory(
            ext, ext->LfbPhysicalBase, &mapLen, &inIoSpace, &virtAddr);
        if (mapStatus != NO_ERROR || !virtAddr || mapLen < reqLen) {
            if (mapStatus == NO_ERROR && virtAddr) {
                VideoPortUnmapMemory(ext, virtAddr, NULL);
            }
            virtAddr  = vidMem->RequestedVirtualAddress;
            mapLen    = origMapLen;
            inIoSpace = VIDEO_MEMORY_SPACE_MEMORY;
            mapStatus = VideoPortMapMemory(
                ext, ext->LfbPhysicalBase, &mapLen, &inIoSpace, &virtAddr);
        }

        if (mapStatus != NO_ERROR || !virtAddr || mapLen < reqLen) {
            if (mapStatus == NO_ERROR && virtAddr) {
                VideoPortUnmapMemory(ext, virtAddr, NULL);
            }
            status = (mapStatus != NO_ERROR) ? mapStatus : ERROR_NOT_ENOUGH_MEMORY;
            break;
        }

        memInfo->VideoRamBase      = virtAddr;
        memInfo->VideoRamLength    = mapLen;
        memInfo->FrameBufferBase   = virtAddr;
        memInfo->FrameBufferLength = mapLen;
        info   = sizeof(VIDEO_MEMORY_INFORMATION);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY: {
        PVIDEO_MEMORY vidMem;
        if (RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY) ||
            !RequestPacket->InputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        vidMem = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
        status = VideoPortUnmapMemory(ext, vidMem->RequestedVirtualAddress, NULL);
        break;
    }

    case IOCTL_VIDEO_RESET_DEVICE: {
        VIDEO_X86_BIOS_ARGUMENTS biosArgs;
        GxpBgaDisable(ext);
        ext->ModeSet = FALSE;
        VideoPortZeroMemory(&biosArgs, sizeof(biosArgs));
        biosArgs.Eax = 0x0003u; /* Standard 80x25 VGA text mode via AuroraCsm VGA ROM */
        (void)VideoPortInt10(ext, &biosArgs);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_QUERY_COLOR_CAPABILITIES: {
        PVIDEO_COLOR_CAPABILITIES caps;
        if (RequestPacket->OutputBufferLength < sizeof(VIDEO_COLOR_CAPABILITIES) ||
            !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        caps = (PVIDEO_COLOR_CAPABILITIES)RequestPacket->OutputBuffer;
        VideoPortZeroMemory(caps, sizeof(VIDEO_COLOR_CAPABILITIES));
        caps->Length         = sizeof(VIDEO_COLOR_CAPABILITIES);
        caps->AttributeFlags = VIDEO_DEVICE_COLOR;
        caps->WhiteGamma     = 22000;
        caps->RedGamma       = 22000;
        caps->GreenGamma     = 22000;
        caps->BlueGamma      = 22000;
        info   = sizeof(VIDEO_COLOR_CAPABILITIES);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_GET_POWER_MANAGEMENT: {
        PVIDEO_POWER_MANAGEMENT pm;
        if (RequestPacket->OutputBufferLength < sizeof(VIDEO_POWER_MANAGEMENT) ||
            !RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        pm = (PVIDEO_POWER_MANAGEMENT)RequestPacket->OutputBuffer;
        pm->Length      = sizeof(VIDEO_POWER_MANAGEMENT);
        pm->DPMSVersion = 0x0100u;
        pm->PowerState  = ext->PowerState;
        info   = sizeof(VIDEO_POWER_MANAGEMENT);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_SET_POWER_MANAGEMENT: {
        PVIDEO_POWER_MANAGEMENT pm;
        if (RequestPacket->InputBufferLength < sizeof(VIDEO_POWER_MANAGEMENT) ||
            !RequestPacket->InputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        pm = (PVIDEO_POWER_MANAGEMENT)RequestPacket->InputBuffer;
        status = GxpVbeSetPowerState(ext, DISPLAY_ADAPTER_HW_ID, pm);
        break;
    }

    default:
        status = ERROR_INVALID_FUNCTION;
        break;
    }

    RequestPacket->StatusBlock->Status      = status;
    RequestPacket->StatusBlock->Information = info;
    return TRUE;
}

#if !defined(GXP_HOST_TEST) && (defined(_AMD64_) || defined(__x86_64__))
#ifndef _AMD64_
#error "AMD64 display miniport builds must define _AMD64_=1"
#endif
typedef char gxp_vbe_chk_wxp_init[(SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA == sizeof(VIDEO_HW_INITIALIZATION_DATA)) ? 1 : -1];
/* Emit a genuine DIR64 base relocation entry on pure RIP-relative PE32+ images. */
static const PVOID g_GxpVbeRelocAnchor __attribute__((used)) = (PVOID)(ULONG_PTR)GxpVbeFindAdapter;
#endif

ULONG NTAPI
DriverEntry(PVOID Context1, PVOID Context2)
{
    VIDEO_HW_INITIALIZATION_DATA hwInitData;
    ULONG status;

    VideoPortZeroMemory(&hwInitData, sizeof(hwInitData));

    hwInitData.AdapterInterfaceType      = PCIBus;
    hwInitData.HwFindAdapter             = GxpVbeFindAdapter;
    hwInitData.HwInitialize              = GxpVbeInitialize;
    hwInitData.HwInterrupt               = NULL;
    hwInitData.HwStartIO                 = GxpVbeStartIO;
    hwInitData.HwDeviceExtensionSize     = sizeof(GXP_VBE_EXT);
    hwInitData.StartingDeviceNumber      = 0u;
    hwInitData.HwResetHw                 = GxpVbeResetHw;
    hwInitData.HwTimer                   = NULL;
    hwInitData.HwStartDma                = NULL;
    hwInitData.HwSetPowerState           = GxpVbeSetPowerState;
    hwInitData.HwGetPowerState           = GxpVbeGetPowerState;
    hwInitData.HwGetVideoChildDescriptor = GxpVbeGetVideoChildDescriptor;
    hwInitData.HwQueryInterface          = NULL;
    hwInitData.HwChildDeviceExtensionSize = 0u;
    hwInitData.HwLegacyResourceList      = g_GxpBgaLegacyRanges;
    hwInitData.HwLegacyResourceCount     = 1u;
    hwInitData.HwGetLegacyResources      = NULL;
    hwInitData.AllowEarlyEnumeration     = FALSE;

    /* Try Windows XP struct size first; fall back cleanly to Windows 2000 size */
    hwInitData.HwInitDataSize = SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA;
    status = VideoPortInitialize(Context1, Context2, &hwInitData, NULL);
    if (status == STATUS_REVISION_MISMATCH) {
        hwInitData.HwInitDataSize = SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA;
        status = VideoPortInitialize(Context1, Context2, &hwInitData, NULL);
    }

    return status;
}
