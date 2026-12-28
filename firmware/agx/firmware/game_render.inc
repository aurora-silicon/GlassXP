/* SPDX-License-Identifier: MIT
 * Offline G15C guest renderer. Only the BSP can produce geometry, translate
 * offsets or submit a command. The shader sees a read-only draw packet and
 * previous surface. PBE writes into a separate compact render target.
 */
#include "g9_render_submit.h"
#include "g9_render_bundle.h"
#if defined(G9_HW_TEXEL) != defined(G9_BUNDLE_FS_USES_TXF)
#error "The packet and fragment sampler profiles must agree"
#endif

_Static_assert(G9_WORDS == 24 && G9_COMMAND_OFFSET == 131096 && G9_GROUP_LIMIT == 60,
               "update the game shader for this wire format");
_Static_assert(GAME_TILE_OFFSET * 4 + sizeof(game_masks) <= G9R_GAME_PACKET_SIZE,
               "packet exceeds mapping");
_Static_assert(((G9_MAX_W + 31) / 32) * ((G9_MAX_H + 31) / 32) <= GAME_TILE_COUNT,
               "largest tile grid exceeds packet");
_Static_assert(G9_MAX_W * G9_MAX_H * 8 <= G9R_GAME_PLANES_SIZE, "planes exceed mapping");
static uint8_t *game_color;
static uint32_t game_tag;
/* Private to the BSP. Reuse the same conservative Q4 scanline planner
 * as the deferred readback path. The compact target uses a different
 * stride, so its rows cannot use the plane-to-plane resolver. */
static struct g9_dirty_spans game_dirty;
static uint64_t game_runs[G9_MAX_H];
_Static_assert(G9_MAX_W <= 64 * 32, "game row bitset width");

