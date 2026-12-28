/* SPDX-License-Identifier: MIT */
/*
 * Portable freestanding Broadcom FullMAC scan/associate/status control adapter.
 *
 * Uses AppleBcmWifiCore and AppleBcmWifiScanCore wire builders/parsers plus
 * documented Broadcom FullMAC IOCTLs/IOVARs (escan, C_SCAN abort, sup_wpa,
 * C_SET_WSEC_PMK, join / C_SET_SSID fallback, C_DISASSOC, event_msgs /
 * event_msgs_ext, C_GET_BSSID, C_GET_RSSI).
 *
 * Freestanding contract: no OS runtime calls except memcpy, memmove, memcmp,
 * memset, strlen, plus caller-supplied g9_ioctl() and g9_time_us().
 * Security contract: fail closed on invalid/unsupported security, no open
 * downgrade, no fabricated networks, no secrets printed/stored/sent to host.
 */
#include "g9_control.h"

#include "AppleBcmWifiCore.h"
#include "AppleBcmWifiScanCore.h"

#include <stddef.h>
#include <stdint.h>

/* Freestanding string/memory runtime provided by host (no <string.h> needed). */
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern size_t strlen(const char *s);

/* Documented Broadcom FullMAC commands/statuses beyond AppleBcmWifiCore.h. */
#define G9_BCM_C_GET_BSSID              23u
#define G9_BCM_C_GET_SSID               25u
#define G9_BCM_C_GET_RSSI               127u

#define G9_BCM_E_STATUS_TIMEOUT         2u
#define G9_BCM_E_STATUS_NO_NETWORKS     3u
#define G9_BCM_E_STATUS_FWSUP_COMPLETED 6u /* WLC_SUP_KEYED */
#define G9_BCM_E_STATUS_FWSUP_TIMEOUT   7u /* WLC_SUP_TIMEOUT */

#define G9_BCM_EVENT_FLAG_LINK          0x0001u
#define G9_BCM_EVENTMSGS_VER            1u
#define G9_BCM_EVENTMSGS_SET_MASK       3u

#define G9_MAX_SCAN_ENTRIES             96u
#define G9_MAX_EVENT_MASK_BYTES         64u
#define G9_CAP_REPLY_BYTES              512u
#define G9_PMK_LEN                      32u
#define G9_PBKDF2_ITERATIONS            4096u

#define G9_SCAN_TIMEOUT_US              12000000ULL
#define G9_JOIN_TIMEOUT_US              15000000ULL
#define G9_MIC_ERROR_WINDOW_US          60000000ULL

enum g9_sec_kind {
    G9_SEC_OPEN  = 0,
    G9_SEC_WPA2  = 1,
    G9_SEC_WPA3  = 2,
    G9_SEC_OTHER = 3,
};

enum g9_scan_state {
    G9_SCAN_IDLE = 0,
    G9_SCAN_IN_PROGRESS,
    G9_SCAN_DONE_LIST,
    G9_SCAN_DONE_ERROR,
};

enum g9_join_state {
    G9_JOIN_IDLE = 0,
    G9_JOIN_PENDING,
    G9_JOIN_DONE_OK,
    G9_JOIN_DONE_ERROR,
};

struct g9_scan_entry {
    uint8_t  bssid[6];
    uint8_t  raw_ssid[APPLE_BCM_WIFI_SSID_MAX_LEN];
    uint8_t  raw_ssid_len;
    char     display_ssid[APPLE_BCM_WIFI_SSID_MAX_LEN + 1u];
    uint8_t  display_ssid_len;
    uint8_t  sec;
    int32_t  rssi_dbm;
    uint16_t capability;
    uint32_t akm_mask;
    uint16_t rsn_caps;
    uint8_t  has_rsn_caps;
    uint8_t  group_cipher;
    uint8_t  has_bip;
    uint8_t  bip_suite[4];
};

struct g9_control_state {
    uint8_t initialized;
    uint8_t events_configured;
    uint8_t features_probed;
    uint8_t fwsup_supported;
    uint8_t sae_supported;

    uint32_t scan_version;
    uint32_t join_version;

    /* Scan state machine and BSS staging/published tables. */
    uint8_t  scan_state;
    uint16_t scan_sync_id;
    uint32_t scan_generation;
    unsigned long long scan_started_us;
    uint32_t scan_partial_events;
    char     scan_result_status[G9_CONTROL_STATUS_CAP];

    struct g9_scan_entry staging[G9_MAX_SCAN_ENTRIES];
    uint32_t staging_count;

    struct g9_scan_entry published[G9_MAX_SCAN_ENTRIES];
    uint32_t published_count;

    /* Join state machine (never stores passphrases or PMKs). */
    uint8_t  join_state;
    unsigned join_req_x;
    unsigned join_req_y;
    unsigned long long join_started_us;
    struct g9_scan_entry join_target;
    uint8_t  join_effective_sec;
    uint8_t  join_uses_fwsup;
    uint8_t  join_associated;
    uint8_t  join_saw_link_up;
    uint8_t  join_saw_set_ssid;
    uint8_t  join_keyed;
    uint8_t  join_has_prev_bssid;
    uint8_t  join_prev_bssid[6];
    char     join_result_status[G9_CONTROL_STATUS_CAP];

    /* Active link / connection state. */
    uint8_t  link_up;
    uint8_t  fwsup_keyed;
    uint8_t  connected_valid;
    uint8_t  connected_uses_fwsup;
    uint8_t  connected_sec;
    uint8_t  connected_bssid[6];
    char     connected_ssid[APPLE_BCM_WIFI_SSID_MAX_LEN + 1u];
    int32_t  connected_rssi_dbm;
    uint8_t  connected_rssi_valid;

    /* TKIP MIC countermeasure tracking. */
    unsigned long long last_mic_error_us;
    uint8_t  have_mic_error;

    /* Deferred cleanup executed in g9_control_tick() (never in event ctx). */
    uint8_t  pending_cleanup_disassoc;
    uint8_t  pending_cleanup_has_bssid;
    uint8_t  pending_cleanup_bssid[6];

    /* Human-readable ASCII status (strictly secret-free). */
    char     last_status[G9_CONTROL_STATUS_CAP];
};

static struct g9_control_state g_ctrl;

/*
 * Transient connect-sequence scratch kept out of stack frames so freestanding
 * UEFI/PE builds stay well below the 4 KiB __chkstk probe threshold. Never
 * accessed from g9_control_event() and always zero-scrubbed via g9_secure_zero
 * immediately after submitting IOCTLs (and on init).
 */
static struct {
    struct apple_bcm_wifi_iovar_op ops[APPLE_BCM_WIFI_CONNECT_SEQUENCE_MAX_OPS];
    struct apple_bcm_wifi_iovar_op fallback;
} g_join_scratch;

/* -------------------------------------------------------------------------- */
/* Freestanding primitives & secret scrubbing                                 */
/* -------------------------------------------------------------------------- */

static void
g9_secure_zero(void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;

    while (len != 0u) {
        *p++ = 0u;
        len--;
    }
}

static uint16_t
g9_read_le16(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | (uint16_t)((uint16_t)b[1] << 8));
}

static uint32_t
g9_read_le32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void
g9_write_le16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)(v & 0xffu);
    b[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void
g9_write_le32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xffu);
    b[1] = (uint8_t)((v >> 8) & 0xffu);
    b[2] = (uint8_t)((v >> 16) & 0xffu);
    b[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t
g9_read_be32(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static void
g9_write_be32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)((v >> 24) & 0xffu);
    b[1] = (uint8_t)((v >> 16) & 0xffu);
    b[2] = (uint8_t)((v >> 8) & 0xffu);
    b[3] = (uint8_t)(v & 0xffu);
}

static void
g9_write_be64(uint8_t *b, uint64_t v)
{
    b[0] = (uint8_t)((v >> 56) & 0xffu);
    b[1] = (uint8_t)((v >> 48) & 0xffu);
    b[2] = (uint8_t)((v >> 40) & 0xffu);
    b[3] = (uint8_t)((v >> 32) & 0xffu);
    b[4] = (uint8_t)((v >> 24) & 0xffu);
    b[5] = (uint8_t)((v >> 16) & 0xffu);
    b[6] = (uint8_t)((v >> 8) & 0xffu);
    b[7] = (uint8_t)(v & 0xffu);
}

static int
g9_bssid_is_zero(const uint8_t bssid[6])
{
    size_t i;

    for (i = 0u; i < 6u; i++) {
        if (bssid[i] != 0u)
            return 0;
    }
    return 1;
}

static void
g9_str_append_n(char *dst, size_t cap, size_t *pos, const char *src, size_t n)
{
    size_t avail;

    if (dst == NULL || cap == 0u || pos == NULL)
        return;
    if (*pos >= cap - 1u) {
        dst[cap - 1u] = '\0';
        return;
    }
    avail = (cap - 1u) - *pos;
    if (n > avail)
        n = avail;
    if (n != 0u && src != NULL) {
        memcpy(dst + *pos, src, n);
        *pos += n;
    }
    dst[*pos] = '\0';
}

static void
g9_str_append(char *dst, size_t cap, size_t *pos, const char *src)
{
    if (src == NULL)
        return;
    g9_str_append_n(dst, cap, pos, src, strlen(src));
}

static void
g9_str_copy(char *dst, size_t cap, const char *src)
{
    size_t pos = 0u;

    if (dst == NULL || cap == 0u)
        return;
    dst[0] = '\0';
    g9_str_append(dst, cap, &pos, src);
}

static void
g9_str_append_u32(char *dst, size_t cap, size_t *pos, uint32_t val)
{
    char tmp[12];
    size_t n = 0u;

    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val != 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
    }
    while (n != 0u) {
        char ch = tmp[--n];
        g9_str_append_n(dst, cap, pos, &ch, 1u);
    }
}

static void
g9_str_append_i32(char *dst, size_t cap, size_t *pos, int32_t val)
{
    uint32_t mag;

    if (val < 0) {
        char minus = '-';
        g9_str_append_n(dst, cap, pos, &minus, 1u);
        mag = (uint32_t)(-(val + 1)) + 1u;
    } else {
        mag = (uint32_t)val;
    }
    g9_str_append_u32(dst, cap, pos, mag);
}

static void
g9_write_generation(char *generation, uint32_t gen)
{
    size_t pos = 0u;

    if (generation == NULL)
        return;
    generation[0] = '\0';
    g9_str_append_u32(generation, G9_CONTROL_GENERATION_CAP, &pos, gen);
}

static const char *
g9_sec_name(uint8_t sec)
{
    switch (sec) {
    case G9_SEC_OPEN:
        return "OPEN";
    case G9_SEC_WPA2:
        return "WPA2";
    case G9_SEC_WPA3:
        return "WPA3";
    default:
        return "OTHER";
    }
}

