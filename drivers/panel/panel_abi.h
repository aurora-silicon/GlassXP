/*
 * Shared typed METHOD_BUFFERED payload ABI for GlassXP DCP panel IOCTLs
 * (GXP_IOCTL_PANEL_STATUS and GXP_IOCTL_PANEL_STEP).
 *
 * Included by panel_kernel.c (Ring 0) and gxppanel.c (Ring 3) after
 * <ddk/ntddk.h> or <windows.h> and "../../include/gxp.h".
 *
 * Security contract:
 * - Fixed-size flat structures only; zero guest pointers or user port numbers.
 * - Explicit version, size, and zeroed reserved fields checked by the kernel.
 * - Fixed 32-bit firmware I/O ports 0x50D0..0x50DC accessed solely in Ring 0.
 */
#ifndef GLASSXP_PANEL_ABI_H
#define GLASSXP_PANEL_ABI_H

#define GXP_PANEL_ABI_VERSION      1u

/* AuroraCsm J516c DCP panel 32-bit I/O port contract (Ring 0 only). */
#define GXP_PANEL_PORT_MAGIC       0x50D0u /* RO: 0x31505844 ("DXP1") iff live & measured */
#define GXP_PANEL_PORT_RATE        0x50D4u /* RO: measured refresh Hz (e.g. 120) */
#define GXP_PANEL_PORT_NITS        0x50D8u /* RO: last confirmed brightness (whole nits) or 0 */
#define GXP_PANEL_PORT_CTL         0x50DCu /* RO: status; WO: 1 (+25 nits), 2 (-25 nits) */

#define GXP_PANEL_MAGIC            0x31505844u /* "DXP1" little-endian */

/* 0x50DC read values (hardware status). */
#define GXP_PANEL_HW_READY         0u
#define GXP_PANEL_HW_BUSY          1u
#define GXP_PANEL_HW_FAILURE       2u
#define GXP_PANEL_HW_ABSENT        0xFFFFFFFFu

/* 0x50DC write values (bounded +/-25 nit step commands). */
#define GXP_PANEL_STEP_UP          1u /* +25 nits */
#define GXP_PANEL_STEP_DOWN        2u /* -25 nits */

/* Sanity bounds for firmware telemetry validation. */
#define GXP_PANEL_MIN_HZ           1u
#define GXP_PANEL_MAX_HZ           1000u
#define GXP_PANEL_MAX_NITS         4000u
#define GXP_PANEL_STEP_NITS        25u
#define GXP_PANEL_DOWN_THRESHOLD   45u /* >= 45 nits: DOWN then UP; < 45 nits: UP then DOWN */

/* GXP_PANEL_STATUS.flags bitmask. */
#define GXP_PANEL_FLAG_LIVE         0x00000001u
#define GXP_PANEL_FLAG_RATE_VALID   0x00000002u
#define GXP_PANEL_FLAG_NITS_VALID   0x00000004u
#define GXP_PANEL_FLAG_READY        0x00000008u
#define GXP_PANEL_FLAG_BUSY         0x00000010u
#define GXP_PANEL_FLAG_FAILURE      0x00000020u
#define GXP_PANEL_FLAG_ABSENT       0x00000040u
#define GXP_PANEL_FLAG_DATA_INVALID 0x00000080u

typedef struct {
    ULONG version;   /* GXP_PANEL_ABI_VERSION (1) */
    ULONG size;      /* sizeof(GXP_PANEL_STEP_REQ) (16) */
    ULONG direction; /* GXP_PANEL_STEP_UP (1) or GXP_PANEL_STEP_DOWN (2) */
    ULONG reserved;  /* must be 0 */
} GXP_PANEL_STEP_REQ;

typedef struct {
    ULONG version;         /* GXP_PANEL_ABI_VERSION (1) */
    ULONG size;            /* sizeof(GXP_PANEL_STATUS) (32) */
    ULONG flags;           /* GXP_PANEL_FLAG_* bitmask */
    ULONG magic;           /* raw 0x50D0 read (0x31505844 when live) */
    ULONG refresh_hz;      /* validated 0x50D4 Hz, or 0 if not live/invalid */
    ULONG brightness_nits; /* validated 0x50D8 whole nits, or 0 if unavailable/invalid */
    ULONG hw_status;       /* raw 0x50DC status (0, 1, 2, or 0xFFFFFFFF) */
    ULONG reserved;        /* always 0 */
} GXP_PANEL_STATUS;

typedef char gxp_panel_check_step_req_size[(sizeof(GXP_PANEL_STEP_REQ) == 16u) ? 1 : -1];
typedef char gxp_panel_check_status_size[(sizeof(GXP_PANEL_STATUS) == 32u) ? 1 : -1];

#endif /* GLASSXP_PANEL_ABI_H */
