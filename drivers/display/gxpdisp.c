/*
 * GlassXP NT 5.0 / NT 5.1 Display Utility & Driver Integration Tool (GXPDISP.EXE)
 *
 * Native Win32 x86 (PE subsystem console 5.0, i386, ANSI, zero CRT) tool for
 * Windows 2000 Pro SP4 x86 and Windows XP Pro SP3 x86 on AuroraCsm.
 *
 * Performs zero raw hardware I/O and never overwrites inbox display drivers.
 * Capabilities:
 *   - status  : Read-only display, PCI 1234:1111, gxpvbe.sys telemetry, DPI & inbox audit
 *   - modes   : Enumerate active driver modes with aperture and J516c Retina readiness
 *   - test    : Opt-in safe mode testing (CDS_TEST, temporary live test, countdown + auto-revert,
 *               optional /probe edge+cursor check, opt-in /persist only on active confirmation)
 *   - dpi     : Opt-in NT5 DPI & shell metrics preset (96/120/144/192) with atomic backup & restore
 *   - driver  : Concrete NT5 miniport (gxpvbe.sys + inbox framebuf.dll) integration & recovery check
 */

#ifdef GXP_DISP_HOST_TEST
#include "gxpdisp_host_win32.h"
#else
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../../include/gxp_os.h"
#endif

#include "gxpdisp_abi.h"

#define EXIT_CODE_PASS          0u
#define EXIT_CODE_FAIL          1u
#define EXIT_CODE_ERROR         2u

/* Distinct small numeric error codes (1..90) for noninteractive lab `exercise` */
#define EX_ERR_NON_NT5              10u
#define EX_ERR_SAFE_MODE            11u
#define EX_ERR_NO_PRIMARY           12u
#define EX_ERR_INBOX_HAZARD         13u
#define EX_ERR_QUERY_CURRENT        14u
#define EX_ERR_NO_SUITABLE_MODE     15u
#define EX_ERR_NOT_DIRECT_COLOR     16u
#define EX_ERR_CDS_TEST_FAILED      20u
#define EX_ERR_CDS_SWITCH_FAILED    21u
#define EX_ERR_CDS_SWITCH_RESTART   22u
#define EX_ERR_LIVE_GDI_QUERY       30u
#define EX_ERR_LIVE_GDI_MISMATCH    31u
#define EX_ERR_LIVE_ENUM_MISMATCH   32u
#define EX_ERR_PIXEL_NO_DC          40u
#define EX_ERR_PIXEL_READ_INVALID   41u
#define EX_ERR_PIXEL_WRITE_FAIL     42u
#define EX_ERR_PIXEL_MISMATCH       43u
#define EX_ERR_PIXEL_RESTORE_FAIL   44u
#define EX_ERR_HOLD_DRIFT           50u
#define EX_ERR_RESTORE_CDS_FAIL     60u
#define EX_ERR_RESTORE_GDI_MISMATCH 61u
#define EX_ERR_RESTORE_ENUM_MISMATCH 62u
#define EX_ERR_PERSIST_DETECTED     63u
#define EX_ERR_REVERT_ALSO_FAILED   70u

#define EXERCISE_MAX_W          1920u
#define EXERCISE_MAX_H          1200u
#define EXERCISE_HOLD_MS        3000u
#define EXERCISE_MAX_CANDS      64u

#define MAX_OUT_PATH            240u
#define REPORT_CAP              16384u
#define MAX_ENUM_MODES          512u
#define DEFAULT_TEST_TIMEOUT_S  15u
#define MIN_TEST_TIMEOUT_S      3u
#define MAX_TEST_TIMEOUT_S      60u

#define DPI_BACKUP_MAGIC        0x47584450u /* "GXDP" */
#define DPI_BACKUP_VERSION      1u

#define DPI_BACKUP_SUBKEY       "Software\\GlassXP\\Display\\DpiBackup"
#define REG_PATH_FONTDPI        "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontDPI"
#define REG_PATH_HWPROF_FONTS   "SYSTEM\\CurrentControlSet\\Hardware Profiles\\Current\\Software\\Fonts"
#define REG_PATH_HKCU_DESKTOP   "Control Panel\\Desktop"
#define REG_PATH_PCI_1234       "SYSTEM\\CurrentControlSet\\Enum\\PCI"
#define REG_PATH_DEVICEMAP_VID  "HARDWARE\\DEVICEMAP\\VIDEO"
#define REG_PATH_SAFEBOOT_MIN   "SYSTEM\\CurrentControlSet\\Control\\SafeBoot\\Minimal\\gxpvbe"
#define REG_PATH_SAFEBOOT_NET   "SYSTEM\\CurrentControlSet\\Control\\SafeBoot\\Network\\gxpvbe"

#ifndef SM_CLEANBOOT
#define SM_CLEANBOOT            67
#endif
#ifndef SM_CMONITORS
#define SM_CMONITORS            80
#endif
#ifndef VREFRESH
#define VREFRESH                116
#endif
#ifndef DISPLAY_DEVICE_PRIMARY_DEVICE
#define DISPLAY_DEVICE_PRIMARY_DEVICE 0x00000004u
#endif
#ifndef DISPLAY_DEVICE_ATTACHED_TO_DESKTOP
#define DISPLAY_DEVICE_ATTACHED_TO_DESKTOP 0x00000001u
#endif
#ifndef ENUM_CURRENT_SETTINGS
#define ENUM_CURRENT_SETTINGS   ((DWORD)-1)
#endif
#ifndef ENUM_REGISTRY_SETTINGS
#define ENUM_REGISTRY_SETTINGS  ((DWORD)-2)
#endif
#ifndef CDS_UPDATEREGISTRY
#define CDS_UPDATEREGISTRY      0x00000001u
#endif
#ifndef CDS_TEST
#define CDS_TEST                0x00000002u
#endif
#ifndef DISP_CHANGE_SUCCESSFUL
#define DISP_CHANGE_SUCCESSFUL  0
#endif
#ifndef DISP_CHANGE_RESTART
#define DISP_CHANGE_RESTART     1
#endif
#ifndef DISP_CHANGE_FAILED
#define DISP_CHANGE_FAILED      (-1)
#endif
#ifndef DISP_CHANGE_BADMODE
#define DISP_CHANGE_BADMODE     (-2)
#endif
#ifndef DISP_CHANGE_NOTUPDATED
#define DISP_CHANGE_NOTUPDATED  (-3)
#endif
#ifndef DISP_CHANGE_BADFLAGS
#define DISP_CHANGE_BADFLAGS    (-4)
#endif
#ifndef DISP_CHANGE_BADPARAM
#define DISP_CHANGE_BADPARAM    (-5)
#endif
#ifndef HWND_BROADCAST
#define HWND_BROADCAST          ((HWND)(UINT_PTR)0xFFFFu)
#endif
#ifndef WM_SETTINGCHANGE
#define WM_SETTINGCHANGE        0x001Au
#endif
#ifndef SMTO_ABORTIFHUNG
#define SMTO_ABORTIFHUNG        0x0002u
#endif
#ifndef CLR_INVALID
#define CLR_INVALID             0xFFFFFFFFu
#endif

typedef enum {
    CMD_STATUS = 0,
    CMD_MODES,
    CMD_TEST,
    CMD_EXERCISE,
    CMD_DPI_STATUS,
    CMD_DPI_SET,
    CMD_DPI_RESTORE,
    CMD_DRIVER,
    CMD_HELP
} AppCommand;

typedef struct {
    AppCommand cmd;
    int        bad_args;
    int        allow_safemode;
    int        dryrun;
    int        probe;
    int        persist;
    int        apply_metrics;
    DWORD      timeout_sec;
    DWORD      req_w;
    DWORD      req_h;
    DWORD      req_bpp;
    DWORD      req_hz;
    DWORD      req_dpi;
    char       out_path[MAX_OUT_PATH];
} AppConfig;

typedef struct {
    char  *data;
    DWORD  len;
    DWORD  cap;
    int    overflow;
} StrBuf;

typedef struct {
    DWORD       os_major;
    DWORD       os_minor;
    DWORD       os_build;
    DWORD       os_platform;
    DWORD       os_sp_major;
    const char *os_edition;
    int         is_nt5;
    int         safe_mode;
    const char *safe_mode_class;
    int         monitors;

    int         disp_w;
    int         disp_h;
    int         disp_bpp;
    int         disp_vrefresh;
    int         dpi_gdi_x;
    int         dpi_gdi_y;

    DWORD       adapter_count;
    int         primary_found;
    char        primary_dev_name[32];
    DWORD       primary_state_flags;
    char        primary_dev_key_hklm[256];
    const char *adapter_driver_class;
    const char *installed_drivers_class;
    int         vga_compatible;

    int         miniport_telemetry;
    const char *miniport_drv_ver;
    DWORD       miniport_bga_id;
    DWORD       miniport_bar0_base;
    DWORD       miniport_bar0_bytes;
    DWORD       miniport_bga_mem_bytes;
    DWORD       miniport_aperture_bytes;
    DWORD       miniport_mode_count;

    int         pci_1234_found;
    const char *pci_1234_service;
    DWORD       pci_1234_config_flags;

    const char *gxpvbe_svc_state;
    int         gxpvbe_svc_start_valid;
    DWORD       gxpvbe_svc_start;
    int         gxpvbe_in_safeboot;
    int         gxpvbe_sys_file;

    int         inbox_framebuf_dll;
    int         inbox_vga_sys;
    int         inbox_vgasave_sys;

    int         dpi_fontdpi_present;
    DWORD       dpi_fontdpi_val;
    int         dpi_hwprof_present;
    DWORD       dpi_hwprof_val;
    int         dpi_hkcu_present;
    DWORD       dpi_hkcu_val;
    int         dpi_backup_present;

    int         metrics_ok;
    int         metrics_caption_h;
    int         metrics_menu_h;
    int         metrics_caption_font_px;
    int         metrics_menu_font_px;
    int         metrics_icon_font_px;
    int         metrics_icon_hspace;
    int         metrics_icon_vspace;

    int         pass;
    const char *reason;
} DisplayState;

/* Initialized writable global ensures a valid non-zero PE32 BaseOfData */
static char g_tool_banner[] = "GlassXP NT5 Display Utility";
static char g_report_buf[REPORT_CAP];
static DEVMODEA g_exercise_cands[EXERCISE_MAX_CANDS];

static void
ZeroBytes(void *ptr, DWORD count)
{
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < count; i++) {
        p[i] = 0u;
    }
}

static void
CopyBytes(void *dst, const void *src, DWORD count)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    DWORD i;
    for (i = 0u; i < count; i++) {
        d[i] = s[i];
    }
}

