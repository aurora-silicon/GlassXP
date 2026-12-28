/* GlassXP NT5 user-mode G9R1 transport DLL (GXPGPU.DLL).
 *
 * Implements the local core/g9xgpu.h C ABI strictly over the NT5
 * bridge device (GXP_PATH / GXP_IOCTL_GPU) using METHOD_BUFFERED typed
 * requests defined in gxp_gpu_abi.h.
 *
 * - Windows 2000 Pro SP4 / XP Pro SP3 x86, freestanding, zero CRT/libgcc.
 * - Zero user-mode I/O port instructions, zero physical memory reads.
 * - Fail closed on absent bridge or inactive/non-T6031 adapter; zero silent
 *   CPU fallback.
 */
#ifndef GXP_GPU_CLIENT_HOST_TEST
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#include <windows.h>
#endif

#include "../../include/gxp.h"
#include "gxp_gpu_abi.h"

#include "protocol.h"
#include "g9xgpu.h"

#if !defined(GXP_GPU_CLIENT_HOST_TEST) || defined(GXP_GPU_CLIENT_HOST_TEST_DIB)
#define GXP_USE_DIB_SECTION 1
#ifndef HGDI_ERROR
#define HGDI_ERROR ((HGDIOBJ)(ULONG_PTR)-1)
#endif
#ifndef SRCCOPY
#define SRCCOPY 0x00CC0020u
#endif
#endif

enum {
    PRESENT_INVALID = 0,
    PRESENT_RAW     = 1,
    PRESENT_DITHER4 = 2
};

/* Non-zero initialized writable global guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_gxpgpu_data_anchor = 0x50584750u;

static CRITICAL_SECTION g_lock;
static int g_lock_ready;

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD g_thread;
static unsigned g_width, g_height;
static unsigned g_caps;
static unsigned g_max_chunk_words;
static unsigned g_max_read_words;
static unsigned g_bound_levels;

/* Client mirrors of active surface state, valid only while current(). */
static unsigned *g_io_buf;
static unsigned g_batch_count;
static unsigned g_batch_words;
static unsigned *g_present_buf;
static unsigned g_present_cap;
static unsigned g_present_state;
static unsigned g_read_run;
#ifdef GXP_USE_DIB_SECTION
static HDC      g_present_dc;
static HBITMAP  g_present_dib;
static HGDIOBJ  g_present_old_bmp;
static unsigned g_present_dib_w;
static unsigned g_present_dib_h;
static int      g_present_dib_failed;
#endif
static unsigned *g_tex_cache;
static unsigned g_tex_cache_cap;
static unsigned g_tex_w, g_tex_h;
static int g_tex_bound;
static int g_color_uniform;
static unsigned g_clear_color;
static int g_depth_uniform;
static unsigned g_clear_depth;

typedef unsigned gxp_u32_alias __attribute__((may_alias));

static void gxpgpu_zero_bytes(void *ptr, unsigned n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    unsigned i;
    for (i = 0u; i < n; ++i)
        p[i] = 0u;
}

static void copy_words(unsigned *dst, const void *src, unsigned count) {
#if !defined(GXP_GPU_CLIENT_HOST_TEST) && defined(__i386__)
    if (count != 0u) {
        unsigned *d = dst;
        const unsigned *s = (const unsigned *)src;
        unsigned n = count;
        __asm__ volatile("cld; rep movsl"
                         : "+D"(d), "+S"(s), "+c"(n)
                         :
                         : "cc", "memory");
    }
#else
    const gxp_u32_alias *s = (const gxp_u32_alias *)src;
    gxp_u32_alias *d = (gxp_u32_alias *)dst;
    unsigned i;
    for (i = 0u; i < count; ++i)
        d[i] = s[i];
#endif
}

static void init_hdr(GXP_GPU_REQ_HDR *hdr, ULONG op) {
    hdr->version = GXP_GPU_ABI_VERSION;
    hdr->op = op;
    hdr->flags = 0u;
    hdr->reserved = 0u;
}

static void invalidate_color(void) {
    g_color_uniform = 0;
    g_present_state = PRESENT_INVALID;
    g_read_run = 0u;
}

static void invalidate_caches(void) {
    g_tex_w = g_tex_h = 0u;
    g_depth_uniform = 0;
    invalidate_color();
}

static int current(void) {
    return (g_dev != INVALID_HANDLE_VALUE && g_thread == GetCurrentThreadId()) ? 1 : 0;
}

static HANDLE open_bridge_handle(void) {
    return CreateFileA(GXP_PATH,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL,
                       OPEN_EXISTING,
                       0u,
                       NULL);
}

static int ioctl_gpu(HANDLE h, const void *in_buf, DWORD in_len,
                     void *out_buf, DWORD out_len, DWORD *out_written) {
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(h,
                              (DWORD)GXP_IOCTL_GPU,
                              (LPVOID)(ULONG_PTR)in_buf,
                              in_len,
                              out_buf,
                              out_len,
                              &bytes,
                              NULL);
    if (out_written)
        *out_written = bytes;
    return ok ? 1 : 0;
}

static int ioctl_active(const void *in_buf, DWORD in_len,
                        void *out_buf, DWORD out_len, DWORD *out_written) {
    if (!ioctl_gpu(g_dev, in_buf, in_len, out_buf, out_len, out_written)) {
        invalidate_caches();
        return 0;
    }
    return 1;
}

static void abort_active_upload(void) {
    GXP_GPU_REQ_HDR req;
    if (g_dev == INVALID_HANDLE_VALUE)
        return;
    init_hdr(&req, GXP_GPU_OP_UPLOAD_ABORT);
    (void)ioctl_gpu(g_dev, &req, (DWORD)sizeof(req), NULL, 0u, NULL);
}

