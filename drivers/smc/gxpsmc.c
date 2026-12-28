/*
 * GlassXP NT5 SMC Telemetry Tray, CLI & Privacy-Safe Guest Report (GXPSMC.EXE)
 *
 * Shared Windows 2000 SP4 (NT 5.0) + Windows XP SP3 (NT 5.1) x86 read-only
 * battery, thermal and fan telemetry tool. Reads the 32-byte raw G9SM block
 * exclusively through the GlassXP kernel driver (\\.\GlassXP, GXP_IOCTL_SMC).
 *
 * Safety invariants:
 * - Zero CRT (-nostdlib), i486 PE32, Windows 2000 SP4 static import floor.
 * - Zero Ring-3 port I/O, zero direct physical/BIOS memory reads.
 * - Strictly read-only: preserves firmware ownership of cooling, fans and
 *   thermal throttling; never writes SMC keys, registry keys or power state.
 * - Privacy-safe guest reports emit fixed ASCII keys/values with zero local
 *   paths, host/user names, volume IDs, MACs, serials or raw addresses.
 */
#ifndef GXP_SMC_HOST_TEST
#ifndef WINVER
#define WINVER       0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../include/gxp.h"
#include "../../include/gxp_os.h"
#include <shellapi.h>
typedef char assert_nid_v1_size[(FIELD_OFFSET(NOTIFYICONDATAA, szTip) + 64u == 88u) ? 1 : -1];
#else
#include "../../include/gxp.h"
#include "../../include/gxp_os.h"
#endif

#ifndef WM_POWERBROADCAST
#define WM_POWERBROADCAST           0x0218u
#endif
#ifndef PBT_APMQUERYSUSPEND
#define PBT_APMQUERYSUSPEND         0x0000u
#endif
#ifndef PBT_APMQUERYSTANDBY
#define PBT_APMQUERYSTANDBY         0x0001u
#endif
#ifndef PBT_APMQUERYSUSPENDFAILED
#define PBT_APMQUERYSUSPENDFAILED   0x0002u
#endif
#ifndef PBT_APMQUERYSTANDBYFAILED
#define PBT_APMQUERYSTANDBYFAILED   0x0003u
#endif
#ifndef PBT_APMSUSPEND
#define PBT_APMSUSPEND              0x0004u
#endif
#ifndef PBT_APMSTANDBY
#define PBT_APMSTANDBY              0x0005u
#endif
#ifndef PBT_APMRESUMECRITICAL
#define PBT_APMRESUMECRITICAL       0x0006u
#endif
#ifndef PBT_APMRESUMESUSPEND
#define PBT_APMRESUMESUSPEND        0x0007u
#endif
#ifndef PBT_APMRESUMESTANDBY
#define PBT_APMRESUMESTANDBY        0x0008u
#endif
#ifndef PBT_APMBATTERYLOW
#define PBT_APMBATTERYLOW           0x0009u
#endif
#ifndef PBT_APMPOWERSTATUSCHANGE
#define PBT_APMPOWERSTATUSCHANGE    0x000Au
#endif
#ifndef PBT_APMRESUMEAUTOMATIC
#define PBT_APMRESUMEAUTOMATIC      0x0012u
#endif
#ifndef WM_NULL
#define WM_NULL                     0x0000u
#endif

#define APP_CLASS        "GlassXpSmcMonitor"
#define APP_TITLE        "GlassXP SMC Monitor"
#define CLIENT_W         440
#define CLIENT_H         356
#define TIMER_POLL       1u
#define DEFAULT_POLL_MS  2000u
#define MIN_POLL_MS      500u
#define MAX_POLL_MS      60000u
#define MAX_POLL_COUNT   10000u
#define MAX_REPORT_POLLS 32u
#define STALE_MS         10000u
#define SMC_SIZE         32u
#define SMC_MAGIC        0x4D533947u /* ASCII "G9SM" little-endian */
#define SMC_VERSION      1u
#define SMC_VALID_MASK   0x03FFu
#define SMC_RETRIES      8u
#define BATT_LOW_PCT     15u
#define BATT_CRIT_PCT    5u
#define PATH_BUF_CAP     260u
#define REPORT_BUF_CAP   24576u

#define WM_TRAY          (WM_APP + 17u)
#define IDM_TOGGLE       1001u
#define IDM_REFRESH      1002u
#define IDM_EXIT         1003u

enum {
    EXIT_OK            = 0u,
    EXIT_USAGE         = 2u,
    EXIT_DRV_UNAVAIL   = 3u,
    EXIT_IOCTL_ERR     = 4u,
    EXIT_INVALID_REC   = 5u,
    EXIT_RANGE_ERR     = 6u,
    EXIT_STALE         = 7u,
    EXIT_WRITE_ERR     = 8u,
    EXIT_UNSUPPORTED   = 10u
};

enum {
    MODE_UNSET = 0,
    MODE_GUI,
    MODE_TRAY,
    MODE_CLI,
    MODE_WATCH,
    MODE_REPORT,
    MODE_HELP,
    MODE_VERSION
};

enum {
    B_BATT = 0x0001u, B_EXT  = 0x0002u, B_CHG = 0x0004u, B_POL = 0x0008u,
    B_SOC  = 0x0010u, B_BTMP = 0x0020u, B_F0  = 0x0040u, B_F1  = 0x0080u,
    B_F0M  = 0x0100u, B_F1M  = 0x0200u
};

enum {
    ST_OK = 0,
    ST_UNSUPPORTED_OS,
    ST_DRV_MISSING,
    ST_DRV_DENIED,
    ST_DRV_OPEN_ERR,
    ST_IOCTL_FAIL,
    ST_BAD_IOCTL_LEN,
    ST_NO_SIG,
    ST_BAD_VER,
    ST_BAD_SIZE,
    ST_BAD_VALID,
    ST_BAD_RSV,
    ST_SEQ_ZERO,
    ST_UNSTABLE,
    ST_NO_FIELDS
};

enum {
    TG_NA = 0, TG_OFF, TG_UNCERTAIN, TG_HIGH, TG_VERY_HIGH, TG_HELD_HIGH, TG_HELD_VERY_HIGH
};
enum {
    TG_HOLD_HYST = 0, TG_HOLD_NOSENSOR, TG_HOLD_STALE
};
enum {
    BATT_NA = 0, BATT_OK, BATT_LOW, BATT_CRIT
};
enum {
    EVT_NONE = 0, EVT_STATUS, EVT_SUSPENDING, EVT_RESUMED, EVT_SUSPEND_DENIED, EVT_BATT_LOW
};
enum {
    XC_NA = 0, XC_NA_NO_WIN32_BATT, XC_MATCH, XC_NEAR, XC_MISMATCH
};

typedef struct {
    int   mode;
    int   fallback_tray;
    int   polls_set;
    DWORD polls;
    DWORD interval_ms;
    int   report_to_file;
    char  report_path[PATH_BUF_CAP];
} AppConfig;

typedef struct {
    int   valid;
    int   supported;
    DWORD platform;
    DWORD major;
    DWORD minor;
    DWORD build;
    WORD  sp_major;
    WORD  sp_minor;
    WORD  arch;
    BYTE  product_type;
    int   is_wow64;
    int   is_xp64;
} OsInfo;

typedef struct {
    int   status;
    DWORD last_win32_err;
    int   has_seq, seen_advance, stale, resumed_wait, suspended, ending_session;
    DWORD seq, last_seq, last_tick, age_sec, seq_steps;
    WORD  valid_raw, ok_mask, bad_mask;
    BYTE  batt_pct, ext_pwr, charging, fan_policy;
    int   soc_dc, batt_dc;
    WORD  fan0_rpm, fan1_rpm, fan0_max, fan1_max;

    int   tg_state, tg_hold_reason, fans_zero_hot;
    int   batt_alert, pbt_batt_low;
    int   ac_track_active, ac_draining;
    BYTE  ac_track_peak, ac_last_pct;

    int   win32_ok, win32_has_batt, win32_no_batt;
    BYTE  win32_ac, win32_flag, win32_pct;

    int   last_evt;
    DWORD status_evt_cnt, resume_cnt, suspend_denied_cnt, low_evt_cnt;
} SmcState;

typedef struct {
    char *buf;
    DWORD len;
    DWORD cap;
    int   truncated;
} StrBuf;

/* Initialized writable global guarantees a valid non-zero PE32 BaseOfData. */
static RECT g_banner_rc = { 0, 0, CLIENT_W, 30 };

static AppConfig      g_cfg;
static OsInfo         g_os;
static SmcState       g_s;
static char           g_title_cache[96];
static char           g_report_buf[REPORT_BUF_CAP];
static NOTIFYICONDATAA g_tray;
static UINT           g_taskbar_created;
static int            g_tray_present;
static int            g_tray_icon_kind;
static unsigned int   g_tray_icon_pct;
static volatile LONG  g_ctrl_stop;

static void ZeroBytes(void *p, DWORD n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    DWORD i;
    for (i = 0u; i < n; i++) b[i] = 0u;
}

static void ResetAllState(void) {
    ZeroBytes(&g_cfg, (DWORD)sizeof(g_cfg));
    ZeroBytes(&g_os, (DWORD)sizeof(g_os));
    ZeroBytes(&g_s, (DWORD)sizeof(g_s));
    ZeroBytes(g_title_cache, (DWORD)sizeof(g_title_cache));
    ZeroBytes(&g_tray, (DWORD)sizeof(g_tray));
    g_taskbar_created = 0u;
    g_tray_present = 0;
    g_tray_icon_kind = -1;
    g_tray_icon_pct = 0xFFFFu;
    g_ctrl_stop = 0;
}

static void BufInit(StrBuf *sb, char *m, DWORD cap) {
    sb->buf = m; sb->len = 0u; sb->cap = cap; sb->truncated = 0;
    if (cap > 0u) m[0] = '\0';
}

static void BufCh(StrBuf *sb, char c) {
    if (sb->len + 1u < sb->cap) {
        sb->buf[sb->len++] = c;
        sb->buf[sb->len] = '\0';
    } else {
        sb->truncated = 1;
    }
}

static void BufStr(StrBuf *sb, const char *s) {
    while (*s) BufCh(sb, *s++);
}

static void BufCrlf(StrBuf *sb) {
    BufCh(sb, '\r');
    BufCh(sb, '\n');
}

