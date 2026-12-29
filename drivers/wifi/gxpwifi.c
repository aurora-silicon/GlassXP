/*
 * Native Windows 2000 SP4 / Windows XP SP3 x86 (no-CRT) Win32 Wi-Fi Picker UI.
 * Communicates with AuroraCsm G9WB strictly through GXP_IOCTL_WIFI via bridge.c
 * (no ring-3 port I/O, no BIOS memory access, no credential persistence/logging).
 */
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
#include "bridge.h"
#include "tray.h"
#include "traytest.h"
#include "radiotest.h"
#include "wifi_logic.h"

/* Window & single-instance identifiers */
#define PICKER_CLASS_NAME  "GXPWifiPickerWnd"
#define PICKER_MUTEX_NAME  "GlassXPWifiPicker"

/* Timers */
#define TIMER_POLL        1
#define TIMER_TICK        2
#define POLL_INTERVAL_MS  100u
#define TICK_INTERVAL_MS  1000u

/* Child control IDs */
#define IDC_STATUS         101
#define IDC_LIST_LABEL     102
#define IDC_BTN_REFRESH    103
#define IDC_HDR_SEC        104
#define IDC_HDR_SIG        105
#define IDC_HDR_SSID       106
#define IDC_NETLIST        107
#define IDC_HINT           108
#define IDC_PASS_LABEL     109
#define IDC_PASS_EDIT      110
#define IDC_BTN_JOIN       111
#define IDC_BTN_DISCONNECT 112
#define IDC_BTN_CLOSE      113

/* Layout geometry */
#define COL_SEC_X     6
#define COL_SEC_W     104
#define COL_SIG_X     114
#define COL_SIG_W     100
#define COL_SSID_X    218

#define DEFAULT_WIN_W 580
#define DEFAULT_WIN_H 410
#define MIN_WIN_W     480
#define MIN_WIN_H     340

/* Static bridge & controller state in .bss (keeps stack frames well under 4 KiB) */
static char g_generation_buf[2048];
static char g_status_buf[256];
static char g_networks_buf[4096];
static WifiController g_ctrl;

/* UI-only interaction state */
static int g_last_sel = -1;
static int g_user_touched_sel;
static int g_confirming_open;
static int g_ignore_pass_change;
static int g_custom_hint_active;
static int g_traytest_mode;
static int g_radiotest_mode;
static int g_test_icon_activated;
static int g_test_destroyed;
static int g_radio_last_poll_res;
static char g_radio_last_scan_status[256];
static int g_radio_blocked_mutations;
static HWND g_radio_saved_hwnd;

/* Cached display text to prevent flicker */
static char g_disp_status[320];
static char g_disp_hint[320];
static char g_disp_list_label[96];

/* UI handles */
static HINSTANCE g_hinst;
static HANDLE g_instance_mutex;
static HWND g_hwnd;
static HWND g_hwnd_status;
static HWND g_hwnd_list_label;
static HWND g_hwnd_refresh;
static HWND g_hwnd_hdr_sec;
static HWND g_hwnd_hdr_sig;
static HWND g_hwnd_hdr_ssid;
static HWND g_hwnd_list;
static HWND g_hwnd_hint;
static HWND g_hwnd_pass_label;
static HWND g_hwnd_pass;
static HWND g_hwnd_join;
static HWND g_hwnd_disconnect;
static HWND g_hwnd_close;
static HWND g_saved_focus;
static HFONT g_font;
static int g_font_height = 14;
static int g_item_height = 18;

static void secure_zero(void *ptr, unsigned len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) *p++ = 0;
}

static int str_starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

static void set_window_text_cached(HWND hwnd, char *cache, int cache_cap, const char *text) {
    if (!hwnd || !text) return;
    if (lstrcmpA(cache, text) == 0) return;
    lstrcpynA(cache, text, cache_cap);
    SetWindowTextA(hwnd, cache);
}

static void set_status_text(const char *text) {
    char prefixed[320];
    if (!text) return;
    if (text[0] == 'S' && text[1] == 't' && text[2] == 'a' &&
        text[3] == 't' && text[4] == 'u' && text[5] == 's' && text[6] == ':') {
        lstrcpynA(prefixed, text, (int)sizeof(prefixed));
    } else {
        char body[296];
        lstrcpynA(body, text, (int)sizeof(body));
        wsprintfA(prefixed, "Status: %s", body);
    }
    set_window_text_cached(g_hwnd_status, g_disp_status, (int)sizeof(g_disp_status), prefixed);
}

static void set_hint_text(const char *text, int is_custom) {
    g_custom_hint_active = is_custom;
    set_window_text_cached(g_hwnd_hint, g_disp_hint, (int)sizeof(g_disp_hint), text);
}

static void enable_control_safe(HWND hwnd, int enable) {
    int cur;
    if (!hwnd) return;
    cur = IsWindowEnabled(hwnd) ? 1 : 0;
    if (cur == (enable ? 1 : 0)) return;
    if (!enable && GetFocus() == hwnd) {
        if (g_hwnd_list && g_hwnd_list != hwnd && IsWindowEnabled(g_hwnd_list)) {
            SetFocus(g_hwnd_list);
        } else if (g_hwnd_close && g_hwnd_close != hwnd) {
            SetFocus(g_hwnd_close);
        }
    }
    EnableWindow(hwnd, enable ? TRUE : FALSE);
}

static void clear_passphrase_edit(void) {
    char scrub[WIFI_MAX_PASS_LEN + 1];
    int len;
    int i;
    if (!g_hwnd_pass) return;
    len = GetWindowTextLengthA(g_hwnd_pass);
    g_ignore_pass_change = 1;
    if (len > 0) {
        if (len > WIFI_MAX_PASS_LEN) len = WIFI_MAX_PASS_LEN;
        for (i = 0; i < len; ++i) scrub[i] = ' ';
        scrub[len] = '\0';
        SetWindowTextA(g_hwnd_pass, scrub);
        secure_zero(scrub, sizeof(scrub));
    }
    SetWindowTextA(g_hwnd_pass, "");
    g_ignore_pass_change = 0;
    SendMessageA(g_hwnd_pass, EM_EMPTYUNDOBUFFER, 0, 0);
}

static void update_list_header(void) {
    char buf[96];
    wifi_ctrl_format_list_header(&g_ctrl, buf, (int)sizeof(buf));
    set_window_text_cached(g_hwnd_list_label, g_disp_list_label,
                           (int)sizeof(g_disp_list_label), buf);
}

