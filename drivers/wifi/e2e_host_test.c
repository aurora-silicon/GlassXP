/*
 * Host-emulated end-to-end verification harness for GlassXP Wi-Fi.
 *
 * Written against FAILURE_MODES.md and wifi_abi.h before implementation.
 * Exercises the verbatim production modules together:
 *   wifi_logic.c -> bridge.c -> simulated NT METHOD_BUFFERED DeviceIoControl ->
 *   wifi_kernel.c (GxpWifi / GxpWifiClose) -> faithful G9WebIo.h port emulator.
 *
 * Uses invented SSIDs and synthetic test passphrases only; no real radio or
 * credentials.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ddk/ntddk.h>
#include "../../include/gxp.h"
#include "wifi_abi.h"
#include "wifi_kernel.h"
#include "bridge.h"
#include "wifi_logic.h"
#include "radiotest.h"

/* Win32 prototypes matching test_inc/windows.h */
typedef void       *HANDLE;
typedef const char *LPCSTR;
typedef void       *LPVOID;
typedef uint32_t    DWORD;
typedef uint32_t   *LPDWORD;
typedef int         BOOL;

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

#define GENERIC_READ              0x80000000u
#define GENERIC_WRITE             0x40000000u
#define FILE_SHARE_READ           0x00000001u
#define FILE_SHARE_WRITE          0x00000002u
#define OPEN_EXISTING             3u

#define ERROR_SUCCESS             0u
#define ERROR_INVALID_FUNCTION    1u
#define ERROR_FILE_NOT_FOUND      2u
#define ERROR_PATH_NOT_FOUND      3u
#define ERROR_ACCESS_DENIED       5u
#define ERROR_INVALID_HANDLE      6u
#define ERROR_NOT_READY           21u
#define ERROR_SHARING_VIOLATION   32u
#define ERROR_NOT_SUPPORTED       50u
#define ERROR_DEV_NOT_EXIST       55u
#define ERROR_INVALID_PARAMETER   87u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_BUSY                170u
#define ERROR_IO_DEVICE           1117u

/* -------------------------------------------------------------------------- */
/* Test bookkeeping                                                           */
/* -------------------------------------------------------------------------- */

static int g_checks = 0;
static int g_failures = 0;
static int g_scenarios = 0;

static void check_cond(int cond, const char *id, const char *msg, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        fprintf(stderr, "FAIL [%s] line %d: %s\n", id, line, msg);
    }
}

#define CHECK(id, cond, msg) check_cond((cond) ? 1 : 0, (id), (msg), __LINE__)

/* -------------------------------------------------------------------------- */
/* Faithful G9WebIo.h hardware port emulator (0x5040..0x504C)                 */
/* -------------------------------------------------------------------------- */

typedef struct {
    int present;             /* 1 = port 0x5040 answers G9WB magic */
    uint32_t seq;
    uint32_t n;
    uint32_t pos;
    uint32_t ready;
    uint8_t req[84];
    uint8_t data[GXP_WIFI_G9WB_HEAD];
    int active;
    int filling;

    /* Telemetry for assertions */
    int port_writes;
    int port_reads_5048;
    int sends_received;
    int join_sends;
    int disconnect_sends;
    int scan_sends;
    int status_sends;
    uint32_t last_op;
    uint32_t last_x;
    uint32_t last_y;
    char last_text[65];

    /* Fault injection & scripted reply queue */
    int force_bad_seq;       /* 0=normal, 1=return 0, 2=return 0xFFFFFFFF */
    int reject_websend;
    int pending_polls_left;
    uint32_t next_reply_kind;
    char next_gen[GXP_WIFI_GEN_CAP];
    char next_status[GXP_WIFI_STATUS_CAP];
    char next_networks[GXP_WIFI_NETWORKS_CAP];
    int use_reply_queue;
    int reply_q_head;
    int reply_q_count;
    struct {
        int pending_polls;
        uint32_t kind;
        char gen[64];
        char status[GXP_WIFI_STATUS_CAP];
        char networks[GXP_WIFI_NETWORKS_CAP];
    } reply_q[8];
    int fill_unterminated;   /* fill all bytes non-NUL to test K13 */
    int corrupt_total;       /* 0=normal, else return this total on 0x5048 */
    int corrupt_magic;
    int corrupt_seq;
    int corrupt_kind;
} G9wbEmu;

static G9wbEmu g_emu;

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void emu_reset(void) {
    memset(&g_emu, 0, sizeof(g_emu));
    g_emu.present = 1;
}

static void emu_set_reply(int pending_polls, uint32_t kind,
                          const char *gen, const char *status, const char *nets) {
    g_emu.use_reply_queue = 0;
    g_emu.pending_polls_left = pending_polls;
    g_emu.next_reply_kind = kind;
    memset(g_emu.next_gen, 0, sizeof(g_emu.next_gen));
    memset(g_emu.next_status, 0, sizeof(g_emu.next_status));
    memset(g_emu.next_networks, 0, sizeof(g_emu.next_networks));
    if (gen) strncpy(g_emu.next_gen, gen, sizeof(g_emu.next_gen) - 1);
    if (status) strncpy(g_emu.next_status, status, sizeof(g_emu.next_status) - 1);
    if (nets) strncpy(g_emu.next_networks, nets, sizeof(g_emu.next_networks) - 1);
}

static void emu_push_reply(int pending_polls, uint32_t kind,
                           const char *gen, const char *status, const char *nets) {
    int idx = g_emu.reply_q_count;
    if (idx >= 8) return;
    g_emu.use_reply_queue = 1;
    memset(&g_emu.reply_q[idx], 0, sizeof(g_emu.reply_q[idx]));
    g_emu.reply_q[idx].pending_polls = pending_polls;
    g_emu.reply_q[idx].kind = kind;
    if (gen) strncpy(g_emu.reply_q[idx].gen, gen, sizeof(g_emu.reply_q[idx].gen) - 1);
    if (status) strncpy(g_emu.reply_q[idx].status, status, sizeof(g_emu.reply_q[idx].status) - 1);
    if (nets) strncpy(g_emu.reply_q[idx].networks, nets, sizeof(g_emu.reply_q[idx].networks) - 1);
    ++g_emu.reply_q_count;
}

static uint32_t emu_webpoll(uint32_t seq, uint8_t *out) {
    if (g_emu.pending_polls_left > 0) {
        --g_emu.pending_polls_left;
        return 0u;
    }
    if (g_emu.corrupt_total) {
        return (uint32_t)g_emu.corrupt_total;
    }
    memset(out, 0, GXP_WIFI_G9WB_HEAD);
    wr_le32(out + 0, g_emu.corrupt_magic ? 0xDEADBEEFu : GXP_WIFI_G9WB_MAGIC);
    wr_le32(out + 4, g_emu.corrupt_seq ? (seq ^ 1u) : seq);
    wr_le32(out + 8, g_emu.corrupt_kind ? 9u : g_emu.next_reply_kind);
    if (g_emu.fill_unterminated) {
        memset(out + 32, '1', 2048);
        memset(out + 2080, 'A', 256);
        memset(out + 2336, 'Z', 4096);
    } else {
        memcpy(out + 32, g_emu.next_gen, 2048);
        memcpy(out + 2080, g_emu.next_status, 256);
        memcpy(out + 2336, g_emu.next_networks, 4096);
    }
    return GXP_WIFI_G9WB_HEAD;
}

ULONG gxp_wifi_test_in32(USHORT port) {
    if (!g_emu.present) return 0xFFFFFFFFu;
    if (port == 0x5040u) return GXP_WIFI_G9WB_MAGIC;
    if (port == 0x5044u) {
        if (g_emu.force_bad_seq == 1) return 0u;
        if (g_emu.force_bad_seq == 2) return 0xFFFFFFFFu;
        return g_emu.seq;
    }
    if (port == 0x5048u) {
        ++g_emu.port_reads_5048;
        if (g_emu.active) {
            uint32_t n = emu_webpoll(g_emu.seq, g_emu.data);
            if (n) {
                g_emu.active = 0;
                g_emu.ready = (n == GXP_WIFI_G9WB_HEAD) ? n : 0xFFFFFFFFu;
                g_emu.pos = 0;
            }
        }
        return g_emu.ready;
    }
    if (port == 0x504Cu && g_emu.ready <= GXP_WIFI_G9WB_HEAD && g_emu.pos < g_emu.ready) {
        uint32_t v = rd_le32(g_emu.data + g_emu.pos);
        g_emu.pos += 4u;
        return v;
    }
    return 0xFFFFFFFFu;
}

VOID gxp_wifi_test_out32(USHORT port, ULONG v) {
    ++g_emu.port_writes;
    if (!g_emu.present) return;
    if (port == 0x5040u && v == GXP_WIFI_G9WB_MAGIC) {
        g_emu.active = 0;
        g_emu.ready = 0;
        g_emu.n = 8u;
        g_emu.filling = 1;
        if (!++g_emu.seq) ++g_emu.seq;
        wr_le32(g_emu.req + 0, GXP_WIFI_G9WB_MAGIC);
        wr_le32(g_emu.req + 4, g_emu.seq);
        return;
    }
    if (!g_emu.filling) return;
    if (port == 0x5044u && g_emu.n <= sizeof(g_emu.req) - 4u) {
        wr_le32(g_emu.req + g_emu.n, v);
        g_emu.n += 4u;
        return;
    }
    g_emu.filling = 0;
    if (port == 0x5048u && v == 1u && g_emu.n >= 20u &&
        rd_le32(g_emu.req + 8) >= 4u && rd_le32(g_emu.req + 8) <= 7u &&
        !g_emu.reject_websend) {
        size_t text_bytes = g_emu.n - 20u;
        g_emu.last_op = rd_le32(g_emu.req + 8);
        g_emu.last_x = rd_le32(g_emu.req + 12);
        g_emu.last_y = rd_le32(g_emu.req + 16);
        memset(g_emu.last_text, 0, sizeof(g_emu.last_text));
        if (text_bytes > 0u) {
            if (text_bytes > 64u) text_bytes = 64u;
            memcpy(g_emu.last_text, g_emu.req + 20, text_bytes);
        }
        ++g_emu.sends_received;
        if (g_emu.last_op == GXP_WIFI_OP_SCAN) ++g_emu.scan_sends;
        else if (g_emu.last_op == GXP_WIFI_OP_JOIN) ++g_emu.join_sends;
        else if (g_emu.last_op == GXP_WIFI_OP_STATUS) ++g_emu.status_sends;
        else if (g_emu.last_op == GXP_WIFI_OP_DISCONNECT) ++g_emu.disconnect_sends;
        if (g_emu.use_reply_queue && g_emu.reply_q_head < g_emu.reply_q_count) {
            int q = g_emu.reply_q_head++;
            g_emu.pending_polls_left = g_emu.reply_q[q].pending_polls;
            g_emu.next_reply_kind = g_emu.reply_q[q].kind;
            memset(g_emu.next_gen, 0, sizeof(g_emu.next_gen));
            memset(g_emu.next_status, 0, sizeof(g_emu.next_status));
            memset(g_emu.next_networks, 0, sizeof(g_emu.next_networks));
            strncpy(g_emu.next_gen, g_emu.reply_q[q].gen, sizeof(g_emu.next_gen) - 1);
            strncpy(g_emu.next_status, g_emu.reply_q[q].status, sizeof(g_emu.next_status) - 1);
            strncpy(g_emu.next_networks, g_emu.reply_q[q].networks, sizeof(g_emu.next_networks) - 1);
        }
        g_emu.active = 1;
    } else {
        g_emu.ready = 0xFFFFFFFFu;
    }
    memset(g_emu.req, 0, sizeof(g_emu.req));
}

