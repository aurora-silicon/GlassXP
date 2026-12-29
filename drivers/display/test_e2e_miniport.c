/*
 * Host End-to-End Emulation Harness for gxpvbe.c (AuroraCsm + Win2K/WinXP VideoPort)
 *
 * Compiles and drives the unmodified gxpvbe.c miniport across all failure modes
 * documented in FAILURES.md:
 *   - Win2K SP4 WXP->W2K HwInitDataSize fallback + P6CACHE retry + 16 MiB aperture
 *   - WinXP SP3 32 MiB J516c Retina aperture + 3456x2234x32 + registry telemetry
 *   - Mismatched BAR0 vs BGA[10] aperture clamping (both directions)
 *   - Wrong PCI ID, BAR0 mismatch, BGA port conflict, missing BGA, bad BGA[10] + zero leaks
 *   - Power suspend/resume restore, malformed VRP / out-of-range ModeIndex rejection
 *   - IOCTL_VIDEO_RESET_DEVICE (BGA off + INT10 mode 3) and HwResetHw (BGA off + return FALSE)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GXP_HOST_TEST 1
#include "gxpvbe.c"

typedef struct {
    char     name[64];
    uint32_t u32;
    uint32_t len;
    int      is_u32;
} MockRegEntry;

typedef struct {
    /* OS VideoPort behavior */
    int is_win2k;
    int reject_p6cache;
    int include_bga_in_pnp;
    int verify_bga_fails;

    /* PCI config space */
    GXP_PCI_HEADER pci;
    VIDEO_ACCESS_RANGE pnp_ranges[GXP_MAX_ACCESS_RANGES];
    ULONG pnp_range_count;

    /* Emulated AuroraCsm Bochs BGA state */
    USHORT bga_id;
    USHORT bga_mem_64k;
    USHORT bga_index;
    USHORT bga_regs[16];
    int    bga_port_accesses;
    int    bga_disable_before_prog_ok;
    int    bga_prog_violated;

    /* Mapping and leak counters */
    int    active_dev_bases;
    int    active_fb_maps;
    ULONG  last_map_len;
    ULONG  last_map_in_io;
    int    p6cache_attempts;
    int    p6cache_short_map;
    int    int10_mode3_calls;
    int    verify_ranges_count;
    int    verify_had_bar0;
    int    verify_had_bga;

    /* Registry parameters written by miniport */
    MockRegEntry reg[32];
    int          reg_count;

    /* Captured DriverEntry registration */
    VIDEO_HW_INITIALIZATION_DATA init_data;
    int    init_calls;
    ULONG  accepted_init_size;
} MockEnv;

static MockEnv g_env;
static UCHAR g_fake_io_space[16];
static UCHAR g_fake_fb_base[64];

static void
MockReset(void)
{
    memset(&g_env, 0, sizeof(g_env));
    g_env.bga_id = 0xB0C5u;
    g_env.bga_mem_64k = 256u; /* 16 MiB */
    g_env.bga_disable_before_prog_ok = 1;

    g_env.pci.VendorID   = 0x1234u;
    g_env.pci.DeviceID   = 0x1111u;
    g_env.pci.Command    = 0x0003u;
    g_env.pci.RevisionID = 0x02u;
    g_env.pci.BaseClass  = 0x03u;
    g_env.pci.SubClass   = 0x00u;
    g_env.pci.HeaderType = 0x00u;
    g_env.pci.Bar[0]     = 0xE0000008u; /* 0xE0000000 prefetchable 32-bit */
    g_env.pci.SubVendorID = 0x1AF4u;
    g_env.pci.SubSystemID = 0x1100u;

    /* Default PnP ranges: legacy VGA + BAR0 + BGA I/O */
    g_env.pnp_ranges[0].RangeStart.LowPart = 0x000A0000u;
    g_env.pnp_ranges[0].RangeLength        = 0x00020000u;
    g_env.pnp_ranges[0].RangeInIoSpace     = 0u;

    g_env.pnp_ranges[1].RangeStart.LowPart = 0xE0000000u;
    g_env.pnp_ranges[1].RangeLength        = 0x01000000u; /* 16 MiB */
    g_env.pnp_ranges[1].RangeInIoSpace     = 0u;

    g_env.pnp_ranges[2].RangeStart.LowPart = 0x01CEu;
    g_env.pnp_ranges[2].RangeLength        = 3u;
    g_env.pnp_ranges[2].RangeInIoSpace     = 1u;

    g_env.pnp_range_count = 3u;
    g_env.include_bga_in_pnp = 1;
}

