/* SPDX-License-Identifier: MIT */
/*
 * Freestanding ARM64 G15C (J516c / T6031 / 26B123) native TA+FS render UAT
 * mapping, command validation, submission, and bounded hardware retirement.
 *
 * All persistent job/UAT state lives in static .bss so UEFI stack usage stays
 * <= 1 KiB per call with zero dynamic allocations and zero FP/SIMD spills.
 */

#include "g9_render_submit.h"
#include "g9_depth.h"
#ifdef G9_HW_TEXEL
#include "g9_sampler.h"
_Static_assert(G9S_GAME_PACKET_VA == G9R_GAME_PACKET_VA &&
               G9S_GAME_PACKET_SIZE == G9R_GAME_PACKET_SIZE &&
               G9S_SAMPLER_DESC_OFF + G9S_SAMPLER_DESC_BYTES <= G9R_VERTEX_BUF_OFF,
               "the nearest sampler must stay in the firmware-owned packet and data pages");
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "agx_uat.h"
#include "agxw_agx3_uapi.h"
#include "agxw_boot_common.h"
#include "agxw_g15_boot.h"
#include "agxw_g15_job.h"
#include "agxw_kernel_uat.h"
#include "agxw_profile.h"
#include "kmd_uapi.h"

#if defined(_M_ARM64)
extern void g9_hw_log(const char *name, uint64_t a, uint64_t b, uint64_t c);
#define G9R_ERR_LOG(name, a, b, c) \
    g9_hw_log((name), (uint64_t)(a), (uint64_t)(b), (uint64_t)(c))
#else
#define G9R_ERR_LOG(name, a, b, c) \
    do {                           \
        (void)(name);              \
        (void)(a);                 \
        (void)(b);                 \
        (void)(c);                 \
    } while (0)
#endif

/* ---- Compile-time VA geometry checks ------------------------------------- */

#define G9R_PHYS_LIMIT      (UINT64_C(1) << 42)
#define G9R_USER_VA_START   UINT64_C(0x4000)
#define G9R_USER_VA_END     ((UINT64_C(1) << 42) - UINT64_C(0x8000))
#define G9R_KMD_HOLE1_START UINT64_C(0x1002000000)
#define G9R_KMD_HOLE1_END   UINT64_C(0x1080000000)
#define G9R_KMD_HOLE2_START UINT64_C(0x7000000000)
#define G9R_KMD_HOLE2_END   UINT64_C(0x7100000000)
#define G9R_USC_WINDOW_END  (G9R_USC_HELPER_VA + (UINT64_C(1) << 32))

#define G9R_VDM_PAGES         ((uint32_t)(G9R_VDM_SIZE / G9R_PAGE_SIZE))
#define G9R_DATA_PAGES        ((uint32_t)(G9R_DATA_SIZE / G9R_PAGE_SIZE))
#define G9R_COLOR_PAGES       ((uint32_t)(G9R_COLOR_SIZE / G9R_PAGE_SIZE))
#define G9R_USC_HELPER_PAGES  ((uint32_t)(G9R_USC_HELPER_SIZE / G9R_PAGE_SIZE))
#define G9R_USC_CODE_PAGES    ((uint32_t)(G9R_USC_CODE_SIZE / G9R_PAGE_SIZE))
#define G9R_GAME_PACKET_PAGES ((uint32_t)(G9R_GAME_PACKET_SIZE / G9R_PAGE_SIZE))
#define G9R_GAME_PLANES_PAGES ((uint32_t)(G9R_GAME_PLANES_SIZE / G9R_PAGE_SIZE))
#define G9R_MAX_BATCH_PAGES   G9R_GAME_PLANES_PAGES
#define G9R_BASE_SPANS           5u
#define G9R_DEPTH_SPANS          6u
#define G9R_GAME_SPANS           7u
#define G9R_GAME_DIRTY_SPANS     5u
#define G9R_GAME_FAST_POLL_LIMIT UINT32_C(200) /* 200 x 50 us = 10 ms fast window */
#define G9R_GAME_FAST_STEP_US    UINT32_C(1)

#define G9R_CTX_MIN     5u
#define G9R_CTX_MAX     62u
#define G9R_L1_ENTRIES  ((uint32_t)(G9R_PAGE_SIZE / sizeof(uint64_t)))

_Static_assert(G9R_PAGE_SIZE == NTASI_AGX_UAT_PAGE_SIZE, "16 KiB UAT granule");
_Static_assert(G9R_VDM_PAGES + G9R_DATA_PAGES + G9R_COLOR_PAGES +
               G9R_USC_HELPER_PAGES + G9R_USC_CODE_PAGES == G9R_TOTAL_USER_PAGES,
               "total user pages match G9R_TOTAL_USER_PAGES");
_Static_assert((G9R_GAME_PACKET_VA & (G9R_PAGE_SIZE - 1u)) == 0u &&
               (G9R_GAME_PACKET_SIZE & (G9R_PAGE_SIZE - 1u)) == 0u &&
               G9R_GAME_PACKET_SIZE >=
                   (UINT64_C(24) + UINT64_C(131072) + UINT64_C(16) * UINT64_C(24)) *
                       UINT64_C(4) &&
               G9R_GAME_PACKET_PAGES == 33u,
               "game packet span covers 24+131072+16*24 words in 33 x 16 KiB pages");
_Static_assert((G9R_GAME_PLANES_VA & (G9R_PAGE_SIZE - 1u)) == 0u &&
               (G9R_GAME_PLANES_SIZE & (G9R_PAGE_SIZE - 1u)) == 0u &&
               G9R_GAME_PLANES_SIZE >=
                   UINT64_C(2) * UINT64_C(1280) * UINT64_C(800) * UINT64_C(4) &&
               G9R_GAME_PLANES_PAGES == 512u,
               "game planes span covers 2 x 1280*800*4 in 512 x 16 KiB pages");
_Static_assert(G9R_TOTAL_USER_PAGES + G9R_GAME_PACKET_PAGES + G9R_GAME_PLANES_PAGES ==
               G9R_GAME_TOTAL_USER_PAGES && G9R_GAME_TOTAL_USER_PAGES == 811u,
               "game mode total user pages must equal 811");
_Static_assert(G9R_MAX_BATCH_PAGES >= G9R_VDM_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_DATA_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_COLOR_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_USC_HELPER_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_USC_CODE_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_GAME_PACKET_PAGES &&
               G9R_MAX_BATCH_PAGES >= G9R_GAME_PLANES_PAGES,
               "static batch scratch covers largest render or game span");
_Static_assert(G9R_GAME_SPANS + 464u <= AGXW_KERNEL_UAT_MAX_MAPPINGS,
               "7 game spans plus 464 G15C KMD objects fit UAT mapper");
_Static_assert(G9R_VDM_VA >= G9R_USER_VA_START &&
               G9R_VDM_VA + G9R_VDM_SIZE <= G9R_KMD_HOLE1_START,
               "VDM VA must lie below KMD Hole 1");
_Static_assert(G9R_DATA_VA >= G9R_KMD_HOLE1_END &&
               G9R_DATA_VA + G9R_DATA_SIZE + G9R_PAGE_SIZE <= G9R_GAME_PACKET_VA &&
               G9R_GAME_PACKET_VA + G9R_GAME_PACKET_SIZE + G9R_PAGE_SIZE <= G9R_GAME_PLANES_VA &&
               G9R_GAME_PLANES_VA + G9R_GAME_PLANES_SIZE + G9R_PAGE_SIZE <= G9R_COLOR_VA,
               "DATA, GAME_PACKET, GAME_PLANES, and COLOR VAs must leave unmapped guards");
_Static_assert(G9R_COLOR_VA + G9R_COLOR_SIZE <= G9R_KMD_HOLE2_START,
               "COLOR VA must lie below KMD Hole 2");
_Static_assert(G9R_DEPTH_PAGES == (uint32_t)(G9R_DEPTH_SIZE / G9R_PAGE_SIZE) &&
               G9R_DEPTH_PAGES <= G9R_MAX_BATCH_PAGES &&
               G9R_TOTAL_USER_PAGES + G9R_DEPTH_PAGES == G9R_DEPTH_TOTAL_USER_PAGES &&
               G9R_DEPTH_TOTAL_USER_PAGES == 526u &&
               G9R_DEPTH_SPANS + 464u <= AGXW_KERNEL_UAT_MAX_MAPPINGS,
               "depth ZLS backing fits batch scratch, UAT map slots, and 526-page contract");
