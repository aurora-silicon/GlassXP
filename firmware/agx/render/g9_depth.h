/* SPDX-License-Identifier: MIT */
#ifndef G9_DEPTH_H
#define G9_DEPTH_H

/*
 * Native G15C (J516c / T6031 / M3 Max / HAL200) fixed-function Z and ZLS
 * contract for Glass9x.
 *
 * Grounded directly in:
 *   - AuroraSilicon drivers/AppleAgxWddm/core/agxw_g15_job.c (FS regs
 *     0x15301..0x15439, 0x15021, partial ZLS mirror +0x938, G15 bit-0 mask)
 *   - AuroraSilicon drivers/AppleAgxWddm/core/agxw_agx3_translate.c
 *   - Mesa asahi/lib/agx_ppp_hal200_graphics_core.c (depth face packing)
 *   - Mesa asahi/lib/agx_zls_pixels.h (G15C 15-bit ISP_ZLS_PIXELS packing)
 *   - Mesa asahi/lib/agx_helpers.h (agx_pack_zls_control)
 *   - Mesa asahi/layout/layout.c & layout.h (AIL_TILING_GPU Z32_FLOAT layout)
 *   - Mesa asahi/vulkan/hk_g17p_zls.h (ZLS stride encoding)
 *
 * Scope: single-layer, single-sample, uncompressed GPU-tiled Z32_FLOAT
 * (PIPE_FORMAT_Z32_FLOAT, 64x64 16 KiB tiles, no stencil, no ZLS compression).
 *
 * ZERO floating-point types appear in this header or in g9_depth.c so
 * --target=aarch64-windows-msvc -ffreestanding emits zero _fltused references,
 * zero FP instructions, and zero SIMD spills.
 *
 * Exported functions use the `g9r_depth_*` prefix to match the existing
 * Glass9x ARM64 freestanding symbol audit in render/verify_e2e.py.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

struct agxw_kernel_uat_mapper;

/*
 * Dedicated J516c 42/42 user GPU VA span for GPU-tiled Z32_FLOAT ZLS backing:
 *   - Sits at 0x68_0000_0000: >32 GiB above G9R_COLOR_VA (0x60_0000_0000 + 4 MiB)
 *     and 32 GiB below KMD Hole 2 [0x70_0000_0000, 0x71_0000_0000).
 *   - Size 0x410000 (260 x 16 KiB pages = 4,160 KiB) covers exact AIL_TILING_GPU
 *     Z32_FLOAT layout up to full 1280x800 (ceil(1280/64)*ceil(800/64) = 20*13
 *     = 260 tiles = 260 x 16 KiB pages).
 *   - 260 <= G9R_MAX_BATCH_PAGES (512), and 6 spans + 464 KMD objects = 470
 *     <= AGXW_KERNEL_UAT_MAX_MAPPINGS (512).
 */
#define G9R_DEPTH_PAGE_SIZE        UINT64_C(0x4000)
#define G9R_DEPTH_VA               UINT64_C(0x6800000000)
#define G9R_DEPTH_SIZE             UINT64_C(0x410000)
#define G9R_DEPTH_PAGES            260u
#define G9R_DEPTH_TOTAL_USER_PAGES 526u /* 266 base + 260 depth */

/* Canonical IEEE-754 binary32 depth bit patterns. */
#define G9R_DEPTH_F32_ZERO    UINT32_C(0x00000000) /* 0.0f */
#define G9R_DEPTH_F32_QUARTER UINT32_C(0x3e800000) /* 0.25f */
#define G9R_DEPTH_F32_HALF    UINT32_C(0x3f000000) /* 0.5f */
#define G9R_DEPTH_F32_3QTR    UINT32_C(0x3f400000) /* 0.75f */
#define G9R_DEPTH_F32_ONE     UINT32_C(0x3f800000) /* 1.0f */

/* G15C ZLS_CONTROL bits (cmdbuf.xml ZLS Control, uncompressed GPU-tiled Z32F).
 * Bit 0 (Unknown 0) is strictly forbidden on G15C (agxw_g15_job.c:2227). */
#define G9R_DEPTH_ZLS_Z_LOAD       (UINT64_C(1) << 15)
#define G9R_DEPTH_ZLS_Z_STORE      (UINT64_C(1) << 19)
#define G9R_DEPTH_ZLS_ALLOWED_MASK (G9R_DEPTH_ZLS_Z_LOAD | G9R_DEPTH_ZLS_Z_STORE)