static void BufU32(StrBuf *sb, DWORD v) {
    char t[10];
    DWORD n = 0u;
    do { t[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u);
    while (n > 0u) BufCh(sb, t[--n]);
}

static void BufHex16(StrBuf *sb, WORD v) {
    static const char hx[] = "0123456789ABCDEF";
    int sh;
    BufStr(sb, "0x");
    for (sh = 12; sh >= 0; sh -= 4) BufCh(sb, hx[(v >> (unsigned int)sh) & 0xFu]);
}

static void BufDeciCVal(StrBuf *sb, int dc, const char *suffix) {
    DWORD a;
    if (dc < 0) { BufCh(sb, '-'); a = (DWORD)(-dc); }
    else        { a = (DWORD)dc; }
    BufU32(sb, a / 10u);
    BufCh(sb, '.');
    BufCh(sb, (char)('0' + (a % 10u)));
    if (suffix) BufStr(sb, suffix);
}

static char AsciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int StrEq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int StrEqI(const char *a, const char *b) {
    while (*a && AsciiLower(*a) == AsciiLower(*b)) { a++; b++; }
    return AsciiLower(*a) == AsciiLower(*b);
}

static int StrPrefixI(const char *s, const char *pfx) {
    while (*pfx) {
        if (AsciiLower(*s) != AsciiLower(*pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}

static void StrCopyBounded(char *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (cap == 0u) return;
    while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int ParseU32Bounded(const char *s, DWORD minv, DWORD maxv, DWORD *out) {
    DWORD v = 0u;
    if (!s || !*s) return 0;
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        if (v > (0xFFFFFFFFu - (DWORD)(*s - '0')) / 10u) return 0;
        v = v * 10u + (DWORD)(*s - '0');
        s++;
    }
    if (v < minv || v > maxv) return 0;
    *out = v;
    return 1;
}

static WORD  RdU16(const BYTE *p) { return (WORD)((unsigned int)p[0] | ((unsigned int)p[1] << 8)); }
static DWORD RdU32(const BYTE *p) {
    return (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}
static int RdI16(const BYTE *p) {
    unsigned int u = RdU16(p);
    return (u & 0x8000u) ? ((int)u - 65536) : (int)u;
}

static int WriteAllHandle(HANDLE h, const char *data, DWORD len) {
    DWORD off = 0u;
    if (h == NULL || h == INVALID_HANDLE_VALUE) return 0;
    while (off < len) {
        DWORD w = 0u;
        if (!WriteFile(h, data + off, len - off, &w, NULL) || w == 0u) return 0;
        off += w;
    }
    return 1;
}

static int WriteStd(DWORD std_id, const char *s) {
    DWORD len = 0u;
    while (s[len]) len++;
    return WriteAllHandle(GetStdHandle(std_id), s, len);
}

static int WriteReportFile(const char *path, const char *data, DWORD len) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!WriteAllHandle(h, data, len)) {
        CloseHandle(h);
        return 0;
    }
    if (!FlushFileBuffers(h)) {
        CloseHandle(h);
        return 0;
    }
    return CloseHandle(h) ? 1 : 0;
}

/* ---- OS & architecture detection (numeric fields only, zero PII) ---- */
static void DetectOs(void) {
    GXP_OS_INFO os;
    ZeroBytes(&g_os, (DWORD)sizeof(g_os));
    gxp_os_query(&os);
    if (os.platform != 0u || os.major != 0u) {
        g_os.valid = 1;
        g_os.platform = os.platform;
        g_os.major = os.major;
        g_os.minor = os.minor;
        g_os.build = os.build;
        g_os.sp_major = os.sp_major;
        g_os.sp_minor = os.sp_minor;
        g_os.product_type = os.product_type;
    }
    g_os.arch = os.native_arch;
    g_os.is_wow64 = (int)os.is_wow64;
    g_os.is_xp64 = (int)os.is_xp64_workstation;
    if (g_os.valid && g_os.platform == VER_PLATFORM_WIN32_NT) {
        if (g_os.major == 5u && g_os.minor == 2u) {
            /* Explicitly require Windows XP x64 Workstation AMD64; reject Server 2003 & IA64. */
            g_os.supported = (os.kind == GXP_OS_KIND_WINXP_X64 && os.build == 3790u) ? 1 : 0;
        } else if (g_os.major >= 5u) {
            g_os.supported = 1;
        }
    }
}

static void AppendOsTarget(StrBuf *sb) {
    if (!g_os.supported) {
        BufStr(sb, "unsupported");
    } else if (g_os.major == 5u && g_os.minor == 0u) {
        BufStr(sb, "win2000_sp");
        BufU32(sb, g_os.sp_major);
    } else if (g_os.major == 5u && g_os.minor == 1u) {
        BufStr(sb, "winxp_sp");
        BufU32(sb, g_os.sp_major);
    } else if (g_os.major == 5u && g_os.minor == 2u && g_os.is_xp64) {
        BufStr(sb, "winxp_x64_sp");
        BufU32(sb, g_os.sp_major);
    } else if (g_os.major == 5u && g_os.minor == 2u) {
        BufStr(sb, "nt52");
    } else {
        BufStr(sb, "nt_newer");
    }
}

/* ---- Read-only Win32 power snapshot ---- */
static void PollWin32Power(void) {
    SYSTEM_POWER_STATUS st;
    ZeroBytes(&st, (DWORD)sizeof(st));
    st.ACLineStatus = 0xFFu;
    st.BatteryFlag = 0xFFu;
    st.BatteryLifePercent = 0xFFu;
    st.BatteryLifeTime = 0xFFFFFFFFu;
    st.BatteryFullLifeTime = 0xFFFFFFFFu;
    if (GetSystemPowerStatus(&st)) {
        g_s.win32_ok = 1;
        g_s.win32_ac = st.ACLineStatus;
        g_s.win32_flag = st.BatteryFlag;
        g_s.win32_pct = st.BatteryLifePercent;
        g_s.win32_no_batt = (st.BatteryFlag != 0xFFu && (st.BatteryFlag & 0x80u) != 0u) ? 1 : 0;
        g_s.win32_has_batt = (st.BatteryLifePercent <= 100u && !g_s.win32_no_batt) ? 1 : 0;
    } else {
        g_s.win32_ok = 0;
        g_s.win32_has_batt = 0;
        g_s.win32_no_batt = 0;
        g_s.win32_ac = 0xFFu;
        g_s.win32_flag = 0xFFu;
        g_s.win32_pct = 0xFFu;
    }
}

static void ResetTrack(int st) {
    g_s.status = st;
    g_s.has_seq = 0;
    g_s.seen_advance = 0;
    g_s.stale = 0;
    g_s.resumed_wait = 0;
    g_s.seq = 0u;
    g_s.age_sec = 0u;
    g_s.valid_raw = 0u;
    g_s.ok_mask = 0u;
    g_s.bad_mask = 0u;
    g_s.ac_track_active = 0;
    g_s.ac_draining = 0;
    g_s.fans_zero_hot = 0;
    if (st == ST_UNSTABLE || st == ST_NO_FIELDS ||
        (st == ST_IOCTL_FAIL && g_s.last_win32_err == ERROR_NOT_READY)) {
        if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
            g_s.tg_state = TG_HELD_VERY_HIGH;
            g_s.tg_hold_reason = TG_HOLD_NOSENSOR;
        } else if (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH) {
            g_s.tg_state = TG_HELD_HIGH;
            g_s.tg_hold_reason = TG_HOLD_NOSENSOR;
        } else {
            g_s.tg_state = TG_NA;
        }
    } else {
        g_s.tg_state = TG_NA;
    }
}

static void CheckRange(WORD bit, int ok) {
    if ((g_s.valid_raw & bit) == 0u) return;
    if (ok) g_s.ok_mask  = (WORD)(g_s.ok_mask  | bit);
    else    g_s.bad_mask = (WORD)(g_s.bad_mask | bit);
}

/* Read-only guest-side temperature bands; firmware retains cooling ownership. */
static void UpdateThermalBand(void) {
    if (g_s.status != ST_OK) return;

    if (g_s.stale) {
        if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
            g_s.tg_state = TG_HELD_VERY_HIGH; g_s.tg_hold_reason = TG_HOLD_STALE;
        } else if (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH) {
            g_s.tg_state = TG_HELD_HIGH; g_s.tg_hold_reason = TG_HOLD_STALE;
        } else {
            g_s.tg_state = TG_NA;
        }
        g_s.fans_zero_hot = 0;
        return;
    }

    if ((g_s.ok_mask & B_SOC) && g_s.soc_dc >= 150 && g_s.soc_dc <= 1450) {
        if (g_s.soc_dc >= 950) {
            g_s.tg_state = TG_VERY_HIGH;
        } else if (g_s.soc_dc >= 850) {
            g_s.tg_state = TG_HIGH;
        } else if (g_s.soc_dc <= 800) {
            g_s.tg_state = TG_OFF;
        } else {
            /* 80.1..84.9 C hysteresis band */
            if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
                g_s.tg_state = TG_HELD_VERY_HIGH; g_s.tg_hold_reason = TG_HOLD_HYST;
            } else if (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH) {
                g_s.tg_state = TG_HELD_HIGH; g_s.tg_hold_reason = TG_HOLD_HYST;
            } else if (g_s.tg_state != TG_OFF) {
                g_s.tg_state = TG_UNCERTAIN;
            }
        }
    } else {
        if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
            g_s.tg_state = TG_HELD_VERY_HIGH; g_s.tg_hold_reason = TG_HOLD_NOSENSOR;
        } else if (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH) {
            g_s.tg_state = TG_HELD_HIGH; g_s.tg_hold_reason = TG_HOLD_NOSENSOR;
        } else {
            g_s.tg_state = TG_NA;
        }
    }

    /* Hardware-agnostic stalled-fan check: only when at least one fan sensor is
     * reported valid by firmware, and every valid fan tachometer reads 0 RPM. */
    if (g_s.tg_state >= TG_HIGH && (g_s.ok_mask & (B_F0 | B_F1)) != 0u) {
        int f0_zero = ((g_s.ok_mask & B_F0) == 0u) || (g_s.fan0_rpm == 0u);
        int f1_zero = ((g_s.ok_mask & B_F1) == 0u) || (g_s.fan1_rpm == 0u);
        g_s.fans_zero_hot = (f0_zero && f1_zero) ? 1 : 0;
    } else {
        g_s.fans_zero_hot = 0;
    }
}

static void UpdateBatteryAlert(void) {
    if (g_s.status == ST_OK && !g_s.stale && (g_s.ok_mask & B_BATT)) {
        int on_ac_chg = ((g_s.ok_mask & B_EXT) && g_s.ext_pwr == 1u &&
                         (g_s.ok_mask & B_CHG) && g_s.charging == 1u);
        if (on_ac_chg) {
            if (!g_s.ac_track_active) {
                g_s.ac_track_active = 1;
                g_s.ac_track_peak = g_s.batt_pct;
                g_s.ac_last_pct = g_s.batt_pct;
                g_s.ac_draining = 0;
            } else if (g_s.batt_pct >= g_s.ac_track_peak || g_s.batt_pct > g_s.ac_last_pct) {
                g_s.ac_track_peak = g_s.batt_pct;
                g_s.ac_draining = 0;
            } else if (g_s.batt_pct < g_s.ac_track_peak) {
                g_s.ac_draining = 1;
            }
            g_s.ac_last_pct = g_s.batt_pct;
        } else {
            g_s.ac_track_active = 0;
            g_s.ac_draining = 0;
        }

        if (on_ac_chg && !g_s.ac_draining) {
            g_s.pbt_batt_low = 0;
            g_s.batt_alert = BATT_OK;
        } else if (g_s.batt_pct <= BATT_CRIT_PCT) {
            g_s.batt_alert = BATT_CRIT;
        } else if (g_s.batt_pct <= BATT_LOW_PCT) {
            g_s.batt_alert = BATT_LOW;
        } else {
            g_s.pbt_batt_low = 0;
            g_s.batt_alert = BATT_OK;
        }
        return;
    }

    g_s.ac_track_active = 0;
    g_s.ac_draining = 0;

    if (g_s.win32_ok && g_s.win32_ac == 1u && !g_s.win32_no_batt &&
        g_s.win32_flag != 0xFFu && (g_s.win32_flag & 0x08u)) {
        g_s.pbt_batt_low = 0;
        g_s.batt_alert = BATT_OK;
    } else if (g_s.win32_ok && !g_s.win32_no_batt &&
               ((g_s.win32_flag != 0xFFu && (g_s.win32_flag & 0x04u)) ||
                g_s.win32_pct <= BATT_CRIT_PCT)) {
        g_s.batt_alert = BATT_CRIT;
    } else if (g_s.pbt_batt_low ||
               (g_s.win32_ok && !g_s.win32_no_batt &&
                ((g_s.win32_flag != 0xFFu && (g_s.win32_flag & 0x02u)) ||
                 g_s.win32_pct <= BATT_LOW_PCT))) {
        g_s.batt_alert = BATT_LOW;
    } else if (g_s.win32_has_batt) {
        g_s.batt_alert = BATT_OK;
    } else {
        g_s.batt_alert = BATT_NA;
    }
}