static int
g9_cap_has_token(const char *caps, size_t len, const char *tok)
{
    size_t tok_len;
    size_t i = 0u;

    if (caps == NULL || tok == NULL)
        return 0;
    tok_len = strlen(tok);
    if (tok_len == 0u)
        return 0;

    while (i < len && caps[i] != '\0') {
        size_t start;
        size_t seg_len;

        while (i < len && (caps[i] == ' ' || caps[i] == '\t' ||
                           caps[i] == '\r' || caps[i] == '\n')) {
            i++;
        }
        if (i >= len || caps[i] == '\0')
            break;
        start = i;
        while (i < len && caps[i] != '\0' && caps[i] != ' ' &&
               caps[i] != '\t' && caps[i] != '\r' && caps[i] != '\n') {
            i++;
        }
        seg_len = i - start;
        if (seg_len == tok_len && memcmp(caps + start, tok, tok_len) == 0)
            return 1;
    }
    return 0;
}

/* -------------------------------------------------------------------------- */
/* SHA-1 + HMAC-SHA1 + IEEE 802.11i PBKDF2-HMAC-SHA1 (4096 iterations, 32B)   */
/* -------------------------------------------------------------------------- */

struct g9_sha1_ctx {
    uint32_t state[5];
    uint64_t total_bytes;
    uint8_t  buf[64];
    size_t   buffered;
};

static uint32_t
g9_rotl32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32u - n));
}

static void
g9_sha1_transform(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80];
    uint32_t a, b, c, d, e;
    size_t i;

    for (i = 0u; i < 16u; i++)
        w[i] = g9_read_be32(block + (i * 4u));
    for (i = 16u; i < 80u; i++)
        w[i] = g9_rotl32(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1u);

    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];

    for (i = 0u; i < 80u; i++) {
        uint32_t f, k, temp;

        if (i < 20u) {
            f = (b & c) | ((~b) & d);
            k = 0x5a827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcu;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6u;
        }
        temp = g9_rotl32(a, 5u) + f + e + k + w[i];
        e = d;
        d = c;
        c = g9_rotl32(b, 30u);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;

    g9_secure_zero(w, sizeof(w));
}

static void
g9_sha1_init(struct g9_sha1_ctx *ctx)
{
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xefcdab89u;
    ctx->state[2] = 0x98badcfeu;
    ctx->state[3] = 0x10325476u;
    ctx->state[4] = 0xc3d2e1f0u;
    ctx->total_bytes = 0u;
    ctx->buffered = 0u;
}

static void
g9_sha1_update(struct g9_sha1_ctx *ctx, const uint8_t *data, size_t len)
{
    size_t offset = 0u;

    ctx->total_bytes += (uint64_t)len;
    if (ctx->buffered != 0u) {
        size_t need = 64u - ctx->buffered;
        size_t take = (len < need) ? len : need;

        memcpy(ctx->buf + ctx->buffered, data, take);
        ctx->buffered += take;
        offset += take;
        if (ctx->buffered == 64u) {
            g9_sha1_transform(ctx->state, ctx->buf);
            ctx->buffered = 0u;
        }
    }
    while (offset + 64u <= len) {
        g9_sha1_transform(ctx->state, data + offset);
        offset += 64u;
    }
    if (offset < len) {
        size_t rem = len - offset;

        memcpy(ctx->buf, data + offset, rem);
        ctx->buffered = rem;
    }
}

static void
g9_sha1_final(struct g9_sha1_ctx *ctx, uint8_t out[20])
{
    uint64_t total_bits = ctx->total_bytes * 8u;
    size_t i;

    ctx->buf[ctx->buffered++] = 0x80u;
    if (ctx->buffered > 56u) {
        memset(ctx->buf + ctx->buffered, 0, 64u - ctx->buffered);
        g9_sha1_transform(ctx->state, ctx->buf);
        ctx->buffered = 0u;
    }
    memset(ctx->buf + ctx->buffered, 0, 56u - ctx->buffered);
    g9_write_be64(ctx->buf + 56u, total_bits);
    g9_sha1_transform(ctx->state, ctx->buf);

    for (i = 0u; i < 5u; i++)
        g9_write_be32(out + (i * 4u), ctx->state[i]);
}

static void
g9_pbkdf2_hmac_sha1_32(const uint8_t *pass, size_t pass_len,
                       const uint8_t *salt, size_t salt_len,
                       uint8_t out_pmk[G9_PMK_LEN])
{
    uint8_t k_pad[64];
    uint8_t pad_block[64];
    struct g9_sha1_ctx ipad_ctx;
    struct g9_sha1_ctx opad_ctx;
    struct g9_sha1_ctx ctx;
    uint8_t inner[20];
    uint8_t u[20];
    uint8_t t[20];
    uint32_t blk;
    size_t i;

    memset(k_pad, 0, sizeof(k_pad));
    if (pass_len <= sizeof(k_pad)) {
        memcpy(k_pad, pass, pass_len);
    } else {
        g9_sha1_init(&ctx);
        g9_sha1_update(&ctx, pass, pass_len);
        g9_sha1_final(&ctx, k_pad);
    }

    for (i = 0u; i < sizeof(pad_block); i++)
        pad_block[i] = (uint8_t)(k_pad[i] ^ 0x36u);
    g9_sha1_init(&ipad_ctx);
    g9_sha1_update(&ipad_ctx, pad_block, sizeof(pad_block));

    for (i = 0u; i < sizeof(pad_block); i++)
        pad_block[i] = (uint8_t)(k_pad[i] ^ 0x5cu);
    g9_sha1_init(&opad_ctx);
    g9_sha1_update(&opad_ctx, pad_block, sizeof(pad_block));

    for (blk = 1u; blk <= 2u; blk++) {
        uint8_t be_blk[4];
        uint32_t iter;

        g9_write_be32(be_blk, blk);
        ctx = ipad_ctx;
        g9_sha1_update(&ctx, salt, salt_len);
        g9_sha1_update(&ctx, be_blk, sizeof(be_blk));
        g9_sha1_final(&ctx, inner);

        ctx = opad_ctx;
        g9_sha1_update(&ctx, inner, sizeof(inner));
        g9_sha1_final(&ctx, u);
        memcpy(t, u, sizeof(t));

        for (iter = 1u; iter < G9_PBKDF2_ITERATIONS; iter++) {
            size_t j;

            ctx = ipad_ctx;
            g9_sha1_update(&ctx, u, sizeof(u));
            g9_sha1_final(&ctx, inner);

            ctx = opad_ctx;
            g9_sha1_update(&ctx, inner, sizeof(inner));
            g9_sha1_final(&ctx, u);

            for (j = 0u; j < sizeof(t); j++)
                t[j] ^= u[j];
        }

        if (blk == 1u)
            memcpy(out_pmk, t, 20u);
        else
            memcpy(out_pmk + 20u, t, 12u);
    }

    g9_secure_zero(k_pad, sizeof(k_pad));
    g9_secure_zero(pad_block, sizeof(pad_block));
    g9_secure_zero(&ipad_ctx, sizeof(ipad_ctx));
    g9_secure_zero(&opad_ctx, sizeof(opad_ctx));
    g9_secure_zero(&ctx, sizeof(ctx));
    g9_secure_zero(inner, sizeof(inner));
    g9_secure_zero(u, sizeof(u));
    g9_secure_zero(t, sizeof(t));
}

static int
g9_hex_nibble(char ch)
{
    if (ch >= '0' && ch <= '9')
        return (int)(ch - '0');
    if (ch >= 'a' && ch <= 'f')
        return 10 + (int)(ch - 'a');
    if (ch >= 'A' && ch <= 'F')
        return 10 + (int)(ch - 'A');
    return -1;
}

static int
g9_is_printable_ascii_bytes(const char *s, size_t len)
{
    size_t i;

    for (i = 0u; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c < 0x20u || c > 0x7eu)
            return 0;
    }
    return 1;
}

/*
 * Parse a WPA2 Personal credential into a 32-byte raw PMK:
 *   - 64 hex digits -> direct 32-byte raw PMK decode
 *   - 8..63 printable ASCII bytes -> PBKDF2-HMAC-SHA1(pass, ssid, 4096, 32)
 * Rejects everything else fail-closed.
 */
static int
g9_derive_wpa2_pmk(const char *text, size_t text_len,
                   const uint8_t *ssid, size_t ssid_len,
                   uint8_t out_pmk[G9_PMK_LEN])
{
    if (text == NULL || ssid == NULL || ssid_len == 0u ||
        ssid_len > APPLE_BCM_WIFI_SSID_MAX_LEN) {
        return 0;
    }

    if (text_len == 64u) {
        size_t i;

        for (i = 0u; i < G9_PMK_LEN; i++) {
            int hi = g9_hex_nibble(text[i * 2u]);
            int lo = g9_hex_nibble(text[i * 2u + 1u]);

            if (hi < 0 || lo < 0) {
                g9_secure_zero(out_pmk, G9_PMK_LEN);
                return 0;
            }
            out_pmk[i] = (uint8_t)(((unsigned)hi << 4) | (unsigned)lo);
        }
        return 1;
    }

    if (text_len >= 8u && text_len <= 63u) {
        if (!g9_is_printable_ascii_bytes(text, text_len))
            return 0;
        g9_pbkdf2_hmac_sha1_32((const uint8_t *)text, text_len,
                               ssid, ssid_len, out_pmk);
        return 1;
    }

    return 0;
}

static void
g9_encode_hex_lower(const uint8_t *in, size_t len, uint8_t *out)
{
    static const char kHex[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    size_t i;

    for (i = 0u; i < len; i++) {
        out[i * 2u]      = (uint8_t)kHex[(in[i] >> 4) & 0x0fu];
        out[i * 2u + 1u] = (uint8_t)kHex[in[i] & 0x0fu];
    }
}

/* -------------------------------------------------------------------------- */
/* Broadcom FullMAC IOCTL / IOVAR helpers                                     */
/* -------------------------------------------------------------------------- */

static int
g9_ioctl_op(const struct apple_bcm_wifi_iovar_op *op)
{
    if (op == NULL)
        return -1;
    return g9_ioctl((unsigned)op->command, op->payload,
                    (unsigned)op->payload_length, NULL, 0u, NULL, 1);
}

static int
g9_ioctl_iovar_set_u32(const char *name, uint32_t value)
{
    uint8_t buf[64];
    size_t name_len;

    if (name == NULL)
        return -1;
    name_len = strlen(name) + 1u;
    if (name_len + 4u > sizeof(buf))
        return -1;
    memcpy(buf, name, name_len);
    g9_write_le32(buf + name_len, value);
    return g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR, buf,
                    (unsigned)(name_len + 4u), NULL, 0u, NULL, 1);
}

static int
g9_ioctl_iovar_get(const char *name, void *out, unsigned out_cap,
                   unsigned *used_out)
{
    uint8_t req[128];
    size_t name_len;
    unsigned used = 0u;
    int rc;

    if (name == NULL || (out == NULL && out_cap != 0u))
        return -1;
    name_len = strlen(name) + 1u;
    if (name_len + (size_t)out_cap > sizeof(req))
        return -1;
    memset(req, 0, name_len + (size_t)out_cap);
    memcpy(req, name, name_len);
    if (out != NULL && out_cap != 0u)
        memset(out, 0, out_cap);

    rc = g9_ioctl(APPLE_BCM_WIFI_C_GET_VAR, req,
                  (unsigned)(name_len + (size_t)out_cap),
                  out, out_cap, &used, 0);
    if (used > out_cap)
        used = out_cap;
    if (used_out != NULL)
        *used_out = used;
    return rc;
}

