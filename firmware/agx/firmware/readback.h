/* SPDX-License-Identifier: MIT
 * Conservative post-retirement GPU-only readback spans for J516c G15C.
 *
 * Used after proven hardware retirement and a full memory barrier. The
 * comparison profile also verifies this copy against its reference. Matches the Q4
 * rasterization bounds of triangle.cl and raster.h conservatively (inclusive
 * edge >= 0) so every pixel written by the GPU kernel is guaranteed to be
 * copied from write-combined output memory back into CPU-owned color (and
 * active depth) planes. Falls back to full-surface readback on small targets
 * or uncertain bounds.
 */
#ifndef G9_AGX_FIRMWARE_READBACK_H
#define G9_AGX_FIRMWARE_READBACK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef G9_POINT_BIAS
#include "protocol.h"
#endif

_Static_assert(sizeof(unsigned) == 4u, "32-bit G9R1 words");

/* Targets <= 32 KiB color (2 x 16 KiB UAT pages, e.g. 64x64 and 96x64)
 * always use a single full-surface copy rather than per-row spans. */
#define G9_READBACK_SMALL_PIXELS 8192u

/* Merge adjacent row spans separated by at most one 128-byte M3 cache line
 * (32 pixels) so near-full-width rects and wide triangle tops collapse into
 * contiguous bursts without extra memcpy calls. */
#define G9_READBACK_COALESCE_GAP 32u

enum g9_readback_mode {
    G9_READBACK_FULL = 0,
    G9_READBACK_EMPTY = 1,
    G9_READBACK_RECT = 2,
    G9_READBACK_TRIANGLE = 3
};

struct g9_readback_edge {
    int64_t eval;
    int64_t step_y;
    int32_t dy;
};

struct g9_readback_plan {
    enum g9_readback_mode mode;
    uint32_t left;
    uint32_t right;
    uint32_t top;
    uint32_t bottom;
    struct g9_readback_edge edges[3];
};

static inline void g9_readback_copy_span(const uint8_t *dst_raw,
                                         unsigned *pixels,
                                         unsigned *depth,
                                         uint32_t n,
                                         int copy_depth,
                                         uint32_t start,
                                         uint32_t end)
{
    size_t off = (size_t)start * sizeof(*pixels);
    size_t bytes = (size_t)(end - start) * sizeof(*pixels);
    memcpy(pixels + start, dst_raw + off, bytes);
    if (copy_depth)
        memcpy(depth + start, dst_raw + (size_t)n * sizeof(*pixels) + off, bytes);
}

static inline void g9_readback_init_edge(struct g9_readback_edge *e,
                                         int32_t ux, int32_t uy,
                                         int32_t vx, int32_t vy,
                                         int64_t py0)
{
    int64_t dx = (int64_t)vx - (int64_t)ux;
    int64_t dy = (int64_t)vy - (int64_t)uy;
    e->eval = dx * (py0 - (int64_t)uy) - dy * (INT64_C(8) - (int64_t)ux);
    e->step_y = dx * INT64_C(16);
    e->dy = (int32_t)dy;
}