_Static_assert(G9R_COLOR_VA + G9R_COLOR_SIZE + G9R_PAGE_SIZE <= G9R_DEPTH_VA &&
               G9R_DEPTH_VA + G9R_DEPTH_SIZE + G9R_PAGE_SIZE <= G9R_KMD_HOLE2_START,
               "DEPTH VA must leave unmapped guard pages between COLOR and KMD Hole 2");
_Static_assert(G9R_USC_HELPER_VA + G9R_USC_HELPER_SIZE + G9R_PAGE_SIZE <= G9R_USC_CODE_VA,
               "USC helper page must leave unmapped guard before USC code");
_Static_assert(G9R_USC_CODE_VA + G9R_USC_CODE_SIZE <= G9R_USC_WINDOW_END &&
               G9R_USC_CODE_VA + G9R_USC_CODE_SIZE <= G9R_USER_VA_END,
               "USC code must lie inside 4 GiB USC window and 42-bit user VA");

/* ---- Static .bss session state ------------------------------------------- */

struct g9r_span_spec {
    uint64_t va;
    uint64_t pa;
    void *cpu;
    uint64_t size;
    uint32_t pages;
    uint8_t writable;
    uint8_t pad[3];
};

struct g9r_clean_span {
    const void *cpu;
    uint64_t pa;
    uint64_t size;
};

struct g9r_submit_state {
    struct agxw_g17_job job;
    struct agxw_kernel_uat_mapper user_vm;
    uint64_t scratch_pages[G9R_MAX_BATCH_PAGES];
    struct ntasi_agx_uat_path_snapshot scratch_journal[G9R_MAX_BATCH_PAGES];

    struct agxw_g17_boot *boot;
    struct agxw_kernel_uat_page ttb0_root;
    struct agxw_kernel_uat_page ttb1_root;
    struct g9_render_buffers bufs;
    uint64_t game_packet_pa;
    void    *game_packet_cpu;
    uint64_t game_planes_pa;
    void    *game_planes_cpu;
    uint64_t depth_pa;
    void    *depth_cpu;
    struct g9r_clean_span dirty_clean[G9R_GAME_DIRTY_SPANS];
    uint64_t cached_counter_hz;
    uint64_t cached_budget_ticks;
    struct g9_render_program_meta meta;
    uint8_t cmd_scratch[G9R_RENDER_CMD_BYTES];

    uint32_t dirty_clean_count;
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
    uint8_t  attempted;
    uint8_t  initialized;
    uint8_t  faulted;
    uint8_t  roots_from_uat_ops;
    uint8_t  game_enabled;
    uint8_t  depth_enabled;
    uint8_t  pad[2];
};

static struct g9r_submit_state g_rsub;

static const struct ntasi_agx_uat_params g9r_uat_geom42 = {42u, 42u};

/* ---- Internal helpers ---------------------------------------------------- */

static int rsub_fail(int err, int32_t upstream)
{
    g_rsub.last_error = err;
    g_rsub.last_upstream_status = upstream;
    return err;
}

static uint32_t ld_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t ld_le64(const uint8_t *p)
{
    return (uint64_t)ld_le32(p) | ((uint64_t)ld_le32(p + 4u) << 32);
}

static int ranges_overlap(uint64_t a_base, uint64_t a_size,
                          uint64_t b_base, uint64_t b_size)
{
    if (a_size == 0u || b_size == 0u)
        return 0;
    if (a_base > UINT64_MAX - a_size || b_base > UINT64_MAX - b_size)
        return 1;
    return (a_base < b_base + b_size) && (b_base < a_base + a_size);
}

static int phys_span_valid(uint64_t pa, uint64_t size)
{
    if (pa == 0u || size == 0u)
        return 0;
    if (((pa | size) & (G9R_PAGE_SIZE - 1u)) != 0u)
        return 0;
    if (pa >= G9R_PHYS_LIMIT || size > G9R_PHYS_LIMIT - pa)
        return 0;
    return 1;
}

static int cpu_span_valid(const void *cpu, uint64_t size)
{
    uintptr_t base;

    if (cpu == NULL || size == 0u || size > (uint64_t)SIZE_MAX)
        return 0;
    base = (uintptr_t)cpu;
    if (base > UINTPTR_MAX - (uintptr_t)size)
        return 0;
    return 1;
}

static uint64_t counter_hz(const struct agxw_g17_boot *boot)
{
    if (boot == NULL)
        return 0u;
    if (boot->config.counter_hz != 0u)
        return boot->config.counter_hz;
    if (boot->ticks_per_us != 0u)
        return (uint64_t)boot->ticks_per_us * UINT64_C(1000000);
    return 0u;
}

static uint64_t us_to_ticks(const struct agxw_g17_boot *boot, uint64_t us)
{
    uint64_t hz = counter_hz(boot);
    if (hz == 0u)
        return 0u;
    return (us / UINT64_C(1000000)) * hz +
           ((us % UINT64_C(1000000)) * hz) / UINT64_C(1000000);
}

static uint64_t timeout_budget_ticks(const struct agxw_g17_boot *boot)
{
    uint64_t hz = counter_hz(boot);
    if (hz == 0u)
        return 0u;
    if (hz == g_rsub.cached_counter_hz && g_rsub.cached_budget_ticks != 0u)
        return g_rsub.cached_budget_ticks;
    return us_to_ticks(boot, G9R_SUBMIT_TIMEOUT_US);
}

static uint64_t ticks_to_us(const struct agxw_g17_boot *boot, uint64_t ticks)
{
    uint64_t hz = counter_hz(boot);
    if (hz == 0u)
        return 0u;
    if (hz == UINT64_C(24000000))
        return ticks / UINT64_C(24);
    if ((hz % UINT64_C(1000000)) == 0u)
        return ticks / (hz / UINT64_C(1000000));
    return (ticks / hz) * UINT64_C(1000000) +
           ((ticks % hz) * UINT64_C(1000000)) / hz;
}

static int boot_live(const struct agxw_g17_boot *boot)
{
    if (boot == NULL)
        return 0;
    if (!boot->running || boot->faulted || boot->powered_off || boot->g15 == NULL)
        return 0;
    if (boot->config.is_g15c != 1u)
        return 0;
    if (boot->config.chip_id != 0u && boot->config.chip_id != UINT32_C(0x6031))
        return 0;
    return 1;
}

static int validate_boot_and_ops(const struct agxw_g17_boot *boot,
                                 const struct agxw_g17_job_ops *ops)
{
    const struct agxw_kernel_uat_ops *uops;

    if (!boot_live(boot)) {
        G9R_ERR_LOG("g9r_boot_state",
                    boot != NULL ? (uint64_t)boot->running : 0u,
                    boot != NULL ? (uint64_t)boot->faulted : 0u,
                    boot != NULL ? (uint64_t)boot->config.is_g15c : 0u);
        return G9R_SUBMIT_ERR_STATE;
    }
    if (ops == NULL || ops->allocate == NULL || ops->read_physical == NULL) {
        G9R_ERR_LOG("g9r_job_ops",
                    ops != NULL ? 1u : 0u,
                    (ops != NULL && ops->allocate != NULL) ? 1u : 0u,
                    (ops != NULL && ops->read_physical != NULL) ? 1u : 0u);
        return G9R_SUBMIT_ERR_ARGUMENT;
    }
    if (boot->ops.barrier == NULL || boot->ops.tlbi_all == NULL ||
        boot->ops.clean_poc == NULL || boot->ops.sleep_us == NULL ||
        boot->ops.counter == NULL) {
        G9R_ERR_LOG("g9r_boot_ops",
                    boot->ops.clean_poc != NULL ? 1u : 0u,
                    boot->ops.barrier != NULL ? 1u : 0u,
                    boot->ops.counter != NULL ? 1u : 0u);
        return G9R_SUBMIT_ERR_STATE;
    }
    if (counter_hz(boot) == 0u)
        return G9R_SUBMIT_ERR_STATE;
    if (boot->config.regions[AGXW_G17_REGION_TTBS].cpu == NULL ||
        boot->config.regions[AGXW_G17_REGION_TTBS].size < AGXW_G15C_TTBS_MIN ||
        boot->config.regions[AGXW_G17_REGION_HANDOFF].cpu == NULL ||
        boot->config.regions[AGXW_G17_REGION_HANDOFF].size < AGXW_G15C_HANDOFF_MIN)
        return G9R_SUBMIT_ERR_STATE;
    uops = &boot->config.uat_ops;
    if (uops->context == NULL || uops->allocate_page == NULL ||
        uops->free_page == NULL || uops->read64 == NULL ||
        uops->write64 == NULL || uops->sync_tlbi == NULL ||
        uops->resolve_page == NULL)
        return G9R_SUBMIT_ERR_STATE;
    if (boot->job_contexts != 0u)
        return G9R_SUBMIT_ERR_BUSY;
    return G9R_SUBMIT_OK;
}

