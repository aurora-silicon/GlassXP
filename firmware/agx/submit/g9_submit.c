/* SPDX-License-Identifier: MIT */
/*
 * Freestanding ARM64 G15C (J516c / T6031 / 26B123) user UAT mapping and real
 * compute job submission / retirement.
 *
 * Zero mocks, zero render-job fabrication, zero dynamic heap allocation of
 * session state (all persistent structs live in static .bss).
 */

#include "g9_submit.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "agx_uat.h"
#include "agxw_boot_common.h"
#include "agxw_g15_boot.h"
#include "agxw_g15_job.h"
#include "agxw_kernel_uat.h"
#include "agxw_profile.h"
#include "kmd_uapi.h"

#if defined(_M_ARM64)
extern void g9_hw_log(const char *name, uint64_t a, uint64_t b, uint64_t c);
#define G9_ERR_LOG(name, a, b, c) \
    g9_hw_log((name), (uint64_t)(a), (uint64_t)(b), (uint64_t)(c))
#else
#define G9_ERR_LOG(name, a, b, c)                                              \
    do {                                                                       \
        (void)(name);                                                          \
        (void)(a);                                                             \
        (void)(b);                                                             \
        (void)(c);                                                             \
    } while (0)
#endif

/* ---- Compile-time VA geometry and capacity checks ------------------------- */

#define G9_PHYS_LIMIT       (UINT64_C(1) << 42)
#define G9_USER_VA_START    UINT64_C(0x4000)
#define G9_USER_VA_END      ((UINT64_C(1) << 42) - UINT64_C(0x8000))
#define G9_KMD_HOLE1_START  UINT64_C(0x1002000000)
#define G9_KMD_HOLE1_END    UINT64_C(0x1080000000)
#define G9_KMD_HOLE2_START  UINT64_C(0x7000000000)
#define G9_KMD_HOLE2_END    UINT64_C(0x7100000000)
#define G9_USC_WINDOW_END   (G9_USC_WINDOW_BASE + (UINT64_C(1) << 32))

#define G9_ARENA_PAGES      ((uint32_t)(G9_ARENA_SIZE / G9_SUBMIT_PAGE_SIZE))
#define G9_USC_PAGES        ((uint32_t)(G9_USC_SIZE / G9_SUBMIT_PAGE_SIZE))
#define G9_USC_HELPER_PAGES ((uint32_t)(G9_USC_HELPER_SIZE / G9_SUBMIT_PAGE_SIZE))
#define G9_PACKET_PAGES     ((uint32_t)(G9_PACKET_SIZE / G9_SUBMIT_PAGE_SIZE))
#define G9_DST_PAGES        ((uint32_t)(G9_DST_SIZE / G9_SUBMIT_PAGE_SIZE))
#define G9_MAX_BATCH_PAGES  G9_DST_PAGES

#define G9_CTX_MIN          5u
#define G9_CTX_MAX          62u
#define G9_L1_ENTRIES       ((uint32_t)(G9_SUBMIT_PAGE_SIZE / sizeof(uint64_t)))
#define G9_CMD_STREAM_MIN_BYTES 24u

_Static_assert(G9_SUBMIT_PAGE_SIZE == NTASI_AGX_UAT_PAGE_SIZE, "16 KiB UAT granule");
_Static_assert(G9_ARENA_SIZE == UINT64_C(0x40000), "arena must be 256 KiB");
_Static_assert(G9_USC_SIZE == UINT64_C(0x40000), "usc must be 256 KiB");
_Static_assert(G9_USC_HELPER_SIZE == UINT64_C(0x4000), "usc helper must be 16 KiB");
_Static_assert(G9_USC_HELPER_PA_OFFSET == G9_USC_SIZE - G9_USC_HELPER_SIZE,
               "usc helper must alias final 16 KiB page of usc");
_Static_assert(G9_PACKET_SIZE == 33u * G9_SUBMIT_PAGE_SIZE,
               "packet must hold the header plus 32 pages of texels");
_Static_assert(G9_DST_SIZE == UINT64_C(0x800000), "dst must be 8 MiB");
_Static_assert(G9_DST_PAGES == 512u, "dst must be 512 x 16 KiB pages");

_Static_assert((G9_ARENA_VA & (G9_ARENA_SIZE - 1u)) == 0u, "G9_ARENA_VA aligned");
_Static_assert((G9_USC_VA & (G9_USC_SIZE - 1u)) == 0u, "G9_USC_VA aligned");
_Static_assert(G9_USC_HELPER_VA == G9_USC_WINDOW_BASE &&
                   (G9_USC_HELPER_VA & (G9_USC_HELPER_SIZE - 1u)) == 0u,
               "G9_USC_HELPER_VA must be exact USC window base");
_Static_assert((G9_PACKET_VA & (G9_SUBMIT_PAGE_SIZE - 1u)) == 0u, "G9_PACKET_VA aligned");
_Static_assert((G9_DST_VA & (UINT64_C(0x400000) - 1u)) == 0u, "G9_DST_VA 4 MiB aligned");

_Static_assert(G9_ARENA_VA >= G9_USER_VA_START &&
                   G9_ARENA_VA + G9_ARENA_SIZE <= G9_KMD_HOLE1_START,
               "G9_ARENA_VA must lie below KMD Hole 1");
_Static_assert(G9_PACKET_VA >= G9_KMD_HOLE1_END &&
                   G9_PACKET_VA + G9_PACKET_SIZE + G9_SUBMIT_PAGE_SIZE <= G9_DST_VA,
               "G9_PACKET_VA must leave unmapped guard before G9_DST_VA");
_Static_assert(G9_DST_VA + G9_DST_SIZE <= G9_KMD_HOLE2_START,
               "G9_DST_VA must lie below KMD Hole 2");
_Static_assert(G9_USC_HELPER_VA + G9_USC_HELPER_SIZE + G9_SUBMIT_PAGE_SIZE <= G9_USC_VA,
               "G9_USC_HELPER_VA must leave unmapped guard before G9_USC_VA");