static int
g9_ioctl_iovar_get_cap(char *out, unsigned out_cap, unsigned *used_out)
{
    static const char kName[] = "cap";
    uint8_t req[sizeof(kName) + G9_CAP_REPLY_BYTES];
    unsigned used = 0u;
    int rc;

    if (out == NULL || out_cap == 0u || out_cap > G9_CAP_REPLY_BYTES)
        return -1;
    memset(req, 0, sizeof(kName) + (size_t)out_cap);
    memcpy(req, kName, sizeof(kName));
    memset(out, 0, out_cap);

    rc = g9_ioctl(APPLE_BCM_WIFI_C_GET_VAR, req,
                  (unsigned)(sizeof(kName) + (size_t)out_cap),
                  out, out_cap, &used, 0);
    if (used > out_cap)
        used = out_cap;
    if (used_out != NULL)
        *used_out = used;
    return rc;
}

/*
 * Enable required firmware event notifications including PSK_SUP (46) for
 * offloaded WPA2/WPA3 4-way handshake status. Performs read-modify-write at
 * the firmware's native mask length (e.g. 27 bytes on BCM4388, 38 on BCM4378)
 * with fallback to event_msgs_ext.
 */
static int
g9_activate_events(void)
{
    static const char kPlainName[] = "event_msgs";
    static const char kExtName[] = "event_msgs_ext";
    static const uint8_t kEvents[] = {
        (uint8_t)APPLE_BCM_WIFI_EVENT_SET_SSID,
        (uint8_t)APPLE_BCM_WIFI_EVENT_DEAUTH,
        (uint8_t)APPLE_BCM_WIFI_EVENT_DEAUTH_IND,
        (uint8_t)APPLE_BCM_WIFI_EVENT_DISASSOC_IND,
        (uint8_t)APPLE_BCM_WIFI_EVENT_LINK,
        (uint8_t)APPLE_BCM_WIFI_EVENT_MIC_ERROR,
        (uint8_t)APPLE_BCM_WIFI_EVENT_ROAM,
        (uint8_t)APPLE_BCM_WIFI_EVENT_PSK_SUP,
        (uint8_t)APPLE_BCM_WIFI_EVENT_IF,
        (uint8_t)APPLE_BCM_WIFI_EVENT_ESCAN_RESULT,
    };
    uint8_t mask[G9_MAX_EVENT_MASK_BYTES];
    uint8_t req[sizeof(kExtName) + 4u + G9_MAX_EVENT_MASK_BYTES];
    unsigned mask_len = 0u;
    size_t i;
    int rc;

    memset(mask, 0, sizeof(mask));
    rc = g9_ioctl_iovar_get(kPlainName, mask, APPLE_BCM_WIFI_EVENT_MASK_BYTES,
                            &mask_len);
    if (rc == 0 && mask_len > APPLE_BCM_WIFI_EVENT_MASK_BYTES &&
        mask_len <= sizeof(mask)) {
        unsigned full_len = 0u;

        memset(mask, 0, sizeof(mask));
        rc = g9_ioctl_iovar_get(kPlainName, mask, mask_len, &full_len);
        if (rc == 0 && full_len != 0u && full_len <= sizeof(mask))
            mask_len = full_len;
    }

    if (rc != 0 || mask_len == 0u || mask_len > sizeof(mask)) {
        struct apple_bcm_wifi_iovar_op base_op;

        memset(mask, 0, sizeof(mask));
        if (AppleBcmWifiBuildEventMaskOp(&base_op) &&
            base_op.payload_length >=
                sizeof(kPlainName) + APPLE_BCM_WIFI_EVENT_MASK_BYTES) {
            memcpy(mask, base_op.payload + sizeof(kPlainName),
                   APPLE_BCM_WIFI_EVENT_MASK_BYTES);
        }
        mask_len = APPLE_BCM_WIFI_EVENT_MASK_BYTES;
    }

    for (i = 0u; i < sizeof(kEvents) / sizeof(kEvents[0]); i++) {
        uint8_t code = kEvents[i];

        if ((unsigned)(code / 8u) < mask_len)
            mask[code / 8u] = (uint8_t)(mask[code / 8u] | (1u << (code % 8u)));
    }

    memset(req, 0, sizeof(req));
    memcpy(req, kPlainName, sizeof(kPlainName));
    memcpy(req + sizeof(kPlainName), mask, mask_len);
    rc = g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR, req,
                  (unsigned)(sizeof(kPlainName) + mask_len),
                  NULL, 0u, NULL, 1);
    if (rc == 0) {
        g_ctrl.events_configured = 1u;
        return 1;
    }

    /* Fallback to event_msgs_ext framing (ver=1, cmd=SET_MASK=3). */
    memset(req, 0, sizeof(req));
    memcpy(req, kExtName, sizeof(kExtName));
    req[sizeof(kExtName) + 0u] = (uint8_t)G9_BCM_EVENTMSGS_VER;
    req[sizeof(kExtName) + 1u] = (uint8_t)G9_BCM_EVENTMSGS_SET_MASK;
    req[sizeof(kExtName) + 2u] = (uint8_t)mask_len;
    req[sizeof(kExtName) + 3u] = (uint8_t)mask_len;
    memcpy(req + sizeof(kExtName) + 4u, mask, mask_len);
    rc = g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR, req,
                  (unsigned)(sizeof(kExtName) + 4u + mask_len),
                  NULL, 0u, NULL, 1);
    if (rc == 0) {
        g_ctrl.events_configured = 1u;
        return 1;
    }

    return 0;
}

static void
g9_probe_features(void)
{
    uint8_t reply[8];
    char caps[G9_CAP_REPLY_BYTES];
    unsigned used = 0u;

    if (g_ctrl.scan_version == 0u) {
        memset(reply, 0, sizeof(reply));
        if (g9_ioctl_iovar_get("scan_ver", reply, 6u, &used) == 0 &&
            used >= 6u) {
            g_ctrl.scan_version = (uint32_t)g9_read_le16(reply + 4u);
        } else {
            g_ctrl.scan_version = APPLE_BCM_WIFI_ESCAN_VERSION;
        }
    }

    memset(reply, 0, sizeof(reply));
    used = 0u;
    if (g9_ioctl_iovar_get("sup_wpa", reply, 4u, &used) == 0)
        g_ctrl.fwsup_supported = 1u;

    memset(caps, 0, sizeof(caps));
    used = 0u;
    if (g9_ioctl_iovar_get_cap(caps, sizeof(caps) - 1u, &used) == 0) {
        size_t cap_len = (used != 0u && used < sizeof(caps))
                             ? (size_t)used
                             : strlen(caps);

        if (g9_cap_has_token(caps, cap_len, "fwsup"))
            g_ctrl.fwsup_supported = 1u;
        if (g9_cap_has_token(caps, cap_len, "sae"))
            g_ctrl.sae_supported = 1u;
    }

    g_ctrl.features_probed = 1u;
}

static void
g9_clear_firmware_security(void)
{
    uint8_t zero_pmk[APPLE_BCM_WIFI_WSEC_PMK_LE_SIZE];
    static const char kWpaIeClear[] = "wpaie";

    memset(zero_pmk, 0, sizeof(zero_pmk));
    (void)g9_ioctl(APPLE_BCM_WIFI_C_SET_WSEC_PMK, zero_pmk,
                   (unsigned)sizeof(zero_pmk), NULL, 0u, NULL, 1);
    (void)g9_ioctl_iovar_set_u32("sup_wpa", 0u);
    (void)g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR, kWpaIeClear,
                   (unsigned)sizeof(kWpaIeClear), NULL, 0u, NULL, 1);
    (void)g9_ioctl_iovar_set_u32("mfp", APPLE_BCM_WIFI_MFP_NONE);
}

static int
g9_send_disassoc_and_clear_sec(const uint8_t *bssid)
{
    struct apple_bcm_wifi_iovar_op op;
    int rc;

    memset(&op, 0, sizeof(op));
    AppleBcmWifiBuildDisconnectOpEx(&op, bssid,
                                    APPLE_BCM_WIFI_REASON_DEAUTH_LEAVING);
    rc = g9_ioctl_op(&op);
    g9_clear_firmware_security();
    return rc;
}

static void
g9_abort_scan_hw(void)
{
    uint8_t abort_buf[APPLE_BCM_WIFI_SCAN_ABORT_V2_BYTES];
    size_t len;

    if (g_ctrl.scan_version == 0u || g_ctrl.scan_version > 3u)
        return;
    len = AppleBcmWifiBuildScanAbort(g_ctrl.scan_version, abort_buf,
                                     sizeof(abort_buf));
    if (len != 0u) {
        (void)g9_ioctl(APPLE_BCM_WIFI_C_SCAN, abort_buf, (unsigned)len,
                       NULL, 0u, NULL, 1);
    }
}

/* -------------------------------------------------------------------------- */
/* SSID sanitization, scan table management & row formatting                  */
/* -------------------------------------------------------------------------- */

/*
 * Validates an untrusted beacon/probe-response SSID and builds a strictly
 * printable ASCII display string (0x20..0x7E) so no delimiter (\t, \n, \r, \0)
 * or control/binary garbage can ever enter the row list.
 *
 * Rejects: empty, >32 bytes, any control char (< 0x20 or 0x7F), invalid UTF-8,
 * or all-whitespace SSIDs. Normalizes common UTF-8 punctuation (e.g. iPhone
 * hotspot curly apostrophe U+2019 -> '\'') in the display string while keeping
 * raw SSID bytes untouched for firmware join.
 */
