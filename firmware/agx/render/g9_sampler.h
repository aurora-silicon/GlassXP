/* SPDX-License-Identifier: MIT */
#ifndef G9_SAMPLER_H
#define G9_SAMPLER_H

/*
 * Native G15C (J516c / T6031 / M3 Max / AGX3B / Gen9 Texture / Gen4-32B
 * Sampler) hardware texel-fetch descriptor & Ioto resource-table contract
 * for Glass9x.
 *
 * Grounded directly in local pinned Mesa (ebfe71e46171, src/asahi/):
 *   - agx_chip.c / agx_chip.h:
 *       AGX_CHIP_G15C => ISA AGX3B, CS G15, Descriptor Gen9 (32 B, 32-B align),
 *       Sampler Gen4 (8-B word at offset 0 of a 32-B sparse heap element),
 *       explicit_robust_image_bounds = true (coordinates must be clamped).
 *   - genxml/cmdbuf.xml & vulkan/hk_native_descriptor_pack.c:
 *       Texture Gen9 linear 2D descriptor (32 bytes, stride encoded as
 *       (stride_B - 16) >> 4 in bits 110..125, address >> 4 in bits 64..107).
 *   - vulkan/hk_native_sampler.c:
 *       Gen4 txf sampler (cl[0]=0x680e0000, cl[1]=0x0000001b, cl[2..7]=0).
 *   - drm-shim/asahi_g15s_stream_gate.c & agxw_agx3_translate.c:
 *       Render command sampler_heap and sampler_count MUST remain 0 on G15C;
 *       the FS Ioto stage program loads {texture_desc_va, sampler_desc_va}
 *       into uniforms u0..u7 (start_halfs=0, size_halfs=8).
 *
 * NON-SNOOPING CACHE COHERENCY CONTRACT (T6031):
 *   All sampler/texture descriptor tables live inside G9R_DATA_VA [0x0400,
 *   0x1000) and the bounded game atlas lives inside G9R_GAME_PACKET_VA + 0x60.
 *   Both regions are already cleaned to PoC by clean_render_buffers() before
 *   every TA/FS doorbell; callers mutating descriptors outside submit must
 *   clean data_cpu (and atlas memory) to PoC before ringing doorbells.
 *
 * ZERO floating-point types or instructions appear in this header or in
 * g9_sampler.c (freestanding ARM64 UEFI safe: zero _fltused, zero FP/SIMD).
 */

#include <stddef.h>
#include <stdint.h>

#include "g9_render.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* Fixed descriptor / resource-table layout inside existing G9R_DATA_VA (64 KiB)
 * free gap [G9R_RODATA_OFF + G9R_RODATA_MAX_BYTES (0x0400), G9R_VERTEX_BUF_OFF (0x1000)).
 * Every table is 64-byte aligned (>= HK_G17P_TEXTURE_STATE_ALIGN = 32 B). */
#define G9S_FS_RESOURCE_TABLE_OFF  0x0400u /* 64 B slot: {u64 tex_va, u64 smp_va} */
#define G9S_TEXTURE_DESC_OFF       0x0440u /* 64 B slot: 32 B Gen9 Texture desc   */
#define G9S_SAMPLER_DESC_OFF       0x0480u /* 64 B slot: 32 B Gen4 sparse Sampler */
#define G9S_PROBE_TEXELS_OFF       0x0800u /* 2 KiB slot: bounded probe atlas     */
#define G9S_PROBE_TEXELS_CAP       0x0800u /* up to 512 x 32-bit texels (32 x 16) */

#define G9S_RESOURCE_TABLE_BYTES   16u
#define G9S_TEXTURE_DESC_BYTES     32u
#define G9S_SAMPLER_DESC_BYTES     32u
#define G9S_TEXTURE_DESC_ALIGN     32u     /* HK_G17P_TEXTURE_STATE_ALIGN */
#define G9S_SURFACE_ALIGN          16u     /* Gen9 linear address & stride align */

/* FS Ioto uniform range binding for AGX3B hardware smp (f83=0, f112=4). */
#define G9S_FS_IOTO_START_HALFS    0u
#define G9S_FS_IOTO_SIZE_HALFS     8u      /* u0..u3 = tex_va, u4..u7 = smp_va */

