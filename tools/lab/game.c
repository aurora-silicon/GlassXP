// SPDX-License-Identifier: MIT
/*
 * Freestanding NT 5.0 / 5.1 / 5.2 (WOW64) x86 lab launcher (GXPGAME.EXE) for
 * unmodified shareware GLQuake at C:\Q\GLQUAKE.EXE with app-local OPENGL32.DLL
 * and GXPGPU.DLL on a disposable offline GlassXP guest (Windows 2000 Pro SP4
 * x86, Windows XP Pro SP3 x86, or Windows XP Pro x64 Edition SP2 AMD64 under
 * WOW64) with the bridge already started by the caller.
 *
 * - Zero CRT, zero libgcc, zero Ring-3 port I/O, zero input/code injection,
 *   zero screen capture, zero raw game/private data in output.
 * - Verifies exact supported NT5 client OS (distinguishing XP x64 SP2 WOW64
 *   from Windows Server 2003 and IA64), live bridge health, app-local
 *   C:\Q\OPENGL32.DLL and C:\Q\GXPGPU.DLL via Toolhelp32 (with WOW64 child
 *   verification and transient snapshot retry), a visible 320x240 child
 *   window, fresh QCONSOLE.LOG GL/demo/level evidence, and >= 3 real
 *   visible-window GDI presentations signaled on unique named semaphore
 *   "GlassXP.GameSwap.1" (with GXP_LAB_SWAP=1 set solely for the child)
 *   after gameplay evidence.
 * - Separate WOW64 startup and play deadlines and deterministic
 *   exit codes: 0 on pass, 1..89 on failure; cleanup touches ONLY the child.
 */
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#include <windows.h>
#include <tlhelp32.h>
#include "../../include/gxp.h"
#include "../../include/gxp_os.h"
#include "../../drivers/graphics/gxp_gpu_abi.h"

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#endif
#ifndef INVALID_FILE_SIZE
#define INVALID_FILE_SIZE ((DWORD)0xFFFFFFFFu)
#endif
#ifndef BM_CLICK
#define BM_CLICK 0x00F5u
#endif
#ifndef ENUM_CURRENT_SETTINGS
#define ENUM_CURRENT_SETTINGS ((DWORD)-1)
#endif
#ifndef ERROR_ACCESS_DENIED
#define ERROR_ACCESS_DENIED 5u
#endif
#ifndef ERROR_BAD_LENGTH
#define ERROR_BAD_LENGTH 24u
#endif
#ifndef ERROR_INVALID_PARAMETER
#define ERROR_INVALID_PARAMETER 87u
#endif
#ifndef ERROR_ALREADY_EXISTS
#define ERROR_ALREADY_EXISTS 183u
#endif
#ifndef ERROR_PARTIAL_COPY
#define ERROR_PARTIAL_COPY 299u
#endif
#ifndef TH32CS_SNAPMODULE32
#define TH32CS_SNAPMODULE32 0x00000010u
#endif

#define GAME_DIR              "C:\\Q"
#define GAME_EXE              "C:\\Q\\GLQUAKE.EXE"
#define GAME_PAK              "C:\\Q\\ID1\\PAK0.PAK"
#define GAME_LOCAL_GL         "C:\\Q\\OPENGL32.DLL"
#define GAME_LOCAL_GPU        "C:\\Q\\GXPGPU.DLL"
#define GAME_LOG_ID1          "C:\\Q\\ID1\\QCONSOLE.LOG"
#define GAME_LOG_ROOT         "C:\\Q\\QCONSOLE.LOG"
#define GAME_SWAP_SEM         "GlassXP.GameSwap.1"
#define GAME_SWAP_ACK         "GlassXP.GameAck.1"
#define GAME_SWAP_ENV         "GXP_LAB_SWAP"

#define GAME_CMDLINE(NUM) \
    "C:\\Q\\GLQUAKE.EXE -window -gamma 0.5 -nosound -nocdaudio " \
    "-noipx -noudp -nomouse -nojoy -width 320 -height 240 -condebug " \
    "+gl_max_size 256 +gl_texturemode GL_NEAREST +playdemo demo" NUM " " \
    "+wait +wait +wait +wait +wait +wait +toggleconsole +quit"

#define CHILD_TIMEOUT_MS      150000u
#define WOW64_START_MS        450000u
#define WOW64_PLAY_MS         180000u
#define POLL_INTERVAL_MS      250u
#define MIN_PLAY_DWELL_MS     1500u   /* Brief dwell on fast JIT after ready */
#define DIALOG_PERSIST_MS     3000u
/* Per-draw GPU comparison can keep the child inside a frame for tens
 * of seconds. A queued WM_QUIT may miss the visible window's thread. */
#define SELF_EXIT_MS          90000u
#define CLOSE_GRACE_MS        15000u
#define ERR_CLOSE_GRACE_MS    5000u
#define KILL_WAIT_MS          5000u
#define REQUIRED_SWAPS        3u
#define MAX_LOG_SCAN_BYTES    (4u * 1024u * 1024u)
#define MIN_CLIENT_W          320
#define MIN_CLIENT_H          240

/* Deterministic exit codes: 0 on pass, 1..89 on failure. */
enum {
    RC_OK                 = 0,

    /* 10..15: OS, arguments and graphics bridge pre-flight */
    RC_BAD_OS             = 10,
    RC_BAD_ARGS           = 11,
    RC_NO_BRIDGE          = 12,
    RC_NO_GPU_CAP         = 13,
    RC_GPU_NOT_READY      = 14,
    RC_GPU_BUSY           = 15,

    /* 16..26: Staging, stale-log cleanup, child spawn and optional affinity */
    RC_NO_EXE             = 16,
    RC_NO_PAK             = 17,
    RC_NO_LOCAL_GL        = 18,
    RC_NO_LOCAL_GPU       = 19,
    RC_STALE_LOG          = 20,
    RC_CHDIR              = 21,
    RC_SEM_CREATE         = 22,
    RC_SEM_EXISTS         = 23,
    RC_ENV_SET            = 24,
    RC_SPAWN              = 25,
    RC_AFFINITY           = 26,

    /* 30..38: Premature exit, modal error dialog, wrong module or log error */
    RC_EARLY_EXIT_OK      = 30,
    RC_EARLY_EXIT_ERR     = 31,
    RC_ERROR_DIALOG       = 32,
    RC_WRONG_GL_PATH      = 33,
    RC_WRONG_GPU_PATH     = 34,
    RC_WRONG_GL_VENDOR    = 35,
    RC_BAD_RENDERER       = 36,
    RC_DEMO_OPEN_ERR      = 37,
    RC_GAME_LOG_ERR       = 38,

    /* 40..48: Startup timeout before credible gameplay evidence */
    RC_MISSING_GL_MOD     = 40,
    RC_MISSING_GPU_MOD    = 41,
    RC_MISSING_EXE_MOD    = 42,
    RC_NO_WINDOW          = 43,
    RC_NO_LOG             = 44,
    RC_EMPTY_LOG          = 45,
    RC_NO_GL_LOG          = 46,
    RC_NO_DEMO_LOG        = 47,
    RC_NO_LEVEL_LOG       = 48,

