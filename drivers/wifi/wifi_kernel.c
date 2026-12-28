/*
 * GlassXP kernel Wi-Fi backend for the AuroraCsm G9WB radio control bridge.
 *
 * Contract:
 * - Called synchronously at PASSIVE_LEVEL under the central GlassXP bridge
 *   mutex for the single active Wi-Fi owner file object.
 * - Host signature, G9WB BIOS signature (0x000FD070), and chip identity are
 *   gated centrally by the bridge driver; this module verifies the live G9WB
 *   I/O port signature (0x5040 == 0x42573947) before every hardware access.
 * - Executes one short non-blocking operation per METHOD_BUFFERED IOCTL
 *   (no long kernel polling, no dynamic allocations, minimal kernel stack).
 * - Never logs or persists passphrases; wipes sensitive buffers on every path.
 */
#include <ddk/ntddk.h>
#include "../../include/gxp.h"
#include "wifi_abi.h"
#include "wifi_kernel.h"

#ifdef GXP_WIFI_HOST_TEST
extern ULONG gxp_wifi_test_in32(USHORT port);
extern VOID gxp_wifi_test_out32(USHORT port, ULONG value);

static ULONG wifi_in32(USHORT port) {
    return gxp_wifi_test_in32(port);
}

static VOID wifi_out32(USHORT port, ULONG value) {
    gxp_wifi_test_out32(port, value);
}
#else
static ULONG wifi_in32(USHORT port) {
    ULONG v;
    __asm__ __volatile__("inl %%dx, %%eax" : "=a"(v) : "d"(port) : "memory");
    return v;
}

static VOID wifi_out32(USHORT port, ULONG value) {
    __asm__ __volatile__("outl %%eax, %%dx" : : "a"(value), "d"(port) : "memory");
}
#endif

typedef struct {
    ULONG pending;
    ULONG expected;
    ULONG active_op;
} GXP_WIFI_STATE;

static GXP_WIFI_STATE g_wifi;

static VOID wifi_secure_zero(PVOID ptr, ULONG len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static ULONG wifi_port_live(VOID) {
    return (wifi_in32((USHORT)GXP_WIFI_G9WB_BASE) == GXP_WIFI_G9WB_MAGIC) ? 1u : 0u;
}

/*
 * Reset G9WebIo active/filling state and scrub its 84-byte request buffer
 * without submitting a command to WebSend (port 0x5048 write 0).
 */
static VOID wifi_abort_port(VOID) {
    wifi_out32((USHORT)GXP_WIFI_G9WB_BASE, GXP_WIFI_G9WB_MAGIC);
    wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 8u), 0u);
}

static VOID wifi_read_bytes(unsigned char *dst, ULONG count) {
    while (count >= 4u) {
        ULONG w = wifi_in32((USHORT)(GXP_WIFI_G9WB_BASE + 12u));
        dst[0] = (unsigned char)(w & 0xFFu);
        dst[1] = (unsigned char)((w >> 8) & 0xFFu);
        dst[2] = (unsigned char)((w >> 16) & 0xFFu);
        dst[3] = (unsigned char)((w >> 24) & 0xFFu);
        dst += 4;
        count -= 4u;
    }
}

static ULONG wifi_bytes_all_zero(const unsigned char *buf, ULONG start, ULONG end) {
    ULONG i;
    for (i = start; i < end; ++i) {
        if (buf[i] != 0u) return 0u;
    }
    return 1u;
}

static NTSTATUS wifi_handle_probe(PVOID buffer, ULONG output, PULONG written) {
    GXP_WIFI_BASIC_REPLY *rep;

    if (output < (ULONG)sizeof(GXP_WIFI_BASIC_REPLY)) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_BUFFER_TOO_SMALL;
    }

    wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));

    if (!wifi_port_live()) {
        wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));
        return STATUS_DEVICE_NOT_READY;
    }

    rep = (GXP_WIFI_BASIC_REPLY *)buffer;
    rep->version = GXP_WIFI_ABI_VERSION;
    rep->size = (ULONG)sizeof(GXP_WIFI_BASIC_REPLY);
    rep->pending = g_wifi.pending ? 1u : 0u;
    rep->reserved = 0u;
    *written = (ULONG)sizeof(GXP_WIFI_BASIC_REPLY);
    return STATUS_SUCCESS;
}

static NTSTATUS wifi_handle_cancel(PVOID buffer, ULONG output, PULONG written) {
    GXP_WIFI_BASIC_REPLY *rep;
    ULONG live;

    if (output < (ULONG)sizeof(GXP_WIFI_BASIC_REPLY)) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_BUFFER_TOO_SMALL;
    }

    wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));

    live = wifi_port_live();
    if (live && g_wifi.pending) {
        wifi_abort_port();
    }
    wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));

    if (!live) {
        return STATUS_DEVICE_NOT_READY;
    }

    rep = (GXP_WIFI_BASIC_REPLY *)buffer;
    rep->version = GXP_WIFI_ABI_VERSION;
    rep->size = (ULONG)sizeof(GXP_WIFI_BASIC_REPLY);
    rep->pending = 0u;
    rep->reserved = 0u;
    *written = (ULONG)sizeof(GXP_WIFI_BASIC_REPLY);
    return STATUS_SUCCESS;
}

