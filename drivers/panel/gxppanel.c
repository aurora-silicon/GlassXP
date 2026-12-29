/*
 * GlassXP NT5 DCP Panel Status & Control Utility (GXPPANEL.EXE)
 *
 * Shared Windows 2000 Pro SP4 (NT 5.0.2195) and Windows XP Pro SP3
 * (NT 5.1.2600) x86 console utility:
 * - Zero CRT (-nostdlib), i486 PE32, subsystem console:5.0, KERNEL32.dll only.
 * - Zero Ring-3 port I/O, zero direct physical memory reads, zero registry writes.
 * - /probe uses a read-only handle (GENERIC_READ) and GXP_IOCTL_PANEL_STATUS.
 * - /test performs an explicit reversible +/-25 nit step-and-restore test
 *   (DOWN then UP when >= 45 nits, else UP then DOWN), refusing when busy,
 *   unavailable, or without confirmed brightness, and avoiding a blind restore
 *   if Step 1 leaves brightness unchanged or moves in the wrong direction.
 * - /up and /down perform one explicit bounded +/-25 nit step when ready.
 * - Emits privacy-safe ASCII KEY=VALUE diagnostics only.
 *
 * Exit codes:
 *   0 = PASS
 *   1 = Hardware/bridge/panel unavailable, refused, or test failure
 *   2 = Invalid arguments, usage, or report write failure
 */
#ifndef GXP_PANEL_HOST_TEST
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
#include "../../include/gxp_boards.h"
#include "../../include/gxp_os.h"
#include "panel_abi.h"
#else
#include <windows.h>
#include "../../include/gxp.h"
#include "../../include/gxp_boards.h"
#include "../../include/gxp_os.h"
#include "panel_abi.h"
#endif

#ifndef VER_NT_WORKSTATION
#define VER_NT_WORKSTATION 1u
#endif
#ifndef ERROR_INVALID_FUNCTION
#define ERROR_INVALID_FUNCTION 1u
#endif
#ifndef ERROR_FILE_NOT_FOUND
#define ERROR_FILE_NOT_FOUND 2u
#endif
#ifndef ERROR_PATH_NOT_FOUND
#define ERROR_PATH_NOT_FOUND 3u
#endif
#ifndef ERROR_ACCESS_DENIED
#define ERROR_ACCESS_DENIED 5u
#endif
#ifndef ERROR_NOT_READY
#define ERROR_NOT_READY 21u
#endif
#ifndef ERROR_SHARING_VIOLATION
#define ERROR_SHARING_VIOLATION 32u
#endif
#ifndef ERROR_NOT_SUPPORTED
#define ERROR_NOT_SUPPORTED 50u
#endif
#ifndef ERROR_BUSY
#define ERROR_BUSY 170u
#endif

#define GXP_CAPS_KNOWN_MASK  0x0Fu

#define DEFAULT_TIMEOUT_MS   3000u
#define MIN_TIMEOUT_MS       100u
#define MAX_TIMEOUT_MS       15000u
#define POLL_SLEEP_MS        25u

#define OUT_PATH_CAP         260u
#define REPORT_BUF_CAP       4096u

enum {
    MODE_NONE = 0,
    MODE_PROBE,
    MODE_TEST,
    MODE_UP,
    MODE_DOWN,
    MODE_HELP
};

enum {
    WAIT_OK = 0,
    PANEL_WAIT_TIMEOUT,
    WAIT_HW_FAILURE,
    WAIT_LOST_LIVE,
    WAIT_IOCTL_FAIL
};

typedef struct {
    int   mode;
    DWORD timeout_ms;
    int   has_out_path;
    char  out_path[OUT_PATH_CAP];
} PanelArgs;

typedef struct {
    char *buf;
    DWORD len;
    DWORD cap;
    int   truncated;
} StrBuf;