ULONG
VideoPortInitialize(PVOID c1, PVOID c2, PVIDEO_HW_INITIALIZATION_DATA data, PVOID ctx)
{
    (void)c1; (void)c2; (void)ctx;
    g_env.init_calls++;
    if (g_env.is_win2k && data->HwInitDataSize > SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA) {
        return STATUS_REVISION_MISMATCH;
    }
    g_env.accepted_init_size = data->HwInitDataSize;
    g_env.init_data = *data;
    return NO_ERROR;
}

VOID
VideoPortZeroMemory(PVOID dst, ULONG len)
{
    memset(dst, 0, len);
}

ULONG
VideoPortGetBusData(PVOID ext, BUS_DATA_TYPE type, ULONG slot, PVOID buf, ULONG off, ULONG len)
{
    (void)ext; (void)slot;
    if (type != PCIConfiguration || off + len > sizeof(g_env.pci)) {
        return 0u;
    }
    memcpy(buf, ((const UCHAR *)&g_env.pci) + off, len);
    return len;
}

VP_STATUS
VideoPortGetAccessRanges(PVOID ext, ULONG nReq, PVOID req, ULONG nOut,
                         PVIDEO_ACCESS_RANGE out, PVOID vid, PVOID did, PULONG slot)
{
    ULONG i, dst = 0u;
    (void)ext; (void)nReq; (void)req; (void)vid; (void)did; (void)slot;
    for (i = 0u; i < g_env.pnp_range_count && dst < nOut; i++) {
        if (!g_env.include_bga_in_pnp && g_env.pnp_ranges[i].RangeInIoSpace &&
            g_env.pnp_ranges[i].RangeStart.LowPart == GXP_BGA_IO_BASE) {
            continue;
        }
        out[dst++] = g_env.pnp_ranges[i];
    }
    return NO_ERROR;
}

VP_STATUS
VideoPortVerifyAccessRanges(PVOID ext, ULONG n, PVIDEO_ACCESS_RANGE ranges)
{
    ULONG i;
    (void)ext;
    g_env.verify_ranges_count = (int)n;
    g_env.verify_had_bar0 = 0;
    g_env.verify_had_bga = 0;
    for (i = 0u; i < n && ranges; i++) {
        if ((ranges[i].RangeInIoSpace & VIDEO_MEMORY_SPACE_IO) == 0u &&
            ranges[i].RangeStart.LowPart == (g_env.pci.Bar[0] & ~0x0Fu)) {
            g_env.verify_had_bar0 = 1;
        }
        if ((ranges[i].RangeInIoSpace & VIDEO_MEMORY_SPACE_IO) != 0u &&
            ranges[i].RangeStart.LowPart == GXP_BGA_IO_BASE &&
            ranges[i].RangeLength == GXP_BGA_IO_LEN) {
            g_env.verify_had_bga = 1;
        }
    }
    if (g_env.verify_bga_fails) {
        return ERROR_INVALID_PARAMETER;
    }
    return NO_ERROR;
}

PVOID
VideoPortGetDeviceBase(PVOID ext, PHYSICAL_ADDRESS phys, ULONG len, UCHAR inIo)
{
    (void)ext;
    if (!inIo || phys.HighPart != 0 || phys.LowPart != GXP_BGA_IO_BASE || len != GXP_BGA_IO_LEN) {
        return NULL;
    }
    g_env.active_dev_bases++;
    return g_fake_io_space;
}

VOID
VideoPortFreeDeviceBase(PVOID ext, PVOID base)
{
    (void)ext;
    if (base == g_fake_io_space && g_env.active_dev_bases > 0) {
        g_env.active_dev_bases--;
    }
}

