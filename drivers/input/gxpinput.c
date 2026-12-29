/*
 * GlassXP NT 5.0 Trackpad Helper and Diagnostic CLI (GXPINPUT.EXE)
 *
 * Shared Windows 2000 Pro SP4 (5.0.2195) and Windows XP Pro SP3 (5.1.2600)
 * x86 helper (PE32 subsystem 5.0, i486, ANSI, zero CRT):
 *  - Reads the 16-byte AuroraCsm G9TP block strictly through the GlassXP
 *    kernel bridge using CreateFileA(GXP_PATH, GENERIC_READ,
 *    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL) and
 *    DeviceIoControl(GXP_IOCTL_TRACKPAD) with zero input and exact 16-byte
 *    output validation. Zero direct physical memory reads or port I/O.
 *  - Supplies two-finger vertical scrolling fallback when inbox PS/2 wheel
 *    support is absent (SM_MOUSEWHEELPRESENT == 0, IntelliPoint absent, and
 *    G9TP flags bit 0 set), while suppressing fallback automatically whenever
 *    native wheel support is present or G9TP bit 0 is clear (no double scroll).
 *  - Provides read-only diagnostic CLI commands (/probe, /status, /sample,
 *    /observe) with sanitized non-identifying KEY=VALUE output alongside
 *    optional Settings UI, tray icon, Ctrl+Alt shortcuts, and per-guest
 *    GXPINPUT.INI.
 */
#include <limits.h>
#include <stddef.h>
#ifndef GXPINPUT_HOST_TEST
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../include/gxp.h"
#include <shellapi.h>
#endif

#define G9TP_MAGIC 0x50543947u /* ASCII "G9TP" little-endian */

#ifndef SM_CLEANBOOT
#define SM_CLEANBOOT 67
#endif
#ifndef SM_MOUSEWHEELPRESENT
#define SM_MOUSEWHEELPRESENT 75
#endif
#ifndef WM_QUIT
#define WM_QUIT 0x0012u
#endif
#ifndef WM_MOUSEMOVE
#define WM_MOUSEMOVE 0x0200u
#endif
#ifndef WM_LBUTTONDOWN
#define WM_LBUTTONDOWN 0x0201u
#endif
#ifndef WM_RBUTTONDOWN
#define WM_RBUTTONDOWN 0x0204u
#endif
#ifndef WM_MOUSEWHEEL
#define WM_MOUSEWHEEL 0x020Au
#endif
#ifndef WH_MOUSE_LL
#define WH_MOUSE_LL 14
#endif
#ifndef HC_ACTION
#define HC_ACTION 0
#endif
#ifndef PM_REMOVE
#define PM_REMOVE 0x0001u
#endif
#ifndef VK_LBUTTON
#define VK_LBUTTON 0x01
#endif
#ifndef VK_RBUTTON
#define VK_RBUTTON 0x02
#endif
#ifndef VK_TAB
#define VK_TAB 0x09
#endif
#ifndef WHEEL_DELTA
#define WHEEL_DELTA 120
#endif
#ifndef SPI_GETWHEELSCROLLLINES
#define SPI_GETWHEELSCROLLLINES 0x0068u
#endif
#ifndef SPI_SETWHEELSCROLLLINES
#define SPI_SETWHEELSCROLLLINES 0x0069u
#endif
#ifndef SPI_GETMOUSESPEED
#define SPI_GETMOUSESPEED 0x0070u
#endif
#ifndef SPI_SETMOUSESPEED
#define SPI_SETMOUSESPEED 0x0071u
#endif
#ifndef WHEEL_PAGESCROLL
#define WHEEL_PAGESCROLL 0xFFFFFFFFu
#endif
#ifndef VK_OEM_PLUS
#define VK_OEM_PLUS 0xBBu
#endif
#ifndef VK_OEM_MINUS
#define VK_OEM_MINUS 0xBDu
#endif
#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#endif
#ifndef FILE_TYPE_UNKNOWN
#define FILE_TYPE_UNKNOWN 0x0000u
#endif
#ifndef ATTACH_PARENT_PROCESS
#define ATTACH_PARENT_PROCESS ((DWORD)-1)
#endif
#ifndef VER_NT_WORKSTATION
#define VER_NT_WORKSTATION 1
#endif
#ifndef VER_NT_DOMAIN_CONTROLLER
#define VER_NT_DOMAIN_CONTROLLER 2
#endif
#ifndef VER_NT_SERVER
#define VER_NT_SERVER 3
#endif

enum {
    G9TP_SIZE = 16,
    G9TP_VER = 1,
    G9TP_ENABLE = 1,
    TIMER_ID = 1,
    UI_TIMER_ID = 2,
    POLL_MS = 40,
    IDLE_POLL_MS = 500,
    UI_POLL_MS = 1000,
    SEND_TIMEOUT_MS = 100,
    IPC_TIMEOUT_MS = 500,
    TRAY_RETRY_MS = 2000,
    MAX_PLAUSIBLE = 64,
    MAX_BURST_DEFAULT = 12,
    MAX_BURST_SCALED = 18,
    MAX_BURST_PAGE = 4,
    MAX_DEPTH = 32,
    MAX_PATH_BUF = 260,
    STATUS_CAP = 4096,
    SAMPLE_MIN_COUNT = 1,
    SAMPLE_MAX_COUNT = 1000,
    SAMPLE_DEF_INTERVAL = 100,
    SAMPLE_MIN_INTERVAL = 20,
    SAMPLE_MAX_INTERVAL = 2000,
    OBSERVE_MIN_SECONDS = 1,
    OBSERVE_MAX_SECONDS = 120,
    OBSERVE_DEF_SECONDS = 15,
    OBSERVE_POLL_MS = 20
};

enum {
    PTR_SLOW = 0,
    PTR_GENTLE = 1,
    PTR_DEFAULT = 2,
    PTR_FAST = 3,
    PTR_FASTEST = 4,
    PTR_COUNT = 5
};

enum {
    SCROLL_SLOW = 0,
    SCROLL_DEFAULT = 1,
    SCROLL_MEDIUM = 2,
    SCROLL_FAST = 3,
    SCROLL_PAGE = 4,
    SCROLL_COUNT = 5
};

enum {
    DIR_NATURAL = 0,
    DIR_CLASSIC = 1
};

enum {
    WM_TRAY_ICON = WM_APP + 1
};

enum {
    HK_TOGGLE_UI = 1,
    HK_PTR_SLOWER = 2,
    HK_PTR_FASTER = 3,
    HK_SCRL_FASTER = 4,
    HK_SCRL_SLOWER = 5,
    HK_TOGGLE_DIR = 6,
    HK_RESET = 7,
    HK_TOTAL = 7
};

enum {
    IDM_OPEN_UI = 100,
    IDM_PTR_BASE = 110,
    IDM_SCRL_BASE = 120,
    IDM_TOGGLE_DIR = 130,
    IDM_TOGGLE_ENABLE = 131,
    IDM_TOGGLE_HOTKEYS = 132,
    IDM_RESET = 133,
    IDM_EXIT = 134
};

enum {
    IDC_STATUS_TXT = 201,
    IDC_PTR_COMBO = 202,
    IDC_SCRL_COMBO = 203,
    IDC_DIR_CHK = 204,
    IDC_EN_CHK = 205,
    IDC_HK_CHK = 206,
    IDC_SAVE_TXT = 207,
    IDC_RESET_BTN = 208,
    IDC_CLOSE_BTN = IDCANCEL
};

typedef enum {
    TP_READ_OK = 0,
    TP_READ_UNSUPPORTED_OS,
    TP_READ_DEVICE_UNAVAILABLE,
    TP_READ_IOCTL_FAILED,
    TP_READ_SHORT_READ,
    TP_READ_BAD_MAGIC,
    TP_READ_BAD_VERSION,
    TP_READ_BAD_SIZE,
    TP_READ_NONZERO_RESERVED
} TpReadStatus;

typedef struct {
    TpReadStatus status;
    DWORD        win32_err;
    DWORD        bytes_returned;
    DWORD        magic;
    BYTE         version;
    BYTE         size;
    WORD         flags;
    DWORD        counter;
    DWORD        reserved;
} G9tpSample;

typedef struct {
    int   ok;
    DWORD version;
    DWORD size;
    DWORD caps;
    int   cap_trackpad;
} BridgeInfo;

typedef struct {
    int         i8042_start;
    int         i8042_wheel_detect;
    int         i8042_active_count;
    int         kbdclass_active_count;
    int         mouclass_active_count;
    int         mouhid_active_count;
    const char *pnp_kbd_bus;
    const char *pnp_mouse_bus;
} NtInputStackInfo;

/* Enforce the 88-byte NOTIFYICONDATAA v1 layout compatible with NT 5.0 (2000/XP). */
#define NID_V1_SIZE ((DWORD)(offsetof(NOTIFYICONDATAA, szTip) + 64u))
#ifndef GXPINPUT_HOST_TEST
typedef char assert_nid_v1[(NID_V1_SIZE == 88u) ? 1 : -1];
#endif

typedef struct {
    int ptr_speed;       /* PTR_SLOW .. PTR_FASTEST (default PTR_DEFAULT) */
    int scroll_speed;    /* SCROLL_SLOW .. SCROLL_PAGE (default SCROLL_DEFAULT) */
    int scroll_dir;      /* DIR_NATURAL or DIR_CLASSIC */
    int scroll_enabled;  /* 1=enabled, 0=paused */
    int hotkeys_enabled; /* 1=enabled, 0=disabled */
} TrackpadConfig;

typedef struct {
    int   show_help;
    int   show_ui;
    int   do_exit;
    int   do_reset;
    int   do_probe;
    int   do_status;
    int   do_sample;
    DWORD sample_count;
    DWORD sample_interval;
    int   do_observe;
    DWORD observe_seconds;
    int   bad_args;
    int   has_updates;
    int   set_ptr;
    int   val_ptr;
    int   set_scroll;
    int   val_scroll;
    int   set_dir;
    int   val_dir;
    int   set_enable;
    int   val_enable;
    int   set_hotkeys;
    int   val_hotkeys;
    int   has_custom_ini;
    char  custom_ini[MAX_PATH_BUF];
    int   has_out_path;
    char  out_path[MAX_PATH_BUF];
} CliArgs;

typedef struct {
    char *data;
    DWORD len;
    DWORD cap;
    int   overflow;
} StrBuf;

typedef struct {
    const char *key;
    const char *label;
    int         thresh1;
    int         thresh2;
    int         accel;
    UINT        speed_nt;
} PtrPreset;

typedef struct {
    const char *key;
    const char *label;
    UINT        wheel_lines;
} ScrollPreset;

static const PtrPreset g_ptr_presets[PTR_COUNT] = {
    { "slow",    "Slow (Linear, no accel)",      0,  0, 0,  6u },
    { "gentle",  "Gentle (Low accel)",          10,  0, 1,  8u },
    { "default", "Default (System baseline)",    0,  0, 0, 10u },
    { "fast",    "Fast (High accel)",            4, 12, 2, 14u },
    { "fastest", "Fastest (Max accel)",          2,  6, 2, 18u }
};

static const ScrollPreset g_scroll_presets[SCROLL_COUNT] = {
    { "slow",    "Slow (0.5x / 1 line)",  1u },
    { "default", "Default (1x / system)", 3u },
    { "medium",  "Medium (2x / 5 lines)", 5u },
    { "fast",    "Fast (3x / 8 lines)",   8u },
    { "page",    "Page (Screen step)",    WHEEL_PAGESCROLL }
};

/* Initialized writable globals ensure a valid non-zero PE32 BaseOfData. */
static char g_app[] = "GlassXPTrackpadHelper";
static char g_ui_class[] = "GlassXPTrackpadSettings";
static char g_ini_section[] = "Trackpad";

static HWND   g_hwnd;
static HWND   g_ui_hwnd;
static HANDLE g_dev;
static DWORD  g_last;
static WORD   g_flags;
static UINT   g_msh_msg;
static UINT   g_msg_taskbar;
static UINT   g_msg_show_ui;
static UINT   g_msg_reload;
static UINT   g_msg_exit;

static int          g_os_supported;
static int          g_armed;
static int          g_idle;
static int          g_busy;
static int          g_scroll_rem;
static int          g_native_wheel_last;
static int          g_header_ok_last;
static TpReadStatus g_read_status_last;
static int          g_ui_syncing;
static int          g_ending_session;

static DWORD       g_os_platform;
static DWORD       g_os_major;
static DWORD       g_os_minor;
static DWORD       g_os_build;
static DWORD       g_os_sp_major;
static DWORD       g_os_sp_minor;
static const char *g_os_edition = "UNKNOWN";
static const char *g_os_product = "UNKNOWN";

static TrackpadConfig g_cfg;
static char g_ini_primary[MAX_PATH_BUF];
static char g_ini_fallback[MAX_PATH_BUF];
static char g_ini_active[MAX_PATH_BUF];
static const char *g_ini_scope = "NONE";
static int  g_custom_ini;
static int  g_save_failed;

/* Captured OS mouse/wheel settings before first non-default override. */
static int  g_ptr_overridden;
static int  g_has_orig_mouse;
static int  g_orig_mouse[3];
static int  g_has_mousespeed;
static UINT g_orig_mousespeed;
static int  g_wheel_overridden;
static int  g_has_wheel_lines;
static UINT g_orig_wheel_lines;

/* Tray & hotkeys state. */
static NOTIFYICONDATAA g_tray;
static HICON g_icon_active;
static HICON g_icon_paused;
static int   g_tray_present;
static int   g_tray_icon_mode; /* -1 unset, 0 active, 1 paused */
static char  g_tray_tip[64];
static DWORD g_last_tray_try;
static int   g_hotkeys_registered;
static int   g_hotkeys_ok;

typedef struct {
    HHOOK hook;
    int   have_start_pt;
    POINT start_pt;
    int   swap_buttons;
    int   sec_vk;
    int   sec_was_down;
    int   tab_was_down;
    int   motion;
    int   secondary_click;
    int   wheel_gesture;
    int   tab;
} ObserveState;

static ObserveState g_obs;

static char g_status_buf[STATUS_CAP];

/* ------------------------------------------------------------------------- */
/* Minimal zero-CRT helpers                                                  */
/* ------------------------------------------------------------------------- */

static void ZeroBytes(void *p, DWORD n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    DWORD i;
    for (i = 0u; i < n; i++) b[i] = 0u;
}

static char AsciiLower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static DWORD StrLenA(const char *s) {
    DWORD n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}

