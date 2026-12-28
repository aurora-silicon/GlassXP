/*
 * Offline real-Explorer tray & picker self-test for Windows 2000 SP4 and
 * Windows XP SP3 lab sessions (GXPWIFI.EXE /traytest).
 *
 * Nonintrusive design:
 * - Standard public Win32 & Shell_NotifyIconA APIs only (NT 5.0 floor).
 * - Zero cross-process memory operations, zero Explorer internal manipulation.
 * - Zero radio operations, zero bridge/device access, zero fake data,
 *   zero credentials, zero snapshots or disk/registry writes.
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
#include <shellapi.h>
#include "tray.h"
#include "traytest.h"
#include "radiotest.h"

#define TRAY_SHELL_WAIT_MS    2000u
#define TRAY_SYNC_WAIT_MS     1500u
#define TRAY_ACTIVATE_WAIT_MS 1500u
#define TRAY_QUIT_WAIT_MS     2000u

static void zero_mem(void *ptr, unsigned int len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

int traytest_parse_cmdline(const char *cmdline) {
    return radiotest_parse_cmdline(cmdline);
}

static void pump_once(HWND hwnd, int *saw_quit) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0u, 0u, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            if (saw_quit) *saw_quit = 1;
            continue;
        }
        if (!hwnd || !IsWindow(hwnd) || !IsDialogMessageA(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
}

static void pump_brief(HWND hwnd, DWORD ms, int *saw_quit) {
    DWORD start = GetTickCount();
    pump_once(hwnd, saw_quit);
    while ((DWORD)(GetTickCount() - start) < ms) {
        Sleep(10u);
        pump_once(hwnd, saw_quit);
    }
}

static int wait_for_visible_explorer(void) {
    DWORD start = GetTickCount();
    DWORD stable_since = start;
    HWND tray = NULL;
    HWND notify = NULL;
    HWND last_notify = NULL;

    for (;;) {
        tray = FindWindowA("Shell_TrayWnd", NULL);
        if (tray && IsWindow(tray) && IsWindowVisible(tray)) {
            notify = FindWindowExA(tray, NULL, "TrayNotifyWnd", NULL);
            if (notify && IsWindow(notify) &&
                SendMessageTimeoutA(notify, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 250u, NULL)) {
                /* XP can still replace TrayNotifyWnd during logon. Require
                 * the same responsive window before the single NIM_ADD. */
                if (last_notify != notify) stable_since = GetTickCount();
                else if ((DWORD)(GetTickCount() - stable_since) >= 500u)
                    return GXP_TRAYTEST_OK;
                last_notify = notify;
            } else {
                last_notify = NULL;
            }
        } else {
            last_notify = NULL;
        }
        if ((DWORD)(GetTickCount() - start) >= TRAY_SHELL_WAIT_MS) break;
        Sleep(100u);
    }

    if (!tray || !IsWindow(tray) || !IsWindowVisible(tray)) {
        return GXP_TRAYTEST_ERR_NO_SHELL_TRAY;
    }
    return GXP_TRAYTEST_ERR_NO_TRAY_NOTIFY;
}

