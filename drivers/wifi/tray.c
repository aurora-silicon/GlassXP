/*
 * Windows 2000 SP4 / Windows XP SP3 notification area tray icon and signal bars.
 * Uses NOTIFYICONDATAA_V1_SIZE (88 bytes) for universal Shell32 5.0/6.0 support.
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

typedef char gxp_wifi_check_nid_v1[(NOTIFYICONDATAA_V1_SIZE == 88u) ? 1 : -1];

static NOTIFYICONDATAA icon;
static HICON shapes[WIFI_UNKNOWN + 1];
static int present;
static int current_level = -1;
static int current_dbm;
static UINT recreated;
static int add_count;
static int modify_count;
static int last_delete_ok;

int wifi_bars(int dbm) {
    if (dbm < -127 || dbm >= 0) return WIFI_UNKNOWN;
    if (dbm >= -55) return 4;
    if (dbm >= -67) return 3;
    if (dbm >= -75) return 2;
    return 1;
}

void wifi_draw_bars(HDC dc, int left, int bottom, int level, COLORREF color) {
    HBRUSH brush;
    RECT r;
    int i;
    if (level < 1 || level > 4) return;
    brush = CreateSolidBrush(color);
    if (!brush) return;
    for (i = 0; i < 4; ++i) {
        r.left = left + 5 * i;
        r.right = r.left + 4;
        r.bottom = bottom;
        r.top = bottom - 4 - 3 * i;
        if (i < level) FillRect(dc, &r, brush);
        else FrameRect(dc, &r, brush);
    }
    DeleteObject(brush);
}

/* Monochrome 16x16 icon stays sharp across 16-color VGA, Classic, and Luna trays. */
static HICON make_icon(int level) {
    BYTE mask[32], pixels[32];
    int x, y;
    for (y = 0; y < 32; ++y) { mask[y] = 255; pixels[y] = 0; }
    for (x = 0; x < 16; ++x) {
        int bar = x / 4;
        int top = 11 - bar * 3;
        for (y = 0; y < 16; ++y) {
            int idx = 2 * y + x / 8;
            BYTE bit = (BYTE)(0x80u >> (x & 7));
            if (level == WIFI_OFF && x < 8 && y < 8 &&
                (x == y || x + y == 7)) {
                mask[idx] &= (BYTE)~bit;
            } else if (y >= top && y <= 14 && x % 4 != 3) {
                mask[idx] &= (BYTE)~bit;
                if ((bar >= level || level == WIFI_UNKNOWN) &&
                    x % 4 == 1 && y > top && y < 14)
                    pixels[idx] |= bit;
            }
        }
    }
    return CreateIcon(GetModuleHandleA(NULL), 16, 16, 1, 1, mask, pixels);
}

static void publish(void) {
    if (!icon.hIcon) return;
    if (present) {
        if (Shell_NotifyIconA(NIM_MODIFY, &icon)) {
            ++modify_count;
            return;
        }
    }
    if (Shell_NotifyIconA(NIM_ADD, &icon)) {
        present = 1;
        ++add_count;
    } else {
        present = 0;
    }
}

/* Only signal strength and link state go into the tooltip (never SSID). */
void tray_update_state(int level, int dbm, const char *state_tip) {
    char tip[64];
    if (level < 0 || level > WIFI_UNKNOWN) level = WIFI_UNKNOWN;
    if (!shapes[level]) shapes[level] = make_icon(level);
    if (!shapes[level]) {
        current_level = -1;
        current_dbm = 0;
        return;
    }
    if (state_tip && state_tip[0]) {
        lstrcpynA(tip, state_tip, (int)sizeof(tip));
    } else if (level == WIFI_OFF) {
        lstrcpynA(tip, "Wi-Fi - Not connected", (int)sizeof(tip));
    } else if (level == WIFI_UNKNOWN) {
        lstrcpynA(tip, "Wi-Fi - Signal unavailable", (int)sizeof(tip));
    } else {
        wsprintfA(tip, "Wi-Fi - Connected (%d/4 bars, %d dBm)", level, dbm);
    }
    if (present && shapes[level] == icon.hIcon && !lstrcmpA(tip, icon.szTip)) {
        current_level = level;
        current_dbm = dbm;
        return;
    }
    icon.hIcon = shapes[level];
    lstrcpynA(icon.szTip, tip, 64);
    publish();
    if (present) {
        current_level = level;
        current_dbm = dbm;
    } else {
        current_level = -1;
        current_dbm = 0;
    }
}

