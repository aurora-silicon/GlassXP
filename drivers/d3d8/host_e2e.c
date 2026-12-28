/* GlassXP Direct3D 8 Full-Stack Host E2E Harness (ASan + UBSan).
 *
 * Executes UNMODIFIED tools/render/d3d8.c + tools/render/scene.c AND practical
 * fixed-function + fail-closed negative tests directly over:
 *   drivers/d3d8/d3d8.c
 *   -> drivers/d3d8/d3d7_core.c (local graphics core d3d/g9xd3d.c)
 *   -> drivers/graphics/gxp_gpu_client.c (real NT5 transport)
 *   -> faithful METHOD_BUFFERED GXP_IOCTL_GPU bridge
 *   -> drivers/graphics/gpu_kernel.c (real NT5 kernel backend)
 *   -> local graphics core render.h + raster.h (real G9R1 rasterizer)
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <d3d8.h>

#include "gxpdraw.h"

/* =========================================================================
 * 1. Local graphics core G9R1 firmware backend (render.h + raster.h)
 * ========================================================================= */
typedef uint8_t  CSM_U8;
typedef uint32_t CSM_U32;
typedef uint64_t CSM_U64;
typedef int      CSM_BOOL;
#define CSM_TRUE  1
#define CSM_FALSE 0

#include "protocol.h"
#include "state.h"

typedef struct { int Dirty; } CSM_VGA;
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

static uint64_t g_ticks_ns = 1000000000ULL;
static unsigned g_adapter_id = G9_T6031;
static unsigned g_present_fb_calls = 0u;

static uint64_t host_ticks_ns(void *ctx) {
    (void)ctx;
    g_ticks_ns += 5000000ULL;
    return g_ticks_ns;
}
static uint64_t GetNowNs(CSM_MACHINE *m) { return m->Host.GetTicksNs(m->Host.Ctx); }
static void host_present_fb(void *ctx, const unsigned *fb, unsigned w, unsigned h, unsigned pitch) {
    (void)ctx; (void)fb; (void)w; (void)h; (void)pitch;
    g_present_fb_calls++;
}
static unsigned host_adapter_id(void) { return g_adapter_id; }

#define G9_ADAPTER_ID() host_adapter_id()
#define G9_REP_STREAM 1
#define G9_GROUP_BACKEND 1
#include "raster.h"
static int G9Group(G9Surface *s, unsigned count) {
    unsigned saved[G9_WORDS], i;
    memcpy(saved, s->pending, sizeof(saved));
    for (i = 0u; i < count; ++i) {
        memcpy(s->pending, s->commands + i * G9_WORDS, G9_WORDS * sizeof(unsigned));
        if (!G9Raster(s)) { memcpy(s->pending, saved, sizeof(saved)); return 0; }
    }
    memcpy(s->pending, saved, sizeof(saved));
    return 1;
}
#include "render.h"

static CSM_MACHINE g_csm;

static void host_csm_reset(unsigned adapter) {
    memset(&g_csm, 0, sizeof(g_csm));
    g_csm.NumVcpus = 1u;
    g_csm.Host.PresentFb = host_present_fb;
    g_csm.Host.GetTicksNs = host_ticks_ns;
    g_adapter_id = adapter;
    g_present_fb_calls = 0u;
}

/* =========================================================================
 * 2. Real NT5 gpu_kernel.c backed by G9Get/G9Put
 * ========================================================================= */
typedef int32_t NTSTATUS;
#define PASSIVE_LEVEL                 0u
#define STATUS_SUCCESS                ((NTSTATUS)0x00000000)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE         ((NTSTATUS)0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023)
#define STATUS_DEVICE_BUSY            ((NTSTATUS)0x80000011)
#define STATUS_DEVICE_NOT_READY       ((NTSTATUS)0xC00000A3)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BB)
#define STATUS_IO_DEVICE_ERROR        ((NTSTATUS)0xC0000185)
#define STATUS_INVALID_DEVICE_STATE   ((NTSTATUS)0xC0000184)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

static unsigned KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
static ULONG READ_PORT_ULONG(PULONG p) { return G9Get(&g_csm, (ULONG)(uintptr_t)p); }
static VOID WRITE_PORT_ULONG(PULONG p, ULONG v) { G9Put(&g_csm, (ULONG)(uintptr_t)p, v); }
static VOID WRITE_PORT_BUFFER_ULONG(PULONG p, PULONG b, ULONG n) {
    for (ULONG i = 0u; i < n; ++i) G9Put(&g_csm, (ULONG)(uintptr_t)p, b[i]);
}
static VOID READ_PORT_BUFFER_ULONG(PULONG p, PULONG b, ULONG n) {
    for (ULONG i = 0u; i < n; ++i) b[i] = G9Get(&g_csm, (ULONG)(uintptr_t)p);
}

#define GXP_GPU_KERNEL_HOST_TEST 1
#include "../graphics/gpu_kernel.c"

/* =========================================================================
 * 3. Win32 + Bridge IOCTL simulator + Real gxp_gpu_client.c
 * ========================================================================= */
static size_t g_alloc_live = 0u;
static unsigned g_open_handles = 0u;
static HANDLE g_owner_handle = INVALID_HANDLE_VALUE;
static unsigned g_handle_id = 10u;
static unsigned g_ioctl_count = 0u;
static unsigned g_presented_frames = 0u;
static int g_sim_wnd_tag = 1;
static int g_bridge_present = 1;

