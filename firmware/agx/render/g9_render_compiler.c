/* SPDX-License-Identifier: MIT */
/*
 * Offline Mesa AGX G15C (T6031 / AGX3B / HAL200) native render + hardware
 * texel-fetch sampler compiler & packer.
 *
 * Compiles real SPIR-V vertex & fragment shaders (with optional GLSL 450
 * `texelFetch(usampler2D, ivec2, 0)` on set=0, binding=0) plus NIR BG Clear
 * and EOT Store shaders through Mesa's actual AGX3B backend (AGX_CHIP_G15C):
 *   - Validates and lowers bounded 2D level-0 `nir_texop_txf` via
 *     `agx_nir_lower_texture_early` + `agx_nir_lower_texture_for_generation(9)`.
 *   - Emits FS Ioto uniform range u0..u7 -> G9R_DATA_VA + G9S_FS_RESOURCE_TABLE_OFF
 *     whenever `fs_part.info.uses_txf` is true (keeping render sampler_heap=0,
 *     sampler_count=0 per G15C stream gate).
 *   - Packs code containers with `agx3_build_container_constant_program`.
 *   - Disassembles every instruction with generated AGX3b.xml AND verifies
 *     every hardware `smp` fetch instruction through Mesa's canonical
 *     `agx3_tex_decode_fetch(AGX_ISA_ENCODING_AGX3B, ...)`.
 */

#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/macros.h"
#include "util/ralloc.h"
#include "util/format/u_format.h"
#include "compiler/glsl_types.h"
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "compiler/spirv/nir_spirv.h"
#include "spirv_info.h"

#include "asahi/compiler/agx_compile.h"
#include "asahi/compiler/agx_nir.h"
#include "asahi/compiler/agx_nir_texture.h"
#include "asahi/compiler/agx3_graphics_program.h"
#include "asahi/compiler/agx3_tex_core.h"
#include "asahi/isa/disasm.h"
#include "asahi/layout/layout.h"
#include "asahi/lib/agx_bg_eot_key.h"
#include "asahi/lib/agx_bytes.h"
#include "asahi/lib/agx_chip.h"
#include "asahi/lib/agx_ioto_state_core.h"
#include "agx_pack.h"
#include "asahi/lib/agx_tilebuffer.h"
#include "asahi/lib/agx_uvs.h"
#include "asahi/lib/agx_vdm_state_update_core.h"
#include "asahi/lib/agx3_code_container_core.h"

#include "mesa_lead.h"
#include "g9_render.h"
#include "g9_sampler.h"

#define G15C_CORES_PER_CLUSTER 10u
#define G15C_NUM_CLUSTERS      4u

struct smp_fetch_audit {
    unsigned count;
    unsigned bad_count;
    size_t first_offset;
    uint8_t first_len;
    struct agx3_tex_fetch_desc first_desc;
};

static uint32_t *read_spirv(const char *path, size_t *word_count_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "compiler: failed to open SPIR-V %s\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0 || (sz & 3) != 0) {
        fclose(f);
        fprintf(stderr, "compiler: invalid SPIR-V size %ld in %s\n", sz, path);
        return NULL;
    }
    rewind(f);
    uint32_t *words = (uint32_t *)malloc((size_t)sz);
    if (!words) {
        fclose(f);
        return NULL;
    }
    if (fread(words, 1, (size_t)sz, f) != (size_t)sz) {
        free(words);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *word_count_out = (size_t)sz / 4u;
    return words;
}

static bool write_binary_file(const char *dir, const char *name,
                              const void *data, size_t size)
{
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return false;
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "compiler: failed to open %s for writing\n", path);
        return false;
    }
    if (size > 0 && fwrite(data, 1, size, f) != size) {
        fclose(f);
        return false;
    }
    return fclose(f) == 0;
}

static bool fetch_desc_matches_g9_contract(const struct agx3_tex_fetch_desc *d)
{
    const bool tex_imm0 =
        (d->texture_kind == 0 || d->texture_kind == AGX3_TEX_OPERAND_IMMEDIATE) &&
        d->texture == 0;
    const bool smp_imm0 =
        (d->sampler_kind == 0 || d->sampler_kind == AGX3_TEX_OPERAND_IMMEDIATE) &&
        d->sampler_value == 0;
    return d->heap_uniform_base == G9S_FS_IOTO_START_HALFS &&
           tex_imm0 && smp_imm0 &&
           d->width == AGX3_TEX_W32 &&
           d->mask != 0 &&
           d->lod_x64 == 0 && !d->register_lod &&
           !d->array && !d->staged_array && !d->multisample &&
           !d->staged_sample && !d->three_d && !d->sparse;
}

static bool disassemble_agx3b(const char *dir, const char *name,
                              const uint8_t *code, size_t size,
                              unsigned *instr_count_out,
                              struct smp_fetch_audit *audit_out)
{
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return false;
    FILE *f = fopen(path, "w");
    if (!f)
        return false;

    if (audit_out)
        memset(audit_out, 0, sizeof(*audit_out));

    size_t offset = 0;
    unsigned count = 0;
    bool hit_stop = false;
    while (offset < size) {
        uint8_t buf[64] = {0};
        size_t avail = size - offset;
        if (avail > sizeof(buf))
            avail = sizeof(buf);
        memcpy(buf, code + offset, avail);
        fprintf(f, "%04zx: ", offset);
        signed dec = agx3b_disassemble_instr(
            (BITSET_WORD *)buf, f, (unsigned)offset, avail, false);
        size_t len = dec < 0 ? (size_t)-dec : (size_t)dec;
        if (dec == 0 || len == 0 || len > avail) {
            fclose(f);
            fprintf(stderr, "compiler: AGX3B disasm failed at +%#zx in %s\n",
                    offset, name);
            return false;
        }
        if (audit_out && len <= AGX3_TEX_MAX_LENGTH) {
            struct agx3_tex_fetch_desc fd;
            memset(&fd, 0, sizeof(fd));
            if (agx3_tex_decode_fetch(AGX_ISA_ENCODING_AGX3B, buf,
                                      (uint32_t)len, &fd)) {
                if (audit_out->count == 0) {
                    audit_out->first_offset = offset;
                    audit_out->first_len = (uint8_t)len;
                    audit_out->first_desc = fd;
                }
                audit_out->count++;
                if (!fetch_desc_matches_g9_contract(&fd))
                    audit_out->bad_count++;
            }
        }
        count++;
        if (len == 4 && agx_load_le32(buf) == UINT32_C(0x0000000e)) {
            hit_stop = true;
            offset += len;
            break;
        }
        offset += len;
    }
    fclose(f);
    if (!hit_stop) {
        fprintf(stderr, "compiler: AGX3B shader %s never reached 0x0000000e stop\n", name);
        return false;
    }
    for (size_t i = offset; i < size; ++i) {
        if (code[i] != 0) {
            fprintf(stderr, "compiler: nonzero byte %02x after stop in %s+%#zx\n",
                    code[i], name, i);
            return false;
        }
    }
    *instr_count_out = count;
    return true;
}