static int
g9_sanitize_ssid(const uint8_t *raw, size_t raw_len,
                 char out_display[APPLE_BCM_WIFI_SSID_MAX_LEN + 1u],
                 uint8_t *out_display_len)
{
    size_t i = 0u;
    size_t out_n = 0u;
    int has_non_space = 0;

    if (raw == NULL || raw_len == 0u || raw_len > APPLE_BCM_WIFI_SSID_MAX_LEN)
        return 0;

    while (i < raw_len) {
        uint8_t c = raw[i];

        if (c < 0x20u || c == 0x7fu)
            return 0;

        if (c <= 0x7eu) {
            if (c != ' ')
                has_non_space = 1;
            if (out_n >= APPLE_BCM_WIFI_SSID_MAX_LEN)
                return 0;
            out_display[out_n++] = (char)c;
            i++;
            continue;
        }

        /* Valid UTF-8 multi-byte sequence check (RFC 3629, no overlongs). */
        if ((c & 0xe0u) == 0xc0u) {
            if (i + 1u >= raw_len)
                return 0;
            if (c < 0xc2u || (raw[i + 1u] & 0xc0u) != 0x80u)
                return 0;
            if (out_n >= APPLE_BCM_WIFI_SSID_MAX_LEN)
                return 0;
            out_display[out_n++] = '?';
            has_non_space = 1;
            i += 2u;
        } else if ((c & 0xf0u) == 0xe0u) {
            uint8_t b1, b2;
            char mapped = '?';

            if (i + 2u >= raw_len)
                return 0;
            b1 = raw[i + 1u];
            b2 = raw[i + 2u];
            if ((b1 & 0xc0u) != 0x80u || (b2 & 0xc0u) != 0x80u)
                return 0;
            if (c == 0xe0u && b1 < 0xa0u)
                return 0;
            if (c == 0xedu && b1 >= 0xa0u)
                return 0; /* UTF-16 surrogates */
            if (c == 0xe2u && b1 == 0x80u) {
                if (b2 == 0x98u || b2 == 0x99u)
                    mapped = '\'';
                else if (b2 == 0x9cu || b2 == 0x9du)
                    mapped = '"';
                else if (b2 == 0x93u || b2 == 0x94u)
                    mapped = '-';
            }
            if (out_n >= APPLE_BCM_WIFI_SSID_MAX_LEN)
                return 0;
            out_display[out_n++] = mapped;
            has_non_space = 1;
            i += 3u;
        } else if ((c & 0xf8u) == 0xf0u) {
            uint8_t b1, b2, b3;

            if (i + 3u >= raw_len)
                return 0;
            b1 = raw[i + 1u];
            b2 = raw[i + 2u];
            b3 = raw[i + 3u];
            if (c > 0xf4u || (b1 & 0xc0u) != 0x80u ||
                (b2 & 0xc0u) != 0x80u || (b3 & 0xc0u) != 0x80u) {
                return 0;
            }
            if (c == 0xf0u && b1 < 0x90u)
                return 0;
            if (c == 0xf4u && b1 >= 0x90u)
                return 0;
            if (out_n >= APPLE_BCM_WIFI_SSID_MAX_LEN)
                return 0;
            out_display[out_n++] = '?';
            has_non_space = 1;
            i += 4u;
        } else {
            return 0;
        }
    }

    if (!has_non_space || out_n == 0u)
        return 0;

    out_display[out_n] = '\0';
    *out_display_len = (uint8_t)out_n;
    return 1;
}

static uint8_t
g9_map_bss_security(const struct apple_bcm_wifi_bss *bss)
{
    enum apple_bcm_wifi_bss_security cls =
        AppleBcmWifiClassifyBssSecurity(bss);

    switch (cls) {
    case APPLE_BCM_WIFI_BSS_SECURITY_OPEN:
        /* Defense in depth: never classify a privacy-advertising BSS OPEN. */
        if ((bss->capability & APPLE_BCM_WIFI_CAPABILITY_PRIVACY) != 0u)
            return (uint8_t)G9_SEC_OTHER;
        return (uint8_t)G9_SEC_OPEN;
    case APPLE_BCM_WIFI_BSS_SECURITY_WPA2_PSK:
        return (uint8_t)G9_SEC_WPA2;
    case APPLE_BCM_WIFI_BSS_SECURITY_WPA3_SAE:
        return (uint8_t)G9_SEC_WPA3;
    default:
        return (uint8_t)G9_SEC_OTHER;
    }
}

/* Security rank for preventing downgrade on duplicate BSSID updates. */
static unsigned
g9_sec_strength(uint8_t sec)
{
    switch (sec) {
    case G9_SEC_OPEN:  return 0u;
    case G9_SEC_OTHER: return 1u;
    case G9_SEC_WPA2:  return 2u;
    case G9_SEC_WPA3:  return 3u;
    default:           return 1u;
    }
}

static void
g9_stage_bss(const struct apple_bcm_wifi_bss *bss)
{
    struct g9_scan_entry cand;
    struct apple_bcm_wifi_rsn_info rsn;
    size_t i;

    if (bss == NULL)
        return;

    memset(&cand, 0, sizeof(cand));
    if (!g9_sanitize_ssid(bss->ssid, bss->ssid_length,
                          cand.display_ssid, &cand.display_ssid_len)) {
        return;
    }

    memcpy(cand.bssid, bss->bssid, 6u);
    memcpy(cand.raw_ssid, bss->ssid, bss->ssid_length);
    cand.raw_ssid_len = bss->ssid_length;
    cand.rssi_dbm = bss->rssi_dbm;
    cand.capability = bss->capability;
    cand.sec = g9_map_bss_security(bss);

    if (bss->ies != NULL && bss->ie_length != 0u) {
        size_t rsn_len = 0u;
        const uint8_t *rsn_body = AppleBcmWifiFindIe(
            bss->ies, bss->ie_length, (uint8_t)APPLE_BCM_WIFI_IE_ID_RSN,
            &rsn_len);

        if (rsn_body != NULL &&
            AppleBcmWifiParseRsnBody(rsn_body, rsn_len, &rsn)) {
            cand.akm_mask = rsn.akm_mask;
            cand.rsn_caps = rsn.rsn_caps;
            cand.has_rsn_caps = rsn.has_rsn_caps;
            cand.group_cipher = rsn.has_group_cipher ? rsn.group_cipher : 0u;
            cand.has_bip = rsn.has_bip;
            if (rsn.has_bip)
                memcpy(cand.bip_suite, rsn.bip_suite, 4u);
        }
    }

    /* 1. Same BSSID: update in place without ever downgrading security. */
    for (i = 0u; i < g_ctrl.staging_count; i++) {
        struct g9_scan_entry *e = &g_ctrl.staging[i];

        if (memcmp(e->bssid, cand.bssid, 6u) == 0) {
            if (cand.rssi_dbm > e->rssi_dbm)
                e->rssi_dbm = cand.rssi_dbm;
            if (g9_sec_strength(cand.sec) >= g9_sec_strength(e->sec)) {
                e->sec = cand.sec;
                e->capability = cand.capability;
                if (cand.akm_mask != 0u) {
                    e->akm_mask = cand.akm_mask;
                    e->rsn_caps = cand.rsn_caps;
                    e->has_rsn_caps = cand.has_rsn_caps;
                    e->group_cipher = cand.group_cipher;
                    e->has_bip = cand.has_bip;
                    memcpy(e->bip_suite, cand.bip_suite, 4u);
                }
            }
            return;
        }
    }

    /*
     * 2. Same (raw_ssid, sec): collapse dual-band/mesh BSSIDs to strongest
     *    RSSI. Keying on BOTH raw_ssid and sec guarantees an OPEN evil twin
     *    can never merge into or replace a WPA2/WPA3 row.
     */
    for (i = 0u; i < g_ctrl.staging_count; i++) {
        struct g9_scan_entry *e = &g_ctrl.staging[i];

        if (e->sec == cand.sec && e->raw_ssid_len == cand.raw_ssid_len &&
            memcmp(e->raw_ssid, cand.raw_ssid, cand.raw_ssid_len) == 0) {
            if (cand.rssi_dbm > e->rssi_dbm)
                *e = cand;
            return;
        }
    }

    /* 3. Insert new entry, or evict weakest RSSI if full and stronger. */
    if (g_ctrl.staging_count < G9_MAX_SCAN_ENTRIES) {
        g_ctrl.staging[g_ctrl.staging_count++] = cand;
    } else {
        size_t weakest = 0u;

        for (i = 1u; i < G9_MAX_SCAN_ENTRIES; i++) {
            if (g_ctrl.staging[i].rssi_dbm < g_ctrl.staging[weakest].rssi_dbm)
                weakest = i;
        }
        if (cand.rssi_dbm > g_ctrl.staging[weakest].rssi_dbm)
            g_ctrl.staging[weakest] = cand;
    }
}

static int
g9_entry_better(const struct g9_scan_entry *a, const struct g9_scan_entry *b)
{
    size_t min_len;
    int cmp;

    if (a->rssi_dbm != b->rssi_dbm)
        return a->rssi_dbm > b->rssi_dbm;

    min_len = (a->display_ssid_len < b->display_ssid_len)
                  ? a->display_ssid_len
                  : b->display_ssid_len;
    cmp = (min_len != 0u) ? memcmp(a->display_ssid, b->display_ssid, min_len) : 0;
    if (cmp != 0)
        return cmp < 0;
    if (a->display_ssid_len != b->display_ssid_len)
        return a->display_ssid_len < b->display_ssid_len;
    if (a->sec != b->sec)
        return a->sec < b->sec;
    return memcmp(a->bssid, b->bssid, 6u) < 0;
}

static size_t
g9_format_row_line(const struct g9_scan_entry *e, char *buf, size_t cap)
{
    size_t pos = 0u;
    const char *sec = g9_sec_name(e->sec);

    buf[0] = '\0';
    g9_str_append(buf, cap, &pos, sec);
    g9_str_append_n(buf, cap, &pos, "\t", 1u);
    g9_str_append_i32(buf, cap, &pos, e->rssi_dbm);
    g9_str_append_n(buf, cap, &pos, "\t", 1u);
    g9_str_append_n(buf, cap, &pos, e->display_ssid, e->display_ssid_len);
    g9_str_append_n(buf, cap, &pos, "\n", 1u);
    return pos;
}

/*
 * Sorts staging entries strongest-first, commits only complete rows fitting in
 * G9_CONTROL_ROWS_CAP so published_count matches rows line-for-line, and
 * advances scan_generation.
 */
static void
g9_commit_scan(const char *status_text)
{
    uint32_t i, j;
    size_t total_row_bytes = 0u;
    uint32_t kept = 0u;

    /* Insertion sort (N <= 96). */
    for (i = 1u; i < g_ctrl.staging_count; i++) {
        struct g9_scan_entry key = g_ctrl.staging[i];
        j = i;
        while (j > 0u && g9_entry_better(&key, &g_ctrl.staging[j - 1u])) {
            g_ctrl.staging[j] = g_ctrl.staging[j - 1u];
            j--;
        }
        g_ctrl.staging[j] = key;
    }

    for (i = 0u; i < g_ctrl.staging_count; i++) {
        char line[96];
        size_t line_len = g9_format_row_line(&g_ctrl.staging[i],
                                             line, sizeof(line));

        if (total_row_bytes + line_len >= G9_CONTROL_ROWS_CAP)
            break;
        g_ctrl.published[kept++] = g_ctrl.staging[i];
        total_row_bytes += line_len;
    }

    g_ctrl.published_count = kept;
    g_ctrl.scan_generation++;
    if (g_ctrl.scan_generation == 0u)
        g_ctrl.scan_generation = 1u;
    g9_str_copy(g_ctrl.scan_result_status, sizeof(g_ctrl.scan_result_status),
                status_text);
    g_ctrl.scan_state = (uint8_t)G9_SCAN_DONE_LIST;
}

static void
g9_render_rows(char *rows)
{
    size_t pos = 0u;
    uint32_t i;

    if (rows == NULL)
        return;
    rows[0] = '\0';

    for (i = 0u; i < g_ctrl.published_count; i++) {
        char line[96];
        size_t line_len = g9_format_row_line(&g_ctrl.published[i],
                                             line, sizeof(line));

        if (pos + line_len >= G9_CONTROL_ROWS_CAP)
            break;
        memcpy(rows + pos, line, line_len);
        pos += line_len;
        rows[pos] = '\0';
    }
}

/* -------------------------------------------------------------------------- */
/* Status formatting (strictly secret-free ASCII)                             */
/* -------------------------------------------------------------------------- */

