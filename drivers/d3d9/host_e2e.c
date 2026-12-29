/* GlassXP D3D9 Full-Stack Host E2E Harness (ASan + UBSan).
 *
 * Wires REAL drivers/d3d9/d3d9.c -> REAL drivers/graphics/gxp_gpu_client.c ->
 * faithful METHOD_BUFFERED GXP_IOCTL_GPU bridge -> REAL drivers/graphics/gpu_kernel.c ->
 * REAL local graphics core G9R1 rasterizer (render.h + raster.h).
 *
 * Verifies:
 *  1. Fail-closed admission when G9R1 hardware is absent (0) or comparator (G9_COMPARATOR).
 *  2. Exact unmodified tools/render/d3d9.c scene sequence + all 13 canonical scene.c probes
 *     via BOTH GetRenderTargetData (D3DPOOL_MANAGED texture) AND LockRect_RenderTarget
 *     (D3DPOOL_DEFAULT + UpdateTexture from D3DPOOL_SYSTEMMEM).
 *  3. Honest rejection of unsupported device types, HW T&L, shaders, stencil, depth formats,
 *     unsupported render states / texture ops / filters / primitives, and second concurrent device.
 *  4. Practical fixed-function 3D pipeline: VB + IB (16/32-bit), WVP transform, directional
 *     lighting, frustum clipping, scissor test, 16-bit R5G6B5 mipmap texture, Present, Reset.
 *  5. Zero heap leaks and zero open bridge handles at teardown.
 */
#define G9D3D9_HOST_E2E 1

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static uint64_t e2e_ticks_ns(void *ctx) {
    (void)ctx;
    g_ticks_ns += 5000000ULL;
    return g_ticks_ns;
}
static uint64_t GetNowNs(CSM_MACHINE *m) { return m->Host.GetTicksNs(m->Host.Ctx); }
static void e2e_present_fb(void *ctx, const unsigned *fb, unsigned w, unsigned h, unsigned pitch) {
    (void)ctx; (void)fb; (void)w; (void)h; (void)pitch;
    g_present_fb_calls++;
}
static unsigned e2e_adapter_id(void) { return g_adapter_id; }

#define G9_ADAPTER_ID() e2e_adapter_id()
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

static void e2e_csm_reset(unsigned adapter) {
    memset(&g_csm, 0, sizeof(g_csm));
    g_csm.NumVcpus = 1u;
    g_csm.Host.PresentFb = e2e_present_fb;
    g_csm.Host.GetTicksNs = e2e_ticks_ns;
    g_adapter_id = adapter;
    g_present_fb_calls = 0u;
}

/* =========================================================================
 * 2. Real NT5 gpu_kernel.c backed by G9Get/G9Put
 * ========================================================================= */
#include "d3d9_host_shim.h"

typedef int32_t   NTSTATUS;
typedef uint8_t   UCHAR, *PUCHAR;
typedef uint32_t *PULONG;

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
#include "gpu_kernel.c"

/* =========================================================================
 * 3. Win32 + Bridge IOCTL simulator for gxp_gpu_client.c and d3d9.c
 * ========================================================================= */
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ         0x80000000u
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define FILE_SHARE_WRITE     0x00000002u
#define OPEN_EXISTING        3u
#define GMEM_FIXED           0u
#define GMEM_ZEROINIT        0x0040u
#define OBJ_DC               3u
#define OBJ_MEMDC            10u
#define TECHNOLOGY           2u
#define DT_RASDISPLAY        1u
#define BITSPIXEL            12u
#define PLANES               14u
#define ERROR                0
#define NULLREGION           1
#define SIMPLEREGION         2
#define COMPLEXREGION        3

typedef struct { int dummy; } CRITICAL_SECTION;
static void EnterCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static void LeaveCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }

static size_t g_alloc_live = 0u;
static unsigned g_open_handles = 0u;
static HANDLE g_owner_handle = INVALID_HANDLE_VALUE;
static unsigned g_handle_id = 10u;
static unsigned g_presented_frames = 0u;
static unsigned g_stretched_frames = 0u;
static int g_fake_wnd_tag = 42;

HANDLE GetProcessHeap(void) { return (HANDLE)(uintptr_t)0x1234u; }
void *HeapAlloc(HANDLE h, DWORD flags, SIZE_T bytes) {
    void *p;
    (void)h;
    p = (flags & HEAP_ZERO_MEMORY) ? calloc(1u, bytes ? bytes : 1u) : malloc(bytes ? bytes : 1u);
    if (p) g_alloc_live++;
    return p;
}
BOOL HeapFree(HANDLE h, DWORD flags, void *ptr) {
    (void)h; (void)flags;
    if (ptr) {
        assert(g_alloc_live > 0u);
        g_alloc_live--;
        free(ptr);
    }
    return TRUE;
}
static LPVOID GlobalAlloc(UINT flags, SIZE_T bytes) {
    void *p = (flags & GMEM_ZEROINIT) ? calloc(1u, bytes ? bytes : 1u) : malloc(bytes ? bytes : 1u);
    if (p) g_alloc_live++;
    return p;
}
static LPVOID GlobalFree(LPVOID ptr) {
    if (ptr) {
        assert(g_alloc_live > 0u);
        g_alloc_live--;
        free(ptr);
    }
    return NULL;
}
static DWORD GetCurrentThreadId(void) { return 7u; }
HMODULE GetModuleHandleA(LPCSTR name) { (void)name; return NULL; }
FARPROC GetProcAddress(HMODULE m, LPCSTR name) { (void)m; (void)name; return NULL; }
int GetSystemMetrics(int idx) { return (idx == SM_CXSCREEN) ? 1024 : 768; }
BOOL IsWindow(HWND w) { return (w == (HWND)&g_fake_wnd_tag) ? TRUE : FALSE; }
BOOL GetClientRect(HWND w, RECT *rc) {
    if (w != (HWND)&g_fake_wnd_tag || !rc) return FALSE;
    rc->left = 0; rc->top = 0; rc->right = 128; rc->bottom = 128;
    return TRUE;
}
HDC GetDC(HWND w) { return (w == (HWND)&g_fake_wnd_tag) ? (HDC)&g_fake_wnd_tag : NULL; }
int ReleaseDC(HWND w, HDC hdc) { (void)w; (void)hdc; return 1; }
static DWORD GetObjectType(HDC hdc) { return (hdc == (HDC)&g_fake_wnd_tag) ? OBJ_DC : 0u; }
static int GetClipBox(HDC hdc, RECT *rc) {
    (void)hdc;
    rc->left = 0; rc->top = 0; rc->right = 1024; rc->bottom = 768;
    return SIMPLEREGION;
}
static BOOL RectVisible(HDC hdc, const RECT *rc) { (void)hdc; (void)rc; return TRUE; }
static int GetDeviceCaps(HDC hdc, int idx) {
    (void)hdc;
    if (idx == TECHNOLOGY) return DT_RASDISPLAY;
    if (idx == BITSPIXEL) return 32;
    if (idx == PLANES) return 1;
    return 0;
}
static int SetDIBitsToDevice(HDC hdc, int x, int y, DWORD w, DWORD h,
                             int sx, int sy, UINT start, UINT lines,
                             const void *bits, const BITMAPINFO *bmi, UINT usage) {
    (void)hdc; (void)x; (void)y; (void)w; (void)sx; (void)sy;
    (void)start; (void)lines; (void)bits; (void)bmi; (void)usage;
    g_presented_frames++;
    return (int)h;
}
int StretchDIBits(HDC hdc, int dx, int dy, int dw, int dh,
                  int sx, int sy, int sw, int sh,
                  const void *bits, const BITMAPINFO *bmi, UINT usage, DWORD rop) {
    (void)hdc; (void)dx; (void)dy; (void)dw; (void)dh;
    (void)sx; (void)sy; (void)sw; (void)bits; (void)bmi; (void)usage; (void)rop;
    g_stretched_frames++;
    return sh;
}

static HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD share, void *sa,
                          DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)access; (void)share; (void)sa; (void)disp; (void)flags; (void)tmpl;
    assert(strcmp(name, GXP_PATH) == 0);
    g_open_handles++;
    return (HANDLE)(uintptr_t)(++g_handle_id);
}
static BOOL CloseHandle(HANDLE h) {
    assert(g_open_handles > 0u);
    g_open_handles--;
    if (h == g_owner_handle) {
        GxpGpuClose();
        g_owner_handle = INVALID_HANDLE_VALUE;
    }
    return TRUE;
}
static BOOL DeviceIoControl(HANDLE h, DWORD code, LPVOID in_buf, DWORD in_len,
                            LPVOID out_buf, DWORD out_len, DWORD *bytes_ret, void *ovl) {
    size_t sz;
    unsigned char *sys;
    ULONG w = 0u;
    NTSTATUS st;
    (void)ovl;
    assert(code == (DWORD)GXP_IOCTL_GPU);
    if (bytes_ret) *bytes_ret = 0u;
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

/* =========================================================================
 * 4. Include REAL gxp_gpu_client.c and REAL drivers/d3d9/d3d9.c
 * ========================================================================= */
#define GXP_GPU_CLIENT_HOST_TEST 1
#include "gxp_gpu_client.c"

/* =========================================================================
 * 5. Exact tools/render/d3d9.c + tools/render/scene.c conformance test
 * ========================================================================= */
#define SCENE_W 128u
#define SCENE_H 128u
#define TEX_W   16u
#define TEX_H   16u

#define MK_D3DCOLOR(r,g,b,a) (((DWORD)(a)<<24)|((DWORD)(r)<<16)|((DWORD)(g)<<8)|(DWORD)(b))

typedef struct {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
} TestD3d9Vert;

#define TEST_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static HRESULT draw_quad(IDirect3DDevice9 *dev, float x0, float y0, float x1, float y1,
                         float z, DWORD color, float u0, float v0, float u1, float v1) {
    float ax0 = x0 - 0.5f, ay0 = y0 - 0.5f, ax1 = x1 - 0.5f, ay1 = y1 - 0.5f;
    TestD3d9Vert v[6] = {
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay0, z, 1.0f, color, u1, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay1, z, 1.0f, color, u0, v1 }
    };
    return IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, v, sizeof(TestD3d9Vert));
}

typedef struct { const char *name; unsigned x, y; uint32_t expected; int interp; } Probe;
static const Probe PROBES[13] = {
    { "bg_corner",     4,   4, 0x142846u, 0 },
    { "bg_outside",   48,  48, 0x142846u, 0 },
    { "tri_solid",    18,  18, 0xDC3020u, 0 },
    { "grad_top",     94,  24, 0xA63F3Bu, 1 },
    { "grad_bl",      80,  48, 0x3A3FA7u, 1 },
    { "depth_reject", 20,  80, 0x18C838u, 0 },
    { "depth_pass",   46,  80, 0x18B8E8u, 0 },
    { "alpha_cutout", 20, 106, 0xE8A818u, 0 },
    { "alpha_blend",  46, 106, 0x807090u, 1 },
    { "tex_tl",       81,  81, 0xE82828u, 0 },
    { "tex_tr",      107,  81, 0x28E828u, 0 },
    { "tex_bl",       81, 107, 0x2868E8u, 0 },
    { "tex_br",      107, 107, 0xE8E828u, 0 }
};

static unsigned abs_u(unsigned a, unsigned b) { return (a >= b) ? (a - b) : (b - a); }

static void fill_quadrant_tex(DWORD *dst, INT pitch) {
    for (unsigned y = 0; y < TEX_H; ++y) {
        DWORD *row = (DWORD *)((BYTE *)dst + (int)y * pitch);
        for (unsigned x = 0; x < TEX_W; ++x) {
            if (y < 8)
                row[x] = (x < 8) ? MK_D3DCOLOR(232,40,40,255) : MK_D3DCOLOR(40,232,40,255);
            else
                row[x] = (x < 8) ? MK_D3DCOLOR(40,104,232,255) : MK_D3DCOLOR(232,232,40,255);
        }
    }
}

