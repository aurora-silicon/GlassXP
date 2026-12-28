/*
 * Freestanding Wi-Fi connection status, recovery, and scan-retry state machine
 * for the GlassXP Windows 2000 SP4 / Windows XP SP3 G9WB Wi-Fi picker.
 *
 * Security invariants:
 * - Never receives, stores, logs, or formats passphrases or PMKs.
 * - Never auto-switches to a different SSID or security mode.
 * - Never downgrades WPA2 to OPEN.
 * - Never auto-rejoins after an intentional disconnect or security drop
 *   (roamed, BSSID changed, MIC error, auth failure).
 * - Automatic rejoin is strictly limited to an OPEN network explicitly
 *   confirmed and joined in this session, using fresh generation-checked scans.
 * - WPA2 recovery is strictly assisted (bounded re-scan + target selection +
 *   prompt to re-enter passphrase; credentials are never persisted).
 */
#ifndef GLASSXP_WIFI_LOGIC_H
#define GLASSXP_WIFI_LOGIC_H

/* Bridge operations (G9WB wire contract) */
#define WIFI_OP_NONE        0
#define WIFI_OP_SCAN        4
#define WIFI_OP_JOIN        5
#define WIFI_OP_STATUS      6
#define WIFI_OP_DISCONNECT  7

/* Bridge poll results */
#define WIFI_POLL_PENDING      0
#define WIFI_POLL_LIST         2
#define WIFI_POLL_STATUS       3
#define WIFI_POLL_ERR_IO      -1
#define WIFI_POLL_ERR_TIMEOUT -2

/* Security types */
#define WIFI_SEC_UNSUPPORTED 0
#define WIFI_SEC_WPA2        1
#define WIFI_SEC_OPEN        2
#define WIFI_SEC_WPA3        3
#define WIFI_SEC_OTHER       4

/* Signal bar constants (aligned with tray.h) */
#define WIFI_LEVEL_OFF       0
#define WIFI_LEVEL_UNKNOWN   5

/* Capacities */
#define WIFI_MAX_NETWORKS    512
#define WIFI_MAX_SSID_BUF    128
#define WIFI_MAX_SEC_BUF     20
#define WIFI_MAX_STATUS_BUF  300
#define WIFI_MAX_HINT_BUF    300
#define WIFI_MAX_PASS_LEN    63
#define WIFI_MIN_PASS_LEN    8

/* Timing policy (milliseconds) */
#define WIFI_STATUS_FAST_MS       3000u
#define WIFI_STATUS_IDLE_MS       5000u
#define WIFI_SCAN_RETRY_1_MS      5000u
#define WIFI_SCAN_RETRY_2_MS     10000u
#define WIFI_RECOV_DELAY_1_MS     3000u
#define WIFI_RECOV_DELAY_2_MS     8000u
#define WIFI_RECOV_DELAY_3_MS    15000u

#define WIFI_STARTUP_SCAN_MAX_RETRIES 2
#define WIFI_RECOV_MAX_ATTEMPTS       3
#define WIFI_BRIDGE_REOPEN_THRESHOLD  3

/* High-level link phases */
enum wifi_link_phase {
    WIFI_PHASE_OFFLINE = 0,
    WIFI_PHASE_DISCONNECTED,
    WIFI_PHASE_CONNECTING,
    WIFI_PHASE_CONNECTED,
    WIFI_PHASE_RECOVERING,
    WIFI_PHASE_LINK_LOST
};

/* Tray visual modes (never carry SSID) */
enum wifi_tray_mode {
    WIFI_TRAY_UNKNOWN = 0,
    WIFI_TRAY_OFF,
    WIFI_TRAY_BARS,
    WIFI_TRAY_CONNECTING,
    WIFI_TRAY_RECONNECTING,
    WIFI_TRAY_OFFLINE
};

/* Parsed host status categories */
enum wifi_status_kind {
    WIFI_ST_OTHER = 0,
    WIFI_ST_CONNECTED,
    WIFI_ST_JOINING,
    WIFI_ST_SCANNING,
    WIFI_ST_DISCONNECTED_PLAIN,
    WIFI_ST_DISCONNECTED_TEMP,
    WIFI_ST_DISCONNECTED_SECURITY,
    WIFI_ST_STALE_GEN,
    WIFI_ST_AUTH_FAIL,
    WIFI_ST_RADIO_OFFLINE
};

/* Recovery mode */
enum wifi_recovery_mode {
    WIFI_RECOV_NONE = 0,
    WIFI_RECOV_OPEN_AUTO,
    WIFI_RECOV_ASSISTED
};

/* Actions returned to the Win32 shell / transport runner */
enum wifi_action_kind {
    WIFI_ACT_NONE = 0,
    WIFI_ACT_SEND_OP,          /* Call bridge_send(op, x, y, "") */
    WIFI_ACT_SEND_WPA2_JOIN,   /* Read passphrase from UI, validate, send, scrub */
    WIFI_ACT_REOPEN_AND_STATUS /* Re-check bridge_open(), then send OP_STATUS */
};

typedef struct {
    int row_index;
    int sec;
    int has_rssi;
    int rssi_dbm;
    char sec_text[WIFI_MAX_SEC_BUF];
    char ssid[WIFI_MAX_SSID_BUF];
} WifiNetEntry;

typedef struct {
    int kind;
    int sec;
    int has_rssi;
    int rssi_dbm;
    char ssid[WIFI_MAX_SSID_BUF];
    char clean[256];
} WifiParsedStatus;