static int probe_device(GXP_GPU_PROBE_RESP *resp) {
    GXP_GPU_REQ_HDR req;
    DWORD written = 0u;
    int ok = 0;

    init_hdr(&req, GXP_GPU_OP_PROBE);
    gxpgpu_zero_bytes(resp, (unsigned)sizeof(*resp));

    if (g_lock_ready)
        EnterCriticalSection(&g_lock);

    if (g_dev != INVALID_HANDLE_VALUE) {
        ok = ioctl_gpu(g_dev, &req, (DWORD)sizeof(req),
                       resp, (DWORD)sizeof(*resp), &written);
    } else {
        HANDLE h = open_bridge_handle();
        if (h != INVALID_HANDLE_VALUE) {
            ok = ioctl_gpu(h, &req, (DWORD)sizeof(req),
                           resp, (DWORD)sizeof(*resp), &written);
            CloseHandle(h);
        }
    }

    if (g_lock_ready)
        LeaveCriticalSection(&g_lock);

    if (!ok || written != (DWORD)sizeof(*resp) ||
        resp->version != GXP_GPU_ABI_VERSION) {
        return 0;
    }
    return 1;
}

const char *g9_renderer(void) {
    GXP_GPU_PROBE_RESP resp;
    if (probe_device(&resp) && (resp.flags & GXP_GPU_PROBE_HW_T6031) != 0u)
        return "Apple M3 Max";
    return "GlassXP G9R1 (unavailable)";
}

unsigned g9_timing(void) {
    GXP_GPU_PROBE_RESP resp;
    if (!probe_device(&resp) || (resp.flags & GXP_GPU_PROBE_HW_T6031) == 0u)
        return 0u;
    {
        unsigned t = (unsigned)resp.timing;
        unsigned hz = t >> 24;
        return ((hz == 60u || hz == 120u) && (t & 0x00ffffffu) <= 65536u) ? t : 0u;
    }
}

int g9_begin(unsigned w, unsigned h) {
    GXP_GPU_OPEN_REQ req;
    GXP_GPU_OPEN_RESP resp;
    DWORD written = 0u;
    HANDLE dev;
    unsigned *io_buf;

    if (w == 0u || w > G9_MAX_W || h == 0u || h > G9_MAX_H)
        return 0;

    /* Hold g_lock across bridge open, OPEN IOCTL, and failure cleanup so
     * concurrent g9_renderer()/g9_timing()/g9_begin() cannot collide on the
     * bridge driver's single b->gpu file-owner slot. */
    if (g_lock_ready)
        EnterCriticalSection(&g_lock);
    if (g_dev != INVALID_HANDLE_VALUE) {
        if (g_lock_ready)
            LeaveCriticalSection(&g_lock);
        return 0;
    }

    io_buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)GXP_GPU_MAX_IOCTL_BYTES);
    if (!io_buf) {
        if (g_lock_ready)
            LeaveCriticalSection(&g_lock);
        return 0;
    }

    dev = open_bridge_handle();
    if (dev == INVALID_HANDLE_VALUE) {
        if (g_lock_ready)
            LeaveCriticalSection(&g_lock);
        GlobalFree(io_buf);
        return 0;
    }

    init_hdr(&req.hdr, GXP_GPU_OP_OPEN);
    req.width = (ULONG)w;
    req.height = (ULONG)h;
    gxpgpu_zero_bytes(&resp, (unsigned)sizeof(resp));

    if (!ioctl_gpu(dev, &req, (DWORD)sizeof(req),
                   &resp, (DWORD)sizeof(resp), &written) ||
        written != (DWORD)sizeof(resp) ||
        resp.version != GXP_GPU_ABI_VERSION ||
        resp.adapter != G9_T6031 ||
        resp.width != (ULONG)w ||
        resp.height != (ULONG)h ||
        resp.max_chunk_words == 0u ||
        resp.max_chunk_words > GXP_GPU_MAX_CHUNK_WORDS) {
        CloseHandle(dev);
        if (g_lock_ready)
            LeaveCriticalSection(&g_lock);
        GlobalFree(io_buf);
        return 0;
    }

    g_dev = dev;
    g_io_buf = io_buf;
    g_batch_count = 0u;
    g_batch_words = 0u;
    g_thread = GetCurrentThreadId();
    g_width = w;
    g_height = h;
    g_caps = (unsigned)resp.caps;
    g_max_chunk_words = (unsigned)resp.max_chunk_words;
    g_max_read_words = ((g_caps & GXP_GPU_CAP_LARGE_READ) != 0u)
                       ? GXP_GPU_MAX_READ_WORDS : g_max_chunk_words;
    g_bound_levels = 0u;
#ifdef GXP_USE_DIB_SECTION
    g_present_dc = NULL;
    g_present_dib = NULL;
    g_present_old_bmp = NULL;
    g_present_dib_w = 0u;
    g_present_dib_h = 0u;
    g_present_dib_failed = 0;
#endif
    invalidate_caches();
    g_tex_bound = 0;
    g_depth_uniform = 1;
    g_clear_depth = 65535u;
    if (g_lock_ready)
        LeaveCriticalSection(&g_lock);
    return 1;
}

static int flush_draw_batch(int drain) {
    if (g_batch_count != 0u) {
        GXP_GPU_DRAW_BATCH_HDR *hdr = (GXP_GPU_DRAW_BATCH_HDR *)g_io_buf;
        unsigned count = g_batch_count;
        unsigned words = g_batch_words;
        g_batch_count = 0u;
        g_batch_words = 0u;
        init_hdr(&hdr->hdr, GXP_GPU_OP_DRAW_BATCH);
        hdr->draw_count = (ULONG)count;
        hdr->batch_flags = drain ? GXP_GPU_BATCH_FLAG_DRAIN : 0u;
        return ioctl_active(g_io_buf,
                            (DWORD)(sizeof(GXP_GPU_DRAW_BATCH_HDR) + words * 4u),
                            NULL, 0u, NULL);
    }
    if (drain && (g_caps & GXP_GPU_CAP_GROUPS) != 0u) {
        GXP_GPU_REQ_HDR req;
        init_hdr(&req, GXP_GPU_OP_DRAIN);
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }
    return 1;
}