static inline struct g9_readback_plan g9_readback_plan_build(const unsigned *v,
                                                             uint32_t w,
                                                             uint32_t h)
{
    struct g9_readback_plan plan;
    plan.mode = G9_READBACK_FULL;
    plan.left = 0u;
    plan.right = w;
    plan.top = 0u;
    plan.bottom = h;
    for (unsigned i = 0u; i < 3u; ++i) {
        plan.edges[i].eval = 0;
        plan.edges[i].step_y = 0;
        plan.edges[i].dy = 0;
    }

    if (!v || !w || !h || w > G9_MAX_W || h > G9_MAX_H)
        return plan;

    uint32_t n = w * h;
    if (n <= G9_READBACK_SMALL_PIXELS)
        return plan;

    unsigned flags = v[9];
    if (flags == G9_FILL_RECT || flags == G9_COPY_RECT) {
        uint32_t rx = v[0], ry = v[1], rw = v[2], rh = v[3];
        if (!rw || !rh || rw > w || rh > h || rx > w - rw || ry > h - rh ||
            (flags & 4u))
            return plan;
        plan.mode = G9_READBACK_RECT;
        plan.left = rx;
        plan.right = rx + rw;
        plan.top = ry;
        plan.bottom = ry + rh;
        return plan;
    }

    if (!G9_VALID_DRAW_FLAGS(flags))
        return plan;

    int32_t ax[3], ay[3];
    for (unsigned i = 0u; i < 3u; ++i) {
        unsigned px = v[3u * i];
        unsigned py = v[3u * i + 1u];
        if (px >= 2u * G9_POINT_BIAS || py >= 2u * G9_POINT_BIAS)
            return plan; /* Uncertain Q4 bounds -> full conservative fallback. */
        ax[i] = (int32_t)px - (int32_t)G9_POINT_BIAS;
        ay[i] = (int32_t)py - (int32_t)G9_POINT_BIAS;
    }

    /* Signed 64-bit double-area, matching triangle.cl and raster.h. */
    int64_t area = ((int64_t)ax[1] - (int64_t)ax[0]) * ((int64_t)ay[2] - (int64_t)ay[0]) -
                   ((int64_t)ay[1] - (int64_t)ay[0]) * ((int64_t)ax[2] - (int64_t)ax[0]);
    if (area == 0) {
        plan.mode = G9_READBACK_EMPTY;
        return plan;
    }
    if (area < 0) {
        int32_t tx = ax[0]; ax[0] = ax[1]; ax[1] = tx;
        int32_t ty = ay[0]; ay[0] = ay[1]; ay[1] = ty;
    }

    int32_t min_qx = ax[0], max_qx = ax[0];
    int32_t min_qy = ay[0], max_qy = ay[0];
    for (unsigned i = 1u; i < 3u; ++i) {
        if (ax[i] < min_qx) min_qx = ax[i];
        if (ax[i] > max_qx) max_qx = ax[i];
        if (ay[i] < min_qy) min_qy = ay[i];
        if (ay[i] > max_qy) max_qy = ay[i];
    }

    /* Pixel centers lie at (16*x + 8, 16*y + 8) for x in [0, w), y in [0, h). */
    if (max_qx < 8 || max_qy < 8) {
        plan.mode = G9_READBACK_EMPTY;
        return plan;
    }

    uint32_t left   = (min_qx <= 8) ? 0u : (uint32_t)((min_qx + 7) >> 4);
    uint32_t right  = (uint32_t)((max_qx + 8) >> 4);
    uint32_t top    = (min_qy <= 8) ? 0u : (uint32_t)((min_qy + 7) >> 4);
    uint32_t bottom = (uint32_t)((max_qy + 8) >> 4);
    if (left >= w || top >= h) {
        plan.mode = G9_READBACK_EMPTY;
        return plan;
    }
    if (right > w)  right = w;
    if (bottom > h) bottom = h;
    if (left >= right || top >= bottom) {
        plan.mode = G9_READBACK_EMPTY;
        return plan;
    }

    int64_t py0 = (int64_t)top * INT64_C(16) + INT64_C(8);
    g9_readback_init_edge(&plan.edges[0], ax[1], ay[1], ax[2], ay[2], py0);
    g9_readback_init_edge(&plan.edges[1], ax[2], ay[2], ax[0], ay[0], py0);
    g9_readback_init_edge(&plan.edges[2], ax[0], ay[0], ax[1], ay[1], py0);

    plan.mode = G9_READBACK_TRIANGLE;
    plan.left = left;
    plan.right = right;
    plan.top = top;
    plan.bottom = bottom;
    return plan;
}

/* Compute conservative inclusive [xl, xr) span for the current scanline and
 * unconditionally advance all three edge evaluators to the next scanline. */
