/* SPDX-License-Identifier: MIT */
/*
 * Minimal 5-symbol bridge for linking AppleAgxWddm/core's single-ASC G15C
 * engine (agxw_g15_boot.c + agxw_g15_job.c + agxw_job_common.c) without
 * pulling in the multi-SoC dispatchers (agxw_agx3_boot.c, agxw_agx3_job.c,
 * agxw_agx3_graph.c) and their non-J516c G14/G16X/G17/G18 tables.
 *
 * Each implementation matches the exact contract of its upstream counterpart
 * in AppleAgxWddm/core/agxw_agx3_boot.c and agxw_agx3_job.c. Do NOT link this
 * object together with agxw_agx3_boot.obj or agxw_agx3_job.obj.
 */

#include <stddef.h>
#include <stdint.h>

#include "agx_uat.h"
#include "agxw_agx3_boot.h"
#include "agxw_agx3_job.h"
#include "agxw_boot_common.h"

void agxw_g17_boot_sleep(struct agxw_g17_boot *boot, uint32_t us)
{
    if (boot != NULL)
        agxw_boot_sleep_us(boot, us);
}

void agxw_g17_boot_invalidate(struct agxw_g17_boot *boot)
{
    if (boot != NULL)
        agxw_boot_tlbi_all(boot);
}

void agxw_g17_boot_invalidate_asid(struct agxw_g17_boot *boot, uint32_t asid)
{
    if (boot != NULL)
        agxw_boot_tlbi_asid(boot, asid);
}

int agxw_g17_boot_read_context(const struct agxw_g17_boot *boot, uint32_t ctx,
                               uint64_t out[2])
{
    const uint8_t *ttbs;
    uint64_t off;

    if (boot == NULL || out == NULL || ctx >= NTASI_AGX_UAT_NUM_CONTEXTS)
        return AGXW_G17_BOOT_ERR_ARGUMENT;
    ttbs = boot->config.regions[AGXW_G17_REGION_TTBS].cpu;
    off = (uint64_t)ctx * 16u;
    if (ttbs == NULL ||
        boot->config.regions[AGXW_G17_REGION_TTBS].size < off + 16u)
        return AGXW_G17_BOOT_ERR_ARGUMENT;
    out[0] = agxw_vol_ld64(ttbs, (size_t)off);
    out[1] = agxw_vol_ld64(ttbs, (size_t)off + 8u);
    return 0;
}

static uint64_t g9_payload_le(const void *payload, size_t bytes, size_t at,
                              unsigned width)
{
    const uint8_t *p = (const uint8_t *)payload;
    uint64_t v = 0u;
    unsigned i;

    for (i = 0u; p != NULL && i < width; i++) {
        if (at + i < bytes)
            v |= (uint64_t)p[at + i] << (8u * i);
    }
    return v;
}

void agxw_g17_job_compute_evidence(const struct agxw_g17_job *job,
                                   const void *payload, size_t bytes,
                                   uint32_t step, int32_t result,
                                   int32_t status,
                                   struct agxw_g17_job_refusal *out)
{
    if (out == NULL)
        return;
    out->status = result;
    out->translate_status = status;
    out->job_check = AGXW_G17_JOB_CHECK_COMPUTE;
    out->detail.step = step;
    out->mismatch = AGXW_G17_JOB_MISMATCH_NONE;
    out->mismatch_mask = 0u;
    out->compared = 0u;
    out->command[0] = g9_payload_le(payload, bytes, 0x08u, 8u);
    out->command[1] = g9_payload_le(payload, bytes, 0x10u, 8u);
    out->command[2] = g9_payload_le(payload, bytes, 0x00u, 4u) |
                      (g9_payload_le(payload, bytes, 0x04u, 4u) << 32);
    out->retained[0] = job != NULL ? job->generation : 0u;
    out->retained[1] = job != NULL ? job->compute_generation : 0u;
    out->retained[2] = job != NULL ? job->outer_head : 0u;
    out->retained[3] = job != NULL ? job->compute_owner : 0u;
    out->retained[4] = 0u;
}