static char
AsciiLower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static DWORD
StrLenA(const char *s)
{
    DWORD n = 0u;
    if (!s) {
        return 0u;
    }
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static int
StrEqIgnoreCaseA(const char *a, const char *b)
{
    DWORD i = 0u;
    while (a[i] != '\0' && b[i] != '\0') {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) {
            return 0;
        }
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int
StrStartsWithIgnoreCaseA(const char *s, const char *prefix)
{
    DWORD i = 0u;
    while (prefix[i] != '\0') {
        if (s[i] == '\0' || AsciiLower(s[i]) != AsciiLower(prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static int
StrContainsIgnoreCaseA(const char *haystack, const char *needle)
{
    DWORD i;
    DWORD nlen = StrLenA(needle);
    if (nlen == 0u) {
        return 1;
    }
    for (i = 0u; haystack[i] != '\0'; i++) {
        DWORD j = 0u;
        while (j < nlen && haystack[i + j] != '\0' &&
               AsciiLower(haystack[i + j]) == AsciiLower(needle[j])) {
            j++;
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static int
CopyStrSafe(char *dst, DWORD cap, const char *src)
{
    DWORD i = 0u;
    if (cap == 0u) {
        return 0;
    }
    while (src[i] != '\0') {
        if (i + 1u >= cap) {
            dst[i] = '\0';
            return 0;
        }
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return 1;
}

static int
AppendStrSafe(char *dst, DWORD cap, const char *src)
{
    DWORD cur = StrLenA(dst);
    if (cur >= cap) {
        return 0;
    }
    return CopyStrSafe(dst + cur, cap - cur, src);
}

static int
ParseU32(const char *s, DWORD *outVal)
{
    DWORD v = 0u;
    DWORD i = 0u;
    if (!s || s[0] == '\0') {
        return 0;
    }
    while (s[i] != '\0') {
        if (s[i] < '0' || s[i] > '9') {
            return 0;
        }
        if (v > (0xFFFFFFFFu - (DWORD)(s[i] - '0')) / 10u) {
            return 0;
        }
        v = v * 10u + (DWORD)(s[i] - '0');
        i++;
    }
    *outVal = v;
    return 1;
}

static void
BufInit(StrBuf *b, char *storage, DWORD cap)
{
    b->data = storage;
    b->len = 0u;
    b->cap = cap;
    b->overflow = 0;
    if (cap > 0u) {
        b->data[0] = '\0';
    }
}

static void
BufPutChar(StrBuf *b, char c)
{
    if (b->len + 1u >= b->cap) {
        b->overflow = 1;
        return;
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void
BufPutStr(StrBuf *b, const char *s)
{
    DWORD i = 0u;
    if (!s) {
        return;
    }
    while (s[i] != '\0') {
        BufPutChar(b, s[i]);
        i++;
    }
}

static void
BufPutU32(StrBuf *b, DWORD v)
{
    char tmp[12];
    DWORD n = 0u;
    if (v == 0u) {
        BufPutChar(b, '0');
        return;
    }
    while (v > 0u && n < (DWORD)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        BufPutChar(b, tmp[--n]);
    }
}

static void
BufPutI32(StrBuf *b, int v)
{
    DWORD mag;
    if (v < 0) {
        BufPutChar(b, '-');
        mag = (DWORD)(-(v + 1)) + 1u;
    } else {
        mag = (DWORD)v;
    }
    BufPutU32(b, mag);
}

static void
BufPutHex32(StrBuf *b, DWORD v)
{
    static const char hex[] = "0123456789ABCDEF";
    int shift;
    BufPutStr(b, "0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        BufPutChar(b, hex[(v >> (unsigned)shift) & 0xFu]);
    }
}

static void
BufPutKVStr(StrBuf *b, const char *k, const char *v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutStr(b, v ? v : "UNKNOWN");
    BufPutStr(b, "\r\n");
}

static void
BufPutKVU32(StrBuf *b, const char *k, DWORD v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutU32(b, v);
    BufPutStr(b, "\r\n");
}

static void
BufPutKVI32(StrBuf *b, const char *k, int v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutI32(b, v);
    BufPutStr(b, "\r\n");
}

static void
BufPutKVHex32(StrBuf *b, const char *k, DWORD v)
{
    BufPutStr(b, k);
    BufPutChar(b, '=');
    BufPutHex32(b, v);
    BufPutStr(b, "\r\n");
}

static int
WriteStdout(const char *text, DWORD len)
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0u;
    if (hOut == INVALID_HANDLE_VALUE || hOut == NULL) {
        return 0;
    }
    return WriteFile(hOut, text, len, &written, NULL) && written == len;
}

static int
WriteStdoutStr(const char *text)
{
    return WriteStdout(text, StrLenA(text));
}

static int
EmitBuffer(const StrBuf *sb, const char *outPath)
{
    int ok = 1;
    HANDLE hOut;
    if (sb->overflow) {
        return 0;
    }
    hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE && hOut != NULL) {
        if (!WriteStdout(sb->data, sb->len)) {
            ok = 0;
        }
    } else if (!outPath || outPath[0] == '\0') {
        ok = 0;
    }
    if (outPath && outPath[0] != '\0') {
        HANDLE hFile = CreateFileA(
            outPath, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD written = 0u;
        if (hFile == INVALID_HANDLE_VALUE) {
            return 0;
        }
        if (!WriteFile(hFile, sb->data, sb->len, &written, NULL) || written != sb->len) {
            ok = 0;
        }
        CloseHandle(hFile);
    }
    return ok;
}

static const char *
SkipSpaces(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static const char *
NextToken(const char *p, char *out, DWORD cap, int *truncated)
{
    DWORD len = 0u;
    int inQuotes = 0;

    *truncated = 0;
    p = SkipSpaces(p);
    if (*p == '\0') {
        if (cap > 0u) {
            out[0] = '\0';
        }
        return p;
    }
    while (*p != '\0') {
        if (*p == '"') {
            inQuotes = !inQuotes;
            p++;
            continue;
        }
        if (!inQuotes && (*p == ' ' || *p == '\t')) {
            break;
        }
        if (len + 1u < cap) {
            out[len++] = *p;
        } else {
            *truncated = 1;
        }
        p++;
    }
    if (cap > 0u) {
        out[len] = '\0';
    }
    return p;
}

static void
ParseCommandLine(AppConfig *cfg)
{
    const char *p = GetCommandLineA();
    char tok[MAX_OUT_PATH + 16u];
    char pos[6][64];
    DWORD posCount = 0u;
    int truncated = 0;

    ZeroBytes(cfg, (DWORD)sizeof(*cfg));
    cfg->cmd = CMD_STATUS;
    cfg->timeout_sec = DEFAULT_TEST_TIMEOUT_S;

    if (!p) {
        return;
    }
    /* Skip executable token */
    p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);

    while (*(p = SkipSpaces(p)) != '\0') {
        p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);
        if (truncated || tok[0] == '\0') {
            cfg->bad_args = 1;
            return;
        }
        if (tok[0] == '/' || tok[0] == '-') {
            const char *arg = tok + 1;
            if (arg[0] == '-') {
                arg++;
            }
            if (StrEqIgnoreCaseA(arg, "?") || StrEqIgnoreCaseA(arg, "h") ||
                StrEqIgnoreCaseA(arg, "help")) {
                cfg->cmd = CMD_HELP;
                return;
            }
            if (StrStartsWithIgnoreCaseA(arg, "out:")) {
                const char *path = arg + 4;
                if (path[0] == '\0' || !CopyStrSafe(cfg->out_path, MAX_OUT_PATH, path)) {
                    cfg->bad_args = 1;
                    return;
                }
                continue;
            }
            if (StrStartsWithIgnoreCaseA(arg, "timeout:")) {
                DWORD t = 0u;
                if (!ParseU32(arg + 8, &t) || t < MIN_TEST_TIMEOUT_S || t > MAX_TEST_TIMEOUT_S) {
                    cfg->bad_args = 1;
                    return;
                }
                cfg->timeout_sec = t;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "allow-safemode")) {
                cfg->allow_safemode = 1;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "dryrun")) {
                cfg->dryrun = 1;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "probe")) {
                cfg->probe = 1;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "persist")) {
                cfg->persist = 1;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "metrics")) {
                cfg->apply_metrics = 1;
                continue;
            }
            if (StrEqIgnoreCaseA(arg, "status")) {
                if (posCount == 0u) {
                    CopyStrSafe(pos[posCount++], (DWORD)sizeof(pos[0]), "status");
                    continue;
                }
            }
            if (StrEqIgnoreCaseA(arg, "modes")) {
                if (posCount == 0u) {
                    CopyStrSafe(pos[posCount++], (DWORD)sizeof(pos[0]), "modes");
                    continue;
                }
            }
            if (StrEqIgnoreCaseA(arg, "driver")) {
                if (posCount == 0u) {
                    CopyStrSafe(pos[posCount++], (DWORD)sizeof(pos[0]), "driver");
                    continue;
                }
            }
            if (StrEqIgnoreCaseA(arg, "exercise")) {
                if (posCount == 0u) {
                    CopyStrSafe(pos[posCount++], (DWORD)sizeof(pos[0]), "exercise");
                    continue;
                }
            }
            cfg->bad_args = 1;
            return;
        } else {
            if (posCount >= 6u || !CopyStrSafe(pos[posCount], (DWORD)sizeof(pos[0]), tok)) {
                cfg->bad_args = 1;
                return;
            }
            posCount++;
        }
    }

    if (posCount == 0u) {
        cfg->cmd = CMD_STATUS;
        return;
    }

    if (StrEqIgnoreCaseA(pos[0], "help")) {
        cfg->cmd = CMD_HELP;
    } else if (StrEqIgnoreCaseA(pos[0], "status")) {
        if (posCount != 1u) {
            cfg->bad_args = 1;
        } else {
            cfg->cmd = CMD_STATUS;
        }
    } else if (StrEqIgnoreCaseA(pos[0], "modes")) {
        if (posCount != 1u) {
            cfg->bad_args = 1;
        } else {
            cfg->cmd = CMD_MODES;
        }
    } else if (StrEqIgnoreCaseA(pos[0], "driver")) {
        if (posCount != 1u) {
            cfg->bad_args = 1;
        } else {
            cfg->cmd = CMD_DRIVER;
        }
    } else if (StrEqIgnoreCaseA(pos[0], "exercise")) {
        if (posCount != 1u || cfg->dryrun || cfg->probe || cfg->persist || cfg->apply_metrics) {
            cfg->bad_args = 1;
        } else {
            cfg->cmd = CMD_EXERCISE;
        }
    } else if (StrEqIgnoreCaseA(pos[0], "test")) {
        if (posCount < 4u || posCount > 5u) {
            cfg->bad_args = 1;
            return;
        }
        if (!ParseU32(pos[1], &cfg->req_w) || !ParseU32(pos[2], &cfg->req_h) ||
            !ParseU32(pos[3], &cfg->req_bpp)) {
            cfg->bad_args = 1;
            return;
        }
        if (posCount == 5u && !ParseU32(pos[4], &cfg->req_hz)) {
            cfg->bad_args = 1;
            return;
        }
        cfg->cmd = CMD_TEST;
    } else if (StrEqIgnoreCaseA(pos[0], "dpi")) {
        if (posCount == 1u || (posCount == 2u && StrEqIgnoreCaseA(pos[1], "status"))) {
            cfg->cmd = CMD_DPI_STATUS;
        } else if (posCount == 3u && StrEqIgnoreCaseA(pos[1], "set")) {
            if (!ParseU32(pos[2], &cfg->req_dpi)) {
                cfg->bad_args = 1;
                return;
            }
            cfg->cmd = CMD_DPI_SET;
        } else if (posCount == 2u && StrEqIgnoreCaseA(pos[1], "restore")) {
            cfg->cmd = CMD_DPI_RESTORE;
        } else {
            cfg->bad_args = 1;
        }
    } else {
        cfg->bad_args = 1;
    }
}

/* Registry helpers supporting NT5 REG_SZ, REG_MULTI_SZ, REG_DWORD, and REG_BINARY UTF-16LE/DWORD */
static int
ReadRegU32(HKEY key, const char *name, DWORD *outVal)
{
    DWORD type = 0u;
    BYTE raw[4];
    DWORD sz = (DWORD)sizeof(raw);
    if (RegQueryValueExA(key, name, NULL, &type, raw, &sz) != ERROR_SUCCESS) {
        return 0;
    }
    if ((type == REG_DWORD || type == REG_BINARY) && sz == 4u) {
        *outVal = (DWORD)raw[0] | ((DWORD)raw[1] << 8) |
                  ((DWORD)raw[2] << 16) | ((DWORD)raw[3] << 24);
        return 1;
    }
    return 0;
}

static int
ReadRegText(HKEY key, const char *name, char *buf, DWORD cap)
{
    DWORD type = 0u;
    BYTE raw[256];
    DWORD sz = (DWORD)sizeof(raw);
    DWORD i;
    DWORD outLen = 0u;

    if (cap == 0u) {
        return 0;
    }
    buf[0] = '\0';
    if (RegQueryValueExA(key, name, NULL, &type, raw, &sz) != ERROR_SUCCESS || sz == 0u) {
        return 0;
    }
    if (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) {
        for (i = 0u; i < sz && outLen + 1u < cap; i++) {
            char c = (char)raw[i];
            if (c == '\0') {
                if (type == REG_MULTI_SZ && i + 1u < sz && raw[i + 1u] != 0u) {
                    buf[outLen++] = ',';
                    continue;
                }
                break;
            }
            buf[outLen++] = c;
        }
        buf[outLen] = '\0';
        return outLen > 0u;
    }
    if (type == REG_BINARY && sz >= 2u && (sz & 1u) == 0u) {
        /* VideoPortSetRegistryParameters stores HardwareInformation.* as UTF-16LE REG_BINARY */
        for (i = 0u; i + 1u < sz && outLen + 1u < cap; i += 2u) {
            WORD wc = (WORD)((WORD)raw[i] | ((WORD)raw[i + 1u] << 8));
            if (wc == 0u) {
                break;
            }
            buf[outLen++] = (wc >= 0x20u && wc <= 0x7Eu) ? (char)wc : '?';
        }
        buf[outLen] = '\0';
        return outLen > 0u;
    }
    return 0;
}

static int
FileExistsA(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return (attr != 0xFFFFFFFFu) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0u);
}

static int g_disp_is_wow64;

static int
SysFileExists(const char *relSubpath)
{
    char dir[220];
    char full[260];
    int exists;
    ZeroBytes(dir, (DWORD)sizeof(dir));
    if (GetSystemDirectoryA(dir, (DWORD)sizeof(dir)) == 0u) {
        return 0;
    }
    if (!CopyStrSafe(full, (DWORD)sizeof(full), dir) ||
        !AppendStrSafe(full, (DWORD)sizeof(full), "\\") ||
        !AppendStrSafe(full, (DWORD)sizeof(full), relSubpath)) {
        return 0;
    }
#ifndef GXP_DISP_HOST_TEST
    {
        GXP_WOW64_FS_REDIR redir;
        (void)gxp_wow64_fs_disable(&redir, g_disp_is_wow64);
        exists = FileExistsA(full);
        gxp_wow64_fs_revert(&redir);
    }
#else
    exists = FileExistsA(full);
#endif
    return exists;
}

#ifdef GXP_DISP_HOST_TEST
static DWORD
ParseSpMajor(const char *csd)
{
    DWORD i = 0u;
    if (!csd) {
        return 0u;
    }
    while (csd[i] != '\0') {
        if (csd[i] >= '0' && csd[i] <= '9') {
            return (DWORD)(csd[i] - '0');
        }
        i++;
    }
    return 0u;
}
#endif

static const char *
ClassifyNt5Edition(DWORD platform, DWORD major, DWORD minor, DWORD spMajor)
{
    if (platform != VER_PLATFORM_WIN32_NT || major != 5u) {
        return "NON_NT5";
    }
    if (minor == 0u) {
        return (spMajor >= 4u) ? "WIN2000_SP4" : "WIN2000_OTHER";
    }
    if (minor == 1u) {
        return (spMajor >= 3u) ? "WINXP_SP3" : "WINXP_OTHER";
    }
    if (minor == 2u) {
        return "NT52_SERVER2003";
    }
    return "NT5_OTHER";
}

static int
NormalizeDeviceKeyToHklm(const char *deviceKey, char *outPath, DWORD cap)
{
    static const char pfx1[] = "\\Registry\\Machine\\";
    static const char pfx2[] = "\\REGISTRY\\MACHINE\\";
    if (!deviceKey || deviceKey[0] == '\0') {
        return 0;
    }
    if (StrStartsWithIgnoreCaseA(deviceKey, pfx1)) {
        return CopyStrSafe(outPath, cap, deviceKey + (sizeof(pfx1) - 1u));
    }
    if (StrStartsWithIgnoreCaseA(deviceKey, pfx2)) {
        return CopyStrSafe(outPath, cap, deviceKey + (sizeof(pfx2) - 1u));
    }
    return 0;
}

static const char *
ClassifyInstalledDrivers(const char *s)
{
    if (!s || s[0] == '\0') {
        return "MISSING";
    }
    if (StrContainsIgnoreCaseA(s, "framebuf")) {
        return "FRAMEBUF";
    }
    if (StrContainsIgnoreCaseA(s, "vga256") || StrContainsIgnoreCaseA(s, "vga64k") ||
        StrEqIgnoreCaseA(s, "vga") || StrContainsIgnoreCaseA(s, "vga,")) {
        return "VGA";
    }
    return "CUSTOM";
}

static const char *
ClassifyServiceName(const char *s)
{
    if (!s || s[0] == '\0') {
        return "NONE";
    }
    if (StrEqIgnoreCaseA(s, "gxpvbe")) {
        return "GXPVBE";
    }
    if (StrEqIgnoreCaseA(s, "vgasave")) {
        return "VGASAVE";
    }
    if (StrEqIgnoreCaseA(s, "vga")) {
        return "VGA";
    }
    return "OTHER";
}

static const char *
ClassifyMiniportVersion(const char *s)
{
    if (!s || s[0] == '\0') {
        return "ABSENT";
    }
    if (StrEqIgnoreCaseA(s, GXP_DRIVER_VERSION_A)) {
        return GXP_DRIVER_VERSION_A;
    }
    return "OTHER";
}

static int
AbsFontHeight(LONG h)
{
    return (h < 0) ? (int)(-h) : (int)h;
}

static void
ProbePci1234(DisplayState *st)
{
    HKEY pci = NULL;
    DWORD idx = 0u;
    char devKeyName[128];

    st->pci_1234_service = "NONE";
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_PCI_1234, 0u, KEY_READ, &pci) != ERROR_SUCCESS) {
        return;
    }
    for (idx = 0u; ; idx++) {
        DWORD len = (DWORD)sizeof(devKeyName);
        if (RegEnumKeyExA(pci, idx, devKeyName, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
            break;
        }
        if (!StrStartsWithIgnoreCaseA(devKeyName, "VEN_1234&DEV_1111")) {
            continue;
        }
        HKEY devKey = NULL;
        if (RegOpenKeyExA(pci, devKeyName, 0u, KEY_READ, &devKey) == ERROR_SUCCESS) {
            DWORD instIdx;
            for (instIdx = 0u; instIdx < 16u; instIdx++) {
                char instName[128];
                DWORD instLen = (DWORD)sizeof(instName);
                HKEY instKey = NULL;
                if (RegEnumKeyExA(devKey, instIdx, instName, &instLen,
                                  NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
                    break;
                }
                if (RegOpenKeyExA(devKey, instName, 0u, KEY_READ, &instKey) == ERROR_SUCCESS) {
                    char svc[64];
                    DWORD cfgFlags = 0u;
                    const char *svcClass = "NONE";
                    if (ReadRegText(instKey, "Service", svc, (DWORD)sizeof(svc))) {
                        svcClass = ClassifyServiceName(svc);
                    }
                    ReadRegU32(instKey, "ConfigFlags", &cfgFlags);
                    if (!st->pci_1234_found ||
                        StrEqIgnoreCaseA(st->pci_1234_service, "NONE") ||
                        StrEqIgnoreCaseA(svcClass, "GXPVBE")) {
                        st->pci_1234_found = 1;
                        st->pci_1234_service = svcClass;
                        st->pci_1234_config_flags = cfgFlags;
                    }
                    RegCloseKey(instKey);
                }
            }
            RegCloseKey(devKey);
        }
    }
    RegCloseKey(pci);
}

static void
ProbeGxpVbeService(DisplayState *st)
{
    SC_HANDLE scm;
    SC_HANDLE svc;
    HKEY sb = NULL;

    st->gxpvbe_svc_state = "ABSENT";
    st->gxpvbe_svc_start_valid = 0;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_SAFEBOOT_MIN, 0u, KEY_READ, &sb) == ERROR_SUCCESS) {
        st->gxpvbe_in_safeboot = 1;
        RegCloseKey(sb);
    } else if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_SAFEBOOT_NET, 0u, KEY_READ, &sb) == ERROR_SUCCESS) {
        st->gxpvbe_in_safeboot = 1;
        RegCloseKey(sb);
    }

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) {
        /* Fallback to read-only registry inspection when SCM access is restricted */
        HKEY sk = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                          "SYSTEM\\CurrentControlSet\\Services\\gxpvbe",
                          0u, KEY_READ, &sk) == ERROR_SUCCESS) {
            st->gxpvbe_svc_state = "REGISTERED";
            if (ReadRegU32(sk, "Start", &st->gxpvbe_svc_start)) {
                st->gxpvbe_svc_start_valid = 1;
            }
            RegCloseKey(sk);
        }
        return;
    }

    svc = OpenServiceA(scm, GXP_SERVICE_NAME_A, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (svc) {
        SERVICE_STATUS ss;
        BYTE cfgBuf[512];
        DWORD needed = 0u;
        ZeroBytes(&ss, (DWORD)sizeof(ss));
        if (QueryServiceStatus(svc, &ss)) {
            if (ss.dwCurrentState == SERVICE_RUNNING) {
                st->gxpvbe_svc_state = "RUNNING";
            } else if (ss.dwCurrentState == SERVICE_STOPPED) {
                st->gxpvbe_svc_state = "STOPPED";
            } else {
                st->gxpvbe_svc_state = "OTHER";
            }
        }
        ZeroBytes(cfgBuf, (DWORD)sizeof(cfgBuf));
        if (QueryServiceConfigA(svc, (LPQUERY_SERVICE_CONFIGA)cfgBuf,
                                (DWORD)sizeof(cfgBuf), &needed)) {
            LPQUERY_SERVICE_CONFIGA q = (LPQUERY_SERVICE_CONFIGA)cfgBuf;
            st->gxpvbe_svc_start = q->dwStartType;
            st->gxpvbe_svc_start_valid = 1;
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

static void
ProbeActiveDeviceKey(DisplayState *st)
{
    HKEY dk = NULL;
    char text[128];

    st->installed_drivers_class = "MISSING";
    st->vga_compatible = -1;
    st->miniport_drv_ver = "ABSENT";
    st->adapter_driver_class = "OTHER";

    if (st->primary_dev_key_hklm[0] == '\0') {
        /* Fallback: check HARDWARE\DEVICEMAP\VIDEO \Device\Video0 */
        HKEY vm = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_DEVICEMAP_VID, 0u, KEY_READ, &vm) == ERROR_SUCCESS) {
            char rawKey[256];
            if (ReadRegText(vm, "\\Device\\Video0", rawKey, (DWORD)sizeof(rawKey))) {
                NormalizeDeviceKeyToHklm(rawKey, st->primary_dev_key_hklm,
                                         (DWORD)sizeof(st->primary_dev_key_hklm));
            }
            RegCloseKey(vm);
        }
    }

    if (st->primary_dev_key_hklm[0] != '\0' &&
        RegOpenKeyExA(HKEY_LOCAL_MACHINE, st->primary_dev_key_hklm, 0u, KEY_READ, &dk) == ERROR_SUCCESS) {
        DWORD v = 0u;
        if (ReadRegText(dk, "InstalledDisplayDrivers", text, (DWORD)sizeof(text))) {
            st->installed_drivers_class = ClassifyInstalledDrivers(text);
        }
        if (ReadRegU32(dk, "VgaCompatible", &v)) {
            st->vga_compatible = (int)v;
        }
        if (ReadRegU32(dk, GXP_REG_APERTURE_A, &st->miniport_aperture_bytes)) {
            st->miniport_telemetry = 1;
            ReadRegU32(dk, GXP_REG_BGA_ID_A, &st->miniport_bga_id);
            ReadRegU32(dk, GXP_REG_BAR0_BASE_A, &st->miniport_bar0_base);
            ReadRegU32(dk, GXP_REG_BAR0_LEN_A, &st->miniport_bar0_bytes);
            ReadRegU32(dk, GXP_REG_BGA_MEM_A, &st->miniport_bga_mem_bytes);
            ReadRegU32(dk, GXP_REG_MODE_COUNT_A, &st->miniport_mode_count);
            if (ReadRegText(dk, GXP_REG_DRV_VER_A, text, (DWORD)sizeof(text))) {
                st->miniport_drv_ver = ClassifyMiniportVersion(text);
            }
        }
        RegCloseKey(dk);
    }

    if (st->miniport_telemetry && StrEqIgnoreCaseA(st->installed_drivers_class, "FRAMEBUF")) {
        st->adapter_driver_class = "GXPVBE_FRAMEBUF";
    } else if (StrContainsIgnoreCaseA(st->primary_dev_key_hklm, "VgaSave")) {
        st->adapter_driver_class = "INBOX_VGASAVE";
    } else if (StrContainsIgnoreCaseA(st->primary_dev_key_hklm, "\\vga\\") ||
               StrEqIgnoreCaseA(st->installed_drivers_class, "VGA")) {
        st->adapter_driver_class = "INBOX_VGA";
    } else if (StrEqIgnoreCaseA(st->pci_1234_service, "GXPVBE")) {
        st->adapter_driver_class = "GXPVBE_FRAMEBUF";
    } else if (StrEqIgnoreCaseA(st->pci_1234_service, "VGASAVE")) {
        st->adapter_driver_class = "INBOX_VGASAVE";
    }
}

static void
ProbeDpiAndMetrics(DisplayState *st)
{
    HKEY k = NULL;
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, 0u, KEY_READ, &k) == ERROR_SUCCESS) {
        st->dpi_fontdpi_present = ReadRegU32(k, "LogPixels", &st->dpi_fontdpi_val);
        RegCloseKey(k);
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, 0u, KEY_READ, &k) == ERROR_SUCCESS) {
        st->dpi_hwprof_present = ReadRegU32(k, "LogPixels", &st->dpi_hwprof_val);
        RegCloseKey(k);
    }
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, 0u, KEY_READ, &k) == ERROR_SUCCESS) {
        st->dpi_hkcu_present = ReadRegU32(k, "LogPixels", &st->dpi_hkcu_val);
        RegCloseKey(k);
    }
    if (RegOpenKeyExA(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, 0u, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD magic = 0u;
        DWORD ver = 0u;
        if (ReadRegU32(k, "Magic", &magic) && ReadRegU32(k, "Version", &ver) &&
            magic == DPI_BACKUP_MAGIC && ver == DPI_BACKUP_VERSION) {
            st->dpi_backup_present = 1;
        }
        RegCloseKey(k);
    }

    ZeroBytes(&ncm, (DWORD)sizeof(ncm));
    ZeroBytes(&icm, (DWORD)sizeof(icm));
    ncm.cbSize = (UINT)sizeof(ncm);
    icm.cbSize = (UINT)sizeof(icm);
    if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, (UINT)sizeof(ncm), &ncm, 0u) &&
        SystemParametersInfoA(SPI_GETICONMETRICS, (UINT)sizeof(icm), &icm, 0u)) {
        st->metrics_ok = 1;
        st->metrics_caption_h = ncm.iCaptionHeight;
        st->metrics_menu_h = ncm.iMenuHeight;
        st->metrics_caption_font_px = AbsFontHeight(ncm.lfCaptionFont.lfHeight);
        st->metrics_menu_font_px = AbsFontHeight(ncm.lfMenuFont.lfHeight);
        st->metrics_icon_font_px = AbsFontHeight(icm.lfFont.lfHeight);
        st->metrics_icon_hspace = icm.iHorzSpacing;
        st->metrics_icon_vspace = icm.iVertSpacing;
    }
}