static void update_controls_state(void) {
    int user_busy;
    int sel = -1;
    int enable_pass = 0;
    int enable_join = 0;
    int pass_len = 0;
    char hint_buf[WIFI_MAX_HINT_BUF];

    user_busy = wifi_ctrl_is_user_busy(&g_ctrl);

    if (g_hwnd_list) {
        sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
    }
    if (g_hwnd_pass) {
        pass_len = GetWindowTextLengthA(g_hwnd_pass);
    }

    enable_control_safe(g_hwnd_refresh, !user_busy);
    enable_control_safe(g_hwnd_disconnect, wifi_ctrl_can_disconnect(&g_ctrl));
    enable_control_safe(g_hwnd_list,
                        g_ctrl.queued_op != WIFI_OP_JOIN &&
                        g_ctrl.active_op != WIFI_OP_JOIN);

    if (g_ctrl.bridge_ready && g_ctrl.scan_gen > 0 &&
        sel >= 0 && sel < g_ctrl.net_count) {
        const WifiNetEntry *e = &g_ctrl.nets[sel];
        if (e->sec == WIFI_SEC_WPA2) {
            enable_pass = !user_busy;
            enable_join = (!user_busy &&
                           pass_len >= WIFI_MIN_PASS_LEN &&
                           pass_len <= WIFI_MAX_PASS_LEN);
        } else if (e->sec == WIFI_SEC_OPEN) {
            enable_pass = 0;
            enable_join = !user_busy;
        }
    }

    enable_control_safe(g_hwnd_pass, enable_pass);
    enable_control_safe(g_hwnd_join, enable_join);

    if (!g_custom_hint_active) {
        wifi_ctrl_format_hint(&g_ctrl, sel, pass_len, hint_buf, (int)sizeof(hint_buf));
        if (hint_buf[0] != '\0') {
            set_hint_text(hint_buf, 0);
        }
    }
}

static void sync_ui_controls_only(void) {
    if (g_ctrl.clear_pass_requested) {
        g_ctrl.clear_pass_requested = 0;
        clear_passphrase_edit();
    }
    if (g_ctrl.status_text[0]) {
        set_status_text(g_ctrl.status_text);
    }
    update_list_header();
    update_controls_state();
}

static void sync_ui_from_ctrl(void) {
    sync_ui_controls_only();
    tray_update_state(wifi_ctrl_tray_level(&g_ctrl),
                      g_ctrl.tray_dbm,
                      wifi_ctrl_tray_tip(&g_ctrl));
}

static void repopulate_network_list(int had_old, int old_sel, int old_sec,
                                    const char *old_ssid) {
    int new_sel;
    int i;

    new_sel = wifi_ctrl_recommend_selection(&g_ctrl, had_old, old_sel,
                                            old_sec, old_ssid, g_user_touched_sel);

    if (g_hwnd_list) {
        SendMessageA(g_hwnd_list, WM_SETREDRAW, FALSE, 0);
        SendMessageA(g_hwnd_list, LB_RESETCONTENT, 0, 0);
        for (i = 0; i < g_ctrl.net_count; ++i) {
            SendMessageA(g_hwnd_list, LB_ADDSTRING, 0, (LPARAM)g_ctrl.nets[i].ssid);
        }
        if (new_sel >= 0) {
            SendMessageA(g_hwnd_list, LB_SETCURSEL, (WPARAM)new_sel, 0);
        }
        SendMessageA(g_hwnd_list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g_hwnd_list, NULL, TRUE);
    }

    if (had_old && new_sel < 0) {
        clear_passphrase_edit();
    }
    g_last_sel = new_sel;
    g_custom_hint_active = 0;
}

static int validate_passphrase_edit(char *out_buf, int out_cap) {
    int len;
    int got;
    int i;

    if (!g_hwnd_pass || !out_buf || out_cap < WIFI_MAX_PASS_LEN + 2) return 0;
    secure_zero(out_buf, (unsigned)out_cap);

    len = GetWindowTextLengthA(g_hwnd_pass);
    if (len < WIFI_MIN_PASS_LEN || len > WIFI_MAX_PASS_LEN) {
        set_hint_text("WPA2 passphrase must be 8 to 63 printable ASCII characters.", 1);
        SetFocus(g_hwnd_pass);
        return 0;
    }

    got = GetWindowTextA(g_hwnd_pass, out_buf, WIFI_MAX_PASS_LEN + 2);
    if (got != len || got < WIFI_MIN_PASS_LEN || got > WIFI_MAX_PASS_LEN) {
        secure_zero(out_buf, (unsigned)out_cap);
        set_hint_text("WPA2 passphrase must be 8 to 63 printable ASCII characters.", 1);
        SetFocus(g_hwnd_pass);
        return 0;
    }

    for (i = 0; i < got; ++i) {
        unsigned char c = (unsigned char)out_buf[i];
        if (c < 0x20u || c > 0x7Eu) {
            secure_zero(out_buf, (unsigned)out_cap);
            set_hint_text("Passphrase must contain printable ASCII only (characters 0x20-0x7E).", 1);
            SetFocus(g_hwnd_pass);
            return 0;
        }
    }
    return 1;
}

static void execute_action(const WifiAction *act, DWORD now_ms) {
    WifiAction next;
    int sent;

    if (g_traytest_mode) return;
    if (!act || act->kind == WIFI_ACT_NONE) return;

    if (g_radiotest_mode) {
        /* Hard safety guard: /radiotest NEVER sends JOIN or DISCONNECT. */
        if (act->kind == WIFI_ACT_SEND_WPA2_JOIN ||
            (act->kind == WIFI_ACT_SEND_OP &&
             (act->op == WIFI_OP_JOIN || act->op == WIFI_OP_DISCONNECT))) {
            ++g_radio_blocked_mutations;
            return;
        }
    }

    if (act->kind == WIFI_ACT_REOPEN_AND_STATUS) {
        int ok = bridge_open();
        wifi_ctrl_on_reopen_result(
            &g_ctrl, ok,
            ok ? NULL : bridge_error_message(bridge_last_error()),
            now_ms, &next);
        if (next.kind == WIFI_ACT_SEND_OP) {
            sent = bridge_send(next.op, next.x, next.y, "");
            wifi_ctrl_on_send_result(&g_ctrl, &next, sent, now_ms);
            if (sent) {
                SetTimer(g_hwnd, TIMER_POLL, POLL_INTERVAL_MS, NULL);
            }
        }
        return;
    }

    if (act->kind == WIFI_ACT_SEND_OP) {
        sent = bridge_send(act->op, act->x, act->y, "");
        wifi_ctrl_on_send_result(&g_ctrl, act, sent, now_ms);
        if (sent) {
            SetTimer(g_hwnd, TIMER_POLL, POLL_INTERVAL_MS, NULL);
        }
        return;
    }

    if (act->kind == WIFI_ACT_SEND_WPA2_JOIN) {
        char pass[WIFI_MAX_PASS_LEN + 4];
        if (!validate_passphrase_edit(pass, (int)sizeof(pass))) {
            return;
        }
        sent = bridge_send(WIFI_OP_JOIN, act->x, act->y, pass);
        secure_zero(pass, sizeof(pass));
        clear_passphrase_edit();
        wifi_ctrl_on_send_result(&g_ctrl, act, sent, now_ms);
        if (sent) {
            g_custom_hint_active = 0;
            SetTimer(g_hwnd, TIMER_POLL, POLL_INTERVAL_MS, NULL);
        }
    }
}

static void on_refresh_clicked(void) {
    WifiAction act;
    DWORD now_ms;
    int reopen_ok = 0;
    const char *reason = NULL;

    if (g_traytest_mode) return;
    now_ms = GetTickCount();

    g_custom_hint_active = 0;
    g_user_touched_sel = 0;
    clear_passphrase_edit();

    if (!g_ctrl.bridge_ready) {
        reopen_ok = bridge_open();
        if (!reopen_ok) {
            reason = bridge_error_message(bridge_last_error());
        }
    }
    wifi_ctrl_user_refresh(&g_ctrl, reopen_ok, reason, now_ms, &act);
    if (g_radiotest_mode) {
        g_ctrl.manual_scan_retry_armed = 0;
    }
    execute_action(&act, now_ms);
    sync_ui_from_ctrl();
}