LPVOID GlobalAlloc(UINT flags, SIZE_T bytes) {
    void *p = (flags & GMEM_ZEROINIT) ? calloc(1u, bytes ? bytes : 1u)
                                      : malloc(bytes ? bytes : 1u);
    if (p) g_alloc_live++;
    return p;
}

LPVOID GlobalFree(LPVOID ptr) {
    if (ptr) {
        assert(g_alloc_live > 0u);
        g_alloc_live--;
        free(ptr);
    }
    return NULL;
}

BOOL DisableThreadLibraryCalls(HMODULE h) { (void)h; return TRUE; }
BOOL IsWindow(HWND hwnd) { return (hwnd == (HWND)&g_sim_wnd_tag) ? TRUE : FALSE; }
BOOL GetClientRect(HWND hwnd, LPRECT rc) {
    if (hwnd != (HWND)&g_sim_wnd_tag || !rc) return FALSE;
    rc->left = 0; rc->top = 0; rc->right = 128; rc->bottom = 128;
    return TRUE;
}
HDC GetDC(HWND hwnd) { return (hwnd == (HWND)&g_sim_wnd_tag) ? (HDC)&g_sim_wnd_tag : NULL; }
int ReleaseDC(HWND hwnd, HDC hdc) { (void)hwnd; (void)hdc; return 1; }
int GetSystemMetrics(int idx) {
    if (idx == SM_CXSCREEN) return 1024;
    if (idx == SM_CYSCREEN) return 768;
    return 0;
}
DWORD GetLastError(void) { return 0u; }
HMODULE GetModuleHandleA(LPCSTR name) { (void)name; return NULL; }
FARPROC GetProcAddress(HMODULE hm, LPCSTR name) {
    (void)hm;
    if (name && strcmp(name, "Direct3DCreate8") == 0) {
        union { IDirect3D8 *(WINAPI *fn)(UINT); FARPROC fp; } u;
        u.fn = Direct3DCreate8;
        return u.fp;
    }
    return NULL;
}
HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD share, void *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)access; (void)share; (void)sa; (void)disp; (void)flags; (void)tmpl;
    if (!g_bridge_present) return INVALID_HANDLE_VALUE;
    assert(strcmp(name, GXP_PATH) == 0);
    g_open_handles++;
    return (HANDLE)(uintptr_t)(++g_handle_id);
}
BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ovl) {
    (void)h; (void)buf; (void)ovl;
    if (written) *written = len;
    return TRUE;
}
BOOL CloseHandle(HANDLE h) {
    assert(g_open_handles > 0u);
    g_open_handles--;
    if (h == g_owner_handle) {
        GxpGpuClose();
        g_owner_handle = INVALID_HANDLE_VALUE;
    }
    return TRUE;
}
DWORD GetCurrentThreadId(void) { return 7u; }
BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                     LPVOID out_buf, DWORD out_len, DWORD *bytes_ret, void *ovl) {
    size_t sz;
    unsigned char *sys;
    ULONG w = 0u;
    NTSTATUS st;
    (void)ovl;
    assert(code == (DWORD)GXP_IOCTL_GPU);
    if (bytes_ret) *bytes_ret = 0u;
    g_ioctl_count++;
    if (g_owner_handle != INVALID_HANDLE_VALUE && g_owner_handle != h)
        return FALSE;
    g_owner_handle = h;
    sz = (in_len > out_len) ? (size_t)in_len : (size_t)out_len;
    sys = (unsigned char *)malloc(sz ? sz : 1u);
    assert(sys != NULL);
    if (sz) memset(sys, 0xA5, sz);
    if (in_buf && in_len) memcpy(sys, in_buf, in_len);
    st = GxpGpu(sys, (ULONG)in_len, (ULONG)out_len, &w);
    assert(w <= (ULONG)out_len);
    if (NT_SUCCESS(st)) {
        if (out_buf && w) memcpy(out_buf, sys, w);
        if (bytes_ret) *bytes_ret = (DWORD)w;
    }
    free(sys);
    return NT_SUCCESS(st) ? TRUE : FALSE;
}
DWORD GetObjectType(HDC hdc) { return (hdc == (HDC)&g_sim_wnd_tag) ? OBJ_DC : 0u; }
int GetClipBox(HDC hdc, RECT *rc) {
    (void)hdc;
    if (!rc) return ERROR;
    rc->left = 0; rc->top = 0; rc->right = 640; rc->bottom = 480;
    return SIMPLEREGION;
}
BOOL RectVisible(HDC hdc, const RECT *rc) { (void)hdc; (void)rc; return TRUE; }
int GetDeviceCaps(HDC hdc, int idx) {
    (void)hdc;
    if (idx == TECHNOLOGY) return DT_RASDISPLAY;
    if (idx == BITSPIXEL) return 32;
    if (idx == PLANES) return 1;
    return 0;
}
int SetDIBitsToDevice(HDC hdc, int x, int y, DWORD w, DWORD h,
                      int sx, int sy, UINT start, UINT lines,
                      const void *bits, const BITMAPINFO *bmi, UINT usage) {
    (void)hdc; (void)x; (void)y; (void)w; (void)sx; (void)sy;
    (void)start; (void)lines; (void)bits; (void)bmi; (void)usage;
    g_presented_frames++;
    return (int)h;
}
void InitializeCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
void DeleteCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
void EnterCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
void LeaveCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }

