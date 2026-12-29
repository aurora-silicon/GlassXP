/* SPDX-License-Identifier: MIT
 * Portable Glass DCP session on the AuroraCsm BSP. Only the J516c
 * iBoot -> Aura BGRA shadow handoff is supported. No CPU control writes.
 */
#include "AppleDisplayDirectSessionCore.h"
#include "../../drivers/AppleDart/AppleDartT8110HandoffMmioCore.h"
#include "../../drivers/AppleDart/AppleDartT8110DomainCore.h"
#include <string.h>

extern int g9_hw_map(uint64_t, uint64_t, unsigned);
extern uint64_t g9_hw_reserve(uint64_t, uint64_t);
extern int g9_panel_overlap(void *, uint64_t, uint64_t);
extern void g9_hw_delay(unsigned);
extern void g9_panel_log(const char *, uint64_t, uint64_t, uint64_t);
#define LOG g9_panel_log
#define BOARD (&asi_dcp_board_j516c)
#define PAGE UINT64_C(0x4000)
#define HEAP (64u << 20)
#define ASC (ASI_J516C_DISP_3_BASE + ASI_J516C_ASC_OFFSET)
#define MBOX (ASI_J516C_DISP_3_BASE + ASI_J516C_MAILBOX_OFFSET)
#define DISP ASI_J516C_DISP0_DART_BASE
#define DCP ASI_J516C_DCP_DART_BASE
#define UNUSED(x) (void)(x)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static struct asi_direct_session session;
static struct asi_direct_gate gate;
static struct asi_direct_owner owner;
static struct asi_direct_probe_result survey;
static struct asi_direct_session_config config;
static uint64_t arena, used, page_list[HEAP / PAGE], freq;
static uint8_t prop_used[4];
static unsigned char (*props)[1024 * 1024];
static unsigned tried, live, measured, fault;
static uint64_t prev_poll, submitted_at;
static struct asi_direct_swap_result pending;
static unsigned dirty, waiting, completions;

void g9_panel_dirty(void) {
    if (live)
        dirty = 1;
}

static void barrier(void *ctx) {
    UNUSED(ctx);
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint64_t ticks(void *ctx) {
    uint64_t count;
    UNUSED(ctx);
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(count));
    return count / freq * 24000000u + count % freq * 24000000u / freq;
}

static uint64_t micros(void *ctx) {
    return ticks(ctx) / 24;
}
static uint64_t millis(void *ctx) {
    return micros(ctx) / 1000;
}
static int pump(void *ctx) {
    UNUSED(ctx);
    g9_hw_delay(10);
    return fault ? -1 : 0;
}

static uint32_t read32(uint64_t pa) {
    uint32_t v = *(volatile uint32_t *)(uintptr_t)pa;
    barrier(NULL);
    return v;
}

