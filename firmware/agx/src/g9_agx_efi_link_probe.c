/* SPDX-License-Identifier: MIT */
/*
 * Freestanding ARM64 UEFI EFI_APPLICATION closed-link probe.
 *
 * Linked with:
 *   lld-link /machine:arm64 /subsystem:efi_application /entry:EfiMain
 *            /nodefaultlib /opt:ref /opt:icf
 * against G9AgxG15cStandalone.lib to prove that agxw_g15_boot_run,
 * agxw_g15_job_open/submit/service, the UAT engine, the J516c profile, and
 * the J516c contract helpers compile and closed-link with zero WDK, CRT,
 * __chkstk, or unresolved external symbols.
 *
 * Not intended for live hardware execution: returns EFI_UNSUPPORTED unless
 * invoked with an impossible synthetic handle sentinel, keeping every symbol
 * live across /opt:ref dead-stripping without touching any hardware.
 */

#include <stddef.h>
#include <stdint.h>

#include "g9_agx_platform.h"

#define EFI_UNSUPPORTED (UINT64_C(0x8000000000000003))

/* Kept in .bss (never on the UEFI stack). */
static struct agxw_g17_boot g_probe_boot;
static struct agxw_g17_job g_probe_job;
static struct agxw_kernel_uat_mapper g_probe_mapper;
static struct agxw_g17_boot_config g_probe_cfg;
static struct agxw_g17_boot_ops g_probe_boot_ops;
static struct agxw_g17_job_ops g_probe_job_ops;
static struct agxw_g17_job_vm g_probe_vm;
static struct g9_agx_j516c_resources g_probe_res;
static struct agxw_g17_gpu_off_result g_probe_off;
static struct ntasi_agx_uat_path_snapshot g_probe_journal[4];
static uint8_t g_probe_cmd[448];

uintptr_t EfiMain(void *ImageHandle, void *SystemTable)
{
    uint64_t tag = 0u;
    uint64_t pa = 0u;
    uint64_t pte = 0u;
    uint64_t page_pa = UINT64_C(0x10000000000);
    struct ntasi_agx_uat_prot prot;
    size_t boot_sz = 0u, job_sz = 0u, g15_sz = 0u;
    int rc = 0;

    g9_agx_j516c_struct_sizes(&boot_sz, &job_sz, &g15_sz);

    /* Never executes under real UEFI firmware; opaque to linker /opt:ref. */
    if ((uintptr_t)ImageHandle == (uintptr_t)0x1u && SystemTable == NULL) {
        rc |= g9_agx_j516c_validate_resources(&g_probe_res, NULL, NULL);
        rc |= g9_agx_j516c_init_boot_config(
            &g_probe_res, NULL, NULL, &g_probe_boot_ops,
            &g_probe_cfg.lower_root, &g_probe_cfg.uat_ops,
            &g_probe_cfg.graph_ops, G9_AGX_J516C_COUNTER_HZ_NATIVE,
            &g_probe_cfg);
        rc |= g9_agx_j516c_user_va_valid(UINT64_C(0x1000800000), UINT64_C(0x4000));
        rc |= g9_agx_j516c_vdm_va_valid(UINT64_C(0x1000800000), UINT64_C(0x4000));

        (void)ntasi_agx_uat_user_protection(true, true, &prot);
        (void)ntasi_agx_uat_pte_encode(&ntasi_agx_uat_params_g15plus,
                                       page_pa, &prot, &pte);
        agxw_kernel_uat_init(&g_probe_mapper, &g_probe_cfg.uat_ops);
        rc |= agxw_kernel_uat_configure_geometry(
            &g_probe_mapper, &g_probe_cfg.lower_root, &g_probe_cfg.lower_root,
            0u, UINT64_MAX - (G9_AGX_J516C_PAGE_SIZE - 1u),
            &ntasi_agx_uat_params_g15plus);
        rc |= agxw_kernel_uat_map_pages(&g_probe_mapper, UINT64_C(0x1000800000),
                                        &page_pa, 1u, &prot, g_probe_journal, 4u);
        rc |= agxw_kernel_uat_translate(&g_probe_mapper, UINT64_C(0x1000800000),
                                        &pa, &pte);
        rc |= agxw_kernel_uat_unmap_pages(&g_probe_mapper, UINT64_C(0x1000800000),
                                          1u, g_probe_journal, 4u);

        rc |= agxw_g15_boot_run(&g_probe_boot, &g_probe_boot_ops, &g_probe_cfg);
        rc |= agxw_g15_boot_poll(&g_probe_boot);
        rc |= agxw_g15_boot_poll_events(&g_probe_boot);
        rc |= agxw_g15_boot_publish_context(&g_probe_boot, 5u, page_pa | 1u, page_pa | 1u);
        rc |= agxw_g15_boot_replace_context(&g_probe_boot, 5u, page_pa | 1u, page_pa | 1u);
        rc |= agxw_g15_boot_redirect_context(&g_probe_boot, 5u, page_pa | 1u, page_pa | 1u);
        rc |= (int)agxw_g15_boot_power_lost(&g_probe_boot);

        g_probe_vm.mapper = &g_probe_mapper;
        g_probe_vm.context = 5u;
        g_probe_vm.ttb0 = page_pa | 1u;
        g_probe_vm.ttb1 = page_pa | 1u;

        rc |= agxw_g15_job_open(&g_probe_job, &g_probe_boot, &g_probe_job_ops,
                                NULL, &g_probe_vm, g_probe_cmd, sizeof(g_probe_cmd));
        rc |= agxw_g15_job_open_compute(&g_probe_job, &g_probe_boot, &g_probe_job_ops,
                                        NULL, &g_probe_vm, g_probe_cmd, 128u);
        rc |= agxw_g15_job_submit(&g_probe_job, g_probe_cmd, sizeof(g_probe_cmd),
                                  1u, NULL);
        rc |= agxw_g15_job_submit_compute(&g_probe_job, g_probe_cmd, 128u, 2u);
        rc |= agxw_g15_job_flush_doorbell(&g_probe_job);
        rc |= agxw_g15_job_service(&g_probe_job, &tag);
        rc |= agxw_g15_job_recover(&g_probe_job);
        rc |= agxw_g15_job_scrub(&g_probe_job);
        rc |= agxw_g15_job_rebind_ex(&g_probe_job, &g_probe_vm, 0u);
        agxw_g15_job_fail_stop(&g_probe_job, AGXW_G17_JOB_ERR_TIMEOUT, 0u);

        rc |= agxw_g15_boot_recover(&g_probe_boot, 0, NULL, NULL);
        rc |= agxw_g15_boot_stop_retained(&g_probe_boot);
        rc |= agxw_g15_boot_gpu_off(&g_probe_boot, &g_probe_off);
        agxw_g15_boot_fault(&g_probe_boot, AGXW_G17_BOOT_ERR_TIMEOUT, 0u);

        return (uintptr_t)(rc != 0 || boot_sz == 0u || job_sz == 0u || g15_sz == 0u);
    }

    return (uintptr_t)EFI_UNSUPPORTED;
}