    /* 50..51: Unique presentation-missing codes after gameplay evidence */
    RC_NO_PRESENTATIONS   = 50,
    RC_FEW_PRESENTATIONS  = 51,
    RC_PLAY_MARKER        = 52,

    /* 60..63: Shutdown and post-exit verification failures */
    RC_FORCED_KILL        = 60,
    RC_KILL_TIMEOUT       = 61,
    RC_CHILD_NONZERO      = 62,
    RC_GPU_LEAKED         = 63
};

enum {
    STOP_SELF   = 0,
    STOP_QUIT   = 1,
    STOP_CLOSE  = 2,
    STOP_KILLED = 3
};

typedef struct {
    int snap_ok;
    int has_exe;
    int has_local_gl;
    int has_local_gpu;
    int wrong_gl;
    int wrong_gpu;
} mod_state_t;

typedef struct {
    int   exists;
    DWORD bytes;
    int   vendor_ok;
    int   vendor_bad;
    int   renderer_ok;
    int   renderer_bad;
    int   demo_started;
    int   level_entered;
    int   demo_open_err;
    int   fatal_err;
} log_state_t;

typedef struct {
    DWORD pid;
    HWND  hwnd;
} win_enum_t;

typedef struct {
    DWORD pid;
    int   want_yes; /* 1: Confirm Exit (IDYES), 0: Error dialog (IDOK && !IDYES) */
    HWND  found;
} dialog_enum_t;

/* Non-zero initialized writable word guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x47414D45u;

/* Static BSS buffers keep stack frames small (< 4 KiB, no __chkstk_ms). */
static char g_read_buf[4096];
static char g_line_buf[512];
static char g_cmd_buf[512];
/* Match the exact server title from the chosen shareware demo. Never
 * interpolate caller text into the process command line. */
static const struct {
    const char *command, *log_line, *title;
} demos[] = {
    { GAME_CMDLINE("1"), "Playing demo from demo1.dem", "The Necropolis" },
    { GAME_CMDLINE("2"), "Playing demo from demo2.dem", "The Grisly Grotto" },
    { GAME_CMDLINE("3"), "Playing demo from demo3.dem", "The Door To Chthon" }
};
static unsigned demo;
static char g_orig_dir[MAX_PATH];
static char g_prev_env[64];
static MODULEENTRY32 g_me;
static DEVMODEA g_dm_before;
static DEVMODEA g_dm_after;

/* --- Freestanding memory & ASCII helpers (no CRT, no implicit builtins) --- */

static void zero_bytes(void *dst, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (len--) {
        *p++ = 0u;
    }
}

static void copy_bytes(void *dst, const void *src, DWORD len) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (len--) {
        *d++ = *s++;
    }
}

static DWORD str_len(const char *s) {
    DWORD n = 0u;
    while (s[n]) {
        n++;
    }
    return n;
}

static int str_copy(char *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (cap == 0u) {
        return 0;
    }
    while (src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return src[i] == '\0';
}

static char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int is_hspace(char c) {
    return (c == ' ' || c == '\t');
}

static int str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (to_lower_ascii(*a) != to_lower_ascii(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int str_starts_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s == '\0' || to_lower_ascii(*s) != to_lower_ascii(*prefix)) {
            return 0;
        }
        s++;
        prefix++;
    }
    return 1;
}

static int str_contains_ci(const char *haystack, const char *needle) {
    DWORD nlen = str_len(needle);
    DWORD i;
    if (nlen == 0u) {
        return 1;
    }
    for (; *haystack; haystack++) {
        for (i = 0u; i < nlen; i++) {
            if (haystack[i] == '\0' ||
                to_lower_ascii(haystack[i]) != to_lower_ascii(needle[i])) {
                break;
            }
        }
        if (i == nlen) {
            return 1;
        }
    }
    return 0;
}

static const char *strip_nt_path_prefix(const char *p) {
    if ((p[0] == '\\' && p[1] == '?' && p[2] == '?' && p[3] == '\\') ||
        (p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\')) {
        return p + 4;
    }
    return p;
}

static const char *path_basename(const char *p) {
    const char *base = p;
    while (*p) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
        p++;
    }
    return base;
}

/* --- Allowlisted stdout helpers (never emit raw game or private strings) --- */

static void out_raw(const char *buf, DWORD len) {
    HANDLE hOut;
    DWORD written = 0u;
    if (len == 0u) {
        return;
    }
    hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) {
        WriteFile(hOut, buf, len, &written, NULL);
    }
}

static void out_lit(const char *lit) {
    out_raw(lit, str_len(lit));
}

