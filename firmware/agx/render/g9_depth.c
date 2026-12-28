/* SPDX-License-Identifier: MIT */
/*
 * Freestanding ARM64 G15C (J516c / T6031 / HAL200) fixed-function Z and ZLS
 * encoder, AIL GPU-tiled Z32_FLOAT layout/detiler, and fail-closed pre-submit
 * UAT/packet validator.
 *
 * Strictly zero floating-point types/instructions, zero _fltused, zero CRT
 * allocation, zero large stack frames.
 */

#include "g9_depth.h"

#include <stddef.h>
#include <stdint.h>

#include "agx_uat.h"
#include "agxw_kernel_uat.h"

/* ---- Compile-time VA & geometry invariants ------------------------------- */

_Static_assert(G9R_DEPTH_PAGE_SIZE == NTASI_AGX_UAT_PAGE_SIZE, "16 KiB UAT granule");
_Static_assert((G9R_DEPTH_VA & (G9R_DEPTH_PAGE_SIZE - 1u)) == 0u, "DEPTH VA 16 KiB aligned");
_Static_assert((G9R_DEPTH_VA & UINT64_C(0x7f)) == 0u, "DEPTH VA 128 B aligned");
_Static_assert(G9R_DEPTH_VA >= UINT64_C(0x6000400000) + G9R_DEPTH_PAGE_SIZE &&
               G9R_DEPTH_VA + G9R_DEPTH_SIZE + G9R_DEPTH_PAGE_SIZE <= UINT64_C(0x7000000000),
               "DEPTH VA sits cleanly between COLOR and KMD Hole 2 with guard pages");
_Static_assert(G9R_DEPTH_PAGES * G9R_DEPTH_PAGE_SIZE == G9R_DEPTH_SIZE,
               "DEPTH page count matches G9R_DEPTH_SIZE");
_Static_assert(((1280u + 63u) / 64u) * ((800u + 63u) / 64u) == G9R_DEPTH_PAGES,
               "G9R_DEPTH_PAGES covers max 1280x800 GPU-tiled Z32_FLOAT");
_Static_assert((G9R_DEPTH_ZLS_ALLOWED_MASK & UINT64_C(1)) == 0u,
               "ZLS_CONTROL bit 0 is forbidden on G15C");

/* ---- Little-endian loads (strict-align safe) ----------------------------- */

static uint16_t ld_le16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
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

static uint32_t next_pow2_u32(uint32_t v)
{
    uint32_t r = 1u;
    while (r < v)
        r <<= 1;
    return r;
}

static uint32_t morton_space_bits(uint32_t x)
{
    uint32_t accum = 0u;
    uint32_t i;

    for (i = 0u; i < 14u; ++i)
        accum |= (x & (UINT32_C(1) << i)) << i;
    return accum;
}

/* ---- HAL200 Primary Face depth packer ------------------------------------ */

int g9r_depth_face_pack(uint32_t test_enable, uint32_t write_enable,
                        uint32_t compare, uint32_t original, uint32_t *out)
{
    uint32_t func;
    uint32_t disable_write;

    if (out == NULL || compare > G9R_DEPTH_CMP_ALWAYS)
        return 0;

    /* Matches Mesa agx_ppp_hal200_depth_face_pack(AGX_CHIP_G15C, ...) verbatim:
     * inverted write-enable at bit 21; ZS Func (0..7) at bits 26:24. */
    func = test_enable ? compare : G9R_DEPTH_CMP_ALWAYS;
    disable_write = (test_enable && write_enable) ? 0u : 1u;
    *out = (original & ~G9R_DEPTH_FACE_MASK) |
           (func << 24) |
           (disable_write << 21);
    return 1;
}

/* ---- Clear value, ISP_ZLS_PIXELS, and ZLS_CONTROL helpers ---------------- */

int g9r_depth_clear_bits_valid(uint32_t bits)
{
    /* Reject IEEE-754 NaN; allow finite values and +/-inf (matches
     * agxw_g17_validate_m5_reference_depth: (bits & 0x7fffffff) <= 0x7f800000). */
    return (bits & UINT32_C(0x7fffffff)) <= UINT32_C(0x7f800000);
}

