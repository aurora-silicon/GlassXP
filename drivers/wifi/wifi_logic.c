/*
 * Freestanding Wi-Fi connection status, recovery, and scan-retry state machine.
 * Compiled both into GXPWIFI.EXE (i386 PE32, no CRT) and host E2E harnesses.
 */
#include "wifi_logic.h"

/* -------------------------------------------------------------------------- */
/* Minimal CRT-free helpers                                                   */
/* -------------------------------------------------------------------------- */

static void zero_bytes(void *ptr, unsigned int len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) *p++ = 0;
}

static int str_len(const char *s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static int str_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

static int span_eq(const char *start, const char *end, const char *lit) {
    int n = str_len(lit);
    int i;
    if ((int)(end - start) != n) return 0;
    for (i = 0; i < n; ++i) {
        if (start[i] != lit[i]) return 0;
    }
    return 1;
}

static int starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

static void str_copy(char *dst, int cap, const char *src) {
    int i = 0;
    if (!dst || cap <= 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (i < cap - 1 && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void str_append_n(char *dst, int cap, int *pos, const char *src, int n) {
    int avail;
    int i;
    if (!dst || cap <= 0 || !pos) return;
    if (*pos < 0) *pos = 0;
    if (*pos >= cap - 1) {
        dst[cap - 1] = '\0';
        return;
    }
    avail = (cap - 1) - *pos;
    if (n > avail) n = avail;
    if (src && n > 0) {
        for (i = 0; i < n; ++i) {
            dst[*pos + i] = src[i];
        }
        *pos += n;
    }
    dst[*pos] = '\0';
}

static void str_append(char *dst, int cap, int *pos, const char *src) {
    if (!src) return;
    str_append_n(dst, cap, pos, src, str_len(src));
}

static void str_append_int(char *dst, int cap, int *pos, int val) {
    char tmp[16];
    int n = 0;
    unsigned int mag;
    if (val < 0) {
        char minus = '-';
        str_append_n(dst, cap, pos, &minus, 1);
        mag = (unsigned int)(-(val + 1)) + 1u;
    } else {
        mag = (unsigned int)val;
    }
    if (mag == 0u) {
        tmp[n++] = '0';
    } else {
        while (mag != 0u && n < (int)sizeof(tmp)) {
            tmp[n++] = (char)('0' + (mag % 10u));
            mag /= 10u;
        }
    }
    while (n > 0) {
        char ch = tmp[--n];
        str_append_n(dst, cap, pos, &ch, 1);
    }
}

static const char *sec_label(int sec) {
    switch (sec) {
    case WIFI_SEC_WPA2: return "WPA2";
    case WIFI_SEC_OPEN: return "OPEN";
    case WIFI_SEC_WPA3: return "WPA3";
    case WIFI_SEC_OTHER: return "OTHER";
    default: return "UNSUP";
    }
}

static void clear_action(WifiAction *act) {
    if (!act) return;
    zero_bytes(act, (unsigned int)sizeof(*act));
    act->kind = WIFI_ACT_NONE;
}

static void set_action(WifiAction *act, int kind, int op, int x, int y,
                       int is_auto, int sec, const char *ssid) {
    if (!act) return;
    clear_action(act);
    act->kind = kind;
    act->op = op;
    act->x = x;
    act->y = y;
    act->is_auto = is_auto;
    act->sec = sec;
    if (ssid) str_copy(act->ssid, WIFI_MAX_SSID_BUF, ssid);
}

/* -------------------------------------------------------------------------- */
/* Pure parsing & formatting utilities                                        */
/* -------------------------------------------------------------------------- */

int wifi_calc_bars(int dbm) {
    if (dbm < -127 || dbm >= 0) return WIFI_LEVEL_UNKNOWN;
    if (dbm >= -55) return 4;
    if (dbm >= -67) return 3;
    if (dbm >= -75) return 2;
    return 1;
}

int wifi_is_supported_sec(int sec) {
    return (sec == WIFI_SEC_WPA2 || sec == WIFI_SEC_OPEN);
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int str_eq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        ++a;
        ++b;
    }
    return (*a == *b) ? 1 : 0;
}

static int str_contains_ci(const char *hay, const char *needle) {
    int i, j;
    if (!hay || !needle || !needle[0]) return 0;
    for (i = 0; hay[i]; ++i) {
        j = 0;
        while (needle[j] && hay[i + j] &&
               ascii_lower(hay[i + j]) == ascii_lower(needle[j])) {
            ++j;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

int wifi_status_is_scan_assoc_unsupported(const char *raw) {
    char clean[256];
    int has_scan;
    int has_assoc;
    int has_denied;

    if (!raw || !raw[0]) return 0;
    wifi_sanitize_text(raw, clean, (int)sizeof(clean));
    if (str_eq_ci(clean, "busy: associated") ||
        str_eq_ci(clean, "busy: connected")) {
        return 1;
    }
    has_scan = str_contains_ci(clean, "scan");
    has_assoc = str_contains_ci(clean, "associated") ||
                str_contains_ci(clean, "connected");
    has_denied = str_contains_ci(clean, "unsupported") ||
                 str_contains_ci(clean, "not supported") ||
                 str_contains_ci(clean, "disabled") ||
                 str_contains_ci(clean, "refused") ||
                 str_contains_ci(clean, "blocked") ||
                 str_contains_ci(clean, "not allowed");
    return (has_scan && has_assoc && has_denied) ? 1 : 0;
}

void wifi_sanitize_text(const char *src, char *dst, int cap) {
    int out = 0;
    int prev_space = 1;
    if (!dst || cap <= 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src && out < cap - 1) {
        unsigned char c = (unsigned char)*src++;
        if (c < 0x20u || c == 0x7Fu) {
            if (!prev_space) {
                dst[out++] = ' ';
                prev_space = 1;
            }
        } else if (c > 0x7Eu) {
            dst[out++] = '?';
            prev_space = 0;
        } else {
            if (c == ' ') {
                if (!prev_space) {
                    dst[out++] = ' ';
                    prev_space = 1;
                }
            } else {
                dst[out++] = (char)c;
                prev_space = 0;
            }
        }
    }
    while (out > 0 && dst[out - 1] == ' ') --out;
    dst[out] = '\0';
}

int wifi_parse_generation(const char *s) {
    unsigned int val = 0;
    int saw_digit = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    while (*s >= '0' && *s <= '9') {
        unsigned int digit = (unsigned int)(*s - '0');
        saw_digit = 1;
        if (val > (2147483647u - digit) / 10u) return 0;
        val = val * 10u + digit;
        ++s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (!saw_digit || *s != '\0' || val == 0u) return 0;
    return (int)val;
}

int wifi_parse_signed_int_range(const char *start, const char *end, int *out_val) {
    int neg = 0;
    unsigned int val = 0;
    int digits = 0;
    const char *p = start;
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
    if (p >= end) return 0;
    if (*p == '-') {
        neg = 1;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    while (p < end) {
        unsigned int d;
        if (*p < '0' || *p > '9') return 0;
        d = (unsigned int)(*p - '0');
        if (digits >= 5) return 0;
        val = val * 10u + d;
        ++digits;
        ++p;
    }
    if (digits == 0) return 0;
    *out_val = neg ? -(int)val : (int)val;
    return 1;
}

int wifi_parse_networks(const char *buf, WifiNetEntry *out_nets, int max_nets) {
    const char *p = buf;
    int line_idx = 0;
    int count = 0;
    if (!p || !out_nets || max_nets <= 0) return 0;

    while (*p != '\0') {
        const char *line_start = p;
        const char *line_end;
        const char *tab1 = (const char *)0;
        const char *tab2 = (const char *)0;
        const char *q;

        while (*p != '\0' && *p != '\n') ++p;
        line_end = p;
        if (*p == '\n') ++p;

        while (line_end > line_start && line_end[-1] == '\r') --line_end;

        if (line_start == line_end) {
            if (*p == '\0') break;
            ++line_idx;
            continue;
        }

        if (count >= max_nets) break;

        for (q = line_start; q < line_end; ++q) {
            if (*q == '\t') {
                if (!tab1) {
                    tab1 = q;
                } else if (!tab2) {
                    tab2 = q;
                    break;
                }
            }
        }

        {
            WifiNetEntry *e = &out_nets[count];
            e->row_index = line_idx;
            e->sec = WIFI_SEC_UNSUPPORTED;
            e->has_rssi = 0;
            e->rssi_dbm = 0;
            str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "INVALID");
            str_copy(e->ssid, WIFI_MAX_SSID_BUF, "(malformed row)");

            if (tab1 && tab2) {
                int out = 0;
                const char *s_ptr;

                if (span_eq(line_start, tab1, "WPA2")) {
                    e->sec = WIFI_SEC_WPA2;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "WPA2");
                } else if (span_eq(line_start, tab1, "OPEN")) {
                    e->sec = WIFI_SEC_OPEN;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "OPEN");
                } else if (span_eq(line_start, tab1, "WPA3")) {
                    e->sec = WIFI_SEC_WPA3;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "WPA3 (unsup)");
                } else if (span_eq(line_start, tab1, "OTHER")) {
                    e->sec = WIFI_SEC_OTHER;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "OTHER (unsup)");
                } else {
                    e->sec = WIFI_SEC_UNSUPPORTED;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "UNSUP");
                }

                e->has_rssi = wifi_parse_signed_int_range(tab1 + 1, tab2, &e->rssi_dbm)
                              && wifi_calc_bars(e->rssi_dbm) != WIFI_LEVEL_UNKNOWN;

                for (s_ptr = tab2 + 1; s_ptr < line_end && out < WIFI_MAX_SSID_BUF - 1; ++s_ptr) {
                    unsigned char c = (unsigned char)*s_ptr;
                    if (c >= 0x20u && c <= 0x7Eu) {
                        e->ssid[out++] = (char)c;
                    } else {
                        e->ssid[out++] = '?';
                    }
                }
                e->ssid[out] = '\0';
                if (out == 0) {
                    str_copy(e->ssid, WIFI_MAX_SSID_BUF, "(hidden/empty)");
                    e->sec = WIFI_SEC_UNSUPPORTED;
                    str_copy(e->sec_text, WIFI_MAX_SEC_BUF, "UNSUP");
                }
            }
            ++count;
        }
        ++line_idx;
    }
    return count;
}

static int parse_sec_token(const char *start, const char *end) {
    if (span_eq(start, end, "WPA2")) return WIFI_SEC_WPA2;
    if (span_eq(start, end, "OPEN")) return WIFI_SEC_OPEN;
    if (span_eq(start, end, "WPA3")) return WIFI_SEC_WPA3;
    if (span_eq(start, end, "OTHER")) return WIFI_SEC_OTHER;
    return WIFI_SEC_UNSUPPORTED;
}

static void copy_sanitized_ssid(const char *src, char *dst, int cap) {
    int out = 0;
    if (!dst || cap <= 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src && out < cap - 1) {
        unsigned char c = (unsigned char)*src++;
        if (c >= 0x20u && c <= 0x7Eu) {
            dst[out++] = (char)c;
        } else if (c != '\r' && c != '\n') {
            dst[out++] = '?';
        }
    }
    dst[out] = '\0';
}

/*
 * Parse G9WB status string strictly from the left:
 *   "connected <SEC> [-NNdBm] [SSID]"
 * Never searches the SSID for a number.
 */
void wifi_parse_status(const char *raw, WifiParsedStatus *out) {
    const char *s;
    const char *end;
    int dbm;

    if (!out) return;
    zero_bytes(out, (unsigned int)sizeof(*out));
    out->kind = WIFI_ST_OTHER;
    out->sec = WIFI_SEC_UNSUPPORTED;

    if (!raw) return;
    wifi_sanitize_text(raw, out->clean, (int)sizeof(out->clean));

    if (starts_with(raw, "connected ")) {
        out->kind = WIFI_ST_CONNECTED;
        s = raw + 10;
        end = s;
        while (*end && *end != ' ') ++end;
        out->sec = parse_sec_token(s, end);
        if (out->sec == WIFI_SEC_WPA2 || out->sec == WIFI_SEC_OPEN ||
            out->sec == WIFI_SEC_WPA3) {
            if (*end == ' ') {
                const char *tok = end + 1;
                const char *tok_end = tok;
                while (*tok_end && *tok_end != ' ') ++tok_end;
                if (tok_end - tok >= 5 &&
                    span_eq(tok_end - 3, tok_end, "dBm") &&
                    wifi_parse_signed_int_range(tok, tok_end - 3, &dbm) &&
                    wifi_calc_bars(dbm) != WIFI_LEVEL_UNKNOWN) {
                    out->has_rssi = 1;
                    out->rssi_dbm = dbm;
                    if (*tok_end == ' ') {
                        copy_sanitized_ssid(tok_end + 1, out->ssid, WIFI_MAX_SSID_BUF);
                    }
                } else {
                    copy_sanitized_ssid(tok, out->ssid, WIFI_MAX_SSID_BUF);
                }
            }
        }
        return;
    }

    if (starts_with(out->clean, "joining")) {
        out->kind = WIFI_ST_JOINING;
        s = raw + 7;
        if (*s == ' ') {
            ++s;
            end = s;
            while (*end && *end != ' ') ++end;
            out->sec = parse_sec_token(s, end);
            if (*end == ' ') {
                copy_sanitized_ssid(end + 1, out->ssid, WIFI_MAX_SSID_BUF);
            }
        }
        return;
    }

    if (str_eq(out->clean, "scanning")) {
        out->kind = WIFI_ST_SCANNING;
        return;
    }

    if (str_eq(out->clean, "disconnected") ||
        starts_with(out->clean, "disconnected (disassoc")) {
        out->kind = WIFI_ST_DISCONNECTED_PLAIN;
        return;
    }

    if (str_eq(out->clean, "disconnected: link lost") ||
        str_eq(out->clean, "disconnected: disassoc") ||
        str_eq(out->clean, "disconnected: deauth")) {
        out->kind = WIFI_ST_DISCONNECTED_TEMP;
        return;
    }

    if (str_eq(out->clean, "disconnected: roamed") ||
        str_eq(out->clean, "disconnected: bssid changed") ||
        str_eq(out->clean, "disconnected: mic error")) {
        out->kind = WIFI_ST_DISCONNECTED_SECURITY;
        return;
    }

    if (str_eq(out->clean, "stale scan generation") ||
        str_eq(out->clean, "invalid network row")) {
        out->kind = WIFI_ST_STALE_GEN;
        return;
    }

    if (str_eq(out->clean, "wpa auth failed") ||
        str_eq(out->clean, "auth failed (deauth)") ||
        str_eq(out->clean, "wpa handshake failed") ||
        str_eq(out->clean, "wpa handshake timeout") ||
        str_eq(out->clean, "invalid passphrase") ||
        str_eq(out->clean, "passphrase required") ||
        str_eq(out->clean, "open network rejects passphrase") ||
        str_eq(out->clean, "security mismatch") ||
        str_eq(out->clean, "unsupported security") ||
        str_eq(out->clean, "wpa2 offload unsupported") ||
        str_eq(out->clean, "wpa3 unsupported") ||
        str_eq(out->clean, "bssid mismatch")) {
        out->kind = WIFI_ST_AUTH_FAIL;
        return;
    }

    if (starts_with(out->clean, "Built-in Wi-Fi unavailable") ||
        str_eq(out->clean, "not initialized")) {
        out->kind = WIFI_ST_RADIO_OFFLINE;
        return;
    }
}

void wifi_format_rssi(const WifiNetEntry *e, char *buf, int cap) {
    int pos = 0;
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if (e && e->has_rssi) {
        str_append_int(buf, cap, &pos, e->rssi_dbm);
        str_append(buf, cap, &pos, " dBm");
    } else {
        str_copy(buf, cap, "--");
    }
}

/* -------------------------------------------------------------------------- */
/* Internal controller helpers                                                */
/* -------------------------------------------------------------------------- */

static void clear_queued(WifiController *c) {
    c->queued_op = WIFI_OP_NONE;
    c->queued_is_auto = 0;
    c->queued_row = -1;
    c->queued_gen = 0;
    c->queued_sec = WIFI_SEC_UNSUPPORTED;
    c->queued_ssid[0] = '\0';
}

static void clear_scan_retry(WifiController *c) {
    c->scan_retry_pending = 0;
    c->scan_retry_start_ms = 0u;
    c->scan_retry_delay_ms = 0u;
}

static void clear_recovery(WifiController *c) {
    c->recov_mode = WIFI_RECOV_NONE;
    c->recov_attempt = 0;
    c->recov_wait_pending = 0;
    c->recov_wait_start_ms = 0u;
    c->recov_wait_delay_ms = 0u;
    c->recov_target_sec = WIFI_SEC_UNSUPPORTED;
    c->recov_target_ssid[0] = '\0';
    c->recov_reason[0] = '\0';
    c->recov_target_visible = 0;
    c->recov_exhausted = 0;
    c->recov_security_blocked = 0;
}

static void clear_connected(WifiController *c) {
    c->conn_valid = 0;
    c->conn_sec = WIFI_SEC_UNSUPPORTED;
    c->conn_has_rssi = 0;
    c->conn_rssi_dbm = 0;
    c->conn_ssid[0] = '\0';
}

static void bump_fast_status(WifiController *c, int ticks) {
    if (ticks > c->fast_status_ticks) {
        c->fast_status_ticks = ticks;
    }
}

static void set_tray(WifiController *c, int mode, int bars, int dbm) {
    c->tray_mode = mode;
    c->tray_bars = bars;
    c->tray_dbm = dbm;
}

static void format_connected_status_text(WifiController *c, const char *note) {
    int pos = 0;
    c->status_text[0] = '\0';
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "Connected");
    if (c->conn_ssid[0]) {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " to ");
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->conn_ssid);
    }
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " (");
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, sec_label(c->conn_sec));
    if (c->conn_has_rssi) {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ", ");
        str_append_int(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->conn_rssi_dbm);
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " dBm");
    } else {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ", signal unavailable");
    }
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ")");
    if (note && note[0]) {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " - ");
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, note);
    }
}