/* Lower load_push_constant -> nir_load_preamble starting at uniform half 0. */
static bool lower_push_constant_to_preamble(nir_builder *b,
                                            nir_intrinsic_instr *intr,
                                            void *data)
{
    (void)data;
    if (intr->intrinsic != nir_intrinsic_load_push_constant)
        return false;
    if (!nir_src_is_const(intr->src[0])) {
        fprintf(stderr, "compiler: non-constant push constant offset unsupported\n");
        abort();
    }
    unsigned byte_off = nir_intrinsic_base(intr) + nir_src_as_uint(intr->src[0]);
    if ((byte_off & 1u) != 0u) {
        fprintf(stderr, "compiler: unaligned push constant offset %u\n", byte_off);
        abort();
    }
    b->cursor = nir_before_instr(&intr->instr);
    nir_def *val = nir_load_preamble(b, intr->def.num_components,
                                     intr->def.bit_size, byte_off / 2u);
    nir_def_replace(&intr->def, val);
    return true;
}

struct g9_txf_lower_state {
    unsigned txf_count;
    bool failed;
    char reason[256];
};

static void record_txf_fail(struct g9_txf_lower_state *st, const char *msg)
{
    if (!st->failed) {
        st->failed = true;
        snprintf(st->reason, sizeof(st->reason), "%s", msg);
    }
}

/* Fail-closed lowering of Vulkan combined-sampler 2D level-0 texelFetch
 * (set=0, binding=0) to direct G15C Gen9 immediate slot-0 texture/sampler
 * indices with explicit in-shader bounds clamping (AGX_TEXTURE_FLAG_NO_CLAMP). */
static bool lower_g9_sampler_txf_instr(nir_builder *b, nir_tex_instr *tex,
                                       void *data)
{
    struct g9_txf_lower_state *st = (struct g9_txf_lower_state *)data;
    (void)b;

    if (tex->op != nir_texop_txf) {
        record_txf_fail(st, "only nir_texop_txf is permitted in G9 sampler shader");
        return false;
    }
    if (tex->sampler_dim != GLSL_SAMPLER_DIM_2D ||
        tex->is_array || tex->is_shadow || tex->is_sparse) {
        record_txf_fail(st, "only non-array non-shadow non-sparse 2D txf is permitted");
        return false;
    }

    bool saw_tex_deref = false;
    bool saw_coord = false;
    for (unsigned i = 0; i < tex->num_srcs; ++i) {
        switch (tex->src[i].src_type) {
        case nir_tex_src_coord:
            saw_coord = true;
            break;
        case nir_tex_src_lod:
            if (!nir_src_is_const(tex->src[i].src) ||
                nir_src_as_uint(tex->src[i].src) != 0u) {
                record_txf_fail(st, "txf LOD must be constant 0");
                return false;
            }
            break;
        case nir_tex_src_texture_deref:
        case nir_tex_src_sampler_deref: {
            nir_deref_instr *deref = nir_src_as_deref(tex->src[i].src);
            nir_variable *var = deref ? nir_deref_instr_get_variable(deref) : NULL;
            if (!var || var->data.descriptor_set != 0 || var->data.binding != 0) {
                record_txf_fail(st, "txf sampler must be layout(set=0, binding=0)");
                return false;
            }
            if (tex->src[i].src_type == nir_tex_src_texture_deref)
                saw_tex_deref = true;
            break;
        }
        default:
            record_txf_fail(st, "unsupported nir_tex_src on txf instruction");
            return false;
        }
    }
    if (!saw_coord || !saw_tex_deref) {
        record_txf_fail(st, "txf missing coord or texture deref");
        return false;
    }

    int tex_idx = nir_tex_instr_src_index(tex, nir_tex_src_texture_deref);
    if (tex_idx >= 0)
        nir_tex_instr_remove_src(tex, (unsigned)tex_idx);
    int smp_idx = nir_tex_instr_src_index(tex, nir_tex_src_sampler_deref);
    if (smp_idx >= 0)
        nir_tex_instr_remove_src(tex, (unsigned)smp_idx);

    tex->texture_index = 0;
    tex->sampler_index = 0;
    tex->backend_flags |= AGX_TEXTURE_FLAG_NO_CLAMP;
    st->txf_count++;
    return true;
}

static bool lower_g9_sampler_txf(nir_shader *nir, unsigned *txf_count_out)
{
    struct g9_txf_lower_state st;
    memset(&st, 0, sizeof(st));
    nir_shader_tex_pass(nir, lower_g9_sampler_txf_instr,
                        nir_metadata_control_flow, &st);
    if (st.failed) {
        fprintf(stderr, "compiler: txf lowering rejected shader: %s\n", st.reason);
        return false;
    }
    if (st.txf_count > 0) {
        NIR_PASS(_, nir, nir_opt_dce);
        NIR_PASS(_, nir, nir_remove_dead_variables, nir_var_uniform, NULL);
        NIR_PASS(_, nir, agx_nir_lower_texture_early, false);
        NIR_PASS(_, nir, agx_nir_lower_texture_for_generation,
                 AGX_DESCRIPTOR_GENERATION_9);
    }
    *txf_count_out = st.txf_count;
    return true;
}

static struct agx_device_key make_g15c_dev_key(void)
{
    return (struct agx_device_key){
        .chip = AGX_CHIP_G15C,
        .encoding = AGX_ISA_ENCODING_AGX3B,
        .needs_g13x_coherency = U_TRISTATE_NO,
        .soft_fault = false,
        .shader_quad_control = false,
        .emit_agx3d = false,
    };
}

static unsigned type_size_vec4(const struct glsl_type *type, bool bindless)
{
    (void)bindless;
    return glsl_count_attribute_slots(type, false);
}