/* Read-only G9SM acquisition exclusively through \\.\GlassXP GXP_IOCTL_SMC. */
static void PollSmc(void) {
    HANDLE h;
    BYTE raw[SMC_SIZE];
    DWORD returned = 0u, seq = 0u, now, t;
    WORD valid;
    int stable = 0, saw_zero_seq = 0;

    PollWin32Power();
    g_s.last_win32_err = 0u;

    if (!g_os.supported) {
        ResetTrack(ST_UNSUPPORTED_OS);
        UpdateBatteryAlert();
        return;
    }

    SetLastError(0u);
    h = CreateFileA(GXP_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        g_s.last_win32_err = err;
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            ResetTrack(ST_DRV_MISSING);
        else if (err == ERROR_ACCESS_DENIED)
            ResetTrack(ST_DRV_DENIED);
        else
            ResetTrack(ST_DRV_OPEN_ERR);
        UpdateBatteryAlert();
        return;
    }

    for (t = 0u; t < SMC_RETRIES; t++) {
        ZeroBytes(raw, SMC_SIZE);
        returned = 0u;
        SetLastError(0u);
        if (!DeviceIoControl(h, GXP_IOCTL_SMC, NULL, 0u, raw, SMC_SIZE, &returned, NULL)) {
            g_s.last_win32_err = GetLastError();
            CloseHandle(h);
            ResetTrack(ST_IOCTL_FAIL);
            UpdateBatteryAlert();
            return;
        }
        if (returned != SMC_SIZE) {
            CloseHandle(h);
            ResetTrack(ST_BAD_IOCTL_LEN);
            UpdateBatteryAlert();
            return;
        }
        if (RdU32(raw + 0u) != SMC_MAGIC) { CloseHandle(h); ResetTrack(ST_NO_SIG);   UpdateBatteryAlert(); return; }
        if (raw[4] != SMC_VERSION)        { CloseHandle(h); ResetTrack(ST_BAD_VER);  UpdateBatteryAlert(); return; }
        if (raw[5] != SMC_SIZE)           { CloseHandle(h); ResetTrack(ST_BAD_SIZE); UpdateBatteryAlert(); return; }
        seq = RdU32(raw + 8u);
        if (seq == 0u) {
            saw_zero_seq = 1;
            break;
        }
        if ((seq & 1u) == 0u) {
            stable = 1;
            break;
        }
    }
    CloseHandle(h);

    if (!stable) {
        ResetTrack(saw_zero_seq ? ST_SEQ_ZERO : ST_UNSTABLE);
        UpdateBatteryAlert();
        return;
    }

    valid = RdU16(raw + 6u);
    if ((valid & 0xFC00u) != 0u) { ResetTrack(ST_BAD_VALID); UpdateBatteryAlert(); return; }
    if (RdU32(raw + 28u) != 0u)  { ResetTrack(ST_BAD_RSV);   UpdateBatteryAlert(); return; }
    if (valid == 0u)             { ResetTrack(ST_NO_FIELDS); UpdateBatteryAlert(); return; }

    g_s.status = ST_OK;
    g_s.seq = seq;
    g_s.valid_raw = valid;
    g_s.ok_mask = 0u;
    g_s.bad_mask = 0u;
    g_s.batt_pct   = raw[12];
    g_s.ext_pwr    = raw[13];
    g_s.charging   = raw[14];
    g_s.fan_policy = raw[15];
    g_s.soc_dc     = RdI16(raw + 16);
    g_s.batt_dc    = RdI16(raw + 18);
    g_s.fan0_rpm   = RdU16(raw + 20);
    g_s.fan1_rpm   = RdU16(raw + 22);
    g_s.fan0_max   = RdU16(raw + 24);
    g_s.fan1_max   = RdU16(raw + 26);

    CheckRange(B_BATT, g_s.batt_pct <= 100u);
    CheckRange(B_EXT,  g_s.ext_pwr <= 1u);
    CheckRange(B_CHG,  g_s.charging <= 1u);
    CheckRange(B_POL,  g_s.fan_policy <= 2u);
    CheckRange(B_SOC,  g_s.soc_dc >= -400 && g_s.soc_dc <= 1500);
    CheckRange(B_BTMP, g_s.batt_dc >= -400 && g_s.batt_dc <= 1000);
    CheckRange(B_F0,   g_s.fan0_rpm <= 20000u);
    CheckRange(B_F1,   g_s.fan1_rpm <= 20000u);
    CheckRange(B_F0M,  g_s.fan0_max >= 1u && g_s.fan0_max <= 20000u);
    CheckRange(B_F1M,  g_s.fan1_max >= 1u && g_s.fan1_max <= 20000u);

    now = GetTickCount();
    if (!g_s.has_seq || seq != g_s.last_seq) {
        if (g_s.has_seq) {
            g_s.seen_advance = 1;
            g_s.seq_steps++;
            g_s.resumed_wait = 0;
        }
        g_s.has_seq = 1;
        g_s.last_seq = seq;
        g_s.last_tick = now;
        g_s.stale = 0;
        g_s.age_sec = 0u;
    } else {
        DWORD el = (DWORD)(now - g_s.last_tick);
        if (!g_s.stale && el >= STALE_MS) {
            g_s.stale = 1;
            g_s.resumed_wait = 0;
        }
        if (g_s.age_sec < 9999u) {
            DWORD s = el / 1000u;
            g_s.age_sec = (g_s.stale && el < STALE_MS) ? 9999u : ((s > 9999u) ? 9999u : s);
        }
    }

    UpdateThermalBand();
    UpdateBatteryAlert();
}

/* ---- Status / enum token helpers ---- */
static const char *StatusTok(int st) {
    static const char * const tok[] = {
        "ok", "unsupported_os", "driver_not_found", "access_denied",
        "open_failed", "ioctl_failed", "bad_ioctl_len", "no_signature",
        "bad_version", "bad_size", "bad_valid_mask", "nonzero_reserved",
        "seq_zero", "unstable", "no_valid_fields"
    };
    if (st < 0 || st > ST_NO_FIELDS) return "unknown";
    return tok[st];
}

static const char *StatusHuman(int st) {
    static const char * const msg[] = {
        "OK", "Unsupported OS (NT5 required)", "Driver not found (\\\\.\\GlassXP)",
        "Access denied (\\\\.\\GlassXP)", "Device open failed", "IOCTL failed",
        "Bad IOCTL length", "No G9SM signature", "Bad G9SM version",
        "Bad G9SM size", "Bad valid mask", "Nonzero reserved bytes",
        "Sequence is zero", "Snapshot unstable", "No valid fields"
    };
    if (st < 0 || st > ST_NO_FIELDS) return "Unknown error";
    return msg[st];
}

static const char *ThermalTok(int tg) {
    static const char * const tok[] = {
        "na", "off", "uncertain", "high", "very_high", "held_high", "held_very_high"
    };
    if (tg < 0 || tg > TG_HELD_VERY_HIGH) return "na";
    return tok[tg];
}

static const char *BattAlertTok(int ba) {
    static const char * const tok[] = { "na", "ok", "low", "critical" };
    if (ba < 0 || ba > BATT_CRIT) return "na";
    return tok[ba];
}

static const char *FanPolicyTok(BYTE p) {
    static const char * const tok[3] = { "unknown", "automatic", "boost" };
    return (p <= 2u) ? tok[p] : "invalid";
}

static int EvalCrossCheck(void) {
    int ac_c = XC_NA, pct_c = XC_NA, chg_c = XC_NA;
    if (g_s.status != ST_OK || g_s.stale || !g_s.win32_ok) return XC_NA;
    if (g_s.win32_no_batt) return XC_NA_NO_WIN32_BATT;

    if (g_s.win32_ac <= 1u && (g_s.ok_mask & B_EXT)) {
        ac_c = (g_s.win32_ac == g_s.ext_pwr) ? XC_MATCH : XC_MISMATCH;
    }
    if (g_s.win32_has_batt && (g_s.ok_mask & B_BATT)) {
        int diff = (int)g_s.win32_pct - (int)g_s.batt_pct;
        if (diff == 0)                     pct_c = XC_MATCH;
        else if (diff >= -2 && diff <= 2)  pct_c = XC_NEAR;
        else                               pct_c = XC_MISMATCH;
    }
    if (g_s.win32_flag != 0xFFu && (g_s.ok_mask & B_CHG)) {
        BYTE wchg = (g_s.win32_flag & 0x08u) ? 1u : 0u;
        chg_c = (wchg == g_s.charging) ? XC_MATCH : XC_MISMATCH;
        if (ac_c == XC_MATCH && g_s.win32_ac == 1u &&
            pct_c == XC_MATCH && g_s.win32_pct == 100u &&
            (g_s.win32_flag & 0x08u) == 0u && g_s.charging == 1u) {
            chg_c = XC_NEAR;
        }
    }

    if (ac_c == XC_NA && pct_c == XC_NA && chg_c == XC_NA) return XC_NA;
    if (ac_c == XC_MISMATCH || pct_c == XC_MISMATCH || chg_c == XC_MISMATCH) return XC_MISMATCH;
    if (pct_c == XC_NEAR || chg_c == XC_NEAR) return XC_NEAR;
    return XC_MATCH;
}

static const char *XcheckTok(int xc) {
    if (xc == XC_MATCH)           return "match";
    if (xc == XC_NEAR)            return "near";
    if (xc == XC_MISMATCH)        return "mismatch";
    if (xc == XC_NA_NO_WIN32_BATT) return "na_no_win32_batt";
    return "na";
}

static void AppendWin32Flags(StrBuf *sb, BYTE fl) {
    int any = 0;
    if (fl == 0xFFu) { BufStr(sb, "unknown"); return; }
    if (fl & 0x80u) { BufStr(sb, "no_battery"); return; }
    if (fl & 0x01u) { BufStr(sb, "high"); any = 1; }
    if (fl & 0x02u) { if (any) BufCh(sb, ','); BufStr(sb, "low"); any = 1; }
    if (fl & 0x04u) { if (any) BufCh(sb, ','); BufStr(sb, "critical"); any = 1; }
    if (fl & 0x08u) { if (any) BufCh(sb, ','); BufStr(sb, "charging"); any = 1; }
    if (!any) BufStr(sb, "normal");
}

static UINT StatusToExitCode(int st) {
    if (st == ST_UNSUPPORTED_OS) return EXIT_UNSUPPORTED;
    if (st == ST_DRV_MISSING || st == ST_DRV_DENIED || st == ST_DRV_OPEN_ERR) return EXIT_DRV_UNAVAIL;
    if (st == ST_IOCTL_FAIL || st == ST_BAD_IOCTL_LEN) return EXIT_IOCTL_ERR;
    if (st != ST_OK) return EXIT_INVALID_REC;
    if (g_s.bad_mask != 0u) return EXIT_RANGE_ERR;
    if (g_s.stale) return EXIT_STALE;
    return EXIT_OK;
}