static void out_u32(DWORD val) {
    char digits[12];
    char out[12];
    DWORD n = 0u;
    DWORD i;

    if (val == 0u) {
        out_raw("0", 1u);
        return;
    }
    while (val > 0u && n < 10u) {
        digits[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    for (i = 0u; i < n; i++) {
        out[i] = digits[n - 1u - i];
    }
    out_raw(out, n);
}

static const char *rc_reason(int rc) {
    switch (rc) {
    case RC_OK:                 return "pass";
    case RC_BAD_OS:             return "os";
    case RC_BAD_ARGS:           return "bad_args";
    case RC_NO_BRIDGE:          return "no_bridge";
    case RC_NO_GPU_CAP:         return "no_gpu_cap";
    case RC_GPU_NOT_READY:      return "gpu_not_ready";
    case RC_GPU_BUSY:           return "gpu_busy";
    case RC_NO_EXE:             return "no_exe";
    case RC_NO_PAK:             return "no_pak";
    case RC_NO_LOCAL_GL:        return "no_local_gl";
    case RC_NO_LOCAL_GPU:       return "no_local_gpu";
    case RC_STALE_LOG:          return "stale_log";
    case RC_CHDIR:              return "chdir";
    case RC_SEM_CREATE:         return "sem_create";
    case RC_SEM_EXISTS:         return "sem_exists";
    case RC_ENV_SET:            return "env_set";
    case RC_SPAWN:              return "spawn";
    case RC_AFFINITY:           return "game_affinity";
    case RC_EARLY_EXIT_OK:      return "early_exit_zero";
    case RC_EARLY_EXIT_ERR:     return "early_exit_err";
    case RC_ERROR_DIALOG:       return "dialog";
    case RC_WRONG_GL_PATH:      return "wrong_gl_path";
    case RC_WRONG_GPU_PATH:     return "wrong_gpu_path";
    case RC_WRONG_GL_VENDOR:    return "wrong_gl_vendor";
    case RC_BAD_RENDERER:       return "bad_renderer";
    case RC_DEMO_OPEN_ERR:      return "demo_open_err";
    case RC_GAME_LOG_ERR:       return "game_log_err";
    case RC_MISSING_GL_MOD:     return "missing_gl_mod";
    case RC_MISSING_GPU_MOD:    return "missing_gpu_mod";
    case RC_MISSING_EXE_MOD:    return "missing_exe_mod";
    case RC_NO_WINDOW:          return "no_window";
    case RC_NO_LOG:             return "no_log";
    case RC_EMPTY_LOG:          return "empty_log";
    case RC_NO_GL_LOG:          return "no_gl_log";
    case RC_NO_DEMO_LOG:        return "no_demo_log";
    case RC_NO_LEVEL_LOG:       return "no_level_log";
    case RC_NO_PRESENTATIONS:   return "no_presentations";
    case RC_FEW_PRESENTATIONS:  return "few_presentations";
    case RC_PLAY_MARKER:        return "play_marker_failed";
    case RC_FORCED_KILL:        return "forced_kill";
    case RC_KILL_TIMEOUT:       return "kill_timeout";
    case RC_CHILD_NONZERO:      return "child_nonzero";
    case RC_GPU_LEAKED:         return "gpu_leaked";
    default:                    return "error";
    }
}

static void emit_result(int rc, DWORD elapsed_sec, DWORD swaps) {
    out_lit("GXPGAME result=");
    out_lit(rc == RC_OK ? "pass" : "fail");
    out_lit(" reason=");
    out_lit(rc_reason(rc));
    out_lit(" rc=");
    out_u32((DWORD)rc);
    out_lit(" elapsed=");
    out_u32(elapsed_sec);
    out_lit(" swaps=");
    out_u32(swaps);
    out_lit("\r\n");
}

/* --- Command-line check (fixed launcher: reject unexpected arguments) --- */

static int select_demo(void) {
    const char *p = GetCommandLineA();
    if (p == NULL) {
        return 0;
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        while (*p && !is_hspace(*p)) {
            p++;
        }
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (!*p) return 1;
    if (!str_starts_ci(p, "/demo") || p[5] < '1' || p[5] > '3') return 0;
    demo = (unsigned)(p[5] - '1');
    /* NT CMD can leave spaces after removing the output redirections. */
    p += 6;
    while (is_hspace(*p)) ++p;
    return *p == '\0';
}

/* --- Read-only GlassXP bridge & GPU readiness probe --- */

static int probe_bridge(int require_idle, int *out_rc) {
    HANDLE dev;
    GXP_INFO info;
    GXP_GPU_REQ_HDR req;
    GXP_GPU_PROBE_RESP resp;
    DWORD bytes = 0u;

    dev = CreateFileA(GXP_PATH,
                      GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL,
                      OPEN_EXISTING,
                      0u,
                      NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        *out_rc = RC_NO_BRIDGE;
        return 0;
    }

    zero_bytes(&info, (DWORD)sizeof(info));
    if (!DeviceIoControl(dev, (DWORD)GXP_IOCTL_INFO,
                         NULL, 0u, &info, (DWORD)sizeof(info),
                         &bytes, NULL) ||
        bytes != (DWORD)sizeof(info) ||
        info.version != GXP_VERSION ||
        info.size != (ULONG)sizeof(info) ||
        (info.capabilities & GXP_CAP_GPU) == 0u) {
        CloseHandle(dev);
        *out_rc = RC_NO_GPU_CAP;
        return 0;
    }

    zero_bytes(&req, (DWORD)sizeof(req));
    zero_bytes(&resp, (DWORD)sizeof(resp));
    req.version = GXP_GPU_ABI_VERSION;
    req.op = GXP_GPU_OP_PROBE;
    bytes = 0u;
    if (!DeviceIoControl(dev, (DWORD)GXP_IOCTL_GPU,
                         &req, (DWORD)sizeof(req),
                         &resp, (DWORD)sizeof(resp),
                         &bytes, NULL) ||
        bytes != (DWORD)sizeof(resp) ||
        resp.version != GXP_GPU_ABI_VERSION ||
        (resp.flags & GXP_GPU_PROBE_MAGIC_OK) == 0u ||
        (resp.flags & GXP_GPU_PROBE_COMPARATOR) != 0u ||
        (resp.flags & GXP_GPU_PROBE_HW_T6031) == 0u) {
        CloseHandle(dev);
        *out_rc = RC_GPU_NOT_READY;
        return 0;
    }

    CloseHandle(dev);
    if (require_idle && (resp.flags & GXP_GPU_PROBE_SESSION_OPEN) != 0u) {
        *out_rc = RC_GPU_BUSY;
        return 0;
    }
    *out_rc = RC_OK;
    return 1;
}

/* --- File & fresh QCONSOLE.LOG helpers --- */

static int file_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0u);
}

static int remove_if_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        return 1;
    }
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        return 0;
    }
    if ((attr & FILE_ATTRIBUTE_READONLY) != 0u) {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
    }
    DeleteFileA(path);
    return GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES;
}

/*
 * Inspects one QCONSOLE.LOG line strictly in memory. Never copies or emits
 * raw log bytes to stdout or any file.
 */
static void inspect_log_line(char *line, log_state_t *st) {
    char *p;
    DWORD len;

    p = line;
    while (is_hspace(*p) || (unsigned char)*p == 0x01u || (unsigned char)*p == 0x02u) {
        p++;
    }
    len = str_len(p);
    while (len > 0u && is_hspace(p[len - 1u])) {
        p[--len] = '\0';
    }
    if (len == 0u) {
        return;
    }

    if (str_starts_ci(p, "GL_VENDOR:")) {
        const char *v = p + 10;
        while (is_hspace(*v)) {
            v++;
        }
        if (str_eq_ci(v, "GlassXP")) {
            st->vendor_ok = 1;
        } else {
            st->vendor_bad = 1;
        }
        return;
    }

    if (str_starts_ci(p, "GL_RENDERER:")) {
        const char *r = p + 12;
        while (is_hspace(*r)) {
            r++;
        }
        if (*r == '\0' ||
            str_contains_ci(r, "GDI Generic") ||
            str_contains_ci(r, "unavailable") ||
            str_contains_ci(r, "Microsoft")) {
            st->renderer_bad = 1;
        } else {
            st->renderer_ok = 1;
        }
        return;
    }

    if (str_contains_ci(p, demos[demo].log_line)) {
        st->demo_started = 1;
        return;
    }

    if (st->demo_started && str_eq_ci(p, demos[demo].title)) {
        st->level_entered = 1;
        return;
    }
    if (str_contains_ci(p, "ERROR: couldn't open")) {
        st->demo_open_err = 1;
    }
    if (str_contains_ci(p, "Host_Error:") || str_contains_ci(p, "Sys_Error:")) {
        st->fatal_err = 1;
    }
}