static nir_shader *spirv_file_to_nir(const char *path, mesa_shader_stage stage)
{
    size_t word_count = 0;
    uint32_t *words = read_spirv(path, &word_count);
    if (!words)
        return NULL;

    const struct spirv_capabilities spirv_caps = {
        .Shader = true,
        .PhysicalStorageBufferAddresses = true,
        .Int64 = true,
    };
    const struct spirv_to_nir_options spirv_opts = {
        .environment = NIR_SPIRV_VULKAN,
        .capabilities = &spirv_caps,
        .ssbo_addr_format = nir_address_format_64bit_global,
        .phys_ssbo_addr_format = nir_address_format_64bit_global,
        .ubo_addr_format = nir_address_format_64bit_global,
        .push_const_addr_format = nir_address_format_32bit_offset,
        .shared_addr_format = nir_address_format_32bit_offset,
        .min_ssbo_alignment = 16,
        .min_ubo_alignment = 16,
    };

    nir_shader *nir = spirv_to_nir(words, word_count, NULL, stage, "main",
                                   &spirv_opts, &agx_nir_options);
    free(words);
    if (!nir) {
        fprintf(stderr, "compiler: spirv_to_nir failed for %s\n", path);
        return NULL;
    }

    NIR_PASS(_, nir, nir_lower_variable_initializers, nir_var_function_temp);
    NIR_PASS(_, nir, nir_lower_returns);
    NIR_PASS(_, nir, nir_inline_functions);
    nir_remove_non_entrypoints(nir);
    NIR_PASS(_, nir, nir_opt_deref);
    NIR_PASS(_, nir, nir_lower_global_vars_to_local);
    NIR_PASS(_, nir, nir_split_var_copies);
    NIR_PASS(_, nir, nir_split_struct_vars, nir_var_function_temp);

    bool progress;
    do {
        progress = false;
        NIR_PASS(progress, nir, nir_lower_vars_to_ssa);
        NIR_PASS(progress, nir, nir_opt_copy_prop);
        NIR_PASS(progress, nir, nir_opt_dce);
        NIR_PASS(progress, nir, nir_opt_constant_folding);
    } while (progress);

    NIR_PASS(_, nir, nir_lower_system_values);
    NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries,
             nir_shader_get_entrypoint(nir), nir_var_shader_out);
    NIR_PASS(_, nir, nir_lower_global_vars_to_local);
    NIR_PASS(_, nir, nir_split_var_copies);
    NIR_PASS(_, nir, nir_lower_vars_to_ssa);
    NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_push_const,
             nir_address_format_32bit_offset);
    NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_global,
             nir_address_format_64bit_global);
    do {
        progress = false;
        NIR_PASS(progress, nir, nir_opt_copy_prop);
        NIR_PASS(progress, nir, nir_opt_constant_folding);
        NIR_PASS(progress, nir, nir_opt_dce);
    } while (progress);
    NIR_PASS(_, nir, nir_lower_io,
             nir_var_shader_in | nir_var_shader_out,
             type_size_vec4,
             nir_lower_io_lower_64bit_to_32 |
             nir_lower_io_use_interpolated_input_intrinsics);
    NIR_PASS(_, nir, nir_shader_intrinsics_pass,
             lower_push_constant_to_preamble,
             nir_metadata_control_flow, NULL);
    nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
    return nir;
}

static bool pack_g15c_code_container(uint8_t *dst, size_t dst_cap,
                                     const struct agx_shader_part *part,
                                     bool fragment,
                                     size_t *container_bytes_out,
                                     size_t *entry_offset_out)
{
    const size_t lead_size = AGX3_CONTAINER_LEAD; /* 0x340 */
    const size_t main_span = MAX2(part->info.main_size, part->info.binary_size);
    const size_t block_size = agx3_code_block_size(main_span);
    uint8_t cprog[AGX3_CONTAINER_CONSTANT_PROGRAM_SIZE];

    if (!part->binary || !block_size || part->info.has_preamble ||
        part->info.main_offset != 0 ||
        part->info.main_size > part->info.binary_size ||
        lead_size + block_size > dst_cap) {
        fprintf(stderr,
                "compiler: invalid code container geometry: bin=%u main=%u@%u block=%zu cap=%zu\n",
                part->info.binary_size, part->info.main_size,
                part->info.main_offset, block_size, dst_cap);
        return false;
    }

    agx3_build_container_constant_program(
        cprog, fragment, fragment && part->info.g17p_sampled_fragment);

    memset(dst, 0, lead_size + block_size);
    agx3_build_container_lead(dst, AGX_CHIP_G15C, G15C_CORES_PER_CLUSTER);
    if (!agx3_build_code_block(dst + lead_size, block_size,
                               (const uint8_t *)part->binary + part->info.main_offset,
                               part->info.main_size, main_span,
                               part->info.uses_txf ? cprog : NULL, fragment)) {
        fprintf(stderr, "compiler: agx3_build_code_block failed\n");
        return false;
    }

    *container_bytes_out = lead_size + block_size;
    *entry_offset_out = lead_size + AGX3_CODE_BLOCK_ENTRY_OFFSET;
    return true;
}

static void write_c_array(FILE *f, const char *name, const uint8_t *data, size_t len)
{
    fprintf(f, "static const uint8_t %s[%zu] = {\n", name, len ? len : 1u);
    if (len == 0) {
        fprintf(f, "    0x00u\n");
    } else {
        for (size_t i = 0; i < len; ++i) {
            if ((i & 15u) == 0u)
                fprintf(f, "   ");
            fprintf(f, " 0x%02xu%s", data[i], (i + 1u < len) ? "," : "");
            if ((i & 15u) == 15u || i + 1u == len)
                fprintf(f, "\n");
        }
    }
    fprintf(f, "};\n\n");
}

