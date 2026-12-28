/*
 * GlassXP Shared NT 5.0 / NT 5.1 Display ABI (Windows 2000 Pro SP4 / XP Pro SP3 x86)
 *
 * Read-only hardware contract derived from AuroraCsm (mu) and Glass9x display/panel:
 *   - PCI 00:02.0: VEN_1234&DEV_1111 (SUBSYS_11001AF4, REV_02, Class 03/00/00)
 *   - BAR0: 32-bit prefetchable LFB aperture (16 MiB baseline, 32 MiB J516c panel)
 *   - Bochs VBE Dispi I/O ports 0x01CE (index) / 0x01CF (data, 16-bit spanning 0x01CF..0x01D0)
 *   - ARM64 firmware owns Apple DCP, DART, RTKit, brightness, and 120 Hz cadence;
 *     guest x86 never accesses Apple DCP MMIO.
 */
#ifndef GLASSXP_DISPLAY_ABI_H
#define GLASSXP_DISPLAY_ABI_H

#include <stdint.h>

/* PCI identity for AuroraCsm Bochs/QEMU Standard VGA */
#define GXP_PCI_VENDOR_BOCHS          0x1234u
#define GXP_PCI_DEVICE_BOCHS          0x1111u
#define GXP_PCI_SUBSYS_VENDOR_AURORA  0x1AF4u
#define GXP_PCI_SUBSYS_DEVICE_AURORA  0x1100u
#define GXP_PCI_CLASS_DISPLAY         0x03u
#define GXP_PCI_SUBCLASS_VGA          0x00u

/* Bochs VBE Dispi I/O port range (0x01CE index, 0x01CF..0x01D0 16-bit data) */
#define GXP_BGA_IO_BASE               0x01CEu
#define GXP_BGA_IO_LEN                3u
#define GXP_BGA_OFF_INDEX             0u
#define GXP_BGA_OFF_DATA              1u

/* Bochs VBE Dispi register indices (verified in AuroraCsmDevices.c) */
#define GXP_BGA_REG_ID                0u
#define GXP_BGA_REG_XRES              1u
#define GXP_BGA_REG_YRES              2u
#define GXP_BGA_REG_BPP               3u
#define GXP_BGA_REG_ENABLE            4u
#define GXP_BGA_REG_BANK              5u
#define GXP_BGA_REG_VIRT_W            6u
#define GXP_BGA_REG_VIRT_H            7u
#define GXP_BGA_REG_XOFF              8u
#define GXP_BGA_REG_YOFF              9u
#define GXP_BGA_REG_VIDEO_MEM_64K     10u

/* Bochs BGA IDs and ENABLE flags */
#define GXP_BGA_ID_MIN                0xB0C2u /* Minimum for LFB + 32bpp */
#define GXP_BGA_ID_MEM_REG            0xB0C5u /* Exposes reg 10 (VIDEO_MEMORY_64K) */
#define GXP_BGA_ID_MAX                0xB0C5u

#define GXP_BGA_ENABLE_DISABLED       0x0000u
#define GXP_BGA_ENABLE_ON             0x0001u
#define GXP_BGA_ENABLE_LFB            0x0040u
#define GXP_BGA_ENABLE_NOCLEAR        0x0080u

/* Verified aperture sanity limits (1 MiB .. 64 MiB) */
#define GXP_MIN_APERTURE_BYTES        0x00100000u /*  1 MiB */
#define GXP_BASE_LFB_BYTES            0x01000000u /* 16 MiB baseline AuroraCsm */
#define GXP_PANEL_LFB_BYTES           0x02000000u /* 32 MiB J516c panel overlay */
#define GXP_MAX_APERTURE_BYTES        0x04000000u /* 64 MiB hard safety cap */

/* AuroraCsm host presentation bounds (AuroraCsmCore.c / AuroraCsmUefiHost.c) */
#define GXP_MIN_WIDTH                 640u
#define GXP_MIN_HEIGHT                480u
#define GXP_MAX_WIDTH                 4096u       /* UefiPresentFb ScaleXEnd[4096] */
#define GXP_MAX_HEIGHT                2400u
#define GXP_MAX_16BPP_WIDTH           1280u       /* Keep 16-bpp safely inside RenderBuf */
#define GXP_MAX_16BPP_HEIGHT          1024u

/* J516c Retina native and half-Retina geometries */
#define GXP_J516C_HALF_W              1728u
#define GXP_J516C_HALF_H              1117u
#define GXP_J516C_NATIVE_W            3456u
#define GXP_J516C_NATIVE_H            2234u
#define GXP_J516C_NATIVE_BYTES        (GXP_J516C_NATIVE_W * GXP_J516C_NATIVE_H * 4u) /* 30,882,816 B */

/* Shared miniport -> user utility registry telemetry value names (under DeviceKey) */
#define GXP_REG_BGA_ID_W              L"GlassXP.BgaId"
#define GXP_REG_BAR0_BASE_W           L"GlassXP.Bar0Base"
#define GXP_REG_BAR0_LEN_W            L"GlassXP.Bar0Length"
#define GXP_REG_BGA_MEM_W             L"GlassXP.BgaMemBytes"
#define GXP_REG_APERTURE_W            L"GlassXP.VerifiedApertureBytes"
#define GXP_REG_MODE_COUNT_W          L"GlassXP.ModeCount"
#define GXP_REG_DRV_VER_W             L"GlassXP.DriverVersion"