static unsigned int recov_delay_for_attempt(int next_attempt) {
    if (next_attempt <= 1) return WIFI_RECOV_DELAY_1_MS;
    if (next_attempt == 2) return WIFI_RECOV_DELAY_2_MS;
    return WIFI_RECOV_DELAY_3_MS;
}

static const char *short_drop_reason(const char *clean) {
    if (str_eq(clean, "disconnected: link lost")) return "link lost";
    if (str_eq(clean, "disconnected: disassoc")) return "disassociated";
    if (str_eq(clean, "disconnected: deauth")) return "deauthenticated";
    if (str_eq(clean, "disconnected: roamed")) return "unexpected roam blocked";
    if (str_eq(clean, "disconnected: bssid changed")) return "BSSID changed";
    if (str_eq(clean, "disconnected: mic error")) return "MIC security error";
    return clean && clean[0] ? clean : "link lost";
}

static void schedule_next_recovery_scan(WifiController *c, unsigned int now_ms) {
    int next_attempt = c->recov_attempt + 1;
    int pos = 0;

    if (next_attempt > WIFI_RECOV_MAX_ATTEMPTS) {
        c->recov_wait_pending = 0;
        c->recov_exhausted = 1;
        c->phase = WIFI_PHASE_LINK_LOST;
        set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);

        c->status_text[0] = '\0';
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "Connection lost");
        if (c->recov_target_ssid[0]) {
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " to ");
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_target_ssid);
        }
        if (c->recov_mode == WIFI_RECOV_OPEN_AUTO) {
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                       " (recovery failed after 3 attempts). Click Refresh or Join.");
        } else {
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                       " (network not found). Click Refresh to scan again.");
        }
        c->recov_mode = WIFI_RECOV_NONE;
        return;
    }

    c->recov_wait_pending = 1;
    c->recov_wait_start_ms = now_ms;
    c->recov_wait_delay_ms = recov_delay_for_attempt(next_attempt);
    c->phase = WIFI_PHASE_RECOVERING;
    set_tray(c, WIFI_TRAY_RECONNECTING, WIFI_LEVEL_OFF, 0);
    bump_fast_status(c, 8);

    c->status_text[0] = '\0';
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "Connection lost");
    if (c->recov_target_ssid[0]) {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " to ");
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_target_ssid);
    }
    if (c->recov_reason[0]) {
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " (");
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_reason);
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ")");
    }
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
               c->recov_mode == WIFI_RECOV_OPEN_AUTO
                   ? "; re-scanning to reconnect ("
                   : "; re-scanning for network (");
    str_append_int(c->status_text, WIFI_MAX_STATUS_BUF, &pos, next_attempt);
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "/");
    str_append_int(c->status_text, WIFI_MAX_STATUS_BUF, &pos, WIFI_RECOV_MAX_ATTEMPTS);
    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ")...");
}