static void
g9_format_connected_status(char *dst, size_t cap)
{
    size_t pos = 0u;

    if (dst == NULL || cap == 0u)
        return;
    dst[0] = '\0';
    g9_str_append(dst, cap, &pos, "connected ");
    g9_str_append(dst, cap, &pos, g9_sec_name(g_ctrl.connected_sec));
    if (g_ctrl.connected_rssi_valid) {
        g9_str_append(dst, cap, &pos, " ");
        g9_str_append_i32(dst, cap, &pos, g_ctrl.connected_rssi_dbm);
        g9_str_append(dst, cap, &pos, "dBm");
    }
    if (g_ctrl.connected_ssid[0] != '\0') {
        g9_str_append(dst, cap, &pos, " ");
        g9_str_append(dst, cap, &pos, g_ctrl.connected_ssid);
    }
}

static void
g9_format_joining_status(char *dst, size_t cap)
{
    size_t pos = 0u;

    if (dst == NULL || cap == 0u)
        return;
    dst[0] = '\0';
    g9_str_append(dst, cap, &pos, "joining ");
    g9_str_append(dst, cap, &pos, g9_sec_name(g_ctrl.join_effective_sec));
    if (g_ctrl.join_target.display_ssid[0] != '\0') {
        g9_str_append(dst, cap, &pos, " ");
        g9_str_append(dst, cap, &pos, g_ctrl.join_target.display_ssid);
    }
}

/* -------------------------------------------------------------------------- */
/* Join execution helpers                                                     */
/* -------------------------------------------------------------------------- */

static int
g9_op_is_iovar(const struct apple_bcm_wifi_iovar_op *op, const char *name)
{
    size_t name_len = strlen(name) + 1u;

    return op->command == APPLE_BCM_WIFI_C_SET_VAR &&
           op->payload_length >= name_len &&
           memcmp(op->payload, name, name_len) == 0;
}

/*
 * Executes a built connect sequence with:
 *   - optional "bip" failure tolerance (firmware defaults to BIP-CMAC-128)
 *   - optional "mfp" CAPABLE failure tolerance when AP does not require MFP
 *   - optional PMK hex+PASSPHRASE fallback ONLY if raw 32B PMK (flags=0) fails
 *   - direct C_SET_SSID fallback if trailing "join" iovar fails
 *
 * Returns 0 on success, -1 on failure (writing a secret-free reason to err).
 */
static int
g9_run_connect_ops(const struct apple_bcm_wifi_iovar_op *ops, size_t op_count,
                   const struct apple_bcm_wifi_iovar_op *join_fallback,
                   int have_fallback, int mfp_required,
                   const uint8_t *raw_pmk_for_fallback,
                   char *err, size_t err_cap)
{
    size_t idx;

    for (idx = 0u; idx < op_count; idx++) {
        int rc = g9_ioctl_op(&ops[idx]);

        if (rc == 0)
            continue;

        if (g9_op_is_iovar(&ops[idx], "bip"))
            continue;

        if (g9_op_is_iovar(&ops[idx], "mfp") && !mfp_required)
            continue;

        if (g9_op_is_iovar(&ops[idx], "sup_wpa")) {
            g9_str_copy(err, err_cap, "wpa2 offload unsupported");
            return -1;
        }

        if (ops[idx].command == APPLE_BCM_WIFI_C_SET_WSEC_PMK &&
            raw_pmk_for_fallback != NULL) {
            struct apple_bcm_wifi_iovar_op hex_op;

            memset(&hex_op, 0, sizeof(hex_op));
            hex_op.command = APPLE_BCM_WIFI_C_SET_WSEC_PMK;
            hex_op.payload_length = APPLE_BCM_WIFI_WSEC_PMK_LE_SIZE;
            g9_write_le16(hex_op.payload + 0u, (uint16_t)(G9_PMK_LEN * 2u));
            g9_write_le16(hex_op.payload + 2u,
                          (uint16_t)APPLE_BCM_WIFI_WSEC_PASSPHRASE);
            g9_encode_hex_lower(raw_pmk_for_fallback, G9_PMK_LEN,
                                hex_op.payload + 4u);
            rc = g9_ioctl_op(&hex_op);
            g9_secure_zero(&hex_op, sizeof(hex_op));
            if (rc == 0)
                continue;
            g9_str_copy(err, err_cap, "pmk setup failed");
            return -1;
        }

        if (idx == op_count - 1u && have_fallback) {
            if (g9_ioctl_op(join_fallback) == 0)
                return 0;
            g9_str_copy(err, err_cap, "join ioctl failed");
            return -1;
        }

        if (ops[idx].command == APPLE_BCM_WIFI_C_SET_WSEC_PMK)
            g9_str_copy(err, err_cap, "pmk setup failed");
        else if (g9_op_is_iovar(&ops[idx], "mfp"))
            g9_str_copy(err, err_cap, "mfp unsupported");
        else
            g9_str_copy(err, err_cap, "connect setup failed");
        return -1;
    }

    return 0;
}

static int
g9_submit_wpa2_join(const struct g9_scan_entry *target,
                    const uint8_t pmk[G9_PMK_LEN],
                    char *err, size_t err_cap)
{
    struct apple_bcm_wifi_connect_options opts;
    size_t op_count;
    int have_fallback;
    int mfp_required = 0;
    int rc;

    memset(&opts, 0, sizeof(opts));
    memset(&g_join_scratch, 0, sizeof(g_join_scratch));

    opts.join_version = (uint8_t)g_ctrl.join_version;
    opts.vendor = (uint8_t)APPLE_BCM_WIFI_FW_VENDOR_WCC;
    opts.group_tkip =
        (target->group_cipher == APPLE_BCM_WIFI_RSN_CIPHER_TKIP) ? 1u : 0u;

    if (target->has_rsn_caps != 0u && (target->rsn_caps & 0x0040u) != 0u) {
        opts.mfp_hint = (uint8_t)APPLE_BCM_WIFI_MFP_REQUIRED;
        mfp_required = 1;
    } else if ((target->akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK) == 0u &&
               (target->akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK_SHA256) != 0u) {
        opts.mfp_hint = (uint8_t)APPLE_BCM_WIFI_MFP_REQUIRED;
        mfp_required = 1;
    } else if (target->has_rsn_caps != 0u &&
               (target->rsn_caps & 0x0080u) != 0u) {
        opts.mfp_hint = (uint8_t)APPLE_BCM_WIFI_MFP_CAPABLE;
    } else {
        opts.mfp_hint = (uint8_t)APPLE_BCM_WIFI_MFP_NONE;
    }

    if (opts.mfp_hint != (uint8_t)APPLE_BCM_WIFI_MFP_NONE) {
        opts.have_bip_suite = 1u;
        if (target->has_bip != 0u) {
            memcpy(opts.bip_suite, target->bip_suite, 4u);
        } else {
            opts.bip_suite[0] = 0x00u;
            opts.bip_suite[1] = 0x0fu;
            opts.bip_suite[2] = 0xacu;
            opts.bip_suite[3] = 0x06u;
        }
    } else {
        /* Clear any stale MFP state from a previous association. */
        (void)g9_ioctl_iovar_set_u32("mfp", APPLE_BCM_WIFI_MFP_NONE);
    }

    op_count = AppleBcmWifiBuildConnectSequenceEx(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        APPLE_BCM_WIFI_SECURITY_WPA2_PSK, pmk, G9_PMK_LEN, &opts,
        g_join_scratch.ops, APPLE_BCM_WIFI_CONNECT_SEQUENCE_MAX_OPS);
    if (op_count == 0u) {
        g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));
        g9_str_copy(err, err_cap, "wpa2 sequence build failed");
        return -1;
    }

    /* If AP advertises PSK-SHA256 exclusively, select WPA2_AUTH_PSK_SHA256. */
    if ((target->akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK) == 0u &&
        (target->akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK_SHA256) != 0u) {
        size_t i;

        for (i = 0u; i < op_count; i++) {
            if (g9_op_is_iovar(&g_join_scratch.ops[i], "wpa_auth") &&
                g_join_scratch.ops[i].payload_length >= 9u + 4u) {
                g9_write_le32(g_join_scratch.ops[i].payload + 9u,
                              APPLE_BCM_WIFI_WPA2_AUTH_PSK_SHA256);
            }
        }
    }

    have_fallback = AppleBcmWifiBuildJoinFallbackOp(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        opts.join_version, &g_join_scratch.fallback);

    rc = g9_run_connect_ops(g_join_scratch.ops, op_count,
                            &g_join_scratch.fallback, have_fallback,
                            mfp_required, pmk, err, err_cap);
    g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));

    if (rc != 0)
        g9_clear_firmware_security();
    return rc;
}

static int
g9_submit_wpa3_join(const struct g9_scan_entry *target,
                    const char *passphrase, size_t pass_len,
                    char *err, size_t err_cap)
{
    struct apple_bcm_wifi_connect_options opts;
    size_t op_count;
    int have_fallback;
    int rc;

    memset(&opts, 0, sizeof(opts));
    memset(&g_join_scratch, 0, sizeof(g_join_scratch));

    opts.join_version = (uint8_t)g_ctrl.join_version;
    opts.vendor = (uint8_t)APPLE_BCM_WIFI_FW_VENDOR_WCC;
    opts.mfp_hint = (uint8_t)APPLE_BCM_WIFI_MFP_REQUIRED;
    opts.have_bip_suite = 1u;
    if (target->has_bip != 0u) {
        memcpy(opts.bip_suite, target->bip_suite, 4u);
    } else {
        opts.bip_suite[0] = 0x00u;
        opts.bip_suite[1] = 0x0fu;
        opts.bip_suite[2] = 0xacu;
        opts.bip_suite[3] = 0x06u;
    }

    op_count = AppleBcmWifiBuildConnectSequenceEx(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        APPLE_BCM_WIFI_SECURITY_WPA3_SAE, (const uint8_t *)passphrase,
        pass_len, &opts, g_join_scratch.ops,
        APPLE_BCM_WIFI_CONNECT_SEQUENCE_MAX_OPS);
    if (op_count == 0u) {
        g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));
        g9_str_copy(err, err_cap, "wpa3 sequence build failed");
        return -1;
    }

    have_fallback = AppleBcmWifiBuildJoinFallbackOp(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        opts.join_version, &g_join_scratch.fallback);

    rc = g9_run_connect_ops(g_join_scratch.ops, op_count,
                            &g_join_scratch.fallback, have_fallback,
                            1, NULL, err, err_cap);
    g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));

    if (rc != 0)
        g9_clear_firmware_security();
    return rc;
}

static int
g9_submit_open_join(const struct g9_scan_entry *target,
                    char *err, size_t err_cap)
{
    struct apple_bcm_wifi_connect_options opts;
    size_t op_count;
    int have_fallback;
    int rc;

    memset(&opts, 0, sizeof(opts));
    memset(&g_join_scratch, 0, sizeof(g_join_scratch));

    /* Explicitly scrub any prior offload security state before open join. */
    g9_clear_firmware_security();

    opts.join_version = (uint8_t)g_ctrl.join_version;
    opts.vendor = (uint8_t)APPLE_BCM_WIFI_FW_VENDOR_WCC;

    op_count = AppleBcmWifiBuildConnectSequenceEx(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        APPLE_BCM_WIFI_SECURITY_OPEN, NULL, 0u, &opts,
        g_join_scratch.ops, APPLE_BCM_WIFI_CONNECT_SEQUENCE_MAX_OPS);
    if (op_count == 0u) {
        g9_str_copy(err, err_cap, "open sequence build failed");
        return -1;
    }

    have_fallback = AppleBcmWifiBuildJoinFallbackOp(
        target->raw_ssid, target->raw_ssid_len, target->bssid, 1,
        opts.join_version, &g_join_scratch.fallback);

    rc = g9_run_connect_ops(g_join_scratch.ops, op_count,
                            &g_join_scratch.fallback, have_fallback,
                            0, NULL, err, err_cap);
    g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));
    return rc;
}