/* -------------------------------------------------------------------------- */
/* Simulated Win32 + NT METHOD_BUFFERED central GlassXP bridge driver         */
/* -------------------------------------------------------------------------- */

typedef struct {
    int driver_loaded;
    int access_denied;
    int central_g9wb_gated;   /* 1 = central driver allows GXP_IOCTL_WIFI */
    int open_handles;
    HANDLE wifi_owner;
    int next_handle_id;
    DWORD last_err;
    DWORD tick_ms;
    int gxp_close_calls;
    const char *watch_secret; /* If set, assert SystemBuffer does not contain it */
    int secret_leaked_in_sysbuf;
    int force_short_poll_reply;
} SimOs;

static SimOs g_os;

static void os_reset(void) {
    memset(&g_os, 0, sizeof(g_os));
    g_os.driver_loaded = 1;
    g_os.central_g9wb_gated = 1;
    g_os.next_handle_id = 100;
    g_os.tick_ms = 1000u;
}

static DWORD ntstatus_to_win32(NTSTATUS st) {
    switch (st) {
    case STATUS_SUCCESS:              return ERROR_SUCCESS;
    case STATUS_DEVICE_BUSY:          return ERROR_BUSY;
    case STATUS_INVALID_PARAMETER:    return ERROR_INVALID_PARAMETER;
    case STATUS_BUFFER_TOO_SMALL:     return ERROR_INSUFFICIENT_BUFFER;
    case STATUS_DEVICE_NOT_READY:     return ERROR_NOT_READY;
    case STATUS_INVALID_DEVICE_STATE: return ERROR_INVALID_FUNCTION;
    case STATUS_IO_DEVICE_ERROR:      return ERROR_IO_DEVICE;
    default:                          return ERROR_IO_DEVICE;
    }
}

static int buf_contains_secret(const uint8_t *buf, size_t len, const char *secret) {
    size_t slen;
    size_t i;
    if (!secret || !secret[0] || !buf) return 0;
    slen = strlen(secret);
    if (slen > len) return 0;
    for (i = 0; i + slen <= len; ++i) {
        if (memcmp(buf + i, secret, slen) == 0) return 1;
    }
    return 0;
}

HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, LPVOID sa,
                   DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)sa; (void)flags; (void)tmpl;
    if (!path || strcmp(path, GXP_PATH) != 0) {
        g_os.last_err = ERROR_PATH_NOT_FOUND;
        return INVALID_HANDLE_VALUE;
    }
    if (access != (GENERIC_READ | GENERIC_WRITE) ||
        share != (FILE_SHARE_READ | FILE_SHARE_WRITE) ||
        disp != OPEN_EXISTING) {
        g_os.last_err = ERROR_INVALID_PARAMETER;
        return INVALID_HANDLE_VALUE;
    }
    if (!g_os.driver_loaded) {
        g_os.last_err = ERROR_FILE_NOT_FOUND;
        return INVALID_HANDLE_VALUE;
    }
    if (g_os.access_denied) {
        g_os.last_err = ERROR_ACCESS_DENIED;
        return INVALID_HANDLE_VALUE;
    }
    ++g_os.open_handles;
    g_os.last_err = ERROR_SUCCESS;
    return (HANDLE)(intptr_t)(++g_os.next_handle_id);
}

BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                     LPVOID out_buf, DWORD out_len, LPDWORD returned, LPVOID ov) {
    size_t sys_len;
    uint8_t *sysbuf;
    ULONG written = 0u;
    NTSTATUS st;

    (void)ov;
    if (returned) *returned = 0u;
    if (h == NULL || h == INVALID_HANDLE_VALUE) {
        g_os.last_err = ERROR_INVALID_HANDLE;
        return FALSE;
    }
    if (code != GXP_IOCTL_WIFI) {
        g_os.last_err = ERROR_INVALID_FUNCTION;
        return FALSE;
    }
    if (!g_os.central_g9wb_gated) {
        g_os.last_err = ERROR_NOT_SUPPORTED;
        return FALSE;
    }
    /* Central single-owner enforcement per active session */
    if (g_os.wifi_owner == NULL) {
        g_os.wifi_owner = h;
    } else if (g_os.wifi_owner != h) {
        g_os.last_err = ERROR_SHARING_VIOLATION;
        return FALSE;
    }

    /* METHOD_BUFFERED single SystemBuffer allocation */
    sys_len = (in_len > out_len) ? in_len : out_len;
    sysbuf = (sys_len > 0u) ? (uint8_t *)malloc(sys_len) : NULL;
    if (sys_len > 0u && !sysbuf) {
        g_os.last_err = ERROR_IO_DEVICE;
        return FALSE;
    }
    if (sysbuf) memset(sysbuf, 0xA5, sys_len);
    if (in_buf && in_len > 0u) memcpy(sysbuf, in_buf, in_len);

    st = GxpWifi(sysbuf, in_len, out_len, &written);

    if (sysbuf && g_os.watch_secret &&
        buf_contains_secret(sysbuf, sys_len, g_os.watch_secret)) {
        g_os.secret_leaked_in_sysbuf = 1;
    }

    if (NT_SUCCESS(st)) {
        if (g_os.force_short_poll_reply && written >= sizeof(GXP_WIFI_POLL_HEADER)) {
            written = 8u;
        }
        if (written > out_len) written = out_len;
        if (out_buf && written > 0u) memcpy(out_buf, sysbuf, written);
        if (returned) *returned = written;
        g_os.last_err = ERROR_SUCCESS;
    } else {
        g_os.last_err = ntstatus_to_win32(st);
    }

    if (sysbuf) {
        memset(sysbuf, 0, sys_len);
        free(sysbuf);
    }
    return NT_SUCCESS(st) ? TRUE : FALSE;
}

BOOL CloseHandle(HANDLE h) {
    if (h == NULL || h == INVALID_HANDLE_VALUE) {
        g_os.last_err = ERROR_INVALID_HANDLE;
        return FALSE;
    }
    if (g_os.wifi_owner == h) {
        GxpWifiClose();
        ++g_os.gxp_close_calls;
        g_os.wifi_owner = NULL;
    }
    if (g_os.open_handles > 0) --g_os.open_handles;
    g_os.last_err = ERROR_SUCCESS;
    return TRUE;
}

DWORD GetLastError(void) { return g_os.last_err; }
DWORD GetTickCount(void) { return g_os.tick_ms; }
int lstrlenA(LPCSTR s) { return s ? (int)strlen(s) : 0; }

/* -------------------------------------------------------------------------- */
/* Helper builders for direct kernel ABI tests                                */
/* -------------------------------------------------------------------------- */

static void init_req(GXP_WIFI_REQ *r, ULONG cmd) {
    memset(r, 0, sizeof(*r));
    r->version = GXP_WIFI_ABI_VERSION;
    r->size = (ULONG)sizeof(*r);
    r->cmd = cmd;
}

/* -------------------------------------------------------------------------- */
/* Scenario 1: Kernel backend validation & fail-closed tests (K1-K15)         */
/* -------------------------------------------------------------------------- */