static int probe_read(void *ctx, enum asi_direct_role role, uint32_t off, uint32_t *v) {
    UNUSED(ctx);
    if (!asi_direct_probe_offset_allowed_ex(BOARD, role, off) ||
        (role != ASI_DIRECT_DISP_3 && role != ASI_DIRECT_DISP0_DART &&
         role != ASI_DIRECT_DCP_DART) ||
        off > BOARD->windows[role].length - 4 || off % 4)
        return -1;
    *v = read32(BOARD->windows[role].start + off);
    return 0;
}
static int table_map(void *ctx, uint64_t pa, const uint64_t **v) {
    if (pa % PAGE || g9_panel_overlap(ctx, pa, PAGE) || g9_hw_map(pa, PAGE, 2))
        return -1;
    *v = (const uint64_t *)(uintptr_t)pa;
    return 0;
}
static void table_unmap(void *ctx, const uint64_t *v, uint64_t pa) {
    UNUSED(ctx);
    UNUSED(v);
    UNUSED(pa);
}
static uint32_t cpu_read(void *ctx, uint32_t off) {
    UNUSED(ctx);
    if (off % 4 || off > PAGE - 4) {
        fault = 1;
        return 0;
    }
    return read32(ASC + off);
}
static uint32_t mb32(void *ctx, uint32_t off) {
    UNUSED(ctx);
    if (off % 4 || off > PAGE - 4) {
        fault = 1;
        return 0;
    }
    return read32(MBOX + off);
}
static uint64_t mb64(void *ctx, uint32_t off) {
    if (off % 8 || off > PAGE - 8) {
        fault = 1;
        return 0;
    }
    uint64_t v = *(volatile uint64_t *)(uintptr_t)(MBOX + off);
    barrier(ctx);
    return v;
}
static void mbwrite(void *ctx, uint32_t off, uint64_t v) {
    if (fault || off % 8 || off > PAGE - 8) {
        fault = 1;
        return;
    }
    barrier(ctx);
    *(volatile uint64_t *)(uintptr_t)(MBOX + off) = v;
    barrier(ctx);
}
static int dart_read(void *ctx, uint32_t off, uint32_t *value) {
    if (off % 4 || off > PAGE - 4)
        return -1;
    *value = read32((uintptr_t)ctx + off);
    return 0;
}
static int stalled(void *ctx, uint32_t off, uint32_t *value) {
    g9_hw_delay(1);
    return dart_read(ctx, off, value);
}
static int dart_write(void *ctx, uint32_t off, uint32_t value) {
    if (fault || off % 4 || off > PAGE - 4)
        return -1;
    *(volatile uint32_t *)((uintptr_t)ctx + off) = value;
    return 0;
}
static int sync_dart(void *ctx) {
    barrier(ctx);
    return 0;
}
static int flush(void *ctx, uint32_t sid) {
    UNUSED(ctx);
    if (sid != BOARD->sid_dcp && sid != BOARD->sid_scanout && sid != BOARD->sid_piodma)
        return -1;
    struct ntasi_dart_t8110_handoff_mmio_io io = {
        (void *)(uintptr_t)(sid == BOARD->sid_dcp ? DCP : DISP), stalled, dart_write, sync_dart};
    uint32_t reads = 0;
    int st = ntasi_dart_t8110_handoff_invalidate(&io, sid, 2000, &reads);
    if (st) {
        LOG("flush-fail", sid, st, reads);
        fault = 1;
    }
    return st == NTASI_DART_T8110_HANDOFF_MMIO_ERR_TIMEOUT ? ASI_DIRECT_INVALIDATE_TIMEOUT : st;
}
static int errors(void *ctx, struct asi_direct_dart_snapshot *s) {
    UNUSED(ctx);
    s->disp0_block = read32(DISP + ASI_DIRECT_DART_ERROR);
    s->sid0_lo = read32(DISP + ASI_DIRECT_DART_ERROR_ADDR_LO);
    s->sid0_hi = read32(DISP + ASI_DIRECT_DART_ERROR_ADDR_HI);
    s->disp0_bitmap = (s->disp0_block & NTASI_DART_T8110_ERROR_FLAG) ? 1u << BOARD->sid_scanout : 0;
    s->dcp_block = read32(DCP + ASI_DIRECT_DART_ERROR);
    s->sid23_lo = read32(DCP + ASI_DIRECT_DART_ERROR_ADDR_LO);
    s->sid23_hi = read32(DCP + ASI_DIRECT_DART_ERROR_ADDR_HI);
    s->dcp_bitmap = (s->dcp_block & NTASI_DART_T8110_ERROR_FLAG) ? 1u << BOARD->sid_dcp : 0;
    return 0;
}

/* Neither iBoot nor DCP may see a page recycled while a DMA user exists. */
static int pages(void *ctx, size_t bytes, struct asi_direct_pages *res) {
    UNUSED(ctx);
    if (!arena || !bytes || bytes % PAGE || bytes > HEAP - used)
        return -1;
    uint64_t *list = &page_list[used / PAGE];
    for (size_t i = 0; i < bytes / PAGE; i++)
        list[i] = arena + used + i * PAGE;
    *res = (struct asi_direct_pages){(uint8_t *)(uintptr_t)(arena + used), bytes, list,
                                     bytes / PAGE, NULL};
    used += bytes;
    return 0;
}
static void retain(void *ctx, struct asi_direct_pages *p) {
    UNUSED(ctx);
    UNUSED(p);
}
static int table(void *ctx, uint64_t **v, uint64_t *pa) {
    struct asi_direct_pages p;
    if (pages(ctx, PAGE, &p))
        return -1;
    *v = (uint64_t *)p.cpu_address;
    *pa = p.physical_pages[0];
    return 0;
}
static void retain_table(void *ctx, uint64_t *v, uint64_t pa) {
    UNUSED(ctx);
    UNUSED(v);
    UNUSED(pa);
}
static int prop(void *ctx, size_t bytes, void **v) {
    UNUSED(ctx);
    for (unsigned i = 0; i < COUNT(prop_used); i++) {
        if (!prop_used[i] && bytes && bytes <= sizeof(props[i])) {
            prop_used[i] = 1;
            *v = props[i];
            memset(*v, 0, bytes);
            return 0;
        }
    }
    return -1;
}
static void unprop(void *ctx, void *v) {
    UNUSED(ctx);
    for (unsigned i = 0; i < COUNT(prop_used); i++)
        if (props[i] == v)
            prop_used[i] = 0;
}
static const struct asi_direct_session_ops ops = {
    .cpu_read32 = cpu_read,
    .mailbox_read32 = mb32,
    .mailbox_read64 = mb64,
    .mailbox_write64 = mbwrite,
    .dma_read_barrier = barrier,
    .dma_write_barrier = barrier,
    .allocate_pages = pages,
    .release_pages = retain,
    .allocate_table = table,
    .release_table = retain_table,
    .publish_barrier = barrier,
    .invalidate = flush,
    .dart_errors = errors,
    .pump = pump,
    .now_us = micros,
    .wall_clock_ms = millis,
    .prop_alloc = prop,
    .prop_free = unprop,
    .now_ticks_24mhz = ticks,
};