static void
CollectDisplayState(DisplayState *st)
{
    OSVERSIONINFOA osvi;
    HDC hdc;
    DWORD i;

    ZeroBytes(st, (DWORD)sizeof(*st));
    ZeroBytes(&osvi, (DWORD)sizeof(osvi));
    osvi.dwOSVersionInfoSize = (DWORD)sizeof(osvi);
#ifndef GXP_DISP_HOST_TEST
    {
        GXP_OS_INFO os;
        gxp_os_query(&os);
        st->os_major = os.major;
        st->os_minor = os.minor;
        st->os_build = os.build;
        st->os_platform = os.platform;
        st->os_sp_major = (DWORD)os.sp_major;
        g_disp_is_wow64 = (int)os.is_wow64;
        if (os.kind == GXP_OS_KIND_WIN2K_X86 || os.kind == GXP_OS_KIND_WINXP_X86) {
            st->os_edition = ClassifyNt5Edition(
                st->os_platform, st->os_major, st->os_minor, st->os_sp_major);
            st->is_nt5 = 1;
        } else if (os.kind == GXP_OS_KIND_WINXP_X64 && os.build == 3790u) {
            st->os_edition = (os.sp_major >= 2u) ? "WINXP_X64_SP2" : "WINXP_X64_OTHER";
            st->is_nt5 = 1;
        } else if (os.is_server2003) {
            st->os_edition = "NT52_SERVER2003";
            st->is_nt5 = 0;
        } else {
            st->os_edition = ClassifyNt5Edition(
                st->os_platform, st->os_major, st->os_minor, st->os_sp_major);
            st->is_nt5 = 0;
        }
    }
#else
    g_disp_is_wow64 = 0;
    if (GetVersionExA(&osvi)) {
        st->os_major = osvi.dwMajorVersion;
        st->os_minor = osvi.dwMinorVersion;
        st->os_build = osvi.dwBuildNumber & 0xFFFFu;
        st->os_platform = osvi.dwPlatformId;
        st->os_sp_major = ParseSpMajor(osvi.szCSDVersion);
        st->os_edition = ClassifyNt5Edition(
            st->os_platform, st->os_major, st->os_minor, st->os_sp_major);
        st->is_nt5 = (st->os_platform == VER_PLATFORM_WIN32_NT && st->os_major == 5u) ? 1 : 0;
    } else {
        st->os_edition = "UNKNOWN";
    }
#endif

    st->safe_mode = GetSystemMetrics(SM_CLEANBOOT);
    if (st->safe_mode == 0) {
        st->safe_mode_class = "NORMAL";
    } else if (st->safe_mode == 1) {
        st->safe_mode_class = "MINIMAL";
    } else {
        st->safe_mode_class = "NETWORK";
    }

    st->monitors = GetSystemMetrics(SM_CMONITORS);
    if (st->monitors <= 0) {
        st->monitors = 1;
    }

    hdc = GetDC(NULL);
    if (hdc) {
        st->disp_w = GetDeviceCaps(hdc, HORZRES);
        st->disp_h = GetDeviceCaps(hdc, VERTRES);
        st->disp_bpp = GetDeviceCaps(hdc, PLANES) * GetDeviceCaps(hdc, BITSPIXEL);
        st->disp_vrefresh = GetDeviceCaps(hdc, VREFRESH);
        st->dpi_gdi_x = GetDeviceCaps(hdc, LOGPIXELSX);
        st->dpi_gdi_y = GetDeviceCaps(hdc, LOGPIXELSY);
        ReleaseDC(NULL, hdc);
    }

    for (i = 0u; i < 16u; i++) {
        DISPLAY_DEVICEA dd;
        ZeroBytes(&dd, (DWORD)sizeof(dd));
        dd.cb = (DWORD)sizeof(dd);
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0u)) {
            break;
        }
        st->adapter_count++;
        if (!st->primary_found ||
            (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0u) {
            st->primary_found = 1;
            st->primary_state_flags = dd.StateFlags;
            CopyStrSafe(st->primary_dev_name, (DWORD)sizeof(st->primary_dev_name), dd.DeviceName);
            NormalizeDeviceKeyToHklm(dd.DeviceKey, st->primary_dev_key_hklm,
                                     (DWORD)sizeof(st->primary_dev_key_hklm));
            if ((dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0u) {
                break;
            }
        }
    }

    st->gxpvbe_sys_file    = SysFileExists("drivers\\gxpvbe.sys");
    st->inbox_framebuf_dll = SysFileExists("framebuf.dll");
    st->inbox_vga_sys      = SysFileExists("drivers\\vga.sys");
    st->inbox_vgasave_sys  = SysFileExists("drivers\\vgasave.sys");

    ProbePci1234(st);
    ProbeGxpVbeService(st);
    ProbeActiveDeviceKey(st);
    ProbeDpiAndMetrics(st);

    if (!st->is_nt5) {
        st->pass = 0;
        st->reason = "NON_NT5_OS";
    } else if (st->disp_w <= 0 || st->disp_h <= 0 || st->disp_bpp <= 0) {
        st->pass = 0;
        st->reason = "INVALID_DISPLAY_CAPS";
    } else if (!st->inbox_vga_sys || !st->inbox_framebuf_dll) {
        st->pass = 0;
        st->reason = "INBOX_RECOVERY_MISSING";
    } else if (st->gxpvbe_in_safeboot) {
        st->pass = 0;
        st->reason = "GXPVBE_IN_SAFEBOOT_HAZARD";
    } else if (!st->primary_found) {
        st->pass = 0;
        st->reason = "NO_PRIMARY_ADAPTER";
    } else if (st->safe_mode != 0) {
        st->pass = 0;
        st->reason = "SAFE_MODE_BOOT";
    } else {
        st->pass = 1;
        st->reason = "DISPLAY_OK";
    }
}