static void on_disconnect_clicked(void) {
    WifiAction act;
    DWORD now_ms;

    if (g_traytest_mode) return;
    if (g_radiotest_mode) {
        ++g_radio_blocked_mutations;
        return;
    }
    now_ms = GetTickCount();

    g_custom_hint_active = 0;
    g_user_touched_sel = 0;
    clear_passphrase_edit();

    wifi_ctrl_user_disconnect(&g_ctrl, now_ms, &act);
    execute_action(&act, now_ms);
    sync_ui_from_ctrl();
}

static void on_join_clicked(void) {
    int sel;
    const WifiNetEntry *e;
    int row_idx;
    int gen;
    int sec;
    char ssid_copy[WIFI_MAX_SSID_BUF];
    WifiAction act;
    DWORD now_ms;

    if (g_traytest_mode) return;
    if (g_radiotest_mode) {
        ++g_radio_blocked_mutations;
        return;
    }
    if (!g_ctrl.bridge_ready) return;
    if (g_ctrl.active_op != WIFI_OP_NONE && g_ctrl.active_op != WIFI_OP_STATUS) return;
    if (g_ctrl.queued_op != WIFI_OP_NONE) return;
    if (g_ctrl.scan_gen <= 0) {
        set_hint_text("Invalid scan generation. Click Refresh before joining.", 1);
        return;
    }

    sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= g_ctrl.net_count) {
        set_hint_text("Select a WPA2 or OPEN network first.", 1);
        return;
    }

    e = &g_ctrl.nets[sel];
    if (!wifi_is_supported_sec(e->sec)) {
        set_hint_text("Unsupported security type. Only WPA2 and OPEN networks can be joined.", 1);
        return;
    }

    row_idx = e->row_index;
    gen = g_ctrl.scan_gen;
    sec = e->sec;
    lstrcpynA(ssid_copy, e->ssid, WIFI_MAX_SSID_BUF);

    if (sec == WIFI_SEC_WPA2) {
        char probe[WIFI_MAX_PASS_LEN + 4];
        if (!validate_passphrase_edit(probe, (int)sizeof(probe))) {
            return;
        }
        secure_zero(probe, sizeof(probe));

        now_ms = GetTickCount();
        if (wifi_ctrl_user_join_wpa2(&g_ctrl, row_idx, gen, ssid_copy, now_ms, &act)) {
            g_custom_hint_active = 0;
            g_user_touched_sel = 0;
            execute_action(&act, now_ms);
        }
    } else if (sec == WIFI_SEC_OPEN) {
        char prompt[320];
        char short_ssid[68];
        int ans;

        clear_passphrase_edit();
        lstrcpynA(short_ssid, ssid_copy, (int)sizeof(short_ssid));
        wsprintfA(prompt,
                  "Join open (unencrypted) Wi-Fi network \"%s\"?\r\n\r\n"
                  "Traffic sent over an open network is not encrypted.\r\n"
                  "Click Yes only if you explicitly want to join without a passphrase.",
                  short_ssid);

        g_confirming_open = 1;
        ans = MessageBoxA(g_hwnd, prompt, "Confirm Open Wi-Fi Network",
                          MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        g_confirming_open = 0;

        if (!IsWindow(g_hwnd)) return;

        if (ans != IDYES) {
            set_hint_text("Open network join cancelled.", 1);
            return;
        }

        now_ms = GetTickCount();
        if (wifi_ctrl_user_join_open(&g_ctrl, row_idx, gen, ssid_copy, now_ms, &act)) {
            g_custom_hint_active = 0;
            g_user_touched_sel = 0;
            execute_action(&act, now_ms);
        }
    }

    sync_ui_from_ctrl();
}

static void on_poll_timer(void) {
    int r;
    int old_sel = -1;
    int had_old = 0;
    int old_sec = WIFI_SEC_UNSUPPORTED;
    char old_ssid[WIFI_MAX_SSID_BUF];
    WifiAction act;
    DWORD now_ms;

    if (g_ctrl.active_op == WIFI_OP_NONE) {
        KillTimer(g_hwnd, TIMER_POLL);
        return;
    }

    r = bridge_poll(g_generation_buf, g_status_buf, g_networks_buf);
    if (r == BRIDGE_POLL_PENDING) return;

    KillTimer(g_hwnd, TIMER_POLL);

    old_ssid[0] = '\0';
    if (g_hwnd_list) {
        old_sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
        if (old_sel >= 0 && old_sel < g_ctrl.net_count) {
            had_old = 1;
            old_sec = g_ctrl.nets[old_sel].sec;
            lstrcpynA(old_ssid, g_ctrl.nets[old_sel].ssid, WIFI_MAX_SSID_BUF);
        }
    }

    if (g_radiotest_mode) {
        g_radio_last_poll_res = r;
        if (g_ctrl.active_op == WIFI_OP_SCAN) {
            wifi_sanitize_text(g_status_buf, g_radio_last_scan_status,
                               (int)sizeof(g_radio_last_scan_status));
        }
    }

    now_ms = GetTickCount();
    wifi_ctrl_on_reply(&g_ctrl, r, g_generation_buf, g_status_buf,
                       g_networks_buf, now_ms, &act);

    if (g_ctrl.list_updated) {
        g_ctrl.list_updated = 0;
        repopulate_network_list(had_old, old_sel, old_sec, old_ssid);
    }

    execute_action(&act, now_ms);
    sync_ui_from_ctrl();
}

static void on_tick_timer(void) {
    WifiAction act;
    DWORD now_ms = GetTickCount();
    int pass_nonempty = (g_hwnd_pass && GetWindowTextLengthA(g_hwnd_pass) > 0) ? 1 : 0;

    wifi_ctrl_on_tick(&g_ctrl, now_ms, g_confirming_open, pass_nonempty, &act);
    if (act.kind != WIFI_ACT_NONE) {
        execute_action(&act, now_ms);
        sync_ui_from_ctrl();
    }
}

static void layout_controls(HWND hwnd) {
    RECT rc;
    int w, h;
    int m = 10;
    int y;
    int btn_h = 24;
    int refresh_w = 88;
    int list_top;
    int list_h;
    int bottom_block_h;
    int pass_label_w = 112;
    int join_w = 112;
    int disc_w = 96;
    int close_w = 80;

    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 300) w = 300;
    if (h < 260) h = 260;

    y = m;
    MoveWindow(g_hwnd_status, m, y, w - 2 * m, 34, TRUE);
    y += 34 + 8;

    MoveWindow(g_hwnd_list_label, m, y + 4, w - 2 * m - refresh_w - 8, 18, TRUE);
    MoveWindow(g_hwnd_refresh, w - m - refresh_w, y, refresh_w, btn_h, TRUE);
    y += btn_h + 6;

    MoveWindow(g_hwnd_hdr_sec, m + 2 + COL_SEC_X, y, COL_SEC_W, 16, TRUE);
    MoveWindow(g_hwnd_hdr_sig, m + 2 + COL_SIG_X, y, COL_SIG_W, 16, TRUE);
    MoveWindow(g_hwnd_hdr_ssid, m + 2 + COL_SSID_X, y,
               (w - 2 * m - COL_SSID_X - 6 > 40) ? (w - 2 * m - COL_SSID_X - 6) : 40, 16, TRUE);
    y += 18;

    bottom_block_h = 8 + 18 + 8 + 22 + 12 + 26 + m;
    list_top = y;
    list_h = h - list_top - bottom_block_h;
    if (list_h < 72) list_h = 72;

    MoveWindow(g_hwnd_list, m, list_top, w - 2 * m, list_h, TRUE);
    y = list_top + list_h + 8;

    MoveWindow(g_hwnd_hint, m, y, w - 2 * m, 18, TRUE);
    y += 18 + 8;

    MoveWindow(g_hwnd_pass_label, m, y + 3, pass_label_w, 18, TRUE);
    MoveWindow(g_hwnd_pass, m + pass_label_w + 6, y, w - 2 * m - pass_label_w - 6, 22, TRUE);
    y += 22 + 12;

    MoveWindow(g_hwnd_join, m, y, join_w, 26, TRUE);
    MoveWindow(g_hwnd_disconnect, m + join_w + 10, y, disc_w, 26, TRUE);
    MoveWindow(g_hwnd_close, w - m - close_w, y, close_w, 26, TRUE);
}