/* -------------------------------------------------------------------------- */
/* Event helpers (pure state updates -- NEVER call g9_ioctl here!)            */
/* -------------------------------------------------------------------------- */

static void
g9_schedule_cleanup_disassoc(const uint8_t *bssid)
{
    g_ctrl.pending_cleanup_disassoc = 1u;
    if (bssid != NULL && !g9_bssid_is_zero(bssid)) {
        g_ctrl.pending_cleanup_has_bssid = 1u;
        memcpy(g_ctrl.pending_cleanup_bssid, bssid, 6u);
    } else {
        g_ctrl.pending_cleanup_has_bssid = 0u;
        memset(g_ctrl.pending_cleanup_bssid, 0, 6u);
    }
}

static int
g9_is_stale_prev_bssid_event(const uint8_t addr[6])
{
    if (g_ctrl.join_state != (uint8_t)G9_JOIN_PENDING)
        return 0;
    if (!g_ctrl.join_has_prev_bssid || g9_bssid_is_zero(addr))
        return 0;
    if (memcmp(addr, g_ctrl.join_prev_bssid, 6u) == 0 &&
        memcmp(addr, g_ctrl.join_target.bssid, 6u) != 0) {
        return 1;
    }
    return 0;
}

static void
g9_complete_join_success(void)
{
    g_ctrl.link_up = 1u;
    g_ctrl.fwsup_keyed = g_ctrl.join_uses_fwsup ? 1u : 0u;
    g_ctrl.connected_valid = 1u;
    g_ctrl.connected_uses_fwsup = g_ctrl.join_uses_fwsup;
    g_ctrl.connected_sec = g_ctrl.join_effective_sec;
    memcpy(g_ctrl.connected_bssid, g_ctrl.join_target.bssid, 6u);
    g9_str_copy(g_ctrl.connected_ssid, sizeof(g_ctrl.connected_ssid),
                g_ctrl.join_target.display_ssid);
    g_ctrl.connected_rssi_dbm = g_ctrl.join_target.rssi_dbm;
    g_ctrl.connected_rssi_valid = 1u;
    g_ctrl.have_mic_error = 0u;

    g9_format_connected_status(g_ctrl.join_result_status,
                               sizeof(g_ctrl.join_result_status));
    g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status),
                g_ctrl.join_result_status);
    g_ctrl.join_state = (uint8_t)G9_JOIN_DONE_OK;
}

static void
g9_complete_join_failure(const char *reason, int schedule_disassoc)
{
    g_ctrl.link_up = 0u;
    g_ctrl.fwsup_keyed = 0u;
    g_ctrl.connected_valid = 0u;
    g_ctrl.connected_rssi_valid = 0u;
    g9_str_copy(g_ctrl.join_result_status, sizeof(g_ctrl.join_result_status),
                reason);
    g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status), reason);
    g_ctrl.join_state = (uint8_t)G9_JOIN_DONE_ERROR;
    if (schedule_disassoc)
        g9_schedule_cleanup_disassoc(g_ctrl.join_target.bssid);
}

static void
g9_handle_post_join_drop(const char *reason, const uint8_t *cleanup_bssid)
{
    g_ctrl.link_up = 0u;
    g_ctrl.fwsup_keyed = 0u;
    g_ctrl.connected_valid = 0u;
    g_ctrl.connected_rssi_valid = 0u;
    g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status), reason);
    if (g_ctrl.join_state == (uint8_t)G9_JOIN_DONE_OK) {
        g9_str_copy(g_ctrl.join_result_status,
                    sizeof(g_ctrl.join_result_status), reason);
        g_ctrl.join_state = (uint8_t)G9_JOIN_DONE_ERROR;
    }
    if (cleanup_bssid != NULL)
        g9_schedule_cleanup_disassoc(cleanup_bssid);
}

static void
g9_handle_escan_event(const struct apple_bcm_wifi_event *ev)
{
    if (g_ctrl.scan_state != (uint8_t)G9_SCAN_IN_PROGRESS)
        return;

    if (ev->status == APPLE_BCM_WIFI_E_STATUS_PARTIAL) {
        uint32_t sync_id = 0u;
        uint16_t bss_count = 0u;
        struct apple_bcm_wifi_bss bss;
        uint32_t i;

        if (ev->data == NULL ||
            ev->data_length < APPLE_BCM_WIFI_ESCAN_RESULT_FIXED_BYTES) {
            return;
        }
        if (!AppleBcmWifiParseEscanResult(ev->data, ev->data_length,
                                          &sync_id, &bss_count, &bss)) {
            return;
        }
        if (sync_id != (uint32_t)g_ctrl.scan_sync_id)
            return;

        g9_stage_bss(&bss);
        for (i = 1u; i < (uint32_t)bss_count; i++) {
            if (AppleBcmWifiParseEscanResultAt(ev->data, ev->data_length,
                                               i, &bss)) {
                g9_stage_bss(&bss);
            }
        }
        g_ctrl.scan_partial_events++;
        return;
    }

    /* Terminating event: verify sync_id if an escan header is present. */
    if (ev->data != NULL && ev->data_length >= 10u) {
        uint16_t sync_id = g9_read_le16(ev->data + 8u);
        if (sync_id != g_ctrl.scan_sync_id)
            return;
    }

    if (ev->status == APPLE_BCM_WIFI_E_STATUS_SUCCESS) {
        g9_commit_scan(g_ctrl.staging_count == 0u ? "no networks found" : "ok");
    } else {
        g9_str_copy(g_ctrl.scan_result_status,
                    sizeof(g_ctrl.scan_result_status),
                    ev->status == APPLE_BCM_WIFI_E_STATUS_ABORT
                        ? "scan aborted"
                        : "scan failed");
        g_ctrl.scan_state = (uint8_t)G9_SCAN_DONE_ERROR;
    }
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */

void
g9_control_init(unsigned scanver, unsigned joinver)
{
    g9_secure_zero(&g_ctrl, sizeof(g_ctrl));
    g9_secure_zero(&g_join_scratch, sizeof(g_join_scratch));
    g_ctrl.scan_version = (uint32_t)scanver;
    g_ctrl.join_version = (uint32_t)joinver;
    g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status), "disconnected");
    g_ctrl.initialized = 1u;

    g9_probe_features();
    (void)g9_activate_events();
}

void
g9_control_event(const void *packet, unsigned len)
{
    struct apple_bcm_wifi_event ev;

    if (!g_ctrl.initialized || packet == NULL || len == 0u)
        return;

    if (!AppleBcmWifiParseEvent((const uint8_t *)packet, (size_t)len, &ev))
        return;

    /* Ignore secondary BSS configurations (P2P, etc.); STA is bsscfg 0. */
    if (ev.bss_config_index != 0u)
        return;

    switch (ev.event_code) {
    case APPLE_BCM_WIFI_EVENT_ESCAN_RESULT:
        g9_handle_escan_event(&ev);
        break;

    case APPLE_BCM_WIFI_EVENT_SET_SSID:
        if (ev.status == APPLE_BCM_WIFI_E_STATUS_SUCCESS) {
            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
                if (!g9_bssid_is_zero(ev.address) &&
                    memcmp(ev.address, g_ctrl.join_target.bssid, 6u) != 0) {
                    g9_complete_join_failure("bssid mismatch", 1);
                    break;
                }
                g_ctrl.join_saw_set_ssid = 1u;
                g_ctrl.join_associated = 1u;
                if (!g_ctrl.join_uses_fwsup || g_ctrl.join_keyed)
                    g9_complete_join_success();
            }
        } else {
            const char *msg = "join failed";

            if (ev.status == G9_BCM_E_STATUS_NO_NETWORKS)
                msg = "network not found";
            else if (ev.status == G9_BCM_E_STATUS_TIMEOUT)
                msg = "join timeout";
            else if (ev.status == APPLE_BCM_WIFI_E_STATUS_ABORT)
                msg = "join aborted";

            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
                g9_complete_join_failure(msg, 1);
            } else {
                g9_handle_post_join_drop(msg, NULL);
            }
        }
        break;

    case APPLE_BCM_WIFI_EVENT_LINK: {
        int link_flag = (ev.flags & G9_BCM_EVENT_FLAG_LINK) != 0u;

        if (link_flag && ev.status == APPLE_BCM_WIFI_E_STATUS_SUCCESS) {
            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
                if (!g9_bssid_is_zero(ev.address) &&
                    memcmp(ev.address, g_ctrl.join_target.bssid, 6u) != 0) {
                    g9_complete_join_failure("bssid mismatch", 1);
                    break;
                }
                g_ctrl.join_saw_link_up = 1u;
                g_ctrl.join_associated = 1u;
                if (!g_ctrl.join_uses_fwsup || g_ctrl.join_keyed)
                    g9_complete_join_success();
            } else if (!g_ctrl.link_up) {
                /* Unsolicited firmware re-association while disconnected. */
                g9_schedule_cleanup_disassoc(ev.address);
            }
        } else {
            if (g9_is_stale_prev_bssid_event(ev.address))
                break;

            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
                g_ctrl.link_up = 0u;
                g_ctrl.fwsup_keyed = 0u;
                g_ctrl.connected_valid = 0u;
                g_ctrl.connected_rssi_valid = 0u;
                if (g_ctrl.join_saw_link_up || g_ctrl.join_saw_set_ssid ||
                    !g_ctrl.join_has_prev_bssid) {
                    const char *msg =
                        (g_ctrl.join_uses_fwsup && g_ctrl.join_associated &&
                         !g_ctrl.join_keyed)
                            ? "wpa auth failed"
                            : "link lost during join";
                    g9_complete_join_failure(msg, 1);
                }
            } else {
                g9_handle_post_join_drop("disconnected: link lost", NULL);
            }
        }
        break;
    }

    case APPLE_BCM_WIFI_EVENT_DEAUTH:
    case APPLE_BCM_WIFI_EVENT_DEAUTH_IND:
    case APPLE_BCM_WIFI_EVENT_DISASSOC_IND:
        if (g9_is_stale_prev_bssid_event(ev.address))
            break;

        if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
            const char *msg;

            if (g_ctrl.join_uses_fwsup && g_ctrl.join_associated &&
                !g_ctrl.join_keyed) {
                msg = "auth failed (deauth)";
            } else if (ev.event_code == APPLE_BCM_WIFI_EVENT_DISASSOC_IND) {
                msg = "disassociated";
            } else {
                msg = "deauthenticated";
            }
            g9_complete_join_failure(msg, 1);
        } else {
            g9_handle_post_join_drop(
                ev.event_code == APPLE_BCM_WIFI_EVENT_DISASSOC_IND
                    ? "disconnected: disassoc"
                    : "disconnected: deauth",
                NULL);
        }
        break;

    case APPLE_BCM_WIFI_EVENT_PSK_SUP:
        if (ev.status == G9_BCM_E_STATUS_FWSUP_COMPLETED) {
            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING &&
                g_ctrl.join_uses_fwsup) {
                g_ctrl.join_keyed = 1u;
                if (g_ctrl.join_associated)
                    g9_complete_join_success();
            } else if (g_ctrl.link_up && g_ctrl.connected_uses_fwsup) {
                g_ctrl.fwsup_keyed = 1u;
            }
        } else {
            const char *msg =
                (ev.status == G9_BCM_E_STATUS_FWSUP_TIMEOUT)
                    ? "wpa handshake timeout"
                    : "wpa handshake failed";

            if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING &&
                g_ctrl.join_uses_fwsup) {
                g9_complete_join_failure(msg, 1);
            } else if (g_ctrl.link_up && g_ctrl.connected_uses_fwsup) {
                g9_handle_post_join_drop(msg, g_ctrl.connected_bssid);
            }
        }
        break;

    case APPLE_BCM_WIFI_EVENT_ROAM:
        if (ev.status == APPLE_BCM_WIFI_E_STATUS_SUCCESS && g_ctrl.link_up &&
            !g9_bssid_is_zero(ev.address) &&
            memcmp(ev.address, g_ctrl.connected_bssid, 6u) != 0) {
            /* Fail closed on autonomous BSSID switch to prevent downgrade. */
            g9_handle_post_join_drop("disconnected: roamed", ev.address);
        }
        break;

    case APPLE_BCM_WIFI_EVENT_MIC_ERROR:
        if (g_ctrl.link_up) {
            unsigned long long now = g9_time_us();

            if (g_ctrl.have_mic_error &&
                (unsigned long long)(now - g_ctrl.last_mic_error_us) <
                    G9_MIC_ERROR_WINDOW_US) {
                g9_handle_post_join_drop("disconnected: mic error",
                                         g_ctrl.connected_bssid);
                g_ctrl.have_mic_error = 0u;
            } else {
                g_ctrl.have_mic_error = 1u;
                g_ctrl.last_mic_error_us = now;
            }
        }
        break;

    default:
        break;
    }
}