static void begin_temp_disconnect_recovery(WifiController *c, const char *reason,
                                           unsigned int now_ms) {
    int prev_sec = c->conn_sec;
    char prev_ssid[WIFI_MAX_SSID_BUF];

    str_copy(prev_ssid, WIFI_MAX_SSID_BUF, c->conn_ssid);
    clear_connected(c);
    clear_scan_retry(c);
    clear_recovery(c);

    if (c->user_disconnected || !prev_ssid[0] || !wifi_is_supported_sec(prev_sec)) {
        c->phase = WIFI_PHASE_DISCONNECTED;
        set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, reason);
        return;
    }

    c->recov_target_sec = prev_sec;
    str_copy(c->recov_target_ssid, WIFI_MAX_SSID_BUF, prev_ssid);
    str_copy(c->recov_reason, (int)sizeof(c->recov_reason), short_drop_reason(reason));
    c->recov_attempt = 0;

    if (prev_sec == WIFI_SEC_OPEN && c->user_joined_open &&
        str_eq(c->user_joined_open_ssid, prev_ssid)) {
        c->recov_mode = WIFI_RECOV_OPEN_AUTO;
    } else {
        c->recov_mode = WIFI_RECOV_ASSISTED;
    }

    schedule_next_recovery_scan(c, now_ms);
}

static int find_exact_network(const WifiController *c, int sec, const char *ssid) {
    int i;
    if (!c || !ssid || !ssid[0]) return -1;
    for (i = 0; i < c->net_count; ++i) {
        if (c->nets[i].sec == sec && str_eq(c->nets[i].ssid, ssid)) {
            return i;
        }
    }
    return -1;
}

static void apply_connected_state(WifiController *c, const WifiParsedStatus *st,
                                  int from_user_join, int join_sec,
                                  const char *join_ssid) {
    int sec = st->sec;
    const char *ssid = st->ssid[0] ? st->ssid : join_ssid;

    if (sec == WIFI_SEC_UNSUPPORTED && join_sec != WIFI_SEC_UNSUPPORTED) {
        sec = join_sec;
    }

    clear_recovery(c);
    c->phase = WIFI_PHASE_CONNECTED;
    c->conn_valid = 1;
    c->conn_sec = sec;
    c->conn_has_rssi = st->has_rssi;
    c->conn_rssi_dbm = st->rssi_dbm;
    str_copy(c->conn_ssid, WIFI_MAX_SSID_BUF, ssid ? ssid : "");

    if (from_user_join) {
        c->user_disconnected = 0;
        if (sec == WIFI_SEC_OPEN && c->conn_ssid[0]) {
            c->user_joined_open = 1;
            str_copy(c->user_joined_open_ssid, WIFI_MAX_SSID_BUF, c->conn_ssid);
        } else {
            c->user_joined_open = 0;
            c->user_joined_open_ssid[0] = '\0';
        }
    } else if (c->user_joined_open &&
               (sec != WIFI_SEC_OPEN || !str_eq(c->user_joined_open_ssid, c->conn_ssid))) {
        c->user_joined_open = 0;
        c->user_joined_open_ssid[0] = '\0';
    }

    if (st->has_rssi) {
        set_tray(c, WIFI_TRAY_BARS, wifi_calc_bars(st->rssi_dbm), st->rssi_dbm);
    } else {
        set_tray(c, WIFI_TRAY_UNKNOWN, WIFI_LEVEL_UNKNOWN, 0);
    }
    format_connected_status_text(c, c->scan_note);
}