static NTSTATUS wifi_handle_send(PVOID buffer, ULONG output, PULONG written) {
    const GXP_WIFI_REQ *req = (const GXP_WIFI_REQ *)buffer;
    GXP_WIFI_SEND_REPLY *rep;
    ULONG op;
    ULONG x;
    ULONG y;
    ULONG text_len;
    ULONG word_count;
    ULONG words[GXP_WIFI_TEXT_CAP / 4u];
    ULONG seq;
    ULONG i;

    op = req->op;
    x = req->x;
    y = req->y;
    text_len = req->text_len;

    if (output < (ULONG)sizeof(GXP_WIFI_SEND_REPLY)) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (op < GXP_WIFI_OP_SCAN || op > GXP_WIFI_OP_DISCONNECT) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_INVALID_PARAMETER;
    }

    if (op != GXP_WIFI_OP_JOIN) {
        if (x != 0u || y != 0u || text_len != 0u ||
            !wifi_bytes_all_zero(req->text, 0u, GXP_WIFI_TEXT_CAP)) {
            wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
            return STATUS_INVALID_PARAMETER;
        }
    } else {
        if (y == 0u || x >= GXP_WIFI_MAX_ROW_INDEX) {
            wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
            return STATUS_INVALID_PARAMETER;
        }
        if (text_len != 0u &&
            (text_len < GXP_WIFI_MIN_PASS_LEN || text_len > GXP_WIFI_MAX_PASS_LEN)) {
            wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
            return STATUS_INVALID_PARAMETER;
        }
        for (i = 0u; i < text_len; ++i) {
            unsigned char c = req->text[i];
            if (c < 0x20u || c > 0x7Eu) {
                wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
                return STATUS_INVALID_PARAMETER;
            }
        }
        if (!wifi_bytes_all_zero(req->text, text_len, GXP_WIFI_TEXT_CAP)) {
            wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
            return STATUS_INVALID_PARAMETER;
        }
    }

    if (!wifi_port_live()) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));
        return STATUS_DEVICE_NOT_READY;
    }

    if (g_wifi.pending) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_DEVICE_BUSY;
    }

    wifi_secure_zero(words, (ULONG)sizeof(words));
    word_count = (text_len + 3u) / 4u;
    for (i = 0u; i < text_len; ++i) {
        words[i / 4u] |= ((ULONG)req->text[i]) << ((i & 3u) * 8u);
    }

    /* Scrub SystemBuffer immediately so passphrase never lingers in kernel pool. */
    wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));

    wifi_out32((USHORT)GXP_WIFI_G9WB_BASE, GXP_WIFI_G9WB_MAGIC);
    seq = wifi_in32((USHORT)(GXP_WIFI_G9WB_BASE + 4u));
    if (seq == 0u || seq == 0xFFFFFFFFu) {
        wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 8u), 0u);
        wifi_secure_zero(words, (ULONG)sizeof(words));
        return STATUS_IO_DEVICE_ERROR;
    }

    wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 4u), op);
    wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 4u), x);
    wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 4u), y);
    for (i = 0u; i < word_count; ++i) {
        volatile ULONG w = words[i];
        wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 4u), w);
        w = 0u;
        ((volatile ULONG *)words)[i] = 0u;
    }
    wifi_secure_zero(words, (ULONG)sizeof(words));

    wifi_out32((USHORT)(GXP_WIFI_G9WB_BASE + 8u), 1u);

    g_wifi.pending = 1u;
    g_wifi.expected = seq;
    g_wifi.active_op = op;

    rep = (GXP_WIFI_SEND_REPLY *)buffer;
    rep->version = GXP_WIFI_ABI_VERSION;
    rep->size = (ULONG)sizeof(GXP_WIFI_SEND_REPLY);
    rep->seq = seq;
    rep->reserved = 0u;
    *written = (ULONG)sizeof(GXP_WIFI_SEND_REPLY);
    return STATUS_SUCCESS;
}