void
g9_control_tick(void)
{
    unsigned long long now;

    if (!g_ctrl.initialized)
        return;

    if (g_ctrl.pending_cleanup_disassoc) {
        uint8_t bssid[6];
        int has_bssid = (int)g_ctrl.pending_cleanup_has_bssid;

        memcpy(bssid, g_ctrl.pending_cleanup_bssid, 6u);
        g_ctrl.pending_cleanup_disassoc = 0u;
        g_ctrl.pending_cleanup_has_bssid = 0u;
        (void)g9_send_disassoc_and_clear_sec(has_bssid ? bssid : NULL);
    }

    now = g9_time_us();

    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_IN_PROGRESS) {
        if ((unsigned long long)(now - g_ctrl.scan_started_us) >=
            G9_SCAN_TIMEOUT_US) {
            g9_abort_scan_hw();
            if (g_ctrl.staging_count > 0u) {
                g9_commit_scan("scan timeout (partial)");
            } else {
                g9_str_copy(g_ctrl.scan_result_status,
                            sizeof(g_ctrl.scan_result_status),
                            "scan timeout");
                g_ctrl.scan_state = (uint8_t)G9_SCAN_DONE_ERROR;
            }
        }
    }

    if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
        if ((unsigned long long)(now - g_ctrl.join_started_us) >=
            G9_JOIN_TIMEOUT_US) {
            const char *msg =
                (g_ctrl.join_uses_fwsup && g_ctrl.join_associated &&
                 !g_ctrl.join_keyed)
                    ? "wpa handshake timeout"
                    : "join timeout";

            (void)g9_send_disassoc_and_clear_sec(g_ctrl.join_target.bssid);
            g_ctrl.link_up = 0u;
            g_ctrl.fwsup_keyed = 0u;
            g_ctrl.connected_valid = 0u;
            g_ctrl.connected_rssi_valid = 0u;
            g9_str_copy(g_ctrl.join_result_status,
                        sizeof(g_ctrl.join_result_status), msg);
            g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status), msg);
            g_ctrl.join_state = (uint8_t)G9_JOIN_DONE_ERROR;
        }
    }
}

int
g9_control_link(void)
{
    if (!g_ctrl.initialized)
        return 0;
    if (!g_ctrl.link_up)
        return 0;
    if (g_ctrl.connected_uses_fwsup && !g_ctrl.fwsup_keyed)
        return 0;
    return 1;
}

/* -------------------------------------------------------------------------- */
/* Request handlers                                                           */
/* -------------------------------------------------------------------------- */

static int
g9_handle_op_scan(char *generation, char *status, char *rows)
{
    static const char kEscanName[] = "escan";
    struct apple_bcm_wifi_scan_request req;
    uint8_t buf[sizeof(kEscanName) +
                APPLE_BCM_WIFI_ESCAN_REQUEST_ANY_MAX_BYTES];
    size_t params_len;

    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_IN_PROGRESS) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "scanning");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_PENDING;
    }

    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_DONE_LIST) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.scan_result_status);
        g9_render_rows(rows);
        g_ctrl.scan_state = (uint8_t)G9_SCAN_IDLE;
        return G9_CONTROL_RET_LIST;
    }

    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_DONE_ERROR) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.scan_result_status);
        if (rows != NULL)
            rows[0] = '\0';
        g_ctrl.scan_state = (uint8_t)G9_SCAN_IDLE;
        return G9_CONTROL_RET_STATUS;
    }

    /* New scan request. */
    if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "busy: join in progress");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }

    if (!g_ctrl.features_probed)
        g9_probe_features();
    if (!g_ctrl.events_configured)
        (void)g9_activate_events();

    if (g_ctrl.scan_version == 0u || g_ctrl.scan_version > 3u) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "unsupported scan version");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }

    g_ctrl.scan_sync_id++;
    if (g_ctrl.scan_sync_id == 0u)
        g_ctrl.scan_sync_id = 1u;

    memset(&req, 0, sizeof(req));
    req.sync_id = (uint32_t)g_ctrl.scan_sync_id;
    req.active = 1u;

    memset(buf, 0, sizeof(buf));
    memcpy(buf, kEscanName, sizeof(kEscanName));
    params_len = AppleBcmWifiBuildEscanRequestVersioned(
        &req, g_ctrl.scan_version, buf + sizeof(kEscanName),
        sizeof(buf) - sizeof(kEscanName));
    if (params_len == 0u) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "escan build failed");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }

    g_ctrl.staging_count = 0u;
    g_ctrl.scan_partial_events = 0u;

    if (g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR, buf,
                 (unsigned)(sizeof(kEscanName) + params_len),
                 NULL, 0u, NULL, 1) != 0) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "escan ioctl failed");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }

    g_ctrl.scan_started_us = g9_time_us();
    g_ctrl.scan_state = (uint8_t)G9_SCAN_IN_PROGRESS;

    g9_write_generation(generation, g_ctrl.scan_generation);
    g9_str_copy(status, G9_CONTROL_STATUS_CAP, "scanning");
    if (rows != NULL)
        rows[0] = '\0';
    return G9_CONTROL_RET_PENDING;
}

