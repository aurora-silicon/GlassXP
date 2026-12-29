/* GlassXP Full-Stack Host E2E Harness (ASan + UBSan).
 *
 * Wires the local DirectDraw 7 frontend plus the NT overlay directly
 * over our REAL NT5 user transport (gxp_gpu_client.c) -> faithful METHOD_BUFFERED
 * GXP_IOCTL_GPU bridge -> REAL NT5 kernel backend (gpu_kernel.c) -> REAL
 * local graphics core G9R1 rasterizer (core/render.h + core/raster.h).
 */
#define G9DD_HOST_E2E 1

#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * 1. Local graphics core G9R1 firmware backend (core/render.h + core/raster.h)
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

static uint64_t stack_ticks_ns(void *ctx) {
    (void)ctx;
    g_ticks_ns += 5000000ULL;
    return g_ticks_ns;
}
static uint64_t GetNowNs(CSM_MACHINE *m) { return m->Host.GetTicksNs(m->Host.Ctx); }
static void stack_present_fb(void *ctx, const unsigned *fb, unsigned w, unsigned h, unsigned pitch) {
    (void)ctx; (void)fb; (void)w; (void)h; (void)pitch;
    g_present_fb_calls++;
}
static unsigned stack_adapter_id(void) { return g_adapter_id; }

#define G9_ADAPTER_ID() stack_adapter_id()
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

static void stack_csm_reset(unsigned adapter) {
    memset(&g_csm, 0, sizeof(g_csm));
    g_csm.NumVcpus = 1u;
    g_csm.Host.PresentFb = stack_present_fb;
    g_csm.Host.GetTicksNs = stack_ticks_ns;
    g_adapter_id = adapter;
    g_present_fb_calls = 0u;
}

/* =========================================================================
 * 2. Real NT5 gpu_kernel.c backed by G9Get/G9Put
 * ========================================================================= */
#include "ddraw_abi.h"

typedef int32_t   NTSTATUS;
typedef uint8_t   UCHAR, *PUCHAR;
typedef uint32_t *PULONG;
typedef void      VOID, *PVOID;
typedef uintptr_t ULONG_PTR;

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
 * 3. Win32 + Bridge IOCTL simulator for BOTH gxp_gpu_client.c and ddraw.c
 * ========================================================================= */
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ         0x80000000u
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define FILE_SHARE_WRITE     0x00000002u
#define OPEN_EXISTING        3u
#define OBJ_DC               3u
#define OBJ_MEMDC            10u
#define TECHNOLOGY           2u
#define DT_RASDISPLAY        1u
#define DIB_RGB_COLORS       0u
#define ERROR                0
#define NULLREGION           1
#define SIMPLEREGION         2
#define COMPLEXREGION        3

typedef size_t SIZE_T;
typedef const char *LPCSTR;
typedef struct { int dummy; } CRITICAL_SECTION;
static void EnterCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static void LeaveCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }

static size_t g_alloc_live = 0u;
static unsigned g_open_handles = 0u;
static HANDLE g_owner_handle = INVALID_HANDLE_VALUE;
static unsigned g_handle_id = 10u;
static unsigned g_ioctl_count = 0u;