static void test_kernel_contract(void) {
    GXP_WIFI_REQ req;
    union {
        GXP_WIFI_REQ req;
        GXP_WIFI_BASIC_REPLY basic;
        GXP_WIFI_SEND_REPLY send;
        GXP_WIFI_POLL_REPLY poll;
        uint8_t raw[sizeof(GXP_WIFI_POLL_REPLY)];
    } mbuf;
    ULONG written = 999u;
    NTSTATUS st;
    const char *synth_pass = "SyntheticTestKey!99";

    ++g_scenarios;
    emu_reset();
    GxpWifiClose();

    /* K1: Null written or null buffer */
    init_req(&req, GXP_WIFI_CMD_PROBE);
    st = GxpWifi(&req, sizeof(req), sizeof(GXP_WIFI_BASIC_REPLY), NULL);
    CHECK("K1", st == STATUS_INVALID_PARAMETER, "NULL written rejected");
    written = 123u;
    st = GxpWifi(NULL, sizeof(req), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K1", st == STATUS_INVALID_PARAMETER && written == 0u, "NULL buffer rejected & written=0");

    /* K2: Bad input size, version, size, cmd, reserved, stray fields */
    memset(&mbuf, 0, sizeof(mbuf));
    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ) - 1u, sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER && written == 0u, "Short input rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    mbuf.req.version = 2u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Bad ABI version rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    mbuf.req.size = 40u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Bad struct size rejected");

    init_req(&mbuf.req, 99u);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Unknown cmd rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    mbuf.req.reserved = 1u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Non-zero reserved rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    mbuf.req.op = GXP_WIFI_OP_SCAN;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Non-zero op on PROBE rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_SCAN;
    mbuf.req.x = 1u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER, "Non-zero x on SCAN rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_STATUS;
    mbuf.req.text[0] = 'X';
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K2", st == STATUS_INVALID_PARAMETER && mbuf.req.text[0] == 0u,
          "Stray text on STATUS rejected and wiped");

    /* K3: Output buffer too small must not write ports */
    g_emu.port_writes = 0;
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_SCAN;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY) - 1u, &written);
    CHECK("K3", st == STATUS_BUFFER_TOO_SMALL && g_emu.port_writes == 0,
          "Too-small SEND output rejected before touching ports");

    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY) - 1u, &written);
    CHECK("K3", st == STATUS_BUFFER_TOO_SMALL, "Too-small PROBE output rejected");

    /* K4: Live port signature missing -> fail closed, zero writes */
    g_emu.present = 0;
    g_emu.port_writes = 0;
    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K4", st == STATUS_DEVICE_NOT_READY && g_emu.port_writes == 0 && written == 0u,
          "Offline port 0x5040 rejected on PROBE with zero writes");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 1u;
    mbuf.req.text_len = (ULONG)strlen(synth_pass);
    memcpy(mbuf.req.text, synth_pass, mbuf.req.text_len);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K4", st == STATUS_DEVICE_NOT_READY && g_emu.port_writes == 0 &&
          !buf_contains_secret(mbuf.raw, sizeof(GXP_WIFI_REQ), synth_pass),
          "Offline port on JOIN fails closed and wipes passphrase");
    g_emu.present = 1;

    /* K5 + K6: Invalid JOIN args rejected AND passphrase bytes wiped */
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = 3u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER, "Op 3 rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = 8u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER, "Op 8 rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 0u; /* invalid gen 0 */
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER, "JOIN with gen=0 rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = GXP_WIFI_MAX_ROW_INDEX;
    mbuf.req.y = 1u;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER, "JOIN with out-of-range row rejected");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 1u;
    mbuf.req.text_len = 7u; /* too short */
    memcpy(mbuf.req.text, "short77", 7u);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER &&
          !buf_contains_secret(mbuf.raw, sizeof(GXP_WIFI_REQ), "short77"),
          "7-char passphrase rejected and wiped");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 1u;
    mbuf.req.text_len = 64u; /* > 63 */
    memset(mbuf.req.text, 'A', 64u);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER && mbuf.req.text[0] == 0u,
          "64-char passphrase rejected and wiped");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 1u;
    mbuf.req.text_len = 9u;
    memcpy(mbuf.req.text, "good\x01pass", 9u);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER && mbuf.req.text[0] == 0u,
          "Control byte in passphrase rejected and wiped");

    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 1u;
    mbuf.req.text_len = 8u;
    memcpy(mbuf.req.text, "12345678", 8u);
    mbuf.req.text[12] = 'Z'; /* non-zero trailing byte */
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K5", st == STATUS_INVALID_PARAMETER && mbuf.req.text[0] == 0u && mbuf.req.text[12] == 0u,
          "Non-zero padding after text_len rejected and wiped");

    /* K8: Host returns seq==0 or 0xFFFFFFFF -> abort filling & error */
    g_emu.force_bad_seq = 1;
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_STATUS;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K8", st == STATUS_IO_DEVICE_ERROR && g_emu.filling == 0,
          "Zero seq aborts filling and returns IO_DEVICE_ERROR");
    g_emu.force_bad_seq = 2;
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_STATUS;
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K8", st == STATUS_IO_DEVICE_ERROR && g_emu.filling == 0,
          "0xFFFFFFFF seq aborts filling and returns IO_DEVICE_ERROR");
    g_emu.force_bad_seq = 0;

    /* K9: POLL when no op pending -> INVALID_DEVICE_STATE */
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K9", st == STATUS_INVALID_DEVICE_STATE && written == 0u,
          "POLL with nothing pending returns INVALID_DEVICE_STATE");

    /* K6 + K7 + K10: Valid WPA2 JOIN -> wiped SystemBuffer, K7 busy rejection, K10 short poll */
    emu_set_reply(2, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -54dBm TestNet", "");
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 2u;
    mbuf.req.y = 7u;
    mbuf.req.text_len = (ULONG)strlen(synth_pass);
    memcpy(mbuf.req.text, synth_pass, mbuf.req.text_len);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K6", st == STATUS_SUCCESS && written == sizeof(GXP_WIFI_SEND_REPLY) &&
          mbuf.send.seq == g_emu.seq &&
          strcmp(g_emu.last_text, synth_pass) == 0 &&
          g_emu.last_x == 2u && g_emu.last_y == 7u &&
          !buf_contains_secret(mbuf.raw, sizeof(GXP_WIFI_REQ), synth_pass),
          "Valid WPA2 JOIN delivered exact text to G9WB and wiped SystemBuffer");

    /* K7: Overlapping SEND rejected without clobbering active op, passphrase wiped */
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_JOIN;
    mbuf.req.x = 0u;
    mbuf.req.y = 7u;
    mbuf.req.text_len = (ULONG)strlen(synth_pass);
    memcpy(mbuf.req.text, synth_pass, mbuf.req.text_len);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written);
    CHECK("K7", st == STATUS_DEVICE_BUSY &&
          !buf_contains_secret(mbuf.raw, sizeof(GXP_WIFI_REQ), synth_pass),
          "Overlapping SEND returns DEVICE_BUSY and wipes passphrase");

    /* K3 on POLL: too-small output buffer must NOT consume pending reply */
    g_emu.port_reads_5048 = 0;
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY) - 4u, &written);
    CHECK("K3", st == STATUS_BUFFER_TOO_SMALL && g_emu.port_reads_5048 == 0,
          "Too-small POLL output rejected before reading 0x5048");

    /* K10: Single non-blocking POLL returns PENDING after exactly 1 read of 0x5048 */
    g_emu.port_reads_5048 = 0;
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K10", st == STATUS_SUCCESS && written == sizeof(GXP_WIFI_POLL_HEADER) &&
          mbuf.poll.hdr.kind == GXP_WIFI_POLL_PENDING && g_emu.port_reads_5048 == 1,
          "First POLL does 1 port read and returns PENDING header only");

    /* Second poll still pending */
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K10", st == STATUS_SUCCESS && mbuf.poll.hdr.kind == GXP_WIFI_POLL_PENDING,
          "Second POLL still returns PENDING");

    /* Third poll completes */
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K10", st == STATUS_SUCCESS && written == sizeof(GXP_WIFI_POLL_REPLY) &&
          mbuf.poll.hdr.kind == GXP_WIFI_POLL_STATUS &&
          strcmp(mbuf.poll.status, "connected WPA2 -54dBm TestNet") == 0,
          "Third POLL completes with full STATUS payload");

    /* K11: Corrupt total length from host -> IO_DEVICE_ERROR & pending cleared */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "ok", "");
    g_emu.corrupt_total = 128;
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_STATUS;
    CHECK("K11", GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written) == STATUS_SUCCESS,
          "SEND before corrupt_total");
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K11", st == STATUS_IO_DEVICE_ERROR && written == 0u,
          "Corrupt reply length returns IO_DEVICE_ERROR");
    g_emu.corrupt_total = 0;

    /* K12: Corrupt magic, seq, kind -> IO_DEVICE_ERROR & port reset */
    for (int mode = 0; mode < 3; ++mode) {
        emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "ok", "");
        g_emu.corrupt_magic = (mode == 0);
        g_emu.corrupt_seq   = (mode == 1);
        g_emu.corrupt_kind  = (mode == 2);
        init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
        mbuf.req.op = GXP_WIFI_OP_STATUS;
        CHECK("K12", GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written) == STATUS_SUCCESS,
              "SEND before corrupt header test");
        init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
        st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
        CHECK("K12", st == STATUS_IO_DEVICE_ERROR && written == 0u && g_emu.active == 0 && g_emu.filling == 0,
              "Corrupt G9WB header rejected and port reset");
        g_emu.corrupt_magic = g_emu.corrupt_seq = g_emu.corrupt_kind = 0;
    }

    /* K13: Unterminated host payload forced NUL-terminated */
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "", "", "");
    g_emu.fill_unterminated = 1;
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_SCAN;
    CHECK("K13", GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written) == STATUS_SUCCESS,
          "SEND before unterminated test");
    init_req(&mbuf.req, GXP_WIFI_CMD_POLL);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_POLL_REPLY), &written);
    CHECK("K13", st == STATUS_SUCCESS &&
          mbuf.poll.generation[2047] == '\0' &&
          mbuf.poll.status[255] == '\0' &&
          mbuf.poll.networks[4095] == '\0',
          "Unterminated host buffers forced NUL-terminated");
    g_emu.fill_unterminated = 0;

    /* K15: GxpWifiClose while op pending resets host port without OP_DISCONNECT */
    emu_set_reply(5, GXP_WIFI_POLL_LIST, "1", "ok", "");
    init_req(&mbuf.req, GXP_WIFI_CMD_SEND);
    mbuf.req.op = GXP_WIFI_OP_SCAN;
    CHECK("K15", GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_SEND_REPLY), &written) == STATUS_SUCCESS,
          "SEND before owner close");
    int sends_before_close = g_emu.sends_received;
    GxpWifiClose();
    CHECK("K15", g_emu.active == 0 && g_emu.filling == 0 &&
          g_emu.sends_received == sends_before_close,
          "GxpWifiClose aborts pending port state without sending OP_DISCONNECT");
    /* Next owner can PROBE and SEND cleanly */
    init_req(&mbuf.req, GXP_WIFI_CMD_PROBE);
    st = GxpWifi(&mbuf, sizeof(GXP_WIFI_REQ), sizeof(GXP_WIFI_BASIC_REPLY), &written);
    CHECK("K15", st == STATUS_SUCCESS && mbuf.basic.pending == 0u,
          "Next session sees pending=0 after GxpWifiClose");
    /* Idempotent when offline */
    g_emu.present = 0;
    GxpWifiClose();
    GxpWifiClose();
    g_emu.present = 1;
}

