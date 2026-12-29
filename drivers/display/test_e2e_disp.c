/*
 * Host End-to-End Emulation Harness for gxpdisp.c (NT 5.0 Win2K SP4 & NT 5.1 WinXP SP3)
 *
 * Drives unmodified gxpdisp.c across all failure modes documented in FAILURES.md:
 *   1. status & driver integration (Win2K SP4 inbox + WinXP SP3 gxpvbe 32MiB telemetry + hazards)
 *   2. modes enumeration (aperture tags + J516c Retina recommendations)
 *   3. Safe Mode refusal & explicit /allow-safemode opt-in
 *   4. Live mode test with /probe + guaranteed auto-revert (zero registry writes)
 *   5. /persist safety: non-interactive refusal, cancel, timeout, interactive 'Y' commit, aperture block
 *   6. NT5 DPI backup, repeat set (preserving original baseline), exact restore (deleting absent keys),
 *      non-admin HKLM access-denied refusal, and partial-write rollback
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GXP_DISP_HOST_TEST 1
#include "gxpdisp.c"

typedef struct {
    HKEY   root;
    char   path[256];
    char   name[64];
    DWORD  type;
    BYTE   data[512];
    DWORD  len;
    int    used;
} SimRegVal;

typedef struct {
    HKEY root;
    char path[256];
    int  used;
} SimRegKey;

typedef struct {
    char cmdline[512];
    char stdout_buf[32768];
    DWORD stdout_len;
    char file_buf[32768];
    DWORD file_len;
    char file_path[256];

    /* Simulated OS + Display state */
    OSVERSIONINFOA osvi;
    int safe_mode;
    int monitors;

    DISPLAY_DEVICEA adapter;
    int has_adapter;

    DEVMODEA modes[32];
    DWORD mode_count;
    DEVMODEA cur_mode;
    DEVMODEA reg_mode;

    int dpi_gdi_x;
    int dpi_gdi_y;
    POINT cursor;
    COLORREF corner_px[4];
    int pixel_fail;

    /* Console simulation */
    int console_interactive;
    char console_key;
    WORD console_vk;
    int console_send_key;
    DWORD tick_ms;

    /* Files in C:\WINNT\system32 */
    int file_gxpvbe_sys;
    int file_framebuf_dll;
    int file_vga_sys;
    int file_vgasave_sys;

    /* SCM service simulation */
    int svc_gxpvbe_present;
    DWORD svc_gxpvbe_state;
    DWORD svc_gxpvbe_start;

    /* Metrics simulation */
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;

    /* Fault injection */
    int hklm_write_denied;
    int hkcu_write_fail;
    int cds_persist_calls;
    int cds_temp_calls;
    int cds_test_calls;
    int cds_test_reject_1728;
    int cds_test_reject_all;
    int cds_switch_fail;
    int cds_switch_restart;
    int cds_restore_fail;
    int cds_restore_reject_zero_hz;
    int gdi_live_mismatch;
    int pixel_mismatch;
    int rgb565_quantize;
    int hold_drift_after_ms;
    int unexpected_persist_on_temp;
    int stdin_touched;
    DWORD initial_w;
    DWORD initial_h;
    DWORD initial_bpp;

    /* Registry store */
    SimRegVal reg[128];
    SimRegKey handles[32];
} SimWin32;

static SimWin32 g_sim;

static void
SimSetRegDword(HKEY root, const char *path, const char *name, DWORD val)
{
    int i, freeIdx = -1;
    for (i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            g_sim.reg[i].type = REG_DWORD;
            memcpy(g_sim.reg[i].data, &val, 4u);
            g_sim.reg[i].len = 4u;
            return;
        }
        if (!g_sim.reg[i].used && freeIdx < 0) freeIdx = i;
    }
    if (freeIdx >= 0) {
        SimRegVal *e = &g_sim.reg[freeIdx];
        memset(e, 0, sizeof(*e));
        e->used = 1;
        e->root = root;
        CopyStrSafe(e->path, sizeof(e->path), path);
        CopyStrSafe(e->name, sizeof(e->name), name);
        e->type = REG_DWORD;
        memcpy(e->data, &val, 4u);
        e->len = 4u;
    }
}

static void
SimSetRegBin4(HKEY root, const char *path, const char *name, DWORD val)
{
    SimSetRegDword(root, path, name, val);
    for (int i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            g_sim.reg[i].type = REG_BINARY;
            return;
        }
    }
}

static void
SimSetRegStr(HKEY root, const char *path, const char *name, DWORD type, const char *str)
{
    int i, freeIdx = -1;
    for (i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            freeIdx = i;
            break;
        }
        if (!g_sim.reg[i].used && freeIdx < 0) freeIdx = i;
    }
    if (freeIdx >= 0) {
        SimRegVal *e = &g_sim.reg[freeIdx];
        memset(e, 0, sizeof(*e));
        e->used = 1;
        e->root = root;
        CopyStrSafe(e->path, sizeof(e->path), path);
        CopyStrSafe(e->name, sizeof(e->name), name);
        e->type = type;
        if (type == REG_BINARY) {
            /* Store as UTF-16LE like VideoPortSetRegistryParameters */
            DWORD n = StrLenA(str);
            for (DWORD k = 0u; k <= n && (k * 2u + 1u) < sizeof(e->data); k++) {
                e->data[k * 2u] = (BYTE)str[k];
                e->data[k * 2u + 1u] = 0u;
            }
            e->len = (n + 1u) * 2u;
        } else {
            DWORD n = StrLenA(str);
            memcpy(e->data, str, n + 1u);
            e->len = n + 1u;
        }
    }
}

static int
SimGetRegDword(HKEY root, const char *path, const char *name, DWORD *out)
{
    for (int i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name) && g_sim.reg[i].len == 4u) {
            memcpy(out, g_sim.reg[i].data, 4u);
            return 1;
        }
    }
    return 0;
}

static void
SimAddMode(DWORD w, DWORD h, DWORD bpp, DWORD hz)
{
    DEVMODEA *m = &g_sim.modes[g_sim.mode_count++];
    memset(m, 0, sizeof(*m));
    m->dmSize = sizeof(*m);
    m->dmPelsWidth = w;
    m->dmPelsHeight = h;
    m->dmBitsPerPel = bpp;
    m->dmDisplayFrequency = hz;
}