#define GXP_REG_BGA_ID_A              "GlassXP.BgaId"
#define GXP_REG_BAR0_BASE_A           "GlassXP.Bar0Base"
#define GXP_REG_BAR0_LEN_A            "GlassXP.Bar0Length"
#define GXP_REG_BGA_MEM_A             "GlassXP.BgaMemBytes"
#define GXP_REG_APERTURE_A            "GlassXP.VerifiedApertureBytes"
#define GXP_REG_MODE_COUNT_A          "GlassXP.ModeCount"
#define GXP_REG_DRV_VER_A             "GlassXP.DriverVersion"

#define GXP_DRIVER_VERSION_W          L"1.0"
#define GXP_DRIVER_VERSION_A          "1.0"
#define GXP_SERVICE_NAME_A            "gxpvbe"

/* Safe allow-listed NT5 DPI presets */
#define GXP_DPI_MIN                   96u
#define GXP_DPI_MAX                   192u

/* Bounded mode catalog entry */
typedef struct _GXP_MODE_DESC {
    uint16_t Width;
    uint16_t Height;
    uint16_t Bpp;
    uint16_t RefreshHz;
    uint32_t Stride;
    uint32_t FrameBytes;
} GXP_MODE_DESC;

#define GXP_CATALOG_COUNT 17u
#define GXP_MAX_MODES     24u

static const GXP_MODE_DESC g_GxpModeCatalog[GXP_CATALOG_COUNT] = {
    /* 32-bpp XRGB8888 modes: zero-copy fast path in AuroraCsm CsmVgaPresentIfDirty */
    {  640u,  480u, 32u, 60u,  640u * 4u,  640u *  480u * 4u },
    {  800u,  600u, 32u, 60u,  800u * 4u,  800u *  600u * 4u },
    { 1024u,  768u, 32u, 60u, 1024u * 4u, 1024u *  768u * 4u },
    { 1280u,  800u, 32u, 60u, 1280u * 4u, 1280u *  800u * 4u },
    { 1280u, 1024u, 32u, 60u, 1280u * 4u, 1280u * 1024u * 4u },
    { 1440u,  900u, 32u, 60u, 1440u * 4u, 1440u *  900u * 4u },
    { 1600u,  900u, 32u, 60u, 1600u * 4u, 1600u *  900u * 4u },
    { 1680u, 1050u, 32u, 60u, 1680u * 4u, 1680u * 1050u * 4u },
    { 1728u, 1117u, 32u, 60u, 1728u * 4u, 1728u * 1117u * 4u }, /* 1/2 J516c Retina (2x integer) */
    { 1920u, 1080u, 32u, 60u, 1920u * 4u, 1920u * 1080u * 4u },
    { 1920u, 1200u, 32u, 60u, 1920u * 4u, 1920u * 1200u * 4u },
    { 2560u, 1600u, 32u, 60u, 2560u * 4u, 2560u * 1600u * 4u },
    { 3456u, 2234u, 32u, 60u, 3456u * 4u, 3456u * 2234u * 4u }, /* Native J516c (32 MiB only) */
    /* 16-bpp RGB565 modes: bounded to <= 1280x1024 so RenderBuf never drops frames */
    {  640u,  480u, 16u, 60u,  640u * 2u,  640u *  480u * 2u },
    {  800u,  600u, 16u, 60u,  800u * 2u,  800u *  600u * 2u },
    { 1024u,  768u, 16u, 60u, 1024u * 2u, 1024u *  768u * 2u },
    { 1280u, 1024u, 16u, 60u, 1280u * 2u, 1280u * 1024u * 2u }
};

static inline int
GxpModeAllowedForAperture(uint32_t width, uint32_t height, uint32_t bpp, uint32_t apertureBytes)
{
    uint64_t bytesPerPixel;
    uint64_t totalBytes;

    if (apertureBytes < GXP_MIN_APERTURE_BYTES || apertureBytes > GXP_MAX_APERTURE_BYTES) {
        return 0;
    }
    if (width < GXP_MIN_WIDTH || width > GXP_MAX_WIDTH || (width & 7u) != 0u) {
        return 0;
    }
    if (height < GXP_MIN_HEIGHT || height > GXP_MAX_HEIGHT) {
        return 0;
    }
    if (bpp == 32u) {
        bytesPerPixel = 4u;
    } else if (bpp == 16u) {
        if (width > GXP_MAX_16BPP_WIDTH || height > GXP_MAX_16BPP_HEIGHT) {
            return 0;
        }
        bytesPerPixel = 2u;
    } else {
        return 0;
    }

    totalBytes = (uint64_t)width * (uint64_t)height * bytesPerPixel;
    if (totalBytes == 0u || totalBytes > (uint64_t)apertureBytes) {
        return 0;
    }
    return 1;
}

static inline uint32_t
GxpBuildBoundedModeTable(uint32_t apertureBytes, GXP_MODE_DESC *outModes, uint32_t maxModes)
{
    uint32_t i;
    uint32_t count = 0u;

    if (!outModes || maxModes == 0u) {
        return 0u;
    }
    for (i = 0u; i < GXP_CATALOG_COUNT && count < maxModes; i++) {
        const GXP_MODE_DESC *m = &g_GxpModeCatalog[i];
        if (GxpModeAllowedForAperture(m->Width, m->Height, m->Bpp, apertureBytes)) {
            outModes[count++] = *m;
        }
    }
    return count;
}

static inline int
GxpIsAllowedDpi(uint32_t dpi)
{
    return dpi == 96u || dpi == 120u || dpi == 144u || dpi == 192u;
}

#endif /* GLASSXP_DISPLAY_ABI_H */
