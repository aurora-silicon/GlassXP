/* SPDX-License-Identifier: MIT
 * Single-owner polled G15C hardware path for the temporary J516c BSP.
 * The firmware and UAT walker can retain pointers after errors. Use one
 * non-recycling reserved pool, and never retry the boot in the same session.
 */
#include "g9_agx_platform.h"
#include <string.h>
#ifndef G9_BOOT_PROBE
#include "g9_submit.h"
#include "g9_dispatch.h"
#include "protocol.h"
#include "readback.h"
#endif

extern void g9_hw_log(const char *, uint64_t, uint64_t, uint64_t);
extern void g9_hw_delay(unsigned);
extern int g9_hw_map(uint64_t, uint64_t, unsigned);
extern int g9_hw_overlap(void *, uint64_t, uint64_t);
extern uint64_t g9_hw_reserve(uint64_t, uint64_t);

#define PAGE_BYTES UINT64_C(0x4000)
#define RETAIN_BYTES (UINT64_C(1600) << 20)
#define PLANE_BYTES (9u << 20)
#define HOST_BYTES (UINT64_C(32) << 20)
#define USER_SIZE (UINT64_C(256) << 10)

#define PTR(pa) ((uint8_t *)(uintptr_t)(pa))

static struct agxw_g17_boot gpu;
static struct agxw_g17_boot_config config;
static struct agxw_g17_boot_ops bops;
static struct agxw_g17_job_ops jops;
static struct g9_agx_j516c_resources res;
static struct {
    uint64_t base, used, cached_used, tables[1024], graph_pa[2048];
    unsigned ntables, npa;
    uint64_t last_poll;
    int started, active, fault;
} pool;

static void barrier(void *ctx)
{
    (void)ctx;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void tlbi_all(void *ctx)
{
    (void)ctx;
    __asm__ volatile("dsb sy\n\ttlbi vmalle1os\n\tdsb sy\n\tisb" ::: "memory");
}

static void tlbi_asid(void *ctx, uint32_t asid)
{
    (void)ctx;
    uint64_t value = (uint64_t)(asid & 0xffffu) << 48;
    __asm__ volatile("dsb sy\n\ttlbi aside1os, %0\n\tdsb sy\n\tisb" :: "r"(value) : "memory");
}

static uint64_t counter(void *ctx)
{
    uint64_t v;
    (void)ctx;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static void delay(void *ctx, uint32_t us)
{
    (void)ctx;
    g9_hw_delay(us);
}

static void clean(void *ctx, const void *p, size_t n)
{
    /* g9_hw_reserve verifies this whole DMA interval as Normal NC after
     * writing back and invalidating its previous mapping. The CPU-only
     * tail and all external buffers still need ordinary cache maintenance. */
    uintptr_t addr = (uintptr_t)p;
    if (pool.active && pool.base && addr >= pool.base &&
        n <= RETAIN_BYTES && addr - pool.base <= RETAIN_BYTES - n) {
        barrier(ctx);
        return;
    }
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uintptr_t step = (uintptr_t)4 << ((ctr >> 16) & 15u);
    uintptr_t end = (uintptr_t)p + n;
    for (uintptr_t v = (uintptr_t)p & ~(step-1); v < end; v += step)
        __asm__ volatile("dc cvac, %0" :: "r"(v) : "memory");
    barrier(ctx);
}

static uintptr_t reg_pa(uint32_t win, uint32_t offset, uint32_t bytes)
{
    const struct g9_agx_phys_range *range = win == AGXW_G17_WINDOW_SGX ?
        &res.sgx_mmio : &res.asc_mmio;
    if ((win != AGXW_G17_WINDOW_SGX && win != AGXW_G17_WINDOW_GFX) ||
        (offset & (bytes-1)) || (uint64_t)offset + bytes > range->size) {
        pool.fault = 1;
        return 0;
    }
    return (uintptr_t)(range->base + offset);
}

#define IO(bits, type) \
static type read##bits(void *ctx, uint32_t win, uint32_t off) { \
    uintptr_t p = reg_pa(win, off, sizeof(type)); \
    barrier(ctx); type result = p ? *(volatile type *)p : 0; barrier(ctx); return result; \
} \
static void write##bits(void *ctx, uint32_t win, uint32_t off, type val) { \
    uintptr_t p = reg_pa(win, off, sizeof(type)); \
    barrier(ctx); if (p) *(volatile type *)p = val; barrier(ctx); \
}
IO(32, uint32_t)
IO(64, uint64_t)

