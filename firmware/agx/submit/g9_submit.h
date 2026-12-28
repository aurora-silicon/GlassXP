/* SPDX-License-Identifier: MIT */
#ifndef G9_SUBMIT_H
#define G9_SUBMIT_H

/*
 * Freestanding ARM64 G15C (J516c / T6031 / M3 Max / 26B123) user UAT mapping
 * and real compute job submission / retirement for Glass9x.
 *
 * Uses AppleAgxWddm/core directly with real upstream types:
 *   - struct agxw_g17_boot     (agxw_agx3_boot.h)
 *   - struct agxw_g17_job_ops  (agxw_agx3_job.h)
 *
 * UPSTREAM FIELD NAME NOTE:
 *   struct agxw_g17_job_ops names its platform pointer field `ops->context`
 *   (NOT `ops->opaque`), matching agxw_g17_boot_ops.context and
 *   agxw_kernel_uat_ops.context.
 *
 * PLATFORM INTEGRATION REQUIREMENTS:
 *   1. `boot` must already have reached RUNNING via agxw_g15_boot_run() on
 *      J516c (T6031, boot->config.is_g15c == 1) with a valid counter rate in
 *      boot->config.counter_hz (e.g. 1000000000 Hz or 24000000 Hz).
 *   2. `boot->config.uat_ops` must provide working context, allocate_page,
 *      free_page, read64, write64 (including `dc cvac` + `dsb sy` on
 *      non-snooping T6031), sync_tlbi, and resolve_page callbacks.
 *   3. `boot->ops` must provide barrier, tlbi_all, clean_poc, sleep_us, and
 *      counter callbacks (tlbi_asid optional, falls back to tlbi_all).
 *   4. `ops` must provide:
 *        - ops->allocate (16-KiB-aligned physically contiguous retained DRAM,
 *          WC for GPU-visible purposes and cached RAM for AGXW_G17_JOB_MEM_HOST,
 *          ~1.5 GiB headroom for agxw_g15_job_open_compute())
 *        - ops->read_physical (1..48 B reads within one 16 KiB page)
 *        - ops->context (platform opaque pointer)
 *   5. The four renderer-owned buffers (arena_pa, usc_pa, packet_pa, dst_pa)
 *      must be physically contiguous, 16-KiB-aligned, pairwise disjoint,
 *      disjoint from iBoot carveouts, below 4 TiB (42-bit T6031 OAS), and
 *      identity-mapped in CPU address space with exact sizes:
 *        - arena      : 256 KiB (G9_ARENA_SIZE  = 0x040000) -> G9_ARENA_VA  (RW)
 *        - usc        : 256 KiB (G9_USC_SIZE    = 0x040000) -> G9_USC_VA    (RO/UX)
 *        - usc helper :  16 KiB at usc_pa + 0x3c000 (last page of usc) additionally
 *                       aliased at exact G9_USC_HELPER_VA (0x10000000000, RO/UX)
 *        - packet     :  528 KiB (G9_PACKET_SIZE = 0x084000) -> G9_PACKET_VA (RO)
 *        - dst        :   8 MiB (G9_DST_SIZE    = 0x800000) -> G9_DST_VA    (RW)
 *   6. Non-snooping cache coherency (T6031):
 *      g9_submit_compute() cleans arena/usc/packet/dst to PoC via
 *      boot->ops.clean_poc before doorbell and issues boot->ops.barrier after
 *      proven retirement. Map `dst` as EFI_MEMORY_WC (recommended), or
 *      invalidate CPU D-cache lines for `dst` after g9_submit_compute() returns
 *      0 if `dst` is write-back cached.
 *   7. Error diagnostics on ARM64:
 *      When compiled with _M_ARM64 defined, g9_submit.c declares
 *        extern void g9_hw_log(const char *name, uint64_t a, uint64_t b, uint64_t c);
 *      and invokes it strictly on error paths.
 *   8. All persistent job/UAT state lives in static .bss (~512 KiB); no large
 *      structures are placed on the UEFI stack.
 */

#include <stddef.h>
#include <stdint.h>

#include "agxw_agx3_boot.h"
#include "agxw_agx3_job.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* 16 KiB Apple Silicon UAT granule. */
#define G9_SUBMIT_PAGE_SIZE UINT64_C(0x4000)

/* Fixed G15C USC execution window base (1 TiB, 4 GiB span). */
#define G9_USC_WINDOW_BASE UINT64_C(0x10000000000)