static NTSTATUS wifi_handle_poll(PVOID buffer, ULONG output, PULONG written) {
    ULONG total;
    ULONG expected;
    ULONG meta[8];
    ULONG i;
    GXP_WIFI_POLL_REPLY *rep;

    if (output < (ULONG)sizeof(GXP_WIFI_POLL_REPLY)) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_BUFFER_TOO_SMALL;
    }

    wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));

    if (!wifi_port_live()) {
        wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));
        return STATUS_DEVICE_NOT_READY;
    }

    if (!g_wifi.pending) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    /* Exactly one non-blocking status check per IOCTL. */
    total = wifi_in32((USHORT)(GXP_WIFI_G9WB_BASE + 8u));
    if (total == 0u) {
        GXP_WIFI_POLL_HEADER *hdr = (GXP_WIFI_POLL_HEADER *)buffer;
        hdr->version = GXP_WIFI_ABI_VERSION;
        hdr->size = (ULONG)sizeof(GXP_WIFI_POLL_HEADER);
        hdr->kind = GXP_WIFI_POLL_PENDING;
        hdr->seq = g_wifi.expected;
        hdr->reserved = 0u;
        *written = (ULONG)sizeof(GXP_WIFI_POLL_HEADER);
        return STATUS_SUCCESS;
    }

    expected = g_wifi.expected;
    wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));

    if (total != GXP_WIFI_G9WB_HEAD) {
        return STATUS_IO_DEVICE_ERROR;
    }

    for (i = 0u; i < 8u; ++i) {
        meta[i] = wifi_in32((USHORT)(GXP_WIFI_G9WB_BASE + 12u));
    }

    if (meta[0] != GXP_WIFI_G9WB_MAGIC ||
        meta[1] != expected ||
        (meta[2] != GXP_WIFI_POLL_LIST && meta[2] != GXP_WIFI_POLL_STATUS)) {
        wifi_abort_port();
        return STATUS_IO_DEVICE_ERROR;
    }

    rep = (GXP_WIFI_POLL_REPLY *)buffer;
    rep->hdr.version = GXP_WIFI_ABI_VERSION;
    rep->hdr.size = (ULONG)sizeof(GXP_WIFI_POLL_REPLY);
    rep->hdr.kind = meta[2];
    rep->hdr.seq = meta[1];
    rep->hdr.reserved = 0u;

    wifi_read_bytes((unsigned char *)rep->generation, GXP_WIFI_GEN_CAP);
    wifi_read_bytes((unsigned char *)rep->status, GXP_WIFI_STATUS_CAP);
    wifi_read_bytes((unsigned char *)rep->networks, GXP_WIFI_NETWORKS_CAP);

    rep->generation[GXP_WIFI_GEN_CAP - 1u] = '\0';
    rep->status[GXP_WIFI_STATUS_CAP - 1u] = '\0';
    rep->networks[GXP_WIFI_NETWORKS_CAP - 1u] = '\0';

    *written = (ULONG)sizeof(GXP_WIFI_POLL_REPLY);
    return STATUS_SUCCESS;
}

NTSTATUS GxpWifi(PVOID buffer, ULONG input, ULONG output, PULONG written) {
    const GXP_WIFI_REQ *req;
    ULONG wipe_len;
    ULONG cmd;

    if (!written) {
        if (buffer && input > 0u) {
            wipe_len = (input < (ULONG)sizeof(GXP_WIFI_REQ))
                           ? input
                           : (ULONG)sizeof(GXP_WIFI_REQ);
            wifi_secure_zero(buffer, wipe_len);
        }
        return STATUS_INVALID_PARAMETER;
    }
    *written = 0u;

    if (!buffer) {
        return STATUS_INVALID_PARAMETER;
    }

    wipe_len = (input < (ULONG)sizeof(GXP_WIFI_REQ))
                   ? input
                   : (ULONG)sizeof(GXP_WIFI_REQ);

    if (input != (ULONG)sizeof(GXP_WIFI_REQ)) {
        if (wipe_len > 0u) wifi_secure_zero(buffer, wipe_len);
        return STATUS_INVALID_PARAMETER;
    }

    req = (const GXP_WIFI_REQ *)buffer;
    if (req->version != GXP_WIFI_ABI_VERSION ||
        req->size != (ULONG)sizeof(GXP_WIFI_REQ) ||
        req->reserved != 0u) {
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_INVALID_PARAMETER;
    }

    cmd = req->cmd;

    if (cmd == GXP_WIFI_CMD_PROBE ||
        cmd == GXP_WIFI_CMD_POLL ||
        cmd == GXP_WIFI_CMD_CANCEL) {
        if (req->op != 0u || req->x != 0u || req->y != 0u ||
            req->text_len != 0u ||
            !wifi_bytes_all_zero(req->text, 0u, GXP_WIFI_TEXT_CAP)) {
            wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
            return STATUS_INVALID_PARAMETER;
        }
    }

    switch (cmd) {
    case GXP_WIFI_CMD_PROBE:
        return wifi_handle_probe(buffer, output, written);
    case GXP_WIFI_CMD_SEND:
        return wifi_handle_send(buffer, output, written);
    case GXP_WIFI_CMD_POLL:
        return wifi_handle_poll(buffer, output, written);
    case GXP_WIFI_CMD_CANCEL:
        return wifi_handle_cancel(buffer, output, written);
    default:
        wifi_secure_zero(buffer, (ULONG)sizeof(GXP_WIFI_REQ));
        return STATUS_INVALID_PARAMETER;
    }
}

VOID GxpWifiClose(VOID) {
    if (g_wifi.pending && wifi_port_live()) {
        wifi_abort_port();
    }
    wifi_secure_zero(&g_wifi, (ULONG)sizeof(g_wifi));
}