_Static_assert(G9_USC_VA > G9_USC_WINDOW_BASE &&
                   G9_USC_VA + G9_USC_SIZE <= G9_USC_WINDOW_END &&
                   G9_USC_VA + G9_USC_SIZE <= G9_USER_VA_END,
               "G9_USC_VA must lie at nonzero offset inside 4 GiB USC window");
_Static_assert(G9_MAX_BATCH_PAGES >= G9_ARENA_PAGES &&
                   G9_MAX_BATCH_PAGES >= G9_USC_PAGES &&
                   G9_MAX_BATCH_PAGES >= G9_USC_HELPER_PAGES &&
                   G9_MAX_BATCH_PAGES >= G9_PACKET_PAGES &&
                   G9_MAX_BATCH_PAGES >= G9_DST_PAGES,
               "static batch scratch covers largest renderer buffer");

/* ---- Static .bss session state (zero stack footprint) --------------------- */

struct g9_buffer_spec {
    uint64_t va;
    uint64_t pa;
    uint64_t size;
    uint32_t pages;
    uint8_t writable;
    uint8_t pad[3];
};

struct g9_submit_state {
    struct agxw_g17_job job;
    struct agxw_kernel_uat_mapper user_vm;
    uint64_t scratch_pages[G9_MAX_BATCH_PAGES];
    struct ntasi_agx_uat_path_snapshot scratch_journal[G9_MAX_BATCH_PAGES];

    struct agxw_g17_boot *boot;
    struct agxw_kernel_uat_page ttb0_root;
    struct agxw_kernel_uat_page ttb1_root;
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
    uint64_t arena_pa;
    uint64_t usc_pa;
    uint64_t packet_pa;
    uint64_t dst_pa;
    uint64_t last_ts_start;
    uint64_t last_ts_end;
    uint64_t last_elapsed_us;
    uint8_t attempted;
    uint8_t initialized;
    uint8_t faulted;
    uint8_t roots_from_uat_ops;
};

static struct g9_submit_state g_submit;

static const struct ntasi_agx_uat_params g9_uat_geom42 = {42u, 42u};

/* ---- Internal helpers ----------------------------------------------------- */

static int g9_fail(int err, int32_t upstream_status)
{
    g_submit.last_error = err;
    g_submit.last_upstream_status = upstream_status;
    return err;
}

static int g9_ranges_overlap(uint64_t a_base, uint64_t a_size,
                             uint64_t b_base, uint64_t b_size)
{
    if (a_size == 0u || b_size == 0u)
        return 0;
    if (a_base > UINT64_MAX - a_size || b_base > UINT64_MAX - b_size)
        return 1;
    return (a_base < b_base + b_size) && (b_base < a_base + a_size);
}

static int g9_phys_span_valid(uint64_t pa, uint64_t size)
{
    if (pa == 0u || size == 0u)
        return 0;
    if (((pa | size) & (G9_SUBMIT_PAGE_SIZE - 1u)) != 0u)
        return 0;
    if (pa >= G9_PHYS_LIMIT || size > G9_PHYS_LIMIT - pa)
        return 0;
    return 1;
}

static uint64_t g9_counter_hz(const struct agxw_g17_boot *boot)
{
    if (boot == NULL)
        return 0u;
    if (boot->config.counter_hz != 0u)
        return boot->config.counter_hz;
    if (boot->ticks_per_us != 0u)
        return (uint64_t)boot->ticks_per_us * UINT64_C(1000000);
    return 0u;
}

static uint64_t g9_us_to_ticks(const struct agxw_g17_boot *boot, uint64_t us)
{
    uint64_t hz = g9_counter_hz(boot);
    if (hz == 0u)
        return 0u;
    return (us / UINT64_C(1000000)) * hz +
           ((us % UINT64_C(1000000)) * hz) / UINT64_C(1000000);
}

static uint64_t g9_ticks_to_us(const struct agxw_g17_boot *boot, uint64_t ticks)
{
    uint64_t hz = g9_counter_hz(boot);
    if (hz == 0u)
        return 0u;
    return (ticks / hz) * UINT64_C(1000000) +
           ((ticks % hz) * UINT64_C(1000000)) / hz;
}

static int g9_boot_live(const struct agxw_g17_boot *boot)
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