/* Non-zero initialized writable static guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x4758504Eu;
#ifndef GXP_PANEL_HOST_TEST
static char g_report_buf[REPORT_BUF_CAP];
#endif

static void zero_bytes(void *ptr, DWORD n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < n; ++i) {
        p[i] = 0u;
    }
}

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int str_eq_ci(const char *a, const char *b) {
    while (*a && ascii_lower(*a) == ascii_lower(*b)) {
        ++a;
        ++b;
    }
    return ascii_lower(*a) == ascii_lower(*b);
}

static int str_prefix_ci(const char *s, const char *pfx) {
    while (*pfx) {
        if (ascii_lower(*s) != ascii_lower(*pfx)) {
            return 0;
        }
        ++s;
        ++pfx;
    }
    return 1;
}

static int parse_u32_range(const char *s, DWORD minv, DWORD maxv, DWORD *out) {
    DWORD v = 0u;
    if (!s || !*s) {
        return 0;
    }
    while (*s) {
        DWORD d;
        if (*s < '0' || *s > '9') {
            return 0;
        }
        d = (DWORD)(*s - '0');
        if (v > (0xFFFFFFFFu - d) / 10u) {
            return 0;
        }
        v = v * 10u + d;
        ++s;
    }
    if (v < minv || v > maxv) {
        return 0;
    }
    *out = v;
    return 1;
}

static void sb_init(StrBuf *sb, char *mem, DWORD cap) {
    sb->buf = mem;
    sb->len = 0u;
    sb->cap = cap;
    sb->truncated = 0;
    if (cap > 0u) {
        mem[0] = '\0';
    }
}

static void sb_ch(StrBuf *sb, char c) {
    if (sb->len + 1u < sb->cap) {
        sb->buf[sb->len++] = c;
        sb->buf[sb->len] = '\0';
    } else {
        sb->truncated = 1;
    }
}

static void sb_str(StrBuf *sb, const char *s) {
    while (*s) {
        sb_ch(sb, *s++);
    }
}

static void sb_crlf(StrBuf *sb) {
    sb_ch(sb, '\r');
    sb_ch(sb, '\n');
}

static void sb_u32(StrBuf *sb, DWORD v) {
    char tmp[10];
    DWORD n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n > 0u) {
        sb_ch(sb, tmp[--n]);
    }
}

static void sb_hex(StrBuf *sb, DWORD v, unsigned digits) {
    static const char hx[] = "0123456789ABCDEF";
    unsigned i;
    sb_str(sb, "0x");
    for (i = digits; i > 0u; --i) {
        unsigned shift = (i - 1u) * 4u;
        sb_ch(sb, hx[(v >> shift) & 0xFu]);
    }
}

static void sb_kv_str(StrBuf *sb, const char *k, const char *v) {
    sb_str(sb, k);
    sb_ch(sb, '=');
    sb_str(sb, v);
    sb_crlf(sb);
}

static void sb_kv_u32(StrBuf *sb, const char *k, DWORD v) {
    sb_str(sb, k);
    sb_ch(sb, '=');
    sb_u32(sb, v);
    sb_crlf(sb);
}

static void sb_kv_hex(StrBuf *sb, const char *k, DWORD v, unsigned digits) {
    sb_str(sb, k);
    sb_ch(sb, '=');
    sb_hex(sb, v, digits);
    sb_crlf(sb);
}

static const char *hw_status_name(const GXP_PANEL_STATUS *st) {
    if ((st->flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u &&
        st->hw_status != GXP_PANEL_HW_READY &&
        st->hw_status != GXP_PANEL_HW_BUSY &&
        st->hw_status != GXP_PANEL_HW_FAILURE &&
        st->hw_status != GXP_PANEL_HW_ABSENT) {
        return "invalid";
    }
    if (st->hw_status == GXP_PANEL_HW_READY)   return "ready";
    if (st->hw_status == GXP_PANEL_HW_BUSY)    return "busy";
    if (st->hw_status == GXP_PANEL_HW_FAILURE) return "failure";
    if (st->hw_status == GXP_PANEL_HW_ABSENT)  return "absent";
    return "invalid";
}

static const char *dir_name(ULONG dir) {
    return (dir == GXP_PANEL_STEP_UP) ? "up" : "down";
}

static int parse_next_token(const char **pp, char *dst, DWORD cap) {
    const char *p = *pp;
    DWORD n = 0u;
    int in_quotes = 0;

    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (!*p) {
        *pp = p;
        return 0;
    }
    while (*p) {
        if (*p == '"') {
            in_quotes = !in_quotes;
            ++p;
            continue;
        }
        if (!in_quotes && (*p == ' ' || *p == '\t')) {
            break;
        }
        if (n + 1u >= cap) {
            return -1;
        }
        dst[n++] = *p++;
    }
    if (in_quotes) {
        return -1;
    }
    dst[n] = '\0';
    *pp = p;
    return 1;
}

static int parse_cmdline(const char *cmdline, PanelArgs *args) {
    const char *p = cmdline;
    char tok[OUT_PATH_CAP + 16u];
    int rc;

    zero_bytes(args, (DWORD)sizeof(*args));
    args->timeout_ms = DEFAULT_TIMEOUT_MS;
    if (!p) {
        return 0;
    }

    /* Skip argv[0]. */
    rc = parse_next_token(&p, tok, (DWORD)sizeof(tok));
    if (rc < 0) {
        return 0;
    }

    while ((rc = parse_next_token(&p, tok, (DWORD)sizeof(tok))) > 0) {
        const char *flag = tok;
        if (flag[0] == '/' || flag[0] == '-') {
            ++flag;
            if (tok[0] == '-' && flag[0] == '-') {
                ++flag;
            }
        } else {
            return 0;
        }

        if (str_eq_ci(flag, "probe")) {
            if (args->mode != MODE_NONE) return 0;
            args->mode = MODE_PROBE;
        } else if (str_eq_ci(flag, "test")) {
            if (args->mode != MODE_NONE) return 0;
            args->mode = MODE_TEST;
        } else if (str_eq_ci(flag, "up")) {
            if (args->mode != MODE_NONE) return 0;
            args->mode = MODE_UP;
        } else if (str_eq_ci(flag, "down")) {
            if (args->mode != MODE_NONE) return 0;
            args->mode = MODE_DOWN;
        } else if (str_eq_ci(flag, "?") || str_eq_ci(flag, "h") || str_eq_ci(flag, "help")) {
            if (args->mode != MODE_NONE) return 0;
            args->mode = MODE_HELP;
        } else if (str_prefix_ci(flag, "out:")) {
            const char *val = flag + 4;
            DWORD len = 0u;
            if (args->has_out_path || !*val) return 0;
            while (val[len]) {
                if (len + 1u >= OUT_PATH_CAP) return 0;
                args->out_path[len] = val[len];
                ++len;
            }
            args->out_path[len] = '\0';
            args->has_out_path = 1;
        } else if (str_prefix_ci(flag, "timeout:")) {
            const char *val = flag + 8;
            if (!parse_u32_range(val, MIN_TIMEOUT_MS, MAX_TIMEOUT_MS, &args->timeout_ms)) {
                return 0;
            }
        } else {
            return 0;
        }
    }
    if (rc < 0 || args->mode == MODE_NONE) {
        return 0;
    }
    return 1;
}

