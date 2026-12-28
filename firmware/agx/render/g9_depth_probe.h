/* SPDX-License-Identifier: MIT */
#ifndef G9_DEPTH_PROBE_H
#define G9_DEPTH_PROBE_H

/*
 * Explicit opt-in 3-pass G15C fixed-function Z hardware occlusion probe for
 * Glass9x (128x128 BGRA8 color + GPU-tiled Z32_FLOAT ZLS backing):
 *
 *   Pass 0 (LESS occlusion, Z clear 1.0f, Z store):
 *     Draw 0: Near upright triangle A at z = 0.25f (RED,   LESS + Z-write)
 *     Draw 1: Far inverted triangle B at z = 0.75f (GREEN, LESS + Z-write)
 *     -> Overlap diamond stays RED (hardware LESS rejects far over near);
 *        far-only tips become GREEN; background is BLUE.
 *     -> GPU-tiled Z32F stores 0.25f in A, 0.75f in B\A, 1.0f in bg.
 *
 *   Pass 1 (ALWAYS control, Z clear 1.0f, Z store):
 *     Identical geometry & draw order (Near RED first, Far GREEN second),
 *     both with compare = ALWAYS + Z-write.
 *     -> Overlap diamond becomes GREEN (far overwrites near);
 *        near-only tips remain RED; background is BLUE.
 *     -> GPU-tiled Z32F stores 0.75f in B (incl. overlap), 0.25f in A\B,
 *        1.0f in bg.
 *
 *   Pass 2 (Cross-pass ZLS load + LESS, trap Z clear 0.0f, no Z write):
 *     Single full-target triangle at z = 0.50f (YELLOW, LESS, no Z-write),
 *     with z_load = 1, z_store = 0, isp_bgobjdepth = 0.0f (fail-trap if
 *     hardware ignored z_load = 1!).
 *     -> Near-only tips (loaded Z = 0.25f < 0.50f) stay BLUE (occluded);
 *        overlap & far-only (loaded Z = 0.75f) and bg (1.0f) become YELLOW.
 *
 * Every edge of triangles A and B stays >= 0.5 px from every pixel center
 * (128x128: 2304 overlap, 2304 near-only, 2304 far-only, 9472 bg), so there
 * is zero tie-breaking ambiguity.
 *
 * Pure freestanding C11, zero floating-point types/instructions, zero _fltused.
 */

#include <stddef.h>
#include <stdint.h>

#include "g9_render.h"
#include "g9_depth.h"

#if defined(__cplusplus)
extern "C" {
#endif

#define G9R_DEPTH_PROBE_WIDTH      128u
#define G9R_DEPTH_PROBE_HEIGHT     128u
#define G9R_DEPTH_PROBE_STRIDE_B   (G9R_DEPTH_PROBE_WIDTH * 4u)
#define G9R_DEPTH_PROBE_PIXELS     (G9R_DEPTH_PROBE_WIDTH * G9R_DEPTH_PROBE_HEIGHT)
#define G9R_DEPTH_PROBE_PASS_COUNT 3u

/* Exact BGRA8 little-endian colors (0xAARRGGBB). */
#define G9R_DEPTH_PROBE_RED    UINT32_C(0xffff0000)
#define G9R_DEPTH_PROBE_GREEN  UINT32_C(0xff00ff00)
#define G9R_DEPTH_PROBE_BLUE   UINT32_C(0xff0000ff)
#define G9R_DEPTH_PROBE_YELLOW UINT32_C(0xffffff00)

/* Region pixel counts for 128x128 Star-of-David geometry. */
#define G9R_DEPTH_PROBE_OVERLAP_PIXELS   2304u
#define G9R_DEPTH_PROBE_NEAR_ONLY_PIXELS 2304u
#define G9R_DEPTH_PROBE_FAR_ONLY_PIXELS  2304u
#define G9R_DEPTH_PROBE_BG_PIXELS        9472u

enum g9_depth_probe_pass {
    G9R_DEPTH_PROBE_PASS_LESS   = 0u,
    G9R_DEPTH_PROBE_PASS_ALWAYS = 1u,
    G9R_DEPTH_PROBE_PASS_ZLOAD  = 2u
};

/* Caller-owned backing storage for one prepared probe pass (no heap/stack bloat). */
struct g9_depth_probe_pass_data {
    struct g9_render_vertex vertices[6];
    struct g9_render_draw   draws[2];
    struct g9_render_frame  frame;
};

/* Detailed pixel & tiled-Z verification summary for one probe pass. */
struct g9_depth_probe_check {
    uint32_t wrong_color;
    uint32_t wrong_depth;
    uint32_t sample_overlap_color;
    uint32_t sample_near_only_color;
    uint32_t sample_far_only_color;
    uint32_t sample_bg_color;
    uint32_t sample_overlap_z;
    uint32_t sample_near_only_z;
    uint32_t sample_far_only_z;
    uint32_t sample_bg_z;
};

/* Exact tie-break-free integer coverage predicates for 128x128 probe triangles. */
int g9r_depth_probe_in_tri_a(uint32_t x, uint32_t y);
int g9r_depth_probe_in_tri_b(uint32_t x, uint32_t y);

/* Expected BGRA8 color and Z32_FLOAT bits at pixel (x, y) for `pass`. */
uint32_t g9r_depth_probe_expected_color(uint32_t pass, uint32_t x, uint32_t y);
uint32_t g9r_depth_probe_expected_z32f(uint32_t pass, uint32_t x, uint32_t y);

/*
 * Populate `out` for probe pass `pass` (0 = LESS, 1 = ALWAYS, 2 = ZLOAD).
 * Returns 1 on success, 0 on invalid pass or NULL pointer.
 */
int g9r_depth_probe_build_pass(uint32_t pass,
                               struct g9_depth_probe_pass_data *out);

/*
 * Verify all 16,384 linear BGRA8 color pixels and (when `depth_cpu != NULL`
 * and `check_depth != 0`) all 16,384 GPU-tiled Z32_FLOAT words for `pass`.
 * Returns 1 if wrong_color == 0 && wrong_depth == 0, else 0.
 */
int g9r_depth_probe_verify_pass(uint32_t pass,
                                const volatile uint32_t *color_cpu,
                                const volatile uint8_t *depth_cpu,
                                uint32_t check_depth,
                                struct g9_depth_probe_check *out);

#if defined(__cplusplus)
}
#endif

#endif /* G9_DEPTH_PROBE_H */