static int validate_buffers(const struct agxw_g17_boot *boot,
                            const struct g9r_span_spec *spans,
                            uint32_t span_count)
{
    const struct agxw_hardware_profile *prof = agxw_profile_lookup(AGXW_PROFILE_J516C);
    uint32_t i, j;

    if (prof == NULL)
        return G9R_SUBMIT_ERR_STATE;
    if (spans == NULL || span_count == 0u || span_count > G9R_GAME_SPANS)
        return G9R_SUBMIT_ERR_ARGUMENT;

    for (i = 0u; i < span_count; ++i) {
        if (!cpu_span_valid(spans[i].cpu, spans[i].size) ||
            !phys_span_valid(spans[i].pa, spans[i].size))
            return G9R_SUBMIT_ERR_ARGUMENT;
        if (spans[i].pages == 0u || spans[i].pages > G9R_MAX_BATCH_PAGES ||
            (uint64_t)spans[i].pages * G9R_PAGE_SIZE != spans[i].size)
            return G9R_SUBMIT_ERR_ARGUMENT;
        if ((spans[i].va & (G9R_PAGE_SIZE - 1u)) != 0u ||
            !agxw_profile_user_range(prof, spans[i].va, spans[i].size))
            return G9R_SUBMIT_ERR_ARGUMENT;
        for (j = i + 1u; j < span_count; ++j) {
            if (ranges_overlap(spans[i].va, spans[i].size,
                               spans[j].va, spans[j].size) ||
                ranges_overlap(spans[i].pa, spans[i].size,
                               spans[j].pa, spans[j].size) ||
                ranges_overlap((uint64_t)(uintptr_t)spans[i].cpu, spans[i].size,
                               (uint64_t)(uintptr_t)spans[j].cpu, spans[j].size))
                return G9R_SUBMIT_ERR_ARGUMENT;
        }
        for (j = 0u; j < AGXW_G17_REGIONS; ++j) {
            if (ranges_overlap(spans[i].pa, spans[i].size,
                               boot->config.regions[j].physical,
                               boot->config.regions[j].size))
                return G9R_SUBMIT_ERR_ARGUMENT;
        }
        if (ranges_overlap(spans[i].pa, spans[i].size,
                           boot->config.g15c_text.physical,
                           boot->config.g15c_text.size) ||
            ranges_overlap(spans[i].pa, spans[i].size,
                           boot->config.g15c_shared_ro.physical,
                           boot->config.g15c_shared_ro.size) ||
            (boot->config.lower_root.physical_address != 0u &&
             ranges_overlap(spans[i].pa, spans[i].size,
                            boot->config.lower_root.physical_address,
                            G9R_PAGE_SIZE)))
            return G9R_SUBMIT_ERR_ARGUMENT;
    }
    return G9R_SUBMIT_OK;
}

static int probe_span_phys(const struct agxw_g17_job_ops *ops,
                           const struct g9r_span_spec *sp)
{
    uint32_t word = 0u;
    uint64_t tail_pa = sp->pa + sp->size - sizeof(word);
    int st;

    st = ops->read_physical(ops->context, sp->pa, &word, (uint32_t)sizeof(word));
    if (st != 0) {
        G9R_ERR_LOG("g9r_rphys_head", sp->pa, sp->va, (uint64_t)(uint32_t)st);
        return rsub_fail(G9R_SUBMIT_ERR_READ_PHYS, st);
    }
    if (tail_pa != sp->pa) {
        st = ops->read_physical(ops->context, tail_pa, &word, (uint32_t)sizeof(word));
        if (st != 0) {
            G9R_ERR_LOG("g9r_rphys_tail", tail_pa, sp->va, (uint64_t)(uint32_t)st);
            return rsub_fail(G9R_SUBMIT_ERR_READ_PHYS, st);
        }
    }
    return G9R_SUBMIT_OK;
}

static int select_context(const struct agxw_g17_boot *boot, uint32_t *ctx_out)
{
    uint32_t ctx;
    for (ctx = G9R_CTX_MIN; ctx <= G9R_CTX_MAX; ++ctx) {
        uint64_t pair[2] = {0u, 0u};
        if ((boot->job_contexts & (UINT64_C(1) << ctx)) != 0u)
            continue;
        if (agxw_g17_boot_read_context(boot, ctx, pair) != 0)
            return G9R_SUBMIT_ERR_STATE;
        if (pair[0] == 0u && pair[1] == 0u) {
            *ctx_out = ctx;
            return G9R_SUBMIT_OK;
        }
    }
    G9R_ERR_LOG("g9r_no_ctx", boot->job_contexts, 0u, 0u);
    return G9R_SUBMIT_ERR_BUSY;
}

/* Allocate and zero one 16 KiB user L1 root via boot->config.uat_ops (preferred),
 * falling back to ops->allocate(AGXW_G17_JOB_MEM_ROOT) if uat_ops declines level 1.
 * Matches submit/g9_submit.c verbatim. */
static int alloc_user_root(struct agxw_g17_boot *boot,
                           const struct agxw_g17_job_ops *ops,
                           struct agxw_kernel_uat_page *out_page,
                           uint8_t *used_uat_ops)
{
    const struct agxw_kernel_uat_ops *uops = &boot->config.uat_ops;
    struct agxw_kernel_uat_page page;
    struct agxw_g17_job_memory mem;
    int32_t st;
    uint32_t idx;

    memset(&page, 0, sizeof(page));
    st = uops->allocate_page(uops->context, 1u, &page);
    if (st == 0 && phys_span_valid(page.physical_address, G9R_PAGE_SIZE) &&
        page.cpu_cookie != 0u) {
        for (idx = 0u; idx < G9R_L1_ENTRIES; ++idx) {
            int32_t wst = uops->write64(uops->context, &page,
                                        idx * (uint32_t)sizeof(uint64_t), 0u);
            if (wst != 0) {
                G9R_ERR_LOG("g9r_root_zero", page.physical_address, idx,
                            (uint64_t)(uint32_t)wst);
                return rsub_fail(G9R_SUBMIT_ERR_UAT, wst);
            }
        }
        {
            uint64_t check = UINT64_MAX;
            int32_t rst = uops->read64(uops->context, &page, 0u, &check);
            if (rst != 0 || check != 0u) {
                G9R_ERR_LOG("g9r_root_verify", page.physical_address,
                            (uint64_t)(uint32_t)rst, check);
                return rsub_fail(G9R_SUBMIT_ERR_UAT, rst);
            }
        }
        *out_page = page;
        *used_uat_ops = 1u;
        return G9R_SUBMIT_OK;
    }

    memset(&mem, 0, sizeof(mem));
    st = ops->allocate(ops->context, AGXW_G17_JOB_MEM_ROOT, G9R_PAGE_SIZE, &mem);
    if (st != 0 || mem.cpu == NULL ||
        !phys_span_valid(mem.physical, G9R_PAGE_SIZE) ||
        mem.bytes < G9R_PAGE_SIZE) {
        G9R_ERR_LOG("g9r_root_alloc", (uint64_t)(uint32_t)st, mem.physical, mem.bytes);
        return rsub_fail(G9R_SUBMIT_ERR_ALLOC, st);
    }
    memset(mem.cpu, 0, (size_t)G9R_PAGE_SIZE);
    agxw_boot_clean_poc(boot, mem.cpu, (size_t)G9R_PAGE_SIZE);
    agxw_boot_barrier(boot);
    out_page->physical_address = mem.physical;
    out_page->cpu_cookie = (uint64_t)(uintptr_t)mem.cpu;
    out_page->platform_cookie = 0u;
    *used_uat_ops = 0u;
    return G9R_SUBMIT_OK;
}

static int map_span(const struct g9r_span_spec *sp,
                    const struct ntasi_agx_uat_prot *prot)
{
    uint32_t i;
    int32_t ust;

    if (sp->pages == 0u || sp->pages > G9R_MAX_BATCH_PAGES ||
        (uint64_t)sp->pages * G9R_PAGE_SIZE != sp->size)
        return rsub_fail(G9R_SUBMIT_ERR_UAT, 0);

    for (i = 0u; i < sp->pages; ++i)
        g_rsub.scratch_pages[i] = sp->pa + (uint64_t)i * G9R_PAGE_SIZE;

    ust = agxw_kernel_uat_map_pages(&g_rsub.user_vm, sp->va,
                                    g_rsub.scratch_pages, sp->pages,
                                    prot, g_rsub.scratch_journal, sp->pages);
    if (ust != AGXW_KERNEL_UAT_OK) {
        G9R_ERR_LOG("g9r_uat_map", sp->va, sp->pa, (uint64_t)(uint32_t)ust);
        return rsub_fail(G9R_SUBMIT_ERR_UAT, ust);
    }
    return G9R_SUBMIT_OK;
}