static const char *
DispChangeStatusStr(LONG rc)
{
    switch (rc) {
    case DISP_CHANGE_SUCCESSFUL: return "DISP_CHANGE_SUCCESSFUL";
    case DISP_CHANGE_RESTART:    return "DISP_CHANGE_RESTART";
    case DISP_CHANGE_FAILED:     return "DISP_CHANGE_FAILED";
    case DISP_CHANGE_BADMODE:    return "DISP_CHANGE_BADMODE";
    case DISP_CHANGE_NOTUPDATED: return "DISP_CHANGE_NOTUPDATED";
    case DISP_CHANGE_BADFLAGS:   return "DISP_CHANGE_BADFLAGS";
    case DISP_CHANGE_BADPARAM:   return "DISP_CHANGE_BADPARAM";
    default:                     return "DISP_CHANGE_OTHER";
    }
}

static int
RunStatusCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    int retina1728;
    int retina3456;

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));

    retina1728 = st.miniport_telemetry &&
                 GxpModeAllowedForAperture(GXP_J516C_HALF_W, GXP_J516C_HALF_H, 32u,
                                           st.miniport_aperture_bytes);
    retina3456 = st.miniport_telemetry &&
                 GxpModeAllowedForAperture(GXP_J516C_NATIVE_W, GXP_J516C_NATIVE_H, 32u,
                                           st.miniport_aperture_bytes);

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_CHECK", "1");
    BufPutKVStr(&sb, "RESULT", st.pass ? "PASS" : "FAIL");
    BufPutKVStr(&sb, "REASON", st.reason);

    BufPutKVStr(&sb, "OS_EDITION", st.os_edition);
    BufPutKVU32(&sb, "OS_MAJOR", st.os_major);
    BufPutKVU32(&sb, "OS_MINOR", st.os_minor);
    BufPutKVU32(&sb, "OS_BUILD", st.os_build);
    BufPutKVU32(&sb, "OS_SP_MAJOR", st.os_sp_major);
    BufPutKVI32(&sb, "SAFE_MODE", st.safe_mode);
    BufPutKVStr(&sb, "SAFE_MODE_CLASS", st.safe_mode_class);
    BufPutKVI32(&sb, "MONITORS", st.monitors);

    BufPutKVI32(&sb, "DISPLAY_W", st.disp_w);
    BufPutKVI32(&sb, "DISPLAY_H", st.disp_h);
    BufPutKVI32(&sb, "DISPLAY_BPP", st.disp_bpp);
    BufPutKVI32(&sb, "DISPLAY_VREFRESH", st.disp_vrefresh);
    BufPutKVI32(&sb, "DISPLAY_LOGPIXELSX", st.dpi_gdi_x);
    BufPutKVI32(&sb, "DISPLAY_LOGPIXELSY", st.dpi_gdi_y);

    BufPutKVU32(&sb, "ADAPTER_COUNT", st.adapter_count);
    BufPutKVStr(&sb, "ADAPTER_PRIMARY_FOUND", st.primary_found ? "YES" : "NO");
    BufPutKVHex32(&sb, "ADAPTER_STATE_FLAGS", st.primary_state_flags);
    BufPutKVStr(&sb, "ADAPTER_DRIVER_CLASS", st.adapter_driver_class);
    BufPutKVStr(&sb, "INSTALLED_DISPLAY_DRIVERS", st.installed_drivers_class);
    BufPutKVI32(&sb, "VGA_COMPATIBLE", st.vga_compatible);

    BufPutKVStr(&sb, "MINIPORT_TELEMETRY", st.miniport_telemetry ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "MINIPORT_DRIVER_VERSION", st.miniport_drv_ver);
    BufPutKVHex32(&sb, "MINIPORT_BGA_ID", st.miniport_bga_id);
    BufPutKVHex32(&sb, "MINIPORT_BAR0_BASE", st.miniport_bar0_base);
    BufPutKVU32(&sb, "MINIPORT_BAR0_BYTES", st.miniport_bar0_bytes);
    BufPutKVU32(&sb, "MINIPORT_BGA_MEM_BYTES", st.miniport_bga_mem_bytes);
    BufPutKVU32(&sb, "MINIPORT_VERIFIED_APERTURE_BYTES", st.miniport_aperture_bytes);
    BufPutKVU32(&sb, "MINIPORT_MODE_COUNT", st.miniport_mode_count);
    BufPutKVStr(&sb, "RETINA_1728_VIABLE", retina1728 ? "YES" : "NO");
    BufPutKVStr(&sb, "RETINA_3456_VIABLE", retina3456 ? "YES" : "NO");

    BufPutKVStr(&sb, "PCI_1234_1111_FOUND", st.pci_1234_found ? "YES" : "NO");
    BufPutKVStr(&sb, "PCI_1234_1111_SERVICE", st.pci_1234_service);
    BufPutKVHex32(&sb, "PCI_1234_1111_CONFIG_FLAGS", st.pci_1234_config_flags);

    BufPutKVStr(&sb, "GXPVBE_SERVICE_STATE", st.gxpvbe_svc_state);
    if (st.gxpvbe_svc_start_valid) {
        BufPutKVU32(&sb, "GXPVBE_SERVICE_START", st.gxpvbe_svc_start);
    } else {
        BufPutKVStr(&sb, "GXPVBE_SERVICE_START", "ABSENT");
    }
    BufPutKVStr(&sb, "GXPVBE_IN_SAFEBOOT", st.gxpvbe_in_safeboot ? "YES_HAZARD" : "NO");
    BufPutKVStr(&sb, "GXPVBE_SYS_FILE", st.gxpvbe_sys_file ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "INBOX_FRAMEBUF_DLL", st.inbox_framebuf_dll ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "INBOX_VGA_SYS", st.inbox_vga_sys ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "INBOX_VGASAVE_SYS", st.inbox_vgasave_sys ? "PRESENT" : "ABSENT");

    BufPutKVI32(&sb, "DPI_GDI_X", st.dpi_gdi_x);
    BufPutKVI32(&sb, "DPI_GDI_Y", st.dpi_gdi_y);
    if (st.dpi_fontdpi_present) {
        BufPutKVU32(&sb, "DPI_REG_FONTDPI", st.dpi_fontdpi_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_FONTDPI", "ABSENT");
    }
    if (st.dpi_hwprof_present) {
        BufPutKVU32(&sb, "DPI_REG_HWPROF", st.dpi_hwprof_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_HWPROF", "ABSENT");
    }
    if (st.dpi_hkcu_present) {
        BufPutKVU32(&sb, "DPI_REG_HKCU", st.dpi_hkcu_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_HKCU", "ABSENT");
    }
    BufPutKVStr(&sb, "DPI_BACKUP_STATE", st.dpi_backup_present ? "PRESENT" : "ABSENT");

    BufPutKVI32(&sb, "METRICS_CAPTION_H", st.metrics_caption_h);
    BufPutKVI32(&sb, "METRICS_MENU_H", st.metrics_menu_h);
    BufPutKVI32(&sb, "METRICS_CAPTION_FONT_PX", st.metrics_caption_font_px);
    BufPutKVI32(&sb, "METRICS_MENU_FONT_PX", st.metrics_menu_font_px);
    BufPutKVI32(&sb, "METRICS_ICON_FONT_PX", st.metrics_icon_font_px);
    BufPutKVI32(&sb, "METRICS_ICON_HSPACE", st.metrics_icon_hspace);
    BufPutKVI32(&sb, "METRICS_ICON_VSPACE", st.metrics_icon_vspace);

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return st.pass ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static int
RunModesCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    DEVMODEA curDm;
    DEVMODEA regDm;
    const char *devName;
    int hasCur;
    int hasReg;
    int hasHalfRetina = 0;
    int hasNativeRetina = 0;
    DWORD i;
    DWORD count = 0u;

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));
    devName = st.primary_found ? st.primary_dev_name : NULL;

    ZeroBytes(&curDm, (DWORD)sizeof(curDm));
    curDm.dmSize = (WORD)sizeof(curDm);
    hasCur = EnumDisplaySettingsA(devName, ENUM_CURRENT_SETTINGS, &curDm) ? 1 : 0;

    ZeroBytes(&regDm, (DWORD)sizeof(regDm));
    regDm.dmSize = (WORD)sizeof(regDm);
    hasReg = EnumDisplaySettingsA(devName, ENUM_REGISTRY_SETTINGS, &regDm) ? 1 : 0;

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_MODES", "1");
    BufPutKVStr(&sb, "ADAPTER_DRIVER_CLASS", st.adapter_driver_class);
    BufPutKVU32(&sb, "MINIPORT_VERIFIED_APERTURE_BYTES", st.miniport_aperture_bytes);
    if (hasCur) {
        BufPutStr(&sb, "CURRENT_MODE=");
        BufPutU32(&sb, curDm.dmPelsWidth);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, curDm.dmPelsHeight);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, curDm.dmBitsPerPel);
        BufPutChar(&sb, '@');
        BufPutU32(&sb, curDm.dmDisplayFrequency);
        BufPutStr(&sb, "\r\n");
    } else {
        BufPutKVStr(&sb, "CURRENT_MODE", "UNKNOWN");
    }
    if (hasReg) {
        BufPutStr(&sb, "REGISTRY_MODE=");
        BufPutU32(&sb, regDm.dmPelsWidth);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, regDm.dmPelsHeight);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, regDm.dmBitsPerPel);
        BufPutChar(&sb, '@');
        BufPutU32(&sb, regDm.dmDisplayFrequency);
        BufPutStr(&sb, "\r\n");
    } else {
        BufPutKVStr(&sb, "REGISTRY_MODE", "UNKNOWN");
    }

    for (i = 0u; i < MAX_ENUM_MODES; i++) {
        DEVMODEA dm;
        uint64_t bytes64;
        const char *apTag;

        ZeroBytes(&dm, (DWORD)sizeof(dm));
        dm.dmSize = (WORD)sizeof(dm);
        if (!EnumDisplaySettingsA(devName, i, &dm)) {
            break;
        }
        if (dm.dmPelsWidth == GXP_J516C_HALF_W && dm.dmPelsHeight == GXP_J516C_HALF_H &&
            dm.dmBitsPerPel == 32u) {
            hasHalfRetina = 1;
        }
        if (dm.dmPelsWidth == GXP_J516C_NATIVE_W && dm.dmPelsHeight == GXP_J516C_NATIVE_H &&
            dm.dmBitsPerPel == 32u) {
            hasNativeRetina = 1;
        }
        bytes64 = (uint64_t)dm.dmPelsWidth * (uint64_t)dm.dmPelsHeight *
                  (uint64_t)((dm.dmBitsPerPel + 7u) / 8u);
        if (st.miniport_aperture_bytes > 0u) {
            apTag = (bytes64 <= (uint64_t)st.miniport_aperture_bytes) ? "OK" : "OVER_VERIFIED";
        } else {
            apTag = (bytes64 <= (uint64_t)GXP_BASE_LFB_BYTES) ? "OK_16M" : "REQUIRES_32M";
        }

        BufPutStr(&sb, "MODE_");
        BufPutU32(&sb, count);
        BufPutChar(&sb, '=');
        BufPutU32(&sb, dm.dmPelsWidth);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, dm.dmPelsHeight);
        BufPutChar(&sb, 'x');
        BufPutU32(&sb, dm.dmBitsPerPel);
        BufPutChar(&sb, '@');
        BufPutU32(&sb, dm.dmDisplayFrequency);
        BufPutStr(&sb, " BYTES=");
        BufPutU32(&sb, (bytes64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (DWORD)bytes64);
        BufPutStr(&sb, " APERTURE=");
        BufPutStr(&sb, apTag);
        if (hasCur && dm.dmPelsWidth == curDm.dmPelsWidth &&
            dm.dmPelsHeight == curDm.dmPelsHeight &&
            dm.dmBitsPerPel == curDm.dmBitsPerPel &&
            dm.dmDisplayFrequency == curDm.dmDisplayFrequency) {
            BufPutStr(&sb, " CURRENT");
        }
        BufPutStr(&sb, "\r\n");
        count++;
    }

    BufPutKVU32(&sb, "MODE_TOTAL", count);
    BufPutKVStr(&sb, "RECOMMENDED_HALF_RETINA_1728x1117x32", hasHalfRetina ? "AVAILABLE" : "UNAVAILABLE");
    BufPutKVStr(&sb, "RECOMMENDED_NATIVE_RETINA_3456x2234x32", hasNativeRetina ? "AVAILABLE" : "UNAVAILABLE");
    BufPutKVStr(&sb, "RESULT", count > 0u ? "PASS" : "FAIL");

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return count > 0u ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static DWORD
ColorChanDiff(DWORD a, DWORD b)
{
    return (a >= b) ? (a - b) : (b - a);
}

static int
ColorMatchesForBpp(COLORREF expected, COLORREF placed, COLORREF actual, int bpp)
{
    if (placed == CLR_INVALID || actual == CLR_INVALID) {
        return 0;
    }
    if (bpp >= 24) {
        return placed == expected && actual == expected;
    }
    /* 16-bpp RGB565 quantizes 8-bit channels; require readback == placed within <= 8 per channel */
    if (actual != placed) {
        return 0;
    }
    if (ColorChanDiff(expected & 0xFFu, actual & 0xFFu) > 8u ||
        ColorChanDiff((expected >> 8) & 0xFFu, (actual >> 8) & 0xFFu) > 8u ||
        ColorChanDiff((expected >> 16) & 0xFFu, (actual >> 16) & 0xFFu) > 8u) {
        return 0;
    }
    return 1;
}

static void
PrepareDevModeFields(DEVMODEA *dm)
{
    dm->dmSize = (WORD)sizeof(*dm);
    dm->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (dm->dmDisplayFrequency > 1u) {
        dm->dmFields |= DM_DISPLAYFREQUENCY;
    }
}

static LONG
RestoreDisplayModeReliable(const char *devName, const DEVMODEA *savedDm,
                           int hasRegBefore, const DEVMODEA *regBefore)
{
    DEVMODEA dm;
    LONG rc;

    CopyBytes(&dm, savedDm, (DWORD)sizeof(dm));
    PrepareDevModeFields(&dm);
    rc = ChangeDisplaySettingsExA(devName, &dm, NULL, 0u, NULL);
    if (rc == DISP_CHANGE_SUCCESSFUL) {
        return rc;
    }
    if ((dm.dmFields & DM_DISPLAYFREQUENCY) != 0u) {
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
        rc = ChangeDisplaySettingsExA(devName, &dm, NULL, 0u, NULL);
        if (rc == DISP_CHANGE_SUCCESSFUL) {
            return rc;
        }
    }
    if (hasRegBefore &&
        regBefore->dmPelsWidth == savedDm->dmPelsWidth &&
        regBefore->dmPelsHeight == savedDm->dmPelsHeight &&
        regBefore->dmBitsPerPel == savedDm->dmBitsPerPel) {
        rc = ChangeDisplaySettingsExA(devName, NULL, NULL, 0u, NULL);
    }
    return rc;
}