/* HAL200 Primary Face depth mask (cmdbuf.xml Fragment face / agx_ppp_hal200_depth_face_pack). */
#define G9R_DEPTH_FACE_MASK UINT32_C(0x07200000)

/* Hardware depth compare functions (cmdbuf.xml enum ZS Func; Vulkan/Metal ordering). */
enum g9_depth_compare {
    G9R_DEPTH_CMP_NEVER     = 0u,
    G9R_DEPTH_CMP_LESS      = 1u,
    G9R_DEPTH_CMP_EQUAL     = 2u,
    G9R_DEPTH_CMP_LEQUAL    = 3u,
    G9R_DEPTH_CMP_GREATER   = 4u,
    G9R_DEPTH_CMP_NOT_EQUAL = 5u,
    G9R_DEPTH_CMP_GEQUAL    = 6u,
    G9R_DEPTH_CMP_ALWAYS    = 7u
};

/* Per-draw fixed-function depth state. Zero-initialized means depth disabled. */
struct g9_depth_draw_state {
    uint32_t test_enable;  /* 0 = disabled (ALWAYS, no write), 1 = test active */
    uint32_t write_enable; /* 0 = no Z write, 1 = write Z (requires test_enable=1) */
    uint32_t compare;      /* enum g9_depth_compare (0..7) */
};

/* Per-frame ZLS attachment state. Zero-initialized means no depth attachment. */
struct g9_depth_frame_state {
    uint32_t enable;       /* 0 = no ZLS backing, 1 = bind G9R_DEPTH_VA Z32_FLOAT */
    uint32_t load_enable;  /* 0 = clear Z to clear_bits, 1 = load Z from G9R_DEPTH_VA */
    uint32_t store_enable; /* 0 = discard tile Z, 1 = store tile Z to G9R_DEPTH_VA */
    uint32_t clear_bits;   /* IEEE-754 f32 clear depth (non-NaN; forced 1.0f when !enable) */
};

/* Encoded ZLS fields written into the 320-byte drm_asahi_cmd_render packet. */
struct g9_depth_zls_packet {
    uint32_t isp_zls_pixels;
    uint32_t isp_bgobjdepth;
    uint64_t depth_base;
    uint32_t depth_stride;
    uint64_t zls_ctrl;
};

/* Fail-closed validation result codes for g9r_depth_validate_render_cmd(). */
enum g9_depth_validate_result {
    G9R_DEPTH_OK              =  0,
    G9R_DEPTH_ERR_ARGUMENT    = -1,
    G9R_DEPTH_ERR_UNBOUND     = -2, /* depth command submitted on non-depth session */
    G9R_DEPTH_ERR_ZLS_CTRL    = -3, /* illegal ZLS_CONTROL bit (incl. G15 bit 0) */
    G9R_DEPTH_ERR_ZLS_PIXELS  = -4, /* malformed or non-15-bit isp_zls_pixels */
    G9R_DEPTH_ERR_DEPTH_BASE  = -5, /* misaligned, unmapped, or wrong depth.base */
    G9R_DEPTH_ERR_STRIDE      = -6, /* malformed depth.stride for AIL Z32F layout */
    G9R_DEPTH_ERR_CLEAR_NAN   = -7, /* NaN or non-canonical isp_bgobjdepth */
    G9R_DEPTH_ERR_UNSUPPORTED = -8, /* stencil, compression, layers>1, samples>1, Z16 */
    G9R_DEPTH_ERR_UAT         = -9  /* depth UAT page missing or not GPU RW */
};

/*
 * Pack HAL200 Primary Face depth bits into `original`, matching Mesa's
 * agx_ppp_hal200_depth_face_pack(AGX_CHIP_G15C, ...) verbatim:
 *   - bits 26:24 = test_enable ? compare : ALWAYS (7)
 *   - bit  21    = !(test_enable && write_enable) (inverted disable_depth_write)
 * Returns 1 on success, 0 on invalid arguments (compare > 7 or out == NULL).
 */
int g9r_depth_face_pack(uint32_t test_enable, uint32_t write_enable,
                        uint32_t compare, uint32_t original, uint32_t *out);

/* Returns 1 iff `bits` is a valid non-NaN IEEE-754 binary32 value. */
int g9r_depth_clear_bits_valid(uint32_t bits);