static void dispatch_queued(WifiController *c, unsigned int now_ms, WifiAction *act) {
    int op = c->queued_op;
    int is_auto = c->queued_is_auto;
    int row = c->queued_row;
    int gen = c->queued_gen;
    int sec = c->queued_sec;
    char ssid_copy[WIFI_MAX_SSID_BUF];

    str_copy(ssid_copy, WIFI_MAX_SSID_BUF, c->queued_ssid);
    clear_queued(c);

    if (!c->bridge_ready || op == WIFI_OP_NONE) return;

    if (op == WIFI_OP_SCAN) {
        set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_SCAN, 0, 0, is_auto,
                   WIFI_SEC_UNSUPPORTED, "");
        return;
    }

    if (op == WIFI_OP_DISCONNECT) {
        set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_DISCONNECT, 0, 0, 0,
                   WIFI_SEC_UNSUPPORTED, "");
        return;
    }

    if (op == WIFI_OP_JOIN) {
        if (gen <= 0 || gen != c->scan_gen ||
            !wifi_ctrl_row_matches(c, row, sec, ssid_copy)) {
            if (!is_auto) {
                c->clear_pass_requested = 1;
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                         "Network list changed before join; please re-select and try again.");
            }
            return;
        }
        if (sec == WIFI_SEC_WPA2) {
            if (is_auto) return; /* Never auto-join WPA2 */
            set_action(act, WIFI_ACT_SEND_WPA2_JOIN, WIFI_OP_JOIN, row, gen, 0,
                       WIFI_SEC_WPA2, ssid_copy);
            return;
        }
        if (sec == WIFI_SEC_OPEN) {
            if (!is_auto) c->clear_pass_requested = 1;
            set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_JOIN, row, gen, is_auto,
                       WIFI_SEC_OPEN, ssid_copy);
            return;
        }
    }
    (void)now_ms;
}

static void arm_scan_retry(WifiController *c, unsigned int now_ms,
                           unsigned int delay_ms) {
    c->scan_retry_pending = 1;
    c->scan_retry_start_ms = now_ms;
    c->scan_retry_delay_ms = delay_ms;
}

static void handle_scan_list_reply(WifiController *c, const char *gen_buf,
                                   const char *status_buf, const char *nets_buf,
                                   int was_auto, unsigned int now_ms,
                                   WifiAction *act) {
    int new_gen = wifi_parse_generation(gen_buf);
    char clean[256];
    int partial = 0;

    wifi_sanitize_text(status_buf, clean, (int)sizeof(clean));
    partial = starts_with(clean, "scan timeout");

    c->scan_gen = new_gen;
    c->net_count = wifi_parse_networks(nets_buf, c->nets, WIFI_MAX_NETWORKS);
    c->list_updated = 1;
    c->scan_note[0] = '\0';

    if (new_gen <= 0) {
        if (c->recov_mode != WIFI_RECOV_NONE && !c->user_disconnected) {
            schedule_next_recovery_scan(c, now_ms);
            return;
        }
        if (!c->conn_valid && c->startup_scan_pending &&
            c->startup_scan_retries < WIFI_STARTUP_SCAN_MAX_RETRIES) {
            unsigned int delay = (c->startup_scan_retries == 0)
                                     ? WIFI_SCAN_RETRY_1_MS
                                     : WIFI_SCAN_RETRY_2_MS;
            ++c->startup_scan_retries;
            arm_scan_retry(c, now_ms, delay);
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     "Invalid scan generation received; retrying scan...");
            return;
        }
        c->startup_scan_pending = 0;
        if (c->conn_valid) {
            bump_fast_status(c, 2);
            str_copy(c->scan_note, (int)sizeof(c->scan_note),
                     "invalid scan generation");
            format_connected_status_text(c, c->scan_note);
        } else if (clean[0]) {
            int pos = 0;
            c->status_text[0] = '\0';
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                       "Invalid scan generation. Host: ");
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, clean);
        } else {
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     "Invalid scan generation received; click Refresh to retry.");
        }
        return;
    }

    /* Valid generation received */
    c->manual_scan_retry_armed = 0;
    clear_scan_retry(c);

    if (c->startup_scan_pending) {
        if (!c->conn_valid && c->net_count == 0 &&
            c->startup_scan_retries < WIFI_STARTUP_SCAN_MAX_RETRIES) {
            unsigned int delay = (c->startup_scan_retries == 0)
                                     ? WIFI_SCAN_RETRY_1_MS
                                     : WIFI_SCAN_RETRY_2_MS;
            ++c->startup_scan_retries;
            arm_scan_retry(c, now_ms, delay);
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     "No Wi-Fi networks found yet; retrying scan...");
            return;
        }
        c->startup_scan_pending = 0;
    }

    /* If we are recovering from a temporary disconnect, check for exact target */
    if (c->recov_mode != WIFI_RECOV_NONE && !c->user_disconnected && !c->conn_valid) {
        int idx = find_exact_network(c, c->recov_target_sec, c->recov_target_ssid);
        if (idx >= 0) {
            if (c->recov_mode == WIFI_RECOV_OPEN_AUTO && was_auto &&
                c->nets[idx].sec == WIFI_SEC_OPEN && c->user_joined_open &&
                str_eq(c->user_joined_open_ssid, c->recov_target_ssid)) {
                int pos = 0;
                c->status_text[0] = '\0';
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "Reconnecting to ");
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_target_ssid);
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " (attempt ");
                str_append_int(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_attempt);
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "/");
                str_append_int(c->status_text, WIFI_MAX_STATUS_BUF, &pos, WIFI_RECOV_MAX_ATTEMPTS);
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ")...");
                set_tray(c, WIFI_TRAY_RECONNECTING, WIFI_LEVEL_OFF, 0);
                set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_JOIN,
                           c->nets[idx].row_index, new_gen, 1,
                           WIFI_SEC_OPEN, c->nets[idx].ssid);
                return;
            }
            /* Assisted recovery (WPA2 or non-session OPEN): target is back */
            c->recov_mode = WIFI_RECOV_NONE;
            c->recov_wait_pending = 0;
            c->recov_target_visible = 1;
            c->phase = WIFI_PHASE_LINK_LOST;
            set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
            bump_fast_status(c, 6);
            {
                int pos = 0;
                c->status_text[0] = '\0';
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "Connection lost to ");
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_target_ssid);
                if (c->recov_reason[0]) {
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " (");
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, c->recov_reason);
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ")");
                }
                if (c->recov_target_sec == WIFI_SEC_WPA2) {
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                               ". Network is in range; re-enter passphrase to rejoin.");
                } else {
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                               ". Network is in range; click Join Network to reconnect.");
                }
            }
            return;
        }

        /* Exact target not found yet in this scan */
        schedule_next_recovery_scan(c, now_ms);
        return;
    }

    /* Normal scan completion: preserve connected status instead of clobbering with "ok" */
    if (c->conn_valid) {
        bump_fast_status(c, 2);
        if (partial) {
            str_copy(c->scan_note, (int)sizeof(c->scan_note), "partial scan");
        } else {
            c->scan_note[0] = '\0';
        }
        format_connected_status_text(c, c->scan_note);
        return;
    }

    if (c->phase == WIFI_PHASE_LINK_LOST && c->recov_target_ssid[0]) {
        if (find_exact_network(c, c->recov_target_sec, c->recov_target_ssid) >= 0) {
            c->recov_target_visible = 1;
        }
    }

    if (partial) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Partial scan results (scan timed out).");
    } else if (c->net_count == 0) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, "No Wi-Fi networks found.");
    } else if (c->user_disconnected) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, "Disconnected (scan complete).");
    } else if (clean[0] && !str_eq(clean, "ok")) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, clean);
    } else {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, "Wi-Fi network scan complete.");
    }
}

static void handle_scan_error_reply(WifiController *c, const char *reason,
                                    int is_bridge_err, unsigned int now_ms) {
    const char *msg = (reason && reason[0]) ? reason : "Wi-Fi scan failed";

    if (c->recov_mode != WIFI_RECOV_NONE && !c->user_disconnected) {
        schedule_next_recovery_scan(c, now_ms);
        return;
    }

    /* Guard against repeatedly scanning while associated: never auto-retry a
     * failed scan on an active connection; preserve link state and prompt fast
     * status verification instead. */
    if (c->conn_valid) {
        c->startup_scan_pending = 0;
        c->manual_scan_retry_armed = 0;
        clear_scan_retry(c);
        bump_fast_status(c, 2);
        if (wifi_status_is_scan_assoc_unsupported(msg)) {
            str_copy(c->scan_note, (int)sizeof(c->scan_note),
                     "scan unavailable while connected");
        } else {
            str_copy(c->scan_note, (int)sizeof(c->scan_note), "scan failed");
        }
        format_connected_status_text(c, c->scan_note);
        return;
    }

    if (c->startup_scan_pending &&
        c->startup_scan_retries < WIFI_STARTUP_SCAN_MAX_RETRIES) {
        unsigned int delay = (c->startup_scan_retries == 0)
                                 ? WIFI_SCAN_RETRY_1_MS
                                 : WIFI_SCAN_RETRY_2_MS;
        ++c->startup_scan_retries;
        arm_scan_retry(c, now_ms, delay);
        {
            int pos = 0;
            c->status_text[0] = '\0';
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, msg);
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "; retrying scan...");
        }
        return;
    }

    c->startup_scan_pending = 0;

    if (c->manual_scan_retry_armed &&
        !wifi_status_is_scan_assoc_unsupported(msg) &&
        (is_bridge_err || str_eq(msg, "scan timeout") ||
         str_eq(msg, "escan ioctl failed") || str_eq(msg, "scan failed") ||
         str_eq(msg, "scan aborted") || str_eq(msg, "busy: join in progress"))) {
        c->manual_scan_retry_armed = 0;
        arm_scan_retry(c, now_ms, WIFI_SCAN_RETRY_1_MS);
        {
            int pos = 0;
            c->status_text[0] = '\0';
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, msg);
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, "; retrying in 5s...");
        }
        return;
    }

    c->manual_scan_retry_armed = 0;
    {
        int pos = 0;
        c->status_text[0] = '\0';
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, msg);
        str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ". Click Refresh to retry.");
    }
}