static int
RunEdgeAndCursorProbe(int w, int h, int bpp, int *cornersOk, int *cursorOk)
{
    HDC dc;
    int i;
    int cOk = 1;
    int mOk = 0;
    POINT orig;
    POINT check;

    *cornersOk = 0;
    *cursorOk = 0;
    if (w < 4 || h < 4) {
        return 0;
    }

    dc = GetDC(NULL);
    if (dc) {
        for (i = 0; i < 4; i++) {
            int x = (i & 1) ? (w - 2) : 1;
            int y = (i & 2) ? (h - 2) : 1;
            COLORREF before = GetPixel(dc, x, y);
            COLORREF probeVal = RGB(23 + i * 43, 55, 128 - i * 31);
            COLORREF placed;
            COLORREF got;
            if (before == CLR_INVALID) {
                cOk = 0;
                break;
            }
            placed = SetPixel(dc, x, y, probeVal);
            got = GetPixel(dc, x, y);
            if (!ColorMatchesForBpp(probeVal, placed, got, bpp)) {
                cOk = 0;
            }
            if (SetPixel(dc, x, y, before) == CLR_INVALID) {
                cOk = 0;
            }
        }
        ReleaseDC(NULL, dc);
    } else {
        cOk = 0;
    }

    if (GetCursorPos(&orig) && SetCursorPos(w - 2, h - 2)) {
        mOk = (GetCursorPos(&check) && check.x == w - 2 && check.y == h - 2) ? 1 : 0;
        if (!SetCursorPos(orig.x, orig.y)) {
            mOk = 0;
        }
    }

    *cornersOk = cOk;
    *cursorOk = mOk;
    return cOk && mOk;
}

/* Wait up to timeoutSec for interactive 'Y' confirmation on console stdin.
 * Returns: 1 = user pressed Y, 0 = cancelled / timed out / non-interactive stdin. */
static int
WaitForInteractiveConfirm(DWORD timeoutSec, int *wasInteractive, int *userCancelled)
{
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0u;
    DWORD startTick;
    DWORD timeoutMs = timeoutSec * 1000u;

    *wasInteractive = 0;
    *userCancelled = 0;

    if (hIn == INVALID_HANDLE_VALUE || hIn == NULL || !GetConsoleMode(hIn, &mode)) {
        /* Non-interactive / redirected stdin: never auto-confirm */
        return 0;
    }

    *wasInteractive = 1;
    FlushConsoleInputBuffer(hIn);
    WriteStdoutStr("Press Y to confirm this display mode, or N/ESC to revert immediately...\r\n");

    startTick = GetTickCount();
    for (;;) {
        DWORD elapsed = GetTickCount() - startTick;
        INPUT_RECORD rec;
        DWORD avail = 0u;
        DWORD nRead = 0u;

        if (elapsed >= timeoutMs) {
            return 0;
        }
        if (PeekConsoleInputA(hIn, &rec, 1u, &avail) && avail > 0u) {
            if (ReadConsoleInputA(hIn, &rec, 1u, &nRead) && nRead > 0u &&
                rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) {
                char ch = rec.Event.KeyEvent.uChar.AsciiChar;
                WORD vk = rec.Event.KeyEvent.wVirtualKeyCode;
                if (ch == 'y' || ch == 'Y') {
                    return 1;
                }
                if (ch == 'n' || ch == 'N' || vk == VK_ESCAPE) {
                    *userCancelled = 1;
                    return 0;
                }
            }
        }
        Sleep(100u);
    }
}

static int
ReadLiveGdiGeometry(int *w, int *h, int *bpp)
{
    HDC dc = GetDC(NULL);
    if (!dc) {
        return 0;
    }
    *w = GetDeviceCaps(dc, HORZRES);
    *h = GetDeviceCaps(dc, VERTRES);
    *bpp = GetDeviceCaps(dc, PLANES) * GetDeviceCaps(dc, BITSPIXEL);
    ReleaseDC(NULL, dc);
    return 1;
}

static int
RunTestModeCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    const char *devName;
    DEVMODEA savedDm;
    DEVMODEA targetDm;
    int foundMode = 0;
    DWORD i;
    LONG rc;
    int liveW = 0, liveH = 0, liveBpp = 0;
    int postW = 0, postH = 0, postBpp = 0;
    int cornersOk = 0, cursorOk = 0;
    int confirmed = 0, wasInteractive = 0, userCancelled = 0;
    int restored = 0, persisted = 0;
    int pass = 0;
    const char *reason = "UNKNOWN";

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));
    devName = st.primary_found ? st.primary_dev_name : NULL;

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_TEST", "1");
    BufPutKVU32(&sb, "REQUEST_W", cfg->req_w);
    BufPutKVU32(&sb, "REQUEST_H", cfg->req_h);
    BufPutKVU32(&sb, "REQUEST_BPP", cfg->req_bpp);
    BufPutKVU32(&sb, "REQUEST_HZ", cfg->req_hz);
    BufPutKVI32(&sb, "SAFE_MODE", st.safe_mode);
    BufPutKVStr(&sb, "OPT_DRYRUN", cfg->dryrun ? "YES" : "NO");
    BufPutKVStr(&sb, "OPT_PROBE", cfg->probe ? "YES" : "NO");
    BufPutKVStr(&sb, "OPT_PERSIST", cfg->persist ? "YES" : "NO");

    if (!st.is_nt5) {
        reason = "NON_NT5_OS";
        goto done;
    }
    if (st.safe_mode != 0 && !cfg->allow_safemode) {
        reason = "SAFE_MODE_REFUSED";
        goto done;
    }

    ZeroBytes(&savedDm, (DWORD)sizeof(savedDm));
    savedDm.dmSize = (WORD)sizeof(savedDm);
    if (!EnumDisplaySettingsA(devName, ENUM_CURRENT_SETTINGS, &savedDm)) {
        reason = "CANNOT_QUERY_CURRENT_MODE";
        goto done;
    }

    BufPutKVU32(&sb, "SAVED_W", savedDm.dmPelsWidth);
    BufPutKVU32(&sb, "SAVED_H", savedDm.dmPelsHeight);
    BufPutKVU32(&sb, "SAVED_BPP", savedDm.dmBitsPerPel);
    BufPutKVU32(&sb, "SAVED_HZ", savedDm.dmDisplayFrequency);

    if (st.miniport_telemetry && st.miniport_aperture_bytes > 0u) {
        if (!GxpModeAllowedForAperture(cfg->req_w, cfg->req_h, cfg->req_bpp,
                                       st.miniport_aperture_bytes)) {
            reason = "EXCEEDS_VERIFIED_APERTURE";
            goto done;
        }
    }

    ZeroBytes(&targetDm, (DWORD)sizeof(targetDm));
    for (i = 0u; i < MAX_ENUM_MODES; i++) {
        DEVMODEA dm;
        ZeroBytes(&dm, (DWORD)sizeof(dm));
        dm.dmSize = (WORD)sizeof(dm);
        if (!EnumDisplaySettingsA(devName, i, &dm)) {
            break;
        }
        if (dm.dmPelsWidth == cfg->req_w &&
            dm.dmPelsHeight == cfg->req_h &&
            dm.dmBitsPerPel == cfg->req_bpp &&
            (cfg->req_hz == 0u || dm.dmDisplayFrequency == cfg->req_hz)) {
            CopyBytes(&targetDm, &dm, (DWORD)sizeof(targetDm));
            foundMode = 1;
            break;
        }
    }

    if (!foundMode) {
        reason = "MODE_NOT_AVAILABLE";
        goto done;
    }

    PrepareDevModeFields(&targetDm);
    rc = ChangeDisplaySettingsExA(devName, &targetDm, NULL, CDS_TEST, NULL);
    BufPutKVStr(&sb, "CDS_TEST_STATUS", DispChangeStatusStr(rc));
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        reason = "CDS_TEST_REJECTED";
        goto done;
    }

    if (cfg->dryrun) {
        pass = 1;
        reason = "DRYRUN_PASS";
        goto done;
    }

    /* Apply temporary non-persistent mode first (flags = 0 -> zero registry writes) */
    rc = ChangeDisplaySettingsExA(devName, &targetDm, NULL, 0u, NULL);
    BufPutKVStr(&sb, "CDS_TEMP_STATUS", DispChangeStatusStr(rc));
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        reason = "CDS_TEMP_APPLY_FAILED";
        goto done;
    }

    if (!ReadLiveGdiGeometry(&liveW, &liveH, &liveBpp) ||
        liveW != (int)cfg->req_w || liveH != (int)cfg->req_h || liveBpp != (int)cfg->req_bpp) {
        (void)RestoreDisplayModeReliable(devName, &savedDm, 0, NULL);
        restored = 1;
        reason = "LIVE_GEOMETRY_MISMATCH_REVERTED";
        goto done;
    }

    BufPutKVI32(&sb, "LIVE_W", liveW);
    BufPutKVI32(&sb, "LIVE_H", liveH);
    BufPutKVI32(&sb, "LIVE_BPP", liveBpp);

    if (cfg->probe) {
        int probePass = RunEdgeAndCursorProbe(liveW, liveH, liveBpp, &cornersOk, &cursorOk);
        BufPutKVStr(&sb, "PROBE_CORNERS", cornersOk ? "PASS" : "FAIL");
        BufPutKVStr(&sb, "PROBE_CURSOR", cursorOk ? "PASS" : "FAIL");
        if (!probePass) {
            (void)RestoreDisplayModeReliable(devName, &savedDm, 0, NULL);
            restored = 1;
            reason = "PROBE_FAILED_REVERTED";
            goto done;
        }
    }

    confirmed = WaitForInteractiveConfirm(cfg->timeout_sec, &wasInteractive, &userCancelled);
    BufPutKVStr(&sb, "CONFIRM_INTERACTIVE", wasInteractive ? "YES" : "NO");
    BufPutKVStr(&sb, "CONFIRM_ACCEPTED", confirmed ? "YES" : "NO");
    BufPutKVStr(&sb, "CONFIRM_CANCELLED", userCancelled ? "YES" : "NO");

    if (cfg->persist && confirmed) {
        rc = ChangeDisplaySettingsExA(devName, &targetDm, NULL, CDS_UPDATEREGISTRY, NULL);
        BufPutKVStr(&sb, "CDS_PERSIST_STATUS", DispChangeStatusStr(rc));
        if (rc == DISP_CHANGE_SUCCESSFUL || rc == DISP_CHANGE_RESTART) {
            persisted = 1;
            pass = 1;
            reason = (rc == DISP_CHANGE_RESTART) ? "PERSISTED_RESTART_REQUIRED" : "PERSISTED_OK";
            goto done;
        }
        /* Persist failed: revert safely to prior mode */
        (void)RestoreDisplayModeReliable(devName, &savedDm, 0, NULL);
        restored = 1;
        reason = "PERSIST_FAILED_REVERTED";
        goto done;
    }

    /* Always restore prior mode after temporary test or unconfirmed persist */
    rc = RestoreDisplayModeReliable(devName, &savedDm, 0, NULL);
    BufPutKVStr(&sb, "CDS_RESTORE_STATUS", DispChangeStatusStr(rc));
    restored = (rc == DISP_CHANGE_SUCCESSFUL) ? 1 : 0;

    if (ReadLiveGdiGeometry(&postW, &postH, &postBpp) &&
        postW == (int)savedDm.dmPelsWidth && postH == (int)savedDm.dmPelsHeight &&
        postBpp == (int)savedDm.dmBitsPerPel) {
        BufPutKVStr(&sb, "RESTORE_VERIFIED", "YES");
    } else {
        BufPutKVStr(&sb, "RESTORE_VERIFIED", "NO");
        restored = 0;
    }

    if (!restored) {
        reason = "RESTORE_FAILED";
        pass = 0;
    } else if (cfg->persist && !confirmed) {
        if (!wasInteractive) {
            reason = "PERSIST_NONINTERACTIVE_REVERTED";
        } else {
            reason = userCancelled ? "PERSIST_CANCELLED_REVERTED" : "PERSIST_TIMEOUT_REVERTED";
        }
        pass = 0;
    } else {
        reason = confirmed ? "TEST_CONFIRMED_AND_REVERTED" : "TEST_COMPLETED_AND_REVERTED";
        pass = 1;
    }

done:
    BufPutKVStr(&sb, "PERSISTED", persisted ? "YES" : "NO");
    BufPutKVStr(&sb, "RESTORED", restored ? "YES" : "NO");
    BufPutKVStr(&sb, "RESULT", pass ? "PASS" : "FAIL");
    BufPutKVStr(&sb, "REASON", reason);

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return pass ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static DWORD
ExerciseBppRank(DWORD bpp)
{
    if (bpp == 32u) {
        return 3u;
    }
    if (bpp == 24u) {
        return 2u;
    }
    if (bpp == 16u) {
        return 1u;
    }
    return 0u;
}

static DWORD
ExerciseHzRank(DWORD hz)
{
    if (hz == 60u) {
        return 3u;
    }
    if (hz > 1u && hz <= 75u) {
        return 2u;
    }
    if (hz <= 1u) {
        return 1u;
    }
    return 0u;
}

static int
IsBetterExerciseMode(const DEVMODEA *a, const DEVMODEA *b)
{
    DWORD bppA = ExerciseBppRank(a->dmBitsPerPel);
    DWORD bppB = ExerciseBppRank(b->dmBitsPerPel);
    int halfA;
    int halfB;
    uint64_t areaA;
    uint64_t areaB;
    DWORD hzA;
    DWORD hzB;

    if (bppA != bppB) {
        return bppA > bppB;
    }
    halfA = (a->dmPelsWidth == GXP_J516C_HALF_W && a->dmPelsHeight == GXP_J516C_HALF_H) ? 1 : 0;
    halfB = (b->dmPelsWidth == GXP_J516C_HALF_W && b->dmPelsHeight == GXP_J516C_HALF_H) ? 1 : 0;
    if (halfA != halfB) {
        return halfA > halfB;
    }
    areaA = (uint64_t)a->dmPelsWidth * (uint64_t)a->dmPelsHeight;
    areaB = (uint64_t)b->dmPelsWidth * (uint64_t)b->dmPelsHeight;
    if (areaA != areaB) {
        return areaA > areaB;
    }
    if (a->dmPelsWidth != b->dmPelsWidth) {
        return a->dmPelsWidth > b->dmPelsWidth;
    }
    hzA = ExerciseHzRank(a->dmDisplayFrequency);
    hzB = ExerciseHzRank(b->dmDisplayFrequency);
    if (hzA != hzB) {
        return hzA > hzB;
    }
    return a->dmDisplayFrequency < b->dmDisplayFrequency;
}