static int g9_validate_boot_and_ops(const struct agxw_g17_boot *boot,
                                    const struct agxw_g17_job_ops *ops)
{
    const struct agxw_kernel_uat_ops *uops;

    if (!g9_boot_live(boot)) {
        G9_ERR_LOG("g9_init_boot_state",
                   boot != NULL ? (uint64_t)boot->running : 0u,
                   boot != NULL ? (uint64_t)boot->faulted : 0u,
                   boot != NULL ? (uint64_t)boot->config.is_g15c : 0u);
        return G9_SUBMIT_ERR_STATE;
    }
    if (ops == NULL || ops->allocate == NULL || ops->read_physical == NULL) {
        G9_ERR_LOG("g9_init_job_ops",
                   ops != NULL ? 1u : 0u,
                   (ops != NULL && ops->allocate != NULL) ? 1u : 0u,
                   (ops != NULL && ops->read_physical != NULL) ? 1u : 0u);
        return G9_SUBMIT_ERR_ARGUMENT;
    }
    if (boot->ops.barrier == NULL || boot->ops.tlbi_all == NULL ||
        boot->ops.clean_poc == NULL || boot->ops.sleep_us == NULL ||
        boot->ops.counter == NULL) {
        G9_ERR_LOG("g9_init_boot_ops",
                   boot->ops.clean_poc != NULL ? 1u : 0u,
                   boot->ops.barrier != NULL ? 1u : 0u,
                   boot->ops.counter != NULL ? 1u : 0u);
        return G9_SUBMIT_ERR_STATE;
    }
    if (g9_counter_hz(boot) == 0u) {
        G9_ERR_LOG("g9_init_counter_hz", boot->config.counter_hz,
                   (uint64_t)boot->ticks_per_us, 0u);
        return G9_SUBMIT_ERR_STATE;
    }
    if (boot->config.regions[AGXW_G17_REGION_TTBS].cpu == NULL ||
        boot->config.regions[AGXW_G17_REGION_TTBS].size < AGXW_G15C_TTBS_MIN ||
        boot->config.regions[AGXW_G17_REGION_HANDOFF].cpu == NULL ||
        boot->config.regions[AGXW_G17_REGION_HANDOFF].size < AGXW_G15C_HANDOFF_MIN) {
        G9_ERR_LOG("g9_init_regions",
                   boot->config.regions[AGXW_G17_REGION_TTBS].size,
                   boot->config.regions[AGXW_G17_REGION_HANDOFF].size, 0u);
        return G9_SUBMIT_ERR_STATE;
    }
    uops = &boot->config.uat_ops;
    if (uops->context == NULL || uops->allocate_page == NULL ||
        uops->free_page == NULL || uops->read64 == NULL ||
        uops->write64 == NULL || uops->sync_tlbi == NULL ||
        uops->resolve_page == NULL) {
        G9_ERR_LOG("g9_init_uat_ops",
                   (uops->allocate_page != NULL ? 1u : 0u) |
                       (uops->read64 != NULL ? 2u : 0u) |
                       (uops->write64 != NULL ? 4u : 0u) |
                       (uops->resolve_page != NULL ? 8u : 0u),
                   (uops->context != NULL ? 1u : 0u) |
                       (uops->free_page != NULL ? 2u : 0u) |
                       (uops->sync_tlbi != NULL ? 4u : 0u),
                   0u);
        return G9_SUBMIT_ERR_STATE;
    }
    if (boot->job_contexts != 0u) {
        G9_ERR_LOG("g9_init_job_busy", boot->job_contexts, 0u, 0u);
        return G9_SUBMIT_ERR_BUSY;
    }
    return G9_SUBMIT_OK;
}

static int g9_validate_buffers(const struct agxw_g17_boot *boot,
                               const struct g9_buffer_spec bufs[4])
{
    const struct agxw_hardware_profile *prof = agxw_profile_lookup(AGXW_PROFILE_J516C);
    uint32_t i, j;

    if (prof == NULL) {
        G9_ERR_LOG("g9_init_profile", AGXW_PROFILE_J516C, 0u, 0u);
        return G9_SUBMIT_ERR_STATE;
    }

    for (i = 0u; i < 4u; i++) {
        if (!g9_phys_span_valid(bufs[i].pa, bufs[i].size)) {
            G9_ERR_LOG("g9_init_pa_bounds", i, bufs[i].pa, bufs[i].size);
            return G9_SUBMIT_ERR_ARGUMENT;
        }
        if (!agxw_profile_user_range(prof, bufs[i].va, bufs[i].size)) {
            G9_ERR_LOG("g9_init_va_range", i, bufs[i].va, bufs[i].size);
            return G9_SUBMIT_ERR_ARGUMENT;
        }
        for (j = 0u; j < i; j++) {
            if (g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                                  bufs[j].pa, bufs[j].size)) {
                G9_ERR_LOG("g9_init_pa_overlap", ((uint64_t)i << 32) | j,
                           bufs[i].pa, bufs[j].pa);
                return G9_SUBMIT_ERR_ARGUMENT;
            }
        }
        for (j = 0u; j < AGXW_G17_REGIONS; j++) {
            if (g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                                  boot->config.regions[j].physical,
                                  boot->config.regions[j].size)) {
                G9_ERR_LOG("g9_init_carveout_overlap", i, j, bufs[i].pa);
                return G9_SUBMIT_ERR_ARGUMENT;
            }
        }
        if (g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                              boot->config.g15c_text.physical,
                              boot->config.g15c_text.size) ||
            g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                              boot->config.g15c_shared_ro.physical,
                              boot->config.g15c_shared_ro.size) ||
            (boot->config.lower_root.physical_address != 0u &&
             g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                               boot->config.lower_root.physical_address,
                               G9_SUBMIT_PAGE_SIZE))) {
            G9_ERR_LOG("g9_init_fw_overlap", i, bufs[i].pa, bufs[i].size);
            return G9_SUBMIT_ERR_ARGUMENT;
        }
    }
    if (!agxw_profile_user_range(prof, G9_USC_HELPER_VA, G9_USC_HELPER_SIZE)) {
        G9_ERR_LOG("g9_init_helper_va", G9_USC_HELPER_VA, G9_USC_HELPER_SIZE, 0u);
        return G9_SUBMIT_ERR_ARGUMENT;
    }
    return G9_SUBMIT_OK;
}

static int g9_find_free_context(const struct agxw_g17_boot *boot, uint32_t *out_ctx)
{
    uint32_t ctx;

    for (ctx = G9_CTX_MIN; ctx <= G9_CTX_MAX; ctx++) {
        uint64_t slot[2] = {0u, 0u};
        if ((boot->job_contexts & (UINT64_C(1) << ctx)) != 0u)
            continue;
        if (agxw_g17_boot_read_context(boot, ctx, slot) != 0)
            return G9_SUBMIT_ERR_STATE;
        if (slot[0] == 0u && slot[1] == 0u) {
            *out_ctx = ctx;
            return G9_SUBMIT_OK;
        }
    }
    G9_ERR_LOG("g9_init_no_ctx", boot->job_contexts, 0u, 0u);
    return G9_SUBMIT_ERR_BUSY;
}

/* Allocate and zero one 16 KiB user L1 root via boot->config.uat_ops (preferred),
 * falling back to ops->allocate(AGXW_G17_JOB_MEM_ROOT) only if uat_ops declines
 * level == 1. Never dereferences cpu_cookie on the uat_ops path. */