static void append_usage(StrBuf *sb) {
    sb_str(sb, "GXPPANEL /probe | /test | /up | /down [/timeout:100..15000] [/out:<path>]");
    sb_crlf(sb);
    sb_str(sb, "  /probe  Read-only J516c DXP1 DCP panel status (GENERIC_READ only)");
    sb_crlf(sb);
    sb_str(sb, "  /test   Reversible +/-25 nit step-and-restore test (DOWN->UP >=45, else UP->DOWN)");
    sb_crlf(sb);
    sb_str(sb, "  /up     Single bounded +25 nit step when ready");
    sb_crlf(sb);
    sb_str(sb, "  /down   Single bounded -25 nit step when ready");
    sb_crlf(sb);
}

static int check_os(StrBuf *sb) {
    GXP_OS_INFO os;
    gxp_os_query(&os);
    if (!gxp_os_is_supported_exact(&os)) {
        sb_kv_str(sb, "OS", "UNSUPPORTED");
        return 0;
    }
    sb_str(sb, "OS=NT ");
    sb_u32(sb, os.major);
    sb_ch(sb, '.');
    sb_u32(sb, os.minor);
    sb_ch(sb, '.');
    sb_u32(sb, os.build);
    sb_str(sb, " SP");
    sb_u32(sb, (DWORD)os.sp_major);
    sb_crlf(sb);
    return 1;
}