VP_STATUS
VideoPortMapMemory(PVOID ext, PHYSICAL_ADDRESS phys, PULONG len, PULONG inIo, PVOID *va)
{
    (void)ext;
    if (!len || !inIo || !va || phys.HighPart != 0 || phys.LowPart != (g_env.pci.Bar[0] & ~0x0Fu)) {
        return ERROR_INVALID_PARAMETER;
    }
    if ((*inIo & VIDEO_MEMORY_SPACE_P6CACHE) != 0u) {
        g_env.p6cache_attempts++;
        if (g_env.reject_p6cache) {
            return ERROR_INVALID_PARAMETER;
        }
        if (g_env.p6cache_short_map) {
            *len = GXP_PAGE_SIZE;
            g_env.active_fb_maps++;
            *va = g_fake_fb_base;
            return NO_ERROR;
        }
    }
    if (*len == 0u || *len > g_env.pnp_ranges[1].RangeLength) {
        return ERROR_INVALID_PARAMETER;
    }
    g_env.last_map_len = *len;
    g_env.last_map_in_io = *inIo;
    g_env.active_fb_maps++;
    *va = g_fake_fb_base;
    return NO_ERROR;
}

VP_STATUS
VideoPortUnmapMemory(PVOID ext, PVOID va, HANDLE proc)
{
    (void)ext; (void)proc;
    if (va != g_fake_fb_base || g_env.active_fb_maps <= 0) {
        return ERROR_INVALID_PARAMETER;
    }
    g_env.active_fb_maps--;
    return NO_ERROR;
}

USHORT
VideoPortReadPortUshort(PUSHORT port)
{
    ptrdiff_t off = (const UCHAR *)port - g_fake_io_space;
    g_env.bga_port_accesses++;
    if (off == GXP_BGA_OFF_INDEX) {
        return g_env.bga_index;
    }
    if (off == GXP_BGA_OFF_DATA) {
        if (g_env.bga_index == GXP_BGA_REG_ID) {
            return g_env.bga_id;
        }
        if (g_env.bga_index == GXP_BGA_REG_VIDEO_MEM_64K) {
            return g_env.bga_mem_64k;
        }
        if (g_env.bga_index < 16u) {
            return g_env.bga_regs[g_env.bga_index];
        }
    }
    return 0xFFFFu;
}

VOID
VideoPortWritePortUshort(PUSHORT port, USHORT val)
{
    ptrdiff_t off = (const UCHAR *)port - g_fake_io_space;
    g_env.bga_port_accesses++;
    if (off == GXP_BGA_OFF_INDEX) {
        g_env.bga_index = val;
        return;
    }
    if (off == GXP_BGA_OFF_DATA && g_env.bga_index < 16u) {
        /* AuroraCsm contract: XRES/YRES/BPP must only be programmed while BGA is disabled */
        if ((g_env.bga_index == GXP_BGA_REG_XRES ||
             g_env.bga_index == GXP_BGA_REG_YRES ||
             g_env.bga_index == GXP_BGA_REG_BPP) &&
            (g_env.bga_regs[GXP_BGA_REG_ENABLE] & GXP_BGA_ENABLE_ON) != 0u) {
            g_env.bga_prog_violated = 1;
        }
        if (g_env.bga_index == GXP_BGA_REG_ID) {
            g_env.bga_regs[0] = g_env.bga_id;
        } else {
            g_env.bga_regs[g_env.bga_index] = val;
        }
    }
}

VP_STATUS
VideoPortSetRegistryParameters(PVOID ext, PWSTR name, PVOID data, ULONG len)
{
    MockRegEntry *e;
    ULONG i = 0u;
    (void)ext;
    if (g_env.reg_count >= 32) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    e = &g_env.reg[g_env.reg_count++];
    memset(e, 0, sizeof(*e));
    while (name[i] != 0u && i + 1u < sizeof(e->name)) {
        e->name[i] = (char)(name[i] & 0x7Fu);
        i++;
    }
    e->len = len;
    if (len == 4u) {
        memcpy(&e->u32, data, 4u);
        e->is_u32 = 1;
    }
    return NO_ERROR;
}

VP_STATUS
VideoPortInt10(PVOID ext, PVIDEO_X86_BIOS_ARGUMENTS args)
{
    (void)ext;
    if (args && (args->Eax & 0xFFFFu) == 0x0003u) {
        g_env.int10_mode3_calls++;
    }
    return NO_ERROR;
}

