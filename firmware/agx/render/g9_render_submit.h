/* SPDX-License-Identifier: MIT */
#ifndef G9_RENDER_SUBMIT_H
#define G9_RENDER_SUBMIT_H

/*
 * Freestanding ARM64 G15C (J516c / T6031 / M3 Max / 26B123) native TA+FS
 * render-queue UAT mapping, submission, and hardware retirement for Glass9x.
 *
 * Uses AppleAgxWddm/core directly:
 *   - agxw_g15_boot_publish_context() / agxw_g17_boot_read_context()
 *   - agxw_g15_job_open() (opens TA + FS + CP queues and 16 render units)
 *   - agxw_g15_job_set_cluster_ta_mode() (0 = single-cluster, 1 = 4-cluster G15)
 *   - agxw_g15_job_check_render_vm()
 *   - agxw_g15_job_submit()
 *   - agxw_g15_job_service()
 *   - agxw_g15_job_generation_retired_proven() / agxw_g15_job_retirement_proven()
 *   - agxw_g15_job_read_timestamps() (ta_start, ta_end, frag_start, frag_end)
 *   - agxw_g15_job_fail_stop()
 *
 * NON-SNOOPING CACHE COHERENCY CONTRACT (T6031):
 *   - Before every doorbell, g9_render_submit_* cleans VDM, DATA, COLOR (plus
 *     game PACKET and PLANES when initialized via g9_render_submit_init_game())
 *     to PoC via boot->ops.clean_poc() + boot->ops.barrier(). On live J516c
 *     UEFI (platform.c), retained DMA pool ranges verified as Normal NC bypass
 *     per-line dc cvac inside boot->ops.clean_poc() and execute only the
 *     ordering barrier; write-back callers still get full PoC maintenance.
 *   - After proven TA+FS retirement, g9_render_submit_* issues
 *     boot->ops.barrier(). On live J516c UEFI, map `color` as Normal NC /
 *     EFI_MEMORY_WC (recommended) or invalidate CPU D-cache lines covering
 *     `color` before CPU readback.
 */

#include <stddef.h>
#include <stdint.h>

#include "agxw_agx3_boot.h"
#include "agxw_agx3_job.h"
#include "g9_render.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* Bounded retirement polling parameters (derived from boot->config.counter_hz). */
#define G9R_SUBMIT_POLL_STEP_US UINT32_C(50)
#define G9R_SUBMIT_TIMEOUT_US   UINT64_C(10000000) /* 10 seconds */
#define G9R_SUBMIT_MAX_POLLS    UINT32_C(200000)   /* counter-stall backstop */

/*
 * Optional game-mode extra firmware-owned GPU virtual addresses and sizes for
 * GLSL fragment shaders (mapped read-only, AttrIndex=2 uncached, 42/42 UAT):
 *   - G9R_GAME_PACKET_VA : 0x50_0000_0000 (528 KiB =  33 x 16 KiB pages, RO)
 *     covers 24 + 131072 + 16*24 words rounded up to 16 KiB pages.
 *   - G9R_GAME_PLANES_VA : 0x58_0000_0000 (  8 MiB = 512 x 16 KiB pages, RO)
 *     covers 2 x 1280 * 800 * 4 previous color + depth planes rounded up.
 * Combined with the 5 base render spans (266 pages), game mode maps and
 * verifies G9R_GAME_TOTAL_USER_PAGES (811) user pages.
 */
#define G9R_GAME_PACKET_VA        UINT64_C(0x5000000000)
#define G9R_GAME_PACKET_SIZE      UINT64_C(0x84000)
#define G9R_GAME_PLANES_VA        UINT64_C(0x5800000000)
#define G9R_GAME_PLANES_SIZE      UINT64_C(0x800000)
#define G9R_GAME_TOTAL_USER_PAGES 811u

/* Caller-owned contiguous 16-KiB-aligned physical + CPU render buffers.
 * On identity-mapped ARM64 UEFI, pass cpu = (void *)(uintptr_t)pa. */
struct g9_render_buffers {
    uint64_t vdm_pa;        void *vdm_cpu;        /* G9R_VDM_SIZE        (16 KiB) */
    uint64_t data_pa;       void *data_cpu;       /* G9R_DATA_SIZE       (64 KiB) */
    uint64_t color_pa;      void *color_cpu;      /* G9R_COLOR_SIZE      ( 4 MiB) */
    uint64_t usc_helper_pa; void *usc_helper_cpu; /* G9R_USC_HELPER_SIZE (16 KiB) */
    uint64_t usc_code_pa;   void *usc_code_cpu;   /* G9R_USC_CODE_SIZE   (64 KiB) */
};

enum g9_render_submit_result {
    G9R_SUBMIT_OK              =  0,
    G9R_SUBMIT_ERR_ARGUMENT    = -1,
    G9R_SUBMIT_ERR_STATE       = -2,
    G9R_SUBMIT_ERR_BUSY        = -3,
    G9R_SUBMIT_ERR_ALLOC       = -4,
    G9R_SUBMIT_ERR_UAT         = -5,
    G9R_SUBMIT_ERR_PUBLISH     = -6,
    G9R_SUBMIT_ERR_JOB_OPEN    = -7,
    G9R_SUBMIT_ERR_ENCODE      = -8,
    G9R_SUBMIT_ERR_INVALID_CMD = -9,
    G9R_SUBMIT_ERR_SUBMIT      = -10,
    G9R_SUBMIT_ERR_TIMEOUT     = -11,
    G9R_SUBMIT_ERR_FAULT       = -12,
    G9R_SUBMIT_ERR_READ_PHYS   = -13
};

