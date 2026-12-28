/* GlassXP NT5 Graphics Transport & Kernel G9R1 End-to-End Host Harness.
 *
 * Compiles and executes the REAL:
 *   - gpu_kernel.c (NT5 kernel bounded whitelist backend)
 *   - gxp_gpu_client.c (NT5 user-mode GXPGPU.DLL transport)
 *   - local graphics core protocol.h, state.h, raster.h, render.h,
 *     geometry_engine.h
 * under host ASan + UBSan with faithful METHOD_BUFFERED buffer aliasing,
 * single-owner file handle arbitration, IRQL enforcement, and strict 5-port
 * hardware whitelist verification.
 */
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * 1. Minimal AuroraCsm firmware host environment for local core/render.h
 * ========================================================================= */
typedef uint8_t  CSM_U8;
typedef uint32_t CSM_U32;
typedef uint64_t CSM_U64;
typedef int      CSM_BOOL;
#define CSM_TRUE  1
#define CSM_FALSE 0

#include "protocol.h"
#include "state.h"

typedef struct {
    int Dirty;
} CSM_VGA;

typedef struct {
    void *Ctx;
    void (*PresentFb)(void *ctx, const unsigned *fb, unsigned w, unsigned h, unsigned pitch);
    uint64_t (*GetTicksNs)(void *ctx);
} CSM_HOST;

typedef struct CSM_MACHINE {
    CSM_U32 NumVcpus;
    CSM_VGA Vga;
    CSM_HOST Host;
    G9Surface G9;
} CSM_MACHINE;

static void CsmZeroMem(void *p, size_t n) { memset(p, 0, n); }
static void CsmMoveMem(void *d, const void *s, size_t n) { memmove(d, s, n); }
#define CsmLogMsg(m, ...) ((void)(m))

static uint64_t g_host_ticks_ns = 1000000000ULL;
static unsigned g_host_present_fb_calls = 0u;
static unsigned g_host_adapter_override = G9_T6031;
static int g_host_device_present = 1;
static int g_host_fail_next_draw = 0;

static uint64_t host_get_ticks_ns(void *ctx) {
    (void)ctx;
    g_host_ticks_ns += 2000000ULL;
    return g_host_ticks_ns;
}

static uint64_t GetNowNs(CSM_MACHINE *m) {
    return m->Host.GetTicksNs(m->Host.Ctx);
}

static void host_present_fb(void *ctx, const unsigned *fb, unsigned w, unsigned h, unsigned pitch) {
    (void)ctx; (void)fb; (void)w; (void)h; (void)pitch;
    g_host_present_fb_calls++;
}

static unsigned host_adapter_id(void) {
    return g_host_adapter_override;
}

#define G9_ADAPTER_ID() host_adapter_id()
#define G9_REP_STREAM 1
#define G9_GROUP_BACKEND 1

#include "raster.h"

static int G9Group(G9Surface *s, unsigned count) {
    unsigned saved[G9_WORDS];
    unsigned i;
    memcpy(saved, s->pending, sizeof(saved));
    for (i = 0u; i < count; ++i) {
        if (g_host_fail_next_draw) {
            g_host_fail_next_draw = 0;
            memcpy(s->pending, saved, sizeof(saved));
            return 0;
        }
        memcpy(s->pending, s->commands + i * G9_WORDS, G9_WORDS * sizeof(unsigned));
        if (!G9Raster(s)) {
            memcpy(s->pending, saved, sizeof(saved));
            return 0;
        }
    }
    memcpy(s->pending, saved, sizeof(saved));
    return 1;
}

#include "render.h"

static CSM_MACHINE g_csm;

static void csm_reset(unsigned num_vcpus, int present, unsigned adapter) {
    memset(&g_csm, 0, sizeof(g_csm));
    g_csm.NumVcpus = num_vcpus;
    g_csm.Host.PresentFb = host_present_fb;
    g_csm.Host.GetTicksNs = host_get_ticks_ns;
    g_host_device_present = present;
    g_host_adapter_override = adapter;
    g_host_present_fb_calls = 0u;
    g_host_fail_next_draw = 0;
}

/* =========================================================================
 * 2. Minimal NT5 Kernel DDK shim + strict 5-port whitelist monitor -> gpu_kernel.c
 * ========================================================================= */
typedef int32_t   NTSTATUS;
typedef uint8_t   UCHAR, *PUCHAR;
typedef uint32_t  ULONG, *PULONG;
typedef int32_t   LONG;
typedef void      VOID, *PVOID;
typedef uintptr_t ULONG_PTR;

#define PASSIVE_LEVEL                0u
#define DISPATCH_LEVEL               2u
#define STATUS_SUCCESS               ((NTSTATUS)0x00000000)
#define STATUS_UNSUCCESSFUL          ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER     ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE        ((NTSTATUS)0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL      ((NTSTATUS)0xC0000023)
#define STATUS_DEVICE_BUSY           ((NTSTATUS)0x80000011)
#define STATUS_DEVICE_NOT_READY      ((NTSTATUS)0xC00000A3)
#define STATUS_NOT_SUPPORTED         ((NTSTATUS)0xC00000BB)
#define STATUS_IO_DEVICE_ERROR       ((NTSTATUS)0xC0000185)
#define STATUS_INVALID_DEVICE_STATE  ((NTSTATUS)0xC0000184)
#define NT_SUCCESS(s)                ((NTSTATUS)(s) >= 0)

static unsigned g_irql = PASSIVE_LEVEL;
static unsigned g_port_reads = 0u;
static unsigned g_port_writes = 0u;

static unsigned KeGetCurrentIrql(void) { return g_irql; }

static void assert_whitelisted_port(ULONG port, int is_write) {
    assert(port == G9_BASE || port == G9_DATA || port == G9_STATUS ||
           port == G9_ADAPTER || port == G9_TIMING);
    if (is_write)
        assert(port == G9_BASE || port == G9_DATA);
}

static ULONG READ_PORT_ULONG(PULONG port_ptr) {
    ULONG port = (ULONG)(uintptr_t)port_ptr;
    assert_whitelisted_port(port, 0);
    g_port_reads++;
    if (!g_host_device_present)
        return 0xffffffffu;
    return G9Get(&g_csm, port);
}

static VOID WRITE_PORT_ULONG(PULONG port_ptr, ULONG val) {
    ULONG port = (ULONG)(uintptr_t)port_ptr;
    assert_whitelisted_port(port, 1);
    g_port_writes++;
    if (!g_host_device_present)
        return;
    G9Put(&g_csm, port, val);
}

static VOID WRITE_PORT_BUFFER_ULONG(PULONG port_ptr, PULONG buf, ULONG count) {
    ULONG i;
    ULONG port = (ULONG)(uintptr_t)port_ptr;
    assert(port == G9_DATA);
    for (i = 0u; i < count; ++i)
        WRITE_PORT_ULONG(port_ptr, buf[i]);
}

static VOID READ_PORT_BUFFER_ULONG(PULONG port_ptr, PULONG buf, ULONG count) {
    ULONG i;
    ULONG port = (ULONG)(uintptr_t)port_ptr;
    assert(port == G9_DATA);
    for (i = 0u; i < count; ++i)
        buf[i] = READ_PORT_ULONG(port_ptr);
}