/* T8110 can retain a SID after the fault-valid bit is cleared. The
 * session core independently compares raw registers with its baseline. */
static int healthy(void) {
    struct asi_direct_dart_snapshot state = {0};
    errors(NULL, &state);
    if (fault || session.dart_stopped || session.crashed || state.disp0_bitmap ||
        state.dcp_bitmap) {
        LOG("fault", state.disp0_block, state.dcp_block, session.crashed);
        live = measured = 0;
        return 0;
    }
    return 1;
}

static int present(unsigned nits) {
    struct asi_direct_swap_result r = {0};
    const struct asi_direct_scanout *fb = owner.surface_attached ? &owner.surface : &owner.scanout;
    int rc = asi_direct_session_present_scanout(&session, fb, nits, &r);
    if (!rc)
        rc = asi_direct_session_wait_swap(&session, &r, ASI_DIRECT_SWAP_COMPLETE_US);
    if (rc || !r.submitted || !r.completed || !healthy()) {
        LOG("swap-failed", rc, r.call_status, r.submit_ret);
        live = measured = 0;
        return -1;
    }
    owner.saved_nits = nits;
    return 0;
}

static int feedback(unsigned nits) {
    uint32_t seen = session.client.nits_reports, power = session.mnits_reports;
    if (present(nits))
        return -1;
    uint64_t start = micros(NULL);
    do {
        if (asi_direct_session_service(&session, 32, NULL)) {
            live = measured = 0;
            return -1;
        }
        if ((session.mnits_reports != power && session.last_millinits == 1000 * nits) ||
            (session.client.nits_reports != seen && session.client.nits_valid &&
             session.client.reported_nits == nits))
            break;
        g9_hw_delay(250);
    } while (micros(NULL) - start < 300000);
    LOG("brightness", nits, session.client.nits_reports != seen ? session.client.reported_nits : 0,
        session.mnits_reports != power ? session.last_millinits : 0);
    return 0;
}

static unsigned adjusted(unsigned n, int direction) {
    if (direction > 0)
        return n >= BOARD->panel_max_nits - 25 ? BOARD->panel_max_nits : n + 25;
    return n > 45 ? n - 25 : 20;
}

void g9_panel_step(int direction) {
    if (!live || !direction)
        return;
    unsigned n = adjusted(owner.saved_nits, direction);
    if (n != owner.saved_nits)
        (void)feedback(n);
}

static void cadence(volatile uint32_t *pixels) {
    if (session.active_refresh_hz != 120)
        return;
    unsigned n = owner.saved_nits;
    uint32_t last = 0;
    uint64_t start = 0, max = 0, prev = 0;
    for (unsigned i = 0; i <= 120; i++) {
#ifdef G9_PANEL_EXERCISE
        /* Move a small white marker once per completed flip. Restore the
         * exact boot pixels before the next update (no framebuffer dump). */
        uint32_t saved[64];
        unsigned pos = 3456 * 2100 + 1244 + 8 * i;
        for (unsigned j = 0; j < 64; j++) {
            unsigned k = pos + j / 8 * 3456 + j % 8;
            saved[j] = pixels[k];
            pixels[k] = UINT32_C(0xffffffff);
        }
        barrier(NULL);
#else
        UNUSED(pixels);
#endif
        int rc = present(n);
#ifdef G9_PANEL_EXERCISE
        for (unsigned j = 0; j < 64; j++)
            pixels[pos + j / 8 * 3456 + j % 8] = saved[j];
        barrier(NULL);
#endif
        if (rc)
            return;
        uint64_t end = micros(NULL);
        if (i && last == session.client.last_swap_id) {
            LOG("duplicate", i, 0, 0);
            return;
        }
        if (!i)
            start = end;
        else if (end - prev > max)
            max = end - prev;
        last = session.client.last_swap_id;
        prev = end;
    }
    LOG("cadence-us", 120, prev - start, max);
    if (prev - start >= 960000 && prev - start <= 1040000)
        measured = 120;
}