/* -------------------------------------------------------------------------- */
/* Scenario 2: User-mode IOCTL bridge errors, timeout, wraparound (B2-B7)     */
/* -------------------------------------------------------------------------- */

static void test_bridge_layer(void) {
    char gen[2048], st[256], nets[4096];
    HANDLE other_owner;
    GXP_WIFI_REQ preq;
    GXP_WIFI_BASIC_REPLY prep;
    DWORD ret = 0u;

    ++g_scenarios;
    emu_reset();
    os_reset();
    GxpWifiClose();

    /* B2: Driver not loaded */
    g_os.driver_loaded = 0;
    CHECK("B2", bridge_open() == 0 && bridge_last_error() == BRIDGE_ERR_NO_DRIVER &&
          g_os.open_handles == 0,
          "Missing GlassXP driver maps to BRIDGE_ERR_NO_DRIVER with 0 leaked handles");

    /* B2: Access denied */
    g_os.driver_loaded = 1;
    g_os.access_denied = 1;
    CHECK("B2", bridge_open() == 0 && bridge_last_error() == BRIDGE_ERR_ACCESS_DENIED &&
          g_os.open_handles == 0,
          "Access denied maps to BRIDGE_ERR_ACCESS_DENIED");
    g_os.access_denied = 0;

    /* B2: Central G9WB gating offline */
    g_os.central_g9wb_gated = 0;
    CHECK("B2", bridge_open() == 0 && bridge_last_error() == BRIDGE_ERR_UNAVAILABLE &&
          g_os.open_handles == 0,
          "Central G9WB unavailable maps to BRIDGE_ERR_UNAVAILABLE and closes handle");
    g_os.central_g9wb_gated = 1;

    /* B2 + B7: Another process already owns the single Wi-Fi slot */
    other_owner = CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    init_req(&preq, GXP_WIFI_CMD_PROBE);
    CHECK("B2", DeviceIoControl(other_owner, GXP_IOCTL_WIFI, &preq, sizeof(preq),
                                &prep, sizeof(prep), &ret, NULL) == TRUE,
          "Other session acquires Wi-Fi owner slot");
    CHECK("B2", bridge_open() == 0 && bridge_last_error() == BRIDGE_ERR_IN_USE &&
          g_os.open_handles == 1,
          "Second session gets BRIDGE_ERR_IN_USE and does not leak handle");
    CloseHandle(other_owner);
    CHECK("B7", g_os.open_handles == 0 && g_os.wifi_owner == NULL,
          "Closing first owner releases Wi-Fi slot");

    /* Open succeeds now */
    CHECK("B2", bridge_open() == 1 && bridge_last_error() == BRIDGE_ERR_NONE &&
          g_os.open_handles == 1,
          "bridge_open succeeds after owner release");

    /* B3 + B6: 35s poll timeout across 32-bit GetTickCount wraparound cancels kernel op */
    g_os.tick_ms = 0xFFFFFFF0u;
    emu_set_reply(100, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    CHECK("B6", bridge_send(WIFI_OP_STATUS, 0, 0, "") == 1, "Send just before tick wraparound");
    g_os.tick_ms = 0x00001000u; /* +4112 ms elapsed */
    CHECK("B6", bridge_poll(gen, st, nets) == BRIDGE_POLL_PENDING,
          "Wraparound 4.1s still PENDING (no premature timeout)");
    g_os.tick_ms = 0x000088B0u; /* +35008 ms elapsed >= 35000 ms */
    CHECK("B3", bridge_poll(gen, st, nets) == BRIDGE_POLL_ERR_TIMEOUT,
          "35s elapsed triggers BRIDGE_POLL_ERR_TIMEOUT");

    /* Because B3 issued GXP_WIFI_CMD_CANCEL, next send succeeds (no DEVICE_BUSY)! */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    CHECK("B3", bridge_send(WIFI_OP_STATUS, 0, 0, "") == 1,
          "Next bridge_send succeeds immediately after timeout CANCEL");
    CHECK("B3", bridge_poll(gen, st, nets) == BRIDGE_POLL_STATUS &&
          strcmp(st, "disconnected") == 0,
          "Subsequent poll returns fresh status");

    /* B4: Short IOCTL reply rejected as BRIDGE_POLL_ERR_IO */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    CHECK("B4", bridge_send(WIFI_OP_STATUS, 0, 0, "") == 1, "Send for short reply check");
    g_os.force_short_poll_reply = 1;
    CHECK("B4", bridge_poll(gen, st, nets) == BRIDGE_POLL_ERR_IO,
          "Short poll output rejected as BRIDGE_POLL_ERR_IO");
    g_os.force_short_poll_reply = 0;

    /* B5: Passphrase never lingers in kernel SystemBuffer across bridge_send */
    g_os.watch_secret = "PassphraseOnlyInTransit!42";
    g_os.secret_leaked_in_sysbuf = 0;
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "connected WPA2 -51dBm SynthAP", "");
    CHECK("B5", bridge_send(WIFI_OP_JOIN, 0, 1, g_os.watch_secret) == 1,
          "bridge_send WPA2 JOIN succeeded");
    CHECK("B5", g_os.secret_leaked_in_sysbuf == 0,
          "Zero passphrase bytes remained in METHOD_BUFFERED SystemBuffer");
    CHECK("B5", bridge_poll(gen, st, nets) == BRIDGE_POLL_STATUS,
          "WPA2 JOIN poll completed");
    g_os.watch_secret = NULL;

    /* B7: bridge_close releases handle and triggers GxpWifiClose */
    int closes_before = g_os.gxp_close_calls;
    bridge_close();
    CHECK("B7", g_os.open_handles == 0 && g_os.gxp_close_calls == closes_before + 1,
          "bridge_close closes handle and invokes GxpWifiClose");
}

/* -------------------------------------------------------------------------- */
/* Helper to pump WifiAction -> real bridge.c -> kernel -> G9WebIo -> logic   */
/* -------------------------------------------------------------------------- */

static void pump_action(WifiController *c, const WifiAction *act,
                        const char *pass_override, unsigned int now_ms) {
    WifiAction next;
    int sent;

    if (!act || act->kind == WIFI_ACT_NONE) return;
    g_os.tick_ms = now_ms;

    if (act->kind == WIFI_ACT_REOPEN_AND_STATUS) {
        int ok = bridge_open();
        wifi_ctrl_on_reopen_result(c, ok,
                                   ok ? NULL : bridge_error_message(bridge_last_error()),
                                   now_ms, &next);
        if (next.kind == WIFI_ACT_SEND_OP) {
            sent = bridge_send(next.op, next.x, next.y, "");
            wifi_ctrl_on_send_result(c, &next, sent, now_ms);
        }
        return;
    }
    if (act->kind == WIFI_ACT_SEND_OP) {
        sent = bridge_send(act->op, act->x, act->y, "");
        wifi_ctrl_on_send_result(c, act, sent, now_ms);
        return;
    }
    if (act->kind == WIFI_ACT_SEND_WPA2_JOIN) {
        sent = bridge_send(WIFI_OP_JOIN, act->x, act->y, pass_override ? pass_override : "");
        wifi_ctrl_on_send_result(c, act, sent, now_ms);
    }
}

static void drain_reply(WifiController *c, const char *pass_override, unsigned int *now_ms) {
    char gen[2048], st[256], nets[4096];
    WifiAction act;
    int r;

    while (c->active_op != WIFI_OP_NONE) {
        *now_ms += 100u;
        g_os.tick_ms = *now_ms;
        r = bridge_poll(gen, st, nets);
        if (r == BRIDGE_POLL_PENDING) continue;
        wifi_ctrl_on_reply(c, r, gen, st, nets, *now_ms, &act);
        if (act.kind != WIFI_ACT_NONE) {
            pump_action(c, &act, pass_override, *now_ms);
        }
        break;
    }
}

/* -------------------------------------------------------------------------- */
/* Scenario 3: End-to-End Scan, WPA2 Join, Signal Bars, Assisted Recovery     */
/* -------------------------------------------------------------------------- */