static inline int g9_readback_tri_step_row(struct g9_readback_plan *plan,
                                           uint32_t *out_xl,
                                           uint32_t *out_xr)
{
    uint32_t xl = plan->left;
    uint32_t xr = plan->right;
    for (unsigned k = 0u; k < 3u; ++k) {
        struct g9_readback_edge *e = &plan->edges[k];
        int64_t ev = e->eval;
        int32_t dy = e->dy;
        e->eval = ev + e->step_y;
        if (xl >= xr)
            continue;
        if (dy == 0) {
            if (ev < 0)
                xl = xr;
        } else if (dy > 0) {
            if (ev < 0) {
                xl = xr;
            } else {
                uint64_t d = (uint64_t)(uint32_t)dy << 4;
                uint64_t lim = (uint64_t)ev / d + UINT64_C(1);
                if (lim < (uint64_t)xr)
                    xr = (uint32_t)lim;
            }
        } else {
            if (ev < 0) {
                uint64_t d = (uint64_t)(uint32_t)(-dy) << 4;
                uint64_t num = (uint64_t)(-ev);
                uint64_t lim = (num + d - UINT64_C(1)) / d;
                if (lim >= (uint64_t)xr)
                    xl = xr;
                else if (lim > (uint64_t)xl)
                    xl = (uint32_t)lim;
            }
        }
    }
    *out_xl = xl;
    *out_xr = xr;
    return xl < xr;
}

static inline void g9_readback_gpu_only(const unsigned *v,
                                        uint32_t w,
                                        uint32_t h,
                                        const uint8_t *dst_raw,
                                        unsigned *pixels,
                                        unsigned *depth)
{
    if (!dst_raw || !pixels || !w || !h || w > G9_MAX_W || h > G9_MAX_H)
        return;

    uint32_t n = w * h;
    unsigned flags = v ? v[9] : 0u;
    int copy_depth = ((flags & 4u) != 0u) && (depth != NULL);

    struct g9_readback_plan plan = g9_readback_plan_build(v, w, h);
    if (plan.mode == G9_READBACK_EMPTY)
        return;

    if (plan.mode == G9_READBACK_FULL) {
        g9_readback_copy_span(dst_raw, pixels, depth, n, copy_depth, 0u, n);
        return;
    }

    if (plan.mode == G9_READBACK_RECT) {
        uint32_t rx = plan.left;
        uint32_t rw = plan.right - plan.left;
        uint32_t ry = plan.top;
        uint32_t rh = plan.bottom - plan.top;
        if (rh == 1u) {
            uint32_t start = ry * w + rx;
            g9_readback_copy_span(dst_raw, pixels, depth, n, 0, start, start + rw);
        } else if (w - rw <= G9_READBACK_COALESCE_GAP) {
            uint32_t start = ry * w + rx;
            uint32_t end = (ry + rh - 1u) * w + rx + rw;
            g9_readback_copy_span(dst_raw, pixels, depth, n, 0, start, end);
        } else {
            for (uint32_t y = ry; y < plan.bottom; ++y) {
                uint32_t start = y * w + rx;
                g9_readback_copy_span(dst_raw, pixels, depth, n, 0, start, start + rw);
            }
        }
        return;
    }

    uint32_t run_start = 0u, run_end = 0u;
    for (uint32_t y = plan.top; y < plan.bottom; ++y) {
        uint32_t xl = 0u, xr = 0u;
        if (!g9_readback_tri_step_row(&plan, &xl, &xr))
            continue;
        uint32_t s0 = y * w + xl;
        uint32_t s1 = y * w + xr;
        if (run_start == run_end) {
            run_start = s0;
            run_end = s1;
        } else if (s0 - run_end <= G9_READBACK_COALESCE_GAP) {
            run_end = s1;
        } else {
            g9_readback_copy_span(dst_raw, pixels, depth, n, copy_depth, run_start, run_end);
            run_start = s0;
            run_end = s1;
        }
    }
    if (run_start < run_end)
        g9_readback_copy_span(dst_raw, pixels, depth, n, copy_depth, run_start, run_end);
}

#endif /* G9_AGX_FIRMWARE_READBACK_H */