static int query_bridge_info(HANDLE h, StrBuf *sb, GXP_INFO *info) {
    DWORD got = 0u;
    zero_bytes(info, (DWORD)sizeof(*info));
    SetLastError(0u);
    if (!DeviceIoControl(h, (DWORD)GXP_IOCTL_INFO, NULL, 0u,
                         info, (DWORD)sizeof(*info), &got, NULL)) {
        sb_kv_str(sb, "BRIDGE", "INFO_FAILED");
        sb_kv_u32(sb, "LAST_ERROR", GetLastError());
        return 0;
    }
    if (got != (DWORD)sizeof(*info) ||
        info->version != GXP_VERSION ||
        info->size != (ULONG)sizeof(*info) ||
        !GxpPanelBoard(info->chip, info->board) ||
        (info->capabilities & ~GXP_CAPS_KNOWN_MASK) != 0u) {
        sb_kv_str(sb, "BRIDGE", "INVALID_IDENTITY");
        sb_kv_hex(sb, "CHIP", info->chip, 4u);
        sb_kv_hex(sb, "BOARD", info->board, 2u);
        sb_kv_hex(sb, "CAPS", info->capabilities, 2u);
        return 0;
    }
    sb_kv_str(sb, "BRIDGE", "READY");
    sb_kv_hex(sb, "CHIP", info->chip, 4u);
    sb_kv_hex(sb, "BOARD", info->board, 2u);
    sb_kv_hex(sb, "CAPS", info->capabilities, 2u);
    return 1;
}

static int validate_panel_status_hdr(const GXP_PANEL_STATUS *st, DWORD got) {
    return (got == (DWORD)sizeof(*st) &&
            st->version == GXP_PANEL_ABI_VERSION &&
            st->size == (ULONG)sizeof(*st) &&
            st->reserved == 0u) ? 1 : 0;
}

static int ioctl_panel_status(HANDLE h, GXP_PANEL_STATUS *st, DWORD *err_out) {
    DWORD got = 0u;
    zero_bytes(st, (DWORD)sizeof(*st));
    SetLastError(0u);
    if (!DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STATUS, NULL, 0u,
                         st, (DWORD)sizeof(*st), &got, NULL)) {
        if (err_out) *err_out = GetLastError();
        return 0;
    }
    if (!validate_panel_status_hdr(st, got)) {
        if (err_out) *err_out = ERROR_NOT_SUPPORTED;
        return 0;
    }
    if (err_out) *err_out = 0u;
    return 1;
}

static int ioctl_panel_step(HANDLE h, ULONG dir, GXP_PANEL_STATUS *st, DWORD *err_out) {
    GXP_PANEL_STEP_REQ req;
    DWORD got = 0u;

    req.version = GXP_PANEL_ABI_VERSION;
    req.size = (ULONG)sizeof(req);
    req.direction = dir;
    req.reserved = 0u;

    zero_bytes(st, (DWORD)sizeof(*st));
    SetLastError(0u);
    if (!DeviceIoControl(h, (DWORD)GXP_IOCTL_PANEL_STEP,
                         &req, (DWORD)sizeof(req),
                         st, (DWORD)sizeof(*st), &got, NULL)) {
        if (err_out) *err_out = GetLastError();
        return 0;
    }
    if (!validate_panel_status_hdr(st, got)) {
        if (err_out) *err_out = ERROR_NOT_SUPPORTED;
        return 0;
    }
    if (err_out) *err_out = 0u;
    return 1;
}

static void append_status_fields(StrBuf *sb, const GXP_PANEL_STATUS *st) {
    sb_kv_hex(sb, "PANEL_MAGIC", st->magic, 8u);
    sb_kv_u32(sb, "PANEL_LIVE", ((st->flags & GXP_PANEL_FLAG_LIVE) != 0u) ? 1u : 0u);
    sb_kv_u32(sb, "PANEL_REFRESH_HZ", st->refresh_hz);
    sb_kv_u32(sb, "PANEL_BRIGHTNESS_NITS", st->brightness_nits);
    sb_kv_u32(sb, "PANEL_BRIGHTNESS_VALID",
              ((st->flags & GXP_PANEL_FLAG_NITS_VALID) != 0u) ? 1u : 0u);
    sb_kv_str(sb, "PANEL_HW_STATUS", hw_status_name(st));
    sb_kv_hex(sb, "PANEL_HW_STATUS_RAW", st->hw_status, 8u);
}