/* Bounded Glass9x game texel atlas packet inside G9R_GAME_PACKET_VA (0x50_0000_0000):
 * Words 24 .. 24 + 131071 = 131,072 x uint32_t = 512 x 256 linear R32_UINT (512 KiB). */
#define G9S_GAME_PACKET_VA         UINT64_C(0x5000000000)
#define G9S_GAME_PACKET_SIZE       UINT64_C(0x84000)
#define G9S_ATLAS_PACKET_BYTE_OFF  UINT64_C(96)    /* 24 header words * 4 = 0x60 */
#define G9S_ATLAS_WIDTH            512u
#define G9S_ATLAS_HEIGHT           256u
#define G9S_ATLAS_TEXELS           131072u         /* 512 * 256 == G9_MAX_TEXELS */
#define G9S_ATLAS_STRIDE_B         2048u           /* 512 * 4, 16-B aligned      */
#define G9S_ATLAS_SIZE_B           UINT64_C(524288)
#define G9S_GAME_ATLAS_SURFACE_VA  (G9S_GAME_PACKET_VA + G9S_ATLAS_PACKET_BYTE_OFF)

/* Gen9 texture linear limits (cmdbuf.xml Texture Gen9 / hk_native_descriptor_pack.c). */
#define G9S_TEX_MAX_DIM            16384u
#define G9S_TEX_MIN_STRIDE_B       16u
#define G9S_TEX_MAX_STRIDE_B       UINT32_C(0x100000) /* (stride_B - 16) >> 4 <= 0xffff */
#define G9S_TEX_MAX_ADDRESS        (UINT64_C(1) << 44)

/* Exact Gen4 txf sampler words for AGX_CHIP_G15C (hk_pack_native_txf_sampler):
 *   min_lod=0, max_lod=14.0 (0x380), aniso=1 (log2=0), mag=NEAREST, min=NEAREST,
 *   mip=NEAREST (1), wrap_s/t/r=CLAMP_TO_BORDER (3), pixel_coords=0,
 *   compare_enable=0, border_colour=TRANSPARENT_BLACK (0), seamful=0. */
#define G9S_G15C_TXF_SAMPLER_W0    UINT32_C(0x680e0000)
#define G9S_G15C_TXF_SAMPLER_W1    UINT32_C(0x0000001b)

/* Supported 32-bit linear 2D hardware texel-fetch formats.
 * Any value outside this enum fails closed so callers retain software fallback. */
enum g9_sampler_tex_format {
    G9S_TEX_FMT_R32_UINT    = 0u, /* raw 32-bit packed word -> usampler2D .r */
    G9S_TEX_FMT_BGRA8_UNORM = 1u, /* [B,G,R,A] u8 unorm     -> sampler2D rgba */
    G9S_TEX_FMT_RGBA8_UNORM = 2u, /* [R,G,B,A] u8 unorm     -> sampler2D rgba */
    G9S_TEX_FMT_BGRA8_UINT  = 3u, /* [B,G,R,A] u8 uint      -> usampler2D rgba */
    G9S_TEX_FMT_RGBA8_UINT  = 4u  /* [R,G,B,A] u8 uint      -> usampler2D rgba */
};

/* Description of one bounded linear 2D texture bound at slot 0. */
struct g9_sampler_texture_desc {
    uint64_t surface_va; /* 16-B aligned, non-zero, < (1ULL << 44) */
    uint16_t width;      /* 1..G9S_TEX_MAX_DIM */
    uint16_t height;     /* 1..G9S_TEX_MAX_DIM */
    uint32_t stride_B;   /* 0 => width * 4; else >= width * 4, 16-B aligned */
    uint32_t format;     /* enum g9_sampler_tex_format */
};

/* Result codes for freestanding hardware sampler descriptor helpers. */
enum g9_sampler_result {
    G9S_OK             =  0,
    G9S_ERR_ARGUMENT   = -1,
    G9S_ERR_FORMAT     = -2,
    G9S_ERR_DIMENSIONS = -3,
    G9S_ERR_STRIDE     = -4,
    G9S_ERR_ADDRESS    = -5,
    G9S_ERR_BOUNDS     = -6,
    G9S_ERR_VERIFY     = -7
};