#define GXP_GPU_KERNEL_HOST_TEST 1
#include "gpu_kernel.c"

/* =========================================================================
 * 3. Minimal Win32 + NT5 Bridge METHOD_BUFFERED IOCTL Simulator -> gxp_gpu_client.c
 * ========================================================================= */
typedef uint16_t  WORD;
typedef uint32_t  DWORD, UINT;
typedef int32_t   BOOL;
typedef size_t    SIZE_T;
typedef void     *HANDLE, *LPVOID, *HDC, *HINSTANCE;
typedef const char *LPCSTR;

#define TRUE  1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ         0x80000000u
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define FILE_SHARE_WRITE     0x00000002u
#define OPEN_EXISTING        3u
#define GMEM_FIXED           0u
#define OBJ_DC               3u
#define OBJ_MEMDC            10u
#define TECHNOLOGY           2u
#define DT_RASDISPLAY        1u
#define BITSPIXEL            12u
#define PLANES               14u
#define BI_RGB               0u
#define DIB_RGB_COLORS       0u
#define ERROR                0
#define NULLREGION           1
#define SIMPLEREGION         2
#define COMPLEXREGION        3

typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { int dummy; } CRITICAL_SECTION;
typedef struct {
    DWORD biSize;
    LONG  biWidth;
    LONG  biHeight;
    WORD  biPlanes;
    WORD  biBitCount;
    DWORD biCompression;
    DWORD biSizeImage;
    LONG  biXPelsPerMeter;
    LONG  biYPelsPerMeter;
    DWORD biClrUsed;
    DWORD biClrImportant;
} BITMAPINFOHEADER;
typedef struct {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[1];
} BITMAPINFO;

static size_t g_alloc_live = 0u;
static unsigned g_open_handles = 0u;
static HANDLE g_gpu_owner_handle = INVALID_HANDLE_VALUE;
static unsigned g_handle_seq = 100u;
static DWORD g_fake_tid = 42u;
static int g_bridge_present = 1;
static unsigned g_ioctl_count = 0u;

typedef struct {
    unsigned obj_type;
    unsigned bpp;
    unsigned w, h;
    unsigned *pixels;
    int clip_type;
    RECT clip_box;
    int rect_visible_override; /* -1 = compute from clip_box, 0 = FALSE, 1 = TRUE */
    int dib_lines_override;    /* -1 = normal h, >=0 = explicit return value */
    int post_clip_type;        /* -1 = keep clip_type, else switch during SetDIBitsToDevice */
    RECT post_clip_box;
    int post_rect_visible;     /* -1 = keep, 0 = FALSE, 1 = TRUE */
    unsigned dib_calls;
} FakeDC;

static void fake_dc_init(FakeDC *dc, unsigned obj_type, unsigned bpp) {
    memset(dc, 0, sizeof(*dc));
    dc->obj_type = obj_type;
    dc->bpp = bpp;
    dc->clip_type = SIMPLEREGION;
    dc->clip_box.left = 0;
    dc->clip_box.top = 0;
    dc->clip_box.right = (LONG)G9_MAX_W;
    dc->clip_box.bottom = (LONG)G9_MAX_H;
    dc->rect_visible_override = -1;
    dc->dib_lines_override = -1;
    dc->post_clip_type = -1;
    dc->post_rect_visible = -1;
}

static void EnterCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static void LeaveCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static DWORD GetCurrentThreadId(void) { return g_fake_tid; }

static LPVOID GlobalAlloc(UINT flags, SIZE_T bytes) {
    void *p;
    (void)flags;
    p = calloc(1u, bytes ? bytes : 1u);
    if (p) g_alloc_live++;
    return p;
}

static LPVOID GlobalFree(LPVOID p) {
    if (p) {
        assert(g_alloc_live > 0u);
        g_alloc_live--;
        free(p);
    }
    return NULL;
}

static HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD share, void *sa,
                          DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)sa; (void)flags; (void)tmpl;
    assert(strcmp(name, GXP_PATH) == 0);
    assert(access == (GENERIC_READ | GENERIC_WRITE));
    assert(share == (FILE_SHARE_READ | FILE_SHARE_WRITE));
    assert(disp == OPEN_EXISTING);
    if (!g_bridge_present)
        return INVALID_HANDLE_VALUE;
    g_open_handles++;
    return (HANDLE)(uintptr_t)(++g_handle_seq);
}

static BOOL CloseHandle(HANDLE h) {
    assert(h != INVALID_HANDLE_VALUE && h != NULL);
    assert(g_open_handles > 0u);
    g_open_handles--;
    if (h == g_gpu_owner_handle) {
        GxpGpuClose();
        g_gpu_owner_handle = INVALID_HANDLE_VALUE;
    }
    return TRUE;
}

/* Faithful NT5 METHOD_BUFFERED + single GPU owner file simulator. */
static BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                            LPVOID out_buf, DWORD out_len, DWORD *bytes_ret,
                            void *overlapped) {
    size_t sys_len;
    unsigned char *sys_buf;
    ULONG written = 0u;
    NTSTATUS st;
    ULONG op = 0u;

    assert(overlapped == NULL);
    assert(h != INVALID_HANDLE_VALUE && h != NULL);
    assert(code == (DWORD)GXP_IOCTL_GPU);
    if (bytes_ret) *bytes_ret = 0u;
    g_ioctl_count++;

    if (in_buf && in_len >= sizeof(GXP_GPU_REQ_HDR))
        op = ((const GXP_GPU_REQ_HDR *)in_buf)->op;

    /* Match drivers/bridge/bridge.c exact single-owner semantics: any GXP_IOCTL_GPU
     * claims b->gpu until owner handle cleanup (CloseHandle -> GxpGpuClose). */
    if (g_gpu_owner_handle != INVALID_HANDLE_VALUE && g_gpu_owner_handle != h)
        return FALSE;
    g_gpu_owner_handle = h;
    (void)op;

    sys_len = (in_len > out_len) ? (size_t)in_len : (size_t)out_len;
    sys_buf = (unsigned char *)malloc(sys_len ? sys_len : 1u);
    assert(sys_buf != NULL);
    if (sys_len)
        memset(sys_buf, 0xA5, sys_len);
    if (in_buf && in_len)
        memcpy(sys_buf, in_buf, in_len);

    st = GxpGpu(sys_buf, (ULONG)in_len, (ULONG)out_len, &written);
    assert(written <= (ULONG)out_len);

    if (NT_SUCCESS(st)) {
        if (out_buf && written)
            memcpy(out_buf, sys_buf, written);
        if (bytes_ret)
            *bytes_ret = (DWORD)written;
    }
    free(sys_buf);
    return NT_SUCCESS(st) ? TRUE : FALSE;
}

static DWORD GetObjectType(HDC hdc) {
    const FakeDC *dc = (const FakeDC *)hdc;
    return dc ? dc->obj_type : 0u;
}