static int g9_alloc_user_root(struct agxw_g17_boot *boot,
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
    if (st == 0 && g9_phys_span_valid(page.physical_address, G9_SUBMIT_PAGE_SIZE) &&
        page.cpu_cookie != 0u) {
        /* Zero every L1 descriptor through uat_ops.write64 so each cache line is
         * also cleaned to PoC by the platform's UAT writer. */
        for (idx = 0u; idx < G9_L1_ENTRIES; idx++) {
            int32_t wst = uops->write64(uops->context, &page,
                                        idx * (uint32_t)sizeof(uint64_t), 0u);
            if (wst != 0) {
                G9_ERR_LOG("g9_init_root_zero", page.physical_address, idx,
                           (uint64_t)(uint32_t)wst);
                return g9_fail(G9_SUBMIT_ERR_UAT, wst);
            }
        }
        {
            uint64_t check = UINT64_MAX;
            int32_t rst = uops->read64(uops->context, &page, 0u, &check);
            if (rst != 0 || check != 0u) {
                G9_ERR_LOG("g9_init_root_verify", page.physical_address,
                           (uint64_t)(uint32_t)rst, check);
                return g9_fail(G9_SUBMIT_ERR_UAT, rst);
            }
        }
        *out_page = page;
        *used_uat_ops = 1u;
        return G9_SUBMIT_OK;
    }

    memset(&mem, 0, sizeof(mem));
    st = ops->allocate(ops->context, AGXW_G17_JOB_MEM_ROOT, G9_SUBMIT_PAGE_SIZE, &mem);
    if (st != 0 || mem.cpu == NULL ||
        !g9_phys_span_valid(mem.physical, G9_SUBMIT_PAGE_SIZE) ||
        mem.bytes < G9_SUBMIT_PAGE_SIZE) {
        G9_ERR_LOG("g9_init_root_alloc", (uint64_t)(uint32_t)st, mem.physical, mem.bytes);
        return g9_fail(G9_SUBMIT_ERR_ALLOC, st);
    }
    memset(mem.cpu, 0, (size_t)G9_SUBMIT_PAGE_SIZE);
    agxw_boot_clean_poc(boot, mem.cpu, (size_t)G9_SUBMIT_PAGE_SIZE);
    agxw_boot_barrier(boot);
    out_page->physical_address = mem.physical;
    out_page->cpu_cookie = (uint64_t)(uintptr_t)mem.cpu;
    out_page->platform_cookie = 0u;
    *used_uat_ops = 0u;
    return G9_SUBMIT_OK;
}

static int g9_map_buffer(const struct g9_buffer_spec *buf,
                         const struct ntasi_agx_uat_prot *prot)
{
    uint32_t p;
    int st;

    for (p = 0u; p < buf->pages; p++)
        g_submit.scratch_pages[p] = buf->pa + (uint64_t)p * G9_SUBMIT_PAGE_SIZE;

    st = agxw_kernel_uat_map_pages(&g_submit.user_vm, buf->va,
                                   g_submit.scratch_pages, buf->pages,
                                   prot, g_submit.scratch_journal,
                                   buf->pages);
    if (st != AGXW_KERNEL_UAT_OK) {
        G9_ERR_LOG("g9_init_uat_map", buf->va, buf->pa, (uint64_t)(uint32_t)st);
        return g9_fail(G9_SUBMIT_ERR_UAT, st);
    }
    return G9_SUBMIT_OK;
}

static int g9_verify_buffer_mapping(const struct g9_buffer_spec *buf,
                                    const struct ntasi_agx_uat_prot *prot,
                                    int full_scan)
{
    uint32_t p;

    for (p = 0u; p < buf->pages; p++) {
        uint64_t va;
        uint64_t expected_pa;
        uint64_t expected_pte = 0u;
        uint64_t actual_pa = 0u;
        uint64_t actual_pte = 0u;
        int st;

        if (!full_scan && p > 0u && p + 1u < buf->pages)
            continue;

        va = buf->va + (uint64_t)p * G9_SUBMIT_PAGE_SIZE;
        expected_pa = buf->pa + (uint64_t)p * G9_SUBMIT_PAGE_SIZE;
        st = ntasi_agx_uat_pte_encode(&g9_uat_geom42, expected_pa, prot, &expected_pte);
        if (st != NTASI_AGX_UAT_OK) {
            G9_ERR_LOG("g9_init_pte_encode", va, expected_pa, (uint64_t)(uint32_t)st);
            return g9_fail(G9_SUBMIT_ERR_UAT, st);
        }
        st = agxw_kernel_uat_translate(&g_submit.user_vm, va, &actual_pa, &actual_pte);
        if (st != AGXW_KERNEL_UAT_OK || actual_pa != expected_pa ||
            actual_pte != expected_pte) {
            G9_ERR_LOG("g9_init_uat_verify", va, actual_pa, actual_pte);
            return g9_fail(G9_SUBMIT_ERR_UAT, st != 0 ? st : -1);
        }
    }
    return G9_SUBMIT_OK;
}

static int g9_probe_buffer_phys(const struct agxw_g17_job_ops *ops,
                                const struct g9_buffer_spec *buf)
{
    uint32_t word = 0u;
    uint64_t tail_pa = buf->pa + buf->size - sizeof(word);
    int st;

    st = ops->read_physical(ops->context, buf->pa, &word, (uint32_t)sizeof(word));
    if (st != 0) {
        G9_ERR_LOG("g9_init_read_phys_head", buf->pa, buf->va, (uint64_t)(uint32_t)st);
        return g9_fail(G9_SUBMIT_ERR_READ_PHYS, st);
    }
    if (tail_pa != buf->pa) {
        st = ops->read_physical(ops->context, tail_pa, &word, (uint32_t)sizeof(word));
        if (st != 0) {
            G9_ERR_LOG("g9_init_read_phys_tail", tail_pa, buf->va, (uint64_t)(uint32_t)st);
            return g9_fail(G9_SUBMIT_ERR_READ_PHYS, st);
        }
    }
    return G9_SUBMIT_OK;
}