/* -------------------------------------------------------------------------- */
/* Public controller API                                                      */
/* -------------------------------------------------------------------------- */

void wifi_ctrl_init(WifiController *c, int bridge_ok,
                    const char *offline_reason, unsigned int now_ms,
                    WifiAction *act) {
    clear_action(act);
    if (!c) return;
    zero_bytes(c, (unsigned int)sizeof(*c));
    c->queued_row = -1;
    c->last_status_ms = now_ms;
    c->tray_mode = WIFI_TRAY_UNKNOWN;
    c->tray_bars = WIFI_LEVEL_UNKNOWN;

    if (bridge_ok) {
        c->bridge_ready = 1;
        c->status_timer_armed = 1;
        c->startup_scan_pending = 1;
        c->phase = WIFI_PHASE_DISCONNECTED;
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Checking built-in Wi-Fi status...");
        set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_STATUS, 0, 0, 1,
                   WIFI_SEC_UNSUPPORTED, "");
    } else {
        c->bridge_ready = 0;
        c->phase = WIFI_PHASE_OFFLINE;
        set_tray(c, WIFI_TRAY_OFFLINE, WIFI_LEVEL_UNKNOWN, 0);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 (offline_reason && offline_reason[0])
                     ? offline_reason
                     : "Built-in Wi-Fi needs AuroraCSM G9WB radio support.");
    }
}

void wifi_ctrl_on_send_result(WifiController *c, const WifiAction *act,
                              int sent_ok, unsigned int now_ms) {
    if (!c || !act) return;

    if (act->op == WIFI_OP_STATUS) {
        c->last_status_ms = now_ms;
    }

    if (!sent_ok) {
        if (act->op == WIFI_OP_SCAN) {
            if (act->is_auto && c->recov_mode != WIFI_RECOV_NONE) {
                ++c->recov_attempt;
                c->recov_wait_pending = 0;
            }
            handle_scan_error_reply(c, "Failed to start Wi-Fi scan", 1, now_ms);
        } else if (act->op == WIFI_OP_JOIN) {
            if (act->is_auto && c->recov_mode == WIFI_RECOV_OPEN_AUTO &&
                !c->user_disconnected) {
                schedule_next_recovery_scan(c, now_ms);
            } else {
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                         "Failed to send join request to Wi-Fi bridge.");
            }
        } else if (act->op == WIFI_OP_DISCONNECT) {
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     "Failed to send disconnect request.");
        } else if (act->op == WIFI_OP_STATUS) {
            ++c->consecutive_bridge_errs;
            set_tray(c, WIFI_TRAY_UNKNOWN, WIFI_LEVEL_UNKNOWN, 0);
            if (c->startup_scan_pending && c->consecutive_bridge_errs >= 3) {
                c->startup_scan_pending = 0;
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                         "Wi-Fi bridge busy; click Refresh to scan.");
            }
        }
        return;
    }

    c->active_op = act->op;
    c->active_is_auto = act->is_auto;
    if (act->op == WIFI_OP_JOIN) {
        clear_connected(c);
        c->active_join_sec = act->sec;
        str_copy(c->active_join_ssid, WIFI_MAX_SSID_BUF, act->ssid);
        c->phase = act->is_auto ? WIFI_PHASE_RECOVERING : WIFI_PHASE_CONNECTING;
        set_tray(c, act->is_auto ? WIFI_TRAY_RECONNECTING : WIFI_TRAY_CONNECTING,
                 WIFI_LEVEL_OFF, 0);
        bump_fast_status(c, 20);
        if (!act->is_auto) {
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     act->sec == WIFI_SEC_OPEN
                         ? "Sending open network join request..."
                         : "Sending WPA2 join request...");
        }
    } else if (act->op == WIFI_OP_DISCONNECT) {
        c->active_join_sec = WIFI_SEC_UNSUPPORTED;
        c->active_join_ssid[0] = '\0';
        bump_fast_status(c, 6);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Disconnecting from Wi-Fi...");
    } else if (act->op == WIFI_OP_SCAN && act->is_auto &&
               c->recov_mode != WIFI_RECOV_NONE) {
        ++c->recov_attempt;
        c->recov_wait_pending = 0;
    }
}