static int queue_or_send_draw(ULONG op, const ULONG *words, unsigned count) {
    if ((g_caps & GXP_GPU_CAP_BATCH) != 0u && g_io_buf != NULL) {
        unsigned need = 1u + count;
        unsigned *dst;
        if (g_batch_count >= GXP_GPU_MAX_BATCH_DRAWS ||
            g_batch_words + need > g_max_chunk_words) {
            if (!flush_draw_batch(0))
                return 0;
        }
        dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_DRAW_BATCH_HDR)) +
              g_batch_words;
        dst[0] = (unsigned)op;
        copy_words(dst + 1u, words, count);
        g_batch_words += need;
        g_batch_count++;
        return 1;
    }

    if (op == GXP_GPU_OP_DRAW) {
        GXP_GPU_DRAW_REQ req;
        init_hdr(&req.hdr, GXP_GPU_OP_DRAW);
        copy_words((unsigned *)req.words, words, 9u);
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }
    if (op == GXP_GPU_OP_DRAW_EX) {
        GXP_GPU_DRAW_EX_REQ req;
        init_hdr(&req.hdr, GXP_GPU_OP_DRAW_EX);
        copy_words((unsigned *)req.words, words, 19u);
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }
    {
        GXP_GPU_DRAW_FX_REQ req;
        init_hdr(&req.hdr, GXP_GPU_OP_DRAW_FX);
        copy_words((unsigned *)req.words, words, 22u);
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }
}

int g9_flush(void) {
    if (!current())
        return 0;
    return flush_draw_batch(1);
}

static void release_present_storage(
#ifdef GXP_USE_DIB_SECTION
    HDC dc, HBITMAP dib, HGDIOBJ old_bmp,
#endif
    unsigned *buf) {
#ifdef GXP_USE_DIB_SECTION
    if (dib != NULL) {
        if (dc != NULL) {
            if (old_bmp != NULL)
                SelectObject(dc, old_bmp);
            DeleteObject(dib);
            DeleteDC(dc);
        } else {
            DeleteObject(dib);
        }
        return;
    }
    if (dc != NULL)
        DeleteDC(dc);
#endif
    if (buf != NULL)
        GlobalFree(buf);
}

static void gxpgpu_teardown_session(int force_any_thread) {
    unsigned *io_buf = NULL;
    unsigned *present_buf = NULL;
    unsigned *tex_cache = NULL;
#ifdef GXP_USE_DIB_SECTION
    HDC present_dc = NULL;
    HBITMAP present_dib = NULL;
    HGDIOBJ present_old_bmp = NULL;
#endif

    if (!force_any_thread && !current())
        return;

    if (g_lock_ready)
        EnterCriticalSection(&g_lock);

    if (g_dev == INVALID_HANDLE_VALUE ||
        (!force_any_thread && g_thread != GetCurrentThreadId())) {
        if (g_lock_ready)
            LeaveCriticalSection(&g_lock);
        return;
    }

    {
        GXP_GPU_REQ_HDR req;
        init_hdr(&req, GXP_GPU_OP_CLOSE);
        (void)ioctl_gpu(g_dev, &req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }

    /* Close bridge handle while holding g_lock so the kernel clears its
     * single GPU owner slot before another thread can open a new handle. */
    CloseHandle(g_dev);
    g_dev = INVALID_HANDLE_VALUE;
    io_buf = g_io_buf;
    g_io_buf = NULL;
    g_batch_count = 0u;
    g_batch_words = 0u;
    present_buf = g_present_buf;
    g_present_buf = NULL;
    g_present_cap = 0u;
#ifdef GXP_USE_DIB_SECTION
    present_dc = g_present_dc;
    present_dib = g_present_dib;
    present_old_bmp = g_present_old_bmp;
    g_present_dc = NULL;
    g_present_dib = NULL;
    g_present_old_bmp = NULL;
    g_present_dib_w = 0u;
    g_present_dib_h = 0u;
    g_present_dib_failed = 0;
#endif
    tex_cache = g_tex_cache;
    g_tex_cache = NULL;
    g_tex_cache_cap = 0u;
    invalidate_caches();
    g_tex_bound = 0;
    g_bound_levels = 0u;
    g_caps = 0u;
    g_max_chunk_words = 0u;
    g_max_read_words = 0u;
    g_width = g_height = 0u;
    g_thread = 0u;

    if (g_lock_ready)
        LeaveCriticalSection(&g_lock);

    release_present_storage(
#ifdef GXP_USE_DIB_SECTION
        present_dc, present_dib, present_old_bmp,
#endif
        present_buf);
    if (tex_cache)
        GlobalFree(tex_cache);
    if (io_buf)
        GlobalFree(io_buf);
}

void g9_end(void) {
    gxpgpu_teardown_session(0);
}

int g9_clear(unsigned argb) {
    GXP_GPU_CLEAR_REQ req;
    unsigned opaque;
    if (!current())
        return 0;
    opaque = argb | 0xff000000u;
    if (g_color_uniform && g_clear_color == opaque)
        return 1;
    if (!flush_draw_batch(0))
        return 0;
    invalidate_color();
    init_hdr(&req.hdr, GXP_GPU_OP_CLEAR);
    req.argb = (ULONG)argb;
    if (!ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL))
        return 0;
    g_color_uniform = 1;
    g_clear_color = opaque;
    return 1;
}

int g9_geometry_supported(void) {
    return (current() && (g_caps & GXP_GPU_CAP_GEOMETRY) != 0u) ? 1 : 0;
}

int g9_geometry(const G9Geometry *draw) {
    GXP_GPU_GEOMETRY_HDR *hdr;
    unsigned *dst;
    unsigned words;

    if (!draw || !g9_geometry_supported() || draw->version != G9_GEOMETRY_V1 ||
        draw->count == 0u || draw->count > G9_MAX_VERTICES ||
        !G9_VALID_DRAW_FLAGS(draw->flags) ||
        ((draw->flags & G9_TEX) != 0u && !g_tex_bound)) {
        return 0;
    }

    words = G9_GEOMETRY_WORDS(draw->count);
    if (!draw->light.enabled)
        words -= G9_LIGHT_WORDS;
    if (words > g_max_chunk_words || !g_io_buf)
        return 0;
    if (!flush_draw_batch(0))
        return 0;

    hdr = (GXP_GPU_GEOMETRY_HDR *)g_io_buf;
    init_hdr(&hdr->hdr, GXP_GPU_OP_GEOMETRY);
    hdr->word_count = (ULONG)words;
    dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_GEOMETRY_HDR));
    if (draw->light.enabled) {
        copy_words(dst, draw, words);
    } else {
        copy_words(dst, draw, G9_PREFIX_WORDS);
        copy_words(dst + G9_PREFIX_WORDS,
                   draw->vertices,
                   words - G9_PREFIX_WORDS);
    }

    invalidate_color();
    if ((draw->flags & G9_ZWRITE) != 0u)
        g_depth_uniform = 0;

    return ioctl_active(g_io_buf,
                        (DWORD)(sizeof(GXP_GPU_GEOMETRY_HDR) + words * 4u),
                        NULL, 0u, NULL);
}