static void
SimInitBase(int isWinXP, uint32_t apertureBytes, int withGxpVbe)
{
    memset(&g_sim, 0, sizeof(g_sim));
    g_sim.osvi.dwOSVersionInfoSize = sizeof(g_sim.osvi);
    g_sim.osvi.dwPlatformId = VER_PLATFORM_WIN32_NT;
    g_sim.osvi.dwMajorVersion = 5u;
    g_sim.osvi.dwMinorVersion = isWinXP ? 1u : 0u;
    g_sim.osvi.dwBuildNumber = isWinXP ? 2600u : 2195u;
    CopyStrSafe(g_sim.osvi.szCSDVersion, sizeof(g_sim.osvi.szCSDVersion),
                isWinXP ? "Service Pack 3" : "Service Pack 4");

    g_sim.monitors = 1;
    g_sim.dpi_gdi_x = 96;
    g_sim.dpi_gdi_y = 96;
    g_sim.cursor.x = 100;
    g_sim.cursor.y = 100;

    g_sim.file_framebuf_dll = 1;
    g_sim.file_vga_sys = 1;
    g_sim.file_vgasave_sys = isWinXP ? 1 : 0;
    g_sim.file_gxpvbe_sys = withGxpVbe;

    g_sim.has_adapter = 1;
    g_sim.adapter.cb = sizeof(g_sim.adapter);
    CopyStrSafe(g_sim.adapter.DeviceName, sizeof(g_sim.adapter.DeviceName), "\\\\.\\DISPLAY1");
    g_sim.adapter.StateFlags = DISPLAY_DEVICE_PRIMARY_DEVICE | DISPLAY_DEVICE_ATTACHED_TO_DESKTOP;

    if (withGxpVbe) {
        const char *devKeyRel = "SYSTEM\\CurrentControlSet\\Control\\Video\\{11111111-2222-3333-4444-555555555555}\\0000";
        CopyStrSafe(g_sim.adapter.DeviceKey, sizeof(g_sim.adapter.DeviceKey),
                    "\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Video\\{11111111-2222-3333-4444-555555555555}\\0000");
        SimSetRegStr(HKEY_LOCAL_MACHINE, devKeyRel, "InstalledDisplayDrivers", REG_MULTI_SZ, "framebuf");
        SimSetRegDword(HKEY_LOCAL_MACHINE, devKeyRel, "VgaCompatible", 0u);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_BGA_ID_A, 0xB0C5u);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_BAR0_BASE_A, 0xE0000000u);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_BAR0_LEN_A, apertureBytes);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_BGA_MEM_A, apertureBytes);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_APERTURE_A, apertureBytes);
        SimSetRegBin4(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_MODE_COUNT_A,
                      apertureBytes >= GXP_PANEL_LFB_BYTES ? 17u : 16u);
        SimSetRegStr(HKEY_LOCAL_MACHINE, devKeyRel, GXP_REG_DRV_VER_A, REG_BINARY, "1.0");

        SimSetRegStr(HKEY_LOCAL_MACHINE,
                     "SYSTEM\\CurrentControlSet\\Enum\\PCI\\VEN_1234&DEV_1111&SUBSYS_11001AF4&REV_02\\3&61aaa01&0&10",
                     "Service", REG_SZ, "gxpvbe");
        g_sim.svc_gxpvbe_present = 1;
        g_sim.svc_gxpvbe_state = SERVICE_RUNNING;
        g_sim.svc_gxpvbe_start = 3u;
    } else {
        const char *devKeyRel = "SYSTEM\\CurrentControlSet\\Services\\VgaSave\\Device0";
        CopyStrSafe(g_sim.adapter.DeviceKey, sizeof(g_sim.adapter.DeviceKey),
                    "\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\VgaSave\\Device0");
        SimSetRegStr(HKEY_LOCAL_MACHINE, devKeyRel, "InstalledDisplayDrivers", REG_MULTI_SZ, "vga");
        SimSetRegDword(HKEY_LOCAL_MACHINE, devKeyRel, "VgaCompatible", 1u);
        SimSetRegStr(HKEY_LOCAL_MACHINE,
                     "SYSTEM\\CurrentControlSet\\Enum\\PCI\\VEN_1234&DEV_1111\\3&61aaa01&0&10",
                     "Service", REG_SZ, "vgasave");
    }

    SimAddMode(640u, 480u, 32u, 60u);
    SimAddMode(800u, 600u, 32u, 60u);
    SimAddMode(1024u, 768u, 32u, 60u);
    SimAddMode(1728u, 1117u, 32u, 60u);
    if (apertureBytes >= GXP_PANEL_LFB_BYTES) {
        SimAddMode(3456u, 2234u, 32u, 60u);
    }
    g_sim.cur_mode = g_sim.modes[2]; /* 1024x768x32 */
    g_sim.reg_mode = g_sim.modes[2];

    SimSetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, "LogPixels", 96u);
    SimSetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, "LogPixels", 96u);
    /* Intentionally leave HKCU Control Panel\Desktop\LogPixels ABSENT to test restore-delete */

    g_sim.ncm.cbSize = sizeof(g_sim.ncm);
    g_sim.ncm.iCaptionWidth = 18;
    g_sim.ncm.iCaptionHeight = 18;
    g_sim.ncm.iSmCaptionWidth = 13;
    g_sim.ncm.iSmCaptionHeight = 14;
    g_sim.ncm.iMenuWidth = 18;
    g_sim.ncm.iMenuHeight = 18;
    g_sim.ncm.iScrollWidth = 16;
    g_sim.ncm.iScrollHeight = 16;
    g_sim.ncm.lfCaptionFont.lfHeight = -11;
    g_sim.ncm.lfSmCaptionFont.lfHeight = -10;
    g_sim.ncm.lfMenuFont.lfHeight = -11;
    g_sim.ncm.lfStatusFont.lfHeight = -11;
    g_sim.ncm.lfMessageFont.lfHeight = -11;

    g_sim.icm.cbSize = sizeof(g_sim.icm);
    g_sim.icm.iHorzSpacing = 75;
    g_sim.icm.iVertSpacing = 75;
    g_sim.icm.lfFont.lfHeight = -11;
}