static void draw_network_item(const DRAWITEMSTRUCT *dis) {
    RECT clip;
    HFONT old_font;
    COLORREF bg, fg;
    HBRUSH br;
    const WifiNetEntry *e;
    char rssi_buf[24];
    int supported;
    int selected;
    int item_h;
    int ty;

    if (!dis || dis->CtlID != IDC_NETLIST) return;
    if (dis->itemID == (UINT)-1 || dis->itemID >= (UINT)g_ctrl.net_count) return;

    e = &g_ctrl.nets[dis->itemID];
    supported = wifi_is_supported_sec(e->sec);
    selected = (dis->itemState & ODS_SELECTED) ? 1 : 0;

    if (selected) {
        bg = GetSysColor(COLOR_HIGHLIGHT);
        fg = supported ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_BTNFACE);
        br = GetSysColorBrush(COLOR_HIGHLIGHT);
    } else {
        bg = GetSysColor(COLOR_WINDOW);
        fg = supported ? GetSysColor(COLOR_WINDOWTEXT) : GetSysColor(COLOR_GRAYTEXT);
        br = GetSysColorBrush(COLOR_WINDOW);
    }

    FillRect(dis->hDC, &dis->rcItem, br);
    old_font = (HFONT)SelectObject(dis->hDC, g_font);
    SetBkColor(dis->hDC, bg);
    SetTextColor(dis->hDC, fg);

    item_h = dis->rcItem.bottom - dis->rcItem.top;
    ty = dis->rcItem.top + ((item_h > g_font_height) ? ((item_h - g_font_height) / 2) : 0);

    clip = dis->rcItem;
    clip.left = dis->rcItem.left + COL_SEC_X;
    clip.right = dis->rcItem.left + COL_SEC_X + COL_SEC_W;
    if (clip.right > dis->rcItem.right) clip.right = dis->rcItem.right;
    ExtTextOutA(dis->hDC, clip.left, ty, ETO_CLIPPED, &clip,
                e->sec_text, (UINT)lstrlenA(e->sec_text), NULL);

    wifi_format_rssi(e, rssi_buf, (int)sizeof(rssi_buf));
    clip.left = dis->rcItem.left + COL_SIG_X;
    clip.right = dis->rcItem.left + COL_SIG_X + COL_SIG_W;
    if (clip.right > dis->rcItem.right) clip.right = dis->rcItem.right;
    if (e->has_rssi) {
        wifi_draw_bars(dis->hDC, clip.left, dis->rcItem.top + (item_h + 13) / 2,
                       wifi_bars(e->rssi_dbm), fg);
    }
    ExtTextOutA(dis->hDC, clip.left + 24, ty, ETO_CLIPPED, &clip,
                rssi_buf, (UINT)lstrlenA(rssi_buf), NULL);

    clip.left = dis->rcItem.left + COL_SSID_X;
    clip.right = dis->rcItem.right - 4;
    if (clip.right > clip.left) {
        ExtTextOutA(dis->hDC, clip.left, ty, ETO_CLIPPED, &clip,
                    e->ssid, (UINT)lstrlenA(e->ssid), NULL);
    }

    SelectObject(dis->hDC, old_font);

    if (dis->itemState & ODS_FOCUS) {
        DrawFocusRect(dis->hDC, &dis->rcItem);
    }
}

static void set_child_font(HWND hwnd) {
    if (hwnd && g_font) {
        SendMessageA(hwnd, WM_SETFONT, (WPARAM)g_font, FALSE);
    }
}

static void hide_picker(HWND hwnd) {
    wifi_ctrl_on_hide(&g_ctrl);
    sync_ui_from_ctrl();
    ShowWindow(hwnd, SW_HIDE);
}

static void shutdown_cleanup(HWND hwnd) {
    tray_stop();
    KillTimer(hwnd, TIMER_POLL);
    KillTimer(hwnd, TIMER_TICK);
    clear_passphrase_edit();
    if (!g_traytest_mode) {
        bridge_close();
    }
    secure_zero(g_generation_buf, sizeof(g_generation_buf));
    secure_zero(g_status_buf, sizeof(g_status_buf));
    secure_zero(g_networks_buf, sizeof(g_networks_buf));
    secure_zero(g_disp_status, sizeof(g_disp_status));
    secure_zero(g_disp_hint, sizeof(g_disp_hint));
    secure_zero(g_disp_list_label, sizeof(g_disp_list_label));
    secure_zero(g_radio_last_scan_status, sizeof(g_radio_last_scan_status));
    secure_zero(&g_ctrl, sizeof(g_ctrl));
}