static int wait_panel_ready(HANDLE h,
                            GXP_PANEL_STATUS *st,
                            DWORD timeout_ms,
                            DWORD *polls_out,
                            DWORD *err_out) {
    DWORD start = GetTickCount();
    DWORD polls = 0u;

    if (polls_out) *polls_out = 0u;
    if (err_out) *err_out = 0u;

    for (;;) {
        if ((st->flags & GXP_PANEL_FLAG_FAILURE) != 0u ||
            st->hw_status == GXP_PANEL_HW_FAILURE) {
            if (polls_out) *polls_out = polls;
            return WAIT_HW_FAILURE;
        }
        if ((st->flags & GXP_PANEL_FLAG_LIVE) == 0u ||
            (st->flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u ||
            (st->flags & GXP_PANEL_FLAG_ABSENT) != 0u) {
            if (polls_out) *polls_out = polls;
            return WAIT_LOST_LIVE;
        }
        if (st->hw_status == GXP_PANEL_HW_READY) {
            if (polls_out) *polls_out = polls;
            return WAIT_OK;
        }
        if (st->hw_status != GXP_PANEL_HW_BUSY) {
            if (polls_out) *polls_out = polls;
            return WAIT_LOST_LIVE;
        }
        if ((DWORD)(GetTickCount() - start) >= timeout_ms) {
            if (polls_out) *polls_out = polls;
            return PANEL_WAIT_TIMEOUT;
        }
        Sleep(POLL_SLEEP_MS);
        ++polls;
        if (!ioctl_panel_status(h, st, err_out)) {
            if (polls_out) *polls_out = polls;
            return WAIT_IOCTL_FAIL;
        }
    }
}

static const char *wait_fail_token(int wrc) {
    if (wrc == PANEL_WAIT_TIMEOUT)    return "TIMEOUT";
    if (wrc == WAIT_HW_FAILURE) return "HW_FAILURE";
    if (wrc == WAIT_LOST_LIVE)  return "LOST_LIVE";
    return "IOCTL_FAIL";
}

static HANDLE open_bridge(DWORD access, StrBuf *sb) {
    HANDLE h;
    SetLastError(0u);
    h = CreateFileA(GXP_PATH, access, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0u, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            sb_kv_str(sb, "BRIDGE", "ACCESS_DENIED");
        } else {
            sb_kv_str(sb, "BRIDGE", "UNAVAILABLE");
        }
        sb_kv_u32(sb, "LAST_ERROR", err);
    }
    return h;
}

static int run_probe(StrBuf *sb) {
    HANDLE h;
    GXP_INFO info;
    GXP_PANEL_STATUS st;
    DWORD err = 0u;
    int live_ok;

    if (!check_os(sb)) {
        sb_kv_str(sb, "PANEL_PROBE", "UNSUPPORTED_OS");
        return 1;
    }

    /* Strictly read-only handle: kernel I/O Manager forbids mutating IOCTLs. */
    h = open_bridge(GENERIC_READ, sb);
    if (h == INVALID_HANDLE_VALUE) {
        sb_kv_str(sb, "PANEL_PROBE", "UNAVAILABLE");
        return 1;
    }

    if (!query_bridge_info(h, sb, &info)) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_PROBE", "UNAVAILABLE");
        return 1;
    }

    if (!ioctl_panel_status(h, &st, &err)) {
        CloseHandle(h);
        if (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) {
            sb_kv_str(sb, "PANEL_IOCTL", "UNSUPPORTED");
        } else {
            sb_kv_str(sb, "PANEL_IOCTL", "FAILED");
        }
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_PROBE", "UNAVAILABLE");
        return 1;
    }
    CloseHandle(h);

    append_status_fields(sb, &st);

    live_ok = ((st.flags & GXP_PANEL_FLAG_LIVE) != 0u &&
               (st.flags & GXP_PANEL_FLAG_RATE_VALID) != 0u &&
               (st.flags & GXP_PANEL_FLAG_DATA_INVALID) == 0u &&
               (st.hw_status == GXP_PANEL_HW_READY || st.hw_status == GXP_PANEL_HW_BUSY)) ? 1 : 0;

    if (live_ok) {
        sb_kv_str(sb, "PANEL_PROBE", "PASS");
        return 0;
    }
    if ((st.flags & GXP_PANEL_FLAG_FAILURE) != 0u ||
        (st.flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u) {
        sb_kv_str(sb, "PANEL_PROBE", "FAIL");
    } else {
        sb_kv_str(sb, "PANEL_PROBE", "UNAVAILABLE");
    }
    return 1;
}