static int
g9_handle_op_join(unsigned x, unsigned y, const char *text,
                  char *generation, char *status, char *rows)
{
    struct g9_scan_entry target;
    uint8_t pmk[G9_PMK_LEN];
    char err[G9_CONTROL_STATUS_CAP];
    size_t text_len;
    uint8_t effective_sec;
    int rc;

    if (rows != NULL)
        rows[0] = '\0';

    /* Poll existing pending/completed join for the same (x, y) request. */
    if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING &&
        x == g_ctrl.join_req_x && y == g_ctrl.join_req_y) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_format_joining_status(status, G9_CONTROL_STATUS_CAP);
        return G9_CONTROL_RET_PENDING;
    }
    if ((g_ctrl.join_state == (uint8_t)G9_JOIN_DONE_OK ||
         g_ctrl.join_state == (uint8_t)G9_JOIN_DONE_ERROR) &&
        x == g_ctrl.join_req_x && y == g_ctrl.join_req_y) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.join_result_status);
        g_ctrl.join_state = (uint8_t)G9_JOIN_IDLE;
        return G9_CONTROL_RET_STATUS;
    }

    /* Validate generation and row index before altering any radio state. */
    if (g_ctrl.scan_generation == 0u || y != (unsigned)g_ctrl.scan_generation) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "stale scan generation");
        return G9_CONTROL_RET_STATUS;
    }
    if (x >= (unsigned)g_ctrl.published_count) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "invalid network row");
        return G9_CONTROL_RET_STATUS;
    }
    if (g_ctrl.join_version > 1u) {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "unsupported join version");
        return G9_CONTROL_RET_STATUS;
    }

    target = g_ctrl.published[x];
    text_len = (text != NULL) ? strlen(text) : 0u;
    memset(pmk, 0, sizeof(pmk));
    err[0] = '\0';

    /* Security validation (fail closed, prevent open downgrade). */
    if (target.sec == (uint8_t)G9_SEC_OPEN) {
        if ((target.capability & APPLE_BCM_WIFI_CAPABILITY_PRIVACY) != 0u) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "security mismatch");
            return G9_CONTROL_RET_STATUS;
        }
        if (text_len != 0u) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP,
                        "open network rejects passphrase");
            return G9_CONTROL_RET_STATUS;
        }
        effective_sec = (uint8_t)G9_SEC_OPEN;
    } else if (target.sec == (uint8_t)G9_SEC_WPA2) {
        if (text_len == 0u) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "passphrase required");
            return G9_CONTROL_RET_STATUS;
        }
        if (!g9_derive_wpa2_pmk(text, text_len, target.raw_ssid,
                                target.raw_ssid_len, pmk)) {
            g9_secure_zero(pmk, sizeof(pmk));
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "invalid passphrase");
            return G9_CONTROL_RET_STATUS;
        }
        effective_sec = (uint8_t)G9_SEC_WPA2;
    } else if (target.sec == (uint8_t)G9_SEC_WPA3) {
        if (text_len == 0u) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "passphrase required");
            return G9_CONTROL_RET_STATUS;
        }
        if (text_len > APPLE_BCM_WIFI_SAE_PASSWORD_MAX_LEN ||
            !g9_is_printable_ascii_bytes(text, text_len)) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "invalid passphrase");
            return G9_CONTROL_RET_STATUS;
        }
        effective_sec = (uint8_t)G9_SEC_WPA3;
    } else {
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "unsupported security");
        return G9_CONTROL_RET_STATUS;
    }

    if (!g_ctrl.features_probed ||
        (effective_sec != (uint8_t)G9_SEC_OPEN && !g_ctrl.fwsup_supported)) {
        g9_probe_features();
    }
    if (!g_ctrl.events_configured)
        (void)g9_activate_events();

    if (effective_sec != (uint8_t)G9_SEC_OPEN && !g_ctrl.fwsup_supported) {
        g9_secure_zero(pmk, sizeof(pmk));
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP,
                    "wpa2 offload unsupported");
        return G9_CONTROL_RET_STATUS;
    }

    /* Check WPA3 vs WPA2/WPA3 transition feasibility before disturbing radio. */
    if (effective_sec == (uint8_t)G9_SEC_WPA3 && !g_ctrl.sae_supported) {
        int is_transition =
            ((target.akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK) != 0u) &&
            (target.has_rsn_caps == 0u || (target.rsn_caps & 0x0040u) == 0u);

        if (!is_transition) {
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "wpa3 unsupported");
            return G9_CONTROL_RET_STATUS;
        }
        if (!g9_derive_wpa2_pmk(text, text_len, target.raw_ssid,
                                target.raw_ssid_len, pmk)) {
            g9_secure_zero(pmk, sizeof(pmk));
            g9_write_generation(generation, g_ctrl.scan_generation);
            g9_str_copy(status, G9_CONTROL_STATUS_CAP, "invalid passphrase");
            return G9_CONTROL_RET_STATUS;
        }
        effective_sec = (uint8_t)G9_SEC_WPA2;
    }

    /* Abort any running scan and detach prior association cleanly. */
    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_IN_PROGRESS) {
        g9_abort_scan_hw();
        g_ctrl.scan_state = (uint8_t)G9_SCAN_IDLE;
    }

    g_ctrl.join_has_prev_bssid = 0u;
    memset(g_ctrl.join_prev_bssid, 0, sizeof(g_ctrl.join_prev_bssid));
    if (g_ctrl.link_up && g_ctrl.connected_valid) {
        g_ctrl.join_has_prev_bssid = 1u;
        memcpy(g_ctrl.join_prev_bssid, g_ctrl.connected_bssid, 6u);
        (void)g9_send_disassoc_and_clear_sec(g_ctrl.connected_bssid);
    } else if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
        g_ctrl.join_has_prev_bssid = 1u;
        memcpy(g_ctrl.join_prev_bssid, g_ctrl.join_target.bssid, 6u);
        (void)g9_send_disassoc_and_clear_sec(g_ctrl.join_target.bssid);
    }

    g_ctrl.link_up = 0u;
    g_ctrl.fwsup_keyed = 0u;
    g_ctrl.connected_valid = 0u;
    g_ctrl.connected_rssi_valid = 0u;
    g_ctrl.join_state = (uint8_t)G9_JOIN_IDLE;

    if (effective_sec == (uint8_t)G9_SEC_OPEN) {
        rc = g9_submit_open_join(&target, err, sizeof(err));
    } else if (effective_sec == (uint8_t)G9_SEC_WPA2) {
        rc = g9_submit_wpa2_join(&target, pmk, err, sizeof(err));
    } else {
        rc = g9_submit_wpa3_join(&target, text, text_len, err, sizeof(err));
        if (rc != 0) {
            int is_transition =
                ((target.akm_mask & APPLE_BCM_WIFI_RSN_AKM_PSK) != 0u) &&
                (target.has_rsn_caps == 0u ||
                 (target.rsn_caps & 0x0040u) == 0u);

            if (is_transition &&
                g9_derive_wpa2_pmk(text, text_len, target.raw_ssid,
                                   target.raw_ssid_len, pmk)) {
                effective_sec = (uint8_t)G9_SEC_WPA2;
                err[0] = '\0';
                rc = g9_submit_wpa2_join(&target, pmk, err, sizeof(err));
            }
        }
    }

    g9_secure_zero(pmk, sizeof(pmk));

    if (rc != 0) {
        const char *msg = (err[0] != '\0') ? err : "join failed";

        g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status), msg);
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, msg);
        return G9_CONTROL_RET_STATUS;
    }

    g_ctrl.join_target = target;
    g_ctrl.join_effective_sec = effective_sec;
    g_ctrl.join_uses_fwsup = (effective_sec != (uint8_t)G9_SEC_OPEN) ? 1u : 0u;
    g_ctrl.join_req_x = x;
    g_ctrl.join_req_y = y;
    g_ctrl.join_started_us = g9_time_us();
    g_ctrl.join_associated = 0u;
    g_ctrl.join_saw_link_up = 0u;
    g_ctrl.join_saw_set_ssid = 0u;
    g_ctrl.join_keyed = 0u;
    g_ctrl.join_state = (uint8_t)G9_JOIN_PENDING;

    g9_format_joining_status(g_ctrl.last_status, sizeof(g_ctrl.last_status));
    g9_write_generation(generation, g_ctrl.scan_generation);
    g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.last_status);
    return G9_CONTROL_RET_PENDING;
}

static int
g9_handle_op_status(char *generation, char *status, char *rows)
{
    if (rows != NULL)
        rows[0] = '\0';

    /*
     * When already authenticated and idle, verify live BSSID and refresh RSSI
     * (never promotes an unauthenticated WPA2/WPA3 link).
     */
    if (g9_control_link() && g_ctrl.connected_valid &&
        g_ctrl.scan_state != (uint8_t)G9_SCAN_IN_PROGRESS &&
        g_ctrl.join_state != (uint8_t)G9_JOIN_PENDING) {
        uint8_t zero_in[6];
        uint8_t live_bssid[6];
        unsigned used = 0u;

        memset(zero_in, 0, sizeof(zero_in));
        memset(live_bssid, 0, sizeof(live_bssid));
        if (g9_ioctl(G9_BCM_C_GET_BSSID, zero_in, (unsigned)sizeof(zero_in),
                     live_bssid, (unsigned)sizeof(live_bssid), &used, 0) == 0 &&
            used >= 6u) {
            if (g9_bssid_is_zero(live_bssid)) {
                g9_handle_post_join_drop("disconnected: link lost", NULL);
            } else if (memcmp(live_bssid, g_ctrl.connected_bssid, 6u) != 0) {
                g9_handle_post_join_drop("disconnected: bssid changed", NULL);
                (void)g9_send_disassoc_and_clear_sec(live_bssid);
            } else {
                uint8_t scb_in[APPLE_BCM_WIFI_SCB_VAL_LE_SIZE];
                uint8_t rssi_out[APPLE_BCM_WIFI_SCB_VAL_LE_SIZE];
                unsigned rssi_used = 0u;

                memset(scb_in, 0, sizeof(scb_in));
                memcpy(scb_in + 4u, g_ctrl.connected_bssid, 6u);
                memset(rssi_out, 0, sizeof(rssi_out));
                if (g9_ioctl(G9_BCM_C_GET_RSSI, scb_in,
                             (unsigned)sizeof(scb_in), rssi_out,
                             (unsigned)sizeof(rssi_out), &rssi_used, 0) == 0 &&
                    rssi_used >= 4u) {
                    int32_t rssi = (int32_t)g9_read_le32(rssi_out);

                    if (rssi >= -127 && rssi <= 0) {
                        g_ctrl.connected_rssi_dbm = rssi;
                        g_ctrl.connected_rssi_valid = 1u;
                    }
                }
            }
        } else {
            /* Cross-check C_GET_SSID to distinguish BCME_NOTASSOCIATED from
             * transient IOCTL errors. */
            uint8_t ssid_in[APPLE_BCM_WIFI_SSID_LE_BYTES];
            uint8_t ssid_out[APPLE_BCM_WIFI_SSID_LE_BYTES];
            unsigned ssid_used = 0u;

            memset(ssid_in, 0, sizeof(ssid_in));
            memset(ssid_out, 0, sizeof(ssid_out));
            if (g9_ioctl(G9_BCM_C_GET_SSID, ssid_in, (unsigned)sizeof(ssid_in),
                         ssid_out, (unsigned)sizeof(ssid_out), &ssid_used,
                         0) == 0 &&
                ssid_used >= 4u && g9_read_le32(ssid_out) == 0u) {
                g9_handle_post_join_drop("disconnected: link lost", NULL);
            }
        }
    }

    g9_write_generation(generation, g_ctrl.scan_generation);
    if (g9_control_link() && g_ctrl.connected_valid) {
        g9_format_connected_status(status, G9_CONTROL_STATUS_CAP);
    } else if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
        g9_format_joining_status(status, G9_CONTROL_STATUS_CAP);
    } else if (g_ctrl.scan_state == (uint8_t)G9_SCAN_IN_PROGRESS) {
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "scanning");
    } else {
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.last_status);
    }
    return G9_CONTROL_RET_STATUS;
}

static int
g9_handle_op_disconnect(char *generation, char *status, char *rows)
{
    const uint8_t *peer = NULL;
    int was_active = 0;
    int rc;

    if (rows != NULL)
        rows[0] = '\0';

    if (g_ctrl.scan_state == (uint8_t)G9_SCAN_IN_PROGRESS) {
        g9_abort_scan_hw();
        g_ctrl.scan_state = (uint8_t)G9_SCAN_IDLE;
    }

    if (g_ctrl.link_up && g_ctrl.connected_valid) {
        peer = g_ctrl.connected_bssid;
        was_active = 1;
    } else if (g_ctrl.join_state == (uint8_t)G9_JOIN_PENDING) {
        peer = g_ctrl.join_target.bssid;
        was_active = 1;
    }

    rc = g9_send_disassoc_and_clear_sec(peer);

    g_ctrl.link_up = 0u;
    g_ctrl.fwsup_keyed = 0u;
    g_ctrl.connected_valid = 0u;
    g_ctrl.connected_rssi_valid = 0u;
    g_ctrl.have_mic_error = 0u;
    g_ctrl.join_state = (uint8_t)G9_JOIN_IDLE;
    g_ctrl.pending_cleanup_disassoc = 0u;
    g_ctrl.pending_cleanup_has_bssid = 0u;

    if (rc != 0 && was_active) {
        g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status),
                    "disconnected (disassoc ioctl error)");
    } else {
        g9_str_copy(g_ctrl.last_status, sizeof(g_ctrl.last_status),
                    "disconnected");
    }

    g9_write_generation(generation, g_ctrl.scan_generation);
    g9_str_copy(status, G9_CONTROL_STATUS_CAP, g_ctrl.last_status);
    return G9_CONTROL_RET_STATUS;
}

int
g9_control_request(unsigned op, unsigned x, unsigned y, const char *text,
                   char *generation, char *status, char *rows)
{
    if (!g_ctrl.initialized) {
        g9_write_generation(generation, 0u);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "not initialized");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }

    g9_control_tick();

    switch (op) {
    case G9_CONTROL_OP_SCAN:
        return g9_handle_op_scan(generation, status, rows);
    case G9_CONTROL_OP_JOIN:
        return g9_handle_op_join(x, y, text, generation, status, rows);
    case G9_CONTROL_OP_STATUS:
        return g9_handle_op_status(generation, status, rows);
    case G9_CONTROL_OP_DISCONNECT:
        return g9_handle_op_disconnect(generation, status, rows);
    default:
        g9_write_generation(generation, g_ctrl.scan_generation);
        g9_str_copy(status, G9_CONTROL_STATUS_CAP, "unsupported op");
        if (rows != NULL)
            rows[0] = '\0';
        return G9_CONTROL_RET_STATUS;
    }
}