static int game_open(void)
{
    struct g9_render_buffers b = {0};
    struct g9_render_submit_status st;
    packet = retain(G9R_GAME_PACKET_SIZE);
    dst = retain(G9R_GAME_PLANES_SIZE);
    if (!packet || !dst) return 0;
    memset(PTR(packet), 0, G9R_GAME_PACKET_SIZE);
    memset(PTR(dst), 0, G9R_GAME_PLANES_SIZE);
#define REGION(name, size) do {                 \
        b.name##_pa = retain(size);             \
        if (!b.name##_pa) return 0;             \
        b.name##_cpu = PTR(b.name##_pa);        \
        memset(b.name##_cpu, 0, size);          \
    } while (0)
    REGION(vdm, G9R_VDM_SIZE);
    REGION(data, G9R_DATA_SIZE);
    REGION(color, G9R_COLOR_SIZE);
    REGION(usc_helper, G9R_USC_HELPER_SIZE);
    REGION(usc_code, G9R_USC_CODE_SIZE);
#undef REGION
    game_color = b.color_cpu;
    g9_hw_log("open-begin", pool.used, pool.ntables, 0);
    int rc = g9_render_submit_init_game(&gpu, &jops, &b, &g9_render_compiled_bundle,
                                       packet, PTR(packet), dst, PTR(dst));
    g9_render_submit_get_status(&st);
    g9_hw_log("open-end", (uint32_t)rc, pool.used, pool.ntables);
    if (rc || pool.fault || st.faulted || st.verified_pages != G9R_TOTAL_USER_PAGES +
        (G9R_GAME_PACKET_SIZE + G9R_GAME_PLANES_SIZE) / G9R_PAGE_SIZE) {
        g9_hw_ta("failed", (uint32_t)rc, st.verified_pages, (uint32_t)st.last_upstream_status);
        return 0;
    }
    ta_initialized = 1;
    g9_hw_batch(G9_GROUP_LIMIT);
    g9_hw_ta("init", st.verified_pages, G9R_GAME_PACKET_SIZE, G9R_GAME_PLANES_SIZE);
    return 1;
}

/* Firmware is built without floating point. The input ranges are bounded
 * by G9_POINT_BIAS and the 1280x800 render target, with nonzero divisor. */
static uint32_t game_ratio(int n, unsigned d)
{
    if (!n) return 0;
    uint64_t m = n < 0 ? -n : n, den = d;
    unsigned exp = 127;
    while (m < den) { m <<= 1; --exp; }
    while (m >= 2 * den) { den <<= 1; ++exp; }
    return (n < 0 ? 0x80000000u : 0u) |
           (((exp - 1) << 23) + (uint32_t)(((m << 23) + den / 2) / den));
}

struct game_point { int x, y; };

static int64_t game_cross(struct game_point a, struct game_point b, struct game_point c)
{
    return (int64_t)(b.x-a.x)*(c.y-a.y) - (int64_t)(b.y-a.y)*(c.x-a.x);
}

/* Expand the Q4 primitive by 1/8 pixel for conservative hardware coverage.
 * The hull of a triangle plus a square has at most seven corners. The FS
 * applies the original exact edge rule, including samples on shared edges. */
static unsigned game_hull(const unsigned *cmd, unsigned sx, unsigned sy, struct game_point *out)
{
    struct game_point p[12];
    unsigned n = 0;
    for (unsigned i = 0; i < 9; i += 3) {
        int x = (int)cmd[i] - (int)G9_POINT_BIAS - (int)sx*16;
        int y = (int)cmd[i+1] - (int)G9_POINT_BIAS - (int)sy*16;
        for (unsigned corner = 0; corner < 4; ++corner) {
            struct game_point q = {x + (corner & 1 ? 2 : -2), y + (corner & 2 ? 2 : -2)};
            unsigned j = n++;
            while (j && (p[j-1].x > q.x || (p[j-1].x == q.x && p[j-1].y > q.y))) {
                p[j] = p[j-1];
                --j;
            }
            p[j] = q;
        }
    }
    unsigned k = 0;
    for (unsigned i = 0; i < n; ++i) {
        while (k >= 2 && game_cross(out[k-2], out[k-1], p[i]) <= 0) --k;
        out[k++] = p[i];
    }
    unsigned lower = k;
    for (int i = (int)n-2; i >= 0; --i) {
        while (k > lower && game_cross(out[k-2], out[k-1], p[i]) <= 0) --k;
        out[k++] = p[i];
    }
    return k-1;
}

#define GAME_VERTICES (3u + 2u * G9_GROUP_LIMIT * 5u * 3u)
_Static_assert(GAME_VERTICES <= G9R_MAX_VERTICES, "render vertex budget");
static struct g9_render_vertex game_vertices[GAME_VERTICES];

static void game_vertex(unsigned index, int x, int y, int w, int h, int shade)
{
    const uint32_t one = 0x3f800000u;
    game_vertices[index] = (struct g9_render_vertex){
        {game_ratio(2*x - 16*w, 16*w), game_ratio(2*y - 16*h, 16*h), 0x3f000000u, one},
        {game_ratio(x, 16), game_ratio(y, 16), shade ? one : 0, one}
    };
}

static int game_render(const unsigned *v, unsigned count, unsigned w, unsigned h,
                       unsigned sx, unsigned sy, unsigned gw, unsigned gh, unsigned flags)
{
    const unsigned planes = (flags & 4) ? 2 : 1;
    const unsigned max_rows = G9R_MAX_HEIGHT / planes;
    const unsigned tw = (gw + 3u) & ~3u;
    const int rect = flags == G9_COPY_RECT || flags == G9_FILL_RECT || flags == 1024;
    if (!gw || !gh || gw > w || gh > h || sx > w-gw || sy > h-gh) return -1;
    const unsigned shift = w <= 512 ? 3u : w <= 1024 ? 4u : 5u;
    const int sparse = !rect && count > 1 && w*h > G9_READBACK_SMALL_PIXELS;
    dirty_reset(&game_dirty);
    if (!rect && w*h > G9_READBACK_SMALL_PIXELS) {
        struct g9_dirty_spans *target = &game_dirty;
        if (sparse) memset(game_runs, 0, h * sizeof(game_runs[0]));
        dirty_plan_batch(&target, 1, v, count, w, h, sparse ? game_runs : NULL, shift);
    } else {
        dirty_mark_full(&game_dirty, h);
    }
    for (unsigned done = 0; done < gh; ) {
        unsigned rows = gh-done < max_rows ? gh-done : max_rows;
        unsigned th = rows * planes;
        unsigned header[10] = {count, sx, sy+done, w, h, gw, rows, flags,
                               game_shift, game_pitch};
        memcpy(PTR(packet), header, sizeof(header));
        /* Reload uncovered samples, or shade the whole rectangle directly. */
        game_vertex(0, 0, 0, tw, th, rect);
        game_vertex(1, 32*tw, 0, tw, th, rect);
        game_vertex(2, 0, 32*th, tw, th, rect);
        unsigned nv = 3;
        for (unsigned i = 0; !rect && i < count; ++i) {
            struct game_point hull[24];
            unsigned n = game_hull(v + i*G9_WORDS, sx, sy+done, hull);
            if (n < 3 || n > 7) return -1;
            for (unsigned layer = 0; layer < planes; ++layer) {
                for (unsigned j = 2; j < n; ++j) {
                    unsigned idx[3] = {0, j-1, j};
                    for (unsigned l = 0; l < 3; ++l) {
                        struct game_point p = hull[idx[l]];
                        game_vertex(nv++, p.x, p.y + (int)(layer*rows*16), tw, th, 1);
                    }
                }
            }
        }
        const struct g9_render_draw d = {
            .primitive = G9R_PRIM_TRIANGLES, .vertex_count = nv, .instance_count = 1,
        };
        const struct g9_render_frame f = {
            .width = tw, .height = th, .stride_B = tw*4, .pixel_format = G9R_FMT_BGRA8_UNORM,
            .vertices = game_vertices, .vertex_count = nv, .draws = &d, .draw_count = 1,
            .no_vertex_clustering = 1,
        };
        if (game_tag == UINT32_MAX) return -1;
        barrier(NULL);
        uint64_t begin = counter(NULL);
        int rc = g9_render_submit_frame(&f, ++game_tag);
        struct g9_render_submit_status st;
        g9_render_submit_get_status(&st);
        if (rc || pool.fault || st.faulted || st.retirements != game_tag) {
            g9_hw_ta("failed", (uint32_t)rc, st.retirements, (uint32_t)st.last_upstream_status);
            return -1;
        }
        barrier(NULL);
        uint64_t retired = counter(NULL);
        /* Commit only retired rows. Adjacent bands never read each other's
         * destination, and the padded PBE stride never leaks into a plane. */
        unsigned copied = 0;
        if (game_dirty.full && w == gw && w == tw) {
            for (unsigned layer = 0; layer < planes; ++layer) {
                memcpy(PTR(dst) + 4*(layer*w*h + (sy+done)*w),
                       game_color + 4*layer*rows*tw, 4*w*rows);
            }
            copied = 4*w*rows*planes;
        } else for (unsigned r = 0; r < rows; ++r) {
            unsigned y = sy+done+r, lo = sx, hi = sx+gw;
            if (!game_dirty.full) {
                if (!game_dirty.hi[y]) continue;
                if (game_dirty.lo[y] > lo) lo = game_dirty.lo[y];
                if (game_dirty.hi[y] < hi) hi = game_dirty.hi[y];
                if (lo >= hi) continue;
            }
            /* The previous row interval joins distant triangles, which can
             * make an uncached copy much larger than the actual coverage.
             * Keep exact outer limits and skip whole empty runs inside. */
            uint64_t bits = sparse && !game_dirty.full ? game_runs[y] : 0;
            do {
                unsigned x = lo, end = hi;
                if (bits) {
                    unsigned first = (unsigned)__builtin_ctzll(bits);
                    uint64_t holes = ~(bits >> first);
                    unsigned next = holes ? first + (unsigned)__builtin_ctzll(holes) : 64u;
                    if (x < (first << shift)) x = first << shift;
                    if (end > (next << shift)) end = next << shift;
                    bits = next < 64u ? bits & (UINT64_MAX << next) : 0;
                    if (x >= end) continue;
                }
                for (unsigned layer = 0; layer < planes; ++layer) {
                    memcpy(PTR(dst) + 4*(layer*w*h + y*w + x),
                           game_color + 4*((layer*rows+r)*tw + x-sx), 4*(end-x));
                }
                copied += 4*(end-x)*planes;
            } while (bits);
        }
        if (flags != 1024) {
            ++ta_passes;
            ta_polls += st.last_polls;
            if (retired - begin > ta_longest) ta_longest = retired - begin;
            ta_submit_ticks += retired - begin;
            ta_copy_ticks += counter(NULL) - retired;
            ta_copy_bytes += copied;
        }
        done += rows;
    }
    if (flags != 1024) {
        ++ta_draws;
        ta_commands += count;
        if (count > 16) ++ta_wide;
        if (flags & 1u) ++ta_textures;
        if (flags & 6u) ++ta_depth;
        if (ta_draws <= 512 || ta_draws % 4096 == 0)
            g9_hw_ta("frame", ta_draws, count, flags);
    }
    return 0;
}