LPVOID GlobalAlloc(UINT flags, DWORD bytes) {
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

DWORD GetCurrentThreadId(void) { return 7u; }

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
                            LPVOID out_buf, DWORD out_len, DWORD *bytes_ret,
                            void *ovl) {
    size_t sz;
    unsigned char *sys;
    ULONG w = 0u;
    NTSTATUS st;
    (void)ovl;
    assert(code == (DWORD)GXP_IOCTL_GPU);
    if (bytes_ret) *bytes_ret = 0u;
    g_ioctl_count++;
    /* Match drivers/bridge/bridge.c exact single-owner semantics: any GXP_IOCTL_GPU
     * claims b->gpu until owner handle cleanup (CloseHandle -> GxpGpuClose). */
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

/* Minimal Win32 window/DC simulator required by core/ddraw/ddraw.c */
typedef struct {
    int exists, visible, iconic;
    LONG style, exstyle;
    RECT client, win;
    WNDPROC proc;
    int clip_type;
    RECT clip_box;
    int dib_lines_override;
} SimWnd;

static SimWnd g_wnd = {
    1, 1, 0, 0x10cf0000, 0, {0,0,320,240}, {32,32,352,272}, NULL,
    SIMPLEREGION, {0,0,320,240}, -1
};
static unsigned g_presented_frames = 0u;

static DWORD GetObjectType(HDC hdc) {
    if (hdc == (HDC)&g_wnd) return OBJ_DC;
    return hdc ? OBJ_MEMDC : 0u;
}
static int GetClipBox(HDC hdc, RECT *rc) {
    if (!rc) return ERROR;
    if (hdc == (HDC)&g_wnd) {
        *rc = g_wnd.clip_box;
        return g_wnd.clip_type;
    }
    rc->left = 0; rc->top = 0; rc->right = 1280; rc->bottom = 800;
    return SIMPLEREGION;
}
static BOOL RectVisible(HDC hdc, const RECT *rc) {
    if (!rc) return FALSE;
    if (hdc == (HDC)&g_wnd) {
        if (g_wnd.clip_type == ERROR || g_wnd.clip_type == NULLREGION)
            return FALSE;
        return (rc->left < g_wnd.clip_box.right && rc->right > g_wnd.clip_box.left &&
                rc->top < g_wnd.clip_box.bottom && rc->bottom > g_wnd.clip_box.top) ? TRUE : FALSE;
    }
    return TRUE;
}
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
    (void)x; (void)y; (void)w; (void)sx; (void)sy; (void)start;
    (void)lines; (void)bits; (void)bmi; (void)usage;
    g_presented_frames++;
    if (hdc == (HDC)&g_wnd && g_wnd.dib_lines_override >= 0)
        return g_wnd.dib_lines_override;
    return (int)h;
}