#define GXP_GPU_CLIENT_HOST_TEST 1
#include "../graphics/gxp_gpu_client.c"

/* =========================================================================
 * 4. Minimal GXPDRAW support routines for unmodified tools/render/{d3d8,scene}.c
 * ========================================================================= */
void *gxp_alloc(size_t bytes) { return calloc(1u, bytes ? bytes : 1u); }
void gxp_free(void *ptr) { free(ptr); }
size_t gxp_strlen(const char *s) { return s ? strlen(s) : 0u; }
void gxp_strlcpy(char *dst, const char *src, size_t cap) {
    if (!dst || !cap) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}
void gxp_sanitize_copy(char *dst, const char *src, size_t cap) {
    gxp_strlcpy(dst, src, cap);
}
static int ci_strstr(const char *h, const char *n) {
    if (!h || !n || !*n) return 0;
    for (; *h; ++h) {
        const char *a = h, *b = n;
        while (*a && *b) {
            char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
            char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
            if (ca != cb) break;
            ++a; ++b;
        }
        if (!*b) return 1;
    }
    return 0;
}
int gxp_looks_software_name(const char *vendor, const char *renderer) {
    static const char *const sw[] = {
        "gdi generic", "llvmpipe", "softpipe", "swrast", "swiftshader",
        "software", "reference", "rgb emulation", "direct3d rgb",
        "microsoft basic render", "warp", "lavapipe", "mesa offscreen"
    };
    for (size_t i = 0; i < sizeof(sw) / sizeof(sw[0]); ++i) {
        if (ci_strstr(vendor, sw[i]) || ci_strstr(renderer, sw[i])) return 1;
    }
    return 0;
}
void gxp_sha256_init(GxpSha256 *ctx) { memset(ctx, 0, sizeof(*ctx)); }
void gxp_sha256_update(GxpSha256 *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) ctx->state[i & 7u] = (ctx->state[i & 7u] * 131u) ^ p[i];
    ctx->bitlen += (uint64_t)len * 8u;
}
void gxp_sha256_final(GxpSha256 *ctx, uint8_t out[32]) {
    for (unsigned i = 0; i < 8u; ++i) {
        out[i * 4 + 0] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i]);
    }
}
void gxp_sha256_hex(const uint8_t d[32], char hex[65]) {
    static const char hd[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32u; ++i) {
        hex[i * 2] = hd[(d[i] >> 4) & 0xFu];
        hex[i * 2 + 1] = hd[d[i] & 0xFu];
    }
    hex[64] = '\0';
}
int gxp_seh_call(void (*fn)(void *), void *arg, DWORD *ec, DWORD *ea) {
    (void)ec; (void)ea;
    fn(arg);
    return 0;
}
static GxpModuleOrigin g_sim_module_origin = GXP_ORIGIN_APP_LOCAL;

int gxp_load_module(const GxpRunConfig *cfg, const char *dll_name, GxpModuleInfo *info) {
    (void)cfg;
    memset(info, 0, sizeof(*info));
    gxp_strlcpy(info->name, dll_name, sizeof(info->name));
    info->handle = (HMODULE)&g_sim_wnd_tag;
    info->origin = g_sim_module_origin;
    info->app_local_present = (g_sim_module_origin == GXP_ORIGIN_APP_LOCAL) ? 1 : 0;
    return 1;
}
void gxp_unload_module(GxpModuleInfo *info) {
    if (info) info->handle = NULL;
}
HWND gxp_create_window(const char *title, int visible) {
    (void)title; (void)visible;
    return (HWND)&g_sim_wnd_tag;
}
void gxp_destroy_window(HWND hwnd) { (void)hwnd; }

/* =========================================================================
 * 5. End-to-End Verification Suites
 * ========================================================================= */

