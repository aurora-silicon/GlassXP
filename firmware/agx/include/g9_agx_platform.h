/* SPDX-License-Identifier: MIT */
#ifndef G9_AGX_PLATFORM_H
#define G9_AGX_PLATFORM_H

/*
 * Freestanding ARM64 EDK II-compatible contract for the J516c (T6031, M3 Max,
 * G15C, 26B123 / 26C60) polled AGX boot / job / UAT static library.
 *
 * This header wraps the upstream WDK-free AppleAgxWddm/core headers (referenced
 * at build time, never vendored) and states the exact fail-closed J516c
 * admission contract and the platform callback contract. The firmware
 * implementation lives under firmware/, dispatch/ and submit/.
 *
 * STACK WARNING:
 *   struct agxw_g17_boot and struct agxw_g17_job are tens of KiB each.
 *   Never allocate them on a UEFI stack; allocate them from UEFI pool/pages
 *   (or static storage) using g9_agx_j516c_struct_sizes().
 *
 * AURORACSM / EDK II PLATFORM HOOKS:
 *   1. Live MMIO access & Stage-1 TTBR0 guard exemption for T6031 SGX
 *      (0x408000000, 0x2000000) and ASC (0x40a400000, 0x6c000).
 *   2. AppleDT (/chosen/chip-id, /chosen/board-id, /arm-io/sgx,
 *      /arm-io/gfx-asc/segment-ranges[0]) discovery and UEFI GetMemoryMap()
 *      OS-RAM disjointness proof for all 7 iBoot carveouts.
 *   3. ARM64 architectural callbacks in agxw_g17_boot_ops:
 *      - read32/write32/read64/write64 (MmioRead/Write on SGX & ASC windows)
 *      - barrier (dsb sy), clean_poc (dc cvac + dsb sy -- MANDATORY on T6031)
 *      - tlbi_all (dsb sy; tlbi vmalle1os; dsb sy; isb)
 *      - tlbi_asid (dsb sy; tlbi aside1os, asid<<48; dsb sy; isb)
 *      - counter (CNTPCT_EL0), counter_hz (read CNTFRQ_EL0),
 *        sleep_us/stall_us (MicroSecondDelay, BSP-only)
 *   4. Retained-until-reboot, 16-KiB-aligned, physically contiguous (< 4 TiB)
 *      DMA allocator with Write-Combined (EFI_MEMORY_WC) attributes for
 *      firmware-shared graph_ops/job_ops allocations (and cached RAM for
 *      AGXW_G17_JOB_MEM_HOST), with >= 1.5 GiB headroom for agxw_g15_job_open,
 *      plus mandatory dc cvac inside uat_ops.write64.
 *   5. User-VM 42/42 UAT page-table manager + G15C compute
 *      command/shader encoder (cf. Mesa src/asahi/lib/ + compiler/) producing
 *      valid compute payloads.
 */

#include <stddef.h>
#include <stdint.h>

#include "agx_uat.h"
#include "agxw_agx3_boot.h"
#include "agxw_agx3_job.h"
#include "agxw_g15_boot.h"
#include "agxw_g15_job.h"
#include "agxw_kernel_uat.h"
#include "agxw_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exact J516c (T6031 / Mac15,9 / G15C) hardware and VA constants. */
#define G9_AGX_J516C_CHIP_ID UINT32_C(0x6031)
#define G9_AGX_J516C_BOARD_ID UINT32_C(0x46)
#define G9_AGX_J516C_PAGE_SIZE UINT64_C(0x4000)
#define G9_AGX_J516C_DRAM_BASE UINT64_C(0x10000000000)
#define G9_AGX_J516C_PHYS_LIMIT (UINT64_C(1) << 42)
#define G9_AGX_J516C_CARVEOUT_MAX (UINT64_C(16) << 20)
#define G9_AGX_J516C_COUNTER_HZ_NATIVE UINT64_C(24000000)

/* G15C user-VM apertures matching agxw_profile.c (AGXW_PROFILE_J516C),
 * agxw_g15_job.c, and Mesa src/asahi/lib/agx_va_runtime_hole.h. */
#define G9_AGX_J516C_USC_WINDOW_BASE UINT64_C(0x10000000000)
#define G9_AGX_J516C_VDM_COMPACT_BASE UINT64_C(0x1000000000)
#define G9_AGX_J516C_VDM_COMPACT_END UINT64_C(0x9000000000)
#define G9_AGX_J516C_KMD_HOLE1_START UINT64_C(0x1002000000)
#define G9_AGX_J516C_KMD_HOLE1_END UINT64_C(0x1080000000)
#define G9_AGX_J516C_KMD_HOLE2_START UINT64_C(0x7000000000)
#define G9_AGX_J516C_KMD_HOLE2_END UINT64_C(0x7100000000)

