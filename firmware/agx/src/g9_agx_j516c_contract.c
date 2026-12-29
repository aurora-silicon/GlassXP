/* SPDX-License-Identifier: MIT */
/*
 * Pure freestanding J516c (T6031, M3 Max, G15C) resource admission, boot-config
 * builder, and user-VM VA range checks. Zero hardware touching.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "g9_agx_platform.h"

static int g9_range_overlaps(uint64_t a_base, uint64_t a_size,
                             uint64_t b_base, uint64_t b_size)
{
    if (a_size == 0u || b_size == 0u)
        return 0;
    if (a_base > UINT64_MAX - a_size || b_base > UINT64_MAX - b_size)
        return 1;
    return (a_base < b_base + b_size) && (b_base < a_base + a_size);
}

int g9_agx_j516c_validate_resources(const struct g9_agx_j516c_resources *res,
                                    g9_agx_ram_overlap_fn ram_overlap,
                                    void *ram_ctx)
{
    const struct agxw_g17_memory_region *regs[7];
    static const uint64_t mins[7] = {
        AGXW_G15C_HANDOFF_MIN,
        AGXW_G15C_TTBS_MIN,
        AGXW_G15C_PAGETABLES_MIN,
        AGXW_G15C_SHARED_L2_MIN,
        AGXW_G15C_TEXT_SIZE,
        AGXW_G15C_DATA_SIZE,
        AGXW_G15C_SHARED_RO_SIZE
    };
    uint64_t all_base[9];
    uint64_t all_size[9];
    size_t i, j;

    if (res == NULL)
        return G9_AGX_ERR_ARGUMENT;
    if (res->chip_id != G9_AGX_J516C_CHIP_ID)
        return G9_AGX_ERR_IDENTITY;
    if (res->board_id != 0u && res->board_id != G9_AGX_J516C_BOARD_ID)
        return G9_AGX_ERR_IDENTITY;

    if (res->sgx_mmio.base != AGXW_G15C_SGX_BASE ||
        res->sgx_mmio.size != AGXW_G15C_SGX_SIZE ||
        res->asc_mmio.base != AGXW_G15C_ASC_BASE ||
        res->asc_mmio.size != AGXW_G15C_ASC_SIZE)
        return G9_AGX_ERR_MMIO_WINDOW;

    regs[0] = &res->handoff;
    regs[1] = &res->ttbs;
    regs[2] = &res->pagetables;
    regs[3] = &res->shared_l2;
    regs[4] = &res->gfx_text;
    regs[5] = &res->gfx_data;
    regs[6] = &res->gfx_shared_ro;

    all_base[0] = res->sgx_mmio.base;
    all_size[0] = res->sgx_mmio.size;
    all_base[1] = res->asc_mmio.base;
    all_size[1] = res->asc_mmio.size;

    for (i = 0u; i < 7u; i++) {
        uint64_t pa = regs[i]->physical;
        uint64_t sz = regs[i]->size;

        if (sz == 0u || ((pa | sz) & (G9_AGX_J516C_PAGE_SIZE - 1u)) != 0u)
            return G9_AGX_ERR_CARVEOUT_BOUNDS;
        if (pa < G9_AGX_J516C_DRAM_BASE || pa >= G9_AGX_J516C_PHYS_LIMIT ||
            sz > G9_AGX_J516C_PHYS_LIMIT - pa)
            return G9_AGX_ERR_CARVEOUT_BOUNDS;
        if (i < 4u) {
            if (regs[i]->cpu == NULL || sz < mins[i] || sz > G9_AGX_J516C_CARVEOUT_MAX)
                return G9_AGX_ERR_CARVEOUT_BOUNDS;
        } else {
            if (sz != mins[i])
                return G9_AGX_ERR_CARVEOUT_BOUNDS;
        }
        /* Host must never map/write __DATA (index 5). */
        if (i == 5u && regs[i]->cpu != NULL)
            return G9_AGX_ERR_CARVEOUT_BOUNDS;

        if (ram_overlap != NULL && ram_overlap(ram_ctx, pa, sz) != 0)
            return G9_AGX_ERR_RAM_OVERLAP;

        all_base[2u + i] = pa;
        all_size[2u + i] = sz;
    }

    for (i = 0u; i < 9u; i++) {
        for (j = 0u; j < i; j++) {
            if (g9_range_overlaps(all_base[i], all_size[i],
                                  all_base[j], all_size[j]))
                return G9_AGX_ERR_CARVEOUT_OVERLAP;
        }
    }

    return G9_AGX_OK;
}

int g9_agx_j516c_init_boot_config(const struct g9_agx_j516c_resources *res,
                                  g9_agx_ram_overlap_fn ram_overlap,
                                  void *ram_ctx,
                                  const struct agxw_g17_boot_ops *ops,
                                  const struct agxw_kernel_uat_page *lower_root,
                                  const struct agxw_kernel_uat_ops *uat_ops,
                                  const struct agxw_g17_ops *graph_ops,
                                  uint64_t counter_hz,
                                  struct agxw_g17_boot_config *out_cfg)
{
    int st;