static void scan_one_log(const char *path, int allow_unterminated_eof, log_state_t *st) {
    HANDLE hFile;
    DWORD size_lo, size_hi = 0u;
    DWORD total_read = 0u;
    DWORD line_len = 0u;
    int line_overflow = 0;

    zero_bytes(st, (DWORD)sizeof(*st));

    hFile = CreateFileA(path,
                        GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL,
                        OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL,
                        NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    st->exists = 1;
    size_lo = GetFileSize(hFile, &size_hi);
    if (size_lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        CloseHandle(hFile);
        return;
    }
    if (size_hi != 0u || size_lo > MAX_LOG_SCAN_BYTES) {
        st->bytes = MAX_LOG_SCAN_BYTES;
    } else {
        st->bytes = size_lo;
    }

    while (total_read < MAX_LOG_SCAN_BYTES) {
        DWORD to_read = (DWORD)sizeof(g_read_buf);
        DWORD got = 0u;
        DWORD i;

        if (MAX_LOG_SCAN_BYTES - total_read < to_read) {
            to_read = MAX_LOG_SCAN_BYTES - total_read;
        }
        if (!ReadFile(hFile, g_read_buf, to_read, &got, NULL) || got == 0u) {
            break;
        }
        total_read += got;

        for (i = 0u; i < got; i++) {
            char c = g_read_buf[i];
            if (c == '\n' || c == '\r') {
                if (line_len > 0u && !line_overflow) {
                    g_line_buf[line_len] = '\0';
                    inspect_log_line(g_line_buf, st);
                }
                line_len = 0u;
                line_overflow = 0;
            } else if (c == '\0') {
                line_overflow = 1;
            } else if (line_len + 1u < (DWORD)sizeof(g_line_buf)) {
                g_line_buf[line_len++] = c;
            } else {
                line_overflow = 1;
            }
        }
    }

    if (allow_unterminated_eof && line_len > 0u && !line_overflow) {
        g_line_buf[line_len] = '\0';
        inspect_log_line(g_line_buf, st);
    }

    CloseHandle(hFile);
}

static void scan_game_logs(int allow_unterminated_eof, log_state_t *out) {
    log_state_t root;

    scan_one_log(GAME_LOG_ID1, allow_unterminated_eof, out);
    if (out->exists && out->bytes > 0u) {
        return;
    }
    scan_one_log(GAME_LOG_ROOT, allow_unterminated_eof, &root);
    if (root.exists && (!out->exists || root.bytes > out->bytes)) {
        copy_bytes(out, &root, (DWORD)sizeof(*out));
    }
}

/* --- Toolhelp32 app-local module & WOW64 child verification --- */

static int child_matches_wow64(HANDLE hProcess, int parent_is_wow64) {
    HMODULE k32;
    GXP_FN_IS_WOW64_PROCESS pIsWow64;
    BOOL child_wow64 = FALSE;

    if (!parent_is_wow64) {
        return 1;
    }
    k32 = GetModuleHandleA("kernel32.dll");
    if (k32 == NULL) {
        return 0;
    }
    pIsWow64 = (GXP_FN_IS_WOW64_PROCESS)(void (*)(void))
        GetProcAddress(k32, "IsWow64Process");
    if (pIsWow64 == NULL || !pIsWow64(hProcess, &child_wow64)) {
        return 0;
    }
    return child_wow64 ? 1 : 0;
}

static int scan_module_snapshot(HANDLE snap, mod_state_t *out) {
    BOOL ok;
    int any = 0;

    zero_bytes(&g_me, (DWORD)sizeof(g_me));
    g_me.dwSize = (DWORD)sizeof(g_me);
    for (ok = Module32First(snap, &g_me); ok; ok = Module32Next(snap, &g_me)) {
        const char *full;
        const char *base;

        any = 1;
        g_me.szModule[MAX_MODULE_NAME32] = '\0';
        g_me.szExePath[MAX_PATH - 1] = '\0';
        full = strip_nt_path_prefix(g_me.szExePath);
        base = path_basename(full);

        if (str_eq_ci(g_me.szModule, "GLQUAKE.EXE") || str_eq_ci(base, "GLQUAKE.EXE")) {
            if (str_eq_ci(full, GAME_EXE)) {
                out->has_exe = 1;
            }
        } else if (str_eq_ci(g_me.szModule, "OPENGL32.DLL") || str_eq_ci(base, "OPENGL32.DLL")) {
            if (str_eq_ci(full, GAME_LOCAL_GL)) {
                out->has_local_gl = 1;
            } else {
                out->wrong_gl = 1;
            }
        } else if (str_eq_ci(g_me.szModule, "GXPGPU.DLL") || str_eq_ci(base, "GXPGPU.DLL")) {
            if (str_eq_ci(full, GAME_LOCAL_GPU)) {
                out->has_local_gpu = 1;
            } else {
                out->wrong_gpu = 1;
            }
        }

        zero_bytes(&g_me, (DWORD)sizeof(g_me));
        g_me.dwSize = (DWORD)sizeof(g_me);
    }

    return any;
}

static void check_child_modules(DWORD pid, int is_wow64,
                                int max_tries, DWORD sleep_ms,
                                mod_state_t *out) {
    int attempt;

    zero_bytes(out, (DWORD)sizeof(*out));
    for (attempt = 0; attempt < max_tries; attempt++) {
        HANDLE snap;
        DWORD err = 0u;
        int got_any = 0;

        SetLastError(0u);
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (snap != INVALID_HANDLE_VALUE) {
            got_any = scan_module_snapshot(snap, out);
            CloseHandle(snap);
            if (got_any) {
                out->snap_ok = 1;
                if (out->wrong_gl || out->wrong_gpu || out->has_exe) {
                    return;
                }
            }
        } else {
            err = GetLastError();
        }

        /* Under XP x64 WOW64, if TH32CS_SNAPMODULE failed transiently or did
         * not expose the 32-bit image list, also try TH32CS_SNAPMODULE32.
         * Never pass TH32CS_SNAPMODULE32 on native Win2000/XP x86. */
        if (is_wow64 && err != ERROR_ACCESS_DENIED &&
            err != ERROR_INVALID_PARAMETER) {
            snap = CreateToolhelp32Snapshot(
                TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
            if (snap != INVALID_HANDLE_VALUE) {
                if (scan_module_snapshot(snap, out)) {
                    got_any = 1;
                    out->snap_ok = 1;
                }
                CloseHandle(snap);
                if (got_any && (out->wrong_gl || out->wrong_gpu || out->has_exe)) {
                    return;
                }
            }
        }

        if (got_any) {
            return;
        }
        /* Retry transient module-list churn (ERROR_BAD_LENGTH) and early
         * WOW64 PEB32 initialization (ERROR_PARTIAL_COPY / empty snapshot). */
        if (err != 0u && err != ERROR_BAD_LENGTH && err != ERROR_PARTIAL_COPY) {
            return;
        }
        if (attempt + 1 < max_tries && sleep_ms > 0u) {
            Sleep(sleep_ms);
        }
    }
}

/* --- Swap semaphore drain (bounded per poll) --- */

static DWORD drain_swaps(HANDLE sem) {
    DWORD n = 0u;
    while (n < 1024u && WaitForSingleObject(sem, 0u) == WAIT_OBJECT_0) {
        n++;
    }
    return n;
}

/* --- Child-scoped window discovery & clean shutdown (no keystroke injection) --- */

static BOOL CALLBACK enum_game_win_proc(HWND hwnd, LPARAM lParam) {
    win_enum_t *ctx = (win_enum_t *)lParam;
    DWORD pid = 0u;
    char cls[40];
    RECT rc;

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid || !IsWindowVisible(hwnd)) {
        return TRUE;
    }
    cls[0] = '\0';
    GetClassNameA(hwnd, cls, (int)sizeof(cls));
    if (str_eq_ci(cls, "#32770") || str_eq_ci(cls, "ConsoleWindowClass")) {
        return TRUE;
    }
    if (!GetClientRect(hwnd, &rc)) {
        return TRUE;
    }
    if (rc.right >= MIN_CLIENT_W && rc.bottom >= MIN_CLIENT_H) {
        ctx->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_game_window(DWORD pid) {
    win_enum_t ctx;
    ctx.pid = pid;
    ctx.hwnd = NULL;
    EnumWindows(enum_game_win_proc, (LPARAM)&ctx);
    return ctx.hwnd;
}

static BOOL CALLBACK enum_dialog_proc(HWND hwnd, LPARAM lParam) {
    dialog_enum_t *ctx = (dialog_enum_t *)lParam;
    DWORD pid = 0u;
    char cls[32];
    HWND btn_yes;
    HWND btn_ok;

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid || !IsWindowVisible(hwnd)) {
        return TRUE;
    }
    cls[0] = '\0';
    GetClassNameA(hwnd, cls, (int)sizeof(cls));
    if (!str_eq_ci(cls, "#32770")) {
        return TRUE;
    }
    btn_yes = GetDlgItem(hwnd, IDYES);
    btn_ok = GetDlgItem(hwnd, IDOK);
    if (ctx->want_yes) {
        char caption[32];
        if (btn_yes != NULL && GetDlgItem(hwnd, IDNO) != NULL &&
            GetWindowTextA(hwnd, caption, sizeof caption) &&
            str_eq_ci(caption, "Confirm Exit")) {
            ctx->found = hwnd;
            return FALSE;
        }
    } else {
        if (btn_ok != NULL && btn_yes == NULL) {
            ctx->found = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

static HWND find_child_dialog(DWORD pid, int want_yes) {
    dialog_enum_t ctx;
    ctx.pid = pid;
    ctx.want_yes = want_yes;
    ctx.found = NULL;
    EnumWindows(enum_dialog_proc, (LPARAM)&ctx);
    return ctx.found;
}

/* Request normal shutdown through the identified window. Restrict the
 * confirmation to the launched process and its exact Confirm Exit dialog.
 * SendNotifyMessage is asynchronous to another process, so a stuck window
 * cannot block the launcher's wait deadline. */
static void stop_child_clean(const PROCESS_INFORMATION *pi, HANDLE ack,
                             DWORD close_grace_ms,
                             int *out_stop_mode,
                             DWORD *out_child_rc,
                             int *out_kill_timeout) {
    DWORD t0;
    HWND clicked_dlg = NULL;
    DWORD click_tick = 0u;

    *out_stop_mode = STOP_KILLED;
    *out_child_rc = 1u;
    *out_kill_timeout = 0;

    if (WaitForSingleObject(pi->hProcess, 0u) == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi->hProcess, out_child_rc);
        *out_stop_mode = STOP_SELF;
        return;
    }

    HWND window = find_game_window(pi->dwProcessId);
    DWORD pid = 0u;
    if (!window || !GetWindowThreadProcessId(window, &pid) || pid != pi->dwProcessId ||
        !SendNotifyMessageA(window, WM_CLOSE, 0u, 0L)) {
        window = NULL;
        PostThreadMessageA(pi->dwThreadId, WM_QUIT, 0u, 0L);
    }
    /* Release any pending presentation so the child can process the close. */
    SetEvent(ack);
    t0 = GetTickCount();
    while ((DWORD)(GetTickCount() - t0) < close_grace_ms) {
        HWND dlg;
        if (WaitForSingleObject(pi->hProcess, 100u) == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi->hProcess, out_child_rc);
            *out_stop_mode = window ? STOP_CLOSE : STOP_QUIT;
            return;
        }
        dlg = find_child_dialog(pi->dwProcessId, 1);
        if (dlg != NULL) {
            HWND btn = GetDlgItem(dlg, IDYES);
            if (dlg != clicked_dlg) {
                PostMessageA(dlg, WM_COMMAND, (WPARAM)IDYES, (LPARAM)btn);
                clicked_dlg = dlg;
                click_tick = GetTickCount();
            } else if ((DWORD)(GetTickCount() - click_tick) >= 1000u) {
                if (btn != NULL) {
                    PostMessageA(btn, BM_CLICK, 0u, 0L);
                }
                click_tick = GetTickCount();
            }
        }
    }

    TerminateProcess(pi->hProcess, 1u);
    if (WaitForSingleObject(pi->hProcess, KILL_WAIT_MS) != WAIT_OBJECT_0) {
        *out_kill_timeout = 1;
    }
    *out_stop_mode = STOP_KILLED;
    *out_child_rc = 1u;
}

static void stop_child_on_dialog(const PROCESS_INFORMATION *pi,
                                 DWORD grace_ms,
                                 int *out_stop_mode,
                                 DWORD *out_child_rc,
                                 int *out_kill_timeout) {
    DWORD t0 = GetTickCount();
    HWND clicked_dlg = NULL;
    DWORD click_tick = 0u;

    *out_stop_mode = STOP_KILLED;
    *out_child_rc = 1u;
    *out_kill_timeout = 0;

    while ((DWORD)(GetTickCount() - t0) < grace_ms) {
        HWND dlg = find_child_dialog(pi->dwProcessId, 0);
        if (dlg != NULL) {
            HWND btn = GetDlgItem(dlg, IDOK);
            if (dlg != clicked_dlg) {
                PostMessageA(dlg, WM_COMMAND, (WPARAM)IDOK, (LPARAM)btn);
                clicked_dlg = dlg;
                click_tick = GetTickCount();
            } else if ((DWORD)(GetTickCount() - click_tick) >= 1000u) {
                if (btn != NULL) {
                    PostMessageA(btn, BM_CLICK, 0u, 0L);
                }
                click_tick = GetTickCount();
            }
        }
        if (WaitForSingleObject(pi->hProcess, 100u) == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi->hProcess, out_child_rc);
            *out_stop_mode = STOP_CLOSE;
            return;
        }
    }

    TerminateProcess(pi->hProcess, 1u);
    if (WaitForSingleObject(pi->hProcess, KILL_WAIT_MS) != WAIT_OBJECT_0) {
        *out_kill_timeout = 1;
    }
    *out_stop_mode = STOP_KILLED;
    *out_child_rc = 1u;
}

/* --- Display mode capture & restore (USER32 only) --- */

static int capture_display_mode(DEVMODEA *dm) {
    zero_bytes(dm, (DWORD)sizeof(*dm));
    dm->dmSize = (WORD)sizeof(*dm);
    if (!EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, dm)) {
        return 0;
    }
    return (dm->dmPelsWidth > 0u && dm->dmPelsHeight > 0u && dm->dmBitsPerPel > 0u);
}

static void restore_display_if_needed(int have_before, int forced_kill) {
    int have_after;
    int changed = 0;

    ClipCursor(NULL);
    have_after = capture_display_mode(&g_dm_after);
    if (have_before && have_after &&
        (g_dm_before.dmPelsWidth != g_dm_after.dmPelsWidth ||
         g_dm_before.dmPelsHeight != g_dm_after.dmPelsHeight ||
         g_dm_before.dmBitsPerPel != g_dm_after.dmBitsPerPel)) {
        changed = 1;
    }
    if (changed || forced_kill) {
        LONG r = ChangeDisplaySettingsA(NULL, 0u);
        have_after = capture_display_mode(&g_dm_after);
        if (have_before &&
            (r != DISP_CHANGE_SUCCESSFUL || !have_after ||
             g_dm_before.dmPelsWidth != g_dm_after.dmPelsWidth ||
             g_dm_before.dmPelsHeight != g_dm_after.dmPelsHeight ||
             g_dm_before.dmBitsPerPel != g_dm_after.dmBitsPerPel)) {
            g_dm_before.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
            ChangeDisplaySettingsA(&g_dm_before, 0u);
        }
        InvalidateRect(NULL, NULL, TRUE);
    }
}

static int log_error_rc(const log_state_t *log) {
    if (log->vendor_bad)    return RC_WRONG_GL_VENDOR;
    if (log->renderer_bad)  return RC_BAD_RENDERER;
    if (log->demo_open_err) return RC_DEMO_OPEN_ERR;
    if (log->fatal_err)     return RC_GAME_LOG_ERR;
    return RC_OK;
}

/* --- Freestanding entry point (cdecl _entry) --- */

/* The physical-core lab explicitly opts into these four numeric markers.
 * Acknowledgements stay ordered with visible swaps. Never reuse a file. */
static int play_marker(DWORD index) {
    char path[] = "C:\\GXP\\PLAY0.STA";
    char line[] = "GXPN5V1 play=0\r\n";
    DWORD written = 0;
    if (index > REQUIRED_SWAPS) return 1;
    path[sizeof(path) - 6] = (char)('0' + index);
    line[sizeof(line) - 4] = (char)('0' + index);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int ok = WriteFile(f, line, sizeof(line)-1, &written, NULL) &&
             written == sizeof(line)-1 && FlushFileBuffers(f);
    return CloseHandle(f) && ok;
}

/* Lab-only A/B test. XP inherits the parent's process mask at creation.
 * Verify CPU 0 really is the boot APIC before calling it the BSP. */
static int only_boot_cpu(HANDLE process) {
    DWORD_PTR proc, system;
    return GetProcessAffinityMask(process, &proc, &system) && proc == 1 && (system & 1);
}

static int select_boot_cpu(void) {
    DWORD a, b, c, d;
    if (!SetProcessAffinityMask(GetCurrentProcess(), 1) ||
        !only_boot_cpu(GetCurrentProcess())) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
    return (b >> 24) == 0;
}

void entry(void) {
    GXP_OS_INFO os;
    UINT prev_err_mode;
    DWORD orig_dir_len = 0u;
    int changed_dir = 0;
    int have_dm_before = 0;
    HANDLE swap_sem = NULL;
    HANDLE swap_ack = NULL;
    DWORD prev_env_len = 0u;
    int had_prev_env = 0;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD start_tick;
    DWORD elapsed_ms = 0u;
    DWORD elapsed_sec = 0u;
    DWORD pre_swaps = 0u;
    DWORD gameplay_swaps = 0u;
    DWORD gameplay_ready_tick = 0u;
    int gameplay_ready = 0;
    char play_opt[2];
    int trace_play = 0;
    int game_bsp = 0;
    int modules_ok = 0;
    int window_ok = 0;
    int passed_live = 0;
    int child_exited_self = 0;
    int timed_out = 0;
    int err_dlg_seen = 0;
    DWORD err_dlg_tick = 0u;
    int fail_rc = RC_OK;
    int stop_mode = STOP_SELF;
    DWORD child_rc = 1u;
    int kill_timeout = 0;
    int bridge_rc = RC_OK;
    int rc = RC_OK;
    mod_state_t last_mods;
    log_state_t log;

    (void)g_data_anchor;
    prev_err_mode = SetErrorMode(SEM_FAILCRITICALERRORS |
                                 SEM_NOGPFAULTERRORBOX |
                                 SEM_NOOPENFILEERRORBOX);

    out_lit("GXPGAME start\r\n");

    /* 1. Verify Windows 2000 Pro SP4 x86, Windows XP Pro SP3 x86, or
     *    Windows XP Pro x64 SP2 (NT 5.2.3790 Workstation AMD64 under WOW64),
     *    plus the demo selection. Reject Server 2003, IA64, and non-NT5. */
    gxp_os_query(&os);
    if (!gxp_os_is_supported_exact(&os)) {
        rc = RC_BAD_OS;
        goto fail_early;
    }
    if (!select_demo()) {
        rc = RC_BAD_ARGS;
        goto fail_early;
    }

    /* 2. Verify live GlassXP bridge and idle T6031 GPU before launching child. */
    if (!probe_bridge(1, &bridge_rc)) {
        rc = bridge_rc;
        goto fail_early;
    }

    game_bsp = os.is_wow64 &&
        GetEnvironmentVariableA("GXP_LAB_BSP", play_opt, sizeof(play_opt)) == 1u &&
        play_opt[0] == '1';
    if (game_bsp && !select_boot_cpu()) {
        rc = RC_AFFINITY;
        goto fail_early;
    }

    /* 3. Verify unmodified staged game and app-local converter DLLs in C:\Q. */
    if (!file_exists(GAME_EXE)) {
        rc = RC_NO_EXE;
        goto fail_early;
    }
    if (!file_exists(GAME_PAK)) {
        rc = RC_NO_PAK;
        goto fail_early;
    }
    if (!file_exists(GAME_LOCAL_GL)) {
        rc = RC_NO_LOCAL_GL;
        goto fail_early;
    }
    if (!file_exists(GAME_LOCAL_GPU)) {
        rc = RC_NO_LOCAL_GPU;
        goto fail_early;
    }

    /* 4. Remove any stale QCONSOLE.LOG so log evidence is guaranteed fresh. */
    if (!remove_if_exists(GAME_LOG_ID1) || !remove_if_exists(GAME_LOG_ROOT)) {
        rc = RC_STALE_LOG;
        goto fail_early;
    }

    orig_dir_len = GetCurrentDirectoryA((DWORD)sizeof(g_orig_dir), g_orig_dir);
    if (!SetCurrentDirectoryA(GAME_DIR)) {
        rc = RC_CHDIR;
        goto fail_early;
    }
    changed_dir = 1;

    /* 5. Create unique named swap semaphore BEFORE launching child. */
    SetLastError(0u);
    swap_sem = CreateSemaphoreA(NULL, 0, 0x7fffffffL, GAME_SWAP_SEM);
    if (swap_sem == NULL) {
        rc = RC_SEM_CREATE;
        goto fail_early;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(swap_sem);
        swap_sem = NULL;
        rc = RC_SEM_EXISTS;
        goto fail_early;
    }

    SetLastError(0u);
    swap_ack = CreateEventA(NULL, FALSE, FALSE, GAME_SWAP_ACK);
    if (!swap_ack || GetLastError() == ERROR_ALREADY_EXISTS) {
        rc = swap_ack ? RC_SEM_EXISTS : RC_SEM_CREATE;
        goto fail_early;
    }
    have_dm_before = capture_display_mode(&g_dm_before);

    /* 6. Set GXP_LAB_SWAP=1 solely for the child CreateProcessA invocation. */
    zero_bytes(g_prev_env, (DWORD)sizeof(g_prev_env));
    prev_env_len = GetEnvironmentVariableA(GAME_SWAP_ENV, g_prev_env, (DWORD)sizeof(g_prev_env));
    if (prev_env_len > 0u && prev_env_len < (DWORD)sizeof(g_prev_env)) {
        had_prev_env = 1;
    }
    if (!SetEnvironmentVariableA(GAME_SWAP_ENV, "1")) {
        rc = RC_ENV_SET;
        goto fail_early;
    }

    zero_bytes(&si, (DWORD)sizeof(si));
    zero_bytes(&pi, (DWORD)sizeof(pi));
    si.cb = (DWORD)sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    str_copy(g_cmd_buf, (DWORD)sizeof(g_cmd_buf), demos[demo].command);

    if (!CreateProcessA(GAME_EXE, g_cmd_buf, NULL, NULL, FALSE, 0u,
                        NULL, GAME_DIR, &si, &pi)) {
        SetEnvironmentVariableA(GAME_SWAP_ENV, had_prev_env ? g_prev_env : NULL);
        rc = RC_SPAWN;
        goto fail_early;
    }

    /* Immediately restore/clear GXP_LAB_SWAP in launcher after spawning child. */
    SetEnvironmentVariableA(GAME_SWAP_ENV, had_prev_env ? g_prev_env : NULL);

    /* WOW64 startup can consume the entire legacy timeout before level entry.
     * Start a separate, bounded gameplay deadline only on that transition. */
    trace_play = os.is_wow64 &&
        GetEnvironmentVariableA("GXP_LAB_PLAY", play_opt, sizeof(play_opt)) == 1u &&
        play_opt[0] == '1';
    zero_bytes(&last_mods, (DWORD)sizeof(last_mods));
    zero_bytes(&log, (DWORD)sizeof(log));
    start_tick = GetTickCount();

    if (game_bsp && !only_boot_cpu(pi.hProcess)) {
        fail_rc = RC_AFFINITY;
    } else if (!child_matches_wow64(pi.hProcess, (int)os.is_wow64)) {
        fail_rc = RC_MISSING_EXE_MOD;
    }

    for (; fail_rc == RC_OK;) {
        HANDLE events[] = {pi.hProcess, swap_sem};
        DWORD wr = WaitForMultipleObjects(2, events, FALSE, POLL_INTERVAL_MS);
        DWORD delta;
        mod_state_t cur_mods;

        elapsed_ms = (DWORD)(GetTickCount() - start_tick);
        elapsed_sec = elapsed_ms / 1000u;

        delta = (wr == WAIT_OBJECT_0 + 1u) ? 1u : 0u;
        if (gameplay_ready) {
            gameplay_swaps += delta;
            if (trace_play && delta && !play_marker(gameplay_swaps)) {
                SetEvent(swap_ack);
                fail_rc = RC_PLAY_MARKER;
                break;
            }
        } else {
            pre_swaps += delta;
        }

        if (wr == WAIT_OBJECT_0) {
            child_exited_self = 1;
            GetExitCodeProcess(pi.hProcess, &child_rc);
            stop_mode = STOP_SELF;
            break;
        }

        check_child_modules(pi.dwProcessId, (int)os.is_wow64, 2, 25u, &cur_mods);
        if (cur_mods.snap_ok) {
            copy_bytes(&last_mods, &cur_mods, (DWORD)sizeof(last_mods));
            if (cur_mods.wrong_gl) {
                fail_rc = RC_WRONG_GL_PATH;
                break;
            }
            if (cur_mods.wrong_gpu) {
                fail_rc = RC_WRONG_GPU_PATH;
                break;
            }
            if (cur_mods.has_exe && cur_mods.has_local_gl && cur_mods.has_local_gpu) {
                modules_ok = 1;
            }
        }

        if (!window_ok) {
            HWND game = find_game_window(pi.dwProcessId);
            if (game) {
                /* Keep this short-lived lab window visible through shell
                 * startup, like GXPFPS. Do not steal focus or send input.
                 * Only a completed GDI transfer can signal the semaphore. */
                SetWindowPos(game, HWND_TOPMOST, 0, 0, 0, 0, SWP_ASYNCWINDOWPOS |
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                window_ok = 1;
            }
        }

        scan_game_logs(0, &log);
        fail_rc = log_error_rc(&log);
        if (fail_rc != RC_OK) {
            break;
        }

        if (!gameplay_ready &&
            modules_ok && window_ok &&
            log.vendor_ok && log.renderer_ok &&
            log.demo_started && log.level_entered) {
            /* Discard any startup/console swaps observed before gameplay evidence. */
            DWORD early = drain_swaps(swap_sem);
            pre_swaps += early;
            delta += early;
            gameplay_ready = 1;
            gameplay_ready_tick = GetTickCount();
            gameplay_swaps = 0u;
            if (trace_play && !play_marker(0)) {
                if (delta) SetEvent(swap_ack);
                fail_rc = RC_PLAY_MARKER;
                break;
            }
            out_lit("GXPGAME stage=ready elapsed=");
            out_u32(elapsed_sec);
            out_lit(" swaps_pre=");
            out_u32(pre_swaps);
            out_lit("\r\n");
        }

        if (gameplay_ready && gameplay_swaps >= REQUIRED_SWAPS && delta) {
            DWORD play_ms = (DWORD)(GetTickCount() - gameplay_ready_tick);
            if (play_ms >= MIN_PLAY_DWELL_MS ||
                (!os.is_wow64 && elapsed_ms >= CHILD_TIMEOUT_MS - 10000u)) {
                check_child_modules(pi.dwProcessId, (int)os.is_wow64, 10, 50u, &cur_mods);
                if (cur_mods.snap_ok) {
                    copy_bytes(&last_mods, &cur_mods, (DWORD)sizeof(last_mods));
                }
                if (cur_mods.wrong_gl || last_mods.wrong_gl) {
                    fail_rc = RC_WRONG_GL_PATH;
                    break;
                }
                if (cur_mods.wrong_gpu || last_mods.wrong_gpu) {
                    fail_rc = RC_WRONG_GPU_PATH;
                    break;
                }
                if (!cur_mods.snap_ok || !cur_mods.has_exe) {
                    fail_rc = RC_MISSING_EXE_MOD;
                    break;
                }
                if (!cur_mods.has_local_gl) {
                    fail_rc = RC_MISSING_GL_MOD;
                    break;
                }
                if (!cur_mods.has_local_gpu) {
                    fail_rc = RC_MISSING_GPU_MOD;
                    break;
                }
                passed_live = 1;
                out_lit("GXPGAME stage=swaps elapsed=");
                out_u32(elapsed_sec);
                out_lit(" swaps=");
                out_u32(gameplay_swaps);
                out_lit("\r\n");
                break;
            }
        }

        if (delta) SetEvent(swap_ack);
        if (find_child_dialog(pi.dwProcessId, 0) != NULL) {
            if (!err_dlg_seen) {
                err_dlg_seen = 1;
                err_dlg_tick = GetTickCount();
            } else if ((DWORD)(GetTickCount() - err_dlg_tick) >= DIALOG_PERSIST_MS) {
                fail_rc = RC_ERROR_DIALOG;
                break;
            }
        } else {
            err_dlg_seen = 0;
        }

        if (os.is_wow64 ? (gameplay_ready ?
                (DWORD)(GetTickCount() - gameplay_ready_tick) >= WOW64_PLAY_MS :
                elapsed_ms >= WOW64_START_MS) : elapsed_ms >= CHILD_TIMEOUT_MS) {
            timed_out = 1;
            break;
        }
    }

    /* Let the engine finish its own bounded demo script. Continue
     * acknowledging completed transfers until the process exits. */
    if (passed_live) {
        DWORD t0 = GetTickCount();
        HANDLE events[] = {pi.hProcess, swap_sem};
        SetEvent(swap_ack);
        while ((DWORD)(GetTickCount() - t0) < SELF_EXIT_MS) {
            DWORD wr = WaitForMultipleObjects(2, events, FALSE, POLL_INTERVAL_MS);
            if (wr == WAIT_OBJECT_0 + 1u) {
                ++gameplay_swaps;
                SetEvent(swap_ack);
            } else if (wr != WAIT_TIMEOUT) {
                break;
            }
        }
    }
    /* 8. Stop ONLY the child cleanly (bounded wait, TerminateProcess fallback). */
    if (!child_exited_self) {
        if (fail_rc == RC_ERROR_DIALOG) {
            stop_child_on_dialog(&pi, ERR_CLOSE_GRACE_MS,
                                 &stop_mode, &child_rc, &kill_timeout);
        } else if (passed_live) {
            stop_child_clean(&pi, swap_ack, CLOSE_GRACE_MS,
                             &stop_mode, &child_rc, &kill_timeout);
        } else {
            stop_child_clean(&pi, swap_ack, ERR_CLOSE_GRACE_MS,
                             &stop_mode, &child_rc, &kill_timeout);
        }
    }

    /* Final drain after child exit (only while semaphore handle is open). */
    {
        DWORD tail = drain_swaps(swap_sem);
        if (gameplay_ready) {
            gameplay_swaps += tail;
        } else {
            pre_swaps += tail;
        }
    }

    elapsed_ms = (DWORD)(GetTickCount() - start_tick);
    elapsed_sec = elapsed_ms / 1000u;

    out_lit("GXPGAME stop=");
    if (stop_mode == STOP_SELF) {
        out_lit("self");
    } else if (stop_mode == STOP_QUIT) {
        out_lit("quit");
    } else if (stop_mode == STOP_CLOSE) {
        out_lit("close");
    } else {
        out_lit("killed");
    }
    out_lit(" child_rc=");
    out_u32(child_rc);
    out_lit("\r\n");

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(swap_sem);
    swap_sem = NULL;
    CloseHandle(swap_ack);

    /* 9. Always restore error mode, cwd, cursor clip and display if altered. */
    SetErrorMode(prev_err_mode);
    if (changed_dir && orig_dir_len > 0u && orig_dir_len < (DWORD)sizeof(g_orig_dir)) {
        SetCurrentDirectoryA(g_orig_dir);
    }
    restore_display_if_needed(have_dm_before, stop_mode == STOP_KILLED);

    /* 10. Final post-exit log scan (allowing unterminated final line). */
    scan_game_logs(1, &log);

    /* 11. Compute deterministic final exit code. */
    if (passed_live) {
        int lerr = log_error_rc(&log);
        if (kill_timeout) {
            rc = RC_KILL_TIMEOUT;
        } else if (stop_mode == STOP_KILLED) {
            rc = RC_FORCED_KILL;
        } else if (child_rc != 0u) {
            rc = RC_CHILD_NONZERO;
        } else if (lerr != RC_OK) {
            rc = lerr;
        } else if (!probe_bridge(1, &bridge_rc)) {
            rc = RC_GPU_LEAKED;
        } else {
            rc = RC_OK;
        }
    } else if (fail_rc != RC_OK) {
        rc = fail_rc;
    } else if (child_exited_self) {
        int lerr = log_error_rc(&log);
        if (lerr != RC_OK) {
            rc = lerr;
        } else if (gameplay_ready && child_rc == 0u) {
            if (last_mods.wrong_gl) {
                rc = RC_WRONG_GL_PATH;
            } else if (last_mods.wrong_gpu) {
                rc = RC_WRONG_GPU_PATH;
            } else if (!last_mods.snap_ok || !last_mods.has_exe) {
                rc = RC_MISSING_EXE_MOD;
            } else if (!last_mods.has_local_gl) {
                rc = RC_MISSING_GL_MOD;
            } else if (!last_mods.has_local_gpu) {
                rc = RC_MISSING_GPU_MOD;
            } else if (gameplay_swaps >= REQUIRED_SWAPS) {
                rc = probe_bridge(1, &bridge_rc) ? RC_OK : RC_GPU_LEAKED;
            } else if (gameplay_swaps == 0u) {
                rc = RC_NO_PRESENTATIONS;
            } else {
                rc = RC_FEW_PRESENTATIONS;
            }
        } else if (child_rc == 0u) {
            rc = RC_EARLY_EXIT_OK;
        } else {
            rc = RC_EARLY_EXIT_ERR;
        }
    } else if (timed_out) {
        int lerr = log_error_rc(&log);
        if (lerr != RC_OK) {
            rc = lerr;
        } else if (gameplay_ready) {
            rc = (gameplay_swaps == 0u) ? RC_NO_PRESENTATIONS : RC_FEW_PRESENTATIONS;
        } else if (!last_mods.snap_ok || !last_mods.has_exe) {
            rc = RC_MISSING_EXE_MOD;
        } else if (!last_mods.has_local_gl) {
            rc = RC_MISSING_GL_MOD;
        } else if (!last_mods.has_local_gpu) {
            rc = RC_MISSING_GPU_MOD;
        } else if (!window_ok) {
            rc = RC_NO_WINDOW;
        } else if (!log.exists) {
            rc = RC_NO_LOG;
        } else if (log.bytes == 0u) {
            rc = RC_EMPTY_LOG;
        } else if (!log.vendor_ok || !log.renderer_ok) {
            rc = RC_NO_GL_LOG;
        } else if (!log.demo_started) {
            rc = RC_NO_DEMO_LOG;
        } else {
            rc = RC_NO_LEVEL_LOG;
        }
    } else {
        rc = RC_EARLY_EXIT_ERR;
    }

    emit_result(rc, elapsed_sec, gameplay_swaps);
    ExitProcess((UINT)rc);

fail_early:
    if (swap_ack) CloseHandle(swap_ack);
    if (swap_sem != NULL) {
        CloseHandle(swap_sem);
    }
    SetErrorMode(prev_err_mode);
    if (changed_dir && orig_dir_len > 0u && orig_dir_len < (DWORD)sizeof(g_orig_dir)) {
        SetCurrentDirectoryA(g_orig_dir);
    }
    emit_result(rc, 0u, 0u);
    ExitProcess((UINT)rc);
}