BOOL IsWindow(HWND h) { return (h == (HWND)&g_wnd && g_wnd.exists) ? TRUE : FALSE; }
BOOL IsWindowVisible(HWND h) { return (h == (HWND)&g_wnd && g_wnd.visible) ? TRUE : FALSE; }
BOOL IsIconic(HWND h) { return (h == (HWND)&g_wnd && g_wnd.iconic) ? TRUE : FALSE; }
HWND GetForegroundWindow(void) { return (HWND)&g_wnd; }
HWND GetWindow(HWND h, UINT cmd) { (void)h; (void)cmd; return NULL; }
DWORD GetWindowThreadProcessId(HWND h, LPDWORD pid) { (void)h; if (pid) *pid = 1u; return 7u; }
DWORD GetCurrentProcessId(void) { return 1u; }
BOOL GetClientRect(HWND h, LPRECT r) { if (h != (HWND)&g_wnd || !r) return FALSE; *r = g_wnd.client; return TRUE; }
BOOL GetWindowRect(HWND h, LPRECT r) { if (h != (HWND)&g_wnd || !r) return FALSE; *r = g_wnd.win; return TRUE; }
BOOL ClientToScreen(HWND h, POINT *pt) {
    if (h != (HWND)&g_wnd || !pt) return FALSE;
    pt->x += g_wnd.win.left; pt->y += g_wnd.win.top; return TRUE;
}
HDC GetDC(HWND h) { return (h == (HWND)&g_wnd) ? (HDC)&g_wnd : NULL; }
int ReleaseDC(HWND h, HDC dc) { (void)h; (void)dc; return 1; }
HDC CreateCompatibleDC(HDC dc) { (void)dc; return (HDC)0x1234; }
BOOL DeleteDC(HDC dc) { (void)dc; return TRUE; }
HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *bmi, UINT u, void **bits, HANDLE h, DWORD o) {
    DWORD sz;
    (void)dc; (void)u; (void)h; (void)o;
    sz = (DWORD)bmi->bmiHeader.biWidth * (DWORD)(bmi->bmiHeader.biHeight < 0 ? -bmi->bmiHeader.biHeight : bmi->bmiHeader.biHeight) * 4u;
    *bits = calloc(1u, sz ? sz : 4u);
    return (HBITMAP)*bits;
}
HGDIOBJ SelectObject(HDC dc, HGDIOBJ obj) { (void)dc; return obj; }
BOOL DeleteObject(HGDIOBJ obj) { free(obj); return TRUE; }
BOOL GdiFlush(void) { return TRUE; }
int GetSystemMetrics(int idx) { return (idx == SM_CXSCREEN) ? 640 : 480; }
LONG GetWindowLongA(HWND h, int idx) { (void)h; return (idx == GWL_STYLE) ? g_wnd.style : g_wnd.exstyle; }
LONG SetWindowLongA(HWND h, int idx, LONG v) {
    LONG old = GetWindowLongA(h, idx);
    if (idx == GWL_STYLE) g_wnd.style = v; else g_wnd.exstyle = v;
    return old;
}
LRESULT CallWindowProcA(WNDPROC p, HWND h, UINT m, WPARAM w, LPARAM l) {
    (void)p; (void)h; (void)m; (void)w; (void)l; return 0;
}
BOOL SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT fl) {
    (void)h; (void)after; (void)fl;
    g_wnd.win.left = x; g_wnd.win.top = y;
    g_wnd.win.right = x + cx; g_wnd.win.bottom = y + cy;
    g_wnd.client.right = cx; g_wnd.client.bottom = cy;
    return TRUE;
}
BOOL ShowWindow(HWND h, int cmd) { (void)h; g_wnd.visible = (cmd != SW_HIDE); return TRUE; }
HWND CreateWindowExA(DWORD ex, const char *c, const char *t, DWORD s, int x, int y,
                     int w, int h, HWND p, HANDLE m, HINSTANCE i, LPVOID lp) {
    (void)ex; (void)c; (void)t; (void)s; (void)x; (void)y; (void)w; (void)h;
    (void)p; (void)m; (void)i; (void)lp;
    return (HWND)&g_wnd;
}
BOOL DestroyWindow(HWND h) { (void)h; return TRUE; }
LONG ChangeDisplaySettingsA(DEVMODEA *dm, DWORD fl) { (void)dm; (void)fl; return DISP_CHANGE_FAILED; }
HMODULE LoadLibraryA(const char *name) { (void)name; return NULL; }
void *GetProcAddress(HMODULE m, const char *n) { (void)m; (void)n; return NULL; }
BOOL FreeLibrary(HMODULE m) { (void)m; return TRUE; }
void Sleep(DWORD ms) { (void)ms; }
BOOL DisableThreadLibraryCalls(HMODULE m) { (void)m; return TRUE; }
DWORD GetTickCount(void) { return (DWORD)(g_ticks_ns / 1000000ULL); }
BOOL InvalidateRect(HWND h, const RECT *r, BOOL erase) { (void)h; (void)r; (void)erase; return TRUE; }
BOOL SetForegroundWindow(HWND h) { (void)h; return TRUE; }
WNDPROC g9host_get_wndproc(HWND h) { (void)h; return g_wnd.proc; }
WNDPROC g9host_set_wndproc(HWND h, WNDPROC p) { WNDPROC old = g_wnd.proc; (void)h; g_wnd.proc = p; return old; }

#define GXP_GPU_CLIENT_HOST_TEST 1
#include "gxp_gpu_client.c"

/* Use the same pinned converter plus NT overlay as the shipped DLL. */
#include "ddraw.c"