/* Mock Win32 API implementations */
LPSTR GetCommandLineA(void) { return g_sim.cmdline; }
HANDLE GetStdHandle(DWORD id) {
    if (id == STD_OUTPUT_HANDLE) return (HANDLE)(uintptr_t)0x101u;
    if (id == STD_INPUT_HANDLE) return (HANDLE)(uintptr_t)0x100u;
    return INVALID_HANDLE_VALUE;
}
BOOL WriteFile(HANDLE h, const void *buf, DWORD len, LPDWORD written, void *ov) {
    (void)ov;
    if (h == (HANDLE)(uintptr_t)0x101u) {
        if (g_sim.stdout_len + len < sizeof(g_sim.stdout_buf)) {
            memcpy(g_sim.stdout_buf + g_sim.stdout_len, buf, len);
            g_sim.stdout_len += len;
            g_sim.stdout_buf[g_sim.stdout_len] = '\0';
        }
        if (written) *written = len;
        return TRUE;
    }
    if (h == (HANDLE)(uintptr_t)0x200u) {
        if (g_sim.file_len + len < sizeof(g_sim.file_buf)) {
            memcpy(g_sim.file_buf + g_sim.file_len, buf, len);
            g_sim.file_len += len;
            g_sim.file_buf[g_sim.file_len] = '\0';
        }
        if (written) *written = len;
        return TRUE;
    }
    return FALSE;
}
HANDLE CreateFileA(LPCSTR path, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD attr, HANDLE tmpl) {
    (void)acc; (void)share; (void)sa; (void)disp; (void)attr; (void)tmpl;
    CopyStrSafe(g_sim.file_path, sizeof(g_sim.file_path), path);
    g_sim.file_len = 0u;
    g_sim.file_buf[0] = '\0';
    return (HANDLE)(uintptr_t)0x200u;
}
BOOL CloseHandle(HANDLE h) { (void)h; return TRUE; }
UINT GetSystemDirectoryA(LPSTR buf, UINT cap) {
    const char *d = "C:\\WINNT\\system32";
    CopyStrSafe(buf, cap, d);
    return (UINT)StrLenA(d);
}
DWORD GetFileAttributesA(LPCSTR p) {
    if (StrContainsIgnoreCaseA(p, "gxpvbe.sys")) return g_sim.file_gxpvbe_sys ? FILE_ATTRIBUTE_NORMAL : 0xFFFFFFFFu;
    if (StrContainsIgnoreCaseA(p, "framebuf.dll")) return g_sim.file_framebuf_dll ? FILE_ATTRIBUTE_NORMAL : 0xFFFFFFFFu;
    if (StrContainsIgnoreCaseA(p, "vgasave.sys")) return g_sim.file_vgasave_sys ? FILE_ATTRIBUTE_NORMAL : 0xFFFFFFFFu;
    if (StrContainsIgnoreCaseA(p, "vga.sys")) return g_sim.file_vga_sys ? FILE_ATTRIBUTE_NORMAL : 0xFFFFFFFFu;
    return 0xFFFFFFFFu;
}
BOOL GetVersionExA(LPOSVERSIONINFOA v) { *v = g_sim.osvi; return TRUE; }
int GetSystemMetrics(int idx) {
    if (idx == SM_CLEANBOOT) return g_sim.safe_mode;
    if (idx == SM_CMONITORS) return g_sim.monitors;
    return 0;
}
HDC GetDC(HWND w) { (void)w; return (HDC)(uintptr_t)0x300u; }
int ReleaseDC(HWND w, HDC d) { (void)w; (void)d; return 1; }
int GetDeviceCaps(HDC d, int cap) {
    (void)d;
    if (g_sim.gdi_live_mismatch && g_sim.cds_temp_calls == 1 && cap == HORZRES) {
        return (int)g_sim.cur_mode.dmPelsWidth - 16;
    }
    if (g_sim.hold_drift_after_ms > 0 && (int)g_sim.tick_ms >= g_sim.hold_drift_after_ms &&
        g_sim.cds_temp_calls == 1 && cap == HORZRES) {
        return 640;
    }
    switch (cap) {
    case HORZRES:    return (int)g_sim.cur_mode.dmPelsWidth;
    case VERTRES:    return (int)g_sim.cur_mode.dmPelsHeight;
    case BITSPIXEL:  return (int)g_sim.cur_mode.dmBitsPerPel;
    case PLANES:     return 1;
    case VREFRESH:   return (int)g_sim.cur_mode.dmDisplayFrequency;
    case LOGPIXELSX: return g_sim.dpi_gdi_x;
    case LOGPIXELSY: return g_sim.dpi_gdi_y;
    default:         return 0;
    }
}
static int CornerSlot(int x, int y) {
    int hiX = (x > 2) ? 1 : 0;
    int hiY = (y > 2) ? 2 : 0;
    return hiX | hiY;
}
static COLORREF QuantizeRgb565(COLORREF c) {
    DWORD r = (c & 0xFFu) & 0xF8u;
    DWORD g = ((c >> 8) & 0xFFu) & 0xFCu;
    DWORD b = ((c >> 16) & 0xFFu) & 0xF8u;
    return RGB(r, g, b);
}
COLORREF GetPixel(HDC d, int x, int y) {
    (void)d;
    if (g_sim.pixel_fail) return CLR_INVALID;
    if (g_sim.pixel_mismatch) return g_sim.corner_px[CornerSlot(x, y)] ^ 0x00112233u;
    return g_sim.corner_px[CornerSlot(x, y)];
}
COLORREF SetPixel(HDC d, int x, int y, COLORREF c) {
    (void)d;
    if (g_sim.pixel_fail) return CLR_INVALID;
    if (g_sim.rgb565_quantize && g_sim.cur_mode.dmBitsPerPel == 16u) {
        c = QuantizeRgb565(c);
    }
    g_sim.corner_px[CornerSlot(x, y)] = c;
    return c;
}
BOOL GetCursorPos(LPPOINT p) { *p = g_sim.cursor; return TRUE; }
BOOL SetCursorPos(int x, int y) {
    if (x < 0 || y < 0 || x >= (int)g_sim.cur_mode.dmPelsWidth || y >= (int)g_sim.cur_mode.dmPelsHeight) {
        return FALSE;
    }
    g_sim.cursor.x = x;
    g_sim.cursor.y = y;
    return TRUE;
}
BOOL EnumDisplayDevicesA(LPCSTR dev, DWORD idx, PDISPLAY_DEVICEA dd, DWORD flags) {
    (void)dev; (void)flags;
    if (idx == 0u && g_sim.has_adapter) {
        *dd = g_sim.adapter;
        return TRUE;
    }
    return FALSE;
}
BOOL EnumDisplaySettingsA(LPCSTR dev, DWORD idx, LPDEVMODEA dm) {
    (void)dev;
    if (idx == ENUM_CURRENT_SETTINGS) { *dm = g_sim.cur_mode; return TRUE; }
    if (idx == ENUM_REGISTRY_SETTINGS) { *dm = g_sim.reg_mode; return TRUE; }
    if (idx < g_sim.mode_count) { *dm = g_sim.modes[idx]; return TRUE; }
    return FALSE;
}
LONG ChangeDisplaySettingsExA(LPCSTR dev, LPDEVMODEA dm, HWND hw, DWORD flags, void *lp) {
    (void)dev; (void)hw; (void)lp;
    if (!dm) {
        if (flags == 0u) {
            if (g_sim.cds_restore_fail) return DISP_CHANGE_FAILED;
            g_sim.cds_temp_calls++;
            g_sim.cur_mode = g_sim.reg_mode;
            return DISP_CHANGE_SUCCESSFUL;
        }
        return DISP_CHANGE_BADPARAM;
    }
    if (flags == CDS_TEST) {
        g_sim.cds_test_calls++;
        if (g_sim.cds_test_reject_all) return DISP_CHANGE_BADMODE;
        if (g_sim.cds_test_reject_1728 && dm->dmPelsWidth == 1728u && dm->dmPelsHeight == 1117u) {
            return DISP_CHANGE_BADMODE;
        }
        for (DWORD i = 0u; i < g_sim.mode_count; i++) {
            if (g_sim.modes[i].dmPelsWidth == dm->dmPelsWidth &&
                g_sim.modes[i].dmPelsHeight == dm->dmPelsHeight &&
                g_sim.modes[i].dmBitsPerPel == dm->dmBitsPerPel) {
                return DISP_CHANGE_SUCCESSFUL;
            }
        }
        return DISP_CHANGE_BADMODE;
    }
    if (flags == 0u) {
        int isRestore = (g_sim.cds_temp_calls > 0 &&
                         dm->dmPelsWidth == g_sim.initial_w &&
                         dm->dmPelsHeight == g_sim.initial_h &&
                         dm->dmBitsPerPel == g_sim.initial_bpp);
        if (!isRestore) {
            if (g_sim.cds_switch_restart) return DISP_CHANGE_RESTART;
            if (g_sim.cds_switch_fail) return DISP_CHANGE_FAILED;
        } else {
            if (g_sim.cds_restore_reject_zero_hz &&
                (dm->dmFields & DM_DISPLAYFREQUENCY) != 0u &&
                dm->dmDisplayFrequency <= 1u) {
                return DISP_CHANGE_BADMODE;
            }
            if (g_sim.cds_restore_fail) return DISP_CHANGE_FAILED;
        }
        g_sim.cds_temp_calls++;
        g_sim.cur_mode = *dm;
        if (g_sim.unexpected_persist_on_temp && !isRestore) {
            g_sim.reg_mode = *dm;
        }
        return DISP_CHANGE_SUCCESSFUL;
    }
    if ((flags & CDS_UPDATEREGISTRY) != 0u) {
        g_sim.cds_persist_calls++;
        g_sim.cur_mode = *dm;
        g_sim.reg_mode = *dm;
        return DISP_CHANGE_SUCCESSFUL;
    }
    return DISP_CHANGE_BADFLAGS;
}
BOOL SystemParametersInfoA(UINT act, UINT param, void *pv, UINT winIni) {
    (void)param; (void)winIni;
    if (act == SPI_GETNONCLIENTMETRICS) { *(NONCLIENTMETRICSA *)pv = g_sim.ncm; return TRUE; }
    if (act == SPI_SETNONCLIENTMETRICS) { g_sim.ncm = *(const NONCLIENTMETRICSA *)pv; return TRUE; }
    if (act == SPI_GETICONMETRICS)      { *(ICONMETRICSA *)pv = g_sim.icm; return TRUE; }
    if (act == SPI_SETICONMETRICS)      { g_sim.icm = *(const ICONMETRICSA *)pv; return TRUE; }
    return FALSE;
}
LONG SendMessageTimeoutA(HWND h, UINT m, WPARAM w, LPARAM l, UINT f, UINT t, LPDWORD r) {
    (void)h; (void)m; (void)w; (void)l; (void)f; (void)t; (void)r;
    return 1;
}
BOOL GetConsoleMode(HANDLE h, LPDWORD mode) {
    (void)h;
    g_sim.stdin_touched++;
    if (!g_sim.console_interactive) return FALSE;
    *mode = 1u;
    return TRUE;
}
BOOL FlushConsoleInputBuffer(HANDLE h) { (void)h; g_sim.stdin_touched++; return TRUE; }
BOOL PeekConsoleInputA(HANDLE h, INPUT_RECORD *rec, DWORD len, LPDWORD avail) {
    (void)h; (void)rec; (void)len;
    g_sim.stdin_touched++;
    *avail = g_sim.console_send_key ? 1u : 0u;
    return TRUE;
}
BOOL ReadConsoleInputA(HANDLE h, INPUT_RECORD *rec, DWORD len, LPDWORD nRead) {
    (void)h; (void)len;
    g_sim.stdin_touched++;
    if (!g_sim.console_send_key) { *nRead = 0u; return TRUE; }
    memset(rec, 0, sizeof(*rec));
    rec->EventType = KEY_EVENT;
    rec->Event.KeyEvent.bKeyDown = TRUE;
    rec->Event.KeyEvent.uChar.AsciiChar = g_sim.console_key;
    rec->Event.KeyEvent.wVirtualKeyCode = g_sim.console_vk;
    g_sim.console_send_key = 0;
    *nRead = 1u;
    return TRUE;
}
DWORD GetTickCount(void) { return g_sim.tick_ms; }
void Sleep(DWORD ms) { g_sim.tick_ms += ms; }