static int verify_unmapped_page(uint64_t va)
{
    uint64_t got_pa = 0u;
    uint64_t got_pte = 0u;
    int32_t ust;

    ust = agxw_kernel_uat_translate(&g_rsub.user_vm, va, &got_pa, &got_pte);
    if (ust != NTASI_AGX_UAT_ERR_UNMAPPED) {
        G9R_ERR_LOG("g9r_guard_mapped", va, got_pa, (uint64_t)(uint32_t)ust);
        return rsub_fail(G9R_SUBMIT_ERR_UAT, ust == 0 ? -1 : ust);
    }
    return G9R_SUBMIT_OK;
}

static int verify_game_guards(void)
{
    static const uint64_t guards[4] = {
        G9R_GAME_PACKET_VA - G9R_PAGE_SIZE,
        G9R_GAME_PACKET_VA + G9R_GAME_PACKET_SIZE,
        G9R_GAME_PLANES_VA - G9R_PAGE_SIZE,
        G9R_GAME_PLANES_VA + G9R_GAME_PLANES_SIZE
    };
    uint32_t i;

    for (i = 0u; i < 4u; ++i) {
        int st = verify_unmapped_page(guards[i]);
        if (st != G9R_SUBMIT_OK)
            return st;
    }
    return G9R_SUBMIT_OK;
}

static int verify_depth_guards(void)
{
    static const uint64_t guards[2] = {
        G9R_DEPTH_VA - G9R_PAGE_SIZE,
        G9R_DEPTH_VA + G9R_DEPTH_SIZE
    };
    uint32_t i;

    for (i = 0u; i < 2u; ++i) {
        int st = verify_unmapped_page(guards[i]);
        if (st != G9R_SUBMIT_OK)
            return st;
    }
    return G9R_SUBMIT_OK;
}

static int verify_span_pages(const struct g9r_span_spec *sp,
                             const struct ntasi_agx_uat_prot *prot,
                             uint32_t *verified_pages_io)
{
    uint32_t i;
    for (i = 0u; i < sp->pages; ++i) {
        uint64_t va = sp->va + (uint64_t)i * G9R_PAGE_SIZE;
        uint64_t want_pa = sp->pa + (uint64_t)i * G9R_PAGE_SIZE;
        uint64_t want_pte = 0u;
        uint64_t got_pa = 0u;
        uint64_t got_pte = 0u;
        int32_t ust;

        ust = ntasi_agx_uat_pte_encode(&g9r_uat_geom42, want_pa, prot, &want_pte);
        if (ust != NTASI_AGX_UAT_OK) {
            G9R_ERR_LOG("g9r_pte_encode", va, want_pa, (uint64_t)(uint32_t)ust);
            return rsub_fail(G9R_SUBMIT_ERR_UAT, ust);
        }
        ust = agxw_kernel_uat_translate(&g_rsub.user_vm, va, &got_pa, &got_pte);
        if (ust != AGXW_KERNEL_UAT_OK || got_pa != want_pa || got_pte != want_pte) {
            G9R_ERR_LOG("g9r_uat_verify", va, got_pa, got_pte);
            return rsub_fail(G9R_SUBMIT_ERR_UAT, ust != 0 ? ust : -1);
        }
        if (verified_pages_io != NULL)
            (*verified_pages_io)++;
    }
    return G9R_SUBMIT_OK;
}

/* Verify the VDM root word is physically readable via ops->read_physical
 * and starts with G15C's canonical plain barrier 0x21000960. */
static int verify_vdm_stream_phys(const void *payload, uint32_t payload_bytes)
{
    uint64_t vdm_va;
    uint64_t page_va;
    uint64_t page_off;
    uint64_t page_pa = 0u;
    uint64_t pte = 0u;
    uint8_t head[4];
    int32_t ust;

    if (payload_bytes < 16u)
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, 0);

    vdm_va = ld_le64((const uint8_t *)payload + 8u);
    if ((vdm_va & 3u) != 0u)
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, 0);

    page_va = vdm_va & ~(G9R_PAGE_SIZE - 1u);
    page_off = vdm_va & (G9R_PAGE_SIZE - 1u);
    ust = agxw_kernel_uat_translate(&g_rsub.user_vm, page_va, &page_pa, &pte);
    if (ust != AGXW_KERNEL_UAT_OK)
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, ust);

    if (g_rsub.job.ops.read_physical(g_rsub.job.ops.context,
                                     page_pa + page_off, head, 4u) != 0)
        return rsub_fail(G9R_SUBMIT_ERR_READ_PHYS, 0);

    if (ld_le32(head) != G9R_VDM_BARRIER_G15C) {
        G9R_ERR_LOG("g9r_vdm_root", vdm_va, (uint64_t)ld_le32(head),
                    (uint64_t)G9R_VDM_BARRIER_G15C);
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, 0);
    }
    return G9R_SUBMIT_OK;
}

static void log_render_fault(const char *tag_name, int status, uint32_t tag,
                             uint64_t elapsed_us, uint32_t polls)
{
    const struct agxw_g15_boot_state *bs =
        (g_rsub.boot != NULL) ? (const struct agxw_g15_boot_state *)g_rsub.boot->g15 : NULL;

    G9R_ERR_LOG(tag_name, ((uint64_t)(uint32_t)status << 32) | (uint64_t)tag,
                elapsed_us, (uint64_t)polls);
    if (bs != NULL) {
        G9R_ERR_LOG("g9r_fault_gmmu", bs->first_fault_status, bs->first_fault_addr,
                    ((uint64_t)bs->halted << 32) | (uint64_t)bs->last_error_words[0]);
        G9R_ERR_LOG("g9r_fault_diag", bs->diag_words[6], bs->diag_words[7],
                    bs->diag_words[4]);
    }
}

static void build_game_clean_ranges(void)
{
    struct g9r_clean_span tmp[G9R_GAME_DIRTY_SPANS];
    uint32_t i, j, out_count;

    tmp[0] = (struct g9r_clean_span){
        g_rsub.bufs.vdm_cpu, g_rsub.bufs.vdm_pa, G9R_VDM_SIZE};
    tmp[1] = (struct g9r_clean_span){
        g_rsub.bufs.data_cpu, g_rsub.bufs.data_pa, G9R_DATA_SIZE};
    tmp[2] = (struct g9r_clean_span){
        g_rsub.bufs.color_cpu, g_rsub.bufs.color_pa, G9R_COLOR_SIZE};
    tmp[3] = (struct g9r_clean_span){
        g_rsub.game_packet_cpu, g_rsub.game_packet_pa, G9R_GAME_PACKET_SIZE};
    tmp[4] = (struct g9r_clean_span){
        g_rsub.game_planes_cpu, g_rsub.game_planes_pa, G9R_GAME_PLANES_SIZE};

    for (i = 1u; i < G9R_GAME_DIRTY_SPANS; ++i) {
        struct g9r_clean_span key = tmp[i];
        j = i;
        while (j > 0u && (uintptr_t)tmp[j - 1u].cpu > (uintptr_t)key.cpu) {
            tmp[j] = tmp[j - 1u];
            --j;
        }
        tmp[j] = key;
    }

    /* Coalesce only spans adjacent in both CPU VA and PA so unowned gaps are
     * never touched while contiguous DMA allocations take a single clean_poc. */
    out_count = 0u;
    for (i = 0u; i < G9R_GAME_DIRTY_SPANS; ++i) {
        if (out_count > 0u) {
            struct g9r_clean_span *prev = &g_rsub.dirty_clean[out_count - 1u];
            if ((uintptr_t)prev->cpu + (uintptr_t)prev->size == (uintptr_t)tmp[i].cpu &&
                prev->pa + prev->size == tmp[i].pa) {
                prev->size += tmp[i].size;
                continue;
            }
        }
        g_rsub.dirty_clean[out_count++] = tmp[i];
    }
    g_rsub.dirty_clean_count = out_count;
}