/* Minimum retained physical RAM recommended before calling agxw_g15_job_open()
 * on T6031 G15C (96 MiB PB + 384 MiB render UMA + 432 MiB compute UMA +
 * 512 MiB 16-unit TPC/Tilemap/CT + ~15 MiB compute/kernel objects + headroom). */
#define G9_AGX_J516C_JOB_OPEN_RECOMMENDED_BYTES (UINT64_C(1536) << 20)

enum g9_agx_contract_status {
    G9_AGX_OK = 0,
    G9_AGX_ERR_ARGUMENT = -1,
    G9_AGX_ERR_IDENTITY = -2,
    G9_AGX_ERR_MMIO_WINDOW = -3,
    G9_AGX_ERR_CARVEOUT_BOUNDS = -4,
    G9_AGX_ERR_CARVEOUT_OVERLAP = -5,
    G9_AGX_ERR_RAM_OVERLAP = -6,
    G9_AGX_ERR_HOOK_MISSING = -7,
    G9_AGX_ERR_VA_RANGE = -8
};

struct g9_agx_phys_range {
    uint64_t base;
    uint64_t size;
};

/* J516c hardware inventory supplied by the firmware ADT reader. */
struct g9_agx_j516c_resources {
    uint32_t chip_id;  /* must equal G9_AGX_J516C_CHIP_ID (0x6031) */
    uint32_t board_id; /* 0 = not checked; otherwise must equal 0x46 */
    struct g9_agx_phys_range sgx_mmio;
    struct g9_agx_phys_range asc_mmio;
    /* 7 iBoot carveouts from /arm-io/sgx and /arm-io/gfx-asc/segment-ranges[0].
     * gfx_data.cpu MUST be NULL (host never writes __DATA).
     * gfx_text.cpu is optional read-only view for macOS 27.3 detection. */
    struct agxw_g17_memory_region handoff;
    struct agxw_g17_memory_region ttbs;
    struct agxw_g17_memory_region pagetables;
    struct agxw_g17_memory_region shared_l2;
    struct agxw_g17_memory_region gfx_text;
    struct agxw_g17_memory_region gfx_data;
    struct agxw_g17_memory_region gfx_shared_ro;
};

/* Caller-provided predicate checking whether [base, base + size) overlaps any
 * OS/UEFI conventional memory range. Return 0 when proven disjoint, nonzero on
 * overlap or unknown. */
typedef int (*g9_agx_ram_overlap_fn)(void *ctx, uint64_t base, uint64_t size);

/* Validate exact T6031 MMIO bases/sizes, 16-KiB alignment, exact firmware
 * segment lengths, 42-bit DRAM bounds, pairwise disjointness, and optional
 * OS/UEFI RAM disjointness. Pure check: zero hardware access. */
int g9_agx_j516c_validate_resources(const struct g9_agx_j516c_resources *res,
                                    g9_agx_ram_overlap_fn ram_overlap,
                                    void *ram_ctx);

/* Fail-closed builder for struct agxw_g17_boot_config targeting J516c G15C.
 * Requires valid resources, all mandatory agxw_g17_boot_ops (including
 * clean_poc for non-snooping T6031 UAT), valid lower_root, uat_ops, graph_ops,
 * and a valid whole-MHz counter_hz in [1..1000] MHz. */
int g9_agx_j516c_init_boot_config(const struct g9_agx_j516c_resources *res,
                                  g9_agx_ram_overlap_fn ram_overlap,
                                  void *ram_ctx,
                                  const struct agxw_g17_boot_ops *ops,
                                  const struct agxw_kernel_uat_page *lower_root,
                                  const struct agxw_kernel_uat_ops *uat_ops,
                                  const struct agxw_g17_ops *graph_ops,
                                  uint64_t counter_hz,
                                  struct agxw_g17_boot_config *out_cfg);

/* Returns 1 if [va, va + size) lies wholly inside J516c user VA space
 * (excluding both KMD driver holes [0x10_0200_0000, 0x10_8000_0000) and
 * [0x70_0000_0000, 0x71_0000_0000)), 0 otherwise. */
int g9_agx_j516c_user_va_valid(uint64_t va, uint64_t size);

/* Returns 1 if [va, va + size) is a valid 4-byte-aligned VDM compact-aperture
 * range inside J516c user VA space, 0 otherwise. */
int g9_agx_j516c_vdm_va_valid(uint64_t va, uint64_t size);

/* Report exact byte sizes of the large heap/static G15C state structures so
 * UEFI callers never place them on the stack. */
void g9_agx_j516c_struct_sizes(size_t *boot_bytes, size_t *job_bytes,
                               size_t *g15_boot_state_bytes);

#ifdef __cplusplus
}
#endif

#endif /* G9_AGX_PLATFORM_H */