/*
 * Encode G15C ISP_ZLS_PIXELS matching Mesa's agx_zls_pixels(AGX_CHIP_G15C, ...)
 * and hk_drm_g17p_zls_pixels(): 15-bit pair `(w - 1) | ((h - 1) << 15)` when
 * `depth_va != 0`, or exact `0` when no depth storage is attached.
 */
uint32_t g9r_depth_zls_pixels(uint32_t width, uint32_t height, uint64_t depth_va);

/*
 * Encode G15C ZLS_CONTROL for uncompressed GPU-tiled Z32_FLOAT (bit 0 = 0).
 * Matches Mesa's agx_pack_zls_control() and agxw_g15_job.c G15 bit-0 rule.
 */
uint64_t g9r_depth_zls_control(uint32_t load_enable, uint32_t store_enable);

/*
 * Compute exact single-layer, single-sample uncompressed AIL_TILING_GPU
 * Z32_FLOAT layout matching Mesa's ail_make_miptree() and hk_g17p_zls_plane():
 *   - level0_bytes_out:    unpadded level-0 byte size
 *   - layer_stride_B_out:  16 KiB page-aligned layer size (required backing bytes)
 *   - zls_stride_out:      `((pages - 1) << 14) | 1`
 * Returns 1 on success, 0 if dimensions are out of [1..16384].
 */
int g9r_depth_z32f_layout(uint32_t width, uint32_t height,
                          uint64_t *level0_bytes_out,
                          uint64_t *layer_stride_B_out,
                          uint32_t *zls_stride_out);

/*
 * Pack all ZLS fields for a render frame into `out`. Fail-closed on invalid
 * dimensions, NaN clear depth, or insufficient depth backing capacity.
 */
int g9r_depth_pack_frame_zls(uint32_t width, uint32_t height,
                             uint64_t depth_va, uint64_t depth_buf_size,
                             const struct g9_depth_frame_state *state,
                             struct g9_depth_zls_packet *out);

/*
 * Compute the exact byte offset of pixel (x, y) inside a single-layer,
 * single-sample uncompressed AIL_TILING_GPU Z32_FLOAT depth surface of size
 * (width, height), matching Mesa's ail_get_tiled_element_B() verbatim.
 * Returns 1 on success, 0 if coordinates/dimensions are out of bounds.
 */
int g9r_depth_tiled_z32f_offset_B(uint32_t width, uint32_t height,
                                  uint32_t x, uint32_t y,
                                  uint64_t *offset_out);

/*
 * Fail-closed pre-submit ZLS validator resolving AppleAgxWddm/core
 * agxw_g15_job.c's lack of ZLS field/range validation in validate_render_cmd().
 *
 * Inspects the raw drm_asahi_cmd_render packet (payload, payload_bytes) and:
 *   - When depth.base == 0: verifies isp_zls_pixels == 0, zls_ctrl == 0,
 *     stencil == 0, depth.{comp_base,stride,comp_stride} == 0, and
 *     isp_bgobjdepth == 0x3f800000.
 *   - When depth.base != 0: requires `depth_session_enabled != 0`,
 *     layers == 1, samples == 1, DBIAS_IS_INT == 0, stencil == 0,
 *     compression == 0, zls_ctrl strictly within G9R_DEPTH_ZLS_ALLOWED_MASK
 *     (bit 0 MUST be 0!), non-NaN isp_bgobjdepth, exact G15C 15-bit
 *     isp_zls_pixels == (w-1)|((h-1)<<15), depth.base 16 KiB aligned and
 *     matching [expected_depth_va, expected_depth_va + depth_buf_size], exact
 *     AIL Z32_FLOAT stride, AND walks `mapper` via agxw_kernel_uat_translate()
 *     across every covered 16 KiB page confirming GPU RW leaf PTEs
 *     (even when z_store == 0, because agxw_g15_job.c forces Z Store in
 *     partial_zls on TVB overflow whenever depth.base != 0!).
 */
int g9r_depth_validate_render_cmd(const void *payload, uint32_t payload_bytes,
                                  struct agxw_kernel_uat_mapper *mapper,
                                  uint32_t depth_session_enabled,
                                  uint64_t expected_depth_va,
                                  uint64_t depth_buf_size);

#if defined(__cplusplus)
}
#endif

#endif /* G9_DEPTH_H */