static DWORD
RunGdiPixelExercise(int w, int h, int bpp, DWORD *pointsPassed)
{
    static const COLORREF probes[5] = {
        RGB(255,   0,   0),
        RGB(  0, 255,   0),
        RGB(  0,   0, 255),
        RGB(255, 255,   0),
        RGB(  0, 255, 255)
    };
    HDC dc;
    int coords[5][2];
    int i;
    DWORD okCount = 0u;

    *pointsPassed = 0u;
    if (w < 4 || h < 4) {
        return EX_ERR_PIXEL_MISMATCH;
    }

    coords[0][0] = 1;       coords[0][1] = 1;
    coords[1][0] = w - 2;   coords[1][1] = 1;
    coords[2][0] = 1;       coords[2][1] = h - 2;
    coords[3][0] = w - 2;   coords[3][1] = h - 2;
    coords[4][0] = w / 2;   coords[4][1] = h / 2;

    dc = GetDC(NULL);
    if (!dc) {
        return EX_ERR_PIXEL_NO_DC;
    }

    for (i = 0; i < 5; i++) {
        int x = coords[i][0];
        int y = coords[i][1];
        COLORREF before = GetPixel(dc, x, y);
        COLORREF probe = probes[i];
        COLORREF placed;
        COLORREF got;

        if (before == CLR_INVALID) {
            ReleaseDC(NULL, dc);
            *pointsPassed = okCount;
            return EX_ERR_PIXEL_READ_INVALID;
        }
        if (probe == before) {
            probe = RGB(255, 0, 255);
            if (probe == before) {
                probe = RGB(0, 0, 0);
            }
        }
        placed = SetPixel(dc, x, y, probe);
        if (placed == CLR_INVALID) {
            ReleaseDC(NULL, dc);
            *pointsPassed = okCount;
            return EX_ERR_PIXEL_WRITE_FAIL;
        }
        got = GetPixel(dc, x, y);
        if (!ColorMatchesForBpp(probe, placed, got, bpp) || got == before) {
            (void)SetPixel(dc, x, y, before);
            ReleaseDC(NULL, dc);
            *pointsPassed = okCount;
            return EX_ERR_PIXEL_MISMATCH;
        }
        if (SetPixel(dc, x, y, before) == CLR_INVALID) {
            ReleaseDC(NULL, dc);
            *pointsPassed = okCount;
            return EX_ERR_PIXEL_RESTORE_FAIL;
        }
        okCount++;
    }

    ReleaseDC(NULL, dc);
    *pointsPassed = okCount;
    return EXIT_CODE_PASS;
}

static int
RunExerciseCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    const char *devName;
    DEVMODEA savedDm;
    DEVMODEA regBefore;
    DEVMODEA regAfter;
    DEVMODEA targetDm;
    DEVMODEA liveEnum;
    DEVMODEA postEnum;
    int hasRegBefore = 0;
    DWORD i;
    DWORD j;
    DWORD totalModes = 0u;
    DWORD directModes = 0u;
    DWORD candCount = 0u;
    DWORD testedCount = 0u;
    int selected = 0;
    int switched = 0;
    int restored = 0;
    int liveW = 0, liveH = 0, liveBpp = 0;
    int holdW = 0, holdH = 0, holdBpp = 0;
    int postW = 0, postH = 0, postBpp = 0;
    DWORD pixelsPassed = 0u;
    DWORD holdElapsed = 0u;
    DWORD exitCode = EXIT_CODE_PASS;
    LONG rc;
    const char *reason = "EXERCISE_PASS";

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));
    devName = st.primary_found ? st.primary_dev_name : NULL;

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_EXERCISE", "1");
    BufPutKVStr(&sb, "OS_EDITION", st.os_edition);
    BufPutKVStr(&sb, "ADAPTER_DRIVER_CLASS", st.adapter_driver_class);
    BufPutKVI32(&sb, "SAFE_MODE", st.safe_mode);
    BufPutKVU32(&sb, "MINIPORT_VERIFIED_APERTURE_BYTES", st.miniport_aperture_bytes);

    if (!st.is_nt5) {
        exitCode = EX_ERR_NON_NT5;
        reason = "NON_NT5_OS";
        goto done;
    }
    if (st.safe_mode != 0 && !cfg->allow_safemode) {
        exitCode = EX_ERR_SAFE_MODE;
        reason = "SAFE_MODE_REFUSED";
        goto done;
    }
    if (!st.primary_found) {
        exitCode = EX_ERR_NO_PRIMARY;
        reason = "NO_PRIMARY_ADAPTER";
        goto done;
    }
    if (!st.inbox_vga_sys || !st.inbox_framebuf_dll || st.gxpvbe_in_safeboot) {
        exitCode = EX_ERR_INBOX_HAZARD;
        reason = "INBOX_RECOVERY_HAZARD";
        goto done;
    }

    ZeroBytes(&savedDm, (DWORD)sizeof(savedDm));
    savedDm.dmSize = (WORD)sizeof(savedDm);
    if (!EnumDisplaySettingsA(devName, ENUM_CURRENT_SETTINGS, &savedDm)) {
        exitCode = EX_ERR_QUERY_CURRENT;
        reason = "CANNOT_QUERY_CURRENT_MODE";
        goto done;
    }

    ZeroBytes(&regBefore, (DWORD)sizeof(regBefore));
    regBefore.dmSize = (WORD)sizeof(regBefore);
    hasRegBefore = EnumDisplaySettingsA(devName, ENUM_REGISTRY_SETTINGS, &regBefore) ? 1 : 0;

    BufPutKVU32(&sb, "SAVED_W", savedDm.dmPelsWidth);
    BufPutKVU32(&sb, "SAVED_H", savedDm.dmPelsHeight);
    BufPutKVU32(&sb, "SAVED_BPP", savedDm.dmBitsPerPel);
    BufPutKVU32(&sb, "SAVED_HZ", savedDm.dmDisplayFrequency);

    /* Collect bounded direct-color modes (<= 1920x1200, 16/24/32 bpp) sorted by preference */
    for (i = 0u; i < MAX_ENUM_MODES; i++) {
        DEVMODEA dm;
        int dup = 0;

        ZeroBytes(&dm, (DWORD)sizeof(dm));
        dm.dmSize = (WORD)sizeof(dm);
        if (!EnumDisplaySettingsA(devName, i, &dm)) {
            break;
        }
        totalModes++;
        if (ExerciseBppRank(dm.dmBitsPerPel) == 0u) {
            continue;
        }
        directModes++;
        if (dm.dmPelsWidth < GXP_MIN_WIDTH || dm.dmPelsHeight < GXP_MIN_HEIGHT ||
            dm.dmPelsWidth > EXERCISE_MAX_W || dm.dmPelsHeight > EXERCISE_MAX_H) {
            continue;
        }
        if (st.miniport_telemetry && st.miniport_aperture_bytes > 0u) {
            if (!GxpModeAllowedForAperture(dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel,
                                           st.miniport_aperture_bytes)) {
                continue;
            }
        }
        for (j = 0u; j < candCount; j++) {
            if (g_exercise_cands[j].dmPelsWidth == dm.dmPelsWidth &&
                g_exercise_cands[j].dmPelsHeight == dm.dmPelsHeight &&
                g_exercise_cands[j].dmBitsPerPel == dm.dmBitsPerPel &&
                g_exercise_cands[j].dmDisplayFrequency == dm.dmDisplayFrequency) {
                dup = 1;
                break;
            }
        }
        if (dup) {
            continue;
        }
        /* Insertion-sort into bounded priority table */
        if (candCount < EXERCISE_MAX_CANDS) {
            DWORD pos = candCount++;
            while (pos > 0u && IsBetterExerciseMode(&dm, &g_exercise_cands[pos - 1u])) {
                g_exercise_cands[pos] = g_exercise_cands[pos - 1u];
                pos--;
            }
            g_exercise_cands[pos] = dm;
        } else if (IsBetterExerciseMode(&dm, &g_exercise_cands[EXERCISE_MAX_CANDS - 1u])) {
            DWORD pos = EXERCISE_MAX_CANDS - 1u;
            while (pos > 0u && IsBetterExerciseMode(&dm, &g_exercise_cands[pos - 1u])) {
                g_exercise_cands[pos] = g_exercise_cands[pos - 1u];
                pos--;
            }
            g_exercise_cands[pos] = dm;
        }
    }

    BufPutKVU32(&sb, "ENUM_MODES_TOTAL", totalModes);
    BufPutKVU32(&sb, "ENUM_MODES_DIRECT", directModes);
    BufPutKVU32(&sb, "CANDIDATES_SUITABLE", candCount);

    if (candCount == 0u) {
        if (totalModes > 0u && directModes == 0u) {
            exitCode = EX_ERR_NOT_DIRECT_COLOR;
            reason = "NO_DIRECT_COLOR_MODES";
        } else {
            exitCode = EX_ERR_NO_SUITABLE_MODE;
            reason = "NO_SUITABLE_MODE";
        }
        goto done;
    }

    /* Find highest-ranked candidate accepted by CDS_TEST */
    ZeroBytes(&targetDm, (DWORD)sizeof(targetDm));
    for (i = 0u; i < candCount; i++) {
        DEVMODEA cand = g_exercise_cands[i];
        PrepareDevModeFields(&cand);
        testedCount++;
        rc = ChangeDisplaySettingsExA(devName, &cand, NULL, CDS_TEST, NULL);
        if (rc == DISP_CHANGE_SUCCESSFUL) {
            targetDm = cand;
            selected = 1;
            break;
        }
    }
    BufPutKVU32(&sb, "CANDIDATES_TESTED", testedCount);

    if (!selected) {
        exitCode = EX_ERR_CDS_TEST_FAILED;
        reason = "CDS_TEST_REJECTED_ALL";
        goto done;
    }

    BufPutKVU32(&sb, "SELECTED_W", targetDm.dmPelsWidth);
    BufPutKVU32(&sb, "SELECTED_H", targetDm.dmPelsHeight);
    BufPutKVU32(&sb, "SELECTED_BPP", targetDm.dmBitsPerPel);
    BufPutKVU32(&sb, "SELECTED_HZ", targetDm.dmDisplayFrequency);

    /* Perform temporary non-persistent live switch (flags = 0 -> zero registry writes) */
    rc = ChangeDisplaySettingsExA(devName, &targetDm, NULL, 0u, NULL);
    BufPutKVStr(&sb, "CDS_SWITCH_STATUS", DispChangeStatusStr(rc));
    if (rc == DISP_CHANGE_RESTART) {
        exitCode = EX_ERR_CDS_SWITCH_RESTART;
        reason = "CDS_SWITCH_REQUIRED_RESTART";
        goto done;
    }
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        exitCode = EX_ERR_CDS_SWITCH_FAILED;
        reason = "CDS_SWITCH_FAILED";
        goto done;
    }
    switched = 1;

    /* Verify active resolution & BPP via both GDI and EnumDisplaySettingsA */
    if (!ReadLiveGdiGeometry(&liveW, &liveH, &liveBpp)) {
        exitCode = EX_ERR_LIVE_GDI_QUERY;
        reason = "LIVE_GDI_QUERY_FAILED";
        goto revert_on_error;
    }
    BufPutKVI32(&sb, "LIVE_W", liveW);
    BufPutKVI32(&sb, "LIVE_H", liveH);
    BufPutKVI32(&sb, "LIVE_BPP", liveBpp);

    if (liveW != (int)targetDm.dmPelsWidth || liveH != (int)targetDm.dmPelsHeight ||
        liveBpp != (int)targetDm.dmBitsPerPel) {
        exitCode = EX_ERR_LIVE_GDI_MISMATCH;
        reason = "LIVE_GDI_GEOMETRY_MISMATCH";
        goto revert_on_error;
    }

    ZeroBytes(&liveEnum, (DWORD)sizeof(liveEnum));
    liveEnum.dmSize = (WORD)sizeof(liveEnum);
    if (!EnumDisplaySettingsA(devName, ENUM_CURRENT_SETTINGS, &liveEnum) ||
        liveEnum.dmPelsWidth != targetDm.dmPelsWidth ||
        liveEnum.dmPelsHeight != targetDm.dmPelsHeight ||
        liveEnum.dmBitsPerPel != targetDm.dmBitsPerPel) {
        exitCode = EX_ERR_LIVE_ENUM_MISMATCH;
        reason = "LIVE_ENUM_SETTINGS_MISMATCH";
        goto revert_on_error;
    }

    /* Run GDI pixel write/readback/restore exercise across corners + center */
    exitCode = RunGdiPixelExercise(liveW, liveH, liveBpp, &pixelsPassed);
    BufPutKVU32(&sb, "PIXEL_POINTS_PASSED", pixelsPassed);
    if (exitCode != EXIT_CODE_PASS) {
        reason = "GDI_PIXEL_EXERCISE_FAILED";
        goto revert_on_error;
    }

    /* Hold active mode for 3 seconds so firmware can sample VBE status */
    {
        DWORD holdStart = GetTickCount();
        for (;;) {
            holdElapsed = (DWORD)(GetTickCount() - holdStart);
            if (holdElapsed >= EXERCISE_HOLD_MS) {
                break;
            }
            {
                DWORD remain = EXERCISE_HOLD_MS - holdElapsed;
                Sleep(remain > 250u ? 250u : remain);
            }
        }
    }
    BufPutKVU32(&sb, "HOLD_MS", holdElapsed);

    if (!ReadLiveGdiGeometry(&holdW, &holdH, &holdBpp) ||
        holdW != (int)targetDm.dmPelsWidth || holdH != (int)targetDm.dmPelsHeight ||
        holdBpp != (int)targetDm.dmBitsPerPel) {
        exitCode = EX_ERR_HOLD_DRIFT;
        reason = "HOLD_GEOMETRY_DRIFT";
        goto revert_on_error;
    }

    /* Reliably restore original settings without persisting */
    rc = RestoreDisplayModeReliable(devName, &savedDm, hasRegBefore, &regBefore);
    BufPutKVStr(&sb, "CDS_RESTORE_STATUS", DispChangeStatusStr(rc));
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        exitCode = EX_ERR_RESTORE_CDS_FAIL;
        reason = "RESTORE_CDS_FAILED";
        goto done;
    }

    if (!ReadLiveGdiGeometry(&postW, &postH, &postBpp) ||
        postW != (int)savedDm.dmPelsWidth || postH != (int)savedDm.dmPelsHeight ||
        postBpp != (int)savedDm.dmBitsPerPel) {
        exitCode = EX_ERR_RESTORE_GDI_MISMATCH;
        reason = "RESTORE_GDI_MISMATCH";
        goto done;
    }

    ZeroBytes(&postEnum, (DWORD)sizeof(postEnum));
    postEnum.dmSize = (WORD)sizeof(postEnum);
    if (!EnumDisplaySettingsA(devName, ENUM_CURRENT_SETTINGS, &postEnum) ||
        postEnum.dmPelsWidth != savedDm.dmPelsWidth ||
        postEnum.dmPelsHeight != savedDm.dmPelsHeight ||
        postEnum.dmBitsPerPel != savedDm.dmBitsPerPel) {
        exitCode = EX_ERR_RESTORE_ENUM_MISMATCH;
        reason = "RESTORE_ENUM_MISMATCH";
        goto done;
    }
    restored = 1;

    if (hasRegBefore) {
        ZeroBytes(&regAfter, (DWORD)sizeof(regAfter));
        regAfter.dmSize = (WORD)sizeof(regAfter);
        if (EnumDisplaySettingsA(devName, ENUM_REGISTRY_SETTINGS, &regAfter) &&
            (regAfter.dmPelsWidth != regBefore.dmPelsWidth ||
             regAfter.dmPelsHeight != regBefore.dmPelsHeight ||
             regAfter.dmBitsPerPel != regBefore.dmBitsPerPel)) {
            exitCode = EX_ERR_PERSIST_DETECTED;
            reason = "UNEXPECTED_PERSISTENCE_DETECTED";
            goto done;
        }
    }

    exitCode = EXIT_CODE_PASS;
    reason = "EXERCISE_PASS";
    goto done;

