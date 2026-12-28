/* SPDX-License-Identifier: MIT */
#ifndef G9_CONTROL_H
#define G9_CONTROL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Supported control operations for g9_control_request(). */
#define G9_CONTROL_OP_SCAN        4u
#define G9_CONTROL_OP_JOIN        5u
#define G9_CONTROL_OP_STATUS      6u
#define G9_CONTROL_OP_DISCONNECT  7u

/* Return codes from g9_control_request(). */
#define G9_CONTROL_RET_PENDING    0
#define G9_CONTROL_RET_LIST       2
#define G9_CONTROL_RET_STATUS     3

/* Output buffer capacities (bytes, including NUL terminator). */
#define G9_CONTROL_GENERATION_CAP 2048u
#define G9_CONTROL_STATUS_CAP      256u
#define G9_CONTROL_ROWS_CAP       4096u

/* External radio transport and monotonic microsecond clock provided by host. */
extern int g9_ioctl(unsigned cmd, const void *in, unsigned inlen,
                    void *out, unsigned cap, unsigned *used, int set);
extern unsigned long long g9_time_us(void);

/*
 * Initialize the control adapter with the firmware's negotiated scan and join
 * protocol versions. If scanver == 0, queries the "scan_ver" iovar (defaulting
 * to 1 if absent). Activates firmware event reporting (including PSK_SUP for
 * offloaded WPA2/WPA3 handshakes) and probes supplicant offload support.
 */
void g9_control_init(unsigned scanver, unsigned joinver);

/*
 * Consume a raw Ethernet Broadcom event frame (EtherType 0x886C, Broadcom OUI
 * 00:10:18, subtype 1, 72-byte header + payload). Never issues g9_ioctl();
 * safe to call directly from the caller's event/RX completion drain.
 */
void g9_control_event(const void *packet, unsigned len);

/*
 * Non-blocking periodic poll: advances scan/join timeouts and performs any
 * deferred cleanup IOCTLs flagged by g9_control_event().
 */
void g9_control_tick(void);

/*
 * Returns 1 iff the station holds a completed, authenticated link (for OPEN:
 * associated; for WPA2/WPA3 offload: associated AND PSK_SUP completed).
 * Returns 0 otherwise.
 */
int g9_control_link(void);

/*
 * Execute or poll a control request:
 *   op 4: async escan -> returns 0 while pending, 2 with list on completion,
 *         or 3 with error status on failure.
 *   op 5: join row x (0-based) from scan generation y, with text = WPA2/WPA3
 *         passphrase or empty string for OPEN -> returns 0 while pending, or
 *         3 with final status (connected or failure reason).
 *   op 6: query current status -> returns 3.
 *   op 7: disconnect & clear security state -> returns 3.
 *
 * Caller polls with the same request arguments whenever 0 (pending) is
 * returned. Secrets are never copied into generation, status, or rows.
 */
int g9_control_request(unsigned op, unsigned x, unsigned y,
                       const char *text,
                       char *generation, char *status, char *rows);

#ifdef __cplusplus
}
#endif

#endif /* G9_CONTROL_H */