static bool write_bundle_header(const char *dir,
                                const struct g9_render_program_meta *meta,
                                unsigned fs_uses_txf,
                                const uint8_t *usc_helper,
                                const uint8_t *usc_code,
                                const uint8_t *vit,
                                const uint8_t *rodata)
{
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/g9_render_bundle.h", dir);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return false;
    FILE *f = fopen(path, "w");
    if (!f)
        return false;

    fprintf(f, "/* Generated by g9_render_compiler (Mesa AGX AGX_CHIP_G15C). Do not commit. */\n");
    fprintf(f, "#ifndef G9_RENDER_BUNDLE_H\n#define G9_RENDER_BUNDLE_H\n\n");
    fprintf(f, "#include \"g9_render.h\"\n\n");
    if (fs_uses_txf) fprintf(f, "#define G9_BUNDLE_FS_USES_TXF 1\n");

    write_c_array(f, "g9_render_usc_helper_page_data", usc_helper, G9R_USC_HELPER_SIZE);
    write_c_array(f, "g9_render_usc_code_image_data", usc_code, G9R_USC_CODE_SIZE);
    write_c_array(f, "g9_render_vit_data", vit, meta->vit_bytes);
    write_c_array(f, "g9_render_rodata_data", rodata, meta->rodata_bytes);

    fprintf(f, "static const struct g9_render_program_bundle g9_render_compiled_bundle = {\n");
    fprintf(f, "    .meta = {\n");
    fprintf(f, "        .magic = UINT32_C(0x%08x),\n", meta->magic);
    fprintf(f, "        .version = %uu,\n", meta->version);
    fprintf(f, "        .uvs_size = %uu,\n", meta->uvs_size);
    fprintf(f, "        .uvs_user_size = %uu,\n", meta->uvs_user_size);
    fprintf(f, "        .vs_osel = UINT32_C(0x%08x),\n", meta->vs_osel);
    fprintf(f, "        .counts_32 = UINT32_C(0x%08x),\n", meta->counts_32);
    fprintf(f, "        .counts_16 = UINT32_C(0x%08x),\n", meta->counts_16);
    fprintf(f, "        .fs_cf_bindings = %uu,\n", meta->fs_cf_bindings);
    fprintf(f, "        .fs_reads_z = %uu,\n", meta->fs_reads_z);
    fprintf(f, "        .fs_fragment_control = UINT32_C(0x%08x),\n", meta->fs_fragment_control);
    fprintf(f, "        .fs_early_tests = %uu,\n", meta->fs_early_tests);
    fprintf(f, "        .fs_depth_layout = %uu,\n", meta->fs_depth_layout);
    fprintf(f, "        .fs_disable_tri_merging = %uu,\n", meta->fs_disable_tri_merging);
    fprintf(f, "        .vit_bytes = %uu,\n", meta->vit_bytes);
    fprintf(f, "        .rodata_bytes = %uu,\n", meta->rodata_bytes);
    fprintf(f, "        .vs_ioto_bytes = %uu,\n", meta->vs_ioto_bytes);
    fprintf(f, "        .fs_ioto_bytes = %uu,\n", meta->fs_ioto_bytes);
    fprintf(f, "        .bg_ioto_bytes = %uu,\n", meta->bg_ioto_bytes);
    fprintf(f, "        .eot_ioto_bytes = %uu,\n", meta->eot_ioto_bytes);
    fprintf(f, "        .tile_sample_size_B = %uu,\n", meta->tile_sample_size_B);
    fprintf(f, "        .tile_width_px = %uu,\n", meta->tile_width_px);
    fprintf(f, "        .tile_height_px = %uu,\n", meta->tile_height_px);
    fprintf(f, "        .samples = %uu,\n", meta->samples);
    fprintf(f, "        .bg_rsrc_spec = UINT64_C(0x%016" PRIx64 "),\n", meta->bg_rsrc_spec);
    fprintf(f, "        .eot_rsrc_spec = UINT64_C(0x%016" PRIx64 "),\n", meta->eot_rsrc_spec);
    fprintf(f, "        .vdm_state_words = {\n");
    for (unsigned i = 0; i < 7u; ++i) {
        fprintf(f, "            UINT32_C(0x%08x)%s\n",
                meta->vdm_state_words[i], (i < 6u) ? "," : "");
    }
    fprintf(f, "        },\n");
    fprintf(f, "    },\n");
    fprintf(f, "    .usc_helper_page = g9_render_usc_helper_page_data,\n");
    fprintf(f, "    .usc_code_image = g9_render_usc_code_image_data,\n");
    fprintf(f, "    .vit = g9_render_vit_data,\n");
    fprintf(f, "    .rodata = %s,\n",
            meta->rodata_bytes ? "g9_render_rodata_data" : "NULL");
    fprintf(f, "};\n\n#endif /* G9_RENDER_BUNDLE_H */\n");
    return fclose(f) == 0;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s <vs.spv> <fs.spv> <out_dir>\n", argv[0]);
        return 1;
    }
    const char *vs_spv_path = argv[1];
    const char *fs_spv_path = argv[2];
    const char *out_dir = argv[3];

    glsl_type_singleton_init_or_ref();

    /* 1. Canonical G15C single-RT RGBA8_UNORM 1x 32x32 tilebuffer layout. */
    const enum pipe_format rt0_fmt = PIPE_FORMAT_R8G8B8A8_UNORM;
    struct agx_tilebuffer_layout tib =
        agx_build_tilebuffer_layout_for_imageblock(&rt0_fmt, 1, 1, false,
                                                   64, 32768, 0);
    if (tib.spilled[0] || tib.sample_size_B != 8 || tib.nr_samples != 1 ||
        tib.tile_size != 32 * 32 || agx_tilebuffer_offset_B(&tib, 0) != 0) {
        fprintf(stderr, "compiler: unexpected tilebuffer layout: sample=%u tile=%u\n",
                tib.sample_size_B, tib.tile_size);
        return 2;
    }

    const struct agx_ioto_g17p_imageblock imageblock = {
        .sample_size_B = tib.sample_size_B,
        .nr_samples = tib.nr_samples,
        .tile_size_px = tib.tile_size,
    };

    /* 2. Compile hardware Vertex Shader (SPIR-V -> NIR -> UVS -> AGX3B). */
    nir_shader *vs_nir = spirv_file_to_nir(vs_spv_path, MESA_SHADER_VERTEX);
    if (!vs_nir)
        return 3;

    agx_preprocess_nir_native(vs_nir, AGX_CHIP_G15C);
    NIR_PASS(_, vs_nir, nir_lower_io_to_scalar, nir_var_shader_out, NULL, NULL);

    struct agx_unlinked_uvs_layout uvs = {0};
    NIR_PASS(_, vs_nir, agx_nir_lower_uvs, &uvs, false, false, -1);

    struct agx_shader_key vs_key = {
        .dev = make_g15c_dev_key(),
        .reserved_preamble = 4,
        .no_preamble = true,
        .has_scratch = false,
        .promote_constants = false,
    };
    struct agx_shader_part vs_part = {0};
    if (!agx_compile_shader_nir(vs_nir, &vs_key, &vs_part)) {
        fprintf(stderr, "compiler: VS agx_compile_shader_nir failed\n");
        return 4;
    }
    ralloc_free(vs_nir);

    if (vs_part.info.has_preamble || vs_part.info.scratch_size ||
        vs_part.info.agx3_spectpr_scratch_size || vs_part.info.local_size ||
        vs_part.info.uses_sampler_heap || vs_part.info.uses_txf ||
        !vs_part.info.agx3_staging_known ||
        vs_part.info.rodata.size_16 * 2u > G9R_RODATA_MAX_BYTES) {
        fprintf(stderr,
                "compiler: VS unsupported resource shape: preamble=%u scratch=%u spectpr=%u rodata=%u\n",
                vs_part.info.has_preamble, vs_part.info.scratch_size,
                vs_part.info.agx3_spectpr_scratch_size,
                vs_part.info.rodata.size_16 * 2u);
        return 5;
    }

    /* 3. Compile hardware Fragment Shader (SPIR-V -> NIR -> txf -> tilebuffer -> AGX3B). */
    nir_shader *fs_nir = spirv_file_to_nir(fs_spv_path, MESA_SHADER_FRAGMENT);
    if (!fs_nir)
        return 6;

    unsigned nir_txf_count = 0;
    if (!lower_g9_sampler_txf(fs_nir, &nir_txf_count)) {
        ralloc_free(fs_nir);
        return 6;
    }

    agx_preprocess_nir_native(fs_nir, AGX_CHIP_G15C);
    NIR_PASS(_, fs_nir, agx_nir_lower_interpolation, false);

    unsigned bindless_base = 0;
    uint8_t colormasks[8] = {0xf, 0, 0, 0, 0, 0, 0, 0};
    bool translucent = false;
    NIR_PASS(_, fs_nir, agx_nir_lower_tilebuffer_with_conversions, &tib,
             colormasks, &bindless_base, NULL, &translucent, false,
             false, false, true, false);
    NIR_PASS(_, fs_nir, agx_nir_lower_g17p_tile_samples, tib.nr_samples);

    struct agx_shader_key fs_key = {
        .dev = make_g15c_dev_key(),
        .reserved_preamble = nir_txf_count ? G9S_FS_IOTO_SIZE_HALFS : 0u,
        .no_preamble = true,
        .has_scratch = false,
        .promote_constants = false,
        .fs = {
            .nr_samples = 1,
        },
    };
    struct agx_shader_part fs_part = {0};
    if (!agx_compile_shader_nir(fs_nir, &fs_key, &fs_part)) {
        fprintf(stderr, "compiler: FS agx_compile_shader_nir failed\n");
        return 7;
    }
    ralloc_free(fs_nir);

    if (fs_part.info.has_preamble || fs_part.info.scratch_size ||
        fs_part.info.agx3_spectpr_scratch_size || fs_part.info.local_size ||
        fs_part.info.uses_sampler_heap ||
        (nir_txf_count > 0 && !fs_part.info.uses_txf) ||
        (nir_txf_count == 0 && fs_part.info.uses_txf) ||
        fs_part.info.rodata.size_16 != 0 || !fs_part.info.agx3_staging_known ||
        fs_part.info.reads_tib || fs_part.info.writes_sample_mask ||
        fs_part.info.tag_write_disable) {
        fprintf(stderr,
                "compiler: FS unsupported resource shape: preamble=%u scratch=%u spectpr=%u "
                "heap=%u txf=%u(nir=%u) rodata=%u staging=%u tib=%u mask=%u twd=%u\n",
                fs_part.info.has_preamble, fs_part.info.scratch_size,
                fs_part.info.agx3_spectpr_scratch_size,
                fs_part.info.uses_sampler_heap, fs_part.info.uses_txf, nir_txf_count,
                fs_part.info.rodata.size_16, fs_part.info.agx3_staging_known,
                fs_part.info.reads_tib, fs_part.info.writes_sample_mask,
                fs_part.info.tag_write_disable);
        return 8;
    }

    /* 4. Link VS/FS varyings -> real linked VIT + counts_32/counts_16 + VDM template. */
    struct agx_varyings_vs linked_vs = {0};
    agx_assign_uvs(&linked_vs, &uvs, 0, 0);

    uint8_t vit[G9R_VIT_MAX_BYTES] = {0};
    unsigned vit_bytes = 0;
    bool gen_prim_id = false;
    if (fs_part.info.varyings.fs.nr_bindings > 0) {
        vit_bytes = AGX_CF_BINDING_HEADER_LENGTH +
                    fs_part.info.varyings.fs.nr_bindings * AGX_CF_BINDING_LENGTH;
        if (vit_bytes > sizeof(vit)) {
            fprintf(stderr, "compiler: VIT size %u exceeds %zu\n", vit_bytes, sizeof(vit));
            return 9;
        }
        agx_link_varyings_vs_fs(vit, &linked_vs, uvs.user_size,
                                &fs_part.info.varyings.fs,
                                0 /* provoking vertex 0 */, 0, &gen_prim_id);
        if (gen_prim_id) {
            fprintf(stderr, "compiler: unexpected generate_primitive_id\n");
            return 10;
        }
    }

    const struct agx_g17p_vertex_compile_info vs_ci = {
        .hardware_vertex = true,
        .has_preamble = false,
        .constant_program_allowed = false,
        .preamble_staging_known = false,
        .preamble_staging_halfs = 0,
        .nr_preamble_gprs = 0,
        .preamble_scratch_size = 0,
        .uvs_written = uvs.written,
        .position_off = uvs.group_offs[UVS_POSITION],
        .varyings_off = uvs.group_offs[UVS_VARYINGS],
        .psiz_off = uvs.group_offs[UVS_PSIZ],
        .layer_viewport_off = uvs.group_offs[UVS_LAYER_VIEWPORT],
        .clip_off = uvs.group_offs[UVS_CLIP_DIST],
        .uvs_size = uvs.size,
        .user_size = uvs.user_size,
    };
    struct agx_vdm_state_update_program_info vdm_prog = {0};
    if (!agx_g17p_vertex_program_info(AGX_CHIP_G15C, &vs_ci, &vdm_prog)) {
        fprintf(stderr, "compiler: agx_g17p_vertex_program_info rejected VS UVS layout\n");
        return 11;
    }

    /* 5. Build & compile real BG Clear shader (matching Mesa agx_bg_eot.c). */
    nir_builder bg_b = nir_builder_init_simple_shader(
        MESA_SHADER_FRAGMENT, &agx_nir_options, "g9_bg_clear");
    bg_b.shader->info.fs.untyped_color_outputs = true;
    nir_def *clear_color = nir_load_preamble(&bg_b, 4, 32, 4);
    nir_store_output(&bg_b, clear_color, nir_imm_int(&bg_b, 0),
                     .write_mask = 0xf,
                     .src_type = nir_type_uint32,
                     .io_semantics.location = FRAG_RESULT_DATA0,
                     .io_semantics.num_slots = 1);
    bg_b.shader->info.outputs_written |= BITFIELD64_BIT(FRAG_RESULT_DATA0);

    agx_preprocess_nir(bg_b.shader);
    unsigned bg_bindless = 0;
    NIR_PASS(_, bg_b.shader, agx_nir_lower_tilebuffer_with_conversions, &tib,
             NULL, &bg_bindless, NULL, NULL, false, false, false, true, false);
    NIR_PASS(_, bg_b.shader, agx_nir_lower_g17p_tile_samples, tib.nr_samples);

    struct agx_shader_key bg_key = {
        .dev = make_g15c_dev_key(),
        .reserved_preamble = AGX3_G17P_RT0_CLEAR_PUSH_HALFS,
        .no_preamble = true,
        .has_scratch = false,
        .fs = {
            .ignore_tib_dependencies = true,
            .background = true,
            .nr_samples = 1,
        },
    };
    struct agx_shader_part bg_part = {0};
    if (!agx_compile_shader_nir(bg_b.shader, &bg_key, &bg_part)) {
        fprintf(stderr, "compiler: BG Clear agx_compile_shader_nir failed\n");
        return 12;
    }
    ralloc_free(bg_b.shader);

    if (!agx3_g17p_rt0_bg_shader_resources_match(AGX3_G17P_RT0_BG_CLEAR,
                                                 bg_part.info.push_count,
                                                 bg_part.info.uses_txf)) {
        fprintf(stderr, "compiler: BG Clear shader push_count=%u txf=%u mismatch\n",
                bg_part.info.push_count, bg_part.info.uses_txf);
        return 13;
    }

    /* 6. Build & compile real EOT Store shader (matching Mesa agx_bg_eot.c). */
    nir_builder eot_b = nir_builder_init_simple_shader(
        MESA_SHADER_COMPUTE, &agx_nir_options, "g9_eot_store");
    nir_def *eot_xy = nir_trim_vector(
        &eot_b, nir_load_global_invocation_id(&eot_b, 32), 2);
    nir_image_store_block_agx(
        &eot_b, nir_imm_intN_t(&eot_b, 0, 16), nir_imm_int(&eot_b, 0), eot_xy,
        .format = agx_tilebuffer_physical_format(&tib, 0),
        .image_dim = GLSL_SAMPLER_DIM_2D,
        .image_array = false,
        .explicit_coord = true);

    agx_preprocess_nir(eot_b.shader);
    struct agx_shader_key eot_key = {
        .dev = make_g15c_dev_key(),
        .no_preamble = true,
        .has_scratch = false,
    };
    agx_g17p_configure_rt0_eot_key(rt0_fmt, &eot_key);
    struct agx_shader_part eot_part = {0};
    if (!agx_compile_shader_nir(eot_b.shader, &eot_key, &eot_part)) {
        fprintf(stderr, "compiler: EOT Store agx_compile_shader_nir failed\n");
        return 14;
    }
    ralloc_free(eot_b.shader);

    if (eot_part.info.binary_size != 68 || eot_part.info.nr_gprs != 8 ||
        !eot_part.info.agx3_staging_known || eot_part.info.agx3_staging_halfs != 8) {
        fprintf(stderr, "compiler: unexpected EOT Store geometry: size=%u gprs=%u staging=%u\n",
                eot_part.info.binary_size, eot_part.info.nr_gprs,
                eot_part.info.agx3_staging_halfs);
        return 15;
    }

    /* 7. Build G15C USC helper base page (16 KiB) + 64 KiB USC code/Ioto image. */
    uint8_t usc_helper[G9R_USC_HELPER_SIZE];
    agx3_build_usc_base_page(usc_helper, sizeof(usc_helper),
                             AGX_CHIP_G15C, G15C_CORES_PER_CLUSTER,
                             G15C_NUM_CLUSTERS);

    uint8_t *usc_code = (uint8_t *)calloc(1u, G9R_USC_CODE_SIZE);
    if (!usc_code)
        return 16;

    size_t vs_cbytes = 0, vs_entry = 0;
    size_t fs_cbytes = 0, fs_entry = 0;
    size_t bg_cbytes = 0, bg_entry = 0;
    size_t eot_cbytes = 0, eot_entry = 0;

    if (!pack_g15c_code_container(usc_code + G9R_USC_VS_CODE_OFF, G9R_USC_VS_CODE_CAP,
                                  &vs_part, false, &vs_cbytes, &vs_entry) ||
        !pack_g15c_code_container(usc_code + G9R_USC_FS_CODE_OFF, G9R_USC_FS_CODE_CAP,
                                  &fs_part, true, &fs_cbytes, &fs_entry) ||
        !pack_g15c_code_container(usc_code + G9R_USC_BG_CODE_OFF, G9R_USC_BG_CODE_CAP,
                                  &bg_part, true, &bg_cbytes, &bg_entry) ||
        !pack_g15c_code_container(usc_code + G9R_USC_EOT_CODE_OFF, G9R_USC_EOT_CODE_CAP,
                                  &eot_part, true, &eot_cbytes, &eot_entry))
        return 17;

    /* Copy optional VS promoted rodata (0 bytes for current shader). */
    uint8_t rodata[G9R_RODATA_MAX_BYTES] = {0};
    uint32_t rodata_bytes = (uint32_t)vs_part.info.rodata.size_16 * 2u;
    if (rodata_bytes > 0) {
        memcpy(rodata, (const uint8_t *)vs_part.binary + vs_part.info.rodata.offset,
               rodata_bytes);
    }

    /* 8. Generate all 4 G15C Ioto stage programs at fixed G9R_USC_CODE_VA offsets. */
    struct agx3_ioto_uniform_range vs_ranges[2];
    size_t vs_range_count = 0;
    vs_ranges[vs_range_count++] = (struct agx3_ioto_uniform_range){
        .start_halfs = 0,
        .size_halfs = 4, /* 64-bit vertex buffer VA at G9R_DATA_VA + G9R_VS_UNIFORM_OFF */
        .address = G9R_DATA_VA + G9R_VS_UNIFORM_OFF,
    };
    if (rodata_bytes > 0) {
        vs_ranges[vs_range_count++] = (struct agx3_ioto_uniform_range){
            .start_halfs = vs_part.info.rodata.base_uniform,
            .size_halfs = vs_part.info.rodata.size_16,
            .address = G9R_DATA_VA + G9R_RODATA_OFF,
        };
    }

    const struct agx3_g17p_graphics_program_desc vs_prog_desc = {
        .program_va = G9R_USC_CODE_VA + G9R_USC_VS_IOTO_OFF,
        .shader_va = G9R_USC_CODE_VA + G9R_USC_VS_CODE_OFF + vs_entry,
        .uniform_ranges = vs_ranges,
        .uniform_range_count = vs_range_count,
        .shader_binary_size = vs_part.info.main_size,
        .scratch_size = 0,
        .nr_gprs = vs_part.info.nr_gprs,
        .compiler_d_valid = true,
        .compiler_d = (uint32_t)vs_part.info.agx3_staging_halfs * 2u,
        .fragment = false,
    };
    struct agx3_g17p_graphics_program vs_ioto = {0};
    if (!agx3_g17p_graphics_program_generate(AGX_CHIP_G15C, &vs_prog_desc, &vs_ioto) ||
        vs_ioto.length > G9R_USC_IOTO_SLOT_CAP) {
        fprintf(stderr, "compiler: VS Ioto program generation failed\n");
        return 18;
    }
    memcpy(usc_code + G9R_USC_VS_IOTO_OFF, vs_ioto.bytes, vs_ioto.length);

    struct agx3_ioto_uniform_range fs_ranges[1];
    size_t fs_range_count = 0;
    if (fs_part.info.uses_txf) {
        fs_ranges[fs_range_count++] = (struct agx3_ioto_uniform_range){
            .start_halfs = G9S_FS_IOTO_START_HALFS,
            .size_halfs = G9S_FS_IOTO_SIZE_HALFS,
            .address = G9R_DATA_VA + G9S_FS_RESOURCE_TABLE_OFF,
        };
    }

    const uint8_t fs_colour_classes =
        fs_part.info.agx3_colour_link.colour_classes
            ? fs_part.info.agx3_colour_link.colour_classes
            : 1u;
    const struct agx3_g17p_graphics_program_desc fs_prog_desc = {
        .program_va = G9R_USC_CODE_VA + G9R_USC_FS_IOTO_OFF,
        .shader_va = G9R_USC_CODE_VA + G9R_USC_FS_CODE_OFF + fs_entry,
        .uniform_ranges = fs_range_count ? fs_ranges : NULL,
        .uniform_range_count = fs_range_count,
        .shader_binary_size = fs_part.info.main_size,
        .scratch_size = 0,
        .nr_gprs = fs_part.info.nr_gprs,
        .compiler_d_valid = true,
        .compiler_d = (uint32_t)fs_part.info.agx3_staging_halfs * 2u,
        .fragment = true,
        .writes_sample_mask = false,
        .colour_classes = fs_colour_classes,
        .imageblock = imageblock,
    };
    struct agx3_g17p_graphics_program fs_ioto = {0};
    if (!agx3_g17p_graphics_program_generate(AGX_CHIP_G15C, &fs_prog_desc, &fs_ioto) ||
        fs_ioto.length > G9R_USC_IOTO_SLOT_CAP) {
        fprintf(stderr, "compiler: FS Ioto program generation failed\n");
        return 19;
    }
    memcpy(usc_code + G9R_USC_FS_IOTO_OFF, fs_ioto.bytes, fs_ioto.length);

    const struct agx3_g17p_rt0_bg_program_desc bg_prog_desc = {
        .program_va = G9R_USC_CODE_VA + G9R_USC_BG_IOTO_OFF,
        .shader_va = G9R_USC_CODE_VA + G9R_USC_BG_CODE_OFF + bg_entry,
        .clear_value_va = G9R_DATA_VA + G9R_CLEAR_COLOR_OFF,
        .shader_binary_size = bg_part.info.main_size,
        .scratch_size = 0,
        .nr_gprs = bg_part.info.nr_gprs,
        .staging_halfs = bg_part.info.agx3_staging_halfs,
        .clear_push_halfs = bg_part.info.push_count,
        .staging_known = bg_part.info.agx3_staging_known,
        .op = AGX3_G17P_RT0_BG_CLEAR,
        .imageblock = imageblock,
    };
    struct agx3_g17p_rt0_bg_program bg_ioto = {0};
    uint64_t bg_rsrc_spec = 0;
    if (!agx3_g17p_rt0_bg_program_generate(AGX_CHIP_G15C, &bg_prog_desc, &bg_ioto) ||
        !agx3_g17p_rt0_bg_resource_spec(AGX_CHIP_G15C, AGX3_G17P_RT0_BG_CLEAR,
                                        &bg_rsrc_spec) ||
        bg_ioto.length > G9R_USC_IOTO_SLOT_CAP) {
        fprintf(stderr, "compiler: BG Clear Ioto program generation failed\n");
        return 20;
    }
    memcpy(usc_code + G9R_USC_BG_IOTO_OFF, bg_ioto.bytes, bg_ioto.length);

    const struct agx3_g17p_rt0_eot_program_desc eot_prog_desc = {
        .program_va = G9R_USC_CODE_VA + G9R_USC_EOT_IOTO_OFF,
        .shader_va = G9R_USC_CODE_VA + G9R_USC_EOT_CODE_OFF + eot_entry,
        .pbe_argument_va = G9R_DATA_VA + G9R_PBE_OFF,
        .imageblock_offset_B = 0,
        .attachment_count = 1,
        .shader_binary_size = eot_part.info.binary_size,
        .scratch_size = 0,
        .nr_gprs = eot_part.info.nr_gprs,
        .staging_halfs = eot_part.info.agx3_staging_halfs,
        .imageblock = imageblock,
    };
    struct agx3_g17p_rt0_eot_program eot_ioto = {0};
    if (!agx3_g17p_rt0_eot_program_generate(AGX_CHIP_G15C, &eot_prog_desc, &eot_ioto) ||
        eot_ioto.length > G9R_USC_IOTO_SLOT_CAP) {
        fprintf(stderr, "compiler: EOT Store Ioto program generation failed\n");
        return 21;
    }
    memcpy(usc_code + G9R_USC_EOT_IOTO_OFF, eot_ioto.bytes, eot_ioto.length);

    /* 9. Pack the 28-byte VDM State Update for VS (rasterization enabled, provoking 0). */
    struct agx_vdm_state_update_draw_info vdm_draw_info = {
        .source_layout = vdm_prog.source_layout,
        .draw_path = AGX_VDM_STATE_UPDATE_DRAW_DIRECT_NONINDEXED,
        .rasterization_enabled = true,
        .raw_provoking_selector = 0,
        .template_info = vdm_prog.template_info,
    };
    vdm_draw_info.template_info.pipeline = G9R_USC_CODE_VA + G9R_USC_VS_IOTO_OFF;
    struct agx_vdm_state_update vdm_state = {0};
    if (!agx_vdm_state_update_draw_pack(AGX_CHIP_G15C, &vdm_draw_info, &vdm_state) ||
        vdm_state.length != 28u) {
        fprintf(stderr, "compiler: agx_vdm_state_update_draw_pack failed\n");
        return 22;
    }

    /* Pack linked FRAGMENT_CONTROL word matching agx_linker.c for opaque single-RT FS. */
    struct agx_fragment_control_packed fc_packed = {0};
    agx_pack(&fc_packed, FRAGMENT_CONTROL, cfg) {
        cfg.tag_write_disable = fs_part.info.tag_write_disable;
        cfg.disable_tri_merging = fs_part.info.disable_tri_merging;
        cfg.pass_type = AGX_PASS_TYPE_OPAQUE;
    }

    /* 10. Disassemble all 4 AGX3B executables and verify canonical hardware
     *     `smp` fetch instructions in FS via Mesa's agx3_tex_decode_fetch(). */
    unsigned vs_instrs = 0, fs_instrs = 0, bg_instrs = 0, eot_instrs = 0;
    struct smp_fetch_audit fs_smp = {0};
    if (!disassemble_agx3b(out_dir, "vs.agx3b.asm",
                           usc_code + G9R_USC_VS_CODE_OFF + vs_entry,
                           vs_cbytes - vs_entry, &vs_instrs, NULL) ||
        !disassemble_agx3b(out_dir, "fs.agx3b.asm",
                           usc_code + G9R_USC_FS_CODE_OFF + fs_entry,
                           fs_cbytes - fs_entry, &fs_instrs, &fs_smp) ||
        !disassemble_agx3b(out_dir, "bg_clear.agx3b.asm",
                           usc_code + G9R_USC_BG_CODE_OFF + bg_entry,
                           bg_cbytes - bg_entry, &bg_instrs, NULL) ||
        !disassemble_agx3b(out_dir, "eot_store.agx3b.asm",
                           usc_code + G9R_USC_EOT_CODE_OFF + eot_entry,
                           eot_cbytes - eot_entry, &eot_instrs, NULL))
        return 23;

    if (fs_part.info.uses_txf && (fs_smp.count == 0 || fs_smp.bad_count != 0)) {
        fprintf(stderr,
                "compiler: FS uses_txf=1 but AGX3B smp decode audit failed: count=%u bad=%u\n",
                fs_smp.count, fs_smp.bad_count);
        return 25;
    }
    if (!fs_part.info.uses_txf && fs_smp.count != 0) {
        fprintf(stderr, "compiler: unexpected smp fetch in non-txf FS: count=%u\n",
                fs_smp.count);
        return 25;
    }

    /* 11. Assemble metadata and emit binary artifacts + freestanding bundle header. */
    struct g9_render_program_meta meta = {
        .magic = G9R_BUNDLE_MAGIC,
        .version = G9R_BUNDLE_VERSION,
        .uvs_size = uvs.size,
        .uvs_user_size = uvs.user_size,
        .vs_osel = uvs.osel.opaque[0],
        .counts_32 = linked_vs.counts_32.opaque[0],
        .counts_16 = linked_vs.counts_16.opaque[0],
        .fs_cf_bindings = fs_part.info.varyings.fs.nr_bindings,
        .fs_reads_z = fs_part.info.varyings.fs.reads_z ? 1u : 0u,
        .fs_fragment_control = fc_packed.opaque[0],
        .fs_early_tests = fs_part.info.early_fragment_tests ? 1u : 0u,
        .fs_depth_layout = 3u /* UNCHANGED */,
        .fs_disable_tri_merging = fs_part.info.needs_quad_derivatives ? 1u : 0u,
        .vit_bytes = vit_bytes,
        .rodata_bytes = rodata_bytes,
        .vs_ioto_bytes = vs_ioto.length,
        .fs_ioto_bytes = fs_ioto.length,
        .bg_ioto_bytes = bg_ioto.length,
        .eot_ioto_bytes = eot_ioto.length,
        .tile_sample_size_B = tib.sample_size_B,
        .tile_width_px = 32u,
        .tile_height_px = 32u,
        .samples = tib.nr_samples,
        .bg_rsrc_spec = bg_rsrc_spec,
        .eot_rsrc_spec = AGX_IOTO_G17P_EOT_RESOURCE_SPEC,
    };
    for (unsigned i = 0; i < 7u; ++i)
        meta.vdm_state_words[i] = agx_load_le32(&vdm_state.bytes[4u * i]);

    if (!write_binary_file(out_dir, "usc_helper.page", usc_helper, sizeof(usc_helper)) ||
        !write_binary_file(out_dir, "usc_code.bin", usc_code, G9R_USC_CODE_SIZE) ||
        !write_binary_file(out_dir, "vit.bin", vit, vit_bytes) ||
        !write_bundle_header(out_dir, &meta, fs_part.info.uses_txf ? 1u : 0u,
                             usc_helper, usc_code, vit, rodata))
        return 24;

    /* Emit JSON summary to stdout for compile_g15c_render.py. */
    printf("{\n"
           "  \"chip\": \"G15C\",\n"
           "  \"isa_encoding\": \"AGX3B\",\n"
           "  \"vs\": {\"main_bytes\": %u, \"container_bytes\": %zu, \"entry_va\": \"0x%" PRIx64 "\", "
           "\"ioto_va\": \"0x%" PRIx64 "\", \"ioto_bytes\": %u, \"gprs\": %u, \"staging_halfs\": %u, "
           "\"agx3b_instrs\": %u, \"uvs_size\": %u, \"uvs_user_size\": %u},\n"
           "  \"fs\": {\"main_bytes\": %u, \"container_bytes\": %zu, \"entry_va\": \"0x%" PRIx64 "\", "
           "\"ioto_va\": \"0x%" PRIx64 "\", \"ioto_bytes\": %u, \"gprs\": %u, \"staging_halfs\": %u, "
           "\"agx3b_instrs\": %u, \"cf_bindings\": %u, \"vit_bytes\": %u, \"colour_classes\": %u, "
           "\"uses_txf\": %u, \"uses_sampler_heap\": %u, \"g17p_sampled_fragment\": %u, "
           "\"push_count\": %u, \"fs_ioto_ranges\": %zu, \"fs_resource_table_va\": \"0x%" PRIx64 "\", "
           "\"nir_txf_count\": %u, \"smp_fetch_count\": %u, \"smp_first_offset\": %zu, "
           "\"smp_first_len\": %u, \"smp_first_dest\": %u, \"smp_first_coord\": %u, "
           "\"smp_first_mask\": %u, \"smp_first_slot\": %u, \"smp_first_final\": %u},\n"
           "  \"bg_clear\": {\"main_bytes\": %u, \"container_bytes\": %zu, \"entry_va\": \"0x%" PRIx64 "\", "
           "\"ioto_va\": \"0x%" PRIx64 "\", \"ioto_bytes\": %u, \"gprs\": %u, \"staging_halfs\": %u, "
           "\"agx3b_instrs\": %u, \"push_count\": %u, \"rsrc_spec\": \"0x%" PRIx64 "\"},\n"
           "  \"eot_store\": {\"main_bytes\": %u, \"container_bytes\": %zu, \"entry_va\": \"0x%" PRIx64 "\", "
           "\"ioto_va\": \"0x%" PRIx64 "\", \"ioto_bytes\": %u, \"gprs\": %u, \"staging_halfs\": %u, "
           "\"agx3b_instrs\": %u, \"rsrc_spec\": \"0x%" PRIx64 "\"},\n"
           "  \"tilebuffer\": {\"format\": \"R8G8B8A8_UNORM\", \"sample_size_B\": %u, "
           "\"tile_px\": [32, 32], \"samples\": %u},\n"
           "  \"linkage\": {\"vs_osel\": \"0x%08x\", \"counts_32\": \"0x%08x\", "
           "\"counts_16\": \"0x%08x\", \"fragment_control\": \"0x%08x\"}\n"
           "}\n",
           vs_part.info.main_size, vs_cbytes,
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_VS_CODE_OFF + vs_entry),
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_VS_IOTO_OFF),
           vs_ioto.length, vs_part.info.nr_gprs, vs_part.info.agx3_staging_halfs,
           vs_instrs, uvs.size, uvs.user_size,
           fs_part.info.main_size, fs_cbytes,
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_FS_CODE_OFF + fs_entry),
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_FS_IOTO_OFF),
           fs_ioto.length, fs_part.info.nr_gprs, fs_part.info.agx3_staging_halfs,
           fs_instrs, fs_part.info.varyings.fs.nr_bindings, vit_bytes, fs_colour_classes,
           fs_part.info.uses_txf ? 1u : 0u,
           fs_part.info.uses_sampler_heap ? 1u : 0u,
           fs_part.info.g17p_sampled_fragment ? 1u : 0u,
           fs_part.info.push_count, fs_range_count,
           (uint64_t)(fs_range_count ? (G9R_DATA_VA + G9S_FS_RESOURCE_TABLE_OFF) : 0u),
           nir_txf_count, fs_smp.count, fs_smp.first_offset,
           fs_smp.first_len, fs_smp.first_desc.dest, fs_smp.first_desc.coord,
           fs_smp.first_desc.mask, fs_smp.first_desc.slot,
           fs_smp.first_desc.final ? 1u : 0u,
           bg_part.info.main_size, bg_cbytes,
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_BG_CODE_OFF + bg_entry),
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_BG_IOTO_OFF),
           bg_ioto.length, bg_part.info.nr_gprs, bg_part.info.agx3_staging_halfs,
           bg_instrs, bg_part.info.push_count, bg_rsrc_spec,
           eot_part.info.main_size, eot_cbytes,
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_EOT_CODE_OFF + eot_entry),
           (uint64_t)(G9R_USC_CODE_VA + G9R_USC_EOT_IOTO_OFF),
           eot_ioto.length, eot_part.info.nr_gprs, eot_part.info.agx3_staging_halfs,
           eot_instrs, (uint64_t)AGX_IOTO_G17P_EOT_RESOURCE_SPEC,
           tib.sample_size_B, tib.nr_samples,
           meta.vs_osel, meta.counts_32, meta.counts_16, meta.fs_fragment_control);

    free(vs_part.binary);
    free(fs_part.binary);
    free(bg_part.binary);
    free(eot_part.binary);
    free(usc_code);
    glsl_type_singleton_decref();
    return 0;
}