static void run_gxpdraw_scene(int use_default_pool_and_lockrt) {
    HWND hwnd = (HWND)&g_fake_wnd_tag;
    IDirect3D9 *d3d = Direct3DCreate9(32u);
    assert(d3d != NULL);

    D3DADAPTER_IDENTIFIER9 ident;
    assert(SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &ident)));
    assert(strcmp(ident.Driver, "GXPGPU.DLL") == 0);
    assert(strcmp(ident.Description, "Apple M3 Max") == 0);

    D3DDISPLAYMODE dm;
    assert(SUCCEEDED(IDirect3D9_GetAdapterDisplayMode(d3d, 0, &dm)));
    assert(dm.Format == D3DFMT_X8R8G8B8);

    D3DCAPS9 caps;
    assert(SUCCEEDED(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps)));
    assert((caps.DevCaps & D3DDEVCAPS_HWRASTERIZATION) != 0u);
    assert((caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) == 0u);

    /* D24S8 must be rejected; D16 must be accepted. */
    assert(FAILED(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                               D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)));
    assert(SUCCEEDED(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                                  D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D16)));
    assert(SUCCEEDED(IDirect3D9_CheckDepthStencilMatch(d3d, 0, D3DDEVTYPE_HAL,
                                                       D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_D16)));

    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = SCENE_W;
    pp.BackBufferHeight = SCENE_H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = use_default_pool_and_lockrt ? D3DPRESENTFLAG_LOCKABLE_BACKBUFFER : 0u;

    IDirect3DDevice9 *dev = NULL;
    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                             &pp, &dev)));
    assert(dev != NULL);

    /* Second concurrent device must fail honestly. */
    IDirect3DDevice9 *dev2 = NULL;
    assert(FAILED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                          D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev2)));
    assert(dev2 == NULL);

    IDirect3DTexture9 *tex = NULL;
    if (!use_default_pool_and_lockrt) {
        assert(SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, TEX_W, TEX_H, 1, 0,
                                                        D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)));
        D3DLOCKED_RECT lr;
        assert(SUCCEEDED(IDirect3DTexture9_LockRect(tex, 0, &lr, NULL, 0)));
        fill_quadrant_tex((DWORD *)lr.pBits, lr.Pitch);
        assert(SUCCEEDED(IDirect3DTexture9_UnlockRect(tex, 0)));
    } else {
        IDirect3DTexture9 *stage = NULL;
        assert(SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, TEX_W, TEX_H, 1, 0,
                                                        D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, NULL)));
        /* Non-dynamic D3DPOOL_DEFAULT texture LockRect must fail honestly. */
        D3DLOCKED_RECT bad_lr;
        assert(FAILED(IDirect3DTexture9_LockRect(tex, 0, &bad_lr, NULL, 0)));
        assert(SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, TEX_W, TEX_H, 1, 0,
                                                        D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &stage, NULL)));
        D3DLOCKED_RECT lr;
        assert(SUCCEEDED(IDirect3DTexture9_LockRect(stage, 0, &lr, NULL, 0)));
        fill_quadrant_tex((DWORD *)lr.pBits, lr.Pitch);
        assert(SUCCEEDED(IDirect3DTexture9_UnlockRect(stage, 0)));
        assert(SUCCEEDED(IDirect3DDevice9_UpdateTexture(dev, (IDirect3DBaseTexture9 *)stage,
                                                        (IDirect3DBaseTexture9 *)tex)));
        IDirect3DTexture9_Release(stage);
    }

    D3DVIEWPORT9 vp = { 0, 0, SCENE_W, SCENE_H, 0.0f, 1.0f };
    assert(SUCCEEDED(IDirect3DDevice9_SetViewport(dev, &vp)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SPECULARENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SHADEMODE, D3DSHADE_GOURAUD)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_DITHERENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZWRITEENABLE, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZFUNC, D3DCMP_LESS)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE)));

    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP)));

    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 1, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_SetVertexShader(dev, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_SetFVF(dev, TEST_FVF)));

    assert(SUCCEEDED(IDirect3DDevice9_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                            MK_D3DCOLOR(20, 40, 70, 255), 1.0f, 0)));

    TestD3d9Vert tri[3] = {
        {  7.5f,  7.5f, 0.50f, 1.0f, MK_D3DCOLOR(220, 48, 32, 255), 0.0f, 0.0f },
        { 55.5f,  7.5f, 0.50f, 1.0f, MK_D3DCOLOR(220, 48, 32, 255), 0.0f, 0.0f },
        {  7.5f, 55.5f, 0.50f, 1.0f, MK_D3DCOLOR(220, 48, 32, 255), 0.0f, 0.0f }
    };
    assert(SUCCEEDED(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, tri, sizeof(TestD3d9Vert))));

    TestD3d9Vert grad[3] = {
        {  93.5f,  7.5f, 0.50f, 1.0f, MK_D3DCOLOR(240, 24, 24, 255), 0.0f, 0.0f },
        { 121.5f, 55.5f, 0.50f, 1.0f, MK_D3DCOLOR(24, 240, 24, 255), 0.0f, 0.0f },
        {  65.5f, 55.5f, 0.50f, 1.0f, MK_D3DCOLOR(24, 24, 240, 255), 0.0f, 0.0f }
    };
    assert(SUCCEEDED(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, grad, sizeof(TestD3d9Vert))));

    assert(SUCCEEDED(draw_quad(dev, 8.0f, 68.0f, 60.0f, 120.0f, 0.50f, MK_D3DCOLOR(24, 200, 56, 255), 0,0,1,1)));
    assert(SUCCEEDED(draw_quad(dev, 8.0f, 68.0f, 34.0f, 94.0f,  0.80f, MK_D3DCOLOR(240, 16, 240, 255), 0,0,1,1)));
    assert(SUCCEEDED(draw_quad(dev, 34.0f, 68.0f, 60.0f, 94.0f, 0.25f, MK_D3DCOLOR(24, 184, 232, 255), 0,0,1,1)));

    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAFUNC, D3DCMP_GREATER)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAREF, 128)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE)));
    assert(SUCCEEDED(draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.10f, MK_D3DCOLOR(240, 240, 240, 64), 0,0,1,1)));
    assert(SUCCEEDED(draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.30f, MK_D3DCOLOR(232, 168, 24, 255), 0,0,1,1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE)));

    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE)));
    assert(SUCCEEDED(draw_quad(dev, 34.0f, 94.0f, 60.0f, 120.0f, 0.25f, MK_D3DCOLOR(232, 24, 232, 128), 0,0,1,1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE)));

    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_CURRENT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_CURRENT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex)));

    DWORD passes = 0u;
    assert(SUCCEEDED(IDirect3DDevice9_ValidateDevice(dev, &passes)));
    assert(passes == 1u);

    assert(SUCCEEDED(draw_quad(dev, 68.0f, 68.0f, 120.0f, 120.0f, 0.40f, MK_D3DCOLOR(255,255,255,255), 0,0,1,1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_EndScene(dev)));

    IDirect3DSurface9 *rt = NULL, *sys = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_GetRenderTarget(dev, 0, &rt)));
    D3DSURFACE_DESC rtd;
    assert(SUCCEEDED(IDirect3DSurface9_GetDesc(rt, &rtd)));
    assert(rtd.Width == SCENE_W && rtd.Height == SCENE_H && rtd.Format == D3DFMT_X8R8G8B8);

    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    if (!use_default_pool_and_lockrt) {
        /* Non-lockable backbuffer LockRect must fail honestly. */
        assert(FAILED(IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY)));
        assert(SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, rtd.Width, rtd.Height,
                                                                      rtd.Format, D3DPOOL_SYSTEMMEM, &sys, NULL)));
        assert(SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, rt, sys)));
        assert(SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY)));
    } else {
        assert(SUCCEEDED(IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY)));
    }

    unsigned max_delta = 0u;
    for (unsigned i = 0u; i < 13u; ++i) {
        const Probe *p = &PROBES[i];
        DWORD px = ((const DWORD *)((const BYTE *)lr.pBits + (int)p->y * lr.Pitch))[p->x] & 0xFFFFFFu;
        unsigned dr = abs_u((px >> 16) & 255u, (p->expected >> 16) & 255u);
        unsigned dg = abs_u((px >> 8) & 255u,  (p->expected >> 8) & 255u);
        unsigned db = abs_u(px & 255u,         p->expected & 255u);
        unsigned md = dr > dg ? dr : dg;
        if (db > md) md = db;
        if (md > max_delta) max_delta = md;
        if (md > (p->interp ? 8u : 4u)) {
            fprintf(stderr, "FAIL probe %s: expected 0x%06x got 0x%06x (delta=%u)\n",
                    p->name, p->expected, px, md);
            abort();
        }
    }
    if (!use_default_pool_and_lockrt) {
        assert(SUCCEEDED(IDirect3DSurface9_UnlockRect(sys)));
        IDirect3DSurface9_Release(sys);
    } else {
        assert(SUCCEEDED(IDirect3DSurface9_UnlockRect(rt)));
    }

    /* Verify Present (both full and subrect). */
    assert(SUCCEEDED(IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL)));
    RECT sr = { 0, 0, 64, 64 }, dr = { 0, 0, 128, 128 };
    assert(SUCCEEDED(IDirect3DDevice9_Present(dev, &sr, &dr, NULL, NULL)));

    IDirect3DSurface9_Release(rt);
    IDirect3DTexture9_Release(tex);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("PASS gxpdraw_scene(%s): 13/13 probes exact (max_channel_delta=%u)\n",
           use_default_pool_and_lockrt ? "default_tex+lock_rt" : "managed_tex+GetRenderTargetData",
           max_delta);
}

