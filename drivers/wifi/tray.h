/*
 * Windows 2000 SP4 / Windows XP SP3 notification area tray icon and signal bars.
 */
#ifndef GLASSXP_WIFI_TRAY_H
#define GLASSXP_WIFI_TRAY_H

#define WM_WIFI_ICON    (WM_USER + 41)
#define WM_WIFI_SHOW    (WM_USER + 42)
#define WIFI_OFF        0
#define WIFI_UNKNOWN    5

int wifi_bars(int dbm);
void wifi_draw_bars(HDC dc, int left, int bottom, int level, COLORREF color);
void tray_start(HWND window);
void tray_update(int level, int dbm);
void tray_update_state(int level, int dbm, const char *state_tip);
void tray_stop(void);
int tray_available(void);
int tray_message(HWND window, UINT message, LPARAM event);

/* Read-only state queries used by /traytest and /radiotest verification. */
int tray_is_present(void);
int tray_has_icon(int level);
int tray_icon_matches(int level);
int tray_current_level(void);
int tray_current_dbm(void);
void tray_current_tip(char *buf, int cap);
int tray_add_count(void);
int tray_modify_count(void);
int tray_last_delete_ok(void);
int tray_probe_after_delete(HWND saved_hwnd);

#endif /* GLASSXP_WIFI_TRAY_H */