static int GetDeviceCaps(HDC hdc, int idx) {
    const FakeDC *dc = (const FakeDC *)hdc;
    if (!dc) return 0;
    if (idx == TECHNOLOGY) return DT_RASDISPLAY;
    if (idx == BITSPIXEL) return (int)dc->bpp;
    if (idx == PLANES) return 1;
    return 0;
}

static int GetClipBox(HDC hdc, RECT *rc) {
    const FakeDC *dc = (const FakeDC *)hdc;
    if (!dc || !rc) return ERROR;
    *rc = dc->clip_box;
    return dc->clip_type;
}

static BOOL RectVisible(HDC hdc, const RECT *rc) {
    const FakeDC *dc = (const FakeDC *)hdc;
    if (!dc || !rc || dc->clip_type == ERROR || dc->clip_type == NULLREGION)
        return FALSE;
    if (dc->rect_visible_override >= 0)
        return dc->rect_visible_override ? TRUE : FALSE;
    return (rc->left < dc->clip_box.right && rc->right > dc->clip_box.left &&
            rc->top < dc->clip_box.bottom && rc->bottom > dc->clip_box.top) ? TRUE : FALSE;
}

static int SetDIBitsToDevice(HDC hdc, int x, int y, DWORD w, DWORD h,
                             int sx, int sy, UINT start, UINT lines,
                             const void *bits, const BITMAPINFO *bmi, UINT usage) {
    FakeDC *dc = (FakeDC *)hdc;
    int ret = (int)h;
    (void)x; (void)y; (void)sx; (void)sy; (void)start; (void)usage;
    assert(dc && bits && bmi);
    assert(bmi->bmiHeader.biBitCount == 32 && bmi->bmiHeader.biCompression == BI_RGB);
    assert(bmi->bmiHeader.biWidth == (LONG)w && bmi->bmiHeader.biHeight == -(LONG)h);
    assert(lines == h);
    dc->dib_calls++;
    if (dc->w != w || dc->h != h) {
        free(dc->pixels);
        dc->pixels = (unsigned *)malloc((size_t)w * (size_t)h * sizeof(unsigned));
        assert(dc->pixels != NULL);
        dc->w = w;
        dc->h = h;
    }
    memcpy(dc->pixels, bits, (size_t)w * (size_t)h * sizeof(unsigned));
    if (dc->dib_lines_override >= 0)
        ret = dc->dib_lines_override;
    if (dc->post_clip_type >= 0) {
        dc->clip_type = dc->post_clip_type;
        dc->clip_box = dc->post_clip_box;
    }
    if (dc->post_rect_visible >= 0)
        dc->rect_visible_override = dc->post_rect_visible;
    return ret;
}

#define GXP_GPU_CLIENT_HOST_TEST 1
#include "gxp_gpu_client.c"

/* =========================================================================
 * 4. End-to-End Test Suites
 * ========================================================================= */