static void g9_log_compute_fault(const char *tag_name, int status, uint32_t tag,
                                 uint64_t elapsed_us, uint32_t polls)
{
    const struct agxw_g15_boot_state *bs =
        (g_submit.boot != NULL) ? (const struct agxw_g15_boot_state *)g_submit.boot->g15 : NULL;

    G9_ERR_LOG(tag_name, ((uint64_t)(uint32_t)status << 32) | (uint64_t)tag,
               elapsed_us, (uint64_t)polls);
    if (bs != NULL) {
        G9_ERR_LOG("g9_fault_gmmu", bs->first_fault_status, bs->first_fault_addr,
                   ((uint64_t)bs->halted << 32) | (uint64_t)bs->last_error_words[0]);
        G9_ERR_LOG("g9_fault_diag", bs->diag_words[6], bs->diag_words[7],
                   bs->diag_words[4]);
    }
}

static int g9_verify_cdm_stream_phys(const void *payload, uint32_t payload_bytes)
{
    const uint8_t *raw = (const uint8_t *)payload;
    uint64_t cs_base;
    uint64_t cs_end;
    uint64_t endpoints[2];
    uint32_t i;

    if (raw == NULL || payload_bytes < G9_CMD_STREAM_MIN_BYTES)
        return G9_SUBMIT_ERR_INVALID_CMD;

    cs_base = agxw_le_ld64(raw, 0x08u);
    cs_end = agxw_le_ld64(raw, 0x10u);
    if (cs_end <= cs_base || cs_end - cs_base < 4u)
        return G9_SUBMIT_ERR_INVALID_CMD;

    endpoints[0] = cs_base;
    endpoints[1] = cs_end - 4u;

    for (i = 0u; i < 2u; i++) {
        uint64_t va = endpoints[i];
        uint64_t page_va = va & ~(G9_SUBMIT_PAGE_SIZE - 1u);
        uint64_t page_off = va & (G9_SUBMIT_PAGE_SIZE - 1u);
        uint64_t page_pa = 0u;
        uint64_t pte = 0u;
        uint32_t word = 0u;
        int st;

        if (i == 1u && endpoints[1] == endpoints[0])
            break;

        st = agxw_kernel_uat_translate(&g_submit.user_vm, page_va, &page_pa, &pte);
        if (st != AGXW_KERNEL_UAT_OK) {
            G9_ERR_LOG("g9_submit_cdm_uat", va, (uint64_t)(uint32_t)st, 0u);
            return g9_fail(G9_SUBMIT_ERR_INVALID_CMD, st);
        }
        st = g_submit.job.ops.read_physical(g_submit.job.ops.context,
                                            page_pa + page_off, &word,
                                            (uint32_t)sizeof(word));
        if (st != 0) {
            G9_ERR_LOG("g9_submit_cdm_rphys", page_pa + page_off, va,
                       (uint64_t)(uint32_t)st);
            return g9_fail(G9_SUBMIT_ERR_READ_PHYS, st);
        }
    }
    return G9_SUBMIT_OK;
}

/* ---- Public API ----------------------------------------------------------- */