revert_on_error:
    if (switched) {
        LONG revRc = RestoreDisplayModeReliable(devName, &savedDm, hasRegBefore, &regBefore);
        int revW = 0, revH = 0, revBpp = 0;
        BufPutKVStr(&sb, "CDS_RESTORE_STATUS", DispChangeStatusStr(revRc));
        if (revRc == DISP_CHANGE_SUCCESSFUL &&
            ReadLiveGdiGeometry(&revW, &revH, &revBpp) &&
            revW == (int)savedDm.dmPelsWidth && revH == (int)savedDm.dmPelsHeight &&
            revBpp == (int)savedDm.dmBitsPerPel) {
            restored = 1;
        } else {
            exitCode = EX_ERR_REVERT_ALSO_FAILED;
            reason = "ERROR_AND_REVERT_FAILED";
        }
    }

done:
    BufPutKVStr(&sb, "PERSISTED", "NO");
    BufPutKVStr(&sb, "RESTORED", restored ? "YES" : "NO");
    BufPutKVStr(&sb, "RESTORE_VERIFIED", restored ? "YES" : "NO");
    BufPutKVU32(&sb, "EXIT_CODE", exitCode);
    BufPutKVStr(&sb, "RESULT", (exitCode == EXIT_CODE_PASS) ? "PASS" : "FAIL");
    BufPutKVStr(&sb, "REASON", reason);

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (exitCode == EXIT_CODE_PASS) ? (int)EXIT_CODE_ERROR : (int)exitCode;
    }
    return (int)exitCode;
}

/* Scale shell metrics proportionally for high-DPI presets, preserving larger choices */
static int
RaiseFontPx(LOGFONTA *f, LONG minPx)
{
    if (f->lfHeight <= -minPx || f->lfHeight >= minPx) {
        return 0;
    }
    f->lfHeight = -minPx;
    f->lfWidth = 0;
    return 1;
}

static int
RaiseMetricMin(int *v, int minVal)
{
    if (*v >= minVal) {
        return 0;
    }
    *v = minVal;
    return 1;
}

static int
ApplyScaledShellMetrics(DWORD targetDpi)
{
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;
    LONG fontPx;
    LONG smFontPx;
    int capH;
    int capW;
    int smCapH;
    int smCapW;
    int menuH;
    int scrollSz;
    int iconH;
    int iconV;
    int chNcm = 0;
    int chIcm = 0;
    UINT flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;

    ZeroBytes(&ncm, (DWORD)sizeof(ncm));
    ZeroBytes(&icm, (DWORD)sizeof(icm));
    ncm.cbSize = (UINT)sizeof(ncm);
    icm.cbSize = (UINT)sizeof(icm);
    if (!SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, (UINT)sizeof(ncm), &ncm, 0u) ||
        !SystemParametersInfoA(SPI_GETICONMETRICS, (UINT)sizeof(icm), &icm, 0u)) {
        return 0;
    }

    if (targetDpi <= 96u) {
        return 1;
    }

    /* Proportional minimums matching Glass9x 192 DPI (22px fonts, 36px caption, 150px spacing) */
    fontPx   = (LONG)((11u * targetDpi + 48u) / 96u);
    smFontPx = (LONG)((10u * targetDpi + 48u) / 96u);
    capW     = (int)((17u * targetDpi + 48u) / 96u);
    capH     = (int)((18u * targetDpi + 48u) / 96u);
    smCapW   = (int)((13u * targetDpi + 48u) / 96u);
    smCapH   = (int)((14u * targetDpi + 48u) / 96u);
    menuH    = (int)((18u * targetDpi + 48u) / 96u);
    scrollSz = (int)((15u * targetDpi + 48u) / 96u);
    iconH    = (int)((75u * targetDpi + 48u) / 96u);
    iconV    = (int)((69u * targetDpi + 48u) / 96u);

    chNcm |= RaiseFontPx(&ncm.lfCaptionFont, fontPx);
    chNcm |= RaiseFontPx(&ncm.lfSmCaptionFont, smFontPx);
    chNcm |= RaiseFontPx(&ncm.lfMenuFont, fontPx);
    chNcm |= RaiseFontPx(&ncm.lfStatusFont, fontPx);
    chNcm |= RaiseFontPx(&ncm.lfMessageFont, fontPx);
    chNcm |= RaiseMetricMin(&ncm.iCaptionWidth, capW);
    chNcm |= RaiseMetricMin(&ncm.iCaptionHeight, capH);
    chNcm |= RaiseMetricMin(&ncm.iSmCaptionWidth, smCapW);
    chNcm |= RaiseMetricMin(&ncm.iSmCaptionHeight, smCapH);
    chNcm |= RaiseMetricMin(&ncm.iMenuWidth, menuH);
    chNcm |= RaiseMetricMin(&ncm.iMenuHeight, menuH);
    chNcm |= RaiseMetricMin(&ncm.iScrollWidth, scrollSz);
    chNcm |= RaiseMetricMin(&ncm.iScrollHeight, scrollSz);

    chIcm |= RaiseFontPx(&icm.lfFont, fontPx);
    chIcm |= RaiseMetricMin(&icm.iHorzSpacing, iconH);
    chIcm |= RaiseMetricMin(&icm.iVertSpacing, iconV);

    if (chNcm && !SystemParametersInfoA(SPI_SETNONCLIENTMETRICS, (UINT)sizeof(ncm), &ncm, flags)) {
        return 0;
    }
    if (chIcm && !SystemParametersInfoA(SPI_SETICONMETRICS, (UINT)sizeof(icm), &icm, flags)) {
        return 0;
    }
    return 1;
}

static int
WriteRegDwordVerified(HKEY key, const char *name, DWORD val)
{
    DWORD rb = 0u;
    if (RegSetValueExA(key, name, 0u, REG_DWORD, (const BYTE *)&val, (DWORD)sizeof(val)) != ERROR_SUCCESS) {
        return 0;
    }
    if (RegFlushKey(key) != ERROR_SUCCESS) {
        return 0;
    }
    return ReadRegU32(key, name, &rb) && rb == val;
}

static int
EnsureDpiBackupExists(HKEY kFontDpi, HKEY kHwProf, HKEY kHkcu, int *createdNow)
{
    HKEY bKey = NULL;
    DWORD magic = 0u;
    DWORD ver = 0u;
    DWORD valFont = 0u, valHw = 0u, valHkcu = 0u;
    DWORD presFont, presHw, presHkcu;
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;
    DWORD hasNcm, hasIcm;
    DWORD rbMagic = 0u;

    *createdNow = 0;
    /* Preserve any valid pre-existing original backup across repeated dpi set calls */
    if (RegOpenKeyExA(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, 0u, KEY_READ, &bKey) == ERROR_SUCCESS) {
        int valid = ReadRegU32(bKey, "Magic", &magic) && ReadRegU32(bKey, "Version", &ver) &&
                    magic == DPI_BACKUP_MAGIC && ver == DPI_BACKUP_VERSION;
        RegCloseKey(bKey);
        if (valid) {
            return 1;
        }
    }

    presFont = ReadRegU32(kFontDpi, "LogPixels", &valFont) ? 1u : 0u;
    presHw   = ReadRegU32(kHwProf, "LogPixels", &valHw) ? 1u : 0u;
    presHkcu = ReadRegU32(kHkcu, "LogPixels", &valHkcu) ? 1u : 0u;

    ZeroBytes(&ncm, (DWORD)sizeof(ncm));
    ZeroBytes(&icm, (DWORD)sizeof(icm));
    ncm.cbSize = (UINT)sizeof(ncm);
    icm.cbSize = (UINT)sizeof(icm);
    hasNcm = SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, (UINT)sizeof(ncm), &ncm, 0u) ? 1u : 0u;
    hasIcm = SystemParametersInfoA(SPI_GETICONMETRICS, (UINT)sizeof(icm), &icm, 0u) ? 1u : 0u;

    if (RegCreateKeyExA(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, 0u, NULL, 0u,
                        KEY_READ | KEY_WRITE, NULL, &bKey, NULL) != ERROR_SUCCESS) {
        return 0;
    }

    ver = DPI_BACKUP_VERSION;
    magic = DPI_BACKUP_MAGIC;
    if (RegSetValueExA(bKey, "Version", 0u, REG_DWORD, (const BYTE *)&ver, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "FontDpiPresent", 0u, REG_DWORD, (const BYTE *)&presFont, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "FontDpiValue", 0u, REG_DWORD, (const BYTE *)&valFont, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HwProfPresent", 0u, REG_DWORD, (const BYTE *)&presHw, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HwProfValue", 0u, REG_DWORD, (const BYTE *)&valHw, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HkcuPresent", 0u, REG_DWORD, (const BYTE *)&presHkcu, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HkcuValue", 0u, REG_DWORD, (const BYTE *)&valHkcu, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HasNcm", 0u, REG_DWORD, (const BYTE *)&hasNcm, 4u) != ERROR_SUCCESS ||
        RegSetValueExA(bKey, "HasIcm", 0u, REG_DWORD, (const BYTE *)&hasIcm, 4u) != ERROR_SUCCESS ||
        (hasNcm && RegSetValueExA(bKey, "NcmBlob", 0u, REG_BINARY, (const BYTE *)&ncm,
                                  (DWORD)sizeof(ncm)) != ERROR_SUCCESS) ||
        (hasIcm && RegSetValueExA(bKey, "IcmBlob", 0u, REG_BINARY, (const BYTE *)&icm,
                                  (DWORD)sizeof(icm)) != ERROR_SUCCESS) ||
        RegSetValueExA(bKey, "Magic", 0u, REG_DWORD, (const BYTE *)&magic, 4u) != ERROR_SUCCESS ||
        RegFlushKey(bKey) != ERROR_SUCCESS ||
        !ReadRegU32(bKey, "Magic", &rbMagic) || rbMagic != DPI_BACKUP_MAGIC) {
        RegCloseKey(bKey);
        return 0;
    }

    RegCloseKey(bKey);
    *createdNow = 1;
    return 1;
}

static void
RestoreSingleRegDword(HKEY key, const char *name, int wasPresent, DWORD oldVal)
{
    if (wasPresent) {
        (void)RegSetValueExA(key, name, 0u, REG_DWORD, (const BYTE *)&oldVal, 4u);
    } else {
        (void)RegDeleteValueA(key, name);
    }
    (void)RegFlushKey(key);
}

static int
RunDpiStatusCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_DPI", "1");
    BufPutKVStr(&sb, "ACTION", "STATUS");
    BufPutKVStr(&sb, "OS_EDITION", st.os_edition);
    BufPutKVI32(&sb, "SAFE_MODE", st.safe_mode);
    BufPutKVI32(&sb, "DPI_GDI_X", st.dpi_gdi_x);
    BufPutKVI32(&sb, "DPI_GDI_Y", st.dpi_gdi_y);
    if (st.dpi_fontdpi_present) {
        BufPutKVU32(&sb, "DPI_REG_FONTDPI", st.dpi_fontdpi_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_FONTDPI", "ABSENT");
    }
    if (st.dpi_hwprof_present) {
        BufPutKVU32(&sb, "DPI_REG_HWPROF", st.dpi_hwprof_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_HWPROF", "ABSENT");
    }
    if (st.dpi_hkcu_present) {
        BufPutKVU32(&sb, "DPI_REG_HKCU", st.dpi_hkcu_val);
    } else {
        BufPutKVStr(&sb, "DPI_REG_HKCU", "ABSENT");
    }
    BufPutKVStr(&sb, "DPI_BACKUP_STATE", st.dpi_backup_present ? "PRESENT" : "ABSENT");
    BufPutKVI32(&sb, "METRICS_CAPTION_H", st.metrics_caption_h);
    BufPutKVI32(&sb, "METRICS_MENU_H", st.metrics_menu_h);
    BufPutKVI32(&sb, "METRICS_CAPTION_FONT_PX", st.metrics_caption_font_px);
    BufPutKVI32(&sb, "METRICS_ICON_FONT_PX", st.metrics_icon_font_px);
    BufPutKVI32(&sb, "METRICS_ICON_HSPACE", st.metrics_icon_hspace);
    BufPutKVI32(&sb, "METRICS_ICON_VSPACE", st.metrics_icon_vspace);
    BufPutKVStr(&sb, "RESULT", "PASS");

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return (int)EXIT_CODE_PASS;
}

static int
RunDpiSetCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    HKEY kFontDpi = NULL;
    HKEY kHwProf = NULL;
    HKEY kHkcu = NULL;
    int prevFontPres = 0, prevHwPres = 0, prevHkcuPres = 0;
    DWORD prevFontVal = 0u, prevHwVal = 0u, prevHkcuVal = 0u;
    int wroteFont = 0, wroteHw = 0, wroteHkcu = 0;
    int createdBackup = 0;
    int pass = 0;
    const char *reason = "UNKNOWN";

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_DPI", "1");
    BufPutKVStr(&sb, "ACTION", "SET");
    BufPutKVU32(&sb, "TARGET_DPI", cfg->req_dpi);
    BufPutKVStr(&sb, "OPT_METRICS", cfg->apply_metrics ? "YES" : "NO");

    if (!st.is_nt5) {
        reason = "NON_NT5_OS";
        goto done;
    }
    if (st.safe_mode != 0 && !cfg->allow_safemode) {
        reason = "SAFE_MODE_REFUSED";
        goto done;
    }
    if (!GxpIsAllowedDpi(cfg->req_dpi)) {
        reason = "DPI_NOT_IN_ALLOWLIST";
        goto done;
    }

    /* Pre-open ALL target keys for write BEFORE mutating anything (atomic permission check) */
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kFontDpi) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKLM_FONTDPI";
        goto done;
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kHwProf) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKLM_HWPROF";
        goto done;
    }
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kHkcu) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKCU_DESKTOP";
        goto done;
    }

    /* Save durable pre-GlassXP backup before first mutation */
    if (!EnsureDpiBackupExists(kFontDpi, kHwProf, kHkcu, &createdBackup)) {
        reason = "BACKUP_WRITE_FAILED";
        goto done;
    }

    /* Snapshot immediate pre-write values for rollback on partial failure */
    prevFontPres = ReadRegU32(kFontDpi, "LogPixels", &prevFontVal);
    prevHwPres   = ReadRegU32(kHwProf, "LogPixels", &prevHwVal);
    prevHkcuPres = ReadRegU32(kHkcu, "LogPixels", &prevHkcuVal);

    if (!WriteRegDwordVerified(kFontDpi, "LogPixels", cfg->req_dpi)) {
        reason = "WRITE_FONTDPI_FAILED";
        goto rollback;
    }
    wroteFont = 1;

    if (!WriteRegDwordVerified(kHwProf, "LogPixels", cfg->req_dpi)) {
        reason = "WRITE_HWPROF_FAILED";
        goto rollback;
    }
    wroteHw = 1;

    if (!WriteRegDwordVerified(kHkcu, "LogPixels", cfg->req_dpi)) {
        reason = "WRITE_HKCU_FAILED";
        goto rollback;
    }
    wroteHkcu = 1;

    if (cfg->apply_metrics) {
        if (!ApplyScaledShellMetrics(cfg->req_dpi)) {
            reason = "METRICS_APPLY_FAILED";
            goto rollback;
        }
    }

    (void)SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0u, (LPARAM)0,
                              SMTO_ABORTIFHUNG, 1000u, NULL);
    pass = 1;
    reason = "DPI_SET_OK";
    goto done;

