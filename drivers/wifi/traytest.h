/*
 * Offline real-Explorer tray & picker self-test for Windows 2000 SP4 and
 * Windows XP SP3 lab sessions (GXPWIFI.EXE /traytest).
 *
 * Uses only standard public Win32 and Shell_NotifyIconA APIs (no cross-process
 * memory access, no Explorer internals, no radio/device access, no fake data,
 * no credentials, no snapshots).
 */
#ifndef GLASSXP_WIFI_TRAYTEST_H
#define GLASSXP_WIFI_TRAYTEST_H

/* Command-line invocation modes */
#define GXP_CMD_NORMAL    0
#define GXP_CMD_TRAY      1
#define GXP_CMD_TRAYTEST  2
#define GXP_CMD_INVALID   3
#define GXP_CMD_RADIOTEST 4

/* Exit codes: 0 = pass, 1..89 = distinct failure codes */
#define GXP_TRAYTEST_OK                        0
#define GXP_TRAYTEST_ERR_STARTUP               1
#define GXP_TRAYTEST_ERR_ARGS                  2
#define GXP_TRAYTEST_ERR_MUTEX_CREATE          3
#define GXP_TRAYTEST_ERR_ALREADY_RUNNING       4
#define GXP_TRAYTEST_ERR_REGISTER_CLASS        5
#define GXP_TRAYTEST_ERR_CREATE_WINDOW         6
#define GXP_TRAYTEST_ERR_CHILD_CONTROLS        7

#define GXP_TRAYTEST_ERR_NO_SHELL_TRAY         10
#define GXP_TRAYTEST_ERR_NO_TRAY_NOTIFY        11
#define GXP_TRAYTEST_ERR_VISIBLE_BEFORE_ADD    12

#define GXP_TRAYTEST_ERR_CREATE_ICON_INIT      20
#define GXP_TRAYTEST_ERR_NIM_ADD_FAILED        21
#define GXP_TRAYTEST_ERR_TRAY_ACK_ADD          22
#define GXP_TRAYTEST_ERR_VISIBLE_AFTER_ADD     23

#define GXP_TRAYTEST_ERR_ACTIVATE_POST         30
#define GXP_TRAYTEST_ERR_ACTIVATE_TIMEOUT      31
#define GXP_TRAYTEST_ERR_PICKER_NOT_VISIBLE    32
#define GXP_TRAYTEST_ERR_PICKER_ICONIC         33
#define GXP_TRAYTEST_ERR_PICKER_GEOMETRY       34
#define GXP_TRAYTEST_ERR_CONTROLS_NOT_VISIBLE  35
#define GXP_TRAYTEST_ERR_OFFLINE_INVARIANTS    36
#define GXP_TRAYTEST_ERR_INITIAL_STATUS        37

#define GXP_TRAYTEST_ERR_CREATE_ICON_OFF       40
#define GXP_TRAYTEST_ERR_NIM_MODIFY_FAILED     41
#define GXP_TRAYTEST_ERR_STATUS_UPDATE         42
#define GXP_TRAYTEST_ERR_HINT_UPDATE           43
#define GXP_TRAYTEST_ERR_RESIZE_LAYOUT         44
#define GXP_TRAYTEST_ERR_OFFLINE_AFTER_UPDATE  45

#define GXP_TRAYTEST_ERR_CLOSE_DESTROYED       50
#define GXP_TRAYTEST_ERR_CLOSE_STILL_VISIBLE   51
#define GXP_TRAYTEST_ERR_ICON_LOST_CLOSE       52

#define GXP_TRAYTEST_ERR_DESTROY_FAILED        60
#define GXP_TRAYTEST_ERR_QUIT_TIMEOUT          61
#define GXP_TRAYTEST_ERR_NIM_DELETE_FAILED     62
#define GXP_TRAYTEST_ERR_ICON_STILL_PRESENT    63

/* Honest offline strings (zero fake networks, RSSI, or credentials) */
#define GXP_TRAYTEST_STATUS_INIT_BODY    "Offline tray check: radio disabled."
#define GXP_TRAYTEST_STATUS_INIT_FULL    "Status: Offline tray check: radio disabled."
#define GXP_TRAYTEST_STATUS_UPDATED_BODY "Offline tray check: picker updated (radio disabled)."
#define GXP_TRAYTEST_STATUS_UPDATED_FULL "Status: Offline tray check: picker updated (radio disabled)."
#define GXP_TRAYTEST_HINT_UPDATED        "Offline tray check: no radio or bridge access."

typedef struct {
    int  close_cmd_id;
    int  (*create_picker)(HWND *out_hwnd);
    int  (*verify_controls_created)(void);
    int  (*verify_controls_visible)(void);
    int  (*verify_offline_invariants)(void);
    void (*get_status_text)(char *buf, int cap);
    void (*get_hint_text)(char *buf, int cap);
    void (*apply_picker_update)(void);
    HWND (*get_close_button)(void);
    int  (*icon_activated)(void);
    void (*reset_icon_activated)(void);
    int  (*window_destroyed)(void);
} TrayTestHooks;

int traytest_parse_cmdline(const char *cmdline);
int traytest_run(const TrayTestHooks *hooks);

#endif /* GLASSXP_WIFI_TRAYTEST_H */
