/*
 * Shared typed METHOD_BUFFERED payload ABI for GXP_IOCTL_WIFI.
 * Included by wifi_kernel.c (Ring 0) and bridge.c (Ring 3) after
 * <ddk/ntddk.h> or <windows.h> and "../../include/gxp.h".
 *
 * Security contract:
 * - Fixed-size flat structures only; no pointers, handles, or port addresses.
 * - Explicit version, size, and zeroed reserved fields checked by kernel.
 * - Sensitive passphrase bytes exist transiently only in GXP_WIFI_REQ.text
 *   during GXP_WIFI_CMD_SEND / GXP_WIFI_OP_JOIN and are wiped immediately on
 *   both sides after use.
 */
#ifndef GLASSXP_WIFI_ABI_H
#define GLASSXP_WIFI_ABI_H

#define GXP_WIFI_ABI_VERSION      1u

/* AuroraCsm G9WB hardware I/O contract (Ring 0 kernel access only). */
#define GXP_WIFI_G9WB_BASE        0x5040u
#define GXP_WIFI_G9WB_MAGIC       0x42573947u /* "G9WB" little-endian */
#define GXP_WIFI_G9WB_HEAD        6432u       /* 32 + 2048 + 256 + 4096 */

/* GXP_IOCTL_WIFI subcommands (one short non-blocking operation per IOCTL). */
#define GXP_WIFI_CMD_PROBE        1u
#define GXP_WIFI_CMD_SEND         2u
#define GXP_WIFI_CMD_POLL         3u
#define GXP_WIFI_CMD_CANCEL       4u

/* G9WB radio control operations (wire contract). */
#define GXP_WIFI_OP_SCAN          4u
#define GXP_WIFI_OP_JOIN          5u
#define GXP_WIFI_OP_STATUS        6u
#define GXP_WIFI_OP_DISCONNECT    7u

/* GXP_WIFI_CMD_POLL reply kinds. */
#define GXP_WIFI_POLL_PENDING     0u
#define GXP_WIFI_POLL_LIST        2u
#define GXP_WIFI_POLL_STATUS      3u

/* Bounded capacities matching G9WB wire protocol. */
#define GXP_WIFI_MIN_PASS_LEN     8u
#define GXP_WIFI_MAX_PASS_LEN     63u
#define GXP_WIFI_TEXT_CAP         64u
#define GXP_WIFI_MAX_ROW_INDEX    512u
#define GXP_WIFI_GEN_CAP          2048u
#define GXP_WIFI_STATUS_CAP       256u
#define GXP_WIFI_NETWORKS_CAP     4096u

typedef struct {
    ULONG version;
    ULONG size;
    ULONG cmd;
    ULONG op;
    ULONG x;
    ULONG y;
    ULONG text_len;
    ULONG reserved;
    unsigned char text[GXP_WIFI_TEXT_CAP];
} GXP_WIFI_REQ;

typedef struct {
    ULONG version;
    ULONG size;
    ULONG pending;
    ULONG reserved;
} GXP_WIFI_BASIC_REPLY;

typedef struct {
    ULONG version;
    ULONG size;
    ULONG seq;
    ULONG reserved;
} GXP_WIFI_SEND_REPLY;

typedef struct {
    ULONG version;
    ULONG size;
    ULONG kind;
    ULONG seq;
    ULONG reserved;
} GXP_WIFI_POLL_HEADER;

typedef struct {
    GXP_WIFI_POLL_HEADER hdr;
    char generation[GXP_WIFI_GEN_CAP];
    char status[GXP_WIFI_STATUS_CAP];
    char networks[GXP_WIFI_NETWORKS_CAP];
} GXP_WIFI_POLL_REPLY;

typedef char gxp_wifi_check_req_size[(sizeof(GXP_WIFI_REQ) == 96u) ? 1 : -1];
typedef char gxp_wifi_check_basic_size[(sizeof(GXP_WIFI_BASIC_REPLY) == 16u) ? 1 : -1];
typedef char gxp_wifi_check_send_size[(sizeof(GXP_WIFI_SEND_REPLY) == 16u) ? 1 : -1];
typedef char gxp_wifi_check_poll_hdr_size[(sizeof(GXP_WIFI_POLL_HEADER) == 20u) ? 1 : -1];
typedef char gxp_wifi_check_poll_rep_size[(sizeof(GXP_WIFI_POLL_REPLY) == 6420u) ? 1 : -1];

#endif /* GLASSXP_WIFI_ABI_H */