static int
FindRegU32(const char *name, uint32_t *out)
{
    int i;
    for (i = 0; i < g_env.reg_count; i++) {
        if (strcmp(g_env.reg[i].name, name) == 0 && g_env.reg[i].is_u32) {
            *out = g_env.reg[i].u32;
            return 1;
        }
    }
    return 0;
}

static int
DoIoctl(PGXP_VBE_EXT ext, ULONG code, PVOID inBuf, ULONG inLen, PVOID outBuf, ULONG outLen,
        VP_STATUS *statusOut, ULONG_PTR *infoOut)
{
    STATUS_BLOCK sb;
    VIDEO_REQUEST_PACKET vrp;
    BOOLEAN ok;
    memset(&sb, 0, sizeof(sb));
    memset(&vrp, 0, sizeof(vrp));
    vrp.IoControlCode      = code;
    vrp.StatusBlock        = &sb;
    vrp.InputBuffer        = inBuf;
    vrp.InputBufferLength  = inLen;
    vrp.OutputBuffer       = outBuf;
    vrp.OutputBufferLength = outLen;
    ok = g_env.init_data.HwStartIO(ext, &vrp);
    if (statusOut) *statusOut = sb.Status;
    if (infoOut) *infoOut = sb.Information;
    return ok ? 1 : 0;
}

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __func__, __LINE__, msg); \
        return 1; \
    } \
} while (0)