static void clean_render_buffers(struct agxw_g17_boot *boot, int include_usc)
{
    /* Delegate PoC maintenance to boot->ops.clean_poc() so platform.c's
     * verified Normal NC retained DMA pool short-circuits to barrier() with
     * zero per-line dc cvac loops, while write-back callers remain coherent. */
    if (g_rsub.game_enabled && g_rsub.dirty_clean_count != 0u) {
        uint32_t i;
        for (i = 0u; i < g_rsub.dirty_clean_count; ++i) {
            agxw_boot_clean_poc(boot, g_rsub.dirty_clean[i].cpu,
                                (size_t)g_rsub.dirty_clean[i].size);
        }
    } else {
        agxw_boot_clean_poc(boot, g_rsub.bufs.vdm_cpu, (size_t)G9R_VDM_SIZE);
        agxw_boot_clean_poc(boot, g_rsub.bufs.data_cpu, (size_t)G9R_DATA_SIZE);
        agxw_boot_clean_poc(boot, g_rsub.bufs.color_cpu, (size_t)G9R_COLOR_SIZE);
        if (g_rsub.game_enabled) {
            agxw_boot_clean_poc(boot, g_rsub.game_packet_cpu,
                                (size_t)G9R_GAME_PACKET_SIZE);
            agxw_boot_clean_poc(boot, g_rsub.game_planes_cpu,
                                (size_t)G9R_GAME_PLANES_SIZE);
        }
        if (g_rsub.depth_enabled) {
            agxw_boot_clean_poc(boot, g_rsub.depth_cpu,
                                (size_t)G9R_DEPTH_SIZE);
        }
    }
    if (include_usc) {
        agxw_boot_clean_poc(boot, g_rsub.bufs.usc_helper_cpu,
                            (size_t)G9R_USC_HELPER_SIZE);
        agxw_boot_clean_poc(boot, g_rsub.bufs.usc_code_cpu,
                            (size_t)G9R_USC_CODE_SIZE);
    }
    agxw_boot_barrier(boot);
}

static void wait_poll_step(struct agxw_g17_boot *boot, uint32_t polls)
{
    uint32_t waited_us;

    if (!g_rsub.game_enabled || polls > G9R_GAME_FAST_POLL_LIMIT) {
        agxw_g17_boot_sleep(boot, G9R_SUBMIT_POLL_STEP_US);
        return;
    }

    /* Native game mode: slice each 50 us service interval into 1 us waits for
     * the first 10 ms so retirement or firmware halt wakes within <= 1 us
     * without hammering ASC MMIO or weakening 10 s / 200,000-poll bounds. */
    for (waited_us = 0u; waited_us < G9R_SUBMIT_POLL_STEP_US;
         waited_us += G9R_GAME_FAST_STEP_US) {
        agxw_g17_boot_sleep(boot, G9R_GAME_FAST_STEP_US);
        if (agxw_g15_job_needs_settle(&g_rsub.job) ||
            agxw_g15_boot_halted(boot) ||
            boot->faulted)
            break;
    }
}

/* ---- Public API ---------------------------------------------------------- */

static int render_submit_init_common(struct agxw_g17_boot *boot,
                                     const struct agxw_g17_job_ops *ops,
                                     const struct g9_render_buffers *buffers,
                                     const struct g9_render_program_bundle *bundle,
                                     uint32_t game_mode,
                                     uint64_t packet_pa, void *packet_cpu,
                                     uint64_t planes_pa, void *planes_cpu,
                                     uint32_t depth_mode,
                                     uint64_t depth_pa, void *depth_cpu)
{
    struct g9r_span_spec spans[G9R_GAME_SPANS];
    struct ntasi_agx_uat_prot prot_rw;
    struct ntasi_agx_uat_prot prot_ux;
    struct agxw_g17_job_vm job_vm;
    struct g9_render_frame init_frame;
    uint64_t ttbat_check[2] = {0u, 0u};
    uint32_t ctx = 0u;
    uint32_t span_count =
        game_mode ? G9R_GAME_SPANS : (depth_mode ? G9R_DEPTH_SPANS : G9R_BASE_SPANS);
    uint32_t expected_pages =
        game_mode ? G9R_GAME_TOTAL_USER_PAGES
                  : (depth_mode ? G9R_DEPTH_TOTAL_USER_PAGES : G9R_TOTAL_USER_PAGES);
    uint32_t pre_verified = 0u;
    uint32_t verified = 0u;
    uint8_t root0_from_uat = 0u;
    uint8_t root1_from_uat = 0u;
    uint32_t i;
    int st;
    int32_t ust;

    if (g_rsub.initialized || g_rsub.attempted)
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);
    if (buffers == NULL || bundle == NULL || (game_mode && depth_mode))
        return rsub_fail(G9R_SUBMIT_ERR_ARGUMENT, 0);
    if (game_mode &&
        (packet_pa == 0u || packet_cpu == NULL ||
         planes_pa == 0u || planes_cpu == NULL))
        return rsub_fail(G9R_SUBMIT_ERR_ARGUMENT, 0);
    if (depth_mode && (depth_pa == 0u || depth_cpu == NULL))
        return rsub_fail(G9R_SUBMIT_ERR_ARGUMENT, 0);

    st = validate_boot_and_ops(boot, ops);
    if (st != G9R_SUBMIT_OK)
        return rsub_fail(st, 0);

    if (g9_render_validate_bundle(bundle) != G9R_ENCODE_OK)
        return rsub_fail(G9R_SUBMIT_ERR_ENCODE, 0);

    spans[0] = (struct g9r_span_spec){
        G9R_VDM_VA, buffers->vdm_pa, buffers->vdm_cpu,
        G9R_VDM_SIZE, G9R_VDM_PAGES, 1u, {0u, 0u, 0u}};
    spans[1] = (struct g9r_span_spec){
        G9R_DATA_VA, buffers->data_pa, buffers->data_cpu,
        G9R_DATA_SIZE, G9R_DATA_PAGES, 1u, {0u, 0u, 0u}};
    spans[2] = (struct g9r_span_spec){
        G9R_COLOR_VA, buffers->color_pa, buffers->color_cpu,
        G9R_COLOR_SIZE, G9R_COLOR_PAGES, 1u, {0u, 0u, 0u}};
    spans[3] = (struct g9r_span_spec){
        G9R_USC_HELPER_VA, buffers->usc_helper_pa, buffers->usc_helper_cpu,
        G9R_USC_HELPER_SIZE, G9R_USC_HELPER_PAGES, 0u, {0u, 0u, 0u}};
    spans[4] = (struct g9r_span_spec){
        G9R_USC_CODE_VA, buffers->usc_code_pa, buffers->usc_code_cpu,
        G9R_USC_CODE_SIZE, G9R_USC_CODE_PAGES, 0u, {0u, 0u, 0u}};
    if (game_mode) {
        spans[5] = (struct g9r_span_spec){
            G9R_GAME_PACKET_VA, packet_pa, packet_cpu,
            G9R_GAME_PACKET_SIZE, G9R_GAME_PACKET_PAGES, 0u, {0u, 0u, 0u}};
        spans[6] = (struct g9r_span_spec){
            G9R_GAME_PLANES_VA, planes_pa, planes_cpu,
            G9R_GAME_PLANES_SIZE, G9R_GAME_PLANES_PAGES, 0u, {0u, 0u, 0u}};
    } else if (depth_mode) {
        spans[5] = (struct g9r_span_spec){
            G9R_DEPTH_VA, depth_pa, depth_cpu,
            G9R_DEPTH_SIZE, G9R_DEPTH_PAGES, 1u, {0u, 0u, 0u}};
    }

    st = validate_buffers(boot, spans, span_count);
    if (st != G9R_SUBMIT_OK)
        return rsub_fail(st, 0);

    st = select_context(boot, &ctx);
    if (st != G9R_SUBMIT_OK)
        return rsub_fail(st, 0);

    /* ntasi_agx_uat_user_protection(read, write, &out):
     *   prot_rw: GPU RW, AttrIndex=2 uncached (VDM, DATA, COLOR)
     *   prot_ux: GPU RO, AttrIndex=2 uncached (USC_HELPER, USC_CODE,
     *            and game PACKET/PLANES readonly fragment inputs) */
    if (ntasi_agx_uat_user_protection(true, true, &prot_rw) != NTASI_AGX_UAT_OK ||
        ntasi_agx_uat_user_protection(true, false, &prot_ux) != NTASI_AGX_UAT_OK)
        return rsub_fail(G9R_SUBMIT_ERR_UAT, 0);

    /* Probe physical readability of all render buffers before allocating
     * any retained UAT or GPU job objects. */
    for (i = 0u; i < span_count; ++i) {
        st = probe_span_phys(ops, &spans[i]);
        if (st != G9R_SUBMIT_OK)
            return st;
    }

    /* Past this point we allocate retained hardware/UAT state: latch attempted. */
    memset(&g_rsub, 0, sizeof(g_rsub));
    g_rsub.attempted = 1u;
    g_rsub.boot = boot;
    g_rsub.context = ctx;
    g_rsub.bufs = *buffers;
    if (game_mode) {
        g_rsub.game_enabled = 1u;
        g_rsub.game_packet_pa = packet_pa;
        g_rsub.game_packet_cpu = packet_cpu;
        g_rsub.game_planes_pa = planes_pa;
        g_rsub.game_planes_cpu = planes_cpu;
        build_game_clean_ranges();
    } else if (depth_mode) {
        g_rsub.depth_enabled = 1u;
        g_rsub.depth_pa = depth_pa;
        g_rsub.depth_cpu = depth_cpu;
    }
    g_rsub.cached_counter_hz = counter_hz(boot);
    g_rsub.cached_budget_ticks = us_to_ticks(boot, G9R_SUBMIT_TIMEOUT_US);
    g_rsub.meta = bundle->meta;

    /* Install static USC helper page, shader containers, Ioto programs, VIT. */
    st = g9_render_install_program(bundle, buffers->vdm_cpu, buffers->data_cpu,
                                   buffers->usc_helper_cpu, buffers->usc_code_cpu);
    if (st != G9R_ENCODE_OK)
        return rsub_fail(G9R_SUBMIT_ERR_ENCODE, st);