static unsigned fixed_q4(float f) {
    int value = (int)(f * 16.0f + (f < 0.0f ? -0.5f : 0.5f));
    return (unsigned)(value + (int)G9_POINT_BIAS);
}

static unsigned depth_u16(float z) {
    return (unsigned)(int)(z * 65535.0f + 0.5f);
}

int g9_triangle(const G9Vertex *v) {
    ULONG words[9];
    unsigned i;
    if (!v || !current())
        return 0;
    for (i = 0u; i < 3u; ++i) {
        if (!(v[i].x >= -8191.0f && v[i].x <= 8191.0f &&
              v[i].y >= -8191.0f && v[i].y <= 8191.0f &&
              v[i].z >= 0.0f && v[i].z <= 1.0f)) {
            return 0;
        }
    }
    invalidate_color();
    for (i = 0u; i < 3u; ++i) {
        words[3u * i + 0u] = (ULONG)fixed_q4(v[i].x);
        words[3u * i + 1u] = (ULONG)fixed_q4(v[i].y);
        words[3u * i + 2u] = (ULONG)v[i].argb;
    }
    return queue_or_send_draw(GXP_GPU_OP_DRAW, words, 9u);
}

int g9_depth_clear(float z) {
    GXP_GPU_Z_CLEAR_REQ req;
    unsigned zd;
    if (!current() || !(z >= 0.0f && z <= 1.0f))
        return 0;
    zd = depth_u16(z);
    if (g_depth_uniform && g_clear_depth == zd)
        return 1;
    if (!flush_draw_batch(0))
        return 0;
    g_depth_uniform = 0;
    init_hdr(&req.hdr, GXP_GPU_OP_Z_CLEAR);
    req.depth = (ULONG)zd;
    if (!ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL))
        return 0;
    g_depth_uniform = 1;
    g_clear_depth = zd;
    return 1;
}

int g9_triangle_ex(const G9VertexEx *v, unsigned flags) {
    return g9_triangle_fx(v, flags, NULL);
}

int g9_triangle_fx(const G9VertexEx *v, unsigned flags, const unsigned *fx) {
    ULONG words[22];
    unsigned i;
    unsigned use_z, use_tex;

    if (!!(flags & G9_EFFECTS) != !!fx)
        return 0;
    if ((flags & G9_MIP_LINEAR) != 0u && !G9_VALID_MIP(fx, g_bound_levels))
        return 0;
    if (fx) {
        for (i = 0u; i < 3u; ++i) {
            if (!G9_VALID_FX(flags, fx[i]))
                return 0;
        }
    }
    if (!v || !current() || !G9_VALID_DRAW_FLAGS(flags) ||
        ((flags & G9_TEX) != 0u ? !g_tex_bound : (flags & 224u) != 0u)) {
        return 0;
    }
    for (i = 0u; i < 3u; ++i) {
        if (!(v[i].x >= -8191.0f && v[i].x <= 8191.0f &&
              v[i].y >= -8191.0f && v[i].y <= 8191.0f &&
              v[i].z >= 0.0f && v[i].z <= 1.0f)) {
            return 0;
        }
        if ((flags & G9_TEX) != 0u &&
            !(v[i].u >= -32.0f && v[i].u <= 32.0f &&
              v[i].v >= -32.0f && v[i].v <= 32.0f)) {
            return 0;
        }
    }

    invalidate_color();
    if ((flags & G9_ZWRITE) != 0u)
        g_depth_uniform = 0;

    use_z = flags & (G9_ZTEST | G9_ZWRITE);
    use_tex = flags & G9_TEX;

    for (i = 0u; i < 3u; ++i) {
        words[3u * i + 0u] = (ULONG)fixed_q4(v[i].x);
        words[3u * i + 1u] = (ULONG)fixed_q4(v[i].y);
        words[3u * i + 2u] = (ULONG)v[i].argb;
    }
    words[9] = (ULONG)flags;
    for (i = 0u; i < 3u; ++i) {
        words[10u + 3u * i + 0u] = use_z ? (ULONG)depth_u16(v[i].z) : 0u;
        words[10u + 3u * i + 1u] = use_tex ? (ULONG)(int)((v[i].u + 32.0f) * 1024.0f + 0.5f) : 0u;
        words[10u + 3u * i + 2u] = use_tex ? (ULONG)(int)((v[i].v + 32.0f) * 1024.0f + 0.5f) : 0u;
    }
    if (fx) {
        for (i = 0u; i < 3u; ++i)
            words[19u + i] = (ULONG)fx[i];
        return queue_or_send_draw(GXP_GPU_OP_DRAW_FX, words, 22u);
    }
    return queue_or_send_draw(GXP_GPU_OP_DRAW_EX, words, 19u);
}

static int send_chunk_from_io_buf(unsigned word_count) {
    GXP_GPU_UPLOAD_CHUNK_HDR *hdr = (GXP_GPU_UPLOAD_CHUNK_HDR *)g_io_buf;
    init_hdr(&hdr->hdr, GXP_GPU_OP_UPLOAD_CHUNK);
    hdr->word_count = (ULONG)word_count;
    return ioctl_active(g_io_buf,
                        (DWORD)(sizeof(GXP_GPU_UPLOAD_CHUNK_HDR) + word_count * 4u),
                        NULL, 0u, NULL);
}