static void test_e2e_wpa2_and_bars(void) {
    WifiController c;
    WifiAction act;
    unsigned int now = 1000u;
    int ok;

    ++g_scenarios;
    emu_reset();
    os_reset();
    GxpWifiClose();

    /* Signal bar mapping checks */
    CHECK("L1", wifi_calc_bars(-48) == 4, "-48 dBm -> 4 bars");
    CHECK("L1", wifi_calc_bars(-55) == 4, "-55 dBm -> 4 bars");
    CHECK("L1", wifi_calc_bars(-63) == 3, "-63 dBm -> 3 bars");
    CHECK("L1", wifi_calc_bars(-71) == 2, "-71 dBm -> 2 bars");
    CHECK("L1", wifi_calc_bars(-85) == 1, "-85 dBm -> 1 bar");
    CHECK("L1", wifi_calc_bars(-127) == 1, "-127 dBm -> 1 bar");
    CHECK("L1", wifi_calc_bars(0) == WIFI_LEVEL_UNKNOWN, "0 dBm -> UNKNOWN");
    CHECK("L1", wifi_calc_bars(-128) == WIFI_LEVEL_UNKNOWN, "-128 dBm -> UNKNOWN");

    /* Left-to-right status parser never misreads SSID containing -50dBm */
    {
        WifiParsedStatus ps;
        wifi_parse_status("connected WPA2 Cafe -50dBm Guest", &ps);
        CHECK("L1", ps.kind == WIFI_ST_CONNECTED && ps.sec == WIFI_SEC_WPA2 &&
              ps.has_rssi == 0 && strcmp(ps.ssid, "Cafe -50dBm Guest") == 0,
              "SSID containing -50dBm is not misread as RSSI");
    }

    ok = bridge_open();
    CHECK("L5", ok == 1, "bridge_open for E2E WPA2 workflow");

    /* Startup: OP_STATUS -> disconnected -> auto OP_SCAN -> empty first scan -> 5s retry */
    emu_set_reply(1, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    wifi_ctrl_init(&c, ok, NULL, now, &act);
    CHECK("L5", act.kind == WIFI_ACT_SEND_OP && act.op == WIFI_OP_STATUS,
          "Init starts with OP_STATUS");
    pump_action(&c, &act, NULL, now);

    drain_reply(&c, NULL, &now); /* finishes STATUS, dispatches auto SCAN */
    CHECK("L5", c.active_op == WIFI_OP_SCAN, "Startup queued OP_SCAN after OP_STATUS");
    /* Empty first scan triggers 5s startup retry */
    emu_set_reply(1, GXP_WIFI_POLL_LIST, "1", "ok", "");
    drain_reply(&c, NULL, &now); /* finishes empty SCAN, arms 5s retry */
    CHECK("L5", c.scan_retry_pending == 1 && c.net_count == 0,
          "Empty initial scan arms startup retry");

    /* Advance 5s -> tick triggers retry scan with 5 synthetic entries */
    now += WIFI_SCAN_RETRY_1_MS;
    emu_set_reply(1, GXP_WIFI_POLL_LIST, "2", "ok",
                  "WPA2\t-48\tSynthWPA2\n"
                  "OPEN\t-63\tSynthOpen\n"
                  "WPA3\t-71\tSynthWPA3\n"
                  "OTHER\t-85\tSynthOther\n"
                  "WPA2\t0\tNoRssiNet\n"
                  "BADROW\n");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    CHECK("L5", act.kind == WIFI_ACT_SEND_OP && act.op == WIFI_OP_SCAN,
          "5s backoff fires startup retry scan");
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L1", c.scan_gen == 2 && c.net_count == 6 &&
          c.nets[0].sec == WIFI_SEC_WPA2 && c.nets[0].has_rssi == 1 && c.nets[0].rssi_dbm == -48 &&
          c.nets[1].sec == WIFI_SEC_OPEN && c.nets[1].rssi_dbm == -63 &&
          c.nets[2].sec == WIFI_SEC_WPA3 && !wifi_is_supported_sec(c.nets[2].sec) &&
          c.nets[4].has_rssi == 0 &&
          c.nets[5].sec == WIFI_SEC_UNSUPPORTED,
          "Parsed scan rows with valid/invalid RSSI, security types, and malformed row");

    /* Stale scan generation on join triggers automatic scan refresh */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "stale scan generation", "");
    CHECK("L2", wifi_ctrl_user_join_wpa2(&c, 0, 2, "SynthWPA2", now, &act) == 1,
          "User WPA2 join accepted for gen 2");
    pump_action(&c, &act, "SyntheticPass!01", now);
    /* Next queued op will be auto SCAN after stale gen reply */
    drain_reply(&c, NULL, &now);
    CHECK("L2", c.active_op == WIFI_OP_SCAN,
          "Stale scan generation automatically triggered refresh scan");
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "3", "ok",
                  "WPA2\t-52\tSynthWPA2\n"
                  "OPEN\t-60\tSynthWPA2\n"); /* evil OPEN twin with same SSID! */
    drain_reply(&c, NULL, &now);
    CHECK("L2", c.scan_gen == 3 && c.net_count == 2, "Refreshed to gen 3");

    /* Actual WPA2 join on gen 3 -> connected, 4 bars, zero secret in SysBuf, tooltip has no SSID */
    g_os.watch_secret = "SyntheticPass!02";
    g_os.secret_leaked_in_sysbuf = 0;
    emu_set_reply(1, GXP_WIFI_POLL_STATUS, "", "connected WPA2 -52dBm SynthWPA2", "");
    CHECK("L2", wifi_ctrl_user_join_wpa2(&c, 0, 3, "SynthWPA2", now, &act) == 1,
          "User WPA2 join on fresh gen 3");
    pump_action(&c, &act, g_os.watch_secret, now);
    CHECK("K6", g_os.secret_leaked_in_sysbuf == 0, "Zero secret retained in SystemBuffer");
    g_os.watch_secret = NULL;
    drain_reply(&c, NULL, &now);
    CHECK("L6", c.phase == WIFI_PHASE_CONNECTED && c.conn_valid == 1 &&
          wifi_ctrl_tray_level(&c) == 4 && c.tray_dbm == -52 &&
          strstr(c.status_text, "Connected to SynthWPA2 (WPA2, -52 dBm)") != NULL,
          "Connected WPA2 shows 4 bars and formatted status");
    CHECK("U2", wifi_ctrl_tray_tip(&c) == NULL,
          "Connected tray tip uses numeric bars/dBm template (never SSID)");

    /* L6: Manual refresh while connected preserves Connected status summary */
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "4", "ok", "WPA2\t-54\tSynthWPA2\n");
    wifi_ctrl_user_refresh(&c, 0, NULL, now, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L6", c.conn_valid == 1 &&
          strstr(c.status_text, "Connected to SynthWPA2 (WPA2, -52 dBm)") != NULL,
          "Manual scan preserves connected status instead of overwriting with ok");

    /* L3: Temporary disconnect on WPA2 -> assisted recovery ONLY (never auto-joins, never downgrades to OPEN twin) */
    now += WIFI_STATUS_FAST_MS;
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected: link lost", "");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.phase == WIFI_PHASE_RECOVERING && c.recov_mode == WIFI_RECOV_ASSISTED &&
          wifi_ctrl_tray_level(&c) == WIFI_LEVEL_OFF,
          "WPA2 temporary drop enters assisted recovery with tray OFF");

    /* Advance 3s -> scan finds ONLY OPEN twin with same SSID -> MUST NOT downgrade! */
    now += WIFI_RECOV_DELAY_1_MS;
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "5", "ok", "OPEN\t-50\tSynthWPA2\n");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    CHECK("L3", act.kind == WIFI_ACT_SEND_OP && act.op == WIFI_OP_SCAN,
          "Recovery attempt 1 scans");
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.active_op == WIFI_OP_NONE && c.recov_mode == WIFI_RECOV_ASSISTED &&
          c.recov_target_visible == 0,
          "OPEN twin with same SSID does NOT satisfy WPA2 recovery target");

    /* Advance 8s -> scan finds exact (WPA2, SynthWPA2) -> prompts user, NEVER auto-joins */
    now += WIFI_RECOV_DELAY_2_MS;
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "6", "ok",
                  "OPEN\t-50\tSynthWPA2\n"
                  "WPA2\t-60\tSynthWPA2\n");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.active_op == WIFI_OP_NONE && c.recov_target_visible == 1 &&
          wifi_ctrl_recommend_selection(&c, 0, -1, 0, "", 0) == 1 &&
          strstr(c.status_text, "re-enter passphrase") != NULL,
          "WPA2 target re-selected and prompts user without auto-joining or caching secrets");

    bridge_close();
}

/* -------------------------------------------------------------------------- */
/* Scenario 4: OPEN Auto-Recovery, Security Drop Fail-Closed, Disconnect,     */
/*             and 3-Error Bridge Reopen (L3, L4, L5)                         */
/* -------------------------------------------------------------------------- */

static void test_e2e_open_recovery_and_failclosed(void) {
    WifiController c;
    WifiAction act;
    unsigned int now = 50000u;

    ++g_scenarios;
    emu_reset();
    os_reset();
    GxpWifiClose();

    CHECK("L3", bridge_open() == 1, "bridge_open for OPEN recovery scenario");
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    wifi_ctrl_init(&c, 1, NULL, now, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.active_op == WIFI_OP_SCAN, "Startup queued OP_SCAN in OPEN scenario");
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "10", "ok", "OPEN\t-66\tLabOpen\n");
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.scan_gen == 10 && c.net_count == 1, "Initial scan lists LabOpen");

    /* User confirms OPEN join */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "connected OPEN -66dBm LabOpen", "");
    CHECK("L3", wifi_ctrl_user_join_open(&c, 0, 10, "LabOpen", now, &act) == 1,
          "User OPEN join");
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.conn_valid == 1 && c.user_joined_open == 1 && wifi_ctrl_tray_level(&c) == 3,
          "Connected to LabOpen (3 bars) and marked session-confirmed OPEN");

    /* Temporary disconnect -> auto re-scan -> auto rejoin on fresh generation */
    now += WIFI_STATUS_FAST_MS;
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected: disassoc", "");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.recov_mode == WIFI_RECOV_OPEN_AUTO,
          "Session-confirmed OPEN enters OPEN_AUTO recovery");

    now += WIFI_RECOV_DELAY_1_MS;
    emu_set_reply(0, GXP_WIFI_POLL_LIST, "11", "ok",
                  "OPEN\t-70\tOtherOpen\n"
                  "OPEN\t-62\tLabOpen\n");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now); /* finishes SCAN -> immediately dispatches auto JOIN row 1 gen 11 */
    CHECK("L3", c.active_op == WIFI_OP_JOIN && c.active_is_auto == 1 &&
          g_emu.last_op == WIFI_OP_JOIN && g_emu.last_x == 1u && g_emu.last_y == 11u &&
          g_emu.last_text[0] == '\0',
          "OPEN_AUTO rejoins exact matching row 1 on fresh gen 11 (not OtherOpen)");

    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "connected OPEN -62dBm LabOpen", "");
    drain_reply(&c, NULL, &now);
    CHECK("L3", c.phase == WIFI_PHASE_CONNECTED && c.conn_valid == 1 && wifi_ctrl_tray_level(&c) == 3,
          "OPEN_AUTO reconnected cleanly");

    /* L4: Security drop (bssid changed) MUST fail closed and NOT auto-rejoin */
    now += WIFI_STATUS_FAST_MS;
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected: bssid changed", "");
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L4", c.phase == WIFI_PHASE_LINK_LOST && c.recov_mode == WIFI_RECOV_NONE &&
          c.recov_security_blocked == 1 && c.user_joined_open == 0,
          "Security drop stops recovery fail-closed and clears user_joined_open");

    /* Rejoin OPEN, then intentional Disconnect -> blocks auto-recovery */
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "connected OPEN -60dBm LabOpen", "");
    CHECK("L4", wifi_ctrl_user_join_open(&c, 1, 11, "LabOpen", now, &act) == 1,
          "Manual rejoin LabOpen");
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);

    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    wifi_ctrl_user_disconnect(&c, now, &act);
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L4", c.user_disconnected == 1 && c.user_joined_open == 0 &&
          c.recov_mode == WIFI_RECOV_NONE && wifi_ctrl_tray_level(&c) == WIFI_LEVEL_OFF,
          "Intentional disconnect blocks recovery and clears tray");

    /* L5: 3 consecutive status poll errors trigger REOPEN_AND_STATUS */
    g_emu.corrupt_total = 42;
    for (int i = 0; i < 3; ++i) {
        now += WIFI_STATUS_IDLE_MS;
        wifi_ctrl_on_tick(&c, now, 0, 0, &act);
        CHECK("L5", act.kind == WIFI_ACT_SEND_OP && act.op == WIFI_OP_STATUS,
              "Status tick before reopen threshold");
        pump_action(&c, &act, NULL, now);
        drain_reply(&c, NULL, &now);
    }
    CHECK("L5", c.consecutive_bridge_errs == 3, "Three consecutive errors recorded");
    g_emu.corrupt_total = 0;
    emu_set_reply(0, GXP_WIFI_POLL_STATUS, "", "disconnected", "");
    now += WIFI_STATUS_IDLE_MS;
    wifi_ctrl_on_tick(&c, now, 0, 0, &act);
    CHECK("L5", act.kind == WIFI_ACT_REOPEN_AND_STATUS,
          "3rd error triggers WIFI_ACT_REOPEN_AND_STATUS");
    pump_action(&c, &act, NULL, now);
    drain_reply(&c, NULL, &now);
    CHECK("L5", c.bridge_ready == 1 && c.consecutive_bridge_errs == 0,
          "Reopen recovered cleanly and reset error counter");

    bridge_close();
}