/* ---- CLI & Watch modes ---- */
static BOOL CALLBACK ConsoleCtrlHandler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT) {
        g_ctrl_stop = 1;
        return TRUE;
    }
    return FALSE;
}

static void FormatCliLine(StrBuf *sb, DWORD poll_idx, int multi_poll) {
    BufStr(sb, "poll="); BufU32(sb, poll_idx);
    BufStr(sb, " state=");
    if (g_s.status != ST_OK) {
        BufStr(sb, StatusTok(g_s.status));
        if (g_s.last_win32_err != 0u) { BufStr(sb, " err="); BufU32(sb, g_s.last_win32_err); }
        BufStr(sb, " cooling=firmware");
        BufCrlf(sb);
        return;
    }
    if (g_s.bad_mask != 0u)        BufStr(sb, "range_error");
    else if (g_s.stale)            BufStr(sb, "stale");
    else if (!g_s.seen_advance && !multi_poll) BufStr(sb, (g_s.ok_mask == SMC_VALID_MASK) ? "waiting_confirm" : "waiting_confirm_partial");
    else if (!g_s.seen_advance)    BufStr(sb, "waiting");
    else if (g_s.ok_mask != SMC_VALID_MASK) BufStr(sb, "partial");
    else                           BufStr(sb, "live");

    BufStr(sb, " seq="); BufU32(sb, g_s.seq);
    BufStr(sb, " mask="); BufHex16(sb, g_s.valid_raw);

    BufStr(sb, " batt=");
    if (g_s.bad_mask & B_BATT)      BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_BATT)  { BufU32(sb, g_s.batt_pct); BufCh(sb, '%'); }
    else                            BufStr(sb, "na");

    BufStr(sb, " ac=");
    if (g_s.bad_mask & B_EXT)       BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_EXT)   BufStr(sb, g_s.ext_pwr ? "yes" : "no");
    else                            BufStr(sb, "na");

    BufStr(sb, " chg=");
    if (g_s.bad_mask & B_CHG)       BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_CHG)   BufStr(sb, g_s.charging ? (g_s.ac_draining ? "draining" : "yes") : "no");
    else                            BufStr(sb, "na");

    BufStr(sb, " soc_temp=");
    if (g_s.bad_mask & B_SOC)       BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_SOC)   BufDeciCVal(sb, g_s.soc_dc, " C");
    else                            BufStr(sb, "na");

    BufStr(sb, " batt_temp=");
    if (g_s.bad_mask & B_BTMP)      BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_BTMP)  BufDeciCVal(sb, g_s.batt_dc, " C");
    else                            BufStr(sb, "na");

    BufStr(sb, " fan_policy=");
    if (g_s.bad_mask & B_POL)       BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_POL)   BufStr(sb, FanPolicyTok(g_s.fan_policy));
    else                            BufStr(sb, "na");

    BufStr(sb, " fan0=");
    if (g_s.bad_mask & B_F0)        BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_F0)    { BufU32(sb, g_s.fan0_rpm); if (g_s.ok_mask & B_F0M) { BufCh(sb, '/'); BufU32(sb, g_s.fan0_max); } }
    else                            BufStr(sb, "na");

    BufStr(sb, " fan1=");
    if (g_s.bad_mask & B_F1)        BufStr(sb, "invalid");
    else if (g_s.ok_mask & B_F1)    { BufU32(sb, g_s.fan1_rpm); if (g_s.ok_mask & B_F1M) { BufCh(sb, '/'); BufU32(sb, g_s.fan1_max); } }
    else                            BufStr(sb, "na");

    BufStr(sb, " thermal="); BufStr(sb, ThermalTok(g_s.tg_state));
    BufStr(sb, " batt_alert="); BufStr(sb, BattAlertTok(g_s.batt_alert));
    if (g_s.fans_zero_hot) BufStr(sb, " fans_zero_hot=yes");
    BufStr(sb, " cooling=firmware");
    BufCrlf(sb);
}

static UINT RunCliOrWatch(int is_watch) {
    DWORD limit = is_watch ? (g_cfg.polls_set ? g_cfg.polls : 0u) : (g_cfg.polls_set ? g_cfg.polls : 1u);
    DWORD p = 0u;
    int any_range = 0, any_stale = 0;
    DWORD ok_polls = 0u;

    if (!g_os.supported) {
        (void)WriteStd(STD_ERROR_HANDLE, "GXPSMC: unsupported OS (Windows 2000 SP4 / XP SP3 NT5 required)\r\n");
        return EXIT_UNSUPPORTED;
    }

    if (is_watch) (void)SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    for (;;) {
        char line[512];
        StrBuf sb;
        if (p > 0u) {
            Sleep(g_cfg.interval_ms);
            if (is_watch && g_ctrl_stop) break;
        }
        p++;
        PollSmc();
        if (g_s.status == ST_OK) {
            ok_polls++;
            if (g_s.bad_mask != 0u) any_range = 1;
            if (g_s.stale) any_stale = 1;
        }
        BufInit(&sb, line, (DWORD)sizeof(line));
        FormatCliLine(&sb, p, (limit != 1u) ? 1 : 0);
        if (!WriteAllHandle(GetStdHandle(STD_OUTPUT_HANDLE), sb.buf, sb.len)) {
            if (is_watch) (void)SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
            return EXIT_WRITE_ERR;
        }
        if (limit != 0u && p >= limit) break;
        if (is_watch && g_ctrl_stop) break;
    }

    if (is_watch) (void)SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
    if (any_range) return EXIT_RANGE_ERR;
    if (g_s.status != ST_OK) return StatusToExitCode(g_s.status);
    if (any_stale || (p >= 2u && ok_polls >= 2u && !g_s.seen_advance)) return EXIT_STALE;
    return EXIT_OK;
}

/* ---- Privacy-safe guest report ---- */
static void AppendPollKey(StrBuf *sb, DWORD idx, const char *key) {
    BufStr(sb, "poll."); BufU32(sb, idx); BufCh(sb, '.'); BufStr(sb, key); BufCh(sb, '=');
}

