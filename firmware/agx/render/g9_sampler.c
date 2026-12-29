/* SPDX-License-Identifier: MIT */
/*
 * Freestanding ARM64 G15C (J516c / T6031 / Gen9 Texture / Gen4-32B Sampler)
 * hardware texel-fetch descriptor & FS Ioto resource-table encoder.
 *
 * Strictly zero floating-point types/instructions, zero _fltused, zero CRT
 * allocation, zero large stack frames, strict-alignment safe. Every packed
 * bitfield matches Mesa AGX AGX_CHIP_G15C (cmdbuf.xml Texture Gen9 / Sampler,
 * hk_native_descriptor_pack.c, hk_native_sampler.c) verbatim.
 */

#include "g9_sampler.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- Compile-time layout invariants -------------------------------------- */

_Static_assert(G9S_FS_RESOURCE_TABLE_OFF >= G9R_RODATA_OFF + G9R_RODATA_MAX_BYTES,
               "FS resource table must follow rodata slot in G9R_DATA_VA");
_Static_assert(G9S_FS_RESOURCE_TABLE_OFF + 64u <= G9S_TEXTURE_DESC_OFF &&
               G9S_TEXTURE_DESC_OFF + 64u <= G9S_SAMPLER_DESC_OFF &&
               G9S_SAMPLER_DESC_OFF + 64u <= G9S_PROBE_TEXELS_OFF &&
               G9S_PROBE_TEXELS_OFF + G9S_PROBE_TEXELS_CAP <= G9R_VERTEX_BUF_OFF,
               "sampler descriptor slots & probe atlas must fit before vertex buffer");
_Static_assert((G9S_FS_RESOURCE_TABLE_OFF & 63u) == 0u &&
               (G9S_TEXTURE_DESC_OFF & 63u) == 0u &&
               (G9S_SAMPLER_DESC_OFF & 63u) == 0u &&
               (G9S_PROBE_TEXELS_OFF & 15u) == 0u,
               "descriptor slots must satisfy 64-B / 32-B / 16-B alignment");
_Static_assert((G9S_GAME_ATLAS_SURFACE_VA & (G9S_SURFACE_ALIGN - 1u)) == 0u &&
               G9S_GAME_ATLAS_SURFACE_VA < G9S_TEX_MAX_ADDRESS,
               "game atlas surface VA must be 16-B aligned and < 44 bits");
_Static_assert(G9S_ATLAS_PACKET_BYTE_OFF + G9S_ATLAS_SIZE_B <= G9S_GAME_PACKET_SIZE,
               "512x256 R32_UINT atlas must fit inside 33-page G9R_GAME_PACKET_VA");
_Static_assert((uint64_t)G9S_ATLAS_WIDTH * (uint64_t)G9S_ATLAS_HEIGHT == G9S_ATLAS_TEXELS &&
               (uint64_t)G9S_ATLAS_STRIDE_B * (uint64_t)G9S_ATLAS_HEIGHT == G9S_ATLAS_SIZE_B,
               "bounded atlas dimensions must match 131072 texels / 512 KiB");

/* ---- Little-endian load/store helpers (strict-align safe) ---------------- */