static int
TestWin2K16MBaseline(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;
    VIDEO_NUM_MODES numModes;
    VIDEO_MODE_INFORMATION modes[GXP_MAX_MODES];
    VIDEO_MODE_INFORMATION curMode;
    VIDEO_MODE setReq;
    VIDEO_MEMORY vidMem;
    VIDEO_MEMORY_INFORMATION memInfo;
    VP_STATUS st = 0;
    ULONG_PTR info = 0u;
    uint32_t regAperture = 0u, regBgaId = 0u;
    ULONG i;
    int found1728 = -1, found3456 = -1;

    MockReset();
    g_env.is_win2k = 1;
    g_env.reject_p6cache = 1; /* Simulate Win2K without P6CACHE write-combining */

    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry Win2K fallback must succeed");
    CHECK(g_env.init_calls == 2, "DriverEntry must try WXP then fall back to W2K");
    CHECK(g_env.accepted_init_size == SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA, "Accepted W2K size");

    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR,
          "HwFindAdapter 16MiB must succeed");
    CHECK(again == 0u, "Again must be cleared");
    CHECK(g_env.init_data.HwInitialize(&ext) == TRUE, "HwInitialize must succeed");

    CHECK(FindRegU32(GXP_REG_APERTURE_A, &regAperture) && regAperture == GXP_BASE_LFB_BYTES,
          "Published aperture must equal 16 MiB");
    CHECK(FindRegU32(GXP_REG_BGA_ID_A, &regBgaId) && regBgaId == 0xB0C5u,
          "Published BGA ID must equal 0xB0C5");

    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0u,
                  &numModes, sizeof(numModes), &st, &info) && st == NO_ERROR,
          "QUERY_NUM_AVAIL_MODES must succeed");
    CHECK(numModes.NumModes == 16u, "16 MiB baseline must expose 16 modes (all except 3456x2234)");
    CHECK(numModes.ModeInformationLength == sizeof(VIDEO_MODE_INFORMATION), "Mode info size");

    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0u,
                  modes, sizeof(modes), &st, &info) && st == NO_ERROR,
          "QUERY_AVAIL_MODES must succeed");
    for (i = 0u; i < numModes.NumModes; i++) {
        uint64_t bytes = (uint64_t)modes[i].ScreenStride * modes[i].VisScreenHeight;
        CHECK(bytes <= GXP_BASE_LFB_BYTES, "Every mode must fit 16 MiB aperture");
        if (modes[i].BitsPerPlane == 16u) {
            CHECK(modes[i].VisScreenWidth <= 1280u && modes[i].VisScreenHeight <= 1024u,
                  "16-bpp modes must stay <= 1280x1024 for AuroraCsm RenderBuf");
        }
        if (modes[i].VisScreenWidth == 1728u && modes[i].VisScreenHeight == 1117u &&
            modes[i].BitsPerPlane == 32u) {
            found1728 = (int)i;
        }
        if (modes[i].VisScreenWidth == 3456u && modes[i].VisScreenHeight == 2234u) {
            found3456 = (int)i;
        }
    }
    CHECK(found1728 >= 0, "1728x1117x32 half-Retina must be available on 16 MiB");
    CHECK(found3456 < 0, "3456x2234x32 must be EXCLUDED on 16 MiB");

    /* Set 1728x1117x32 and verify clean BGA register programming */
    setReq.RequestedMode = (ULONG)found1728 | VIDEO_MODE_MAP_MEM_LINEAR;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == NO_ERROR,
          "SET_CURRENT_MODE 1728x1117x32 must succeed");
    CHECK(!g_env.bga_prog_violated, "Must disable BGA before programming geometry");
    CHECK(g_env.bga_regs[GXP_BGA_REG_XRES] == 1728u &&
          g_env.bga_regs[GXP_BGA_REG_YRES] == 1117u &&
          g_env.bga_regs[GXP_BGA_REG_BPP] == 32u &&
          g_env.bga_regs[GXP_BGA_REG_XOFF] == 0u &&
          g_env.bga_regs[GXP_BGA_REG_YOFF] == 0u &&
          g_env.bga_regs[GXP_BGA_REG_ENABLE] == (GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB),
          "BGA registers must match zero-copy 32bpp LFB contract");

    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_CURRENT_MODE, NULL, 0u,
                  &curMode, sizeof(curMode), &st, &info) && st == NO_ERROR,
          "QUERY_CURRENT_MODE must succeed");
    CHECK(curMode.VisScreenWidth == 1728u && curMode.VisScreenHeight == 1117u, "Current mode matches");

    /* Map video memory with simulated Win2K P6CACHE rejection -> verify fallback retry */
    vidMem.RequestedVirtualAddress = NULL;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &vidMem, sizeof(vidMem),
                  &memInfo, sizeof(memInfo), &st, &info) && st == NO_ERROR,
          "MAP_VIDEO_MEMORY must succeed after P6CACHE fallback");
    CHECK(g_env.p6cache_attempts == 1, "Must attempt P6CACHE first");
    CHECK(g_env.last_map_in_io == VIDEO_MEMORY_SPACE_MEMORY, "Must fall back to plain memory");
    CHECK(memInfo.FrameBufferLength >= 1728u * 1117u * 4u &&
          memInfo.FrameBufferLength <= GXP_BASE_LFB_BYTES,
          "Mapped length must cover frame and stay <= 16 MiB");

    vidMem.RequestedVirtualAddress = memInfo.VideoRamBase;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &vidMem, sizeof(vidMem),
                  NULL, 0u, &st, &info) && st == NO_ERROR,
          "UNMAP_VIDEO_MEMORY must succeed");
    CHECK(g_env.active_fb_maps == 0, "Zero leaked FB maps");

    /* Reset device + HwResetHw */
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_RESET_DEVICE, NULL, 0u, NULL, 0u, &st, &info) && st == NO_ERROR,
          "RESET_DEVICE must succeed");
    CHECK(g_env.bga_regs[GXP_BGA_REG_ENABLE] == 0u, "RESET_DEVICE must disable BGA");
    CHECK(g_env.int10_mode3_calls == 1, "RESET_DEVICE must restore VGA Mode 3 via INT10");

    /* Re-enable mode then verify HwResetHw disables BGA and returns FALSE for HAL */
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == NO_ERROR, "Re-set mode");
    CHECK(g_env.init_data.HwResetHw(&ext, 80u, 25u) == FALSE,
          "HwResetHw must return FALSE so HAL runs INT10 Mode 3");
    CHECK(g_env.bga_regs[GXP_BGA_REG_ENABLE] == 0u, "HwResetHw must disable BGA");

    return 0;
}