unsigned g9_panel_rate(void) {
    return live ? measured : 0;
}
int g9_panel_service(int steps) {
    if (!live)
        return 0;
    uint64_t now = micros(NULL);
    uint64_t gap = now - prev_poll;
    if (gap < 250)
        return steps;
    prev_poll = now;
    /* A long guest slice can leave the completion behind other RTKit
     * messages. Drain up to the Glass scanout budget while a swap is
     * outstanding. A quiet mailbox returns immediately. Never restart
     * the swap deadline or accept a different swap's completion. */
    uint32_t handled = 0;
    int rc = asi_direct_session_service(&session, waiting ? 64 : 16, &handled);
    if (rc || fault || session.crashed || session.dart_stopped) {
        LOG("service-state", fault, session.crashed, session.dart_stopped);
        goto fail;
    }
    if (waiting) {
        static unsigned delayed;
        if ((gap > 100000 || handled > 16) && delayed++ < 4)
            LOG("service-gap", gap, handled, now - submitted_at);
        if (session.client.swap_completions == pending.completions_before ||
            session.client.last_swap_id != pending.swap_id) {
            if (now - submitted_at > ASI_DIRECT_SWAP_COMPLETE_US) {
                LOG("swap-timeout", now - submitted_at, gap, handled);
                LOG("swap-ids", pending.swap_id, session.client.last_swap_id,
                    session.client.swap_completions - pending.completions_before);
                goto fail;
            }
            return steps;
        }
        waiting = 0;
        ++completions;
        if ((completions == 1 || completions % 500 == 0) && !healthy())
            return 0;
        if (completions == 1 || completions % 500 == 0)
            LOG("desktop", completions, measured, 0);
    }
    if (steps) {
        int sign = steps > 0 ? 1 : -1;
        g9_panel_step(sign);
        return steps - sign;
    }
    if (dirty && owner.surface_attached) {
        dirty = 0;
        memset(&pending, 0, sizeof pending);
        barrier(NULL);
        rc = asi_direct_session_present_scanout(&session, &owner.surface, owner.saved_nits,
                                                &pending);
        if (rc || !pending.submitted) {
            LOG("swap-refused", pending.swap_id, pending.submitted, pending.submit_ret);
            goto fail;
        }
        submitted_at = micros(NULL);
        waiting = 1;
    }
    return 0;
fail:
    LOG("service-error", rc, session.step, session.cause);
    live = measured = 0;
    return 0;
}