static LRESULT CALLBACK picker_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if ((g_traytest_mode || g_radiotest_mode) &&
        msg == WM_WIFI_ICON && wParam == 1u &&
        (lParam == (LPARAM)WM_LBUTTONUP || lParam == (LPARAM)WM_LBUTTONDBLCLK)) {
        g_test_icon_activated = 1;
    }
    if (tray_message(hwnd, msg, lParam)) return 0;
    switch (msg) {
    case WM_CREATE: {
        HDC hdc;
        HFONT old_font;
        TEXTMETRICA tm;
        WifiAction act;
        DWORD now_ms;
        int ok;

        g_hwnd = hwnd;
        g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        if (!g_font) g_font = (HFONT)GetStockObject(SYSTEM_FONT);

        hdc = GetDC(hwnd);
        if (hdc) {
            old_font = (HFONT)SelectObject(hdc, g_font);
            if (GetTextMetricsA(hdc, &tm)) {
                g_font_height = tm.tmHeight;
                g_item_height = tm.tmHeight + 4;
                if (g_item_height < 16) g_item_height = 16;
            }
            SelectObject(hdc, old_font);
            ReleaseDC(hwnd, hdc);
        }

        g_hwnd_status = CreateWindowExA(
            WS_EX_STATICEDGE, "STATIC", "Initializing Wi-Fi bridge...",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_STATUS, g_hinst, NULL);

        g_hwnd_list_label = CreateWindowExA(
            0, "STATIC", "Available Networks:",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_LIST_LABEL, g_hinst, NULL);

        g_hwnd_refresh = CreateWindowExA(
            0, "BUTTON", "&Refresh",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_REFRESH, g_hinst, NULL);

        g_hwnd_hdr_sec = CreateWindowExA(
            0, "STATIC", "Security",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_HDR_SEC, g_hinst, NULL);

        g_hwnd_hdr_sig = CreateWindowExA(
            0, "STATIC", "Signal",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_HDR_SIG, g_hinst, NULL);

        g_hwnd_hdr_ssid = CreateWindowExA(
            0, "STATIC", "Network Name (SSID)",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_HDR_SSID, g_hinst, NULL);

        g_hwnd_list = CreateWindowExA(
            WS_EX_CLIENTEDGE, "LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP |
            LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            0, 0, 10, 10, hwnd, (HMENU)IDC_NETLIST, g_hinst, NULL);

        g_hwnd_hint = CreateWindowExA(
            0, "STATIC", "",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 10, 10, hwnd, (HMENU)IDC_HINT, g_hinst, NULL);

        g_hwnd_pass_label = CreateWindowExA(
            0, "STATIC", "WPA2 &Passphrase:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            0, 0, 10, 10, hwnd, (HMENU)IDC_PASS_LABEL, g_hinst, NULL);

        g_hwnd_pass = CreateWindowExA(
            WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
            0, 0, 10, 10, hwnd, (HMENU)IDC_PASS_EDIT, g_hinst, NULL);

        g_hwnd_join = CreateWindowExA(
            0, "BUTTON", "&Join Network",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_JOIN, g_hinst, NULL);

        g_hwnd_disconnect = CreateWindowExA(
            0, "BUTTON", "&Disconnect",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_DISCONNECT, g_hinst, NULL);

        g_hwnd_close = CreateWindowExA(
            0, "BUTTON", "&Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 10, 10, hwnd, (HMENU)IDC_BTN_CLOSE, g_hinst, NULL);

        set_child_font(g_hwnd_status);
        set_child_font(g_hwnd_list_label);
        set_child_font(g_hwnd_refresh);
        set_child_font(g_hwnd_hdr_sec);
        set_child_font(g_hwnd_hdr_sig);
        set_child_font(g_hwnd_hdr_ssid);
        set_child_font(g_hwnd_list);
        set_child_font(g_hwnd_hint);
        set_child_font(g_hwnd_pass_label);
        set_child_font(g_hwnd_pass);
        set_child_font(g_hwnd_join);
        set_child_font(g_hwnd_disconnect);
        set_child_font(g_hwnd_close);

        SendMessageA(g_hwnd_list, LB_SETITEMHEIGHT, 0, MAKELPARAM(g_item_height, 0));
        SendMessageA(g_hwnd_pass, EM_SETLIMITTEXT, WIFI_MAX_PASS_LEN, 0);

        layout_controls(hwnd);
        now_ms = GetTickCount();
        if (g_traytest_mode) {
            /* Strictly offline: zero bridge/device/radio calls and no timers. */
            wifi_ctrl_init(&g_ctrl, 0, GXP_TRAYTEST_STATUS_INIT_BODY, now_ms, &act);
            sync_ui_controls_only();
            return 0;
        }
        if (g_radiotest_mode) {
            /* Supervised live-radio mode: radiotest_run drives tray, bridge,
             * real OP_STATUS and OP_SCAN with strict no-mutation guards. */
            return 0;
        }

        tray_start(hwnd);
        ok = bridge_open();
        wifi_ctrl_init(&g_ctrl, ok,
                       ok ? NULL : bridge_error_message(bridge_last_error()),
                       now_ms, &act);
        SetTimer(hwnd, TIMER_TICK, TICK_INTERVAL_MS, NULL);
        execute_action(&act, now_ms);
        sync_ui_from_ctrl();

        SetFocus(g_hwnd_list);
        return 0;
    }

    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT *mis = (MEASUREITEMSTRUCT *)lParam;
        if (mis && mis->CtlID == IDC_NETLIST) {
            mis->itemHeight = (UINT)g_item_height;
            return TRUE;
        }
        break;
    }

    case WM_DRAWITEM:
        draw_network_item((const DRAWITEMSTRUCT *)lParam);
        return TRUE;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        if (mmi) {
            mmi->ptMinTrackSize.x = MIN_WIN_W;
            mmi->ptMinTrackSize.y = MIN_WIN_H;
        }
        return 0;
    }

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED && tray_available()) hide_picker(hwnd);
        if (wParam != SIZE_MINIMIZED) {
            layout_controls(hwnd);
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_POLL) {
            on_poll_timer();
            return 0;
        }
        if (wParam == TIMER_TICK) {
            on_tick_timer();
            return 0;
        }
        break;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);

        if (id == IDC_BTN_REFRESH && code == BN_CLICKED) {
            on_refresh_clicked();
            return 0;
        }
        if (id == IDC_BTN_DISCONNECT && code == BN_CLICKED) {
            on_disconnect_clicked();
            return 0;
        }
        if (id == IDC_BTN_JOIN && code == BN_CLICKED) {
            on_join_clicked();
            return 0;
        }
        if ((id == IDC_BTN_CLOSE && code == BN_CLICKED) || id == IDCANCEL) {
            SendMessageA(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (id == IDOK) {
            HWND focus = GetFocus();
            int sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
            if (focus == g_hwnd_list && sel >= 0 && sel < g_ctrl.net_count &&
                g_ctrl.nets[sel].sec == WIFI_SEC_WPA2 &&
                GetWindowTextLengthA(g_hwnd_pass) < WIFI_MIN_PASS_LEN &&
                IsWindowEnabled(g_hwnd_pass)) {
                SetFocus(g_hwnd_pass);
            } else {
                on_join_clicked();
            }
            return 0;
        }
        if (id == IDC_NETLIST && code == LBN_SELCHANGE) {
            int sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
            if (sel != g_last_sel) {
                clear_passphrase_edit();
                g_last_sel = sel;
                g_user_touched_sel = 1;
            }
            g_custom_hint_active = 0;
            update_controls_state();
            return 0;
        }
        if (id == IDC_NETLIST && code == LBN_DBLCLK) {
            int sel = (int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < g_ctrl.net_count) {
                if (g_ctrl.nets[sel].sec == WIFI_SEC_WPA2 && IsWindowEnabled(g_hwnd_pass)) {
                    SetFocus(g_hwnd_pass);
                } else if (g_ctrl.nets[sel].sec == WIFI_SEC_OPEN && IsWindowEnabled(g_hwnd_join)) {
                    on_join_clicked();
                }
            }
            return 0;
        }
        if (id == IDC_PASS_EDIT && code == EN_CHANGE) {
            if (!g_ignore_pass_change) {
                g_custom_hint_active = 0;
                update_controls_state();
            }
            return 0;
        }
        break;
    }

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            HWND f = GetFocus();
            if (f && IsChild(hwnd, f)) {
                g_saved_focus = f;
            }
        } else {
            if (g_saved_focus && IsWindow(g_saved_focus) && IsWindowEnabled(g_saved_focus)) {
                SetFocus(g_saved_focus);
            } else if (g_hwnd_list && IsWindowEnabled(g_hwnd_list)) {
                SetFocus(g_hwnd_list);
            }
        }
        return 0;

    case WM_CLOSE:
        if (tray_available()) hide_picker(hwnd);
        else DestroyWindow(hwnd);
        return 0;

    case WM_ENDSESSION:
        if (wParam) {
            shutdown_cleanup(hwnd);
        }
        return 0;

    case WM_DESTROY:
        if (g_traytest_mode || g_radiotest_mode) {
            g_test_destroyed = 1;
        }
        shutdown_cleanup(hwnd);
        g_hwnd = NULL;
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static HWND create_picker_window(void) {
    RECT work;
    int work_w, work_h;
    int win_w, win_h;
    int win_x, win_y;

    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    work_w = work.right - work.left;
    work_h = work.bottom - work.top;
    if (work_w < MIN_WIN_W) work_w = 640;
    if (work_h < MIN_WIN_H) work_h = 452;

    win_w = DEFAULT_WIN_W;
    win_h = DEFAULT_WIN_H;
    if (win_w > work_w - 8) win_w = work_w - 8;
    if (win_h > work_h - 8) win_h = work_h - 8;
    if (win_w < MIN_WIN_W) win_w = MIN_WIN_W;
    if (win_h < MIN_WIN_H) win_h = MIN_WIN_H;

    win_x = work.left + (work_w - win_w) / 2;
    win_y = work.top + (work_h - win_h) / 2;
    if (win_x < work.left) win_x = work.left;
    if (win_y < work.top) win_y = work.top;

    return CreateWindowExA(
        0,
        PICKER_CLASS_NAME,
        "Wi-Fi Networks",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        win_x, win_y, win_w, win_h,
        NULL, NULL, g_hinst, NULL);
}