static int
TestWinXP32MRetina(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;
    VIDEO_NUM_MODES numModes;
    VIDEO_MODE_INFORMATION modes[GXP_MAX_MODES];
    VIDEO_MODE setReq;
    VIDEO_MEMORY vidMem;
    VIDEO_MEMORY_INFORMATION memInfo;
    VP_STATUS st = 0;
    ULONG_PTR info = 0u;
    uint32_t regAperture = 0u;
    ULONG i;
    int found3456 = -1;

    MockReset();
    g_env.is_win2k = 0;
    g_env.pnp_ranges[1].RangeLength = GXP_PANEL_LFB_BYTES; /* 32 MiB */
    /* WinXP videoprt sets VIDEO_MEMORY_SPACE_P6CACHE (0x08) on prefetchable BAR0 */
    g_env.pnp_ranges[1].RangeInIoSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE;
    g_env.bga_mem_64k = 512u; /* 32 MiB */

    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry WinXP must succeed");
    CHECK(g_env.init_calls == 1, "WinXP accepts WXP size on first call");
    CHECK(g_env.accepted_init_size == SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA, "Accepted WXP size");

    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR,
          "HwFindAdapter 32MiB must succeed");
    CHECK(FindRegU32(GXP_REG_APERTURE_A, &regAperture) && regAperture == GXP_PANEL_LFB_BYTES,
          "Published aperture must equal 32 MiB");

    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0u,
                  &numModes, sizeof(numModes), &st, &info) && st == NO_ERROR, "Query count");
    CHECK(numModes.NumModes == 17u, "32 MiB aperture must expose all 17 modes including 3456x2234");

    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0u,
                  modes, sizeof(modes), &st, &info) && st == NO_ERROR, "Query modes");
    for (i = 0u; i < numModes.NumModes; i++) {
        if (modes[i].VisScreenWidth == 3456u && modes[i].VisScreenHeight == 2234u &&
            modes[i].BitsPerPlane == 32u) {
            found3456 = (int)i;
        }
    }
    CHECK(found3456 >= 0, "3456x2234x32 must be present on verified 32 MiB aperture");

    setReq.RequestedMode = (ULONG)found3456;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == NO_ERROR,
          "SET_CURRENT_MODE 3456x2234x32 must succeed");

    vidMem.RequestedVirtualAddress = NULL;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &vidMem, sizeof(vidMem),
                  &memInfo, sizeof(memInfo), &st, &info) && st == NO_ERROR,
          "MAP_VIDEO_MEMORY 3456x2234x32 must succeed");
    CHECK(memInfo.FrameBufferLength >= GXP_J516C_NATIVE_BYTES &&
          memInfo.FrameBufferLength <= GXP_PANEL_LFB_BYTES,
          "Mapped 3456x2234 frame must stay <= 32 MiB");
    CHECK((g_env.last_map_in_io & VIDEO_MEMORY_SPACE_P6CACHE) != 0u,
          "WinXP uses P6CACHE write-combining when supported");

    return 0;
}

static int
TestMismatchedApertureClamping(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;

    /* Case A: BAR0 = 32 MiB, BGA[10] = 16 MiB -> must clamp to 16 MiB */
    MockReset();
    g_env.pnp_ranges[1].RangeLength = GXP_PANEL_LFB_BYTES;
    g_env.bga_mem_64k = 256u;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR, "FindAdapter A");
    CHECK(ext.VerifiedApertureBytes == GXP_BASE_LFB_BYTES, "Must clamp BAR0 32M to BGA 16M");
    CHECK(ext.NumModes == 16u, "Must exclude 3456x2234x32 when BGA[10] is 16M");

    /* Case B: BAR0 = 16 MiB, BGA[10] = 32 MiB -> must clamp to 16 MiB */
    MockReset();
    g_env.pnp_ranges[1].RangeLength = GXP_BASE_LFB_BYTES;
    g_env.bga_mem_64k = 512u;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR, "FindAdapter B");
    CHECK(ext.VerifiedApertureBytes == GXP_BASE_LFB_BYTES, "Must clamp BGA 32M to BAR0 16M");
    CHECK(ext.NumModes == 16u, "Must exclude 3456x2234x32 when BAR0 is 16M");

    return 0;
}