static int run_single_step(StrBuf *sb, ULONG dir, DWORD timeout_ms) {
    HANDLE h;
    GXP_INFO info;
    GXP_PANEL_STATUS st;
    DWORD err = 0u;
    DWORD polls = 0u;
    ULONG before_nits = 0u;
    int before_valid = 0;
    int wrc;

    if (!check_os(sb)) {
        sb_kv_str(sb, "PANEL_STEP", "UNSUPPORTED_OS");
        return 1;
    }

    h = open_bridge(GENERIC_READ | GENERIC_WRITE, sb);
    if (h == INVALID_HANDLE_VALUE) {
        sb_kv_str(sb, "PANEL_STEP", "UNAVAILABLE");
        return 1;
    }

    if (!query_bridge_info(h, sb, &info)) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP", "UNAVAILABLE");
        return 1;
    }

    if (!ioctl_panel_status(h, &st, &err)) {
        CloseHandle(h);
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP", "UNAVAILABLE");
        return 1;
    }

    append_status_fields(sb, &st);

    if ((st.flags & GXP_PANEL_FLAG_LIVE) == 0u ||
        (st.flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u ||
        st.hw_status == GXP_PANEL_HW_ABSENT) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP", "REFUSED_UNAVAILABLE");
        return 1;
    }
    if (st.hw_status == GXP_PANEL_HW_FAILURE) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP", "REFUSED_FAILURE");
        return 1;
    }
    if (st.hw_status == GXP_PANEL_HW_BUSY) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP", "REFUSED_BUSY");
        return 1;
    }
    if (st.hw_status != GXP_PANEL_HW_READY) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP", "REFUSED_INVALID_STATE");
        return 1;
    }

    before_nits = st.brightness_nits;
    before_valid = ((st.flags & GXP_PANEL_FLAG_NITS_VALID) != 0u) ? 1 : 0;
    sb_kv_str(sb, "PANEL_STEP_DIR", dir_name(dir));
    sb_kv_u32(sb, "PANEL_BEFORE_NITS", before_nits);

    if (!ioctl_panel_step(h, dir, &st, &err)) {
        CloseHandle(h);
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP", "IOCTL_FAIL");
        return 1;
    }

    wrc = wait_panel_ready(h, &st, timeout_ms, &polls, &err);
    CloseHandle(h);

    sb_kv_u32(sb, "PANEL_STEP_POLLS", polls);
    if (wrc != WAIT_OK) {
        if (err != 0u) sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP", wait_fail_token(wrc));
        return 1;
    }

    sb_kv_u32(sb, "PANEL_AFTER_NITS", st.brightness_nits);
    if (before_valid && (st.flags & GXP_PANEL_FLAG_NITS_VALID) != 0u &&
        st.brightness_nits == before_nits) {
        sb_kv_str(sb, "PANEL_STEP", "UNCHANGED");
    } else {
        sb_kv_str(sb, "PANEL_STEP", "PASS");
    }
    return 0;
}

