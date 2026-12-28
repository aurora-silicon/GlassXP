/* SPDX-License-Identifier: MIT */
#ifndef G9_RENDER_H
#define G9_RENDER_H

/*
 * Native G15C (J516c / T6031 / M3 Max / AGX3B / HAL200) hardware vertex +
 * fragment rasterization pipeline contract for Glass9x.
 *
 * Shared verbatim between:
 *   - Offline Mesa AGX G15C compiler/packer (g9_render_compiler.c)
 *   - Freestanding ARM64 VDM/PPP/PBE/UAPI encoder (g9_render_encode.c)
 *   - Freestanding ARM64 UAT/TA+FS render submitter (g9_render_submit.c)
 *   - Offline host E2E verifier + Mesa stream validators (e2e_g9_render.c)
 *
 * ZERO floating-point types appear in this header or in the freestanding
 * ARM64 translation units so --target=aarch64-windows-msvc -ffreestanding
 * emits zero _fltused references, zero FP instructions, and zero SIMD spills.
 * All IEEE-754 binary32 values cross the ABI as exact uint32_t bit patterns.
 */

#include <stddef.h>
#include <stdint.h>

#include "g9_depth.h"

#if defined(__cplusplus)
extern "C" {
#endif

/* 16 KiB Apple Silicon UAT granule. */
#define G9R_PAGE_SIZE UINT64_C(0x4000)

/* Indicates struct g9_render_draw/frame carry fixed-function Z fields. */
#define G9R_HAS_DEPTH_API 1u

/*
 * Fixed J516c 42/42 user GPU virtual address map.
 * Every span lies wholly inside AGXW_PROFILE_J516C user VA space, strictly
 * outside KMD Hole 1 [0x10_0200_0000, 0x10_8000_0000) and KMD Hole 2
 * [0x70_0000_0000, 0x71_0000_0000), with >= size alignment and unmapped
 * guard gaps around every buffer:
 *
 *   1. G9R_VDM_VA        : 0x10_0080_0000 ( 16 KiB, RW)  compact VDM/PPP/state
 *   2. G9R_DATA_VA       : 0x40_0000_0000 ( 64 KiB, RW)  uniforms/PBE/VIT/verts
 *   3. G9R_COLOR_VA      : 0x60_0000_0000 (  4 MiB, RW)  linear 2D color RT0
 *   4. G9R_USC_HELPER_VA : 0x100_0000_0000 ( 16 KiB, UX) G15C 10-core base page
 *   5. G9R_USC_CODE_VA   : 0x100_0010_0000 ( 64 KiB, UX) Ioto + AGX3B containers
 */
#define G9R_COMPACT_BASE  UINT64_C(0x1000000000)
#define G9R_VDM_VA        UINT64_C(0x1000800000)
#define G9R_VDM_SIZE      UINT64_C(0x4000)     /*  16 KiB (  1 x 16 KiB page) */

#define G9R_DATA_VA       UINT64_C(0x4000000000)
#define G9R_DATA_SIZE     UINT64_C(0x10000)    /*  64 KiB (  4 x 16 KiB pages) */

#define G9R_COLOR_VA      UINT64_C(0x6000000000)
#define G9R_COLOR_SIZE    UINT64_C(0x400000)   /*   4 MiB (256 x 16 KiB pages) */

#define G9R_USC_HELPER_VA   UINT64_C(0x10000000000)
#define G9R_USC_HELPER_SIZE UINT64_C(0x4000)   /*  16 KiB (  1 x 16 KiB page) */

#define G9R_USC_CODE_VA     UINT64_C(0x10000100000)
#define G9R_USC_CODE_SIZE   UINT64_C(0x10000)  /*  64 KiB (  4 x 16 KiB pages) */
#define G9R_USC_CODE_OFFSET UINT32_C(0x00100000)

#define G9R_TOTAL_USER_PAGES 266u

/* Compact VDM arena offsets inside G9R_VDM_VA (16 KiB). */
#define G9R_MAX_DRAWS             16u
#define G9R_VDM_INIT_PPP_OFF      0x0000u  /* 12 B W-clamp/Cull2 (64 B slot) */
#define G9R_VDM_BIND_BASE_OFF     0x0040u  /* 16 x 256 B bind+vp+varying states */
#define G9R_VDM_BIND_STRIDE       0x0100u  /* 128 + 40 + 20 = 188 B <= 256 B */
#define G9R_VDM_SELECTOR_BASE_OFF 0x1100u  /* 16 x 8 B draw-state selectors */
#define G9R_VDM_SCISSOR_BASE_OFF  0x1200u  /* 16 x 16 B scissor records */
#define G9R_VDM_DBIAS_BASE_OFF    0x1300u  /* 16 x 12 B depth-bias records */
#define G9R_VDM_OCLQRY_OFF        0x1400u  /* 256 B zeroed RW OQ scratch */
#define G9R_VDM_STREAM_OFF        0x1800u  /* 10 KiB VDM control stream */
#define G9R_VDM_STREAM_CAP        0x2800u

/* Shader data / vertex / descriptor offsets inside G9R_DATA_VA (64 KiB). */
#define G9R_VS_UNIFORM_OFF   0x0000u  /* 64 B: u64 vertex_buf_va + zero pad */
#define G9R_CLEAR_COLOR_OFF  0x0040u  /* 64 B: 4 x f32 clear RGBA + zero pad */
#define G9R_PBE_OFF          0x0080u  /* 64 B: 32 B Gen9 2D linear PBE */
#define G9R_VIT_OFF          0x0100u  /* 256 B: 64-B-aligned linked VIT */
#define G9R_VIT_MAX_BYTES    256u
#define G9R_RODATA_OFF       0x0200u  /* 512 B: 64-B-aligned promoted rodata */
#define G9R_RODATA_MAX_BYTES 512u
#define G9R_VERTEX_BUF_OFF   0x1000u  /* 60 KiB: up to 1920 vertices */
#define G9R_VERTEX_BUF_SIZE  0xF000u
#define G9R_MAX_VERTICES     (G9R_VERTEX_BUF_SIZE / 32u)

/* USC executable + Ioto offsets inside G9R_USC_CODE_VA (64 KiB). */
#define G9R_USC_VS_IOTO_OFF   0x0000u  /*  1 KiB cap, 64-B aligned */
#define G9R_USC_FS_IOTO_OFF   0x0400u  /*  1 KiB cap, 64-B aligned */
#define G9R_USC_BG_IOTO_OFF   0x0800u  /*  1 KiB cap, 64-B aligned */
#define G9R_USC_EOT_IOTO_OFF  0x0C00u  /*  1 KiB cap, 64-B aligned */
#define G9R_USC_IOTO_SLOT_CAP 0x0400u

#define G9R_USC_VS_CODE_OFF   0x1000u  /*  8 KiB cap, entry at +0x13c0 */
#define G9R_USC_VS_CODE_CAP   0x2000u
/* The game fragment program has its own larger slot after the four
 * original slots. Keep probe container offsets binary-compatible. */
#ifdef G9_GAME_SHADER
#define G9R_USC_FS_CODE_OFF   0x7000u
#define G9R_USC_FS_CODE_CAP   0x9000u
#else
#define G9R_USC_FS_CODE_OFF   0x3000u  /*  8 KiB cap, entry at +0x33c0 */
#define G9R_USC_FS_CODE_CAP   0x2000u
#endif
#define G9R_USC_BG_CODE_OFF   0x5000u  /*  4 KiB cap, entry at +0x53c0 */
#define G9R_USC_BG_CODE_CAP   0x1000u
#define G9R_USC_EOT_CODE_OFF  0x6000u  /*  4 KiB cap, entry at +0x63c0 */
#define G9R_USC_EOT_CODE_CAP  0x1000u

/* Render target dimension limits matching Glass9x GOP / 4 MiB linear RT0. */
#define G9R_MIN_WIDTH  4u
#define G9R_MAX_WIDTH  1280u
#define G9R_MIN_HEIGHT 1u
#define G9R_MAX_HEIGHT 800u

/* Canonical AGX3 G15C/HAL200 constants (grounded in Mesa cmdbuf.xml & cores). */
#define G9R_VDM_BARRIER_G15C          UINT32_C(0x21000960)
#define G9R_VDM_STREAM_TERMINATE      UINT32_C(0xc0000000)
#define G9R_VDM_STATE_UPDATE_HEADER   UINT32_C(0x4000002e)
#define G9R_VDM_BIND_TAIL_HEADER      UINT32_C(0x00000500)
#define G9R_VDM_DIRECT_DRAW_OPCODE    UINT32_C(0x61c4)
#define G9R_DRAW_STATE_SELECTOR_WORD0 UINT32_C(0x00000100)
#define G9R_VARYING_RECORD_WORD0      UINT32_C(0x10040000)

#define G9R_PPP_W_CLAMP_CULL2_GEN6    UINT32_C(0x00410000)
#define G9R_PPP_W_CLAMP_DEFAULT       UINT32_C(0x00000000)
#define G9R_PPP_CULL2_DEFAULT         UINT32_C(0x00000080)
#define G9R_PPP_FS_HEADER             UINT32_C(0x00800000)
#define G9R_PPP_OUTPUT_HEADER         UINT32_C(0x0c0a0000)
#define G9R_PPP_PRIMARY_FACE_HEADER   UINT32_C(0x010000b4)
#define G9R_PPP_SECONDARY_FACE_HEADER UINT32_C(0x02000048)
#define G9R_PPP_CULL_HEADER           UINT32_C(0x00200000)
#define G9R_PPP_VIEWPORT_GEN6_1VP     UINT32_C(0x00000c00)

#define G9R_CR_PPP_CTRL_DEFAULT       UINT32_C(0x00000202) /* w_clamp | fixed_pt=1 */
#define G9R_PPP_MULTISAMPLECTL_1X     UINT64_C(0x00000088)
#define G9R_ISP_BGOBJDEPTH_DEFAULT    UINT32_C(0x3f800000) /* 1.0f */
#define G9R_ISP_BGOBJVALS_DEFAULT     UINT32_C(0x00000300)

/* Render UAPI packet size matching drm_asahi_cmd_render / agxw_g17_uapi_cmd_render prefix. */
#define G9R_RENDER_CMD_BYTES 320u

/* Hardware primitive encodings (Mesa cmdbuf.xml enum Primitive). */
enum g9_render_primitive {
    G9R_PRIM_POINTS         = 0u,
    G9R_PRIM_LINES          = 1u,
    G9R_PRIM_LINE_STRIP     = 3u,
    G9R_PRIM_TRIANGLES      = 6u,
    G9R_PRIM_TRIANGLE_STRIP = 9u,
    G9R_PRIM_TRIANGLE_FAN   = 11u
};

/* Target pixel byte order in Gen9 linear 2D PBE (tilebuffer is RGBA8 UNORM). */
enum g9_render_pixel_format {
    G9R_FMT_BGRA8_UNORM = 0u, /* Glass9x ARGB32 little-endian [B,G,R,A] */
    G9R_FMT_RGBA8_UNORM = 1u  /* standard RGBA8 little-endian [R,G,B,A] */
};

/* Cull modes matching agx_ppp_hal200_cull_mode_pack(). */
enum g9_render_cull_mode {
    G9R_CULL_NONE  = 0u,
    G9R_CULL_FRONT = 1u,
    G9R_CULL_BACK  = 2u
};

/*
 * Vertex layout consumed verbatim by shaders/g9_raster.vert via
 * GL_EXT_buffer_reference (scalar layout, 16-byte aligned, 32 bytes/vertex).
 * All components are IEEE-754 binary32 bit patterns.
 */
struct g9_render_vertex {
    uint32_t pos_bits[4];   /* clip-space x, y, z, w */
    uint32_t color_bits[4]; /* linear RGBA [0.0..1.0] */
};

_Static_assert(sizeof(struct g9_render_vertex) == 32u, "vertex must be 32 bytes");

/*
 * Offline-compiled G15C native shader & linkage bundle produced by
 * compile_g15c_render.py / g9_render_compiler.c from real GLSL + Mesa AGX.
 */
struct g9_render_program_meta {
    uint32_t magic;                  /* G9R_BUNDLE_MAGIC */
    uint32_t version;                /* G9R_BUNDLE_VERSION */
    uint32_t uvs_size;               /* total f32 UVS outputs (e.g. 8) */
    uint32_t uvs_user_size;          /* user f32 varyings (e.g. 4) */
    uint32_t vs_osel;                /* vertex OUTPUT_SELECT word */
    uint32_t counts_32;              /* linked 32-bit varying counts */
    uint32_t counts_16;              /* linked 16-bit varying counts */
    uint32_t fs_cf_bindings;         /* VIT CF binding count */
    uint32_t fs_reads_z;             /* 1 if FS reads gl_FragCoord.z */
    uint32_t fs_fragment_control;    /* linked FRAGMENT_CONTROL word */
    uint32_t fs_early_tests;         /* 1 if early_fragment_tests */
    uint32_t fs_depth_layout;        /* agx conservative depth enum */
    uint32_t fs_disable_tri_merging; /* 1 if quad derivatives / disable */
    uint32_t vit_bytes;              /* byte length of VIT (<= G9R_VIT_MAX_BYTES) */
    uint32_t rodata_bytes;           /* byte length of promoted rodata */
    uint32_t vs_ioto_bytes;          /* byte length of VS Ioto program */
    uint32_t fs_ioto_bytes;          /* byte length of FS Ioto program */
    uint32_t bg_ioto_bytes;          /* byte length of BG Clear Ioto program */
    uint32_t eot_ioto_bytes;         /* byte length of EOT Store Ioto program */
    uint32_t tile_sample_size_B;     /* 8 for single RGBA8 RT0 */
    uint32_t tile_width_px;          /* 32 */
    uint32_t tile_height_px;         /* 32 */
    uint32_t samples;                /* 1 */
    uint64_t bg_rsrc_spec;           /* agx3_g17p_rt0_bg_resource_spec() */
    uint64_t eot_rsrc_spec;          /* AGX_IOTO_G17P_EOT_RESOURCE_SPEC (0) */
    uint32_t vdm_state_words[7];     /* pre-validated 28-byte VDM State Update */
};

#define G9R_BUNDLE_MAGIC   UINT32_C(0x47395231) /* "G9R1" */
#define G9R_BUNDLE_VERSION UINT32_C(1)

struct g9_render_program_bundle {
    struct g9_render_program_meta meta;
    const uint8_t *usc_helper_page;  /* exactly G9R_USC_HELPER_SIZE (16 KiB) */
    const uint8_t *usc_code_image;   /* exactly G9R_USC_CODE_SIZE   (64 KiB) */
    const uint8_t *vit;              /* meta.vit_bytes */
    const uint8_t *rodata;           /* meta.rodata_bytes (may be NULL if 0) */
};

/* Per-draw parameters within a frame. */
struct g9_render_draw {
    uint32_t primitive;        /* enum g9_render_primitive */
    uint32_t vertex_start;     /* first vertex in frame->vertices */
    uint32_t vertex_count;     /* number of vertices (> 0) */
    uint32_t instance_count;   /* number of instances (> 0) */
    uint32_t cull_mode;        /* enum g9_render_cull_mode */
    uint32_t front_face_ccw;   /* 0 = CW, 1 = CCW */
    uint32_t scissor_enable;   /* 0 = full frame, 1 = scissor rect */
    uint16_t scissor_min_x;
    uint16_t scissor_min_y;
    uint16_t scissor_max_x;    /* exclusive */
    uint16_t scissor_max_y;    /* exclusive */
    /* Optional custom viewport rectangle in pixels (if viewport_w == 0, uses full frame). */
    uint16_t viewport_x;
    uint16_t viewport_y;
    uint16_t viewport_w;
    uint16_t viewport_h;
    /* Optional G15C fixed-function depth test/write state (zero = disabled). */
    struct g9_depth_draw_state depth;
};

/* Complete frame description encoded into VDM/DATA buffers + 320-B render command. */
struct g9_render_frame {
    uint16_t width;                  /* [G9R_MIN_WIDTH..G9R_MAX_WIDTH] */
    uint16_t height;                 /* [G9R_MIN_HEIGHT..G9R_MAX_HEIGHT] */
    uint32_t stride_B;               /* 0 => width * 4; else >= width * 4, 16-B aligned */
    uint32_t pixel_format;           /* enum g9_render_pixel_format */
    uint32_t clear_rgba_bits[4];     /* IEEE-754 f32 R, G, B, A clear color */
    const struct g9_render_vertex *vertices;
    uint32_t vertex_count;           /* 0 allowed only when draw_count == 0 (clear-only) */
    const struct g9_render_draw *draws;
    uint32_t draw_count;             /* 0..G9R_MAX_DRAWS (0 => clear-only pass) */
    uint32_t no_vertex_clustering;   /* 1 => set AGXW_G17_RENDER_NO_VERTEX_CLUSTERING */
    /* Optional G15C GPU-tiled Z32_FLOAT ZLS state (zero = no depth backing). */
    struct g9_depth_frame_state depth;
};

/* Result codes for freestanding render encoder. */
enum g9_render_encode_result {
    G9R_ENCODE_OK             = 0,
    G9R_ENCODE_ERR_ARGUMENT   = -1,
    G9R_ENCODE_ERR_BUNDLE     = -2,
    G9R_ENCODE_ERR_DIMENSIONS = -3,
    G9R_ENCODE_ERR_STRIDE     = -4,
    G9R_ENCODE_ERR_DRAW       = -5,
    G9R_ENCODE_ERR_SCISSOR    = -6,
    G9R_ENCODE_ERR_VIEWPORT   = -7,
    G9R_ENCODE_ERR_OVERFLOW   = -8,
    G9R_ENCODE_ERR_DEPTH      = -9
};

/*
 * Pure integer IEEE-754 single-precision helpers (zero FP instructions, zero _fltused):
 *   - g9r_u32_half_to_f32_bits(n2): exact IEEE-754 binary32 for (n2 / 2.0), n2 in [0..65536].
 *   - g9r_isp_merge_upper_bits(dim): exact IEEE-754 binary32 for (1.732051f / dim),
 *     dim in [1..16384], matching Mesa hk_queue.c `fui(1.732051f / dim)` to 0 ULP.
 */
uint32_t g9r_u32_half_to_f32_bits(uint32_t twice_val);
uint32_t g9r_isp_merge_upper_bits(uint32_t dim);

/* Validate an offline-compiled program bundle against the G15C render contract. */
int g9_render_validate_bundle(const struct g9_render_program_bundle *bundle);

/*
 * Install static program images once into CPU-accessible render buffers:
 *   - usc_helper_cpu (G9R_USC_HELPER_SIZE) <- bundle->usc_helper_page
 *   - usc_code_cpu   (G9R_USC_CODE_SIZE)   <- bundle->usc_code_image
 *   - data_cpu       (G9R_DATA_SIZE)       <- VS uniform VA, linked VIT, rodata
 *   - vdm_cpu        (G9R_VDM_SIZE)        <- initial 12-B W-clamp/Cull2 PPP state
 */
int g9_render_install_program(const struct g9_render_program_bundle *bundle,
                              void *vdm_cpu, void *data_cpu,
                              void *usc_helper_cpu, void *usc_code_cpu);

/*
 * Encode one complete native G15C render frame into `vdm_cpu` and `data_cpu`,
 * writing the exact 320-byte `drm_asahi_cmd_render` / `agxw_g17_uapi_cmd_render`
 * packet to `cmd_out` (capacity >= G9R_RENDER_CMD_BYTES) and optionally returning
 * the VDM stream byte length in `*vdm_bytes_out`.
 *
 * Fail-closed: validates all inputs before mutating `cmd_out` or GPU buffers.
 */
int g9_render_encode_frame(const struct g9_render_program_meta *meta,
                           const struct g9_render_frame *frame,
                           void *vdm_cpu, void *data_cpu,
                           uint8_t cmd_out[G9R_RENDER_CMD_BYTES],
                           uint32_t *vdm_bytes_out);

#if defined(__cplusplus)
}
#endif

#endif /* G9_RENDER_H */