static HKEY AllocRegHandle(HKEY root, const char *path) {
    for (int i = 0; i < 32; i++) {
        if (!g_sim.handles[i].used) {
            g_sim.handles[i].used = 1;
            g_sim.handles[i].root = root;
            CopyStrSafe(g_sim.handles[i].path, sizeof(g_sim.handles[i].path), path);
            return &g_sim.handles[i];
        }
    }
    return NULL;
}

static int HasAnyPathPrefix(HKEY root, const char *path) {
    DWORD plen = StrLenA(path);
    for (int i = 0; i < 128; i++) {
        if (!g_sim.reg[i].used || g_sim.reg[i].root != root) continue;
        if (StrEqIgnoreCaseA(g_sim.reg[i].path, path)) return 1;
        if (StrStartsWithIgnoreCaseA(g_sim.reg[i].path, path) &&
            g_sim.reg[i].path[plen] == '\\') return 1;
    }
    /* Always treat standard DPI target keys as existing */
    if (root == HKEY_LOCAL_MACHINE &&
        (StrEqIgnoreCaseA(path, REG_PATH_FONTDPI) || StrEqIgnoreCaseA(path, REG_PATH_HWPROF_FONTS)))
        return 1;
    if (root == HKEY_CURRENT_USER && StrEqIgnoreCaseA(path, REG_PATH_HKCU_DESKTOP))
        return 1;
    return 0;
}

LONG RegOpenKeyExA(HKEY base, LPCSTR sub, DWORD opt, DWORD sam, HKEY *out) {
    char full[256];
    HKEY root = base;
    (void)opt;
    if (base != HKEY_LOCAL_MACHINE && base != HKEY_CURRENT_USER) {
        SimRegKey *parent = (SimRegKey *)base;
        root = parent->root;
        CopyStrSafe(full, sizeof(full), parent->path);
        AppendStrSafe(full, sizeof(full), "\\");
        AppendStrSafe(full, sizeof(full), sub);
    } else {
        CopyStrSafe(full, sizeof(full), sub);
    }
    if (root == HKEY_LOCAL_MACHINE && (sam & KEY_SET_VALUE) != 0u && g_sim.hklm_write_denied) {
        return ERROR_ACCESS_DENIED;
    }
    if (!HasAnyPathPrefix(root, full)) {
        return ERROR_FILE_NOT_FOUND;
    }
    *out = AllocRegHandle(root, full);
    return *out ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}
LONG RegCreateKeyExA(HKEY base, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt, DWORD sam,
                     void *sa, HKEY *out, LPDWORD disp) {
    (void)res; (void)cls; (void)opt; (void)sam; (void)sa; (void)disp;
    *out = AllocRegHandle(base, sub);
    return *out ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}
