/*
 * GlassXP kernel DCP panel backend for the AuroraCsm DXP1 port contract.
 *
 * Contract:
 * - Called synchronously at PASSIVE_LEVEL under the central GlassXP bridge
 *   mutex. J516c identity (chip 0x6031, board 0x46) and Aurora ROM signature
 *   are enforced centrally by the bridge; this module additionally validates
 *   the live DXP1 signature (0x50D0 == 0x31505844) and hardware status
 *   (0x50DC) before every read/write operation.
 * - Uses strictly 32-bit I/O on fixed ports 0x50D0, 0x50D4, 0x50D8, 0x50DC.
 * - Never writes to 0x50DC unless live DXP1, valid rate, and hw_status == 0
 *   (ready), and only writes 1 (+25 nits) or 2 (-25 nits).
 * - Non-blocking: executes at most one step write and one immediate snapshot
 *   per IOCTL; zero polling loops, zero dynamic allocations, zero FPU/SSE.
 */
#include <ddk/ntddk.h>
#include "../../include/gxp.h"
#include "panel_abi.h"
#include "panel_kernel.h"

#ifdef GXP_PANEL_HOST_TEST
extern ULONG gxp_panel_test_in32(ULONG port);
extern VOID gxp_panel_test_out32(ULONG port, ULONG value);

static ULONG panel_in32(ULONG port) {
    return gxp_panel_test_in32(port);
}

static VOID panel_out32(ULONG port, ULONG value) {
    gxp_panel_test_out32(port, value);
}
#else
static ULONG panel_in32(ULONG port) {
    return READ_PORT_ULONG((PULONG)(ULONG_PTR)port);
}

static VOID panel_out32(ULONG port, ULONG value) {
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)port, value);
}
#endif

typedef struct {
    ULONG steps_issued;
    ULONG last_direction;
} GXP_PANEL_STATE;

static GXP_PANEL_STATE g_panel;