int g9_panel_start(uint64_t fb, unsigned stride) {
    if (tried || stride * 4 != BOARD->panel_stride || !fb || fb % PAGE)
        return -1;
    tried = 1;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (!freq || freq > UINT64_C(10000000000))
        return -1;
    LOG("profile", BOARD->panel_width, BOARD->panel_height, freq);
    if (g9_hw_map(ASC, PAGE, 1) || g9_hw_map(MBOX, PAGE, 1) || g9_hw_map(DISP, PAGE, 1) ||
        g9_hw_map(DCP, PAGE, 1)) {
        LOG("mmio-refused", 0, 0, 0);
        return -1;
    }
    const struct asi_direct_probe_io preflight = {NULL, probe_read, table_map, table_unmap,
                                                  g9_panel_overlap};
    uint64_t roots[ASI_DIRECT_STREAM_COUNT] = {0};
    int rc = asi_direct_probe_collect_ex(BOARD, &preflight, &survey);
    if (!rc)
        rc = asi_direct_gate_check_probe_ex(BOARD, &survey, roots);
    LOG("probe", rc, survey.fb_status, survey.fb_length);
    if (rc || survey.fb_status ||
        survey.fb_length < (uint64_t)BOARD->panel_height * BOARD->panel_stride) {
        for (unsigned i = 0; i < ASI_DIRECT_PROBE_STREAMS; i++)
            LOG("stream", survey.streams[i].attach_status, survey.streams[i].walk_status,
                survey.streams[i].os_ram_pages);
        return -1;
    }
    const unsigned sid[] = {BOARD->sid_dcp, BOARD->sid_piodma, BOARD->sid_scanout};
    for (unsigned i = 0; i < COUNT(sid); i++) {
        struct ntasi_dart_t8110_handoff_snapshot snap = {0};
        struct ntasi_dart_t8110_handoff_mmio_io io = {(void *)(uintptr_t)(i ? DISP : DCP),
                                                      dart_read, NULL, sync_dart};
        if (ntasi_dart_t8110_handoff_attach(&snap, &io, sid[i]) || !snap.valid ||
            snap.root_physical != roots[i] || snap.pa_width < 42 ||
            (snap.params3 & 65535) >= 0x202) {
            LOG("root-refused", i, snap.pa_width, snap.params3);
            return -1;
        }
        config.roots[i] = (uint64_t *)(uintptr_t)roots[i];
    }
    config.board = BOARD;
    config.clock_hz = BOARD->clocks_hz[0];
    config.dfb_region_size = survey.fb_length;
    config.poll_limit = 100000;
    memcpy(config.regs, asi_direct_dcp_registers, sizeof(config.regs));
    for (unsigned i = 0; i < BOARD->d411_reg_count && i < COUNT(config.regs); i++) {
        config.regs[i].base = BOARD->d411_regs[i].start;
        config.regs[i].length = BOARD->d411_regs[i].length;
    }
    if (!healthy() || asi_direct_session_init(&session, &ops, NULL, &config))
        return -1;
    arena =
        g9_hw_reserve(HEAP + sizeof(*props) * COUNT(prop_used), sizeof(*props) * COUNT(prop_used));
    if (!arena)
        return -1;
    props = (void *)(uintptr_t)(arena + HEAP);
    rc = asi_direct_session_start(&session);
    LOG("session", rc, session.step, session.cause);
    if (rc || !healthy())
        return -1;
    LOG("mode", session.client.dfb_width, session.client.dfb_height, session.active_refresh_hz);
    if (session.client.dfb_width != BOARD->panel_width ||
        session.client.dfb_height != BOARD->panel_height)
        return -1;
    struct asi_direct_scanout original = {.iova = survey.fb_iova,
                                          .length = survey.fb_length,
                                          .width = BOARD->panel_width,
                                          .height = BOARD->panel_height,
                                          .stride = BOARD->panel_stride};
    if (asi_direct_owner_init(&owner, &session, &gate, &original))
        return -1;
    LOG("initial", owner.saved_nits, session.client.reported_nits, session.last_millinits);
    /* D300 returns a placeholder 1 on the J516c handoff. Prefer the
     * measured backlight level, including for the first BGRA swap. */
    if (session.mnits_reports && session.last_millinits &&
        session.last_millinits <= 1000u * BOARD->panel_max_nits)
        owner.saved_nits = (session.last_millinits + 500) / 1000;
    if (owner.saved_nits < 20 || owner.saved_nits > BOARD->panel_max_nits)
        return -1;
    LOG("restore-level", owner.saved_nits, session.mnits_reports, 0);
    live = 1;
    rc = asi_direct_owner_attach_surface(&owner, &session, &gate, fb, BOARD->panel_width,
                                         BOARD->panel_height, BOARD->panel_stride);
    LOG("bgra", rc, owner.surface_attached, owner.attach.completed);
    if (!healthy() || rc || !owner.surface_attached || !owner.attach.completed) {
        live = 0;
        return -1;
    }
    {
        /* Stop Aura's redundant BGRA -> 10-bit shadow blits only after D590. */
        register uint64_t x0 __asm__("x0") = UINT64_C(0x4155524146424354);
        register uint64_t x1 __asm__("x1") = 1;
        __asm__ volatile("hvc #0" : "+r"(x0), "+r"(x1)::"memory");
    }
    if (present(owner.saved_nits))
        return -1;
#ifdef G9_PANEL_EXERCISE
    unsigned original_nits = owner.saved_nits;
    if (feedback(adjusted(original_nits, original_nits > 100 ? -1 : 1)) || feedback(original_nits))
        return -1;
#endif
    cadence((volatile uint32_t *)(uintptr_t)fb);
    return live ? 0 : -1;
}