void wifi_ctrl_on_reply(WifiController *c, int poll_res,
                        const char *gen_buf, const char *status_buf,
                        const char *nets_buf, unsigned int now_ms,
                        WifiAction *act) {
    int finished_op;
    int finished_auto;
    int finished_join_sec;
    char finished_join_ssid[WIFI_MAX_SSID_BUF];

    clear_action(act);
    if (!c || c->active_op == WIFI_OP_NONE) return;

    c->list_updated = 0;
    c->clear_pass_requested = 0;

    finished_op = c->active_op;
    finished_auto = c->active_is_auto;
    finished_join_sec = c->active_join_sec;
    str_copy(finished_join_ssid, WIFI_MAX_SSID_BUF, c->active_join_ssid);

    c->active_op = WIFI_OP_NONE;
    c->active_is_auto = 0;
    c->active_join_sec = WIFI_SEC_UNSUPPORTED;
    c->active_join_ssid[0] = '\0';

    if (poll_res < 0) {
        const char *err_desc = (poll_res == WIFI_POLL_ERR_TIMEOUT)
                                   ? "timed out"
                                   : "bridge error";
        ++c->consecutive_bridge_errs;
        set_tray(c, WIFI_TRAY_UNKNOWN, WIFI_LEVEL_UNKNOWN, 0);

        if (c->queued_op == WIFI_OP_JOIN) {
            c->clear_pass_requested = 1;
        }
        if (c->queued_op != WIFI_OP_DISCONNECT) {
            clear_queued(c);
        }

        if (finished_op == WIFI_OP_SCAN) {
            handle_scan_error_reply(
                c,
                poll_res == WIFI_POLL_ERR_TIMEOUT
                    ? "Wi-Fi scan timed out"
                    : "Wi-Fi scan bridge error",
                1, now_ms);
        } else if (finished_op == WIFI_OP_JOIN) {
            bump_fast_status(c, 6);
            if (finished_auto && c->recov_mode == WIFI_RECOV_OPEN_AUTO &&
                !c->user_disconnected) {
                schedule_next_recovery_scan(c, now_ms);
            } else {
                int pos = 0;
                c->status_text[0] = '\0';
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                           "Join request ");
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, err_desc);
                str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, ".");
            }
        } else if (finished_op == WIFI_OP_DISCONNECT) {
            int pos = 0;
            bump_fast_status(c, 6);
            c->status_text[0] = '\0';
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                       "Disconnect ");
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, err_desc);
            str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                       ". Click Disconnect to retry.");
        } else {
            c->last_status_ms = now_ms;
            if (c->consecutive_bridge_errs <= WIFI_BRIDGE_REOPEN_THRESHOLD) {
                bump_fast_status(c, 3);
            }
            if (c->startup_scan_pending &&
                c->consecutive_bridge_errs >= WIFI_BRIDGE_REOPEN_THRESHOLD) {
                c->startup_scan_pending = 0;
            }
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     poll_res == WIFI_POLL_ERR_TIMEOUT
                         ? "Status poll timed out; retrying..."
                         : "Status poll bridge error; retrying...");
        }

        if (c->queued_op != WIFI_OP_NONE) {
            dispatch_queued(c, now_ms, act);
        }
        return;
    }

    c->consecutive_bridge_errs = 0;

    if (poll_res == WIFI_POLL_LIST) {
        handle_scan_list_reply(c, gen_buf, status_buf, nets_buf,
                               finished_auto, now_ms, act);
        if (act->kind == WIFI_ACT_NONE && c->queued_op != WIFI_OP_NONE) {
            dispatch_queued(c, now_ms, act);
        }
        return;
    }

    if (poll_res == WIFI_POLL_STATUS) {
        WifiParsedStatus st;
        wifi_parse_status(status_buf, &st);

        if (finished_op == WIFI_OP_SCAN) {
            handle_scan_error_reply(c, st.clean, 0, now_ms);
        } else if (finished_op == WIFI_OP_DISCONNECT) {
            clear_connected(c);
            clear_recovery(c);
            clear_scan_retry(c);
            c->user_disconnected = 1;
            c->user_joined_open = 0;
            c->user_joined_open_ssid[0] = '\0';
            c->phase = WIFI_PHASE_DISCONNECTED;
            set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
            bump_fast_status(c, 6);
            if (st.clean[0] && !str_eq(st.clean, "disconnected")) {
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
            } else {
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF, "Disconnected.");
            }
        } else if (finished_op == WIFI_OP_JOIN) {
            bump_fast_status(c, 20);
            if (c->user_disconnected) {
                clear_connected(c);
                clear_recovery(c);
                set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
            } else if (c->queued_op == WIFI_OP_JOIN) {
                /* Let dispatch_queued run below. */
            } else if (st.kind == WIFI_ST_CONNECTED) {
                apply_connected_state(c, &st, !finished_auto,
                                      finished_join_sec, finished_join_ssid);
            } else if (st.kind == WIFI_ST_STALE_GEN) {
                clear_connected(c);
                set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                if (finished_auto && c->recov_mode == WIFI_RECOV_OPEN_AUTO) {
                    schedule_next_recovery_scan(c, now_ms);
                } else {
                    c->phase = WIFI_PHASE_DISCONNECTED;
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                             "Network list out of date; refreshing scan...");
                    if (c->queued_op == WIFI_OP_NONE) {
                        c->queued_op = WIFI_OP_SCAN;
                        c->queued_is_auto = 1;
                    }
                }
            } else if (finished_auto && c->recov_mode == WIFI_RECOV_OPEN_AUTO) {
                clear_connected(c);
                if (st.kind == WIFI_ST_AUTH_FAIL ||
                    st.kind == WIFI_ST_DISCONNECTED_SECURITY ||
                    st.kind == WIFI_ST_RADIO_OFFLINE) {
                    clear_recovery(c);
                    c->user_joined_open = 0;
                    c->user_joined_open_ssid[0] = '\0';
                    c->phase = WIFI_PHASE_LINK_LOST;
                    set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                             st.clean[0] ? st.clean : "Reconnect refused.");
                } else {
                    schedule_next_recovery_scan(c, now_ms);
                }
            } else {
                clear_connected(c);
                clear_recovery(c);
                c->user_joined_open = 0;
                c->user_joined_open_ssid[0] = '\0';
                c->phase = WIFI_PHASE_DISCONNECTED;
                set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                if (st.clean[0]) {
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
                } else {
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                             "Join request accepted; checking connection status...");
                }
            }
        } else if (finished_op == WIFI_OP_STATUS) {
            c->last_status_ms = now_ms;

            if (c->queued_op == WIFI_OP_DISCONNECT || c->user_disconnected) {
                if (st.kind == WIFI_ST_CONNECTED && !c->queued_op) {
                    c->user_disconnected = 0;
                    apply_connected_state(c, &st, 0, WIFI_SEC_UNSUPPORTED, "");
                } else {
                    clear_connected(c);
                    c->phase = WIFI_PHASE_DISCONNECTED;
                    set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                    if (!c->queued_op) {
                        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                                 st.clean[0] && !str_eq(st.clean, "disconnected")
                                     ? st.clean
                                     : "Disconnected.");
                    }
                }
            } else if (c->queued_op == WIFI_OP_JOIN) {
                /* Let dispatch_queued run below. */
            } else if (st.kind == WIFI_ST_CONNECTED) {
                apply_connected_state(c, &st, 0, WIFI_SEC_UNSUPPORTED, "");
            } else if (st.kind == WIFI_ST_JOINING) {
                c->phase = WIFI_PHASE_CONNECTING;
                set_tray(c, WIFI_TRAY_CONNECTING, WIFI_LEVEL_OFF, 0);
                bump_fast_status(c, 6);
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
            } else if (st.kind == WIFI_ST_SCANNING) {
                if (!c->conn_valid && c->recov_mode == WIFI_RECOV_NONE) {
                    set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF, "Scanning...");
                }
            } else if (st.kind == WIFI_ST_DISCONNECTED_TEMP) {
                if (c->conn_valid) {
                    begin_temp_disconnect_recovery(c, st.clean, now_ms);
                } else if (c->recov_mode == WIFI_RECOV_NONE) {
                    c->phase = (c->recov_target_ssid[0] ? WIFI_PHASE_LINK_LOST
                                                        : WIFI_PHASE_DISCONNECTED);
                    set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                    if (!c->recov_target_visible && !c->recov_exhausted) {
                        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
                    }
                }
            } else if (st.kind == WIFI_ST_DISCONNECTED_SECURITY ||
                       st.kind == WIFI_ST_AUTH_FAIL) {
                int was_conn = c->conn_valid;
                char lost_ssid[WIFI_MAX_SSID_BUF];
                str_copy(lost_ssid, WIFI_MAX_SSID_BUF, c->conn_ssid);
                clear_connected(c);
                clear_recovery(c);
                c->user_joined_open = 0;
                c->user_joined_open_ssid[0] = '\0';
                c->phase = WIFI_PHASE_LINK_LOST;
                c->recov_security_blocked = 1;
                set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                if (was_conn && lost_ssid[0]) {
                    int pos = 0;
                    c->status_text[0] = '\0';
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                               "Disconnected from ");
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, lost_ssid);
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos, " (");
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                               short_drop_reason(st.clean));
                    str_append(c->status_text, WIFI_MAX_STATUS_BUF, &pos,
                               ") - manual rejoin required.");
                } else if (st.clean[0]) {
                    str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
                }
            } else if (st.kind == WIFI_ST_RADIO_OFFLINE) {
                clear_connected(c);
                clear_recovery(c);
                clear_scan_retry(c);
                c->phase = WIFI_PHASE_OFFLINE;
                set_tray(c, WIFI_TRAY_OFFLINE, WIFI_LEVEL_UNKNOWN, 0);
                str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
            } else {
                clear_connected(c);
                if (c->recov_mode == WIFI_RECOV_NONE) {
                    c->phase = WIFI_PHASE_DISCONNECTED;
                    set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
                    if (st.clean[0]) {
                        str_copy(c->status_text, WIFI_MAX_STATUS_BUF, st.clean);
                    }
                }
            }

            if (c->startup_scan_pending && c->queued_op == WIFI_OP_NONE &&
                st.kind != WIFI_ST_RADIO_OFFLINE) {
                c->queued_op = WIFI_OP_SCAN;
                c->queued_is_auto = 1;
            }
        }

        if (c->queued_op != WIFI_OP_NONE) {
            dispatch_queued(c, now_ms, act);
        }
    }
}