static int
TestBadHardwareRefusalAndNoLeaks(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;

    /* 1. Wrong PCI VID/DID -> refuse with ZERO I/O port accesses */
    MockReset();
    g_env.pci.VendorID = 0x8086u;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == ERROR_DEV_NOT_EXIST,
          "Wrong PCI VID must be refused");
    CHECK(g_env.bga_port_accesses == 0 && g_env.active_dev_bases == 0,
          "Zero port accesses or leaks on wrong PCI VID");

    /* 2. BGA I/O range conflict when not in PnP ranges -> refuse with ZERO port accesses */
    MockReset();
    g_env.include_bga_in_pnp = 0;
    g_env.verify_bga_fails = 1;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == ERROR_DEV_NOT_EXIST,
          "Conflicting BGA I/O port must be refused");
    CHECK(g_env.bga_port_accesses == 0 && g_env.active_dev_bases == 0,
          "Zero port accesses or leaks on I/O range conflict");

    /* 3. Missing BGA hardware (ID=0xFFFF) -> refuse and free BgaPortBase */
    MockReset();
    g_env.bga_id = 0xFFFFu;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == ERROR_DEV_NOT_EXIST,
          "Invalid BGA ID 0xFFFF must be refused");
    CHECK(g_env.active_dev_bases == 0, "Must free BgaPortBase on bad BGA ID");

    /* 4. Zero BGA[10] video memory -> refuse and free BgaPortBase */
    MockReset();
    g_env.bga_mem_64k = 0u;
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == ERROR_DEV_NOT_EXIST,
          "Zero BGA[10] memory must be refused");
    CHECK(g_env.active_dev_bases == 0, "Must free BgaPortBase on zero BGA[10]");

    /* 5. PnP BAR0 base mismatch -> refuse with zero port accesses */
    MockReset();
    g_env.pnp_ranges[1].RangeStart.LowPart = 0xD0000000u; /* mismatches pci.Bar[0]=0xE0000000 */
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == ERROR_DEV_NOT_EXIST,
          "Mismatched BAR0 base must be refused");
    CHECK(g_env.bga_port_accesses == 0 && g_env.active_dev_bases == 0,
          "Zero port accesses on BAR0 mismatch");

    return 0;
}

static int
TestPowerAndMalformedVrps(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;
    VIDEO_MODE setReq;
    VIDEO_POWER_MANAGEMENT pm;
    VIDEO_CHILD_ENUM_INFO childEnum;
    VIDEO_CHILD_TYPE childType;
    ULONG uid = 0u, unused = 0u;
    VP_STATUS st = 0;
    ULONG_PTR info = 0u;
    UCHAR tinyBuf[2];

    MockReset();
    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry");
    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR, "FindAdapter");

    /* Child enum must return NO_MORE_DEVICES to avoid EDID mode pruning */
    memset(&childEnum, 0, sizeof(childEnum));
    CHECK(g_env.init_data.HwGetVideoChildDescriptor(&ext, &childEnum, &childType, NULL, &uid, &unused)
          == VIDEO_ENUM_NO_MORE_DEVICES,
          "Child enum must return VIDEO_ENUM_NO_MORE_DEVICES");

    /* Undersized output buffer rejected */
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0u,
                  tinyBuf, sizeof(tinyBuf), &st, &info) && st == ERROR_INSUFFICIENT_BUFFER,
          "Undersized QUERY_NUM_AVAIL_MODES rejected");

    /* Out-of-range mode index rejected */
    setReq.RequestedMode = 999u;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == ERROR_INVALID_PARAMETER,
          "Out-of-range ModeIndex rejected");

    /* Valid mode set followed by suspend/resume restores mode with NOCLEAR */
    setReq.RequestedMode = 2u; /* 1024x768x32 */
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == NO_ERROR, "Set mode 2");

    pm.Length = sizeof(pm);
    pm.DPMSVersion = 0x0100u;
    pm.PowerState = VideoPowerOff;
    CHECK(g_env.init_data.HwSetPowerState(&ext, DISPLAY_ADAPTER_HW_ID, &pm) == NO_ERROR, "Power off");

    /* Simulate firmware clearing BGA regs during suspend */
    g_env.bga_regs[GXP_BGA_REG_ENABLE] = 0u;
    g_env.bga_regs[GXP_BGA_REG_XRES] = 0u;

    pm.PowerState = VideoPowerOn;
    CHECK(g_env.init_data.HwSetPowerState(&ext, DISPLAY_ADAPTER_HW_ID, &pm) == NO_ERROR, "Power on");
    CHECK(g_env.bga_regs[GXP_BGA_REG_XRES] == 1024u &&
          g_env.bga_regs[GXP_BGA_REG_YRES] == 768u &&
          (g_env.bga_regs[GXP_BGA_REG_ENABLE] & (GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB | GXP_BGA_ENABLE_NOCLEAR)) ==
          (GXP_BGA_ENABLE_ON | GXP_BGA_ENABLE_LFB | GXP_BGA_ENABLE_NOCLEAR),
          "Resume must reprogram active mode with NOCLEAR");

    return 0;
}