uint32_t g9r_depth_zls_pixels(uint32_t width, uint32_t height, uint64_t depth_va)
{
    if (depth_va == 0u || width == 0u || height == 0u ||
        width > 16384u || height > 16384u)
        return 0u;

    /* G15C uses the HAL200/G17P 15-bit pair (agx_zls_pixels.h: shift = 15). */
    return (width - 1u) | ((height - 1u) << 15);
}

uint64_t g9r_depth_zls_control(uint32_t load_enable, uint32_t store_enable)
{
    uint64_t ctrl = 0u;

    /* Uncompressed GPU-tiled Z32_FLOAT (tiling=0, compress=0, z_format=0).
     * Bit 0 is strictly 0 on G15C (Linux 4e93bc4b96 / agxw_g15_job.c:2227). */
    if (load_enable)
        ctrl |= G9R_DEPTH_ZLS_Z_LOAD;
    if (store_enable)
        ctrl |= G9R_DEPTH_ZLS_Z_STORE;
    return ctrl;
}

/* ---- AIL_TILING_GPU Z32_FLOAT layout & detiling -------------------------- */

int g9r_depth_z32f_layout(uint32_t width, uint32_t height,
                          uint64_t *level0_bytes_out,
                          uint64_t *layer_stride_B_out,
                          uint32_t *zls_stride_out)
{
    uint64_t level0;
    uint64_t layer_stride;
    uint64_t pages;

    if (width == 0u || height == 0u || width > 16384u || height > 16384u)
        return 0;

    /* Matches Mesa asahi/layout/layout.c ail_initialize_gpu_tiled() for
     * PIPE_FORMAT_Z32_FLOAT (blocksize_B = 4, max tile = 64x64 = 16 KiB,
     * levels = 1, depth_px = 1, sample_count_sa = 1, compressed = false). */
    if (width >= 64u && height >= 64u) {
        uint64_t tx = ((uint64_t)width + 63u) / 64u;
        uint64_t ty = ((uint64_t)height + 63u) / 64u;
        level0 = tx * ty * G9R_DEPTH_PAGE_SIZE;
    } else {
        uint64_t pot_w = (uint64_t)next_pow2_u32(width);
        uint64_t pot_h = (uint64_t)next_pow2_u32(height);
        uint64_t raw = pot_w * pot_h * UINT64_C(4);
        level0 = (raw + UINT64_C(127)) & ~UINT64_C(127);
    }

    /* Z/S images always have page_aligned_layers = true (layout.c:226). */
    layer_stride = (level0 + (G9R_DEPTH_PAGE_SIZE - 1u)) & ~(G9R_DEPTH_PAGE_SIZE - 1u);
    pages = layer_stride / G9R_DEPTH_PAGE_SIZE;
    if (pages == 0u || (pages - 1u) > (UINT32_MAX >> 14))
        return 0;

    if (level0_bytes_out != NULL)
        *level0_bytes_out = level0;
    if (layer_stride_B_out != NULL)
        *layer_stride_B_out = layer_stride;
    if (zls_stride_out != NULL)
        *zls_stride_out = (uint32_t)(((pages - 1u) << 14) | 1u);
    return 1;
}

int g9r_depth_pack_frame_zls(uint32_t width, uint32_t height,
                             uint64_t depth_va, uint64_t depth_buf_size,
                             const struct g9_depth_frame_state *state,
                             struct g9_depth_zls_packet *out)
{
    uint64_t layer_stride = 0u;
    uint32_t stride_word = 0u;

    if (state == NULL || out == NULL)
        return 0;

    if (!state->enable) {
        /* Inactive depth attachment: zero all ZLS fields, clear = 1.0f
         * (matches hk_drm_g17p_zls_pixels / hk_drm_g17p_depth_clear). */
        out->isp_zls_pixels = 0u;
        out->isp_bgobjdepth = G9R_DEPTH_F32_ONE;
        out->depth_base = 0u;
        out->depth_stride = 0u;
        out->zls_ctrl = 0u;
        return 1;
    }

    if (depth_va == 0u || (depth_va & (G9R_DEPTH_PAGE_SIZE - 1u)) != 0u ||
        depth_buf_size == 0u || (depth_buf_size & (G9R_DEPTH_PAGE_SIZE - 1u)) != 0u)
        return 0;
    if (!g9r_depth_clear_bits_valid(state->clear_bits))
        return 0;
    if (!g9r_depth_z32f_layout(width, height, NULL, &layer_stride, &stride_word))
        return 0;
    if (layer_stride > depth_buf_size)
        return 0;