int g9_submit_init(struct agxw_g17_boot *boot, const struct agxw_g17_job_ops *ops,
                   uint64_t arena_pa, uint64_t usc_pa, uint64_t packet_pa,
                   uint64_t dst_pa)
{
    struct g9_buffer_spec bufs[5];
    struct ntasi_agx_uat_prot prot_rw;
    struct ntasi_agx_uat_prot prot_ro;
    struct agxw_g17_job_vm jvm;
    struct ntasi_kmd_uapi_cmd_compute init_cmd;
    uint64_t ttbat_check[2] = {0u, 0u};
    uint32_t ctx = 0u;
    uint8_t root0_from_uat = 0u;
    uint8_t root1_from_uat = 0u;
    uint32_t i;
    int st;

    if (g_submit.initialized || g_submit.attempted) {
        G9_ERR_LOG("g9_init_already", g_submit.initialized, g_submit.attempted,
                   g_submit.faulted);
        return g9_fail(G9_SUBMIT_ERR_STATE, 0);
    }

    st = g9_validate_boot_and_ops(boot, ops);
    if (st != G9_SUBMIT_OK)
        return g9_fail(st, 0);

    bufs[0].va = G9_ARENA_VA;
    bufs[0].pa = arena_pa;
    bufs[0].size = G9_ARENA_SIZE;
    bufs[0].pages = G9_ARENA_PAGES;
    bufs[0].writable = 1u;

    bufs[1].va = G9_USC_VA;
    bufs[1].pa = usc_pa;
    bufs[1].size = G9_USC_SIZE;
    bufs[1].pages = G9_USC_PAGES;
    bufs[1].writable = 0u;

    bufs[2].va = G9_PACKET_VA;
    bufs[2].pa = packet_pa;
    bufs[2].size = G9_PACKET_SIZE;
    bufs[2].pages = G9_PACKET_PAGES;
    bufs[2].writable = 0u;

    bufs[3].va = G9_DST_VA;
    bufs[3].pa = dst_pa;
    bufs[3].size = G9_DST_SIZE;
    bufs[3].pages = G9_DST_PAGES;
    bufs[3].writable = 1u;

    /* G15C requires a 16 KiB UX/RO helper page at exact USC window base
     * 0x100_0000_0000, aliased to the final 16 KiB page of the 256 KiB usc
     * allocation (usc_pa + 0x3c000). */
    bufs[4].va = G9_USC_HELPER_VA;
    bufs[4].pa = usc_pa + G9_USC_HELPER_PA_OFFSET;
    bufs[4].size = G9_USC_HELPER_SIZE;
    bufs[4].pages = G9_USC_HELPER_PAGES;
    bufs[4].writable = 0u;

    /* Validate the 4 caller allocations (pairwise disjoint & carveout-disjoint)
     * plus the USC helper VA range. bufs[4] intentionally aliases the tail page
     * of bufs[1] (usc_pa + 0x3c000). */
    st = g9_validate_buffers(boot, bufs);
    if (st != G9_SUBMIT_OK)
        return g9_fail(st, 0);

    st = g9_find_free_context(boot, &ctx);
    if (st != G9_SUBMIT_OK)
        return g9_fail(st, 0);

    if (ntasi_agx_uat_user_protection(true, true, &prot_rw) != NTASI_AGX_UAT_OK ||
        ntasi_agx_uat_user_protection(true, false, &prot_ro) != NTASI_AGX_UAT_OK) {
        G9_ERR_LOG("g9_init_prot", 0u, 0u, 0u);
        return g9_fail(G9_SUBMIT_ERR_UAT, 0);
    }

    /* Probe physical readability of all 4 caller-allocated buffers before allocating
     * any retained UAT or GPU job objects. */
    for (i = 0u; i < 4u; i++) {
        st = g9_probe_buffer_phys(ops, &bufs[i]);
        if (st != G9_SUBMIT_OK)
            return st;
    }

    /* Past this point we allocate retained hardware/UAT state: latch attempted. */
    memset(&g_submit, 0, sizeof(g_submit));
    g_submit.attempted = 1u;
    g_submit.boot = boot;
    g_submit.context = ctx;
    g_submit.arena_pa = arena_pa;
    g_submit.usc_pa = usc_pa;
    g_submit.packet_pa = packet_pa;
    g_submit.dst_pa = dst_pa;

    st = g9_alloc_user_root(boot, ops, &g_submit.ttb0_root, &root0_from_uat);
    if (st != G9_SUBMIT_OK)
        return st;
    st = g9_alloc_user_root(boot, ops, &g_submit.ttb1_root, &root1_from_uat);
    if (st != G9_SUBMIT_OK)
        return st;
    if (g_submit.ttb0_root.physical_address == g_submit.ttb1_root.physical_address) {
        G9_ERR_LOG("g9_init_dup_roots", g_submit.ttb0_root.physical_address,
                   g_submit.ttb1_root.physical_address, 0u);
        return g9_fail(G9_SUBMIT_ERR_ALLOC, 0);
    }
    for (i = 0u; i < 4u; i++) {
        if (g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                              g_submit.ttb0_root.physical_address, G9_SUBMIT_PAGE_SIZE) ||
            g9_ranges_overlap(bufs[i].pa, bufs[i].size,
                              g_submit.ttb1_root.physical_address, G9_SUBMIT_PAGE_SIZE)) {
            G9_ERR_LOG("g9_init_root_overlap", i, bufs[i].pa,
                       g_submit.ttb0_root.physical_address);
            return g9_fail(G9_SUBMIT_ERR_ALLOC, 0);
        }
    }
    g_submit.roots_from_uat_ops = (root0_from_uat && root1_from_uat) ? 1u : 0u;

    /* Configure 42/42 user UAT mapper backed by boot->config.uat_ops. */
    agxw_kernel_uat_init(&g_submit.user_vm, &boot->config.uat_ops);
    st = agxw_kernel_uat_configure_geometry(&g_submit.user_vm,
                                            &g_submit.ttb0_root,
                                            &g_submit.ttb1_root,
                                            G9_USER_VA_START,
                                            G9_USER_VA_END,
                                            &g9_uat_geom42);
    if (st != AGXW_KERNEL_UAT_OK) {
        G9_ERR_LOG("g9_init_uat_cfg", g_submit.ttb0_root.physical_address,
                   g_submit.ttb1_root.physical_address, (uint64_t)(uint32_t)st);
        return g9_fail(G9_SUBMIT_ERR_UAT, st);
    }

    /* Map all 5 user VA spans (arena, usc, packet, dst, and the 16 KiB UX
     * helper alias at 0x10000000000) in one batched TLBI scope (5 mapping slots
     * total, leaving 507 slots for agxw_g15_job_open_compute's 464 KMD objects). */
    agxw_kernel_uat_batch_begin(&g_submit.user_vm);
    for (i = 0u; i < 5u; i++) {
        const struct ntasi_agx_uat_prot *prot = bufs[i].writable ? &prot_rw : &prot_ro;
        st = g9_map_buffer(&bufs[i], prot);
        if (st != G9_SUBMIT_OK) {
            agxw_kernel_uat_batch_end(&g_submit.user_vm);
            return st;
        }
    }
    agxw_kernel_uat_batch_end(&g_submit.user_vm);

    /* Verify every single mapped leaf page (16 + 16 + 33 + 512 + 1 = 578 pages)
     * via real UAT translation through boot->config.uat_ops.read64. */
    for (i = 0u; i < 5u; i++) {
        const struct ntasi_agx_uat_prot *prot = bufs[i].writable ? &prot_rw : &prot_ro;
        st = g9_verify_buffer_mapping(&bufs[i], prot, 1);
        if (st != G9_SUBMIT_OK)
            return st;
    }

    /* Publish TTBAT[ctx] under the firmware handoff lock (cleans TTBAT to PoC + TLBI). */
    g_submit.ttb0 = ntasi_agx_uat_ttbr_encode(g_submit.ttb0_root.physical_address,
                                              (uint16_t)ctx);
    g_submit.ttb1 = ntasi_agx_uat_ttbr_encode(g_submit.ttb1_root.physical_address,
                                              (uint16_t)ctx);
    st = agxw_g15_boot_publish_context(boot, ctx, g_submit.ttb0, g_submit.ttb1);
    if (st != 0) {
        G9_ERR_LOG("g9_init_publish_ctx", ctx, g_submit.ttb0, (uint64_t)(uint32_t)st);
        return g9_fail(G9_SUBMIT_ERR_PUBLISH, st);
    }
    if (agxw_g17_boot_read_context(boot, ctx, ttbat_check) != 0 ||
        ttbat_check[0] != g_submit.ttb0 || ttbat_check[1] != g_submit.ttb1) {
        G9_ERR_LOG("g9_init_ttbat_readback", ctx, ttbat_check[0], ttbat_check[1]);
        return g9_fail(G9_SUBMIT_ERR_PUBLISH, -1);
    }

    /* Open a compute-only G15C job session (never fabricates a render job).
     * init_cmd is validated for admission only; agxw_g15_job_open_compute() does
     * not execute it on the GPU. */
    memset(&jvm, 0, sizeof(jvm));
    jvm.mapper = &g_submit.user_vm;
    jvm.context = ctx;
    jvm.ttb0 = g_submit.ttb0;
    jvm.ttb1 = g_submit.ttb1;

    memset(&init_cmd, 0, sizeof(init_cmd));
    init_cmd.cdm_ctrl_stream_base = G9_ARENA_VA;
    init_cmd.cdm_ctrl_stream_end = G9_ARENA_VA + 4u;

    st = agxw_g15_job_open_compute(&g_submit.job, boot, ops, NULL, &jvm,
                                   &init_cmd, sizeof(init_cmd));
    if (st != 0) {
        G9_ERR_LOG("g9_init_job_open", (uint64_t)(uint32_t)st,
                   (uint64_t)g_submit.job.trace.stage, g_submit.job.trace.detail);
        if (g_submit.job.published || g_submit.job.faulted || boot->faulted)
            g_submit.faulted = 1u;
        return g9_fail(G9_SUBMIT_ERR_JOB_OPEN, st);
    }

    /* Confirm all 5 user VA spans survived KMD object mapping intact. */
    for (i = 0u; i < 5u; i++) {
        const struct ntasi_agx_uat_prot *prot = bufs[i].writable ? &prot_rw : &prot_ro;
        st = g9_verify_buffer_mapping(&bufs[i], prot, 0);
        if (st != G9_SUBMIT_OK) {
            agxw_g15_job_fail_stop(&g_submit.job, AGXW_G17_JOB_ERR_MAPPING, bufs[i].va);
            g_submit.faulted = 1u;
            return st;
        }
    }

    g_submit.initialized = 1u;
    g_submit.last_error = G9_SUBMIT_OK;
    g_submit.last_upstream_status = 0;
    return G9_SUBMIT_OK;
}