static void run_ddraw_stack_e2e(void) {
    IDirectDraw7 *dd = NULL;
    IDirectDrawSurface7 *primary = NULL;
    IDirectDrawSurface7 *offscreen = NULL;
    IDirectDrawClipper *clipper = NULL;
    DDDEVICEIDENTIFIER2 ddi;
    DDSURFACEDESC2 ddsd;
    DDBLTFX fx;
    RECT dst, src, pr;
    DWORD px0, px1, px2;

    /* 1. Fail-closed check: under G9_COMPARATOR (non-HW), primary CreateSurface MUST fail! */
    stack_csm_reset(G9_COMPARATOR);
    GxpGpuClose();
    assert(SUCCEEDED(DirectDrawCreateEx(NULL, (LPVOID *)&dd, &g_iid_idirectdraw7, NULL)));
    assert(SUCCEEDED(dd->lpVtbl->GetDeviceIdentifier(dd, &ddi, 0u)));
    assert(strcmp(ddi.szDescription, "Apple M3 Max") != 0);
    assert(SUCCEEDED(dd->lpVtbl->SetCooperativeLevel(dd, (HWND)&g_wnd, DDSCL_NORMAL)));
    memset(&ddsd, 0, sizeof(ddsd));
    ddsd.dwSize = sizeof(ddsd);
    ddsd.dwFlags = DDSD_CAPS;
    ddsd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    assert(FAILED(dd->lpVtbl->CreateSurface(dd, &ddsd, &primary, NULL)));
    assert(primary == NULL);
    dd->lpVtbl->Release(dd);
    dd = NULL;
    assert(g_alloc_live == 0u && g_open_handles == 0u);

    /* 2. Full T6031 DirectDraw 7 pipeline: colorfill + >256px tiled Blt + Lock readback */
    stack_csm_reset(G9_T6031);
    GxpGpuClose();
    g_wnd.client.right = 320; g_wnd.client.bottom = 240;
    g_wnd.win.left = 32; g_wnd.win.top = 32; g_wnd.win.right = 352; g_wnd.win.bottom = 272;

    assert(SUCCEEDED(DirectDrawCreateEx(NULL, (LPVOID *)&dd, &g_iid_idirectdraw7, NULL)));
    assert(SUCCEEDED(dd->lpVtbl->GetDeviceIdentifier(dd, &ddi, 0u)));
    assert(strcmp(ddi.szDescription, "Apple M3 Max") == 0);
    assert(SUCCEEDED(dd->lpVtbl->SetCooperativeLevel(dd, (HWND)&g_wnd, DDSCL_NORMAL)));

    memset(&ddsd, 0, sizeof(ddsd));
    ddsd.dwSize = sizeof(ddsd);
    ddsd.dwFlags = DDSD_CAPS;
    ddsd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    assert(SUCCEEDED(dd->lpVtbl->CreateSurface(dd, &ddsd, &primary, NULL)));

    assert(SUCCEEDED(dd->lpVtbl->CreateClipper(dd, 0u, &clipper, NULL)));
    assert(SUCCEEDED(clipper->lpVtbl->SetHWnd(clipper, 0u, (HWND)&g_wnd)));
    assert(SUCCEEDED(primary->lpVtbl->SetClipper(primary, clipper)));

    memset(&ddsd, 0, sizeof(ddsd));
    ddsd.dwSize = sizeof(ddsd);
    ddsd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    ddsd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ddsd.dwWidth = 300u; ddsd.dwHeight = 32u;
    assert(SUCCEEDED(dd->lpVtbl->CreateSurface(dd, &ddsd, &offscreen, NULL)));

    memset(&ddsd, 0, sizeof(ddsd));
    ddsd.dwSize = sizeof(ddsd);
    assert(SUCCEEDED(offscreen->lpVtbl->Lock(offscreen, NULL, &ddsd, DDLOCK_WRITEONLY | DDLOCK_WAIT, NULL)));
    for (DWORD y = 0u; y < 32u; ++y) {
        DWORD *row = (DWORD *)((BYTE *)ddsd.lpSurface + y * (DWORD)ddsd.lPitch);
        for (DWORD x = 0u; x < 300u; ++x)
            row[x] = (x < 256u) ? 0x002288ccu : 0x00ee6611u;
    }
    assert(SUCCEEDED(offscreen->lpVtbl->Unlock(offscreen, NULL)));

    memset(&fx, 0, sizeof(fx));
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x00102030u;
    dst.left = 32; dst.top = 32; dst.right = 352; dst.bottom = 272;
    assert(SUCCEEDED(primary->lpVtbl->Blt(primary, &dst, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx)));

    src.left = 0; src.top = 0; src.right = 300; src.bottom = 32;
    dst.left = 42; dst.top = 42; dst.right = 342; dst.bottom = 74;
    assert(SUCCEEDED(primary->lpVtbl->Blt(primary, &dst, offscreen, &src, DDBLT_WAIT, NULL)));

    pr.left = 2; pr.top = 2; pr.right = 3; pr.bottom = 3;
    memset(&ddsd, 0, sizeof(ddsd)); ddsd.dwSize = sizeof(ddsd);
    assert(SUCCEEDED(primary->lpVtbl->Lock(primary, &pr, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)));
    px0 = *(const DWORD *)ddsd.lpSurface;
    primary->lpVtbl->Unlock(primary, &pr);

    pr.left = 20; pr.top = 20; pr.right = 21; pr.bottom = 21;
    memset(&ddsd, 0, sizeof(ddsd)); ddsd.dwSize = sizeof(ddsd);
    assert(SUCCEEDED(primary->lpVtbl->Lock(primary, &pr, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)));
    px1 = *(const DWORD *)ddsd.lpSurface;
    primary->lpVtbl->Unlock(primary, &pr);

    pr.left = 280; pr.top = 20; pr.right = 281; pr.bottom = 21;
    memset(&ddsd, 0, sizeof(ddsd)); ddsd.dwSize = sizeof(ddsd);
    assert(SUCCEEDED(primary->lpVtbl->Lock(primary, &pr, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)));
    px2 = *(const DWORD *)ddsd.lpSurface;
    primary->lpVtbl->Unlock(primary, &pr);

    assert((px0 & 0x00ffffffu) == 0x00102030u);
    assert((px1 & 0x00ffffffu) == 0x002288ccu);
    assert((px2 & 0x00ffffffu) == 0x00ee6611u);
    assert(g_presented_frames >= 2u);

    /* Stretch across the clipped left edge. Re-scaling AFTER clipping would
     * shift the sprite boundary. Keyed pixels must retain the earlier fill,
     * even when the X byte differs on a primary readback. */
    {
        DDCOLORKEY key = { 0x002288ccu, 0x002288ccu }, got;
        RECT sprite = {252, 0, 260, 4}, clipped = {28, 92, 44, 100};
        RECT row = {0, 60, 13, 61};
        const DWORD *pixels;
        assert(SUCCEEDED(offscreen->lpVtbl->SetColorKey(offscreen, DDCKEY_SRCBLT, &key)));
        assert(SUCCEEDED(offscreen->lpVtbl->GetColorKey(offscreen, DDCKEY_SRCBLT, &got)));
        assert(got.dwColorSpaceLowValue == key.dwColorSpaceLowValue);
        assert(SUCCEEDED(primary->lpVtbl->Blt(primary, &clipped, offscreen, &sprite,
                                               DDBLT_WAIT | DDBLT_KEYSRC, NULL)));
        memset(&ddsd, 0, sizeof(ddsd));
        ddsd.dwSize = sizeof(ddsd);
        assert(SUCCEEDED(primary->lpVtbl->Lock(primary, &row, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)));
        pixels = ddsd.lpSurface;
        for (unsigned x = 0; x < 13; ++x)
            assert((pixels[x] & 0xffffffu) == (x >= 4 && x < 12 ? 0xee6611u : 0x102030u));
        assert(SUCCEEDED(primary->lpVtbl->Unlock(primary, &row)));
        assert(SUCCEEDED(offscreen->lpVtbl->SetColorKey(offscreen, DDCKEY_SRCBLT, NULL)));
        assert(offscreen->lpVtbl->GetColorKey(offscreen, DDCKEY_SRCBLT, &got) == DDERR_NOCOLORKEY);
        assert(primary->lpVtbl->Blt(primary, &clipped, offscreen, &sprite,
                                    DDBLT_KEYSRC, NULL) == DDERR_NOCOLORKEY);
    }

    /* Active-session GetDeviceIdentifier & timing must reuse owner handle cleanly */
    assert(SUCCEEDED(dd->lpVtbl->GetDeviceIdentifier(dd, &ddi, 0u)));
    assert(strcmp(ddi.szDescription, "Apple M3 Max") == 0);
    assert(g_open_handles == 1u);

    /* Partially clipped & occluded OBJ_DC windowed Blt must succeed cleanly */
    g_wnd.clip_type = SIMPLEREGION;
    g_wnd.clip_box.left = 0; g_wnd.clip_box.top = 0;
    g_wnd.clip_box.right = 320; g_wnd.clip_box.bottom = 120;
    g_wnd.dib_lines_override = 120;
    fx.dwFillColor = 0x00204060u;
    dst.left = 32; dst.top = 32; dst.right = 352; dst.bottom = 272;
    assert(SUCCEEDED(primary->lpVtbl->Blt(primary, &dst, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx)));

    g_wnd.clip_type = NULLREGION;
    g_wnd.dib_lines_override = 0;
    src.left = 0; src.top = 0; src.right = 300; src.bottom = 32;
    dst.left = 42; dst.top = 42; dst.right = 342; dst.bottom = 74;
    assert(SUCCEEDED(primary->lpVtbl->Blt(primary, &dst, offscreen, &src, DDBLT_WAIT, NULL)));

    /* Full 320x240 primary Lock readback after occluded Blt (PRESENT_INVALID):
     * bulk g9_read() promotion completes 76,800 pixels in <= 12 IOCTLs! */
    {
        unsigned before_ioctls = g_ioctl_count;
        memset(&ddsd, 0, sizeof(ddsd));
        ddsd.dwSize = sizeof(ddsd);
        assert(SUCCEEDED(primary->lpVtbl->Lock(primary, NULL, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)));
        assert(g_ioctl_count - before_ioctls <= 12u);
        px0 = ((const DWORD *)((const BYTE *)ddsd.lpSurface + 2u * (DWORD)ddsd.lPitch))[2];
        px1 = ((const DWORD *)((const BYTE *)ddsd.lpSurface + 20u * (DWORD)ddsd.lPitch))[20];
        px2 = ((const DWORD *)((const BYTE *)ddsd.lpSurface + 20u * (DWORD)ddsd.lPitch))[280];
        primary->lpVtbl->Unlock(primary, NULL);
        assert((px0 & 0x00ffffffu) == 0x00204060u);
        assert((px1 & 0x00ffffffu) == 0x002288ccu);
        assert((px2 & 0x00ffffffu) == 0x00ee6611u);
    }

    g_wnd.clip_type = SIMPLEREGION;
    g_wnd.clip_box.left = 0; g_wnd.clip_box.top = 0;
    g_wnd.clip_box.right = 320; g_wnd.clip_box.bottom = 240;
    g_wnd.dib_lines_override = -1;

    primary->lpVtbl->Release(primary);
    clipper->lpVtbl->Release(clipper);
    /* With the primary released, keyed video-memory sprites must reach
     * the transport, round-trip the image and relinquish the single context.
     * A plain RAM copy must not pass even if the resulting pixels match. */
    {
        IDirectDrawSurface7 *video = NULL;
        DDCOLORKEY key = {0x002288ccu, 0x002288ccu};
        RECT strip = {252, 0, 260, 4};
        unsigned before;
        memset(&ddsd, 0, sizeof(ddsd));
        ddsd.dwSize = sizeof(ddsd);
        ddsd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        ddsd.dwWidth = 32;
        ddsd.dwHeight = 16;
        ddsd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
        assert(SUCCEEDED(dd->lpVtbl->CreateSurface(dd, &ddsd, &video, NULL)));
        fx.dwFillColor = 0x00112233u;
        assert(SUCCEEDED(video->lpVtbl->Blt(video, NULL, NULL, NULL, DDBLT_COLORFILL, &fx)));
        assert(SUCCEEDED(offscreen->lpVtbl->SetColorKey(offscreen, DDCKEY_SRCBLT, &key)));
        before = g_ioctl_count;
        assert(SUCCEEDED(video->lpVtbl->Blt(video, NULL, offscreen, &strip, DDBLT_KEYSRC, NULL)));
        assert(g_ioctl_count > before && !g_open_handles && !g_csm.G9.width);
        assert(SUCCEEDED(video->lpVtbl->Lock(video, NULL, &ddsd, DDLOCK_READONLY, NULL)));
        for (unsigned y = 0; y < 16; ++y) {
            const DWORD *row = (const DWORD *)((const BYTE *)ddsd.lpSurface + y * (DWORD)ddsd.lPitch);
            for (unsigned x = 0; x < 32; ++x)
                assert((row[x] & 0xffffffu) == (x < 16 ? 0x112233u : 0xee6611u));
        }
        assert(SUCCEEDED(video->lpVtbl->Unlock(video, NULL)));
        video->lpVtbl->Release(video);
    }
    offscreen->lpVtbl->Release(offscreen);
    dd->lpVtbl->Release(dd);
    assert(g_alloc_live == 0u && g_open_handles == 0u && g_csm.G9.width == 0u);

    /* 3. Exclusive fullscreen flip chain (G9_SHOW -> G9Present) */
    stack_csm_reset(G9_T6031);
    GxpGpuClose();
    {
        IDirectDrawSurface7 *fs_prim = NULL, *back = NULL;
        DDSCAPS2 caps2;
        assert(SUCCEEDED(DirectDrawCreateEx(NULL, (LPVOID *)&dd, &g_iid_idirectdraw7, NULL)));
        assert(SUCCEEDED(dd->lpVtbl->SetCooperativeLevel(dd, (HWND)&g_wnd,
                                                         DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)));
        assert(SUCCEEDED(dd->lpVtbl->SetDisplayMode(dd, 320u, 240u, 32u, 60u, 0u)));
        memset(&ddsd, 0, sizeof(ddsd));
        ddsd.dwSize = sizeof(ddsd);
        ddsd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        ddsd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
        ddsd.dwBackBufferCount = 1u;
        assert(SUCCEEDED(dd->lpVtbl->CreateSurface(dd, &ddsd, &fs_prim, NULL)));
        memset(&caps2, 0, sizeof(caps2));
        caps2.dwCaps = DDSCAPS_BACKBUFFER;
        assert(SUCCEEDED(fs_prim->lpVtbl->GetAttachedSurface(fs_prim, &caps2, &back)));
        memset(&fx, 0, sizeof(fx));
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x0044aa88u;
        assert(SUCCEEDED(back->lpVtbl->Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx)));
        assert(SUCCEEDED(fs_prim->lpVtbl->Flip(fs_prim, NULL, DDFLIP_NOVSYNC | DDFLIP_WAIT)));
        assert(G9Present(&g_csm) == 1 && g_present_fb_calls == 1u);
        back->lpVtbl->Release(back);
        fs_prim->lpVtbl->Release(fs_prim);
        dd->lpVtbl->Release(dd);
    }
    assert(g_alloc_live == 0u && g_open_handles == 0u && g_csm.G9.width == 0u);
    printf("[E2E] ddraw7_over_nt5_ioctl_stack PASS (presents=%u, fs_shows=%u)\n",
           g_presented_frames, g_present_fb_calls);
}

int main(void) {
    run_ddraw_stack_e2e();
    printf("[E2E] ALL_STACK_SUITES PASS\n");
    return 0;
}