#ifdef G9_HW_TEXEL
    /* install_program clears the data pages. Set up the immutable table
     * afterwards, before the initial cache clean or any doorbell. */
    if (!game_mode)
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);
    st = g9_sampler_install_game_atlas(buffers->data_cpu);
    if (st == G9S_OK)
        st = g9_sampler_validate_data_table(buffers->data_cpu, G9R_DATA_VA,
                                            G9S_GAME_ATLAS_SURFACE_VA,
                                            G9S_ATLAS_WIDTH, G9S_ATLAS_HEIGHT);
    if (st != G9S_OK)
        return rsub_fail(G9R_SUBMIT_ERR_ENCODE, st);
#endif
    /* Encode a valid minimal 64x64 clear-only initial render command for
     * agxw_g15_job_open() admission validation (not executed on the GPU). */
    memset(&init_frame, 0, sizeof(init_frame));
    init_frame.width = 64u;
    init_frame.height = 64u;
    init_frame.pixel_format = G9R_FMT_BGRA8_UNORM;
    init_frame.clear_rgba_bits[3] = UINT32_C(0x3f800000);
    st = g9_render_encode_frame(&g_rsub.meta, &init_frame,
                                buffers->vdm_cpu, buffers->data_cpu,
                                g_rsub.cmd_scratch, &g_rsub.last_vdm_bytes);
    if (st != G9R_ENCODE_OK)
        return rsub_fail(G9R_SUBMIT_ERR_ENCODE, st);

    st = alloc_user_root(boot, ops, &g_rsub.ttb0_root, &root0_from_uat);
    if (st != G9R_SUBMIT_OK)
        return st;
    st = alloc_user_root(boot, ops, &g_rsub.ttb1_root, &root1_from_uat);
    if (st != G9R_SUBMIT_OK)
        return st;
    if (g_rsub.ttb0_root.physical_address == g_rsub.ttb1_root.physical_address)
        return rsub_fail(G9R_SUBMIT_ERR_ALLOC, 0);
    for (i = 0u; i < span_count; ++i) {
        if (ranges_overlap(spans[i].pa, spans[i].size,
                           g_rsub.ttb0_root.physical_address, G9R_PAGE_SIZE) ||
            ranges_overlap(spans[i].pa, spans[i].size,
                           g_rsub.ttb1_root.physical_address, G9R_PAGE_SIZE))
            return rsub_fail(G9R_SUBMIT_ERR_ALLOC, 0);
    }
    g_rsub.roots_from_uat_ops = (root0_from_uat && root1_from_uat) ? 1u : 0u;

    /* Configure 42/42 user UAT mapper backed by boot->config.uat_ops. */
    agxw_kernel_uat_init(&g_rsub.user_vm, &boot->config.uat_ops);
    ust = agxw_kernel_uat_configure_geometry(&g_rsub.user_vm,
                                             &g_rsub.ttb0_root,
                                             &g_rsub.ttb1_root,
                                             G9R_USER_VA_START,
                                             G9R_USER_VA_END,
                                             &g9r_uat_geom42);
    if (ust != AGXW_KERNEL_UAT_OK) {
        G9R_ERR_LOG("g9r_uat_cfg", g_rsub.ttb0_root.physical_address,
                    g_rsub.ttb1_root.physical_address, (uint64_t)(uint32_t)ust);
        return rsub_fail(G9R_SUBMIT_ERR_UAT, ust);
    }

    /* Map all user VA spans (266 plain / 811 game pages) in one batched TLBI scope. */
    agxw_kernel_uat_batch_begin(&g_rsub.user_vm);
    for (i = 0u; i < span_count; ++i) {
        const struct ntasi_agx_uat_prot *prot = spans[i].writable ? &prot_rw : &prot_ux;
        st = map_span(&spans[i], prot);
        if (st != G9R_SUBMIT_OK) {
            agxw_kernel_uat_batch_end(&g_rsub.user_vm);
            return st;
        }
    }
    agxw_kernel_uat_batch_end(&g_rsub.user_vm);

    /* Verify every mapped leaf PTE and total page count before publishing TTBAT[ctx]. */
    for (i = 0u; i < span_count; ++i) {
        const struct ntasi_agx_uat_prot *prot = spans[i].writable ? &prot_rw : &prot_ux;
        st = verify_span_pages(&spans[i], prot, &pre_verified);
        if (st != G9R_SUBMIT_OK)
            return st;
    }
    if (pre_verified != expected_pages) {
        G9R_ERR_LOG("g9r_uat_count_pre", pre_verified, expected_pages, game_mode);
        return rsub_fail(G9R_SUBMIT_ERR_UAT, -1);
    }
    if (game_mode) {
        st = verify_game_guards();
        if (st != G9R_SUBMIT_OK)
            return st;
    } else if (depth_mode) {
        st = verify_depth_guards();
        if (st != G9R_SUBMIT_OK)
            return st;
    }

    /* Encode ASID into TTB0/TTB1 via ntasi_agx_uat_ttbr_encode() and publish TTBAT[ctx]. */
    g_rsub.ttb0 = ntasi_agx_uat_ttbr_encode(g_rsub.ttb0_root.physical_address,
                                            (uint16_t)ctx);
    g_rsub.ttb1 = ntasi_agx_uat_ttbr_encode(g_rsub.ttb1_root.physical_address,
                                            (uint16_t)ctx);

    st = agxw_g15_boot_publish_context(boot, ctx, g_rsub.ttb0, g_rsub.ttb1);
    if (st != 0) {
        G9R_ERR_LOG("g9r_publish_ctx", ctx, g_rsub.ttb0, (uint64_t)(uint32_t)st);
        return rsub_fail(G9R_SUBMIT_ERR_PUBLISH, st);
    }

    if (agxw_g17_boot_read_context(boot, ctx, ttbat_check) != 0 ||
        ttbat_check[0] != g_rsub.ttb0 || ttbat_check[1] != g_rsub.ttb1) {
        G9R_ERR_LOG("g9r_ttbat_readback", ctx, ttbat_check[0], ttbat_check[1]);
        return rsub_fail(G9R_SUBMIT_ERR_PUBLISH, -1);
    }

    /* Open full native G15C render + compute job engine (TA + FS + CP queues).
     * agxw_g15_job_open() requires a valid render command in (first, first_bytes)
     * for admission validation; it does not execute it on the GPU. */
    memset(&job_vm, 0, sizeof(job_vm));
    job_vm.context = ctx;
    job_vm.ttb0 = g_rsub.ttb0;
    job_vm.ttb1 = g_rsub.ttb1;
    job_vm.mapper = &g_rsub.user_vm;

    clean_render_buffers(boot, 1);

    st = agxw_g15_job_open(&g_rsub.job, boot, ops, NULL, &job_vm,
                           g_rsub.cmd_scratch, G9R_RENDER_CMD_BYTES);
    if (st != 0) {
        G9R_ERR_LOG("g9r_job_open", (uint64_t)(uint32_t)st,
                    (uint64_t)g_rsub.job.trace.stage, g_rsub.job.trace.detail);
        if (g_rsub.job.published || g_rsub.job.faulted || boot->faulted)
            g_rsub.faulted = 1u;
        return rsub_fail(G9R_SUBMIT_ERR_JOB_OPEN, st);
    }

    /* Confirm every mapped user page (266 plain / 811 game pages) survived KMD
     * object mapping intact, along with unmapped game guard pages. */
    for (i = 0u; i < span_count; ++i) {
        const struct ntasi_agx_uat_prot *prot = spans[i].writable ? &prot_rw : &prot_ux;
        st = verify_span_pages(&spans[i], prot, &verified);
        if (st != G9R_SUBMIT_OK) {
            agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_MAPPING, spans[i].va);
            g_rsub.faulted = 1u;
            return st;
        }
    }
    if (verified != expected_pages) {
        G9R_ERR_LOG("g9r_uat_count_post", verified, expected_pages, game_mode);
        agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_MAPPING, verified);
        g_rsub.faulted = 1u;
        return rsub_fail(G9R_SUBMIT_ERR_UAT, -1);
    }
    if (game_mode) {
        st = verify_game_guards();
        if (st != G9R_SUBMIT_OK) {
            agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_MAPPING,
                                   G9R_GAME_PACKET_VA);
            g_rsub.faulted = 1u;
            return st;
        }
    } else if (depth_mode) {
        st = verify_depth_guards();
        if (st != G9R_SUBMIT_OK) {
            agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_MAPPING,
                                   G9R_DEPTH_VA);
            g_rsub.faulted = 1u;
            return st;
        }
    }

    g_rsub.verified_pages = verified;
    g_rsub.initialized = 1u;
    g_rsub.last_error = G9R_SUBMIT_OK;
    g_rsub.last_upstream_status = 0;
    return G9R_SUBMIT_OK;
}