static int StrEqIgnoreCaseA(const char *a, const char *b) {
    DWORD i = 0u;
    while (a[i] != '\0' && b[i] != '\0') {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) return 0;
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int StrStartsWithIgnoreCaseA(const char *s, const char *prefix) {
    DWORD i = 0u;
    while (prefix[i] != '\0') {
        if (s[i] == '\0' || AsciiLower(s[i]) != AsciiLower(prefix[i])) return 0;
        i++;
    }
    return 1;
}

static int CopyStrSafe(char *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (cap == 0u) return 0;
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

static int AppendStrSafe(char *dst, DWORD cap, const char *src) {
    DWORD cur = StrLenA(dst);
    if (cur >= cap) return 0;
    return CopyStrSafe(dst + cur, cap - cur, src);
}

static int ParseU32(const char *s, DWORD *out) {
    DWORD val = 0u;
    DWORD i = 0u;
    if (!s || s[0] == '\0') return 0;
    while (s[i] != '\0') {
        char c = s[i];
        DWORD d;
        if (c < '0' || c > '9') return 0;
        d = (DWORD)(c - '0');
        if (val > (0xFFFFFFFFu - d) / 10u) return 0;
        val = val * 10u + d;
        i++;
    }
    *out = val;
    return 1;
}

static void BufInit(StrBuf *b, char *mem, DWORD cap) {
    b->data = mem;
    b->len = 0u;
    b->cap = cap;
    b->overflow = 0;
    if (cap > 0u) b->data[0] = '\0';
}

static void BufCh(StrBuf *b, char c) {
    if (b->len + 1u >= b->cap) {
        b->overflow = 1;
        return;
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void BufStr(StrBuf *b, const char *s) {
    if (!s) return;
    while (*s != '\0') BufCh(b, *s++);
}

static void BufU32(StrBuf *b, DWORD v) {
    char tmp[12];
    DWORD n = 0u;
    if (v == 0u) {
        BufCh(b, '0');
        return;
    }
    while (v > 0u && n < (DWORD)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) BufCh(b, tmp[--n]);
}

static void BufHex32(StrBuf *b, DWORD v) {
    static const char hex[] = "0123456789ABCDEF";
    int shift;
    BufStr(b, "0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        BufCh(b, hex[(v >> (unsigned int)shift) & 0xFu]);
    }
}

static void BufI32(StrBuf *b, int v) {
    DWORD mag;
    if (v < 0) {
        BufCh(b, '-');
        mag = (DWORD)(-(v + 1)) + 1u;
    } else {
        mag = (DWORD)v;
    }
    BufU32(b, mag);
}

static void BufKVStr(StrBuf *b, const char *k, const char *v) {
    BufStr(b, k); BufCh(b, '='); BufStr(b, v); BufStr(b, "\r\n");
}

static void BufKVU32(StrBuf *b, const char *k, DWORD v) {
    BufStr(b, k); BufCh(b, '='); BufU32(b, v); BufStr(b, "\r\n");
}

static void BufKVHex32(StrBuf *b, const char *k, DWORD v) {
    BufStr(b, k); BufCh(b, '='); BufHex32(b, v); BufStr(b, "\r\n");
}

static void BufKVI32(StrBuf *b, const char *k, int v) {
    BufStr(b, k); BufCh(b, '='); BufI32(b, v); BufStr(b, "\r\n");
}

static int ClassIs(HWND hw, const char *name, int len) {
    char cls[32];
    int i;
    if (len >= (int)sizeof(cls)) return 0;
    if (GetClassNameA(hw, cls, (int)sizeof(cls)) != len) return 0;
    for (i = 0; i < len; i++) {
        if (AsciiLower(cls[i]) != AsciiLower(name[i])) return 0;
    }
    return 1;
}

static WORD DecodeLe16(const BYTE *p) {
    return (WORD)((unsigned int)p[0] | ((unsigned int)p[1] << 8));
}

static DWORD DecodeLe32(const BYTE *p) {
    return (DWORD)p[0] | ((DWORD)p[1] << 8) |
           ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}

/* ------------------------------------------------------------------------- */
/* GlassXP bridge device access (no direct memory reads, no port I/O)        */
/* ------------------------------------------------------------------------- */

static const char *TpReadStatusName(TpReadStatus st) {
    switch (st) {
        case TP_READ_OK:                 return "OK";
        case TP_READ_UNSUPPORTED_OS:     return "UNSUPPORTED_OS";
        case TP_READ_DEVICE_UNAVAILABLE: return "DEVICE_UNAVAILABLE";
        case TP_READ_IOCTL_FAILED:       return "IOCTL_FAILED";
        case TP_READ_SHORT_READ:         return "SHORT_READ";
        case TP_READ_BAD_MAGIC:          return "BAD_MAGIC";
        case TP_READ_BAD_VERSION:        return "BAD_VERSION";
        case TP_READ_BAD_SIZE:           return "BAD_SIZE";
        case TP_READ_NONZERO_RESERVED:   return "NONZERO_RESERVED";
    }
    return "UNKNOWN";
}

static HANDLE OpenBridgeDevice(DWORD *out_err) {
    HANDLE h;
    if (!g_os_supported) {
        if (out_err) *out_err = 0u;
        return INVALID_HANDLE_VALUE;
    }
    h = CreateFileA(
        GXP_PATH,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0,
        NULL);
    if (h == NULL || h == INVALID_HANDLE_VALUE) {
        if (out_err) *out_err = GetLastError();
        return INVALID_HANDLE_VALUE;
    }
    if (out_err) *out_err = 0u;
    return h;
}

static void CloseBridgeHandle(void) {
    if (g_dev != INVALID_HANDLE_VALUE && g_dev != NULL) {
        CloseHandle(g_dev);
    }
    g_dev = INVALID_HANDLE_VALUE;
}

static int ReadTrackpadHandle(HANDLE h, G9tpSample *out) {
    BYTE raw[G9TP_SIZE];
    DWORD bytes = 0u;

    ZeroBytes(out, (DWORD)sizeof(*out));
    if (!g_os_supported) {
        out->status = TP_READ_UNSUPPORTED_OS;
        return 0;
    }
    if (h == INVALID_HANDLE_VALUE || h == NULL) {
        out->status = TP_READ_DEVICE_UNAVAILABLE;
        return 0;
    }

    ZeroBytes(raw, (DWORD)sizeof(raw));
    if (!DeviceIoControl(h, GXP_IOCTL_TRACKPAD, NULL, 0u,
                         raw, (DWORD)sizeof(raw), &bytes, NULL)) {
        out->status = TP_READ_IOCTL_FAILED;
        out->win32_err = GetLastError();
        out->bytes_returned = bytes;
        return 0;
    }

    out->bytes_returned = bytes;
    if (bytes != (DWORD)G9TP_SIZE) {
        out->status = TP_READ_SHORT_READ;
        return 0;
    }

    out->magic = DecodeLe32(raw + 0);
    out->version = raw[4];
    out->size = raw[5];
    out->flags = DecodeLe16(raw + 6);
    out->counter = DecodeLe32(raw + 8);
    out->reserved = DecodeLe32(raw + 12);

    if (out->magic != G9TP_MAGIC) {
        out->status = TP_READ_BAD_MAGIC;
        return 0;
    }
    if (out->version != (BYTE)G9TP_VER) {
        out->status = TP_READ_BAD_VERSION;
        return 0;
    }
    if (out->size != (BYTE)G9TP_SIZE) {
        out->status = TP_READ_BAD_SIZE;
        return 0;
    }
    if (out->reserved != 0u) {
        out->status = TP_READ_NONZERO_RESERVED;
        return 0;
    }

    out->status = TP_READ_OK;
    return 1;
}

static void ReadBridgeInfoHandle(HANDLE h, BridgeInfo *out) {
    GXP_INFO info;
    DWORD bytes = 0u;

    ZeroBytes(out, (DWORD)sizeof(*out));
    if (!g_os_supported || h == INVALID_HANDLE_VALUE || h == NULL) return;
    ZeroBytes(&info, (DWORD)sizeof(info));
    if (!DeviceIoControl(h, GXP_IOCTL_INFO, NULL, 0u,
                         &info, (DWORD)sizeof(info), &bytes, NULL)) {
        return;
    }
    if (bytes != (DWORD)sizeof(GXP_INFO)) return;
    if (info.version != GXP_VERSION || info.size != (ULONG)sizeof(GXP_INFO)) return;

    out->ok = 1;
    out->version = (DWORD)info.version;
    out->size = (DWORD)info.size;
    out->caps = (DWORD)info.capabilities;
    out->cap_trackpad = ((info.capabilities & GXP_CAP_TRACKPAD) != 0u) ? 1 : 0;
}

static int ProbeTrackpadOnce(G9tpSample *sample, BridgeInfo *binfo, int *dev_open, DWORD *open_err) {
    HANDLE h;
    int ok;

    ZeroBytes(sample, (DWORD)sizeof(*sample));
    if (binfo) ZeroBytes(binfo, (DWORD)sizeof(*binfo));
    if (dev_open) *dev_open = 0;
    if (open_err) *open_err = 0u;

    if (!g_os_supported) {
        sample->status = TP_READ_UNSUPPORTED_OS;
        return 0;
    }

    h = OpenBridgeDevice(open_err);
    if (h == INVALID_HANDLE_VALUE) {
        sample->status = TP_READ_DEVICE_UNAVAILABLE;
        return 0;
    }
    if (dev_open) *dev_open = 1;

    ok = ReadTrackpadHandle(h, sample);
    if (binfo) ReadBridgeInfoHandle(h, binfo);
    CloseHandle(h);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Option parsing and INI persistence                                        */
/* ------------------------------------------------------------------------- */

static void SetDefaultConfig(TrackpadConfig *cfg) {
    cfg->ptr_speed = PTR_DEFAULT;
    cfg->scroll_speed = SCROLL_DEFAULT;
    cfg->scroll_dir = DIR_NATURAL;
    cfg->scroll_enabled = 1;
    cfg->hotkeys_enabled = 1;
}

static int ParsePtrSpeed(const char *s, int *out) {
    int i;
    for (i = 0; i < PTR_COUNT; i++) {
        if (StrEqIgnoreCaseA(s, g_ptr_presets[i].key)) {
            *out = i;
            return 1;
        }
    }
    if (StrEqIgnoreCaseA(s, "0")) { *out = PTR_SLOW; return 1; }
    if (StrEqIgnoreCaseA(s, "1")) { *out = PTR_GENTLE; return 1; }
    if (StrEqIgnoreCaseA(s, "2")) { *out = PTR_DEFAULT; return 1; }
    if (StrEqIgnoreCaseA(s, "3")) { *out = PTR_FAST; return 1; }
    if (StrEqIgnoreCaseA(s, "4")) { *out = PTR_FASTEST; return 1; }
    return 0;
}

static int ParseScrollSpeed(const char *s, int *out) {
    int i;
    for (i = 0; i < SCROLL_COUNT; i++) {
        if (StrEqIgnoreCaseA(s, g_scroll_presets[i].key)) {
            *out = i;
            return 1;
        }
    }
    if (StrEqIgnoreCaseA(s, "0.5x") || StrEqIgnoreCaseA(s, "half")) { *out = SCROLL_SLOW; return 1; }
    if (StrEqIgnoreCaseA(s, "1x")) { *out = SCROLL_DEFAULT; return 1; }
    if (StrEqIgnoreCaseA(s, "2x")) { *out = SCROLL_MEDIUM; return 1; }
    if (StrEqIgnoreCaseA(s, "3x")) { *out = SCROLL_FAST; return 1; }
    return 0;
}

static int ParseScrollDir(const char *s, int *out) {
    if (StrEqIgnoreCaseA(s, "natural") || StrEqIgnoreCaseA(s, "0")) {
        *out = DIR_NATURAL;
        return 1;
    }
    if (StrEqIgnoreCaseA(s, "classic") || StrEqIgnoreCaseA(s, "reverse") ||
        StrEqIgnoreCaseA(s, "reversed") || StrEqIgnoreCaseA(s, "1")) {
        *out = DIR_CLASSIC;
        return 1;
    }
    return 0;
}

static int ParseBoolVal(const char *s, int *out) {
    if (StrEqIgnoreCaseA(s, "1") || StrEqIgnoreCaseA(s, "on") ||
        StrEqIgnoreCaseA(s, "true") || StrEqIgnoreCaseA(s, "yes")) {
        *out = 1;
        return 1;
    }
    if (StrEqIgnoreCaseA(s, "0") || StrEqIgnoreCaseA(s, "off") ||
        StrEqIgnoreCaseA(s, "false") || StrEqIgnoreCaseA(s, "no")) {
        *out = 0;
        return 1;
    }
    return 0;
}

static void InitIniPaths(const CliArgs *cli) {
    char mod[MAX_PATH_BUF];
    char win[MAX_PATH_BUF];
    DWORD len, i, slash = 0u;
    int has_slash = 0;

    g_ini_primary[0] = '\0';
    g_ini_fallback[0] = '\0';
    g_ini_active[0] = '\0';
    g_ini_scope = "NONE";
    g_custom_ini = 0;

    if (cli && cli->has_custom_ini) {
        g_custom_ini = 1;
        CopyStrSafe(g_ini_primary, (DWORD)sizeof(g_ini_primary), cli->custom_ini);
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), cli->custom_ini);
        g_ini_scope = "CUSTOM";
        return;
    }

    ZeroBytes(mod, (DWORD)sizeof(mod));
    len = GetModuleFileNameA(NULL, mod, (DWORD)sizeof(mod) - 1u);
    if (len > 0u && len < (DWORD)sizeof(mod) - 1u) {
        for (i = 0u; i < len; i++) {
            if (mod[i] == '\\' || mod[i] == '/') {
                slash = i;
                has_slash = 1;
            }
        }
        if (has_slash && slash + 1u < (DWORD)sizeof(mod)) {
            mod[slash + 1u] = '\0';
            if (CopyStrSafe(g_ini_primary, (DWORD)sizeof(g_ini_primary), mod) &&
                AppendStrSafe(g_ini_primary, (DWORD)sizeof(g_ini_primary), "GXPINPUT.INI")) {
                /* Primary INI next to GXPINPUT.EXE ready. */
            } else {
                g_ini_primary[0] = '\0';
            }
        }
    }

    ZeroBytes(win, (DWORD)sizeof(win));
    len = GetWindowsDirectoryA(win, (DWORD)sizeof(win) - 1u);
    if (len > 0u && len < (DWORD)sizeof(win) - 1u) {
        if (CopyStrSafe(g_ini_fallback, (DWORD)sizeof(g_ini_fallback), win)) {
            if (win[len - 1u] != '\\' && win[len - 1u] != '/') {
                AppendStrSafe(g_ini_fallback, (DWORD)sizeof(g_ini_fallback), "\\");
            }
            if (!AppendStrSafe(g_ini_fallback, (DWORD)sizeof(g_ini_fallback), "GXPINPUT.INI")) {
                g_ini_fallback[0] = '\0';
            }
        }
    }

    if (g_ini_primary[0] != '\0') {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_primary);
        g_ini_scope = "EXE_DIR";
    } else if (g_ini_fallback[0] != '\0') {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_fallback);
        g_ini_scope = "WINDIR";
    } else {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), "GXPINPUT.INI");
        g_ini_scope = "CWD";
    }
}

static int FileExistsA(const char *path) {
    DWORD attr;
    if (!path || path[0] == '\0') return 0;
    attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

static void LoadConfigFromFile(const char *path, TrackpadConfig *cfg) {
    char buf[32];
    int v;

    SetDefaultConfig(cfg);
    if (!FileExistsA(path)) return;

    ZeroBytes(buf, (DWORD)sizeof(buf));
    GetPrivateProfileStringA(g_ini_section, "PointerSpeed", "default", buf, (DWORD)sizeof(buf), path);
    if (ParsePtrSpeed(buf, &v)) cfg->ptr_speed = v;

    ZeroBytes(buf, (DWORD)sizeof(buf));
    GetPrivateProfileStringA(g_ini_section, "ScrollSpeed", "default", buf, (DWORD)sizeof(buf), path);
    if (ParseScrollSpeed(buf, &v)) cfg->scroll_speed = v;

    ZeroBytes(buf, (DWORD)sizeof(buf));
    GetPrivateProfileStringA(g_ini_section, "ScrollDirection", "natural", buf, (DWORD)sizeof(buf), path);
    if (ParseScrollDir(buf, &v)) cfg->scroll_dir = v;

    ZeroBytes(buf, (DWORD)sizeof(buf));
    GetPrivateProfileStringA(g_ini_section, "ScrollEnabled", "1", buf, (DWORD)sizeof(buf), path);
    if (ParseBoolVal(buf, &v)) cfg->scroll_enabled = v;

    ZeroBytes(buf, (DWORD)sizeof(buf));
    GetPrivateProfileStringA(g_ini_section, "HotkeysEnabled", "1", buf, (DWORD)sizeof(buf), path);
    if (ParseBoolVal(buf, &v)) cfg->hotkeys_enabled = v;
}

static void LoadConfig(TrackpadConfig *cfg) {
    SetDefaultConfig(cfg);
    if (g_custom_ini) {
        g_ini_scope = "CUSTOM";
        LoadConfigFromFile(g_ini_primary, cfg);
        return;
    }
    if (FileExistsA(g_ini_primary)) {
        DWORD attr = GetFileAttributesA(g_ini_primary);
        if (attr != INVALID_FILE_ATTRIBUTES &&
            (attr & FILE_ATTRIBUTE_READONLY) != 0u &&
            FileExistsA(g_ini_fallback)) {
            CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_fallback);
            g_ini_scope = "WINDIR";
            LoadConfigFromFile(g_ini_fallback, cfg);
        } else {
            CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_primary);
            g_ini_scope = "EXE_DIR";
            LoadConfigFromFile(g_ini_primary, cfg);
        }
    } else if (FileExistsA(g_ini_fallback)) {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_fallback);
        g_ini_scope = "WINDIR";
        LoadConfigFromFile(g_ini_fallback, cfg);
    }
}

static int WriteConfigToFile(const char *path, const TrackpadConfig *cfg) {
    if (!path || path[0] == '\0') return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "Version", "1", path)) return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "PointerSpeed", g_ptr_presets[cfg->ptr_speed].key, path)) return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "ScrollSpeed", g_scroll_presets[cfg->scroll_speed].key, path)) return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "ScrollDirection",
            cfg->scroll_dir == DIR_CLASSIC ? "classic" : "natural", path)) return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "ScrollEnabled",
            cfg->scroll_enabled ? "1" : "0", path)) return 0;
    if (!WritePrivateProfileStringA(g_ini_section, "HotkeysEnabled",
            cfg->hotkeys_enabled ? "1" : "0", path)) return 0;
    (void)WritePrivateProfileStringA(NULL, NULL, NULL, path);
    return 1;
}