static int picker_controls_check(int require_visible) {
    HWND ctrls[13];
    int i;
    ctrls[0] = g_hwnd_status;
    ctrls[1] = g_hwnd_list_label;
    ctrls[2] = g_hwnd_refresh;
    ctrls[3] = g_hwnd_hdr_sec;
    ctrls[4] = g_hwnd_hdr_sig;
    ctrls[5] = g_hwnd_hdr_ssid;
    ctrls[6] = g_hwnd_list;
    ctrls[7] = g_hwnd_hint;
    ctrls[8] = g_hwnd_pass_label;
    ctrls[9] = g_hwnd_pass;
    ctrls[10] = g_hwnd_join;
    ctrls[11] = g_hwnd_disconnect;
    ctrls[12] = g_hwnd_close;
    for (i = 0; i < 13; ++i) {
        if (!ctrls[i] || !IsWindow(ctrls[i])) return 0;
        if (require_visible && !IsWindowVisible(ctrls[i])) return 0;
    }
    return 1;
}

static int tt_create_picker(HWND *out_hwnd) {
    HWND w = create_picker_window();
    if (!w) return GXP_TRAYTEST_ERR_CREATE_WINDOW;
    *out_hwnd = w;
    return GXP_TRAYTEST_OK;
}

static int tt_verify_controls_created(void) {
    return picker_controls_check(0);
}

static int tt_verify_controls_visible(void) {
    return picker_controls_check(1);
}

static int tt_verify_offline_invariants(void) {
    if (g_ctrl.bridge_ready || g_ctrl.net_count != 0 || g_ctrl.scan_gen != 0) return 0;
    if (SendMessageA(g_hwnd_list, LB_GETCOUNT, 0, 0) != 0) return 0;
    if (GetWindowTextLengthA(g_hwnd_pass) != 0) return 0;
    if (IsWindowEnabled(g_hwnd_join)) return 0;
    if (IsWindowEnabled(g_hwnd_disconnect)) return 0;
    if (IsWindowEnabled(g_hwnd_pass)) return 0;
    if (!IsWindowEnabled(g_hwnd_close)) return 0;
    return 1;
}

static void tt_get_status_text(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if (g_hwnd_status) GetWindowTextA(g_hwnd_status, buf, cap);
}

static void tt_get_hint_text(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    buf[0] = '\0';
    if (g_hwnd_hint) GetWindowTextA(g_hwnd_hint, buf, cap);
}

static void tt_apply_picker_update(void) {
    /* Honest offline updates only: zero fake networks, RSSI, or credentials. */
    lstrcpynA(g_ctrl.status_text, GXP_TRAYTEST_STATUS_UPDATED_BODY,
              (int)sizeof(g_ctrl.status_text));
    g_ctrl.tray_mode = WIFI_TRAY_OFF;
    g_ctrl.tray_bars = WIFI_LEVEL_OFF;
    g_ctrl.tray_dbm = 0;
    sync_ui_from_ctrl();

    g_ctrl.tray_mode = WIFI_TRAY_OFFLINE;
    g_ctrl.tray_bars = WIFI_LEVEL_UNKNOWN;
    g_ctrl.tray_dbm = 0;
    set_hint_text(GXP_TRAYTEST_HINT_UPDATED, 1);
    sync_ui_from_ctrl();
}

static HWND tt_get_close_button(void) { return g_hwnd_close; }
static int tt_icon_activated(void) { return g_test_icon_activated; }
static void tt_reset_icon_activated(void) { g_test_icon_activated = 0; }
static int tt_window_destroyed(void) { return g_test_destroyed; }

/* Supervised /radiotest Win32 hooks (real picker, real tray, real bridge). */
static unsigned int rt_now_ms(void) { return (unsigned int)GetTickCount(); }
static void rt_sleep_ms(unsigned int ms) { Sleep((DWORD)ms); }