static void suite_kernel_security_and_admission(void) {
    unsigned char buf[128];
    ULONG written = 0xdeadbeefu;
    GXP_GPU_REQ_HDR hdr;
    GXP_GPU_OPEN_REQ open_req;
    GXP_GPU_PROBE_RESP *probe_resp;
    GXP_GPU_UPLOAD_CHUNK_HDR chunk_hdr;
    GXP_GPU_READ_REQ read_req;
    GXP_GPU_DRAW_EX_REQ draw_ex;
    unsigned before_writes;

    csm_reset(1u, 1, G9_T6031);
    GxpGpuClose();

    /* 1. Null pointers / IRQL / malformed header */
    assert(GxpGpu(buf, sizeof(buf), sizeof(buf), NULL) == STATUS_INVALID_PARAMETER);

    g_irql = DISPATCH_LEVEL;
    written = 99u;
    assert(GxpGpu(buf, sizeof(buf), sizeof(buf), &written) == STATUS_INVALID_DEVICE_STATE);
    assert(written == 0u);
    g_irql = PASSIVE_LEVEL;

    before_writes = g_port_writes;
    assert(GxpGpu(NULL, sizeof(hdr), sizeof(buf), &written) == STATUS_INVALID_PARAMETER);
    assert(GxpGpu(buf, 8u, sizeof(buf), &written) == STATUS_INVALID_PARAMETER);

    memset(&hdr, 0, sizeof(hdr));
    hdr.version = 99u; hdr.op = GXP_GPU_OP_PROBE;
    assert(GxpGpu(&hdr, sizeof(hdr), sizeof(buf), &written) == STATUS_INVALID_PARAMETER);
    hdr.version = GXP_GPU_ABI_VERSION; hdr.flags = 1u;
    assert(GxpGpu(&hdr, sizeof(hdr), sizeof(buf), &written) == STATUS_INVALID_PARAMETER);
    hdr.flags = 0u; hdr.reserved = 1u;
    assert(GxpGpu(&hdr, sizeof(hdr), sizeof(buf), &written) == STATUS_INVALID_PARAMETER);
    hdr.reserved = 0u; hdr.op = 999u;
    assert(GxpGpu(&hdr, sizeof(hdr), sizeof(buf), &written) == STATUS_INVALID_DEVICE_REQUEST);
    assert(g_port_writes == before_writes);

    /* 2. Absent G9R1 hardware (0xFFFFFFFF): PROBE read-only, OPEN fails closed w/ 0 writes */
    csm_reset(1u, 0, 0u);
    before_writes = g_port_writes;
    memset(buf, 0, sizeof(buf));
    hdr.version = GXP_GPU_ABI_VERSION; hdr.op = GXP_GPU_OP_PROBE; hdr.flags = 0u; hdr.reserved = 0u;
    memcpy(buf, &hdr, sizeof(hdr));
    assert(GxpGpu(buf, sizeof(hdr), 4u, &written) == STATUS_BUFFER_TOO_SMALL);
    assert(written == 0u);
    assert(GxpGpu(buf, sizeof(hdr), sizeof(GXP_GPU_PROBE_RESP), &written) == STATUS_SUCCESS);
    assert(written == sizeof(GXP_GPU_PROBE_RESP));
    probe_resp = (GXP_GPU_PROBE_RESP *)buf;
    assert(probe_resp->magic == 0xffffffffu && probe_resp->adapter == 0u && probe_resp->flags == 0u);

    open_req.hdr = hdr; open_req.hdr.op = GXP_GPU_OP_OPEN;
    open_req.width = 64u; open_req.height = 64u;
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_NO_SUCH_DEVICE);
    assert(g_port_writes == before_writes);

    /* 3. Inactive AGX (G9_MAGIC present, adapter == 0): fails closed w/ 0 writes */
    csm_reset(1u, 1, 0u);
    before_writes = g_port_writes;
    memcpy(buf, &hdr, sizeof(hdr));
    assert(GxpGpu(buf, sizeof(hdr), sizeof(GXP_GPU_PROBE_RESP), &written) == STATUS_SUCCESS);
    assert((probe_resp->flags & GXP_GPU_PROBE_MAGIC_OK) != 0u);
    assert((probe_resp->flags & GXP_GPU_PROBE_HW_T6031) == 0u);
    assert(probe_resp->adapter == 0u);
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_DEVICE_NOT_READY);
    assert(g_port_writes == before_writes);
    assert(g9_begin(64u, 64u) == 0);
    assert(strcmp(g9_renderer(), "Apple M3 Max") != 0);
    assert(g9_timing() == 0u);

    /* 4. CPU/Reference comparator (G9_COMPARATOR): MUST fail closed w/ 0 writes (NO silent CPU fallback!) */
    csm_reset(1u, 1, G9_COMPARATOR);
    before_writes = g_port_writes;
    memcpy(buf, &hdr, sizeof(hdr));
    assert(GxpGpu(buf, sizeof(hdr), sizeof(GXP_GPU_PROBE_RESP), &written) == STATUS_SUCCESS);
    assert((probe_resp->flags & GXP_GPU_PROBE_COMPARATOR) != 0u);
    assert((probe_resp->flags & GXP_GPU_PROBE_HW_T6031) == 0u);
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_DEVICE_NOT_READY);
    assert(g_port_writes == before_writes);
    assert(g9_begin(64u, 64u) == 0);
    assert(strcmp(g9_renderer(), "Apple M3 Max") != 0);
    assert(g9_timing() == 0u);

    /* 5. Live T6031 validation bounds + integer overflow + dropout + abort */
    csm_reset(1u, 1, G9_T6031);
    open_req.width = 0u; open_req.height = 64u;
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_INVALID_PARAMETER);
    open_req.width = 1281u; open_req.height = 64u;
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_INVALID_PARAMETER);
    open_req.width = 64u; open_req.height = 64u;
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_SUCCESS);
    /* Second OPEN rejected */
    memcpy(buf, &open_req, sizeof(open_req));
    assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_DEVICE_BUSY);

    /* Integer-overflowing upload chunk rejected before touching hardware */
    before_writes = g_port_writes;
    {
        GXP_GPU_UPLOAD_BEGIN_REQ upb;
        upb.hdr = hdr; upb.hdr.op = GXP_GPU_OP_UPLOAD_BEGIN;
        upb.kind = GXP_GPU_UPLOAD_IMAGE; upb.width = 4u; upb.height = 4u;
        assert(GxpGpu(&upb, sizeof(upb), 0u, &written) == STATUS_SUCCESS);
    }
    before_writes = g_port_writes;
    chunk_hdr.hdr = hdr; chunk_hdr.hdr.op = GXP_GPU_OP_UPLOAD_CHUNK;
    chunk_hdr.word_count = 0x40000001u;
    assert(GxpGpu(&chunk_hdr, sizeof(chunk_hdr) + 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
    chunk_hdr.word_count = GXP_GPU_MAX_CHUNK_WORDS + 1u;
    assert(GxpGpu(&chunk_hdr, sizeof(chunk_hdr), 0u, &written) == STATUS_INVALID_PARAMETER);
    /* BIND before upload complete rejected */
    hdr.op = GXP_GPU_OP_BIND_TEXTURE;
    assert(GxpGpu(&hdr, sizeof(hdr), 0u, &written) == STATUS_INVALID_DEVICE_STATE);
    /* Non-upload DRAW rejected while upload active */
    memset(&draw_ex, 0, sizeof(draw_ex));
    draw_ex.hdr.version = GXP_GPU_ABI_VERSION; draw_ex.hdr.op = GXP_GPU_OP_DRAW_EX;
    assert(GxpGpu(&draw_ex, sizeof(draw_ex), 0u, &written) == STATUS_INVALID_DEVICE_STATE);
    assert(g_port_writes == before_writes);
    /* UPLOAD_ABORT cleans partial upload without killing live surface */
    hdr.op = GXP_GPU_OP_UPLOAD_ABORT;
    assert(GxpGpu(&hdr, sizeof(hdr), 0u, &written) == STATUS_SUCCESS);

    /* Unbound texture draw + malformed DRAW/DRAW_EX/DRAW_FX rejected with 0 port writes */
    before_writes = g_port_writes;
    draw_ex.words[9] = G9_TEX;
    assert(GxpGpu(&draw_ex, sizeof(draw_ex), 0u, &written) == STATUS_INVALID_DEVICE_STATE);
    draw_ex.words[9] = 0x00000100u; /* invalid reserved flag bit */
    assert(GxpGpu(&draw_ex, sizeof(draw_ex), 0u, &written) == STATUS_INVALID_PARAMETER);
    draw_ex.words[9] = G9_ZTEST;
    draw_ex.words[10] = 65536u; /* Z out of [0..65535] */
    assert(GxpGpu(&draw_ex, sizeof(draw_ex), 0u, &written) == STATUS_INVALID_PARAMETER);
    {
        GXP_GPU_DRAW_REQ bad_draw;
        memset(&bad_draw, 0, sizeof(bad_draw));
        bad_draw.hdr.version = GXP_GPU_ABI_VERSION;
        bad_draw.hdr.op = GXP_GPU_OP_DRAW;
        bad_draw.words[0] = 2u * G9_POINT_BIAS; /* x out of bounds */
        assert(GxpGpu(&bad_draw, sizeof(bad_draw), 0u, &written) == STATUS_INVALID_PARAMETER);
    }
    {
        GXP_GPU_DRAW_FX_REQ bad_fx;
        memset(&bad_fx, 0, sizeof(bad_fx));
        bad_fx.hdr.version = GXP_GPU_ABI_VERSION;
        bad_fx.hdr.op = GXP_GPU_OP_DRAW_FX;
        bad_fx.words[9] = G9_FOG;
        bad_fx.words[19] = 1u; /* non-zero persp bits without G9_PERSP */
        assert(GxpGpu(&bad_fx, sizeof(bad_fx), 0u, &written) == STATUS_INVALID_PARAMETER);
    }
    assert(g_port_writes == before_writes);

    /* Out-of-bounds READ_PIXELS and small output buffer rejected */
    read_req.hdr = hdr; read_req.hdr.op = GXP_GPU_OP_READ_PIXELS;
    read_req.x = 64u; read_req.y = 0u; read_req.count = 1u;
    assert(GxpGpu(&read_req, sizeof(read_req), 4u, &written) == STATUS_INVALID_PARAMETER);
    read_req.x = 0u; read_req.y = 0u; read_req.count = 2u;
    assert(GxpGpu(&read_req, sizeof(read_req), 4u, &written) == STATUS_BUFFER_TOO_SMALL);

    /* Kernel pure-integer G9Geometry + G9NativeLight + G9Input validation:
     * malformed geometry must be rejected with 0 port writes and MUST NOT
     * kill the live session. */
    {
        unsigned gbuf[sizeof(GXP_GPU_GEOMETRY_HDR) / 4u + G9_GEOMETRY_WORDS(3u)];
        GXP_GPU_GEOMETRY_HDR *gh = (GXP_GPU_GEOMETRY_HDR *)gbuf;
        G9Geometry g;
        unsigned unlit_words = G9_GEOMETRY_WORDS(3u) - G9_LIGHT_WORDS;
        unsigned lit_words = G9_GEOMETRY_WORDS(3u);

        memset(&g, 0, sizeof(g));
        g.version = G9_GEOMETRY_V1;
        g.count = 3u;
        g.mode = G9_TRIANGLES;
        g.mvp[0] = 1.0f; g.mvp[5] = 1.0f; g.mvp[10] = 1.0f; g.mvp[15] = 1.0f;
        g.vp.width = 64u; g.vp.height = 64u; g.vp.fb_height = 64u;
        g.vp.near_z = 0.0f; g.vp.far_z = 1.0f;
        g.vertices[0].position[3] = 1.0f;
        g.vertices[1].position[3] = 1.0f;
        g.vertices[2].position[3] = 1.0f;

        before_writes = g_port_writes;
        gh->hdr = hdr; gh->hdr.op = GXP_GPU_OP_GEOMETRY;

        /* near_z > 1.0f rejected before hardware */
        g.vp.near_z = 1.5f;
        gh->word_count = unlit_words;
        memcpy(gbuf + sizeof(*gh) / 4u, &g, G9_PREFIX_WORDS * 4u);
        memcpy(gbuf + sizeof(*gh) / 4u + G9_PREFIX_WORDS, g.vertices, 3u * sizeof(G9Input));
        assert(GxpGpu(gbuf, sizeof(*gh) + unlit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        g.vp.near_z = 0.0f;

        /* mvp > 1.0e12f rejected before hardware */
        g.mvp[0] = 2.0e12f;
        memcpy(gbuf + sizeof(*gh) / 4u, &g, G9_PREFIX_WORDS * 4u);
        assert(GxpGpu(gbuf, sizeof(*gh) + unlit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        g.mvp[0] = 1.0f;

        /* vertex UV > 32.0f rejected before hardware */
        g.vertices[1].uv[0] = 33.0f;
        memcpy(gbuf + sizeof(*gh) / 4u, &g, G9_PREFIX_WORDS * 4u);
        memcpy(gbuf + sizeof(*gh) / 4u + G9_PREFIX_WORDS, g.vertices, 3u * sizeof(G9Input));
        assert(GxpGpu(gbuf, sizeof(*gh) + unlit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        g.vertices[1].uv[0] = 0.0f;

        /* G9NativeLight non-zero pad / unused slot / bad alpha rejected */
        g.light.enabled = 1u;
        g.light.light_count = 1u;
        g.light.alpha = 1.0f;
        g.light.pad[0] = 1u;
        gh->word_count = lit_words;
        memcpy(gbuf + sizeof(*gh) / 4u, &g, lit_words * 4u);
        assert(GxpGpu(gbuf, sizeof(*gh) + lit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        g.light.pad[0] = 0u;
        g.light.light_diff[2][0] = 1.0f; /* unused light slot non-zero */
        memcpy(gbuf + sizeof(*gh) / 4u, &g, lit_words * 4u);
        assert(GxpGpu(gbuf, sizeof(*gh) + lit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        g.light.light_diff[2][0] = 0.0f;
        g.light.alpha = -0.1f;
        memcpy(gbuf + sizeof(*gh) / 4u, &g, lit_words * 4u);
        assert(GxpGpu(gbuf, sizeof(*gh) + lit_words * 4u, 0u, &written) == STATUS_INVALID_PARAMETER);
        assert(g_port_writes == before_writes);

        /* Session is still healthy after rejected geometry packets */
        {
            GXP_GPU_CLEAR_REQ clr;
            clr.hdr = hdr; clr.hdr.op = GXP_GPU_OP_CLEAR; clr.argb = 0xff223344u;
            assert(GxpGpu(&clr, sizeof(clr), 0u, &written) == STATUS_SUCCESS);
        }
    }

    /* Headless G9_SHOW failure (PresentFb == NULL) must NOT latch g_gpu.failed */
    {
        GXP_GPU_REQ_HDR show_req = hdr;
        GXP_GPU_CLEAR_REQ clr;
        show_req.op = GXP_GPU_OP_SHOW;
        g_csm.Host.PresentFb = NULL;
        assert(GxpGpu(&show_req, sizeof(show_req), 0u, &written) == STATUS_IO_DEVICE_ERROR);
        g_csm.Host.PresentFb = host_present_fb;
        clr.hdr = hdr; clr.hdr.op = GXP_GPU_OP_CLEAR; clr.argb = 0xff223344u;
        assert(GxpGpu(&clr, sizeof(clr), 0u, &written) == STATUS_SUCCESS);
    }

    /* Deferred G9Drain failure during GXP_GPU_OP_READ_PIXELS latches g_gpu.failed */
    {
        GXP_GPU_DRAW_REQ dreq;
        GXP_GPU_CLEAR_REQ clr;
        ULONG px_out = 0u;
        memset(&dreq, 0, sizeof(dreq));
        dreq.hdr = hdr; dreq.hdr.op = GXP_GPU_OP_DRAW;
        dreq.words[0] = G9_POINT_BIAS; dreq.words[1] = G9_POINT_BIAS; dreq.words[2] = 0xffff0000u;
        dreq.words[3] = G9_POINT_BIAS + 32u * 16u; dreq.words[4] = G9_POINT_BIAS; dreq.words[5] = 0xffff0000u;
        dreq.words[6] = G9_POINT_BIAS; dreq.words[7] = G9_POINT_BIAS + 32u * 16u; dreq.words[8] = 0xffff0000u;
        assert(GxpGpu(&dreq, sizeof(dreq), 0u, &written) == STATUS_SUCCESS);
        g_host_fail_next_draw = 1;
        read_req.hdr = hdr; read_req.hdr.op = GXP_GPU_OP_READ_PIXELS;
        read_req.x = 4u; read_req.y = 4u; read_req.count = 1u;
        memcpy(buf, &read_req, sizeof(read_req));
        assert(GxpGpu(buf, sizeof(read_req), sizeof(px_out), &written) == STATUS_IO_DEVICE_ERROR);
        /* Subsequent commands fail closed with 0 port writes until CLOSE */
        before_writes = g_port_writes;
        clr.hdr = hdr; clr.hdr.op = GXP_GPU_OP_CLEAR; clr.argb = 0xff112233u;
        assert(GxpGpu(&clr, sizeof(clr), 0u, &written) == STATUS_IO_DEVICE_ERROR);
        assert(g_port_writes == before_writes);
        GxpGpuClose();
        /* Reopen for dropout test below */
        open_req.width = 64u; open_req.height = 64u;
        memcpy(buf, &open_req, sizeof(open_req));
        assert(GxpGpu(buf, sizeof(open_req), sizeof(GXP_GPU_OPEN_RESP), &written) == STATUS_SUCCESS);
    }

    /* Live mid-session hardware dropout latches failure; GxpGpuClose resets cleanly */
    g_host_adapter_override = 0u;
    {
        GXP_GPU_CLEAR_REQ clr;
        clr.hdr = hdr; clr.hdr.op = GXP_GPU_OP_CLEAR; clr.argb = 0xff112233u;
        assert(GxpGpu(&clr, sizeof(clr), 0u, &written) == STATUS_DEVICE_NOT_READY);
    }
    /* Sticky failure stays latched even if adapter flips back before CLOSE */
    g_host_adapter_override = G9_T6031;
    {
        GXP_GPU_CLEAR_REQ clr;
        clr.hdr = hdr; clr.hdr.op = GXP_GPU_OP_CLEAR; clr.argb = 0xff112233u;
        assert(GxpGpu(&clr, sizeof(clr), 0u, &written) == STATUS_IO_DEVICE_ERROR);
    }
    GxpGpuClose();
    assert(g_csm.G9.width == 0u);

    /* Owner crash cleanup via CloseHandle invokes GxpGpuClose() */
    assert(g9_begin(32u, 32u) == 1);
    assert(g9_present(NULL, 0, 0) == 1);
    assert(g_csm.G9.visible == 1u);
    /* Simulate owner handle disappearing without g9_end() */
    assert(g_gpu_owner_handle != INVALID_HANDLE_VALUE);
    {
        HANDLE h = g_gpu_owner_handle;
        g_dev = INVALID_HANDLE_VALUE;
        GlobalFree(g_io_buf); g_io_buf = NULL;
        g_thread = 0u;
        CloseHandle(h);
    }
    assert(g_csm.G9.width == 0u && g_csm.G9.visible == 0u);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("[E2E] kernel_security_and_admission PASS\n");
}

static void suite_full_transport(unsigned num_vcpus, const char *label) {
    static const G9Vertex left[3] = {
        { -4.0f, -4.0f, 0.0f, 0xffe73b4bu },
        { 64.0f,  0.0f, 0.0f, 0xffe73b4bu },
        {  0.0f, 64.0f, 0.0f, 0xffe73b4bu }
    };
    static const G9Vertex right[3] = {
        {  0.0f, 64.0f, 0.0f, 0xff162b47u },
        { 64.0f, 64.0f, 0.0f, 0xff162b47u },
        { 64.0f,  0.0f, 0.0f, 0xff162b47u }
    };
    FakeDC memdc, vgadc, dispdc;
    unsigned px = 0u;

    fake_dc_init(&memdc, OBJ_MEMDC, 32u);
    fake_dc_init(&vgadc, OBJ_DC, 4u);
    fake_dc_init(&dispdc, OBJ_DC, 32u);

    csm_reset(num_vcpus, 1, G9_T6031);
    GxpGpuClose();

    assert(strcmp(g9_renderer(), "Apple M3 Max") == 0);
    assert((g9_timing() >> 24) == 60u);

    /* 1. Basic 64x64 coverage + GDI raw & 4-bit dither + owner handle reuse */
    assert(g9_begin(1281u, 800u) == 0);
    assert(g9_begin(64u, 64u) == 1);
    /* Querying renderer/timing while session open reuses owner handle cleanly */
    assert(strcmp(g9_renderer(), "Apple M3 Max") == 0);
    assert((g9_timing() >> 24) == 60u);
    assert(g_open_handles == 1u);

    /* Second concurrent client handle cannot open while owner holds session */
    {
        HANDLE h2 = CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, 0u, NULL);
        GXP_GPU_OPEN_REQ o2;
        GXP_GPU_OPEN_RESP r2;
        DWORD br = 0u;
        memset(&o2, 0, sizeof(o2));
        o2.hdr.version = GXP_GPU_ABI_VERSION;
        o2.hdr.op = GXP_GPU_OP_OPEN;
        o2.width = 32u; o2.height = 32u;
        assert(!DeviceIoControl(h2, GXP_IOCTL_GPU, &o2, sizeof(o2), &r2, sizeof(r2), &br, NULL));
        CloseHandle(h2);
    }

    assert(g9_clear(0xff0e1632u) == 1);
    assert(g9_read(64u, 0u, &px) == 0);
    assert(g9_triangle(left) == 1);
    assert(g9_read(2u, 2u, &px) == 1 && px == 0xffe73b4bu);
    assert(g9_read(63u, 63u, &px) == 1 && px == 0xff0e1632u);
    assert(g9_read(31u, 32u, &px) == 1 && px == 0xff0e1632u);
    assert(g9_triangle(right) == 1);
    assert(g9_read(31u, 32u, &px) == 1 && px == 0xff162b47u);
    assert(g9_present(&memdc, 0, 0) == 1);
    assert(memdc.pixels[2u * 64u + 2u] == 0xffe73b4bu);
    assert(memdc.pixels[32u * 64u + 31u] == 0xff162b47u);
    /* 4-bit VGA dither preserves raw surface pixels for subsequent g9_read */
    assert(g9_present(&vgadc, 0, 0) == 1);
    assert(g9_read(31u, 32u, &px) == 1 && px == 0xff162b47u);

    /* 2. Inline texture + depth + alpha test + blend via g9_triangle_ex */
    {
        static const unsigned tex2x2[4] = {
            0xfff0141eu, 0xff14dc28u, 0xff1e32e6u, 0xffe6d214u
        };
        static const G9VertexEx tri_far[3] = {
            {  0.0f,  0.0f, 0.8f, 0xffffffffu, 0.0f, 0.0f },
            { 64.0f,  0.0f, 0.8f, 0xffffffffu, 1.0f, 0.0f },
            {  0.0f, 64.0f, 0.8f, 0xffffffffu, 0.0f, 1.0f }
        };
        static const G9VertexEx tri_near[3] = {
            {  0.0f,  0.0f, 0.2f, 0x8000ff00u, 0.0f, 0.0f },
            { 32.0f,  0.0f, 0.2f, 0x8000ff00u, 0.0f, 0.0f },
            {  0.0f, 32.0f, 0.2f, 0x8000ff00u, 0.0f, 0.0f }
        };
        assert(g9_texture(2u, 2u, tex2x2) == 1);
        /* Cache hit skips upload */
        assert(g9_texture(2u, 2u, tex2x2) == 1);
        assert(g9_clear(0xff000000u) == 1);
        assert(g9_depth_clear(1.0f) == 1);
        assert(g9_triangle_ex(tri_far, G9_TEX | G9_REPLACE | G9_ZTEST | G9_ZWRITE) == 1);
        assert(g9_read(8u, 8u, &px) == 1 && px == 0xfff0141eu);
        /* Blend over texel(0,0) with alpha 0x80 green */
        assert(g9_triangle_ex(tri_near, G9_ZTEST | G9_ZWRITE | G9_BLEND) == 1);
        assert(g9_read(4u, 4u, &px) == 1);
        assert(((px >> 8) & 255u) > 120u && ((px >> 16) & 255u) < 130u);
    }

    /* 3. Multi-chunk 256x256 texture upload (65536 words = 4 chunks!) */
    {
        unsigned *big_tex = (unsigned *)malloc(256u * 256u * sizeof(unsigned));
        unsigned i;
        static const G9VertexEx q[3] = {
            {  0.0f,  0.0f, 0.5f, 0xffffffffu, 0.0f, 0.0f },
            { 64.0f,  0.0f, 0.5f, 0xffffffffu, 1.0f, 0.0f },
            {  0.0f, 64.0f, 0.5f, 0xffffffffu, 0.0f, 1.0f }
        };
        assert(big_tex != NULL);
        for (i = 0u; i < 256u * 256u; ++i)
            big_tex[i] = 0xff336699u;
        assert(g9_texture(256u, 256u, big_tex) == 1);
        assert(g9_clear(0xff000000u) == 1);
        assert(g9_triangle_ex(q, G9_TEX | G9_REPLACE) == 1);
        assert(g9_read(10u, 10u, &px) == 1 && px == 0xff336699u);
        free(big_tex);
    }

    /* 4. Mipmap chain upload + G9_MIP_LINEAR draw via g9_triangle_fx */
    assert(g9_chain_supported() == 1);
    {
        unsigned lvl0[16], lvl1[4], lvl2[1];
        const unsigned *ptrs[3] = { lvl0, lvl1, lvl2 };
        unsigned i;
        static const G9VertexEx tri[3] = {
            {  0.0f,  0.0f, 0.5f, 0xffffffffu, 0.0f, 0.0f },
            { 64.0f,  0.0f, 0.5f, 0xffffffffu, 1.0f, 0.0f },
            {  0.0f, 64.0f, 0.5f, 0xffffffffu, 0.0f, 1.0f }
        };
        /* level 0 = red, level 1 = blue, level 2 = green; weight 128/256 blends lvl0+lvl1 */
        unsigned fx[3] = {
            (0u << 26),        /* level = 0 */
            (0u << 26),        /* low 6 bits of weight = 0 */
            (2u << 26)         /* high 2 bits of weight = 2 -> weight = 128 */
        };
        for (i = 0u; i < 16u; ++i) lvl0[i] = 0xffff0000u;
        for (i = 0u; i < 4u;  ++i) lvl1[i] = 0xff0000ffu;
        lvl2[0] = 0xff00ff00u;
        assert(g9_texture_chain(4u, 4u, ptrs, 3u) == 1);
        assert(g9_clear(0xff000000u) == 1);
        assert(g9_triangle_fx(tri, G9_TEX | G9_REPLACE | G9_MIP_LINEAR, fx) == 1);
        assert(g9_read(10u, 10u, &px) == 1);
        assert(((px >> 16) & 255u) >= 126u && ((px >> 16) & 255u) <= 130u);
        assert((px & 255u) >= 126u && (px & 255u) <= 130u);
    }

    /* 5. Geometry offload (only when stream + groups active, i.e., num_vcpus == 1) */
    if (num_vcpus == 1u) {
        G9Geometry geom;
        assert(g9_geometry_supported() == 1);
        memset(&geom, 0, sizeof(geom));
        geom.version = G9_GEOMETRY_V1;
        geom.count = 3u;
        geom.mode = G9_TRIANGLES;
        geom.flags = 0u;
        geom.mvp[0] = 1.0f; geom.mvp[5] = 1.0f; geom.mvp[10] = 1.0f; geom.mvp[15] = 1.0f;
        geom.vp.x = 0; geom.vp.y = 0; geom.vp.width = 64u; geom.vp.height = 64u;
        geom.vp.fb_height = 64u; geom.vp.near_z = 0.0f; geom.vp.far_z = 1.0f;
        geom.vertices[0].position[0] = -1.0f; geom.vertices[0].position[1] = -1.0f; geom.vertices[0].position[3] = 1.0f;
        geom.vertices[1].position[0] =  1.0f; geom.vertices[1].position[1] = -1.0f; geom.vertices[1].position[3] = 1.0f;
        geom.vertices[2].position[0] = -1.0f; geom.vertices[2].position[1] =  1.0f; geom.vertices[2].position[3] = 1.0f;
        for (unsigned i = 0u; i < 3u; ++i) {
            geom.vertices[i].color[0] = 0.0f;
            geom.vertices[i].color[1] = 1.0f;
            geom.vertices[i].color[2] = 0.5f;
            geom.vertices[i].color[3] = 1.0f;
        }
        assert(g9_clear(0xff000000u) == 1);
        assert(g9_geometry(&geom) == 1);
        assert(g9_flush() == 1);
        assert(g9_read(8u, 56u, &px) == 1 && px == 0xff00ff80u);

        /* Lit G9Geometry exercises full G9NativeLight wire framing */
        geom.light.enabled = 1u;
        geom.light.normalize = 0u;
        geom.light.light_count = 1u;
        geom.light.normal_mat[0] = 1.0f;
        geom.light.normal_mat[4] = 1.0f;
        geom.light.normal_mat[8] = 1.0f;
        geom.light.base_rgb[0] = 0.0f; geom.light.base_rgb[1] = 0.0f; geom.light.base_rgb[2] = 0.0f;
        geom.light.alpha = 1.0f;
        geom.light.light_dir[0][0] = 0.0f; geom.light.light_dir[0][1] = 0.0f; geom.light.light_dir[0][2] = 1.0f;
        geom.light.light_diff[0][0] = 1.0f; geom.light.light_diff[0][1] = 0.25f; geom.light.light_diff[0][2] = 0.0f;
        for (unsigned i = 0u; i < 3u; ++i) {
            geom.vertices[i].normal[0] = 0.0f;
            geom.vertices[i].normal[1] = 0.0f;
            geom.vertices[i].normal[2] = 1.0f;
        }
        assert(g9_clear(0xff000000u) == 1);
        assert(g9_geometry(&geom) == 1);
        assert(g9_flush() == 1);
        assert(g9_read(8u, 56u, &px) == 1 && px == 0xffff4000u);
    } else {
        assert(g9_geometry_supported() == 0);
    }
    g9_end();

    /* 6. Large 1280x800 surface + strided inline & multi-chunk blits + 63-chunk readback + G9_SHOW */
    assert(g9_begin(1280u, 800u) == 1);
    assert(g9_clear(0xff101d34u) == 1);
    assert(g9_blit(10u, 10u, 40u, 20u, 0xffaa5522u, NULL, 0u) == 1);
    assert(g9_read(20u, 15u, &px) == 1 && px == 0xffaa5522u);

    /* Strided small inline blit (pitch=20 > w=8) */
    {
        unsigned src[6u * 20u];
        unsigned r, c;
        for (r = 0u; r < 6u; ++r)
            for (c = 0u; c < 20u; ++c)
                src[r * 20u + c] = (c < 8u) ? (0xff100000u | (r << 8) | c) : 0xdeadbeefu;
        assert(g9_blit(100u, 50u, 8u, 6u, 0u, src, 20u) == 1);
        assert(g9_read(105u, 53u, &px) == 1 && px == (0xff100000u | (3u << 8) | 5u));
    }

    /* Strided large multi-chunk blit (256x100 = 25600 > 16384 threshold, pitch=270) */
    {
        unsigned *big = (unsigned *)malloc(100u * 270u * sizeof(unsigned));
        unsigned r, c;
        assert(big != NULL);
        for (r = 0u; r < 100u; ++r)
            for (c = 0u; c < 270u; ++c)
                big[r * 270u + c] = (c < 256u) ? (0xff400000u | (r << 8) | c) : 0xbad0bad0u;
        assert(g9_blit(300u, 200u, 256u, 100u, 0u, big, 270u) == 1);
        assert(g9_read(555u, 299u, &px) == 1 && px == (0xff400000u | (99u << 8) | 255u));
        free(big);
    }

    /* Multi-chunk 1280x800 readback into DIB (63 IOCTLs) */
    assert(g9_present(&memdc, 0, 0) == 1);
    assert(memdc.w == 1280u && memdc.h == 800u);
    assert(memdc.pixels[0] == 0xff101d34u);
    assert(memdc.pixels[15u * 1280u + 20u] == 0xffaa5522u);
    assert(memdc.pixels[299u * 1280u + 555u] == (0xff400000u | (99u << 8) | 255u));
    assert(memdc.pixels[799u * 1280u + 1279u] == 0xff101d34u);

    /* Fullscreen G9_SHOW copies to host front buffer */
    assert(g9_present(NULL, 0, 0) == 1);
    assert(G9Present(&g_csm) == 1);
    assert(g_host_present_fb_calls == 1u);

    g9_end();

    /* 7. Bulk g9_read() promotion (glReadPixels bottom-up & D3D/DDraw top-down)
     *    + read-modify-write non-thrashing + clipped/occluded/TOCTOU OBJ_DC presentation */
    {
        unsigned before_ioctls, after_ioctls, y, x;
        assert(g9_begin(128u, 128u) == 1);
        assert(g9_clear(0xff142846u) == 1);
        assert(g9_blit(16u, 16u, 32u, 32u, 0xffdc3020u, NULL, 0u) == 1);

        /* Interleaved g9_read + g9_blit(1x1) (GL color-mask/logic-op repair) must stay
         * single-pixel without triggering full-surface readback promotion. */
        before_ioctls = g_ioctl_count;
        for (x = 0u; x < 6u; ++x) {
            assert(g9_read(x, 0u, &px) == 1 && px == 0xff142846u);
            assert(g9_blit(x, 0u, 1u, 1u, 0xff010203u + x, NULL, 0u) == 1);
        }
        assert(g_ioctl_count - before_ioctls == 12u);

        /* Full 128x128 bottom-up readback (matching g9xgl glReadPixels):
         * 3 single-pixel IOCTLs + 1 chunked 16384-word IOCTL = 4 IOCTLs total! */
        before_ioctls = g_ioctl_count;
        for (y = 0u; y < 128u; ++y) {
            unsigned gy = 127u - y;
            for (x = 0u; x < 128u; ++x) {
                unsigned expect = 0xff142846u;
                if (gy == 0u && x < 6u) expect = 0xff010203u + x;
                else if (x >= 16u && x < 48u && gy >= 16u && gy < 48u) expect = 0xffdc3020u;
                assert(g9_read(x, gy, &px) == 1 && px == expect);
            }
        }
        after_ioctls = g_ioctl_count;
        assert(after_ioctls - before_ioctls == 4u);

        /* Subsequent g9_present(&memdc) reuses PRESENT_RAW with 0 GPU IOCTLs */
        before_ioctls = g_ioctl_count;
        assert(g9_present(&memdc, 0, 0) == 1);
        assert(g_ioctl_count == before_ioctls);
        assert(memdc.pixels[20u * 128u + 20u] == 0xffdc3020u);

        /* Strict OBJ_MEMDC rejects short SetDIBitsToDevice scanline return */
        memdc.dib_lines_override = 64;
        assert(g9_present(&memdc, 0, 0) == 0);
        memdc.dib_lines_override = -1;

        /* OBJ_DC: GetClipBox == ERROR fails fast with 0 GPU IOCTLs */
        assert(g9_blit(0u, 1u, 1u, 1u, 0xff224466u, NULL, 0u) == 1);
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = ERROR;
        before_ioctls = g_ioctl_count;
        assert(g9_present(&dispdc, 0, 0) == 0);
        assert(g_ioctl_count == before_ioctls);

        /* OBJ_DC: NULLREGION (hidden/minimized/occluded) fences GPU without SetDIBitsToDevice */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = NULLREGION;
        assert(g9_present(&dispdc, 0, 0) == 1);
        assert(dispdc.dib_calls == 0u);

        /* OBJ_DC: !RectVisible (off-screen/disjoint clip) succeeds without SetDIBitsToDevice */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = SIMPLEREGION;
        dispdc.clip_box.left = 200; dispdc.clip_box.top = 200;
        dispdc.clip_box.right = 300; dispdc.clip_box.bottom = 300;
        assert(g9_present(&dispdc, 0, 0) == 1);
        assert(dispdc.dib_calls == 0u);

        /* OBJ_DC: SIMPLEREGION partial clip accepting 0 < lines < h */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = SIMPLEREGION;
        dispdc.clip_box.left = 0; dispdc.clip_box.top = 0;
        dispdc.clip_box.right = 128; dispdc.clip_box.bottom = 80;
        dispdc.dib_lines_override = 80;
        assert(g9_present(&dispdc, 0, 0) == 1);
        assert(dispdc.dib_calls == 1u);

        /* OBJ_DC: COMPLEXREGION partial clip accepting 0 < lines < h */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = COMPLEXREGION;
        dispdc.clip_box.left = 0; dispdc.clip_box.top = 0;
        dispdc.clip_box.right = 128; dispdc.clip_box.bottom = 128;
        dispdc.dib_lines_override = 64;
        assert(g9_present(&dispdc, 0, 0) == 1);

        /* OBJ_DC: Unclipped DC returning 0 or short lines (genuine GDI failure) MUST fail */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.dib_lines_override = 0;
        assert(g9_present(&dispdc, 0, 0) == 0);
        dispdc.dib_lines_override = 64;
        assert(g9_present(&dispdc, 0, 0) == 0);

        /* OBJ_DC: TOCTOU race — unclipped before SetDIBitsToDevice, occluded during call */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.dib_lines_override = 0;
        dispdc.post_clip_type = NULLREGION;
        assert(g9_present(&dispdc, 0, 0) == 1);

        /* OBJ_DC: TOCTOU race — unclipped before SetDIBitsToDevice, partially clipped during call */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.dib_lines_override = 48;
        dispdc.post_clip_type = SIMPLEREGION;
        dispdc.post_clip_box.left = 0; dispdc.post_clip_box.top = 0;
        dispdc.post_clip_box.right = 128; dispdc.post_clip_box.bottom = 48;
        assert(g9_present(&dispdc, 0, 0) == 1);

        /* OBJ_DC: Occluded present still fails closed if live hardware dropped out */
        fake_dc_init(&dispdc, OBJ_DC, 32u);
        dispdc.clip_type = NULLREGION;
        g_host_adapter_override = 0u;
        assert(g9_present(&dispdc, 0, 0) == 0);
        g_host_adapter_override = G9_T6031;

        g9_end();
    }

    free(memdc.pixels);
    free(vgadc.pixels);
    free(dispdc.pixels);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("[E2E] transport_%s PASS (ioctls=%u)\n", label, g_ioctl_count);
}

int main(void) {
    suite_kernel_security_and_admission();
    suite_full_transport(2u, "scalar_no_stream");
    suite_full_transport(1u, "stream_groups_geometry_chain");
    printf("[E2E] ALL_TRANSPORT_SUITES PASS\n");
    return 0;
}