/* -------------------------------------------------------------------------- */
/* Scenario 5: Supervised /radiotest E2E (R1-R12)                             */
/* Exercises verbatim radiotest.c + wifi_logic.c + bridge.c + wifi_kernel.c   */
/* over a simulated Explorer tray, picker window, and listbox.                */
/* -------------------------------------------------------------------------- */

typedef struct {
    WifiController ctrl;
    int explorer_rc;
    int win_alive;
    int win_visible;
    int win_iconic;
    int win_destroyed;
    int icon_activated;
    int activate_pending;
    int close_pending;
    int destroy_pending;
    int quit_posted;

    int tray_present;
    int tray_icons[6];
    int tray_cur_level;
    int tray_cur_dbm;
    int tray_adds;
    int tray_mods;
    int tray_del_ok;
    int tray_ghost_after_del;
    char tray_tip[64];

    int list_count;
    char list_items[WIFI_MAX_NETWORKS][WIFI_MAX_SSID_BUF];
    int list_sel;
    char status_text[320];
    char hint_text[320];
    int pass_len;
    int join_enabled;
    int disc_enabled;
    int refresh_enabled;
    int close_enabled;

    int poll_armed;
    int last_poll_res;
    char last_scan_status[256];
    int mutation_attempts;
} SimRadioUi;

static SimRadioUi g_rt;

static void rt_sim_sync_ui(void) {
    int level;
    const char *state_tip;
    char tip[64];
    char hint[WIFI_MAX_HINT_BUF];
    int busy = wifi_ctrl_is_user_busy(&g_rt.ctrl);

    if (g_rt.ctrl.status_text[0]) {
        snprintf(g_rt.status_text, sizeof(g_rt.status_text), "Status: %s",
                 g_rt.ctrl.status_text);
    }
    g_rt.refresh_enabled = !busy;
    g_rt.disc_enabled = wifi_ctrl_can_disconnect(&g_rt.ctrl);
    g_rt.join_enabled = 0;
    if (g_rt.ctrl.bridge_ready && g_rt.ctrl.scan_gen > 0 &&
        g_rt.list_sel >= 0 && g_rt.list_sel < g_rt.ctrl.net_count) {
        int sec = g_rt.ctrl.nets[g_rt.list_sel].sec;
        if (sec == WIFI_SEC_WPA2) {
            g_rt.join_enabled = (!busy && g_rt.pass_len >= WIFI_MIN_PASS_LEN &&
                                 g_rt.pass_len <= WIFI_MAX_PASS_LEN);
        } else if (sec == WIFI_SEC_OPEN) {
            g_rt.join_enabled = !busy;
        }
    }
    wifi_ctrl_format_hint(&g_rt.ctrl, g_rt.list_sel, g_rt.pass_len,
                          hint, (int)sizeof(hint));
    if (hint[0]) {
        strncpy(g_rt.hint_text, hint, sizeof(g_rt.hint_text) - 1);
        g_rt.hint_text[sizeof(g_rt.hint_text) - 1] = '\0';
    }

    level = wifi_ctrl_tray_level(&g_rt.ctrl);
    state_tip = wifi_ctrl_tray_tip(&g_rt.ctrl);
    if (level < 0 || level > WIFI_LEVEL_UNKNOWN) level = WIFI_LEVEL_UNKNOWN;
    g_rt.tray_icons[level] = 1;
    if (state_tip && state_tip[0]) {
        strncpy(tip, state_tip, sizeof(tip) - 1);
        tip[sizeof(tip) - 1] = '\0';
    } else if (level == WIFI_LEVEL_OFF) {
        strcpy(tip, "Wi-Fi - Not connected");
    } else if (level == WIFI_LEVEL_UNKNOWN) {
        strcpy(tip, "Wi-Fi - Signal unavailable");
    } else {
        snprintf(tip, sizeof(tip), "Wi-Fi - Connected (%d/4 bars, %d dBm)",
                 level, g_rt.ctrl.tray_dbm);
    }
    if (!g_rt.tray_present || g_rt.tray_cur_level != level ||
        strcmp(g_rt.tray_tip, tip) != 0) {
        if (g_rt.tray_present) {
            ++g_rt.tray_mods;
        } else {
            g_rt.tray_present = 1;
            ++g_rt.tray_adds;
        }
        g_rt.tray_cur_level = level;
        g_rt.tray_cur_dbm = g_rt.ctrl.tray_dbm;
        strncpy(g_rt.tray_tip, tip, sizeof(g_rt.tray_tip) - 1);
        g_rt.tray_tip[sizeof(g_rt.tray_tip) - 1] = '\0';
    }
}

static void rt_sim_exec_action(const WifiAction *act) {
    if (!act || act->kind == WIFI_ACT_NONE) return;
    if (act->kind == WIFI_ACT_SEND_WPA2_JOIN ||
        (act->kind == WIFI_ACT_SEND_OP &&
         (act->op == WIFI_OP_JOIN || act->op == WIFI_OP_DISCONNECT))) {
        ++g_rt.mutation_attempts;
        return;
    }
    if (act->kind == WIFI_ACT_SEND_OP) {
        int sent = bridge_send(act->op, act->x, act->y, "");
        wifi_ctrl_on_send_result(&g_rt.ctrl, act, sent, g_os.tick_ms);
        if (sent) g_rt.poll_armed = 1;
    }
}

static unsigned int rt_hook_now_ms(void) { return g_os.tick_ms; }
static void rt_hook_sleep_ms(unsigned int ms) { g_os.tick_ms += ms; }

static void rt_hook_pump_once(int *saw_quit) {
    if (g_rt.activate_pending) {
        g_rt.activate_pending = 0;
        g_rt.icon_activated = 1;
        g_rt.win_visible = 1;
        g_rt.win_iconic = 0;
    }
    if (g_rt.close_pending) {
        g_rt.close_pending = 0;
        if (g_rt.tray_present) {
            ++g_rt.tray_mods;
            wifi_ctrl_on_hide(&g_rt.ctrl);
            rt_sim_sync_ui();
            g_rt.win_visible = 0;
        }
    }
    if (g_rt.destroy_pending) {
        g_rt.destroy_pending = 0;
        g_rt.win_alive = 0;
        g_rt.win_visible = 0;
        g_rt.win_destroyed = 1;
        g_rt.poll_armed = 0;
        if (g_rt.tray_present) {
            g_rt.tray_present = 0;
            g_rt.tray_del_ok = 1;
            g_rt.tray_cur_level = -1;
            g_rt.tray_cur_dbm = 0;
            g_rt.tray_tip[0] = '\0';
        }
        bridge_close();
        g_rt.quit_posted = 1;
    }
    if (g_rt.poll_armed && g_rt.ctrl.active_op != WIFI_OP_NONE) {
        char gen[2048], st[256], nets[4096];
        int r = bridge_poll(gen, st, nets);
        if (r != BRIDGE_POLL_PENDING) {
            int finished_op = g_rt.ctrl.active_op;
            WifiAction act;
            g_rt.poll_armed = 0;
            g_rt.last_poll_res = r;
            if (finished_op == WIFI_OP_SCAN) {
                wifi_sanitize_text(st, g_rt.last_scan_status,
                                   (int)sizeof(g_rt.last_scan_status));
            }
            wifi_ctrl_on_reply(&g_rt.ctrl, r, gen, st, nets, g_os.tick_ms, &act);
            if (g_rt.ctrl.list_updated) {
                int i;
                g_rt.ctrl.list_updated = 0;
                g_rt.list_count = g_rt.ctrl.net_count;
                for (i = 0; i < g_rt.list_count; ++i) {
                    strncpy(g_rt.list_items[i], g_rt.ctrl.nets[i].ssid,
                            WIFI_MAX_SSID_BUF - 1);
                    g_rt.list_items[i][WIFI_MAX_SSID_BUF - 1] = '\0';
                }
                g_rt.list_sel = -1;
            }
            rt_sim_exec_action(&act);
            rt_sim_sync_ui();
        }
    }
    if (g_rt.quit_posted) {
        g_rt.quit_posted = 0;
        if (saw_quit) *saw_quit = 1;
    }
}

static int rt_hook_check_explorer(void) { return g_rt.explorer_rc; }
static int rt_hook_create_picker(void) {
    g_rt.win_alive = 1;
    g_rt.win_visible = 0;
    g_rt.win_iconic = 0;
    g_rt.close_enabled = 1;
    return GXP_RADIOTEST_OK;
}
static int rt_hook_controls_created(void) { return g_rt.win_alive; }
static int rt_hook_controls_visible(void) { return g_rt.win_alive && g_rt.win_visible; }
static int rt_hook_win_alive(void) { return g_rt.win_alive; }
static int rt_hook_win_visible(void) { return g_rt.win_visible; }
static int rt_hook_win_iconic(void) { return g_rt.win_iconic; }
static int rt_hook_geometry(void) { return g_rt.win_alive && g_rt.win_visible; }