int g9_render_submit_init(struct agxw_g17_boot *boot,
                          const struct agxw_g17_job_ops *ops,
                          const struct g9_render_buffers *buffers,
                          const struct g9_render_program_bundle *bundle)
{
    return render_submit_init_common(boot, ops, buffers, bundle,
                                     0u, 0u, NULL, 0u, NULL,
                                     0u, 0u, NULL);
}

int g9_render_submit_init_depth(struct agxw_g17_boot *boot,
                                const struct agxw_g17_job_ops *ops,
                                const struct g9_render_buffers *buffers,
                                const struct g9_render_program_bundle *bundle,
                                uint64_t depth_pa, void *depth_cpu)
{
    return render_submit_init_common(boot, ops, buffers, bundle,
                                     0u, 0u, NULL, 0u, NULL,
                                     1u, depth_pa, depth_cpu);
}

int g9_render_submit_init_game(struct agxw_g17_boot *boot,
                               const struct agxw_g17_job_ops *ops,
                               const struct g9_render_buffers *buffers,
                               const struct g9_render_program_bundle *bundle,
                               uint64_t packet_pa, void *packet_cpu,
                               uint64_t planes_pa, void *planes_cpu)
{
    return render_submit_init_common(boot, ops, buffers, bundle,
                                     1u, packet_pa, packet_cpu,
                                     planes_pa, planes_cpu,
                                     0u, 0u, NULL);
}

int g9_render_submit_set_cluster_mode(uint32_t mode)
{
    if (!g_rsub.initialized || g_rsub.faulted || !boot_live(g_rsub.boot))
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);
    if (mode > 1u)
        return rsub_fail(G9R_SUBMIT_ERR_ARGUMENT, 0);
    if (g_rsub.job.inflight_generation != 0u ||
        !agxw_g15_job_retirement_proven(&g_rsub.job))
        return rsub_fail(G9R_SUBMIT_ERR_BUSY, 0);

    agxw_g15_job_set_cluster_ta_mode(&g_rsub.job, mode);
    g_rsub.cluster_ta_mode = mode;
    return G9R_SUBMIT_OK;
}

static int submit_command_internal(const void *payload, uint32_t payload_bytes,
                                   uint32_t tag, int precheck_vm)
{
    struct agxw_g17_boot *boot = g_rsub.boot;
    uint64_t start_ticks;
    uint64_t budget_ticks;
    uint64_t retired_tag;
    uint32_t expected_gen;
    uint32_t polls = 0u;
    int st;

    if (!g_rsub.initialized || g_rsub.faulted || !boot_live(boot) ||
        !g_rsub.job.published || g_rsub.job.faulted) {
        G9R_ERR_LOG("g9r_submit_state", g_rsub.initialized, g_rsub.faulted,
                    boot != NULL ? (uint64_t)boot->faulted : 0u);
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);
    }
    if (payload == NULL || payload_bytes < 240u) {
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, 0);
    }
    if (g_rsub.job.inflight_generation != 0u)
        return rsub_fail(G9R_SUBMIT_ERR_BUSY, 0);

    if (precheck_vm) {
        uint64_t ttbat_cur[2] = {0u, 0u};

        if (!agxw_g15_job_retirement_proven(&g_rsub.job))
            return rsub_fail(G9R_SUBMIT_ERR_BUSY, 0);

        if (agxw_g17_boot_read_context(boot, g_rsub.context, ttbat_cur) != 0 ||
            ttbat_cur[0] != g_rsub.ttb0 || ttbat_cur[1] != g_rsub.ttb1)
            return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);

        /* Validate render UAPI + VA ranges before ringing any doorbell. Refusals
         * leave the session live and un-faulted. */
        st = agxw_g15_job_check_render_vm(&g_rsub.job, &g_rsub.user_vm,
                                          payload, (size_t)payload_bytes);
        if (st != 0) {
            G9R_ERR_LOG("g9r_check_render", (uint64_t)(uint32_t)st,
                        ((uint64_t)g_rsub.job.refusal.detail.step << 32) |
                        (uint64_t)(uint32_t)g_rsub.job.refusal.translate_status,
                        g_rsub.job.refusal.detail.range_address);
            return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, st);
        }
    }

    st = verify_vdm_stream_phys(payload, payload_bytes);
    if (st != G9R_SUBMIT_OK)
        return st;

    /* Fail-closed ZLS packet + per-page GPU-RW UAT validation resolving
     * AppleAgxWddm/core agxw_g15_job.c's missing ZLS check in validate_render_cmd(). */
    st = g9r_depth_validate_render_cmd(payload, payload_bytes, &g_rsub.user_vm,
                                       g_rsub.depth_enabled,
                                       G9R_DEPTH_VA, G9R_DEPTH_SIZE);
    if (st != G9R_DEPTH_OK) {
        G9R_ERR_LOG("g9r_check_depth", (uint64_t)(uint32_t)st,
                    g_rsub.depth_enabled, G9R_DEPTH_VA);
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, st);
    }

#ifdef G9_HW_TEXEL
    /* Fail-closed sampler_heap==0 / sampler_count==0 gate closing the
     * agxw_g15_job.c validate_render_cmd() admission gap on G15C. */
    st = g9_sampler_validate_render_cmd(payload, payload_bytes);
    if (st != G9S_OK) {
        G9R_ERR_LOG("g9r_check_sampler", (uint64_t)(uint32_t)st, 0u, 0u);
        return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, st);
    }