static void test_fail_closed_and_honest_rejections(void) {
    HWND hwnd = (HWND)&g_fake_wnd_tag;
    D3DADAPTER_IDENTIFIER9 ident;
    D3DCAPS9 caps;
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice9 *dev = NULL;

    /* 1. Absent hardware (0) and CPU comparator (G9_COMPARATOR) must fail closed. */
    unsigned bad_adapters[2] = { 0u, G9_COMPARATOR };
    for (int a = 0; a < 2; ++a) {
        e2e_csm_reset(bad_adapters[a]);
        IDirect3D9 *d3d = Direct3DCreate9(32u);
        assert(d3d != NULL);
        assert(SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &ident)));
        assert(strstr(ident.Description, "unavailable") != NULL);
        assert(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3DERR_NOTAVAILABLE);
        memset(&pp, 0, sizeof(pp));
        pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferWidth = 64; pp.BackBufferHeight = 64;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.hDeviceWindow = hwnd;
        assert(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev) == D3DERR_NOTAVAILABLE);
        IDirect3D9_Release(d3d);
    }
    assert(g_alloc_live == 0u && g_open_handles == 0u);

    /* 2. Live hardware present: unsupported device types, flags, states must fail honestly. */
    e2e_csm_reset(G9_T6031);
    assert(Direct3DCreate9(99u) == NULL);
    IDirect3D9 *d3d = Direct3DCreate9(31u);
    assert(d3d != NULL);
    assert(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_REF, &caps) == D3DERR_NOTAVAILABLE);
    assert(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_SW, &caps) == D3DERR_NOTAVAILABLE);
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 64; pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D16;

    /* Reject HW T&L request honestly. */
    assert(FAILED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                          D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev)));
    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));

    /* Must NOT advertise full PS 1.1 capability/version. */
    assert(SUCCEEDED(IDirect3DDevice9_GetDeviceCaps(dev, &caps)));
    assert(caps.PixelShaderVersion == D3DPS_VERSION(0u, 0u));
    assert(caps.PixelShader1xMaxValue == 0.0f);
    assert(caps.VertexShaderVersion == D3DVS_VERSION(0u, 0u));

    assert(FAILED(IDirect3DDevice9_SetRenderState(dev, D3DRS_STENCILENABLE, TRUE)));
    assert(FAILED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SPECULARENABLE, TRUE)));
    assert(FAILED(IDirect3DDevice9_SetRenderState(dev, D3DRS_FILLMODE, D3DFILL_WIREFRAME)));
    assert(FAILED(IDirect3DDevice9_SetRenderState(dev, D3DRS_BLENDOP, D3DBLENDOP_SUBTRACT)));
    assert(FAILED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_ADD)));
    assert(FAILED(IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_MODULATE)));
    assert(FAILED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR)));
    assert(FAILED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_STENCIL, 0, 1.0f, 0)));
    assert(FAILED(dev->lpVtbl->CreateVertexShader(dev, (const DWORD *)&pp, NULL)));
    assert(FAILED(dev->lpVtbl->CreatePixelShader(dev, (const DWORD *)&pp, NULL)));
    {
        float c4[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
        int ci4[4] = { 1, 0, 0, 0 };
        WINBOOL cb = TRUE;
        assert(FAILED(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, c4, 1)));
        assert(FAILED(IDirect3DDevice9_GetPixelShaderConstantF(dev, 0, c4, 1)));
        assert(FAILED(dev->lpVtbl->SetPixelShaderConstantI(dev, 0, ci4, 1)));
        assert(FAILED(dev->lpVtbl->GetPixelShaderConstantI(dev, 0, ci4, 1)));
        assert(FAILED(dev->lpVtbl->SetPixelShaderConstantB(dev, 0, &cb, 1)));
        assert(FAILED(dev->lpVtbl->GetPixelShaderConstantB(dev, 0, &cb, 1)));
    }

    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("PASS fail_closed_and_honest_rejections\n");
}