typedef struct {
    int kind;
    int op;
    int x;
    int y;
    int is_auto;
    int sec;
    char ssid[WIFI_MAX_SSID_BUF];
} WifiAction;

typedef struct {
    /* Parsed scan list */
    WifiNetEntry nets[WIFI_MAX_NETWORKS];
    int net_count;
    int scan_gen;

    /* Bridge & active/queued operations */
    int bridge_ready;
    int consecutive_bridge_errs;
    int active_op;
    int active_is_auto;
    int active_join_sec;
    char active_join_ssid[WIFI_MAX_SSID_BUF];

    int queued_op;
    int queued_is_auto;
    int queued_row;
    int queued_gen;
    int queued_sec;
    char queued_ssid[WIFI_MAX_SSID_BUF];

    /* Periodic status & scan-retry timers (monotonic ms) */
    unsigned int last_status_ms;
    int status_timer_armed;
    int fast_status_ticks;

    int startup_scan_pending;
    int startup_scan_retries;
    int manual_scan_retry_armed;

    int scan_retry_pending;
    unsigned int scan_retry_start_ms;
    unsigned int scan_retry_delay_ms;

    /* Structured link state */
    int phase;
    int conn_valid;
    int conn_sec;
    int conn_has_rssi;
    int conn_rssi_dbm;
    char conn_ssid[WIFI_MAX_SSID_BUF];

    /* Session-confirmed OPEN join tracking (zero secrets) */
    int user_joined_open;
    char user_joined_open_ssid[WIFI_MAX_SSID_BUF];

    /* Intentional disconnect guard: blocks all auto-recovery until user joins */
    int user_disconnected;

    /* Temporary-disconnect recovery state */
    int recov_mode;
    int recov_attempt;
    int recov_wait_pending;
    unsigned int recov_wait_start_ms;
    unsigned int recov_wait_delay_ms;
    int recov_target_sec;
    char recov_target_ssid[WIFI_MAX_SSID_BUF];
    char recov_reason[64];
    int recov_target_visible;
    int recov_exhausted;
    int recov_security_blocked;

    /* UI feedback outputs */
    int tray_mode;
    int tray_bars;
    int tray_dbm;
    int list_updated;
    int clear_pass_requested;
    char status_text[WIFI_MAX_STATUS_BUF];
    char scan_note[96];
} WifiController;

/* Pure utilities */
int wifi_calc_bars(int dbm);
int wifi_is_supported_sec(int sec);
int wifi_status_is_scan_assoc_unsupported(const char *raw);
void wifi_sanitize_text(const char *src, char *dst, int cap);
int wifi_parse_generation(const char *s);
int wifi_parse_signed_int_range(const char *start, const char *end, int *out_val);
int wifi_parse_networks(const char *buf, WifiNetEntry *out_nets, int max_nets);
void wifi_parse_status(const char *raw, WifiParsedStatus *out);
void wifi_format_rssi(const WifiNetEntry *e, char *buf, int cap);

/* Controller lifecycle & events */
void wifi_ctrl_init(WifiController *c, int bridge_ok,
                    const char *offline_reason, unsigned int now_ms,
                    WifiAction *act);
void wifi_ctrl_on_send_result(WifiController *c, const WifiAction *act,
                              int sent_ok, unsigned int now_ms);
void wifi_ctrl_on_reply(WifiController *c, int poll_res,
                        const char *gen_buf, const char *status_buf,
                        const char *nets_buf, unsigned int now_ms,
                        WifiAction *act);
void wifi_ctrl_on_tick(WifiController *c, unsigned int now_ms,
                       int modal_busy, int pass_nonempty, WifiAction *act);

/* Explicit user actions */
void wifi_ctrl_user_refresh(WifiController *c, int bridge_reopen_ok,
                            const char *offline_reason, unsigned int now_ms,
                            WifiAction *act);
void wifi_ctrl_user_disconnect(WifiController *c, unsigned int now_ms,
                               WifiAction *act);
int wifi_ctrl_user_join_wpa2(WifiController *c, int row_idx, int gen,
                             const char *ssid, unsigned int now_ms,
                             WifiAction *act);
int wifi_ctrl_user_join_open(WifiController *c, int row_idx, int gen,
                             const char *ssid, unsigned int now_ms,
                             WifiAction *act);
void wifi_ctrl_on_hide(WifiController *c);
void wifi_ctrl_on_reopen_result(WifiController *c, int reopen_ok,
                                const char *offline_reason, unsigned int now_ms,
                                WifiAction *act);

/* UI query helpers */
int wifi_ctrl_row_matches(const WifiController *c, int row_index,
                          int expected_sec, const char *expected_ssid);
int wifi_ctrl_recommend_selection(const WifiController *c, int had_old,
                                  int old_sel, int old_sec,
                                  const char *old_ssid, int user_touched_sel);
int wifi_ctrl_is_user_busy(const WifiController *c);
int wifi_ctrl_can_disconnect(const WifiController *c);
void wifi_ctrl_format_list_header(const WifiController *c, char *buf, int cap);
void wifi_ctrl_format_hint(const WifiController *c, int sel, int pass_len,
                           char *buf, int cap);
const char *wifi_ctrl_tray_tip(const WifiController *c);
int wifi_ctrl_tray_level(const WifiController *c);

#endif /* GLASSXP_WIFI_LOGIC_H */