static int upload_image_chunked(unsigned w, unsigned h,
                                const unsigned *src, unsigned pitch) {
    GXP_GPU_UPLOAD_BEGIN_REQ beg;
    unsigned *dst;
    unsigned filled = 0u;
    unsigned row, col;

    if (!g_io_buf)
        return 0;

    init_hdr(&beg.hdr, GXP_GPU_OP_UPLOAD_BEGIN);
    beg.kind = GXP_GPU_UPLOAD_IMAGE;
    beg.width = (ULONG)w;
    beg.height = (ULONG)h;
    if (!ioctl_active(&beg, (DWORD)sizeof(beg), NULL, 0u, NULL))
        return 0;

    dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_UPLOAD_CHUNK_HDR));
    if (pitch == w) {
        unsigned total = w * h;
        unsigned off = 0u;
        while (off < total) {
            unsigned n = total - off;
            if (n > g_max_chunk_words)
                n = g_max_chunk_words;
            copy_words(dst, src + off, n);
            if (!send_chunk_from_io_buf(n)) {
                abort_active_upload();
                return 0;
            }
            off += n;
        }
        return 1;
    }

    for (row = 0u; row < h; ++row) {
        const unsigned *row_src = src + row * pitch;
        col = 0u;
        while (col < w) {
            unsigned space = g_max_chunk_words - filled;
            unsigned take = w - col;
            if (take > space)
                take = space;
            copy_words(dst + filled, row_src + col, take);
            filled += take;
            col += take;
            if (filled == g_max_chunk_words) {
                if (!send_chunk_from_io_buf(filled)) {
                    abort_active_upload();
                    return 0;
                }
                filled = 0u;
            }
        }
    }
    if (filled > 0u) {
        if (!send_chunk_from_io_buf(filled)) {
            abort_active_upload();
            return 0;
        }
    }
    return 1;
}

int g9_chain_supported(void) {
    return (current() && (g_caps & GXP_GPU_CAP_CHAIN) != 0u) ? 1 : 0;
}

int g9_texture_chain(unsigned w, unsigned h,
                     const unsigned *const *levels, unsigned count) {
    GXP_GPU_UPLOAD_BEGIN_REQ beg;
    GXP_GPU_REQ_HDR bind_req;
    unsigned n = 0u;
    unsigned i;
    unsigned lw, lh;
    unsigned *dst;
    unsigned filled = 0u;

    if (!g9_chain_supported() || !levels || !g_io_buf ||
        !G9ChainWords(w, h, &n) || count != n) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (!levels[i])
            return 0;
    }
    if (!flush_draw_batch(0))
        return 0;

    init_hdr(&beg.hdr, GXP_GPU_OP_UPLOAD_BEGIN);
    beg.kind = GXP_GPU_UPLOAD_CHAIN;
    beg.width = (ULONG)w;
    beg.height = (ULONG)h;
    if (!ioctl_active(&beg, (DWORD)sizeof(beg), NULL, 0u, NULL))
        return 0;

    dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_UPLOAD_CHUNK_HDR));
    lw = w;
    lh = h;
    for (i = 0u; i < count; ++i) {
        unsigned total = lw * lh;
        unsigned off = 0u;
        while (off < total) {
            unsigned space = g_max_chunk_words - filled;
            unsigned take = total - off;
            if (take > space)
                take = space;
            copy_words(dst + filled, levels[i] + off, take);
            filled += take;
            off += take;
            if (filled == g_max_chunk_words) {
                if (!send_chunk_from_io_buf(filled)) {
                    abort_active_upload();
                    return 0;
                }
                filled = 0u;
            }
        }
        if (lw > 1u) lw >>= 1;
        if (lh > 1u) lh >>= 1;
    }
    if (filled > 0u) {
        if (!send_chunk_from_io_buf(filled)) {
            abort_active_upload();
            return 0;
        }
    }

    init_hdr(&bind_req, GXP_GPU_OP_BIND_TEXTURE);
    if (!ioctl_active(&bind_req, (DWORD)sizeof(bind_req), NULL, 0u, NULL))
        return 0;

    g_tex_w = g_tex_h = 0u;
    g_tex_bound = 1;
    g_bound_levels = n;
    return 1;
}

int g9_texture(unsigned w, unsigned h, const unsigned *argb) {
    unsigned count;
    unsigned *cache_dst;

    if (!current() || !argb || !g_io_buf || !G9_FITS_IMAGE(w, h))
        return 0;

    count = w * h;
    if (g_tex_w == w && g_tex_h == h && g_tex_cache) {
        unsigned i = 0u;
        while (i < count && g_tex_cache[i] == argb[i])
            ++i;
        if (i == count)
            return 1;
    }
    if (!flush_draw_batch(0))
        return 0;

    if (g_tex_cache_cap < count) {
        unsigned *buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)count * sizeof(unsigned));
        if (buf) {
            if (g_tex_cache)
                GlobalFree(g_tex_cache);
            g_tex_cache = buf;
            g_tex_cache_cap = count;
            g_tex_w = g_tex_h = 0u;
        }
    }

    /* Invalidate cache before modifying cache or uploading. */
    g_tex_w = g_tex_h = 0u;
    cache_dst = (g_tex_cache && g_tex_cache_cap >= count) ? g_tex_cache : NULL;
    if (cache_dst)
        copy_words(cache_dst, argb, count);

    if (count <= g_max_chunk_words) {
        GXP_GPU_TEXTURE_INLINE_HDR *hdr = (GXP_GPU_TEXTURE_INLINE_HDR *)g_io_buf;
        unsigned *dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_TEXTURE_INLINE_HDR));
        init_hdr(&hdr->hdr, GXP_GPU_OP_TEXTURE_INLINE);
        hdr->width = (ULONG)w;
        hdr->height = (ULONG)h;
        copy_words(dst, cache_dst ? cache_dst : argb, count);
        if (!ioctl_active(g_io_buf,
                          (DWORD)(sizeof(GXP_GPU_TEXTURE_INLINE_HDR) + count * 4u),
                          NULL, 0u, NULL)) {
            return 0;
        }
    } else {
        GXP_GPU_REQ_HDR bind_req;
        if (!upload_image_chunked(w, h, cache_dst ? cache_dst : argb, w))
            return 0;
        init_hdr(&bind_req, GXP_GPU_OP_BIND_TEXTURE);
        if (!ioctl_active(&bind_req, (DWORD)sizeof(bind_req), NULL, 0u, NULL))
            return 0;
    }

    g_bound_levels = 0u;
    g_tex_bound = 1;
    if (cache_dst) {
        g_tex_w = w;
        g_tex_h = h;
    }
    return 1;
}