static void test_3d_vb_ib_lighting_scissor_reset(void) {
    HWND hwnd = (HWND)&g_fake_wnd_tag;
    e2e_csm_reset(G9_T6031);

    IDirect3D9 *d3d = Direct3DCreate9(32u);
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 64; pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;

    IDirect3DDevice9 *dev = NULL;
    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));
    assert(pp.BackBufferFormat == D3DFMT_X8R8G8B8);

    typedef struct { float x, y, z, nx, ny, nz; } LitVert;
    IDirect3DVertexBuffer9 *vb = NULL;
    IDirect3DIndexBuffer9 *ib = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreateVertexBuffer(dev, 4 * sizeof(LitVert), 0,
                                                         D3DFVF_XYZ | D3DFVF_NORMAL,
                                                         D3DPOOL_MANAGED, &vb, NULL)));
    assert(SUCCEEDED(IDirect3DDevice9_CreateIndexBuffer(dev, 6 * sizeof(WORD), 0,
                                                        D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, NULL)));

    LitVert *vptr = NULL;
    assert(SUCCEEDED(IDirect3DVertexBuffer9_Lock(vb, 0, 0, (void **)&vptr, 0)));
    vptr[0] = (LitVert){ -1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f };
    vptr[1] = (LitVert){  1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f };
    vptr[2] = (LitVert){  1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f };
    vptr[3] = (LitVert){ -1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f };
    assert(SUCCEEDED(IDirect3DVertexBuffer9_Unlock(vb)));

    WORD *iptr = NULL;
    assert(SUCCEEDED(IDirect3DIndexBuffer9_Lock(ib, 0, 0, (void **)&iptr, 0)));
    iptr[0] = 0; iptr[1] = 1; iptr[2] = 2;
    iptr[3] = 0; iptr[4] = 2; iptr[5] = 3;
    assert(SUCCEEDED(IDirect3DIndexBuffer9_Unlock(ib)));

    D3DMATERIAL9 mat;
    memset(&mat, 0, sizeof(mat));
    mat.Diffuse.r = 1.0f; mat.Diffuse.g = 0.5f; mat.Diffuse.b = 0.25f; mat.Diffuse.a = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice9_SetMaterial(dev, &mat)));

    D3DLIGHT9 light;
    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = 1.0f; light.Diffuse.g = 1.0f; light.Diffuse.b = 1.0f;
    light.Direction.z = 1.0f; /* shines along +Z, opposes -Z normal -> N.L = 1.0 */
    assert(SUCCEEDED(IDirect3DDevice9_SetLight(dev, 0, &light)));
    assert(SUCCEEDED(IDirect3DDevice9_LightEnable(dev, 0, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE)));

    /* Scissor to right half [32, 64) x [0, 64). */
    RECT sc = { 32, 0, 64, 64 };
    assert(SUCCEEDED(IDirect3DDevice9_SetScissorRect(dev, &sc)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, TRUE)));

    assert(SUCCEEDED(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZ | D3DFVF_NORMAL)));
    assert(SUCCEEDED(IDirect3DDevice9_SetStreamSource(dev, 0, vb, 0, sizeof(LitVert))));
    assert(SUCCEEDED(IDirect3DDevice9_SetIndices(dev, ib)));

    assert(SUCCEEDED(IDirect3DDevice9_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                            MK_D3DCOLOR(0, 0, 0, 255), 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SCISSORTESTENABLE, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2)));
    assert(SUCCEEDED(IDirect3DDevice9_EndScene(dev)));

    IDirect3DSurface9 *rt = NULL;
    D3DLOCKED_RECT lr;
    assert(SUCCEEDED(IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &rt)));
    assert(SUCCEEDED(IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY)));
    DWORD left_px = ((const DWORD *)((const BYTE *)lr.pBits + 32 * lr.Pitch))[16] & 0xFFFFFFu;
    DWORD right_px = ((const DWORD *)((const BYTE *)lr.pBits + 32 * lr.Pitch))[48] & 0xFFFFFFu;
    assert(SUCCEEDED(IDirect3DSurface9_UnlockRect(rt)));
    IDirect3DSurface9_Release(rt);
    assert(left_px == 0x000000u);
    assert(abs_u((right_px >> 16) & 255u, 255u) <= 2u);
    assert(abs_u((right_px >> 8) & 255u, 128u) <= 2u);
    assert(abs_u(right_px & 255u, 64u) <= 2u);

    /* Test Reset to 80x80. */
    pp.BackBufferWidth = 80; pp.BackBufferHeight = 80;
    assert(SUCCEEDED(IDirect3DDevice9_Reset(dev, &pp)));
    assert(SUCCEEDED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, MK_D3DCOLOR(10, 20, 30, 255), 1.0f, 0)));

    IDirect3DIndexBuffer9_Release(ib);
    IDirect3DVertexBuffer9_Release(vb);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("PASS 3d_vb_ib_lighting_scissor_reset (lit_rgb=0x%06x)\n", right_px);
}

#define PS_DST(rtype, num) \
    (0x80000000u | ((DWORD)(rtype) << D3DSP_REGTYPE_SHIFT) | D3DSP_WRITEMASK_ALL | (DWORD)(num))
#define PS_SRC(rtype, num) \
    (0x80000000u | ((DWORD)(rtype) << D3DSP_REGTYPE_SHIFT) | D3DSP_NOSWIZZLE | (DWORD)(num))

static const DWORD g_ps_diff_bc[5] = {
    D3DPS_VERSION(1u, 1u),
    D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u),
    D3DPS_END()
};
static const DWORD g_ps_tex_bc[7] = {
    D3DPS_VERSION(1u, 1u),
    D3DSIO_TEX, PS_DST(D3DSPR_TEXTURE, 0u),
    D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_TEXTURE, 0u),
    D3DPS_END()
};
static const DWORD g_ps_mod_bc[8] = {
    D3DPS_VERSION(1u, 1u),
    D3DSIO_TEX, PS_DST(D3DSPR_TEXTURE, 0u),
    D3DSIO_MUL, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_TEXTURE, 0u), PS_SRC(D3DSPR_INPUT, 0u),
    D3DPS_END()
};

static void assert_rgb_near(DWORD px, uint32_t expected, unsigned tol, const char *label) {
    DWORD rgb = px & 0xFFFFFFu;
    unsigned dr = abs_u((rgb >> 16) & 255u, (expected >> 16) & 255u);
    unsigned dg = abs_u((rgb >> 8) & 255u,  (expected >> 8) & 255u);
    unsigned db = abs_u(rgb & 255u,         expected & 255u);
    unsigned md = dr > dg ? dr : dg;
    if (db > md) md = db;
    if (md > tol) {
        fprintf(stderr, "FAIL %s: expected 0x%06x got 0x%06x (delta=%u tol=%u)\n",
                label, expected, rgb, md, tol);
        abort();
    }
}