static int SaveConfig(const TrackpadConfig *cfg) {
    if (g_ini_primary[0] != '\0' && WriteConfigToFile(g_ini_primary, cfg)) {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_primary);
        g_ini_scope = g_custom_ini ? "CUSTOM" : "EXE_DIR";
        g_save_failed = 0;
        return 1;
    }
    if (!g_custom_ini && g_ini_fallback[0] != '\0' && WriteConfigToFile(g_ini_fallback, cfg)) {
        CopyStrSafe(g_ini_active, (DWORD)sizeof(g_ini_active), g_ini_fallback);
        g_ini_scope = "WINDIR";
        g_save_failed = 0;
        return 1;
    }
    g_save_failed = 1;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Command-line parsing (zero CRT, supports quoted paths)                    */
/* ------------------------------------------------------------------------- */

static const char *SkipSpaces(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static const char *NextToken(const char *p, char *out, DWORD cap, int *truncated) {
    DWORD len = 0u;
    int in_quotes = 0;
    *truncated = 0;
    p = SkipSpaces(p);
    if (*p == '\0') {
        if (cap > 0u) out[0] = '\0';
        return p;
    }
    while (*p != '\0') {
        if (*p == '"') {
            in_quotes = !in_quotes;
            p++;
            continue;
        }
        if (!in_quotes && (*p == ' ' || *p == '\t')) break;
        if (len + 1u < cap) out[len++] = *p;
        else *truncated = 1;
        p++;
    }
    if (cap > 0u) out[len] = '\0';
    return p;
}

static void ParseCli(CliArgs *cli) {
    const char *p = GetCommandLineA();
    char tok[MAX_PATH_BUF + 24u];
    int truncated = 0;

    ZeroBytes(cli, (DWORD)sizeof(*cli));
    cli->sample_interval = (DWORD)SAMPLE_DEF_INTERVAL;
    if (!p) return;

    p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);
    while (*(p = SkipSpaces(p)) != '\0') {
        const char *arg;
        p = NextToken(p, tok, (DWORD)sizeof(tok), &truncated);
        if (truncated || (tok[0] != '/' && tok[0] != '-')) {
            cli->bad_args = 1;
            return;
        }
        arg = tok + 1;
        if (StrEqIgnoreCaseA(arg, "?") || StrEqIgnoreCaseA(arg, "h") ||
            StrEqIgnoreCaseA(arg, "help")) {
            cli->show_help = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "settings") || StrEqIgnoreCaseA(arg, "ui") ||
            StrEqIgnoreCaseA(arg, "config")) {
            cli->show_ui = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "exit") || StrEqIgnoreCaseA(arg, "stop")) {
            cli->do_exit = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "reset")) {
            cli->do_reset = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "probe")) {
            cli->do_probe = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "probe:")) {
            const char *path = arg + 6;
            if (path[0] == '\0' || !CopyStrSafe(cli->out_path, (DWORD)sizeof(cli->out_path), path)) {
                cli->bad_args = 1;
                return;
            }
            cli->do_probe = 1;
            cli->has_out_path = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "status")) {
            cli->do_status = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "status:")) {
            const char *path = arg + 7;
            if (path[0] == '\0' || !CopyStrSafe(cli->out_path, (DWORD)sizeof(cli->out_path), path)) {
                cli->bad_args = 1;
                return;
            }
            cli->do_status = 1;
            cli->has_out_path = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "out:")) {
            const char *path = arg + 4;
            if (path[0] == '\0' || !CopyStrSafe(cli->out_path, (DWORD)sizeof(cli->out_path), path)) {
                cli->bad_args = 1;
                return;
            }
            cli->has_out_path = 1;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "sample")) {
            cli->do_sample = 1;
            cli->sample_count = 10u;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "sample:")) {
            DWORD n = 0u;
            if (!ParseU32(arg + 7, &n) ||
                n < (DWORD)SAMPLE_MIN_COUNT || n > (DWORD)SAMPLE_MAX_COUNT) {
                cli->bad_args = 1;
                return;
            }
            cli->do_sample = 1;
            cli->sample_count = n;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "interval:")) {
            DWORD ms = 0u;
            if (!ParseU32(arg + 9, &ms) ||
                ms < (DWORD)SAMPLE_MIN_INTERVAL || ms > (DWORD)SAMPLE_MAX_INTERVAL) {
                cli->bad_args = 1;
                return;
            }
            cli->sample_interval = ms;
            continue;
        }
        if (StrEqIgnoreCaseA(arg, "observe")) {
            cli->do_observe = 1;
            cli->observe_seconds = (DWORD)OBSERVE_DEF_SECONDS;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "observe:")) {
            DWORD sec = 0u;
            if (!ParseU32(arg + 8, &sec) ||
                sec < (DWORD)OBSERVE_MIN_SECONDS || sec > (DWORD)OBSERVE_MAX_SECONDS) {
                cli->bad_args = 1;
                return;
            }
            cli->do_observe = 1;
            cli->observe_seconds = sec;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "ptr:")) {
            if (!ParsePtrSpeed(arg + 4, &cli->val_ptr)) { cli->bad_args = 1; return; }
            cli->set_ptr = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "scroll:")) {
            if (!ParseScrollSpeed(arg + 7, &cli->val_scroll)) { cli->bad_args = 1; return; }
            cli->set_scroll = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "dir:")) {
            if (!ParseScrollDir(arg + 4, &cli->val_dir)) { cli->bad_args = 1; return; }
            cli->set_dir = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "enable:")) {
            if (!ParseBoolVal(arg + 7, &cli->val_enable)) { cli->bad_args = 1; return; }
            cli->set_enable = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "hotkeys:")) {
            if (!ParseBoolVal(arg + 8, &cli->val_hotkeys)) { cli->bad_args = 1; return; }
            cli->set_hotkeys = 1;
            cli->has_updates = 1;
            continue;
        }
        if (StrStartsWithIgnoreCaseA(arg, "ini:")) {
            const char *path = arg + 4;
            if (path[0] == '\0' || !CopyStrSafe(cli->custom_ini, (DWORD)sizeof(cli->custom_ini), path)) {
                cli->bad_args = 1;
                return;
            }
            cli->has_custom_ini = 1;
            continue;
        }
        cli->bad_args = 1;
        return;
    }

    if ((cli->has_out_path && !cli->do_probe && !cli->do_status &&
         !cli->do_sample && !cli->do_observe && !cli->show_help) ||
        (cli->do_probe && cli->do_status) ||
        (cli->do_sample && (cli->do_probe || cli->do_status)) ||
        (cli->do_observe && (cli->do_probe || cli->do_status || cli->do_sample ||
                             cli->show_ui || cli->do_exit || cli->has_updates))) {
        cli->bad_args = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* NT 5.0 OS detection, native wheel detection, and read-only NT stack probe */
/* ------------------------------------------------------------------------- */

static void InitOsAndMessages(void) {
    OSVERSIONINFOEXA ex;
    OSVERSIONINFOA base;
    int have_ex = 0;

    g_os_platform = 0u;
    g_os_major = 0u;
    g_os_minor = 0u;
    g_os_build = 0u;
    g_os_sp_major = 0u;
    g_os_sp_minor = 0u;
    g_os_supported = 0;
    g_os_edition = "UNKNOWN";
    g_os_product = "UNKNOWN";

    ZeroBytes(&ex, (DWORD)sizeof(ex));
    ex.dwOSVersionInfoSize = (DWORD)sizeof(ex);
    if (GetVersionExA((OSVERSIONINFOA *)&ex)) {
        have_ex = 1;
        g_os_platform = ex.dwPlatformId;
        g_os_major = ex.dwMajorVersion;
        g_os_minor = ex.dwMinorVersion;
        g_os_build = ex.dwBuildNumber & 0xFFFFu;
        g_os_sp_major = (DWORD)ex.wServicePackMajor;
        g_os_sp_minor = (DWORD)ex.wServicePackMinor;
        if (ex.wProductType == VER_NT_WORKSTATION) g_os_product = "WORKSTATION";
        else if (ex.wProductType == VER_NT_DOMAIN_CONTROLLER) g_os_product = "DOMAIN_CONTROLLER";
        else if (ex.wProductType == VER_NT_SERVER) g_os_product = "SERVER";
    } else {
        ZeroBytes(&base, (DWORD)sizeof(base));
        base.dwOSVersionInfoSize = (DWORD)sizeof(base);
        if (GetVersionExA(&base)) {
            g_os_platform = base.dwPlatformId;
            g_os_major = base.dwMajorVersion;
            g_os_minor = base.dwMinorVersion;
            g_os_build = base.dwBuildNumber & 0xFFFFu;
        }
    }

    (void)have_ex;
    if (g_os_platform == VER_PLATFORM_WIN32_NT) {
        if (g_os_major == 5u && g_os_minor == 0u) {
            g_os_edition = "WIN2000";
            g_os_supported = 1;
        } else if (g_os_major == 5u && g_os_minor == 1u) {
            g_os_edition = "WINXP";
            g_os_supported = 1;
        } else if (g_os_major == 5u && g_os_minor == 2u) {
            /* Explicitly require Windows XP Pro x64 Workstation (AMD64/WOW64);
             * reject Windows Server 2003 (VER_NT_SERVER/DC) and IA64. */
            int xp64_ok = 0;
            if (have_ex && ex.wProductType == VER_NT_WORKSTATION && g_os_build == 3790u) {
#if defined(_WIN64) || defined(__x86_64__) || defined(_M_AMD64)
                xp64_ok = 1;
#elif !defined(GXPINPUT_HOST_TEST)
                typedef VOID (WINAPI *PFN_GNSI)(LPSYSTEM_INFO);
                typedef BOOL (WINAPI *PFN_IW64)(HANDLE, PBOOL);
                HMODULE k32 = GetModuleHandleA("kernel32.dll");
                if (k32 != NULL) {
                    PFN_GNSI pGnsi = (PFN_GNSI)(void (*)(void))GetProcAddress(k32, "GetNativeSystemInfo");
                    PFN_IW64 pIw64 = (PFN_IW64)(void (*)(void))GetProcAddress(k32, "IsWow64Process");
                    SYSTEM_INFO si;
                    BOOL wow64 = FALSE;
                    ZeroBytes(&si, (DWORD)sizeof(si));
                    if (pGnsi != NULL && pIw64 != NULL &&
                        pIw64((HANDLE)(INT_PTR)-1, &wow64) && wow64) {
                        pGnsi(&si);
                        if (si.wProcessorArchitecture == 9u /* PROCESSOR_ARCHITECTURE_AMD64 */) {
                            xp64_ok = 1;
                        }
                    }
                }
#else
                xp64_ok = 1;
#endif
            }
            if (xp64_ok) {
                g_os_edition = "WINXP_X64";
                g_os_supported = 1;
            } else {
                g_os_edition = "WIN2003_UNSUPPORTED";
                g_os_supported = 0;
            }
        } else if (g_os_major > 5u) {
            g_os_edition = "WINNT_NEWER";
            g_os_supported = 1;
        } else {
            g_os_edition = "WINNT_OLDER";
            g_os_supported = 0;
        }
    } else if (g_os_platform != 0u) {
        g_os_edition = "NON_NT";
        g_os_supported = 0;
    }

    g_msh_msg = RegisterWindowMessageA("MSH_WHEELSUPPORT_MSG");
    g_msg_taskbar = RegisterWindowMessageA("TaskbarCreated");
    g_msg_show_ui = RegisterWindowMessageA("GlassXPTrackpadShowUI");
    g_msg_reload = RegisterWindowMessageA("GlassXPTrackpadReload");
    g_msg_exit = RegisterWindowMessageA("GlassXPTrackpadExit");
}

static int HasIntelliPointWheel(void) {
    HWND msw;
    DWORD_PTR res = 0;
    if (g_msh_msg == 0u) return 0;
    msw = FindWindowA("MouseZ", "Magellan MSWHEEL");
    if (msw &&
        SendMessageTimeoutA(msw, g_msh_msg, 0u, 0,
                            SMTO_ABORTIFHUNG, SEND_TIMEOUT_MS, &res) &&
        res != 0u) {
        return 1;
    }
    return 0;
}

static int HasNativeWheel(void) {
    if (GetSystemMetrics(SM_MOUSEWHEELPRESENT) != 0) return 1;
    if (HasIntelliPointWheel()) return 1;
    return 0;
}

static int ReadHklmDword(const char *subkey, const char *val_name, DWORD *out) {
    HKEY hk = NULL;
    DWORD type = 0u;
    DWORD sz = (DWORD)sizeof(DWORD);
    DWORD v = 0u;
    if (!g_os_supported) return 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, subkey, 0u, KEY_READ, &hk) != ERROR_SUCCESS) {
        return 0;
    }
    if (RegQueryValueExA(hk, val_name, NULL, &type, (LPBYTE)&v, &sz) == ERROR_SUCCESS &&
        type == REG_DWORD && sz == (DWORD)sizeof(DWORD)) {
        RegCloseKey(hk);
        *out = v;
        return 1;
    }
    RegCloseKey(hk);
    return 0;
}

static int HklmKeyExists(const char *subkey) {
    HKEY hk = NULL;
    if (!g_os_supported) return 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, subkey, 0u, KEY_READ, &hk) == ERROR_SUCCESS) {
        RegCloseKey(hk);
        return 1;
    }
    return 0;
}

static void ProbeNtInputStack(NtInputStackInfo *info) {
    DWORD v = 0u;
    int has_acpi, has_root;

    info->i8042_start = -1;
    info->i8042_wheel_detect = -1;
    info->i8042_active_count = -1;
    info->kbdclass_active_count = -1;
    info->mouclass_active_count = -1;
    info->mouhid_active_count = -1;
    info->pnp_kbd_bus = "NONE";
    info->pnp_mouse_bus = "NONE";

    if (!g_os_supported) return;

    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\i8042prt", "Start", &v)) {
        info->i8042_start = (int)v;
    }
    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\i8042prt\\Parameters",
                      "EnableWheelDetection", &v)) {
        info->i8042_wheel_detect = (int)v;
    }
    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\i8042prt\\Enum", "Count", &v)) {
        info->i8042_active_count = (int)v;
    }
    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\kbdclass\\Enum", "Count", &v)) {
        info->kbdclass_active_count = (int)v;
    }
    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\mouclass\\Enum", "Count", &v)) {
        info->mouclass_active_count = (int)v;
    }
    if (ReadHklmDword("SYSTEM\\CurrentControlSet\\Services\\mouhid\\Enum", "Count", &v)) {
        info->mouhid_active_count = (int)v;
    }

    has_acpi = HklmKeyExists("SYSTEM\\CurrentControlSet\\Enum\\ACPI\\PNP0303");
    has_root = HklmKeyExists("SYSTEM\\CurrentControlSet\\Enum\\Root\\*PNP0303");
    if (has_acpi && has_root) info->pnp_kbd_bus = "BOTH";
    else if (has_acpi) info->pnp_kbd_bus = "ACPI";
    else if (has_root) info->pnp_kbd_bus = "ROOT";

    has_acpi = HklmKeyExists("SYSTEM\\CurrentControlSet\\Enum\\ACPI\\PNP0F13");
    has_root = HklmKeyExists("SYSTEM\\CurrentControlSet\\Enum\\Root\\*PNP0F13") ||
               HklmKeyExists("SYSTEM\\CurrentControlSet\\Enum\\Root\\*PNP0F0E");
    if (has_acpi && has_root) info->pnp_mouse_bus = "BOTH";
    else if (has_acpi) info->pnp_mouse_bus = "ACPI";
    else if (has_root) info->pnp_mouse_bus = "ROOT";
}

/* ------------------------------------------------------------------------- */
/* System pointer speed and native wheel line application                    */
/* ------------------------------------------------------------------------- */