int g9_blit(unsigned x, unsigned y, unsigned w, unsigned h, unsigned argb,
            const unsigned *src, unsigned pitch) {
    if (!current() || !g_io_buf || w == 0u || h == 0u ||
        w > g_width || h > g_height || x > g_width - w || y > g_height - h) {
        return 0;
    }

    if (!src) {
        GXP_GPU_RECT_REQ req;
        if (!flush_draw_batch(0))
            return 0;
        invalidate_color();
        init_hdr(&req.hdr, GXP_GPU_OP_RECT_FILL);
        req.x = (ULONG)x;
        req.y = (ULONG)y;
        req.w = (ULONG)w;
        req.h = (ULONG)h;
        req.argb = (ULONG)argb;
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }

    if (w > G9_TILE || h > G9_TILE || pitch < w || pitch > 0x3fffffffu / h)
        return 0;

    if (!flush_draw_batch(0))
        return 0;

    invalidate_color();

    if (w * h <= g_max_chunk_words) {
        GXP_GPU_RECT_REQ *req = (GXP_GPU_RECT_REQ *)g_io_buf;
        unsigned *dst = (unsigned *)((unsigned char *)g_io_buf + sizeof(GXP_GPU_RECT_REQ));
        unsigned row;
        init_hdr(&req->hdr, GXP_GPU_OP_RECT_COPY_INLINE);
        req->x = (ULONG)x;
        req->y = (ULONG)y;
        req->w = (ULONG)w;
        req->h = (ULONG)h;
        req->argb = (ULONG)argb;
        if (pitch == w) {
            copy_words(dst, src, w * h);
        } else {
            for (row = 0u; row < h; ++row)
                copy_words(dst + row * w, src + row * pitch, w);
        }
        return ioctl_active(g_io_buf,
                            (DWORD)(sizeof(GXP_GPU_RECT_REQ) + w * h * 4u),
                            NULL, 0u, NULL);
    }

    if (!upload_image_chunked(w, h, src, pitch))
        return 0;

    {
        GXP_GPU_RECT_REQ req;
        init_hdr(&req.hdr, GXP_GPU_OP_RECT_COPY);
        req.x = (ULONG)x;
        req.y = (ULONG)y;
        req.w = (ULONG)w;
        req.h = (ULONG)h;
        req.argb = (ULONG)argb;
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }
}

static int ensure_present_buf(unsigned count) {
#ifdef GXP_USE_DIB_SECTION
    if (g_present_dib != NULL &&
        g_present_dib_w == g_width && g_present_dib_h == g_height &&
        g_present_buf != NULL && g_present_cap >= count) {
        return 1;
    }
    if (!g_present_dib_failed && g_width != 0u && g_height != 0u &&
        g_width * g_height >= count) {
        HDC dc = CreateCompatibleDC(NULL);
        if (dc != NULL) {
            BITMAPINFO info;
            void *bits = NULL;
            HBITMAP dib;
            gxpgpu_zero_bytes(&info, (unsigned)sizeof(info));
            info.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = (LONG)g_width;
            info.bmiHeader.biHeight = -(LONG)g_height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0u);
            if (dib != NULL && bits != NULL) {
                HGDIOBJ old_bmp = SelectObject(dc, dib);
                if (old_bmp != NULL && old_bmp != HGDI_ERROR) {
                    HDC prev_dc = g_present_dc;
                    HBITMAP prev_dib = g_present_dib;
                    HGDIOBJ prev_old = g_present_old_bmp;
                    unsigned *prev_buf = g_present_buf;
                    g_present_dc = dc;
                    g_present_dib = dib;
                    g_present_old_bmp = old_bmp;
                    g_present_dib_w = g_width;
                    g_present_dib_h = g_height;
                    g_present_buf = (unsigned *)bits;
                    g_present_cap = g_width * g_height;
                    g_present_state = PRESENT_INVALID;
                    release_present_storage(prev_dc, prev_dib, prev_old, prev_buf);
                    return 1;
                }
                DeleteObject(dib);
            } else if (dib != NULL) {
                DeleteObject(dib);
            }
            DeleteDC(dc);
        }
        g_present_dib_failed = 1;
    }
#endif
    if (g_present_cap < count) {
        unsigned *nb = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)count * sizeof(unsigned));
        if (!nb)
            return 0;
        {
#ifdef GXP_USE_DIB_SECTION
            HDC prev_dc = g_present_dc;
            HBITMAP prev_dib = g_present_dib;
            HGDIOBJ prev_old = g_present_old_bmp;
            g_present_dc = NULL;
            g_present_dib = NULL;
            g_present_old_bmp = NULL;
            g_present_dib_w = 0u;
            g_present_dib_h = 0u;
#endif
            unsigned *prev_buf = g_present_buf;
            g_present_buf = nb;
            g_present_cap = count;
            g_present_state = PRESENT_INVALID;
            release_present_storage(
#ifdef GXP_USE_DIB_SECTION
                prev_dc, prev_dib, prev_old,
#endif
                prev_buf);
        }
    }
    return (g_present_buf != NULL) ? 1 : 0;
}

static int readback_surface_raw(void) {
    unsigned w = g_width;
    unsigned h = g_height;
    unsigned count = w * h;
    unsigned off = 0u;

    if (!flush_draw_batch(0))
        return 0;

    g_present_state = PRESENT_INVALID;
    while (off < count) {
        GXP_GPU_READ_REQ req;
        unsigned limit = g_max_read_words ? g_max_read_words : g_max_chunk_words;
        unsigned n = count - off;
        DWORD written = 0u;
        int ok;
        if (n > limit)
            n = limit;
        init_hdr(&req.hdr, GXP_GPU_OP_READ_PIXELS);
        req.x = (ULONG)(off % w);
        req.y = (ULONG)(off / w);
        req.count = (ULONG)n;
        ok = ioctl_gpu(g_dev, &req, (DWORD)sizeof(req),
                       g_present_buf + off, (DWORD)(n * 4u), &written);
        if (!ok && n > g_max_chunk_words) {
            /* Step back to 64 KiB chunks on transient NonPagedPool pressure.
             * If the kernel latched g_gpu.failed, the 64 KiB retry fails
             * closed immediately with zero port writes. */
            g_max_read_words = g_max_chunk_words;
            continue;
        }
        if (!ok || written != (DWORD)(n * 4u)) {
            invalidate_caches();
            return 0;
        }
        off += n;
    }
    g_present_state = PRESENT_RAW;
    g_read_run = 0u;
    return 1;
}

