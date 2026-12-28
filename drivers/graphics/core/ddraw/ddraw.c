/*
 * DDRAW.DLL - Original Glass9x Win32 i486 DirectDraw / DirectDraw 7 frontend
 * backed by G9XGPU.DLL (../g9xgpu.h) with optional Direct3D 7 integration via
 * sibling G9XD3D.DLL (../d3d/g9xd3d.h).
 *
 * Implements DirectDrawCreate (authentic 23-slot IDirectDraw v1 bootstrap with
 * COM identity and QueryInterface upgrade to IDirectDraw7 / IDirect3D7),
 * DirectDrawCreateEx, IDirectDraw7 (30 vtable slots), IDirectDrawSurface7
 * (49 vtable slots), IDirectDrawClipper (9 vtable slots),
 * DirectDrawCreateClipper, DirectDrawEnumerateA/W/ExA/ExW, and an optional
 * IDirect3D7 / IDirect3DDevice7 bridge when G9XD3D.DLL is present.
 *
 * Accelerated fills and tiled (<= 256x256) rectangle blits go through
 * g9_blit(), pixel readback through g9_read(), and windowed presentation
 * through g9_present() into a real Win32 window HDC. Unsupported features
 * fail explicitly with truthful DirectDraw error codes.
 */
#include "ddraw_abi.h"
#include <stddef.h>
#include "../d3d/g9xd3d.h"
#include "../g9xgpu.h"
#include "../rgb565.h"

#define G9DD_MAX_FRAME_W      1280u
#define G9DD_MAX_FRAME_H       800u
#define G9DD_MAX_OFFSCREEN_W  2048u
#define G9DD_MAX_OFFSCREEN_H  2048u
#define G9DD_MAX_TEX_W         256u
#define G9DD_MAX_TEX_H         256u
#define G9DD_BLIT_TILE         256u
#define G9DD_MAX_BACKBUFFERS     3u
#define G9DD_MAX_FLIP_CHAIN   (1u + G9DD_MAX_BACKBUFFERS)
#define G9DD_MAX_VIEWPORTS       8u
#define G9DD_MAX_VP_LIGHTS       8u
#define G9DD_VIDMEM_TOTAL     (16u * 1024u * 1024u)
#define G9DD_ZBUF_VIDMEM      (G9D3D_MAX_WIDTH * G9D3D_MAX_HEIGHT * 2u)

#define G9DD_MAGIC_DD    0x47394444u
#define G9DD_MAGIC_SURF  0x47394453u
#define G9DD_MAGIC_CLIP  0x47394443u
#define G9DD_MAGIC_D3DD  0x47394433u
#define G9DD_MAGIC_VP3   0x47395650u
#define G9DD_MAGIC_MAT3  0x47394D54u
#define G9DD_MAGIC_LGT   0x47394C47u
#define G9DD_MAGIC_VB    0x47395642u

#define G9DD_GPU_NONE    0u
#define G9DD_GPU_PRIMARY 1u
#define G9DD_GPU_D3D     2u

typedef HRESULT (WINAPI *PFN_G9D3DCreateDevice7)(DWORD, DWORD, IDirect3DDevice7 **);
typedef HRESULT (WINAPI *PFN_G9D3DPresent)(IDirect3DDevice7 *, HDC, INT, INT);
typedef HRESULT (WINAPI *PFN_G9D3DReadPixel)(IDirect3DDevice7 *, DWORD, DWORD, D3DCOLOR *);

/* Compile-time check that function pointers match ../d3d/g9xd3d.h exactly
 * without generating external symbol references to G9XD3D.DLL. */
typedef char g9dd_chk_d3d_create[
    __builtin_types_compatible_p(__typeof__(&G9D3DCreateDevice7), PFN_G9D3DCreateDevice7) ? 1 : -1];
typedef char g9dd_chk_d3d_present[
    __builtin_types_compatible_p(__typeof__(&G9D3DPresent), PFN_G9D3DPresent) ? 1 : -1];
typedef char g9dd_chk_d3d_read[
    __builtin_types_compatible_p(__typeof__(&G9D3DReadPixel), PFN_G9D3DReadPixel) ? 1 : -1];

/* Non-zero initialized writable global guarantees a non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x37444447u;

static const GUID g_iid_iunknown = G9DD_IID_IUNKNOWN_INIT;
static const GUID g_iid_idirectdraw = G9DD_IID_IDIRECTDRAW_INIT;
static const GUID g_iid_idirectdraw4 = G9DD_IID_IDIRECTDRAW4_INIT;
static const GUID g_iid_idirectdraw7 = G9DD_IID_IDIRECTDRAW7_INIT;
static const GUID g_iid_idirectdrawsurface7 = G9DD_IID_IDIRECTDRAWSURFACE7_INIT;
static const GUID g_iid_idirectdrawclipper = G9DD_IID_IDIRECTDRAWCLIPPER_INIT;
static const GUID g_iid_idirect3d3 = G9DD_IID_IDIRECT3D3_INIT;
static const GUID g_iid_idirect3ddevice3 = G9DD_IID_IDIRECT3DDEVICE3_INIT;
static const GUID g_iid_idirect3dviewport3 = G9DD_IID_IDIRECT3DVIEWPORT3_INIT;
static const GUID g_iid_idirect3dmaterial3 = G9DD_IID_IDIRECT3DMATERIAL3_INIT;
static const GUID g_iid_idirect3dlight = G9DD_IID_IDIRECT3DLIGHT_INIT;
static const GUID g_iid_idirect3dtexture2 = G9DD_IID_IDIRECT3DTEXTURE2_INIT;
static const GUID g_iid_idirect3dvertexbuffer = G9DD_IID_IDIRECT3DVERTEXBUFFER_INIT;
static const GUID g_iid_idirect3d7 = G9DD_IID_IDIRECT3D7_INIT;
static const GUID g_iid_idirect3ddevice7 = G9D3D_IID_IDIRECT3DDEVICE7_INIT;
static const GUID g_iid_idirect3dhal = G9DD_IID_IDIRECT3DHALDEVICE_INIT;
static const GUID g_clsid_g9d3d7_inner = G9DD_CLSID_G9D3D7_INNER_INIT;
static const GUID g_guid_g9ddraw_dev = G9DD_GUID_ADAPTER_INIT;

typedef struct G9DirectDraw7 G9DirectDraw7;
typedef struct G9DDSurface7 G9DDSurface7;
typedef struct G9DDClipper G9DDClipper;
typedef struct G9DDD3DDevice7 G9DDD3DDevice7;
typedef struct G9DDSubclass G9DDSubclass;
typedef struct G9D3DViewport3 G9D3DViewport3;
typedef struct G9D3DMaterial3 G9D3DMaterial3;
typedef struct G9D3DLight G9D3DLight;
typedef struct G9D3DVertexBuffer G9D3DVertexBuffer;

struct G9DDSubclass {
    HWND hwnd;
    WNDPROC orig_proc;
    G9DirectDraw7 *dd;
    G9DDSubclass *next;
};

struct G9DDClipper {
    IDirectDrawClipper iface;
    DWORD magic;
    volatile LONG refcount;
    HWND hwnd;
    G9DDClipper *next;
};

struct G9DDSurface7 {
    IDirectDrawSurface7 iface;
    IDirectDrawSurface v1;
    IDirectDrawSurface2 v2;
    IDirectDrawSurface3 v3;
    IDirectDrawSurface4 v4;
    IDirect3DTexture2 tex2;
    LPVOID lock_ptr;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    DWORD w;
    DWORD h;
    DDSCAPS2 caps;
    DDPIXELFORMAT pf;
    DWORD texture_stage; /* placement hint plus one, or zero if absent */
    DWORD lost;
    DWORD is_primary;
    DWORD is_backbuffer;
    DWORD primary_had_mode;
    DWORD backbuffer_count;
    DWORD gdi_surface_idx;
    DWORD flip_index;
    DWORD has_gpu_content;
    DWORD staging_valid;
    DWORD staging_dirty;
    DWORD locked;
    HDC texture_dc;
    HBITMAP bitmap;
    HGDIOBJ old_bitmap;
    DWORD *dib;
    WORD *packed;
    RECT lock_rect;
    DWORD lock_flags;
    DWORD *pixels;          /* offscreen / backbuffer / texture pixel buffer */
    DWORD *staging;         /* primary Lock & flip front backing buffer */
    G9DDClipper *clipper;
    G9DDSurface7 *flip_primary;                 /* weak back-pointer on backbuffers */
    G9DDSurface7 *flip_chain[G9DD_MAX_FLIP_CHAIN]; /* on primary: [0]=self, [1..n]=strong */
    G9DDSurface7 *mip_next;      /* strong, one-way edge to the next smaller level */
    DWORD mip_count;             /* levels remaining including this surface */
    G9DDSurface7 *depth;         /* strong reference from render target */
    G9DDSurface7 *depth_target;  /* weak, cleared before releasing depth */
    G9DDSurface7 *next;
};

struct G9DDD3DDevice7 {
    IDirect3DDevice7 iface;
    IDirect3DDevice3 d3d3_iface;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    G9DDSurface7 *target;
    IDirect3DDevice7 *inner;
    GUID clsid;
    DWORD is_d3d3;
    DWORD in_scene;
    DWORD rendered;
    DWORD dirty_readback;
    D3DMATERIALHANDLE current_mat_handle;
    G9D3DViewport3 *viewports[G9DD_MAX_VIEWPORTS];
    DWORD viewport_count;
    G9D3DViewport3 *current_vp;
    G9DDD3DDevice7 *next;
};

struct G9DirectDraw7 {
    IDirectDraw7 iface;         /* offset 0: canonical IUnknown identity */
    IDirectDraw4 dd4_iface;     /* authentic 28-slot IDirectDraw4 */
    IDirectDraw2 dd2_iface;
    IDirectDraw dd1_iface;      /* authentic 23-slot IDirectDraw (v1) */
    IDirect3D3 d3d3_iface;      /* authentic 12-slot IDirect3D3 */
    IDirect3D7 d3d7_iface;      /* authentic 8-slot IDirect3D7 */
    DWORD magic;
    volatile LONG refcount;
    DWORD next_mat_handle;
    HWND hwnd;
    HWND focus_hwnd;
    HWND owned_device_hwnd;
    HWND subclassed_hwnd;
    DWORD coop_flags;
    DWORD coop_set;
    DWORD mode_w;
    DWORD mode_h;
    DWORD mode_refresh;
    DWORD mode_set;
    DWORD cds_changed;
    DWORD cds_wanted;
    DWORD in_cds;
    DWORD in_wnd_change;
    DWORD saved_wnd_valid;
    HWND saved_wnd_hwnd;
    LONG saved_wnd_style;
    LONG saved_wnd_exstyle;
    RECT saved_wnd_rect;
    DWORD focus_lost;
    DWORD focus_observed;
    DWORD wrong_mode;
    DWORD gdi_flipped;
    DWORD desktop_w;
    DWORD desktop_h;
    DWORD desktop_bpp;
    DWORD gpu_owner;
    DWORD gpu_thread;
    DWORD gpu_release_pending;
    DWORD d3d_gpu_suspended;
    G9DDSurface7 *primary;
    G9DDD3DDevice7 *active_d3d;
    HMODULE hmod_d3d;
    DWORD d3d_probed;
    PFN_G9D3DCreateDevice7 fn_d3d_create;
    PFN_G9D3DPresent fn_d3d_present;
    PFN_G9D3DReadPixel fn_d3d_read;
    DWORD d3d_caps_cached;
    D3DDEVICEDESC7 d3d_caps;
    G9DirectDraw7 *next;
};

static G9DirectDraw7 *g_live_dds;
static G9DDSurface7 *g_live_surfaces;
static G9DDClipper *g_live_clippers;
static G9DDD3DDevice7 *g_live_d3ddevs;
static G9D3DViewport3 *g_live_vps;
static G9D3DMaterial3 *g_live_mats;
static G9D3DLight *g_live_lights;
static G9D3DVertexBuffer *g_live_vbs;
static G9DDSubclass *g_subclasses;
static G9DirectDraw7 *g_gpu_dd;
static G9DirectDraw7 *g_excl_dd;
static HINSTANCE g_ddraw_hinst;

static const IDirectDraw2Vtbl g_dd2_vtbl;
static const IDirectDraw4Vtbl g_dd4_vtbl;
static const GUID g_iid_idirectdraw2 = {
    0xb3a6f3e0,0x2b43,0x11cf,{0xa2,0xde,0x00,0xaa,0x00,0xb9,0x33,0x56}
};
static const IDirectDrawVtbl g_dd1_vtbl;
static const IDirectDraw7Vtbl g_dd7_vtbl;
static const IDirectDrawSurface7Vtbl g_surf7_vtbl;
static const IDirectDrawSurfaceVtbl legacy1_vt;
static const GUID surf_iid1 = {0x6c14db81,0xa733,0x11ce,{0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60}};
static const IDirectDrawSurface2Vtbl legacy2_vt;
static const GUID surf_iid2 = {0x57805885,0x6eec,0x11cf,{0x94,0x41,0xa8,0x23,3,0xc1,0x0e,0x27}};
static const IDirectDrawSurface3Vtbl legacy3_vt;
static const GUID surf_iid3 = {0xda044e00,0x69b2,0x11d0,{0xa1,0xd5,0,0xaa,0,0xb8,0xdf,0xbb}};
static const IDirectDrawSurface4Vtbl legacy4_vt;
static const GUID surf_iid4 = {0x0b2b8630,0xad35,0x11d0,{0x8e,0xa6,0,0x60,0x97,0x97,0xea,0x5b}};
static const IDirect3DTexture2Vtbl g_tex2_vtbl;

static const IDirectDrawClipperVtbl g_clip_vtbl;
static const IDirect3D3Vtbl g_d3d3_vtbl;
static const IDirect3DDevice3Vtbl g_d3ddev3_vtbl;
static const IDirect3D7Vtbl g_d3d7_vtbl;
static const IDirect3DDevice7Vtbl g_d3ddev7_vtbl;

static void d3d3_detach_all_viewports(G9DDD3DDevice7 *dev);

/* =========================================================================
 * Freestanding memory, string, GUID, and i486 atomic helpers
 * ========================================================================= */

static void zero_bytes(void *ptr, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        p[i] = 0u;
    }
}

static void copy_bytes(void *dst, const void *src, DWORD len) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        d[i] = s[i];
    }
}

static void copy_cstr(char *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (cap == 0u) {
        return;
    }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static int guid_equal(const GUID *a, const GUID *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    DWORD i;
    for (i = 0u; i < (DWORD)sizeof(GUID); ++i) {
        if (pa[i] != pb[i]) {
            return 0;
        }
    }
    return 1;
}

/*
 * Exact i486 atomic add returning the new value. Avoids the Windows 95
 * InterlockedIncrement/InterlockedDecrement quirk where only sign is guaranteed.
 */
static ULONG atomic_add_u32(volatile LONG *ptr, LONG delta) {
#if defined(__i386__)
    LONG old_val = delta;
    __asm__ __volatile__(
        "lock xaddl %0, %1"
        : "+r"(old_val), "+m"(*ptr)
        :
        : "memory", "cc"
    );
    return (ULONG)(old_val + delta);
#else
    return (ULONG)__sync_add_and_fetch(ptr, delta);
#endif
}

static WNDPROC dd_set_wndproc(HWND hwnd, WNDPROC proc) {
#ifdef G9DD_HOST_E2E
    return g9host_set_wndproc(hwnd, proc);
#else
    return (WNDPROC)(UINT_PTR)SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)(UINT_PTR)proc);
#endif
}

static WNDPROC dd_get_wndproc(HWND hwnd) {
#ifdef G9DD_HOST_E2E
    return g9host_get_wndproc(hwnd);
#else
    return (WNDPROC)(UINT_PTR)GetWindowLongA(hwnd, GWL_WNDPROC);
#endif
}

static DWORD get_desktop_bpp(void) {
    HDC hdc = GetDC(NULL);
    DWORD bpp = 32u;
    if (hdc != NULL) {
        int bits = GetDeviceCaps(hdc, BITSPIXEL);
        int planes = GetDeviceCaps(hdc, PLANES);
        ReleaseDC(NULL, hdc);
        if (bits > 0 && planes > 0) {
            bpp = (DWORD)(bits * planes);
        }
    }
    return bpp;
}

static DWORD opaque_xrgb(DWORD color) {
    return 0xFF000000u | (color & 0x00FFFFFFu);
}

static void fill_xrgb_pixelformat(DDPIXELFORMAT *pf) {
    zero_bytes(pf, (DWORD)sizeof(*pf));
    pf->dwSize = (DWORD)sizeof(DDPIXELFORMAT);
    pf->dwFlags = DDPF_RGB;
    pf->dwRGBBitCount = 32u;
    pf->dwRBitMask = 0x00FF0000u;
    pf->dwGBitMask = 0x0000FF00u;
    pf->dwBBitMask = 0x000000FFu;
    pf->dwRGBAlphaBitMask = 0x00000000u;
}

static int is_supported_xrgb_pf(const DDPIXELFORMAT *pf) {
    if (pf == NULL || pf->dwSize != (DWORD)sizeof(DDPIXELFORMAT)) {
        return 0;
    }
    if (pf->dwFlags != DDPF_RGB) {
        return 0;
    }
    if (pf->dwRGBBitCount != 32u) {
        return 0;
    }
    if (pf->dwRBitMask != 0x00FF0000u ||
        pf->dwGBitMask != 0x0000FF00u ||
        pf->dwBBitMask != 0x000000FFu ||
        pf->dwRGBAlphaBitMask != 0x00000000u) {
        return 0;
    }
    return 1;
}

static int is_matching_mode_xrgb_pf(const DDPIXELFORMAT *pf) {
    if (pf == NULL || pf->dwSize != (DWORD)sizeof(DDPIXELFORMAT)) {
        return 0;
    }
    if (pf->dwFlags != DDPF_RGB || pf->dwRGBBitCount != 32u) {
        return 0;
    }
    if (pf->dwRBitMask == 0u && pf->dwGBitMask == 0u &&
        pf->dwBBitMask == 0u && pf->dwRGBAlphaBitMask == 0u) {
        return 1;
    }
    return is_supported_xrgb_pf(pf);
}

static int is_supported_tex_pf(const DDPIXELFORMAT *pf) {
    int has_alpha;
    int is_rgb_order;
    int is_bgr_order;

    if (pf == NULL || pf->dwSize != (DWORD)sizeof(DDPIXELFORMAT)) {
        return 0;
    }
    if (g9_is565(pf)) return 1;
    if (pf->dwFlags != DDPF_RGB &&
        pf->dwFlags != (DWORD)(DDPF_RGB | DDPF_ALPHAPIXELS)) {
        return 0;
    }
    if (pf->dwRGBBitCount != 32u) {
        return 0;
    }
    has_alpha = ((pf->dwFlags & DDPF_ALPHAPIXELS) != 0u);
    if (has_alpha) {
        if (pf->dwRGBAlphaBitMask != 0xFF000000u) {
            return 0;
        }
    } else if (pf->dwRGBAlphaBitMask != 0u) {
        return 0;
    }
    is_rgb_order = (pf->dwRBitMask == 0x00FF0000u &&
                    pf->dwGBitMask == 0x0000FF00u &&
                    pf->dwBBitMask == 0x000000FFu);
    is_bgr_order = (pf->dwRBitMask == 0x000000FFu &&
                    pf->dwGBitMask == 0x0000FF00u &&
                    pf->dwBBitMask == 0x00FF0000u);
    return (is_rgb_order || is_bgr_order) ? 1 : 0;
}

static int surf_has_alpha(const G9DDSurface7 *surf) {
    return ((surf->pf.dwFlags & DDPF_ALPHAPIXELS) != 0u) ? 1 : 0;
}

static int surf_same_rgb_order(const G9DDSurface7 *a, const G9DDSurface7 *b) {
    return (a->pf.dwRBitMask == b->pf.dwRBitMask &&
            a->pf.dwGBitMask == b->pf.dwGBitMask &&
            a->pf.dwBBitMask == b->pf.dwBBitMask) ? 1 : 0;
}

static void fill_surface_desc(const G9DDSurface7 *surf, DDSURFACEDESC2 *desc) {
    zero_bytes(desc, (DWORD)sizeof(*desc));
    desc->dwSize = (DWORD)sizeof(DDSURFACEDESC2);
    desc->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT;
    desc->dwWidth = surf->w;
    desc->dwHeight = surf->h;
    if (surf->mip_count) {
        desc->dwFlags |= DDSD_MIPMAPCOUNT;
        desc->dwMipMapCount = surf->mip_count;
    }
    if (surf->texture_stage) {
        desc->dwFlags |= DDSD_TEXTURESTAGE;
        desc->dwTextureStage = surf->texture_stage - 1u;
    }
    desc->lPitch = g9_is565(&surf->pf) ? (LONG)((surf->w*2u+3u)&~3u) :
        (LONG)(surf->w * ((surf->caps.dwCaps & DDSCAPS_ZBUFFER) ? 2u : 4u));
    if (surf->is_primary && surf->backbuffer_count > 0u) {
        desc->dwFlags |= DDSD_BACKBUFFERCOUNT;
        desc->dwBackBufferCount = surf->backbuffer_count;
    }
    copy_bytes(&desc->ddpfPixelFormat, &surf->pf, (DWORD)sizeof(DDPIXELFORMAT));
    copy_bytes(&desc->ddsCaps, &surf->caps, (DWORD)sizeof(DDSCAPS2));
}

/* =========================================================================
 * Live-object validation lists
 * ========================================================================= */

static void list_add_dd(G9DirectDraw7 *dd) {
    dd->next = g_live_dds;
    g_live_dds = dd;
}

