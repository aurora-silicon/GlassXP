/*
 * Supervised live-radio picker self-test for Windows 2000 SP4 and
 * Windows XP SP3 physical J516c lab sessions (GXPWIFI.EXE /radiotest).
 *
 * Freestanding C99 module compiled into both GXPWIFI.EXE and e2e_host_test.
 * Drives the real picker window, tray icon, bridge, status, and scan via
 * RadioTestHooks without ever issuing OP_JOIN or OP_DISCONNECT, reading
 * profiles/files, modifying credentials, or logging SSIDs/secrets/addresses.
 */
#include "bridge.h"
#include "radiotest.h"

#define RADIO_SHELL_WAIT_MS     5000u
#define RADIO_SYNC_WAIT_MS      1500u
#define RADIO_ACTIVATE_WAIT_MS  1500u
#define RADIO_QUIT_WAIT_MS      2000u
#define RADIO_STATUS_WAIT_MS   15000u
#define RADIO_SCAN_WAIT_MS     40000u
#define RADIO_SETTLE_WAIT_MS     250u
#define RADIO_INIT_SCAN_RETRIES    5

static void zero_mem(void *ptr, unsigned int len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int token_eq_ci(const char *start, const char *end, const char *lit) {
    const char *p = start;
    while (p < end && *lit) {
        if (ascii_lower(*p) != ascii_lower(*lit)) return 0;
        ++p;
        ++lit;
    }
    return (p == end && *lit == '\0') ? 1 : 0;
}

static int str_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return (*a == *b) ? 1 : 0;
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

static void append_str(char *dst, int cap, int *pos, const char *src) {
    if (!dst || !pos || !src || cap <= 0) return;
    while (*src && *pos < cap - 1) {
        dst[(*pos)++] = *src++;
    }
    dst[*pos] = '\0';
}

static void append_int(char *dst, int cap, int *pos, int val) {
    char tmp[16];
    int n = 0;
    unsigned int mag;
    if (!dst || !pos || cap <= 0) return;
    if (val < 0) {
        if (*pos < cap - 1) dst[(*pos)++] = '-';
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
    while (n > 0 && *pos < cap - 1) {
        dst[(*pos)++] = tmp[--n];
    }
    dst[*pos] = '\0';
}

static void format_connected_tip(char *buf, int cap, int bars, int dbm) {
    int pos = 0;
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    append_str(buf, cap, &pos, "Wi-Fi - Connected (");
    append_int(buf, cap, &pos, bars);
    append_str(buf, cap, &pos, "/4 bars, ");
    append_int(buf, cap, &pos, dbm);
    append_str(buf, cap, &pos, " dBm)");
}

int radiotest_parse_cmdline(const char *cmdline) {
    const char *p = cmdline;
    int saw_tray = 0;
    int saw_traytest = 0;
    int saw_radiotest = 0;
    int extra_tokens = 0;

    if (!p) return GXP_CMD_NORMAL;

    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '"') {
        ++p;
        while (*p && *p != '"') ++p;
        if (*p == '"') ++p;
    } else {
        while (*p && *p != ' ' && *p != '\t') ++p;
    }

    while (*p) {
        const char *start;
        const char *end;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        start = p;
        if (*p == '"') {
            ++start;
            ++p;
            while (*p && *p != '"') ++p;
            end = p;
            if (*p == '"') ++p;
        } else {
            while (*p && *p != ' ' && *p != '\t') ++p;
            end = p;
        }

        if (end > start && (*start == '/' || *start == '-')) {
            if (token_eq_ci(start + 1, end, "radiotest")) {
                ++saw_radiotest;
                continue;
            }
            if (token_eq_ci(start + 1, end, "traytest")) {
                ++saw_traytest;
                continue;
            }
            if (token_eq_ci(start + 1, end, "tray")) {
                ++saw_tray;
                continue;
            }
        }
        ++extra_tokens;
    }

    if (saw_radiotest > 0) {
        if (saw_radiotest != 1 || saw_traytest != 0 || saw_tray != 0 || extra_tokens != 0) {
            return GXP_CMD_INVALID;
        }
        return GXP_CMD_RADIOTEST;
    }
    if (saw_traytest > 0) {
        if (saw_traytest != 1 || saw_tray != 0 || extra_tokens != 0) {
            return GXP_CMD_INVALID;
        }
        return GXP_CMD_TRAYTEST;
    }
    return saw_tray > 0 ? GXP_CMD_TRAY : GXP_CMD_NORMAL;
}

static void pump_brief(const RadioTestHooks *hooks, unsigned int ms, int *saw_quit) {
    unsigned int start = hooks->now_ms();
    hooks->pump_once(saw_quit);
    while ((unsigned int)(hooks->now_ms() - start) < ms) {
        hooks->sleep_ms(10u);
        hooks->pump_once(saw_quit);
    }
}

static int wait_for_explorer(const RadioTestHooks *hooks) {
    unsigned int start = hooks->now_ms();
    int rc;

    for (;;) {
        rc = hooks->check_explorer();
        if (rc == GXP_RADIOTEST_OK) return GXP_RADIOTEST_OK;
        if ((unsigned int)(hooks->now_ms() - start) >= RADIO_SHELL_WAIT_MS) break;
        hooks->sleep_ms(100u);
    }
    return rc;
}

static int wait_op_complete(const RadioTestHooks *hooks, unsigned int timeout_ms, int *saw_quit) {
    unsigned int start = hooks->now_ms();
    while (hooks->active_op() != WIFI_OP_NONE &&
           (unsigned int)(hooks->now_ms() - start) < timeout_ms) {
        hooks->pump_once(saw_quit);
        if (hooks->active_op() == WIFI_OP_NONE) return 1;
        hooks->sleep_ms(10u);
    }
    hooks->pump_once(saw_quit);
    return (hooks->active_op() == WIFI_OP_NONE) ? 1 : 0;
}

static int map_bridge_open_error(int err) {
    switch (err) {
    case BRIDGE_ERR_NO_DRIVER:     return GXP_RADIOTEST_ERR_BRIDGE_NO_DRIVER;
    case BRIDGE_ERR_IN_USE:        return GXP_RADIOTEST_ERR_BRIDGE_IN_USE;
    case BRIDGE_ERR_ACCESS_DENIED: return GXP_RADIOTEST_ERR_BRIDGE_ACCESS_DENIED;
    case BRIDGE_ERR_UNAVAILABLE:   return GXP_RADIOTEST_ERR_BRIDGE_UNAVAILABLE;
    default:                       return GXP_RADIOTEST_ERR_BRIDGE_IO;
    }
}

static int is_authenticated_sec(int sec) {
    return (sec == WIFI_SEC_WPA2 || sec == WIFI_SEC_WPA3) ? 1 : 0;
}

static int verify_actual_tray_bars(const RadioTestHooks *hooks,
                                   const WifiController *c,
                                   int require_mod_increase,
                                   int mod_before,
                                   int *out_bars) {
    char expected_tip[64];
    char actual_tip[64];
    int bars;
    int m2;
    int tip_ok;

    if (!c || !c->conn_has_rssi) return 0;
    bars = wifi_calc_bars(c->conn_rssi_dbm);
    if (bars < 1 || bars > 4) return 0;
    if (hooks->wifi_bars_for_dbm(c->conn_rssi_dbm) != bars) return 0;
    if (c->tray_mode != WIFI_TRAY_BARS ||
        wifi_ctrl_tray_level(c) != bars ||
        c->tray_dbm != c->conn_rssi_dbm) {
        return 0;
    }
    if (!hooks->tray_is_present() ||
        !hooks->tray_has_icon(bars) ||
        !hooks->tray_icon_matches(bars)) {
        return 0;
    }
    if (hooks->tray_current_level() != bars ||
        hooks->tray_current_dbm() != c->conn_rssi_dbm) {
        return 0;
    }
    if (hooks->tray_add_count() != 1) return 0;
    if (require_mod_increase && hooks->tray_modify_count() <= mod_before) return 0;

    format_connected_tip(expected_tip, (int)sizeof(expected_tip), bars, c->conn_rssi_dbm);
    actual_tip[0] = '\0';
    hooks->tray_current_tip(actual_tip, (int)sizeof(actual_tip));
    tip_ok = str_eq(actual_tip, expected_tip);
    zero_mem(actual_tip, (unsigned int)sizeof(actual_tip));
    zero_mem(expected_tip, (unsigned int)sizeof(expected_tip));
    if (!tip_ok) return 0;

    m2 = hooks->tray_modify_count();
    if (!hooks->tray_available() ||
        hooks->tray_modify_count() != m2 + 1 ||
        hooks->tray_add_count() != 1) {
        return 0;
    }

    if (out_bars) *out_bars = bars;
    return 1;
}

static int find_exact_current_row(const WifiController *c, int sec, const char *ssid) {
    int i;
    if (!c || !ssid || !ssid[0]) return -1;
    for (i = 0; i < c->net_count; ++i) {
        if (c->nets[i].sec == sec && str_eq(c->nets[i].ssid, ssid)) {
            return i;
        }
    }
    return -1;
}

static int hooks_valid(const RadioTestHooks *h) {
    return (h && h->now_ms && h->sleep_ms && h->pump_once &&
            h->check_explorer && h->create_picker &&
            h->verify_controls_created && h->verify_controls_visible &&
            h->is_window_alive && h->is_window_visible &&
            h->is_window_iconic && h->verify_picker_geometry &&
            h->tray_start && h->tray_is_present && h->tray_has_icon &&
            h->tray_icon_matches && h->tray_current_level &&
            h->tray_current_dbm && h->tray_add_count && h->tray_modify_count &&
            h->tray_available && h->tray_last_delete_ok &&
            h->tray_current_tip && h->tray_stop &&
            h->tray_probe_after_delete && h->bridge_open &&
            h->bridge_last_error && h->bridge_close &&
            h->start_initial_status && h->start_status && h->start_scan &&
            h->active_op && h->last_poll_res && h->get_last_scan_status &&
            h->ctrl && h->wifi_bars_for_dbm && h->post_tray_activate &&
            h->icon_activated && h->reset_icon_activated &&
            h->repaint_picker && h->verify_pre_scan_ui && h->list_count &&
            h->select_list_row && h->verify_post_select_ui &&
            h->mutation_attempts && h->click_close && h->destroy_picker &&
            h->window_destroyed)
               ? 1
               : 0;
}

int radiotest_run(const RadioTestHooks *hooks) {
    char baseline_ssid[WIFI_MAX_SSID_BUF];
    char scan_status[256];
    const WifiController *c;
    int baseline_sec = WIFI_SEC_UNSUPPORTED;
    int pre_bars = 0;
    int post_bars = 0;
    int saw_quit = 0;
    int rc_code = GXP_RADIOTEST_OK;
    int mod_before;
    int poll_res;
    int scan_started;
    int scan_poll_res = WIFI_POLL_ERR_IO;
    int match_idx;
    int retries;
    unsigned int start;

    zero_mem(baseline_ssid, (unsigned int)sizeof(baseline_ssid));
    zero_mem(scan_status, (unsigned int)sizeof(scan_status));

    if (!hooks_valid(hooks)) {
        return GXP_RADIOTEST_ERR_STARTUP;
    }

    /* Phase 0: Require a live visible Explorer taskbar and notification area */
    rc_code = wait_for_explorer(hooks);
    if (rc_code != GXP_RADIOTEST_OK) {
        goto cleanup;
    }

    /* Phase 1: Create real hidden picker window and register real tray icon */
    rc_code = hooks->create_picker();
    if (rc_code != GXP_RADIOTEST_OK) {
        goto cleanup;
    }
    if (!hooks->is_window_alive()) {
        rc_code = GXP_RADIOTEST_ERR_CREATE_WINDOW;
        goto cleanup;
    }
    if (!hooks->verify_controls_created()) {
        rc_code = GXP_RADIOTEST_ERR_CHILD_CONTROLS;
        goto cleanup;
    }
    if (hooks->is_window_visible()) {
        rc_code = GXP_RADIOTEST_ERR_VISIBLE_BEFORE_ADD;
        goto cleanup;
    }

    hooks->tray_start();
    if (!hooks->tray_has_icon(WIFI_LEVEL_UNKNOWN)) {
        rc_code = GXP_RADIOTEST_ERR_CREATE_ICON_INIT;
        goto cleanup;
    }
    if (hooks->tray_add_count() != 1 || !hooks->tray_is_present()) {
        rc_code = GXP_RADIOTEST_ERR_NIM_ADD_FAILED;
        goto cleanup;
    }
    mod_before = hooks->tray_modify_count();
    if (!hooks->tray_available() ||
        hooks->tray_modify_count() != mod_before + 1 ||
        hooks->tray_add_count() != 1) {
        rc_code = GXP_RADIOTEST_ERR_TRAY_ACK_ADD;
        goto cleanup;
    }
    pump_brief(hooks, 40u, &saw_quit);
    if (hooks->is_window_visible()) {
        rc_code = GXP_RADIOTEST_ERR_VISIBLE_BEFORE_ADD;
        goto cleanup;
    }

    /* Phase 2: Open the real GXP_IOCTL_WIFI bridge (\\.\GlassXP) */
    if (!hooks->bridge_open()) {
        rc_code = map_bridge_open_error(hooks->bridge_last_error());
        goto cleanup;
    }

    /* Phase 3: Real initial OP_STATUS -> require connected authenticated link & tray bars */
    mod_before = hooks->tray_modify_count();
    if (!hooks->start_initial_status()) {
        rc_code = GXP_RADIOTEST_ERR_STATUS_SEND;
        goto cleanup;
    }
    if (!wait_op_complete(hooks, RADIO_STATUS_WAIT_MS, &saw_quit)) {
        rc_code = GXP_RADIOTEST_ERR_STATUS_TIMEOUT;
        goto cleanup;
    }
    poll_res = hooks->last_poll_res();
    if (poll_res == WIFI_POLL_ERR_TIMEOUT) {
        rc_code = GXP_RADIOTEST_ERR_STATUS_TIMEOUT;
        goto cleanup;
    }
    if (poll_res != WIFI_POLL_STATUS) {
        rc_code = GXP_RADIOTEST_ERR_STATUS_IO;
        goto cleanup;
    }

    c = hooks->ctrl();
    /* Tolerate a brief firmware boot-time scan settling without modifying radio state. */
    for (retries = 0;
         retries < RADIO_INIT_SCAN_RETRIES &&
         c->phase != WIFI_PHASE_CONNECTED &&
         c->phase != WIFI_PHASE_OFFLINE &&
         str_eq(c->status_text, "Scanning...");
         ++retries) {
        pump_brief(hooks, 500u, &saw_quit);
        if (!hooks->start_status()) {
            rc_code = GXP_RADIOTEST_ERR_STATUS_SEND;
            goto cleanup;
        }
        if (!wait_op_complete(hooks, RADIO_STATUS_WAIT_MS, &saw_quit)) {
            rc_code = GXP_RADIOTEST_ERR_STATUS_TIMEOUT;
            goto cleanup;
        }
        poll_res = hooks->last_poll_res();
        if (poll_res == WIFI_POLL_ERR_TIMEOUT) {
            rc_code = GXP_RADIOTEST_ERR_STATUS_TIMEOUT;
            goto cleanup;
        }
        if (poll_res != WIFI_POLL_STATUS) {
            rc_code = GXP_RADIOTEST_ERR_STATUS_IO;
            goto cleanup;
        }
        c = hooks->ctrl();
    }

    if (c->phase == WIFI_PHASE_OFFLINE) {
        rc_code = GXP_RADIOTEST_ERR_RADIO_OFFLINE;
        goto cleanup;
    }
    if (c->phase != WIFI_PHASE_CONNECTED || !c->conn_valid || !c->conn_ssid[0]) {
        rc_code = GXP_RADIOTEST_ERR_NOT_CONNECTED;
        goto cleanup;
    }
    if (!is_authenticated_sec(c->conn_sec)) {
        rc_code = GXP_RADIOTEST_ERR_NOT_AUTHENTICATED;
        goto cleanup;
    }

    baseline_sec = c->conn_sec;
    str_copy(baseline_ssid, (int)sizeof(baseline_ssid), c->conn_ssid);

    if (!verify_actual_tray_bars(hooks, c, 1, mod_before, &pre_bars)) {
        rc_code = GXP_RADIOTEST_ERR_PRE_TRAY_BARS;
        goto cleanup;
    }
    (void)pre_bars;

    /* Phase 4: Open real picker UI via real tray icon activation */
    hooks->reset_icon_activated();
    if (!hooks->post_tray_activate()) {
        rc_code = GXP_RADIOTEST_ERR_ACTIVATE_POST;
        goto cleanup;
    }
    start = hooks->now_ms();
    while (!hooks->icon_activated() &&
           (unsigned int)(hooks->now_ms() - start) < RADIO_ACTIVATE_WAIT_MS) {
        hooks->pump_once(&saw_quit);
        if (hooks->icon_activated()) break;
        hooks->sleep_ms(10u);
    }
    if (!hooks->icon_activated()) {
        rc_code = GXP_RADIOTEST_ERR_ACTIVATE_TIMEOUT;
        goto cleanup;
    }

    hooks->repaint_picker();
    pump_brief(hooks, 60u, &saw_quit);

    if (!hooks->is_window_visible()) {
        rc_code = GXP_RADIOTEST_ERR_PICKER_NOT_VISIBLE;
        goto cleanup;
    }
    if (hooks->is_window_iconic()) {
        rc_code = GXP_RADIOTEST_ERR_PICKER_ICONIC;
        goto cleanup;
    }
    if (!hooks->verify_picker_geometry()) {
        rc_code = GXP_RADIOTEST_ERR_PICKER_GEOMETRY;
        goto cleanup;
    }
    if (!hooks->verify_controls_visible()) {
        rc_code = GXP_RADIOTEST_ERR_CONTROLS_NOT_VISIBLE;
        goto cleanup;
    }
    if (!hooks->verify_pre_scan_ui()) {
        rc_code = GXP_RADIOTEST_ERR_PRE_UI_INVARIANTS;
        goto cleanup;
    }

    /* Phase 5: Real OP_SCAN via real picker Refresh + mandatory connection guard */
    scan_started = hooks->start_scan();
    if (scan_started) {
        if (!wait_op_complete(hooks, RADIO_SCAN_WAIT_MS, &saw_quit)) {
            rc_code = GXP_RADIOTEST_ERR_SCAN_SEND_OR_TRANSPORT;
            goto cleanup;
        }
        scan_poll_res = hooks->last_poll_res();
        hooks->get_last_scan_status(scan_status, (int)sizeof(scan_status));
    }

    /* Allow firmware G9Service/g9_tick to drain any link/deauth event before status check. */
    pump_brief(hooks, RADIO_SETTLE_WAIT_MS, &saw_quit);

    if (!hooks->start_status() ||
        !wait_op_complete(hooks, RADIO_STATUS_WAIT_MS, &saw_quit) ||
        hooks->last_poll_res() != WIFI_POLL_STATUS) {
        rc_code = GXP_RADIOTEST_ERR_POST_STATUS_FAILED;
        goto cleanup;
    }

    c = hooks->ctrl();
    if (c->phase != WIFI_PHASE_CONNECTED || !c->conn_valid ||
        c->conn_sec != baseline_sec || !str_eq(c->conn_ssid, baseline_ssid)) {
        rc_code = GXP_RADIOTEST_ERR_SCAN_DISRUPTED;
        goto cleanup;
    }

    if (!verify_actual_tray_bars(hooks, c, 0, 0, &post_bars)) {
        rc_code = GXP_RADIOTEST_ERR_POST_TRAY_BARS;
        goto cleanup;
    }

    /* Connection is verified intact; now classify the OP_SCAN outcome. */
    if (!scan_started || scan_poll_res < 0) {
        rc_code = GXP_RADIOTEST_ERR_SCAN_SEND_OR_TRANSPORT;
        goto cleanup;
    }
    if (scan_poll_res == WIFI_POLL_STATUS) {
        if (wifi_status_is_scan_assoc_unsupported(scan_status)) {
            rc_code = GXP_RADIOTEST_ERR_SCAN_ASSOC_UNSUPPORTED;
        } else if (str_eq(scan_status, "escan ioctl failed")) {
            rc_code = GXP_RADIOTEST_ERR_SCAN_IOCTL_FAILED_ASSOC;
        } else if (str_eq(scan_status, "scan aborted")) {
            rc_code = GXP_RADIOTEST_ERR_SCAN_ABORTED_ASSOC;
        } else if (str_eq(scan_status, "scan timeout")) {
            rc_code = GXP_RADIOTEST_ERR_SCAN_TIMEOUT_ASSOC;
        } else {
            rc_code = GXP_RADIOTEST_ERR_SCAN_FAILED_ASSOC;
        }
        goto cleanup;
    }
    if (scan_poll_res != WIFI_POLL_LIST) {
        rc_code = GXP_RADIOTEST_ERR_SCAN_SEND_OR_TRANSPORT;
        goto cleanup;
    }
    if (c->scan_gen <= 0) {
        rc_code = GXP_RADIOTEST_ERR_SCAN_INVALID_GEN;
        goto cleanup;
    }
    if (c->net_count <= 0) {
        rc_code = GXP_RADIOTEST_ERR_SCAN_EMPTY;
        goto cleanup;
    }

    /* Phase 6: Select ONLY the current authenticated saved network via real picker list */
    if (hooks->list_count() != c->net_count) {
        rc_code = GXP_RADIOTEST_ERR_LIST_SYNC;
        goto cleanup;
    }

    match_idx = find_exact_current_row(c, baseline_sec, baseline_ssid);
    if (match_idx < 0) {
        rc_code = GXP_RADIOTEST_ERR_CURRENT_NET_NOT_IN_LIST;
        goto cleanup;
    }

    if (!hooks->select_list_row(match_idx, baseline_ssid)) {
        rc_code = GXP_RADIOTEST_ERR_LIST_SELECT_FAILED;
        goto cleanup;
    }
    pump_brief(hooks, 60u, &saw_quit);

    if (!hooks->verify_post_select_ui(match_idx)) {
        rc_code = GXP_RADIOTEST_ERR_POST_UI_INVARIANTS;
        goto cleanup;
    }
    if (hooks->mutation_attempts() != 0 ||
        c->user_disconnected != 0 ||
        c->recov_mode != WIFI_RECOV_NONE) {
        rc_code = GXP_RADIOTEST_ERR_MUTATION_GUARD;
        goto cleanup;
    }

    /* Phase 7: Close hides to tray, then clean destroy (NIM_DELETE + bridge_close) */
    hooks->click_close();
    start = hooks->now_ms();
    while (hooks->is_window_alive() && hooks->is_window_visible() &&
           (unsigned int)(hooks->now_ms() - start) < RADIO_SYNC_WAIT_MS) {
        hooks->pump_once(&saw_quit);
        if (!hooks->is_window_alive() || !hooks->is_window_visible()) break;
        hooks->sleep_ms(10u);
    }
    if (!hooks->is_window_alive() || hooks->window_destroyed()) {
        rc_code = GXP_RADIOTEST_ERR_CLOSE_DESTROYED;
        goto cleanup;
    }
    if (hooks->is_window_visible()) {
        rc_code = GXP_RADIOTEST_ERR_CLOSE_STILL_VISIBLE;
        goto cleanup;
    }
    mod_before = hooks->tray_modify_count();
    if (!hooks->tray_available() ||
        hooks->tray_modify_count() != mod_before + 1 ||
        hooks->tray_add_count() != 1) {
        rc_code = GXP_RADIOTEST_ERR_ICON_LOST_CLOSE;
        goto cleanup;
    }
    if (!hooks->tray_icon_matches(post_bars) ||
        hooks->tray_current_level() != post_bars) {
        rc_code = GXP_RADIOTEST_ERR_POST_TRAY_BARS;
        goto cleanup;
    }

    hooks->destroy_picker();
    start = hooks->now_ms();
    while (!saw_quit && (unsigned int)(hooks->now_ms() - start) < RADIO_QUIT_WAIT_MS) {
        hooks->pump_once(&saw_quit);
        if (saw_quit) break;
        hooks->sleep_ms(10u);
    }
    if (!hooks->window_destroyed() || hooks->is_window_alive()) {
        rc_code = GXP_RADIOTEST_ERR_DESTROY_FAILED;
        goto cleanup;
    }
    if (!saw_quit) {
        rc_code = GXP_RADIOTEST_ERR_QUIT_TIMEOUT;
        goto cleanup;
    }
    if (!hooks->tray_last_delete_ok() || hooks->tray_is_present()) {
        rc_code = GXP_RADIOTEST_ERR_NIM_DELETE_FAILED;
        goto cleanup;
    }
    if (hooks->tray_probe_after_delete()) {
        rc_code = GXP_RADIOTEST_ERR_ICON_STILL_PRESENT;
        goto cleanup;
    }
    if (hooks->mutation_attempts() != 0) {
        rc_code = GXP_RADIOTEST_ERR_MUTATION_GUARD;
        goto cleanup;
    }

    rc_code = GXP_RADIOTEST_OK;

cleanup:
    zero_mem(baseline_ssid, (unsigned int)sizeof(baseline_ssid));
    zero_mem(scan_status, (unsigned int)sizeof(scan_status));
    if (hooks->is_window_alive()) {
        hooks->destroy_picker();
        pump_brief(hooks, 50u, &saw_quit);
    }
    if (hooks->tray_is_present()) {
        hooks->tray_stop();
    }
    hooks->bridge_close();
    return rc_code;
}