int g9_read(unsigned x, unsigned y, unsigned *argb) {
    GXP_GPU_READ_REQ req;
    ULONG pixel = 0u;
    DWORD written = 0u;

    if (!argb || !current() || x >= g_width || y >= g_height)
        return 0;
    if (g_color_uniform) {
        *argb = g_clear_color;
        return 1;
    }
    if (g_present_state == PRESENT_RAW && g_present_buf) {
        *argb = g_present_buf[y * g_width + x];
        return 1;
    }
    /* Promote bulk pixel readbacks (glReadPixels, DirectDraw Lock, offscreen
     * D3D7 EndScene) to chunked full-surface readback after 3 consecutive
     * unmutated pixel reads, avoiding tens of thousands of NT5 kernel IOCTLs
     * while leaving single-pixel probes and read-modify-write loops uncached. */
    if (g_read_run >= 3u && ensure_present_buf(g_width * g_height)) {
        if (!readback_surface_raw())
            return 0;
        *argb = g_present_buf[y * g_width + x];
        return 1;
    }
    if (!flush_draw_batch(0))
        return 0;

    init_hdr(&req.hdr, GXP_GPU_OP_READ_PIXELS);
    req.x = (ULONG)x;
    req.y = (ULONG)y;
    req.count = 1u;
    if (!ioctl_active(&req, (DWORD)sizeof(req),
                      &pixel, (DWORD)sizeof(pixel), &written) ||
        written != (DWORD)sizeof(pixel)) {
        return 0;
    }
    if (g_read_run < 3u)
        g_read_run++;
    *argb = (unsigned)pixel;
    return 1;
}

static unsigned dither4_dark(unsigned c, unsigned row, unsigned col) {
    static const unsigned char threshold[4][4] = {
        {   4,  68,  20,  84 },
        { 100,  36, 116,  52 },
        {  28,  92,  12,  76 },
        { 124,  60, 108,  44 }
    };
    unsigned t = threshold[row & 3u][col & 3u];
    return (((c >> 16) & 255u) >= t ? 0x800000u : 0u) |
           (((c >>  8) & 255u) >= t ? 0x008000u : 0u) |
           (( c        & 255u) >= t ? 0x000080u : 0u);
}

static int clip_reduces_rect(int clip_type, const RECT *clip, const RECT *dst_rc) {
    return (clip_type == COMPLEXREGION ||
            clip->left > dst_rc->left || clip->top > dst_rc->top ||
            clip->right < dst_rc->right || clip->bottom < dst_rc->bottom) ? 1 : 0;
}

/* Off by default. A private game run counts actual scanline transfers,
 * never offscreen presents, queue drains or occluded-window successes.
 * Signal only a pre-existing local semaphore, with no data from the frame. */
static void note_display_transfer(void) {
#ifndef GXP_GPU_CLIENT_HOST_TEST
    static int enabled = -1;
    if (enabled < 0) {
        char value[2];
        enabled = GetEnvironmentVariableA("GXP_LAB_SWAP", value, sizeof value) == 1 &&
                  value[0] == '1';
    }
    if (enabled) {
        HANDLE gate = OpenSemaphoreA(SEMAPHORE_MODIFY_STATE, FALSE, "GlassXP.GameSwap.1");
        if (gate) {
            /* The lab can acknowledge at the frame boundary. Stay bounded
             * if the launcher disappears or an older launcher is used. */
            HANDLE ack = OpenEventA(SYNCHRONIZE, FALSE, "GlassXP.GameAck.1");
            if (ReleaseSemaphore(gate, 1, NULL) && ack)
                WaitForSingleObject(ack, 5000u);
            if (ack)
                CloseHandle(ack);
            CloseHandle(gate);
        }
    }
#endif
}