/*
 * Renderer-owned user GPU virtual addresses for J516c (42/42 UAT).
 * Every range lies wholly inside AGXW_PROFILE_J516C user VA space, strictly
 * outside KMD Hole 1 [0x10_0200_0000, 0x10_8000_0000) and KMD Hole 2
 * [0x70_0000_0000, 0x71_0000_0000), with >= size alignment and unmapped guard
 * gaps around every buffer:
 *   - G9_ARENA_VA      : compact aperture below Hole 1 (256 KiB, RW)
 *   - G9_PACKET_VA     : data aperture base (528 KiB, RO, 3568 KiB guard to dst)
 *   - G9_DST_VA        : 4 MiB aligned in data aperture (8 MiB, RW; 1280x800x8)
 *   - G9_USC_HELPER_VA : exact 1 TiB USC window base (16 KiB, RO/UX, aliased to
 *                        usc_pa + 0x3c000; 1008 KiB guard to G9_USC_VA)
 *   - G9_USC_VA        : +1 MiB inside 4 GiB USC window (256 KiB, RO/UX)
 */
#include "../dispatch/g9_dispatch.h"
#define G9_USC_HELPER_VA G9_USC_WINDOW_BASE

/* Exact mapped byte sizes for the renderer-owned buffers. */
#define G9_ARENA_SIZE           UINT64_C(0x40000)   /* 256 KiB (16 x 16 KiB) */
#define G9_USC_SIZE             UINT64_C(0x40000)   /* 256 KiB (16 x 16 KiB) */
#define G9_USC_HELPER_SIZE      UINT64_C(0x4000)    /*  16 KiB ( 1 x 16 KiB) */
#define G9_USC_HELPER_PA_OFFSET UINT64_C(0x3c000)   /* final 16 KiB page of usc */
#define G9_PACKET_SIZE          UINT64_C(0x84000)   /* header and texture */
#define G9_DST_SIZE             UINT64_C(0x800000)  /* color and depth */

/* Bounded retirement polling parameters (deadline derived from boot->config.counter_hz). */
#define G9_SUBMIT_POLL_STEP_US UINT32_C(50)
#define G9_SUBMIT_TIMEOUT_US   UINT64_C(10000000) /* 10 seconds */
#define G9_SUBMIT_MAX_POLLS    UINT32_C(200000)   /* backstop if counter stalls */

enum g9_submit_result {
    G9_SUBMIT_OK = 0,
    G9_SUBMIT_ERR_ARGUMENT = -1,
    G9_SUBMIT_ERR_STATE = -2,
    G9_SUBMIT_ERR_BUSY = -3,
    G9_SUBMIT_ERR_ALLOC = -4,
    G9_SUBMIT_ERR_UAT = -5,
    G9_SUBMIT_ERR_PUBLISH = -6,
    G9_SUBMIT_ERR_JOB_OPEN = -7,
    G9_SUBMIT_ERR_INVALID_CMD = -8,
    G9_SUBMIT_ERR_SUBMIT = -9,
    G9_SUBMIT_ERR_TIMEOUT = -10,
    G9_SUBMIT_ERR_FAULT = -11,
    G9_SUBMIT_ERR_READ_PHYS = -12
};

/* Read-only diagnostic snapshot of the static submission session. */
struct g9_submit_status {
    uint32_t initialized;
    uint32_t faulted;
    uint32_t context;
    uint32_t submits;
    uint32_t retirements;
    uint32_t last_tag;
    uint32_t last_generation;
    uint32_t last_polls;
    int32_t last_error;
    int32_t last_upstream_status;
    uint64_t ttb0;
    uint64_t ttb1;
    uint64_t last_ts_start;
    uint64_t last_ts_end;
    uint64_t last_elapsed_us;
};

/*
 * Allocate and configure the G15C 42/42 user UAT context, map arena (256 KiB),
 * usc (256 KiB), packet (528 KiB), and dst (8 MiB) via boot->config.uat_ops,
 * publish TTBAT[ctx], and open a compute-only G15C job session via
 * agxw_g15_job_open_compute().
 *
 * Returns 0 (G9_SUBMIT_OK) on success or a negative enum g9_submit_result.
 */
int g9_submit_init(struct agxw_g17_boot *boot, const struct agxw_g17_job_ops *ops,
                   uint64_t arena_pa, uint64_t usc_pa, uint64_t packet_pa,
                   uint64_t dst_pa);

/*
 * Validate `payload` (struct ntasi_kmd_uapi_cmd_compute / G15C compute UAPI),
 * verify physical CDM stream readability via ops->read_physical, clean
 * renderer buffers to PoC, submit via agxw_g15_job_submit_compute(), and
 * perform bounded polling via agxw_g15_job_service() until real hardware
 * retirement (stamps + UMA completed + queue read/write + channel idle) is
 * proven for `tag`.
 *
 * Invalid commands are refused before any GPU write, leaving the session live.
 * Any timeout or firmware halt triggers agxw_g15_job_fail_stop() and latches
 * the session faulted.
 *
 * Returns 0 (G9_SUBMIT_OK) on proven retirement or a negative enum g9_submit_result.
 */
int g9_submit_compute(const void *payload, uint32_t payload_bytes, uint32_t tag);

/* Copy the current read-only diagnostic state into *out. */
void g9_submit_get_status(struct g9_submit_status *out);

#if defined(__cplusplus)
}
#endif

#endif /* G9_SUBMIT_H */
