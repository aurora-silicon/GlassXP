/* Offline Mesa native-tool companion. Build the G15C precompiled compute
 * image from the generated kernel in this translation unit. The host tool
 * emits the code container and the helper page for the firmware build. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "agx_bytes.h"
#include "agx_chip.h"
#include "agx_compile.h"
#include "agx3_code_container_core.h"
#include "mesa_lead.h"
#include "libagx_shaders.c"

#include "agx3_compute_program.h"
#include "g9_dispatch.h"

/* Ask Mesa for the complete G15C launch at the driver's fixed virtual
 * addresses. Resolution is the only specialization done at run time. */
static int launch(const struct agx_precompiled_kernel_info *k, size_t data,
                  size_t entry)
{
    const struct agx3_ioto_uniform_range ranges[] = {
        {.start_halfs=12, .size_halfs=12, .address=G9_ARENA_VA + G9_ARGS_OFF},
        {.start_halfs=k->rodata.base_uniform, .size_halfs=k->rodata.size_16,
         .address=G9_USC_VA + data}
    };
    struct agx3_g17p_compute_program_desc desc = {
        .program_va=G9_USC_VA + G9_LOADER_OFF, .shader_va=G9_USC_VA + entry,
        .uniform_ranges=ranges, .uniform_range_count=2,
        .shader_binary_size=k->main_size, .nr_gprs=k->nr_gprs,
        .compiler_d_valid=true, .compiler_d=0,
        .ldshdr_f1=AGX_IOTO_G17P_COMPUTE_LDSHDR_F1_DIRECT_ADD3
    };
    struct agx3_g17p_compute_program program;
    if (!k->agx3_staging_known || k->agx3_staging_halfs ||
        !agx3_cdm_direct_template_sources_compute(false,false,false,&desc.launch_sources) ||
        !agx3_g17p_compute_program_generate(AGX_CHIP_G15C,&desc,&program)) return 0;
    FILE *file = fopen("loader.bin","wb");
    if (!file || fwrite(program.bytes,1,program.length,file)!=program.length ||
        fclose(file)) return 0;
    /* Verify that the direct grid differs only in the width and height. */
    uint8_t cmd[256], fixed[44];
    const unsigned sizes[][2]={{1,1},{7,11},{64,64},{320,240},{1280,800}};
    for (unsigned j=0; j<sizeof(sizes)/sizeof(sizes[0]); ++j) {
        const struct agx3_compute_direct_grid grid = {
            .source=AGX3_CDM_DIRECT_GRID_GLOBAL_THREADS,
            .size={sizes[j][0],sizes[j][1],1}, .local_size={8,8,1}, .dimensions=2
        };
        struct agx3_compute_dispatch_sink sink={.data=cmd,.capacity=sizeof(cmd)};
        if (!agx3_g17p_native_compute_dispatch_append_with_barrier(
                 &program.launch,&grid,5,&sink) || sink.length!=sizeof(fixed) ||
            memcmp(cmd+16,sizes[j],8)) return 0;
        memset(cmd+16,0,8);
        if (!j) memcpy(fixed,cmd,sizeof(fixed));
        else if (memcmp(cmd,fixed,sizeof(fixed))) return 0;
    }
    file=fopen("launch.bin","wb");
    return file && fwrite(fixed,1,sizeof(fixed),file)==sizeof(fixed) && !fclose(file);
}

int main(void)
{
    struct agx_precompiled_kernel_info k;
    const uint8_t *base = (const uint8_t *)g9_triangle_0_g15c;
    if (sizeof(k) > sizeof(g9_triangle_0_g15c)) return 1;
    memcpy(&k, base, sizeof(k));
    const uint8_t *binary = base + sizeof(k);
    const size_t constants = 2u * k.rodata.size_16;
    if (!k.main_size || k.binary_size > sizeof(g9_triangle_0_g15c) - sizeof(k) ||
        k.main_offset > k.binary_size || k.main_size > k.binary_size - k.main_offset ||
        k.rodata.offset > k.binary_size || constants > k.binary_size - k.rodata.offset ||
        k.preamble_size || k.preamble_offset || k.nr_preamble_gprs ||
        k.printf_uniform || k.local_size || k.uses_txf || k.agx3_tps_size ||
        k.workgroup_size[0] != 8 || k.workgroup_size[1] != 8 || k.workgroup_size[2] != 1 ||
        sizeof(struct g9_triangle_args) != 24) return 2;
    const size_t block = agx3_code_block_size(k.binary_size);
    if (!block || block > 1024*1024) return 3;
    const size_t data = AGX3_CONTAINER_LEAD + block;
    const size_t bytes = data + ((constants + 15u) & ~(size_t)15u);
    const size_t entry = AGX3_CONTAINER_LEAD + AGX3_CODE_BLOCK_ENTRY_OFFSET;
    uint8_t *code = calloc(1, bytes);
    if (!code) return 4;
    agx3_build_container_lead(code, AGX_CHIP_G15C, 10);
    if (!agx3_build_code_block(code + AGX3_CONTAINER_LEAD, block, binary + k.main_offset,
                               k.main_size, k.binary_size, NULL, false) ||
        entry > bytes || k.main_size > bytes - entry ||
        memcmp(code + entry, binary + k.main_offset, k.main_size)) return 5;
    memcpy(code + data, binary + k.rodata.offset, constants);
    FILE *out = fopen("triangle.code", "wb");
    if (!out || fwrite(code, 1, bytes, out) != bytes || fclose(out)) return 6;
    free(code);
    /* G15C uses fixed-address per-core helper tables and terminal slots
     * distinct from the shader container. Use Mesa's exact page generator. */
    uint8_t page[0x4000];
    agx3_build_usc_base_page(page, sizeof(page), AGX_CHIP_G15C, 10, 4);
    out = fopen("usc.page", "wb");
    if (!out || fwrite(page, 1, sizeof(page), out) != sizeof(page) || fclose(out)) return 7;
    if (!launch(&k, data, entry)) return 8;
    printf("{\"entry\":%zu,\"main_bytes\":%u,\"rodata_offset\":%zu,"
           "\"rodata_bytes\":%zu,\"uniform_base\":%u,\"gprs\":%u,"
           "\"staging_halfs\":%u,\"staging_known\":%u,"
           "\"tps_bytes\":%u,\"workgroup\":[8,8,1]}\n",
           entry, k.main_size, data, constants, k.rodata.base_uniform,
           k.nr_gprs, k.agx3_staging_halfs, (unsigned)k.agx3_staging_known,
           k.agx3_tps_size);
    return 0;
}