void tray_update(int level, int dbm) {
    tray_update_state(level, dbm, NULL);
}

void tray_start(HWND window) {
    recreated = RegisterWindowMessageA("TaskbarCreated");
    add_count = 0;
    modify_count = 0;
    last_delete_ok = 0;
    present = 0;
    current_level = -1;
    current_dbm = 0;
    icon.cbSize = NOTIFYICONDATAA_V1_SIZE;
    icon.hWnd = window;
    icon.uID = 1;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = WM_WIFI_ICON;
    icon.hIcon = NULL;
    icon.szTip[0] = '\0';
    tray_update(WIFI_UNKNOWN, 0);
}

int tray_available(void) {
    publish();
    if (!present) {
        current_level = -1;
        current_dbm = 0;
    }
    return present;
}

void tray_stop(void) {
    int i;
    last_delete_ok = 0;
    if (present) {
        last_delete_ok = Shell_NotifyIconA(NIM_DELETE, &icon) ? 1 : 0;
    }
    present = 0;
    current_level = -1;
    current_dbm = 0;
    icon.hIcon = NULL;
    icon.szTip[0] = '\0';
    for (i = 0; i <= WIFI_UNKNOWN; ++i) {
        if (shapes[i]) {
            DestroyIcon(shapes[i]);
            shapes[i] = NULL;
        }
    }
}

int tray_is_present(void) {
    return present;
}

int tray_has_icon(int level) {
    if (level < 0 || level > WIFI_UNKNOWN) return 0;
    return shapes[level] ? 1 : 0;
}

int tray_icon_matches(int level) {
    if (!present || level < 0 || level > WIFI_UNKNOWN) return 0;
    return (shapes[level] && icon.hIcon == shapes[level] &&
            current_level == level)
               ? 1
               : 0;
}

int tray_current_level(void) {
    return present ? current_level : -1;
}

int tray_current_dbm(void) {
    return present ? current_dbm : 0;
}

void tray_current_tip(char *buf, int cap) {
    if (!buf || cap <= 0) return;
    lstrcpynA(buf, present ? icon.szTip : "", cap);
}

int tray_add_count(void) {
    return add_count;
}

int tray_modify_count(void) {
    return modify_count;
}

int tray_last_delete_ok(void) {
    return last_delete_ok;
}

int tray_probe_after_delete(HWND saved_hwnd) {
    NOTIFYICONDATAA probe_nid;
    volatile unsigned char *p = (volatile unsigned char *)&probe_nid;
    unsigned int n = (unsigned int)sizeof(probe_nid);
    while (n > 0u) {
        *p++ = 0u;
        --n;
    }
    probe_nid.cbSize = NOTIFYICONDATAA_V1_SIZE;
    probe_nid.hWnd = saved_hwnd;
    probe_nid.uID = 1u;
    probe_nid.uFlags = NIF_TIP;
    if (Shell_NotifyIconA(NIM_MODIFY, &probe_nid)) {
        Shell_NotifyIconA(NIM_DELETE, &probe_nid);
        return 1;
    }
    return 0;
}

int tray_message(HWND window, UINT message, LPARAM event) {
    if (recreated && message == recreated) {
        present = 0;
        publish();
        return 1;
    }
    if (message == WM_WIFI_SHOW ||
        (message == WM_WIFI_ICON &&
         (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK))) {
        ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(window);
        return 1;
    }
    if (message == WM_WIFI_ICON && event == WM_RBUTTONUP) {
        HMENU menu = CreatePopupMenu();
        POINT pt;
        int choice;
        if (!menu) return 1;
        AppendMenuA(menu, MF_STRING, 1, "&Wi-Fi Networks...");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING, 2, "E&xit picker");
        GetCursorPos(&pt);
        SetForegroundWindow(window);
        choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                pt.x, pt.y, 0, window, NULL);
        DestroyMenu(menu);
        PostMessageA(window, WM_NULL, 0, 0);
        if (choice == 1) PostMessageA(window, WM_WIFI_SHOW, 0, 0);
        if (choice == 2) DestroyWindow(window);
        return 1;
    }
    return 0;
}