LONG RegQueryValueExA(HKEY hk, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD cb) {
    SimRegKey *k = (SimRegKey *)hk;
    (void)res;
    for (int i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == k->root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, k->path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            if (type) *type = g_sim.reg[i].type;
            if (*cb < g_sim.reg[i].len) return ERROR_ACCESS_DENIED;
            memcpy(data, g_sim.reg[i].data, g_sim.reg[i].len);
            *cb = g_sim.reg[i].len;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}
LONG RegSetValueExA(HKEY hk, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD cb) {
    SimRegKey *k = (SimRegKey *)hk;
    int freeIdx = -1;
    (void)res;
    if (k->root == HKEY_CURRENT_USER && StrEqIgnoreCaseA(k->path, REG_PATH_HKCU_DESKTOP) &&
        g_sim.hkcu_write_fail) {
        return ERROR_ACCESS_DENIED;
    }
    for (int i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == k->root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, k->path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            freeIdx = i;
            break;
        }
        if (!g_sim.reg[i].used && freeIdx < 0) freeIdx = i;
    }
    if (freeIdx < 0 || cb > sizeof(g_sim.reg[0].data)) return ERROR_ACCESS_DENIED;
    SimRegVal *e = &g_sim.reg[freeIdx];
    e->used = 1;
    e->root = k->root;
    CopyStrSafe(e->path, sizeof(e->path), k->path);
    CopyStrSafe(e->name, sizeof(e->name), name);
    e->type = type;
    memcpy(e->data, data, cb);
    e->len = cb;
    return ERROR_SUCCESS;
}
LONG RegDeleteValueA(HKEY hk, LPCSTR name) {
    SimRegKey *k = (SimRegKey *)hk;
    for (int i = 0; i < 128; i++) {
        if (g_sim.reg[i].used && g_sim.reg[i].root == k->root &&
            StrEqIgnoreCaseA(g_sim.reg[i].path, k->path) &&
            StrEqIgnoreCaseA(g_sim.reg[i].name, name)) {
            g_sim.reg[i].used = 0;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}
LONG RegEnumKeyExA(HKEY hk, DWORD idx, LPSTR name, LPDWORD len, LPDWORD res, LPSTR cls, LPDWORD clen, void *ft) {
    SimRegKey *k = (SimRegKey *)hk;
    DWORD plen = StrLenA(k->path);
    char seen[16][128];
    DWORD seenCount = 0u;
    (void)res; (void)cls; (void)clen; (void)ft;
    for (int i = 0; i < 128; i++) {
        if (!g_sim.reg[i].used || g_sim.reg[i].root != k->root) continue;
        if (!StrStartsWithIgnoreCaseA(g_sim.reg[i].path, k->path)) continue;
        if (g_sim.reg[i].path[plen] != '\\') continue;
        const char *child = g_sim.reg[i].path + plen + 1u;
        char seg[128];
        DWORD j = 0u;
        while (child[j] != '\0' && child[j] != '\\' && j + 1u < sizeof(seg)) {
            seg[j] = child[j];
            j++;
        }
        seg[j] = '\0';
        int dup = 0;
        for (DWORD s = 0u; s < seenCount; s++) {
            if (StrEqIgnoreCaseA(seen[s], seg)) { dup = 1; break; }
        }
        if (!dup && seenCount < 16u) {
            CopyStrSafe(seen[seenCount], sizeof(seen[0]), seg);
            if (seenCount == idx) {
                CopyStrSafe(name, *len, seg);
                *len = StrLenA(seg);
                return ERROR_SUCCESS;
            }
            seenCount++;
        }
    }
    return ERROR_NO_MORE_ITEMS;
}
LONG RegFlushKey(HKEY hk) { (void)hk; return ERROR_SUCCESS; }
LONG RegCloseKey(HKEY hk) {
    SimRegKey *k = (SimRegKey *)hk;
    if (k >= g_sim.handles && k < g_sim.handles + 32) k->used = 0;
    return ERROR_SUCCESS;
}

SC_HANDLE OpenSCManagerA(LPCSTR m, LPCSTR db, DWORD acc) { (void)m; (void)db; (void)acc; return (SC_HANDLE)(uintptr_t)0x400u; }
SC_HANDLE OpenServiceA(SC_HANDLE scm, LPCSTR name, DWORD acc) {
    (void)scm; (void)acc;
    if (StrEqIgnoreCaseA(name, "gxpvbe") && g_sim.svc_gxpvbe_present) return (SC_HANDLE)(uintptr_t)0x401u;
    return NULL;
}
BOOL QueryServiceStatus(SC_HANDLE svc, LPSERVICE_STATUS ss) {
    (void)svc;
    ss->dwCurrentState = g_sim.svc_gxpvbe_state;
    return TRUE;
}
BOOL QueryServiceConfigA(SC_HANDLE svc, LPQUERY_SERVICE_CONFIGA cfg, DWORD sz, LPDWORD need) {
    (void)svc; (void)sz;
    cfg->dwStartType = g_sim.svc_gxpvbe_start;
    if (need) *need = sizeof(*cfg);
    return TRUE;
}
BOOL CloseServiceHandle(SC_HANDLE h) { (void)h; return TRUE; }

static int
RunCmd(const char *cmd)
{
    g_sim.stdout_len = 0u;
    g_sim.stdout_buf[0] = '\0';
    CopyStrSafe(g_sim.cmdline, sizeof(g_sim.cmdline), cmd);
    return GxpDispMain();
}

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\nOUT:\n%s\n", __func__, __LINE__, msg, g_sim.stdout_buf); \
        return 1; \
    } \
} while (0)

static int
TestStatusAndDriverIntegration(void)
{
    /* WinXP SP3 with active 32 MiB gxpvbe miniport + /out file artifact */
    SimInitBase(1, GXP_PANEL_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE status /out:C:\\GXP\\DISP01.TXT") == 0, "XP 32MiB status PASS");
    CHECK(strstr(g_sim.stdout_buf, "OS_EDITION=WINXP_SP3") != NULL, "OS edition XP SP3");
    CHECK(strstr(g_sim.stdout_buf, "ADAPTER_DRIVER_CLASS=GXPVBE_FRAMEBUF") != NULL, "gxpvbe+framebuf");
    CHECK(strstr(g_sim.stdout_buf, "MINIPORT_TELEMETRY=PRESENT") != NULL, "Miniport telemetry read");
    CHECK(strstr(g_sim.stdout_buf, "MINIPORT_VERIFIED_APERTURE_BYTES=33554432") != NULL, "32MiB aperture");
    CHECK(strstr(g_sim.stdout_buf, "RETINA_3456_VIABLE=YES") != NULL, "3456 Retina viable");
    CHECK(strstr(g_sim.stdout_buf, "RESULT=PASS") != NULL, "Status PASS");
    CHECK(g_sim.file_len == g_sim.stdout_len && strcmp(g_sim.file_buf, g_sim.stdout_buf) == 0,
          "/out file matches stdout");

    CHECK(RunCmd("GXPDISP.EXE driver") == 0, "Driver integration PASS");
    CHECK(strstr(g_sim.stdout_buf, "DRIVER_INTEGRATION_STATE=ACTIVE_GXPVBE_32M_RETINA") != NULL,
          "Active 32M Retina state");

    /* Win2K SP4 with untouched inbox fallback */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 0);
    CHECK(RunCmd("GXPDISP.EXE status") == 0, "Win2K inbox status PASS");
    CHECK(strstr(g_sim.stdout_buf, "OS_EDITION=WIN2000_SP4") != NULL, "OS edition Win2K SP4");
    CHECK(strstr(g_sim.stdout_buf, "INBOX_FRAMEBUF_DLL=PRESENT") != NULL, "Inbox framebuf present");
    CHECK(RunCmd("GXPDISP.EXE driver") == 0, "Win2K driver fallback ready");
    CHECK(strstr(g_sim.stdout_buf, "DRIVER_INTEGRATION_STATE=INBOX_FALLBACK_READY") != NULL,
          "Inbox fallback ready");

    /* Hazard: gxpvbe accidentally listed in SafeBoot */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimSetRegStr(HKEY_LOCAL_MACHINE, REG_PATH_SAFEBOOT_MIN, "", REG_SZ, "Driver");
    CHECK(RunCmd("GXPDISP.EXE status") == 1, "SafeBoot hazard must FAIL status");
    CHECK(strstr(g_sim.stdout_buf, "REASON=GXPVBE_IN_SAFEBOOT_HAZARD") != NULL, "SafeBoot hazard reason");
    CHECK(RunCmd("GXPDISP.EXE driver") == 1, "SafeBoot hazard must FAIL driver check");
    CHECK(strstr(g_sim.stdout_buf, "DRIVER_INTEGRATION_STATE=INBOX_RECOVERY_HAZARD") != NULL,
          "Recovery hazard state");

    return 0;
}

static int
TestModesAndSafeModeGates(void)
{
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE modes") == 0, "Modes enumeration PASS");
    CHECK(strstr(g_sim.stdout_buf, "RECOMMENDED_HALF_RETINA_1728x1117x32=AVAILABLE") != NULL,
          "Half-Retina available on 16 MiB");
    CHECK(strstr(g_sim.stdout_buf, "RECOMMENDED_NATIVE_RETINA_3456x2234x32=UNAVAILABLE") != NULL,
          "Native 3456 Retina unavailable on 16 MiB");

    /* Safe Mode refusal and explicit opt-in */
    g_sim.safe_mode = 1;
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /dryrun") == 1, "Safe Mode test must refuse by default");
    CHECK(strstr(g_sim.stdout_buf, "REASON=SAFE_MODE_REFUSED") != NULL, "Safe Mode refused reason");
    CHECK(g_sim.cds_test_calls == 0 && g_sim.cds_temp_calls == 0, "Zero display API calls when refused");

    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /dryrun /allow-safemode") == 0,
          "Opt-in /allow-safemode dryrun PASS");
    CHECK(strstr(g_sim.stdout_buf, "REASON=DRYRUN_PASS") != NULL, "Dryrun passed");
    CHECK(g_sim.cds_test_calls == 1 && g_sim.cds_temp_calls == 0, "Dryrun only calls CDS_TEST");

    return 0;
}

static int
TestModeTestProbeRevertAndPersistSafety(void)
{
    /* 1. Non-interactive /probe test -> enters 1728x1117, probes edges+cursor, auto-reverts */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.console_interactive = 0;
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /probe") == 0, "Probe test must PASS and revert");
    CHECK(strstr(g_sim.stdout_buf, "PROBE_CORNERS=PASS") != NULL, "Corner probe PASS");
    CHECK(strstr(g_sim.stdout_buf, "PROBE_CURSOR=PASS") != NULL, "Cursor probe PASS");
    CHECK(strstr(g_sim.stdout_buf, "RESTORE_VERIFIED=YES") != NULL, "Restore verified");
    CHECK(strstr(g_sim.stdout_buf, "PERSISTED=NO") != NULL, "Never persisted without /persist");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u,
          "Exact prior resolution restored");
    CHECK(g_sim.cds_persist_calls == 0, "Zero registry mode writes");

    /* 2. /persist on non-interactive stdin -> MUST refuse persist and revert */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.console_interactive = 0;
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /persist") == 1, "Non-interactive /persist refused");
    CHECK(strstr(g_sim.stdout_buf, "REASON=PERSIST_NONINTERACTIVE_REVERTED") != NULL,
          "Non-interactive persist reverted reason");
    CHECK(g_sim.cds_persist_calls == 0 && g_sim.cur_mode.dmPelsWidth == 1024u,
          "Prior mode restored, zero persist calls");

    /* 3. /persist with interactive timeout -> MUST auto-revert */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.console_interactive = 1;
    g_sim.console_send_key = 0;
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /persist /timeout:3") == 1, "Timeout reverts");
    CHECK(strstr(g_sim.stdout_buf, "REASON=PERSIST_TIMEOUT_REVERTED") != NULL, "Timeout reason");
    CHECK(g_sim.cds_persist_calls == 0 && g_sim.cur_mode.dmPelsWidth == 1024u, "Reverted on timeout");

    /* 4. /persist with interactive ESC cancel -> MUST revert immediately */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.console_interactive = 1;
    g_sim.console_send_key = 1;
    g_sim.console_vk = VK_ESCAPE;
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /persist /timeout:10") == 1, "Cancel reverts");
    CHECK(strstr(g_sim.stdout_buf, "REASON=PERSIST_CANCELLED_REVERTED") != NULL, "Cancel reason");
    CHECK(g_sim.cds_persist_calls == 0 && g_sim.cur_mode.dmPelsWidth == 1024u, "Reverted on cancel");

    /* 5. /persist with active interactive 'Y' -> commits CDS_UPDATEREGISTRY */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.console_interactive = 1;
    g_sim.console_send_key = 1;
    g_sim.console_key = 'Y';
    CHECK(RunCmd("GXPDISP.EXE test 1728 1117 32 /persist /timeout:10") == 0, "Confirmed persist PASS");
    CHECK(strstr(g_sim.stdout_buf, "REASON=PERSISTED_OK") != NULL, "Persisted OK");
    CHECK(g_sim.cds_persist_calls == 1 && g_sim.reg_mode.dmPelsWidth == 1728u, "Registry updated");

    /* 6. Out-of-aperture mode request blocked before ChangeDisplaySettingsExA */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE test 3456 2234 32") == 1, "3456x2234 on 16M aperture blocked");
    CHECK(strstr(g_sim.stdout_buf, "REASON=EXCEEDS_VERIFIED_APERTURE") != NULL, "Aperture guard fired");
    CHECK(g_sim.cds_test_calls == 0 && g_sim.cds_temp_calls == 0, "Zero CDS calls on aperture block");

    return 0;
}