int traytest_run(const TrayTestHooks *hooks) {
    HWND hwnd = NULL;
    HWND saved_hwnd = NULL;
    HWND close_btn = NULL;
    RECT rc, wrc, btn_before, btn_after, btn_restored;
    NOTIFYICONDATAA probe_nid;
    char text_buf[320];
    int saw_quit = 0;
    int rc_code = GXP_TRAYTEST_OK;
    int mod_before;
    int orig_w, orig_h, new_w;
    DWORD start;

    if (!hooks || !hooks->create_picker || !hooks->verify_controls_created ||
        !hooks->verify_controls_visible || !hooks->verify_offline_invariants ||
        !hooks->get_status_text || !hooks->get_hint_text ||
        !hooks->apply_picker_update || !hooks->get_close_button ||
        !hooks->icon_activated || !hooks->reset_icon_activated ||
        !hooks->window_destroyed) {
        return GXP_TRAYTEST_ERR_STARTUP;
    }

    /* Phase 0: Require a live visible Explorer taskbar and notification area */
    rc_code = wait_for_visible_explorer();
    if (rc_code != GXP_TRAYTEST_OK) {
        goto cleanup;
    }

    /* Phase 1: Create real picker window (hidden, zero bridge/radio access) */
    rc_code = hooks->create_picker(&hwnd);
    if (rc_code != GXP_TRAYTEST_OK) {
        goto cleanup;
    }
    if (!hwnd || !IsWindow(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_CREATE_WINDOW;
        goto cleanup;
    }
    if (!hooks->verify_controls_created()) {
        rc_code = GXP_TRAYTEST_ERR_CHILD_CONTROLS;
        goto cleanup;
    }
    if (IsWindowVisible(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_VISIBLE_BEFORE_ADD;
        goto cleanup;
    }

    /* Exercise actual Shell_NotifyIconA(NIM_ADD) and verify Explorer ack */
    tray_start(hwnd);
    if (!tray_has_icon(WIFI_UNKNOWN)) {
        rc_code = GXP_TRAYTEST_ERR_CREATE_ICON_INIT;
        goto cleanup;
    }
    if (tray_add_count() != 1 || !tray_is_present()) {
        rc_code = GXP_TRAYTEST_ERR_NIM_ADD_FAILED;
        goto cleanup;
    }
    mod_before = tray_modify_count();
    if (!tray_available() || tray_modify_count() != mod_before + 1 || tray_add_count() != 1) {
        rc_code = GXP_TRAYTEST_ERR_TRAY_ACK_ADD;
        goto cleanup;
    }
    pump_brief(hwnd, 40u, &saw_quit);
    if (IsWindowVisible(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_VISIBLE_AFTER_ADD;
        goto cleanup;
    }

    /* Phase 2: Exercise tray callback activation -> opening the picker */
    hooks->reset_icon_activated();
    if (!PostMessageA(hwnd, WM_WIFI_ICON, 1u, (LPARAM)WM_LBUTTONUP)) {
        rc_code = GXP_TRAYTEST_ERR_ACTIVATE_POST;
        goto cleanup;
    }
    start = GetTickCount();
    while (!hooks->icon_activated() &&
           (DWORD)(GetTickCount() - start) < TRAY_ACTIVATE_WAIT_MS) {
        pump_once(hwnd, &saw_quit);
        if (hooks->icon_activated()) break;
        Sleep(10u);
    }
    if (!hooks->icon_activated()) {
        rc_code = GXP_TRAYTEST_ERR_ACTIVATE_TIMEOUT;
        goto cleanup;
    }

    UpdateWindow(hwnd);
    pump_brief(hwnd, 60u, &saw_quit);

    if (!IsWindowVisible(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_PICKER_NOT_VISIBLE;
        goto cleanup;
    }
    if (IsIconic(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_PICKER_ICONIC;
        goto cleanup;
    }
    zero_mem(&rc, (unsigned int)sizeof(rc));
    if (!GetClientRect(hwnd, &rc) ||
        (rc.right - rc.left) < 300 || (rc.bottom - rc.top) < 200) {
        rc_code = GXP_TRAYTEST_ERR_PICKER_GEOMETRY;
        goto cleanup;
    }
    if (!hooks->verify_controls_visible()) {
        rc_code = GXP_TRAYTEST_ERR_CONTROLS_NOT_VISIBLE;
        goto cleanup;
    }
    if (!hooks->verify_offline_invariants()) {
        rc_code = GXP_TRAYTEST_ERR_OFFLINE_INVARIANTS;
        goto cleanup;
    }
    text_buf[0] = '\0';
    hooks->get_status_text(text_buf, (int)sizeof(text_buf));
    if (lstrcmpA(text_buf, GXP_TRAYTEST_STATUS_INIT_FULL) != 0) {
        rc_code = GXP_TRAYTEST_ERR_INITIAL_STATUS;
        goto cleanup;
    }

    /* Phase 3: Exercise honest offline picker & Shell_NotifyIconA(NIM_MODIFY) updates */
    mod_before = tray_modify_count();
    hooks->apply_picker_update();
    UpdateWindow(hwnd);
    pump_brief(hwnd, 40u, &saw_quit);

    if (!tray_has_icon(WIFI_OFF)) {
        rc_code = GXP_TRAYTEST_ERR_CREATE_ICON_OFF;
        goto cleanup;
    }
    if (tray_modify_count() != mod_before + 2 || tray_add_count() != 1 || !tray_is_present()) {
        rc_code = GXP_TRAYTEST_ERR_NIM_MODIFY_FAILED;
        goto cleanup;
    }

    text_buf[0] = '\0';
    hooks->get_status_text(text_buf, (int)sizeof(text_buf));
    if (lstrcmpA(text_buf, GXP_TRAYTEST_STATUS_UPDATED_FULL) != 0) {
        rc_code = GXP_TRAYTEST_ERR_STATUS_UPDATE;
        goto cleanup;
    }
    text_buf[0] = '\0';
    hooks->get_hint_text(text_buf, (int)sizeof(text_buf));
    if (lstrcmpA(text_buf, GXP_TRAYTEST_HINT_UPDATED) != 0) {
        rc_code = GXP_TRAYTEST_ERR_HINT_UPDATE;
        goto cleanup;
    }

    close_btn = hooks->get_close_button();
    zero_mem(&wrc, (unsigned int)sizeof(wrc));
    zero_mem(&btn_before, (unsigned int)sizeof(btn_before));
    zero_mem(&btn_after, (unsigned int)sizeof(btn_after));
    zero_mem(&btn_restored, (unsigned int)sizeof(btn_restored));
    if (!close_btn || !GetWindowRect(hwnd, &wrc) || !GetWindowRect(close_btn, &btn_before)) {
        rc_code = GXP_TRAYTEST_ERR_RESIZE_LAYOUT;
        goto cleanup;
    }
    orig_w = (int)(wrc.right - wrc.left);
    orig_h = (int)(wrc.bottom - wrc.top);
    new_w = (orig_w >= 504) ? (orig_w - 24) : (orig_w + 24);
    MoveWindow(hwnd, (int)wrc.left, (int)wrc.top, new_w, orig_h, TRUE);
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    pump_brief(hwnd, 40u, &saw_quit);
    if (!GetWindowRect(close_btn, &btn_after) || btn_after.left == btn_before.left) {
        rc_code = GXP_TRAYTEST_ERR_RESIZE_LAYOUT;
        goto cleanup;
    }
    MoveWindow(hwnd, (int)wrc.left, (int)wrc.top, orig_w, orig_h, TRUE);
    InvalidateRect(hwnd, NULL, TRUE);
    UpdateWindow(hwnd);
    pump_brief(hwnd, 40u, &saw_quit);
    if (!GetWindowRect(close_btn, &btn_restored) || btn_restored.left != btn_before.left) {
        rc_code = GXP_TRAYTEST_ERR_RESIZE_LAYOUT;
        goto cleanup;
    }
    if (!hooks->verify_offline_invariants()) {
        rc_code = GXP_TRAYTEST_ERR_OFFLINE_AFTER_UPDATE;
        goto cleanup;
    }

    /* Phase 4: Exercise closing the picker (Close button -> WM_CLOSE -> hide to tray) */
    SendMessageA(hwnd, WM_COMMAND,
                 MAKEWPARAM((WORD)hooks->close_cmd_id, BN_CLICKED),
                 (LPARAM)close_btn);
    start = GetTickCount();
    while (IsWindow(hwnd) && IsWindowVisible(hwnd) &&
           (DWORD)(GetTickCount() - start) < TRAY_SYNC_WAIT_MS) {
        pump_once(hwnd, &saw_quit);
        if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) break;
        Sleep(10u);
    }
    if (!IsWindow(hwnd) || hooks->window_destroyed()) {
        rc_code = GXP_TRAYTEST_ERR_CLOSE_DESTROYED;
        goto cleanup;
    }
    if (IsWindowVisible(hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_CLOSE_STILL_VISIBLE;
        goto cleanup;
    }
    mod_before = tray_modify_count();
    if (!tray_available() || tray_modify_count() != mod_before + 1 || tray_add_count() != 1) {
        rc_code = GXP_TRAYTEST_ERR_ICON_LOST_CLOSE;
        goto cleanup;
    }

    /* Phase 5: Final teardown & removal from real Explorer (Shell_NotifyIconA NIM_DELETE) */
    saved_hwnd = hwnd;
    hwnd = NULL;
    DestroyWindow(saved_hwnd);
    start = GetTickCount();
    while (!saw_quit && (DWORD)(GetTickCount() - start) < TRAY_QUIT_WAIT_MS) {
        pump_once(NULL, &saw_quit);
        if (saw_quit) break;
        Sleep(10u);
    }
    if (!hooks->window_destroyed() || IsWindow(saved_hwnd)) {
        rc_code = GXP_TRAYTEST_ERR_DESTROY_FAILED;
        goto cleanup;
    }
    if (!saw_quit) {
        rc_code = GXP_TRAYTEST_ERR_QUIT_TIMEOUT;
        goto cleanup;
    }
    if (!tray_last_delete_ok() || tray_is_present()) {
        rc_code = GXP_TRAYTEST_ERR_NIM_DELETE_FAILED;
        goto cleanup;
    }

    /* Confirm real Explorer rejects NIM_MODIFY for the deleted (saved_hwnd, uID=1) icon. */
    zero_mem(&probe_nid, (unsigned int)sizeof(probe_nid));
    probe_nid.cbSize = NOTIFYICONDATAA_V1_SIZE;
    probe_nid.hWnd = saved_hwnd;
    probe_nid.uID = 1u;
    probe_nid.uFlags = NIF_TIP;
    if (Shell_NotifyIconA(NIM_MODIFY, &probe_nid)) {
        Shell_NotifyIconA(NIM_DELETE, &probe_nid);
        rc_code = GXP_TRAYTEST_ERR_ICON_STILL_PRESENT;
        goto cleanup;
    }

    rc_code = GXP_TRAYTEST_OK;

cleanup:
    if (hwnd && IsWindow(hwnd)) {
        DestroyWindow(hwnd);
        pump_brief(NULL, 50u, &saw_quit);
    }
    if (tray_is_present()) {
        tray_stop();
    }
    return rc_code;
}