static void test_gxpdraw_unmodified_d3d8(void) {
    GxpRunConfig cfg;
    GxpBackendResult res;

    host_csm_reset(G9_T6031);
    g_bridge_present = 1;
    g_sim_module_origin = GXP_ORIGIN_APP_LOCAL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.desktop_w = 1024;
    cfg.desktop_h = 768;
    cfg.desktop_bpp = 32;

    gxp_run_d3d8(&cfg, &res);

    if (res.status != GXP_STATUS_PASS_ACCEL) {
        fprintf(stderr, "FAIL: gxp_run_d3d8 status=%s reason=%s hr=0x%08x checks=%u/%u\n",
                gxp_status_str(res.status), res.reason, (unsigned)res.hresult,
                res.checks_passed, res.checks_total);
        for (unsigned i = 0; i < res.checks_total; ++i) {
            fprintf(stderr, "  probe %s: exp=%06x act=%06x delta=%u tol=%u %s\n",
                    res.probes[i].name, res.probes[i].expected_rgb,
                    res.probes[i].actual_rgb, res.probes[i].max_delta,
                    res.probes[i].tol, res.probes[i].passed ? "PASS" : "FAIL");
        }
        abort();
    }

    assert(res.available == 1);
    assert(res.pixels_passed == 1);
    assert(res.accelerated == 1);
    assert(res.hal_available == 1);
    assert(res.rclass == GXP_CLASS_CONVERTER);
    assert(res.sdk_version == 220u);
    assert(strcmp(res.d3d_devtype, "HAL") == 0);
    assert(strcmp(res.driver, "GXPGPU.DLL") == 0);
    assert(strcmp(res.device_name, "Apple M3 Max") == 0);
    assert(strcmp(res.pixel_format, "X8R8G8B8") == 0);
    assert(strcmp(res.tex_format, "A8R8G8B8/managed") == 0);
    assert(strcmp(res.readback_path, "CopyRects_ImageSurface") == 0);
    assert(res.depth_bits == 16u);
    assert(res.has_validate_diag == 1);
    assert(res.validate_hr == 0u);
    assert(res.validate_passes == 1u);
    assert(res.checks_total == 16u);
    assert(res.checks_passed == 16u);
    assert(strcmp(res.probes[13].name, "ps1_diffuse") == 0 && res.probes[13].passed == 1 &&
           res.probes[13].actual_rgb == 0xD030D0u);
    assert(strcmp(res.probes[14].name, "ps1_texture") == 0 && res.probes[14].passed == 1 &&
           res.probes[14].actual_rgb == 0x28E828u);
    assert(strcmp(res.probes[15].name, "ps1_modulate") == 0 && res.probes[15].passed == 1 &&
           res.probes[15].actual_rgb == 0xE85D28u);
    assert(res.max_channel_delta <= 4u);
    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);
    printf("PASS: tools/render/d3d8.c app-local HAL (16/16 probes incl. ps1_diffuse/texture/modulate + restore, max_delta=%u, HAL/Apple M3 Max)\n",
           res.max_channel_delta);

    /* Verify standard system runtime behavior is preserved (13/13 canonical probes only). */
    host_csm_reset(G9_T6031);
    g_bridge_present = 1;
    g_sim_module_origin = GXP_ORIGIN_SYSTEM;
    gxp_run_d3d8(&cfg, &res);
    assert(res.status == GXP_STATUS_PASS_ACCEL);
    assert(res.rclass == GXP_CLASS_HARDWARE);
    assert(res.checks_total == 13u);
    assert(res.checks_passed == 13u);
    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);
    g_sim_module_origin = GXP_ORIGIN_APP_LOCAL;
    printf("PASS: tools/render/d3d8.c system runtime preserved (13/13 canonical probes, no GlassXP-only PS1.1 gating)\n");
}

static void test_fail_closed_no_hw(void) {
    GxpRunConfig cfg;
    GxpBackendResult res;
    memset(&cfg, 0, sizeof(cfg));

    /* Case A: Bridge absent */
    host_csm_reset(G9_T6031);
    g_bridge_present = 0;
    gxp_run_d3d8(&cfg, &res);
    assert(res.status == GXP_STATUS_UNAVAILABLE);
    assert(res.accelerated == 0);
    assert(res.hal_available == 0);
    assert(strcmp(res.reason, "no_hal_device") == 0);
    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);

    /* Case B: CPU comparator adapter (not live AGX T6031) */
    host_csm_reset(G9_COMPARATOR);
    g_bridge_present = 1;
    gxp_run_d3d8(&cfg, &res);
    assert(res.status == GXP_STATUS_UNAVAILABLE);
    assert(res.accelerated == 0);
    assert(res.hal_available == 0);
    assert(strcmp(res.reason, "no_hal_device") == 0);
    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);

    printf("PASS: fail-closed admission (absent bridge & G9_COMPARATOR rejected cleanly)\n");
}