static int
TestDpiBackupRestoreAndRollback(void)
{
    DWORD vFont = 0u, vHw = 0u, vHkcu = 0u, magic = 0u;

    /* 1. Invalid DPI rejected */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE dpi set 150") == 1, "Invalid DPI 150 rejected");
    CHECK(strstr(g_sim.stdout_buf, "REASON=DPI_NOT_IN_ALLOWLIST") != NULL, "Allowlist check");

    /* 2. Non-admin HKLM write denied -> zero writes, zero backup */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 1);
    g_sim.hklm_write_denied = 1;
    CHECK(RunCmd("GXPDISP.EXE dpi set 192 /metrics") == 1, "Non-admin denied");
    CHECK(strstr(g_sim.stdout_buf, "REASON=ACCESS_DENIED_HKLM_FONTDPI") != NULL, "Admin error");
    CHECK(!SimGetRegDword(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, "Magic", &magic),
          "No backup created on permission denial");
    CHECK(!SimGetRegDword(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, "LogPixels", &vHkcu),
          "No partial HKCU write on HKLM denial");

    /* 3. Partial write failure rolls back HKLM keys and clears newly created backup */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 1);
    g_sim.hkcu_write_fail = 1;
    CHECK(RunCmd("GXPDISP.EXE dpi set 192") == 1, "Partial HKCU failure returns FAIL");
    CHECK(strstr(g_sim.stdout_buf, "REASON=WRITE_HKCU_FAILED") != NULL, "Partial failure reason");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, "LogPixels", &vFont) && vFont == 96u,
          "HKLM FontDPI rolled back to 96");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, "LogPixels", &vHw) && vHw == 96u,
          "HKLM HwProf rolled back to 96");
    CHECK(!SimGetRegDword(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, "Magic", &magic),
          "Newly created backup cleared on rollback");

    /* 4. Full lifecycle: dpi set 192 /metrics -> repeat dpi set 144 -> dpi restore */
    SimInitBase(1, GXP_PANEL_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE dpi set 192 /metrics") == 0, "dpi set 192 /metrics PASS");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, "LogPixels", &vFont) && vFont == 192u,
          "FontDPI set to 192");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, "LogPixels", &vHw) && vHw == 192u,
          "HwProf set to 192");
    CHECK(SimGetRegDword(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, "LogPixels", &vHkcu) && vHkcu == 192u,
          "HKCU set to 192");
    CHECK(g_sim.ncm.iCaptionHeight == 36 && g_sim.ncm.lfMenuFont.lfHeight == -22 &&
          g_sim.icm.iHorzSpacing == 150,
          "Shell metrics scaled for 192 DPI");

    /* Second dpi set must NOT overwrite original 96-DPI / HKCU-absent backup */
    CHECK(RunCmd("GXPDISP.EXE dpi set 144") == 0, "Second dpi set 144 PASS");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, "LogPixels", &vFont) && vFont == 144u,
          "FontDPI updated to 144");

    /* Restore must recover original 96 DPI, DELETE originally absent HKCU value, and restore metrics */
    CHECK(RunCmd("GXPDISP.EXE dpi restore") == 0, "dpi restore PASS");
    CHECK(strstr(g_sim.stdout_buf, "REASON=DPI_RESTORED_OK") != NULL, "Restore OK");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, "LogPixels", &vFont) && vFont == 96u,
          "FontDPI restored to original 96");
    CHECK(SimGetRegDword(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, "LogPixels", &vHw) && vHw == 96u,
          "HwProf restored to original 96");
    CHECK(!SimGetRegDword(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, "LogPixels", &vHkcu),
          "Originally absent HKCU LogPixels deleted on restore");
    CHECK(g_sim.ncm.iCaptionHeight == 18 && g_sim.ncm.lfMenuFont.lfHeight == -11 &&
          g_sim.icm.iHorzSpacing == 75,
          "Exact original shell metrics restored");
    CHECK(!SimGetRegDword(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, "Magic", &magic),
          "Backup marked consumed after restore");

    /* Second restore without active backup refuses cleanly */
    CHECK(RunCmd("GXPDISP.EXE dpi restore") == 1, "Duplicate restore refused");
    CHECK(strstr(g_sim.stdout_buf, "REASON=NO_VALID_DPI_BACKUP") != NULL, "No backup reason");

    return 0;
}