void wifi_ctrl_on_tick(WifiController *c, unsigned int now_ms,
                       int modal_busy, int pass_nonempty, WifiAction *act) {
    unsigned int status_interval;

    clear_action(act);
    if (!c || !c->bridge_ready || modal_busy) return;
    if (c->active_op != WIFI_OP_NONE || c->queued_op != WIFI_OP_NONE) return;

    if (c->recov_mode != WIFI_RECOV_NONE && c->recov_wait_pending &&
        !c->user_disconnected && !pass_nonempty) {
        if ((unsigned int)(now_ms - c->recov_wait_start_ms) >= c->recov_wait_delay_ms) {
            set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_SCAN, 0, 0, 1,
                       WIFI_SEC_UNSUPPORTED, "");
            return;
        }
    }

    if (c->scan_retry_pending && !pass_nonempty) {
        if ((unsigned int)(now_ms - c->scan_retry_start_ms) >= c->scan_retry_delay_ms) {
            clear_scan_retry(c);
            set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_SCAN, 0, 0, 1,
                       WIFI_SEC_UNSUPPORTED, "");
            return;
        }
    }

    if (!c->status_timer_armed) return;
    status_interval = (c->fast_status_ticks > 0)
                          ? WIFI_STATUS_FAST_MS
                          : WIFI_STATUS_IDLE_MS;
    if ((unsigned int)(now_ms - c->last_status_ms) >= status_interval) {
        if (c->fast_status_ticks > 0) {
            --c->fast_status_ticks;
        }
        if (c->consecutive_bridge_errs >= WIFI_BRIDGE_REOPEN_THRESHOLD) {
            set_action(act, WIFI_ACT_REOPEN_AND_STATUS, WIFI_OP_STATUS, 0, 0, 1,
                       WIFI_SEC_UNSUPPORTED, "");
        } else {
            set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_STATUS, 0, 0, 1,
                       WIFI_SEC_UNSUPPORTED, "");
        }
    }
}

void wifi_ctrl_on_reopen_result(WifiController *c, int reopen_ok,
                                const char *offline_reason, unsigned int now_ms,
                                WifiAction *act) {
    clear_action(act);
    if (!c) return;
    c->last_status_ms = now_ms;
    if (!reopen_ok) {
        c->bridge_ready = 0;
        c->status_timer_armed = 0;
        clear_connected(c);
        clear_recovery(c);
        clear_scan_retry(c);
        c->phase = WIFI_PHASE_OFFLINE;
        set_tray(c, WIFI_TRAY_OFFLINE, WIFI_LEVEL_UNKNOWN, 0);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 (offline_reason && offline_reason[0])
                     ? offline_reason
                     : "Built-in Wi-Fi unavailable. Click Refresh to retry.");
        return;
    }
    set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_STATUS, 0, 0, 1,
               WIFI_SEC_UNSUPPORTED, "");
}

void wifi_ctrl_user_refresh(WifiController *c, int bridge_reopen_ok,
                            const char *offline_reason, unsigned int now_ms,
                            WifiAction *act) {
    clear_action(act);
    if (!c) return;

    c->clear_pass_requested = 1;
    clear_scan_retry(c);

    if (c->recov_mode != WIFI_RECOV_NONE) {
        c->recov_mode = WIFI_RECOV_NONE;
        c->recov_wait_pending = 0;
        c->phase = c->conn_valid ? WIFI_PHASE_CONNECTED : WIFI_PHASE_LINK_LOST;
        if (!c->conn_valid) {
            set_tray(c, WIFI_TRAY_OFF, WIFI_LEVEL_OFF, 0);
        }
    }

    if (!c->bridge_ready) {
        if (bridge_reopen_ok) {
            c->bridge_ready = 1;
            c->consecutive_bridge_errs = 0;
            c->status_timer_armed = 1;
            c->last_status_ms = now_ms;
            c->phase = WIFI_PHASE_DISCONNECTED;
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     "Wi-Fi bridge connected. Scanning...");
        } else {
            c->phase = WIFI_PHASE_OFFLINE;
            set_tray(c, WIFI_TRAY_OFFLINE, WIFI_LEVEL_UNKNOWN, 0);
            str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                     (offline_reason && offline_reason[0])
                         ? offline_reason
                         : "Built-in Wi-Fi needs AuroraCSM G9WB radio support.");
            return;
        }
    }

    c->manual_scan_retry_armed = 1;
    c->startup_scan_pending = 0;

    if (c->active_op == WIFI_OP_STATUS) {
        c->queued_op = WIFI_OP_SCAN;
        c->queued_is_auto = 0;
    } else if (c->active_op == WIFI_OP_NONE) {
        set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_SCAN, 0, 0, 0,
                   WIFI_SEC_UNSUPPORTED, "");
    }
}

void wifi_ctrl_user_disconnect(WifiController *c, unsigned int now_ms,
                               WifiAction *act) {
    clear_action(act);
    if (!c) return;

    c->clear_pass_requested = 1;
    c->user_disconnected = 1;
    c->user_joined_open = 0;
    c->user_joined_open_ssid[0] = '\0';
    clear_recovery(c);
    clear_scan_retry(c);
    c->manual_scan_retry_armed = 0;

    if (!c->bridge_ready) return;

    if (c->active_op == WIFI_OP_NONE) {
        set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_DISCONNECT, 0, 0, 0,
                   WIFI_SEC_UNSUPPORTED, "");
    } else if (c->active_op != WIFI_OP_DISCONNECT) {
        clear_queued(c);
        c->queued_op = WIFI_OP_DISCONNECT;
        c->queued_is_auto = 0;
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Waiting to disconnect...");
    }
    (void)now_ms;
}

int wifi_ctrl_user_join_wpa2(WifiController *c, int row_idx, int gen,
                             const char *ssid, unsigned int now_ms,
                             WifiAction *act) {
    clear_action(act);
    if (!c || !c->bridge_ready) return 0;
    if (c->active_op != WIFI_OP_NONE && c->active_op != WIFI_OP_STATUS) return 0;
    if (c->queued_op != WIFI_OP_NONE) return 0;
    if (gen <= 0 || gen != c->scan_gen ||
        !wifi_ctrl_row_matches(c, row_idx, WIFI_SEC_WPA2, ssid)) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Network list changed; please re-select and try again.");
        return 0;
    }

    c->user_disconnected = 0;
    c->user_joined_open = 0;
    c->user_joined_open_ssid[0] = '\0';
    clear_recovery(c);
    clear_scan_retry(c);
    clear_connected(c);

    if (c->active_op == WIFI_OP_STATUS) {
        c->queued_op = WIFI_OP_JOIN;
        c->queued_is_auto = 0;
        c->queued_row = row_idx;
        c->queued_gen = gen;
        c->queued_sec = WIFI_SEC_WPA2;
        str_copy(c->queued_ssid, WIFI_MAX_SSID_BUF, ssid);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Waiting for status update before joining...");
        return 1;
    }

    set_action(act, WIFI_ACT_SEND_WPA2_JOIN, WIFI_OP_JOIN, row_idx, gen, 0,
               WIFI_SEC_WPA2, ssid);
    (void)now_ms;
    return 1;
}

int wifi_ctrl_user_join_open(WifiController *c, int row_idx, int gen,
                             const char *ssid, unsigned int now_ms,
                             WifiAction *act) {
    clear_action(act);
    if (!c || !c->bridge_ready) return 0;
    if (c->active_op != WIFI_OP_NONE && c->active_op != WIFI_OP_STATUS) return 0;
    if (c->queued_op != WIFI_OP_NONE) return 0;
    if (gen <= 0 || gen != c->scan_gen ||
        !wifi_ctrl_row_matches(c, row_idx, WIFI_SEC_OPEN, ssid)) {
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Network list changed; please re-select and try again.");
        return 0;
    }

    c->clear_pass_requested = 1;
    c->user_disconnected = 0;
    c->user_joined_open = 0;
    c->user_joined_open_ssid[0] = '\0';
    clear_recovery(c);
    clear_scan_retry(c);
    clear_connected(c);

    if (c->active_op == WIFI_OP_STATUS) {
        c->queued_op = WIFI_OP_JOIN;
        c->queued_is_auto = 0;
        c->queued_row = row_idx;
        c->queued_gen = gen;
        c->queued_sec = WIFI_SEC_OPEN;
        str_copy(c->queued_ssid, WIFI_MAX_SSID_BUF, ssid);
        str_copy(c->status_text, WIFI_MAX_STATUS_BUF,
                 "Waiting for status update before joining open network...");
        return 1;
    }

    set_action(act, WIFI_ACT_SEND_OP, WIFI_OP_JOIN, row_idx, gen, 0,
               WIFI_SEC_OPEN, ssid);
    (void)now_ms;
    return 1;
}

void wifi_ctrl_on_hide(WifiController *c) {
    if (!c) return;
    if (c->queued_op == WIFI_OP_JOIN && !c->queued_is_auto) {
        clear_queued(c);
    }
    c->clear_pass_requested = 1;
}

/* -------------------------------------------------------------------------- */
/* UI query helpers                                                           */
/* -------------------------------------------------------------------------- */