    out->isp_zls_pixels = g9r_depth_zls_pixels(width, height, depth_va);
    out->isp_bgobjdepth = state->clear_bits;
    out->depth_base = depth_va;
    out->depth_stride = stride_word;
    out->zls_ctrl = g9r_depth_zls_control(state->load_enable, state->store_enable);
    return 1;
}

int g9r_depth_tiled_z32f_offset_B(uint32_t width, uint32_t height,
                                  uint32_t x, uint32_t y,
                                  uint64_t *offset_out)
{
    uint32_t tile_w;
    uint32_t tile_h;
    uint32_t tiles_per_row;
    uint32_t tile_idx;
    uint32_t in_tile;

    if (offset_out == NULL || width == 0u || height == 0u ||
        width > 16384u || height > 16384u || x >= width || y >= height)
        return 0;

    /* Matches Mesa asahi/layout/layout.c + layout.h ail_get_tiled_element_B():
     *   - width >= 64 && height >= 64: 64x64 tiles
     *   - otherwise (POT level 0): square tile of size next_pow2(min(w, h)) */
    if (width >= 64u && height >= 64u) {
        tile_w = 64u;
        tile_h = 64u;
    } else {
        uint32_t minor = width < height ? width : height;
        uint32_t dim = next_pow2_u32(minor);
        tile_w = dim;
        tile_h = dim;
    }

    tiles_per_row = (width + tile_w - 1u) / tile_w;
    tile_idx = (y / tile_h) * tiles_per_row + (x / tile_w);
    in_tile = morton_space_bits(x & (tile_w - 1u)) |
              (morton_space_bits(y & (tile_h - 1u)) << 1);
    *offset_out = ((uint64_t)tile_idx * (uint64_t)tile_w * (uint64_t)tile_h +
                   (uint64_t)in_tile) *
                  UINT64_C(4);
    return 1;
}

/* ---- Fail-closed pre-submit ZLS UAT & packet validator ------------------- */