static void list_remove_dd(G9DirectDraw7 *dd) {
    G9DirectDraw7 **pp = &g_live_dds;
    while (*pp != NULL) {
        if (*pp == dd) {
            *pp = dd->next;
            dd->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void list_add_surface(G9DDSurface7 *s) {
    s->next = g_live_surfaces;
    g_live_surfaces = s;
}

static void list_remove_surface(G9DDSurface7 *s) {
    G9DDSurface7 **pp = &g_live_surfaces;
    while (*pp != NULL) {
        if (*pp == s) {
            *pp = s->next;
            s->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9DDSurface7 *surface_from_iface(IDirectDrawSurface7 *iface) {
    G9DDSurface7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_SURF && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_add_clipper(G9DDClipper *c) {
    c->next = g_live_clippers;
    g_live_clippers = c;
}

static void list_remove_clipper(G9DDClipper *c) {
    G9DDClipper **pp = &g_live_clippers;
    while (*pp != NULL) {
        if (*pp == c) {
            *pp = c->next;
            c->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9DDClipper *clipper_from_iface(IDirectDrawClipper *iface) {
    G9DDClipper *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_clippers; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_CLIP && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_add_d3ddev(G9DDD3DDevice7 *dev) {
    dev->next = g_live_d3ddevs;
    g_live_d3ddevs = dev;
}

static void list_remove_d3ddev(G9DDD3DDevice7 *dev) {
    G9DDD3DDevice7 **pp = &g_live_d3ddevs;
    while (*pp != NULL) {
        if (*pp == dev) {
            *pp = dev->next;
            dev->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9DirectDraw7 *dd_from_iface(IDirectDraw7 *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9DirectDraw7 *dd_from_dd1(IDirectDraw *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->dd1_iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9DirectDraw7 *dd_from_d3d7(IDirect3D7 *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->d3d7_iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9DDD3DDevice7 *d3ddev_from_iface(IDirect3DDevice7 *iface) {
    G9DDD3DDevice7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_d3ddevs; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_D3DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

/* =========================================================================
 * Optional G9XD3D.DLL dynamic loader (no hard load-time dependency)
 * ========================================================================= */

static int ensure_d3d_module(G9DirectDraw7 *dd) {
    HMODULE mod;
    PFN_G9D3DCreateDevice7 fn_create;
    PFN_G9D3DPresent fn_present;
    PFN_G9D3DReadPixel fn_read;

    if (dd->d3d_probed != 0u) {
        return (dd->hmod_d3d != NULL) ? 1 : 0;
    }
    dd->d3d_probed = 1u;

    mod = LoadLibraryA("G9XD3D.DLL");
    if (mod == NULL) {
        return 0;
    }
    fn_create = (PFN_G9D3DCreateDevice7)(void *)GetProcAddress(mod, "G9D3DCreateDevice7");
    fn_present = (PFN_G9D3DPresent)(void *)GetProcAddress(mod, "G9D3DPresent");
    fn_read = (PFN_G9D3DReadPixel)(void *)GetProcAddress(mod, "G9D3DReadPixel");
    if (fn_create == NULL || fn_present == NULL || fn_read == NULL) {
        FreeLibrary(mod);
        return 0;
    }

    dd->hmod_d3d = mod;
    dd->fn_d3d_create = fn_create;
    dd->fn_d3d_present = fn_present;
    dd->fn_d3d_read = fn_read;
    return 1;
}

/* =========================================================================
 * G9XGPU accelerated fill, tiled blit, readback, and presentation helpers
 * ========================================================================= */

static int primary_owns_direct_gpu(const G9DDSurface7 *surf) {
    const G9DirectDraw7 *dd = surf->dd;
    if (!surf->is_primary || surf->lost != 0u) {
        return 0;
    }
    if (dd->gpu_owner == G9DD_GPU_PRIMARY && dd->gpu_release_pending == 0u) {
        return 1;
    }
    if (dd->gpu_owner == G9DD_GPU_D3D && dd->d3d_gpu_suspended == 0u &&
        dd->gpu_release_pending == 0u && dd->active_d3d != NULL &&
        dd->active_d3d->target == surf) {
        return 1;
    }
    return 0;
}

static int primary_uses_staging(const G9DDSurface7 *surf) {
    const G9DirectDraw7 *dd = surf->dd;
    if (!surf->is_primary || surf->staging == NULL || surf->lost != 0u) {
        return 0;
    }
    if (dd->gpu_owner == G9DD_GPU_NONE) {
        return surf->staging_valid != 0u;
    }
    if (dd->gpu_owner == G9DD_GPU_D3D && dd->active_d3d != NULL) {
        if (dd->active_d3d->target != surf) {
            return 1;
        }
        if (dd->d3d_gpu_suspended != 0u && dd->gdi_flipped != 0u) {
            return surf->staging_valid != 0u;
        }
    }
    return 0;
}

static int primary_blocked_by_scene(const G9DDSurface7 *surf) {
    const G9DirectDraw7 *dd = surf->dd;
    if (!surf->is_primary) {
        return 0;
    }
    return (dd->gpu_owner == G9DD_GPU_D3D && dd->active_d3d != NULL &&
            dd->active_d3d->target == surf && dd->active_d3d->in_scene != 0u) ? 1 : 0;
}

static int surf_is_active_offscreen_d3d(const G9DDSurface7 *surf) {
    const G9DirectDraw7 *dd = surf->dd;
    return (!surf->is_primary && dd->gpu_owner == G9DD_GPU_D3D &&
            dd->d3d_gpu_suspended == 0u &&
            dd->active_d3d != NULL && dd->active_d3d->target == surf) ? 1 : 0;
}

static int sync_offscreen_d3d_readback(G9DDSurface7 *surf) {
    G9DirectDraw7 *dd = surf->dd;
    DWORD row, col;

    if (!surf_is_active_offscreen_d3d(surf) ||
        dd->active_d3d->dirty_readback == 0u ||
        surf->pixels == NULL || dd->fn_d3d_read == NULL) {
        return 1;
    }
    if (dd->active_d3d->in_scene != 0u) {
        return 0;
    }
    for (row = 0u; row < surf->h; ++row) {
        DWORD *dst_row = surf->pixels + row * surf->w;
        for (col = 0u; col < surf->w; ++col) {
            D3DCOLOR c = 0u;
            if (FAILED(dd->fn_d3d_read(dd->active_d3d->inner, col, row, &c))) {
                return 0;
            }
            dst_row[col] = (DWORD)c;
        }
    }
    dd->active_d3d->dirty_readback = 0u;
    return 1;
}

static int gpu_fill_rect(DWORD x, DWORD y, DWORD w, DWORD h, DWORD argb) {
    if (w == 0u || h == 0u) {
        return 1;
    }
    return g9_blit((unsigned)x, (unsigned)y, (unsigned)w, (unsigned)h,
                   (unsigned)opaque_xrgb(argb), NULL, 0u);
}

/*
 * Blits a top-left XRGB rectangle from system memory to G9XGPU using
 * tiles of at most 256x256 pixels, matching g9_blit()'s source contract.
 * pitch_px is in pixels (not bytes).
 */
static int gpu_blit_tiled(
    DWORD dst_x,
    DWORD dst_y,
    DWORD bw,
    DWORD bh,
    const DWORD *src_top_left,
    DWORD pitch_px)
{
    DWORD ty;
    for (ty = 0u; ty < bh; ty += G9DD_BLIT_TILE) {
        DWORD th = bh - ty;
        DWORD tx;
        if (th > G9DD_BLIT_TILE) {
            th = G9DD_BLIT_TILE;
        }
        for (tx = 0u; tx < bw; tx += G9DD_BLIT_TILE) {
            DWORD tw = bw - tx;
            const unsigned *tile_src;
            if (tw > G9DD_BLIT_TILE) {
                tw = G9DD_BLIT_TILE;
            }
            tile_src = (const unsigned *)(src_top_left + ty * pitch_px + tx);
            if (!g9_blit((unsigned)(dst_x + tx), (unsigned)(dst_y + ty),
                         (unsigned)tw, (unsigned)th, 0u,
                         tile_src, (unsigned)pitch_px)) {
                return 0;
            }
        }
    }
    return 1;
}

static int gpu_read_rect(
    const G9DDSurface7 *primary,
    DWORD sx,
    DWORD sy,
    DWORD bw,
    DWORD bh,
    DWORD *dst_base,
    DWORD dst_pitch_px,
    DWORD dst_x,
    DWORD dst_y)
{
    G9DirectDraw7 *dd = primary->dd;
    int use_d3d = (dd->gpu_owner == G9DD_GPU_D3D && dd->active_d3d != NULL &&
                   dd->active_d3d->target == primary && dd->fn_d3d_read != NULL);
    DWORD row, col;

    for (row = 0u; row < bh; ++row) {
        DWORD *dst_row = dst_base + (dst_y + row) * dst_pitch_px + dst_x;
        for (col = 0u; col < bw; ++col) {
            if (use_d3d) {
                D3DCOLOR c = 0u;
                if (FAILED(dd->fn_d3d_read(dd->active_d3d->inner,
                                           sx + col, sy + row, &c))) {
                    return 0;
                }
                dst_row[col] = (DWORD)c;
            } else {
                unsigned argb = 0u;
                if (!g9_read((unsigned)(sx + col), (unsigned)(sy + row), &argb)) {
                    return 0;
                }
                dst_row[col] = (DWORD)argb;
            }
        }
    }
    return 1;
}

/* A launcher can retain a windowed primary while a second DirectDraw
 * object starts fullscreen rendering. Keep the old surface and its COM
 * views alive in staging memory. Never evict a locked surface, an exclusive
 * owner, or a live D3D device, even when outside BeginScene/EndScene. */
static HRESULT yield_windowed_primary(G9DirectDraw7 *owner) {
    G9DDSurface7 *primary = owner->primary;
    if (owner->gpu_owner != G9DD_GPU_PRIMARY || owner->active_d3d != NULL ||
        (owner->coop_flags & DDSCL_EXCLUSIVE) != 0u || primary == NULL ||
        primary->locked || primary->staging == NULL) {
        return DDERR_SURFACEBUSY;
    }
    if (primary->has_gpu_content &&
        !gpu_read_rect(primary, 0u, 0u, primary->w, primary->h,
                       primary->staging, primary->w, 0u, 0u)) {
        return DDERR_GENERIC;
    }
    primary->staging_valid = 1u;
    primary->staging_dirty = 0u;
    primary->has_gpu_content = 0u;
    g9_end();
    owner->gpu_owner = G9DD_GPU_NONE;
    owner->gpu_thread = 0u;
    owner->gpu_release_pending = 0u;
    g_gpu_dd = NULL;
    return DD_OK;
}

/* =========================================================================
 * Fullscreen mode, window state, focus loss, subclassing & recovery helpers
 * ========================================================================= */

static int dd_is_exclusive(const G9DirectDraw7 *dd) {
    return ((dd->coop_flags & (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) ==
            (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) ? 1 : 0;
}

static HWND dd_effective_focus_hwnd(const G9DirectDraw7 *dd) {
    return (dd->focus_hwnd != NULL) ? dd->focus_hwnd : dd->hwnd;
}

static void dd_mark_vidmem_surfaces_lost(G9DirectDraw7 *dd) {
    G9DDSurface7 *cur;
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && (cur->caps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0u) {
            cur->lost = 1u;
            cur->has_gpu_content = 0u;
            cur->staging_dirty = 0u;
        }
    }
}

static void dd_suspend_gpu(G9DirectDraw7 *dd) {
    if (dd->gpu_owner == G9DD_GPU_PRIMARY) {
        if (dd->gpu_thread == 0u || GetCurrentThreadId() == dd->gpu_thread) {
            g9_end();
            dd->gpu_owner = G9DD_GPU_NONE;
            dd->gpu_thread = 0u;
            dd->gpu_release_pending = 0u;
            if (g_gpu_dd == dd) {
                g_gpu_dd = NULL;
            }
        } else {
            dd->gpu_release_pending = 1u;
        }
    } else if (dd->gpu_owner == G9DD_GPU_D3D && dd->d3d_gpu_suspended == 0u) {
        if (dd->gpu_thread == 0u || GetCurrentThreadId() == dd->gpu_thread) {
            g9_end();
            dd->d3d_gpu_suspended = 1u;
            dd->gpu_thread = 0u;
            dd->gpu_release_pending = 0u;
            if (g_gpu_dd == dd) {
                g_gpu_dd = NULL;
            }
        } else {
            dd->gpu_release_pending = 1u;
        }
    }
}

static HRESULT dd_resume_d3d_gpu(G9DirectDraw7 *dd) {
    G9DDD3DDevice7 *dev = dd->active_d3d;
    IDirectDrawSurface7 *bound_tex = NULL;

    if (dev == NULL || dd->d3d_gpu_suspended == 0u) {
        return DD_OK;
    }
    if (g_gpu_dd != NULL && g_gpu_dd != dd) {
        HRESULT hr = yield_windowed_primary(g_gpu_dd);
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (!g9_begin((unsigned)dev->target->w, (unsigned)dev->target->h)) {
        return DDERR_NODIRECTDRAWHW;
    }
    dd->d3d_gpu_suspended = 0u;
    dd->gpu_owner = G9DD_GPU_D3D;
    dd->gpu_thread = GetCurrentThreadId();
    dd->gpu_release_pending = 0u;
    g_gpu_dd = dd;

    /* G9_OPEN clears the single firmware texture slot; re-upload if bound and not lost. */
    if (dev->inner != NULL &&
        SUCCEEDED(IDirect3DDevice7_GetTexture(dev->inner, 0u, &bound_tex)) &&
        bound_tex != NULL) {
        G9DDSurface7 *tex_s = surface_from_iface(bound_tex);
        if (tex_s == NULL || tex_s->lost == 0u) {
            (void)IDirect3DDevice7_SetTexture(dev->inner, 0u, bound_tex);
        }
        IDirectDrawSurface7_Release(bound_tex);
    }
    return DD_OK;
}

static void dd_try_cds_mode(G9DirectDraw7 *dd, DWORD w, DWORD h, DWORD bpp, DWORD refresh) {
    DEVMODEA dm;
    int cur_w, cur_h;
    DWORD cur_bpp;

    if (dd->hwnd == NULL || !IsWindow(dd->hwnd) || !IsWindowVisible(dd->hwnd)) {
        dd->cds_wanted = 1u;
        return;
    }
    cur_w = GetSystemMetrics(SM_CXSCREEN);
    cur_h = GetSystemMetrics(SM_CYSCREEN);
    cur_bpp = get_desktop_bpp();
    if (cur_w == (int)w && cur_h == (int)h && cur_bpp == bpp &&
        refresh == 0u && dd->cds_changed == 0u) {
        dd->cds_wanted = 0u;
        return;
    }

    zero_bytes(&dm, (DWORD)sizeof(dm));
    dm.dmSize = (WORD)sizeof(DEVMODEA);
    dm.dmFields = (DWORD)(DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT);
    dm.dmBitsPerPel = bpp;
    dm.dmPelsWidth = w;
    dm.dmPelsHeight = h;
    if (refresh != 0u) {
        dm.dmFields |= (DWORD)DM_DISPLAYFREQUENCY;
        dm.dmDisplayFrequency = refresh;
    }

    dd->cds_wanted = 0u;
    if (ChangeDisplaySettingsA(&dm, (DWORD)(CDS_TEST | CDS_FULLSCREEN)) == DISP_CHANGE_SUCCESSFUL) {
        LONG res;
        dd->in_cds = 1u;
        res = ChangeDisplaySettingsA(&dm, (DWORD)CDS_FULLSCREEN);
        dd->in_cds = 0u;
        if (res == DISP_CHANGE_SUCCESSFUL) {
            dd->cds_changed = 1u;
        }
    }
}

static void dd_restore_cds_mode(G9DirectDraw7 *dd) {
    dd->cds_wanted = 0u;
    if (dd->cds_changed != 0u) {
        dd->in_cds = 1u;
        (void)ChangeDisplaySettingsA(NULL, 0u);
        dd->in_cds = 0u;
        dd->cds_changed = 0u;
    }
}

static void dd_save_window_state(G9DirectDraw7 *dd) {
    if ((dd->coop_flags & DDSCL_NOWINDOWCHANGES) != 0u) {
        return;
    }
    if (dd->hwnd == NULL || !IsWindow(dd->hwnd)) {
        return;
    }
    if (dd->saved_wnd_valid != 0u && dd->saved_wnd_hwnd == dd->hwnd) {
        return;
    }
    dd->saved_wnd_hwnd = dd->hwnd;
    dd->saved_wnd_style = GetWindowLongA(dd->hwnd, GWL_STYLE);
    dd->saved_wnd_exstyle = GetWindowLongA(dd->hwnd, GWL_EXSTYLE);
    zero_bytes(&dd->saved_wnd_rect, (DWORD)sizeof(dd->saved_wnd_rect));
    (void)GetWindowRect(dd->hwnd, &dd->saved_wnd_rect);
    dd->saved_wnd_valid = 1u;
}

static void dd_apply_fullscreen_window(G9DirectDraw7 *dd) {
    DWORD w, h;
    LONG style, fs_style;

    if ((dd->coop_flags & DDSCL_NOWINDOWCHANGES) != 0u) {
        return;
    }
    if (dd->hwnd == NULL || !IsWindow(dd->hwnd)) {
        return;
    }
    dd_save_window_state(dd);

    if (dd->mode_set != 0u) {
        w = dd->mode_w;
        h = dd->mode_h;
    } else {
        int sx = GetSystemMetrics(SM_CXSCREEN);
        int sy = GetSystemMetrics(SM_CYSCREEN);
        w = (sx > 0) ? (DWORD)sx : 640u;
        h = (sy > 0) ? (DWORD)sy : 480u;
    }

    dd->in_wnd_change = 1u;
    style = GetWindowLongA(dd->hwnd, GWL_STYLE);
    fs_style = (style & ~(LONG)(WS_CAPTION | WS_THICKFRAME | WS_BORDER |
                                WS_DLGFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
                                WS_SYSMENU)) | (LONG)WS_POPUP;
    if (fs_style != style) {
        (void)SetWindowLongA(dd->hwnd, GWL_STYLE, fs_style);
    }
    if (IsWindowVisible(dd->hwnd)) {
        (void)SetWindowPos(dd->hwnd, HWND_TOPMOST, 0, 0, (int)w, (int)h,
                           (UINT)(SWP_FRAMECHANGED | SWP_SHOWWINDOW));
        if (!IsIconic(dd->hwnd)) {
            (void)SetForegroundWindow(dd->hwnd);
        }
        dd->focus_observed = 1u;
    } else {
        (void)SetWindowPos(dd->hwnd, NULL, 0, 0, (int)w, (int)h,
                           (UINT)(SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED));
    }
    dd->in_wnd_change = 0u;
}

static void dd_restore_window_state(G9DirectDraw7 *dd) {
    HWND hw;

    if (dd->saved_wnd_valid == 0u) {
        return;
    }
    hw = dd->saved_wnd_hwnd;
    dd->saved_wnd_valid = 0u;
    dd->saved_wnd_hwnd = NULL;
    if (hw == NULL || !IsWindow(hw)) {
        return;
    }

    dd->in_wnd_change = 1u;
    (void)SetWindowLongA(hw, GWL_STYLE, dd->saved_wnd_style);
    (void)SetWindowLongA(hw, GWL_EXSTYLE, dd->saved_wnd_exstyle);
    (void)SetWindowPos(
        hw, HWND_NOTOPMOST,
        dd->saved_wnd_rect.left, dd->saved_wnd_rect.top,
        dd->saved_wnd_rect.right - dd->saved_wnd_rect.left,
        dd->saved_wnd_rect.bottom - dd->saved_wnd_rect.top,
        (UINT)(SWP_FRAMECHANGED | SWP_NOACTIVATE));
    (void)InvalidateRect(hw, NULL, TRUE);
    dd->in_wnd_change = 0u;
}

static G9DDSubclass *find_subclass(HWND hwnd) {
    G9DDSubclass *cur;
    for (cur = g_subclasses; cur != NULL; cur = cur->next) {
        if (cur->hwnd == hwnd) {
            return cur;
        }
    }
    return NULL;
}

static void unlink_subclass(G9DDSubclass *node) {
    G9DDSubclass **pp = &g_subclasses;
    while (*pp != NULL) {
        if (*pp == node) {
            *pp = node->next;
            node->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void dd_subclass_remove(G9DirectDraw7 *dd);

static void dd_handle_focus_loss(G9DirectDraw7 *dd, int auto_minimize) {
    if (!dd_is_exclusive(dd)) {
        return;
    }
    dd->focus_lost = 1u;
    dd->gdi_flipped = 0u;
    dd_mark_vidmem_surfaces_lost(dd);
    dd_suspend_gpu(dd);
    if (dd->cds_changed != 0u) {
        dd_restore_cds_mode(dd);
        dd->cds_wanted = 1u;
    }
    if ((dd->coop_flags & DDSCL_NOWINDOWCHANGES) == 0u &&
        dd->hwnd != NULL && IsWindow(dd->hwnd)) {
        dd->in_wnd_change = 1u;
        (void)SetWindowPos(dd->hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                           (UINT)(SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        if (auto_minimize && !IsIconic(dd->hwnd) && IsWindowVisible(dd->hwnd)) {
            (void)ShowWindow(dd->hwnd, SW_MINIMIZE);
        }
        dd->in_wnd_change = 0u;
    }
}

static void dd_handle_focus_gain(G9DirectDraw7 *dd) {
    if (!dd_is_exclusive(dd) || g_excl_dd != dd) {
        return;
    }
    if (dd->focus_lost == 0u) {
        return;
    }
    dd->focus_lost = 0u;
    if (dd->mode_set != 0u) {
        if (dd->cds_wanted != 0u) {
            dd_try_cds_mode(dd, dd->mode_w, dd->mode_h, 32u, dd->mode_refresh);
        }
        dd_apply_fullscreen_window(dd);
    }
}

static void dd_handle_window_destroy(G9DirectDraw7 *dd) {
    dd_handle_focus_loss(dd, 0);
    dd_restore_cds_mode(dd);
    dd->saved_wnd_valid = 0u;
    dd->saved_wnd_hwnd = NULL;
    if (g_excl_dd == dd) {
        g_excl_dd = NULL;
    }
    dd_subclass_remove(dd);
}

static int hwnd_belongs_to_dd(const G9DirectDraw7 *dd, HWND other) {
    HWND fw;
    if (other == NULL) {
        return 0;
    }
    fw = dd_effective_focus_hwnd(dd);
    if (other == fw || other == dd->hwnd) {
        return 1;
    }
    if (fw != NULL && GetWindow(other, GW_OWNER) == fw) {
        return 1;
    }
    if (dd->hwnd != NULL && GetWindow(other, GW_OWNER) == dd->hwnd) {
        return 1;
    }
    return 0;
}

static void dd_notify_display_change(void) {
    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    DWORD bpp = get_desktop_bpp();
    G9DirectDraw7 *cur;

    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (!dd_is_exclusive(cur) && cur->primary != NULL && cur->desktop_w != 0u) {
            if ((DWORD)sx != cur->desktop_w || (DWORD)sy != cur->desktop_h ||
                bpp != cur->desktop_bpp) {
                cur->wrong_mode = 1u;
                cur->primary->lost = 1u;
            }
        }
    }
}

static LRESULT CALLBACK dd_focus_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    G9DDSubclass *node = find_subclass(hwnd);
    WNDPROC orig;
    G9DirectDraw7 *dd;

    if (node == NULL) {
        return 0;
    }
    orig = node->orig_proc;
    dd = node->dd;

    if (dd != NULL && dd->magic == G9DD_MAGIC_DD && dd->refcount > 0 &&
        dd->in_wnd_change == 0u) {
        if (dd_is_exclusive(dd)) {
            if (msg == WM_ACTIVATEAPP) {
                if (wp == 0u) {
                    dd_handle_focus_loss(dd, 1);
                } else if (!IsIconic(hwnd)) {
                    dd->focus_observed = 1u;
                    dd_handle_focus_gain(dd);
                }
            } else if (msg == WM_ACTIVATE) {
                WORD state = (WORD)(wp & 0xFFFFu);
                if (state == WA_INACTIVE) {
                    HWND other = (HWND)(UINT_PTR)lp;
                    if (!hwnd_belongs_to_dd(dd, other)) {
                        dd_handle_focus_loss(dd, 0);
                    }
                } else if (!IsIconic(hwnd)) {
                    dd->focus_observed = 1u;
                    dd_handle_focus_gain(dd);
                }
            } else if (msg == WM_SIZE) {
                if (wp == SIZE_MINIMIZED) {
                    dd_handle_focus_loss(dd, 0);
                } else if ((wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) &&
                           dd->focus_lost != 0u) {
                    HWND fg = GetForegroundWindow();
                    if (hwnd_belongs_to_dd(dd, fg)) {
                        dd->focus_observed = 1u;
                        dd_handle_focus_gain(dd);
                    }
                }
            } else if (msg == WM_SHOWWINDOW) {
                if (wp != 0u && dd->mode_set != 0u && dd->focus_lost == 0u) {
                    if (dd->cds_wanted != 0u) {
                        dd_try_cds_mode(dd, dd->mode_w, dd->mode_h, 32u, dd->mode_refresh);
                    }
                    dd_apply_fullscreen_window(dd);
                } else if (wp == 0u && dd->focus_observed != 0u) {
                    dd_handle_focus_loss(dd, 0);
                }
            } else if (msg == WM_DISPLAYCHANGE) {
                if (dd->in_cds == 0u) {
                    dd_notify_display_change();
                }
            } else if (msg == WM_DESTROY) {
                dd_handle_window_destroy(dd);
            }
        } else if (msg == WM_DISPLAYCHANGE) {
            if (dd->in_cds == 0u) {
                dd_notify_display_change();
            }
        } else if (msg == WM_DESTROY) {
            dd_subclass_remove(dd);
        }
    }

    if (msg == WM_NCDESTROY) {
        G9DDSubclass *still = find_subclass(hwnd);
        if (still != NULL) {
            if (still->dd != NULL && still->dd->subclassed_hwnd == hwnd) {
                still->dd->subclassed_hwnd = NULL;
            }
            unlink_subclass(still);
            GlobalFree(still);
        }
    }

    return (orig != NULL) ? CallWindowProcA(orig, hwnd, msg, wp, lp) : 0;
}

static void dd_subclass_install(G9DirectDraw7 *dd, HWND hwnd) {
    G9DDSubclass *node;
    WNDPROC prev;
    DWORD pid = 0u;

    if (dd->subclassed_hwnd == hwnd) {
        return;
    }
    if (dd->subclassed_hwnd != NULL) {
        dd_subclass_remove(dd);
    }
    if (hwnd == NULL || !IsWindow(hwnd)) {
        return;
    }
    (void)GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) {
        return;
    }

    node = find_subclass(hwnd);
    if (node != NULL) {
        node->dd = dd;
        dd->subclassed_hwnd = hwnd;
        return;
    }

    node = (G9DDSubclass *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                       (DWORD)sizeof(G9DDSubclass));
    if (node == NULL) {
        return;
    }
    node->hwnd = hwnd;
    node->dd = dd;
    node->next = g_subclasses;
    g_subclasses = node;

    prev = dd_set_wndproc(hwnd, dd_focus_wndproc);
    if (prev == NULL || prev == dd_focus_wndproc) {
        unlink_subclass(node);
        GlobalFree(node);
        return;
    }
    node->orig_proc = prev;
    dd->subclassed_hwnd = hwnd;
}

static void dd_subclass_remove(G9DirectDraw7 *dd) {
    HWND hwnd = dd->subclassed_hwnd;
    G9DDSubclass *node;

    if (hwnd == NULL) {
        return;
    }
    dd->subclassed_hwnd = NULL;
    node = find_subclass(hwnd);
    if (node == NULL) {
        return;
    }
    if (node->dd == dd) {
        node->dd = NULL;
    }
    if (!IsWindow(hwnd)) {
        unlink_subclass(node);
        GlobalFree(node);
    } else if (dd_get_wndproc(hwnd) == dd_focus_wndproc) {
        (void)dd_set_wndproc(hwnd, node->orig_proc);
        unlink_subclass(node);
        GlobalFree(node);
    }
}

static void dd_refresh_focus_state(G9DirectDraw7 *dd) {
    if (dd == NULL) {
        return;
    }
    if (dd->gpu_release_pending != 0u &&
        (dd->gpu_thread == 0u || GetCurrentThreadId() == dd->gpu_thread)) {
        dd_suspend_gpu(dd);
    }
    if (dd_is_exclusive(dd)) {
        HWND fw = dd_effective_focus_hwnd(dd);
        HWND fg;

        if (fw == NULL || !IsWindow(fw)) {
            if (dd->focus_lost == 0u) {
                dd_handle_focus_loss(dd, 0);
            }
            return;
        }
        if (IsIconic(fw)) {
            if (dd->focus_lost == 0u) {
                dd_handle_focus_loss(dd, 0);
            }
            return;
        }
        fg = GetForegroundWindow();
        if (hwnd_belongs_to_dd(dd, fg) && IsWindowVisible(fw)) {
            dd->focus_observed = 1u;
            if (dd->focus_lost != 0u && g_excl_dd == dd) {
                dd_handle_focus_gain(dd);
            }
        } else if (dd->focus_observed != 0u && fg != NULL && !hwnd_belongs_to_dd(dd, fg)) {
            if (dd->focus_lost == 0u) {
                dd_handle_focus_loss(dd, 0);
            }
        }
    } else if (dd->primary != NULL && dd->desktop_w != 0u && dd->in_cds == 0u &&
               (g_excl_dd == NULL || g_excl_dd->cds_changed == 0u)) {
        int sx = GetSystemMetrics(SM_CXSCREEN);
        int sy = GetSystemMetrics(SM_CYSCREEN);
        DWORD bpp = get_desktop_bpp();
        if (sx > 0 && sy > 0 &&
            ((DWORD)sx != dd->desktop_w || (DWORD)sy != dd->desktop_h ||
             bpp != dd->desktop_bpp)) {
            dd->wrong_mode = 1u;
            dd->primary->lost = 1u;
        }
    }
}

static HRESULT dd_resume_from_gdi(G9DirectDraw7 *dd) {
    if (dd->gdi_flipped == 0u) {
        return DD_OK;
    }
    if (dd->active_d3d != NULL && dd->d3d_gpu_suspended != 0u) {
        HRESULT hr = dd_resume_d3d_gpu(dd);
        if (FAILED(hr)) {
            return hr;
        }
    } else if (dd->active_d3d == NULL && dd->primary != NULL &&
               dd->gpu_owner == G9DD_GPU_NONE) {
        if (g_gpu_dd != NULL && g_gpu_dd != dd) {
            HRESULT hr = yield_windowed_primary(g_gpu_dd);
            if (FAILED(hr)) {
                return hr;
            }
        }
        if (!g9_begin((unsigned)dd->primary->w, (unsigned)dd->primary->h)) {
            return DDERR_NODIRECTDRAWHW;
        }
        dd->gpu_owner = G9DD_GPU_PRIMARY;
        dd->gpu_thread = GetCurrentThreadId();
        dd->gpu_release_pending = 0u;
        dd->primary->staging_valid = 0u;
        g_gpu_dd = dd;
    }
    dd->gdi_flipped = 0u;
    if (dd_is_exclusive(dd) && dd->focus_lost == 0u &&
        (dd->coop_flags & DDSCL_NOWINDOWCHANGES) == 0u &&
        dd->hwnd != NULL && IsWindow(dd->hwnd) && IsWindowVisible(dd->hwnd)) {
        dd->in_wnd_change = 1u;
        (void)SetWindowPos(dd->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                           (UINT)(SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        dd->in_wnd_change = 0u;
    }
    return DD_OK;
}

static void dd_restore_mode_internal(G9DirectDraw7 *dd, int mark_lost) {
    int had_mode = (dd->mode_set != 0u || dd->cds_changed != 0u ||
                    dd->saved_wnd_valid != 0u) ? 1 : 0;

    dd->mode_set = 0u;
    dd->mode_w = 0u;
    dd->mode_h = 0u;
    dd->mode_refresh = 0u;
    dd->gdi_flipped = 0u;

    if (had_mode || (mark_lost && dd_is_exclusive(dd))) {
        dd_suspend_gpu(dd);
        if (mark_lost && dd->primary != NULL) {
            dd_mark_vidmem_surfaces_lost(dd);
        }
    }
    dd_restore_cds_mode(dd);
    dd_restore_window_state(dd);
}

static HWND primary_target_hwnd(const G9DDSurface7 *surf) {
    if (surf->clipper != NULL && surf->clipper->hwnd != NULL &&
        IsWindow(surf->clipper->hwnd)) {
        return surf->clipper->hwnd;
    }
    if (surf->dd->hwnd != NULL && IsWindow(surf->dd->hwnd)) {
        return surf->dd->hwnd;
    }
    return NULL;
}

static int present_primary_staging(G9DDSurface7 *surf) {
    HWND hwnd;
    HDC hdc;
    BITMAPINFO bmi;
    int lines;

    if (!surf->is_primary || surf->staging == NULL) {
        return 1;
    }
    hwnd = primary_target_hwnd(surf);
    if (hwnd == NULL || IsIconic(hwnd)) {
        return 1;
    }
    hdc = GetDC(hwnd);
    if (hdc == NULL) {
        return 0;
    }
    zero_bytes(&bmi, (DWORD)sizeof(bmi));
    bmi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)surf->w;
    bmi.bmiHeader.biHeight = -(LONG)surf->h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    lines = SetDIBitsToDevice(hdc, 0, 0, surf->w, surf->h,
                              0, 0, 0, surf->h,
                              surf->staging, &bmi, DIB_RGB_COLORS);
    GdiFlush();
    ReleaseDC(hwnd, hdc);
    return (lines == (int)surf->h) ? 1 : 0;
}

static int present_primary(G9DDSurface7 *surf) {
    G9DirectDraw7 *dd = surf->dd;
    HWND hwnd;
    int ok;

    if (!surf->is_primary) {
        return 1;
    }
    if (primary_uses_staging(surf)) {
        return present_primary_staging(surf);
    }
    if ((dd->coop_flags & DDSCL_FULLSCREEN) != 0u &&
        (dd->coop_flags & DDSCL_EXCLUSIVE) != 0u &&
        dd->gdi_flipped == 0u && dd->focus_lost == 0u) {
        /* Exclusive fullscreen presents directly to native G9R1 overlay if available,
         * falling back to the window HDC if G9_SHOW is not wired. */
        if (g9_present(NULL, 0, 0)) {
            return 1;
        }
    }

    hwnd = primary_target_hwnd(surf);
    if (hwnd == NULL) {
        return 1;
    }
    if (IsIconic(hwnd)) {
        return 1;
    }

    {
        HDC hdc = GetDC(hwnd);
        if (hdc == NULL) {
            return 0;
        }
        if (dd->gpu_owner == G9DD_GPU_D3D && dd->active_d3d != NULL &&
            dd->active_d3d->target == surf && dd->fn_d3d_present != NULL) {
            ok = SUCCEEDED(dd->fn_d3d_present(dd->active_d3d->inner, hdc, 0, 0)) ? 1 : 0;
        } else {
            ok = g9_present((void *)hdc, 0, 0);
        }
        GdiFlush();
        ReleaseDC(hwnd, hdc);
    }
    return ok;
}

static void get_default_primary_size(const G9DirectDraw7 *dd, DWORD *out_w, DWORD *out_h) {
    DWORD w = 0u;
    DWORD h = 0u;

    if (dd->mode_set != 0u) {
        *out_w = dd->mode_w;
        *out_h = dd->mode_h;
        return;
    }
    if (dd->hwnd != NULL && IsWindow(dd->hwnd)) {
        RECT cr;
        zero_bytes(&cr, (DWORD)sizeof(cr));
        if (GetClientRect(dd->hwnd, &cr) && cr.right > cr.left && cr.bottom > cr.top) {
            w = (DWORD)(cr.right - cr.left);
            h = (DWORD)(cr.bottom - cr.top);
        }
    }
    if (w == 0u || h == 0u) {
        int sx = GetSystemMetrics(SM_CXSCREEN);
        int sy = GetSystemMetrics(SM_CYSCREEN);
        w = (sx > 0) ? (DWORD)sx : 640u;
        h = (sy > 0) ? (DWORD)sy : 480u;
    }
    if (w > G9DD_MAX_FRAME_W) {
        w = G9DD_MAX_FRAME_W;
    }
    if (h > G9DD_MAX_FRAME_H) {
        h = G9DD_MAX_FRAME_H;
    }
    *out_w = w;
    *out_h = h;
}

static int valid_rect_in_bounds(const RECT *r, DWORD w, DWORD h) {
    if (r->left < 0 || r->top < 0 || r->left >= r->right || r->top >= r->bottom) {
        return 0;
    }
    if ((DWORD)r->right > w || (DWORD)r->bottom > h) {
        return 0;
    }
    return 1;
}

static void copy_ram_rect(
    DWORD *dst_base,
    DWORD dst_pitch_px,
    DWORD dx,
    DWORD dy,
    const DWORD *src_base,
    DWORD src_pitch_px,
    DWORD sx,
    DWORD sy,
    DWORD bw,
    DWORD bh,
    int force_opaque)
{
    int same = (dst_base == src_base);
    DWORD row, col;

    if (same && dy > sy) {
        for (row = bh; row > 0u; --row) {
            DWORD r = row - 1u;
            DWORD *d = dst_base + (dy + r) * dst_pitch_px + dx;
            const DWORD *s = src_base + (sy + r) * src_pitch_px + sx;
            for (col = 0u; col < bw; ++col) {
                d[col] = force_opaque ? opaque_xrgb(s[col]) : s[col];
            }
        }
    } else if (same && dy == sy && dx > sx) {
        for (row = 0u; row < bh; ++row) {
            DWORD *d = dst_base + (dy + row) * dst_pitch_px + dx;
            const DWORD *s = src_base + (sy + row) * src_pitch_px + sx;
            for (col = bw; col > 0u; --col) {
                d[col - 1u] = force_opaque ? opaque_xrgb(s[col - 1u]) : s[col - 1u];
            }
        }
    } else {
        for (row = 0u; row < bh; ++row) {
            DWORD *d = dst_base + (dy + row) * dst_pitch_px + dx;
            const DWORD *s = src_base + (sy + row) * src_pitch_px + sx;
            for (col = 0u; col < bw; ++col) {
                d[col] = force_opaque ? opaque_xrgb(s[col]) : s[col];
            }
        }
    }
}

static HRESULT execute_rect_copy(
    G9DDSurface7 *dst_surf,
    DWORD dx,
    DWORD dy,
    G9DDSurface7 *src_surf,
    DWORD sx,
    DWORD sy,
    DWORD bw,
    DWORD bh)
{
    if (bw == 0u || bh == 0u) {
        return DD_OK;
    }
    if ((dst_surf->caps.dwCaps | src_surf->caps.dwCaps) & DDSCAPS_ZBUFFER)
        return DDERR_NOZBUFFERHW;
    if (!surf_same_rgb_order(dst_surf, src_surf)) {
        return DDERR_NOCOLORCONVHW;
    }

    if (surf_is_active_offscreen_d3d(src_surf)) {
        if (src_surf->dd->active_d3d->in_scene != 0u) {
            return DDERR_SURFACEBUSY;
        }
        if (!sync_offscreen_d3d_readback(src_surf)) {
            return DDERR_GENERIC;
        }
    }

    if (dst_surf->is_primary) {
        if (primary_blocked_by_scene(dst_surf)) {
            return DDERR_SURFACEBUSY;
        }
        if (src_surf->is_primary && primary_blocked_by_scene(src_surf)) {
            return DDERR_SURFACEBUSY;
        }
        if (primary_owns_direct_gpu(dst_surf)) {
            if (primary_owns_direct_gpu(src_surf)) {
                /* Primary -> Primary: read source rect to temp RAM, then tiled g9_blit. */
                DWORD *tmp = (DWORD *)GlobalAlloc(GMEM_FIXED, bw * bh * (DWORD)sizeof(DWORD));
                int ok;
                if (tmp == NULL) {
                    return DDERR_OUTOFMEMORY;
                }
                if (!gpu_read_rect(src_surf, sx, sy, bw, bh, tmp, bw, 0u, 0u)) {
                    GlobalFree(tmp);
                    return DDERR_GENERIC;
                }
                ok = gpu_blit_tiled(dx, dy, bw, bh, tmp, bw);
                GlobalFree(tmp);
                if (!ok) {
                    return DDERR_GENERIC;
                }
            } else {
                /* Offscreen -> Primary: tiled g9_blit (backend forces opaque 0xFF). */
                const DWORD *base = src_surf->is_primary ? src_surf->staging : src_surf->pixels;
                const DWORD *src_tl = base + sy * src_surf->w + sx;
                if (!gpu_blit_tiled(dx, dy, bw, bh, src_tl, src_surf->w)) {
                    return DDERR_GENERIC;
                }
            }
            dst_surf->has_gpu_content = 1u;
            dst_surf->staging_dirty = 1u;
            if (!present_primary(dst_surf)) {
                return DDERR_GENERIC;
            }
            return DD_OK;
        }
        if (primary_uses_staging(dst_surf)) {
            G9DirectDraw7 *dd = dst_surf->dd;
            if (primary_owns_direct_gpu(src_surf)) {
                if (!gpu_read_rect(src_surf, sx, sy, bw, bh,
                                   dst_surf->staging, dst_surf->w, dx, dy)) {
                    return DDERR_GENERIC;
                }
            } else {
                const DWORD *base = src_surf->is_primary ? src_surf->staging : src_surf->pixels;
                copy_ram_rect(dst_surf->staging, dst_surf->w, dx, dy,
                              base, src_surf->w, sx, sy, bw, bh, 1);
            }
            dst_surf->staging_valid = 1u;
            /* Fullscreen flip/blit of the active D3D7 target can present directly
             * via native G9R1 overlay without copying back through GDI. */
            if ((dd->coop_flags & (DDSCL_FULLSCREEN | DDSCL_EXCLUSIVE)) ==
                (DDSCL_FULLSCREEN | DDSCL_EXCLUSIVE) &&
                dd->gdi_flipped == 0u && dd->focus_lost == 0u &&
                dd->d3d_gpu_suspended == 0u &&
                dd->active_d3d != NULL && dd->active_d3d->target == src_surf &&
                dd->active_d3d->in_scene == 0u &&
                dx == 0u && dy == 0u && sx == 0u && sy == 0u &&
                bw == dst_surf->w && bh == dst_surf->h &&
                bw == src_surf->w && bh == src_surf->h) {
                if (g9_present(NULL, 0, 0)) {
                    return DD_OK;
                }
            }
            if (!present_primary_staging(dst_surf)) {
                return DDERR_GENERIC;
            }
            return DD_OK;
        }
        return DDERR_SURFACEBUSY;
    }

    /* Destination is an offscreen / backbuffer / texture surface in RAM. */
    if (surf_is_active_offscreen_d3d(dst_surf) &&
        dst_surf->dd->active_d3d->in_scene != 0u) {
        return DDERR_SURFACEBUSY;
    }

    if (src_surf->is_primary) {
        if (primary_blocked_by_scene(src_surf)) {
            return DDERR_SURFACEBUSY;
        }
        if (primary_owns_direct_gpu(src_surf)) {
            if (!gpu_read_rect(src_surf, sx, sy, bw, bh,
                               dst_surf->pixels, dst_surf->w, dx, dy)) {
                return DDERR_GENERIC;
            }
        } else if (primary_uses_staging(src_surf)) {
            copy_ram_rect(dst_surf->pixels, dst_surf->w, dx, dy,
                          src_surf->staging, src_surf->w, sx, sy, bw, bh,
                          !surf_has_alpha(dst_surf));
        } else {
            return DDERR_SURFACEBUSY;
        }
    } else {
        int force_opaque = (!surf_has_alpha(dst_surf) || !surf_has_alpha(src_surf)) ? 1 : 0;
        copy_ram_rect(dst_surf->pixels, dst_surf->w, dx, dy,
                      src_surf->pixels, src_surf->w, sx, sy, bw, bh,
                      force_opaque);
    }

    if (surf_is_active_offscreen_d3d(dst_surf)) {
        const DWORD *dst_tl = dst_surf->pixels + dy * dst_surf->w + dx;
        if (!gpu_blit_tiled(dx, dy, bw, bh, dst_tl, dst_surf->w)) {
            return DDERR_GENERIC;
        }
    }
    return DD_OK;
}

/* =========================================================================
 * IDirectDrawClipper (9 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE clip_QueryInterface(
    IDirectDrawClipper *This,
    REFIID riid,
    void **ppvObject)
{
    G9DDClipper *clip;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    clip = clipper_from_iface(This);
    if (clip == NULL || riid == NULL) {
        return E_INVALIDARG;
    }

    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirectdrawclipper)) {
        atomic_add_u32(&clip->refcount, 1);
        *ppvObject = &clip->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE clip_AddRef(IDirectDrawClipper *This) {
    G9DDClipper *clip = clipper_from_iface(This);
    if (clip == NULL) {
        return 0u;
    }
    return atomic_add_u32(&clip->refcount, 1);
}

static ULONG STDMETHODCALLTYPE clip_Release(IDirectDrawClipper *This) {
    G9DDClipper *clip = clipper_from_iface(This);
    ULONG remaining;

    if (clip == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&clip->refcount, -1);
    if (remaining == 0u) {
        list_remove_clipper(clip);
        clip->magic = 0u;
        GlobalFree(clip);
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE clip_GetClipList(
    IDirectDrawClipper *This,
    LPRECT lpRect,
    LPRGNDATA lpClipList,
    LPDWORD lpdwSize)
{
    G9DDClipper *clip = clipper_from_iface(This);
    (void)lpRect; (void)lpClipList; (void)lpdwSize;
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE clip_GetHWnd(IDirectDrawClipper *This, HWND *lphWnd) {
    G9DDClipper *clip = clipper_from_iface(This);
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lphWnd == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lphWnd = clip->hwnd;
    if (clip->hwnd == NULL) {
        return DDERR_NOHWND;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE clip_Initialize(
    IDirectDrawClipper *This,
    LPDIRECTDRAW lpDD,
    DWORD dwFlags)
{
    G9DDClipper *clip = clipper_from_iface(This);
    (void)lpDD; (void)dwFlags;
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE clip_IsClipListChanged(
    IDirectDrawClipper *This,
    WINBOOL *lpbChanged)
{
    G9DDClipper *clip = clipper_from_iface(This);
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpbChanged == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lpbChanged = FALSE;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE clip_SetClipList(
    IDirectDrawClipper *This,
    LPRGNDATA lpClipList,
    DWORD dwFlags)
{
    G9DDClipper *clip = clipper_from_iface(This);
    (void)lpClipList; (void)dwFlags;
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (clip->hwnd != NULL) {
        return DDERR_CLIPPERISUSINGHWND;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE clip_SetHWnd(
    IDirectDrawClipper *This,
    DWORD dwFlags,
    HWND hWnd)
{
    G9DDClipper *clip = clipper_from_iface(This);
    if (clip == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (dwFlags != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (hWnd != NULL && !IsWindow(hWnd)) {
        return DDERR_INVALIDPARAMS;
    }
    clip->hwnd = hWnd;
    return DD_OK;
}

static const IDirectDrawClipperVtbl g_clip_vtbl = {
    clip_QueryInterface,
    clip_AddRef,
    clip_Release,
    clip_GetClipList,
    clip_GetHWnd,
    clip_Initialize,
    clip_IsClipListChanged,
    clip_SetClipList,
    clip_SetHWnd
};

static HRESULT create_clipper_obj(
    DWORD dwFlags,
    LPDIRECTDRAWCLIPPER *lplpDDClipper,
    IUnknown *pUnkOuter)
{
    G9DDClipper *clip;

    if (lplpDDClipper == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lplpDDClipper = NULL;

    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (dwFlags != 0u) {
        return DDERR_INVALIDPARAMS;
    }

    clip = (G9DDClipper *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)sizeof(G9DDClipper));
    if (clip == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    clip->iface.lpVtbl = (IDirectDrawClipperVtbl *)&g_clip_vtbl;
    clip->magic = G9DD_MAGIC_CLIP;
    clip->refcount = 1;
    clip->hwnd = NULL;
    list_add_clipper(clip);

    *lplpDDClipper = &clip->iface;
    return DD_OK;
}

/* =========================================================================
 * IDirectDrawSurface7 (49 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE surf_QueryInterface(
    IDirectDrawSurface7 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DDSurface7 *surf;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    surf = surface_from_iface(This);
    if (surf == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &surf_iid1)) {
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->v1;
        return S_OK;
    }
    if (guid_equal(riid, &surf_iid2)) {
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->v2;
        return S_OK;
    }
    if (guid_equal(riid, &surf_iid3)) {
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->v3;
        return S_OK;
    }
    if (guid_equal(riid, &surf_iid4)) {
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->v4;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirect3dtexture2)) {
        if ((surf->caps.dwCaps & DDSCAPS_TEXTURE) == 0u) {
            return E_NOINTERFACE;
        }
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->tex2;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirectdrawsurface7)) {
        atomic_add_u32(&surf->refcount, 1);
        *ppvObject = &surf->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE surf_AddRef(IDirectDrawSurface7 *This) {
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return 0u;
    }
    return atomic_add_u32(&surf->refcount, 1);
}

static void close_texture_dc(G9DDSurface7 *surf)
{
    if (surf->texture_dc) {
        if (surf->old_bitmap) SelectObject(surf->texture_dc, surf->old_bitmap);
        DeleteDC(surf->texture_dc);
    }
    if (surf->bitmap) DeleteObject(surf->bitmap);
    surf->texture_dc = NULL;
    surf->bitmap = NULL;
    surf->old_bitmap = NULL;
    surf->dib = NULL;
}

static ULONG STDMETHODCALLTYPE surf_Release(IDirectDrawSurface7 *This) {
    G9DDSurface7 *surf = surface_from_iface(This);
    ULONG remaining;

    if (surf == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&surf->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = surf->dd;
        G9DDClipper *clip = surf->clipper;
        G9DDSurface7 *chain_bbs[G9DD_MAX_BACKBUFFERS];
        DWORD bb_count = 0u;
        DWORD i;

        list_remove_surface(surf);
        if (surf->mip_next)
            IDirectDrawSurface7_Release(&surf->mip_next->iface);
        close_texture_dc(surf);
        if (surf->packed) GlobalFree(surf->packed);
        if (surf->depth) {
            surf->depth->depth_target = NULL;
            IDirectDrawSurface7_Release(&surf->depth->iface);
            surf->depth = NULL;
        }
        surf->locked = 0u;
        surf->clipper = NULL;

        if (surf->is_primary && surf->backbuffer_count > 0u) {
            bb_count = surf->backbuffer_count;
            if (bb_count > G9DD_MAX_BACKBUFFERS) {
                bb_count = G9DD_MAX_BACKBUFFERS;
            }
            for (i = 0u; i < bb_count; ++i) {
                chain_bbs[i] = surf->flip_chain[1u + i];
                surf->flip_chain[1u + i] = NULL;
                if (chain_bbs[i] != NULL) {
                    chain_bbs[i]->flip_primary = NULL;
                    chain_bbs[i]->flip_index = 0u;
                }
            }
            surf->backbuffer_count = 0u;
            surf->flip_chain[0] = NULL;
        }
        surf->flip_primary = NULL;

        if (clip != NULL) {
            IDirectDrawClipper_Release(&clip->iface);
        }
        for (i = 0u; i < bb_count; ++i) {
            if (chain_bbs[i] != NULL) {
                IDirectDrawSurface7_Release(&chain_bbs[i]->iface);
            }
        }
        if (surf->is_primary) {
            if (dd->primary == surf) {
                dd->primary = NULL;
            }
            if (dd->gpu_owner == G9DD_GPU_PRIMARY) {
                g9_end();
                dd->gpu_owner = G9DD_GPU_NONE;
                dd->gpu_thread = 0u;
                dd->gpu_release_pending = 0u;
                if (g_gpu_dd == dd) {
                    g_gpu_dd = NULL;
                }
            }
            if (surf->staging != NULL) {
                GlobalFree(surf->staging);
                surf->staging = NULL;
            }
        } else if (surf->pixels != NULL) {
            GlobalFree(surf->pixels);
            surf->pixels = NULL;
        }

        surf->magic = 0u;
        GlobalFree(surf);

        if (dd != NULL) {
            IDirectDraw7_Release(&dd->iface);
        }
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE surf_AddAttachedSurface(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWSURFACE7 lpDDSAttachedSurface)
{
    G9DDSurface7 *rt = surface_from_iface(This);
    G9DDSurface7 *z = surface_from_iface(lpDDSAttachedSurface);
    if (!rt) return DDERR_INVALIDOBJECT;
    if (!z) return DDERR_INVALIDPARAMS;
    if (!(z->caps.dwCaps & DDSCAPS_ZBUFFER)) return DDERR_UNSUPPORTED;
    if (rt->dd != z->dd || (rt->caps.dwCaps & DDSCAPS_ZBUFFER) != 0u ||
        !(rt->caps.dwCaps & DDSCAPS_3DDEVICE) ||
        rt->w != z->w || rt->h != z->h)
        return DDERR_CANNOTATTACHSURFACE;
    if (rt->depth || z->depth_target) return DDERR_SURFACEALREADYATTACHED;
    /* The DX7 framework creates the device first, then attaches D16
     * and reselects this target. The device already owns its Z plane. */
    if (rt->locked || (rt->dd->active_d3d && rt->dd->active_d3d->target == rt &&
                       rt->dd->active_d3d->in_scene))
        return DDERR_SURFACEBUSY;
    IDirectDrawSurface7_AddRef(&z->iface);
    z->depth_target = rt;
    rt->depth = z;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_AddOverlayDirtyRect(
    IDirectDrawSurface7 *This,
    LPRECT lpRect)
{
    (void)This; (void)lpRect;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_Blt(
    IDirectDrawSurface7 *This,
    LPRECT lpDestRect,
    LPDIRECTDRAWSURFACE7 lpDDSrcSurface,
    LPRECT lpSrcRect,
    DWORD dwFlags,
    LPDDBLTFX lpDDBltFx)
{
    const DWORD sync_flags = (DWORD)(DDBLT_WAIT | DDBLT_DONOTWAIT | DDBLT_ASYNC);
    const DWORD ckey_flags = (DWORD)(DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE |
                                     DDBLT_KEYDEST | DDBLT_KEYDESTOVERRIDE);
    const DWORD alpha_flags = (DWORD)(DDBLT_ALPHADEST | DDBLT_ALPHADESTCONSTOVERRIDE |
                                      DDBLT_ALPHADESTNEG | DDBLT_ALPHADESTSURFACEOVERRIDE |
                                      DDBLT_ALPHAEDGEBLEND | DDBLT_ALPHASRC |
                                      DDBLT_ALPHASRCCONSTOVERRIDE | DDBLT_ALPHASRCNEG |
                                      DDBLT_ALPHASRCSURFACEOVERRIDE);
    const DWORD z_flags = (DWORD)(DDBLT_ZBUFFER | DDBLT_ZBUFFERDESTCONSTOVERRIDE |
                                  DDBLT_ZBUFFERDESTOVERRIDE | DDBLT_ZBUFFERSRCCONSTOVERRIDE |
                                  DDBLT_ZBUFFERSRCOVERRIDE | DDBLT_DEPTHFILL);
    G9DDSurface7 *dst_surf = surface_from_iface(This);
    RECT dst;
    int has_hwnd_clip;

    if (dst_surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dst_surf->dd);
    if (dst_surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (dst_surf->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }

    if (dst_surf->caps.dwCaps & DDSCAPS_ZBUFFER) return DDERR_NOZBUFFERHW;
    if ((dwFlags & ckey_flags) != 0u) {
        return DDERR_NOCOLORKEYHW;
    }
    if ((dwFlags & alpha_flags) != 0u) {
        return DDERR_NOALPHAHW;
    }
    if ((dwFlags & z_flags) != 0u) {
        return DDERR_NOZBUFFERHW;
    }
    if ((dwFlags & (DDBLT_DDFX | DDBLT_DDROPS | DDBLT_ROTATIONANGLE)) != 0u) {
        return DDERR_UNSUPPORTED;
    }

    has_hwnd_clip = (dst_surf->is_primary &&
                     dst_surf->clipper != NULL &&
                     dst_surf->clipper->hwnd != NULL &&
                     IsWindow(dst_surf->clipper->hwnd));

    /* Mode 1: Solid color fill (DDBLT_COLORFILL). */
    if ((dwFlags & DDBLT_COLORFILL) != 0u) {
        DWORD allowed = sync_flags | DDBLT_COLORFILL;
        DWORD fill_color;
        DWORD dx, dy, bw, bh;

        if ((dwFlags & ~allowed) != 0u) {
            return DDERR_UNSUPPORTED;
        }
        if (lpDDBltFx == NULL || lpDDBltFx->dwSize != (DWORD)sizeof(DDBLTFX)) {
            return DDERR_INVALIDPARAMS;
        }

        if (lpDestRect == NULL) {
            dst.left = 0;
            dst.top = 0;
            dst.right = (LONG)dst_surf->w;
            dst.bottom = (LONG)dst_surf->h;
        } else {
            if (lpDestRect->left >= lpDestRect->right ||
                lpDestRect->top >= lpDestRect->bottom) {
                return DDERR_INVALIDRECT;
            }
            dst.left = lpDestRect->left;
            dst.top = lpDestRect->top;
            dst.right = lpDestRect->right;
            dst.bottom = lpDestRect->bottom;
            if (has_hwnd_clip) {
                POINT org;
                org.x = 0;
                org.y = 0;
                ClientToScreen(dst_surf->clipper->hwnd, &org);
                /* Disjointness check avoids signed overflow on extreme coords. */
                if (dst.right <= org.x || dst.bottom <= org.y ||
                    dst.left >= org.x + (LONG)dst_surf->w ||
                    dst.top >= org.y + (LONG)dst_surf->h) {
                    return DD_OK;
                }
                dst.left = (dst.left < org.x) ? 0 : (dst.left - org.x);
                dst.top = (dst.top < org.y) ? 0 : (dst.top - org.y);
                dst.right = (dst.right > org.x + (LONG)dst_surf->w)
                    ? (LONG)dst_surf->w : (dst.right - org.x);
                dst.bottom = (dst.bottom > org.y + (LONG)dst_surf->h)
                    ? (LONG)dst_surf->h : (dst.bottom - org.y);
                if (dst.left >= dst.right || dst.top >= dst.bottom) {
                    return DD_OK;
                }
            } else if (!valid_rect_in_bounds(&dst, dst_surf->w, dst_surf->h)) {
                return DDERR_INVALIDRECT;
            }
        }

        fill_color = surf_has_alpha(dst_surf)
            ? lpDDBltFx->dwFillColor : opaque_xrgb(lpDDBltFx->dwFillColor);
        if (g9_is565(&dst_surf->pf)) fill_color = g9_unpack565(fill_color);
        dx = (DWORD)dst.left;
        dy = (DWORD)dst.top;
        bw = (DWORD)(dst.right - dst.left);
        bh = (DWORD)(dst.bottom - dst.top);

        if (dst_surf->is_primary) {
            if (primary_blocked_by_scene(dst_surf)) {
                return DDERR_SURFACEBUSY;
            }
            if (primary_owns_direct_gpu(dst_surf)) {
                if (!gpu_fill_rect(dx, dy, bw, bh, fill_color)) {
                    return DDERR_GENERIC;
                }
                dst_surf->has_gpu_content = 1u;
                dst_surf->staging_dirty = 1u;
                if (!present_primary(dst_surf)) {
                    return DDERR_GENERIC;
                }
            } else if (primary_uses_staging(dst_surf)) {
                DWORD row, col;
                for (row = 0u; row < bh; ++row) {
                    DWORD *line = dst_surf->staging + (dy + row) * dst_surf->w + dx;
                    for (col = 0u; col < bw; ++col) {
                        line[col] = fill_color;
                    }
                }
                dst_surf->staging_valid = 1u;
                if (!present_primary_staging(dst_surf)) {
                    return DDERR_GENERIC;
                }
            } else {
                return DDERR_SURFACEBUSY;
            }
        } else {
            DWORD row, col;
            if (surf_is_active_offscreen_d3d(dst_surf) &&
                dst_surf->dd->active_d3d->in_scene != 0u) {
                return DDERR_SURFACEBUSY;
            }
            for (row = 0u; row < bh; ++row) {
                DWORD *line = dst_surf->pixels + (dy + row) * dst_surf->w + dx;
                for (col = 0u; col < bw; ++col) {
                    line[col] = fill_color;
                }
            }
            if (surf_is_active_offscreen_d3d(dst_surf)) {
                if (!gpu_fill_rect(dx, dy, bw, bh, fill_color)) {
                    return DDERR_GENERIC;
                }
            }
        }
        return DD_OK;
    }

    /* Mode 2: 1:1 rectangle copy (standard copy or DDBLT_ROP with SRCCOPY). */
    {
        DWORD allowed = sync_flags | DDBLT_ROP;
        G9DDSurface7 *src_surf;
        RECT src;
        DWORD src_w, src_h, dst_w, dst_h;

        if ((dwFlags & ~allowed) != 0u) {
            return DDERR_UNSUPPORTED;
        }
        if ((dwFlags & DDBLT_ROP) != 0u) {
            if (lpDDBltFx == NULL || lpDDBltFx->dwSize != (DWORD)sizeof(DDBLTFX)) {
                return DDERR_INVALIDPARAMS;
            }
            if (lpDDBltFx->dwROP != SRCCOPY) {
                return DDERR_NORASTEROPHW;
            }
        }

        src_surf = surface_from_iface(lpDDSrcSurface);
        if (src_surf == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        if (src_surf->dd != dst_surf->dd) {
            dd_refresh_focus_state(src_surf->dd);
        }
        if (src_surf->lost != 0u) {
            return DDERR_SURFACELOST;
        }
        if (src_surf->locked != 0u) {
            return DDERR_SURFACEBUSY;
        }

        if (lpSrcRect == NULL) {
            src.left = 0;
            src.top = 0;
            src.right = (LONG)src_surf->w;
            src.bottom = (LONG)src_surf->h;
        } else {
            src.left = lpSrcRect->left;
            src.top = lpSrcRect->top;
            src.right = lpSrcRect->right;
            src.bottom = lpSrcRect->bottom;
            if (!valid_rect_in_bounds(&src, src_surf->w, src_surf->h)) {
                return DDERR_INVALIDRECT;
            }
        }

        if (lpDestRect == NULL) {
            dst.left = 0;
            dst.top = 0;
            dst.right = (LONG)dst_surf->w;
            dst.bottom = (LONG)dst_surf->h;
        } else {
            if (lpDestRect->left >= lpDestRect->right ||
                lpDestRect->top >= lpDestRect->bottom) {
                return DDERR_INVALIDRECT;
            }
            dst.left = lpDestRect->left;
            dst.top = lpDestRect->top;
            dst.right = lpDestRect->right;
            dst.bottom = lpDestRect->bottom;
        }

        src_w = (DWORD)src.right - (DWORD)src.left;
        src_h = (DWORD)src.bottom - (DWORD)src.top;
        dst_w = (DWORD)dst.right - (DWORD)dst.left;
        dst_h = (DWORD)dst.bottom - (DWORD)dst.top;
        if (dst_w != src_w || dst_h != src_h) {
            return DDERR_NOSTRETCHHW;
        }

        if (lpDestRect != NULL && has_hwnd_clip) {
            POINT org;
            org.x = 0;
            org.y = 0;
            ClientToScreen(dst_surf->clipper->hwnd, &org);
            if (dst.right <= org.x || dst.bottom <= org.y ||
                dst.left >= org.x + (LONG)dst_surf->w ||
                dst.top >= org.y + (LONG)dst_surf->h) {
                return DD_OK;
            }
            if (dst.left < org.x) {
                src.left += (LONG)((DWORD)org.x - (DWORD)dst.left);
                dst.left = 0;
            } else {
                dst.left -= org.x;
            }
            if (dst.top < org.y) {
                src.top += (LONG)((DWORD)org.y - (DWORD)dst.top);
                dst.top = 0;
            } else {
                dst.top -= org.y;
            }
            if (dst.right > org.x + (LONG)dst_surf->w) {
                src.right -= (LONG)((DWORD)dst.right - (DWORD)(org.x + (LONG)dst_surf->w));
                dst.right = (LONG)dst_surf->w;
            } else {
                dst.right -= org.x;
            }
            if (dst.bottom > org.y + (LONG)dst_surf->h) {
                src.bottom -= (LONG)((DWORD)dst.bottom - (DWORD)(org.y + (LONG)dst_surf->h));
                dst.bottom = (LONG)dst_surf->h;
            } else {
                dst.bottom -= org.y;
            }
            if (dst.left >= dst.right || dst.top >= dst.bottom) {
                return DD_OK;
            }
        } else if (!valid_rect_in_bounds(&dst, dst_surf->w, dst_surf->h)) {
            return DDERR_INVALIDRECT;
        }

        return execute_rect_copy(
            dst_surf, (DWORD)dst.left, (DWORD)dst.top,
            src_surf, (DWORD)src.left, (DWORD)src.top,
            (DWORD)(dst.right - dst.left), (DWORD)(dst.bottom - dst.top));
    }
}

static HRESULT STDMETHODCALLTYPE surf_BltBatch(
    IDirectDrawSurface7 *This,
    LPDDBLTBATCH lpDDBltBatch,
    DWORD dwCount,
    DWORD dwFlags)
{
    (void)This; (void)lpDDBltBatch; (void)dwCount; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_BltFast(
    IDirectDrawSurface7 *This,
    DWORD dwX,
    DWORD dwY,
    LPDIRECTDRAWSURFACE7 lpDDSrcSurface,
    LPRECT lpSrcRect,
    DWORD dwTrans)
{
    G9DDSurface7 *dst_surf = surface_from_iface(This);
    G9DDSurface7 *src_surf;
    RECT src;
    DWORD bw, bh;
    DWORD mode;

    if (dst_surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dst_surf->dd);
    if (dst_surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (dst_surf->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }
    if (dst_surf->clipper != NULL) {
        return DDERR_BLTFASTCANTCLIP;
    }

    if ((dwTrans & (DDBLTFAST_SRCCOLORKEY | DDBLTFAST_DESTCOLORKEY)) != 0u) {
        return DDERR_NOCOLORKEYHW;
    }
    mode = dwTrans & ~(DWORD)(DDBLTFAST_WAIT | DDBLTFAST_DONOTWAIT);
    if (mode != DDBLTFAST_NOCOLORKEY) {
        return DDERR_INVALIDPARAMS;
    }

    src_surf = surface_from_iface(lpDDSrcSurface);
    if (src_surf == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (src_surf->dd != dst_surf->dd) {
        dd_refresh_focus_state(src_surf->dd);
    }
    if (src_surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (src_surf->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }

    if (lpSrcRect == NULL) {
        src.left = 0;
        src.top = 0;
        src.right = (LONG)src_surf->w;
        src.bottom = (LONG)src_surf->h;
    } else {
        src.left = lpSrcRect->left;
        src.top = lpSrcRect->top;
        src.right = lpSrcRect->right;
        src.bottom = lpSrcRect->bottom;
        if (!valid_rect_in_bounds(&src, src_surf->w, src_surf->h)) {
            return DDERR_INVALIDRECT;
        }
    }

    bw = (DWORD)(src.right - src.left);
    bh = (DWORD)(src.bottom - src.top);
    if (dwX > dst_surf->w || dwY > dst_surf->h ||
        bw > dst_surf->w - dwX || bh > dst_surf->h - dwY) {
        return DDERR_INVALIDRECT;
    }

    return execute_rect_copy(dst_surf, dwX, dwY,
                             src_surf, (DWORD)src.left, (DWORD)src.top,
                             bw, bh);
}

static G9DDSurface7 *flip_chain_next(const G9DDSurface7 *surf) {
    if (surf->is_primary && surf->backbuffer_count > 0u) {
        return surf->flip_chain[1];
    }
    if (surf->is_backbuffer && surf->flip_primary != NULL) {
        G9DDSurface7 *prim = surf->flip_primary;
        DWORD n = prim->backbuffer_count + 1u;
        if (n > 1u && surf->flip_index < n) {
            return prim->flip_chain[(surf->flip_index + 1u) % n];
        }
    }
    return NULL;
}

static DWORD collect_attached_surfaces(G9DDSurface7 *surf, G9DDSurface7 **out_list, DWORD cap) {
    DWORD count = 0u;
    G9DDSurface7 *next_flip = flip_chain_next(surf);

    if (surf->mip_next && count < cap) {
        IDirectDrawSurface7_AddRef(&surf->mip_next->iface);
        out_list[count++] = surf->mip_next;
    }
    if (next_flip != NULL && count < cap) {
        IDirectDrawSurface7_AddRef(&next_flip->iface);
        out_list[count++] = next_flip;
    }
    if (surf->depth != NULL && count < cap) {
        IDirectDrawSurface7_AddRef(&surf->depth->iface);
        out_list[count++] = surf->depth;
    }
    return count;
}

static void flip_chain_rotate_left(G9DDSurface7 *prim, DWORD steps) {
    DWORD n = prim->backbuffer_count + 1u;
    DWORD s, i;

    if (n <= 1u) {
        return;
    }
    steps %= n;
    for (s = 0u; s < steps; ++s) {
        DWORD *old_front = prim->staging;
        prim->staging = prim->flip_chain[1]->pixels;
        for (i = 1u; i + 1u < n; ++i) {
            prim->flip_chain[i]->pixels = prim->flip_chain[i + 1u]->pixels;
        }
        prim->flip_chain[n - 1u]->pixels = old_front;
        prim->gdi_surface_idx = (prim->gdi_surface_idx + n - 1u) % n;
    }
}

static void wait_vblank_edges(DWORD intervals) {
    DWORD e;
    if (intervals == 0u || g9_timing() == 0u) {
        return;
    }
    for (e = 0u; e < intervals; ++e) {
        DWORD start = GetTickCount();
        unsigned prev = g9_timing();
        unsigned i;
        if (prev == 0u) {
            return;
        }
        for (i = 0u; i < 1000000u && GetTickCount() - start < 50u; ++i) {
            unsigned t = g9_timing();
            if (t == 0u) {
                return;
            }
            if (((t ^ prev) & 65536u) != 0u && (t & 65536u) != 0u) {
                break;
            }
            prev = t;
        }
    }
}

static HRESULT STDMETHODCALLTYPE surf_DeleteAttachedSurface(
    IDirectDrawSurface7 *This,
    DWORD dwFlags,
    LPDIRECTDRAWSURFACE7 lpDDSAttachedSurface)
{
    G9DDSurface7 *rt = surface_from_iface(This);
    G9DDSurface7 *z = surface_from_iface(lpDDSAttachedSurface);
    if (!rt) return DDERR_INVALIDOBJECT;
    if (!z || dwFlags) return DDERR_INVALIDPARAMS;
    if (z->is_backbuffer && (z->flip_primary == rt ||
        (rt->is_backbuffer && rt->flip_primary != NULL && rt->flip_primary == z->flip_primary)))
        return DDERR_CANNOTDETACHSURFACE;
    if (rt->depth != z) return DDERR_SURFACENOTATTACHED;
    if (rt->locked || (rt->dd->active_d3d && rt->dd->active_d3d->target == rt))
        return DDERR_SURFACEBUSY;
    rt->depth = NULL;
    z->depth_target = NULL;
    IDirectDrawSurface7_Release(&z->iface);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_EnumAttachedSurfaces(
    IDirectDrawSurface7 *This,
    LPVOID lpContext,
    LPDDENUMSURFACESCALLBACK7 lpEnumSurfacesCallback)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    G9DDSurface7 *attached[2];
    DWORD count, i;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumSurfacesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    count = collect_attached_surfaces(surf, attached, 2u);
    for (i = 0u; i < count; ++i) {
        DDSURFACEDESC2 desc;
        fill_surface_desc(attached[i], &desc);
        if (lpEnumSurfacesCallback(&attached[i]->iface, &desc, lpContext) == DDENUMRET_CANCEL) {
            DWORD j;
            for (j = i + 1u; j < count; ++j) {
                IDirectDrawSurface7_Release(&attached[j]->iface);
            }
            break;
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_EnumOverlayZOrders(
    IDirectDrawSurface7 *This,
    DWORD dwFlags,
    LPVOID lpContext,
    LPDDENUMSURFACESCALLBACK7 lpfnCallback)
{
    (void)This; (void)dwFlags; (void)lpContext; (void)lpfnCallback;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_Flip(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWSURFACE7 lpDDSurfaceTargetOverride,
    DWORD dwFlags)
{
    const DWORD interval_mask = (DWORD)(DDFLIP_INTERVAL2 | DDFLIP_INTERVAL3 | DDFLIP_INTERVAL4);
    const DWORD allowed = (DWORD)(DDFLIP_WAIT | DDFLIP_NOVSYNC | DDFLIP_DONOTWAIT |
                                  interval_mask);
    G9DDSurface7 *surf = surface_from_iface(This);
    G9DirectDraw7 *dd;
    G9DDSurface7 *src_bb;
    DWORD target_idx = 1u;
    DWORD i, iv_flags;
    HRESULT hr;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd = surf->dd;
    dd_refresh_focus_state(dd);

    if (!surf->is_primary || surf->backbuffer_count == 0u) {
        return DDERR_NOTFLIPPABLE;
    }
    if ((dwFlags & (DDFLIP_EVEN | DDFLIP_ODD | DDFLIP_STEREO)) != 0u) {
        return DDERR_UNSUPPORTED;
    }
    if ((dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDFLIP_WAIT) != 0u && (dwFlags & DDFLIP_DONOTWAIT) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    iv_flags = dwFlags & interval_mask;
    if (iv_flags != 0u &&
        iv_flags != DDFLIP_INTERVAL2 &&
        iv_flags != DDFLIP_INTERVAL3 &&
        iv_flags != DDFLIP_INTERVAL4) {
        return DDERR_INVALIDPARAMS;
    }

    if (lpDDSurfaceTargetOverride != NULL) {
        G9DDSurface7 *ov = surface_from_iface(lpDDSurfaceTargetOverride);
        DWORD found = 0u;
        if (ov == NULL || ov == surf) {
            return DDERR_INVALIDPARAMS;
        }
        for (i = 1u; i <= surf->backbuffer_count; ++i) {
            if (surf->flip_chain[i] == ov) {
                target_idx = i;
                found = 1u;
                break;
            }
        }
        if (found == 0u) {
            return DDERR_INVALIDPARAMS;
        }
    }

    if (!dd_is_exclusive(dd) || g_excl_dd != dd) {
        return DDERR_NOEXCLUSIVEMODE;
    }
    if (dd->focus_lost != 0u) {
        dd_mark_vidmem_surfaces_lost(dd);
        return DDERR_SURFACELOST;
    }
    for (i = 0u; i <= surf->backbuffer_count; ++i) {
        if (surf->flip_chain[i] == NULL || surf->flip_chain[i]->lost != 0u) {
            return DDERR_SURFACELOST;
        }
    }
    for (i = 0u; i <= surf->backbuffer_count; ++i) {
        if (surf->flip_chain[i]->locked != 0u) {
            return DDERR_SURFACEBUSY;
        }
    }
    if (dd->active_d3d != NULL && dd->active_d3d->in_scene != 0u) {
        return DDERR_SURFACEBUSY;
    }

    if (dd->gdi_flipped != 0u) {
        hr = dd_resume_from_gdi(dd);
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (dd->cds_wanted != 0u && dd->mode_set != 0u &&
        dd->hwnd != NULL && IsWindowVisible(dd->hwnd)) {
        dd_try_cds_mode(dd, dd->mode_w, dd->mode_h, 32u, dd->mode_refresh);
    }

    src_bb = surf->flip_chain[target_idx];
    if (surf_is_active_offscreen_d3d(src_bb)) {
        if (!sync_offscreen_d3d_readback(src_bb)) {
            return DDERR_GENERIC;
        }
    }
    if (dd->gpu_owner == G9DD_GPU_PRIMARY && surf->staging_dirty != 0u) {
        if (!gpu_read_rect(surf, 0u, 0u, surf->w, surf->h,
                           surf->staging, surf->w, 0u, 0u)) {
            return DDERR_GENERIC;
        }
        surf->staging_dirty = 0u;
    }

    if ((dwFlags & (DDFLIP_NOVSYNC | DDFLIP_DONOTWAIT)) == 0u) {
        DWORD intervals = 1u;
        if (iv_flags == DDFLIP_INTERVAL2) intervals = 2u;
        else if (iv_flags == DDFLIP_INTERVAL3) intervals = 3u;
        else if (iv_flags == DDFLIP_INTERVAL4) intervals = 4u;
        wait_vblank_edges(intervals);
    }

    flip_chain_rotate_left(surf, target_idx);
    surf->staging_valid = (dd->gpu_owner == G9DD_GPU_PRIMARY) ? 0u : 1u;
    surf->staging_dirty = 0u;

    if (dd->active_d3d != NULL && dd->d3d_gpu_suspended == 0u &&
        dd->active_d3d->target == src_bb) {
        /* G9R1 s->pixels already holds the rendered frame from src_bb. */
        if (g9_present(NULL, 0, 0)) {
            return DD_OK;
        }
        return present_primary_staging(surf) ? DD_OK : DDERR_GENERIC;
    }
    if (dd->gpu_owner == G9DD_GPU_PRIMARY) {
        if (!gpu_blit_tiled(0u, 0u, surf->w, surf->h, surf->staging, surf->w)) {
            return DDERR_GENERIC;
        }
        surf->has_gpu_content = 1u;
        return present_primary(surf) ? DD_OK : DDERR_GENERIC;
    }
    if (dd->active_d3d != NULL && dd->d3d_gpu_suspended == 0u &&
        dd->active_d3d->target != NULL &&
        dd->active_d3d->target->w == surf->w && dd->active_d3d->target->h == surf->h) {
        if (!gpu_blit_tiled(0u, 0u, surf->w, surf->h, surf->staging, surf->w)) {
            return DDERR_GENERIC;
        }
        if (g9_present(NULL, 0, 0)) {
            return DD_OK;
        }
        return present_primary_staging(surf) ? DD_OK : DDERR_GENERIC;
    }
    return present_primary_staging(surf) ? DD_OK : DDERR_GENERIC;
}

static HRESULT STDMETHODCALLTYPE surf_GetAttachedSurface(
    IDirectDrawSurface7 *This,
    LPDDSCAPS2 lpDDSCaps,
    LPDIRECTDRAWSURFACE7 *lplpDDAttachedSurface)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    G9DDSurface7 *candidates[2];
    DWORD i;

    if (lplpDDAttachedSurface != NULL) {
        *lplpDDAttachedSurface = NULL;
    }
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDSCaps == NULL || lplpDDAttachedSurface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (surf->mip_next && lpDDSCaps->dwCaps && !lpDDSCaps->dwCaps3 && !lpDDSCaps->dwCaps4 &&
        (surf->mip_next->caps.dwCaps & lpDDSCaps->dwCaps) == lpDDSCaps->dwCaps &&
        (surf->mip_next->caps.dwCaps2 & lpDDSCaps->dwCaps2) == lpDDSCaps->dwCaps2) {
        IDirectDrawSurface7_AddRef(&surf->mip_next->iface);
        *lplpDDAttachedSurface = &surf->mip_next->iface;
        return DD_OK;
    }
    if (lpDDSCaps->dwCaps == 0u ||
        lpDDSCaps->dwCaps2 != 0u || lpDDSCaps->dwCaps3 != 0u || lpDDSCaps->dwCaps4 != 0u) {
        return DDERR_NOTFOUND;
    }

    candidates[0] = (lpDDSCaps->dwCaps & DDSCAPS_ZBUFFER) ? surf->depth : flip_chain_next(surf);
    candidates[1] = (lpDDSCaps->dwCaps & DDSCAPS_ZBUFFER) ? flip_chain_next(surf) : surf->depth;
    for (i = 0u; i < 2u; ++i) {
        G9DDSurface7 *attached = candidates[i];
        if (attached != NULL &&
            (attached->caps.dwCaps & lpDDSCaps->dwCaps) == lpDDSCaps->dwCaps) {
            IDirectDrawSurface7_AddRef(&attached->iface);
            *lplpDDAttachedSurface = &attached->iface;
            return DD_OK;
        }
    }
    return DDERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE surf_GetBltStatus(
    IDirectDrawSurface7 *This,
    DWORD dwFlags)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (dwFlags != DDGBS_CANBLT && dwFlags != DDGBS_ISBLTDONE) {
        return DDERR_INVALIDPARAMS;
    }
    dd_refresh_focus_state(surf->dd);
    if (surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetCaps(
    IDirectDrawSurface7 *This,
    LPDDSCAPS2 lpDDSCaps)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDSCaps == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(lpDDSCaps, &surf->caps, (DWORD)sizeof(DDSCAPS2));
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetClipper(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWCLIPPER *lplpDDClipper)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (lplpDDClipper != NULL) {
        *lplpDDClipper = NULL;
    }
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpDDClipper == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (surf->clipper == NULL) {
        return DDERR_NOCLIPPERATTACHED;
    }
    atomic_add_u32(&surf->clipper->refcount, 1);
    *lplpDDClipper = &surf->clipper->iface;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetColorKey(
    IDirectDrawSurface7 *This,
    DWORD dwFlags,
    LPDDCOLORKEY lpDDColorKey)
{
    (void)This; (void)dwFlags; (void)lpDDColorKey;
    return DDERR_NOCOLORKEY;
}

static HRESULT STDMETHODCALLTYPE surf_GetDC(IDirectDrawSurface7 *This, HDC *lphDC) {
    G9DDSurface7 *surf = surface_from_iface(This);
    BITMAPINFO bi;
    DWORD *src_base;

    if (!surf) return DDERR_INVALIDOBJECT;
    if (!lphDC) return DDERR_INVALIDPARAMS;
    *lphDC = NULL;
    dd_refresh_focus_state(surf->dd);
    if (surf->lost != 0u) return DDERR_SURFACELOST;
    if (surf->texture_dc != NULL) return DDERR_DCALREADYCREATED;
    if (surf->locked != 0u) return DDERR_SURFACEBUSY;
    if ((surf->caps.dwCaps & DDSCAPS_ZBUFFER) != 0u) return DDERR_UNSUPPORTED;
    if (!g9_is565(&surf->pf) && surf->pf.dwRBitMask != 0xff0000u)
        return DDERR_UNSUPPORTED;

    if (surf->is_primary) {
        if (primary_blocked_by_scene(surf)) return DDERR_SURFACEBUSY;
        if (surf->staging == NULL) return DDERR_CANTCREATEDC;
        if (primary_owns_direct_gpu(surf)) {
            if (surf->has_gpu_content != 0u &&
                !gpu_read_rect(surf, 0u, 0u, surf->w, surf->h,
                               surf->staging, surf->w, 0u, 0u)) {
                return DDERR_GENERIC;
            }
            surf->staging_dirty = 0u;
        } else if (!primary_uses_staging(surf)) {
            return DDERR_SURFACEBUSY;
        }
        src_base = surf->staging;
    } else {
        if (surf->pixels == NULL) return DDERR_UNSUPPORTED;
        if (surf_is_active_offscreen_d3d(surf)) {
            if (surf->dd->active_d3d->in_scene != 0u) return DDERR_SURFACEBUSY;
            if (!sync_offscreen_d3d_readback(surf)) return DDERR_GENERIC;
        }
        src_base = surf->pixels;
    }

    zero_bytes(&bi, (DWORD)sizeof(bi));
    bi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)surf->w;
    bi.bmiHeader.biHeight = -(LONG)surf->h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    surf->texture_dc = CreateCompatibleDC(NULL);
    if (surf->texture_dc)
        surf->bitmap = CreateDIBSection(surf->texture_dc, &bi, DIB_RGB_COLORS,
                                        (void **)&surf->dib, NULL, 0u);
    if (surf->bitmap && surf->dib)
        surf->old_bitmap = SelectObject(surf->texture_dc, surf->bitmap);
    if (!surf->old_bitmap || surf->old_bitmap == HGDI_ERROR) {
        surf->old_bitmap = NULL;
        close_texture_dc(surf);
        return DDERR_CANTCREATEDC;
    }
    copy_bytes(surf->dib, src_base, surf->w * surf->h * 4u);
    surf->locked = 1u;
    *lphDC = surf->texture_dc;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetFlipStatus(
    IDirectDrawSurface7 *This,
    DWORD dwFlags)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (dwFlags != DDGFS_CANFLIP && dwFlags != DDGFS_ISFLIPDONE) {
        return DDERR_INVALIDPARAMS;
    }
    dd_refresh_focus_state(surf->dd);
    if (surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if ((surf->caps.dwCaps & DDSCAPS_FLIP) == 0u) {
        return DDERR_NOTFLIPPABLE;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetOverlayPosition(
    IDirectDrawSurface7 *This,
    LPLONG lplX,
    LPLONG lplY)
{
    (void)This; (void)lplX; (void)lplY;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_GetPalette(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWPALETTE *lplpDDPalette)
{
    (void)This;
    if (lplpDDPalette != NULL) {
        *lplpDDPalette = NULL;
    }
    return DDERR_NOPALETTEATTACHED;
}

static HRESULT STDMETHODCALLTYPE surf_GetPixelFormat(
    IDirectDrawSurface7 *This,
    LPDDPIXELFORMAT lpDDPixelFormat)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDPixelFormat == NULL || lpDDPixelFormat->dwSize != (DWORD)sizeof(DDPIXELFORMAT)) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(lpDDPixelFormat, &surf->pf, (DWORD)sizeof(DDPIXELFORMAT));
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetSurfaceDesc(
    IDirectDrawSurface7 *This,
    LPDDSURFACEDESC2 lpDDSurfaceDesc)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDSurfaceDesc == NULL || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }
    fill_surface_desc(surf, lpDDSurfaceDesc);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_Initialize(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAW lpDD,
    LPDDSURFACEDESC2 lpDDSurfaceDesc)
{
    (void)This; (void)lpDD; (void)lpDDSurfaceDesc;
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE surf_IsLost(IDirectDrawSurface7 *This) {
    G9DDSurface7 *surf = surface_from_iface(This);
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(surf->dd);
    if (surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_Lock(
    IDirectDrawSurface7 *This,
    LPRECT lpDestRect,
    LPDDSURFACEDESC2 lpDDSurfaceDesc,
    DWORD dwFlags,
    HANDLE hEvent)
{
    const DWORD allowed = (DWORD)(DDLOCK_WAIT | DDLOCK_READONLY | DDLOCK_WRITEONLY |
                                  DDLOCK_NOSYSLOCK | DDLOCK_NOOVERWRITE |
                                  DDLOCK_DISCARDCONTENTS | DDLOCK_DONOTWAIT |
                                  DDLOCK_NODIRTYUPDATE);
    G9DDSurface7 *surf = surface_from_iface(This);
    RECT r;
    DWORD *base;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(surf->dd);
    if (surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (lpDDSurfaceDesc == NULL || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }
    if (surf->caps.dwCaps & DDSCAPS_ZBUFFER) return DDERR_CANTLOCKSURFACE;
    if (hEvent != NULL || (dwFlags & DDLOCK_EVENT) != 0u) {
        return DDERR_UNSUPPORTED;
    }
    if ((dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDLOCK_READONLY) != 0u && (dwFlags & DDLOCK_WRITEONLY) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (surf->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }

    if (lpDestRect == NULL) {
        r.left = 0;
        r.top = 0;
        r.right = (LONG)surf->w;
        r.bottom = (LONG)surf->h;
    } else {
        r.left = lpDestRect->left;
        r.top = lpDestRect->top;
        r.right = lpDestRect->right;
        r.bottom = lpDestRect->bottom;
        if (!valid_rect_in_bounds(&r, surf->w, surf->h)) {
            return DDERR_INVALIDRECT;
        }
    }

    if (surf->is_primary) {
        if (primary_blocked_by_scene(surf)) {
            return DDERR_SURFACEBUSY;
        }
        if (primary_owns_direct_gpu(surf)) {
            if ((dwFlags & (DDLOCK_WRITEONLY | DDLOCK_DISCARDCONTENTS)) == 0u) {
                DWORD sx = (DWORD)r.left;
                DWORD sy = (DWORD)r.top;
                DWORD bw = (DWORD)(r.right - r.left);
                DWORD bh = (DWORD)(r.bottom - r.top);
                if (!gpu_read_rect(surf, sx, sy, bw, bh,
                                   surf->staging, surf->w, sx, sy)) {
                    return DDERR_GENERIC;
                }
            }
            base = surf->staging;
        } else if (primary_uses_staging(surf)) {
            base = surf->staging;
        } else {
            return DDERR_SURFACEBUSY;
        }
    } else {
        G9DirectDraw7 *dd = surf->dd;
        if (surf_is_active_offscreen_d3d(surf)) {
            if (dd->active_d3d->in_scene != 0u) {
                return DDERR_SURFACEBUSY;
            }
            if (dd->active_d3d->dirty_readback != 0u &&
                (dwFlags & (DDLOCK_WRITEONLY | DDLOCK_DISCARDCONTENTS)) == 0u &&
                dd->fn_d3d_read != NULL) {
                DWORD sx = (DWORD)r.left;
                DWORD sy = (DWORD)r.top;
                DWORD bw = (DWORD)(r.right - r.left);
                DWORD bh = (DWORD)(r.bottom - r.top);
                DWORD row, col;
                for (row = 0u; row < bh; ++row) {
                    DWORD *dst_row = surf->pixels + (sy + row) * surf->w + sx;
                    for (col = 0u; col < bw; ++col) {
                        D3DCOLOR c = 0u;
                        if (FAILED(dd->fn_d3d_read(dd->active_d3d->inner,
                                                   sx + col, sy + row, &c))) {
                            return DDERR_GENERIC;
                        }
                        dst_row[col] = (DWORD)c;
                    }
                }
                if (sx == 0u && sy == 0u && bw == surf->w && bh == surf->h) {
                    dd->active_d3d->dirty_readback = 0u;
                }
            }
        }
        base = surf->pixels;
    }

    fill_surface_desc(surf, lpDDSurfaceDesc);
    lpDDSurfaceDesc->dwFlags |= DDSD_LPSURFACE;
    lpDDSurfaceDesc->lpSurface = (LPVOID)(base + (DWORD)r.top * surf->w + (DWORD)r.left);

    if (g9_is565(&surf->pf)) {
        DWORD stride=(DWORD)lpDDSurfaceDesc->lPitch/2u;
        if (!surf->packed)
            surf->packed = GlobalAlloc(GMEM_FIXED|GMEM_ZEROINIT, stride*surf->h*2u);
        if (!surf->packed) return DDERR_OUTOFMEMORY;
        for (LONG y=r.top; y<r.bottom; ++y)
            for (LONG x=r.left; x<r.right; ++x) {
                DWORD c=base[(DWORD)y*surf->w+(DWORD)x];
                surf->packed[(DWORD)y*stride+(DWORD)x] =
                    (WORD)(((c>>8)&0xf800u)|((c>>5)&0x7e0u)|((c>>3)&31u));
            }
        lpDDSurfaceDesc->lpSurface = surf->packed+(DWORD)r.top*stride+(DWORD)r.left;
    }
    surf->lock_ptr = lpDDSurfaceDesc->lpSurface;
    surf->locked = 1u;
    surf->lock_rect = r;
    surf->lock_flags = dwFlags;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_ReleaseDC(IDirectDrawSurface7 *This, HDC hDC) {
    G9DDSurface7 *surf = surface_from_iface(This);
    DWORD *dst_base;
    DWORD i;

    if (!surf) return DDERR_INVALIDOBJECT;
    if (!hDC || hDC != surf->texture_dc) return DDERR_NODC;
    GdiFlush();
    dst_base = surf->is_primary ? surf->staging : surf->pixels;
    if (surf->lost != 0u) {
        close_texture_dc(surf);
        surf->locked = 0u;
        return DDERR_SURFACELOST;
    }
    if (dst_base != NULL && surf->dib != NULL) {
        for (i = 0u; i < surf->w * surf->h; ++i) {
            dst_base[i] = (surf->dib[i] & 0xffffffu) |
                (surf_has_alpha(surf) ? (dst_base[i] & 0xff000000u) : 0xff000000u);
        }
    }
    close_texture_dc(surf);
    surf->locked = 0u;

    if (surf->is_primary) {
        if (primary_blocked_by_scene(surf)) {
            return DDERR_SURFACEBUSY;
        }
        if (primary_owns_direct_gpu(surf)) {
            if (!gpu_blit_tiled(0u, 0u, surf->w, surf->h, surf->staging, surf->w)) {
                return DDERR_GENERIC;
            }
            surf->has_gpu_content = 1u;
            surf->staging_dirty = 0u;
            if (!present_primary(surf)) {
                return DDERR_GENERIC;
            }
        } else if (primary_uses_staging(surf)) {
            surf->staging_valid = 1u;
            if (!present_primary_staging(surf)) {
                return DDERR_GENERIC;
            }
        } else {
            return DDERR_SURFACEBUSY;
        }
    } else if (surf_is_active_offscreen_d3d(surf)) {
        if (surf->dd->active_d3d->in_scene != 0u) {
            return DDERR_SURFACEBUSY;
        }
        if (!gpu_blit_tiled(0u, 0u, surf->w, surf->h, surf->pixels, surf->w)) {
            return DDERR_GENERIC;
        }
    }
    return DD_OK;
}

static HRESULT check_coop_for_restore(G9DirectDraw7 *dd) {
    dd_refresh_focus_state(dd);
    if (dd_is_exclusive(dd)) {
        if (g_excl_dd != dd || dd->focus_lost != 0u) {
            return DDERR_NOEXCLUSIVEMODE;
        }
        if (dd->wrong_mode != 0u) {
            return DDERR_WRONGMODE;
        }
        return DD_OK;
    }
    if (g_excl_dd != NULL && g_excl_dd != dd && g_excl_dd->focus_lost == 0u) {
        return DDERR_EXCLUSIVEMODEALREADYSET;
    }
    if (dd->wrong_mode != 0u) {
        return DDERR_WRONGMODE;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_Restore(IDirectDrawSurface7 *This) {
    G9DDSurface7 *surf = surface_from_iface(This);
    G9DirectDraw7 *dd;
    HRESULT hr;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd = surf->dd;
    hr = check_coop_for_restore(dd);
    if (FAILED(hr)) {
        return hr;
    }
    if (surf->is_backbuffer != 0u) {
        return DDERR_IMPLICITLYCREATED;
    }

    if (surf->is_primary) {
        DWORD new_w = surf->w;
        DWORD new_h = surf->h;
        DWORD i;

        for (i = 0u; i <= surf->backbuffer_count; ++i) {
            if (surf->flip_chain[i] != NULL && surf->flip_chain[i]->locked != 0u) {
                return DDERR_SURFACEBUSY;
            }
        }
        if (dd->active_d3d != NULL && dd->active_d3d->in_scene != 0u) {
            return DDERR_SURFACEBUSY;
        }

        if (dd_is_exclusive(dd)) {
            if (surf->primary_had_mode != 0u && dd->mode_set == 0u) {
                return DDERR_WRONGMODE;
            }
            if (dd->mode_set != 0u) {
                new_w = dd->mode_w;
                new_h = dd->mode_h;
            }
        } else if (surf->backbuffer_count > 0u) {
            /* Fullscreen flipping chain cannot be restored in DDSCL_NORMAL mode. */
            return DDERR_WRONGMODE;
        }

        if (new_w != surf->w || new_h != surf->h) {
            DWORD *new_bufs[G9DD_MAX_FLIP_CHAIN];
            DWORD count = surf->backbuffer_count + 1u;

            if (dd->active_d3d != NULL &&
                (dd->active_d3d->target->w != new_w || dd->active_d3d->target->h != new_h)) {
                return DDERR_WRONGMODE;
            }
            for (i = 0u; i < count; ++i) {
                G9DDSurface7 *member = surf->flip_chain[i];
                if (member != NULL && member->depth != NULL &&
                    (member->depth->w != new_w || member->depth->h != new_h)) {
                    return DDERR_WRONGMODE;
                }
            }
            for (i = 0u; i < count; ++i) {
                new_bufs[i] = (DWORD *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                                   new_w * new_h * (DWORD)sizeof(DWORD));
                if (new_bufs[i] == NULL) {
                    DWORD j;
                    for (j = 0u; j < i; ++j) {
                        GlobalFree(new_bufs[j]);
                    }
                    return DDERR_OUTOFMEMORY;
                }
            }
            if (surf->staging != NULL) {
                GlobalFree(surf->staging);
            }
            surf->staging = new_bufs[0];
            surf->w = new_w;
            surf->h = new_h;
            for (i = 1u; i < count; ++i) {
                G9DDSurface7 *bb = surf->flip_chain[i];
                if (bb != NULL) {
                    if (bb->pixels != NULL) {
                        GlobalFree(bb->pixels);
                    }
                    bb->pixels = new_bufs[i];
                    bb->w = new_w;
                    bb->h = new_h;
                } else {
                    GlobalFree(new_bufs[i]);
                }
            }
        }

        if (dd->active_d3d != NULL && dd->d3d_gpu_suspended != 0u) {
            hr = dd_resume_d3d_gpu(dd);
            if (FAILED(hr)) {
                return hr;
            }
        } else if (dd->active_d3d == NULL && dd->gpu_owner == G9DD_GPU_NONE &&
                   (surf->lost != 0u || dd->gdi_flipped != 0u)) {
            if (g_gpu_dd != NULL && g_gpu_dd != dd) {
                hr = yield_windowed_primary(g_gpu_dd);
                if (FAILED(hr)) {
                    return hr;
                }
            }
            if (!g9_begin((unsigned)surf->w, (unsigned)surf->h)) {
                return DDERR_NODIRECTDRAWHW;
            }
            dd->gpu_owner = G9DD_GPU_PRIMARY;
            dd->gpu_thread = GetCurrentThreadId();
            dd->gpu_release_pending = 0u;
            g_gpu_dd = dd;
        }

        if (surf->lost != 0u) {
            if (surf->staging != NULL) {
                zero_bytes(surf->staging, surf->w * surf->h * (DWORD)sizeof(DWORD));
            }
            for (i = 1u; i <= surf->backbuffer_count; ++i) {
                G9DDSurface7 *bb = surf->flip_chain[i];
                if (bb != NULL) {
                    if (bb->pixels != NULL) {
                        zero_bytes(bb->pixels, bb->w * bb->h * (DWORD)sizeof(DWORD));
                    }
                    bb->lost = 0u;
                }
            }
            surf->lost = 0u;
            surf->has_gpu_content = 0u;
            surf->staging_valid = (dd->gpu_owner == G9DD_GPU_PRIMARY) ? 0u : 1u;
            surf->staging_dirty = 0u;
            surf->gdi_surface_idx = 0u;
        } else if (dd->gpu_owner == G9DD_GPU_PRIMARY) {
            surf->staging_valid = 0u;
        }
        dd->gdi_flipped = 0u;
        return DD_OK;
    }

    if (surf->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }
    if (surf->lost != 0u) {
        G9DDSurface7 *sub;
        if (dd->active_d3d != NULL && dd->active_d3d->target == surf &&
            dd->d3d_gpu_suspended != 0u) {
            hr = dd_resume_d3d_gpu(dd);
            if (FAILED(hr)) {
                return hr;
            }
        }
        for (sub = surf->mip_next; sub != NULL; sub = sub->mip_next) {
            if (sub->locked != 0u) {
                return DDERR_SURFACEBUSY;
            }
        }
        if (surf->pixels != NULL) {
            zero_bytes(surf->pixels, surf->w * surf->h * (DWORD)sizeof(DWORD));
        }
        surf->lost = 0u;
        for (sub = surf->mip_next; sub != NULL; sub = sub->mip_next) {
            if (sub->lost != 0u) {
                if (sub->pixels != NULL) {
                    zero_bytes(sub->pixels, sub->w * sub->h * (DWORD)sizeof(DWORD));
                }
                sub->lost = 0u;
            }
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_SetClipper(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWCLIPPER lpDDClipper)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    G9DDClipper *new_clip = NULL;
    G9DDClipper *old_clip;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDClipper != NULL) {
        new_clip = clipper_from_iface(lpDDClipper);
        if (new_clip == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        atomic_add_u32(&new_clip->refcount, 1);
    }

    old_clip = surf->clipper;
    surf->clipper = new_clip;
    if (old_clip != NULL) {
        IDirectDrawClipper_Release(&old_clip->iface);
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_SetColorKey(
    IDirectDrawSurface7 *This,
    DWORD dwFlags,
    LPDDCOLORKEY lpDDColorKey)
{
    (void)This; (void)dwFlags; (void)lpDDColorKey;
    return DDERR_NOCOLORKEYHW;
}

static HRESULT STDMETHODCALLTYPE surf_SetOverlayPosition(
    IDirectDrawSurface7 *This,
    LONG lX,
    LONG lY)
{
    (void)This; (void)lX; (void)lY;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_SetPalette(
    IDirectDrawSurface7 *This,
    LPDIRECTDRAWPALETTE lpDDPalette)
{
    (void)This; (void)lpDDPalette;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_Unlock(
    IDirectDrawSurface7 *This,
    LPRECT lpRect)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    RECT r;
    DWORD flags;

    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (surf->locked == 0u || surf->texture_dc) {
        return DDERR_NOTLOCKED;
    }
    if (lpRect != NULL && !valid_rect_in_bounds(lpRect, surf->w, surf->h)) {
        return DDERR_INVALIDRECT;
    }

    r = surf->lock_rect;
    flags = surf->lock_flags;
    surf->locked = 0u;
    surf->lock_ptr = NULL;
    if (surf->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (g9_is565(&surf->pf) && !(flags & DDLOCK_READONLY)) {
        DWORD stride=(surf->w+1u)&~1u;
        for (LONG y=r.top; y<r.bottom; ++y)
            for (LONG x=r.left; x<r.right; ++x)
                surf->pixels[(DWORD)y*surf->w+(DWORD)x] =
                    g9_unpack565(surf->packed[(DWORD)y*stride+(DWORD)x]);
    }

    if (surf->is_primary && (flags & DDLOCK_READONLY) == 0u) {
        DWORD sx = (DWORD)r.left;
        DWORD sy = (DWORD)r.top;
        DWORD bw = (DWORD)(r.right - r.left);
        DWORD bh = (DWORD)(r.bottom - r.top);
        DWORD row, col;

        if (primary_blocked_by_scene(surf)) {
            return DDERR_SURFACEBUSY;
        }
        for (row = 0u; row < bh; ++row) {
            DWORD *line = surf->staging + (sy + row) * surf->w + sx;
            for (col = 0u; col < bw; ++col) {
                line[col] = opaque_xrgb(line[col]);
            }
        }
        if (primary_owns_direct_gpu(surf)) {
            if (!gpu_blit_tiled(sx, sy, bw, bh,
                                surf->staging + sy * surf->w + sx, surf->w)) {
                return DDERR_GENERIC;
            }
            surf->has_gpu_content = 1u;
            if (sx == 0u && sy == 0u && bw == surf->w && bh == surf->h) {
                surf->staging_dirty = 0u;
            } else {
                surf->staging_dirty = 1u;
            }
            if (!present_primary(surf)) {
                return DDERR_GENERIC;
            }
        } else if (primary_uses_staging(surf)) {
            surf->staging_valid = 1u;
            if (!present_primary_staging(surf)) {
                return DDERR_GENERIC;
            }
        } else {
            return DDERR_SURFACEBUSY;
        }
    } else if (!surf->is_primary && (flags & DDLOCK_READONLY) == 0u &&
               surf_is_active_offscreen_d3d(surf)) {
        DWORD sx = (DWORD)r.left;
        DWORD sy = (DWORD)r.top;
        DWORD bw = (DWORD)(r.right - r.left);
        DWORD bh = (DWORD)(r.bottom - r.top);
        DWORD row, col;

        if (surf->dd->active_d3d->in_scene != 0u) {
            return DDERR_SURFACEBUSY;
        }
        if (!surf_has_alpha(surf)) {
            for (row = 0u; row < bh; ++row) {
                DWORD *line = surf->pixels + (sy + row) * surf->w + sx;
                for (col = 0u; col < bw; ++col) {
                    line[col] = opaque_xrgb(line[col]);
                }
            }
        }
        if (!gpu_blit_tiled(sx, sy, bw, bh,
                            surf->pixels + sy * surf->w + sx, surf->w)) {
            return DDERR_GENERIC;
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_UpdateOverlay(
    IDirectDrawSurface7 *This,
    LPRECT lpSrcRect,
    LPDIRECTDRAWSURFACE7 lpDDDestSurface,
    LPRECT lpDestRect,
    DWORD dwFlags,
    LPDDOVERLAYFX lpDDOverlayFx)
{
    (void)This; (void)lpSrcRect; (void)lpDDDestSurface;
    (void)lpDestRect; (void)dwFlags; (void)lpDDOverlayFx;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_UpdateOverlayDisplay(
    IDirectDrawSurface7 *This,
    DWORD dwFlags)
{
    (void)This; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_UpdateOverlayZOrder(
    IDirectDrawSurface7 *This,
    DWORD dwFlags,
    LPDIRECTDRAWSURFACE7 lpDDSReference)
{
    (void)This; (void)dwFlags; (void)lpDDSReference;
    return DDERR_NOTAOVERLAYSURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_GetDDInterface(
    IDirectDrawSurface7 *This,
    LPVOID *lplpDD)
{
    G9DDSurface7 *surf = surface_from_iface(This);
    if (lplpDD != NULL) {
        *lplpDD = NULL;
    }
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpDD == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    atomic_add_u32(&surf->dd->refcount, 1);
    *lplpDD = &surf->dd->iface;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_PageLock(IDirectDrawSurface7 *This, DWORD dwFlags) {
    G9DDSurface7 *surf = surface_from_iface(This);
    (void)dwFlags;
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_PageUnlock(IDirectDrawSurface7 *This, DWORD dwFlags) {
    G9DDSurface7 *surf = surface_from_iface(This);
    (void)dwFlags;
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE surf_SetSurfaceDesc(
    IDirectDrawSurface7 *This,
    LPDDSURFACEDESC2 lpDDSD,
    DWORD dwFlags)
{
    (void)This; (void)lpDDSD; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_SetPrivateData(
    IDirectDrawSurface7 *This,
    REFGUID tag,
    LPVOID pData,
    DWORD cbSize,
    DWORD dwFlags)
{
    (void)This; (void)tag; (void)pData; (void)cbSize; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_GetPrivateData(
    IDirectDrawSurface7 *This,
    REFGUID tag,
    LPVOID pBuffer,
    LPDWORD pcbBufferSize)
{
    (void)This; (void)tag; (void)pBuffer; (void)pcbBufferSize;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_FreePrivateData(
    IDirectDrawSurface7 *This,
    REFGUID tag)
{
    (void)This; (void)tag;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_GetUniquenessValue(
    IDirectDrawSurface7 *This,
    LPDWORD pValue)
{
    (void)This; (void)pValue;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_ChangeUniquenessValue(IDirectDrawSurface7 *This) {
    (void)This;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_SetPriority(IDirectDrawSurface7 *This, DWORD prio) {
    (void)This; (void)prio;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_GetPriority(IDirectDrawSurface7 *This, LPDWORD prio) {
    (void)This; (void)prio;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_SetLOD(IDirectDrawSurface7 *This, DWORD lod) {
    (void)This; (void)lod;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE surf_GetLOD(IDirectDrawSurface7 *This, LPDWORD lod) {
    (void)This; (void)lod;
    return DDERR_UNSUPPORTED;
}

#if defined(__i386__)
/* The old descriptor is the prefix of DDSURFACEDESC2 up through the
 * first caps word. Never let a version 7 method write into a smaller buffer. */
_Static_assert(offsetof(DDSURFACEDESC2, ddsCaps) == offsetof(DDSURFACEDESC, ddsCaps),
               "descriptor caps offsets");
_Static_assert(offsetof(DDSURFACEDESC2, ddsCaps) + sizeof(DWORD) == sizeof(DDSURFACEDESC),
               "desktop descriptor prefix");
#endif
static void init_legacy_views(G9DDSurface7 *surf) {
    surf->v1.lpVtbl = (IDirectDrawSurfaceVtbl *)&legacy1_vt;
    surf->v2.lpVtbl = (IDirectDrawSurface2Vtbl *)&legacy2_vt;
    surf->v3.lpVtbl = (IDirectDrawSurface3Vtbl *)&legacy3_vt;
    surf->v4.lpVtbl = (IDirectDrawSurface4Vtbl *)&legacy4_vt;
    surf->tex2.lpVtbl = (IDirect3DTexture2Vtbl *)&g_tex2_vtbl;
}

#define LS_VER 1
#define LS_IFACE IDirectDrawSurface
#define LS_VT IDirectDrawSurfaceVtbl
#define LS_MEMBER v1
#define LS_FN(m) legacy1_##m
#include "surface_legacy.inc"
#define LS_VER 2
#define LS_IFACE IDirectDrawSurface2
#define LS_VT IDirectDrawSurface2Vtbl
#define LS_MEMBER v2
#define LS_FN(m) legacy2_##m
#include "surface_legacy.inc"
#define LS_VER 3
#define LS_IFACE IDirectDrawSurface3
#define LS_VT IDirectDrawSurface3Vtbl
#define LS_MEMBER v3
#define LS_FN(m) legacy3_##m
#include "surface_legacy.inc"
#define LS_VER 4
#define LS_IFACE IDirectDrawSurface4
#define LS_VT IDirectDrawSurface4Vtbl
#define LS_MEMBER v4
#define LS_FN(m) legacy4_##m
#include "surface_legacy.inc"

static const IDirectDrawSurface7Vtbl g_surf7_vtbl = {
    surf_QueryInterface,
    surf_AddRef,
    surf_Release,
    surf_AddAttachedSurface,
    surf_AddOverlayDirtyRect,
    surf_Blt,
    surf_BltBatch,
    surf_BltFast,
    surf_DeleteAttachedSurface,
    surf_EnumAttachedSurfaces,
    surf_EnumOverlayZOrders,
    surf_Flip,
    surf_GetAttachedSurface,
    surf_GetBltStatus,
    surf_GetCaps,
    surf_GetClipper,
    surf_GetColorKey,
    surf_GetDC,
    surf_GetFlipStatus,
    surf_GetOverlayPosition,
    surf_GetPalette,
    surf_GetPixelFormat,
    surf_GetSurfaceDesc,
    surf_Initialize,
    surf_IsLost,
    surf_Lock,
    surf_ReleaseDC,
    surf_Restore,
    surf_SetClipper,
    surf_SetColorKey,
    surf_SetOverlayPosition,
    surf_SetPalette,
    surf_Unlock,
    surf_UpdateOverlay,
    surf_UpdateOverlayDisplay,
    surf_UpdateOverlayZOrder,
    surf_GetDDInterface,
    surf_PageLock,
    surf_PageUnlock,
    surf_SetSurfaceDesc,
    surf_SetPrivateData,
    surf_GetPrivateData,
    surf_FreePrivateData,
    surf_GetUniquenessValue,
    surf_ChangeUniquenessValue,
    surf_SetPriority,
    surf_GetPriority,
    surf_SetLOD,
    surf_GetLOD
};

/* =========================================================================
 * IDirect3DDevice7 bridge wrapping G9XD3D.DLL (all 49 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE d3ddev_QueryInterface(
    IDirect3DDevice7 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DDD3DDevice7 *dev;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    dev = d3ddev_from_iface(This);
    if (dev == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (dev->is_d3d3 != 0u) {
        if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3ddevice3)) {
            atomic_add_u32(&dev->refcount, 1);
            *ppvObject = &dev->d3d3_iface;
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3ddevice7)) {
        atomic_add_u32(&dev->refcount, 1);
        *ppvObject = &dev->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d3ddev_AddRef(IDirect3DDevice7 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) {
        return 0u;
    }
    return atomic_add_u32(&dev->refcount, 1);
}

static void fill_default_d3d7_hal_caps(D3DDEVICEDESC7 *desc) {
    zero_bytes(desc, (DWORD)sizeof(*desc));
    desc->dwDevCaps = (DWORD)(D3DDEVCAPS_DRAWPRIMTLVERTEX |
                              D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                              D3DDEVCAPS_TEXTUREVIDEOMEMORY);
    desc->dpcLineCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    desc->dpcTriCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    desc->dpcTriCaps.dwMiscCaps =
        D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
        D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_MASKZ;
    desc->dpcTriCaps.dwRasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX;
    desc->dpcTriCaps.dwAlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS |
        D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_GREATER |
        D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    desc->dpcTriCaps.dwZCmpCaps = desc->dpcTriCaps.dwAlphaCmpCaps;
    desc->dpcTriCaps.dwSrcBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA;
    desc->dpcTriCaps.dwDestBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
        D3DPBLENDCAPS_INVSRCALPHA;
    desc->dpcTriCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB |
        D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    desc->dpcTriCaps.dwTextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE;
    desc->dpcTriCaps.dwTextureFilterCaps =
        D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR |
        D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFPOINT;
    desc->dpcTriCaps.dwTextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV;
    desc->dwDeviceRenderBitDepth = DDBD_32;
    desc->dwDeviceZBufferBitDepth = DDBD_16;
    desc->dwMinTextureWidth = 1u;
    desc->dwMinTextureHeight = 1u;
    desc->dwMaxTextureWidth = G9D3D_MAX_TEX_DIM;
    desc->dwMaxTextureHeight = G9D3D_MAX_TEX_DIM;
    desc->dwMaxActiveLights = G9D3D_LIGHTS;
    desc->dwMaxTextureRepeat = 32u;
    desc->dwMaxAnisotropy = 1u;
    desc->dwFVFCaps = 1u;
    desc->dwTextureOpCaps =
        D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 |
        D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE;
    desc->wMaxTextureBlendStages = 1u;
    desc->wMaxSimultaneousTextures = 1u;
}

/*
 * Normalizes D3DDEVICEDESC7 returned by G9XD3D.DLL (or fallback baseline) so
 * IDirect3D7::EnumDevices and IDirect3DDevice7::GetCaps report identical,
 * standard Direct3D 7 HAL capabilities while preserving any additional caps
 * (such as alpha-test or transform caps) reported live by G9XD3D.DLL.
 */
static void normalize_d3d7_hal_caps(D3DDEVICEDESC7 *desc, const GUID *clsid) {
    desc->dwDevCaps |= (DWORD)(D3DDEVCAPS_HWRASTERIZATION |
                               D3DDEVCAPS_FLOATTLVERTEX |
                               D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                               D3DDEVCAPS_DRAWPRIMTLVERTEX |
                               D3DDEVCAPS_DRAWPRIMITIVES2 |
                               D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                               D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                               D3DDEVCAPS_CANRENDERAFTERFLIP);
    desc->dpcLineCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    desc->dpcTriCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    if ((desc->dwTextureOpCaps & (D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_MODULATE)) ==
        (D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_MODULATE)) {
        desc->dpcTriCaps.dwTextureBlendCaps |= (DWORD)(D3DPTBLENDCAPS_DECAL |
                                                       D3DPTBLENDCAPS_MODULATE |
                                                       D3DPTBLENDCAPS_MODULATEALPHA |
                                                       D3DPTBLENDCAPS_COPY);
    }
    copy_bytes(&desc->deviceGUID, clsid, (DWORD)sizeof(GUID));
}

static HRESULT d3ddev_prepare_render(G9DDD3DDevice7 *dev) {
    G9DirectDraw7 *dd = dev->dd;
    dd_refresh_focus_state(dd);
    if (dev->target->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (dd->d3d_gpu_suspended != 0u) {
        if (dd->gdi_flipped != 0u && dd->focus_lost == 0u) {
            return dd_resume_from_gdi(dd);
        }
        return DDERR_SURFACELOST;
    }
    return D3D_OK;
}

static ULONG STDMETHODCALLTYPE d3ddev_Release(IDirect3DDevice7 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    ULONG remaining;

    if (dev == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&dev->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = dev->dd;
        G9DDSurface7 *target = dev->target;
        IDirect3DDevice7 *inner = dev->inner;
        int restore_primary_pixels = 0;

        list_remove_d3ddev(dev);
        d3d3_detach_all_viewports(dev);

        if (dev->in_scene != 0u && inner != NULL) {
            (void)IDirect3DDevice7_EndScene(inner);
            dev->in_scene = 0u;
        }

        /* If primary will outlive this D3D7 device and holds live GPU pixels,
         * snapshot before inner->Release() calls g9_end(). */
        if (dd->d3d_gpu_suspended == 0u &&
            dd->primary != NULL && dd->primary == target &&
            target->lost == 0u && target->refcount > 1 &&
            (dev->rendered != 0u || target->has_gpu_content != 0u) &&
            dd->fn_d3d_read != NULL && target->staging != NULL) {
            if (gpu_read_rect(target, 0u, 0u, target->w, target->h,
                              target->staging, target->w, 0u, 0u)) {
                restore_primary_pixels = 1;
            }
        }

        if (dd->active_d3d == dev) {
            dd->active_d3d = NULL;
        }
        if (dd->gpu_owner == G9DD_GPU_D3D) {
            dd->gpu_owner = G9DD_GPU_NONE;
            dd->gpu_thread = 0u;
            dd->gpu_release_pending = 0u;
            dd->d3d_gpu_suspended = 0u;
            if (g_gpu_dd == dd) {
                g_gpu_dd = NULL;
            }
        }

        dev->inner = NULL;
        dev->target = NULL;
        dev->magic = 0u;

        if (inner != NULL) {
            IDirect3DDevice7_Release(inner);
        }
        if (target != NULL) {
            IDirectDrawSurface7_Release(&target->iface);
        }

        /* Re-acquire G9XGPU for the surviving primary surface if still active and not lost. */
        if (dd->primary != NULL && dd->primary->lost == 0u &&
            dd->focus_lost == 0u && dd->gdi_flipped == 0u) {
            G9DDSurface7 *prim = dd->primary;
            if (g9_begin((unsigned)prim->w, (unsigned)prim->h)) {
                dd->gpu_owner = G9DD_GPU_PRIMARY;
                dd->gpu_thread = GetCurrentThreadId();
                dd->gpu_release_pending = 0u;
                g_gpu_dd = dd;
                if ((restore_primary_pixels || prim->staging_valid != 0u) &&
                    prim->staging != NULL) {
                    if (gpu_blit_tiled(0u, 0u, prim->w, prim->h, prim->staging, prim->w)) {
                        prim->has_gpu_content = 1u;
                        prim->staging_dirty = 0u;
                    }
                    prim->staging_valid = 0u;
                }
            }
        }

        GlobalFree(dev);
        IDirectDraw7_Release(&dd->iface);
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetCaps(IDirect3DDevice7 *This, D3DDEVICEDESC7 *desc) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (desc == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = IDirect3DDevice7_GetCaps(dev->inner, desc);
    if (SUCCEEDED(hr)) {
        copy_bytes(&dev->dd->d3d_caps, desc, (DWORD)sizeof(D3DDEVICEDESC7));
        dev->dd->d3d_caps_cached = 1u;
        normalize_d3d7_hal_caps(desc, &dev->clsid);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_EnumTextureFormats(
    IDirect3DDevice7 *This, LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_EnumTextureFormats(dev->inner, cb, ctx);
}

static HRESULT STDMETHODCALLTYPE d3ddev_BeginScene(IDirect3DDevice7 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    hr = IDirect3DDevice7_BeginScene(dev->inner);
    if (SUCCEEDED(hr)) {
        dev->in_scene = 1u;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_EndScene(IDirect3DDevice7 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dev->dd);
    if (dev->target->lost != 0u || dev->dd->d3d_gpu_suspended != 0u) {
        if (dev->in_scene != 0u) {
            (void)IDirect3DDevice7_EndScene(dev->inner);
            dev->in_scene = 0u;
        }
        return DDERR_SURFACELOST;
    }
    hr = IDirect3DDevice7_EndScene(dev->inner);
    if (FAILED(hr)) {
        return hr;
    }
    dev->in_scene = 0u;
    dev->rendered = 1u;

    if (dev->target->is_primary) {
        dev->target->has_gpu_content = 1u;
        dev->target->staging_dirty = 1u;
        if (!present_primary(dev->target)) {
            return DDERR_GENERIC;
        }
    } else if (dev->target->pixels != NULL && dev->dd->fn_d3d_read != NULL) {
        DWORD row, col;
        for (row = 0u; row < dev->target->h; ++row) {
            DWORD *line = dev->target->pixels + row * dev->target->w;
            for (col = 0u; col < dev->target->w; ++col) {
                D3DCOLOR c = 0u;
                if (FAILED(dev->dd->fn_d3d_read(dev->inner, col, row, &c))) {
                    return DDERR_GENERIC;
                }
                line[col] = (DWORD)c;
            }
        }
        dev->dirty_readback = 0u;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetDirect3D(
    IDirect3DDevice7 *This, IDirect3D7 **d3d)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (d3d != NULL) *d3d = NULL;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    if (d3d == NULL) return DDERR_INVALIDPARAMS;
    atomic_add_u32(&dev->dd->refcount, 1);
    *d3d = &dev->dd->d3d7_iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetRenderTarget(
    IDirect3DDevice7 *This, IDirectDrawSurface7 *surface, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    if (surface == NULL || flags != 0u) return DDERR_INVALIDPARAMS;
    dd_refresh_focus_state(dev->dd);
    if (surface == &dev->target->iface) {
        if (dev->target->lost != 0u) return DDERR_SURFACELOST;
        return D3D_OK;
    }
    if (surface_from_iface(surface) == NULL) return DDERR_INVALIDPARAMS;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetRenderTarget(
    IDirect3DDevice7 *This, IDirectDrawSurface7 **surface)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (surface != NULL) *surface = NULL;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    if (surface == NULL) return DDERR_INVALIDPARAMS;
    atomic_add_u32(&dev->target->refcount, 1);
    *surface = &dev->target->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3ddev_Clear(
    IDirect3DDevice7 *This, DWORD count, D3DRECT *rects, DWORD flags,
    D3DCOLOR color, D3DVALUE z, DWORD stencil)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_Clear(dev->inner, count, rects, flags, color, z, stencil);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetTransform(
    IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetTransform(dev->inner, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetTransform(
    IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetTransform(dev->inner, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetViewport(
    IDirect3DDevice7 *This, D3DVIEWPORT7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetViewport(dev->inner, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_MultiplyTransform(
    IDirect3DDevice7 *This, D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_MultiplyTransform(dev->inner, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetViewport(
    IDirect3DDevice7 *This, D3DVIEWPORT7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetViewport(dev->inner, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetMaterial(
    IDirect3DDevice7 *This, D3DMATERIAL7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetMaterial(dev->inner, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetMaterial(
    IDirect3DDevice7 *This, D3DMATERIAL7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetMaterial(dev->inner, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetLight(
    IDirect3DDevice7 *This, DWORD idx, D3DLIGHT7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetLight(dev->inner, idx, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetLight(
    IDirect3DDevice7 *This, DWORD idx, D3DLIGHT7 *data)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetLight(dev->inner, idx, data);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetRenderState(
    IDirect3DDevice7 *This, D3DRENDERSTATETYPE state, DWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetRenderState(dev->inner, state, value);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetRenderState(
    IDirect3DDevice7 *This, D3DRENDERSTATETYPE state, LPDWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetRenderState(dev->inner, state, value);
}

static HRESULT STDMETHODCALLTYPE d3ddev_BeginStateBlock(IDirect3DDevice7 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_BeginStateBlock(dev->inner);
}

static HRESULT STDMETHODCALLTYPE d3ddev_EndStateBlock(
    IDirect3DDevice7 *This, LPDWORD handle)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_EndStateBlock(dev->inner, handle);
}

static HRESULT STDMETHODCALLTYPE d3ddev_PreLoad(
    IDirect3DDevice7 *This, IDirectDrawSurface7 *surface)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_PreLoad(dev->inner, surface);
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawPrimitive(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, DWORD fvf,
    void *verts, DWORD count, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawPrimitive(dev->inner, pt, fvf, verts, count, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawIndexedPrimitive(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, DWORD fvf,
    void *verts, DWORD vcount, WORD *indices, DWORD icount, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawIndexedPrimitive(dev->inner, pt, fvf, verts, vcount,
                                               indices, icount, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetClipStatus(
    IDirect3DDevice7 *This, D3DCLIPSTATUS *cs)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetClipStatus(dev->inner, cs);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetClipStatus(
    IDirect3DDevice7 *This, D3DCLIPSTATUS *cs)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetClipStatus(dev->inner, cs);
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawPrimitiveStrided(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *sd, DWORD count, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawPrimitiveStrided(dev->inner, pt, fvf, sd, count, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawIndexedPrimitiveStrided(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *sd, DWORD vcount, WORD *indices, DWORD icount, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawIndexedPrimitiveStrided(dev->inner, pt, fvf, sd, vcount,
                                                      indices, icount, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawPrimitiveVB(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, struct IDirect3DVertexBuffer7 *vb,
    DWORD start, DWORD count, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawPrimitiveVB(dev->inner, pt, vb, start, count, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_DrawIndexedPrimitiveVB(
    IDirect3DDevice7 *This, D3DPRIMITIVETYPE pt, struct IDirect3DVertexBuffer7 *vb,
    DWORD start, DWORD vcount, WORD *indices, DWORD icount, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    hr = d3ddev_prepare_render(dev);
    if (FAILED(hr)) return hr;
    if (dev->target->locked != 0u) return DDERR_SURFACEBUSY;
    hr = IDirect3DDevice7_DrawIndexedPrimitiveVB(dev->inner, pt, vb, start, vcount,
                                                 indices, icount, flags);
    if (SUCCEEDED(hr)) {
        dev->rendered = 1u;
        dev->dirty_readback = 1u;
        if (dev->target->is_primary) {
            dev->target->has_gpu_content = 1u;
            dev->target->staging_dirty = 1u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE d3ddev_ComputeSphereVisibility(
    IDirect3DDevice7 *This, D3DVECTOR *centers, D3DVALUE *radii,
    DWORD count, DWORD flags, DWORD *ret)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_ComputeSphereVisibility(dev->inner, centers, radii,
                                                    count, flags, ret);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetTexture(
    IDirect3DDevice7 *This, DWORD stage, IDirectDrawSurface7 **surface)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (surface != NULL) *surface = NULL;
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetTexture(dev->inner, stage, surface);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetTexture(
    IDirect3DDevice7 *This, DWORD stage, IDirectDrawSurface7 *surface)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    if (surface != NULL) {
        G9DDSurface7 *tex = surface_from_iface(surface);
        HRESULT hr = d3ddev_prepare_render(dev);
        if (FAILED(hr)) return hr;
        if (tex != NULL && tex->lost != 0u) {
            return DDERR_SURFACELOST;
        }
    }
    return IDirect3DDevice7_SetTexture(dev->inner, stage, surface);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetTextureStageState(
    IDirect3DDevice7 *This, DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD state)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetTextureStageState(dev->inner, stage, type, state);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetTextureStageState(
    IDirect3DDevice7 *This, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD state)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetTextureStageState(dev->inner, stage, type, state);
}

static HRESULT STDMETHODCALLTYPE d3ddev_ValidateDevice(
    IDirect3DDevice7 *This, LPDWORD passes)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_ValidateDevice(dev->inner, passes);
}

static HRESULT STDMETHODCALLTYPE d3ddev_ApplyStateBlock(
    IDirect3DDevice7 *This, DWORD handle)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_ApplyStateBlock(dev->inner, handle);
}

static HRESULT STDMETHODCALLTYPE d3ddev_CaptureStateBlock(
    IDirect3DDevice7 *This, DWORD handle)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_CaptureStateBlock(dev->inner, handle);
}

static HRESULT STDMETHODCALLTYPE d3ddev_DeleteStateBlock(
    IDirect3DDevice7 *This, DWORD handle)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_DeleteStateBlock(dev->inner, handle);
}

static HRESULT STDMETHODCALLTYPE d3ddev_CreateStateBlock(
    IDirect3DDevice7 *This, D3DSTATEBLOCKTYPE type, LPDWORD handle)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_CreateStateBlock(dev->inner, type, handle);
}

static HRESULT STDMETHODCALLTYPE d3ddev_Load(
    IDirect3DDevice7 *This, IDirectDrawSurface7 *dst, POINT *dp,
    IDirectDrawSurface7 *src, RECT *sr, DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_Load(dev->inner, dst, dp, src, sr, flags);
}

static HRESULT STDMETHODCALLTYPE d3ddev_LightEnable(
    IDirect3DDevice7 *This, DWORD idx, WINBOOL enable)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_LightEnable(dev->inner, idx, enable);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetLightEnable(
    IDirect3DDevice7 *This, DWORD idx, WINBOOL *enable)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetLightEnable(dev->inner, idx, enable);
}

static HRESULT STDMETHODCALLTYPE d3ddev_SetClipPlane(
    IDirect3DDevice7 *This, DWORD idx, D3DVALUE *plane_eq)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_SetClipPlane(dev->inner, idx, plane_eq);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetClipPlane(
    IDirect3DDevice7 *This, DWORD idx, D3DVALUE *plane_eq)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetClipPlane(dev->inner, idx, plane_eq);
}

static HRESULT STDMETHODCALLTYPE d3ddev_GetInfo(
    IDirect3DDevice7 *This, DWORD info_id, void *info, DWORD info_size)
{
    G9DDD3DDevice7 *dev = d3ddev_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return IDirect3DDevice7_GetInfo(dev->inner, info_id, info, info_size);
}

static const IDirect3DDevice7Vtbl g_d3ddev7_vtbl = {
    d3ddev_QueryInterface,
    d3ddev_AddRef,
    d3ddev_Release,
    d3ddev_GetCaps,
    d3ddev_EnumTextureFormats,
    d3ddev_BeginScene,
    d3ddev_EndScene,
    d3ddev_GetDirect3D,
    d3ddev_SetRenderTarget,
    d3ddev_GetRenderTarget,
    d3ddev_Clear,
    d3ddev_SetTransform,
    d3ddev_GetTransform,
    d3ddev_SetViewport,
    d3ddev_MultiplyTransform,
    d3ddev_GetViewport,
    d3ddev_SetMaterial,
    d3ddev_GetMaterial,
    d3ddev_SetLight,
    d3ddev_GetLight,
    d3ddev_SetRenderState,
    d3ddev_GetRenderState,
    d3ddev_BeginStateBlock,
    d3ddev_EndStateBlock,
    d3ddev_PreLoad,
    d3ddev_DrawPrimitive,
    d3ddev_DrawIndexedPrimitive,
    d3ddev_SetClipStatus,
    d3ddev_GetClipStatus,
    d3ddev_DrawPrimitiveStrided,
    d3ddev_DrawIndexedPrimitiveStrided,
    d3ddev_DrawPrimitiveVB,
    d3ddev_DrawIndexedPrimitiveVB,
    d3ddev_ComputeSphereVisibility,
    d3ddev_GetTexture,
    d3ddev_SetTexture,
    d3ddev_GetTextureStageState,
    d3ddev_SetTextureStageState,
    d3ddev_ValidateDevice,
    d3ddev_ApplyStateBlock,
    d3ddev_CaptureStateBlock,
    d3ddev_DeleteStateBlock,
    d3ddev_CreateStateBlock,
    d3ddev_Load,
    d3ddev_LightEnable,
    d3ddev_GetLightEnable,
    d3ddev_SetClipPlane,
    d3ddev_GetClipPlane,
    d3ddev_GetInfo
};

/* =========================================================================
 * IDirect3D7 (8 vtable slots, embedded in G9DirectDraw7 for COM identity)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE d3d7_QueryInterface(
    IDirect3D7 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DirectDraw7 *dd;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    dd = dd_from_d3d7(This);
    if (dd == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return IDirectDraw7_QueryInterface(&dd->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE d3d7_AddRef(IDirect3D7 *This) {
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    if (dd == NULL) return 0u;
    return IDirectDraw7_AddRef(&dd->iface);
}

static ULONG STDMETHODCALLTYPE d3d7_Release(IDirect3D7 *This) {
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    if (dd == NULL) return 0u;
    return IDirectDraw7_Release(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE d3d7_EnumDevices(
    IDirect3D7 *This,
    LPD3DENUMDEVICESCALLBACK7 cb,
    void *ctx)
{
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    D3DDEVICEDESC7 desc;
    char desc_str[64];
    char name_str[32];

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (cb == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (!ensure_d3d_module(dd)) {
        return D3D_OK;
    }

    if (dd->d3d_caps_cached != 0u) {
        copy_bytes(&desc, &dd->d3d_caps, (DWORD)sizeof(desc));
    } else if (dd->active_d3d != NULL &&
               SUCCEEDED(IDirect3DDevice7_GetCaps(dd->active_d3d->inner, &desc))) {
        copy_bytes(&dd->d3d_caps, &desc, (DWORD)sizeof(desc));
        dd->d3d_caps_cached = 1u;
    } else if (g_gpu_dd == NULL && dd->fn_d3d_create != NULL) {
        /* Safe zero-draw probe against G9XD3D.DLL using the existing
         * G9D3DCreateDevice7 signature so EnumDevices stays in sync with
         * G9XD3D.DLL's live GetCaps (transforms, alpha-test, etc.). */
        IDirect3DDevice7 *probe = NULL;
        if (SUCCEEDED(dd->fn_d3d_create(16u, 16u, &probe)) && probe != NULL) {
            if (SUCCEEDED(IDirect3DDevice7_GetCaps(probe, &desc))) {
                copy_bytes(&dd->d3d_caps, &desc, (DWORD)sizeof(desc));
                dd->d3d_caps_cached = 1u;
            } else {
                fill_default_d3d7_hal_caps(&desc);
            }
            IDirect3DDevice7_Release(probe);
        } else {
            fill_default_d3d7_hal_caps(&desc);
        }
    } else {
        fill_default_d3d7_hal_caps(&desc);
    }

    normalize_d3d7_hal_caps(&desc, &g_iid_idirect3dhal);
    copy_cstr(desc_str, (DWORD)sizeof(desc_str), g9_renderer());
    copy_cstr(name_str, (DWORD)sizeof(name_str), g9_renderer());

    (void)cb(desc_str, name_str, &desc, ctx);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d7_CreateDevice(
    IDirect3D7 *This,
    REFCLSID rclsid,
    IDirectDrawSurface7 *surface,
    IDirect3DDevice7 **device)
{
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    G9DDSurface7 *target;
    G9DDD3DDevice7 *wrap;
    IDirect3DDevice7 *inner = NULL;
    D3DDEVICEDESC7 live_caps;
    int released_primary_gpu = 0;
    int saved_primary_pixels = 0;
    HRESULT hr;

    if (device != NULL) {
        *device = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (rclsid == NULL || surface == NULL || device == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (!ensure_d3d_module(dd)) {
        return DDERR_NO3D;
    }
    if (!guid_equal(rclsid, &g_iid_idirect3dhal) &&
        !guid_equal(rclsid, &g_clsid_g9d3d7_inner)) {
        return D3DERR_INVALID_DEVICE;
    }

    target = surface_from_iface(surface);
    if (target == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (target->dd != dd) {
        return DDERR_DEVICEDOESNTOWNSURFACE;
    }
    dd_refresh_focus_state(dd);
    if (target->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if ((target->caps.dwCaps & DDSCAPS_3DDEVICE) == 0u ||
        (target->caps.dwCaps & DDSCAPS_ZBUFFER) != 0u) {
        return DDERR_INVALIDCAPS;
    }
    if (target->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }
    if (target->w == 0u || target->h == 0u ||
        target->w > G9D3D_MAX_WIDTH || target->h > G9D3D_MAX_HEIGHT) {
        return DDERR_INVALIDPARAMS;
    }
    if (dd->active_d3d != NULL || (g_gpu_dd != NULL && g_gpu_dd != dd)) {
        return D3DERR_INITFAILED;
    }

    wrap = (G9DDD3DDevice7 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                        (DWORD)sizeof(G9DDD3DDevice7));
    if (wrap == NULL) {
        return DDERR_OUTOFMEMORY;
    }

    /* Cleanly hand off G9XGPU single-context ownership from primary to G9XD3D.DLL.
     * Preserve existing primary pixels in primary->staging whether target is
     * primary itself or an offscreen/backbuffer render target. */
    if (dd->gpu_owner == G9DD_GPU_PRIMARY && dd->primary != NULL) {
        G9DDSurface7 *prim = dd->primary;
        if (prim->has_gpu_content != 0u && prim->staging != NULL) {
            if (gpu_read_rect(prim, 0u, 0u, prim->w, prim->h,
                              prim->staging, prim->w, 0u, 0u)) {
                saved_primary_pixels = 1;
            }
        }
        g9_end();
        dd->gpu_owner = G9DD_GPU_NONE;
        dd->gpu_thread = 0u;
        dd->gpu_release_pending = 0u;
        if (g_gpu_dd == dd) {
            g_gpu_dd = NULL;
        }
        released_primary_gpu = 1;
    }

    hr = dd->fn_d3d_create(target->w, target->h, &inner);
    if (FAILED(hr) || inner == NULL) {
        GlobalFree(wrap);
        if (released_primary_gpu && dd->primary != NULL) {
            if (g9_begin((unsigned)dd->primary->w, (unsigned)dd->primary->h)) {
                dd->gpu_owner = G9DD_GPU_PRIMARY;
                dd->gpu_thread = GetCurrentThreadId();
                dd->gpu_release_pending = 0u;
                g_gpu_dd = dd;
                if (saved_primary_pixels && dd->primary->staging != NULL) {
                    (void)gpu_blit_tiled(0u, 0u, dd->primary->w, dd->primary->h,
                                         dd->primary->staging, dd->primary->w);
                }
            }
        }
        return FAILED(hr) ? hr : D3DERR_INITFAILED;
    }

    if (dd->primary != NULL && dd->primary->staging != NULL &&
        (saved_primary_pixels || dd->primary->staging_valid)) {
        if (dd->primary == target) {
            (void)gpu_blit_tiled(0u, 0u, target->w, target->h, target->staging, target->w);
            dd->primary->staging_dirty = 0u;
        } else {
            dd->primary->staging_valid = 1u;
            dd->primary->staging_dirty = 0u;
        }
    }

    if (SUCCEEDED(IDirect3DDevice7_GetCaps(inner, &live_caps))) {
        copy_bytes(&dd->d3d_caps, &live_caps, (DWORD)sizeof(live_caps));
        dd->d3d_caps_cached = 1u;
    }

    wrap->iface.lpVtbl = (IDirect3DDevice7Vtbl *)&g_d3ddev7_vtbl;
    wrap->d3d3_iface.lpVtbl = (IDirect3DDevice3Vtbl *)&g_d3ddev3_vtbl;
    wrap->magic = G9DD_MAGIC_D3DD;
    wrap->refcount = 1;
    wrap->dd = dd;
    wrap->target = target;
    wrap->inner = inner;
    copy_bytes(&wrap->clsid, rclsid, (DWORD)sizeof(GUID));
    wrap->is_d3d3 = 0u;
    wrap->in_scene = 0u;
    wrap->rendered = 0u;
    wrap->dirty_readback = 0u;

    atomic_add_u32(&dd->refcount, 1);
    atomic_add_u32(&target->refcount, 1);
    list_add_d3ddev(wrap);

    dd->active_d3d = wrap;
    dd->gpu_owner = G9DD_GPU_D3D;
    dd->gpu_thread = GetCurrentThreadId();
    dd->gpu_release_pending = 0u;
    dd->d3d_gpu_suspended = 0u;
    g_gpu_dd = dd;

    *device = &wrap->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d7_CreateVertexBuffer(
    IDirect3D7 *This,
    D3DVERTEXBUFFERDESC *desc,
    IDirect3DVertexBuffer7 **buffer,
    DWORD flags)
{
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    (void)desc; (void)flags;
    if (buffer != NULL) {
        *buffer = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE d3d7_EnumZBufferFormats(
    IDirect3D7 *This,
    REFCLSID device_iid,
    LPD3DENUMPIXELFORMATSCALLBACK cb,
    void *ctx)
{
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    (void)ctx;
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (device_iid == NULL || cb == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (!guid_equal(device_iid, &g_iid_idirect3dhal) &&
        !guid_equal(device_iid, &g_clsid_g9d3d7_inner)) {
        return D3DERR_INVALID_DEVICE;
    }
    if (ensure_d3d_module(dd)) {
        DDPIXELFORMAT pf;
        zero_bytes(&pf, sizeof(pf));
        pf.dwSize = sizeof(pf);
        pf.dwFlags = DDPF_ZBUFFER;
        pf.dwZBufferBitDepth = 16u;
        pf.dwZBitMask = 0xffffu;
        (void)cb(&pf, ctx);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d7_EvictManagedTextures(IDirect3D7 *This) {
    G9DirectDraw7 *dd = dd_from_d3d7(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return D3D_OK;
}

static const IDirect3D7Vtbl g_d3d7_vtbl = {
    d3d7_QueryInterface,
    d3d7_AddRef,
    d3d7_Release,
    d3d7_EnumDevices,
    d3d7_CreateDevice,
    d3d7_CreateVertexBuffer,
    d3d7_EnumZBufferFormats,
    d3d7_EvictManagedTextures
};

/* =========================================================================
 * IDirectDraw7 (30 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dd_QueryInterface(
    IDirectDraw7 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DirectDraw7 *dd;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    dd = dd_from_iface(This);
    if (dd == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirectdraw7)) {
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->iface;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirectdraw4)) {
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->dd4_iface;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirectdraw2)) {
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->dd2_iface;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirectdraw)) {
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->dd1_iface;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirect3d3)) {
        if (!ensure_d3d_module(dd)) {
            return E_NOINTERFACE;
        }
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->d3d3_iface;
        return S_OK;
    }
    if (guid_equal(riid, &g_iid_idirect3d7)) {
        if (!ensure_d3d_module(dd)) {
            return E_NOINTERFACE;
        }
        atomic_add_u32(&dd->refcount, 1);
        *ppvObject = &dd->d3d7_iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dd_AddRef(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (dd == NULL) {
        return 0u;
    }
    return atomic_add_u32(&dd->refcount, 1);
}

static DWORD compute_used_vidmem(const G9DirectDraw7 *dd);

static ULONG STDMETHODCALLTYPE dd_Release(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    ULONG remaining;

    if (dd == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&dd->refcount, -1);
    if (remaining == 0u) {
        list_remove_dd(dd);
        dd_restore_mode_internal(dd, 0);
        dd_subclass_remove(dd);
        if (dd->owned_device_hwnd != NULL) {
            if (IsWindow(dd->owned_device_hwnd)) {
                DestroyWindow(dd->owned_device_hwnd);
            }
            dd->owned_device_hwnd = NULL;
        }
        if (g_excl_dd == dd) {
            g_excl_dd = NULL;
        }
        if (dd->gpu_owner == G9DD_GPU_PRIMARY) {
            g9_end();
            dd->gpu_owner = G9DD_GPU_NONE;
            dd->gpu_thread = 0u;
            dd->gpu_release_pending = 0u;
        }
        if (g_gpu_dd == dd) {
            g_gpu_dd = NULL;
        }
        if (dd->hmod_d3d != NULL) {
            FreeLibrary(dd->hmod_d3d);
            dd->hmod_d3d = NULL;
        }
        dd->magic = 0u;
        GlobalFree(dd);
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE dd_Compact(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_CreateClipper(
    IDirectDraw7 *This,
    DWORD dwFlags,
    LPDIRECTDRAWCLIPPER *lplpDDClipper,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (dd == NULL) {
        if (lplpDDClipper != NULL) *lplpDDClipper = NULL;
        return DDERR_INVALIDOBJECT;
    }
    return create_clipper_obj(dwFlags, lplpDDClipper, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd_CreatePalette(
    IDirectDraw7 *This,
    DWORD dwFlags,
    LPPALETTEENTRY lpColorTable,
    LPDIRECTDRAWPALETTE *lplpDDPalette,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)dwFlags; (void)lpColorTable;
    if (lplpDDPalette != NULL) {
        *lplpDDPalette = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    return DDERR_UNSUPPORTED;
}

static G9DDSurface7 *alloc_local_surface(
    G9DirectDraw7 *dd,
    DWORD w,
    DWORD h,
    DWORD caps_flags,
    const DDPIXELFORMAT *pf,
    DWORD is_backbuffer)
{
    G9DDSurface7 *surf;
    DWORD byte_size;

    if (w == 0u || h == 0u || w > G9DD_MAX_OFFSCREEN_W || h > G9DD_MAX_OFFSCREEN_H) {
        return NULL;
    }
    byte_size = w * h * (DWORD)sizeof(DWORD);
    surf = (G9DDSurface7 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                       (DWORD)sizeof(G9DDSurface7));
    if (surf == NULL) {
        return NULL;
    }
    /* The single active G9XGPU render context supplies the D16 plane.
     * It has no CPU-accessible XRGB allocation or lockable address. */
    if (!(caps_flags & DDSCAPS_ZBUFFER)) {
        surf->pixels = (DWORD *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, byte_size);
        if (surf->pixels == NULL) {
            GlobalFree(surf);
            return NULL;
        }
    }

    surf->iface.lpVtbl = (IDirectDrawSurface7Vtbl *)&g_surf7_vtbl;
    init_legacy_views(surf);
    surf->magic = G9DD_MAGIC_SURF;
    surf->refcount = 1;
    surf->dd = dd;
    surf->w = w;
    surf->h = h;
    surf->caps.dwCaps = caps_flags;
    if (pf != NULL) {
        copy_bytes(&surf->pf, pf, (DWORD)sizeof(DDPIXELFORMAT));
    } else {
        fill_xrgb_pixelformat(&surf->pf);
    }
    surf->is_primary = 0u;
    surf->is_backbuffer = is_backbuffer;
    atomic_add_u32(&dd->refcount, 1);
    list_add_surface(surf);
    return surf;
}

static HRESULT STDMETHODCALLTYPE dd_CreateSurface(
    IDirectDraw7 *This,
    LPDDSURFACEDESC2 lpDDSurfaceDesc,
    LPDIRECTDRAWSURFACE7 *lplpDDSurface,
    IUnknown *pUnkOuter)
{
    const DWORD allowed_flags = (DWORD)(DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT |
                                        DDSD_PIXELFORMAT | DDSD_BACKBUFFERCOUNT |
                                        DDSD_TEXTURESTAGE | DDSD_MIPMAPCOUNT);
    const DWORD benign_caps2 = (DWORD)(DDSCAPS2_HINTSTATIC | DDSCAPS2_HINTDYNAMIC);
    G9DirectDraw7 *dd = dd_from_iface(This);
    DWORD flags, caps;

    if (lplpDDSurface != NULL) {
        *lplpDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (lpDDSurfaceDesc == NULL || lplpDDSurface == NULL ||
        lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }
    if (dd->coop_set == 0u) {
        return DDERR_NOCOOPERATIVELEVELSET;
    }

    flags = lpDDSurfaceDesc->dwFlags;
    if ((flags & DDSD_CAPS) == 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((flags & ~allowed_flags) != 0u) {
        return DDERR_UNSUPPORTED;
    }
    /* DDSD_TEXTURESTAGE describes preferred placement. The SDK creates
     * its lightmap for stage one even on single-stage devices, then uses
     * stage zero twice. This does not enable additional sampler stages. */
    if ((flags & DDSD_TEXTURESTAGE) != 0u) {
        if (lpDDSurfaceDesc->dwTextureStage >= 8u)
            return DDERR_INVALIDPARAMS;
        if (lpDDSurfaceDesc->dwTextureStage && !(lpDDSurfaceDesc->ddsCaps.dwCaps & DDSCAPS_TEXTURE))
            return DDERR_UNSUPPORTED;
    }
    if ((flags & DDSD_MIPMAPCOUNT) != 0u) {
        if (lpDDSurfaceDesc->dwMipMapCount == 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if (lpDDSurfaceDesc->dwMipMapCount > 1u &&
            !(lpDDSurfaceDesc->ddsCaps.dwCaps & DDSCAPS_MIPMAP)) {
            return DDERR_NOMIPMAPHW;
        }
    }
    /* The canonical 32-bit texels stay in system memory. SetTexture
     * uploads them to the single G9XGPU texture slot at bind time. */
    const DWORD manage_bits = DDSCAPS2_TEXTUREMANAGE | DDSCAPS2_D3DTEXTUREMANAGE;
    DWORD managed = lpDDSurfaceDesc->ddsCaps.dwCaps2 & manage_bits;
    if (managed && (!(lpDDSurfaceDesc->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    managed == manage_bits ||
                    (lpDDSurfaceDesc->ddsCaps.dwCaps & (DDSCAPS_SYSTEMMEMORY |
                        DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM))))
        return DDERR_INVALIDCAPS;
    if ((lpDDSurfaceDesc->ddsCaps.dwCaps2 & ~(benign_caps2 | manage_bits)) != 0u ||
        lpDDSurfaceDesc->ddsCaps.dwCaps3 != 0u ||
        lpDDSurfaceDesc->ddsCaps.dwCaps4 != 0u) {
        return DDERR_UNSUPPORTED;
    }

    caps = lpDDSurfaceDesc->ddsCaps.dwCaps;
    if ((caps & DDSCAPS_ZBUFFER) != 0u) {
        const DDPIXELFORMAT *pf = &lpDDSurfaceDesc->ddpfPixelFormat;
        DWORD w = lpDDSurfaceDesc->dwWidth, h = lpDDSurfaceDesc->dwHeight;
        G9DDSurface7 *z;
        if (!(flags & DDSD_PIXELFORMAT) || !ensure_d3d_module(dd))
            return DDERR_NOZBUFFERHW;
        if (flags != (DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
            !w || !h || w > G9D3D_MAX_WIDTH || h > G9D3D_MAX_HEIGHT)
            return DDERR_INVALIDPARAMS;
        if (caps & ~(DWORD)(DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY |
                            DDSCAPS_LOCALVIDMEM | DDSCAPS_3DDEVICE))
            return DDERR_INVALIDCAPS;
        if (pf->dwSize != sizeof(*pf) || pf->dwFlags != DDPF_ZBUFFER ||
            pf->dwZBufferBitDepth != 16u || pf->dwZBitMask != 0xffffu ||
            pf->dwStencilBitDepth || pf->dwStencilBitMask)
            return DDERR_INVALIDPIXELFORMAT;
        z = alloc_local_surface(dd, w, h, DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY |
                                DDSCAPS_LOCALVIDMEM, pf, 0u);
        if (!z) return DDERR_OUTOFVIDEOMEMORY;
        *lplpDDSurface = &z->iface;
        return DD_OK;
    }
    if ((caps & DDSCAPS_OVERLAY) != 0u) {
        return DDERR_NOOVERLAYHW;
    }
    if ((caps & DDSCAPS_MIPMAP) &&
        (caps & (DDSCAPS_TEXTURE | DDSCAPS_COMPLEX)) != (DDSCAPS_TEXTURE | DDSCAPS_COMPLEX)) {
        return DDERR_NOMIPMAPHW;
    }
    if ((caps & (DDSCAPS_PALETTE | DDSCAPS_ALPHA | DDSCAPS_PRIMARYSURFACELEFT |
                 DDSCAPS_MODEX | DDSCAPS_LIVEVIDEO | DDSCAPS_HWCODEC |
                 DDSCAPS_VIDEOPORT | DDSCAPS_NONLOCALVIDMEM | DDSCAPS_OWNDC)) != 0u) {
        return DDERR_UNSUPPORTED;
    }

    /* Primary surface creation. */
    if ((caps & DDSCAPS_PRIMARYSURFACE) != 0u) {
        const DWORD allowed_prim = (DWORD)(DDSCAPS_PRIMARYSURFACE | DDSCAPS_VIDEOMEMORY |
                                           DDSCAPS_LOCALVIDMEM | DDSCAPS_VISIBLE |
                                           DDSCAPS_FLIP | DDSCAPS_COMPLEX |
                                           DDSCAPS_3DDEVICE);
        G9DDSurface7 *surf;
        G9DDSurface7 *bbs[G9DD_MAX_BACKBUFFERS];
        DWORD pw, ph;
        DWORD bb_count = 0u;
        DWORD used_mem, needed_mem, i;

        if ((caps & ~allowed_prim) != 0u) {
            return DDERR_INVALIDCAPS;
        }
        if ((flags & (DDSD_WIDTH | DDSD_HEIGHT)) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if ((flags & DDSD_PIXELFORMAT) != 0u &&
            !is_supported_xrgb_pf(&lpDDSurfaceDesc->ddpfPixelFormat)) {
            return DDERR_INVALIDPIXELFORMAT;
        }
        if (dd->primary != NULL) {
            return DDERR_PRIMARYSURFACEALREADYEXISTS;
        }
        dd_refresh_focus_state(dd);
        if (dd_is_exclusive(dd) && (g_excl_dd != dd || dd->focus_lost != 0u)) {
            return DDERR_NOEXCLUSIVEMODE;
        }
        if ((caps & DDSCAPS_FLIP) != 0u) {
            if ((caps & DDSCAPS_COMPLEX) == 0u) {
                return DDERR_DDSCAPSCOMPLEXREQUIRED;
            }
            if (!dd_is_exclusive(dd)) {
                return DDERR_NOEXCLUSIVEMODE;
            }
            if ((flags & DDSD_BACKBUFFERCOUNT) == 0u ||
                lpDDSurfaceDesc->dwBackBufferCount == 0u) {
                return DDERR_INVALIDPARAMS;
            }
            if (lpDDSurfaceDesc->dwBackBufferCount > G9DD_MAX_BACKBUFFERS) {
                return DDERR_OUTOFVIDEOMEMORY;
            }
            bb_count = lpDDSurfaceDesc->dwBackBufferCount;
        } else if ((flags & DDSD_BACKBUFFERCOUNT) != 0u) {
            return DDERR_INVALIDPARAMS;
        }

        get_default_primary_size(dd, &pw, &ph);
        if (pw == 0u || ph == 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if (pw > G9DD_MAX_FRAME_W) {
            return DDERR_TOOBIGWIDTH;
        }
        if (ph > G9DD_MAX_FRAME_H) {
            return DDERR_TOOBIGHEIGHT;
        }
        if ((caps & DDSCAPS_3DDEVICE) != 0u && !ensure_d3d_module(dd)) {
            return DDERR_NO3D;
        }

        used_mem = compute_used_vidmem(dd);
        needed_mem = (1u + bb_count) * pw * ph * 4u;
        if (used_mem >= G9DD_VIDMEM_TOTAL || needed_mem > G9DD_VIDMEM_TOTAL - used_mem) {
            return DDERR_OUTOFVIDEOMEMORY;
        }

        for (i = 0u; i < G9DD_MAX_BACKBUFFERS; ++i) {
            bbs[i] = NULL;
        }
        {
            int acquired_gpu = 0;

            if (dd->gpu_owner == G9DD_GPU_NONE) {
                if (g_gpu_dd != NULL) {
                    HRESULT hr = yield_windowed_primary(g_gpu_dd);
                    if (FAILED(hr)) return hr;
                }
                if (!g9_begin((unsigned)pw, (unsigned)ph)) {
                    return DDERR_NODIRECTDRAWHW;
                }
                acquired_gpu = 1;
            } else if (!(dd->gpu_owner == G9DD_GPU_D3D &&
                         dd->active_d3d != NULL &&
                         g_gpu_dd == dd)) {
                return DDERR_SURFACEBUSY;
            }

            surf = (G9DDSurface7 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                               (DWORD)sizeof(G9DDSurface7));
            if (surf == NULL) {
                if (acquired_gpu) g9_end();
                return DDERR_OUTOFMEMORY;
            }
            surf->staging = (DWORD *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                                 pw * ph * (DWORD)sizeof(DWORD));
            if (surf->staging == NULL) {
                GlobalFree(surf);
                if (acquired_gpu) g9_end();
                return DDERR_OUTOFMEMORY;
            }

            if (bb_count > 0u) {
                DWORD bb_caps = (DWORD)(DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_COMPLEX |
                                        DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM);
                if ((caps & DDSCAPS_3DDEVICE) != 0u) {
                    bb_caps |= DDSCAPS_3DDEVICE;
                }
                for (i = 0u; i < bb_count; ++i) {
                    bbs[i] = alloc_local_surface(dd, pw, ph, bb_caps, NULL, 1u);
                    if (bbs[i] == NULL) {
                        DWORD j;
                        for (j = 0u; j < i; ++j) {
                            bbs[j]->flip_primary = NULL;
                            bbs[j]->flip_index = 0u;
                            IDirectDrawSurface7_Release(&bbs[j]->iface);
                        }
                        GlobalFree(surf->staging);
                        GlobalFree(surf);
                        if (acquired_gpu) g9_end();
                        return DDERR_OUTOFMEMORY;
                    }
                    bbs[i]->flip_primary = surf;
                    bbs[i]->flip_index = 1u + i;
                }
            }

            surf->iface.lpVtbl = (IDirectDrawSurface7Vtbl *)&g_surf7_vtbl;
            init_legacy_views(surf);
            surf->magic = G9DD_MAGIC_SURF;
            surf->refcount = 1;
            surf->dd = dd;
            surf->w = pw;
            surf->h = ph;
            fill_xrgb_pixelformat(&surf->pf);
            surf->caps.dwCaps = (DWORD)(DDSCAPS_PRIMARYSURFACE | DDSCAPS_VIDEOMEMORY |
                                        DDSCAPS_LOCALVIDMEM | DDSCAPS_VISIBLE);
            if (bb_count > 0u) {
                surf->caps.dwCaps |= (DWORD)(DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_FRONTBUFFER);
            }
            if ((caps & DDSCAPS_3DDEVICE) != 0u) {
                surf->caps.dwCaps |= DDSCAPS_3DDEVICE;
            }
            surf->is_primary = 1u;
            surf->primary_had_mode = dd->mode_set;
            surf->backbuffer_count = bb_count;
            surf->gdi_surface_idx = 0u;
            surf->staging_valid = acquired_gpu ? 0u : 1u;
            surf->staging_dirty = 0u;
            surf->flip_chain[0] = surf;
            for (i = 0u; i < bb_count; ++i) {
                surf->flip_chain[1u + i] = bbs[i];
            }

            atomic_add_u32(&dd->refcount, 1);
            list_add_surface(surf);
            dd->primary = surf;
            if (!dd_is_exclusive(dd)) {
                int sx = GetSystemMetrics(SM_CXSCREEN);
                int sy = GetSystemMetrics(SM_CYSCREEN);
                dd->desktop_w = (sx > 0) ? (DWORD)sx : 640u;
                dd->desktop_h = (sy > 0) ? (DWORD)sy : 480u;
                dd->desktop_bpp = get_desktop_bpp();
                dd->wrong_mode = 0u;
            }
            if (acquired_gpu) {
                dd->gpu_owner = G9DD_GPU_PRIMARY;
                dd->gpu_thread = GetCurrentThreadId();
                dd->gpu_release_pending = 0u;
                g_gpu_dd = dd;
            }
        }

        *lplpDDSurface = &surf->iface;
        return DD_OK;
    }

    /* Offscreen plain or bare offscreen 3D render target creation. */
    if ((caps & (DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE)) != 0u &&
        (caps & DDSCAPS_TEXTURE) == 0u) {
        const DWORD allowed_off = (DWORD)(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY |
                                          DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM |
                                          DDSCAPS_3DDEVICE | DDSCAPS_WRITEONLY);
        DWORD w, h, res_caps;
        G9DDSurface7 *surf;

        if ((caps & ~allowed_off) != 0u) {
            return DDERR_INVALIDCAPS;
        }
        if ((caps & DDSCAPS_SYSTEMMEMORY) != 0u && (caps & DDSCAPS_VIDEOMEMORY) != 0u) {
            return DDERR_INVALIDCAPS;
        }
        if ((flags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT)) {
            return DDERR_INVALIDPARAMS;
        }
        if ((flags & DDSD_BACKBUFFERCOUNT) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if ((flags & DDSD_PIXELFORMAT) != 0u &&
            !is_supported_xrgb_pf(&lpDDSurfaceDesc->ddpfPixelFormat)) {
            return DDERR_INVALIDPIXELFORMAT;
        }
        if ((caps & DDSCAPS_3DDEVICE) != 0u && !ensure_d3d_module(dd)) {
            return DDERR_NO3D;
        }

        w = lpDDSurfaceDesc->dwWidth;
        h = lpDDSurfaceDesc->dwHeight;
        if (w == 0u || h == 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if (w > G9DD_MAX_OFFSCREEN_W) {
            return DDERR_TOOBIGWIDTH;
        }
        if (h > G9DD_MAX_OFFSCREEN_H) {
            return DDERR_TOOBIGHEIGHT;
        }

        res_caps = DDSCAPS_OFFSCREENPLAIN;
        if ((caps & DDSCAPS_VIDEOMEMORY) != 0u) {
            DWORD used_mem = compute_used_vidmem(dd);
            DWORD needed_mem = w * h * 4u;
            if (used_mem >= G9DD_VIDMEM_TOTAL || needed_mem > G9DD_VIDMEM_TOTAL - used_mem) {
                return DDERR_OUTOFVIDEOMEMORY;
            }
            res_caps |= (DWORD)(DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM);
        } else {
            res_caps |= DDSCAPS_SYSTEMMEMORY;
        }
        if ((caps & DDSCAPS_3DDEVICE) != 0u) {
            res_caps |= DDSCAPS_3DDEVICE;
        }

        surf = alloc_local_surface(dd, w, h, res_caps, NULL, 0u);
        if (surf == NULL) {
            return DDERR_OUTOFMEMORY;
        }
        *lplpDDSurface = &surf->iface;
        return DD_OK;
    }

    /* A bounded texture chain, with one separately reference-counted surface per level. */
    if ((caps & DDSCAPS_TEXTURE) != 0u) {
        const DWORD mip_caps = (caps & DDSCAPS_MIPMAP) ? (DWORD)(DDSCAPS_MIPMAP | DDSCAPS_COMPLEX) : 0u;
        const DWORD allowed_tex = (DWORD)(DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY |
                                          DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM |
                                          DDSCAPS_WRITEONLY | mip_caps);
        const DDPIXELFORMAT *tex_pf = NULL;
        int req_sys = ((caps & DDSCAPS_SYSTEMMEMORY) != 0u);
        int req_vid = ((caps & (DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM)) != 0u);
        int use_vid = 0;
        DWORD w, h, bpp_bytes, needed_mem;
        G9DDSurface7 *surf;

        if ((caps & ~allowed_tex) != 0u) {
            return DDERR_INVALIDCAPS;
        }
        if (req_sys && req_vid) {
            return DDERR_INVALIDCAPS;
        }
        if ((flags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT)) {
            return DDERR_INVALIDPARAMS;
        }
        if ((flags & DDSD_BACKBUFFERCOUNT) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if ((flags & DDSD_PIXELFORMAT) != 0u) {
            if (!is_supported_tex_pf(&lpDDSurfaceDesc->ddpfPixelFormat)) {
                return DDERR_INVALIDPIXELFORMAT;
            }
            tex_pf = &lpDDSurfaceDesc->ddpfPixelFormat;
        }

        w = lpDDSurfaceDesc->dwWidth;
        h = lpDDSurfaceDesc->dwHeight;
        if (w == 0u || h == 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if (w > G9DD_MAX_TEX_W) {
            return DDERR_TOOBIGWIDTH;
        }
        if (h > G9DD_MAX_TEX_H) {
            return DDERR_TOOBIGHEIGHT;
        }

        DWORD levels = 1u;
        if (mip_caps) {
            for (DWORD dim = w > h ? w : h; dim > 1u; dim >>= 1)
                ++levels;
            if (flags & DDSD_MIPMAPCOUNT) {
                if (lpDDSurfaceDesc->dwMipMapCount > levels)
                    return DDERR_INVALIDPARAMS;
                levels = lpDDSurfaceDesc->dwMipMapCount;
            }
        }

        bpp_bytes = (tex_pf != NULL && g9_is565(tex_pf)) ? 2u : 4u;
        needed_mem = 0u;
        {
            DWORD lw = w, lh = h, rem;
            for (rem = levels; rem != 0u; --rem) {
                needed_mem += lw * lh * bpp_bytes;
                if (lw > 1u) lw >>= 1;
                if (lh > 1u) lh >>= 1;
            }
        }

        if (req_vid) {
            DWORD used_mem;
            if (!ensure_d3d_module(dd)) {
                return DDERR_NOTEXTUREHW;
            }
            used_mem = compute_used_vidmem(dd);
            if (used_mem >= G9DD_VIDMEM_TOTAL || needed_mem > G9DD_VIDMEM_TOTAL - used_mem) {
                return DDERR_OUTOFVIDEOMEMORY;
            }
            use_vid = 1;
        } else if (!managed && !req_sys && ensure_d3d_module(dd)) {
            DWORD used_mem = compute_used_vidmem(dd);
            if (used_mem < G9DD_VIDMEM_TOTAL && needed_mem <= G9DD_VIDMEM_TOTAL - used_mem) {
                use_vid = 1;
            }
        }

        /* Transfer each initial reference to the previous level. Releasing
         * the root on failure unwinds only the levels already constructed. */
        G9DDSurface7 **link = &surf;
        surf = NULL;
        for (DWORD remaining = levels; remaining; --remaining) {
            const DWORD placement = managed ? 0u :
                (use_vid ? (DWORD)(DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM) : (DWORD)DDSCAPS_SYSTEMMEMORY);
            G9DDSurface7 *level = alloc_local_surface(dd, w, h,
                DDSCAPS_TEXTURE | placement | mip_caps, tex_pf, 0u);
            if (!level) {
                if (surf) IDirectDrawSurface7_Release(&surf->iface);
                return DDERR_OUTOFMEMORY;
            }
            level->caps.dwCaps = DDSCAPS_TEXTURE | placement | mip_caps;
            level->caps.dwCaps2 = lpDDSurfaceDesc->ddsCaps.dwCaps2;
            if (remaining != levels)
                level->caps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
            if (flags & DDSD_TEXTURESTAGE)
                level->texture_stage = lpDDSurfaceDesc->dwTextureStage + 1u;
            if (mip_caps) level->mip_count = remaining;
            *link = level;
            link = &level->mip_next;
            if (w > 1u) w >>= 1;
            if (h > 1u) h >>= 1;
        }
        *lplpDDSurface = &surf->iface;
        return DD_OK;
    }

    return DDERR_INVALIDCAPS;
}

static HRESULT STDMETHODCALLTYPE dd_DuplicateSurface(
    IDirectDraw7 *This,
    LPDIRECTDRAWSURFACE7 lpDDSurface,
    LPDIRECTDRAWSURFACE7 *lplpDupDDSurface)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)lpDDSurface;
    if (lplpDupDDSurface != NULL) {
        *lplpDupDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

#define G9DD_DISPLAY_MODE_COUNT 10u

static const DWORD g_display_modes[G9DD_DISPLAY_MODE_COUNT][2] = {
    {  320u, 200u },
    {  320u, 240u },
    {  400u, 300u },
    {  512u, 384u },
    {  640u, 400u },
    {  640u, 480u },
    {  800u, 600u },
    { 1024u, 768u },
    { 1280u, 720u },
    { 1280u, 800u }
};

static DWORD live_refresh_rate(void) {
    unsigned t = g9_timing();
    return (t != 0u) ? (DWORD)(t >> 24) : 0u;
}

static HRESULT STDMETHODCALLTYPE dd_EnumDisplayModes(
    IDirectDraw7 *This,
    DWORD dwFlags,
    LPDDSURFACEDESC2 lpDDSurfaceDesc,
    LPVOID lpContext,
    LPDDENUMMODESCALLBACK2 lpEnumModesCallback)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    DWORD live_hz = live_refresh_rate();
    DWORD i;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumModesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & ~(DWORD)(DDEDM_REFRESHRATES | DDEDM_STANDARDVGAMODES)) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDSurfaceDesc != NULL && lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }

    for (i = 0u; i < G9DD_DISPLAY_MODE_COUNT; ++i) {
        DDSURFACEDESC2 m;
        if (lpDDSurfaceDesc != NULL) {
            if ((lpDDSurfaceDesc->dwFlags & DDSD_WIDTH) != 0u &&
                lpDDSurfaceDesc->dwWidth != g_display_modes[i][0]) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_HEIGHT) != 0u &&
                lpDDSurfaceDesc->dwHeight != g_display_modes[i][1]) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_PIXELFORMAT) != 0u &&
                !is_matching_mode_xrgb_pf(&lpDDSurfaceDesc->ddpfPixelFormat)) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_REFRESHRATE) != 0u &&
                lpDDSurfaceDesc->dwRefreshRate != 0u &&
                live_hz != 0u &&
                lpDDSurfaceDesc->dwRefreshRate != live_hz) {
                continue;
            }
        }
        zero_bytes(&m, (DWORD)sizeof(m));
        m.dwSize = (DWORD)sizeof(DDSURFACEDESC2);
        m.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        if ((dwFlags & DDEDM_REFRESHRATES) != 0u) {
            m.dwFlags |= DDSD_REFRESHRATE;
            m.dwRefreshRate = live_hz;
        }
        m.dwWidth = g_display_modes[i][0];
        m.dwHeight = g_display_modes[i][1];
        m.lPitch = (LONG)(g_display_modes[i][0] * 4u);
        fill_xrgb_pixelformat(&m.ddpfPixelFormat);
        if (lpEnumModesCallback(&m, lpContext) == DDENUMRET_CANCEL) {
            break;
        }
    }
    return DD_OK;
}

static int surface_matches_filter(const G9DDSurface7 *surf, const DDSURFACEDESC2 *flt) {
    if ((flt->dwFlags & DDSD_WIDTH) != 0u && surf->w != flt->dwWidth) {
        return 0;
    }
    if ((flt->dwFlags & DDSD_HEIGHT) != 0u && surf->h != flt->dwHeight) {
        return 0;
    }
    if ((flt->dwFlags & DDSD_CAPS) != 0u &&
        (surf->caps.dwCaps & flt->ddsCaps.dwCaps) != flt->ddsCaps.dwCaps) {
        return 0;
    }
    if ((flt->dwFlags & DDSD_PIXELFORMAT) != 0u) {
        if (surf->pf.dwFlags != flt->ddpfPixelFormat.dwFlags ||
            surf->pf.dwRGBBitCount != flt->ddpfPixelFormat.dwRGBBitCount) {
            return 0;
        }
    }
    return 1;
}

static HRESULT collect_matching_surfaces(
    G9DirectDraw7 *dd,
    DWORD dwFlags,
    const DDSURFACEDESC2 *flt,
    G9DDSurface7 ***out_arr,
    DWORD *out_count)
{
    const DWORD mode_bits = (DWORD)(DDENUMSURFACES_ALL | DDENUMSURFACES_MATCH | DDENUMSURFACES_NOMATCH);
    const DWORD allowed = (DWORD)(DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_CANBECREATED | mode_bits);
    DWORD mode;
    G9DDSurface7 *cur;
    G9DDSurface7 **arr = NULL;
    DWORD count = 0u, idx = 0u;

    *out_arr = NULL;
    *out_count = 0u;

    if ((dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDENUMSURFACES_CANBECREATED) != 0u) {
        if ((dwFlags & DDENUMSURFACES_DOESEXIST) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        return DDERR_UNSUPPORTED;
    }
    if ((dwFlags & DDENUMSURFACES_DOESEXIST) == 0u) {
        return DDERR_INVALIDPARAMS;
    }
    mode = dwFlags & mode_bits;
    if (mode != DDENUMSURFACES_ALL &&
        mode != DDENUMSURFACES_MATCH &&
        mode != DDENUMSURFACES_NOMATCH) {
        return DDERR_INVALIDPARAMS;
    }
    if (mode == DDENUMSURFACES_ALL) {
        if (flt != NULL) {
            return DDERR_INVALIDPARAMS;
        }
    } else if (flt == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd != dd || cur->magic != G9DD_MAGIC_SURF || cur->refcount <= 0) {
            continue;
        }
        if (mode == DDENUMSURFACES_MATCH && !surface_matches_filter(cur, flt)) {
            continue;
        }
        if (mode == DDENUMSURFACES_NOMATCH && surface_matches_filter(cur, flt)) {
            continue;
        }
        ++count;
    }
    if (count == 0u) {
        return DD_OK;
    }

    arr = (G9DDSurface7 **)GlobalAlloc(GMEM_FIXED, count * (DWORD)sizeof(G9DDSurface7 *));
    if (arr == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    for (cur = g_live_surfaces; cur != NULL && idx < count; cur = cur->next) {
        if (cur->dd != dd || cur->magic != G9DD_MAGIC_SURF || cur->refcount <= 0) {
            continue;
        }
        if (mode == DDENUMSURFACES_MATCH && !surface_matches_filter(cur, flt)) {
            continue;
        }
        if (mode == DDENUMSURFACES_NOMATCH && surface_matches_filter(cur, flt)) {
            continue;
        }
        IDirectDrawSurface7_AddRef(&cur->iface);
        arr[idx++] = cur;
    }
    *out_arr = arr;
    *out_count = idx;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_EnumSurfaces(
    IDirectDraw7 *This,
    DWORD dwFlags,
    LPDDSURFACEDESC2 lpDDSD,
    LPVOID lpContext,
    LPDDENUMSURFACESCALLBACK7 lpEnumSurfacesCallback)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 **arr = NULL;
    DWORD count = 0u, i;
    HRESULT hr;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumSurfacesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDSD != NULL && lpDDSD->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }

    hr = collect_matching_surfaces(dd, dwFlags, lpDDSD, &arr, &count);
    if (FAILED(hr) || count == 0u) {
        return hr;
    }
    for (i = 0u; i < count; ++i) {
        DDSURFACEDESC2 desc;
        fill_surface_desc(arr[i], &desc);
        if (lpEnumSurfacesCallback(&arr[i]->iface, &desc, lpContext) == DDENUMRET_CANCEL) {
            DWORD j;
            for (j = i + 1u; j < count; ++j) {
                IDirectDrawSurface7_Release(&arr[j]->iface);
            }
            break;
        }
    }
    GlobalFree(arr);
    return DD_OK;
}

static G9DDSurface7 *dd_current_gdi_surface(G9DirectDraw7 *dd) {
    if (dd->primary == NULL) {
        return NULL;
    }
    if (dd->primary->backbuffer_count > 0u &&
        dd->primary->gdi_surface_idx <= dd->primary->backbuffer_count &&
        dd->primary->flip_chain[dd->primary->gdi_surface_idx] != NULL) {
        return dd->primary->flip_chain[dd->primary->gdi_surface_idx];
    }
    return dd->primary;
}

static HRESULT STDMETHODCALLTYPE dd_FlipToGDISurface(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 *prim;
    DWORD i;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dd);
    prim = dd->primary;
    if (prim == NULL) {
        return DD_OK;
    }
    if (prim->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (dd->active_d3d != NULL && dd->active_d3d->in_scene != 0u) {
        return DDERR_SURFACEBUSY;
    }
    for (i = 0u; i <= prim->backbuffer_count; ++i) {
        if (prim->flip_chain[i] != NULL && prim->flip_chain[i]->locked != 0u) {
            return DDERR_SURFACEBUSY;
        }
    }

    if (dd->gpu_owner == G9DD_GPU_PRIMARY && prim->staging_dirty != 0u) {
        if (!gpu_read_rect(prim, 0u, 0u, prim->w, prim->h,
                           prim->staging, prim->w, 0u, 0u)) {
            return DDERR_GENERIC;
        }
        prim->staging_dirty = 0u;
    }
    if (prim->backbuffer_count > 0u && prim->gdi_surface_idx != 0u) {
        flip_chain_rotate_left(prim, prim->gdi_surface_idx);
    }
    prim->staging_valid = 1u;
    prim->staging_dirty = 0u;

    /* Drop G9_SHOW scanout lease immediately so GDI dialogs/menus appear. */
    dd_suspend_gpu(dd);
    dd->gdi_flipped = 1u;

    if (dd_is_exclusive(dd) && (dd->coop_flags & DDSCL_NOWINDOWCHANGES) == 0u &&
        dd->hwnd != NULL && IsWindow(dd->hwnd)) {
        dd->in_wnd_change = 1u;
        (void)SetWindowPos(dd->hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                           (UINT)(SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        dd->in_wnd_change = 0u;
    }
    (void)present_primary_staging(prim);
    return DD_OK;
}

static int valid_ddcaps_size(DWORD sz) {
    return (sz == (DWORD)sizeof(DDCAPS_DX7) ||
            sz == (DWORD)sizeof(DDCAPS_DX5) ||
            sz == (DWORD)sizeof(DDCAPS_DX3) ||
            sz == G9DD_DDCAPS_DX1_SIZE);
}

static DWORD compute_used_vidmem(const G9DirectDraw7 *dd) {
    const G9DDSurface7 *cur;
    DWORD used = 0u;
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && (cur->caps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0u) {
            DWORD bpp_bytes = ((cur->caps.dwCaps & DDSCAPS_ZBUFFER) != 0u ||
                               g9_is565(&cur->pf)) ? 2u : 4u;
            DWORD bytes = cur->w * cur->h * bpp_bytes;
            if (bytes > G9DD_VIDMEM_TOTAL - used) {
                return G9DD_VIDMEM_TOTAL;
            }
            used += bytes;
        }
    }
    return used;
}

static HRESULT STDMETHODCALLTYPE dd_GetCaps(
    IDirectDraw7 *This,
    LPDDCAPS lpDDDriverCaps,
    LPDDCAPS lpDDHELCaps)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    DWORD used, vid_free;
    int has_d3d;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDDriverCaps == NULL && lpDDHELCaps == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDDriverCaps != NULL && !valid_ddcaps_size(lpDDDriverCaps->dwSize)) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDHELCaps != NULL && !valid_ddcaps_size(lpDDHELCaps->dwSize)) {
        return DDERR_INVALIDPARAMS;
    }

    has_d3d = ensure_d3d_module(dd);
    used = compute_used_vidmem(dd);
    vid_free = (used < G9DD_VIDMEM_TOTAL) ? (G9DD_VIDMEM_TOTAL - used) : 0u;

    if (lpDDDriverCaps != NULL) {
        DDCAPS_DX7 drv;
        DWORD saved_sz = lpDDDriverCaps->dwSize;
        DWORD surf_caps = (DWORD)(DDSCAPS_PRIMARYSURFACE | DDSCAPS_OFFSCREENPLAIN |
                                  DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_BACKBUFFER |
                                  DDSCAPS_FRONTBUFFER | DDSCAPS_VIDEOMEMORY |
                                  DDSCAPS_LOCALVIDMEM);
        if (has_d3d) {
            surf_caps |= DDSCAPS_3DDEVICE | DDSCAPS_ZBUFFER | DDSCAPS_TEXTURE;
        }
        zero_bytes(&drv, (DWORD)sizeof(drv));
        drv.dwSize = saved_sz;
        drv.dwCaps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL |
                             DDCAPS_CANBLTSYSMEM | DDCAPS_CANCLIP);
        if (has_d3d) {
            drv.dwCaps |= DDCAPS_3D;
            drv.dwZBufferBitDepths = DDBD_16;
        }
        drv.dwCaps2 = (DWORD)(DDCAPS2_CANRENDERWINDOWED | DDCAPS2_NOPAGELOCKREQUIRED |
                              DDCAPS2_FLIPNOVSYNC | DDCAPS2_WIDESURFACES);
        if (has_d3d) {
            drv.dwCaps2 |= DDCAPS2_NO2DDURING3DSCENE;
        }
        drv.dwVidMemTotal = G9DD_VIDMEM_TOTAL;
        drv.dwVidMemFree = vid_free;
        drv.dwRops[0xCCu >> 5] = (1u << (0xCCu & 31u)); /* SRCCOPY only */
        drv.ddsOldCaps.dwCaps = surf_caps;
        drv.dwSVBCaps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL);
        drv.dwSVBRops[0xCCu >> 5] = (1u << (0xCCu & 31u));
        drv.dwVSBCaps = DDCAPS_BLT;
        drv.dwVSBRops[0xCCu >> 5] = (1u << (0xCCu & 31u));
        drv.dwSSBCaps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL);
        drv.dwSSBRops[0xCCu >> 5] = (1u << (0xCCu & 31u));
        drv.ddsCaps.dwCaps = surf_caps;
        copy_bytes(lpDDDriverCaps, &drv, saved_sz);
    }

    if (lpDDHELCaps != NULL) {
        DDCAPS_DX7 hel;
        DWORD saved_sz = lpDDHELCaps->dwSize;
        zero_bytes(&hel, (DWORD)sizeof(hel));
        hel.dwSize = saved_sz;
        hel.dwCaps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_CANBLTSYSMEM);
        hel.dwRops[0xCCu >> 5] = (1u << (0xCCu & 31u));
        hel.dwSSBCaps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL);
        hel.dwSSBRops[0xCCu >> 5] = (1u << (0xCCu & 31u));
        hel.ddsOldCaps.dwCaps = (DWORD)(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY |
                                        DDSCAPS_TEXTURE);
        hel.ddsCaps.dwCaps = hel.ddsOldCaps.dwCaps;
        copy_bytes(lpDDHELCaps, &hel, saved_sz);
    }

    return DD_OK;
}

static void fill_display_mode_desc(const G9DirectDraw7 *dd, DDSURFACEDESC2 *out) {
    DWORD w, h, refresh = 0u;

    if (dd->mode_set != 0u) {
        w = dd->mode_w;
        h = dd->mode_h;
        refresh = dd->mode_refresh;
    } else if (g_excl_dd != NULL && g_excl_dd->mode_set != 0u && g_excl_dd->focus_lost == 0u) {
        w = g_excl_dd->mode_w;
        h = g_excl_dd->mode_h;
        refresh = g_excl_dd->mode_refresh;
    } else {
        int sx = GetSystemMetrics(SM_CXSCREEN);
        int sy = GetSystemMetrics(SM_CYSCREEN);
        w = (sx > 0) ? (DWORD)sx : 640u;
        h = (sy > 0) ? (DWORD)sy : 480u;
    }
    if (refresh == 0u) {
        refresh = live_refresh_rate();
    }

    zero_bytes(out, (DWORD)sizeof(*out));
    out->dwSize = (DWORD)sizeof(DDSURFACEDESC2);
    out->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    if (refresh != 0u) {
        out->dwFlags |= DDSD_REFRESHRATE;
        out->dwRefreshRate = refresh;
    }
    out->dwWidth = w;
    out->dwHeight = h;
    out->lPitch = (LONG)(w * 4u);
    fill_xrgb_pixelformat(&out->ddpfPixelFormat);
}

static HRESULT STDMETHODCALLTYPE dd_GetDisplayMode(
    IDirectDraw7 *This,
    LPDDSURFACEDESC2 lpDDSurfaceDesc)
{
    G9DirectDraw7 *dd = dd_from_iface(This);

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDSurfaceDesc == NULL || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }
    fill_display_mode_desc(dd, lpDDSurfaceDesc);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetFourCCCodes(
    IDirectDraw7 *This,
    LPDWORD lpNumCodes,
    LPDWORD lpCodes)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)lpCodes;
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpNumCodes == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lpNumCodes = 0u;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetGDISurface(
    IDirectDraw7 *This,
    LPDIRECTDRAWSURFACE7 *lplpGDIDDSurface)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 *gdi;

    if (lplpGDIDDSurface != NULL) {
        *lplpGDIDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpGDIDDSurface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    gdi = dd_current_gdi_surface(dd);
    if (gdi == NULL) {
        return DDERR_NOTFOUND;
    }
    atomic_add_u32(&gdi->refcount, 1);
    *lplpGDIDDSurface = &gdi->iface;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetMonitorFrequency(
    IDirectDraw7 *This,
    LPDWORD lpdwFrequency)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (!dd) return DDERR_INVALIDOBJECT;
    if (!lpdwFrequency) return DDERR_INVALIDPARAMS;
    unsigned t = g9_timing();
    if (!t) return DDERR_NOVSYNCHW;
    *lpdwFrequency = t >> 24;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetScanLine(
    IDirectDraw7 *This,
    LPDWORD lpdwScanLine)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (!dd) return DDERR_INVALIDOBJECT;
    if (!lpdwScanLine) return DDERR_INVALIDPARAMS;
    unsigned t = g9_timing();
    if (!t) return DDERR_NOVSYNCHW;
    if (t & 65536u) return DDERR_VERTICALBLANKINPROGRESS;
    DWORD h = dd->mode_set ? dd->mode_h : (DWORD)GetSystemMetrics(SM_CYSCREEN);
    *lpdwScanLine = ((t & 65535u)*h) >> 16;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetVerticalBlankStatus(
    IDirectDraw7 *This,
    WINBOOL *lpbIsInVB)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (!dd) return DDERR_INVALIDOBJECT;
    if (!lpbIsInVB) return DDERR_INVALIDPARAMS;
    unsigned t = g9_timing();
    if (!t) return DDERR_NOVSYNCHW;
    *lpbIsInVB = (t & 65536u) != 0;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_Initialize(IDirectDraw7 *This, GUID *lpGUID) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)lpGUID;
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE dd_RestoreDisplayMode(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (dd->active_d3d != NULL && dd->active_d3d->in_scene != 0u) {
        return DDERR_SURFACEBUSY;
    }
    dd_restore_mode_internal(dd, 1);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_SetCooperativeLevel(
    IDirectDraw7 *This,
    HWND hWnd,
    DWORD dwFlags)
{
    const DWORD allowed = (DWORD)(DDSCL_NORMAL | DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN |
                                  DDSCL_ALLOWREBOOT | DDSCL_NOWINDOWCHANGES |
                                  DDSCL_ALLOWMODEX | DDSCL_MULTITHREADED |
                                  DDSCL_FPUSETUP | DDSCL_FPUPRESERVE |
                                  DDSCL_SETFOCUSWINDOW | DDSCL_SETDEVICEWINDOW |
                                  DDSCL_CREATEDEVICEWINDOW);
    G9DirectDraw7 *dd = dd_from_iface(This);
    int is_normal, is_excl, is_fs, is_focus, is_dev, is_create_dev;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if ((dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDSCL_FPUSETUP) != 0u && (dwFlags & DDSCL_FPUPRESERVE) != 0u) {
        return DDERR_INVALIDPARAMS;
    }

    is_normal = (dwFlags & DDSCL_NORMAL) != 0u;
    is_excl = (dwFlags & DDSCL_EXCLUSIVE) != 0u;
    is_fs = (dwFlags & DDSCL_FULLSCREEN) != 0u;
    is_focus = (dwFlags & DDSCL_SETFOCUSWINDOW) != 0u;
    is_dev = (dwFlags & DDSCL_SETDEVICEWINDOW) != 0u;
    is_create_dev = (dwFlags & DDSCL_CREATEDEVICEWINDOW) != 0u;

    if (is_focus && (is_dev || is_create_dev)) {
        return DDERR_INVALIDPARAMS;
    }
    if (is_dev && is_create_dev) {
        return DDERR_INVALIDPARAMS;
    }

    /* Standalone DDSCL_SETFOCUSWINDOW registers the focus window prior to
     * DDSCL_SETDEVICEWINDOW or DDSCL_CREATEDEVICEWINDOW. */
    if (is_focus && !is_normal && !is_excl && !is_fs) {
        if ((dwFlags & DDSCL_ALLOWMODEX) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        if (hWnd == NULL || !IsWindow(hWnd)) {
            return DDERR_INVALIDPARAMS;
        }
        if (dd->focus_hwnd != NULL && dd->focus_hwnd != hWnd) {
            return DDERR_HWNDALREADYSET;
        }
        dd->focus_hwnd = hWnd;
        return DD_OK;
    }

    if (is_normal && (is_excl || is_fs)) {
        return DDERR_INVALIDPARAMS;
    }
    if (!is_normal && !(is_excl && is_fs)) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDSCL_ALLOWMODEX) != 0u && !(is_excl && is_fs)) {
        return DDERR_INVALIDPARAMS;
    }
    if (is_create_dev && !(is_excl && is_fs)) {
        return DDERR_INVALIDPARAMS;
    }

    if (is_dev) {
        if (dd->focus_hwnd == NULL || !IsWindow(dd->focus_hwnd)) {
            return DDERR_NOFOCUSWINDOW;
        }
        if (hWnd == NULL || !IsWindow(hWnd)) {
            return DDERR_INVALIDPARAMS;
        }
    } else if (is_create_dev) {
        if (dd->focus_hwnd == NULL || !IsWindow(dd->focus_hwnd)) {
            return DDERR_NOFOCUSWINDOW;
        }
        if (hWnd != NULL && !IsWindow(hWnd)) {
            return DDERR_INVALIDPARAMS;
        }
    } else {
        if (is_excl && (hWnd == NULL || !IsWindow(hWnd))) {
            return DDERR_INVALIDPARAMS;
        }
        if (hWnd != NULL && !IsWindow(hWnd)) {
            return DDERR_INVALIDPARAMS;
        }
    }

    if (is_excl && is_fs) {
        HWND new_focus = (is_dev || is_create_dev) ? dd->focus_hwnd : hWnd;
        HWND new_dev;

        if (g_excl_dd != NULL && g_excl_dd != dd) {
            HWND other_fw = dd_effective_focus_hwnd(g_excl_dd);
            if (other_fw != NULL && !IsWindow(other_fw)) {
                dd_handle_window_destroy(g_excl_dd);
            } else {
                return DDERR_EXCLUSIVEMODEALREADYSET;
            }
        }
        if (dd_is_exclusive(dd) && dd_effective_focus_hwnd(dd) != new_focus) {
            return DDERR_HWNDALREADYSET;
        }

        if (is_create_dev) {
            if (dd->owned_device_hwnd == NULL || !IsWindow(dd->owned_device_hwnd)) {
                dd->owned_device_hwnd = CreateWindowExA(
                    0u, "STATIC", "Glass9xDD", (DWORD)WS_POPUP,
                    0, 0, 640, 480, new_focus, NULL, g_ddraw_hinst, NULL);
                if (dd->owned_device_hwnd == NULL) {
                    return DDERR_GENERIC;
                }
            }
            new_dev = dd->owned_device_hwnd;
        } else {
            new_dev = hWnd;
        }

        dd->focus_hwnd = new_focus;
        dd->hwnd = new_dev;
        dd->coop_flags = dwFlags;
        dd->coop_set = 1u;
        dd->focus_lost = 0u;
        dd->wrong_mode = 0u;
        dd->gdi_flipped = 0u;
        g_excl_dd = dd;

        dd_subclass_install(dd, new_focus);
        if ((dwFlags & DDSCL_NOWINDOWCHANGES) == 0u) {
            dd_save_window_state(dd);
            if (IsWindowVisible(new_dev)) {
                dd_apply_fullscreen_window(dd);
            }
        }
        return DD_OK;
    }

    /* DDSCL_NORMAL (windowed) */
    if (dd_is_exclusive(dd)) {
        dd_restore_mode_internal(dd, 1);
        dd_subclass_remove(dd);
        if (dd->owned_device_hwnd != NULL) {
            if (IsWindow(dd->owned_device_hwnd)) {
                DestroyWindow(dd->owned_device_hwnd);
            }
            dd->owned_device_hwnd = NULL;
        }
        if (g_excl_dd == dd) {
            g_excl_dd = NULL;
        }
        dd->focus_lost = 0u;
        dd->focus_observed = 0u;
        dd->gdi_flipped = 0u;
    } else {
        dd->mode_set = 0u;
        dd->mode_w = 0u;
        dd->mode_h = 0u;
        dd->mode_refresh = 0u;
    }
    dd->hwnd = hWnd;
    /* Normal cooperation uses hwnd as an implicit fallback. Only an
     * explicitly registered focus window can block a new registration. */
    dd->focus_hwnd = is_dev ? dd->focus_hwnd : NULL;
    dd->coop_flags = dwFlags;
    dd->coop_set = 1u;
    dd->wrong_mode = 0u;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_SetDisplayMode(
    IDirectDraw7 *This,
    DWORD dwWidth,
    DWORD dwHeight,
    DWORD dwBPP,
    DWORD dwRefreshRate,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 *cur;
    DWORD live_hz;
    int mode_changed;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dd);
    if (!dd_is_exclusive(dd) || g_excl_dd != dd || dd->focus_lost != 0u) {
        return DDERR_NOEXCLUSIVEMODE;
    }
    if (dwFlags != 0u) {
        return DDERR_UNSUPPORTED;
    }
    if (dwBPP != 32u) {
        return DDERR_UNSUPPORTEDMODE;
    }
    if (dwWidth == 0u || dwHeight == 0u ||
        dwWidth > G9DD_MAX_FRAME_W || dwHeight > G9DD_MAX_FRAME_H) {
        return DDERR_INVALIDMODE;
    }

    live_hz = live_refresh_rate();
    if (dwRefreshRate != 0u) {
        if (live_hz != 0u && dwRefreshRate != live_hz) {
            return DDERR_UNSUPPORTEDMODE;
        }
        if (live_hz == 0u && dwRefreshRate != 60u) {
            return DDERR_UNSUPPORTEDMODE;
        }
    }

    if (dd->active_d3d != NULL && dd->active_d3d->in_scene != 0u) {
        return DDERR_SURFACEBUSY;
    }
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && cur->locked != 0u) {
            return DDERR_LOCKEDSURFACES;
        }
    }

    mode_changed = (dd->mode_set == 0u ||
                    dd->mode_w != dwWidth ||
                    dd->mode_h != dwHeight ||
                    dd->mode_refresh != dwRefreshRate) ? 1 : 0;

    dd->mode_w = dwWidth;
    dd->mode_h = dwHeight;
    dd->mode_refresh = dwRefreshRate;
    dd->mode_set = 1u;
    dd->wrong_mode = 0u;
    dd->gdi_flipped = 0u;

    if (mode_changed) {
        int has_vidmem = 0;
        for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
            if (cur->dd == dd && (cur->caps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0u) {
                has_vidmem = 1;
                break;
            }
        }
        if (has_vidmem) {
            dd_mark_vidmem_surfaces_lost(dd);
            dd_suspend_gpu(dd);
        }
    }

    dd_try_cds_mode(dd, dwWidth, dwHeight, dwBPP, dwRefreshRate);
    dd_apply_fullscreen_window(dd);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_WaitForVerticalBlank(
    IDirectDraw7 *This,
    DWORD dwFlags,
    HANDLE hEvent)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)hEvent;
    if (!dd) return DDERR_INVALIDOBJECT;
    if (dwFlags == DDWAITVB_BLOCKBEGINEVENT) return DDERR_UNSUPPORTED;
    if (dwFlags != DDWAITVB_BLOCKBEGIN && dwFlags != DDWAITVB_BLOCKEND)
        return DDERR_INVALIDPARAMS;
    DWORD start = GetTickCount();
    unsigned target = dwFlags == DDWAITVB_BLOCKBEGIN ? 65536u : 0u;
    unsigned prev = g9_timing();
    if (!prev) return DDERR_NOVSYNCHW;
    for (unsigned i=0; i<1000000u && GetTickCount()-start < 250u; ++i) {
        unsigned t = g9_timing();
        if (!t) break;
        if (((t^prev) & 65536u) && (t & 65536u) == target) return DD_OK;
        prev = t;
    }
    return DDERR_NOVSYNCHW;
}

static HRESULT STDMETHODCALLTYPE dd_GetAvailableVidMem(
    IDirectDraw7 *This,
    LPDDSCAPS2 lpDDCaps,
    LPDWORD lpdwTotal,
    LPDWORD lpdwFree)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    DWORD total = G9DD_VIDMEM_TOTAL;
    DWORD used, free_mem;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDCaps == NULL || (lpdwTotal == NULL && lpdwFree == NULL)) {
        return DDERR_INVALIDPARAMS;
    }
    if ((lpDDCaps->dwCaps & (DDSCAPS_NONLOCALVIDMEM | DDSCAPS_OVERLAY)) != 0u ||
        (lpDDCaps->dwCaps2 & (DDSCAPS2_CUBEMAP | DDSCAPS2_VOLUME)) != 0u) {
        if (lpdwTotal != NULL) *lpdwTotal = 0u;
        if (lpdwFree != NULL) *lpdwFree = 0u;
        return DD_OK;
    }
    if ((lpDDCaps->dwCaps & DDSCAPS_TEXTURE) != 0u) {
        if (!ensure_d3d_module(dd) || (lpDDCaps->dwCaps & DDSCAPS_ZBUFFER) != 0u) {
            if (lpdwTotal != NULL) *lpdwTotal = 0u;
            if (lpdwFree != NULL) *lpdwFree = 0u;
            return DD_OK;
        }
    }
    if ((lpDDCaps->dwCaps & DDSCAPS_ZBUFFER) != 0u) {
        DWORD z_used = 0u;
        const G9DDSurface7 *cur;
        if (!ensure_d3d_module(dd)) {
            if (lpdwTotal != NULL) *lpdwTotal = 0u;
            if (lpdwFree != NULL) *lpdwFree = 0u;
            return DD_OK;
        }
        for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
            if (cur->dd == dd && (cur->caps.dwCaps & DDSCAPS_ZBUFFER) != 0u) {
                DWORD zb = cur->w * cur->h * 2u;
                z_used = (zb > G9DD_ZBUF_VIDMEM - z_used) ? G9DD_ZBUF_VIDMEM : (z_used + zb);
            }
        }
        if (lpdwTotal != NULL) *lpdwTotal = G9DD_ZBUF_VIDMEM;
        if (lpdwFree != NULL) *lpdwFree = (z_used < G9DD_ZBUF_VIDMEM) ? (G9DD_ZBUF_VIDMEM - z_used) : 0u;
        return DD_OK;
    }
    used = compute_used_vidmem(dd);
    free_mem = (used < total) ? (total - used) : 0u;
    if (lpdwTotal != NULL) {
        *lpdwTotal = total;
    }
    if (lpdwFree != NULL) {
        *lpdwFree = free_mem;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetSurfaceFromDC(
    IDirectDraw7 *This,
    HDC hdc,
    LPDIRECTDRAWSURFACE7 *pSurf)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 *cur;

    if (pSurf != NULL) {
        *pSurf = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (hdc == NULL || pSurf == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && cur->locked != 0u && cur->texture_dc == hdc) {
            IDirectDrawSurface7_AddRef(&cur->iface);
            *pSurf = &cur->iface;
            return DD_OK;
        }
    }
    return DDERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE dd_RestoreAllSurfaces(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    G9DDSurface7 *cur;
    HRESULT hr;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    hr = check_coop_for_restore(dd);
    if (FAILED(hr)) {
        return hr;
    }

    if (dd->primary != NULL) {
        hr = surf_Restore(&dd->primary->iface);
        if (FAILED(hr)) {
            return hr;
        }
    }
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && !cur->is_primary && !cur->is_backbuffer && cur->lost != 0u) {
            hr = surf_Restore(&cur->iface);
            if (FAILED(hr)) {
                return hr;
            }
        }
    }
    if (dd->primary == NULL && dd->active_d3d != NULL && dd->d3d_gpu_suspended != 0u) {
        hr = dd_resume_d3d_gpu(dd);
        if (FAILED(hr)) {
            return hr;
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_TestCooperativeLevel(IDirectDraw7 *This) {
    G9DirectDraw7 *dd = dd_from_iface(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dd_refresh_focus_state(dd);
    if (dd_is_exclusive(dd)) {
        if (g_excl_dd != dd || dd->focus_lost != 0u) {
            return DDERR_NOEXCLUSIVEMODE;
        }
        if (dd->wrong_mode != 0u) {
            return DDERR_WRONGMODE;
        }
        return DD_OK;
    }
    if (g_excl_dd != NULL && g_excl_dd != dd && g_excl_dd->focus_lost == 0u) {
        return DDERR_EXCLUSIVEMODEALREADYSET;
    }
    if (dd->wrong_mode != 0u) {
        return DDERR_WRONGMODE;
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_GetDeviceIdentifier(
    IDirectDraw7 *This,
    LPDDDEVICEIDENTIFIER2 pDDDI,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_iface(This);

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pDDDI == NULL || (dwFlags & ~(DWORD)DDGDI_GETHOSTIDENTIFIER) != 0u) {
        return DDERR_INVALIDPARAMS;
    }

    zero_bytes(pDDDI, (DWORD)sizeof(*pDDDI));
    copy_cstr(pDDDI->szDriver, MAX_DDDEVICEID_STRING, "G9XGPU.DLL");
    copy_cstr(pDDDI->szDescription, MAX_DDDEVICEID_STRING, g9_renderer());
    pDDDI->liDriverVersion.HighPart = 0x00040000;
    pDDDI->liDriverVersion.LowPart = 0x00010000;
    copy_bytes(&pDDDI->guidDeviceIdentifier, &g_guid_g9ddraw_dev, (DWORD)sizeof(GUID));
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd_StartModeTest(
    IDirectDraw7 *This,
    LPSIZE pModes,
    DWORD dwNumModes,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)pModes; (void)dwNumModes; (void)dwFlags;
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dd_EvaluateMode(
    IDirectDraw7 *This,
    DWORD dwFlags,
    DWORD *pTimeout)
{
    G9DirectDraw7 *dd = dd_from_iface(This);
    (void)dwFlags; (void)pTimeout;
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static const IDirectDraw7Vtbl g_dd7_vtbl = {
    dd_QueryInterface,
    dd_AddRef,
    dd_Release,
    dd_Compact,
    dd_CreateClipper,
    dd_CreatePalette,
    dd_CreateSurface,
    dd_DuplicateSurface,
    dd_EnumDisplayModes,
    dd_EnumSurfaces,
    dd_FlipToGDISurface,
    dd_GetCaps,
    dd_GetDisplayMode,
    dd_GetFourCCCodes,
    dd_GetGDISurface,
    dd_GetMonitorFrequency,
    dd_GetScanLine,
    dd_GetVerticalBlankStatus,
    dd_Initialize,
    dd_RestoreDisplayMode,
    dd_SetCooperativeLevel,
    dd_SetDisplayMode,
    dd_WaitForVerticalBlank,
    dd_GetAvailableVidMem,
    dd_GetSurfaceFromDC,
    dd_RestoreAllSurfaces,
    dd_TestCooperativeLevel,
    dd_GetDeviceIdentifier,
    dd_StartModeTest,
    dd_EvaluateMode
};

/* =========================================================================
 * Authentic Legacy IDirectDraw v1 (23 vtable slots, embedded in G9DirectDraw7)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dd1_QueryInterface(
    IDirectDraw *This,
    REFIID riid,
    void **ppvObject)
{
    G9DirectDraw7 *dd;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    dd = dd_from_dd1(This);
    if (dd == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return dd_QueryInterface(&dd->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE dd1_AddRef(IDirectDraw *This) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_AddRef(&dd->iface);
}

static ULONG STDMETHODCALLTYPE dd1_Release(IDirectDraw *This) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_Release(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd1_Compact(IDirectDraw *This) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_Compact(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd1_CreateClipper(
    IDirectDraw *This,
    DWORD dwFlags,
    LPDIRECTDRAWCLIPPER *lplpDDClipper,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        if (lplpDDClipper != NULL) *lplpDDClipper = NULL;
        return DDERR_INVALIDOBJECT;
    }
    return dd_CreateClipper(&dd->iface, dwFlags, lplpDDClipper, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd1_CreatePalette(
    IDirectDraw *This,
    DWORD dwFlags,
    LPPALETTEENTRY lpColorTable,
    LPDIRECTDRAWPALETTE *lplpDDPalette,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (lplpDDPalette != NULL) {
        *lplpDDPalette = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_CreatePalette(&dd->iface, dwFlags, lpColorTable, lplpDDPalette, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd1_CreateSurface(
    IDirectDraw *This,
    LPDDSURFACEDESC lpDDSurfaceDesc,
    LPDIRECTDRAWSURFACE *lplpDDSurface,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (lplpDDSurface != NULL) {
        *lplpDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (lpDDSurfaceDesc == NULL || lplpDDSurface == NULL ||
        lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC)) {
        return DDERR_INVALIDPARAMS;
    }
    DDSURFACEDESC2 desc = {0};
    IDirectDrawSurface7 *surface = NULL;
    copy_bytes(&desc, lpDDSurfaceDesc, (DWORD)sizeof(*lpDDSurfaceDesc));
    desc.dwSize = (DWORD)sizeof(desc);
    HRESULT hr = dd_CreateSurface(&dd->iface, &desc, &surface, NULL);
    if (FAILED(hr)) return hr;
    /* Transfer the initial reference to the requested view. */
    *lplpDDSurface = &surface_from_iface(surface)->v1;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd1_DuplicateSurface(
    IDirectDraw *This,
    LPDIRECTDRAWSURFACE lpDDSurface,
    LPDIRECTDRAWSURFACE *lplpDupDDSurface)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    (void)lpDDSurface;
    if (lplpDupDDSurface != NULL) {
        *lplpDupDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dd1_EnumDisplayModes(
    IDirectDraw *This,
    DWORD dwFlags,
    LPDDSURFACEDESC lpDDSurfaceDesc,
    LPVOID lpContext,
    LPDDENUMMODESCALLBACK lpEnumModesCallback)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    DWORD live_hz = live_refresh_rate();
    DWORD i;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumModesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & ~(DWORD)(DDEDM_REFRESHRATES | DDEDM_STANDARDVGAMODES)) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDSurfaceDesc != NULL && lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC)) {
        return DDERR_INVALIDPARAMS;
    }

    for (i = 0u; i < G9DD_DISPLAY_MODE_COUNT; ++i) {
        DDSURFACEDESC m;
        if (lpDDSurfaceDesc != NULL) {
            if ((lpDDSurfaceDesc->dwFlags & DDSD_WIDTH) != 0u &&
                lpDDSurfaceDesc->dwWidth != g_display_modes[i][0]) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_HEIGHT) != 0u &&
                lpDDSurfaceDesc->dwHeight != g_display_modes[i][1]) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_PIXELFORMAT) != 0u &&
                !is_matching_mode_xrgb_pf(&lpDDSurfaceDesc->ddpfPixelFormat)) {
                continue;
            }
            if ((lpDDSurfaceDesc->dwFlags & DDSD_REFRESHRATE) != 0u &&
                lpDDSurfaceDesc->dwRefreshRate != 0u &&
                live_hz != 0u &&
                lpDDSurfaceDesc->dwRefreshRate != live_hz) {
                continue;
            }
        }
        zero_bytes(&m, (DWORD)sizeof(m));
        m.dwSize = (DWORD)sizeof(DDSURFACEDESC);
        m.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        if ((dwFlags & DDEDM_REFRESHRATES) != 0u) {
            m.dwFlags |= DDSD_REFRESHRATE;
            m.dwRefreshRate = live_hz;
        }
        m.dwWidth = g_display_modes[i][0];
        m.dwHeight = g_display_modes[i][1];
        m.lPitch = (LONG)(g_display_modes[i][0] * 4u);
        fill_xrgb_pixelformat(&m.ddpfPixelFormat);
        if (lpEnumModesCallback(&m, lpContext) == DDENUMRET_CANCEL) {
            break;
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd1_EnumSurfaces(
    IDirectDraw *This,
    DWORD dwFlags,
    LPDDSURFACEDESC lpDDSD,
    LPVOID lpContext,
    LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    DDSURFACEDESC2 flt2;
    const DDSURFACEDESC2 *flt_ptr = NULL;
    G9DDSurface7 **arr = NULL;
    DWORD count = 0u, i;
    HRESULT hr;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumSurfacesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDSD != NULL) {
        if (lpDDSD->dwSize != (DWORD)sizeof(DDSURFACEDESC)) {
            return DDERR_INVALIDPARAMS;
        }
        zero_bytes(&flt2, (DWORD)sizeof(flt2));
        copy_bytes(&flt2, lpDDSD, (DWORD)sizeof(DDSURFACEDESC));
        flt2.dwSize = (DWORD)sizeof(flt2);
        flt_ptr = &flt2;
    }

    hr = collect_matching_surfaces(dd, dwFlags, flt_ptr, &arr, &count);
    if (FAILED(hr) || count == 0u) {
        return hr;
    }
    for (i = 0u; i < count; ++i) {
        DDSURFACEDESC2 full;
        DDSURFACEDESC desc;
        fill_surface_desc(arr[i], &full);
        copy_bytes(&desc, &full, (DWORD)sizeof(DDSURFACEDESC));
        desc.dwSize = (DWORD)sizeof(DDSURFACEDESC);
        if (lpEnumSurfacesCallback(&arr[i]->v1, &desc, lpContext) == DDENUMRET_CANCEL) {
            DWORD j;
            for (j = i + 1u; j < count; ++j) {
                IDirectDrawSurface7_Release(&arr[j]->iface);
            }
            break;
        }
    }
    GlobalFree(arr);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd1_FlipToGDISurface(IDirectDraw *This) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_FlipToGDISurface(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd1_GetCaps(
    IDirectDraw *This,
    LPDDCAPS lpDDDriverCaps,
    LPDDCAPS lpDDHELCaps)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetCaps(&dd->iface, lpDDDriverCaps, lpDDHELCaps);
}

static HRESULT STDMETHODCALLTYPE dd1_GetDisplayMode(
    IDirectDraw *This,
    LPDDSURFACEDESC lpDDSurfaceDesc)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    DDSURFACEDESC2 full;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpDDSurfaceDesc == NULL || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(DDSURFACEDESC)) {
        return DDERR_INVALIDPARAMS;
    }
    fill_display_mode_desc(dd, &full);
    copy_bytes(lpDDSurfaceDesc, &full, (DWORD)sizeof(DDSURFACEDESC));
    lpDDSurfaceDesc->dwSize = (DWORD)sizeof(DDSURFACEDESC);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd1_GetFourCCCodes(
    IDirectDraw *This,
    LPDWORD lpNumCodes,
    LPDWORD lpCodes)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetFourCCCodes(&dd->iface, lpNumCodes, lpCodes);
}

static HRESULT STDMETHODCALLTYPE dd1_GetGDISurface(
    IDirectDraw *This,
    LPDIRECTDRAWSURFACE *lplpGDIDDSurface)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    G9DDSurface7 *gdi;

    if (lplpGDIDDSurface != NULL) {
        *lplpGDIDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpGDIDDSurface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    gdi = dd_current_gdi_surface(dd);
    if (gdi == NULL) {
        return DDERR_NOTFOUND;
    }
    atomic_add_u32(&gdi->refcount, 1);
    *lplpGDIDDSurface = &gdi->v1;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd1_GetMonitorFrequency(
    IDirectDraw *This,
    LPDWORD lpdwFrequency)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetMonitorFrequency(&dd->iface, lpdwFrequency);
}

static HRESULT STDMETHODCALLTYPE dd1_GetScanLine(
    IDirectDraw *This,
    LPDWORD lpdwScanLine)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetScanLine(&dd->iface, lpdwScanLine);
}

static HRESULT STDMETHODCALLTYPE dd1_GetVerticalBlankStatus(
    IDirectDraw *This,
    WINBOOL *lpbIsInVB)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetVerticalBlankStatus(&dd->iface, lpbIsInVB);
}

static HRESULT STDMETHODCALLTYPE dd1_Initialize(IDirectDraw *This, GUID *lpGUID) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_Initialize(&dd->iface, lpGUID);
}

static HRESULT STDMETHODCALLTYPE dd1_RestoreDisplayMode(IDirectDraw *This) {
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_RestoreDisplayMode(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd1_SetCooperativeLevel(
    IDirectDraw *This,
    HWND hWnd,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_SetCooperativeLevel(&dd->iface, hWnd, dwFlags);
}

static HRESULT STDMETHODCALLTYPE dd1_SetDisplayMode(
    IDirectDraw *This,
    DWORD dwWidth,
    DWORD dwHeight,
    DWORD dwBPP)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_SetDisplayMode(&dd->iface, dwWidth, dwHeight, dwBPP, 0u, 0u);
}

static HRESULT STDMETHODCALLTYPE dd1_WaitForVerticalBlank(
    IDirectDraw *This,
    DWORD dwFlags,
    HANDLE hEvent)
{
    G9DirectDraw7 *dd = dd_from_dd1(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_WaitForVerticalBlank(&dd->iface, dwFlags, hEvent);
}

#include "ddraw2.h"
#include "ddraw4.inc"
#include "d3d3_legacy.inc"

static const IDirectDrawVtbl g_dd1_vtbl = {
    dd1_QueryInterface,
    dd1_AddRef,
    dd1_Release,
    dd1_Compact,
    dd1_CreateClipper,
    dd1_CreatePalette,
    dd1_CreateSurface,
    dd1_DuplicateSurface,
    dd1_EnumDisplayModes,
    dd1_EnumSurfaces,
    dd1_FlipToGDISurface,
    dd1_GetCaps,
    dd1_GetDisplayMode,
    dd1_GetFourCCCodes,
    dd1_GetGDISurface,
    dd1_GetMonitorFrequency,
    dd1_GetScanLine,
    dd1_GetVerticalBlankStatus,
    dd1_Initialize,
    dd1_RestoreDisplayMode,
    dd1_SetCooperativeLevel,
    dd1_SetDisplayMode,
    dd1_WaitForVerticalBlank
};

/* =========================================================================
 * Standard DDRAW.DLL Exported Entry Points & DllMain
 * ========================================================================= */

static HRESULT validate_dd_guid(GUID *lpGuid) {
    /* A primary GUID copied from an enumerator may be zero-filled. */
    static const GUID primary = {0};
    if (lpGuid == (GUID *)(UINT_PTR)DDCREATE_EMULATIONONLY) {
        return DDERR_NOEMULATION;
    }
    if (lpGuid != NULL &&
        lpGuid != (GUID *)(UINT_PTR)DDCREATE_HARDWAREONLY &&
        !guid_equal(lpGuid, &primary) &&
        !guid_equal(lpGuid, &g_guid_g9ddraw_dev)) {
        return DDERR_INVALIDDIRECTDRAWGUID;
    }
    return DD_OK;
}

static G9DirectDraw7 *alloc_dd_object(void) {
    G9DirectDraw7 *dd = (G9DirectDraw7 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                                     (DWORD)sizeof(G9DirectDraw7));
    if (dd == NULL) {
        return NULL;
    }
    dd->iface.lpVtbl = (IDirectDraw7Vtbl *)&g_dd7_vtbl;
    dd->dd4_iface.lpVtbl = (IDirectDraw4Vtbl *)&g_dd4_vtbl;
    dd->dd2_iface.lpVtbl = (IDirectDraw2Vtbl *)&g_dd2_vtbl;
    dd->dd1_iface.lpVtbl = (IDirectDrawVtbl *)&g_dd1_vtbl;
    dd->d3d3_iface.lpVtbl = (IDirect3D3Vtbl *)&g_d3d3_vtbl;
    dd->d3d7_iface.lpVtbl = (IDirect3D7Vtbl *)&g_d3d7_vtbl;
    dd->magic = G9DD_MAGIC_DD;
    dd->refcount = 1;
    dd->gpu_owner = G9DD_GPU_NONE;
    list_add_dd(dd);
    return dd;
}

HRESULT WINAPI DirectDrawCreateEx(
    GUID *lpGuid,
    LPVOID *lplpDD,
    REFIID iid,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd;
    HRESULT hr;

    if (lplpDD == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lplpDD = NULL;

    if (iid == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (!guid_equal(iid, &g_iid_idirectdraw7)) {
        return DDERR_INVALIDPARAMS;
    }

    hr = validate_dd_guid(lpGuid);
    if (FAILED(hr)) {
        return hr;
    }

    dd = alloc_dd_object();
    if (dd == NULL) {
        return DDERR_OUTOFMEMORY;
    }

    *lplpDD = &dd->iface;
    return DD_OK;
}

HRESULT WINAPI DirectDrawCreate(
    GUID *lpGUID,
    LPDIRECTDRAW *lplpDD,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd;
    HRESULT hr;

    if (lplpDD == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lplpDD = NULL;

    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }

    hr = validate_dd_guid(lpGUID);
    if (FAILED(hr)) {
        return hr;
    }

    dd = alloc_dd_object();
    if (dd == NULL) {
        return DDERR_OUTOFMEMORY;
    }

    *lplpDD = &dd->dd1_iface;
    return DD_OK;
}

HRESULT WINAPI DirectDrawCreateClipper(
    DWORD dwFlags,
    LPDIRECTDRAWCLIPPER *lplpDDClipper,
    IUnknown *pUnkOuter)
{
    return create_clipper_obj(dwFlags, lplpDDClipper, pUnkOuter);
}

static void copy_wstr_ascii(WCHAR *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (cap == 0u) {
        return;
    }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = (WCHAR)(unsigned char)src[i];
        ++i;
    }
    dst[i] = (WCHAR)0;
}

HRESULT WINAPI DirectDrawEnumerateA(
    LPDDENUMCALLBACKA lpCallback,
    LPVOID lpContext)
{
    char drv_desc[32];
    char drv_name[16];

    if (lpCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    copy_cstr(drv_desc, (DWORD)sizeof(drv_desc), g9_renderer());
    copy_cstr(drv_name, (DWORD)sizeof(drv_name), "display");
    (void)lpCallback(NULL, drv_desc, drv_name, lpContext);
    return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateW(
    LPDDENUMCALLBACKW lpCallback,
    LPVOID lpContext)
{
    WCHAR drv_desc[32];
    WCHAR drv_name[16];

    if (lpCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    copy_wstr_ascii(drv_desc, 32u, g9_renderer());
    copy_wstr_ascii(drv_name, 16u, "display");
    (void)lpCallback(NULL, drv_desc, drv_name, lpContext);
    return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateExA(
    LPDDENUMCALLBACKEXA lpCallback,
    LPVOID lpContext,
    DWORD dwFlags)
{
    const DWORD allowed = (DWORD)(DDENUM_ATTACHEDSECONDARYDEVICES |
                                  DDENUM_DETACHEDSECONDARYDEVICES |
                                  DDENUM_NONDISPLAYDEVICES);
    char drv_desc[32];
    char drv_name[16];

    if (lpCallback == NULL || (dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    copy_cstr(drv_desc, (DWORD)sizeof(drv_desc), g9_renderer());
    copy_cstr(drv_name, (DWORD)sizeof(drv_name), "display");
    (void)lpCallback(NULL, drv_desc, drv_name, lpContext, NULL);
    return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateExW(
    LPDDENUMCALLBACKEXW lpCallback,
    LPVOID lpContext,
    DWORD dwFlags)
{
    const DWORD allowed = (DWORD)(DDENUM_ATTACHEDSECONDARYDEVICES |
                                  DDENUM_DETACHEDSECONDARYDEVICES |
                                  DDENUM_NONDISPLAYDEVICES);
    WCHAR drv_desc[32];
    WCHAR drv_name[16];

    if (lpCallback == NULL || (dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    copy_wstr_ascii(drv_desc, 32u, g9_renderer());
    copy_wstr_ascii(drv_name, 16u, "display");
    (void)lpCallback(NULL, drv_desc, drv_name, lpContext, NULL);
    return DD_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_data_anchor ^= 1u;
        g_ddraw_hinst = hinst;
        DisableThreadLibraryCalls(hinst);
    } else if (reason == DLL_PROCESS_DETACH) {
        /* Only touch G9XGPU.DLL / window state on explicit FreeLibrary (reserved == NULL). */
        if (reserved == NULL) {
            G9DirectDraw7 *cur;
            for (cur = g_live_dds; cur != NULL; cur = cur->next) {
                dd_restore_cds_mode(cur);
                dd_restore_window_state(cur);
                dd_subclass_remove(cur);
                if (cur->owned_device_hwnd != NULL && IsWindow(cur->owned_device_hwnd)) {
                    DestroyWindow(cur->owned_device_hwnd);
                    cur->owned_device_hwnd = NULL;
                }
            }
            g_excl_dd = NULL;
            if (g_gpu_dd != NULL) {
                if (g_gpu_dd->gpu_owner == G9DD_GPU_PRIMARY) {
                    g9_end();
                    g_gpu_dd->gpu_owner = G9DD_GPU_NONE;
                    g_gpu_dd->gpu_thread = 0u;
                    g_gpu_dd->gpu_release_pending = 0u;
                }
                g_gpu_dd = NULL;
            }
        }
    }
    return TRUE;
}