/* Return 1 if `format` is supported by the G15C Gen9 linear 2D hardware
 * texel-fetch packer, 0 otherwise (caller retains shader fallback). */
int g9_sampler_format_supported(uint32_t format);

/* Return 1 if a linear atlas texel index lies strictly inside the bounded
 * 512 x 256 Glass9x atlas packet [0, G9S_ATLAS_TEXELS). */
int g9_sampler_atlas_index_valid(uint32_t index);

/* Decompose a valid atlas index into exact bounded integer (x, y) coordinates
 * inside [0..511] x [0..255]. Returns G9S_OK or G9S_ERR_BOUNDS / ARGUMENT. */
int g9_sampler_atlas_index_to_xy(uint32_t index, uint16_t *x_out,
                                 uint16_t *y_out);

/* Pack a 32-byte Gen9 linear 2D texture descriptor (AGX_TEXTURE_GEN9).
 * `surface_cap_B` is the mapped byte capacity starting at `desc->surface_va`
 * (pass 0 only to skip capacity check; non-zero enforces stride_B * height <= cap).
 * Fail-closed: `out` is untouched on error. */
int g9_sampler_pack_gen9_linear_texture(
    const struct g9_sampler_texture_desc *desc,
    uint64_t surface_cap_B,
    uint8_t out[G9S_TEXTURE_DESC_BYTES]);

/* Pack the canonical 32-byte sparse Gen4 txf sampler heap element for
 * AGX_CHIP_G15C (8-byte AGX_SAMPLER word at +0, 24 zero bytes at +8..+31). */
int g9_sampler_pack_g15c_txf_sampler(uint8_t out[G9S_SAMPLER_DESC_BYTES]);

/* Stage and write the complete FS hardware-sampling descriptor set inside
 * `data_cpu` (mapped at `data_va`, typically G9R_DATA_VA):
 *   - data_cpu + G9S_TEXTURE_DESC_OFF      <- 32 B Gen9 linear 2D texture
 *   - data_cpu + G9S_SAMPLER_DESC_OFF      <- 32 B Gen4 sparse txf sampler
 *   - data_cpu + G9S_FS_RESOURCE_TABLE_OFF <- {tex_desc_va, smp_desc_va}
 * Fail-closed: validates all fields before mutating `data_cpu`. */
int g9_sampler_write_resource_table(
    void *data_cpu, uint64_t data_va,
    const struct g9_sampler_texture_desc *tex_desc,
    uint64_t surface_cap_B);

/* Install the fixed bounded 512 x 256 R32_UINT Glass9x game atlas descriptor
 * pointing at G9S_GAME_ATLAS_SURFACE_VA (0x50_0000_0060) plus the G15C Gen4
 * txf sampler and FS resource pointer pair into `data_cpu` (at G9R_DATA_VA). */
int g9_sampler_install_game_atlas(void *data_cpu);

/* Install a bounded standalone probe texture (<= G9S_PROBE_TEXELS_CAP bytes,
 * 16-B aligned row stride) into `data_cpu + G9S_PROBE_TEXELS_OFF` and wire
 * its Gen9 texture descriptor + Gen4 txf sampler + FS resource table so the
 * probe executes hardware texelFetch within the base 266-page UAT layout. */
int g9_sampler_install_probe_atlas(void *data_cpu,
                                   uint16_t width, uint16_t height,
                                   uint32_t format,
                                   const uint32_t *texels);

/* Read back and verify the live FS resource table, Gen9 texture descriptor,
 * and Gen4 sparse sampler element inside `data_cpu` against expected GPU
 * addresses and dimensions. */
int g9_sampler_validate_data_table(const void *data_cpu, uint64_t data_va,
                                   uint64_t expected_surface_va,
                                   uint16_t expected_width,
                                   uint16_t expected_height);

/* Fail-closed G15C render-command sampler-field validator closing the
 * agxw_g15_job.c validate_render_cmd() gap: enforces sampler_heap == 0
 * (+0x88, 8 B) and sampler_count == 0 (+0x9a, 2 B) matching Mesa
 * asahi_g15s_render_packet_validate(). */
int g9_sampler_validate_render_cmd(const void *payload, uint32_t payload_bytes);

#if defined(__cplusplus)
}
#endif

#endif /* G9_SAMPLER_H */