int g9r_depth_validate_render_cmd(const void *payload, uint32_t payload_bytes,
                                  struct agxw_kernel_uat_mapper *mapper,
                                  uint32_t depth_session_enabled,
                                  uint64_t expected_depth_va,
                                  uint64_t depth_buf_size)
{
    const uint8_t *raw = (const uint8_t *)payload;
    uint32_t flags;
    uint32_t isp_zls_pixels;
    uint64_t depth_base;
    uint64_t depth_comp_base;
    uint32_t depth_stride;
    uint32_t depth_comp_stride;
    uint64_t stencil_base;
    uint64_t stencil_comp_base;
    uint32_t stencil_stride;
    uint32_t stencil_comp_stride;
    uint64_t zls_ctrl;
    uint16_t width;
    uint16_t height;
    uint16_t layers;
    uint8_t samples;
    uint32_t bgobjdepth;
    uint64_t required_bytes = 0u;
    uint32_t expected_stride = 0u;
    uint32_t expected_pixels;
    uint64_t cur;
    uint64_t end;

    if (raw == NULL || mapper == NULL || payload_bytes < 240u)
        return G9R_DEPTH_ERR_ARGUMENT;

    /* Exact drm_asahi_cmd_render / agxw_g17_uapi_cmd_render offsets
     * (asserted in AuroraSilicon core/agxw_agx3_translate.c:41-68). */
    flags               = ld_le32(raw + 0x00u);
    isp_zls_pixels      = ld_le32(raw + 0x04u);
    depth_base          = ld_le64(raw + 0x48u);
    depth_comp_base     = ld_le64(raw + 0x50u);
    depth_stride        = ld_le32(raw + 0x58u);
    depth_comp_stride   = ld_le32(raw + 0x5cu);
    stencil_base        = ld_le64(raw + 0x60u);
    stencil_comp_base   = ld_le64(raw + 0x68u);
    stencil_stride      = ld_le32(raw + 0x70u);
    stencil_comp_stride = ld_le32(raw + 0x74u);
    zls_ctrl            = ld_le64(raw + 0x78u);
    width               = ld_le16(raw + 0x94u);
    height              = ld_le16(raw + 0x96u);
    layers              = ld_le16(raw + 0x98u);
    samples             = raw[0x9eu];
    bgobjdepth          = ld_le32(raw + 0xc8u);

    /* Stencil and ZLS compression are explicitly out of scope for this slice. */
    if (stencil_base != 0u || stencil_comp_base != 0u ||
        stencil_stride != 0u || stencil_comp_stride != 0u ||
        depth_comp_base != 0u || depth_comp_stride != 0u)
        return G9R_DEPTH_ERR_UNSUPPORTED;

    if (depth_base == 0u) {
        if (depth_stride != 0u)
            return G9R_DEPTH_ERR_STRIDE;
        if (isp_zls_pixels != 0u)
            return G9R_DEPTH_ERR_ZLS_PIXELS;
        if (zls_ctrl != 0u)
            return G9R_DEPTH_ERR_ZLS_CTRL;
        if (bgobjdepth != G9R_DEPTH_F32_ONE)
            return G9R_DEPTH_ERR_CLEAR_NAN;
        return G9R_DEPTH_OK;
    }

    /* Depth backing requested: session must have mapped and verified depth. */
    if (!depth_session_enabled || expected_depth_va == 0u || depth_buf_size == 0u)
        return G9R_DEPTH_ERR_UNBOUND;

    /* Single-layer, single-sample uncompressed Z32_FLOAT only; DBIAS_IS_INT (Z16) refused. */
    if (layers != 1u || samples != 1u || (flags & (UINT32_C(1) << 18)) != 0u)
        return G9R_DEPTH_ERR_UNSUPPORTED;

    /* Reject any ZLS_CONTROL bit outside {Z_LOAD (15), Z_STORE (19)}:
     * catches G15-forbidden bit 0, Z16 format bits 25..26, compression,
     * twiddled tiling, stencil, resolve, and all reserved bits. */
    if ((zls_ctrl & ~G9R_DEPTH_ZLS_ALLOWED_MASK) != 0u)
        return G9R_DEPTH_ERR_ZLS_CTRL;

    if (!g9r_depth_clear_bits_valid(bgobjdepth))
        return G9R_DEPTH_ERR_CLEAR_NAN;

    if (!g9r_depth_z32f_layout(width, height, NULL, &required_bytes, &expected_stride))
        return G9R_DEPTH_ERR_ZLS_PIXELS;

    expected_pixels = g9r_depth_zls_pixels(width, height, depth_base);
    if (isp_zls_pixels == 0u || isp_zls_pixels != expected_pixels)
        return G9R_DEPTH_ERR_ZLS_PIXELS;

    if (depth_stride != expected_stride)
        return G9R_DEPTH_ERR_STRIDE;

    if ((depth_base & (G9R_DEPTH_PAGE_SIZE - 1u)) != 0u ||
        depth_base != expected_depth_va ||
        required_bytes > depth_buf_size ||
        required_bytes > UINT64_MAX - depth_base)
        return G9R_DEPTH_ERR_DEPTH_BASE;

    /* Walk user UAT across every page covering the AIL GPU-tiled Z32F buffer
     * and prove GPU RW leaf PTEs (required even when z_store == 0 because
     * agxw_g15_job.c unconditionally sets bit 19 in partial_zls whenever
     * depth.base != 0). */
    cur = depth_base;
    end = depth_base + required_bytes;
    while (cur < end) {
        uint64_t pa = 0u;
        uint64_t pte = 0u;
        uint8_t perm;

        if (agxw_kernel_uat_translate(mapper, cur, &pa, &pte) != AGXW_KERNEL_UAT_OK)
            return G9R_DEPTH_ERR_UAT;
        if (!ntasi_agx_uat_pte_valid_page(pte) || ((pte >> 11) & 1u) == 0u)
            return G9R_DEPTH_ERR_UAT;
        perm = ntasi_agx_uat_perm_gpu(pte);
        if (perm != (NTASI_AGX_UAT_PERM_R | NTASI_AGX_UAT_PERM_W))
            return G9R_DEPTH_ERR_UAT;
        cur += G9R_DEPTH_PAGE_SIZE;
    }

    return G9R_DEPTH_OK;
}