static void
SimCaptureInitialMode(void)
{
    g_sim.initial_w = g_sim.cur_mode.dmPelsWidth;
    g_sim.initial_h = g_sim.cur_mode.dmPelsHeight;
    g_sim.initial_bpp = g_sim.cur_mode.dmBitsPerPel;
}

static int
TestExerciseCommand(void)
{
    /* 1. 16 MiB gxpvbe with 1728x1117x32 + 1920x1200x32 + 2560x1600x32 -> prefers 1728x1117x32 */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 1);
    SimAddMode(1920u, 1080u, 32u, 60u);
    SimAddMode(1920u, 1200u, 32u, 60u);
    SimAddMode(2560u, 1600u, 32u, 60u);
    g_sim.cur_mode = g_sim.modes[1]; /* 800x600x32 */
    g_sim.reg_mode = g_sim.modes[1];
    SimCaptureInitialMode();
    CHECK(RunCmd("GXPDISP.EXE exercise /out:C:\\GXP\\EX01.TXT") == 0, "Exercise prefers 1728x1117x32 and passes");
    CHECK(strstr(g_sim.stdout_buf, "SELECTED_W=1728") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_H=1117") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_BPP=32") != NULL, "Selected 1728x1117x32");
    CHECK(strstr(g_sim.stdout_buf, "LIVE_W=1728") != NULL &&
          strstr(g_sim.stdout_buf, "LIVE_H=1117") != NULL &&
          strstr(g_sim.stdout_buf, "LIVE_BPP=32") != NULL, "Reported live 1728x1117x32");
    CHECK(g_sim.file_len == g_sim.stdout_len && strcmp(g_sim.file_buf, g_sim.stdout_buf) == 0 &&
          strstr(g_sim.file_buf, "LIVE_W=1728") != NULL &&
          strstr(g_sim.file_buf, "LIVE_H=1117") != NULL &&
          strstr(g_sim.file_buf, "LIVE_BPP=32") != NULL, "/out report carries LIVE_W/H/BPP");
    CHECK(strstr(g_sim.stdout_buf, "PIXEL_POINTS_PASSED=5") != NULL, "All 5 GDI pixel points passed");
    CHECK(strstr(g_sim.stdout_buf, "HOLD_MS=3000") != NULL && g_sim.tick_ms >= 3000u, "Held for 3s");
    CHECK(strstr(g_sim.stdout_buf, "RESTORE_VERIFIED=YES") != NULL, "Restore verified");
    CHECK(g_sim.cur_mode.dmPelsWidth == 800u && g_sim.cur_mode.dmPelsHeight == 600u &&
          g_sim.cur_mode.dmBitsPerPel == 32u, "Original 800x600x32 restored");
    CHECK(g_sim.cds_persist_calls == 0 && g_sim.stdin_touched == 0, "Zero persist and zero stdin");

    /* 2. 32 MiB gxpvbe with 3456x2234x32 -> still caps <= 1920x1200 and prefers 1728x1117x32 */
    SimInitBase(1, GXP_PANEL_LFB_BYTES, 1);
    SimAddMode(1920u, 1200u, 32u, 60u);
    g_sim.cur_mode = g_sim.modes[0]; /* 640x480x32 */
    g_sim.reg_mode = g_sim.modes[0];
    SimCaptureInitialMode();
    CHECK(RunCmd("GXPDISP.EXE exercise") == 0, "32M XP exercise passes");
    CHECK(strstr(g_sim.stdout_buf, "SELECTED_W=1728") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_H=1117") != NULL, "32M still prefers 1728x1117");
    CHECK(g_sim.cur_mode.dmPelsWidth == 640u && g_sim.cur_mode.dmPelsHeight == 480u, "Restored 640x480");
    CHECK(g_sim.cds_persist_calls == 0 && g_sim.stdin_touched == 0, "Zero persist/stdin");

    /* 3. No 1728x1117 (or CDS_TEST rejects 1728x1117) -> picks 1920x1200x32, ignores 2560x1600 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimAddMode(1920u, 1080u, 32u, 60u);
    SimAddMode(1920u, 1200u, 32u, 60u);
    SimAddMode(2560u, 1600u, 32u, 60u);
    g_sim.cds_test_reject_1728 = 1;
    SimCaptureInitialMode();
    CHECK(RunCmd("GXPDISP.EXE exercise") == 0, "Fallback to 1920x1200x32 when 1728x1117 rejected");
    CHECK(strstr(g_sim.stdout_buf, "SELECTED_W=1920") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_H=1200") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_BPP=32") != NULL, "Selected 1920x1200x32");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u, "Restored 1024x768");

    /* 4. 16-bpp only driver + RGB565 quantization + saved dmDisplayFrequency==0 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 0);
    g_sim.mode_count = 0u;
    SimAddMode(800u, 600u, 16u, 0u);
    SimAddMode(1024u, 768u, 16u, 60u);
    g_sim.cur_mode = g_sim.modes[0]; /* 800x600x16@0 */
    g_sim.reg_mode = g_sim.modes[0];
    g_sim.rgb565_quantize = 1;
    g_sim.cds_restore_reject_zero_hz = 1;
    SimCaptureInitialMode();
    CHECK(RunCmd("GXPDISP.EXE exercise") == 0, "16-bpp RGB565 exercise with 0Hz saved mode passes");
    CHECK(strstr(g_sim.stdout_buf, "SELECTED_W=1024") != NULL &&
          strstr(g_sim.stdout_buf, "SELECTED_BPP=16") != NULL, "Selected 1024x768x16");
    CHECK(g_sim.cur_mode.dmPelsWidth == 800u && g_sim.cur_mode.dmBitsPerPel == 16u, "Restored 800x600x16");

    /* 5. Distinct numeric error codes (1..90) for every failure path + reliable revert */
    /* 5a. Safe Mode -> 11 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.safe_mode = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_SAFE_MODE, "Safe mode exit 11");
    CHECK(g_sim.cds_temp_calls == 0, "Zero switch calls in Safe Mode");

    /* 5b. 4-bpp only (no direct-color) -> 16 */
    SimInitBase(0, GXP_BASE_LFB_BYTES, 0);
    g_sim.mode_count = 0u;
    SimAddMode(640u, 480u, 4u, 60u);
    g_sim.cur_mode = g_sim.modes[0];
    g_sim.reg_mode = g_sim.modes[0];
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_NOT_DIRECT_COLOR, "4-bpp exit 16");

    /* 5c. CDS_TEST rejects all -> 20 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.cds_test_reject_all = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_CDS_TEST_FAILED, "CDS_TEST fail exit 20");

    /* 5d. Switch fails -> 21; switch requires restart -> 22 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.cds_switch_fail = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_CDS_SWITCH_FAILED, "Switch fail exit 21");
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    g_sim.cds_switch_restart = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_CDS_SWITCH_RESTART, "Switch restart exit 22");

    /* 5e. Live GDI geometry mismatch -> reverts & returns 31 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.gdi_live_mismatch = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_LIVE_GDI_MISMATCH, "Live GDI mismatch exit 31");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u, "Reverted on GDI mismatch");

    /* 5f. Pixel read invalid -> reverts & returns 41 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.pixel_fail = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_PIXEL_READ_INVALID, "Pixel CLR_INVALID exit 41");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u, "Reverted on pixel invalid");

    /* 5g. Pixel mismatch -> reverts & returns 43 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.pixel_mismatch = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_PIXEL_MISMATCH, "Pixel mismatch exit 43");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u, "Reverted on pixel mismatch");

    /* 5h. Hold drift -> reverts & returns 50 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.hold_drift_after_ms = 2000;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_HOLD_DRIFT, "Hold drift exit 50");
    CHECK(g_sim.cur_mode.dmPelsWidth == 1024u && g_sim.cur_mode.dmPelsHeight == 768u, "Reverted on hold drift");

    /* 5i. Normal restore fails -> 60 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.cds_restore_fail = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_RESTORE_CDS_FAIL, "Restore CDS fail exit 60");

    /* 5j. Emergency revert fails after pixel failure -> 70 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.pixel_fail = 1;
    g_sim.cds_restore_fail = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_REVERT_ALSO_FAILED, "Emergency revert fail exit 70");

    /* 5k. Unexpected persistence detected -> 63 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    SimCaptureInitialMode();
    g_sim.unexpected_persist_on_temp = 1;
    CHECK(RunCmd("GXPDISP.EXE exercise") == (int)EX_ERR_PERSIST_DETECTED, "Unexpected persist exit 63");

    /* 5l. Invalid flags with exercise -> 2 */
    SimInitBase(1, GXP_BASE_LFB_BYTES, 1);
    CHECK(RunCmd("GXPDISP.EXE exercise /persist") == (int)EXIT_CODE_ERROR, "Exercise /persist rejected with 2");

    return 0;
}

int
main(void)
{
    if (TestStatusAndDriverIntegration()) return 1;
    if (TestModesAndSafeModeGates()) return 1;
    if (TestModeTestProbeRevertAndPersistSafety()) return 1;
    if (TestExerciseCommand()) return 1;
    if (TestDpiBackupRestoreAndRollback()) return 1;
    printf("{\"harness\":\"test_e2e_disp\",\"status\":\"PASS\",\"scenarios\":["
           "\"status_and_driver_integration\",\"modes_and_safemode_gates\","
           "\"mode_test_probe_revert_persist_safety\",\"exercise_noninteractive_lab\","
           "\"dpi_backup_restore_rollback\"]}\n");
    return 0;
}