static uint64_t retain(uint64_t n)
{
    if (!pool.base || !n || n > RETAIN_BYTES - pool.used) return 0;
    uint64_t pa = pool.base + pool.used;
    pool.used += (n + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    return pa;
}

static int dma(void *ctx, uint32_t role, uint8_t ep, uint64_t bytes, uint64_t *pa)
{
    (void)ctx; (void)role; (void)ep;
    if (!pa || bytes > (16u << 20)) return -1;
    *pa = retain(bytes);
    return *pa ? 0 : -1;
}

static int32_t table_alloc(void *ctx, uint32_t level, struct agxw_kernel_uat_page *out)
{
    (void)ctx; (void)level;
    if (!out || pool.ntables >= sizeof(pool.tables)/sizeof(pool.tables[0])) return -1;
    uint64_t p = retain(PAGE_BYTES);
    if (!p) return -1;
    pool.tables[pool.ntables++] = p;
    *out = (struct agxw_kernel_uat_page){p,p,p};
    return 0;
}

static void table_release(void *ctx, const struct agxw_kernel_uat_page *page)
{
    (void)ctx; (void)page; /* Permanently retained by the firmware session. */
}

static int32_t resolve(void *ctx, uint64_t pa, struct agxw_kernel_uat_page *out)
{
    (void)ctx;
    if (!out || !pa || (pa & (PAGE_BYTES-1))) return -1;
    /* The boot graph temporarily points upper L1[2] at iBoot's shared
     * L2. It predates the allocator. Accept only the two validated table
     * regions, never the other iBoot objects or arbitrary physical RAM. */
    if ((pa >= res.shared_l2.physical && pa-res.shared_l2.physical < res.shared_l2.size) ||
        (pa >= res.pagetables.physical && pa-res.pagetables.physical < res.pagetables.size)) {
        *out = (struct agxw_kernel_uat_page){pa,pa,pa};
        return 0;
    }
    for (unsigned i = 0; i < pool.ntables; ++i) {
        if (pool.tables[i] == pa) {
            *out = (struct agxw_kernel_uat_page){pa,pa,pa};
            return 0;
        }
    }
    return -1;
}

static int32_t table_read(void *ctx, const struct agxw_kernel_uat_page *page,
                          uint32_t off, uint64_t *out)
{
    if (!page || !page->cpu_cookie || !out || (off & 7) || off > PAGE_BYTES-8) return -1;
    barrier(ctx);
    *out = *(volatile uint64_t *)(PTR(page->cpu_cookie) + off);
    return 0;
}

static int32_t table_write(void *ctx, const struct agxw_kernel_uat_page *page,
                           uint32_t off, uint64_t value)
{
    if (!page || !page->cpu_cookie || (off & 7) || off > PAGE_BYTES-8) return -1;
    uint8_t *p = PTR(page->cpu_cookie) + off;
    *(volatile uint64_t *)p = value;
    clean(ctx, p, 8);
    return 0;
}

static int graph_alloc(void *ctx, uint32_t id, uint32_t pages, struct agxw_g17_buffer *buf)
{
    (void)ctx; (void)id;
    if (!buf || !pages || pages > sizeof(pool.graph_pa)/sizeof(pool.graph_pa[0])-pool.npa)
        return -1;
    uint64_t pa = retain(pages * PAGE_BYTES);
    if (!pa) return -1;
    uint64_t *list = &pool.graph_pa[pool.npa];
    for (uint32_t i=0; i<pages; ++i) list[i] = pa + i*PAGE_BYTES;
    pool.npa += pages;
    buf->cpu = PTR(pa);
    buf->pages = list;
    buf->cookie = pa;
    buf->page_count = pages;
    return 0;
}

static int graph_release(void *ctx, struct agxw_g17_buffer *buf)
{
    (void)ctx; (void)buf;
    return -1;
}

static int graph_sync(void *ctx, const struct agxw_g17_buffer *buf)
{
    if (!buf || !buf->cpu) return -1;
    clean(ctx, buf->cpu, buf->page_count * PAGE_BYTES);
    return 0;
}

static int job_alloc(void *ctx, uint32_t purpose, uint64_t n, struct agxw_g17_job_memory *mem)
{
    (void)ctx;
    if (!mem || !n || (n & (PAGE_BYTES-1))) return -1;
    uint64_t pa;
    if (purpose == AGXW_G17_JOB_MEM_HOST) {
        if (n > HOST_BYTES - pool.cached_used) return -1;
        pa = pool.base + RETAIN_BYTES + pool.cached_used;
        pool.cached_used += n;
    } else {
        pa = retain(n);
    }
    if (!pa) return -1;
    mem->physical = pa;
    mem->cpu = PTR(pa);
    mem->bytes = n;
    return 0;
}

static int physical_read(void *ctx, uint64_t pa, void *out, uint32_t n)
{
    if (!out || !n || n > 48 || pa < pool.base || n > pool.used ||
        pa - pool.base > pool.used - n || (pa & (PAGE_BYTES-1)) + n > PAGE_BYTES)
        return -1;
    barrier(ctx);
    memcpy(out,PTR(pa),n);
    return 0;
}

#ifdef G9_GAME_RENDER
extern void g9_hw_ta(const char *, uint64_t, uint64_t, uint64_t);
extern void g9_hw_batch(unsigned);
extern void g9_hw_queue_stats(uint64_t, uint64_t, uint64_t, uint64_t);
static uint64_t ta_commands, ta_wide, ta_polls, ta_longest;
extern void g9_hw_timing(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
static uint64_t ta_passes, ta_submit_ticks, ta_copy_ticks, ta_copy_bytes;
static uint32_t ta_initialized, ta_draws, ta_textures, ta_depth;
#endif

void g9_hw_stop(void)
{
    if (!pool.active) return;
#ifdef G9_GAME_RENDER
    if (ta_initialized) {
        g9_hw_queue_stats(ta_commands, ta_wide, ta_polls, ta_longest);
        g9_hw_timing(ta_passes, ta_submit_ticks, ta_copy_ticks, ta_copy_bytes, config.counter_hz);
        g9_hw_ta("close", ta_draws, ta_textures, ta_depth);
    }
#endif
    struct agxw_g17_gpu_off_result result = {0};
    pool.active = 0;
    int rc = agxw_g15_boot_gpu_off(&gpu, &result);
    g9_hw_log("power-off", (uint32_t)rc, result.step, result.control[0]);
}

void g9_hw_idle(void)
{
    if (!pool.active) return;
    uint64_t now = counter(NULL);
    if (now - pool.last_poll < config.counter_hz/100) return;
    pool.last_poll = now;
    int rc = agxw_g15_boot_poll(&gpu);
    if (rc || pool.fault) {
        g9_hw_log("poll-error", (uint32_t)rc, gpu.trace.failed_stage, gpu.trace.detail);
        g9_hw_stop();
    }
}

static int known_image(const uint8_t *text, uint64_t minor)
{
    if (minor != 41 && minor != 60) return 0;
    if (agxw_g17_fw_text_is_v27_3(text,AGXW_G15C_TEXT_SIZE) != (minor==60)) return 0;
    uint32_t off;
    memcpy(&off,text+0x20c,4);
    if (off > AGXW_G15C_TEXT_SIZE-128 || memcmp(text+0x204,"uuid",4) || text[0x208]!=5) return 0;
    for (unsigned i=0; i<116 && text[off+i]; i++)
        if (!memcmp(text+off+i,minor==41 ? "-3514.41." : "-3514.60.",9)) return 1;
    return 0;
}

#ifdef G9_BOOT_PROBE
/* The CPU-only guest still needs its planes after the probe powers off.
 * Reserve the first part of the cached tail before any queue allocation.
 * Never place the 9 MiB backing array in the decompressed firmware volume. */
static void *probe_planes;

void *g9_probe_storage(unsigned size)
{
    return size <= PLANE_BYTES ? probe_planes : NULL;
}
#endif

int g9_hw_start(const uint64_t *r)
{
    if (pool.started || !r || r[0]!=0x6031 || r[1]!=0x46) return -1;
    pool.started = 1;
    res.chip_id = (uint32_t)r[0];
    res.board_id = (uint32_t)r[1];
    res.sgx_mmio = (struct g9_agx_phys_range){r[2],r[3]};
    res.asc_mmio = (struct g9_agx_phys_range){r[4],r[5]};
    struct agxw_g17_memory_region *regions[] = {&res.handoff,&res.ttbs,&res.pagetables,
        &res.shared_l2,&res.gfx_text,&res.gfx_data,&res.gfx_shared_ro};
    for (unsigned i=0; i<7; i++) {
        uint64_t pa = r[6+i*2];
        *regions[i]=(struct agxw_g17_memory_region){pa,r[7+i*2],i<5? PTR(pa):NULL};
    }
    int rc = g9_agx_j516c_validate_resources(&res,g9_hw_overlap,NULL);
    if (rc) {
        g9_hw_log("resources", (uint32_t)rc, r[3], r[5]);
        return -1;
    }
    if (g9_hw_map(r[2],r[3],1) || g9_hw_map(r[4],r[5],1) ||
        g9_hw_map(r[14],r[15],0)) return -1;
    if (!known_image(res.gfx_text.cpu,r[20])) {
        g9_hw_log("unsupported-rtkit",0,0,0);
        return -1;
    }
    for (unsigned i=0; i<4; i++)
        if (g9_hw_map(regions[i]->physical,regions[i]->size,2)) return -1;
    pool.base = g9_hw_reserve(RETAIN_BYTES+HOST_BYTES,HOST_BYTES);
    if (!pool.base) {
        g9_hw_log("reserve-failed", RETAIN_BYTES,0,0);
        return -1;
    }
    for (unsigned i=0; i<7; i++) {
        uint64_t p = regions[i]->physical;
        if (p < pool.base+RETAIN_BYTES+HOST_BYTES && p+regions[i]->size > pool.base) return -1;
    }
    bops = (struct agxw_g17_boot_ops){
        .context=&pool, .read32=read32, .write32=write32, .read64=read64, .write64=write64,
        .sleep_us=delay, .stall_us=delay, .counter=counter, .barrier=barrier,
        .tlbi_all=tlbi_all, .tlbi_asid=tlbi_asid, .alloc_dma=dma, .clean_poc=clean
    };
    struct agxw_kernel_uat_ops uat={&pool, table_alloc, table_release, table_read, table_write, tlbi_all, resolve};
    struct agxw_g17_ops graph={&pool,graph_alloc,graph_release,graph_sync};
    struct agxw_kernel_uat_page root;
    if (table_alloc(NULL,0,&root)) return -1;
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    rc = g9_agx_j516c_init_boot_config(&res,NULL,NULL,&bops,&root,&uat,&graph,hz,&config);
    g9_hw_log("boot-config", (uint32_t)rc, hz, config.fw_v27_3);
    if (rc) return -1;
    jops=(struct agxw_g17_job_ops){.context=&pool,.allocate=job_alloc,
          .flags=AGXW_G17_JOB_ZEROED,.read_physical=physical_read};
    rc=agxw_g15_boot_run(&gpu,&bops,&config);
    if (rc || !gpu.running || pool.fault) {
        g9_hw_log("boot-state",gpu.trace.id_version,gpu.trace.total_cores,(uint32_t)gpu.trace.uat_status);
        g9_hw_log("boot-failed",(uint32_t)rc,gpu.trace.failed_stage,gpu.trace.detail);
        /* No shutdown write on a busy or unrecognized device. Past cold
         * admission the physical GPU belongs to this firmware session. */
        if (gpu.trace.failed_stage >= AGXW_G17_STAGE_UAT_PREPARE || gpu.running) {
            pool.active=1;
            g9_hw_stop();
        }
        return -1;
    }
    pool.active=1;
#ifdef G9_BOOT_PROBE
    if (pool.cached_used || PLANE_BYTES > HOST_BYTES) {
        g9_hw_stop();
        return -1;
    }
    pool.cached_used = PLANE_BYTES;
    probe_planes = PTR(pool.base + RETAIN_BYTES);
#endif
    g9_hw_log("rtkit-running",gpu.trace.id_version,gpu.trace.total_cores,pool.used);
    return 0;
}

#ifndef G9_BOOT_PROBE
/* Only g9_hw_start can set active, after the T6031 / board 46 gate,
 * G15C resource and firmware checks, and RTKit startup. */
unsigned g9_hw_adapter(void)
{
    return pool.active ? G9_T6031 : 0;
}

/* Fixed, page-aligned CPU-only slots precede the job allocator. Reserve
 * both before opening the queue so a later guest restart can reuse them. */
/* Depth, upload, bound texture and a 1280 x 800 front buffer. */
/* The BSP submits one job at a time. The last completed destination and
 * read-only texels remain mapped until the next submission. Comparison and
 * desktop paths always read back the full surface. GPU-only jobs keep the
 * latest planes in dst until a CPU consumer or alias needs them. */
_Static_assert(G9_MAX_W <= UINT16_MAX && G9_MAX_H <= UINT16_MAX,
               "16-bit dirty-span coordinates");

struct g9_dirty_spans {
    uint8_t dirty;
    uint8_t full;
    uint16_t min_y;
    uint16_t max_y;
    uint16_t full_rows;
    uint16_t lo[G9_MAX_H];
    uint16_t hi[G9_MAX_H];
};

static void dirty_reset(struct g9_dirty_spans *d)
{
    if (d->dirty && !d->full && d->min_y < d->max_y)
        memset(d->hi + d->min_y, 0, (size_t)(d->max_y - d->min_y) * sizeof(d->hi[0]));
    d->dirty = 0;
    d->full = 0;
    d->min_y = G9_MAX_H;
    d->max_y = 0;
    d->full_rows = 0;
}

static void dirty_mark_full(struct g9_dirty_spans *d, unsigned h)
{
    if (d->full) return;
    if (d->dirty && d->min_y < d->max_y)
        memset(d->hi + d->min_y, 0, (size_t)(d->max_y - d->min_y) * sizeof(d->hi[0]));
    d->dirty = 1;
    d->full = 1;
    d->min_y = 0;
    d->max_y = (uint16_t)h;
    d->full_rows = (uint16_t)h;
}

static void dirty_add_row(struct g9_dirty_spans *d, unsigned y,
                          unsigned xl, unsigned xr, unsigned w, unsigned h)
{
    if (d->full || y >= h || xl >= xr) return;
    if (xr > w) xr = w;
    if (xl >= xr) return;
    if (!d->dirty) {
        d->dirty = 1;
        d->min_y = (uint16_t)y;
        d->max_y = (uint16_t)(y + 1u);
    } else {
        if (y < d->min_y) d->min_y = (uint16_t)y;
        if (y + 1u > d->max_y) d->max_y = (uint16_t)(y + 1u);
    }
    uint16_t prev_hi = d->hi[y];
    if (!prev_hi) {
        d->lo[y] = (uint16_t)xl;
        d->hi[y] = (uint16_t)xr;
        if (xl == 0u && xr == w && ++d->full_rows == h)
            dirty_mark_full(d, h);
    } else {
        int was_full = (d->lo[y] == 0u && prev_hi == w);
        if (xl < d->lo[y]) d->lo[y] = (uint16_t)xl;
        if (xr > prev_hi) d->hi[y] = (uint16_t)xr;
        if (!was_full && d->lo[y] == 0u && d->hi[y] == w && ++d->full_rows == h)
            dirty_mark_full(d, h);
    }
}

/* Optional subranges are only used when committing a compact game target.
 * The deferred readback and clear paths need just the outer row bounds. */
static void dirty_plan_batch(struct g9_dirty_spans **targets, unsigned ntargets,
                             const unsigned *v, unsigned count, unsigned w, unsigned h,
                             uint64_t *runs, unsigned shift)
{
    struct g9_dirty_spans *active[4];
    unsigned nactive = 0;
    for (unsigned i = 0; i < ntargets && i < 4u; ++i)
        if (targets[i] && !targets[i]->full) active[nactive++] = targets[i];
    if (!nactive) return;

    for (unsigned k = 0; k < count; ++k) {
        unsigned remaining = 0;
        for (unsigned i = 0; i < nactive; ++i)
            if (!active[i]->full) active[remaining++] = active[i];
        nactive = remaining;
        if (!nactive) return;

        struct g9_readback_plan plan = g9_readback_plan_build(v + k * G9_WORDS, w, h);
        if (plan.mode == G9_READBACK_EMPTY) continue;
        if (plan.mode == G9_READBACK_FULL) {
            for (unsigned i = 0; i < nactive; ++i) dirty_mark_full(active[i], h);
            return;
        }
        if (plan.mode == G9_READBACK_RECT) {
            if (plan.left == 0u && plan.right == w &&
                plan.top == 0u && plan.bottom == h) {
                for (unsigned i = 0; i < nactive; ++i) dirty_mark_full(active[i], h);
                return;
            }
            for (uint32_t y = plan.top; y < plan.bottom; ++y)
                for (unsigned i = 0; i < nactive; ++i)
                    dirty_add_row(active[i], y, plan.left, plan.right, w, h);
            continue;
        }
        for (uint32_t y = plan.top; y < plan.bottom; ++y) {
            uint32_t xl = 0u, xr = 0u;
            if (!g9_readback_tri_step_row(&plan, &xl, &xr)) continue;
            if (runs) {
                unsigned first = xl >> shift, last = (xr - 1u) >> shift;
                runs[y] |= (UINT64_MAX << first) & (UINT64_MAX >> (63u - last));
            }
            for (unsigned i = 0; i < nactive; ++i)
                dirty_add_row(active[i], y, xl, xr, w, h);
        }
    }
}

static void dirty_mark_batch(struct g9_dirty_spans **targets, unsigned ntargets,
                             const unsigned *v, unsigned count, unsigned w, unsigned h)
{
    dirty_plan_batch(targets, ntargets, v, count, w, h, NULL, 0);
}

static uint64_t dirty_resolve_plane(struct g9_dirty_spans *d,
                                    const uint8_t *src_raw,
                                    unsigned *dst_cpu,
                                    unsigned w, unsigned h)
{
    if (!d->dirty) return 0;
    uint64_t copied = 0;
    if (d->full) {
        size_t bytes = (size_t)w * h * sizeof(*dst_cpu);
        memcpy(dst_cpu, src_raw, bytes);
        copied = bytes;
    } else {
        uint32_t run_start = 0u, run_end = 0u;
        for (unsigned y = d->min_y; y < d->max_y; ++y) {
            uint16_t xr = d->hi[y];
            if (!xr) continue;
            uint32_t s0 = y * w + d->lo[y];
            uint32_t s1 = y * w + xr;
            if (run_start == run_end) {
                run_start = s0;
                run_end = s1;
            } else if (s0 - run_end <= G9_READBACK_COALESCE_GAP) {
                run_end = s1;
            } else {
                size_t off = (size_t)run_start * sizeof(*dst_cpu);
                size_t bytes = (size_t)(run_end - run_start) * sizeof(*dst_cpu);
                memcpy(dst_cpu + run_start, src_raw + off, bytes);
                copied += bytes;
                run_start = s0;
                run_end = s1;
            }
        }
        if (run_start < run_end) {
            size_t off = (size_t)run_start * sizeof(*dst_cpu);
            size_t bytes = (size_t)(run_end - run_start) * sizeof(*dst_cpu);
            memcpy(dst_cpu + run_start, src_raw + off, bytes);
            copied += bytes;
        }
    }
    dirty_reset(d);
    return copied;
}

static void fill_words_wc(void *dst_raw, unsigned value, size_t count)
{
    uint32_t *p32 = (uint32_t *)dst_raw;
    if (count && ((uintptr_t)p32 & 4u)) {
        *p32++ = value;
        --count;
    }
    uint64_t pair = ((uint64_t)value << 32) | (uint64_t)value;
    uint64_t *p64 = (uint64_t *)p32;
    size_t pairs = count >> 1;
#ifdef __clang__
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    while (pairs >= 4u) {
        p64[0] = pair;
        p64[1] = pair;
        p64[2] = pair;
        p64[3] = pair;
        p64 += 4;
        pairs -= 4u;
    }
#ifdef __clang__
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    while (pairs--) *p64++ = pair;
    if (count & 1u) *(uint32_t *)p64 = value;
}

static uint32_t dirty_fill_plane_wc(struct g9_dirty_spans *d,
                                    uint8_t *dst_raw,
                                    unsigned value,
                                    unsigned w, unsigned h)
{
    if (!d->dirty) return 0u;
    uint32_t written = 0u;
    if (d->full) {
        uint32_t n = w * h;
        fill_words_wc(dst_raw, value, n);
        written = n;
    } else {
        uint32_t run_start = 0u, run_end = 0u;
        for (unsigned y = d->min_y; y < d->max_y; ++y) {
            uint16_t xr = d->hi[y];
            if (!xr) continue;
            uint32_t s0 = y * w + d->lo[y];
            uint32_t s1 = y * w + xr;
            if (run_start == run_end) {
                run_start = s0;
                run_end = s1;
            } else if (s0 - run_end <= G9_READBACK_COALESCE_GAP) {
                run_end = s1;
            } else {
                uint32_t len = run_end - run_start;
                fill_words_wc(dst_raw + (size_t)run_start * 4u, value, len);
                written += len;
                run_start = s0;
                run_end = s1;
            }
        }
        if (run_start < run_end) {
            uint32_t len = run_end - run_start;
            fill_words_wc(dst_raw + (size_t)run_start * 4u, value, len);
            written += len;
        }
    }
    dirty_reset(d);
    return written;
}

static int copy_and_probe_uniform(void *dst_raw, const unsigned *src,
                                  uint32_t n, unsigned *out_val)
{
    uint32_t v0 = src[0];
    uint32_t *d32 = (uint32_t *)dst_raw;
    const uint32_t *s32 = src;
    uint64_t diff = 0u;
    uint32_t i = 0u;
    if ((((uintptr_t)d32 | (uintptr_t)s32) & 7u) == 0u) {
        uint64_t pair = ((uint64_t)v0 << 32) | (uint64_t)v0;
        uint64_t *d64 = (uint64_t *)d32;
        const uint64_t *s64 = (const uint64_t *)s32;
        uint32_t pairs = n >> 1;
        uint32_t k = 0u;
#ifdef __clang__
#pragma clang loop vectorize(disable) unroll(disable)
#endif
        for (; k + 1u < pairs; k += 2u) {
            uint64_t w0 = s64[k];
            uint64_t w1 = s64[k + 1u];
            d64[k] = w0;
            d64[k + 1u] = w1;
            diff |= (w0 ^ pair) | (w1 ^ pair);
        }
        if (k < pairs) {
            uint64_t w0 = s64[k];
            d64[k] = w0;
            diff |= w0 ^ pair;
        }
        i = pairs << 1;
    }
#ifdef __clang__
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    for (; i < n; ++i) {
        uint32_t w = s32[i];
        d32[i] = w;
        diff |= (uint64_t)(w ^ v0);
    }
    *out_val = v0;
    return diff == 0u;
}

static struct {
    unsigned color, depth, texture, width, height, texture_words, texture_clobbered;
    unsigned *color_ptr, *depth_ptr;
    const unsigned *texture_ptr;
    unsigned color_clear_pending, depth_clear_pending;
    unsigned color_base_valid, depth_base_valid;
    unsigned color_base_val, depth_base_val;
    struct g9_dirty_spans color_readback, depth_readback;
    struct g9_dirty_spans color_gpu_mod, depth_gpu_mod;
    uint64_t target_bytes_saved, texture_bytes_saved;
} resident;

static struct g9_dirty_spans check_color, check_depth;

extern void g9_hw_reuse(unsigned, uint64_t, uint64_t);

static void invalidate_all(void)
{
    resident.color = resident.depth = resident.texture = 0;
    resident.width = resident.height = 0;
    resident.texture_words = resident.texture_clobbered = 0;
    resident.color_clear_pending = resident.depth_clear_pending = 0;
    resident.color_base_valid = resident.depth_base_valid = 0;
    resident.color_base_val = resident.depth_base_val = 0;
    dirty_reset(&resident.color_readback);
    dirty_reset(&resident.depth_readback);
    dirty_reset(&resident.color_gpu_mod);
    dirty_reset(&resident.depth_gpu_mod);
    resident.color_ptr = resident.depth_ptr = NULL;
    resident.texture_ptr = NULL;
}

#ifndef G9_GAME_RENDER
static uint64_t arena, usc;
#endif
static uint64_t packet, dst;
static uint64_t commands_drawn, group_jobs, resolved_bytes, submit_ticks;
#ifdef G9_GAME_RENDER
void g9_hw_profile(uint64_t *draw, uint64_t *submit, uint64_t *copy)
{
    *draw = submit_ticks;
    *submit = ta_submit_ticks;
    *copy = ta_copy_ticks;
}
#endif
extern void g9_hw_stats(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

static void resolve_planes(int need_depth)
{
    if (resident.color_readback.dirty)
        resolved_bytes += dirty_resolve_plane(&resident.color_readback, PTR(dst),
                                              resident.color_ptr, resident.width, resident.height);
    if (need_depth && resident.depth_readback.dirty) {
        size_t offset = (size_t)resident.width * resident.height * sizeof(unsigned);
        resolved_bytes += dirty_resolve_plane(&resident.depth_readback, PTR(dst) + offset,
                                              resident.depth_ptr, resident.width, resident.height);
    }
}

void g9_hw_cpu_write(unsigned command)
{
    switch (command) {
    case G9_READ:
    case G9_SHOW:
        resolve_planes(0);
        break;
    case G9_CLEAR:
        dirty_reset(&resident.color_readback);
        resident.color_clear_pending = 1;
        break;
    case G9_Z_CLEAR:
        dirty_reset(&resident.depth_readback);
        resident.depth_clear_pending = 1;
        break;
    case G9_BIND:
        resident.texture = 0;
        resident.texture_words = 0;
        resident.texture_clobbered = 0;
        break;
    default:
        invalidate_all();
        break;
    }
}

#define REF_BYTES (9u << 20)
void *g9_hw_planes(unsigned size)
{
    if (!pool.active || size > PLANE_BYTES) return NULL;
    /* Called on every OPEN and before the aliasing VGA palette job. */
    invalidate_all();
    if (!pool.cached_used) pool.cached_used = PLANE_BYTES + REF_BYTES;
    return PTR(pool.base + RETAIN_BYTES);
}
void *g9_hw_reference(unsigned size)
{
    if (!pool.active || size > REF_BYTES || !pool.cached_used) return NULL;
    return PTR(pool.base + RETAIN_BYTES + PLANE_BYTES);
}

static uint32_t generation, draws, desktop_frames;
#ifndef G9_GAME_RENDER
static _Alignas(64) uint8_t payload[4096];
#endif

/* The only GPU-accessible data from Windows are validated attributes, texels and the
 * bounded surface contents. The shader, USC/CDM streams and addresses never
 * come from the guest. No second submission before the first has retired. */
#ifdef G9_GAME_RENDER
/* The full 1280 x 800 surface needs 1,000 tiles at 32 x 32. Smaller
 * windows can use finer bins without growing the GPU mapping. */
#define GAME_TILE_COUNT 1280u
#define GAME_TILE_OFFSET (G9_COMMAND_OFFSET + G9_GROUP_LIMIT * G9_WORDS)
static uint32_t game_masks[GAME_TILE_COUNT][2];
static unsigned game_shift, game_pitch;
#endif

/* Dispatch the union of conservative pixel-center Q4 bounds for non-empty
 * commands. The hardware grid can be smaller than the logical color/depth
 * stride passed to the shader. */
static void bounds(const unsigned *v, unsigned count, unsigned w, unsigned h,
                   unsigned *header, unsigned *gw, unsigned *gh)
{
    if (v[9] == G9_FILL_RECT || v[9] == G9_COPY_RECT) {
        header[1] = v[0]; header[2] = v[1];
        *gw = v[2]; *gh = v[3];
        return;
    }
    uint32_t lo_x = w, lo_y = h, hi_x = 0u, hi_y = 0u;
#ifdef G9_GAME_RENDER
    unsigned tiles = 0;
    if (count > 1) {
        for (game_shift = 3; game_shift <= 5; ++game_shift) {
            unsigned pad = (1u << game_shift) - 1u;
            game_pitch = (w + pad) >> game_shift;
            tiles = game_pitch * ((h + pad) >> game_shift);
            if (tiles <= GAME_TILE_COUNT) break;
        }
        memset(game_masks, 0, tiles * sizeof(game_masks[0]));
    }
#endif
    for (unsigned k = 0u; k < count; ++k) {
        const unsigned *cmd = v + k * G9_WORDS;
        int32_t ax[3], ay[3];
        for (unsigned i = 0u; i < 3u; ++i) {
            ax[i] = (int32_t)cmd[3u * i] - (int32_t)G9_POINT_BIAS;
            ay[i] = (int32_t)cmd[3u * i + 1u] - (int32_t)G9_POINT_BIAS;
        }
        int64_t area = ((int64_t)ax[1] - (int64_t)ax[0]) * ((int64_t)ay[2] - (int64_t)ay[0]) -
                       ((int64_t)ay[1] - (int64_t)ay[0]) * ((int64_t)ax[2] - (int64_t)ax[0]);
        if (area == 0) continue;
        int32_t min_qx = ax[0], max_qx = ax[0];
        int32_t min_qy = ay[0], max_qy = ay[0];
        for (unsigned i = 1u; i < 3u; ++i) {
            if (ax[i] < min_qx) min_qx = ax[i];
            if (ax[i] > max_qx) max_qx = ax[i];
            if (ay[i] < min_qy) min_qy = ay[i];
            if (ay[i] > max_qy) max_qy = ay[i];
        }
        if (max_qx < 8 || max_qy < 8) continue;
        uint32_t left = (min_qx <= 8) ? 0u : (uint32_t)((min_qx + 7) >> 4);
        uint32_t right = (uint32_t)((max_qx + 8) >> 4);
        uint32_t top = (min_qy <= 8) ? 0u : (uint32_t)((min_qy + 7) >> 4);
        uint32_t bottom = (uint32_t)((max_qy + 8) >> 4);
        if (left >= w || top >= h) continue;
        if (right > w) right = w;
        if (bottom > h) bottom = h;
        if (left >= right || top >= bottom) continue;
#ifdef G9_GAME_RENDER
        if (count > 1) {
            for (unsigned y = top >> game_shift; y <= (bottom-1u) >> game_shift; ++y)
                for (unsigned x = left >> game_shift; x <= (right-1u) >> game_shift; ++x)
                    game_masks[y * game_pitch + x][k >> 5] |= 1u << (k & 31u);
        }
#endif
        if (left < lo_x) lo_x = left;
        if (right > hi_x) hi_x = right;
        if (top < lo_y) lo_y = top;
        if (bottom > hi_y) hi_y = bottom;
    }
#ifdef G9_GAME_RENDER
    if (tiles)
        memcpy(PTR(packet) + GAME_TILE_OFFSET * 4, game_masks, tiles * sizeof(game_masks[0]));
#endif
    if (lo_x >= hi_x || lo_y >= hi_y) {
        /* Entirely clipped or degenerate. Still retire under the normal tag. */
        header[1] = 0u; header[2] = 0u;
        *gw = 1u; *gh = 1u;
        return;
    }
    header[1] = lo_x; header[2] = lo_y;
    *gw = hi_x - lo_x; *gh = hi_y - lo_y;
}

#ifdef G9_GAME_RENDER
#include "game_render.inc"
#endif

static int render(const unsigned *v, unsigned count, unsigned w, unsigned h, unsigned *pixels,
               unsigned *depth, const unsigned *image,
               const unsigned *expected, const unsigned *expected_z, const unsigned *palette)
{
    if (!pool.active || pool.fault || !gpu.running || !v || !pixels || (!palette && !depth) || !image ||
        !w || !h || w>1280 || h>800 || generation==UINT32_MAX) return 0;
    if (!count || count > G9_GROUP_LIMIT) return 0;
    unsigned n = w*h, flags = v[9], words = 0;
    if (count > 1 && (palette || flags==G9_COPY_RECT || flags==G9_FILL_RECT)) return 0;
    if (palette) {
        if (flags!=1024 || w!=640 || h!=480) return 0;
    } else if (flags==G9_COPY_RECT || flags==G9_FILL_RECT) {
        if (!v[2] || !v[3] || v[2]>w || v[3]>h || v[0]>w-v[2] || v[1]>h-v[3]) return 0;
        if (flags==G9_COPY_RECT) {
            if (v[2]>G9_TILE || v[3]>G9_TILE) return 0;
            words=v[2]*v[3];
        }
    } else {
        if (!G9_VALID_DRAW_FLAGS(flags)) return 0;
        unsigned levels = 0;
        if (flags & 1u) {
            if (!G9_FITS_IMAGE(v[19],v[20])) return 0;
            words = flags & G9_MIP_LINEAR ? G9ChainWords(v[19],v[20],&levels) : v[19]*v[20];
            if (!words) return 0;
        }
        for (unsigned k=0; k<count; ++k) {
            const unsigned *cmd = v + G9_WORDS*k;
            if (cmd[9] != flags || ((flags & 1u) &&
                (cmd[19] != v[19] || cmd[20] != v[20]))) return 0;
            for (unsigned i=0; i<9; i+=3)
                if (cmd[i] >= 2*G9_POINT_BIAS || cmd[i+1] >= 2*G9_POINT_BIAS) return 0;
            for (unsigned i=10; i<19; i+=3)
                if (cmd[i]>65535u || cmd[i+1]>65536u || cmd[i+2]>65536u) return 0;
            if ((flags & G9_MIP_LINEAR) && !G9_VALID_MIP(cmd+21,levels)) return 0;
            if (flags & G9_EFFECTS)
                for (unsigned i=21; i<24; ++i)
                    if (!G9_VALID_FX(flags,cmd[i])) return 0;
        }
    }
    if (expected && !expected_z && !palette) return 0;
#ifdef G9_GAME_RENDER
    if (!packet && !game_open()) goto fail;
#else
    uint32_t bytes = sizeof(payload);
    if (!arena) {
        arena=retain(USER_SIZE);
        usc=retain(USER_SIZE);
        packet=retain(G9_PACKET_SIZE);
        dst=retain(G9_DST_SIZE);
        if (!arena || !usc || !packet || !dst) goto fail;
        g9_hw_log("open-begin", pool.used, pool.ntables, 0);
        int rc=g9_submit_init(&gpu,&jops,arena,usc,packet,dst);
        g9_hw_log("open-end",(uint32_t)rc,pool.used,pool.ntables);
        if (rc || pool.fault) goto fail;
        g9_install_program(PTR(usc));
    }
#endif
    unsigned header[3] = {count,0,0}, gw=w, gh=h;
    if (!palette) bounds(v,count,w,h,header,&gw,&gh);
    memcpy(PTR(packet), header, sizeof(header));
    memcpy(PTR(packet)+G9_COMMAND_OFFSET*4, v, count*G9_WORDS*sizeof(*v));
    int full_rect_overwrite = (!palette && count == 1u &&
        (flags == G9_FILL_RECT || flags == G9_COPY_RECT) &&
        v[0] == 0u && v[1] == 0u && v[2] == w && v[3] == h);
    if (palette) {
        memcpy(PTR(packet)+G9_WORDS*4, palette, 64);
        memcpy(PTR(packet)+G9_WORDS*4+64, image, 0x40000);
    } else {
        if ((resident.width || resident.height) &&
            (resident.width != w || resident.height != h)) {
            if (resident.color_readback.dirty || resident.depth_readback.dirty) goto fail;
            invalidate_all();
        }
        if ((resident.color_readback.dirty && resident.color_ptr != pixels) ||
            (resident.depth_readback.dirty && resident.depth_ptr != depth)) goto fail;
        if (resident.color && resident.color_ptr != pixels) {
            resident.color = 0;
            resident.color_base_valid = 0;
            resident.color_clear_pending = 0;
            dirty_reset(&resident.color_gpu_mod);
        }
        if (resident.depth && resident.depth_ptr != depth) {
            resident.depth = 0;
            resident.depth_base_valid = 0;
            resident.depth_clear_pending = 0;
            dirty_reset(&resident.depth_gpu_mod);
        }
        if (words) {
            /* COPY_RECT uses transient upload data at the start of the texel slot.
             * Track the clobbered prefix so a later textured draw repairs only
             * overwritten words instead of re-uploading an intact large image. */
            if (flags == G9_COPY_RECT) {
                memcpy(PTR(packet)+G9_WORDS*4, image, (size_t)words*4u);
                if (resident.texture) {
                    if (words >= resident.texture_words) {
                        resident.texture = 0;
                        resident.texture_words = 0;
                        resident.texture_clobbered = 0;
                    } else if (words > resident.texture_clobbered) {
                        resident.texture_clobbered = words;
                    }
                }
            } else if (!resident.texture || resident.texture_ptr != image) {
                memcpy(PTR(packet)+G9_WORDS*4, image, (size_t)words*4u);
                resident.texture_words = words;
                resident.texture_clobbered = 0;
            } else {
                unsigned uploaded = 0;
                if (resident.texture_clobbered) {
                    unsigned repair = resident.texture_clobbered < words ?
                        resident.texture_clobbered : words;
                    memcpy(PTR(packet)+G9_WORDS*4, image, (size_t)repair*4u);
                    uploaded += repair;
                    if (repair < resident.texture_clobbered)
                        resident.texture_words = words;
                    resident.texture_clobbered = 0;
                }
                if (words > resident.texture_words) {
                    unsigned tail = words - resident.texture_words;
                    memcpy(PTR(packet)+(G9_WORDS+resident.texture_words)*4u,
                           image+resident.texture_words, (size_t)tail*4u);
                    uploaded += tail;
                    resident.texture_words = words;
                }
                resident.texture_bytes_saved += (uint64_t)(words - uploaded) * 4u;
            }
        }
        if (full_rect_overwrite) {
            resident.color_clear_pending = 0;
            resident.target_bytes_saved += (uint64_t)n * 4u;
        } else if (resident.color_clear_pending) {
            uint32_t clear_val = pixels[0];
            if (resident.color && resident.color_base_valid &&
                resident.color_base_val == clear_val) {
                uint32_t written = dirty_fill_plane_wc(&resident.color_gpu_mod,
                                                       PTR(dst), clear_val, w, h);
                resident.target_bytes_saved += (uint64_t)(n - written) * 4u;
            } else {
                fill_words_wc(PTR(dst), clear_val, n);
                dirty_reset(&resident.color_gpu_mod);
                resident.color_base_valid = 1;
                resident.color_base_val = clear_val;
            }
            resident.color_clear_pending = 0;
        } else if (!resident.color) {
            unsigned base_val = 0;
            resident.color_base_valid = (unsigned)copy_and_probe_uniform(
                PTR(dst), pixels, n, &base_val);
            resident.color_base_val = base_val;
            dirty_reset(&resident.color_gpu_mod);
        } else {
            resident.target_bytes_saved += (uint64_t)n * 4u;
        }
        if (flags & 6u) {
            if (resident.depth_clear_pending) {
                uint32_t clear_z = depth[0];
                if (resident.depth && resident.depth_base_valid &&
                    resident.depth_base_val == clear_z) {
                    uint32_t written = dirty_fill_plane_wc(&resident.depth_gpu_mod,
                                                           PTR(dst) + (size_t)n * 4u,
                                                           clear_z, w, h);
                    resident.target_bytes_saved += (uint64_t)(n - written) * 4u;
                } else {
                    fill_words_wc(PTR(dst) + (size_t)n * 4u, clear_z, n);
                    dirty_reset(&resident.depth_gpu_mod);
                    resident.depth_base_valid = 1;
                    resident.depth_base_val = clear_z;
                }
                resident.depth_clear_pending = 0;
            } else if (!resident.depth) {
                unsigned base_z = 0;
                resident.depth_base_valid = (unsigned)copy_and_probe_uniform(
                    PTR(dst) + (size_t)n * 4u, depth, n, &base_z);
                resident.depth_base_val = base_z;
                dirty_reset(&resident.depth_gpu_mod);
            } else {
                resident.target_bytes_saved += (uint64_t)n * 4u;
            }
        }
    }
#ifdef G9_GAME_RENDER
    int rc;
#else
    int rc=g9_dispatch(PTR(arena),w,h,gw,gh,payload,&bytes);
    if (rc || !bytes || bytes>sizeof(payload)) {
        g9_hw_log("encode-failed",(uint32_t)rc,w,h);
        goto fail;
    }
#endif
    barrier(NULL);
    uint32_t tag=++generation;
    unsigned draw = palette ? 0 : ++draws;
    /* The optional GL 1.1 mask and logic-op tests emit per-pixel repairs.
     * Preserve a bounded full trace on the comparison build only. */
    unsigned trace = draw && draw <= (expected ? 4096u : 512u);
    if (trace) {
        g9_hw_log("submit",draw,w,h);
        g9_hw_log("state",draw,flags,words);
    }
    uint64_t start=counter(NULL);
#ifdef G9_GAME_RENDER
    rc=game_render(v,count,w,h,header[1],header[2],gw,gh,flags);
#else
    rc=g9_submit_compute(payload,bytes,tag);
#endif
    barrier(NULL);
    if (rc || pool.fault) {
        g9_hw_log("submit-failed",tag,(uint32_t)rc,gpu.trace.detail);
        goto fail;
    }
    uint64_t elapsed=counter(NULL)-start;
    if (trace) g9_hw_log("retired",draw,elapsed,config.counter_hz);
    if (expected) {
        volatile uint32_t *data=(volatile uint32_t *)PTR(dst);
        uint32_t changed=0;
        for (unsigned i=0; i<n; ++i) {
            uint32_t pixel=data[i];
            if (pixel!=expected[i]) {
                g9_hw_log("mismatch",tag,i,0);
                goto fail;
            }
            if ((flags & 6u) && data[n+i]!=expected_z[i]) {
                g9_hw_log("z-mismatch",tag,i,((uint64_t)data[n+i]<<32)|expected_z[i]);
                goto fail;
            }
            changed += pixel!=pixels[i];
        }
        /* Compare the deferred-resolve span copy as well as every hardware word.
         * A missing span must fail here, before a subsequent clear can hide it.
         * Keep the normal full readback for the comparison profile below. */
        if (!palette) {
            dirty_reset(&check_color);
            if (flags & 4u) dirty_reset(&check_depth);
            struct g9_dirty_spans *ctargets[4];
            unsigned cnt = 0;
            ctargets[cnt++] = &check_color;
            if (flags & 4u) ctargets[cnt++] = &check_depth;
            dirty_mark_batch(ctargets, cnt, v, count, w, h);
            (void)dirty_resolve_plane(&check_color, PTR(dst), pixels, w, h);
            if (flags & 4u)
                (void)dirty_resolve_plane(&check_depth, PTR(dst) + (size_t)n * 4u, depth, w, h);
            if (memcmp(pixels,expected,(size_t)n*4u) ||
                ((flags & 4u) && memcmp(depth,expected_z,(size_t)n*4u))) {
                g9_hw_log("mismatch",tag,n,0);
                goto fail;
            }
        }
        if (trace) g9_hw_log("matched",draw,n,changed);
    }
    if (!palette) {
        resident.width = w;
        resident.height = h;
        resident.color = 1;
        resident.color_ptr = pixels;
        if (flags & 6u) {
            resident.depth = 1;
            resident.depth_ptr = depth;
        }
        if (flags & 1u) {
            resident.texture = 1;
            resident.texture_ptr = image;
        }
        if (full_rect_overwrite) {
            if (flags == G9_FILL_RECT) {
                resident.color_base_valid = 1;
                resident.color_base_val = v[4] | 0xff000000u;
            } else {
                resident.color_base_valid = 0;
            }
            dirty_reset(&resident.color_gpu_mod);
        }
        if (trace && !(draw % 64))
            g9_hw_reuse(draw,resident.target_bytes_saved,resident.texture_bytes_saved);
    }
    if (palette && (++desktop_frames<=4 || !(desktop_frames%128)))
        g9_hw_log(expected ? "desktop-checked" : "desktop",desktop_frames,tag,elapsed);
    if (expected || palette) {
        memcpy(pixels,PTR(dst),n*sizeof(*pixels));
        if (flags & 4u) memcpy(depth,PTR(dst)+n*4,n*4);
        if (!palette && !full_rect_overwrite) {
            struct g9_dirty_spans *targets[4];
            unsigned nt = 0;
            if (resident.color_base_valid) targets[nt++] = &resident.color_gpu_mod;
            if ((flags & 4u) && resident.depth_base_valid) targets[nt++] = &resident.depth_gpu_mod;
            if (nt) dirty_mark_batch(targets, nt, v, count, w, h);
        }
    } else {
        if (full_rect_overwrite) {
            dirty_mark_full(&resident.color_readback, h);
        } else {
            struct g9_dirty_spans *targets[4];
            unsigned nt = 0;
            targets[nt++] = &resident.color_readback;
            if (resident.color_base_valid) targets[nt++] = &resident.color_gpu_mod;
            if (flags & 4u) {
                targets[nt++] = &resident.depth_readback;
                if (resident.depth_base_valid) targets[nt++] = &resident.depth_gpu_mod;
            }
            dirty_mark_batch(targets, nt, v, count, w, h);
        }
    }
    if (!palette) {
        commands_drawn += count;
        submit_ticks += elapsed;
        if (count > 1) ++group_jobs;
        if (draw <= 4 || (draw & (draw-1u)) == 0)
            g9_hw_stats(draw,commands_drawn,group_jobs,resolved_bytes,submit_ticks);
    }
    return 1;
fail:
    invalidate_all();
    g9_hw_stop();
    return 0;
}

int g9_hw_draw(const unsigned *v, unsigned count, unsigned w, unsigned h, unsigned *pixels,
               unsigned *depth, const unsigned *image,
               const unsigned *expected, const unsigned *expected_z)
{
    return render(v,count,w,h,pixels,depth,image,expected,expected_z,NULL);
}

/* Only CSM's planar VGA path can call this. No palette, guest addresses,
 * screen contents or pixel hashes are ever reported over the serial port. */
int g9_hw_desktop(const unsigned char *vram, const unsigned *palette,
                  unsigned *out, int check)
{
    static const unsigned cmd[G9_WORDS] = { [9] = 1024 };
    if (!palette || !pool.active || pool.fault || !gpu.running) return 0;
    /* The VGA conversion reuses dst for a different target. */
    resolve_planes(1);
    if (!g9_hw_planes(PLANE_BYTES)) return 0;
    return render(cmd,1,640,480,out,NULL,(const unsigned *)vram,check?out:NULL,NULL,palette);
}
#endif

#ifdef G9_RENDER_PROBE
#include "render_probe.inc"
#endif