static VOID panel_zero(PVOID ptr, ULONG len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static ULONG panel_classify_ctl(ULONG ctl) {
    if (ctl == GXP_PANEL_HW_READY)   return GXP_PANEL_FLAG_READY;
    if (ctl == GXP_PANEL_HW_BUSY)    return GXP_PANEL_FLAG_BUSY;
    if (ctl == GXP_PANEL_HW_FAILURE) return GXP_PANEL_FLAG_FAILURE;
    if (ctl == GXP_PANEL_HW_ABSENT)  return GXP_PANEL_FLAG_ABSENT;
    return GXP_PANEL_FLAG_DATA_INVALID;
}

/*
 * Bounded read-only hardware snapshot. Re-checks 0x50D0 after reading rate,
 * nits, and status so a mid-read DCP fault never produces a torn LIVE record.
 */
static VOID panel_snapshot_hw(GXP_PANEL_STATUS *st) {
    ULONG magic1;
    ULONG magic2;
    ULONG rate;
    ULONG nits;
    ULONG ctl1;
    ULONG ctl2;
    ULONG flags = 0u;

    panel_zero(st, (ULONG)sizeof(*st));
    st->version = GXP_PANEL_ABI_VERSION;
    st->size = (ULONG)sizeof(*st);

    magic1 = panel_in32(GXP_PANEL_PORT_MAGIC);
    ctl1   = panel_in32(GXP_PANEL_PORT_CTL);

    if (magic1 != GXP_PANEL_MAGIC) {
        st->magic = magic1;
        st->hw_status = ctl1;
        st->flags = panel_classify_ctl(ctl1);
        return;
    }

    rate   = panel_in32(GXP_PANEL_PORT_RATE);
    nits   = panel_in32(GXP_PANEL_PORT_NITS);
    ctl2   = panel_in32(GXP_PANEL_PORT_CTL);
    magic2 = panel_in32(GXP_PANEL_PORT_MAGIC);

    if (magic2 != GXP_PANEL_MAGIC) {
        st->magic = magic2;
        st->hw_status = ctl2;
        st->flags = panel_classify_ctl(ctl2);
        return;
    }

    st->magic = magic2;
    st->hw_status = ctl2;
    flags |= panel_classify_ctl(ctl2);

    if (rate >= GXP_PANEL_MIN_HZ && rate <= GXP_PANEL_MAX_HZ) {
        st->refresh_hz = rate;
        flags |= GXP_PANEL_FLAG_RATE_VALID;
    } else {
        st->refresh_hz = 0u;
        flags |= GXP_PANEL_FLAG_DATA_INVALID;
    }

    if (nits == 0u) {
        st->brightness_nits = 0u;
    } else if (nits <= GXP_PANEL_MAX_NITS) {
        st->brightness_nits = nits;
        flags |= GXP_PANEL_FLAG_NITS_VALID;
    } else {
        st->brightness_nits = 0u;
        flags |= GXP_PANEL_FLAG_DATA_INVALID;
    }

    if ((flags & GXP_PANEL_FLAG_RATE_VALID) != 0u &&
        (flags & GXP_PANEL_FLAG_DATA_INVALID) == 0u &&
        (flags & GXP_PANEL_FLAG_ABSENT) == 0u) {
        flags |= GXP_PANEL_FLAG_LIVE;
    }

    st->flags = flags;
}

NTSTATUS GxpPanelStatus(PVOID buffer, ULONG output, PULONG written) {
    GXP_PANEL_STATUS st;

    if (written == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *written = 0u;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (output != (ULONG)sizeof(GXP_PANEL_STATUS)) {
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (buffer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    panel_snapshot_hw(&st);
    *(GXP_PANEL_STATUS *)buffer = st;
    *written = (ULONG)sizeof(GXP_PANEL_STATUS);
    return STATUS_SUCCESS;
}

NTSTATUS GxpPanelStep(PVOID buffer, ULONG input, ULONG output, PULONG written) {
    GXP_PANEL_STEP_REQ req;
    GXP_PANEL_STATUS pre;
    GXP_PANEL_STATUS post;
    ULONG wipe_len;

    if (written == NULL) {
        if (buffer != NULL && input > 0u) {
            wipe_len = (input < (ULONG)sizeof(GXP_PANEL_STEP_REQ))
                           ? input
                           : (ULONG)sizeof(GXP_PANEL_STEP_REQ);
            panel_zero(buffer, wipe_len);
        }
        return STATUS_INVALID_PARAMETER;
    }
    *written = 0u;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (buffer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (input != (ULONG)sizeof(GXP_PANEL_STEP_REQ)) {
        wipe_len = (input < (ULONG)sizeof(GXP_PANEL_STEP_REQ))
                       ? input
                       : (ULONG)sizeof(GXP_PANEL_STEP_REQ);
        if (wipe_len > 0u) {
            panel_zero(buffer, wipe_len);
        }
        return STATUS_INVALID_PARAMETER;
    }

    /* Copy aliased METHOD_BUFFERED input before scrubbing buffer. */
    req = *(const GXP_PANEL_STEP_REQ *)buffer;
    panel_zero(buffer, (ULONG)sizeof(GXP_PANEL_STEP_REQ));

    if (output != (ULONG)sizeof(GXP_PANEL_STATUS)) {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    if (req.version != GXP_PANEL_ABI_VERSION ||
        req.size != (ULONG)sizeof(GXP_PANEL_STEP_REQ) ||
        req.reserved != 0u ||
        (req.direction != GXP_PANEL_STEP_UP && req.direction != GXP_PANEL_STEP_DOWN)) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Fail closed before any port write. */
    panel_snapshot_hw(&pre);

    if (pre.magic == GXP_PANEL_HW_ABSENT && pre.hw_status == GXP_PANEL_HW_ABSENT) {
        return STATUS_NO_SUCH_DEVICE;
    }
    if ((pre.flags & GXP_PANEL_FLAG_FAILURE) != 0u) {
        return STATUS_IO_DEVICE_ERROR;
    }
    if ((pre.flags & GXP_PANEL_FLAG_ABSENT) != 0u) {
        return STATUS_NO_SUCH_DEVICE;
    }
    if ((pre.flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u) {
        return STATUS_DEVICE_DATA_ERROR;
    }
    if ((pre.flags & GXP_PANEL_FLAG_LIVE) == 0u) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (pre.hw_status == GXP_PANEL_HW_BUSY) {
        return STATUS_DEVICE_BUSY;
    }
    if (pre.hw_status != GXP_PANEL_HW_READY) {
        return STATUS_DEVICE_DATA_ERROR;
    }

    /* Hardware is verified live DXP1 and ready; issue one bounded step. */
    panel_out32(GXP_PANEL_PORT_CTL, req.direction);
    g_panel.steps_issued++;
    g_panel.last_direction = req.direction;

    /* One immediate non-blocking post-write snapshot; user mode polls if busy. */
    panel_snapshot_hw(&post);
    if ((post.flags & GXP_PANEL_FLAG_LIVE) == 0u ||
        (post.flags & GXP_PANEL_FLAG_DATA_INVALID) != 0u ||
        (post.flags & GXP_PANEL_FLAG_FAILURE) != 0u ||
        (post.flags & GXP_PANEL_FLAG_ABSENT) != 0u) {
        return STATUS_IO_DEVICE_ERROR;
    }

    *(GXP_PANEL_STATUS *)buffer = post;
    *written = (ULONG)sizeof(GXP_PANEL_STATUS);
    return STATUS_SUCCESS;
}

VOID GxpPanelClose(VOID) {
    /* Never issue a brightness write when a client handle closes. */
    panel_zero(&g_panel, (ULONG)sizeof(g_panel));
}