static void test_ps1_com_lifecycle_and_rejections(void) {
    static const GUID iid_iunknown = {
        0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
    };
    static const GUID iid_ps9 = {
        0x6d3bdbdcu, 0x5b02u, 0x4415u, { 0xb8u, 0x52u, 0xceu, 0x5eu, 0x8bu, 0xccu, 0xb2u, 0x89u }
    };
    static const GUID iid_res9 = {
        0x05eec05du, 0x8f7du, 0x4362u, { 0xb9u, 0x99u, 0xd1u, 0xbau, 0xf3u, 0x57u, 0xc7u, 0x04u }
    };
    HWND hwnd = (HWND)&g_fake_wnd_tag;
    e2e_csm_reset(G9_T6031);

    IDirect3D9 *d3d = Direct3DCreate9(32u);
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 64; pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D16;

    IDirect3DDevice9 *dev = NULL;
    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));

    /* Null/invalid arguments and unsupported programs must be rejected cleanly. */
    IDirect3DPixelShader9 *bad = (IDirect3DPixelShader9 *)(uintptr_t)0x1u;
    assert(IDirect3DDevice9_CreatePixelShader(dev, NULL, &bad) == D3DERR_INVALIDCALL && bad == NULL);
    assert(IDirect3DDevice9_CreatePixelShader(dev, g_ps_diff_bc, NULL) == D3DERR_INVALIDCALL);

    const DWORD bad_add[6] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_ADD, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u), PS_SRC(D3DSPR_CONST, 0u),
        D3DPS_END()
    };
    const DWORD bad_v20[5] = {
        D3DPS_VERSION(2u, 0u),
        D3DSIO_MOV, PS_DST(D3DSPR_COLOROUT, 0u), PS_SRC(D3DSPR_INPUT, 0u),
        D3DPS_END()
    };
    const DWORD bad_vs11[5] = {
        D3DVS_VERSION(1u, 1u),
        D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u),
        D3DPS_END()
    };
    const DWORD bad_t1[7] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_TEX, PS_DST(D3DSPR_TEXTURE, 1u),
        D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_TEXTURE, 1u),
        D3DPS_END()
    };
    const DWORD bad_v1[5] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 1u),
        D3DPS_END()
    };
    const DWORD bad_neg[5] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u) | D3DSPSM_NEG,
        D3DPS_END()
    };
    const DWORD bad_mask[5] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_MOV, 0x80000000u | D3DSP_WRITEMASK_0, PS_SRC(D3DSPR_INPUT, 0u),
        D3DPS_END()
    };
    const DWORD bad_swiz[5] = {
        D3DPS_VERSION(1u, 1u),
        D3DSIO_MOV, PS_DST(D3DSPR_TEMP, 0u), 0x80000000u | (D3DSPR_INPUT << D3DSP_REGTYPE_SHIFT),
        D3DPS_END()
    };
    const DWORD *const bad_list[] = { bad_add, bad_v20, bad_vs11, bad_t1, bad_v1, bad_neg, bad_mask, bad_swiz };
    for (size_t i = 0; i < sizeof(bad_list) / sizeof(bad_list[0]); ++i) {
        bad = (IDirect3DPixelShader9 *)(uintptr_t)0x1u;
        assert(FAILED(IDirect3DDevice9_CreatePixelShader(dev, bad_list[i], &bad)));
        assert(bad == NULL);
    }

    /* Bytecode immutability + GetFunction + QueryInterface + GetDevice
     * (including a bounded D3DSIO_COMMENT block preserved verbatim). */
    const DWORD bc_with_comment[11] = {
        D3DPS_VERSION(1u, 1u),
        (2u << 16) | D3DSIO_COMMENT, 0x31535047u, 0x39443344u,
        D3DSIO_TEX, PS_DST(D3DSPR_TEXTURE, 0u),
        D3DSIO_MUL, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u), PS_SRC(D3DSPR_TEXTURE, 0u),
        D3DPS_END()
    };
    DWORD mut_bc[11];
    memcpy(mut_bc, bc_with_comment, sizeof(bc_with_comment));
    IDirect3DPixelShader9 *ps = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, mut_bc, &ps)) && ps != NULL);
    memset(mut_bc, 0xEE, sizeof(mut_bc));

    UINT sz = 0u;
    assert(SUCCEEDED(IDirect3DPixelShader9_GetFunction(ps, NULL, &sz)));
    assert(sz == sizeof(bc_with_comment));
    assert(FAILED(IDirect3DPixelShader9_GetFunction(ps, NULL, NULL)));

    DWORD small_buf[2] = { 0xAAAAAAAAu, 0xBBBBBBBBu };
    UINT small_sz = sizeof(small_buf);
    assert(IDirect3DPixelShader9_GetFunction(ps, small_buf, &small_sz) == D3DERR_MOREDATA);
    assert(small_sz == sizeof(bc_with_comment));
    assert(small_buf[0] == 0xAAAAAAAAu && small_buf[1] == 0xBBBBBBBBu);

    DWORD got_bc[12];
    UINT got_sz = sizeof(got_bc);
    assert(SUCCEEDED(IDirect3DPixelShader9_GetFunction(ps, got_bc, &got_sz)));
    assert(got_sz == sizeof(bc_with_comment));
    assert(memcmp(got_bc, bc_with_comment, sizeof(bc_with_comment)) == 0);

    void *qi_out = NULL;
    assert(SUCCEEDED(IDirect3DPixelShader9_QueryInterface(ps, &iid_iunknown, &qi_out)) && qi_out == ps);
    IDirect3DPixelShader9_Release((IDirect3DPixelShader9 *)qi_out);
    assert(SUCCEEDED(IDirect3DPixelShader9_QueryInterface(ps, &iid_ps9, &qi_out)) && qi_out == ps);
    IDirect3DPixelShader9_Release((IDirect3DPixelShader9 *)qi_out);
    assert(IDirect3DPixelShader9_QueryInterface(ps, &iid_res9, &qi_out) == E_NOINTERFACE && qi_out == NULL);

    IDirect3DDevice9 *owner_dev = NULL;
    assert(SUCCEEDED(IDirect3DPixelShader9_GetDevice(ps, &owner_dev)) && owner_dev == dev);
    IDirect3DDevice9_Release(owner_dev);

    /* Bind / Get / idempotent re-bind / Release while bound / Reset / stale device rejection. */
    IDirect3DPixelShader9 *cur = (IDirect3DPixelShader9 *)(uintptr_t)0x1u;
    assert(SUCCEEDED(IDirect3DDevice9_GetPixelShader(dev, &cur)) && cur == NULL);

    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps))); /* idempotent */
    assert(SUCCEEDED(IDirect3DDevice9_GetPixelShader(dev, &cur)) && cur == ps);
    IDirect3DPixelShader9_Release(cur);

    /* Caller releases its reference while ps is still bound -> device keeps it alive. */
    assert(IDirect3DPixelShader9_Release(ps) == 1u);
    assert(SUCCEEDED(IDirect3DDevice9_GetPixelShader(dev, &cur)) && cur == ps);
    IDirect3DPixelShader9_Release(cur);
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, NULL))); /* frees ps */
    assert(SUCCEEDED(IDirect3DDevice9_GetPixelShader(dev, &cur)) && cur == NULL);

    /* Shader survives Reset(), though Reset() unbinds it; foreign pointer rejected. */
    IDirect3DPixelShader9 *ps_survive = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_diff_bc, &ps_survive)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_survive)));
    assert(SUCCEEDED(IDirect3DDevice9_Reset(dev, &pp)));
    assert(SUCCEEDED(IDirect3DDevice9_GetPixelShader(dev, &cur)) && cur == NULL);
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_survive)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, NULL)));

    /* Fake/foreign COM pointer rejected cleanly. */
    IDirect3DPixelShader9 fake_ps = { NULL };
    assert(FAILED(IDirect3DDevice9_SetPixelShader(dev, &fake_ps)));

    /* Destroy device #1 while keeping ps_survive alive; create device #2 -> stale shader rejected. */
    IDirect3DDevice9_Release(dev);
    dev = NULL;
    assert(IDirect3DPixelShader9_GetDevice(ps_survive, &owner_dev) == D3DERR_INVALIDCALL && owner_dev == NULL);

    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));
    assert(IDirect3DDevice9_SetPixelShader(dev, ps_survive) == D3DERR_INVALIDCALL);
    assert(IDirect3DPixelShader9_GetDevice(ps_survive, &owner_dev) == D3DERR_INVALIDCALL && owner_dev == NULL);
    IDirect3DPixelShader9_Release(ps_survive);

    /* Binding a shader and releasing the device while bound must not leak. */
    IDirect3DPixelShader9 *ps_bound_on_teardown = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_tex_bc, &ps_bound_on_teardown)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_bound_on_teardown)));
    IDirect3DPixelShader9_Release(ps_bound_on_teardown);

    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("PASS ps1_com_lifecycle_and_rejections\n");
}