static int
TestWinXpPrefetchableBar0AndFallbackPaths(void)
{
    GXP_VBE_EXT ext;
    VIDEO_PORT_CONFIG_INFO cfg;
    UCHAR again = 1u;
    VIDEO_MODE setReq;
    VIDEO_MEMORY vidMem;
    VIDEO_MEMORY_INFORMATION memInfo;
    VP_STATUS st = 0;
    ULONG_PTR info = 0u;

    /* WinXP prefetchable BAR0 (P6CACHE flag in RangeInIoSpace) + PnP omits BGA I/O */
    MockReset();
    g_env.is_win2k = 0;
    g_env.pnp_ranges[1].RangeInIoSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE;
    g_env.include_bga_in_pnp = 0;
    g_env.verify_bga_fails = 0;
    g_env.p6cache_short_map = 1;

    CHECK(DriverEntry(NULL, NULL) == NO_ERROR, "DriverEntry WinXP");
    memset(&cfg, 0, sizeof(cfg));
    cfg.Length = sizeof(cfg);
    CHECK(g_env.init_data.HwFindAdapter(&ext, NULL, NULL, &cfg, &again) == NO_ERROR,
          "WinXP FindAdapter must accept prefetchable P6CACHE BAR0 and verify BAR0+BGA");
    CHECK(g_env.verify_ranges_count == 2 && g_env.verify_had_bar0 && g_env.verify_had_bga,
          "VideoPortVerifyAccessRanges must preserve BAR0 alongside BGA I/O");

    /* Set 1728x1117x32 and confirm short P6CACHE map unmaps cleanly and falls back to plain memory */
    setReq.RequestedMode = 8u; /* 1728x1117x32 */
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_SET_CURRENT_MODE, &setReq, sizeof(setReq),
                  NULL, 0u, &st, &info) && st == NO_ERROR, "Set 1728x1117x32");

    vidMem.RequestedVirtualAddress = NULL;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &vidMem, sizeof(vidMem),
                  &memInfo, sizeof(memInfo), &st, &info) && st == NO_ERROR,
          "Short P6CACHE map must unmap and retry plain memory");
    CHECK(g_env.active_fb_maps == 1, "Short P6CACHE map must not leak");
    CHECK(g_env.last_map_in_io == VIDEO_MEMORY_SPACE_MEMORY, "Fallback used plain memory");
    CHECK(memInfo.FrameBufferLength >= 1728u * 1117u * 4u, "Full frame mapped");

    vidMem.RequestedVirtualAddress = memInfo.VideoRamBase;
    CHECK(DoIoctl(&ext, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &vidMem, sizeof(vidMem),
                  NULL, 0u, &st, &info) && st == NO_ERROR, "Unmap FB");
    CHECK(g_env.active_fb_maps == 0, "Zero leaked FB maps");

    return 0;
}

int
main(void)
{
    if (TestWin2K16MBaseline()) return 1;
    if (TestWinXP32MRetina()) return 1;
    if (TestWinXpPrefetchableBar0AndFallbackPaths()) return 1;
    if (TestMismatchedApertureClamping()) return 1;
    if (TestBadHardwareRefusalAndNoLeaks()) return 1;
    if (TestPowerAndMalformedVrps()) return 1;
    printf("{\"harness\":\"test_e2e_miniport\",\"status\":\"PASS\",\"scenarios\":["
           "\"win2k_16m_baseline\",\"winxp_32m_retina\",\"winxp_prefetchable_bar0_and_fallback\","
           "\"mismatched_aperture_clamp\",\"bad_hardware_refusal_no_leak\",\"power_and_malformed_vrp\"]}\n");
    return 0;
}