static int run_reversible_test(StrBuf *sb, DWORD timeout_ms) {
    HANDLE h;
    GXP_INFO info;
    GXP_PANEL_STATUS st;
    DWORD err = 0u;
    DWORD polls1 = 0u;
    DWORD polls2 = 0u;
    ULONG initial_nits;
    ULONG first_dir;
    ULONG second_dir;
    ULONG expected_mid;
    ULONG mid_nits;
    ULONG final_nits;
    int moved_expected_dir;
    int step1_exact;
    int restore_ok;
    int wrc;

    if (!check_os(sb)) {
        sb_kv_str(sb, "PANEL_TEST", "UNSUPPORTED_OS");
        return 1;
    }

    h = open_bridge(GENERIC_READ | GENERIC_WRITE, sb);
    if (h == INVALID_HANDLE_VALUE) {
        sb_kv_str(sb, "PANEL_TEST", "UNAVAILABLE");
        return 1;
    }

    if (!query_bridge_info(h, sb, &info)) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "UNAVAILABLE");
        return 1;
    }

    if (!ioctl_panel_status(h, &st, &err)) {
        CloseHandle(h);
        if (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) {
            sb_kv_str(sb, "PANEL_IOCTL", "UNSUPPORTED");
        }
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_TEST", "UNAVAILABLE");
        return 1;
    }

    append_status_fields(sb, &st);

    if ((st.flags & GXP_PANEL_FLAG_LIVE) == 0u ||
        (st.flags & GXP_PANEL_FLAG_RATE_VALID) == 0u ||
        (st.flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u ||
        st.hw_status == GXP_PANEL_HW_ABSENT) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "REFUSED_UNAVAILABLE");
        return 1;
    }
    if (st.hw_status == GXP_PANEL_HW_FAILURE) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "REFUSED_FAILURE");
        return 1;
    }
    if (st.hw_status == GXP_PANEL_HW_BUSY) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "REFUSED_BUSY");
        return 1;
    }
    if (st.hw_status != GXP_PANEL_HW_READY) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "REFUSED_INVALID_STATE");
        return 1;
    }
    if ((st.flags & GXP_PANEL_FLAG_NITS_VALID) == 0u || st.brightness_nits == 0u) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_TEST", "REFUSED_NO_BRIGHTNESS");
        return 1;
    }

    initial_nits = st.brightness_nits;
    if (initial_nits >= GXP_PANEL_DOWN_THRESHOLD) {
        first_dir = GXP_PANEL_STEP_DOWN;
        second_dir = GXP_PANEL_STEP_UP;
        expected_mid = initial_nits - GXP_PANEL_STEP_NITS;
        sb_kv_str(sb, "PANEL_TEST_PLAN", "down_then_up");
    } else {
        first_dir = GXP_PANEL_STEP_UP;
        second_dir = GXP_PANEL_STEP_DOWN;
        expected_mid = initial_nits + GXP_PANEL_STEP_NITS;
        sb_kv_str(sb, "PANEL_TEST_PLAN", "up_then_down");
    }

    sb_kv_u32(sb, "PANEL_INITIAL_NITS", initial_nits);
    sb_kv_str(sb, "PANEL_STEP1_DIR", dir_name(first_dir));
    sb_kv_u32(sb, "PANEL_STEP1_EXPECTED_NITS", expected_mid);

    /* Step 1 */
    if (!ioctl_panel_step(h, first_dir, &st, &err)) {
        CloseHandle(h);
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP1", "IOCTL_FAIL");
        sb_kv_str(sb, "PANEL_RESTORE", "SKIPPED_STEP1_FAIL");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    wrc = wait_panel_ready(h, &st, timeout_ms, &polls1, &err);
    sb_kv_u32(sb, "PANEL_STEP1_POLLS", polls1);
    if (wrc != WAIT_OK) {
        CloseHandle(h);
        if (err != 0u) sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP1", wait_fail_token(wrc));
        sb_kv_str(sb, "PANEL_RESTORE", "SKIPPED_STEP1_FAIL");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    mid_nits = st.brightness_nits;
    sb_kv_u32(sb, "PANEL_STEP1_NITS", mid_nits);

    if ((st.flags & GXP_PANEL_FLAG_NITS_VALID) == 0u || mid_nits == 0u) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP1", "NO_BRIGHTNESS");
        sb_kv_str(sb, "PANEL_RESTORE", "SKIPPED_NO_BRIGHTNESS");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    /* Avoid blind restore if Step 1 did not change brightness. */
    if (mid_nits == initial_nits) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP1", "UNCHANGED");
        sb_kv_str(sb, "PANEL_RESTORE", "SKIPPED_UNCHANGED");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    moved_expected_dir = (first_dir == GXP_PANEL_STEP_DOWN)
                             ? (mid_nits < initial_nits)
                             : (mid_nits > initial_nits);
    if (!moved_expected_dir) {
        CloseHandle(h);
        sb_kv_str(sb, "PANEL_STEP1", "WRONG_DIRECTION");
        sb_kv_str(sb, "PANEL_RESTORE", "SKIPPED_WRONG_DIRECTION");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    step1_exact = (mid_nits == expected_mid) ? 1 : 0;
    sb_kv_str(sb, "PANEL_STEP1", step1_exact ? "PASS" : "DELTA_MISMATCH");

    /* Step 2: restore brightness back to initial_nits. */
    sb_kv_str(sb, "PANEL_STEP2_DIR", dir_name(second_dir));
    sb_kv_u32(sb, "PANEL_STEP2_EXPECTED_NITS", initial_nits);

    if (!ioctl_panel_step(h, second_dir, &st, &err)) {
        CloseHandle(h);
        sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP2", "IOCTL_FAIL");
        sb_kv_str(sb, "PANEL_RESTORE", "FAIL");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    wrc = wait_panel_ready(h, &st, timeout_ms, &polls2, &err);
    CloseHandle(h);

    sb_kv_u32(sb, "PANEL_STEP2_POLLS", polls2);
    if (wrc != WAIT_OK) {
        if (err != 0u) sb_kv_u32(sb, "LAST_ERROR", err);
        sb_kv_str(sb, "PANEL_STEP2", wait_fail_token(wrc));
        sb_kv_str(sb, "PANEL_RESTORE", "FAIL");
        sb_kv_str(sb, "PANEL_TEST", "FAIL");
        return 1;
    }

    final_nits = st.brightness_nits;
    sb_kv_u32(sb, "PANEL_STEP2_NITS", final_nits);

    restore_ok = ((st.flags & GXP_PANEL_FLAG_NITS_VALID) != 0u &&
                  final_nits == initial_nits) ? 1 : 0;
    sb_kv_str(sb, "PANEL_STEP2", restore_ok ? "PASS" : "RESTORE_MISMATCH");
    sb_kv_str(sb, "PANEL_RESTORE", restore_ok ? "PASS" : "FAIL");

    if (step1_exact && restore_ok) {
        sb_kv_str(sb, "PANEL_TEST", "PASS");
        return 0;
    }
    sb_kv_str(sb, "PANEL_TEST", "FAIL");
    return 1;
}

static int write_all_handle(HANDLE h, const char *data, DWORD len) {
    DWORD off = 0u;
    if (h == NULL || h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    while (off < len) {
        DWORD w = 0u;
        if (!WriteFile(h, data + off, len - off, &w, NULL) || w == 0u) {
            return 0;
        }
        off += w;
    }
    return 1;
}

static int write_report_file(const char *path, const char *data, DWORD len) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    if (!write_all_handle(h, data, len)) {
        CloseHandle(h);
        return 0;
    }
    if (!FlushFileBuffers(h)) {
        CloseHandle(h);
        return 0;
    }
    return CloseHandle(h) ? 1 : 0;
}

static int execute_panel_cli(const char *cmdline, char *out_buf, DWORD out_cap, DWORD *out_len) {
    PanelArgs args;
    StrBuf sb;
    int rc;

    (void)g_data_anchor;
    sb_init(&sb, out_buf, out_cap);

    if (!parse_cmdline(cmdline, &args)) {
        append_usage(&sb);
        if (out_len) *out_len = sb.len;
        return 2;
    }

    if (args.mode == MODE_HELP) {
        append_usage(&sb);
        rc = 0;
    } else if (args.mode == MODE_PROBE) {
        rc = run_probe(&sb);
    } else if (args.mode == MODE_TEST) {
        rc = run_reversible_test(&sb, args.timeout_ms);
    } else if (args.mode == MODE_UP) {
        rc = run_single_step(&sb, GXP_PANEL_STEP_UP, args.timeout_ms);
    } else if (args.mode == MODE_DOWN) {
        rc = run_single_step(&sb, GXP_PANEL_STEP_DOWN, args.timeout_ms);
    } else {
        append_usage(&sb);
        rc = 2;
    }

    if (sb.truncated) {
        rc = 2;
    }
    if (args.has_out_path) {
        if (!write_report_file(args.out_path, sb.buf, sb.len)) {
            rc = 2;
        }
    }
    if (out_len) *out_len = sb.len;
    return rc;
}

#ifdef GXP_PANEL_HOST_TEST
int gxppanel_run_cmdline(const char *cmdline, char *out_buf, DWORD out_cap, DWORD *out_len) {
    return execute_panel_cli(cmdline, out_buf, out_cap, out_len);
}
#else
void entry(void) {
    DWORD out_len = 0u;
    int rc;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    rc = execute_panel_cli(GetCommandLineA(), g_report_buf, (DWORD)sizeof(g_report_buf), &out_len);
    if (out_len > 0u) {
        (void)write_all_handle(GetStdHandle(STD_OUTPUT_HANDLE), g_report_buf, out_len);
    }
    ExitProcess((UINT)rc);
}
#endif