int g9_submit_compute(const void *payload, uint32_t payload_bytes, uint32_t tag)
{
    struct agxw_g17_boot *boot = g_submit.boot;
    uint64_t ttbat_cur[2] = {0u, 0u};
    uint64_t start_ticks;
    uint64_t budget_ticks;
    uint64_t retired_tag;
    uint32_t expected_gen;
    uint32_t polls = 0u;
    int st;

    if (!g_submit.initialized || g_submit.faulted || !g9_boot_live(boot) ||
        !g_submit.job.published || g_submit.job.faulted) {
        G9_ERR_LOG("g9_submit_state", g_submit.initialized, g_submit.faulted,
                   boot != NULL ? (uint64_t)boot->faulted : 0u);
        return g9_fail(G9_SUBMIT_ERR_STATE, 0);
    }
    if (payload == NULL || payload_bytes < G9_CMD_STREAM_MIN_BYTES) {
        G9_ERR_LOG("g9_submit_arg", payload != NULL ? 1u : 0u,
                   (uint64_t)payload_bytes, (uint64_t)tag);
        return g9_fail(G9_SUBMIT_ERR_INVALID_CMD, 0);
    }
    if (g_submit.job.inflight_generation != 0u ||
        !agxw_g15_job_retirement_proven(&g_submit.job)) {
        G9_ERR_LOG("g9_submit_busy", (uint64_t)g_submit.job.inflight_generation,
                   (uint64_t)g_submit.job.inflight_count, (uint64_t)tag);
        return g9_fail(G9_SUBMIT_ERR_BUSY, 0);
    }
    if (agxw_g17_boot_read_context(boot, g_submit.context, ttbat_cur) != 0 ||
        ttbat_cur[0] != g_submit.ttb0 || ttbat_cur[1] != g_submit.ttb1) {
        G9_ERR_LOG("g9_submit_ttbat", (uint64_t)g_submit.context,
                   ttbat_cur[0], ttbat_cur[1]);
        return g9_fail(G9_SUBMIT_ERR_STATE, 0);
    }

    /* Validate compute payload before touching any GPU-visible state. Refusals
     * leave the session live and un-faulted. */
    st = agxw_g15_job_check_compute(&g_submit.job, payload, (size_t)payload_bytes);
    if (st != 0) {
        G9_ERR_LOG("g9_submit_check", (uint64_t)(uint32_t)st,
                   ((uint64_t)g_submit.job.refusal.detail.step << 32) |
                       (uint64_t)(uint32_t)g_submit.job.refusal.translate_status,
                   g_submit.job.refusal.detail.range_address);
        return g9_fail(G9_SUBMIT_ERR_INVALID_CMD, st);
    }

    /* Verify CDM stream endpoints are physically readable via ops->read_physical. */
    st = g9_verify_cdm_stream_phys(payload, payload_bytes);
    if (st != G9_SUBMIT_OK)
        return st;

    /* T6031 does not snoop CPU WB caches: clean all identity-mapped renderer
     * buffers (including usc_pa + 0x3c000 aliased at G9_USC_HELPER_VA) to PoC
     * before ringing the compute doorbell. */
    agxw_boot_clean_poc(boot, (const void *)(uintptr_t)g_submit.arena_pa,
                        (size_t)G9_ARENA_SIZE);
    agxw_boot_clean_poc(boot, (const void *)(uintptr_t)g_submit.usc_pa,
                        (size_t)G9_USC_SIZE);
    agxw_boot_clean_poc(boot, (const void *)(uintptr_t)g_submit.packet_pa,
                        (size_t)G9_PACKET_SIZE);
    agxw_boot_clean_poc(boot, (const void *)(uintptr_t)g_submit.dst_pa,
                        (size_t)G9_DST_SIZE);
    agxw_boot_barrier(boot);

    /* Ensure immediate doorbell (never deferred) and submit the compute job. */
    g_submit.job.defer_doorbell = 0u;
    expected_gen = g_submit.job.compute_generation + 1u;
    st = agxw_g15_job_submit_compute(&g_submit.job, payload,
                                     (size_t)payload_bytes, (uint64_t)tag);
    if (st != 0) {
        G9_ERR_LOG("g9_submit_kick", (uint64_t)(uint32_t)st, (uint64_t)tag,
                   g_submit.job.trace.detail);
        if (g_submit.job.faulted || boot->faulted) {
            g_submit.faulted = 1u;
            return g9_fail(G9_SUBMIT_ERR_FAULT, st);
        }
        return g9_fail(G9_SUBMIT_ERR_SUBMIT, st);
    }

    g_submit.submits++;
    g_submit.last_tag = tag;

    /* Bounded polling loop timed via boot->config.counter_hz with iteration
     * backstop so a stalled hardware counter cannot hang indefinitely. */
    start_ticks = agxw_boot_ticks(boot);
    budget_ticks = g9_us_to_ticks(boot, G9_SUBMIT_TIMEOUT_US);

    for (;;) {
        uint64_t now_ticks;
        uint64_t delta_ticks;
        uint64_t elapsed_us;
        int sv;

        retired_tag = ~(uint64_t)tag;
        sv = agxw_g15_job_service(&g_submit.job, &retired_tag);
        polls++;

        now_ticks = agxw_boot_ticks(boot);
        delta_ticks = (now_ticks >= start_ticks) ? (now_ticks - start_ticks) : 0u;
        elapsed_us = g9_ticks_to_us(boot, delta_ticks);

        if (sv == AGXW_G17_JOB_SERVICE_RETIRED) {
            uint64_t ts0 = 0u;
            uint64_t ts1 = 0u;

            if (retired_tag != (uint64_t)tag ||
                g_submit.job.compute_generation != expected_gen ||
                !agxw_g15_job_compute_generation_retired_proven(&g_submit.job,
                                                                expected_gen) ||
                !agxw_g15_job_retirement_proven(&g_submit.job)) {
                g_submit.last_polls = polls;
                g_submit.last_elapsed_us = elapsed_us;
                G9_ERR_LOG("g9_submit_retire_proof", retired_tag, (uint64_t)tag,
                           ((uint64_t)g_submit.job.compute_generation << 32) |
                               (uint64_t)expected_gen);
                agxw_g15_job_fail_stop(&g_submit.job, AGXW_G17_JOB_ERR_FIRMWARE,
                                       retired_tag);
                g_submit.faulted = 1u;
                return g9_fail(G9_SUBMIT_ERR_FAULT, sv);
            }

            agxw_boot_barrier(boot);
            (void)agxw_g15_job_read_compute_timestamps(&g_submit.job, expected_gen,
                                                       &ts0, &ts1);
            g_submit.retirements++;
            g_submit.last_generation = expected_gen;
            g_submit.last_polls = polls;
            g_submit.last_ts_start = ts0;
            g_submit.last_ts_end = ts1;
            g_submit.last_elapsed_us = elapsed_us;
            g_submit.last_error = G9_SUBMIT_OK;
            g_submit.last_upstream_status = 0;
            return G9_SUBMIT_OK;
        }

        if (sv == AGXW_G17_JOB_SERVICE_PENDING) {
            if ((budget_ticks != 0u && delta_ticks >= budget_ticks) ||
                polls >= G9_SUBMIT_MAX_POLLS) {
                g_submit.last_polls = polls;
                g_submit.last_elapsed_us = elapsed_us;
                agxw_g15_boot_clear_fault_capture(boot);
                agxw_g15_boot_capture_fault_snapshot(boot);
                agxw_g15_job_fail_stop(&g_submit.job, AGXW_G17_JOB_ERR_TIMEOUT,
                                       (uint64_t)tag);
                g9_log_compute_fault("g9_submit_timeout", AGXW_G17_JOB_ERR_TIMEOUT,
                                     tag, elapsed_us, polls);
                g_submit.faulted = 1u;
                return g9_fail(G9_SUBMIT_ERR_TIMEOUT, AGXW_G17_JOB_ERR_TIMEOUT);
            }
            agxw_g17_boot_sleep(boot, G9_SUBMIT_POLL_STEP_US);
            continue;
        }

        /* Service returned ERR_TIMEOUT, ERR_FIRMWARE (firmware halt / crash), or
         * unexpected IDLE while compute work was in flight: fail-stop cleanly. */
        g_submit.last_polls = polls;
        g_submit.last_elapsed_us = elapsed_us;
        if (sv == AGXW_G17_JOB_ERR_TIMEOUT) {
            agxw_g15_job_fail_stop(&g_submit.job, AGXW_G17_JOB_ERR_TIMEOUT,
                                   (uint64_t)tag);
            g9_log_compute_fault("g9_submit_core_timeout", sv, tag, elapsed_us, polls);
            g_submit.faulted = 1u;
            return g9_fail(G9_SUBMIT_ERR_TIMEOUT, sv);
        }

        agxw_g15_boot_clear_fault_capture(boot);
        agxw_g15_boot_capture_fault_snapshot(boot);
        agxw_g15_job_fail_stop(&g_submit.job,
                               sv < 0 ? sv : AGXW_G17_JOB_ERR_FIRMWARE,
                               (uint64_t)tag);
        g9_log_compute_fault("g9_submit_fault", sv, tag, elapsed_us, polls);
        g_submit.faulted = 1u;
        return g9_fail(G9_SUBMIT_ERR_FAULT, sv);
    }
}

void g9_submit_get_status(struct g9_submit_status *out)
{
    if (out == NULL)
        return;
    out->initialized = g_submit.initialized;
    out->faulted = g_submit.faulted;
    out->context = g_submit.context;
    out->submits = g_submit.submits;
    out->retirements = g_submit.retirements;
    out->last_tag = g_submit.last_tag;
    out->last_generation = g_submit.last_generation;
    out->last_polls = g_submit.last_polls;
    out->last_error = g_submit.last_error;
    out->last_upstream_status = g_submit.last_upstream_status;
    out->ttb0 = g_submit.ttb0;
    out->ttb1 = g_submit.ttb1;
    out->last_ts_start = g_submit.last_ts_start;
    out->last_ts_end = g_submit.last_ts_end;
    out->last_elapsed_us = g_submit.last_elapsed_us;
}