static void rt_hook_tray_start(void) {
    g_rt.tray_adds = 0;
    g_rt.tray_mods = 0;
    g_rt.tray_del_ok = 0;
    g_rt.tray_present = 1;
    g_rt.tray_icons[WIFI_LEVEL_UNKNOWN] = 1;
    g_rt.tray_cur_level = WIFI_LEVEL_UNKNOWN;
    g_rt.tray_cur_dbm = 0;
    strcpy(g_rt.tray_tip, "Wi-Fi - Signal unavailable");
    g_rt.tray_adds = 1;
}
static int rt_hook_tray_present(void) { return g_rt.tray_present; }
static int rt_hook_tray_has_icon(int lvl) {
    return (lvl >= 0 && lvl <= WIFI_LEVEL_UNKNOWN) ? g_rt.tray_icons[lvl] : 0;
}
static int rt_hook_tray_icon_matches(int lvl) {
    return g_rt.tray_present && lvl >= 0 && lvl <= WIFI_LEVEL_UNKNOWN &&
           g_rt.tray_icons[lvl] && g_rt.tray_cur_level == lvl;
}
static int rt_hook_tray_cur_level(void) { return g_rt.tray_present ? g_rt.tray_cur_level : -1; }
static int rt_hook_tray_cur_dbm(void) { return g_rt.tray_present ? g_rt.tray_cur_dbm : 0; }
static int rt_hook_tray_adds(void) { return g_rt.tray_adds; }
static int rt_hook_tray_mods(void) { return g_rt.tray_mods; }
static int rt_hook_tray_available(void) {
    if (!g_rt.tray_present) return 0;
    ++g_rt.tray_mods;
    return 1;
}
static int rt_hook_tray_del_ok(void) { return g_rt.tray_del_ok; }
static void rt_hook_tray_tip(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    strncpy(buf, g_rt.tray_present ? g_rt.tray_tip : "", (size_t)(cap - 1));
    buf[cap - 1] = '\0';
}
static void rt_hook_tray_stop(void) {
    if (g_rt.tray_present) {
        g_rt.tray_present = 0;
        g_rt.tray_del_ok = 1;
    }
    g_rt.tray_cur_level = -1;
}
static int rt_hook_tray_probe_after_del(void) { return g_rt.tray_ghost_after_del; }

static int rt_hook_start_initial_status(void) {
    WifiAction act;
    wifi_ctrl_init(&g_rt.ctrl, 1, NULL, g_os.tick_ms, &act);
    g_rt.ctrl.startup_scan_pending = 0;
    g_rt.ctrl.status_timer_armed = 0;
    g_rt.last_poll_res = WIFI_POLL_PENDING;
    rt_sim_exec_action(&act);
    rt_sim_sync_ui();
    return g_rt.ctrl.active_op == WIFI_OP_STATUS ? 1 : 0;
}

static int rt_hook_start_status(void) {
    WifiAction act;
    memset(&act, 0, sizeof(act));
    act.kind = WIFI_ACT_SEND_OP;
    act.op = WIFI_OP_STATUS;
    act.is_auto = 1;
    g_rt.last_poll_res = WIFI_POLL_PENDING;
    rt_sim_exec_action(&act);
    rt_sim_sync_ui();
    return g_rt.ctrl.active_op == WIFI_OP_STATUS ? 1 : 0;
}

static int rt_hook_start_scan(void) {
    WifiAction act;
    g_rt.last_poll_res = WIFI_POLL_PENDING;
    g_rt.last_scan_status[0] = '\0';
    wifi_ctrl_user_refresh(&g_rt.ctrl, 0, NULL, g_os.tick_ms, &act);
    g_rt.ctrl.manual_scan_retry_armed = 0;
    rt_sim_exec_action(&act);
    rt_sim_sync_ui();
    return g_rt.ctrl.active_op == WIFI_OP_SCAN ? 1 : 0;
}

static int rt_hook_active_op(void) { return g_rt.ctrl.active_op; }
static int rt_hook_last_poll_res(void) { return g_rt.last_poll_res; }
static void rt_hook_last_scan_status(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    strncpy(buf, g_rt.last_scan_status, (size_t)(cap - 1));
    buf[cap - 1] = '\0';
}
static const WifiController *rt_hook_ctrl(void) { return &g_rt.ctrl; }
static int rt_hook_bars(int dbm) { return wifi_calc_bars(dbm); }

static int rt_hook_post_activate(void) { g_rt.activate_pending = 1; return 1; }
static int rt_hook_icon_activated(void) { return g_rt.icon_activated; }
static void rt_hook_reset_activated(void) { g_rt.icon_activated = 0; }
static void rt_hook_repaint(void) {}
static int rt_hook_pre_scan_ui(void) {
    if (strncmp(g_rt.status_text, "Status: Connected", 17) != 0) return 0;
    if (g_rt.pass_len != 0) return 0;
    if (g_rt.join_enabled) return 0;
    if (!g_rt.disc_enabled || !g_rt.refresh_enabled || !g_rt.close_enabled) return 0;
    return 1;
}
static int rt_hook_list_count(void) { return g_rt.list_count; }
static int rt_hook_select_row(int idx, const char *expected_ssid) {
    if (idx < 0 || idx >= g_rt.list_count || !expected_ssid) return 0;
    if (strcmp(g_rt.list_items[idx], expected_ssid) != 0) return 0;
    g_rt.list_sel = idx;
    g_rt.pass_len = 0;
    rt_sim_sync_ui();
    return 1;
}
static int rt_hook_post_select_ui(int expected_idx) {
    if (g_rt.list_sel != expected_idx) return 0;
    if (strncmp(g_rt.status_text, "Status: Connected", 17) != 0) return 0;
    if (strncmp(g_rt.hint_text, "Connected to ", 13) != 0) return 0;
    if (g_rt.pass_len != 0) return 0;
    if (g_rt.join_enabled) return 0;
    if (!g_rt.disc_enabled || !g_rt.close_enabled) return 0;
    return 1;
}
static int rt_hook_mutations(void) { return g_rt.mutation_attempts; }
static void rt_hook_click_close(void) { g_rt.close_pending = 1; }
static void rt_hook_destroy(void) { g_rt.destroy_pending = 1; }
static int rt_hook_destroyed(void) { return g_rt.win_destroyed; }

static void rt_reset_harness(RadioTestHooks *hooks) {
    emu_reset();
    os_reset();
    GxpWifiClose();
    memset(&g_rt, 0, sizeof(g_rt));
    g_rt.tray_cur_level = -1;
    g_rt.list_sel = -1;

    memset(hooks, 0, sizeof(*hooks));
    hooks->now_ms = rt_hook_now_ms;
    hooks->sleep_ms = rt_hook_sleep_ms;
    hooks->pump_once = rt_hook_pump_once;
    hooks->check_explorer = rt_hook_check_explorer;
    hooks->create_picker = rt_hook_create_picker;
    hooks->verify_controls_created = rt_hook_controls_created;
    hooks->verify_controls_visible = rt_hook_controls_visible;
    hooks->is_window_alive = rt_hook_win_alive;
    hooks->is_window_visible = rt_hook_win_visible;
    hooks->is_window_iconic = rt_hook_win_iconic;
    hooks->verify_picker_geometry = rt_hook_geometry;
    hooks->tray_start = rt_hook_tray_start;
    hooks->tray_is_present = rt_hook_tray_present;
    hooks->tray_has_icon = rt_hook_tray_has_icon;
    hooks->tray_icon_matches = rt_hook_tray_icon_matches;
    hooks->tray_current_level = rt_hook_tray_cur_level;
    hooks->tray_current_dbm = rt_hook_tray_cur_dbm;
    hooks->tray_add_count = rt_hook_tray_adds;
    hooks->tray_modify_count = rt_hook_tray_mods;
    hooks->tray_available = rt_hook_tray_available;
    hooks->tray_last_delete_ok = rt_hook_tray_del_ok;
    hooks->tray_current_tip = rt_hook_tray_tip;
    hooks->tray_stop = rt_hook_tray_stop;
    hooks->tray_probe_after_delete = rt_hook_tray_probe_after_del;
    hooks->bridge_open = bridge_open;
    hooks->bridge_last_error = bridge_last_error;
    hooks->bridge_close = bridge_close;
    hooks->start_initial_status = rt_hook_start_initial_status;
    hooks->start_status = rt_hook_start_status;
    hooks->start_scan = rt_hook_start_scan;
    hooks->active_op = rt_hook_active_op;
    hooks->last_poll_res = rt_hook_last_poll_res;
    hooks->get_last_scan_status = rt_hook_last_scan_status;
    hooks->ctrl = rt_hook_ctrl;
    hooks->wifi_bars_for_dbm = rt_hook_bars;
    hooks->post_tray_activate = rt_hook_post_activate;
    hooks->icon_activated = rt_hook_icon_activated;
    hooks->reset_icon_activated = rt_hook_reset_activated;
    hooks->repaint_picker = rt_hook_repaint;
    hooks->verify_pre_scan_ui = rt_hook_pre_scan_ui;
    hooks->list_count = rt_hook_list_count;
    hooks->select_list_row = rt_hook_select_row;
    hooks->verify_post_select_ui = rt_hook_post_select_ui;
    hooks->mutation_attempts = rt_hook_mutations;
    hooks->click_close = rt_hook_click_close;
    hooks->destroy_picker = rt_hook_destroy;
    hooks->window_destroyed = rt_hook_destroyed;
}