static void st_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8) & 0xffu);
    dst[2] = (uint8_t)((v >> 16) & 0xffu);
    dst[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void st_le64(uint8_t *dst, uint64_t v)
{
    st_le32(dst, (uint32_t)v);
    st_le32(dst + 4u, (uint32_t)(v >> 32));
}

static uint32_t ld_le32(const uint8_t *src)
{
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

static uint64_t ld_le64(const uint8_t *src)
{
    return (uint64_t)ld_le32(src) | ((uint64_t)ld_le32(src + 4u) << 32);
}

/* ---- Format & coordinate predicates -------------------------------------- */

int g9_sampler_format_supported(uint32_t format)
{
    switch (format) {
    case G9S_TEX_FMT_R32_UINT:
    case G9S_TEX_FMT_BGRA8_UNORM:
    case G9S_TEX_FMT_RGBA8_UNORM:
    case G9S_TEX_FMT_BGRA8_UINT:
    case G9S_TEX_FMT_RGBA8_UINT:
        return 1;
    default:
        return 0;
    }
}

int g9_sampler_atlas_index_valid(uint32_t index)
{
    return (index < G9S_ATLAS_TEXELS) ? 1 : 0;
}

int g9_sampler_atlas_index_to_xy(uint32_t index, uint16_t *x_out,
                                 uint16_t *y_out)
{
    if (x_out == NULL || y_out == NULL)
        return G9S_ERR_ARGUMENT;
    if (index >= G9S_ATLAS_TEXELS)
        return G9S_ERR_BOUNDS;
    *x_out = (uint16_t)(index & (G9S_ATLAS_WIDTH - 1u));
    *y_out = (uint16_t)(index >> 9u);
    return G9S_OK;
}

/* ---- Gen9 linear 2D texture descriptor packer ---------------------------- */

static int resolve_tex_format(uint32_t format, uint8_t *channels, uint8_t *type,
                              uint8_t *swz_r, uint8_t *swz_g,
                              uint8_t *swz_b, uint8_t *swz_a)
{
    /* Values match cmdbuf.xml Channels, Texture Type, Channel enums:
     *   CHANNELS_R32 = 0x21, CHANNELS_R8G8B8A8 = 0x28
     *   TYPE_UNORM = 0, TYPE_UINT = 2
     *   CHANNEL_R = 0, G = 1, B = 2, A = 3, 1 = 4, 0 = 5 */
    switch (format) {
    case G9S_TEX_FMT_R32_UINT:
        *channels = 0x21u;
        *type = 2u;
        *swz_r = 0u;
        *swz_g = 5u;
        *swz_b = 5u;
        *swz_a = 4u;
        return 1;
    case G9S_TEX_FMT_BGRA8_UNORM:
        *channels = 0x28u;
        *type = 0u;
        *swz_r = 2u;
        *swz_g = 1u;
        *swz_b = 0u;
        *swz_a = 3u;
        return 1;
    case G9S_TEX_FMT_RGBA8_UNORM:
        *channels = 0x28u;
        *type = 0u;
        *swz_r = 0u;
        *swz_g = 1u;
        *swz_b = 2u;
        *swz_a = 3u;
        return 1;
    case G9S_TEX_FMT_BGRA8_UINT:
        *channels = 0x28u;
        *type = 2u;
        *swz_r = 2u;
        *swz_g = 1u;
        *swz_b = 0u;
        *swz_a = 3u;
        return 1;
    case G9S_TEX_FMT_RGBA8_UINT:
        *channels = 0x28u;
        *type = 2u;
        *swz_r = 0u;
        *swz_g = 1u;
        *swz_b = 2u;
        *swz_a = 3u;
        return 1;
    default:
        return 0;
    }
}

int g9_sampler_pack_gen9_linear_texture(
    const struct g9_sampler_texture_desc *desc,
    uint64_t surface_cap_B,
    uint8_t out[G9S_TEXTURE_DESC_BYTES])
{
    uint8_t channels = 0u, type = 0u;
    uint8_t swz_r = 0u, swz_g = 0u, swz_b = 0u, swz_a = 0u;
    uint32_t stride_B;
    uint32_t stride_hw;
    uint64_t span_B;
    uint64_t w0;
    uint64_t w1;

    if (desc == NULL || out == NULL)
        return G9S_ERR_ARGUMENT;
    if (!resolve_tex_format(desc->format, &channels, &type,
                            &swz_r, &swz_g, &swz_b, &swz_a))
        return G9S_ERR_FORMAT;
    if (desc->width == 0u || desc->width > G9S_TEX_MAX_DIM ||
        desc->height == 0u || desc->height > G9S_TEX_MAX_DIM)
        return G9S_ERR_DIMENSIONS;

    stride_B = desc->stride_B ? desc->stride_B : ((uint32_t)desc->width * 4u);
    if (stride_B < G9S_TEX_MIN_STRIDE_B ||
        stride_B < (uint32_t)desc->width * 4u ||
        (stride_B & (G9S_SURFACE_ALIGN - 1u)) != 0u ||
        stride_B > G9S_TEX_MAX_STRIDE_B)
        return G9S_ERR_STRIDE;

    if (desc->surface_va == 0u ||
        (desc->surface_va & (G9S_SURFACE_ALIGN - 1u)) != 0u ||
        desc->surface_va >= G9S_TEX_MAX_ADDRESS)
        return G9S_ERR_ADDRESS;

    span_B = (uint64_t)stride_B * (uint64_t)desc->height;
    if (span_B > G9S_TEX_MAX_ADDRESS - desc->surface_va)
        return G9S_ERR_BOUNDS;
    if (surface_cap_B != 0u && span_B > surface_cap_B)
        return G9S_ERR_BOUNDS;

    /* Gen9 linear texture stride encodes (stride_B - 16) >> 4 in bits 110..125
     * (16 bits wide; bounds check above prevents clobbering bits 126..127). */
    stride_hw = stride_B - G9S_TEX_MIN_STRIDE_B;

    w0 = UINT64_C(2);                       /* DIMENSION_2D = 2 */
    w0 |= UINT64_C(0) << 4;                 /* LAYOUT_LINEAR = 0 */
    w0 |= (uint64_t)channels << 6;
    w0 |= (uint64_t)type << 13;
    w0 |= (uint64_t)swz_r << 16;
    w0 |= (uint64_t)swz_g << 19;
    w0 |= (uint64_t)swz_b << 22;
    w0 |= (uint64_t)swz_a << 25;
    w0 |= (uint64_t)(desc->width - 1u) << 28;
    w0 |= (uint64_t)(desc->height - 1u) << 42;
    /* samples=0, has_levels=0, compressed=0, state_control=0 */

    w1 = desc->surface_va >> 4;
    /* srgb=0, srgb_2_channel=0, depth=1 (encoded 0), page_aligned_layers=0, extended=0 */
    w1 |= (uint64_t)(stride_hw >> 4) << 46;

    memset(out, 0, G9S_TEXTURE_DESC_BYTES);
    st_le64(out + 0u, w0);
    st_le64(out + 8u, w1);
    return G9S_OK;
}

/* ---- G15C Gen4 sparse 32-byte txf sampler packer ------------------------- */

int g9_sampler_pack_g15c_txf_sampler(uint8_t out[G9S_SAMPLER_DESC_BYTES])
{
    if (out == NULL)
        return G9S_ERR_ARGUMENT;

    memset(out, 0, G9S_SAMPLER_DESC_BYTES);
    st_le32(out + 0u, G9S_G15C_TXF_SAMPLER_W0);
    st_le32(out + 4u, G9S_G15C_TXF_SAMPLER_W1);
    return G9S_OK;
}

/* ---- FS Ioto resource table installation --------------------------------- */

static int data_va_valid(uint64_t data_va)
{
    if (data_va <= UINT32_MAX ||
        (data_va & 63u) != 0u ||
        data_va > (UINT64_C(1) << 42) - G9R_DATA_SIZE)
        return 0;
    return 1;
}

int g9_sampler_write_resource_table(
    void *data_cpu, uint64_t data_va,
    const struct g9_sampler_texture_desc *tex_desc,
    uint64_t surface_cap_B)
{
    uint8_t tex_staged[G9S_TEXTURE_DESC_BYTES];
    uint8_t smp_staged[G9S_SAMPLER_DESC_BYTES];
    uint8_t *data = (uint8_t *)data_cpu;
    int st;

    if (data == NULL || tex_desc == NULL)
        return G9S_ERR_ARGUMENT;
    if (!data_va_valid(data_va))
        return G9S_ERR_ADDRESS;

    st = g9_sampler_pack_gen9_linear_texture(tex_desc, surface_cap_B, tex_staged);
    if (st != G9S_OK)
        return st;
    st = g9_sampler_pack_g15c_txf_sampler(smp_staged);
    if (st != G9S_OK)
        return st;

    /* Commit only after both descriptors validated cleanly. */
    memset(data + G9S_FS_RESOURCE_TABLE_OFF, 0, 64u);
    st_le64(data + G9S_FS_RESOURCE_TABLE_OFF + 0u, data_va + G9S_TEXTURE_DESC_OFF);
    st_le64(data + G9S_FS_RESOURCE_TABLE_OFF + 8u, data_va + G9S_SAMPLER_DESC_OFF);

    memset(data + G9S_TEXTURE_DESC_OFF, 0, 64u);
    memcpy(data + G9S_TEXTURE_DESC_OFF, tex_staged, sizeof(tex_staged));

    memset(data + G9S_SAMPLER_DESC_OFF, 0, 64u);
    memcpy(data + G9S_SAMPLER_DESC_OFF, smp_staged, sizeof(smp_staged));
    return G9S_OK;
}

int g9_sampler_install_game_atlas(void *data_cpu)
{
    const struct g9_sampler_texture_desc atlas = {
        .surface_va = G9S_GAME_ATLAS_SURFACE_VA,
        .width = G9S_ATLAS_WIDTH,
        .height = G9S_ATLAS_HEIGHT,
        .stride_B = G9S_ATLAS_STRIDE_B,
        .format = G9S_TEX_FMT_R32_UINT,
    };

    return g9_sampler_write_resource_table(
        data_cpu, G9R_DATA_VA, &atlas,
        G9S_GAME_PACKET_SIZE - G9S_ATLAS_PACKET_BYTE_OFF);
}

int g9_sampler_install_probe_atlas(void *data_cpu,
                                   uint16_t width, uint16_t height,
                                   uint32_t format,
                                   const uint32_t *texels)
{
    uint32_t stride_B;
    uint64_t bytes;
    uint8_t *data = (uint8_t *)data_cpu;
    struct g9_sampler_texture_desc desc;
    int st;

    if (data == NULL || texels == NULL)
        return G9S_ERR_ARGUMENT;
    if (width == 0u || height == 0u)
        return G9S_ERR_DIMENSIONS;

    stride_B = (uint32_t)width * 4u;
    if (stride_B < G9S_TEX_MIN_STRIDE_B ||
        (stride_B & (G9S_SURFACE_ALIGN - 1u)) != 0u)
        return G9S_ERR_STRIDE;

    bytes = (uint64_t)stride_B * (uint64_t)height;
    if (bytes > G9S_PROBE_TEXELS_CAP)
        return G9S_ERR_BOUNDS;

    desc.surface_va = G9R_DATA_VA + G9S_PROBE_TEXELS_OFF;
    desc.width = width;
    desc.height = height;
    desc.stride_B = stride_B;
    desc.format = format;

    st = g9_sampler_write_resource_table(data_cpu, G9R_DATA_VA, &desc,
                                         G9S_PROBE_TEXELS_CAP);
    if (st != G9S_OK)
        return st;

    memset(data + G9S_PROBE_TEXELS_OFF, 0, G9S_PROBE_TEXELS_CAP);
    memcpy(data + G9S_PROBE_TEXELS_OFF, texels, (size_t)bytes);
    return G9S_OK;
}

/* ---- Live readback verification helper ----------------------------------- */

int g9_sampler_validate_data_table(const void *data_cpu, uint64_t data_va,
                                   uint64_t expected_surface_va,
                                   uint16_t expected_width,
                                   uint16_t expected_height)
{
    const uint8_t *data = (const uint8_t *)data_cpu;
    uint64_t tex_va;
    uint64_t smp_va;
    uint64_t w0;
    uint64_t w1;
    uint64_t decoded_surface;
    uint32_t decoded_w;
    uint32_t decoded_h;
    uint32_t i;

    if (data == NULL || !data_va_valid(data_va) ||
        expected_width == 0u || expected_height == 0u)
        return G9S_ERR_ARGUMENT;

    tex_va = ld_le64(data + G9S_FS_RESOURCE_TABLE_OFF + 0u);
    smp_va = ld_le64(data + G9S_FS_RESOURCE_TABLE_OFF + 8u);
    if (tex_va != data_va + G9S_TEXTURE_DESC_OFF ||
        smp_va != data_va + G9S_SAMPLER_DESC_OFF ||
        (tex_va & (G9S_TEXTURE_DESC_ALIGN - 1u)) != 0u ||
        (smp_va & (G9S_TEXTURE_DESC_ALIGN - 1u)) != 0u)
        return G9S_ERR_VERIFY;

    w0 = ld_le64(data + G9S_TEXTURE_DESC_OFF + 0u);
    w1 = ld_le64(data + G9S_TEXTURE_DESC_OFF + 8u);
    if ((w0 & 0xfu) != 2u || ((w0 >> 4) & 3u) != 0u)
        return G9S_ERR_VERIFY;
    decoded_w = (uint32_t)((w0 >> 28) & 0x3fffu) + 1u;
    decoded_h = (uint32_t)((w0 >> 42) & 0x3fffu) + 1u;
    decoded_surface = (w1 & ((UINT64_C(1) << 44) - 1u)) << 4;
    if (decoded_w != expected_width || decoded_h != expected_height ||
        decoded_surface != expected_surface_va)
        return G9S_ERR_VERIFY;
    if (ld_le64(data + G9S_TEXTURE_DESC_OFF + 16u) != 0u ||
        ld_le64(data + G9S_TEXTURE_DESC_OFF + 24u) != 0u)
        return G9S_ERR_VERIFY;

    if (ld_le32(data + G9S_SAMPLER_DESC_OFF + 0u) != G9S_G15C_TXF_SAMPLER_W0 ||
        ld_le32(data + G9S_SAMPLER_DESC_OFF + 4u) != G9S_G15C_TXF_SAMPLER_W1)
        return G9S_ERR_VERIFY;
    for (i = 8u; i < G9S_SAMPLER_DESC_BYTES; ++i) {
        if (data[G9S_SAMPLER_DESC_OFF + i] != 0u)
            return G9S_ERR_VERIFY;
    }

    return G9S_OK;
}

int g9_sampler_validate_render_cmd(const void *payload, uint32_t payload_bytes)
{
    const uint8_t *raw = (const uint8_t *)payload;
    uint64_t sampler_heap;
    uint16_t sampler_count;

    if (raw == NULL || payload_bytes < 240u)
        return G9S_ERR_ARGUMENT;

    /* drm_asahi_cmd_render / ntasi_kmd_uapi_cmd_render offsets:
     *   0x88: uint64_t sampler_heap
     *   0x9a: uint16_t sampler_count */
    sampler_heap = ld_le64(raw + 0x88u);
    sampler_count = (uint16_t)raw[0x9au] | ((uint16_t)raw[0x9bu] << 8);
    if (sampler_heap != 0u || sampler_count != 0u)
        return G9S_ERR_VERIFY;

    return G9S_OK;
}