static void ApplyPointerAndWheelOptions(void) {
    if (!g_os_supported) return;

    /*
     * Preserve default OS pointer feel:
     * Never call SPI_SETMOUSE / SPI_SETMOUSESPEED when ptr_speed == PTR_DEFAULT
     * unless restoring previously captured boot-time parameters.
     */
    if (g_cfg.ptr_speed == PTR_DEFAULT) {
        if (g_ptr_overridden) {
            if (g_has_orig_mouse) {
                (void)SystemParametersInfoA(SPI_SETMOUSE, 0u, g_orig_mouse, SPIF_SENDCHANGE);
            }
            if (g_has_mousespeed) {
                (void)SystemParametersInfoA(SPI_SETMOUSESPEED, 0u,
                                            (PVOID)(UINT_PTR)g_orig_mousespeed, SPIF_SENDCHANGE);
            }
            g_ptr_overridden = 0;
        }
    } else {
        int params[3];
        if (!g_ptr_overridden) {
            UINT sp = 0u;
            g_has_orig_mouse = SystemParametersInfoA(SPI_GETMOUSE, 0u, g_orig_mouse, 0u) ? 1 : 0;
            g_has_mousespeed = 0;
            if (SystemParametersInfoA(SPI_GETMOUSESPEED, 0u, &sp, 0u) &&
                sp >= 1u && sp <= 20u) {
                g_has_mousespeed = 1;
                g_orig_mousespeed = sp;
            }
            g_ptr_overridden = 1;
        }
        params[0] = g_ptr_presets[g_cfg.ptr_speed].thresh1;
        params[1] = g_ptr_presets[g_cfg.ptr_speed].thresh2;
        params[2] = g_ptr_presets[g_cfg.ptr_speed].accel;
        (void)SystemParametersInfoA(SPI_SETMOUSE, 0u, params, SPIF_SENDCHANGE);
        if (g_has_mousespeed) {
            (void)SystemParametersInfoA(SPI_SETMOUSESPEED, 0u,
                                        (PVOID)(UINT_PTR)g_ptr_presets[g_cfg.ptr_speed].speed_nt,
                                        SPIF_SENDCHANGE);
        }
    }

    /*
     * Synchronize native wheel scroll lines when non-default scroll speed is
     * chosen, leaving boot-time default untouched at SCROLL_DEFAULT.
     */
    if (g_cfg.scroll_speed == SCROLL_DEFAULT) {
        if (g_wheel_overridden) {
            if (g_has_wheel_lines) {
                (void)SystemParametersInfoA(SPI_SETWHEELSCROLLLINES, g_orig_wheel_lines,
                                            NULL, SPIF_SENDCHANGE);
            }
            g_wheel_overridden = 0;
        }
    } else {
        if (!g_wheel_overridden) {
            UINT wl = 0u;
            g_has_wheel_lines = 0;
            if (SystemParametersInfoA(SPI_GETWHEELSCROLLLINES, 0u, &wl, 0u) &&
                (wl <= 100u || wl == WHEEL_PAGESCROLL)) {
                g_has_wheel_lines = 1;
                g_orig_wheel_lines = wl;
            }
            g_wheel_overridden = 1;
        }
        if (g_has_wheel_lines) {
            (void)SystemParametersInfoA(SPI_SETWHEELSCROLLLINES,
                                        g_scroll_presets[g_cfg.scroll_speed].wheel_lines,
                                        NULL, SPIF_SENDCHANGE);
        }
    }
}