static void test_practical_features_and_negatives(void) {
    IDirect3D8 *d3d = NULL;
    IDirect3DDevice8 *dev = NULL;
    IDirect3DSurface8 *bb = NULL;
    IDirect3DTexture8 *tex_def = NULL, *tex_sys = NULL, *tex_mip = NULL;
    IDirect3DVertexBuffer8 *vb = NULL;
    IDirect3DIndexBuffer8 *ib = NULL;
    D3DPRESENT_PARAMETERS pp;
    D3DCAPS8 caps;
    D3DLOCKED_RECT lr;
    HRESULT hr;

    host_csm_reset(G9_T6031);
    g_bridge_present = 1;
    g_presented_frames = 0u;

    /* Invalid SDK version rejected */
    assert(Direct3DCreate8(999u) == NULL);

    d3d = Direct3DCreate8(220u);
    assert(d3d != NULL);

    /* REF and SW devices must fail */
    assert(FAILED(IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_REF, &caps)));
    assert(FAILED(IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_SW, &caps)));
    assert(SUCCEEDED(IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps)));
    assert((caps.DevCaps & D3DDEVCAPS_HWRASTERIZATION) != 0u);
    assert((caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) == 0u);
    assert(caps.VertexShaderVersion == D3DVS_VERSION(0, 0));
    assert(caps.PixelShaderVersion == D3DPS_VERSION(0, 0));

    /* Unsupported depth/texture formats rejected */
    assert(FAILED(IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                  D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)));
    assert(SUCCEEDED(IDirect3D8_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                     D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D16)));
    assert(FAILED(IDirect3D8_CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL,
                  D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_2_SAMPLES)));

    /* CreateDevice rejects HWVP, REF, D24S8, and oversized dimensions */
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.BackBufferWidth = 64;
    pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = (HWND)&g_sim_wnd_tag;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;

    assert(FAILED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, (HWND)&g_sim_wnd_tag,
                  D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev)));
    assert(FAILED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_REF, (HWND)&g_sim_wnd_tag,
                  D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    assert(FAILED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, (HWND)&g_sim_wnd_tag,
                  D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.BackBufferWidth = 800;
    assert(FAILED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, (HWND)&g_sim_wnd_tag,
                  D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));
    pp.BackBufferWidth = 64;

    hr = IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, (HWND)&g_sim_wnd_tag,
                                 D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                 &pp, &dev);
    assert(SUCCEEDED(hr) && dev != NULL);

    /* Programmable shaders & lines/points must fail */
    DWORD sh = 0u;
    assert(FAILED(IDirect3DDevice8_CreateVertexShader(dev, NULL, NULL, &sh, 0)));
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, NULL, &sh)));
    assert(FAILED(IDirect3DDevice8_SetVertexShader(dev, 1u)));
    assert(FAILED(IDirect3DDevice8_SetPixelShader(dev, 1u)));
    assert(FAILED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR)));

    /* D3DPOOL_DEFAULT texture cannot be locked; UpdateTexture from SYSTEMMEM works */
    assert(SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 4, 4, 1, 0, D3DFMT_R5G6B5,
                                                    D3DPOOL_DEFAULT, &tex_def)));
    assert(FAILED(IDirect3DTexture8_LockRect(tex_def, 0, &lr, NULL, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 4, 4, 1, 0, D3DFMT_R5G6B5,
                                                    D3DPOOL_SYSTEMMEM, &tex_sys)));
    assert(FAILED(IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex_sys)));
    assert(SUCCEEDED(IDirect3DTexture8_LockRect(tex_sys, 0, &lr, NULL, 0)));
    for (int y = 0; y < 4; ++y) {
        uint16_t *row = (uint16_t *)((BYTE *)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) row[x] = 0x07E0u; /* pure green RGB565 */
    }
    assert(SUCCEEDED(IDirect3DTexture8_UnlockRect(tex_sys, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_UpdateTexture(dev, (IDirect3DBaseTexture8 *)tex_sys,
                                                    (IDirect3DBaseTexture8 *)tex_def)));
    assert(FAILED(IDirect3DDevice8_SetTexture(dev, 1, (IDirect3DBaseTexture8 *)tex_def)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTexture(dev, 1, NULL)));

    /* Mipmap chain creation + D3DTEXF_POINT mipfilter translation */
    assert(SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 8, 8, 0, 0, D3DFMT_A8R8G8B8,
                                                    D3DPOOL_MANAGED, &tex_mip)));
    assert(IDirect3DTexture8_GetLevelCount(tex_mip) == 4u);
    assert(SUCCEEDED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTEXF_POINT)));
    DWORD mip_val = 99u;
    assert(SUCCEEDED(IDirect3DDevice8_GetTextureStageState(dev, 0, D3DTSS_MIPFILTER, &mip_val)));
    assert(mip_val == D3DTEXF_POINT);
    assert(SUCCEEDED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTEXF_NONE)));

    /* Untransformed XYZ + normal + directional light + D3DTS_WORLD + VB + IB + padded stride */
    typedef struct {
        float x, y, z;
        float nx, ny, nz;
        float u, v;
        DWORD pad;
    } LitVertPadded;
    DWORD fvf_lit = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
    assert(SUCCEEDED(IDirect3DDevice8_CreateVertexBuffer(dev, sizeof(LitVertPadded) * 4u,
                                                         D3DUSAGE_WRITEONLY, fvf_lit,
                                                         D3DPOOL_MANAGED, &vb)));
    assert(SUCCEEDED(IDirect3DDevice8_CreateIndexBuffer(dev, sizeof(WORD) * 6u,
                                                        D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                                        D3DPOOL_MANAGED, &ib)));

    LitVertPadded *vp = NULL;
    assert(SUCCEEDED(IDirect3DVertexBuffer8_Lock(vb, 0, 0, (BYTE **)&vp, 0)));
    vp[0] = (LitVertPadded){ -1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0xCAFEu };
    vp[1] = (LitVertPadded){  1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, 0xCAFEu };
    vp[2] = (LitVertPadded){  1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f, 0xCAFEu };
    vp[3] = (LitVertPadded){ -1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0xCAFEu };
    assert(SUCCEEDED(IDirect3DVertexBuffer8_Unlock(vb)));

    WORD *ip = NULL;
    assert(SUCCEEDED(IDirect3DIndexBuffer8_Lock(ib, 0, 0, (BYTE **)&ip, 0)));
    ip[0] = 0; ip[1] = 1; ip[2] = 2; ip[3] = 0; ip[4] = 2; ip[5] = 3;
    assert(SUCCEEDED(IDirect3DIndexBuffer8_Unlock(ib)));

    D3DMATRIX ident;
    memset(&ident, 0, sizeof(ident));
    ident._11 = ident._22 = ident._33 = ident._44 = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice8_SetTransform(dev, D3DTS_WORLD, &ident)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTransform(dev, D3DTS_VIEW, &ident)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTransform(dev, D3DTS_PROJECTION, &ident)));

    D3DMATERIAL8 mat;
    memset(&mat, 0, sizeof(mat));
    mat.Diffuse.r = mat.Diffuse.g = mat.Diffuse.b = mat.Diffuse.a = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice8_SetMaterial(dev, &mat)));

    D3DLIGHT8 light;
    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
    light.Direction.z = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice8_SetLight(dev, 0, &light)));
    assert(SUCCEEDED(IDirect3DDevice8_LightEnable(dev, 0, TRUE)));

    /* State block recording with SetTexture */
    DWORD sb_tok = 0u;
    assert(SUCCEEDED(IDirect3DDevice8_BeginStateBlock(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex_def)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE)));
    assert(SUCCEEDED(IDirect3DDevice8_EndStateBlock(dev, &sb_tok)));
    assert(sb_tok != 0u);
    assert(SUCCEEDED(IDirect3DDevice8_ApplyStateBlock(dev, sb_tok)));
    assert(SUCCEEDED(IDirect3DDevice8_DeleteStateBlock(dev, sb_tok)));

    assert(SUCCEEDED(IDirect3DDevice8_SetVertexShader(dev, fvf_lit)));
    assert(SUCCEEDED(IDirect3DDevice8_SetStreamSource(dev, 0, vb, sizeof(LitVertPadded))));
    assert(SUCCEEDED(IDirect3DDevice8_SetIndices(dev, ib, 0)));

    assert(SUCCEEDED(IDirect3DDevice8_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                            0xFF102030u, 1.0f, 0)));
    assert(FAILED(IDirect3DDevice8_DrawPrimitive(dev, D3DPT_LINELIST, 0, 1)));
    assert(SUCCEEDED(IDirect3DDevice8_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 4, 0, 2)));
    assert(SUCCEEDED(IDirect3DDevice8_EndScene(dev)));

    /* LockRect_BackBuffer readback path: expect pure green (0x00FF00) from RGB565 tex * white light */
    assert(SUCCEEDED(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &bb)));
    assert(SUCCEEDED(IDirect3DSurface8_LockRect(bb, &lr, NULL, D3DLOCK_READONLY)));
    DWORD center = ((const DWORD *)((const BYTE *)lr.pBits + 32 * lr.Pitch))[32] & 0x00FFFFFFu;
    assert(SUCCEEDED(IDirect3DSurface8_UnlockRect(bb)));
    assert(center == 0x0000FF00u);

    /* Present path */
    assert(SUCCEEDED(IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL)));
    assert(g_presented_frames == 1u);

    /* Release in reverse/mixed order with tex still bound to prove zero cycles/leaks */
    IDirect3DSurface8_Release(bb);
    IDirect3DTexture8_Release(tex_mip);
    IDirect3DTexture8_Release(tex_sys);
    IDirect3DTexture8_Release(tex_def);
    IDirect3DVertexBuffer8_Release(vb);
    IDirect3DIndexBuffer8_Release(ib);
    IDirect3DDevice8_Release(dev);
    IDirect3D8_Release(d3d);

    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);
    printf("PASS: practical D3D8 features (XYZ+lighting+D3DTS_WORLD+VB/IB+padded stride+R5G6B5 UpdateTexture+mipmaps+stateblock+LockRect BB+Present+negative gates)\n");
}