static UINT RunReport(void) {
    StrBuf sb;
    DWORD polls = g_cfg.polls_set ? g_cfg.polls : 3u;
    DWORD t0 = GetTickCount(), p;
    DWORD ok_polls = 0u, drv_err_polls = 0u, ioctl_err_polls = 0u;
    DWORD range_err_polls = 0u, fans_zero_hot_polls = 0u;
    int any_stale = 0, worst_tg = TG_NA, worst_ba = BATT_NA;
    int agg_xc = XC_NA, had_xc = 0, had_xc_no_batt = 0, xc_mis = 0, xc_near = 0;
    const char *state_tok;
    const char *res_tok;
    UINT rc;

    BufInit(&sb, g_report_buf, (DWORD)sizeof(g_report_buf));
    BufStr(&sb, "glassxp_smc_report_version=1"); BufCrlf(&sb);
    BufStr(&sb, "tool=GXPSMC.EXE"); BufCrlf(&sb);
    BufStr(&sb, "privacy=sanitized_no_identifiers"); BufCrlf(&sb);
    BufStr(&sb, "access_mode=read_only_ioctl"); BufCrlf(&sb);
    BufStr(&sb, "cooling_ownership=firmware"); BufCrlf(&sb);
    BufStr(&sb, "os_platform=");
    if (!g_os.valid) BufStr(&sb, "unknown");
    else if (g_os.platform == VER_PLATFORM_WIN32_NT) BufStr(&sb, "win32_nt");
    else if (g_os.platform == VER_PLATFORM_WIN32_WINDOWS) BufStr(&sb, "win32_windows");
    else BufStr(&sb, "other");
    BufCrlf(&sb);
    BufStr(&sb, "os_version="); BufU32(&sb, g_os.major); BufCh(&sb, '.');
    BufU32(&sb, g_os.minor); BufCh(&sb, '.'); BufU32(&sb, g_os.build); BufCrlf(&sb);
    BufStr(&sb, "os_sp="); BufU32(&sb, g_os.sp_major); BufCh(&sb, '.'); BufU32(&sb, g_os.sp_minor); BufCrlf(&sb);
    BufStr(&sb, "os_target="); AppendOsTarget(&sb); BufCrlf(&sb);
    BufStr(&sb, "os_supported="); BufStr(&sb, g_os.supported ? "yes" : "no"); BufCrlf(&sb);
    BufStr(&sb, "arch=");
    if (g_os.arch == PROCESSOR_ARCHITECTURE_INTEL) BufStr(&sb, "x86");
    else if (g_os.arch == PROCESSOR_ARCHITECTURE_AMD64) BufStr(&sb, "x64");
    else BufStr(&sb, "other");
    BufCrlf(&sb);
    BufStr(&sb, "poll_count="); BufU32(&sb, polls); BufCrlf(&sb);
    BufStr(&sb, "poll_interval_ms="); BufU32(&sb, g_cfg.interval_ms); BufCrlf(&sb);

    if (!g_os.supported) {
        BufStr(&sb, "summary.state=unsupported_os"); BufCrlf(&sb);
        BufStr(&sb, "summary.result=UNSUPPORTED_OS"); BufCrlf(&sb);
        rc = EXIT_UNSUPPORTED;
    } else {
        for (p = 1u; p <= polls; p++) {
            DWORD dt_ms = 0u;
            int xc;
            if (p > 1u) {
                Sleep(g_cfg.interval_ms);
                dt_ms = (DWORD)(GetTickCount() - t0);
            }
            PollSmc();
            if (p == 1u) {
                BufStr(&sb, "win32_power_api="); BufStr(&sb, g_s.win32_ok ? "ok" : "failed"); BufCrlf(&sb);
            }

            if (g_s.status == ST_OK) {
                ok_polls++;
                if (g_s.bad_mask != 0u) range_err_polls++;
                if (g_s.stale) any_stale = 1;
                if (g_s.fans_zero_hot) fans_zero_hot_polls++;
            } else if (g_s.status == ST_DRV_MISSING || g_s.status == ST_DRV_DENIED || g_s.status == ST_DRV_OPEN_ERR) {
                drv_err_polls++;
            } else if (g_s.status == ST_IOCTL_FAIL || g_s.status == ST_BAD_IOCTL_LEN) {
                ioctl_err_polls++;
            }
            if (g_s.tg_state > worst_tg) worst_tg = g_s.tg_state;
            if (g_s.batt_alert > worst_ba) worst_ba = g_s.batt_alert;

            xc = EvalCrossCheck();
            if (xc == XC_NA_NO_WIN32_BATT) had_xc_no_batt = 1;
            else if (xc != XC_NA) {
                had_xc = 1;
                if (xc == XC_MISMATCH) xc_mis = 1;
                else if (xc == XC_NEAR) xc_near = 1;
            }

            AppendPollKey(&sb, p, "dt_ms"); BufU32(&sb, dt_ms); BufCrlf(&sb);
            AppendPollKey(&sb, p, "ioctl_status"); BufStr(&sb, StatusTok(g_s.status)); BufCrlf(&sb);
            if (g_s.last_win32_err != 0u) {
                AppendPollKey(&sb, p, "win32_err"); BufU32(&sb, g_s.last_win32_err); BufCrlf(&sb);
            }
            AppendPollKey(&sb, p, "seq"); BufU32(&sb, g_s.seq); BufCrlf(&sb);
            AppendPollKey(&sb, p, "valid_mask"); BufHex16(&sb, g_s.valid_raw); BufCrlf(&sb);
            AppendPollKey(&sb, p, "ok_mask"); BufHex16(&sb, g_s.ok_mask); BufCrlf(&sb);
            AppendPollKey(&sb, p, "bad_mask"); BufHex16(&sb, g_s.bad_mask); BufCrlf(&sb);
            AppendPollKey(&sb, p, "stale"); BufStr(&sb, (g_s.status == ST_OK) ? (g_s.stale ? "yes" : "no") : "na"); BufCrlf(&sb);

            AppendPollKey(&sb, p, "battery_pct");
            if (g_s.bad_mask & B_BATT)      BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_BATT)  BufU32(&sb, g_s.batt_pct);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "external_power");
            if (g_s.bad_mask & B_EXT)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_EXT)   BufStr(&sb, g_s.ext_pwr ? "yes" : "no");
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "charging");
            if (g_s.bad_mask & B_CHG)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_CHG)   BufStr(&sb, g_s.charging ? (g_s.ac_draining ? "draining" : "yes") : "no");
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "fan_policy");
            if (g_s.bad_mask & B_POL)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_POL)   BufStr(&sb, FanPolicyTok(g_s.fan_policy));
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "soc_temp_c");
            if (g_s.bad_mask & B_SOC)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_SOC)   BufDeciCVal(&sb, g_s.soc_dc, NULL);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "battery_temp_c");
            if (g_s.bad_mask & B_BTMP)      BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_BTMP)  BufDeciCVal(&sb, g_s.batt_dc, NULL);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "fan0_rpm");
            if (g_s.bad_mask & B_F0)        BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_F0)    BufU32(&sb, g_s.fan0_rpm);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "fan0_max_rpm");
            if (g_s.bad_mask & B_F0M)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_F0M)   BufU32(&sb, g_s.fan0_max);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "fan1_rpm");
            if (g_s.bad_mask & B_F1)        BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_F1)    BufU32(&sb, g_s.fan1_rpm);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "fan1_max_rpm");
            if (g_s.bad_mask & B_F1M)       BufStr(&sb, "invalid");
            else if (g_s.ok_mask & B_F1M)   BufU32(&sb, g_s.fan1_max);
            else                            BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "thermal_band"); BufStr(&sb, ThermalTok(g_s.tg_state)); BufCrlf(&sb);
            AppendPollKey(&sb, p, "fans_zero_hot"); BufStr(&sb, g_s.fans_zero_hot ? "yes" : "no"); BufCrlf(&sb);
            AppendPollKey(&sb, p, "battery_alert"); BufStr(&sb, BattAlertTok(g_s.batt_alert)); BufCrlf(&sb);

            AppendPollKey(&sb, p, "win32_ac");
            if (!g_s.win32_ok || g_s.win32_ac > 1u) BufStr(&sb, "unknown");
            else BufStr(&sb, g_s.win32_ac ? "online" : "offline");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "win32_battery_pct");
            if (g_s.win32_has_batt) BufU32(&sb, g_s.win32_pct);
            else                    BufStr(&sb, "unknown");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "win32_battery_flags");
            if (g_s.win32_ok) AppendWin32Flags(&sb, g_s.win32_flag);
            else              BufStr(&sb, "unavailable");
            BufCrlf(&sb);

            AppendPollKey(&sb, p, "xcheck"); BufStr(&sb, XcheckTok(xc)); BufCrlf(&sb);
        }

        if (had_xc) agg_xc = xc_mis ? XC_MISMATCH : (xc_near ? XC_NEAR : XC_MATCH);
        else if (had_xc_no_batt) agg_xc = XC_NA_NO_WIN32_BATT;

        if (range_err_polls > 0u) {
            state_tok = "range_error"; res_tok = "RANGE_ERROR"; rc = EXIT_RANGE_ERR;
        } else if (drv_err_polls == polls) {
            state_tok = "driver_unavailable"; res_tok = "DRIVER_UNAVAILABLE"; rc = EXIT_DRV_UNAVAIL;
        } else if (ok_polls == 0u && ioctl_err_polls > 0u) {
            state_tok = "ioctl_error"; res_tok = "IOCTL_ERROR"; rc = EXIT_IOCTL_ERR;
        } else if (ok_polls == 0u) {
            state_tok = "invalid_record"; res_tok = "INVALID_RECORD"; rc = EXIT_INVALID_REC;
        } else if (g_s.status != ST_OK) {
            rc = StatusToExitCode(g_s.status);
            if (rc == EXIT_DRV_UNAVAIL)    { state_tok = "driver_unavailable"; res_tok = "DRIVER_UNAVAILABLE"; }
            else if (rc == EXIT_IOCTL_ERR) { state_tok = "ioctl_error";        res_tok = "IOCTL_ERROR"; }
            else                           { state_tok = "invalid_record";     res_tok = "INVALID_RECORD"; }
        } else if (any_stale || (polls >= 2u && ok_polls >= 2u && !g_s.seen_advance)) {
            state_tok = "stale"; res_tok = "STALE"; rc = EXIT_STALE;
        } else if (g_s.ok_mask != SMC_VALID_MASK) {
            state_tok = (polls >= 2u) ? "partial" : "waiting_confirm_partial";
            res_tok = "PASS_PARTIAL"; rc = EXIT_OK;
        } else {
            state_tok = (polls >= 2u) ? "live" : "waiting_confirm";
            res_tok = "PASS"; rc = EXIT_OK;
        }

        BufStr(&sb, "summary.state="); BufStr(&sb, state_tok); BufCrlf(&sb);
        BufStr(&sb, "summary.ioctl_ok_polls="); BufU32(&sb, ok_polls); BufCh(&sb, '/'); BufU32(&sb, polls); BufCrlf(&sb);
        BufStr(&sb, "summary.seq_advanced=");
        if (ok_polls < 2u) BufStr(&sb, "na");
        else               BufStr(&sb, g_s.seen_advance ? "yes" : "no");
        BufCrlf(&sb);
        BufStr(&sb, "summary.seq_steps="); BufU32(&sb, g_s.seq_steps); BufCrlf(&sb);
        BufStr(&sb, "summary.stale=");
        if (ok_polls == 0u) BufStr(&sb, "na");
        else BufStr(&sb, (any_stale || (polls >= 2u && ok_polls >= 2u && !g_s.seen_advance)) ? "yes" : "no");
        BufCrlf(&sb);
        BufStr(&sb, "summary.range_errors="); BufU32(&sb, range_err_polls); BufCrlf(&sb);
        BufStr(&sb, "summary.worst_thermal_band="); BufStr(&sb, ThermalTok(worst_tg)); BufCrlf(&sb);
        BufStr(&sb, "summary.worst_battery_alert="); BufStr(&sb, BattAlertTok(worst_ba)); BufCrlf(&sb);
        BufStr(&sb, "summary.fans_zero_hot_polls="); BufU32(&sb, fans_zero_hot_polls); BufCrlf(&sb);
        BufStr(&sb, "summary.xcheck="); BufStr(&sb, XcheckTok(agg_xc)); BufCrlf(&sb);
        BufStr(&sb, "summary.result="); BufStr(&sb, res_tok); BufCrlf(&sb);
    }

    if (sb.truncated) return EXIT_WRITE_ERR;

    if (g_cfg.report_to_file) {
        char msg[96];
        StrBuf ms;
        if (!WriteReportFile(g_cfg.report_path, sb.buf, sb.len)) {
            (void)WriteStd(STD_ERROR_HANDLE, "GXPSMC: failed to write report file\r\n");
            return EXIT_WRITE_ERR;
        }
        BufInit(&ms, msg, (DWORD)sizeof(msg));
        BufStr(&ms, "GXPSMC: sanitized report written (exit=");
        BufU32(&ms, rc);
        BufStr(&ms, ")\r\n");
        (void)WriteAllHandle(GetStdHandle(STD_OUTPUT_HANDLE), ms.buf, ms.len);
        return rc;
    }

    if (!WriteAllHandle(GetStdHandle(STD_OUTPUT_HANDLE), sb.buf, sb.len))
        return EXIT_WRITE_ERR;
    return rc;
}

/* ---- GUI & System Tray Monitor ---- */
static void PaintBox(HDC hdc, const RECT *r, COLORREF c, int frame) {
    HBRUSH br = CreateSolidBrush(c);
    if (br) {
        if (frame) FrameRect(hdc, r, br);
        else       FillRect(hdc, r, br);
        DeleteObject(br);
    }
}