    if (out_cfg == NULL)
        return G9_AGX_ERR_ARGUMENT;
    memset(out_cfg, 0, sizeof(*out_cfg));

    if (res == NULL || ops == NULL || lower_root == NULL ||
        uat_ops == NULL || graph_ops == NULL)
        return G9_AGX_ERR_ARGUMENT;

    st = g9_agx_j516c_validate_resources(res, ram_overlap, ram_ctx);
    if (st != G9_AGX_OK)
        return st;

    /* T6031 G15C requires clean_poc (non-snooping UAT walker) plus all core
     * polled MMIO/barrier/TLBI/timer/allocator hooks. Fail closed if any is
     * missing rather than silently accepting a broken platform binding. */
    if (ops->read32 == NULL || ops->write32 == NULL ||
        ops->read64 == NULL || ops->write64 == NULL ||
        ops->sleep_us == NULL || ops->stall_us == NULL ||
        ops->counter == NULL || ops->barrier == NULL ||
        ops->tlbi_all == NULL || ops->clean_poc == NULL)
        return G9_AGX_ERR_HOOK_MISSING;

    if (uat_ops->allocate_page == NULL || uat_ops->read64 == NULL ||
        uat_ops->write64 == NULL || uat_ops->resolve_page == NULL)
        return G9_AGX_ERR_HOOK_MISSING;

    if (graph_ops->allocate == NULL || graph_ops->sync == NULL)
        return G9_AGX_ERR_HOOK_MISSING;

    if (lower_root->physical_address == 0u || lower_root->cpu_cookie == 0u ||
        (lower_root->physical_address & (G9_AGX_J516C_PAGE_SIZE - 1u)) != 0u ||
        lower_root->physical_address >= G9_AGX_J516C_PHYS_LIMIT)
        return G9_AGX_ERR_CARVEOUT_BOUNDS;

    if (counter_hz == 0u || (counter_hz % UINT64_C(1000000)) != 0u ||
        counter_hz / UINT64_C(1000000) > AGXW_G17_COUNTER_MAX_TICKS_PER_US)
        return G9_AGX_ERR_ARGUMENT;

    out_cfg->regions[AGXW_G17_REGION_HANDOFF] = res->handoff;
    out_cfg->regions[AGXW_G17_REGION_TTBS] = res->ttbs;
    out_cfg->regions[AGXW_G17_REGION_PAGETABLES] = res->pagetables;
    out_cfg->regions[AGXW_G17_REGION_SHARED_L2] = res->shared_l2;
    out_cfg->regions[AGXW_G17_REGION_DATA_GFX] = res->gfx_data;
    out_cfg->g15c_text = res->gfx_text;
    out_cfg->g15c_shared_ro = res->gfx_shared_ro;

    out_cfg->lower_root = *lower_root;
    out_cfg->uat_ops = *uat_ops;
    out_cfg->graph_ops = *graph_ops;
    out_cfg->counter_hz = counter_hz;
    out_cfg->is_g15c = 1u;
    out_cfg->chip_id = G9_AGX_J516C_CHIP_ID;
    if (res->gfx_text.cpu != NULL)
        out_cfg->fw_v27_3 = agxw_g17_fw_text_is_v27_3(res->gfx_text.cpu, res->gfx_text.size);

    return G9_AGX_OK;
}

int g9_agx_j516c_user_va_valid(uint64_t va, uint64_t size)
{
    const struct agxw_hardware_profile *prof = agxw_profile_lookup(AGXW_PROFILE_J516C);
    if (prof == NULL || size == 0u)
        return 0;
    return agxw_profile_user_range(prof, va, size) != 0 ? 1 : 0;
}

int g9_agx_j516c_vdm_va_valid(uint64_t va, uint64_t size)
{
    if (size == 0u || (va & 3u) != 0u)
        return 0;
    if (va < G9_AGX_J516C_VDM_COMPACT_BASE ||
        va >= G9_AGX_J516C_VDM_COMPACT_END ||
        size > G9_AGX_J516C_VDM_COMPACT_END - va)
        return 0;
    return g9_agx_j516c_user_va_valid(va, size);
}

void g9_agx_j516c_struct_sizes(size_t *boot_bytes, size_t *job_bytes,
                               size_t *g15_boot_state_bytes)
{
    if (boot_bytes != NULL)
        *boot_bytes = sizeof(struct agxw_g17_boot);
    if (job_bytes != NULL)
        *job_bytes = sizeof(struct agxw_g17_job);
    if (g15_boot_state_bytes != NULL)
        *g15_boot_state_bytes = sizeof(struct agxw_g15_boot_state);
}