static DWORD read_bb_rgb(IDirect3DSurface8 *bb, unsigned x, unsigned y) {
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    assert(SUCCEEDED(IDirect3DSurface8_LockRect(bb, &lr, NULL, D3DLOCK_READONLY)));
    DWORD px = ((const DWORD *)((const BYTE *)lr.pBits + y * (unsigned)lr.Pitch))[x] & 0x00FFFFFFu;
    assert(SUCCEEDED(IDirect3DSurface8_UnlockRect(bb)));
    return px;
}

static void test_ps1_subset_comprehensive(void) {
    static const DWORD ps_diff[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_tex[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_TEX,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_mod[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_TEX,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        D3DSIO_MUL,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_NOSWIZZLE | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD bad_ver10[] = {
        D3DPS_VERSION(1, 0), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE,
        D3DPS_END()
    };
    static const DWORD bad_ver20[] = {
        D3DPS_VERSION(2, 0), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE,
        D3DPS_END()
    };
    static const DWORD bad_const[] = {
        D3DPS_VERSION(1, 1), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_CONST | (DWORD)D3DSP_NOSWIZZLE,
        D3DPS_END()
    };
    static const DWORD bad_v1[] = {
        D3DPS_VERSION(1, 1), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 1u,
        D3DPS_END()
    };
    static const DWORD bad_srcmod[] = {
        D3DPS_VERSION(1, 1), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSPSM_NEG | (DWORD)D3DSP_NOSWIZZLE,
        D3DPS_END()
    };
    static const DWORD bad_swiz[] = {
        D3DPS_VERSION(1, 1), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_INPUT | 0u,
        D3DPS_END()
    };
    static const DWORD bad_mask[] = {
        D3DPS_VERSION(1, 1), D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)(D3DSP_WRITEMASK_0 | D3DSP_WRITEMASK_1 | D3DSP_WRITEMASK_2),
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE,
        D3DPS_END()
    };
    static const DWORD bad_t1[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_TEX, 0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_WRITEMASK_ALL | 1u,
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_NOSWIZZLE | 1u,
        D3DPS_END()
    };
    static const DWORD bad_hdr[] = { 0x12345678u, D3DPS_END() };

    IDirect3D8 *d3d = NULL;
    IDirect3DDevice8 *dev = NULL;
    IDirect3DSurface8 *bb = NULL;
    IDirect3DTexture8 *tex = NULL;
    D3DPRESENT_PARAMETERS pp;
    D3DCAPS8 caps;
    D3DLOCKED_RECT lr;
    DWORD h_diff = 0u, h_diff2 = 0u, h_tex = 0u, h_mod = 0u, h_bad = 99u;
    DWORD cur = 0u, sz = 0u, got[16];
    float cval[4] = { 1.0f, 0.0f, 0.0f, 1.0f };

    host_csm_reset(G9_T6031);
    g_bridge_present = 1;

    d3d = Direct3DCreate8(220u);
    assert(d3d != NULL);
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.BackBufferWidth = 64;
    pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = (HWND)&g_sim_wnd_tag;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    assert(SUCCEEDED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, (HWND)&g_sim_wnd_tag,
                     D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));

    /* Caps must NOT advertise PS 1.1+ */
    assert(SUCCEEDED(IDirect3DDevice8_GetDeviceCaps(dev, &caps)));
    assert(caps.PixelShaderVersion == D3DPS_VERSION(0, 0));
    assert(caps.MaxPixelShaderValue == 0.0f);

    /* Reject invalid/unsupported programs & constants */
    assert(IDirect3DDevice8_CreatePixelShader(dev, NULL, &h_bad) == D3DERR_INVALIDCALL);
    assert(IDirect3DDevice8_CreatePixelShader(dev, ps_diff, NULL) == D3DERR_INVALIDCALL);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_hdr, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_ver10, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_ver20, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_const, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_v1, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_srcmod, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_swiz, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_mask, &h_bad)) && h_bad == 0u);
    assert(FAILED(IDirect3DDevice8_CreatePixelShader(dev, bad_t1, &h_bad)) && h_bad == 0u);
    assert(IDirect3DDevice8_SetPixelShaderConstant(dev, 0, cval, 1) == D3DERR_NOTAVAILABLE);
    assert(IDirect3DDevice8_GetPixelShaderConstant(dev, 0, cval, 1) == D3DERR_NOTAVAILABLE);

    /* Create + generation non-aliasing on delete/recreate */
    assert(SUCCEEDED(IDirect3DDevice8_CreatePixelShader(dev, ps_diff, &h_diff)) && h_diff != 0u);
    assert(SUCCEEDED(IDirect3DDevice8_DeletePixelShader(dev, h_diff)));
    assert(IDirect3DDevice8_DeletePixelShader(dev, h_diff) == D3DERR_INVALIDCALL);
    assert(SUCCEEDED(IDirect3DDevice8_CreatePixelShader(dev, ps_diff, &h_diff2)) && h_diff2 != 0u);
    assert(h_diff2 != h_diff);
    assert(IDirect3DDevice8_SetPixelShader(dev, h_diff) == D3DERR_INVALIDCALL);
    assert(IDirect3DDevice8_GetPixelShaderFunction(dev, h_diff, NULL, &sz) == D3DERR_INVALIDCALL);
    h_diff = h_diff2;

    assert(SUCCEEDED(IDirect3DDevice8_CreatePixelShader(dev, ps_tex, &h_tex)) && h_tex != 0u);
    assert(SUCCEEDED(IDirect3DDevice8_CreatePixelShader(dev, ps_mod, &h_mod)) && h_mod != 0u);

    /* Bytecode size query + MOREDATA + exact round-trip */
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShaderFunction(dev, h_mod, NULL, &sz)));
    assert(sz == sizeof(ps_mod));
    sz = 8u;
    assert(IDirect3DDevice8_GetPixelShaderFunction(dev, h_mod, got, &sz) == D3DERR_MOREDATA);
    assert(sz == sizeof(ps_mod));
    sz = sizeof(got);
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShaderFunction(dev, h_mod, got, &sz)));
    assert(sz == sizeof(ps_mod) && memcmp(got, ps_mod, sizeof(ps_mod)) == 0);

    /* Create 4x4 A8R8G8B8 texture with alpha=128 (0x80) and RGB=(200,100,50) */
    assert(SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 4, 4, 1, 0, D3DFMT_A8R8G8B8,
                                                    D3DPOOL_MANAGED, &tex)));
    assert(SUCCEEDED(IDirect3DTexture8_LockRect(tex, 0, &lr, NULL, 0)));
    for (int y = 0; y < 4; ++y) {
        DWORD *row = (DWORD *)((BYTE *)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) row[x] = 0x80C86432u;
    }
    assert(SUCCEEDED(IDirect3DTexture8_UnlockRect(tex, 0)));

    /* Unbound texture semantics: tex t0 with tex0==NULL -> (0,0,0,1), mul -> (0,0,0,v0.a) */
    typedef struct { float x, y, z, rhw; DWORD c; float u, v; } TlVert;
    TlVert q_full[6] = {
        { -0.5f, -0.5f, 0.5f, 1.0f, 0x40FF00FFu, 0.0f, 0.0f },
        { 63.5f, -0.5f, 0.5f, 1.0f, 0x40FF00FFu, 1.0f, 0.0f },
        { 63.5f, 63.5f, 0.5f, 1.0f, 0x40FF00FFu, 1.0f, 1.0f },
        { -0.5f, -0.5f, 0.5f, 1.0f, 0x40FF00FFu, 0.0f, 0.0f },
        { 63.5f, 63.5f, 0.5f, 1.0f, 0x40FF00FFu, 1.0f, 1.0f },
        { -0.5f, 63.5f, 0.5f, 1.0f, 0x40FF00FFu, 0.0f, 1.0f }
    };
    assert(SUCCEEDED(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &bb)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_FALSE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHAFUNC, D3DCMP_GREATER)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHAREF, 128u)));
    assert(SUCCEEDED(IDirect3DDevice8_SetVertexShader(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)));
    assert(SUCCEEDED(IDirect3DDevice8_SetTexture(dev, 0, NULL)));

    /* Unbound tex + ps_tex: alpha=255 > 128 passes -> pure black 0x000000 (NOT magenta v0!) */
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_tex)));
    assert(SUCCEEDED(IDirect3DDevice8_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xFF112233u, 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, q_full, sizeof(TlVert))));
    assert(SUCCEEDED(IDirect3DDevice8_EndScene(dev)));
    assert(read_bb_rgb(bb, 32, 32) == 0x000000u);

    /* Unbound tex + ps_mod with v0.a=0x40 (64 <= 128): rejected by alpha test -> bg 0x112233 preserved! */
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_mod)));
    assert(SUCCEEDED(IDirect3DDevice8_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xFF112233u, 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, q_full, sizeof(TlVert))));
    assert(SUCCEEDED(IDirect3DDevice8_EndScene(dev)));
    assert(read_bb_rgb(bb, 32, 32) == 0x112233u);

    /* Bound alpha texture (tex.a=128) + ps_tex with alpha test GREATER 100 -> passes -> (200,100,50) */
    assert(SUCCEEDED(IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex)));
    assert(SUCCEEDED(IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHAREF, 100u)));
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_tex)));
    assert(SUCCEEDED(IDirect3DDevice8_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xFF112233u, 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, q_full, sizeof(TlVert))));
    assert(SUCCEEDED(IDirect3DDevice8_EndScene(dev)));
    assert(read_bb_rgb(bb, 32, 32) == 0xC86432u);

    /* Same texture + ps_mod with v0.a=128: tex.a*v0.a = 64 <= 100 -> alpha test rejects -> 0x112233! */
    for (int i = 0; i < 6; ++i) q_full[i].c = 0x80FFFFFFu;
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_mod)));
    assert(SUCCEEDED(IDirect3DDevice8_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xFF112233u, 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, q_full, sizeof(TlVert))));
    assert(SUCCEEDED(IDirect3DDevice8_EndScene(dev)));
    assert(read_bb_rgb(bb, 32, 32) == 0x112233u);

    /* StateBlock recording/apply + rejection when recorded PS was deleted */
    DWORD sb_ps = 0u, sb_cap = 0u;
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, 0u)));
    assert(SUCCEEDED(IDirect3DDevice8_BeginStateBlock(dev)));
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_diff)));
    assert(SUCCEEDED(IDirect3DDevice8_EndStateBlock(dev, &sb_ps)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == 0u);
    assert(SUCCEEDED(IDirect3DDevice8_ApplyStateBlock(dev, sb_ps)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == h_diff);
    assert(SUCCEEDED(IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_PIXELSTATE, &sb_cap)));
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_tex)));
    assert(SUCCEEDED(IDirect3DDevice8_ApplyStateBlock(dev, sb_cap)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == h_diff);
    assert(SUCCEEDED(IDirect3DDevice8_DeletePixelShader(dev, h_diff)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == 0u);
    assert(IDirect3DDevice8_ApplyStateBlock(dev, sb_ps) == D3DERR_INVALIDCALL);
    assert(SUCCEEDED(IDirect3DDevice8_DeleteStateBlock(dev, sb_ps)));
    assert(SUCCEEDED(IDirect3DDevice8_DeleteStateBlock(dev, sb_cap)));

    /* Reset unbinds active PS but keeps existing shader handles valid; Release frees all */
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_tex)));
    assert(SUCCEEDED(IDirect3DDevice8_Reset(dev, &pp)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == 0u);
    assert(SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_tex)));
    assert(SUCCEEDED(IDirect3DDevice8_GetPixelShader(dev, &cur)) && cur == h_tex);

    /* Intentionally leave h_tex and h_mod allocated to verify Release frees all with 0 leaks */
    IDirect3DSurface8_Release(bb);
    IDirect3DTexture8_Release(tex);
    IDirect3DDevice8_Release(dev);
    IDirect3D8_Release(d3d);

    assert(g_open_handles == 0u);
    assert(g_alloc_live == 0u);
    printf("PASS: PS 1.1 subset lifecycle, lowering, unbound tex0, alpha test, stateblocks, reset & zero-leak teardown\n");
}

int main(void) {
    test_gxpdraw_unmodified_d3d8();
    test_fail_closed_no_hw();
    test_practical_features_and_negatives();
    test_ps1_subset_comprehensive();
    printf("ALL D3D8 HOST E2E TESTS PASSED (0 leaks, 0 open handles, %u IOCTLs)\n", g_ioctl_count);
    return 0;
}