static void rt_pump_once(int *saw_quit) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0u, 0u, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            if (saw_quit) *saw_quit = 1;
            continue;
        }
        if (!g_hwnd || !IsWindow(g_hwnd) || !IsDialogMessageA(g_hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
}

static int rt_check_explorer(void) {
    HWND tray = FindWindowA("Shell_TrayWnd", NULL);
    HWND notify;
    if (!tray || !IsWindow(tray) || !IsWindowVisible(tray)) {
        return GXP_RADIOTEST_ERR_NO_SHELL_TRAY;
    }
    notify = FindWindowExA(tray, NULL, "TrayNotifyWnd", NULL);
    if (!notify || !IsWindow(notify)) {
        return GXP_RADIOTEST_ERR_NO_TRAY_NOTIFY;
    }
    return GXP_RADIOTEST_OK;
}

static int rt_create_picker(void) {
    HWND w = create_picker_window();
    if (!w) return GXP_RADIOTEST_ERR_CREATE_WINDOW;
    g_radio_saved_hwnd = w;
    return GXP_RADIOTEST_OK;
}

static int rt_is_window_alive(void) {
    return (g_hwnd && IsWindow(g_hwnd)) ? 1 : 0;
}

static int rt_is_window_visible(void) {
    return (g_hwnd && IsWindowVisible(g_hwnd)) ? 1 : 0;
}

static int rt_is_window_iconic(void) {
    return (g_hwnd && IsIconic(g_hwnd)) ? 1 : 0;
}

static int rt_verify_picker_geometry(void) {
    RECT rc;
    secure_zero(&rc, sizeof(rc));
    if (!g_hwnd || !GetClientRect(g_hwnd, &rc)) return 0;
    return ((rc.right - rc.left) >= 300 && (rc.bottom - rc.top) >= 200) ? 1 : 0;
}

static void rt_tray_start(void) {
    if (g_hwnd) tray_start(g_hwnd);
}

static int rt_tray_probe_after_delete(void) {
    return tray_probe_after_delete(g_radio_saved_hwnd);
}

static int rt_start_initial_status(void) {
    WifiAction act;
    DWORD now_ms = GetTickCount();

    g_radio_last_poll_res = WIFI_POLL_PENDING;
    secure_zero(g_radio_last_scan_status, sizeof(g_radio_last_scan_status));
    wifi_ctrl_init(&g_ctrl, 1, NULL, now_ms, &act);
    g_ctrl.startup_scan_pending = 0;
    g_ctrl.status_timer_armed = 0;
    execute_action(&act, now_ms);
    sync_ui_from_ctrl();
    return (g_ctrl.active_op == WIFI_OP_STATUS) ? 1 : 0;
}

static int rt_start_status(void) {
    WifiAction act;
    DWORD now_ms = GetTickCount();

    if (!g_ctrl.bridge_ready || g_ctrl.active_op != WIFI_OP_NONE) return 0;
    secure_zero(&act, sizeof(act));
    act.kind = WIFI_ACT_SEND_OP;
    act.op = WIFI_OP_STATUS;
    act.is_auto = 1;
    g_radio_last_poll_res = WIFI_POLL_PENDING;
    execute_action(&act, now_ms);
    sync_ui_from_ctrl();
    return (g_ctrl.active_op == WIFI_OP_STATUS) ? 1 : 0;
}

static int rt_start_scan(void) {
    if (!g_hwnd || !g_hwnd_refresh || !g_ctrl.bridge_ready ||
        g_ctrl.active_op != WIFI_OP_NONE) {
        return 0;
    }
    g_radio_last_poll_res = WIFI_POLL_PENDING;
    secure_zero(g_radio_last_scan_status, sizeof(g_radio_last_scan_status));
    SendMessageA(g_hwnd, WM_COMMAND,
                 MAKEWPARAM((WORD)IDC_BTN_REFRESH, BN_CLICKED),
                 (LPARAM)g_hwnd_refresh);
    return (g_ctrl.active_op == WIFI_OP_SCAN) ? 1 : 0;
}

static int rt_active_op(void) { return g_ctrl.active_op; }
static int rt_last_poll_res(void) { return g_radio_last_poll_res; }

static void rt_get_last_scan_status(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    lstrcpynA(buf, g_radio_last_scan_status, cap);
}

static const WifiController *rt_ctrl(void) { return &g_ctrl; }

static int rt_post_tray_activate(void) {
    if (!g_hwnd) return 0;
    return PostMessageA(g_hwnd, WM_WIFI_ICON, 1u, (LPARAM)WM_LBUTTONUP) ? 1 : 0;
}

static void rt_repaint_picker(void) {
    if (!g_hwnd) return;
    InvalidateRect(g_hwnd, NULL, TRUE);
    UpdateWindow(g_hwnd);
}

static int rt_verify_pre_scan_ui(void) {
    char buf[320];
    int ok;

    if (!g_hwnd_status || !g_hwnd_pass || !g_hwnd_join ||
        !g_hwnd_disconnect || !g_hwnd_refresh || !g_hwnd_close) {
        return 0;
    }
    buf[0] = '\0';
    GetWindowTextA(g_hwnd_status, buf, (int)sizeof(buf));
    ok = str_starts_with(buf, "Status: Connected");
    secure_zero(buf, sizeof(buf));
    if (!ok) return 0;
    if (GetWindowTextLengthA(g_hwnd_pass) != 0) return 0;
    if (IsWindowEnabled(g_hwnd_join)) return 0;
    if (!IsWindowEnabled(g_hwnd_disconnect)) return 0;
    if (!IsWindowEnabled(g_hwnd_refresh)) return 0;
    if (!IsWindowEnabled(g_hwnd_close)) return 0;
    return 1;
}

static int rt_list_count(void) {
    if (!g_hwnd_list) return -1;
    return (int)SendMessageA(g_hwnd_list, LB_GETCOUNT, 0, 0);
}

static int rt_select_list_row(int index, const char *expected_ssid) {
    char row_buf[WIFI_MAX_SSID_BUF];
    LRESULT text_len;
    int match;

    if (!g_hwnd || !g_hwnd_list || !expected_ssid || index < 0) return 0;
    SendMessageA(g_hwnd_list, LB_SETCURSEL, (WPARAM)index, 0);
    if ((int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0) != index) return 0;

    text_len = SendMessageA(g_hwnd_list, LB_GETTEXTLEN, (WPARAM)index, 0);
    if (text_len <= 0 || text_len >= (LRESULT)sizeof(row_buf)) return 0;

    secure_zero(row_buf, sizeof(row_buf));
    if (SendMessageA(g_hwnd_list, LB_GETTEXT, (WPARAM)index, (LPARAM)row_buf) == LB_ERR) {
        secure_zero(row_buf, sizeof(row_buf));
        return 0;
    }
    match = (lstrcmpA(row_buf, expected_ssid) == 0) ? 1 : 0;
    secure_zero(row_buf, sizeof(row_buf));
    if (!match) return 0;

    SendMessageA(g_hwnd, WM_COMMAND,
                 MAKEWPARAM((WORD)IDC_NETLIST, LBN_SELCHANGE),
                 (LPARAM)g_hwnd_list);
    InvalidateRect(g_hwnd_list, NULL, TRUE);
    UpdateWindow(g_hwnd);
    return 1;
}

static int rt_verify_post_select_ui(int expected_index) {
    char buf[320];
    int ok;

    if (!g_hwnd_list || !g_hwnd_status || !g_hwnd_hint ||
        !g_hwnd_pass || !g_hwnd_join || !g_hwnd_disconnect || !g_hwnd_close) {
        return 0;
    }
    if ((int)SendMessageA(g_hwnd_list, LB_GETCURSEL, 0, 0) != expected_index) return 0;

    buf[0] = '\0';
    GetWindowTextA(g_hwnd_status, buf, (int)sizeof(buf));
    ok = str_starts_with(buf, "Status: Connected");
    secure_zero(buf, sizeof(buf));
    if (!ok) return 0;

    buf[0] = '\0';
    GetWindowTextA(g_hwnd_hint, buf, (int)sizeof(buf));
    ok = str_starts_with(buf, "Connected to ");
    secure_zero(buf, sizeof(buf));
    if (!ok) return 0;

    if (GetWindowTextLengthA(g_hwnd_pass) != 0) return 0;
    if (IsWindowEnabled(g_hwnd_join)) return 0;
    if (!IsWindowEnabled(g_hwnd_disconnect)) return 0;
    if (!IsWindowEnabled(g_hwnd_close)) return 0;
    return 1;
}

static int rt_mutation_attempts(void) { return g_radio_blocked_mutations; }

static void rt_click_close(void) {
    if (!g_hwnd || !g_hwnd_close) return;
    SendMessageA(g_hwnd, WM_COMMAND,
                 MAKEWPARAM((WORD)IDC_BTN_CLOSE, BN_CLICKED),
                 (LPARAM)g_hwnd_close);
}

static void rt_destroy_picker(void) {
    if (g_hwnd && IsWindow(g_hwnd)) {
        DestroyWindow(g_hwnd);
    }
}

void WinMainCRTStartup(void) {
    WNDCLASSA wc;
    MSG msg;
    HWND hwnd;
    int cmd_mode;

    cmd_mode = traytest_parse_cmdline(GetCommandLineA());
    if (cmd_mode == GXP_CMD_INVALID) {
        ExitProcess(GXP_TRAYTEST_ERR_ARGS);
    }

    if (cmd_mode == GXP_CMD_RADIOTEST) {
        RadioTestHooks hooks;
        int rc;

        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        g_instance_mutex = CreateMutexA(NULL, FALSE, PICKER_MUTEX_NAME);
        if (!g_instance_mutex) {
            ExitProcess(GXP_RADIOTEST_ERR_MUTEX_CREATE);
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS ||
            FindWindowA(PICKER_CLASS_NAME, NULL) != NULL) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_RADIOTEST_ERR_ALREADY_RUNNING);
        }

        g_hinst = GetModuleHandleA(NULL);
        if (!g_hinst) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_RADIOTEST_ERR_STARTUP);
        }

        g_radiotest_mode = 1;
        g_test_icon_activated = 0;
        g_test_destroyed = 0;
        g_radio_last_poll_res = WIFI_POLL_PENDING;
        g_radio_blocked_mutations = 0;
        g_radio_saved_hwnd = NULL;
        secure_zero(g_radio_last_scan_status, sizeof(g_radio_last_scan_status));

        secure_zero(&wc, sizeof(wc));
        wc.lpfnWndProc = picker_wndproc;
        wc.hInstance = g_hinst;
        wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = PICKER_CLASS_NAME;

        if (!RegisterClassA(&wc)) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_RADIOTEST_ERR_REGISTER_CLASS);
        }

        hooks.now_ms = rt_now_ms;
        hooks.sleep_ms = rt_sleep_ms;
        hooks.pump_once = rt_pump_once;
        hooks.check_explorer = rt_check_explorer;
        hooks.create_picker = rt_create_picker;
        hooks.verify_controls_created = tt_verify_controls_created;
        hooks.verify_controls_visible = tt_verify_controls_visible;
        hooks.is_window_alive = rt_is_window_alive;
        hooks.is_window_visible = rt_is_window_visible;
        hooks.is_window_iconic = rt_is_window_iconic;
        hooks.verify_picker_geometry = rt_verify_picker_geometry;
        hooks.tray_start = rt_tray_start;
        hooks.tray_is_present = tray_is_present;
        hooks.tray_has_icon = tray_has_icon;
        hooks.tray_icon_matches = tray_icon_matches;
        hooks.tray_current_level = tray_current_level;
        hooks.tray_current_dbm = tray_current_dbm;
        hooks.tray_add_count = tray_add_count;
        hooks.tray_modify_count = tray_modify_count;
        hooks.tray_available = tray_available;
        hooks.tray_last_delete_ok = tray_last_delete_ok;
        hooks.tray_current_tip = tray_current_tip;
        hooks.tray_stop = tray_stop;
        hooks.tray_probe_after_delete = rt_tray_probe_after_delete;
        hooks.bridge_open = bridge_open;
        hooks.bridge_last_error = bridge_last_error;
        hooks.bridge_close = bridge_close;
        hooks.start_initial_status = rt_start_initial_status;
        hooks.start_status = rt_start_status;
        hooks.start_scan = rt_start_scan;
        hooks.active_op = rt_active_op;
        hooks.last_poll_res = rt_last_poll_res;
        hooks.get_last_scan_status = rt_get_last_scan_status;
        hooks.ctrl = rt_ctrl;
        hooks.wifi_bars_for_dbm = wifi_bars;
        hooks.post_tray_activate = rt_post_tray_activate;
        hooks.icon_activated = tt_icon_activated;
        hooks.reset_icon_activated = tt_reset_icon_activated;
        hooks.repaint_picker = rt_repaint_picker;
        hooks.verify_pre_scan_ui = rt_verify_pre_scan_ui;
        hooks.list_count = rt_list_count;
        hooks.select_list_row = rt_select_list_row;
        hooks.verify_post_select_ui = rt_verify_post_select_ui;
        hooks.mutation_attempts = rt_mutation_attempts;
        hooks.click_close = rt_click_close;
        hooks.destroy_picker = rt_destroy_picker;
        hooks.window_destroyed = tt_window_destroyed;

        rc = radiotest_run(&hooks);
        CloseHandle(g_instance_mutex);
        ExitProcess((UINT)rc);
    }

    if (cmd_mode == GXP_CMD_TRAYTEST) {
        TrayTestHooks hooks;
        int rc;

        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        g_instance_mutex = CreateMutexA(NULL, FALSE, PICKER_MUTEX_NAME);
        if (!g_instance_mutex) {
            ExitProcess(GXP_TRAYTEST_ERR_MUTEX_CREATE);
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS ||
            FindWindowA(PICKER_CLASS_NAME, NULL) != NULL) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_TRAYTEST_ERR_ALREADY_RUNNING);
        }

        g_hinst = GetModuleHandleA(NULL);
        if (!g_hinst) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_TRAYTEST_ERR_STARTUP);
        }

        g_traytest_mode = 1;
        g_test_icon_activated = 0;
        g_test_destroyed = 0;

        secure_zero(&wc, sizeof(wc));
        wc.lpfnWndProc = picker_wndproc;
        wc.hInstance = g_hinst;
        wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = PICKER_CLASS_NAME;

        if (!RegisterClassA(&wc)) {
            CloseHandle(g_instance_mutex);
            ExitProcess(GXP_TRAYTEST_ERR_REGISTER_CLASS);
        }

        hooks.close_cmd_id = IDC_BTN_CLOSE;
        hooks.create_picker = tt_create_picker;
        hooks.verify_controls_created = tt_verify_controls_created;
        hooks.verify_controls_visible = tt_verify_controls_visible;
        hooks.verify_offline_invariants = tt_verify_offline_invariants;
        hooks.get_status_text = tt_get_status_text;
        hooks.get_hint_text = tt_get_hint_text;
        hooks.apply_picker_update = tt_apply_picker_update;
        hooks.get_close_button = tt_get_close_button;
        hooks.icon_activated = tt_icon_activated;
        hooks.reset_icon_activated = tt_reset_icon_activated;
        hooks.window_destroyed = tt_window_destroyed;

        rc = traytest_run(&hooks);
        CloseHandle(g_instance_mutex);
        ExitProcess((UINT)rc);
    }

    g_instance_mutex = CreateMutexA(NULL, FALSE, PICKER_MUTEX_NAME);
    if (g_instance_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        hwnd = FindWindowA(PICKER_CLASS_NAME, NULL);
        if (hwnd) {
            PostMessageA(hwnd, WM_WIFI_SHOW, 0, 0);
        }
        CloseHandle(g_instance_mutex);
        ExitProcess(0);
    }

    hwnd = FindWindowA(PICKER_CLASS_NAME, NULL);
    if (hwnd) {
        PostMessageA(hwnd, WM_WIFI_SHOW, 0, 0);
        if (g_instance_mutex) CloseHandle(g_instance_mutex);
        ExitProcess(0);
    }

    g_hinst = GetModuleHandleA(NULL);

    secure_zero(&wc, sizeof(wc));
    wc.lpfnWndProc = picker_wndproc;
    wc.hInstance = g_hinst;
    wc.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = PICKER_CLASS_NAME;

    if (!RegisterClassA(&wc)) {
        if (g_instance_mutex) CloseHandle(g_instance_mutex);
        ExitProcess(1);
    }

    hwnd = create_picker_window();
    if (!hwnd) {
        if (g_instance_mutex) CloseHandle(g_instance_mutex);
        ExitProcess(1);
    }

    if (cmd_mode != GXP_CMD_TRAY || !tray_available()) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
        if (g_hwnd_list) {
            SetFocus(g_hwnd_list);
        }
    }

    secure_zero(&msg, sizeof(msg));
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageA(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    if (g_instance_mutex) CloseHandle(g_instance_mutex);
    ExitProcess((UINT)msg.wParam);
}