int wifi_ctrl_row_matches(const WifiController *c, int row_index,
                          int expected_sec, const char *expected_ssid) {
    int i;
    if (!c || !expected_ssid) return 0;
    for (i = 0; i < c->net_count; ++i) {
        if (c->nets[i].row_index == row_index) {
            return (c->nets[i].sec == expected_sec &&
                    str_eq(c->nets[i].ssid, expected_ssid));
        }
    }
    return 0;
}

int wifi_ctrl_recommend_selection(const WifiController *c, int had_old,
                                  int old_sel, int old_sec,
                                  const char *old_ssid, int user_touched_sel) {
    int i;
    if (!c || c->net_count <= 0) return -1;

    if (had_old && old_ssid && old_ssid[0]) {
        if (old_sel >= 0 && old_sel < c->net_count &&
            c->nets[old_sel].sec == old_sec &&
            str_eq(c->nets[old_sel].ssid, old_ssid)) {
            return old_sel;
        }
        for (i = 0; i < c->net_count; ++i) {
            if (c->nets[i].sec == old_sec && str_eq(c->nets[i].ssid, old_ssid)) {
                return i;
            }
        }
    }

    if (!user_touched_sel && c->recov_target_ssid[0] &&
        wifi_is_supported_sec(c->recov_target_sec)) {
        int idx = find_exact_network(c, c->recov_target_sec, c->recov_target_ssid);
        if (idx >= 0) return idx;
    }

    return -1;
}

int wifi_ctrl_is_user_busy(const WifiController *c) {
    if (!c) return 0;
    return (c->active_op == WIFI_OP_SCAN ||
            c->active_op == WIFI_OP_JOIN ||
            c->active_op == WIFI_OP_DISCONNECT ||
            c->queued_op != WIFI_OP_NONE);
}

int wifi_ctrl_can_disconnect(const WifiController *c) {
    if (!c || !c->bridge_ready) return 0;
    if (c->active_op == WIFI_OP_DISCONNECT || c->queued_op == WIFI_OP_DISCONNECT) {
        return 0;
    }
    if (c->active_op == WIFI_OP_JOIN && !c->active_is_auto) {
        return 0;
    }
    return 1;
}

void wifi_ctrl_format_list_header(const WifiController *c, char *buf, int cap) {
    int pos = 0;
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if (!c) {
        str_copy(buf, cap, "Available Networks:");
        return;
    }
    if (c->active_op == WIFI_OP_SCAN || c->queued_op == WIFI_OP_SCAN) {
        str_copy(buf, cap, "Available Networks (Scanning...):");
    } else if (c->scan_gen > 0) {
        str_append(buf, cap, &pos, "Available Networks (Scan #");
        str_append_int(buf, cap, &pos, c->scan_gen);
        str_append(buf, cap, &pos, ", ");
        str_append_int(buf, cap, &pos, c->net_count);
        str_append(buf, cap, &pos, " found):");
    } else {
        str_copy(buf, cap, "Available Networks:");
    }
}

void wifi_ctrl_format_hint(const WifiController *c, int sel, int pass_len,
                           char *buf, int cap) {
    int pos = 0;
    char short_ssid[68];
    char rssi_buf[24];
    const WifiNetEntry *e;

    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if (!c) return;

    if (!c->bridge_ready) {
        str_copy(buf, cap, "Wi-Fi unavailable. Click Refresh to retry.");
        return;
    }
    if (c->active_op == WIFI_OP_JOIN || c->queued_op == WIFI_OP_JOIN) {
        str_copy(buf, cap,
                 (c->active_is_auto || c->queued_is_auto)
                     ? "Reconnecting to previous network... Click Disconnect to cancel."
                     : "Submitting Wi-Fi join request...");
        return;
    }
    if (c->active_op == WIFI_OP_DISCONNECT || c->queued_op == WIFI_OP_DISCONNECT) {
        str_copy(buf, cap, "Sending disconnect request...");
        return;
    }
    if (c->recov_mode != WIFI_RECOV_NONE) {
        str_copy(buf, cap,
                 c->recov_mode == WIFI_RECOV_OPEN_AUTO
                     ? "Recovering connection... Click Disconnect to cancel or Refresh to scan."
                     : "Re-scanning for dropped network... Click Disconnect to cancel.");
        return;
    }
    if (c->scan_gen <= 0 || c->net_count == 0) {
        if (c->active_op == WIFI_OP_SCAN || c->queued_op == WIFI_OP_SCAN) {
            str_copy(buf, cap, "Scanning nearby Wi-Fi networks...");
        } else if (c->net_count == 0) {
            str_copy(buf, cap, "No Wi-Fi networks listed. Click Refresh to scan.");
        } else {
            str_copy(buf, cap, "Invalid scan generation. Click Refresh to re-scan.");
        }
        return;
    }
    if (sel < 0 || sel >= c->net_count) {
        str_copy(buf, cap, "Select a WPA2 or OPEN network from the list above.");
        return;
    }

    e = &c->nets[sel];
    str_copy(short_ssid, (int)sizeof(short_ssid), e->ssid);
    wifi_format_rssi(e, rssi_buf, (int)sizeof(rssi_buf));

    if (c->conn_valid && e->sec == c->conn_sec && str_eq(e->ssid, c->conn_ssid)) {
        str_append(buf, cap, &pos, "Connected to ");
        str_append(buf, cap, &pos, short_ssid);
        str_append(buf, cap, &pos, " (");
        str_append(buf, cap, &pos, sec_label(e->sec));
        str_append(buf, cap, &pos, ", ");
        str_append(buf, cap, &pos, rssi_buf);
        str_append(buf, cap, &pos, "). Use Disconnect to leave.");
        return;
    }

    if (c->recov_target_visible && e->sec == c->recov_target_sec &&
        str_eq(e->ssid, c->recov_target_ssid)) {
        str_append(buf, cap, &pos, short_ssid);
        if (e->sec == WIFI_SEC_WPA2) {
            str_append(buf, cap, &pos,
                       " is back in range - enter passphrase to rejoin (not saved).");
        } else {
            str_append(buf, cap, &pos,
                       " is back in range - click Join Network to reconnect.");
        }
        return;
    }

    if (e->sec == WIFI_SEC_WPA2) {
        str_append(buf, cap, &pos, "Selected: ");
        str_append(buf, cap, &pos, short_ssid);
        str_append(buf, cap, &pos, " (WPA2, ");
        str_append(buf, cap, &pos, rssi_buf);
        str_append(buf, cap, &pos, ") - enter 8-63 printable ASCII passphrase.");
    } else if (e->sec == WIFI_SEC_OPEN) {
        str_append(buf, cap, &pos, "Selected: ");
        str_append(buf, cap, &pos, short_ssid);
        str_append(buf, cap, &pos, " (OPEN, ");
        str_append(buf, cap, &pos, rssi_buf);
        str_append(buf, cap, &pos, ") - unencrypted; confirmation required.");
    } else if (e->sec == WIFI_SEC_WPA3) {
        str_append(buf, cap, &pos, short_ssid);
        str_append(buf, cap, &pos,
                   ": WPA3 is not supported. Only WPA2 and OPEN networks can join.");
    } else if (e->sec == WIFI_SEC_OTHER) {
        str_append(buf, cap, &pos, short_ssid);
        str_append(buf, cap, &pos,
                   ": Security mode OTHER is not supported. Only WPA2 and OPEN can join.");
    } else {
        str_copy(buf, cap, "Selected entry is unsupported and cannot be joined.");
    }
    (void)pass_len;
}

const char *wifi_ctrl_tray_tip(const WifiController *c) {
    if (!c) return (const char *)0;
    switch (c->tray_mode) {
    case WIFI_TRAY_CONNECTING:
        return "Wi-Fi - Connecting...";
    case WIFI_TRAY_RECONNECTING:
        return "Wi-Fi - Reconnecting...";
    case WIFI_TRAY_OFFLINE:
        return "Wi-Fi - Unavailable";
    default:
        return (const char *)0;
    }
}

int wifi_ctrl_tray_level(const WifiController *c) {
    if (!c) return WIFI_LEVEL_UNKNOWN;
    switch (c->tray_mode) {
    case WIFI_TRAY_BARS:
        return c->tray_bars;
    case WIFI_TRAY_OFF:
    case WIFI_TRAY_CONNECTING:
    case WIFI_TRAY_RECONNECTING:
        return WIFI_LEVEL_OFF;
    default:
        return WIFI_LEVEL_UNKNOWN;
    }
}