int g9_present(void *hdc, int x, int y) {
    unsigned w, h, count;
    unsigned *buf;
    DWORD obj_type;
    RECT clip = { 0, 0, 0, 0 };
    RECT dst_rc = { 0, 0, 0, 0 };
    int clip_type = SIMPLEREGION;
    int x_end_ok = 0;
    int y_end_ok = 0;
    int need_dither;
    unsigned want_state;
    BITMAPINFO info;
    int lines;

    if (!current())
        return 0;

    if (!hdc) {
        GXP_GPU_REQ_HDR req;
        if (x != 0 || y != 0)
            return 0;
        if (!flush_draw_batch(0))
            return 0;
        init_hdr(&req, GXP_GPU_OP_SHOW);
        return ioctl_active(&req, (DWORD)sizeof(req), NULL, 0u, NULL);
    }

    obj_type = GetObjectType((HDC)hdc);
    if (obj_type == 0u)
        return 0;

    w = g_width;
    h = g_height;
    count = w * h;

    /* On Windows 2000 / XP (win32k.sys), check display-DC clipping before
     * multi-MiB readback or 4-bit dithering. Hidden, minimized, or fully
     * occluded windows still fence the GPU queue and verify live hardware
     * without transferring unused pixels or clobbering PRESENT_RAW. */
    if (obj_type == OBJ_DC) {
        int visible;
        x_end_ok = (x <= 0x7fffffff - (int)w) ? 1 : 0;
        y_end_ok = (y <= 0x7fffffff - (int)h) ? 1 : 0;
        dst_rc.left = x;
        dst_rc.top = y;
        dst_rc.right = x_end_ok ? (x + (int)w) : 0x7fffffff;
        dst_rc.bottom = y_end_ok ? (y + (int)h) : 0x7fffffff;
        clip_type = GetClipBox((HDC)hdc, &clip);
        if (clip_type == ERROR)
            return 0;
        if (clip_type == NULLREGION) {
            visible = 0;
        } else if (clip_type == SIMPLEREGION &&
                   clip.left <= clip.right && clip.top <= clip.bottom) {
            /* For SIMPLEREGION, clip is the exact clip rect; avoid an extra
             * Ring-0 NtGdiRectVisible syscall on every visible frame. */
            visible = (clip.left < dst_rc.right && clip.right > dst_rc.left &&
                       clip.top < dst_rc.bottom && clip.bottom > dst_rc.top) ? 1 : 0;
        } else {
            visible = RectVisible((HDC)hdc, &dst_rc) ? 1 : 0;
        }
        if (!visible) {
            if (g_batch_count != 0u)
                return flush_draw_batch(1);
            {
                GXP_GPU_REQ_HDR drain_req;
                init_hdr(&drain_req, GXP_GPU_OP_DRAIN);
                return ioctl_active(&drain_req, (DWORD)sizeof(drain_req), NULL, 0u, NULL);
            }
        }
    }

    if (!ensure_present_buf(count))
        return 0;
    buf = g_present_buf;

    need_dither = 0;
    if (obj_type == OBJ_DC) {
        int bpp = GetDeviceCaps((HDC)hdc, BITSPIXEL);
        if (bpp > 0 && bpp <= 4 &&
            bpp * GetDeviceCaps((HDC)hdc, PLANES) == 4 &&
            GetDeviceCaps((HDC)hdc, TECHNOLOGY) == DT_RASDISPLAY) {
            need_dither = 1;
        }
    }
    want_state = need_dither ? PRESENT_DITHER4 : PRESENT_RAW;

    if (g_present_state != want_state) {
        if (g_color_uniform) {
            if (!need_dither || (g_clear_color & 0x00808080u) != 0u) {
                unsigned i;
                for (i = 0u; i < count; ++i)
                    buf[i] = g_clear_color;
            } else {
                unsigned pat[4][4];
                unsigned r, c, row, col;
                for (r = 0u; r < 4u; ++r)
                    for (c = 0u; c < 4u; ++c)
                        pat[r][c] = dither4_dark(g_clear_color, r, c);
                for (row = 0u; row < h; ++row) {
                    unsigned *p = buf + row * w;
                    const unsigned *pr = pat[row & 3u];
                    for (col = 0u; col < w; ++col)
                        p[col] = pr[col & 3u];
                }
            }
            g_present_state = want_state;
        } else {
            if (g_present_state != PRESENT_RAW) {
                if (!readback_surface_raw())
                    return 0;
            }
            if (need_dither) {
                unsigned row, col;
                for (row = 0u; row < h; ++row) {
                    unsigned *p = buf + row * w;
                    for (col = 0u; col < w; ++col) {
                        unsigned c = p[col];
                        if ((c & 0x00808080u) == 0u)
                            p[col] = dither4_dark(c, row, col);
                    }
                }
                g_present_state = PRESENT_DITHER4;
            }
        }
    }

#ifdef GXP_USE_DIB_SECTION
    /* Persistent DIBSection + BitBlt avoids per-frame win32k.sys paged-pool
     * allocation, user-to-kernel DIB copy, and temporary SURFACE churn in
     * interpreted Ring-0. Fall back to SetDIBitsToDevice if BitBlt fails. */
    if (g_present_dc != NULL && g_present_dib != NULL &&
        g_present_dib_w == w && g_present_dib_h == h) {
        int bx = x, by = y, bw = (int)w, bh = (int)h, sx = 0, sy = 0;
        if (obj_type == OBJ_DC && clip_type == SIMPLEREGION &&
            x_end_ok && y_end_ok &&
            clip.left <= clip.right && clip.top <= clip.bottom) {
            int ix0 = (clip.left > dst_rc.left) ? clip.left : dst_rc.left;
            int iy0 = (clip.top > dst_rc.top) ? clip.top : dst_rc.top;
            int ix1 = (clip.right < dst_rc.right) ? clip.right : dst_rc.right;
            int iy1 = (clip.bottom < dst_rc.bottom) ? clip.bottom : dst_rc.bottom;
            if (ix0 < ix1 && iy0 < iy1) {
                bx = ix0;
                by = iy0;
                bw = (int)((unsigned)ix1 - (unsigned)ix0);
                bh = (int)((unsigned)iy1 - (unsigned)iy0);
                sx = (int)((unsigned)ix0 - (unsigned)x);
                sy = (int)((unsigned)iy0 - (unsigned)y);
            }
        }
        if (BitBlt((HDC)hdc, bx, by, bw, bh, g_present_dc, sx, sy, SRCCOPY)) {
            if (obj_type == OBJ_DC)
                note_display_transfer();
            return 1;
        }
    }
#endif

    gxpgpu_zero_bytes(&info, (unsigned)sizeof(info));
    info.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    lines = SetDIBitsToDevice((HDC)hdc, x, y, w, h, 0, 0, 0, h,
                              buf, &info, DIB_RGB_COLORS);
    if (obj_type == OBJ_DC && lines > 0 && lines <= (int)h &&
        (lines == (int)h || clip_reduces_rect(clip_type, &clip, &dst_rc)))
        note_display_transfer();
    if (lines == (int)h)
        return 1;

    if (obj_type == OBJ_DC && lines >= 0 && lines <= (int)h) {
        if (lines > 0 && clip_reduces_rect(clip_type, &clip, &dst_rc))
            return 1;
        /* Re-query clip state to handle concurrent window occlusion/clipping
         * (TOCTOU between the pre-readback GetClipBox and SetDIBitsToDevice). */
        {
            RECT post_clip;
            int post_type = GetClipBox((HDC)hdc, &post_clip);
            if (post_type == ERROR)
                return 0;
            if (post_type == NULLREGION || !RectVisible((HDC)hdc, &dst_rc))
                return 1;
            if (lines > 0 && clip_reduces_rect(post_type, &post_clip, &dst_rc))
                return 1;
        }
    }

    return 0;
}

#ifndef GXP_GPU_CLIENT_HOST_TEST
BOOL WINAPI DllMainCRTStartup(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)module;
    if (reason == DLL_PROCESS_ATTACH) {
        (void)g_gxpgpu_data_anchor;
        InitializeCriticalSection(&g_lock);
        g_lock_ready = 1;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        /* Explicit FreeLibrary: tear down cleanly even if unloaded from
         * another thread. On process exit, let NT kernel handle cleanup
         * invoke GxpGpuClose() outside loader lock. */
        if (reserved == NULL) {
            gxpgpu_teardown_session(1);
            if (g_lock_ready) {
                g_lock_ready = 0;
                DeleteCriticalSection(&g_lock);
            }
        }
    }
    return TRUE;
}
#endif
