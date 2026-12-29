/* SPDX-License-Identifier: MIT
 * A fixed, offline TA + fragment probe. The guest supplies no pointers,
 * shaders or commands, and the caller always shuts the GPU down afterwards.
 */
#include "g9_render_submit.h"
#include "g9_render_bundle.h"
#ifdef G9_DEPTH_PROBE
#include "g9_depth.h"
#include "g9_depth_probe.h"
#endif

void g9_hw_render_probe(void)
{
    struct g9_render_buffers b;
    struct g9_render_submit_status st;
#ifndef G9_DEPTH_PROBE
    const uint32_t one = 0x3f800000u, half = 0x3f000000u;
    const uint32_t lo = 0xbf400000u, hi = 0x3f400000u;
    struct g9_render_vertex v[3] = {
        {{lo, lo, half, one}, {one, 0, 0, one}},
        {{hi, lo, half, one}, {one, 0, 0, one}},
        {{0,  hi, half, one}, {one, 0, 0, one}},
    };
    const struct g9_render_draw d = {
        .primitive = G9R_PRIM_TRIANGLES, .vertex_count = 3, .instance_count = 1,
    };
    struct g9_render_frame f = {
        .width = 128, .height = 128, .stride_B = 512,
        .pixel_format = G9R_FMT_BGRA8_UNORM, .clear_rgba_bits = {0, 0, one, one},
        .vertices = v, .vertex_count = 3, .draws = &d, .draw_count = 1,
        .no_vertex_clustering = 1,
    };
#endif
    if (!pool.active || pool.fault || !gpu.running) return;
#define REGION(name, size) do {                                      \
        b.name##_pa = retain(size);                                   \
        if (!b.name##_pa) {                                           \
            g9_hw_log("render-alloc-failed", size, pool.used, 0);     \
            return;                                                   \
        }                                                             \
        b.name##_cpu = PTR(b.name##_pa);                              \
        memset(b.name##_cpu, 0, size);                                \
    } while (0)
    REGION(vdm, G9R_VDM_SIZE);
    REGION(data, G9R_DATA_SIZE);
    REGION(color, G9R_COLOR_SIZE);
    REGION(usc_helper, G9R_USC_HELPER_SIZE);
    REGION(usc_code, G9R_USC_CODE_SIZE);
#undef REGION
#ifdef G9_DEPTH_PROBE
    uint64_t depth_pa = retain(G9R_DEPTH_SIZE);
    if (!depth_pa || pool.fault) {
        g9_hw_log("depth-alloc-failed", G9R_DEPTH_SIZE, pool.used, 0);
        return;
    }
    void *depth = PTR(depth_pa);
    memset(depth, 0, G9R_DEPTH_SIZE);
    g9_hw_log("depth-open", pool.used, pool.ntables, 0);
    int rc = g9_render_submit_init_depth(&gpu, &jops, &b, &g9_render_compiled_bundle,
                                         depth_pa, depth);
    g9_render_submit_get_status(&st);
    g9_hw_log("depth-init", (uint32_t)rc, st.verified_pages, (uint32_t)st.last_upstream_status);
    if (rc || pool.fault || st.verified_pages != G9R_DEPTH_TOTAL_USER_PAGES) return;
    for (unsigned pass = 0; pass < G9R_DEPTH_PROBE_PASS_COUNT; ++pass) {
        struct g9_depth_probe_pass_data data;
        struct g9_depth_probe_check check = {0};
        if (!g9r_depth_probe_build_pass(pass, &data)) return;
        rc = g9_render_submit_frame(&data.frame, pass + 1);
        g9_render_submit_get_status(&st);
        g9_hw_log("depth-retire", (uint32_t)rc, st.retirements, st.last_elapsed_us);
        if (rc || st.faulted || pool.fault || st.retirements != pass + 1) {
            g9_hw_log("depth-failed", (uint32_t)st.last_upstream_status, st.last_polls, pool.fault);
            return;
        }
        barrier(NULL);
        int ok = g9r_depth_probe_verify_pass(pass, b.color_cpu, depth, 1, &check);
        g9_hw_log("depth-pixels", check.wrong_color, check.wrong_depth, check.sample_overlap_color);
        g9_hw_log("depth-z", check.sample_overlap_z, check.sample_near_only_z, check.sample_bg_z);
        if (!ok) return;
    }
    g9_hw_log("depth-pass", st.retirements, 128*128*G9R_DEPTH_PROBE_PASS_COUNT, st.verified_pages);
#else
    g9_hw_log("render-open", pool.used, pool.ntables, 0);
    int rc = g9_render_submit_init(&gpu, &jops, &b, &g9_render_compiled_bundle);
    g9_render_submit_get_status(&st);
    g9_hw_log("render-init", (uint32_t)rc, st.verified_pages, (uint32_t)st.last_upstream_status);
    if (rc || pool.fault || st.verified_pages != G9R_TOTAL_USER_PAGES) return;

    volatile const uint32_t *out = b.color_cpu;
    for (unsigned pass = 0; pass < 2; pass++) {
        uint32_t fg = pass ? 0xff0000ffu : 0xffff0000u;
        uint32_t bg = pass ? 0xffff0000u : 0xff0000ffu;
        if (pass) {
            for (unsigned i = 0; i < 3; i++) {
                v[i].color_bits[0] = 0;
                v[i].color_bits[2] = one;
            }
            f.clear_rgba_bits[0] = one;
            f.clear_rgba_bits[2] = 0;
        }
        rc = g9_render_submit_frame(&f, pass + 1);
        g9_render_submit_get_status(&st);
        g9_hw_log("render-retire", (uint32_t)rc, st.retirements, st.last_elapsed_us);
        if (rc || st.faulted || pool.fault || st.retirements != pass + 1) {
            g9_hw_log("render-failed", (uint32_t)st.last_upstream_status, st.last_polls, pool.fault);
            return;
        }
        barrier(NULL);
        /* Edges meet (16,16), (112,16), (64,112). No sample center is
         * exactly on an edge. Test the full target including the background. */
        unsigned wrong = 0;
        for (int y = 0; y < 128; y++) {
            for (int x = 0; x < 128; x++) {
                int dx = 2*x + 1 - 128;
                if (dx < 0) dx = -dx;
                int inside = y >= 16 && 2*dx < 224 - (2*y + 1);
                wrong += out[y*128+x] != (inside ? fg : bg);
            }
        }
        g9_hw_log("render-pixels", wrong, out[64*128+64], out[0]);
        if (wrong) return;
    }
    g9_hw_log("render-pass", st.retirements, 128*128*2, st.verified_pages);
#endif
}