static void RestoreSystemOverrides(void) {
    if (g_ptr_overridden) {
        if (g_has_orig_mouse) {
            (void)SystemParametersInfoA(SPI_SETMOUSE, 0u, g_orig_mouse, SPIF_SENDCHANGE);
        }
        if (g_has_mousespeed) {
            (void)SystemParametersInfoA(SPI_SETMOUSESPEED, 0u,
                                        (PVOID)(UINT_PTR)g_orig_mousespeed, SPIF_SENDCHANGE);
        }
        g_ptr_overridden = 0;
    }
    if (g_wheel_overridden) {
        if (g_has_wheel_lines) {
            (void)SystemParametersInfoA(SPI_SETWHEELSCROLLLINES, g_orig_wheel_lines,
                                        NULL, SPIF_SENDCHANGE);
        }
        g_wheel_overridden = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Scroll targeting and G9TP polling via GXP_IOCTL_TRACKPAD                  */
/* ------------------------------------------------------------------------- */

static int IsTransparentChild(HWND hw, LONG st) {
    return (st & WS_CHILD) != 0L &&
           (((GetWindowLongA(hw, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0L) ||
            ((st & BS_TYPEMASK) == BS_GROUPBOX && ClassIs(hw, "Button", 6)));
}

static int IsScrollableVert(HWND hw, LONG st, POINT pt) {
    SCROLLINFO si;
    RECT rc;
    POINT tl = { 0, 0 };
    if ((st & WS_VSCROLL) == 0L) return 0;
    if (!GetClientRect(hw, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) return 0;
    if (!ClientToScreen(hw, &tl) || pt.y < tl.y || pt.y >= tl.y + rc.bottom) return 0;
    ZeroBytes(&si, (DWORD)sizeof(si));
    si.cbSize = (UINT)sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE;
    return GetScrollInfo(hw, SB_VERT, &si) &&
           si.nMax > si.nMin && ((DWORD)si.nMax - (DWORD)si.nMin) >= (DWORD)si.nPage;
}

static HWND FindTarget(POINT pt, LPARAM *sb_lp, HWND *wheel_fallback) {
    HWND hw = WindowFromPoint(pt), w, target = NULL, ie_wnd = NULL;
    LONG st;
    int d;
    *sb_lp = 0;
    if (wheel_fallback) *wheel_fallback = NULL;
    if (!hw) return NULL;
    if (IsTransparentChild(hw, GetWindowLongA(hw, GWL_STYLE))) {
        for (w = GetWindow(hw, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
            RECT rc;
            if (!IsWindowVisible(w) || !IsWindowEnabled(w) || !GetWindowRect(w, &rc)) continue;
            if (pt.x < rc.left || pt.x >= rc.right || pt.y < rc.top || pt.y >= rc.bottom) continue;
            if (!IsTransparentChild(w, GetWindowLongA(w, GWL_STYLE))) { hw = w; break; }
        }
    }
    for (w = hw, d = 0; w && d < MAX_DEPTH; d++) {
        if (w == g_hwnd || w == g_ui_hwnd || !IsWindowVisible(w) || !IsWindowEnabled(w)) {
            return NULL;
        }
        st = GetWindowLongA(w, GWL_STYLE);
        if (!target) {
            if ((st & WS_CHILD) != 0L && (st & (SBS_VERT | SBS_SIZEBOX | SBS_SIZEGRIP)) == SBS_VERT &&
                ClassIs(w, "ScrollBar", 9)) {
                HWND par = GetParent(w);
                if (par) { *sb_lp = (LPARAM)w; target = par; }
            } else if (IsScrollableVert(w, st, pt)) {
                target = w;
            } else if (!ie_wnd && ClassIs(w, "Internet Explorer_Server", 24)) {
                ie_wnd = w;
            }
        }
        if ((st & WS_CHILD) == 0L) {
            if (!target && wheel_fallback) *wheel_fallback = ie_wnd;
            return target;
        }
        w = GetParent(w);
    }
    return NULL;
}

static void SetPollCadence(int idle) {
    if (idle == g_idle) return;
    if (!g_hwnd || SetTimer(g_hwnd, TIMER_ID, (UINT)(idle ? IDLE_POLL_MS : POLL_MS), NULL)) {
        g_idle = idle;
    }
}

static void DisarmScroll(void) {
    g_armed = 0;
    g_scroll_rem = 0;
}

static void UpdateTray(int force);
static void SyncUiControls(void);
static void UpdateUiStatusText(void);

static void PollScroll(void) {
    G9tpSample sample;
    DWORD udiff, raw_steps, steps, i;
    DWORD_PTR res = 0;
    POINT pt;
    LPARAM sb_lp = 0;
    HWND target, wheel_target = NULL;
    int native_wheel, hdr_ok, dir_sign;
    UINT cmd;

    if (g_busy) return;
    g_busy = 1;

    native_wheel = HasNativeWheel();

    if (g_dev == INVALID_HANDLE_VALUE) {
        g_dev = OpenBridgeDevice(NULL);
    }
    hdr_ok = ReadTrackpadHandle(g_dev, &sample);
    if (sample.status == TP_READ_IOCTL_FAILED) {
        CloseBridgeHandle();
    }

    if (hdr_ok != g_header_ok_last || native_wheel != g_native_wheel_last ||
        sample.status != g_read_status_last) {
        g_header_ok_last = hdr_ok;
        g_native_wheel_last = native_wheel;
        g_read_status_last = sample.status;
        if (g_hwnd) UpdateTray(0);
    }

    if (!hdr_ok) {
        DisarmScroll();
        SetPollCadence(1);
        if (g_hwnd && !g_tray_present) UpdateTray(0);
        g_busy = 0;
        return;
    }

    if (!g_cfg.scroll_enabled || (sample.flags & G9TP_ENABLE) == 0u || native_wheel) {
        WORD prev_flags = g_flags;
        g_flags = sample.flags;
        g_last = sample.counter;
        DisarmScroll();
        SetPollCadence(1);
        if (g_hwnd && (!g_tray_present || sample.flags != prev_flags)) UpdateTray(0);
        g_busy = 0;
        return;
    }

    SetPollCadence(0);
    if (g_hwnd && (!g_tray_present || sample.flags != g_flags)) UpdateTray(0);

    if (!g_armed || sample.flags != g_flags) {
        g_flags = sample.flags;
        g_last = sample.counter;
        g_scroll_rem = 0;
        g_armed = 1;
        g_busy = 0;
        return;
    }

    udiff = sample.counter - g_last;
    g_last = sample.counter;
    if (udiff != 0u) {
        if (udiff <= 0x7FFFFFFFu) {
            dir_sign = 1;
            raw_steps = udiff;
        } else {
            dir_sign = -1;
            raw_steps = (DWORD)(0u - udiff);
        }

        if (raw_steps > (DWORD)MAX_PLAUSIBLE) {
            g_scroll_rem = 0;
        } else {
            if (g_cfg.scroll_dir == DIR_CLASSIC) {
                dir_sign = -dir_sign;
            }

            steps = 0u;
            cmd = (dir_sign > 0) ? (UINT)SB_LINEDOWN : (UINT)SB_LINEUP;

            if (g_cfg.scroll_speed == SCROLL_SLOW || g_cfg.scroll_speed == SCROLL_PAGE) {
                int delta = (dir_sign > 0) ? (int)raw_steps : -(int)raw_steps;
                int total;
                if ((g_scroll_rem > 0 && delta < 0) || (g_scroll_rem < 0 && delta > 0)) {
                    g_scroll_rem = 0;
                }
                total = g_scroll_rem + delta;
                if (total >= 0) {
                    steps = (DWORD)(total / 2);
                    g_scroll_rem = total - (int)(steps * 2u);
                    dir_sign = 1;
                } else {
                    DWORD mag = (DWORD)(-total);
                    steps = mag / 2u;
                    g_scroll_rem = -(int)(mag - steps * 2u);
                    dir_sign = -1;
                }
                if (g_cfg.scroll_speed == SCROLL_PAGE) {
                    cmd = (dir_sign > 0) ? (UINT)SB_PAGEDOWN : (UINT)SB_PAGEUP;
                    if (steps > (DWORD)MAX_BURST_PAGE) steps = (DWORD)MAX_BURST_PAGE;
                } else {
                    cmd = (dir_sign > 0) ? (UINT)SB_LINEDOWN : (UINT)SB_LINEUP;
                    if (steps > (DWORD)MAX_BURST_DEFAULT) steps = (DWORD)MAX_BURST_DEFAULT;
                }
            } else if (g_cfg.scroll_speed == SCROLL_DEFAULT) {
                steps = raw_steps;
                if (steps > (DWORD)MAX_BURST_DEFAULT) steps = (DWORD)MAX_BURST_DEFAULT;
            } else if (g_cfg.scroll_speed == SCROLL_MEDIUM) {
                steps = raw_steps * 2u;
                if (steps > (DWORD)MAX_BURST_SCALED) steps = (DWORD)MAX_BURST_SCALED;
            } else {
                steps = raw_steps * 3u;
                if (steps > (DWORD)MAX_BURST_SCALED) steps = (DWORD)MAX_BURST_SCALED;
            }

            if (steps > 0u && GetCursorPos(&pt)) {
                target = FindTarget(pt, &sb_lp, &wheel_target);
                if (target) {
                    for (i = 0u; i < steps; i++) {
                        if (!SendMessageTimeoutA(target, WM_VSCROLL, MAKEWPARAM(cmd, 0u), sb_lp,
                                                 SMTO_ABORTIFHUNG, SEND_TIMEOUT_MS, &res)) {
                            break;
                        }
                    }
                } else if (wheel_target) {
                    WORD delta_w = (WORD)(short)((dir_sign > 0) ? -WHEEL_DELTA : WHEEL_DELTA);
                    WPARAM wwp = MAKEWPARAM(0u, delta_w);
                    LPARAM wlp = (LPARAM)(((DWORD)(WORD)(short)pt.x) |
                                          (((DWORD)(WORD)(short)pt.y) << 16));
                    for (i = 0u; i < steps; i++) {
                        if (!SendMessageTimeoutA(wheel_target, WM_MOUSEWHEEL, wwp, wlp,
                                                 SMTO_ABORTIFHUNG, SEND_TIMEOUT_MS, &res)) {
                            break;
                        }
                    }
                }
            }
        }
    }
    g_busy = 0;
}

/* ------------------------------------------------------------------------- */
/* Tray icon (88-byte NOTIFYICONDATAA v1, 1-bit monochrome high contrast)    */
/* ------------------------------------------------------------------------- */

static HICON MakeTrackpadIcon(int paused) {
    BYTE mask[32];
    BYTE pixels[32];
    unsigned int y;

    for (y = 0u; y < 16u; y++) {
        WORD body = 0u;
        WORD white = 0u;
        if (y >= 2u && y <= 13u) {
            body = 0x7FFEu;
            if (y >= 3u && y <= 12u) {
                white = 0x3FFCu;
            }
        }
        if (!paused) {
            if (y >= 5u && y <= 10u) {
                white &= (WORD)~0x0420u;
            }
            if (y == 4u || y == 11u) {
                white &= (WORD)~0x0180u;
            }
        } else {
            if (y >= 4u && y <= 11u) {
                WORD diag = (WORD)(0x4000u >> y);
                white &= (WORD)~diag;
            }
        }
        mask[2u * y] = (BYTE)~(body >> 8);
        mask[2u * y + 1u] = (BYTE)~(body & 0xFFu);
        pixels[2u * y] = (BYTE)(white >> 8);
        pixels[2u * y + 1u] = (BYTE)(white & 0xFFu);
    }
    return CreateIcon(GetModuleHandleA(NULL), 16, 16, 1, 1, mask, pixels);
}

static void RemoveTray(void) {
    if (g_tray_present) {
        (void)Shell_NotifyIconA(NIM_DELETE, &g_tray);
        g_tray_present = 0;
    }
    if (g_icon_active) { DestroyIcon(g_icon_active); g_icon_active = NULL; }
    if (g_icon_paused) { DestroyIcon(g_icon_paused); g_icon_paused = NULL; }
    g_tray_icon_mode = -1;
    g_tray_tip[0] = '\0';
}

static void BuildTrayTip(char *out, DWORD cap) {
    StrBuf sb;
    const char *mode_s;
    BufInit(&sb, out, cap);
    BufStr(&sb, "Trackpad: ");
    BufStr(&sb, g_ptr_presets[g_cfg.ptr_speed].key);
    BufStr(&sb, " | Scr ");
    if (!g_cfg.scroll_enabled) {
        mode_s = "off";
    } else if (g_native_wheel_last) {
        mode_s = "native";
    } else if (!g_header_ok_last) {
        mode_s = (g_read_status_last == TP_READ_DEVICE_UNAVAILABLE) ? "no-drv" : "bad-tp";
    } else if ((g_flags & G9TP_ENABLE) == 0u) {
        mode_s = "fw-off";
    } else {
        mode_s = (g_cfg.scroll_dir == DIR_CLASSIC) ? "cls" : "nat";
    }
    BufStr(&sb, g_scroll_presets[g_cfg.scroll_speed].key);
    BufCh(&sb, ' ');
    BufCh(&sb, '(');
    BufStr(&sb, mode_s);
    BufCh(&sb, ')');
}

static void UpdateTray(int force) {
    char tip[64];
    int paused_icon;
    HICON hi;
    DWORD now;

    if (!g_hwnd) return;
    if (!FindWindowA("Shell_TrayWnd", NULL)) return;

    now = GetTickCount();
    if (!force && !g_tray_present && g_last_tray_try != 0u &&
        (DWORD)(now - g_last_tray_try) < (DWORD)TRAY_RETRY_MS) {
        return;
    }

    if (!g_icon_active) g_icon_active = MakeTrackpadIcon(0);
    if (!g_icon_paused) g_icon_paused = MakeTrackpadIcon(1);
    paused_icon = (!g_cfg.scroll_enabled) ? 1 : 0;
    hi = paused_icon ? g_icon_paused : g_icon_active;
    if (!hi) return;

    BuildTrayTip(tip, (DWORD)sizeof(tip));
    if (!force && g_tray_present && g_tray_icon_mode == paused_icon &&
        StrEqIgnoreCaseA(g_tray_tip, tip)) {
        return;
    }

    g_last_tray_try = now;
    ZeroBytes(&g_tray, (DWORD)sizeof(g_tray));
    g_tray.cbSize = NID_V1_SIZE;
    g_tray.hWnd = g_hwnd;
    g_tray.uID = 1u;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAY_ICON;
    g_tray.hIcon = hi;
    CopyStrSafe(g_tray.szTip, 64u, tip);

    if (g_tray_present) {
        if (!Shell_NotifyIconA(NIM_MODIFY, &g_tray)) {
            g_tray_present = Shell_NotifyIconA(NIM_ADD, &g_tray) ? 1 : 0;
        }
    } else {
        g_tray_present = Shell_NotifyIconA(NIM_ADD, &g_tray) ? 1 : 0;
    }

    if (g_tray_present) {
        g_tray_icon_mode = paused_icon;
        CopyStrSafe(g_tray_tip, (DWORD)sizeof(g_tray_tip), tip);
    }
}

/* ------------------------------------------------------------------------- */
/* Optional global keyboard shortcuts (Ctrl+Alt chords)                      */
/* ------------------------------------------------------------------------- */

static void UnregisterAppHotkeys(void) {
    int id;
    if (!g_hwnd || !g_hotkeys_registered) return;
    for (id = 1; id <= HK_TOTAL; id++) {
        (void)UnregisterHotKey(g_hwnd, id);
    }
    g_hotkeys_registered = 0;
    g_hotkeys_ok = 0;
}

static void SyncAppHotkeys(void) {
    static const struct { int id; UINT vk; } k_map[HK_TOTAL] = {
        { HK_TOGGLE_UI,   (UINT)'T' },
        { HK_PTR_SLOWER,  (UINT)VK_OEM_MINUS },
        { HK_PTR_FASTER,  (UINT)VK_OEM_PLUS },
        { HK_SCRL_FASTER, (UINT)VK_UP },
        { HK_SCRL_SLOWER, (UINT)VK_DOWN },
        { HK_TOGGLE_DIR,  (UINT)'D' },
        { HK_RESET,       (UINT)'0' }
    };
    int i;

    if (!g_hwnd) return;
    if (!g_cfg.hotkeys_enabled) {
        UnregisterAppHotkeys();
        return;
    }
    if (g_hotkeys_registered) return;

    g_hotkeys_ok = 0;
    for (i = 0; i < HK_TOTAL; i++) {
        if (RegisterHotKey(g_hwnd, k_map[i].id, MOD_CONTROL | MOD_ALT, k_map[i].vk)) {
            g_hotkeys_ok++;
        }
    }
    g_hotkeys_registered = 1;
}

/* ------------------------------------------------------------------------- */
/* Centralized option mutation                                               */
/* ------------------------------------------------------------------------- */

static void ApplyAllConfigLive(int persist) {
    DisarmScroll();
    ApplyPointerAndWheelOptions();
    SyncAppHotkeys();
    if (persist) {
        (void)SaveConfig(&g_cfg);
    }
    UpdateTray(1);
    SyncUiControls();
    UpdateUiStatusText();
    PollScroll();
}

static void ResetToDefaults(int persist) {
    SetDefaultConfig(&g_cfg);
    ApplyAllConfigLive(persist);
}

/* ------------------------------------------------------------------------- */
/* Native NT 5.0 Settings Window (keyboard navigable, VGA/SVGA legible)      */
/* ------------------------------------------------------------------------- */

static void UpdateUiStatusText(void) {
    char buf[384];
    StrBuf sb;
    int m[3] = { 0, 0, 0 };
    int has_m;
    UINT sp = 0u, wl = 0u;
    int has_sp = 0, has_wl = 0;
    HWND ctl;

    if (!g_ui_hwnd) return;
    ctl = GetDlgItem(g_ui_hwnd, IDC_STATUS_TXT);
    if (!ctl) return;

    has_m = SystemParametersInfoA(SPI_GETMOUSE, 0u, m, 0u) ? 1 : 0;
    if (SystemParametersInfoA(SPI_GETMOUSESPEED, 0u, &sp, 0u) && sp >= 1u && sp <= 20u) {
        has_sp = 1;
    }
    if (SystemParametersInfoA(SPI_GETWHEELSCROLLLINES, 0u, &wl, 0u) &&
        (wl <= 100u || wl == WHEEL_PAGESCROLL)) {
        has_wl = 1;
    }

    BufInit(&sb, buf, (DWORD)sizeof(buf));
    BufStr(&sb, "OS: ");
    BufStr(&sb, g_os_edition);
    BufStr(&sb, " SP");
    BufU32(&sb, g_os_sp_major);
    BufStr(&sb, " | Scroll: ");
    if (g_native_wheel_last) {
        BufStr(&sb, "Native wheel (fallback suppressed)");
    } else if (!g_header_ok_last) {
        BufStr(&sb, "Bridge/");
        BufStr(&sb, TpReadStatusName(g_read_status_last));
    } else if (!g_cfg.scroll_enabled) {
        BufStr(&sb, "Paused by user");
    } else if ((g_flags & G9TP_ENABLE) == 0u) {
        BufStr(&sb, "Disabled by firmware");
    } else {
        BufStr(&sb, "G9TP fallback active (40 ms)");
    }
    BufStr(&sb, "\r\nMouse SPI: ");
    if (has_m) {
        BufStr(&sb, "t1="); BufI32(&sb, m[0]);
        BufStr(&sb, " t2="); BufI32(&sb, m[1]);
        BufStr(&sb, " acc="); BufI32(&sb, m[2]);
    } else {
        BufStr(&sb, "n/a");
    }
    if (has_sp) {
        BufStr(&sb, " spd="); BufU32(&sb, sp);
    }
    if (has_wl) {
        BufStr(&sb, " | Wheel: ");
        if (wl == WHEEL_PAGESCROLL) BufStr(&sb, "Page");
        else BufU32(&sb, wl);
    }
    BufStr(&sb, "\r\nKeys: ");
    if (!g_cfg.hotkeys_enabled) {
        BufStr(&sb, "Off");
    } else {
        BufStr(&sb, "Ctrl+Alt+T UI | -/= Ptr | Up/Dn Scr | D Dir | 0 Rst (");
        BufI32(&sb, g_hotkeys_ok);
        BufCh(&sb, '/');
        BufI32(&sb, HK_TOTAL);
        BufCh(&sb, ')');
    }
    SetWindowTextA(ctl, sb.data);

    ctl = GetDlgItem(g_ui_hwnd, IDC_SAVE_TXT);
    if (ctl) {
        BufInit(&sb, buf, (DWORD)sizeof(buf));
        if (g_save_failed) {
            BufStr(&sb, "Warning: could not save GXPINPUT.INI (read-only path)");
        } else {
            BufStr(&sb, "Config scope: ");
            BufStr(&sb, g_ini_scope);
            BufStr(&sb, FileExistsA(g_ini_active) ? " (GXPINPUT.INI saved)" : " (defaults, unsaved)");
        }
        SetWindowTextA(ctl, sb.data);
    }
}

static void UpdateUiFallbackEnable(void) {
    BOOL en;
    HWND ctl;
    if (!g_ui_hwnd) return;
    en = (g_header_ok_last && !g_native_wheel_last) ? TRUE : FALSE;
    ctl = GetDlgItem(g_ui_hwnd, IDC_DIR_CHK);
    if (ctl) EnableWindow(ctl, en);
    ctl = GetDlgItem(g_ui_hwnd, IDC_EN_CHK);
    if (ctl) EnableWindow(ctl, en);
}

static void SyncUiControls(void) {
    HWND ctl;
    if (!g_ui_hwnd) return;
    g_ui_syncing = 1;

    ctl = GetDlgItem(g_ui_hwnd, IDC_PTR_COMBO);
    if (ctl) (void)SendMessageA(ctl, CB_SETCURSEL, (WPARAM)g_cfg.ptr_speed, 0);

    ctl = GetDlgItem(g_ui_hwnd, IDC_SCRL_COMBO);
    if (ctl) (void)SendMessageA(ctl, CB_SETCURSEL, (WPARAM)g_cfg.scroll_speed, 0);

    ctl = GetDlgItem(g_ui_hwnd, IDC_DIR_CHK);
    if (ctl) {
        (void)SendMessageA(ctl, BM_SETCHECK,
                           (WPARAM)(g_cfg.scroll_dir == DIR_NATURAL ? BST_CHECKED : BST_UNCHECKED), 0);
    }

    ctl = GetDlgItem(g_ui_hwnd, IDC_EN_CHK);
    if (ctl) {
        (void)SendMessageA(ctl, BM_SETCHECK,
                           (WPARAM)(g_cfg.scroll_enabled ? BST_CHECKED : BST_UNCHECKED), 0);
    }

    ctl = GetDlgItem(g_ui_hwnd, IDC_HK_CHK);
    if (ctl) {
        (void)SendMessageA(ctl, BM_SETCHECK,
                           (WPARAM)(g_cfg.hotkeys_enabled ? BST_CHECKED : BST_UNCHECKED), 0);
    }

    UpdateUiFallbackEnable();
    g_ui_syncing = 0;
}

static HWND MakeCtl(HWND parent, HINSTANCE hi, HFONT fnt, const char *cls,
                    const char *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND hw = CreateWindowExA(0u, cls, text, WS_CHILD | WS_VISIBLE | style,
                              x, y, w, h, parent, (HMENU)(UINT_PTR)(unsigned int)id, hi, NULL);
    if (hw && fnt) {
        (void)SendMessageA(hw, WM_SETFONT, (WPARAM)fnt, 0);
    }
    return hw;
}

static LRESULT CALLBACK UiWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CREATE) {
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fnt = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HWND cb;
        int i;
        if (!fnt) fnt = (HFONT)GetStockObject(SYSTEM_FONT);

        g_ui_hwnd = hw;
        (void)MakeCtl(hw, hi, fnt, "STATIC", "", SS_LEFT, 12, 10, 388, 58, IDC_STATUS_TXT);

        (void)MakeCtl(hw, hi, fnt, "STATIC", "&Pointer speed:", SS_LEFT, 12, 78, 122, 18, 0);
        cb = MakeCtl(hw, hi, fnt, "COMBOBOX", "",
                     CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 140, 74, 260, 140, IDC_PTR_COMBO);
        for (i = 0; cb && i < PTR_COUNT; i++) {
            (void)SendMessageA(cb, CB_ADDSTRING, 0u, (LPARAM)g_ptr_presets[i].label);
        }

        (void)MakeCtl(hw, hi, fnt, "STATIC", "&Scroll speed:", SS_LEFT, 12, 110, 122, 18, 0);
        cb = MakeCtl(hw, hi, fnt, "COMBOBOX", "",
                     CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 140, 106, 260, 140, IDC_SCRL_COMBO);
        for (i = 0; cb && i < SCROLL_COUNT; i++) {
            (void)SendMessageA(cb, CB_ADDSTRING, 0u, (LPARAM)g_scroll_presets[i].label);
        }

        (void)MakeCtl(hw, hi, fnt, "BUTTON", "&Natural scroll direction (G9TP fallback mode)",
                      BS_AUTOCHECKBOX | WS_TABSTOP, 12, 142, 388, 20, IDC_DIR_CHK);
        (void)MakeCtl(hw, hi, fnt, "BUTTON", "&Enable two-finger fallback scrolling",
                      BS_AUTOCHECKBOX | WS_TABSTOP, 12, 168, 388, 20, IDC_EN_CHK);
        (void)MakeCtl(hw, hi, fnt, "BUTTON", "&Global keyboard shortcuts (Ctrl+Alt+...)",
                      BS_AUTOCHECKBOX | WS_TABSTOP, 12, 194, 388, 20, IDC_HK_CHK);

        (void)MakeCtl(hw, hi, fnt, "STATIC", "", SS_LEFT, 12, 226, 388, 20, IDC_SAVE_TXT);

        (void)MakeCtl(hw, hi, fnt, "BUTTON", "&Reset Defaults",
                      BS_PUSHBUTTON | WS_TABSTOP, 12, 258, 120, 26, IDC_RESET_BTN);
        (void)MakeCtl(hw, hi, fnt, "BUTTON", "&Close",
                      BS_DEFPUSHBUTTON | WS_TABSTOP, 310, 258, 90, 26, IDC_CLOSE_BTN);

        SyncUiControls();
        UpdateUiStatusText();
        (void)SetTimer(hw, UI_TIMER_ID, UI_POLL_MS, NULL);
        return 0;
    }

    if (msg == WM_TIMER && wp == UI_TIMER_ID) {
        UpdateUiFallbackEnable();
        UpdateUiStatusText();
        return 0;
    }

    if (msg == WM_COMMAND && !g_ui_syncing) {
        WORD id = LOWORD(wp);
        WORD code = HIWORD(wp);

        if (id == IDC_PTR_COMBO && code == CBN_SELCHANGE) {
            LRESULT sel = SendMessageA((HWND)lp, CB_GETCURSEL, 0u, 0);
            if (sel >= 0 && sel < PTR_COUNT && (int)sel != g_cfg.ptr_speed) {
                g_cfg.ptr_speed = (int)sel;
                ApplyAllConfigLive(1);
            }
            return 0;
        }
        if (id == IDC_SCRL_COMBO && code == CBN_SELCHANGE) {
            LRESULT sel = SendMessageA((HWND)lp, CB_GETCURSEL, 0u, 0);
            if (sel >= 0 && sel < SCROLL_COUNT && (int)sel != g_cfg.scroll_speed) {
                g_cfg.scroll_speed = (int)sel;
                ApplyAllConfigLive(1);
            }
            return 0;
        }
        if (id == IDC_DIR_CHK && code == BN_CLICKED) {
            LRESULT chk = SendMessageA((HWND)lp, BM_GETCHECK, 0u, 0);
            g_cfg.scroll_dir = (chk == BST_CHECKED) ? DIR_NATURAL : DIR_CLASSIC;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (id == IDC_EN_CHK && code == BN_CLICKED) {
            LRESULT chk = SendMessageA((HWND)lp, BM_GETCHECK, 0u, 0);
            g_cfg.scroll_enabled = (chk == BST_CHECKED) ? 1 : 0;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (id == IDC_HK_CHK && code == BN_CLICKED) {
            LRESULT chk = SendMessageA((HWND)lp, BM_GETCHECK, 0u, 0);
            g_cfg.hotkeys_enabled = (chk == BST_CHECKED) ? 1 : 0;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (id == IDC_RESET_BTN && code == BN_CLICKED) {
            ResetToDefaults(1);
            return 0;
        }
        if ((id == IDC_CLOSE_BTN || id == IDOK) && code == BN_CLICKED) {
            DestroyWindow(hw);
            return 0;
        }
    }

    if (msg == WM_CLOSE) {
        DestroyWindow(hw);
        return 0;
    }

    if (msg == WM_DESTROY) {
        KillTimer(hw, UI_TIMER_ID);
        if (g_ui_hwnd == hw) g_ui_hwnd = NULL;
        return 0;
    }

    return DefWindowProcA(hw, msg, wp, lp);
}

static void ShowSettingsWindow(void) {
    HINSTANCE hi;
    RECT wr;
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    int ww, wh, sw, sh, px, py;

    if (g_ui_hwnd) {
        ShowWindow(g_ui_hwnd, IsIconic(g_ui_hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(g_ui_hwnd);
        SyncUiControls();
        UpdateUiStatusText();
        return;
    }

    hi = GetModuleHandleA(NULL);
    wr.left = 0; wr.top = 0; wr.right = 412; wr.bottom = 296;
    AdjustWindowRectEx(&wr, st, FALSE, 0u);
    ww = wr.right - wr.left;
    wh = wr.bottom - wr.top;
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    px = (sw > ww) ? ((sw - ww) / 2) : 0;
    py = (sh > wh) ? ((sh - wh) / 2) : 0;

    g_ui_hwnd = CreateWindowExA(0u, g_ui_class, "GlassXP Trackpad Settings", st,
                                px, py, ww, wh, NULL, NULL, hi, NULL);
    if (g_ui_hwnd) {
        HWND focus_ctl = GetDlgItem(g_ui_hwnd, IDC_PTR_COMBO);
        ShowWindow(g_ui_hwnd, SW_SHOWNORMAL);
        UpdateWindow(g_ui_hwnd);
        SetForegroundWindow(g_ui_hwnd);
        if (focus_ctl) SetFocus(focus_ctl);
    }
}

static void ShowTrayMenu(void) {
    HMENU menu, ptr_sub, scrl_sub;
    POINT pt;
    int i, choice;
    UINT fl;

    menu = CreatePopupMenu();
    ptr_sub = CreatePopupMenu();
    scrl_sub = CreatePopupMenu();
    if (!menu || !ptr_sub || !scrl_sub) {
        if (menu) DestroyMenu(menu);
        if (ptr_sub) DestroyMenu(ptr_sub);
        if (scrl_sub) DestroyMenu(scrl_sub);
        return;
    }

    for (i = 0; i < PTR_COUNT; i++) {
        fl = MF_STRING | ((g_cfg.ptr_speed == i) ? MF_CHECKED : 0u);
        AppendMenuA(ptr_sub, fl, (UINT_PTR)(IDM_PTR_BASE + i), g_ptr_presets[i].label);
    }
    for (i = 0; i < SCROLL_COUNT; i++) {
        fl = MF_STRING | ((g_cfg.scroll_speed == i) ? MF_CHECKED : 0u);
        AppendMenuA(scrl_sub, fl, (UINT_PTR)(IDM_SCRL_BASE + i), g_scroll_presets[i].label);
    }

    AppendMenuA(menu, MF_STRING, IDM_OPEN_UI, "&Settings...");
    AppendMenuA(menu, MF_SEPARATOR, 0u, NULL);
    AppendMenuA(menu, MF_POPUP, (UINT_PTR)ptr_sub, "&Pointer Speed");
    AppendMenuA(menu, MF_POPUP, (UINT_PTR)scrl_sub, "&Scroll Speed");
    AppendMenuA(menu, MF_STRING | ((g_cfg.scroll_dir == DIR_NATURAL) ? MF_CHECKED : 0u) |
                      ((!g_header_ok_last || g_native_wheel_last) ? MF_GRAYED : 0u),
                IDM_TOGGLE_DIR, "&Natural Scroll (Fallback)");
    AppendMenuA(menu, MF_STRING | (g_cfg.scroll_enabled ? MF_CHECKED : 0u) |
                      ((!g_header_ok_last || g_native_wheel_last) ? MF_GRAYED : 0u),
                IDM_TOGGLE_ENABLE, "&Enable Fallback Scroll");
    AppendMenuA(menu, MF_STRING | (g_cfg.hotkeys_enabled ? MF_CHECKED : 0u),
                IDM_TOGGLE_HOTKEYS, "Global &Shortcuts (Ctrl+Alt)");
    AppendMenuA(menu, MF_SEPARATOR, 0u, NULL);
    AppendMenuA(menu, MF_STRING, IDM_RESET, "&Reset to Defaults");
    AppendMenuA(menu, MF_STRING, IDM_EXIT, "E&xit Trackpad Helper");

    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    choice = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                 pt.x, pt.y, 0, g_hwnd, NULL);
    DestroyMenu(menu);
    PostMessageA(g_hwnd, WM_NULL, 0u, 0);

    if (choice == IDM_OPEN_UI) {
        ShowSettingsWindow();
    } else if (choice >= IDM_PTR_BASE && choice < IDM_PTR_BASE + PTR_COUNT) {
        g_cfg.ptr_speed = choice - IDM_PTR_BASE;
        ApplyAllConfigLive(1);
    } else if (choice >= IDM_SCRL_BASE && choice < IDM_SCRL_BASE + SCROLL_COUNT) {
        g_cfg.scroll_speed = choice - IDM_SCRL_BASE;
        ApplyAllConfigLive(1);
    } else if (choice == IDM_TOGGLE_DIR) {
        g_cfg.scroll_dir = (g_cfg.scroll_dir == DIR_NATURAL) ? DIR_CLASSIC : DIR_NATURAL;
        ApplyAllConfigLive(1);
    } else if (choice == IDM_TOGGLE_ENABLE) {
        g_cfg.scroll_enabled = !g_cfg.scroll_enabled;
        ApplyAllConfigLive(1);
    } else if (choice == IDM_TOGGLE_HOTKEYS) {
        g_cfg.hotkeys_enabled = !g_cfg.hotkeys_enabled;
        ApplyAllConfigLive(1);
    } else if (choice == IDM_RESET) {
        ResetToDefaults(1);
    } else if (choice == IDM_EXIT) {
        if (g_ui_hwnd) DestroyWindow(g_ui_hwnd);
        DestroyWindow(g_hwnd);
    }
}

/* ------------------------------------------------------------------------- */
/* Diagnostic CLI output transport (file, redirected stdout, XP AttachConsole)*/
/* ------------------------------------------------------------------------- */

typedef struct {
    HANDLE handle;
    int    owns_handle;
    int    attached_console;
    int    use_msgbox;
} CliOut;

typedef BOOL (WINAPI *AttachConsoleFn)(DWORD);

static int IsUsableStdHandle(HANDLE h) {
    if (h == NULL || h == INVALID_HANDLE_VALUE) return 0;
    return GetFileType(h) != FILE_TYPE_UNKNOWN;
}

static int TryAttachParentConsole(void) {
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    union {
        FARPROC raw;
        AttachConsoleFn fn;
    } proc;
    if (!k32) return 0;
    proc.raw = GetProcAddress(k32, "AttachConsole");
    if (!proc.raw) return 0;
    return proc.fn(ATTACH_PARENT_PROCESS) ? 1 : 0;
}

static int CliOutOpen(CliOut *co, const char *file_path, int allow_msgbox) {
    HANDLE h;
    ZeroBytes(co, (DWORD)sizeof(*co));
    co->handle = INVALID_HANDLE_VALUE;

    if (file_path && file_path[0] != '\0') {
        h = CreateFileA(file_path, GENERIC_WRITE, 0u, NULL,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) return 0;
        co->handle = h;
        co->owns_handle = 1;
        return 1;
    }

    h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (IsUsableStdHandle(h)) {
        co->handle = h;
        return 1;
    }

    if (TryAttachParentConsole()) {
        h = GetStdHandle(STD_OUTPUT_HANDLE);
        if (IsUsableStdHandle(h)) {
            co->handle = h;
            co->attached_console = 1;
            return 1;
        }
        FreeConsole();
    }

    if (allow_msgbox) {
        co->use_msgbox = 1;
        return 1;
    }
    return 0;
}

static int CliOutWriteAll(CliOut *co, const char *data, DWORD len) {
    DWORD written = 0u;
    if (co->use_msgbox) {
        (void)MessageBoxA(NULL, data, "GlassXP Trackpad Helper", MB_OK | MB_ICONINFORMATION);
        return 1;
    }
    if (co->handle == INVALID_HANDLE_VALUE || co->handle == NULL) return 0;
    if (len == 0u) return 1;
    return WriteFile(co->handle, data, len, &written, NULL) && written == len;
}

static void CliOutClose(CliOut *co) {
    if (co->owns_handle && co->handle != INVALID_HANDLE_VALUE && co->handle != NULL) {
        CloseHandle(co->handle);
    }
    if (co->attached_console) {
        FreeConsole();
    }
    co->handle = INVALID_HANDLE_VALUE;
    co->owns_handle = 0;
    co->attached_console = 0;
    co->use_msgbox = 0;
}

/* ------------------------------------------------------------------------- */
/* Non-interactive /probe, /status, and /sample diagnostic CLI               */
/* ------------------------------------------------------------------------- */

static int RunDiagnosticReport(const CliArgs *cli, int is_probe) {
    StrBuf sb;
    TrackpadConfig cfg;
    NtInputStackInfo nt;
    G9tpSample tp;
    BridgeInfo binfo;
    CliOut co;
    int m[3] = { 0, 0, 0 };
    int has_m = 0, has_sp = 0, has_wl = 0;
    UINT sp = 0u, wl = 0u;
    int dev_open = 0;
    DWORD open_err = 0u;
    int sm_wheel = 0, msh_wheel = 0, native_wheel = 0;
    int kbd_type = 0, kbd_sub = 0, kbd_fn = 0;
    int mouse_present = 0, mouse_buttons = 0, mouse_swap = 0;
    int safe_mode = 0;
    int hdr_ok = 0;
    int diag_pass = 0;
    const char *scroll_mode;
    const char *dbl_guard;
    const char *reason;
    HWND running = FindWindowA(g_app, NULL);
    int write_ok;

    LoadConfig(&cfg);
    ProbeNtInputStack(&nt);

    safe_mode = GetSystemMetrics(SM_CLEANBOOT);
    kbd_type = GetKeyboardType(0);
    kbd_sub = GetKeyboardType(1);
    kbd_fn = GetKeyboardType(2);
    mouse_present = GetSystemMetrics(SM_MOUSEPRESENT) ? 1 : 0;
    mouse_buttons = GetSystemMetrics(SM_CMOUSEBUTTONS);
    mouse_swap = GetSystemMetrics(SM_SWAPBUTTON) ? 1 : 0;
    sm_wheel = GetSystemMetrics(SM_MOUSEWHEELPRESENT) ? 1 : 0;
    msh_wheel = HasIntelliPointWheel();
    native_wheel = (sm_wheel || msh_wheel) ? 1 : 0;

    if (g_os_supported) {
        has_m = SystemParametersInfoA(SPI_GETMOUSE, 0u, m, 0u) ? 1 : 0;
        if (SystemParametersInfoA(SPI_GETMOUSESPEED, 0u, &sp, 0u) && sp >= 1u && sp <= 20u) {
            has_sp = 1;
        }
        if (SystemParametersInfoA(SPI_GETWHEELSCROLLLINES, 0u, &wl, 0u) &&
            (wl <= 100u || wl == WHEEL_PAGESCROLL)) {
            has_wl = 1;
        }
    }

    hdr_ok = ProbeTrackpadOnce(&tp, &binfo, &dev_open, &open_err);

    if (!g_os_supported) {
        scroll_mode = "UNSUPPORTED_OS";
        dbl_guard = "INACTIVE";
    } else if (native_wheel) {
        scroll_mode = "NATIVE_SUPPRESSED";
        dbl_guard = "NATIVE_WHEEL_ACTIVE";
    } else if (!dev_open) {
        scroll_mode = "BRIDGE_UNAVAILABLE";
        dbl_guard = "INACTIVE";
    } else if (!hdr_ok) {
        scroll_mode = "G9TP_INVALID";
        dbl_guard = "INACTIVE";
    } else if (!cfg.scroll_enabled) {
        scroll_mode = "PAUSED";
        dbl_guard = "INACTIVE";
    } else if ((tp.flags & G9TP_ENABLE) == 0u) {
        scroll_mode = "FW_DISABLED";
        dbl_guard = "FW_FALLBACK_CLEARED";
    } else {
        scroll_mode = "FALLBACK_ACTIVE";
        dbl_guard = "FALLBACK_ONLY_SAFE";
    }

    if (!g_os_supported) {
        diag_pass = 0;
        reason = "UNSUPPORTED_OS";
    } else if (kbd_type <= 0 || !mouse_present || mouse_buttons < 1) {
        diag_pass = 0;
        reason = "INPUT_CAP_MISSING";
    } else if (native_wheel) {
        diag_pass = 1;
        reason = "NATIVE_WHEEL_OK";
    } else if (hdr_ok) {
        diag_pass = 1;
        reason = ((tp.flags & G9TP_ENABLE) != 0u) ? "G9TP_FALLBACK_READY" : "G9TP_VALID_FW_OFF";
    } else {
        diag_pass = 0;
        reason = TpReadStatusName(tp.status);
    }

    BufInit(&sb, g_status_buf, (DWORD)sizeof(g_status_buf));
    BufKVStr(&sb, "GXPINPUT_DIAGNOSTIC", "1");
    BufKVStr(&sb, "MODE", is_probe ? "PROBE" : "STATUS");
    BufKVStr(&sb, "DIAG_RESULT", diag_pass ? "PASS" : "FAIL");
    BufKVStr(&sb, "DIAG_REASON", reason);

    BufKVStr(&sb, "OS_EDITION", g_os_edition);
    BufKVStr(&sb, "OS_PRODUCT", g_os_product);
    BufKVU32(&sb, "OS_PLATFORM", g_os_platform);
    BufKVU32(&sb, "OS_MAJOR", g_os_major);
    BufKVU32(&sb, "OS_MINOR", g_os_minor);
    BufKVU32(&sb, "OS_BUILD", g_os_build);
    BufKVU32(&sb, "OS_SP_MAJOR", g_os_sp_major);
    BufKVU32(&sb, "OS_SP_MINOR", g_os_sp_minor);
    BufKVI32(&sb, "OS_SUPPORTED", g_os_supported);
    BufKVI32(&sb, "SAFE_MODE", safe_mode);

    BufKVI32(&sb, "KBD_TYPE", kbd_type);
    BufKVI32(&sb, "KBD_SUBTYPE", kbd_sub);
    BufKVI32(&sb, "KBD_FNKEYS", kbd_fn);
    BufKVI32(&sb, "MOUSE_PRESENT", mouse_present);
    BufKVI32(&sb, "MOUSE_BUTTONS", mouse_buttons);
    BufKVI32(&sb, "MOUSE_SWAP", mouse_swap);
    BufKVI32(&sb, "SM_MOUSEWHEELPRESENT", sm_wheel);
    BufKVI32(&sb, "INTELLIPOINT_WHEEL", msh_wheel);
    BufKVI32(&sb, "NATIVE_WHEEL", native_wheel);

    BufKVI32(&sb, "NT_I8042_START", nt.i8042_start);
    BufKVI32(&sb, "NT_I8042_WHEEL_DETECT", nt.i8042_wheel_detect);
    BufKVI32(&sb, "NT_I8042_ACTIVE_COUNT", nt.i8042_active_count);
    BufKVI32(&sb, "NT_KBDCLASS_ACTIVE_COUNT", nt.kbdclass_active_count);
    BufKVI32(&sb, "NT_MOUCLASS_ACTIVE_COUNT", nt.mouclass_active_count);
    BufKVI32(&sb, "NT_MOUHID_ACTIVE_COUNT", nt.mouhid_active_count);
    BufKVStr(&sb, "NT_PNP_KBD_BUS", nt.pnp_kbd_bus);
    BufKVStr(&sb, "NT_PNP_MOUSE_BUS", nt.pnp_mouse_bus);

    BufKVI32(&sb, "GXP_DEVICE_OPEN", dev_open);
    BufKVU32(&sb, "GXP_OPEN_ERROR", open_err);
    BufKVI32(&sb, "GXP_IOCTL_OK", (dev_open && tp.status != TP_READ_IOCTL_FAILED) ? 1 : 0);
    BufKVU32(&sb, "GXP_IOCTL_ERROR", tp.win32_err);
    BufKVU32(&sb, "GXP_IOCTL_BYTES", tp.bytes_returned);
    BufKVStr(&sb, "G9TP_STATUS", TpReadStatusName(tp.status));
    BufKVI32(&sb, "G9TP_VALID", hdr_ok);
    BufKVU32(&sb, "G9TP_VERSION", (DWORD)tp.version);
    BufKVU32(&sb, "G9TP_SIZE", (DWORD)tp.size);
    BufKVU32(&sb, "G9TP_FLAGS", (DWORD)tp.flags);
    BufKVI32(&sb, "G9TP_FALLBACK_BIT", (hdr_ok && (tp.flags & G9TP_ENABLE) != 0u) ? 1 : 0);
    BufKVU32(&sb, "G9TP_COUNTER", tp.counter);

    BufKVI32(&sb, "GXP_INFO_OK", binfo.ok);
    BufKVU32(&sb, "GXP_INFO_VERSION", binfo.version);
    BufKVHex32(&sb, "GXP_INFO_CAPS", binfo.caps);
    BufKVI32(&sb, "GXP_INFO_CAP_TRACKPAD", binfo.cap_trackpad);

    BufKVI32(&sb, "HELPER_RUNNING", running ? 1 : 0);
    BufKVStr(&sb, "SCROLL_MODE", scroll_mode);
    BufKVStr(&sb, "DOUBLE_SCROLL_GUARD", dbl_guard);

    BufKVI32(&sb, "INI_EXISTS", FileExistsA(g_ini_active) ? 1 : 0);
    BufKVStr(&sb, "INI_SCOPE", g_ini_scope);
    BufKVStr(&sb, "CFG_POINTER_SPEED", g_ptr_presets[cfg.ptr_speed].key);
    BufKVStr(&sb, "CFG_SCROLL_SPEED", g_scroll_presets[cfg.scroll_speed].key);
    BufKVStr(&sb, "CFG_SCROLL_DIR", cfg.scroll_dir == DIR_CLASSIC ? "classic" : "natural");
    BufKVI32(&sb, "CFG_SCROLL_ENABLED", cfg.scroll_enabled);
    BufKVI32(&sb, "CFG_HOTKEYS_ENABLED", cfg.hotkeys_enabled);

    BufKVI32(&sb, "SPI_MOUSE_OK", has_m);
    BufKVI32(&sb, "SPI_MOUSE_T1", has_m ? m[0] : -1);
    BufKVI32(&sb, "SPI_MOUSE_T2", has_m ? m[1] : -1);
    BufKVI32(&sb, "SPI_MOUSE_ACCEL", has_m ? m[2] : -1);
    BufKVI32(&sb, "SPI_MOUSESPEED", has_sp ? (int)sp : -1);
    if (has_wl && wl == WHEEL_PAGESCROLL) {
        BufKVStr(&sb, "SPI_WHEEL_LINES", "PAGE");
    } else {
        BufKVI32(&sb, "SPI_WHEEL_LINES", has_wl ? (int)wl : -1);
    }

    if (sb.overflow) return 2;
    if (!CliOutOpen(&co, cli->has_out_path ? cli->out_path : NULL, 1)) return 2;
    write_ok = CliOutWriteAll(&co, sb.data, sb.len);
    CliOutClose(&co);
    if (!write_ok) return 2;

    if (!g_os_supported) return 1;
    if (is_probe) return diag_pass ? 0 : 1;
    return 0;
}

static int RunSampleCli(const CliArgs *cli) {
    CliOut co;
    HANDLE h;
    DWORD open_err = 0u;
    DWORD i;
    DWORD ok_count = 0u, err_count = 0u, nonzero_deltas = 0u;
    DWORD prev_counter = 0u;
    int have_prev = 0;
    char line[256];
    StrBuf sb;
    StrBuf msg_sb;

    if (!CliOutOpen(&co, cli->has_out_path ? cli->out_path : NULL, 1)) {
        return 2;
    }

    BufInit(&msg_sb, g_status_buf, (DWORD)sizeof(g_status_buf));

    BufInit(&sb, line, (DWORD)sizeof(line));
    BufStr(&sb, "GXPINPUT_SAMPLE=1 OS=");
    BufStr(&sb, g_os_edition);
    BufStr(&sb, " COUNT=");
    BufU32(&sb, cli->sample_count);
    BufStr(&sb, " INTERVAL_MS=");
    BufU32(&sb, cli->sample_interval);
    BufStr(&sb, "\r\n");
    if (co.use_msgbox) {
        BufStr(&msg_sb, sb.data);
    } else if (!CliOutWriteAll(&co, sb.data, sb.len)) {
        CliOutClose(&co);
        return 2;
    }

    if (!g_os_supported) {
        BufInit(&sb, line, (DWORD)sizeof(line));
        BufStr(&sb, "RESULT=FAIL REASON=UNSUPPORTED_OS\r\n");
        if (co.use_msgbox) {
            BufStr(&msg_sb, sb.data);
            (void)CliOutWriteAll(&co, msg_sb.data, msg_sb.len);
        } else {
            (void)CliOutWriteAll(&co, sb.data, sb.len);
        }
        CliOutClose(&co);
        return 1;
    }

    h = OpenBridgeDevice(&open_err);
    if (h == INVALID_HANDLE_VALUE) {
        BufInit(&sb, line, (DWORD)sizeof(line));
        BufStr(&sb, "RESULT=FAIL REASON=DEVICE_UNAVAILABLE OPEN_ERROR=");
        BufU32(&sb, open_err);
        BufStr(&sb, "\r\n");
        if (co.use_msgbox) {
            BufStr(&msg_sb, sb.data);
            (void)CliOutWriteAll(&co, msg_sb.data, msg_sb.len);
        } else {
            (void)CliOutWriteAll(&co, sb.data, sb.len);
        }
        CliOutClose(&co);
        return 1;
    }

    for (i = 0u; i < cli->sample_count; i++) {
        G9tpSample sample;
        int valid = ReadTrackpadHandle(h, &sample);
        int native_wheel = HasNativeWheel();
        int delta = 0;

        if (valid) {
            ok_count++;
            if (have_prev) {
                DWORD udiff = sample.counter - prev_counter;
                if (udiff <= 0x7FFFFFFFu) {
                    delta = (int)udiff;
                } else {
                    DWORD mag = (DWORD)(0u - udiff);
                    delta = (mag > 0x7FFFFFFFu) ? INT_MIN : -(int)mag;
                }
                if (delta != 0) nonzero_deltas++;
            }
            prev_counter = sample.counter;
            have_prev = 1;
        } else {
            err_count++;
            have_prev = 0;
        }

        BufInit(&sb, line, (DWORD)sizeof(line));
        BufStr(&sb, "SAMPLE=");
        BufU32(&sb, i + 1u);
        BufStr(&sb, " STATUS=");
        BufStr(&sb, TpReadStatusName(sample.status));
        BufStr(&sb, " BYTES=");
        BufU32(&sb, sample.bytes_returned);
        BufStr(&sb, " FLAGS=");
        BufU32(&sb, (DWORD)sample.flags);
        BufStr(&sb, " COUNTER=");
        BufU32(&sb, sample.counter);
        BufStr(&sb, " DELTA=");
        BufI32(&sb, delta);
        BufStr(&sb, " NATIVE_WHEEL=");
        BufI32(&sb, native_wheel);
        BufStr(&sb, "\r\n");

        if (co.use_msgbox) {
            BufStr(&msg_sb, sb.data);
        } else if (!CliOutWriteAll(&co, sb.data, sb.len)) {
            CloseHandle(h);
            CliOutClose(&co);
            return 2;
        }

        if (i + 1u < cli->sample_count) {
            Sleep(cli->sample_interval);
        }
    }

    CloseHandle(h);

    BufInit(&sb, line, (DWORD)sizeof(line));
    BufStr(&sb, "SUMMARY OK=");
    BufU32(&sb, ok_count);
    BufStr(&sb, " ERR=");
    BufU32(&sb, err_count);
    BufStr(&sb, " NONZERO_DELTAS=");
    BufU32(&sb, nonzero_deltas);
    BufStr(&sb, " RESULT=");
    BufStr(&sb, (err_count == 0u && ok_count == cli->sample_count) ? "PASS" : "FAIL");
    BufStr(&sb, "\r\n");

    if (co.use_msgbox) {
        if (msg_sb.overflow) {
            /* Keep tail readable when showing dialog fallback on Win2k. */
            CopyStrSafe(g_status_buf + (STATUS_CAP - 64u), 64u,
                        "\r\n[Truncated - use /out:<file> or > file.txt]\r\n");
        } else {
            BufStr(&msg_sb, sb.data);
        }
        (void)CliOutWriteAll(&co, msg_sb.data, StrLenA(msg_sb.data));
    } else if (!CliOutWriteAll(&co, sb.data, sb.len)) {
        CliOutClose(&co);
        return 2;
    }

    CliOutClose(&co);
    return (err_count == 0u && ok_count == cli->sample_count) ? 0 : 1;
}

/* ------------------------------------------------------------------------- */
/* Bounded, privacy-safe Win32 input observation (/observe[:<seconds>])      */
/* Reports only booleans for motion, secondary click, wheel/gesture, and Tab */
/* Never logs keys, keycodes, coordinates, deltas, paths, or pops up dialogs */
/* ------------------------------------------------------------------------- */

typedef struct {
    HANDLE h_dev;
    int    g9tp_avail;
    int    have_base;
    WORD   base_flags;
    DWORD  base_counter;
    DWORD  last_poll_tick;
    DWORD  last_reopen_tick;
} ObserveG9tpState;

static int ObserveAllSeen(void) {
    return g_obs.motion && g_obs.secondary_click && g_obs.wheel_gesture && g_obs.tab;
}

static LRESULT CALLBACK ObserveMouseHookProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && lp != 0) {
        const MSLLHOOKSTRUCT *ms = (const MSLLHOOKSTRUCT *)lp;
        if (wp == WM_MOUSEMOVE) {
            if (!g_obs.have_start_pt) {
                g_obs.start_pt = ms->pt;
                g_obs.have_start_pt = 1;
            } else if (ms->pt.x != g_obs.start_pt.x || ms->pt.y != g_obs.start_pt.y) {
                g_obs.motion = 1;
            }
        } else if ((!g_obs.swap_buttons && wp == WM_RBUTTONDOWN) ||
                   (g_obs.swap_buttons && wp == WM_LBUTTONDOWN)) {
            g_obs.secondary_click = 1;
        } else if (wp == WM_MOUSEWHEEL) {
            if (HIWORD(ms->mouseData) != 0u) {
                g_obs.wheel_gesture = 1;
            }
        }
    }
    return CallNextHookEx(g_obs.hook, code, wp, lp);
}

static void ObserveCheckAsyncKey(int vk, int *was_down, int *latched) {
    unsigned short st = (unsigned short)GetAsyncKeyState(vk);
    int down = ((st & 0x8000u) != 0u) ? 1 : 0;
    int pressed = ((st & 0x0001u) != 0u) ? 1 : 0;
    if ((!*was_down && down) || pressed) {
        *latched = 1;
    }
    *was_down = down;
}

static void ObservePollG9tp(ObserveG9tpState *gs, int initial, DWORD now) {
    G9tpSample sample;
    int native_wheel;

    if (!initial && g_obs.wheel_gesture) return;
    native_wheel = HasNativeWheel();

    if (!initial && native_wheel) {
        gs->have_base = 0;
        return;
    }

    if (!initial && (DWORD)(now - gs->last_poll_tick) < (DWORD)POLL_MS) {
        return;
    }
    gs->last_poll_tick = now;

    if (gs->h_dev == INVALID_HANDLE_VALUE) {
        if (!initial && (DWORD)(now - gs->last_reopen_tick) < (DWORD)IDLE_POLL_MS) {
            return;
        }
        gs->last_reopen_tick = now;
        gs->h_dev = OpenBridgeDevice(NULL);
        if (gs->h_dev == INVALID_HANDLE_VALUE) {
            gs->have_base = 0;
            return;
        }
    }

    if (!ReadTrackpadHandle(gs->h_dev, &sample)) {
        if (sample.status == TP_READ_IOCTL_FAILED) {
            CloseHandle(gs->h_dev);
            gs->h_dev = INVALID_HANDLE_VALUE;
            gs->last_reopen_tick = now;
        }
        gs->have_base = 0;
        return;
    }

    gs->g9tp_avail = 1;

    if (native_wheel || (sample.flags & G9TP_ENABLE) == 0u) {
        gs->have_base = 0;
        return;
    }

    if (!gs->have_base || sample.flags != gs->base_flags) {
        gs->base_flags = sample.flags;
        gs->base_counter = sample.counter;
        gs->have_base = 1;
        return;
    }

    {
        DWORD udiff = sample.counter - gs->base_counter;
        DWORD raw_steps = (udiff <= 0x7FFFFFFFu) ? udiff : (DWORD)(0u - udiff);
        gs->base_counter = sample.counter;
        if (raw_steps > 0u && raw_steps <= (DWORD)MAX_PLAUSIBLE) {
            g_obs.wheel_gesture = 1;
        }
    }
}

static void ObservePollStep(ObserveG9tpState *gs, DWORD now) {
    if (!g_obs.motion) {
        POINT pt;
        if (GetCursorPos(&pt)) {
            if (!g_obs.have_start_pt) {
                g_obs.start_pt = pt;
                g_obs.have_start_pt = 1;
            } else if (pt.x != g_obs.start_pt.x || pt.y != g_obs.start_pt.y) {
                g_obs.motion = 1;
            }
        }
    }
    if (!g_obs.secondary_click) {
        ObserveCheckAsyncKey(g_obs.sec_vk, &g_obs.sec_was_down, &g_obs.secondary_click);
    }
    if (!g_obs.tab) {
        ObserveCheckAsyncKey(VK_TAB, &g_obs.tab_was_down, &g_obs.tab);
    }
    ObservePollG9tp(gs, 0, now);
}

static int RunObserveCli(const CliArgs *cli) {
    CliOut co;
    StrBuf sb;
    ObserveG9tpState gs;
    MSG msg;
    DWORD duration_ms = cli->observe_seconds * 1000u;
    DWORD start_tick = 0u;
    UINT_PTR timer_id = 0u;
    int hook_ok = 0;
    int g9tp_avail = 0;
    int motion = 0;
    int secondary_click = 0;
    int wheel_gesture = 0;
    int tab = 0;
    int all_seen = 0;
    int any_seen = 0;
    int timed_out = 0;
    int completed_early = 0;
    int native_wheel = 0;
    int write_ok = 0;
    const char *reason;

    /* Never pop up a blocking MessageBoxA; require stdout or /out:<file>. */
    if (!CliOutOpen(&co, cli->has_out_path ? cli->out_path : NULL, 0)) {
        return 2;
    }

    ZeroBytes(&g_obs, (DWORD)sizeof(g_obs));
    ZeroBytes(&gs, (DWORD)sizeof(gs));
    gs.h_dev = INVALID_HANDLE_VALUE;

    if (!g_os_supported) {
        BufInit(&sb, g_status_buf, (DWORD)sizeof(g_status_buf));
        BufKVStr(&sb, "GXPINPUT_OBSERVE", "1");
        BufKVStr(&sb, "MODE", "OBSERVE");
        BufKVStr(&sb, "OBSERVE_RESULT", "FAIL");
        BufKVStr(&sb, "OBSERVE_REASON", "UNSUPPORTED_OS");
        BufKVStr(&sb, "OS_EDITION", g_os_edition);
        BufKVU32(&sb, "OS_BUILD", g_os_build);
        BufKVU32(&sb, "OS_SP_MAJOR", g_os_sp_major);
        BufKVI32(&sb, "OS_SUPPORTED", 0);
        BufKVU32(&sb, "WINDOW_SECONDS", cli->observe_seconds);
        BufKVI32(&sb, "COMPLETED_EARLY", 0);
        BufKVI32(&sb, "MOUSE_HOOK_OK", 0);
        BufKVI32(&sb, "NATIVE_WHEEL", 0);
        BufKVI32(&sb, "G9TP_AVAILABLE", 0);
        BufKVI32(&sb, "MOTION", 0);
        BufKVI32(&sb, "SECONDARY_CLICK", 0);
        BufKVI32(&sb, "WHEEL_GESTURE", 0);
        BufKVI32(&sb, "TAB", 0);
        if (sb.overflow) {
            CliOutClose(&co);
            return 2;
        }
        write_ok = CliOutWriteAll(&co, sb.data, sb.len);
        CliOutClose(&co);
        return write_ok ? 1 : 2;
    }

    if (GetCursorPos(&g_obs.start_pt)) {
        g_obs.have_start_pt = 1;
    }
    g_obs.swap_buttons = GetSystemMetrics(SM_SWAPBUTTON) ? 1 : 0;
    g_obs.sec_vk = g_obs.swap_buttons ? VK_LBUTTON : VK_RBUTTON;
    {
        /* Clear any stale LSB latches from prior inputs and record held state. */
        unsigned short sec_st = (unsigned short)GetAsyncKeyState(g_obs.sec_vk);
        unsigned short tab_st = (unsigned short)GetAsyncKeyState(VK_TAB);
        g_obs.sec_was_down = ((sec_st & 0x8000u) != 0u) ? 1 : 0;
        g_obs.tab_was_down = ((tab_st & 0x8000u) != 0u) ? 1 : 0;
    }

    start_tick = GetTickCount();
    ObservePollG9tp(&gs, 1, start_tick);

    /*
     * Install WH_MOUSE_LL with non-NULL hMod (required on Windows 2000 NT 5.0).
     * Never install any keyboard hook; Tab is polled strictly via VK_TAB only.
     */
    g_obs.hook = SetWindowsHookExA(WH_MOUSE_LL, ObserveMouseHookProc,
                                   GetModuleHandleA(NULL), 0u);
    hook_ok = (g_obs.hook != NULL) ? 1 : 0;

    timer_id = SetTimer(NULL, 0u, (UINT)OBSERVE_POLL_MS, NULL);
    ZeroBytes(&msg, (DWORD)sizeof(msg));

    if (timer_id != 0u) {
        while (!ObserveAllSeen()) {
            DWORD now = GetTickCount();
            if ((DWORD)(now - start_tick) >= duration_ms) {
                timed_out = 1;
                break;
            }
            {
                BOOL gm = GetMessageA(&msg, NULL, 0u, 0u);
                if (gm <= 0) break;
                if (msg.hwnd != NULL) {
                    TranslateMessage(&msg);
                    DispatchMessageA(&msg);
                }
            }
            now = GetTickCount();
            ObservePollStep(&gs, now);
            if (!ObserveAllSeen() && (DWORD)(now - start_tick) >= duration_ms) {
                timed_out = 1;
                break;
            }
        }
    } else {
        int quit_seen = 0;
        while (!ObserveAllSeen()) {
            DWORD now = GetTickCount();
            if ((DWORD)(now - start_tick) >= duration_ms) {
                timed_out = 1;
                break;
            }
            while (PeekMessageA(&msg, NULL, 0u, 0u, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quit_seen = 1;
                    break;
                }
                if (msg.hwnd != NULL) {
                    TranslateMessage(&msg);
                    DispatchMessageA(&msg);
                }
            }
            if (quit_seen) break;
            now = GetTickCount();
            ObservePollStep(&gs, now);
            if (ObserveAllSeen()) break;
            if ((DWORD)(now - start_tick) >= duration_ms) {
                timed_out = 1;
                break;
            }
            Sleep((DWORD)OBSERVE_POLL_MS);
        }
    }

    motion = g_obs.motion;
    secondary_click = g_obs.secondary_click;
    wheel_gesture = g_obs.wheel_gesture;
    tab = g_obs.tab;
    g9tp_avail = gs.g9tp_avail;

    if (timer_id != 0u) {
        (void)KillTimer(NULL, timer_id);
    }
    if (g_obs.hook != NULL) {
        (void)UnhookWindowsHookEx(g_obs.hook);
        g_obs.hook = NULL;
    }
    if (gs.h_dev != INVALID_HANDLE_VALUE && gs.h_dev != NULL) {
        CloseHandle(gs.h_dev);
        gs.h_dev = INVALID_HANDLE_VALUE;
    }
    ZeroBytes(&g_obs, (DWORD)sizeof(g_obs));
    ZeroBytes(&gs, (DWORD)sizeof(gs));

    {
        DWORD end_tick = GetTickCount();
        all_seen = (motion && secondary_click && wheel_gesture && tab) ? 1 : 0;
        any_seen = (motion || secondary_click || wheel_gesture || tab) ? 1 : 0;
        completed_early = (all_seen && !timed_out &&
                           (DWORD)(end_tick - start_tick) < duration_ms) ? 1 : 0;
    }
    native_wheel = HasNativeWheel();
    reason = all_seen ? "ALL_OBSERVED" : (any_seen ? "PARTIAL" : "NO_INPUT");

    BufInit(&sb, g_status_buf, (DWORD)sizeof(g_status_buf));
    BufKVStr(&sb, "GXPINPUT_OBSERVE", "1");
    BufKVStr(&sb, "MODE", "OBSERVE");
    BufKVStr(&sb, "OBSERVE_RESULT", all_seen ? "PASS" : "FAIL");
    BufKVStr(&sb, "OBSERVE_REASON", reason);
    BufKVStr(&sb, "OS_EDITION", g_os_edition);
    BufKVU32(&sb, "OS_BUILD", g_os_build);
    BufKVU32(&sb, "OS_SP_MAJOR", g_os_sp_major);
    BufKVI32(&sb, "OS_SUPPORTED", 1);
    BufKVU32(&sb, "WINDOW_SECONDS", cli->observe_seconds);
    BufKVI32(&sb, "COMPLETED_EARLY", completed_early);
    BufKVI32(&sb, "MOUSE_HOOK_OK", hook_ok);
    BufKVI32(&sb, "NATIVE_WHEEL", native_wheel);
    BufKVI32(&sb, "G9TP_AVAILABLE", g9tp_avail);
    BufKVI32(&sb, "MOTION", motion);
    BufKVI32(&sb, "SECONDARY_CLICK", secondary_click);
    BufKVI32(&sb, "WHEEL_GESTURE", wheel_gesture);
    BufKVI32(&sb, "TAB", tab);

    if (sb.overflow) {
        CliOutClose(&co);
        return 2;
    }
    write_ok = CliOutWriteAll(&co, sb.data, sb.len);
    CliOutClose(&co);
    if (!write_ok) return 2;
    return all_seen ? 0 : 1;
}

static int WriteHelpText(const CliArgs *cli) {
    static const char k_help[] =
        "GlassXP NT 5.0 Trackpad Helper & Diagnostic CLI (GXPINPUT.EXE)\r\n"
        "Targets: Windows 2000 Pro SP4 (5.0.2195) and Windows XP Pro SP3 (5.1.2600) x86\r\n\r\n"
        "Usage: GXPINPUT.EXE [options]\r\n"
        "  (no args)                     Start resident trackpad helper silently\r\n"
        "  /probe [/out:<file>]          Read-only input, PS/2 wheel & G9TP readiness check\r\n"
        "  /status [/out:<file>]         Read-only diagnostic status snapshot\r\n"
        "  /sample:<N> [/interval:<ms>]  Live G9TP IOCTL sampler (N=1..1000, ms=20..2000)\r\n"
        "  /observe[:<sec>] [/out:<file>] Bounded privacy-safe Win32 input check (1..120s)\r\n"
        "  /settings                     Open/focus Trackpad Settings window\r\n"
        "  /ptr:<slow|gentle|default|fast|fastest>\r\n"
        "  /scroll:<slow|default|medium|fast|page>\r\n"
        "  /dir:<natural|classic>        Fallback scroll direction\r\n"
        "  /enable:<1|0>                 Enable/pause G9TP fallback scrolling\r\n"
        "  /hotkeys:<1|0>                Enable/disable Ctrl+Alt shortcuts\r\n"
        "  /reset                        Restore defaults and boot OS mouse settings\r\n"
        "  /ini:<file>                   Override GXPINPUT.INI location\r\n"
        "  /exit                         Stop running helper cleanly\r\n\r\n"
        "Note: On Windows 2000, pass /out:<file> or redirect stdout (> report.txt).\r\n";
    CliOut co;
    int ok;
    if (!CliOutOpen(&co, cli->has_out_path ? cli->out_path : NULL, 1)) return 2;
    ok = CliOutWriteAll(&co, k_help, StrLenA(k_help));
    CliOutClose(&co);
    return ok ? 0 : 2;
}

/* ------------------------------------------------------------------------- */
/* Hidden owner window procedure (timers, tray, hotkeys, IPC)                */
/* ------------------------------------------------------------------------- */

static LRESULT CALLBACK WndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == TIMER_ID) {
        PollScroll();
        return 0;
    }
    if (g_msg_taskbar && msg == g_msg_taskbar) {
        g_tray_present = 0;
        g_last_tray_try = 0u;
        UpdateTray(1);
        return 0;
    }
    if (g_msg_show_ui && msg == g_msg_show_ui) {
        ShowSettingsWindow();
        return 1;
    }
    if (g_msg_reload && msg == g_msg_reload) {
        LoadConfig(&g_cfg);
        ApplyAllConfigLive(0);
        return 1;
    }
    if (g_msg_exit && msg == g_msg_exit) {
        if (g_ui_hwnd) DestroyWindow(g_ui_hwnd);
        DestroyWindow(hw);
        return 1;
    }
    if (msg == WM_TRAY_ICON) {
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
            ShowSettingsWindow();
            return 0;
        }
        if (lp == WM_RBUTTONUP) {
            ShowTrayMenu();
            return 0;
        }
        return 0;
    }
    if (msg == WM_HOTKEY) {
        if (wp == HK_TOGGLE_UI) {
            if (g_ui_hwnd) DestroyWindow(g_ui_hwnd);
            else ShowSettingsWindow();
            return 0;
        }
        if (wp == HK_PTR_SLOWER && g_cfg.ptr_speed > 0) {
            g_cfg.ptr_speed--;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (wp == HK_PTR_FASTER && g_cfg.ptr_speed + 1 < PTR_COUNT) {
            g_cfg.ptr_speed++;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (wp == HK_SCRL_SLOWER && g_cfg.scroll_speed > 0) {
            g_cfg.scroll_speed--;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (wp == HK_SCRL_FASTER && g_cfg.scroll_speed + 1 < SCROLL_COUNT) {
            g_cfg.scroll_speed++;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (wp == HK_TOGGLE_DIR && g_header_ok_last && !g_native_wheel_last) {
            g_cfg.scroll_dir = (g_cfg.scroll_dir == DIR_NATURAL) ? DIR_CLASSIC : DIR_NATURAL;
            ApplyAllConfigLive(1);
            return 0;
        }
        if (wp == HK_RESET) {
            ResetToDefaults(1);
            return 0;
        }
        return 0;
    }
    if (msg == WM_ENDSESSION) {
        if (wp) {
            g_ending_session = 1;
            if (g_ui_hwnd) DestroyWindow(g_ui_hwnd);
            DestroyWindow(hw);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        KillTimer(hw, TIMER_ID);
        UnregisterAppHotkeys();
        RemoveTray();
        CloseBridgeHandle();
        if (!g_ending_session) {
            RestoreSystemOverrides();
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hw, msg, wp, lp);
}

static void ApplyCliUpdatesToConfig(const CliArgs *cli, TrackpadConfig *cfg) {
    if (cli->do_reset) SetDefaultConfig(cfg);
    if (cli->set_ptr) cfg->ptr_speed = cli->val_ptr;
    if (cli->set_scroll) cfg->scroll_speed = cli->val_scroll;
    if (cli->set_dir) cfg->scroll_dir = cli->val_dir;
    if (cli->set_enable) cfg->scroll_enabled = cli->val_enable;
    if (cli->set_hotkeys) cfg->hotkeys_enabled = cli->val_hotkeys;
}

static void ResetGlobals(void) {
    g_hwnd = NULL;
    g_ui_hwnd = NULL;
    g_dev = INVALID_HANDLE_VALUE;
    g_last = 0u;
    g_flags = 0u;
    g_msh_msg = 0u;
    g_msg_taskbar = 0u;
    g_msg_show_ui = 0u;
    g_msg_reload = 0u;
    g_msg_exit = 0u;
    g_os_supported = 0;
    g_armed = 0;
    g_idle = 0;
    g_busy = 0;
    g_scroll_rem = 0;
    g_native_wheel_last = -1;
    g_header_ok_last = -1;
    g_read_status_last = TP_READ_DEVICE_UNAVAILABLE;
    g_ui_syncing = 0;
    g_ending_session = 0;
    g_ptr_overridden = 0;
    g_has_orig_mouse = 0;
    g_has_mousespeed = 0;
    g_orig_mousespeed = 10u;
    g_wheel_overridden = 0;
    g_has_wheel_lines = 0;
    g_orig_wheel_lines = 3u;
    g_icon_active = NULL;
    g_icon_paused = NULL;
    g_tray_present = 0;
    g_tray_icon_mode = -1;
    g_tray_tip[0] = '\0';
    g_last_tray_try = 0u;
    g_hotkeys_registered = 0;
    g_hotkeys_ok = 0;
    g_save_failed = 0;
    ZeroBytes(&g_tray, (DWORD)sizeof(g_tray));
    ZeroBytes(&g_obs, (DWORD)sizeof(g_obs));
    ZeroBytes(g_orig_mouse, (DWORD)sizeof(g_orig_mouse));
    SetDefaultConfig(&g_cfg);
}

void __attribute__((noreturn)) WinMainCRTStartup(void) {
    MSG msg;
    HANDLE mtx;
    HINSTANCE hi;
    WNDCLASSA wc;
    CliArgs cli;
    HWND existing;
    DWORD_PTR ipc_res = 0;

    ResetGlobals();
    ZeroBytes(&msg, (DWORD)sizeof(msg));
    (void)PeekMessageA(&msg, NULL, 0u, 0u, PM_NOREMOVE);

    InitOsAndMessages();
    ParseCli(&cli);
    InitIniPaths(&cli);

    if (cli.bad_args) {
        ExitProcess(2u);
    }

    if (cli.show_help) {
        ExitProcess((UINT)WriteHelpText(&cli));
    }

    if (cli.do_sample) {
        ExitProcess((UINT)RunSampleCli(&cli));
    }

    if (cli.do_observe) {
        ExitProcess((UINT)RunObserveCli(&cli));
    }

    if (!g_os_supported) {
        if (cli.do_probe || cli.do_status) {
            ExitProcess((UINT)RunDiagnosticReport(&cli, cli.do_probe));
        }
        ExitProcess(1u);
    }

    existing = FindWindowA(g_app, NULL);

    if (cli.do_exit) {
        if (existing && g_msg_exit) {
            (void)SendMessageTimeoutA(existing, g_msg_exit, 0u, 0,
                                      SMTO_ABORTIFHUNG, IPC_TIMEOUT_MS, &ipc_res);
        }
        ExitProcess(0u);
    }

    if (cli.has_updates) {
        LoadConfig(&g_cfg);
        ApplyCliUpdatesToConfig(&cli, &g_cfg);
        if (!SaveConfig(&g_cfg)) {
            ExitProcess(1u);
        }
        if (existing && g_msg_reload) {
            (void)SendMessageTimeoutA(existing, g_msg_reload, 0u, 0,
                                      SMTO_ABORTIFHUNG, IPC_TIMEOUT_MS, &ipc_res);
        }
        if (cli.do_probe || cli.do_status) {
            ExitProcess((UINT)RunDiagnosticReport(&cli, cli.do_probe));
        }
        if (!cli.show_ui) {
            ExitProcess(0u);
        }
    }

    if (cli.do_probe || cli.do_status) {
        ExitProcess((UINT)RunDiagnosticReport(&cli, cli.do_probe));
    }

    if (cli.show_ui && existing && g_msg_show_ui) {
        (void)SendMessageTimeoutA(existing, g_msg_show_ui, 0u, 0,
                                  SMTO_ABORTIFHUNG, IPC_TIMEOUT_MS, &ipc_res);
        ExitProcess(0u);
    }

    if (!(mtx = CreateMutexA(NULL, FALSE, g_app))) ExitProcess(1u);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (cli.show_ui) {
            existing = FindWindowA(g_app, NULL);
            if (existing && g_msg_show_ui) {
                (void)SendMessageTimeoutA(existing, g_msg_show_ui, 0u, 0,
                                          SMTO_ABORTIFHUNG, IPC_TIMEOUT_MS, &ipc_res);
            }
        }
        CloseHandle(mtx);
        ExitProcess(0u);
    }

    /* Bare launch requires a valid readable G9TP block via GlassXP bridge. */
    if (!cli.show_ui) {
        G9tpSample check_sample;
        g_dev = OpenBridgeDevice(NULL);
        if (!ReadTrackpadHandle(g_dev, &check_sample)) {
            CloseBridgeHandle();
            CloseHandle(mtx);
            ExitProcess(0u);
        }
    }

    LoadConfig(&g_cfg);
    ApplyPointerAndWheelOptions();
    PollScroll();

    hi = GetModuleHandleA(NULL);
    ZeroBytes(&wc, (DWORD)sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = g_app;
    if (!RegisterClassA(&wc)) {
        CloseBridgeHandle();
        RestoreSystemOverrides();
        CloseHandle(mtx);
        ExitProcess(1u);
    }

    ZeroBytes(&wc, (DWORD)sizeof(wc));
    wc.lpfnWndProc = UiWndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(UINT_PTR)(COLOR_BTNFACE + 1);
    wc.lpszClassName = g_ui_class;
    if (!RegisterClassA(&wc)) {
        CloseBridgeHandle();
        RestoreSystemOverrides();
        CloseHandle(mtx);
        ExitProcess(1u);
    }

    g_hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, g_app, "", WS_POPUP,
                             0, 0, 0, 0, NULL, NULL, hi, NULL);
    if (!g_hwnd || !SetTimer(g_hwnd, TIMER_ID, (UINT)(g_idle ? IDLE_POLL_MS : POLL_MS), NULL)) {
        if (g_hwnd) {
            DestroyWindow(g_hwnd);
        } else {
            CloseBridgeHandle();
            RestoreSystemOverrides();
        }
        CloseHandle(mtx);
        ExitProcess(1u);
    }

    SyncAppHotkeys();
    UpdateTray(1);
    if (cli.show_ui) {
        ShowSettingsWindow();
    }

    while (GetMessageA(&msg, NULL, 0u, 0u) > 0) {
        if (!g_ui_hwnd || !IsDialogMessageA(g_ui_hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    CloseBridgeHandle();
    CloseHandle(mtx);
    ExitProcess(0u);
}