/* Read-only diagnostic snapshot of the static render submission session. */
struct g9_render_submit_status {
    uint32_t initialized;
    uint32_t faulted;
    uint32_t context;
    uint32_t cluster_ta_mode;
    uint32_t verified_pages;
    uint32_t submits;
    uint32_t retirements;
    uint32_t last_tag;
    uint32_t last_generation;
    uint32_t last_polls;
    uint32_t last_vdm_bytes;
    int32_t  last_error;
    int32_t  last_upstream_status;
    uint64_t ttb0;
    uint64_t ttb1;
    uint64_t last_ta_start;
    uint64_t last_ta_end;
    uint64_t last_frag_start;
    uint64_t last_frag_end;
    uint64_t last_elapsed_us;
    uint32_t depth_enabled;
};

/*
 * Validate boot + ops + buffers + compiled program bundle, map all 5 user VA
 * spans (266 pages) in a 42/42 G15C UAT context, verify every leaf PTE via
 * agxw_kernel_uat_translate(), install the compiled shader bundle, publish
 * TTBAT[ctx], and open a native TA+FS render session via agxw_g15_job_open().
 */
int g9_render_submit_init(struct agxw_g17_boot *boot,
                          const struct agxw_g17_job_ops *ops,
                          const struct g9_render_buffers *buffers,
                          const struct g9_render_program_bundle *bundle);

/*
 * Explicit opt-in hardware fixed-function Z session init: maps the 5 base
 * render spans (266 pages) PLUS a 6th RW GPU-tiled Z32_FLOAT ZLS backing
 * span at G9R_DEPTH_VA (G9R_DEPTH_SIZE = 0x410000 = 260 pages, covering up
 * to 1280x800), verifying all 526 leaf PTEs and adjacent unmapped depth
 * guard pages both before TTBAT[ctx] publication and after agxw_g15_job_open().
 */
int g9_render_submit_init_depth(struct agxw_g17_boot *boot,
                                const struct agxw_g17_job_ops *ops,
                                const struct g9_render_buffers *buffers,
                                const struct g9_render_program_bundle *bundle,
                                uint64_t depth_pa, void *depth_cpu);

/*
 * Guarded game-mode session init: validates boot + ops + buffers + bundle plus
 * two extra pinned, 16-KiB-aligned, non-overlapping firmware-owned buffers
 * (`packet` at G9R_GAME_PACKET_VA / 33 pages RO and `planes` at
 * G9R_GAME_PLANES_VA / 512 pages RO), verifies all 811 leaf PTEs and adjacent
 * guard pages via agxw_kernel_uat_translate() both before TTBAT[ctx]
 * publication and after agxw_g15_job_open(), and opens the native TA+FS render
 * session. Never falls back to 5-span mode or frees retained DMA on error.
 */
int g9_render_submit_init_game(struct agxw_g17_boot *boot,
                               const struct agxw_g17_job_ops *ops,
                               const struct g9_render_buffers *buffers,
                               const struct g9_render_program_bundle *bundle,
                               uint64_t packet_pa, void *packet_cpu,
                               uint64_t planes_pa, void *planes_cpu);

/*
 * Configure T6031 vertex clustering mode on the live render session:
 *   0 = single-cluster non-clustered (default, 0x1c890 = 1)
 *   1 = 4-cluster G15 mode (0x1c890 = 0x200440, pb_pages = 0x60)
 */
int g9_render_submit_set_cluster_mode(uint32_t mode);

/*
 * Encode `frame` via g9_render_encode_frame(), validate via
 * agxw_g15_job_check_render_vm() / agxw_g15_job_submit() + physical VDM
 * readability, clean dirty buffers to PoC, submit via agxw_g15_job_submit(),
 * and poll bounded TA+FS retirement via agxw_g15_job_service().
 *
 * In native game mode (initialized via g9_render_submit_init_game()), avoids
 * duplicate pre-submit VM validation/retirement walks (relying on
 * agxw_g15_job_submit()'s atomic pre-doorbell validation + retirement/TTBAT
 * proof), coalesces physically+virtually contiguous dirty PoC ranges, and
 * slices each 50 us service interval into 1 us wake checks during the first
 * 10 ms while preserving G9R_SUBMIT_TIMEOUT_US and G9R_SUBMIT_MAX_POLLS.
 * Probe mode (g9_render_submit_init()) keeps its original defaults unchanged.
 */
int g9_render_submit_frame(const struct g9_render_frame *frame, uint32_t tag);

/*
 * Submit a caller-supplied raw render command payload (320..448 B) directly
 * through agxw_g15_job_check_render_vm() + agxw_g15_job_submit() + bounded
 * TA+FS retirement polling. Invalid commands are refused before any GPU write
 * and leave the session live.
 */
int g9_render_submit_command(const void *payload, uint32_t payload_bytes,
                             uint32_t tag);

/* Copy the current read-only diagnostic state into *out. */
void g9_render_submit_get_status(struct g9_render_submit_status *out);

#if defined(__cplusplus)
}
#endif

#endif /* G9_RENDER_SUBMIT_H */