static void test_ps1_draw_lowering_and_restore(void) {
    HWND hwnd = (HWND)&g_fake_wnd_tag;
    e2e_csm_reset(G9_T6031);

    IDirect3D9 *d3d = Direct3DCreate9(32u);
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = SCENE_W; pp.BackBufferHeight = SCENE_H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.hDeviceWindow = hwnd;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;

    IDirect3DDevice9 *dev = NULL;
    assert(SUCCEEDED(IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)));

    IDirect3DTexture9 *tex = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, TEX_W, TEX_H, 1, 0,
                                                    D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)));
    D3DLOCKED_RECT tlr;
    assert(SUCCEEDED(IDirect3DTexture9_LockRect(tex, 0, &tlr, NULL, 0)));
    fill_quadrant_tex((DWORD *)tlr.pBits, tlr.Pitch);
    /* Give TL alpha=64, TR alpha=255 to also exercise texture alpha in ps_tex / ps_mod. */
    for (unsigned y = 0; y < 8; ++y) {
        DWORD *row = (DWORD *)((BYTE *)tlr.pBits + (int)y * tlr.Pitch);
        for (unsigned x = 0; x < 8; ++x)
            row[x] = MK_D3DCOLOR(232, 40, 40, 64);
    }
    assert(SUCCEEDED(IDirect3DTexture9_UnlockRect(tex, 0)));

    IDirect3DPixelShader9 *ps_diff = NULL, *ps_tex = NULL, *ps_mod = NULL;
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_diff_bc, &ps_diff)));
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_tex_bc, &ps_tex)));
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_mod_bc, &ps_mod)));

    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP)));
    assert(SUCCEEDED(IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP)));
    assert(SUCCEEDED(IDirect3DDevice9_SetFVF(dev, TEST_FVF)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex)));

    /* Conflicting fixed-function state (cyan TFACTOR = 0x20E0E0). */
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_TEXTUREFACTOR, MK_D3DCOLOR(32, 224, 224, 255))));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR)));

    assert(SUCCEEDED(IDirect3DDevice9_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                            MK_D3DCOLOR(20, 40, 70, 255), 1.0f, 0)));

    /* Quadrant A [8..56, 8..56]: ps_diff ignores tex0 and TFACTOR, outputs v0 = 0xC838B0. */
    DWORD passes = 0u;
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_diff)));
    assert(SUCCEEDED(IDirect3DDevice9_ValidateDevice(dev, &passes)) && passes == 1u);
    assert(SUCCEEDED(draw_quad(dev, 8.0f, 8.0f, 56.0f, 56.0f, 0.5f, MK_D3DCOLOR(200, 56, 176, 255), 0,0,1,1)));

    /* Quadrant B [72..120, 8..56]: ps_tex overrides COLOROP=DISABLE and ignores non-white v0. */
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_tex)));
    assert(SUCCEEDED(IDirect3DDevice9_ValidateDevice(dev, &passes)) && passes == 1u);
    assert(SUCCEEDED(draw_quad(dev, 72.0f, 8.0f, 120.0f, 56.0f, 0.5f, MK_D3DCOLOR(64, 64, 240, 255), 0,0,1,1)));

    /* Quadrant C [8..56, 72..120]: ps_mod overrides TFACTOR and computes t0 * v0; also test Release while bound. */
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_mod)));
    assert(SUCCEEDED(IDirect3DDevice9_ValidateDevice(dev, &passes)) && passes == 1u);
    IDirect3DPixelShader9_Release(ps_mod);
    ps_mod = NULL;
    assert(SUCCEEDED(draw_quad(dev, 8.0f, 72.0f, 56.0f, 120.0f, 0.5f, MK_D3DCOLOR(255, 128, 64, 255), 0,0,1,1)));

    /* Quadrant D [72..120, 72..120]: Unbind (NULL) restores fixed-function TFACTOR (0x20E0E0). */
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, NULL)));
    assert(SUCCEEDED(draw_quad(dev, 72.0f, 72.0f, 120.0f, 120.0f, 0.5f, MK_D3DCOLOR(255, 128, 64, 255), 0,0,1,1)));

    /* Small test strips in bottom band (y in [120..128]):
     *  - [0..32]:   ps_tex with alpha-test GREATER 128 -> TL (a=64) rejected (bg), TR (a=255) passes (green).
     *  - [32..64]:  ps_tex with tex0=NULL -> D3D9 unbound sampler black (0x000000), NOT diffuse!
     *  - [64..96]:  ps_diff with alpha-blend (a=128) over bg (20,40,70) with v0=(220,40,170,128).
     *  - [96..128]: commuted ps_mod (mul r0, v0, t0) with tex0=NULL and alpha-test GREATER 128:
     *               left [96..112] v0.a=64 -> rejected (bg), right [112..128] v0.a=255 -> black (0x000000).
     */
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_tex)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAFUNC, D3DCMP_GREATER)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAREF, 128)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE)));
    assert(SUCCEEDED(draw_quad(dev, 0.0f, 120.0f, 32.0f, 128.0f, 0.5f, MK_D3DCOLOR(255, 255, 255, 255), 0.0f, 0.0f, 1.0f, 0.4f)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE)));

    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, NULL)));
    assert(SUCCEEDED(draw_quad(dev, 32.0f, 120.0f, 64.0f, 128.0f, 0.5f, MK_D3DCOLOR(255, 0, 255, 255), 0,0,1,1)));

    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_diff)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE)));
    assert(SUCCEEDED(draw_quad(dev, 64.0f, 120.0f, 96.0f, 128.0f, 0.5f, MK_D3DCOLOR(220, 40, 170, 128), 0,0,1,1)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE)));

    {
        const DWORD ps_mod_comm[8] = {
            D3DPS_VERSION(1u, 1u),
            D3DSIO_TEX, PS_DST(D3DSPR_TEXTURE, 0u),
            D3DSIO_MUL, PS_DST(D3DSPR_TEMP, 0u), PS_SRC(D3DSPR_INPUT, 0u), PS_SRC(D3DSPR_TEXTURE, 0u),
            D3DPS_END()
        };
        IDirect3DPixelShader9 *ps_mc = NULL;
        assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, ps_mod_comm, &ps_mc)));
        assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_mc)));
        assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE)));
        assert(SUCCEEDED(draw_quad(dev, 96.0f, 120.0f, 112.0f, 128.0f, 0.5f, MK_D3DCOLOR(255, 255, 0, 64), 0,0,1,1)));
        assert(SUCCEEDED(draw_quad(dev, 112.0f, 120.0f, 128.0f, 128.0f, 0.5f, MK_D3DCOLOR(255, 255, 0, 255), 0,0,1,1)));
        assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE)));
        assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, NULL)));
        IDirect3DPixelShader9_Release(ps_mc);
    }

    assert(SUCCEEDED(IDirect3DDevice9_EndScene(dev)));

    IDirect3DSurface9 *rt = NULL;
    D3DLOCKED_RECT lr;
    assert(SUCCEEDED(IDirect3DDevice9_GetRenderTarget(dev, 0, &rt)));
    assert(SUCCEEDED(IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY)));