rollback:
    if (wroteHkcu) {
        RestoreSingleRegDword(kHkcu, "LogPixels", prevHkcuPres, prevHkcuVal);
    }
    if (wroteHw) {
        RestoreSingleRegDword(kHwProf, "LogPixels", prevHwPres, prevHwVal);
    }
    if (wroteFont) {
        RestoreSingleRegDword(kFontDpi, "LogPixels", prevFontPres, prevFontVal);
    }
    if (createdBackup) {
        HKEY bKey = NULL;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, 0u,
                          KEY_SET_VALUE, &bKey) == ERROR_SUCCESS) {
            (void)RegDeleteValueA(bKey, "Magic");
            (void)RegFlushKey(bKey);
            RegCloseKey(bKey);
        }
    }

done:
    if (kHkcu) {
        RegCloseKey(kHkcu);
    }
    if (kHwProf) {
        RegCloseKey(kHwProf);
    }
    if (kFontDpi) {
        RegCloseKey(kFontDpi);
    }

    BufPutKVStr(&sb, "REBOOT_OR_LOGOFF_REQUIRED", pass ? "YES" : "NO");
    BufPutKVStr(&sb, "RESTORE_CMD", "GXPDISP.EXE dpi restore");
    BufPutKVStr(&sb, "RESULT", pass ? "PASS" : "FAIL");
    BufPutKVStr(&sb, "REASON", reason);

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return pass ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static int
RunDpiRestoreCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    HKEY bKey = NULL;
    HKEY kFontDpi = NULL;
    HKEY kHwProf = NULL;
    HKEY kHkcu = NULL;
    DWORD magic = 0u, ver = 0u;
    DWORD presFont = 0u, valFont = 0u;
    DWORD presHw = 0u, valHw = 0u;
    DWORD presHkcu = 0u, valHkcu = 0u;
    DWORD hasNcm = 0u, hasIcm = 0u;
    NONCLIENTMETRICSA ncm;
    ICONMETRICSA icm;
    DWORD ncmSz = (DWORD)sizeof(ncm);
    DWORD icmSz = (DWORD)sizeof(icm);
    DWORD blobType = 0u;
    int pass = 0;
    const char *reason = "UNKNOWN";

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_DPI", "1");
    BufPutKVStr(&sb, "ACTION", "RESTORE");

    if (!st.is_nt5) {
        reason = "NON_NT5_OS";
        goto done;
    }
    if (st.safe_mode != 0 && !cfg->allow_safemode) {
        reason = "SAFE_MODE_REFUSED";
        goto done;
    }

    if (RegOpenKeyExA(HKEY_CURRENT_USER, DPI_BACKUP_SUBKEY, 0u,
                      KEY_READ | KEY_WRITE, &bKey) != ERROR_SUCCESS) {
        reason = "NO_VALID_DPI_BACKUP";
        goto done;
    }

    if (!ReadRegU32(bKey, "Magic", &magic)) {
        reason = "NO_VALID_DPI_BACKUP";
        goto done;
    }
    if (magic != DPI_BACKUP_MAGIC ||
        !ReadRegU32(bKey, "Version", &ver) || ver != DPI_BACKUP_VERSION ||
        !ReadRegU32(bKey, "FontDpiPresent", &presFont) ||
        !ReadRegU32(bKey, "FontDpiValue", &valFont) ||
        !ReadRegU32(bKey, "HwProfPresent", &presHw) ||
        !ReadRegU32(bKey, "HwProfValue", &valHw) ||
        !ReadRegU32(bKey, "HkcuPresent", &presHkcu) ||
        !ReadRegU32(bKey, "HkcuValue", &valHkcu)) {
        reason = "CORRUPT_DPI_BACKUP";
        goto done;
    }

    (void)ReadRegU32(bKey, "HasNcm", &hasNcm);
    (void)ReadRegU32(bKey, "HasIcm", &hasIcm);
    ZeroBytes(&ncm, (DWORD)sizeof(ncm));
    ZeroBytes(&icm, (DWORD)sizeof(icm));

    if (hasNcm) {
        if (RegQueryValueExA(bKey, "NcmBlob", NULL, &blobType, (BYTE *)&ncm, &ncmSz) != ERROR_SUCCESS ||
            blobType != REG_BINARY || ncmSz != (DWORD)sizeof(ncm) || ncm.cbSize != (UINT)sizeof(ncm)) {
            hasNcm = 0u;
        }
    }
    if (hasIcm) {
        if (RegQueryValueExA(bKey, "IcmBlob", NULL, &blobType, (BYTE *)&icm, &icmSz) != ERROR_SUCCESS ||
            blobType != REG_BINARY || icmSz != (DWORD)sizeof(icm) || icm.cbSize != (UINT)sizeof(icm)) {
            hasIcm = 0u;
        }
    }

    /* Pre-open all 3 target keys before mutating any */
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_FONTDPI, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kFontDpi) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKLM_FONTDPI";
        goto done;
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_PATH_HWPROF_FONTS, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kHwProf) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKLM_HWPROF";
        goto done;
    }
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_PATH_HKCU_DESKTOP, 0u,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &kHkcu) != ERROR_SUCCESS) {
        reason = "ACCESS_DENIED_HKCU_DESKTOP";
        goto done;
    }

    RestoreSingleRegDword(kFontDpi, "LogPixels", presFont != 0u, valFont);
    RestoreSingleRegDword(kHwProf, "LogPixels", presHw != 0u, valHw);
    RestoreSingleRegDword(kHkcu, "LogPixels", presHkcu != 0u, valHkcu);

    if (hasNcm) {
        (void)SystemParametersInfoA(SPI_SETNONCLIENTMETRICS, (UINT)sizeof(ncm), &ncm,
                                    SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    }
    if (hasIcm) {
        (void)SystemParametersInfoA(SPI_SETICONMETRICS, (UINT)sizeof(icm), &icm,
                                    SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    }
    (void)SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0u, (LPARAM)0,
                              SMTO_ABORTIFHUNG, 1000u, NULL);

    /* Clear Magic so consumed backup is not mistaken for active override */
    (void)RegDeleteValueA(bKey, "Magic");
    (void)RegFlushKey(bKey);

    pass = 1;
    reason = "DPI_RESTORED_OK";

done:
    if (kHkcu) {
        RegCloseKey(kHkcu);
    }
    if (kHwProf) {
        RegCloseKey(kHwProf);
    }
    if (kFontDpi) {
        RegCloseKey(kFontDpi);
    }
    if (bKey) {
        RegCloseKey(bKey);
    }

    BufPutKVStr(&sb, "REBOOT_OR_LOGOFF_REQUIRED", pass ? "YES" : "NO");
    BufPutKVStr(&sb, "RESULT", pass ? "PASS" : "FAIL");
    BufPutKVStr(&sb, "REASON", reason);

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return pass ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static int
RunDriverCommand(const AppConfig *cfg)
{
    DisplayState st;
    StrBuf sb;
    const char *integrationState;
    int pass = 1;

    CollectDisplayState(&st);
    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));

    if (!st.inbox_vga_sys || !st.inbox_framebuf_dll || st.gxpvbe_in_safeboot) {
        integrationState = "INBOX_RECOVERY_HAZARD";
        pass = 0;
    } else if (st.miniport_telemetry &&
               StrEqIgnoreCaseA(st.adapter_driver_class, "GXPVBE_FRAMEBUF")) {
        if (st.miniport_aperture_bytes >= GXP_J516C_NATIVE_BYTES) {
            integrationState = "ACTIVE_GXPVBE_32M_RETINA";
        } else {
            integrationState = "ACTIVE_GXPVBE_16M_BASELINE";
        }
    } else if (st.gxpvbe_sys_file || !StrEqIgnoreCaseA(st.gxpvbe_svc_state, "ABSENT")) {
        integrationState = "GXPVBE_STAGED_NOT_ACTIVE";
    } else {
        integrationState = "INBOX_FALLBACK_READY";
    }

    BufPutKVStr(&sb, "GLASSXP_DISPLAY_DRIVER", "1");
    BufPutKVStr(&sb, "OS_EDITION", st.os_edition);
    BufPutKVStr(&sb, "DRIVER_INTEGRATION_STATE", integrationState);
    BufPutKVStr(&sb, "ADAPTER_DRIVER_CLASS", st.adapter_driver_class);
    BufPutKVStr(&sb, "INSTALLED_DISPLAY_DRIVERS", st.installed_drivers_class);
    BufPutKVI32(&sb, "VGA_COMPATIBLE", st.vga_compatible);
    BufPutKVStr(&sb, "PCI_1234_1111_FOUND", st.pci_1234_found ? "YES" : "NO");
    BufPutKVStr(&sb, "PCI_1234_1111_SERVICE", st.pci_1234_service);
    BufPutKVStr(&sb, "GXPVBE_SERVICE_STATE", st.gxpvbe_svc_state);
    BufPutKVStr(&sb, "GXPVBE_SYS_FILE", st.gxpvbe_sys_file ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "GXPVBE_IN_SAFEBOOT", st.gxpvbe_in_safeboot ? "YES_HAZARD" : "NO");
    BufPutKVStr(&sb, "INBOX_FRAMEBUF_DLL", st.inbox_framebuf_dll ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "INBOX_VGA_SYS", st.inbox_vga_sys ? "PRESENT" : "ABSENT");
    BufPutKVStr(&sb, "INBOX_VGASAVE_SYS", st.inbox_vgasave_sys ? "PRESENT" : "ABSENT");
    BufPutKVHex32(&sb, "MINIPORT_BGA_ID", st.miniport_bga_id);
    BufPutKVHex32(&sb, "MINIPORT_BAR0_BASE", st.miniport_bar0_base);
    BufPutKVU32(&sb, "MINIPORT_VERIFIED_APERTURE_BYTES", st.miniport_aperture_bytes);
    BufPutKVU32(&sb, "MINIPORT_MODE_COUNT", st.miniport_mode_count);
    BufPutKVStr(&sb, "INSTALL_PATH", "Device Manager -> Update Driver -> Have Disk -> gxpvbe.inf");
    BufPutKVStr(&sb, "ROLLBACK_PATH", "Device Manager -> Roll Back Driver or Safe Mode (F8)");
    BufPutKVStr(&sb, "RESULT", pass ? "PASS" : "FAIL");

    if (!EmitBuffer(&sb, cfg->out_path)) {
        return (int)EXIT_CODE_ERROR;
    }
    return pass ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_FAIL;
}

static int
RunHelpCommand(void)
{
    static const char helpText[] =
        " (Windows 2000 Pro SP4 / XP Pro SP3 x86)\r\n"
        "\r\n"
        "Usage:\r\n"
        "  GXPDISP.EXE [status] [/out:<file>]\r\n"
        "  GXPDISP.EXE modes [/out:<file>]\r\n"
        "  GXPDISP.EXE test <W> <H> <BPP> [HZ] [/timeout:<3..60>] [/dryrun] [/probe]\r\n"
        "                                      [/persist] [/allow-safemode] [/out:<file>]\r\n"
        "  GXPDISP.EXE exercise [/allow-safemode] [/out:<file>]\r\n"
        "  GXPDISP.EXE dpi status [/out:<file>]\r\n"
        "  GXPDISP.EXE dpi set <96|120|144|192> [/metrics] [/allow-safemode] [/out:<file>]\r\n"
        "  GXPDISP.EXE dpi restore [/allow-safemode] [/out:<file>]\r\n"
        "  GXPDISP.EXE driver [/out:<file>]\r\n"
        "\r\n"
        "Safety:\r\n"
        "  - Zero raw I/O; never overwrites inbox vga.sys, vgasave.sys or framebuf.dll.\r\n"
        "  - Mode test always validates via CDS_TEST and auto-reverts unless confirmed.\r\n"
        "  - DPI changes save an original backup first; use 'dpi restore' to revert.\r\n"
        "  - Mutating actions refuse in Safe Mode unless /allow-safemode is given.\r\n"
        "  - Exit codes: 0=PASS, 1=FAIL/REFUSED, 2=ERROR.\r\n";

    return (WriteStdoutStr(g_tool_banner) && WriteStdoutStr(helpText))
           ? (int)EXIT_CODE_PASS : (int)EXIT_CODE_ERROR;
}

static int
GxpDispMain(void)
{
    AppConfig cfg;

    ParseCommandLine(&cfg);
    if (cfg.bad_args) {
        WriteStdoutStr("ERROR: Invalid arguments. Run GXPDISP.EXE /? for usage.\r\n");
        return (int)EXIT_CODE_ERROR;
    }

    switch (cfg.cmd) {
    case CMD_HELP:        return RunHelpCommand();
    case CMD_STATUS:      return RunStatusCommand(&cfg);
    case CMD_MODES:       return RunModesCommand(&cfg);
    case CMD_TEST:        return RunTestModeCommand(&cfg);
    case CMD_EXERCISE:    return RunExerciseCommand(&cfg);
    case CMD_DPI_STATUS:  return RunDpiStatusCommand(&cfg);
    case CMD_DPI_SET:     return RunDpiSetCommand(&cfg);
    case CMD_DPI_RESTORE: return RunDpiRestoreCommand(&cfg);
    case CMD_DRIVER:      return RunDriverCommand(&cfg);
    default:              return (int)EXIT_CODE_ERROR;
    }
}

#ifndef GXP_DISP_HOST_TEST
void __attribute__((noreturn))
entry(void)
{
    ExitProcess((UINT)GxpDispMain());
}
#endif