static void DrawRow(HDC hdc, int idx, const char *lbl, const char *val, COLORREF vc) {
    int y = 44 + idx * 24;
    RECT rl = { 22, y, 158, y + 22 }, rv = { 162, y, CLIENT_W - 22, y + 22 };
    SetTextColor(hdc, RGB(0, 0, 0));
    DrawTextA(hdc, lbl, -1, &rl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SetTextColor(hdc, vc);
    DrawTextA(hdc, val, -1, &rv, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (idx < 10) {
        RECT sep = { 20, y + 23, CLIENT_W - 20, y + 24 };
        PaintBox(hdc, &sep, RGB(192, 192, 192), 0);
    }
}

static void DrawScalar(HDC hdc, int idx, const char *lbl, WORD bit, int kind, int val) {
    static const char * const pol[3] = { "Unknown", "Automatic", "Boost" };
    char buf[64];
    StrBuf sb;
    COLORREF vc = RGB(0, 0, 0);
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    if (g_s.bad_mask & bit)        { BufStr(&sb, "Invalid"); vc = RGB(128, 0, 0); }
    else if (!(g_s.ok_mask & bit)) { BufStr(&sb, "Unavailable"); vc = RGB(128, 128, 128); }
    else {
        if (kind == 0) {
            BufU32(&sb, (DWORD)val); BufCh(&sb, '%');
            if (!g_s.stale) {
                if (g_s.batt_alert == BATT_CRIT)      { BufStr(&sb, " [CRITICAL]"); vc = RGB(128, 0, 0); }
                else if (g_s.batt_alert == BATT_LOW)  { BufStr(&sb, " [LOW]"); vc = RGB(128, 0, 0); }
                else if (val <= (int)BATT_LOW_PCT)    { BufStr(&sb, " (AC)"); }
            }
        } else if (kind == 1) {
            BufStr(&sb, val ? "Yes" : "No");
            if (bit == B_CHG && !g_s.stale && val && g_s.ac_draining) {
                BufStr(&sb, " (draining)"); vc = RGB(128, 0, 0);
            }
        } else if (kind == 2) {
            BufStr(&sb, pol[val]);
        } else {
            BufDeciCVal(&sb, val, " C");
            if (bit == B_SOC && !g_s.stale && val >= 850) {
                if (val >= 950) BufStr(&sb, " [HOT]");
                vc = RGB(128, 0, 0);
            }
        }
        if (g_s.stale) { BufStr(&sb, " [STALE]"); vc = RGB(128, 0, 0); }
    }
    DrawRow(hdc, idx, lbl, sb.buf, vc);
}

static void DrawFan(HDC hdc, int idx, const char *lbl, WORD rb, WORD mb, WORD rpm, WORD mx) {
    int rs = (g_s.bad_mask & rb) ? 2 : ((g_s.ok_mask & rb) ? 1 : 0);
    int ms = (g_s.bad_mask & mb) ? 2 : ((g_s.ok_mask & mb) ? 1 : 0);
    char buf[64];
    StrBuf sb;
    COLORREF vc;
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    if (rs == 0 && ms == 0)      { BufStr(&sb, "Unavailable"); vc = RGB(128, 128, 128); }
    else if (rs == 2 && ms != 1) { BufStr(&sb, "Invalid"); vc = RGB(128, 0, 0); }
    else {
        if (rs == 1 && ms == 1) { BufU32(&sb, rpm); BufStr(&sb, " / "); BufU32(&sb, mx); BufStr(&sb, " RPM"); }
        else {
            if (rs == 1) { BufU32(&sb, rpm); BufStr(&sb, " RPM"); }
            else BufStr(&sb, (rs == 2) ? "Invalid" : "N/A");
            BufStr(&sb, " (max ");
            if (ms == 1) { BufU32(&sb, mx); if (rs != 1) BufStr(&sb, " RPM"); }
            else BufStr(&sb, (ms == 2) ? "Invalid" : "N/A");
            BufCh(&sb, ')');
        }
        if (g_s.stale && (rs == 1 || ms == 1)) BufStr(&sb, " [STALE]");
        vc = (rs == 2 || ms == 2 || g_s.stale || (g_s.fans_zero_hot && rs == 1 && rpm == 0u))
             ? RGB(128, 0, 0) : ((rs == 1) ? RGB(0, 0, 0) : RGB(128, 128, 128));
    }
    DrawRow(hdc, idx, lbl, sb.buf, vc);
}

static void DrawThermalBandRow(HDC hdc, int idx) {
    char buf[64];
    StrBuf sb;
    COLORREF vc = RGB(128, 128, 128);
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    if (g_s.tg_state == TG_OFF) {
        BufStr(&sb, "Below 85 C (firmware owns cooling)"); vc = RGB(0, 0, 0);
    } else if (g_s.tg_state == TG_UNCERTAIN) {
        BufStr(&sb, "Hysteresis (80-85 C)"); vc = RGB(128, 128, 0);
    } else if (g_s.tg_state == TG_HIGH) {
        BufStr(&sb, g_s.fans_zero_hot ? "High (0 RPM!)" : "High (85-95 C)");
        vc = RGB(128, 0, 0);
    } else if (g_s.tg_state == TG_VERY_HIGH) {
        BufStr(&sb, g_s.fans_zero_hot ? "Very high (0 RPM!)" : "Very high (95+ C)");
        vc = RGB(128, 0, 0);
    } else if (g_s.tg_state == TG_HELD_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
        BufStr(&sb, (g_s.tg_state == TG_HELD_VERY_HIGH) ? "Held (very high, " : "Held (high, ");
        if (g_s.tg_hold_reason == TG_HOLD_STALE)         BufStr(&sb, "stale)");
        else if (g_s.tg_hold_reason == TG_HOLD_NOSENSOR) BufStr(&sb, "no sensor)");
        else if (g_s.fans_zero_hot)                      BufStr(&sb, ">80 C, 0 RPM!)");
        else                                             BufStr(&sb, ">80 C)");
        vc = RGB(128, 0, 0);
    } else {
        BufStr(&sb, "Unavailable");
    }
    DrawRow(hdc, idx, "Temperature band", sb.buf, vc);
}

static void DrawPowerRow(HDC hdc, int idx) {
    char buf[64];
    StrBuf sb;
    COLORREF vc = RGB(0, 0, 0);
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    if (g_s.last_evt == EVT_SUSPENDING) {
        BufStr(&sb, "Suspending..."); vc = RGB(0, 0, 128);
    } else if (g_s.last_evt == EVT_RESUMED) {
        BufStr(&sb, "Resumed #"); BufU32(&sb, g_s.resume_cnt);
        BufStr(&sb, g_s.win32_has_batt ? " | Win32 ok" : (g_s.win32_no_batt ? " | Win32 no batt" : " | Win32 N/A"));
    } else if (g_s.last_evt == EVT_SUSPEND_DENIED) {
        BufStr(&sb, "Suspend denied #"); BufU32(&sb, g_s.suspend_denied_cnt); vc = RGB(128, 128, 0);
    } else if (g_s.last_evt == EVT_BATT_LOW) {
        BufStr(&sb, "Low batt evt #"); BufU32(&sb, g_s.low_evt_cnt); vc = RGB(128, 0, 0);
    } else if (g_s.last_evt == EVT_STATUS) {
        BufStr(&sb, "Power change #"); BufU32(&sb, g_s.status_evt_cnt);
        BufStr(&sb, g_s.win32_has_batt ? " | Win32 ok" : (g_s.win32_no_batt ? " | Win32 no batt" : " | Win32 N/A"));
    } else {
        if (g_s.win32_has_batt)     BufStr(&sb, "Win32 ok | Cooling: Firmware");
        else if (g_s.win32_no_batt) { BufStr(&sb, "Win32 no batt | Cooling: Firmware"); vc = RGB(128, 128, 0); }
        else                        { BufStr(&sb, "Win32 N/A | Cooling: Firmware"); vc = RGB(128, 128, 128); }
    }
    DrawRow(hdc, idx, "Power / NT5", sb.buf, vc);
}

static void DrawOsRow(HDC hdc, int idx) {
    char buf[64];
    StrBuf sb;
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    AppendOsTarget(&sb);
    BufStr(&sb, " (NT ");
    BufU32(&sb, g_os.major); BufCh(&sb, '.'); BufU32(&sb, g_os.minor);
    BufCh(&sb, '.'); BufU32(&sb, g_os.build);
    BufStr(&sb, ") | Read-only IOCTL");
    DrawRow(hdc, idx, "Guest target", sb.buf, RGB(0, 0, 0));
}

static void UpdateWindowTitle(HWND hwnd) {
    char buf[96];
    StrBuf sb;
    BufInit(&sb, buf, (DWORD)sizeof(buf));
    BufStr(&sb, APP_TITLE);
    if (g_s.status != ST_OK) {
        BufStr(&sb, " - UNAVAILABLE");
    } else if (g_s.stale) {
        BufStr(&sb, " - STALE");
    } else if (g_s.bad_mask != 0u) {
        BufStr(&sb, " - RANGE ERROR");
    } else if (g_s.batt_alert == BATT_CRIT) {
        BufStr(&sb, " - CRITICAL ");
        if (g_s.ok_mask & B_BATT) { BufU32(&sb, g_s.batt_pct); BufCh(&sb, '%'); }
        else BufStr(&sb, "BATTERY");
    } else if (g_s.batt_alert == BATT_LOW) {
        BufStr(&sb, " - LOW BATTERY ");
        if (g_s.ok_mask & B_BATT) { BufU32(&sb, g_s.batt_pct); BufCh(&sb, '%'); }
    } else if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) {
        BufStr(&sb, " - VERY HIGH TEMP");
    } else if (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH) {
        BufStr(&sb, " - HIGH TEMP");
    }
    if (!StrEq(buf, g_title_cache)) {
        StrCopyBounded(g_title_cache, (DWORD)sizeof(g_title_cache), buf);
        SetWindowTextA(hwnd, buf);
    }
}

static void PaintWindow(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    HFONT fnt;
    HGDIOBJ oldf;
    RECT cli, card = { 12, 38, CLIENT_W - 12, 312 }, foot = { 12, 320, CLIENT_W - 12, 346 };
    COLORREF bg = RGB(128, 0, 0), fg = RGB(255, 255, 255);
    char txt[96];
    StrBuf sb;
    int tg_high = (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH);
    int tg_med  = (g_s.tg_state == TG_HIGH || g_s.tg_state == TG_HELD_HIGH);
    if (!hdc) return;

    fnt = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (!fnt) fnt = (HFONT)GetStockObject(SYSTEM_FONT);
    oldf = fnt ? SelectObject(hdc, fnt) : NULL;
    SetBkMode(hdc, TRANSPARENT);
    GetClientRect(hwnd, &cli);
    PaintBox(hdc, &cli, RGB(192, 192, 192), 0);

    BufInit(&sb, txt, (DWORD)sizeof(txt));
    if (g_s.status != ST_OK) {
        BufStr(&sb, "UNAVAILABLE: ");
        BufStr(&sb, StatusHuman(g_s.status));
        if ((g_s.status == ST_NO_FIELDS || g_s.status == ST_UNSTABLE) && (tg_high || tg_med))
            BufStr(&sb, " (TEMP HELD)");
    } else if (g_s.stale) {
        if (g_s.bad_mask) {
            BufStr(&sb, "STALE + RANGE ERROR ("); BufU32(&sb, g_s.age_sec); BufStr(&sb, "s)");
        } else if (tg_high || tg_med) {
            BufStr(&sb, "STALE ("); BufU32(&sb, g_s.age_sec); BufStr(&sb, "s) + TEMP BAND HELD");
        } else {
            BufStr(&sb, "STALE: Unchanged "); BufU32(&sb, g_s.age_sec); BufCh(&sb, 's');
        }
    } else if (g_s.bad_mask) {
        BufStr(&sb, "RANGE ERROR: Invalid field value");
    } else if (!g_s.seen_advance) {
        bg = RGB(0, 0, 128);
        BufStr(&sb, g_s.resumed_wait ? "WAITING: Resumed sample (" : "WAITING: Initial sample (");
        BufU32(&sb, g_s.age_sec); BufStr(&sb, "s)");
    } else if (g_s.batt_alert == BATT_CRIT) {
        BufStr(&sb, "CRITICAL BATTERY");
        if (g_s.ok_mask & B_BATT) { BufStr(&sb, " ("); BufU32(&sb, g_s.batt_pct); BufStr(&sb, "%)"); }
        BufStr(&sb, " - Plug in AC");
    } else if (tg_high) {
        if (g_s.batt_alert == BATT_LOW) BufStr(&sb, "VERY HIGH TEMP + LOW BATTERY");
        else if (g_s.fans_zero_hot)     BufStr(&sb, "VERY HIGH TEMP + 0 RPM FANS");
        else                            BufStr(&sb, "VERY HIGH TEMPERATURE");
    } else if (g_s.batt_alert == BATT_LOW) {
        bg = RGB(255, 255, 0); fg = RGB(0, 0, 0);
        if (tg_med) BufStr(&sb, "LOW BATTERY + HIGH TEMP");
        else {
            BufStr(&sb, "LOW BATTERY");
            if (g_s.ok_mask & B_BATT) { BufStr(&sb, " ("); BufU32(&sb, g_s.batt_pct); BufStr(&sb, "%)"); }
            BufStr(&sb, " - Plug in AC");
        }
    } else if (tg_med) {
        bg = RGB(255, 255, 0); fg = RGB(0, 0, 0);
        BufStr(&sb, g_s.fans_zero_hot ? "HIGH TEMP + 0 RPM FANS" : "HIGH TEMPERATURE");
    } else if (g_s.ok_mask != SMC_VALID_MASK) {
        bg = RGB(255, 255, 0); fg = RGB(0, 0, 0);
        BufStr(&sb, "LIVE (PARTIAL)");
    } else {
        bg = RGB(0, 128, 0);
        BufStr(&sb, "LIVE");
    }
    PaintBox(hdc, &g_banner_rc, bg, 0);
    SetTextColor(hdc, fg);
    DrawTextA(hdc, sb.buf, -1, &g_banner_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    PaintBox(hdc, &card, RGB(255, 255, 255), 0);
    PaintBox(hdc, &card, RGB(128, 128, 128), 1);
    DrawScalar(hdc, 0, "Battery",          B_BATT, 0, g_s.batt_pct);
    DrawScalar(hdc, 1, "External power",   B_EXT,  1, g_s.ext_pwr);
    DrawScalar(hdc, 2, "Charging",         B_CHG,  1, g_s.charging);
    DrawScalar(hdc, 3, "SoC temp",         B_SOC,  3, g_s.soc_dc);
    DrawScalar(hdc, 4, "Battery temp",     B_BTMP, 3, g_s.batt_dc);
    DrawScalar(hdc, 5, "Fan policy",       B_POL,  2, g_s.fan_policy);
    DrawFan(hdc,    6, "Fan 0", B_F0, B_F0M, g_s.fan0_rpm, g_s.fan0_max);
    DrawFan(hdc,    7, "Fan 1", B_F1, B_F1M, g_s.fan1_rpm, g_s.fan1_max);
    DrawThermalBandRow(hdc, 8);
    DrawPowerRow(hdc, 9);
    DrawOsRow(hdc, 10);

    PaintBox(hdc, &foot, RGB(255, 255, 255), 0);
    PaintBox(hdc, &foot, RGB(128, 128, 128), 1);
    BufInit(&sb, txt, (DWORD)sizeof(txt));
    BufStr(&sb, "\\\\.\\GlassXP | Seq:");
    if (g_s.status == ST_OK) {
        BufU32(&sb, g_s.seq);
        BufStr(&sb, " | Age:"); BufU32(&sb, g_s.age_sec); BufStr(&sb, "s | ");
        BufHex16(&sb, g_s.valid_raw);
    } else {
        BufStr(&sb, "-- | Read-only | Firmware cooling");
    }
    SetTextColor(hdc, RGB(0, 0, 0));
    DrawTextA(hdc, sb.buf, -1, &foot, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldf) SelectObject(hdc, oldf);
    EndPaint(hwnd, &ps);
}

/* Monochrome 16x16 tray icon (battery gauge, thermal sensor, or alert). */
static HICON CreateTelemetryIcon(int kind, unsigned int pct) {
    BYTE mask[32], pixels[32];
    unsigned int y;
    unsigned int fill = (pct <= 100u) ? ((pct * 10u + 50u) / 100u) : 0u;
    for (y = 0u; y < 16u; y++) {
        WORD body = 0u, white = 0u;
        if (kind == 0) {
            /* Battery gauge */
            body = (y >= 3u && y <= 12u) ? 0xFFFCu : 0u;
            if (y >= 6u && y <= 9u) body |= 0x0003u;
            if (y >= 4u && y <= 11u) white = 0x7FF8u;
            if (y >= 5u && y <= 10u && fill != 0u)
                white = (WORD)(white & (WORD)~(((1u << fill) - 1u) << (14u - fill)));
        } else if (kind == 1) {
            /* Thermometer / desktop thermal icon */
            if (y >= 1u && y <= 9u) { body = 0x07E0u; white = (y >= 2u && y <= 9u) ? 0x0180u : 0u; }
            else if (y >= 10u && y <= 14u) { body = 0x1FF8u; white = (y >= 11u && y <= 13u) ? 0x03C0u : 0u; }
        } else {
            /* Alert / unavailable outline with '!' */
            if (y >= 1u && y <= 14u) {
                body = 0x7FFEu;
                if (y >= 2u && y <= 13u) white = 0x3FFCu;
                if ((y >= 4u && y <= 9u) || y == 11u) white = (WORD)(white & (WORD)~0x0180u);
            }
        }
        mask[2u * y]      = (BYTE)~(body >> 8);
        mask[2u * y + 1u] = (BYTE)~body;
        pixels[2u * y]    = (BYTE)(white >> 8);
        pixels[2u * y + 1u] = (BYTE)white;
    }
    return CreateIcon(GetModuleHandleA(NULL), 16, 16, 1, 1, mask, pixels);
}

static void RemoveTrayIcon(void) {
    if (g_tray_present) Shell_NotifyIconA(NIM_DELETE, &g_tray);
    g_tray_present = 0;
    g_tray_icon_kind = -1;
    g_tray_icon_pct = 0xFFFFu;
    if (g_tray.hIcon) DestroyIcon(g_tray.hIcon);
    g_tray.hIcon = NULL;
}

static void BuildTrayTooltip(char dst[64]) {
    StrBuf sb;
    BufInit(&sb, dst, 64u);
    BufStr(&sb, "GXP SMC: ");
    if (g_s.status != ST_OK) {
        BufStr(&sb, "UNAVAILABLE (");
        BufStr(&sb, (g_s.status == ST_DRV_MISSING || g_s.status == ST_DRV_DENIED ||
                     g_s.status == ST_DRV_OPEN_ERR) ? "driver)" : "record)");
        return;
    }
    if (g_s.stale) {
        BufStr(&sb, "STALE ("); BufU32(&sb, g_s.age_sec); BufStr(&sb, "s)");
        return;
    }
    if (g_s.bad_mask != 0u) {
        BufStr(&sb, "RANGE ERROR");
        return;
    }
    if (!g_s.seen_advance) {
        BufStr(&sb, "WAITING (seq "); BufU32(&sb, g_s.seq); BufCh(&sb, ')');
        return;
    }
    if (g_s.ok_mask & B_BATT) {
        BufU32(&sb, g_s.batt_pct); BufCh(&sb, '%');
        if (g_s.batt_alert == BATT_CRIT)      BufStr(&sb, " CRIT");
        else if (g_s.batt_alert == BATT_LOW)  BufStr(&sb, " LOW");
        else if ((g_s.ok_mask & B_CHG) && g_s.charging) BufStr(&sb, " chg");
        else if ((g_s.ok_mask & B_EXT) && g_s.ext_pwr)  BufStr(&sb, " AC");
    }
    if (g_s.ok_mask & B_SOC) {
        if (g_s.ok_mask & B_BATT) BufStr(&sb, " | ");
        BufDeciCVal(&sb, g_s.soc_dc, "C");
        if (g_s.tg_state == TG_VERY_HIGH || g_s.tg_state == TG_HELD_VERY_HIGH) BufStr(&sb, " HOT");
    }
    if ((g_s.ok_mask & (B_F0 | B_F1)) != 0u) {
        if ((g_s.ok_mask & (B_BATT | B_SOC)) != 0u) BufStr(&sb, " | ");
        if (g_s.ok_mask & B_F0) BufU32(&sb, g_s.fan0_rpm);
        if ((g_s.ok_mask & (B_F0 | B_F1)) == (B_F0 | B_F1)) BufCh(&sb, '/');
        if (g_s.ok_mask & B_F1) BufU32(&sb, g_s.fan1_rpm);
        BufStr(&sb, " RPM");
    }
}

static void UpdateTrayIcon(HWND hwnd) {
    char tip[64];
    int icon_kind, need_icon;
    unsigned int pct = 0u;

    if (g_cfg.fallback_tray && g_s.win32_has_batt) {
        RemoveTrayIcon();
        return;
    }
    if (!FindWindowA("Shell_TrayWnd", NULL)) {
        RemoveTrayIcon();
        return;
    }

    if (g_s.status != ST_OK || g_s.stale || g_s.bad_mask != 0u) {
        icon_kind = 2;
    } else if (g_s.ok_mask & B_BATT) {
        icon_kind = 0;
        pct = g_s.batt_pct;
    } else {
        icon_kind = 1;
    }

    BuildTrayTooltip(tip);
    need_icon = (!g_tray.hIcon || icon_kind != g_tray_icon_kind || pct != g_tray_icon_pct);
    if (g_tray_present && !need_icon && StrEq(tip, g_tray.szTip)) {
        return;
    }

    if (need_icon) {
        HICON icon = CreateTelemetryIcon(icon_kind, pct);
        if (!icon) {
            RemoveTrayIcon();
            return;
        }
        if (g_tray.hIcon) DestroyIcon(g_tray.hIcon);
        g_tray.hIcon = icon;
        g_tray_icon_kind = icon_kind;
        g_tray_icon_pct = pct;
    }

    /* V1 NOTIFYICONDATAA (64-byte szTip, 88 bytes on x86) works on Win2000 SP4 & XP SP3. */
    g_tray.cbSize = FIELD_OFFSET(NOTIFYICONDATAA, szTip) + 64u;
    g_tray.hWnd = hwnd;
    g_tray.uID = 1u;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAY;
    StrCopyBounded(g_tray.szTip, 64u, tip);

    if (!Shell_NotifyIconA(g_tray_present ? NIM_MODIFY : NIM_ADD, &g_tray)) {
        RemoveTrayIcon();
        return;
    }
    g_tray_present = 1;
}

static void RefreshGui(HWND hwnd) {
    PollSmc();
    UpdateTrayIcon(hwnd);
    UpdateWindowTitle(hwnd);
}

static void HandlePowerBroadcast(HWND hwnd, WPARAM wp) {
    if (wp == PBT_APMQUERYSUSPEND || wp == PBT_APMQUERYSTANDBY) return;
    if (wp == PBT_APMQUERYSUSPENDFAILED || wp == PBT_APMQUERYSTANDBYFAILED) {
        g_s.suspended = 0;
        g_s.suspend_denied_cnt++;
        g_s.last_evt = EVT_SUSPEND_DENIED;
        SetTimer(hwnd, TIMER_POLL, g_cfg.interval_ms, NULL);
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    if (wp == PBT_APMSUSPEND || wp == PBT_APMSTANDBY) {
        g_s.suspended = 1;
        g_s.resumed_wait = 0;
        g_s.last_evt = EVT_SUSPENDING;
        InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    if (wp == PBT_APMRESUMECRITICAL || wp == PBT_APMRESUMESUSPEND ||
        wp == PBT_APMRESUMESTANDBY  || wp == PBT_APMRESUMEAUTOMATIC) {
        g_s.suspended = 0;
        g_s.resume_cnt++;
        g_s.last_evt = EVT_RESUMED;
        SetTimer(hwnd, TIMER_POLL, g_cfg.interval_ms, NULL);
        /* Grant a single 10s grace window per wake; paired resume events do not reset it again. */
        if (g_s.has_seq && !g_s.resumed_wait) {
            g_s.last_tick = GetTickCount();
            g_s.stale = 0;
            g_s.age_sec = 0u;
            g_s.seen_advance = 0;
            g_s.resumed_wait = 1;
        }
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    if (wp == PBT_APMBATTERYLOW) {
        g_s.pbt_batt_low = 1;
        g_s.low_evt_cnt++;
        g_s.last_evt = EVT_BATT_LOW;
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return;
    }
    if (wp == PBT_APMPOWERSTATUSCHANGE) {
        g_s.status_evt_cnt++;
        g_s.last_evt = EVT_STATUS;
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

static void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    POINT pt;
    UINT cmd;
    if (!menu) return;
    AppendMenuA(menu, MF_STRING, IDM_TOGGLE, IsWindowVisible(hwnd) ? "Hide Monitor" : "Show Monitor");
    AppendMenuA(menu, MF_STRING, IDM_REFRESH, "Refresh Now");
    AppendMenuA(menu, MF_SEPARATOR, 0u, NULL);
    AppendMenuA(menu, MF_STRING, IDM_EXIT, "Exit");
    SetForegroundWindow(hwnd);
    GetCursorPos(&pt);
    cmd = (UINT)TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_NONOTIFY | TPM_RETURNCMD,
                               pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    PostMessageA(hwnd, WM_NULL, 0u, 0);
    if (cmd == IDM_TOGGLE) {
        if (IsWindowVisible(hwnd)) {
            ShowWindow(hwnd, SW_HIDE);
        } else {
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
    } else if (cmd == IDM_REFRESH) {
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
    } else if (cmd == IDM_EXIT) {
        DestroyWindow(hwnd);
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CREATE) {
        g_taskbar_created = RegisterWindowMessageA("TaskbarCreated");
        RefreshGui(hwnd);
        SetTimer(hwnd, TIMER_POLL, g_cfg.interval_ms, NULL);
        return 0;
    }
    if (g_taskbar_created != 0u && msg == g_taskbar_created) {
        g_tray_present = 0;
        UpdateTrayIcon(hwnd);
        return 0;
    }
    if (msg == WM_TRAY) {
        if (lp == (LPARAM)WM_LBUTTONUP) {
            if (IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_HIDE);
            } else {
                ShowWindow(hwnd, SW_SHOWNORMAL);
                SetForegroundWindow(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        if (lp == (LPARAM)WM_RBUTTONUP) {
            ShowTrayMenu(hwnd);
            return 0;
        }
        return 0;
    }
    if (msg == WM_TIMER && wp == TIMER_POLL) {
        RefreshGui(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    if (msg == WM_POWERBROADCAST) {
        HandlePowerBroadcast(hwnd, wp);
        /* Always pass through to DefWindowProcA so NT5 power broadcasts are never vetoed. */
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
    if (msg == WM_PAINT)      { PaintWindow(hwnd); return 0; }
    if (msg == WM_ERASEBKGND) { return 1; }
    if (msg == WM_CLOSE) {
        if (g_cfg.mode == MODE_TRAY && g_tray_present) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_QUERYENDSESSION) { return TRUE; }
    if (msg == WM_ENDSESSION) {
        if (wp) {
            g_s.ending_session = 1;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        KillTimer(hwnd, TIMER_POLL);
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static UINT RunGuiOrTray(void) {
    HINSTANCE hi = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    RECT wr = { 0, 0, CLIENT_W, CLIENT_H };
    MSG msg;
    HWND hw, existing;
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    int ww, wh, sw, sh;

    if (!g_os.supported) {
        (void)WriteStd(STD_ERROR_HANDLE, "GXPSMC: unsupported OS (Windows 2000 SP4 / XP SP3 NT5 required)\r\n");
        return EXIT_UNSUPPORTED;
    }

    /* Single-instance check for GUI/tray only; never blocks concurrent CLI/report runs. */
    existing = FindWindowA(APP_CLASS, NULL);
    if (existing) {
        ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return EXIT_OK;
    }

    /* Detach console in GUI/tray mode so Explorer/Startup launches leave no console window. */
    (void)FreeConsole();

    ZeroBytes(&wc, (DWORD)sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = APP_CLASS;
    if (!RegisterClassA(&wc)) return EXIT_IOCTL_ERR;

    AdjustWindowRectEx(&wr, st, FALSE, 0);
    ww = (int)(wr.right - wr.left);
    wh = (int)(wr.bottom - wr.top);
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    hw = CreateWindowExA(0, APP_CLASS, APP_TITLE, st,
        (sw > ww) ? ((sw - ww) / 2) : 0, (sh > wh) ? ((sh - wh) / 2) : 0,
        ww, wh, NULL, NULL, hi, NULL);
    if (!hw) return EXIT_IOCTL_ERR;

    if (g_cfg.mode == MODE_TRAY && g_tray_present) {
        ShowWindow(hw, SW_HIDE);
    } else {
        ShowWindow(hw, SW_SHOWNORMAL);
        UpdateWindow(hw);
    }

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return EXIT_OK;
}

/* ---- Bounded Win32 command-line parser (zero CRT) ---- */
static int NextArg(const char **pp, char *dst, DWORD cap, int *overflow) {
    const char *p = *pp;
    DWORD n = 0u;
    int in_quote = 0;

    *overflow = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { *pp = p; return 0; }

    while (*p) {
        if (*p == '"') {
            in_quote = !in_quote;
            p++;
            continue;
        }
        if (!in_quote && (*p == ' ' || *p == '\t')) break;
        if (n + 1u < cap) {
            dst[n++] = *p;
        } else {
            *overflow = 1;
        }
        p++;
    }
    dst[n] = '\0';
    *pp = p;
    return 1;
}

static int SetModeUnique(int m) {
    if (g_cfg.mode != MODE_UNSET && g_cfg.mode != m) return 0;
    g_cfg.mode = m;
    return 1;
}

static int ParseArgs(const char *cmdline) {
    const char *p = cmdline ? cmdline : "";
    char tok[PATH_BUF_CAP];
    int ov = 0, report_seen = 0;

    g_cfg.mode = MODE_UNSET;
    g_cfg.interval_ms = DEFAULT_POLL_MS;
    g_cfg.polls = 1u;
    g_cfg.polls_set = 0;
    g_cfg.fallback_tray = 0;
    g_cfg.report_to_file = 0;
    g_cfg.report_path[0] = '\0';

    /* Skip argv[0] (executable path). */
    (void)NextArg(&p, tok, (DWORD)sizeof(tok), &ov);

    while (NextArg(&p, tok, (DWORD)sizeof(tok), &ov)) {
        const char *flag = tok;
        if (ov) return 0;
        if (flag[0] == '-' && flag[1] == '-') flag += 2;
        else if (flag[0] == '-' || flag[0] == '/') flag += 1;
        else return 0;

        if (StrEqI(flag, "help") || StrEqI(flag, "h") || StrEqI(flag, "?")) {
            if (!SetModeUnique(MODE_HELP)) return 0;
        } else if (StrEqI(flag, "version") || StrEqI(flag, "v")) {
            if (!SetModeUnique(MODE_VERSION)) return 0;
        } else if (StrEqI(flag, "gui") || StrEqI(flag, "window")) {
            if (!SetModeUnique(MODE_GUI)) return 0;
        } else if (StrEqI(flag, "tray")) {
            if (!SetModeUnique(MODE_TRAY)) return 0;
        } else if (StrEqI(flag, "fallback-tray")) {
            g_cfg.fallback_tray = 1;
        } else if (StrEqI(flag, "cli") || StrEqI(flag, "status") || StrEqI(flag, "once")) {
            if (!SetModeUnique(MODE_CLI)) return 0;
        } else if (StrEqI(flag, "watch")) {
            if (!SetModeUnique(MODE_WATCH)) return 0;
        } else if (StrEqI(flag, "report")) {
            const char *save = p;
            char nxt[PATH_BUF_CAP];
            int nov = 0;
            if (report_seen || !SetModeUnique(MODE_REPORT)) return 0;
            report_seen = 1;
            if (NextArg(&p, nxt, (DWORD)sizeof(nxt), &nov)) {
                if (nov) return 0;
                if (StrEq(nxt, "-")) {
                    g_cfg.report_to_file = 0;
                } else if (nxt[0] == '-' || nxt[0] == '/') {
                    p = save; /* Next token is another option, not a path. */
                } else {
                    g_cfg.report_to_file = 1;
                    StrCopyBounded(g_cfg.report_path, PATH_BUF_CAP, nxt);
                }
            }
        } else if (StrPrefixI(flag, "report=") || StrPrefixI(flag, "report:")) {
            const char *val = flag + 7;
            if (report_seen || !SetModeUnique(MODE_REPORT) || !*val) return 0;
            report_seen = 1;
            if (StrEq(val, "-")) {
                g_cfg.report_to_file = 0;
            } else {
                g_cfg.report_to_file = 1;
                StrCopyBounded(g_cfg.report_path, PATH_BUF_CAP, val);
            }
        } else if (StrEqI(flag, "polls") || StrEqI(flag, "count")) {
            char val[32];
            int vov = 0;
            if (!NextArg(&p, val, (DWORD)sizeof(val), &vov) || vov) return 0;
            if (!ParseU32Bounded(val, 1u, MAX_POLL_COUNT, &g_cfg.polls)) return 0;
            g_cfg.polls_set = 1;
        } else if (StrPrefixI(flag, "polls=") || StrPrefixI(flag, "polls:")) {
            if (!ParseU32Bounded(flag + 6, 1u, MAX_POLL_COUNT, &g_cfg.polls)) return 0;
            g_cfg.polls_set = 1;
        } else if (StrEqI(flag, "interval")) {
            char val[32];
            int vov = 0;
            if (!NextArg(&p, val, (DWORD)sizeof(val), &vov) || vov) return 0;
            if (!ParseU32Bounded(val, MIN_POLL_MS, MAX_POLL_MS, &g_cfg.interval_ms)) return 0;
        } else if (StrPrefixI(flag, "interval=") || StrPrefixI(flag, "interval:")) {
            if (!ParseU32Bounded(flag + 9, MIN_POLL_MS, MAX_POLL_MS, &g_cfg.interval_ms)) return 0;
        } else {
            return 0;
        }
    }

    if (g_cfg.mode == MODE_UNSET) g_cfg.mode = MODE_GUI;
    if (g_cfg.mode == MODE_REPORT && g_cfg.polls_set && g_cfg.polls > MAX_REPORT_POLLS) return 0;
    return 1;
}

static UINT PrintHelp(void) {
    static const char kHelp[] =
        "GlassXP SMC Telemetry Tool (GXPSMC.EXE) - Windows 2000 SP4 / XP SP3 x86\r\n"
        "Read-only G9SM telemetry via \\\\.\\GlassXP (firmware owns cooling).\r\n"
        "\r\n"
        "Usage:\r\n"
        "  GXPSMC.EXE [--gui | --tray] [--fallback-tray] [--interval MS]\r\n"
        "  GXPSMC.EXE --cli [--polls N] [--interval MS]\r\n"
        "  GXPSMC.EXE --watch [--polls N] [--interval MS]\r\n"
        "  GXPSMC.EXE --report [PATH|-] [--polls N] [--interval MS]\r\n"
        "  GXPSMC.EXE --version | --help\r\n"
        "\r\n"
        "Exit codes: 0=ok 2=usage 3=driver_unavail 4=ioctl_err 5=invalid_record\r\n"
        "            6=range_err 7=stale 8=write_err 10=unsupported_os\r\n";
    return WriteStd(STD_OUTPUT_HANDLE, kHelp) ? EXIT_OK : EXIT_WRITE_ERR;
}

void __attribute__((noreturn)) entry(void) {
    UINT rc;

    ResetAllState();
    DetectOs();

    if (!ParseArgs(GetCommandLineA())) {
        (void)WriteStd(STD_ERROR_HANDLE, "GXPSMC: invalid arguments (run with --help)\r\n");
        ExitProcess(EXIT_USAGE);
    }

    if (g_cfg.mode == MODE_HELP) {
        rc = PrintHelp();
    } else if (g_cfg.mode == MODE_VERSION) {
        rc = WriteStd(STD_OUTPUT_HANDLE, "GXPSMC 1.0 (GlassXP NT5 x86 read-only SMC telemetry)\r\n")
             ? EXIT_OK : EXIT_WRITE_ERR;
    } else if (g_cfg.mode == MODE_CLI) {
        rc = RunCliOrWatch(0);
    } else if (g_cfg.mode == MODE_WATCH) {
        rc = RunCliOrWatch(1);
    } else if (g_cfg.mode == MODE_REPORT) {
        rc = RunReport();
    } else {
        rc = RunGuiOrTray();
    }

    ExitProcess(rc);
}