static void test_e2e_radiotest(void) {
    RadioTestHooks hooks;
    int rc;

    ++g_scenarios;

    /* R2: Command-line parsing */
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE") == GXP_CMD_NORMAL,
          "No args -> NORMAL");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /tray") == GXP_CMD_TRAY,
          "/tray -> TRAY");
    CHECK("R2", radiotest_parse_cmdline("\"C:\\GXP\\GXPWIFI.EXE\" /traytest") == GXP_CMD_TRAYTEST,
          "/traytest -> TRAYTEST");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /radiotest") == GXP_CMD_RADIOTEST,
          "/radiotest -> RADIOTEST");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE -RadioTest") == GXP_CMD_RADIOTEST,
          "-RadioTest -> RADIOTEST");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /radiotest /tray") == GXP_CMD_INVALID,
          "/radiotest /tray -> INVALID");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /radiotest /traytest") == GXP_CMD_INVALID,
          "/radiotest /traytest -> INVALID");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /radiotest extra") == GXP_CMD_INVALID,
          "/radiotest extra -> INVALID");
    CHECK("R2", radiotest_parse_cmdline("GXPWIFI.EXE /radiotest /radiotest") == GXP_CMD_INVALID,
          "duplicate /radiotest -> INVALID");

    /* R1/R7/R8/R9/R10/R11: Full happy path with OPEN evil twin + RSSI shift */
    rt_reset_harness(&hooks);
    emu_push_reply(1, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -52dBm SynthSaved", "");
    emu_push_reply(2, GXP_WIFI_POLL_LIST, "2", "ok",
                   "OPEN\t-45\tSynthSaved\n"
                   "WPA2\t-50\tOtherAP\n"
                   "WPA2\t-54\tSynthSaved\n");
    emu_push_reply(1, GXP_WIFI_POLL_STATUS, "2", "connected WPA2 -58dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R10", rc == GXP_RADIOTEST_OK && g_rt.list_sel == 2 &&
          g_emu.status_sends == 2 && g_emu.scan_sends == 1 &&
          g_emu.join_sends == 0 && g_emu.disconnect_sends == 0 &&
          g_rt.mutation_attempts == 0 && g_os.open_handles == 0 &&
          !g_rt.tray_present && g_rt.tray_del_ok &&
          g_rt.tray_icons[4] == 1 && g_rt.tray_icons[3] == 1,
          "Happy path selects ONLY exact WPA2 row (index 2, skipping OPEN evil twin), verifies 4->3 bars, zero joins/disconnects, clean teardown");

    /* R9: Explicit scan-while-associated unsupported -> distinct exit 40 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -53dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan while associated unsupported", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -54dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_ASSOC_UNSUPPORTED &&
          g_emu.status_sends == 2 && g_emu.scan_sends == 1 &&
          g_emu.join_sends == 0 && g_emu.disconnect_sends == 0 &&
          g_os.open_handles == 0 && !g_rt.tray_present,
          "Explicit scan-while-associated unsupported reports exit 40 with post-scan status & clean teardown");

    /* R9: Variant phrasing ("scan unsupported while connected") -> exit 40 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -61dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan unsupported while connected", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -61dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_ASSOC_UNSUPPORTED &&
          g_os.open_handles == 0 && g_emu.join_sends == 0 && g_emu.disconnect_sends == 0,
          "Variant scan-unsupported-while-connected wording maps to exit 40");

    /* R9: Broadcom escan ioctl failed while associated (link intact) -> exit 41 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "escan ioctl failed", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_IOCTL_FAILED_ASSOC &&
          g_os.open_handles == 0 && g_emu.join_sends == 0 && g_emu.disconnect_sends == 0,
          "escan ioctl failed while connected maps to distinct exit 41");

    /* R9: scan aborted while associated (link intact) -> exit 42 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan aborted", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_ABORTED_ASSOC && g_os.open_handles == 0,
          "scan aborted while connected maps to distinct exit 42");

    /* R9: scan timeout while associated (link intact) -> exit 43 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan timeout", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -55dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_TIMEOUT_ASSOC && g_os.open_handles == 0,
          "scan timeout while connected maps to distinct exit 43");

    /* R9: Guard against scan disrupting active connection (list ok, then link lost) -> exit 46 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -52dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_LIST, "2", "ok", "WPA2\t-52\tSynthSaved\n");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "2", "disconnected: link lost", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_DISRUPTED &&
          g_emu.join_sends == 0 && g_emu.disconnect_sends == 0 && g_os.open_handles == 0,
          "Link loss detected after successful scan returns exit 46 without auto-join");

    /* R9: Guard against scan disrupting active connection (scan error + bssid changed) -> exit 46 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -52dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan failed", "");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "disconnected: bssid changed", "");
    rc = radiotest_run(&hooks);
    CHECK("R9", rc == GXP_RADIOTEST_ERR_SCAN_DISRUPTED &&
          g_emu.join_sends == 0 && g_emu.disconnect_sends == 0 && g_os.open_handles == 0,
          "BSSID drop after failed scan returns exit 46 (never masks disruption as generic scan error)");

    /* R10: Only OPEN evil twin with same SSID in scan list -> exit 51 (never selects OPEN twin) */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -52dBm SynthSaved", "");
    emu_push_reply(0, GXP_WIFI_POLL_LIST, "2", "ok",
                   "OPEN\t-45\tSynthSaved\n"
                   "WPA2\t-60\tDifferentAP\n");
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "2", "connected WPA2 -52dBm SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R10", rc == GXP_RADIOTEST_ERR_CURRENT_NET_NOT_IN_LIST &&
          g_rt.list_sel == -1 && g_emu.join_sends == 0 && g_os.open_handles == 0,
          "OPEN evil twin with identical SSID is rejected with exit 51");

    /* R6: Not connected at startup -> exit 27 and zero OP_SCAN */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "0", "disconnected", "");
    rc = radiotest_run(&hooks);
    CHECK("R6", rc == GXP_RADIOTEST_ERR_NOT_CONNECTED &&
          g_emu.scan_sends == 0 && g_emu.join_sends == 0 && g_os.open_handles == 0,
          "Disconnected initial status fails closed with exit 27 and never scans");

    /* R6: Unauthenticated OPEN association -> exit 28 and zero OP_SCAN */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected OPEN -55dBm LabOpen", "");
    rc = radiotest_run(&hooks);
    CHECK("R6", rc == GXP_RADIOTEST_ERR_NOT_AUTHENTICATED &&
          g_emu.scan_sends == 0 && g_emu.join_sends == 0 && g_os.open_handles == 0,
          "Unauthenticated OPEN link rejected with exit 28 and never scans");

    /* R7: Missing RSSI -> exit 29 */
    rt_reset_harness(&hooks);
    emu_push_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 SynthSaved", "");
    rc = radiotest_run(&hooks);
    CHECK("R7", rc == GXP_RADIOTEST_ERR_PRE_TRAY_BARS &&
          g_emu.scan_sends == 0 && g_os.open_handles == 0,
          "Missing RSSI fails tray bar check with exit 29");

    /* R4: Bridge error mapping -> 13 / 15 / 16 with zero handle leaks */
    rt_reset_harness(&hooks);
    g_os.driver_loaded = 0;
    rc = radiotest_run(&hooks);
    CHECK("R4", rc == GXP_RADIOTEST_ERR_BRIDGE_NO_DRIVER && g_os.open_handles == 0,
          "Missing driver maps to exit 13");

    rt_reset_harness(&hooks);
    g_os.access_denied = 1;
    rc = radiotest_run(&hooks);
    CHECK("R4", rc == GXP_RADIOTEST_ERR_BRIDGE_ACCESS_DENIED && g_os.open_handles == 0,
          "Access denied maps to exit 15");

    rt_reset_harness(&hooks);
    g_os.central_g9wb_gated = 0;
    rc = radiotest_run(&hooks);
    CHECK("R4", rc == GXP_RADIOTEST_ERR_BRIDGE_UNAVAILABLE && g_os.open_handles == 0,
          "Unavailable G9WB maps to exit 16");

    /* R9 + L6: Normal mode wifi_logic.c does NOT retry unsupported associated scan */
    {
        WifiController c;
        WifiAction act;
        unsigned int now = 10000u;

        emu_reset();
        os_reset();
        GxpWifiClose();
        CHECK("R9", bridge_open() == 1, "bridge_open for normal-mode assoc scan guard");
        emu_set_reply(0, GXP_WIFI_POLL_STATUS, "1", "connected WPA2 -54dBm SynthSaved", "");
        wifi_ctrl_init(&c, 1, NULL, now, &act);
        pump_action(&c, &act, NULL, now);
        drain_reply(&c, NULL, &now); /* finishes STATUS, dispatches startup SCAN */
        CHECK("R9", c.conn_valid == 1 && c.active_op == WIFI_OP_SCAN,
              "Normal mode preserves connected startup scan");
        emu_set_reply(0, GXP_WIFI_POLL_STATUS, "1", "scan while associated unsupported", "");
        drain_reply(&c, NULL, &now);
        CHECK("R9", c.conn_valid == 1 && c.phase == WIFI_PHASE_CONNECTED &&
              c.scan_retry_pending == 0 && c.startup_scan_pending == 0 &&
              wifi_ctrl_tray_level(&c) == 4 &&
              strstr(c.status_text, "Connected to SynthSaved") != NULL &&
              strstr(c.status_text, "scan unavailable while connected") != NULL,
              "Normal mode stops retrying unsupported associated scan and preserves connected status & 4 bars");
        bridge_close();
    }
}

int main(int argc, char **argv) {
    const char *report_path = NULL;
    int i;

    for (i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--report") == 0) {
            report_path = argv[i + 1];
        }
    }

    test_kernel_contract();
    test_bridge_layer();
    test_e2e_wpa2_and_bars();
    test_e2e_open_recovery_and_failclosed();
    test_e2e_radiotest();

    printf("GlassXP Wi-Fi host E2E: scenarios=%d checks=%d failures=%d\n",
           g_scenarios, g_checks, g_failures);

    if (report_path) {
        FILE *f = fopen(report_path, "w");
        if (!f) {
            fprintf(stderr, "Failed to write report to %s\n", report_path);
            return 2;
        }
        fprintf(f,
                "{\n"
                "  \"suite\": \"glassxp-wifi-host-e2e\",\n"
                "  \"environment\": \"host-emulation\",\n"
                "  \"scenarios\": %d,\n"
                "  \"checks\": %d,\n"
                "  \"failures\": %d,\n"
                "  \"passed\": %s\n"
                "}\n",
                g_scenarios, g_checks, g_failures,
                g_failures == 0 ? "true" : "false");
        fclose(f);
    }

    return g_failures == 0 ? 0 : 1;
}