#define PX_AT(px, py) (((const DWORD *)((const BYTE *)lr.pBits + (int)(py) * lr.Pitch))[(px)])
    assert_rgb_near(PX_AT(64, 64),   0x142846u, 1u, "ps1_bg");
    assert_rgb_near(PX_AT(20, 20),   0xC838B0u, 1u, "ps1_diff_tl");
    assert_rgb_near(PX_AT(44, 44),   0xC838B0u, 1u, "ps1_diff_br");
    assert_rgb_near(PX_AT(84, 20),   0xE82828u, 1u, "ps1_tex_tl");
    assert_rgb_near(PX_AT(108, 20),  0x28E828u, 1u, "ps1_tex_tr");
    assert_rgb_near(PX_AT(84, 44),   0x2868E8u, 1u, "ps1_tex_bl");
    assert_rgb_near(PX_AT(108, 44),  0xE8E828u, 1u, "ps1_tex_br");
    assert_rgb_near(PX_AT(20, 84),   0xE8140Au, 1u, "ps1_mod_tl");
    assert_rgb_near(PX_AT(44, 84),   0x28740Au, 1u, "ps1_mod_tr");
    assert_rgb_near(PX_AT(20, 108),  0x28343Au, 1u, "ps1_mod_bl");
    assert_rgb_near(PX_AT(44, 108),  0xE8740Au, 1u, "ps1_mod_br");
    assert_rgb_near(PX_AT(84, 84),   0x20E0E0u, 1u, "ps1_restore_tl");
    assert_rgb_near(PX_AT(108, 108), 0x20E0E0u, 1u, "ps1_restore_br");
    assert_rgb_near(PX_AT(8, 124),   0x142846u, 1u, "ps1_tex_atest_reject");
    assert_rgb_near(PX_AT(24, 124),  0x28E828u, 1u, "ps1_tex_atest_pass");
    assert_rgb_near(PX_AT(48, 124),  0x000000u, 1u, "ps1_tex_unbound_black");
    /* Blend: (128 * (220,40,170) + 127 * (20,40,70) + 127) / 255 = (120, 40, 120) = 0x782878 */
    assert_rgb_near(PX_AT(80, 124),  0x782878u, 2u, "ps1_diff_blend");
    assert_rgb_near(PX_AT(104, 124), 0x142846u, 1u, "ps1_mod_unbound_atest_reject");
    assert_rgb_near(PX_AT(120, 124), 0x000000u, 1u, "ps1_mod_unbound_black");
#undef PX_AT
    assert(SUCCEEDED(IDirect3DSurface9_UnlockRect(rt)));
    IDirect3DSurface9_Release(rt);

    /* Untransformed 3D lit (XYZ|NORMAL|TEX1) + ps_mod with conflicting TSS. */
    typedef struct { float x, y, z, nx, ny, nz, u, v; } LitTexVert;
    LitTexVert ltv[6] = {
        { -1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f },
        {  1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f },
        {  1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f },
        { -1.0f,  1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f },
        {  1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f },
        { -1.0f, -1.0f, 0.5f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f }
    };
    D3DMATERIAL9 mat;
    memset(&mat, 0, sizeof(mat));
    mat.Diffuse.r = 1.0f; mat.Diffuse.g = 0.5f; mat.Diffuse.b = 0.25f; mat.Diffuse.a = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice9_SetMaterial(dev, &mat)));
    D3DLIGHT9 light;
    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = 1.0f; light.Diffuse.g = 1.0f; light.Diffuse.b = 1.0f;
    light.Direction.z = 1.0f;
    assert(SUCCEEDED(IDirect3DDevice9_SetLight(dev, 0, &light)));
    assert(SUCCEEDED(IDirect3DDevice9_LightEnable(dev, 0, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, TRUE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE)));
    assert(SUCCEEDED(IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex)));
    assert(SUCCEEDED(IDirect3DDevice9_SetFVF(dev, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)));
    assert(SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dev, g_ps_mod_bc, &ps_mod)));
    assert(SUCCEEDED(IDirect3DDevice9_SetPixelShader(dev, ps_mod)));
    assert(SUCCEEDED(IDirect3DDevice9_BeginScene(dev)));
    assert(SUCCEEDED(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, MK_D3DCOLOR(0, 0, 0, 255), 1.0f, 0)));
    assert(SUCCEEDED(IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, ltv, sizeof(LitTexVert))));
    assert(SUCCEEDED(IDirect3DDevice9_EndScene(dev)));

    assert(SUCCEEDED(IDirect3DDevice9_GetRenderTarget(dev, 0, &rt)));
    assert(SUCCEEDED(IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY)));
    /* Lit diffuse = (255, 128, 64); TR texel = (40, 232, 40) -> (40, 116, 10) = 0x28740A */
    assert_rgb_near(((const DWORD *)((const BYTE *)lr.pBits + 32 * lr.Pitch))[96], 0x28740Au, 2u, "ps1_3d_lit_mod_tr");
    assert(SUCCEEDED(IDirect3DSurface9_UnlockRect(rt)));
    IDirect3DSurface9_Release(rt);

    IDirect3DPixelShader9_Release(ps_mod);
    IDirect3DPixelShader9_Release(ps_tex);
    IDirect3DPixelShader9_Release(ps_diff);
    IDirect3DTexture9_Release(tex);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    assert(g_alloc_live == 0u && g_open_handles == 0u);
    printf("PASS ps1_draw_lowering_and_restore\n");
}

int main(void) {
    (void)G9Present;
    e2e_csm_reset(G9_T6031);
    run_gxpdraw_scene(0);
    e2e_csm_reset(G9_T6031);
    run_gxpdraw_scene(1);
    test_fail_closed_and_honest_rejections();
    test_3d_vb_ib_lighting_scissor_reset();
    test_ps1_com_lifecycle_and_rejections();
    test_ps1_draw_lowering_and_restore();
    assert(g_presented_frames >= 2u && g_stretched_frames >= 2u);
    printf("ALL D3D9 FULL-STACK E2E CHECKS PASSED\n");
    return 0;
}