#endif

    if (g_rsub.job.generation == UINT32_MAX)
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);

    /* Clean all dirty render buffers to PoC before ringing FS/TA doorbells. */
    clean_render_buffers(boot, 0);

    g_rsub.job.defer_doorbell = 0u;
    expected_gen = g_rsub.job.generation + 1u;
    /* agxw_g15_job_submit() proves prior retirement, verifies TTBAT[ctx], and
     * runs full validate_render_cmd() (all 8 UAT range walks + UAPI checks)
     * before mutating any GPU state or ringing doorbells. */
    st = agxw_g15_job_submit(&g_rsub.job, payload, (size_t)payload_bytes,
                             (uint64_t)tag, NULL);
    if (st != 0) {
        if (g_rsub.job.faulted || boot->faulted) {
            G9R_ERR_LOG("g9r_submit_kick", (uint64_t)(uint32_t)st, (uint64_t)tag,
                        g_rsub.job.trace.detail);
            g_rsub.faulted = 1u;
            return rsub_fail(G9R_SUBMIT_ERR_FAULT, st);
        }
        if (st == AGXW_G17_JOB_ERR_TRANSLATE) {
            G9R_ERR_LOG("g9r_check_render", (uint64_t)(uint32_t)st,
                        ((uint64_t)g_rsub.job.refusal.detail.step << 32) |
                        (uint64_t)(uint32_t)g_rsub.job.refusal.translate_status,
                        g_rsub.job.refusal.detail.range_address);
            return rsub_fail(G9R_SUBMIT_ERR_INVALID_CMD, st);
        }
        if (st == AGXW_G17_JOB_ERR_BUSY)
            return rsub_fail(G9R_SUBMIT_ERR_BUSY, st);
        if (st == AGXW_G17_JOB_ERR_STATE)
            return rsub_fail(G9R_SUBMIT_ERR_STATE, st);
        G9R_ERR_LOG("g9r_submit_kick", (uint64_t)(uint32_t)st, (uint64_t)tag,
                    g_rsub.job.trace.detail);
        return rsub_fail(G9R_SUBMIT_ERR_SUBMIT, st);
    }

    g_rsub.submits++;
    g_rsub.last_tag = tag;

    start_ticks = agxw_boot_ticks(boot);
    budget_ticks = timeout_budget_ticks(boot);

    /* In native game mode, avoid an immediate t=0 ASC MMIO poll right on the
     * heels of ringing the TA doorbell when work has not already retired. */
    if (g_rsub.game_enabled &&
        !agxw_g15_job_needs_settle(&g_rsub.job) &&
        !agxw_g15_boot_halted(boot) &&
        !boot->faulted) {
        wait_poll_step(boot, 0u);
    }

    for (;;) {
        uint64_t now_ticks;
        uint64_t delta_ticks;
        int sv;

        retired_tag = ~(uint64_t)tag;
        sv = agxw_g15_job_service(&g_rsub.job, &retired_tag);
        polls++;

        now_ticks = agxw_boot_ticks(boot);
        delta_ticks = (now_ticks >= start_ticks) ? (now_ticks - start_ticks) : 0u;

        if (sv == AGXW_G17_JOB_SERVICE_RETIRED) {
            uint64_t ta_s = 0u, ta_e = 0u, fs_s = 0u, fs_e = 0u;
            uint64_t elapsed_us = ticks_to_us(boot, delta_ticks);

            /* With inflight_count == 0 (order_count == 0),
             * agxw_g15_job_generation_retired_proven() delegates directly to
             * agxw_g15_job_retirement_proven(); avoid running it twice in
             * game mode while preserving probe mode verbatim. */
            if (retired_tag != (uint64_t)tag ||
                g_rsub.job.generation != expected_gen ||
                g_rsub.job.inflight_generation != 0u ||
                g_rsub.job.inflight_count != 0u ||
                !agxw_g15_job_generation_retired_proven(&g_rsub.job, expected_gen) ||
                (!g_rsub.game_enabled && !agxw_g15_job_retirement_proven(&g_rsub.job))) {
                g_rsub.last_polls = polls;
                g_rsub.last_elapsed_us = elapsed_us;
                agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_FIRMWARE,
                                       retired_tag);
                log_render_fault("g9r_retire_proof", sv, tag, elapsed_us, polls);
                g_rsub.faulted = 1u;
                return rsub_fail(G9R_SUBMIT_ERR_FAULT, sv);
            }

            agxw_boot_barrier(boot);
            (void)agxw_g15_job_read_timestamps(&g_rsub.job, expected_gen,
                                               &ta_s, &ta_e, &fs_s, &fs_e);
            g_rsub.retirements++;
            g_rsub.last_generation = expected_gen;
            g_rsub.last_polls = polls;
            g_rsub.last_ta_start = ta_s;
            g_rsub.last_ta_end = ta_e;
            g_rsub.last_frag_start = fs_s;
            g_rsub.last_frag_end = fs_e;
            g_rsub.last_elapsed_us = elapsed_us;
            g_rsub.last_error = G9R_SUBMIT_OK;
            g_rsub.last_upstream_status = 0;
            return G9R_SUBMIT_OK;
        }

        if (sv == AGXW_G17_JOB_SERVICE_PENDING) {
            if ((budget_ticks != 0u && delta_ticks >= budget_ticks) ||
                polls >= G9R_SUBMIT_MAX_POLLS) {
                uint64_t elapsed_us = ticks_to_us(boot, delta_ticks);
                g_rsub.last_polls = polls;
                g_rsub.last_elapsed_us = elapsed_us;
                agxw_g15_boot_clear_fault_capture(boot);
                agxw_g15_boot_capture_fault_snapshot(boot);
                agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_TIMEOUT,
                                       (uint64_t)tag);
                log_render_fault("g9r_timeout", AGXW_G17_JOB_ERR_TIMEOUT,
                                 tag, elapsed_us, polls);
                g_rsub.faulted = 1u;
                return rsub_fail(G9R_SUBMIT_ERR_TIMEOUT, AGXW_G17_JOB_ERR_TIMEOUT);
            }
            wait_poll_step(boot, polls);
            continue;
        }

        {
            uint64_t elapsed_us = ticks_to_us(boot, delta_ticks);
            g_rsub.last_polls = polls;
            g_rsub.last_elapsed_us = elapsed_us;
            if (sv == AGXW_G17_JOB_ERR_TIMEOUT) {
                agxw_g15_job_fail_stop(&g_rsub.job, AGXW_G17_JOB_ERR_TIMEOUT, (uint64_t)tag);
                log_render_fault("g9r_core_timeout", sv, tag, elapsed_us, polls);
                g_rsub.faulted = 1u;
                return rsub_fail(G9R_SUBMIT_ERR_TIMEOUT, sv);
            }

            agxw_g15_boot_clear_fault_capture(boot);
            agxw_g15_boot_capture_fault_snapshot(boot);
            agxw_g15_job_fail_stop(&g_rsub.job,
                                   sv < 0 ? sv : AGXW_G17_JOB_ERR_FIRMWARE,
                                   (uint64_t)tag);
            log_render_fault("g9r_fw_fault", sv, tag, elapsed_us, polls);
            g_rsub.faulted = 1u;
            return rsub_fail(G9R_SUBMIT_ERR_FAULT, sv);
        }
    }
}

int g9_render_submit_command(const void *payload, uint32_t payload_bytes,
                             uint32_t tag)
{
    return submit_command_internal(payload, payload_bytes, tag, 1);
}

int g9_render_submit_frame(const struct g9_render_frame *frame, uint32_t tag)
{
    uint32_t vdm_bytes = 0u;
    int st;

    if (!g_rsub.initialized || g_rsub.faulted || !boot_live(g_rsub.boot))
        return rsub_fail(G9R_SUBMIT_ERR_STATE, 0);
    if (frame == NULL)
        return rsub_fail(G9R_SUBMIT_ERR_ARGUMENT, 0);

    st = g9_render_encode_frame(&g_rsub.meta, frame,
                                g_rsub.bufs.vdm_cpu, g_rsub.bufs.data_cpu,
                                g_rsub.cmd_scratch, &vdm_bytes);
    if (st != G9R_ENCODE_OK)
        return rsub_fail(G9R_SUBMIT_ERR_ENCODE, st);

    g_rsub.last_vdm_bytes = vdm_bytes;
    return submit_command_internal(g_rsub.cmd_scratch, G9R_RENDER_CMD_BYTES,
                                   tag, g_rsub.game_enabled ? 0 : 1);
}

void g9_render_submit_get_status(struct g9_render_submit_status *out)
{
    if (out == NULL)
        return;
    out->initialized = g_rsub.initialized;
    out->faulted = g_rsub.faulted;
    out->context = g_rsub.context;
    out->cluster_ta_mode = g_rsub.cluster_ta_mode;
    out->verified_pages = g_rsub.verified_pages;
    out->submits = g_rsub.submits;
    out->retirements = g_rsub.retirements;
    out->last_tag = g_rsub.last_tag;
    out->last_generation = g_rsub.last_generation;
    out->last_polls = g_rsub.last_polls;
    out->last_vdm_bytes = g_rsub.last_vdm_bytes;
    out->last_error = g_rsub.last_error;
    out->last_upstream_status = g_rsub.last_upstream_status;
    out->ttb0 = g_rsub.ttb0;
    out->ttb1 = g_rsub.ttb1;
    out->last_ta_start = g_rsub.last_ta_start;
    out->last_ta_end = g_rsub.last_ta_end;
    out->last_frag_start = g_rsub.last_frag_start;
    out->last_frag_end = g_rsub.last_frag_end;
    out->last_elapsed_us = g_rsub.last_elapsed_us;
    out->depth_enabled = g_rsub.depth_enabled;
}
