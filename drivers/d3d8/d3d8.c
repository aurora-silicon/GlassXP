/*
 * D3D8.DLL - GlassXP application-local Direct3D 8 fixed-function HAL converter
 * backed by GXPGPU.DLL (AGX G9R1 ABI) and the embedded local D3D7
 * fixed-function pipeline (d3d7_core.c / g9xd3d.c).
 *
 * Targets Windows 2000 Pro SP4 (NT 5.0) and Windows XP Pro SP3 (NT 5.1) x86:
 * - Freestanding PE32, i486 + x87 only, zero CRT/libgcc, zero user-mode port I/O.
 * - Imports only GXPGPU.DLL, GDI32.dll, USER32.dll, KERNEL32.dll.
 * - Fail-closed hardware admission gated on live AGX T6031 (g9_timing() != 0).
 * - Zero software/reference rasterizer fallback; unsupported features return
 *   explicit Direct3D 8 error HRESULTs.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <d3d8.h>
#include <stdint.h>

#include "g9xgpu.h"
#include "d3d7_bridge.h"
#include "../graphics/gxp_ps1.h"

#define GXP_D3D8_MAX_PIXEL_SHADERS 64u

#define GXP_D3D8_SDK_80 120u
#define GXP_D3D8_SDK_81 220u

#define GXP_D3D8_SURF_MAGIC 0x38534447u /* 'GDS8' */
#define GXP_D3D8_TEX_MAGIC  0x38544447u /* 'GDT8' */
#define GXP_D3D8_VB_MAGIC   0x38564447u /* 'GDV8' */
#define GXP_D3D8_IB_MAGIC   0x38494447u /* 'GDI8' */

/* Compile-time ABI layout checks against <d3d8.h> and d3d7_bridge.h. */
typedef char gxp_d3d8_chk_vp[(sizeof(D3DVIEWPORT8) == 24u) ? 1 : -1];
typedef char gxp_d3d8_chk_mat[(sizeof(D3DMATERIAL8) == 68u) ? 1 : -1];
typedef char gxp_d3d8_chk_light[(sizeof(D3DLIGHT8) == 104u) ? 1 : -1];
typedef char gxp_d3d8_chk_rect[(sizeof(D3DRECT) == 16u) ? 1 : -1];
typedef char gxp_d3d8_chk_mtx[(sizeof(D3DMATRIX) == 64u) ? 1 : -1];
#if defined(__i386__)
typedef char gxp_d3d8_chk_vtbl_d3d[(sizeof(IDirect3D8Vtbl) == 16u * sizeof(void *)) ? 1 : -1];
typedef char gxp_d3d8_chk_vtbl_dev[(sizeof(IDirect3DDevice8Vtbl) == 97u * sizeof(void *)) ? 1 : -1];
typedef char gxp_d3d8_chk_vtbl_surf[(sizeof(IDirect3DSurface8Vtbl) == 11u * sizeof(void *)) ? 1 : -1];
typedef char gxp_d3d8_chk_vtbl_tex[(sizeof(IDirect3DTexture8Vtbl) == 19u * sizeof(void *)) ? 1 : -1];
typedef char gxp_d3d8_chk_vtbl_vb[(sizeof(IDirect3DVertexBuffer8Vtbl) == 14u * sizeof(void *)) ? 1 : -1];
typedef char gxp_d3d8_chk_vtbl_ib[(sizeof(IDirect3DIndexBuffer8Vtbl) == 14u * sizeof(void *)) ? 1 : -1];
#endif

/* Non-zero initialized writable global guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_d3d8_data_anchor = 0x38443347u;

static const GUID g_iid_iunknown = {
    0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID g_iid_idirect3d8 = {
    0x1DD9E8DAu, 0x1C77u, 0x4D40u, { 0xB0u, 0xCFu, 0x98u, 0xFEu, 0xFDu, 0xFFu, 0x95u, 0x12u }
};
static const GUID g_iid_idirect3ddevice8 = {
    0x7385E5DFu, 0x8FE8u, 0x41D5u, { 0x86u, 0xB6u, 0xD7u, 0xB4u, 0x85u, 0x47u, 0xB6u, 0xCFu }
};
static const GUID g_iid_idirect3dresource8 = {
    0x1B36BB7Bu, 0x09B7u, 0x410Au, { 0xB4u, 0x45u, 0x7Du, 0x14u, 0x30u, 0xD7u, 0xB3u, 0x3Fu }
};
static const GUID g_iid_idirect3dsurface8 = {
    0xB96EEBCAu, 0xB326u, 0x4EA5u, { 0x88u, 0x2Fu, 0x2Fu, 0xF5u, 0xBAu, 0xE0u, 0x21u, 0xDDu }
};
static const GUID g_iid_idirect3dbasetexture8 = {
    0xB4211CFAu, 0x51B9u, 0x4A9Fu, { 0xABu, 0x78u, 0xDBu, 0x99u, 0xB2u, 0xBBu, 0x67u, 0x8Eu }
};
static const GUID g_iid_idirect3dtexture8 = {
    0xE4CDD575u, 0x2866u, 0x4F01u, { 0xB1u, 0x2Eu, 0x7Eu, 0xECu, 0xE1u, 0xECu, 0x93u, 0x58u }
};
static const GUID g_iid_idirect3dvertexbuffer8 = {
    0x8AEEEAC7u, 0x05F9u, 0x44D4u, { 0xB5u, 0x91u, 0x00u, 0x0Bu, 0x0Du, 0xF1u, 0xCBu, 0x95u }
};
static const GUID g_iid_idirect3dindexbuffer8 = {
    0x0E689C9Au, 0x053Du, 0x44A0u, { 0x9Du, 0x92u, 0xDBu, 0x0Eu, 0x3Du, 0x75u, 0x0Fu, 0x86u }
};
static const GUID g_gxp_d3d8_adapter_guid = {
    0x47585038u, 0x6031u, 0x4433u, { 0x88u, 0x01u, 0x47u, 0x58u, 0x50u, 0x44u, 0x33u, 0x38u }
};

/* =========================================================================
 * Freestanding primitives
 * ========================================================================= */

static void d8_zero(void *ptr, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        p[i] = 0u;
    }
}

static void d8_copy(void *dst, const void *src, DWORD len) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        d[i] = s[i];
    }
}

static void d8_copy_cstr(char *dst, DWORD cap, const char *src) {
    DWORD i = 0u;
    if (dst == NULL || cap == 0u) return;
    if (src != NULL) {
        while (i + 1u < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static int d8_guid_eq(const GUID *a, const GUID *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    DWORD i;
    if (a == NULL || b == NULL) return 0;
    for (i = 0u; i < (DWORD)sizeof(GUID); ++i) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

static ULONG d8_atomic_add(volatile LONG *ptr, LONG delta) {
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

static int d8_hw_ready(void) {
    return (g9_timing() != 0u) ? 1 : 0;
}

static UINT d8_live_refresh_hz(void) {
    unsigned t = g9_timing();
    unsigned hz = t >> 24;
    if (hz == 60u || hz == 120u) {
        return (UINT)hz;
    }
    return 60u;
}

static DWORD d8_fmt_to_bridge(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8: return GXP_D3D8_FMT_A8R8G8B8;
    case D3DFMT_X8R8G8B8: return GXP_D3D8_FMT_X8R8G8B8;
    case D3DFMT_R5G6B5:   return GXP_D3D8_FMT_R5G6B5;
    case D3DFMT_A1R5G5B5: return GXP_D3D8_FMT_A1R5G5B5;
    case D3DFMT_X1R5G5B5: return GXP_D3D8_FMT_X1R5G5B5;
    case D3DFMT_A4R4G4B4: return GXP_D3D8_FMT_A4R4G4B4;
    default:              return GXP_D3D8_FMT_NONE;
    }
}

static DWORD d8_fmt_bpp(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
        return 4u;
    case D3DFMT_R5G6B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A4R4G4B4:
    case D3DFMT_D16:
        return 2u;
    default:
        return 0u;
    }
}

static int d8_is_rt_fmt(D3DFORMAT fmt) {
    return (fmt == D3DFMT_X8R8G8B8 || fmt == D3DFMT_A8R8G8B8) ? 1 : 0;
}

static DWORD d8_full_mip_count(UINT w, UINT h) {
    DWORD n = 1u;
    while (w > 1u || h > 1u) {
        if (w > 1u) w >>= 1;
        if (h > 1u) h >>= 1;
        ++n;
    }
    return n;
}

/* =========================================================================
 * Object definitions
 * ========================================================================= */

typedef struct GxpD3d8Root GxpD3d8Root;
typedef struct GxpD3d8Device GxpD3d8Device;
typedef struct GxpD3d8Surface GxpD3d8Surface;
typedef struct GxpD3d8Texture GxpD3d8Texture;
typedef struct GxpD3d8VertexBuffer GxpD3d8VertexBuffer;
typedef struct GxpD3d8IndexBuffer GxpD3d8IndexBuffer;

enum {
    SURF_KIND_IMAGE       = 1u,
    SURF_KIND_TEX_LEVEL   = 2u,
    SURF_KIND_BACKBUFFER  = 3u,
    SURF_KIND_DEPTH       = 4u
};

struct GxpD3d8Root {
    IDirect3D8 iface;
    volatile LONG refcount;
    UINT sdk_version;
};

struct GxpD3d8Surface {
    IDirect3DSurface8 iface;
    DWORD magic;
    volatile LONG refcount;
    DWORD kind;
    GxpD3d8Device *dev;
    GxpD3d8Texture *owner_tex;
    UINT level_idx;
    UINT width;
    UINT height;
    D3DFORMAT format;
    DWORD usage;
    D3DPOOL pool;
    DWORD pitch;
    BYTE *bits;
    DWORD locked;
    DWORD lock_flags;
    RECT lock_rect;
};

struct GxpD3d8Texture {
    IDirect3DTexture8 iface;
    DWORD magic;
    volatile LONG refcount;
    GxpD3d8Device *dev;
    UINT width;
    UINT height;
    DWORD level_count;
    D3DFORMAT format;
    DWORD usage;
    D3DPOOL pool;
    DWORD priority;
    DWORD lod;
    DWORD dirty;
    GxpD3d8Surface levels[GXP_D3D8_MAX_MIP_LEVELS];
    void *d3d7_adapter;
};

struct GxpD3d8VertexBuffer {
    IDirect3DVertexBuffer8 iface;
    DWORD magic;
    volatile LONG refcount;
    GxpD3d8Device *dev;
    UINT length;
    DWORD usage;
    DWORD fvf;
    D3DPOOL pool;
    DWORD priority;
    BYTE *data;
    DWORD lock_count;
};

struct GxpD3d8IndexBuffer {
    IDirect3DIndexBuffer8 iface;
    DWORD magic;
    volatile LONG refcount;
    GxpD3d8Device *dev;
    UINT length;
    DWORD usage;
    D3DFORMAT format;
    D3DPOOL pool;
    DWORD priority;
    BYTE *data;
    DWORD lock_count;
};

typedef struct GxpD3d8PixelShader {
    DWORD used;
    DWORD handle;
    GxpPs1Mode mode;
    DWORD word_count;
    DWORD *bytecode;
} GxpD3d8PixelShader;

typedef struct GxpD3d8PsStateBlock {
    DWORD has_ps;
    DWORD ps_handle;
} GxpD3d8PsStateBlock;

struct GxpD3d8Device {
    IDirect3DDevice8 iface;
    volatile LONG ext_ref;
    volatile LONG child_count;
    DWORD active;
    DWORD in_scene;
    DWORD recording_sb;
    GxpD3d8Root *root;
    void *d7;
    HWND focus_hwnd;
    HWND hwnd;
    DWORD behavior_flags;
    BOOL windowed;
    UINT width;
    UINT height;
    D3DFORMAT bb_format;
    BOOL lockable_bb;
    BOOL has_depth;
    D3DFORMAT ds_format;
    D3DSWAPEFFECT swap_effect;
    DWORD current_fvf;
    DWORD current_ps;
    DWORD next_ps_gen;
    GxpD3d8PixelShader ps_slots[GXP_D3D8_MAX_PIXEL_SHADERS];
    GxpD3d8PsStateBlock ps_sb[GXP_D3D8_MAX_STATEBLOCKS];
    DWORD ps_sb_rec_has;
    DWORD ps_sb_rec_handle;
    GxpD3d8Texture *tex0;
    GxpD3d8VertexBuffer *stream0_vb;
    UINT stream0_stride;
    GxpD3d8IndexBuffer *indices_ib;
    UINT base_vertex_index;
    DWORD *bb_stage;
    GxpD3d8Surface bb_surf;
    GxpD3d8Surface ds_surf;
};

/* Single active AGX device instance (matching G9R1 single-session constraint). */
static GxpD3d8Device g_dev;

static const IDirect3D8Vtbl g_d3d8_vtbl;
static const IDirect3DDevice8Vtbl g_dev8_vtbl;
static const IDirect3DSurface8Vtbl g_surf8_vtbl;
static const IDirect3DTexture8Vtbl g_tex8_vtbl;
static const IDirect3DVertexBuffer8Vtbl g_vb8_vtbl;
static const IDirect3DIndexBuffer8Vtbl g_ib8_vtbl;

static GxpD3d8Device *dev_from_iface(IDirect3DDevice8 *This) {
    if (This != &g_dev.iface || g_dev.active == 0u || g_dev.ext_ref <= 0) {
        return NULL;
    }
    return &g_dev;
}

static GxpD3d8Surface *surf_from_iface(IDirect3DSurface8 *This) {
    GxpD3d8Surface *s = (GxpD3d8Surface *)This;
    if (s == NULL || s->magic != GXP_D3D8_SURF_MAGIC) {
        return NULL;
    }
    return s;
}

static GxpD3d8Texture *tex_from_iface(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = (GxpD3d8Texture *)This;
    if (t == NULL || t->magic != GXP_D3D8_TEX_MAGIC) {
        return NULL;
    }
    return t;
}

static GxpD3d8VertexBuffer *vb_from_iface(IDirect3DVertexBuffer8 *This) {
    GxpD3d8VertexBuffer *vb = (GxpD3d8VertexBuffer *)This;
    if (vb == NULL || vb->magic != GXP_D3D8_VB_MAGIC) {
        return NULL;
    }
    return vb;
}

static GxpD3d8IndexBuffer *ib_from_iface(IDirect3DIndexBuffer8 *This) {
    GxpD3d8IndexBuffer *ib = (GxpD3d8IndexBuffer *)This;
    if (ib == NULL || ib->magic != GXP_D3D8_IB_MAGIC) {
        return NULL;
    }
    return ib;
}

static void fill_caps8(D3DCAPS8 *caps) {
    d8_zero(caps, (DWORD)sizeof(*caps));
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = D3DADAPTER_DEFAULT;
    caps->Caps = 0u;
    caps->Caps2 = D3DCAPS2_CANRENDERWINDOWED;
    caps->Caps3 = 0u;
    caps->PresentationIntervals = D3DPRESENT_INTERVAL_DEFAULT | D3DPRESENT_INTERVAL_IMMEDIATE;
    caps->CursorCaps = 0u;
    caps->DevCaps =
        D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
        D3DDEVCAPS_TEXTURESYSTEMMEMORY |
        D3DDEVCAPS_DRAWPRIMTLVERTEX |
        D3DDEVCAPS_DRAWPRIMITIVES2 |
        D3DDEVCAPS_HWRASTERIZATION;
    caps->PrimitiveMiscCaps =
        D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
        D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_MASKZ |
        D3DPMISCCAPS_CLIPTLVERTS;
    caps->RasterCaps =
        D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_ZBIAS |
        D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGRANGE |
        D3DPRASTERCAPS_MIPMAPLODBIAS;
    caps->ZCmpCaps =
        D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL |
        D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL |
        D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    caps->AlphaCmpCaps = caps->ZCmpCaps;
    caps->SrcBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA |
        D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_BOTHSRCALPHA;
    caps->DestBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
        D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_INVSRCALPHA;
    caps->ShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB |
        D3DPSHADECAPS_ALPHAGOURAUDBLEND |
        D3DPSHADECAPS_FOGGOURAUD;
    caps->TextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
        D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE | D3DPTEXTURECAPS_MIPMAP;
    caps->TextureFilterCaps =
        D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
        D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR |
        D3DPTFILTERCAPS_MIPFPOINT;
    caps->TextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP |
        D3DPTADDRESSCAPS_INDEPENDENTUV;
    caps->MaxTextureWidth = GXP_D3D8_MAX_TEX_DIM;
    caps->MaxTextureHeight = GXP_D3D8_MAX_TEX_DIM;
    caps->MaxTextureRepeat = 32u;
    caps->MaxTextureAspectRatio = GXP_D3D8_MAX_TEX_DIM;
    caps->MaxAnisotropy = 1u;
    caps->MaxVertexW = 0.0f;
    caps->FVFCaps = 8u;
    caps->TextureOpCaps =
        D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 |
        D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE;
    caps->MaxTextureBlendStages = 1u;
    caps->MaxSimultaneousTextures = 1u;
    caps->VertexProcessingCaps =
        D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 |
        D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS;
    caps->MaxActiveLights = GXP_D3D8_MAX_LIGHTS;
    caps->MaxUserClipPlanes = GXP_D3D8_MAX_CLIPPLANES;
    caps->MaxVertexBlendMatrices = 0u;
    caps->MaxVertexBlendMatrixIndex = 0u;
    caps->MaxPointSize = 1.0f;
    caps->MaxPrimitiveCount = GXP_D3D8_MAX_PRIMS;
    caps->MaxVertexIndex = GXP_D3D8_MAX_VERTICES;
    caps->MaxStreams = 1u;
    caps->MaxStreamStride = 256u;
    caps->VertexShaderVersion = D3DVS_VERSION(0, 0);
    caps->PixelShaderVersion = D3DPS_VERSION(0, 0);
}

static void query_desktop_mode(D3DDISPLAYMODE *out) {
    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    out->Width = (sx > 0) ? (UINT)sx : 640u;
    out->Height = (sy > 0) ? (UINT)sy : 480u;
    out->RefreshRate = d8_live_refresh_hz();
    out->Format = D3DFMT_X8R8G8B8;
}

static void init_device_surfaces(GxpD3d8Device *dev) {
    d8_zero(&dev->bb_surf, (DWORD)sizeof(dev->bb_surf));
    dev->bb_surf.iface.lpVtbl = (IDirect3DSurface8Vtbl *)&g_surf8_vtbl;
    dev->bb_surf.magic = GXP_D3D8_SURF_MAGIC;
    dev->bb_surf.kind = SURF_KIND_BACKBUFFER;
    dev->bb_surf.dev = dev;
    dev->bb_surf.width = dev->width;
    dev->bb_surf.height = dev->height;
    dev->bb_surf.format = dev->bb_format;
    dev->bb_surf.usage = D3DUSAGE_RENDERTARGET;
    dev->bb_surf.pool = D3DPOOL_DEFAULT;
    dev->bb_surf.pitch = (DWORD)dev->width * 4u;

    d8_zero(&dev->ds_surf, (DWORD)sizeof(dev->ds_surf));
    dev->ds_surf.iface.lpVtbl = (IDirect3DSurface8Vtbl *)&g_surf8_vtbl;
    dev->ds_surf.magic = GXP_D3D8_SURF_MAGIC;
    dev->ds_surf.kind = SURF_KIND_DEPTH;
    dev->ds_surf.dev = dev;
    dev->ds_surf.width = dev->width;
    dev->ds_surf.height = dev->height;
    dev->ds_surf.format = dev->ds_format;
    dev->ds_surf.usage = D3DUSAGE_DEPTHSTENCIL;
    dev->ds_surf.pool = D3DPOOL_DEFAULT;
    dev->ds_surf.pitch = (DWORD)dev->width * 2u;
}

static int validate_and_resolve_pp(
    HWND focus_hwnd,
    const D3DPRESENT_PARAMETERS *in_pp,
    UINT *out_w,
    UINT *out_h,
    D3DFORMAT *out_bb_fmt,
    HWND *out_hwnd,
    BOOL *out_lockable,
    BOOL *out_has_depth,
    D3DFORMAT *out_ds_fmt)
{
    HWND hwnd;
    UINT w, h;
    D3DFORMAT bb_fmt;

    if (in_pp == NULL) return 0;
    hwnd = (in_pp->hDeviceWindow != NULL) ? in_pp->hDeviceWindow : focus_hwnd;
    if (hwnd == NULL || !IsWindow(hwnd)) return 0;
    if (in_pp->MultiSampleType != D3DMULTISAMPLE_NONE) return 0;
    if (in_pp->BackBufferCount > 1u) return 0;
    if (in_pp->SwapEffect != D3DSWAPEFFECT_DISCARD &&
        in_pp->SwapEffect != D3DSWAPEFFECT_FLIP &&
        in_pp->SwapEffect != D3DSWAPEFFECT_COPY &&
        in_pp->SwapEffect != D3DSWAPEFFECT_COPY_VSYNC) {
        return 0;
    }
    if ((in_pp->Flags & ~(DWORD)D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) != 0u) {
        return 0;
    }

    w = in_pp->BackBufferWidth;
    h = in_pp->BackBufferHeight;
    if (in_pp->Windowed != FALSE && (w == 0u || h == 0u)) {
        RECT rc;
        d8_zero(&rc, (DWORD)sizeof(rc));
        if (!GetClientRect(hwnd, &rc)) return 0;
        if (w == 0u && rc.right > rc.left) w = (UINT)(rc.right - rc.left);
        if (h == 0u && rc.bottom > rc.top) h = (UINT)(rc.bottom - rc.top);
    }
    if (w == 0u || h == 0u || w > GXP_D3D8_MAX_WIDTH || h > GXP_D3D8_MAX_HEIGHT) {
        return 0;
    }

    bb_fmt = in_pp->BackBufferFormat;
    if (in_pp->Windowed != FALSE && bb_fmt == D3DFMT_UNKNOWN) {
        bb_fmt = D3DFMT_X8R8G8B8;
    }
    if (!d8_is_rt_fmt(bb_fmt)) {
        return 0;
    }

    if (in_pp->EnableAutoDepthStencil != FALSE) {
        if (in_pp->AutoDepthStencilFormat != D3DFMT_D16) {
            return 0;
        }
        *out_has_depth = TRUE;
        *out_ds_fmt = D3DFMT_D16;
    } else {
        *out_has_depth = FALSE;
        *out_ds_fmt = D3DFMT_UNKNOWN;
    }

    *out_w = w;
    *out_h = h;
    *out_bb_fmt = bb_fmt;
    *out_hwnd = hwnd;
    *out_lockable = ((in_pp->Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) != 0u) ? TRUE : FALSE;
    return 1;
}

static HRESULT ensure_bb_stage(GxpD3d8Device *dev) {
    if (dev->bb_stage != NULL) {
        return D3D_OK;
    }
    dev->bb_stage = (DWORD *)GlobalAlloc(
        GMEM_FIXED | GMEM_ZEROINIT,
        (SIZE_T)dev->width * (SIZE_T)dev->height * 4u);
    if (dev->bb_stage == NULL) {
        return E_OUTOFMEMORY;
    }
    return D3D_OK;
}

static HRESULT read_backbuffer_rect(
    GxpD3d8Device *dev,
    UINT sx0,
    UINT sy0,
    UINT rw,
    UINT rh,
    BYTE *dst_base,
    DWORD dst_pitch,
    UINT dx0,
    UINT dy0)
{
    UINT x, y;
    for (y = 0u; y < rh; ++y) {
        DWORD *dst_row = (DWORD *)(dst_base + (dy0 + y) * dst_pitch) + dx0;
        for (x = 0u; x < rw; ++x) {
            DWORD argb = 0u;
            HRESULT hr = gxp_d3d7_read_pixel(dev->d7, (DWORD)(sx0 + x), (DWORD)(sy0 + y), &argb);
            if (FAILED(hr)) {
                return hr;
            }
            dst_row[x] = argb;
        }
    }
    return D3D_OK;
}

static HRESULT sync_bound_texture(GxpD3d8Device *dev) {
    if (dev->tex0 != NULL && dev->tex0->dirty != 0u) {
        HRESULT hr = gxp_d3d7_set_texture(dev->d7, dev->tex0->d3d7_adapter);
        if (FAILED(hr)) {
            return hr;
        }
        dev->tex0->dirty = 0u;
    }
    return D3D_OK;
}

/* =========================================================================
 * IDirect3DSurface8 implementation
 * ========================================================================= */

static ULONG STDMETHODCALLTYPE surf_AddRef(IDirect3DSurface8 *This);
static ULONG STDMETHODCALLTYPE surf_Release(IDirect3DSurface8 *This);
static ULONG STDMETHODCALLTYPE tex_AddRef(IDirect3DTexture8 *This);
static ULONG STDMETHODCALLTYPE tex_Release(IDirect3DTexture8 *This);
static ULONG STDMETHODCALLTYPE dev_AddRef(IDirect3DDevice8 *This);
static ULONG STDMETHODCALLTYPE dev_Release(IDirect3DDevice8 *This);

static HRESULT STDMETHODCALLTYPE surf_QueryInterface(
    IDirect3DSurface8 *This, REFIID riid, void **ppv)
{
    GxpD3d8Surface *s = surf_from_iface(This);
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (s == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) ||
        d8_guid_eq(riid, &g_iid_idirect3dsurface8)) {
        surf_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE surf_AddRef(IDirect3DSurface8 *This) {
    GxpD3d8Surface *s = surf_from_iface(This);
    if (s == NULL) return 0u;
    if (s->kind == SURF_KIND_BACKBUFFER || s->kind == SURF_KIND_DEPTH) {
        return dev_AddRef(&s->dev->iface);
    }
    if (s->kind == SURF_KIND_TEX_LEVEL) {
        return tex_AddRef(&s->owner_tex->iface);
    }
    return d8_atomic_add(&s->refcount, 1);
}

static ULONG STDMETHODCALLTYPE surf_Release(IDirect3DSurface8 *This) {
    GxpD3d8Surface *s = surf_from_iface(This);
    ULONG rc;
    if (s == NULL) return 0u;
    if (s->kind == SURF_KIND_BACKBUFFER || s->kind == SURF_KIND_DEPTH) {
        return dev_Release(&s->dev->iface);
    }
    if (s->kind == SURF_KIND_TEX_LEVEL) {
        return tex_Release(&s->owner_tex->iface);
    }
    rc = d8_atomic_add(&s->refcount, -1);
    if (rc == 0u) {
        GxpD3d8Device *dev = s->dev;
        s->magic = 0u;
        if (s->bits != NULL) {
            GlobalFree(s->bits);
            s->bits = NULL;
        }
        GlobalFree(s);
        if (dev != NULL) {
            (void)d8_atomic_add(&dev->child_count, -1);
        }
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE surf_GetDevice(
    IDirect3DSurface8 *This, IDirect3DDevice8 **ppDevice)
{
    GxpD3d8Surface *s = surf_from_iface(This);
    if (ppDevice == NULL) return D3DERR_INVALIDCALL;
    *ppDevice = NULL;
    if (s == NULL || s->dev == NULL || s->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&s->dev->iface);
    *ppDevice = &s->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_SetPrivateData(
    IDirect3DSurface8 *This, REFGUID guid, const void *data, DWORD size, DWORD flags)
{
    (void)This; (void)guid; (void)data; (void)size; (void)flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE surf_GetPrivateData(
    IDirect3DSurface8 *This, REFGUID guid, void *data, DWORD *size)
{
    (void)This; (void)guid; (void)data; (void)size;
    return D3DERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE surf_FreePrivateData(
    IDirect3DSurface8 *This, REFGUID guid)
{
    (void)This; (void)guid;
    return D3DERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE surf_GetContainer(
    IDirect3DSurface8 *This, REFIID riid, void **ppContainer)
{
    GxpD3d8Surface *s = surf_from_iface(This);
    if (ppContainer == NULL) return D3DERR_INVALIDCALL;
    *ppContainer = NULL;
    if (s == NULL || riid == NULL) return D3DERR_INVALIDCALL;
    if (s->kind == SURF_KIND_TEX_LEVEL && s->owner_tex != NULL) {
        return IDirect3DTexture8_QueryInterface(&s->owner_tex->iface, riid, ppContainer);
    }
    if ((s->kind == SURF_KIND_BACKBUFFER || s->kind == SURF_KIND_DEPTH) && s->dev != NULL) {
        return IDirect3DDevice8_QueryInterface(&s->dev->iface, riid, ppContainer);
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE surf_GetDesc(
    IDirect3DSurface8 *This, D3DSURFACE_DESC *pDesc)
{
    GxpD3d8Surface *s = surf_from_iface(This);
    if (s == NULL || pDesc == NULL) return D3DERR_INVALIDCALL;
    pDesc->Format = s->format;
    pDesc->Type = D3DRTYPE_SURFACE;
    pDesc->Usage = s->usage;
    pDesc->Pool = s->pool;
    pDesc->Size = (UINT)(s->pitch * (DWORD)s->height);
    pDesc->MultiSampleType = D3DMULTISAMPLE_NONE;
    pDesc->Width = s->width;
    pDesc->Height = s->height;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_LockRect(
    IDirect3DSurface8 *This, D3DLOCKED_RECT *pLockedRect, const RECT *pRect, DWORD Flags)
{
    GxpD3d8Surface *s = surf_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK |
                                  D3DLOCK_NO_DIRTY_UPDATE | D3DLOCK_DISCARD |
                                  D3DLOCK_NOOVERWRITE);
    RECT r;
    DWORD bpp;

    if (s == NULL || pLockedRect == NULL) return D3DERR_INVALIDCALL;
    if ((Flags & ~allowed) != 0u || s->locked != 0u) return D3DERR_INVALIDCALL;
    if (s->kind == SURF_KIND_DEPTH) return D3DERR_INVALIDCALL;
    if (s->kind == SURF_KIND_TEX_LEVEL && s->pool == D3DPOOL_DEFAULT) {
        return D3DERR_INVALIDCALL;
    }

    if (pRect != NULL) {
        if (pRect->left < 0 || pRect->top < 0 ||
            pRect->right <= pRect->left || pRect->bottom <= pRect->top ||
            (UINT)pRect->right > s->width || (UINT)pRect->bottom > s->height) {
            return D3DERR_INVALIDCALL;
        }
        r = *pRect;
    } else {
        r.left = 0;
        r.top = 0;
        r.right = (LONG)s->width;
        r.bottom = (LONG)s->height;
    }

    if (s->kind == SURF_KIND_BACKBUFFER) {
        HRESULT hr;
        if (s->dev == NULL || s->dev->active == 0u ||
            s->dev->lockable_bb == FALSE || s->dev->in_scene != 0u) {
            return D3DERR_INVALIDCALL;
        }
        hr = ensure_bb_stage(s->dev);
        if (FAILED(hr)) return hr;
        hr = read_backbuffer_rect(s->dev,
                                  (UINT)r.left, (UINT)r.top,
                                  (UINT)(r.right - r.left), (UINT)(r.bottom - r.top),
                                  (BYTE *)s->dev->bb_stage, s->pitch,
                                  (UINT)r.left, (UINT)r.top);
        if (FAILED(hr)) return hr;
        s->locked = 1u;
        s->lock_flags = Flags;
        s->lock_rect = r;
        pLockedRect->Pitch = (INT)s->pitch;
        pLockedRect->pBits = (BYTE *)s->dev->bb_stage +
                             (DWORD)r.top * s->pitch + (DWORD)r.left * 4u;
        return D3D_OK;
    }

    bpp = d8_fmt_bpp(s->format);
    if (s->bits == NULL || bpp == 0u) return D3DERR_INVALIDCALL;
    s->locked = 1u;
    s->lock_flags = Flags;
    s->lock_rect = r;
    pLockedRect->Pitch = (INT)s->pitch;
    pLockedRect->pBits = s->bits + (DWORD)r.top * s->pitch + (DWORD)r.left * bpp;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_UnlockRect(IDirect3DSurface8 *This) {
    GxpD3d8Surface *s = surf_from_iface(This);
    if (s == NULL || s->locked == 0u) return D3DERR_INVALIDCALL;

    if (s->kind == SURF_KIND_BACKBUFFER) {
        if ((s->lock_flags & D3DLOCK_READONLY) == 0u &&
            s->dev != NULL && s->dev->active != 0u && s->dev->bb_stage != NULL) {
            DWORD x0 = (DWORD)s->lock_rect.left;
            DWORD y0 = (DWORD)s->lock_rect.top;
            DWORD rw = (DWORD)(s->lock_rect.right - s->lock_rect.left);
            DWORD rh = (DWORD)(s->lock_rect.bottom - s->lock_rect.top);
            if (!gxp_d3d7_blit_rect(x0, y0, rw, rh,
                                    s->dev->bb_stage + y0 * (DWORD)s->dev->width + x0,
                                    (DWORD)s->dev->width)) {
                s->locked = 0u;
                return D3DERR_DRIVERINTERNALERROR;
            }
        }
    } else if (s->kind == SURF_KIND_TEX_LEVEL && s->owner_tex != NULL) {
        if ((s->lock_flags & D3DLOCK_READONLY) == 0u) {
            s->owner_tex->dirty = 1u;
        }
    }

    s->locked = 0u;
    s->lock_flags = 0u;
    return D3D_OK;
}

static const IDirect3DSurface8Vtbl g_surf8_vtbl = {
    surf_QueryInterface,
    surf_AddRef,
    surf_Release,
    surf_GetDevice,
    surf_SetPrivateData,
    surf_GetPrivateData,
    surf_FreePrivateData,
    surf_GetContainer,
    surf_GetDesc,
    surf_LockRect,
    surf_UnlockRect
};

/* =========================================================================
 * IDirect3DTexture8 implementation
 * ========================================================================= */

static void tex_on_d3d7_addref(void *ctx) {
    GxpD3d8Texture *t = (GxpD3d8Texture *)ctx;
    if (t != NULL && t->magic == GXP_D3D8_TEX_MAGIC) {
        (void)d8_atomic_add(&t->refcount, 1);
    }
}

static void tex_on_d3d7_release(void *ctx) {
    GxpD3d8Texture *t = (GxpD3d8Texture *)ctx;
    if (t != NULL && t->magic == GXP_D3D8_TEX_MAGIC) {
        (void)tex_Release(&t->iface);
    }
}

static HRESULT STDMETHODCALLTYPE tex_QueryInterface(
    IDirect3DTexture8 *This, REFIID riid, void **ppv)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (t == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) ||
        d8_guid_eq(riid, &g_iid_idirect3dresource8) ||
        d8_guid_eq(riid, &g_iid_idirect3dbasetexture8) ||
        d8_guid_eq(riid, &g_iid_idirect3dtexture8)) {
        tex_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE tex_AddRef(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = tex_from_iface(This);
    if (t == NULL) return 0u;
    return d8_atomic_add(&t->refcount, 1);
}

static ULONG STDMETHODCALLTYPE tex_Release(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = tex_from_iface(This);
    ULONG rc;
    if (t == NULL) return 0u;
    rc = d8_atomic_add(&t->refcount, -1);
    if (rc == 0u) {
        GxpD3d8Device *dev = t->dev;
        void *adapter = t->d3d7_adapter;
        DWORD i;
        t->magic = 0u;
        t->d3d7_adapter = NULL;
        gxp_d3d7_tex_release(adapter);
        for (i = 0u; i < t->level_count; ++i) {
            t->levels[i].magic = 0u;
            if (t->levels[i].bits != NULL) {
                GlobalFree(t->levels[i].bits);
                t->levels[i].bits = NULL;
            }
        }
        GlobalFree(t);
        if (dev != NULL) {
            (void)d8_atomic_add(&dev->child_count, -1);
        }
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE tex_GetDevice(
    IDirect3DTexture8 *This, IDirect3DDevice8 **ppDevice)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (ppDevice == NULL) return D3DERR_INVALIDCALL;
    *ppDevice = NULL;
    if (t == NULL || t->dev == NULL || t->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&t->dev->iface);
    *ppDevice = &t->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE tex_SetPrivateData(
    IDirect3DTexture8 *This, REFGUID guid, const void *data, DWORD size, DWORD flags)
{
    (void)This; (void)guid; (void)data; (void)size; (void)flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE tex_GetPrivateData(
    IDirect3DTexture8 *This, REFGUID guid, void *data, DWORD *size)
{
    (void)This; (void)guid; (void)data; (void)size;
    return D3DERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE tex_FreePrivateData(
    IDirect3DTexture8 *This, REFGUID guid)
{
    (void)This; (void)guid;
    return D3DERR_NOTFOUND;
}

static DWORD STDMETHODCALLTYPE tex_SetPriority(IDirect3DTexture8 *This, DWORD prio) {
    GxpD3d8Texture *t = tex_from_iface(This);
    DWORD old;
    if (t == NULL) return 0u;
    old = t->priority;
    t->priority = prio;
    return old;
}

static DWORD STDMETHODCALLTYPE tex_GetPriority(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = tex_from_iface(This);
    return (t != NULL) ? t->priority : 0u;
}

static void STDMETHODCALLTYPE tex_PreLoad(IDirect3DTexture8 *This) {
    (void)This;
}

static D3DRESOURCETYPE STDMETHODCALLTYPE tex_GetType(IDirect3DTexture8 *This) {
    (void)This;
    return D3DRTYPE_TEXTURE;
}

static DWORD STDMETHODCALLTYPE tex_SetLOD(IDirect3DTexture8 *This, DWORD lod) {
    GxpD3d8Texture *t = tex_from_iface(This);
    DWORD old;
    if (t == NULL) return 0u;
    old = t->lod;
    t->lod = (lod < t->level_count) ? lod : (t->level_count - 1u);
    return old;
}

static DWORD STDMETHODCALLTYPE tex_GetLOD(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = tex_from_iface(This);
    return (t != NULL) ? t->lod : 0u;
}

static DWORD STDMETHODCALLTYPE tex_GetLevelCount(IDirect3DTexture8 *This) {
    GxpD3d8Texture *t = tex_from_iface(This);
    return (t != NULL) ? t->level_count : 0u;
}

static HRESULT STDMETHODCALLTYPE tex_GetLevelDesc(
    IDirect3DTexture8 *This, UINT level, D3DSURFACE_DESC *pDesc)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (t == NULL || pDesc == NULL || level >= t->level_count) {
        return D3DERR_INVALIDCALL;
    }
    return surf_GetDesc(&t->levels[level].iface, pDesc);
}

static HRESULT STDMETHODCALLTYPE tex_GetSurfaceLevel(
    IDirect3DTexture8 *This, UINT level, IDirect3DSurface8 **ppSurf)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (ppSurf == NULL) return D3DERR_INVALIDCALL;
    *ppSurf = NULL;
    if (t == NULL || level >= t->level_count) return D3DERR_INVALIDCALL;
    tex_AddRef(This);
    *ppSurf = &t->levels[level].iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE tex_LockRect(
    IDirect3DTexture8 *This, UINT level, D3DLOCKED_RECT *pLockedRect,
    const RECT *pRect, DWORD Flags)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (t == NULL || level >= t->level_count) return D3DERR_INVALIDCALL;
    return surf_LockRect(&t->levels[level].iface, pLockedRect, pRect, Flags);
}

static HRESULT STDMETHODCALLTYPE tex_UnlockRect(IDirect3DTexture8 *This, UINT level) {
    GxpD3d8Texture *t = tex_from_iface(This);
    if (t == NULL || level >= t->level_count) return D3DERR_INVALIDCALL;
    return surf_UnlockRect(&t->levels[level].iface);
}

static HRESULT STDMETHODCALLTYPE tex_AddDirtyRect(
    IDirect3DTexture8 *This, const RECT *pDirtyRect)
{
    GxpD3d8Texture *t = tex_from_iface(This);
    if (t == NULL) return D3DERR_INVALIDCALL;
    if (pDirtyRect != NULL) {
        if (pDirtyRect->left < 0 || pDirtyRect->top < 0 ||
            pDirtyRect->right <= pDirtyRect->left ||
            pDirtyRect->bottom <= pDirtyRect->top ||
            (UINT)pDirtyRect->right > t->width ||
            (UINT)pDirtyRect->bottom > t->height) {
            return D3DERR_INVALIDCALL;
        }
    }
    t->dirty = 1u;
    return D3D_OK;
}

static const IDirect3DTexture8Vtbl g_tex8_vtbl = {
    tex_QueryInterface,
    tex_AddRef,
    tex_Release,
    tex_GetDevice,
    tex_SetPrivateData,
    tex_GetPrivateData,
    tex_FreePrivateData,
    tex_SetPriority,
    tex_GetPriority,
    tex_PreLoad,
    tex_GetType,
    tex_SetLOD,
    tex_GetLOD,
    tex_GetLevelCount,
    tex_GetLevelDesc,
    tex_GetSurfaceLevel,
    tex_LockRect,
    tex_UnlockRect,
    tex_AddDirtyRect
};

/* =========================================================================
 * IDirect3DVertexBuffer8 implementation
 * ========================================================================= */

static ULONG STDMETHODCALLTYPE vb_AddRef(IDirect3DVertexBuffer8 *This) {
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    return (vb != NULL) ? d8_atomic_add(&vb->refcount, 1) : 0u;
}

static ULONG STDMETHODCALLTYPE vb_Release(IDirect3DVertexBuffer8 *This) {
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    ULONG rc;
    if (vb == NULL) return 0u;
    rc = d8_atomic_add(&vb->refcount, -1);
    if (rc == 0u) {
        GxpD3d8Device *dev = vb->dev;
        vb->magic = 0u;
        if (vb->data != NULL) {
            GlobalFree(vb->data);
            vb->data = NULL;
        }
        GlobalFree(vb);
        if (dev != NULL) {
            (void)d8_atomic_add(&dev->child_count, -1);
        }
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE vb_QueryInterface(
    IDirect3DVertexBuffer8 *This, REFIID riid, void **ppv)
{
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (vb == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) ||
        d8_guid_eq(riid, &g_iid_idirect3dresource8) ||
        d8_guid_eq(riid, &g_iid_idirect3dvertexbuffer8)) {
        vb_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE vb_GetDevice(
    IDirect3DVertexBuffer8 *This, IDirect3DDevice8 **ppDevice)
{
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    if (ppDevice == NULL) return D3DERR_INVALIDCALL;
    *ppDevice = NULL;
    if (vb == NULL || vb->dev == NULL || vb->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&vb->dev->iface);
    *ppDevice = &vb->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_SetPrivateData(
    IDirect3DVertexBuffer8 *This, REFGUID guid, const void *data, DWORD size, DWORD flags)
{
    (void)This; (void)guid; (void)data; (void)size; (void)flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE vb_GetPrivateData(
    IDirect3DVertexBuffer8 *This, REFGUID guid, void *data, DWORD *size)
{
    (void)This; (void)guid; (void)data; (void)size;
    return D3DERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE vb_FreePrivateData(
    IDirect3DVertexBuffer8 *This, REFGUID guid)
{
    (void)This; (void)guid;
    return D3DERR_NOTFOUND;
}

static DWORD STDMETHODCALLTYPE vb_SetPriority(IDirect3DVertexBuffer8 *This, DWORD prio) {
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    DWORD old;
    if (vb == NULL) return 0u;
    old = vb->priority;
    vb->priority = prio;
    return old;
}

static DWORD STDMETHODCALLTYPE vb_GetPriority(IDirect3DVertexBuffer8 *This) {
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    return (vb != NULL) ? vb->priority : 0u;
}

static void STDMETHODCALLTYPE vb_PreLoad(IDirect3DVertexBuffer8 *This) {
    (void)This;
}

static D3DRESOURCETYPE STDMETHODCALLTYPE vb_GetType(IDirect3DVertexBuffer8 *This) {
    (void)This;
    return D3DRTYPE_VERTEXBUFFER;
}

static HRESULT STDMETHODCALLTYPE vb_Lock(
    IDirect3DVertexBuffer8 *This, UINT OffsetToLock, UINT SizeToLock,
    BYTE **ppbData, DWORD Flags)
{
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK |
                                  D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE);
    if (vb == NULL || ppbData == NULL || (Flags & ~allowed) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (OffsetToLock > vb->length || SizeToLock > vb->length - OffsetToLock) {
        return D3DERR_INVALIDCALL;
    }
    vb->lock_count++;
    *ppbData = vb->data + OffsetToLock;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_Unlock(IDirect3DVertexBuffer8 *This) {
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    if (vb == NULL || vb->lock_count == 0u) return D3DERR_INVALIDCALL;
    vb->lock_count--;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_GetDesc(
    IDirect3DVertexBuffer8 *This, D3DVERTEXBUFFER_DESC *pDesc)
{
    GxpD3d8VertexBuffer *vb = vb_from_iface(This);
    if (vb == NULL || pDesc == NULL) return D3DERR_INVALIDCALL;
    pDesc->Format = D3DFMT_VERTEXDATA;
    pDesc->Type = D3DRTYPE_VERTEXBUFFER;
    pDesc->Usage = vb->usage;
    pDesc->Pool = vb->pool;
    pDesc->Size = vb->length;
    pDesc->FVF = vb->fvf;
    return D3D_OK;
}

static const IDirect3DVertexBuffer8Vtbl g_vb8_vtbl = {
    vb_QueryInterface,
    vb_AddRef,
    vb_Release,
    vb_GetDevice,
    vb_SetPrivateData,
    vb_GetPrivateData,
    vb_FreePrivateData,
    vb_SetPriority,
    vb_GetPriority,
    vb_PreLoad,
    vb_GetType,
    vb_Lock,
    vb_Unlock,
    vb_GetDesc
};

/* =========================================================================
 * IDirect3DIndexBuffer8 implementation
 * ========================================================================= */

static ULONG STDMETHODCALLTYPE ib_AddRef(IDirect3DIndexBuffer8 *This) {
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    return (ib != NULL) ? d8_atomic_add(&ib->refcount, 1) : 0u;
}

static ULONG STDMETHODCALLTYPE ib_Release(IDirect3DIndexBuffer8 *This) {
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    ULONG rc;
    if (ib == NULL) return 0u;
    rc = d8_atomic_add(&ib->refcount, -1);
    if (rc == 0u) {
        GxpD3d8Device *dev = ib->dev;
        ib->magic = 0u;
        if (ib->data != NULL) {
            GlobalFree(ib->data);
            ib->data = NULL;
        }
        GlobalFree(ib);
        if (dev != NULL) {
            (void)d8_atomic_add(&dev->child_count, -1);
        }
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE ib_QueryInterface(
    IDirect3DIndexBuffer8 *This, REFIID riid, void **ppv)
{
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (ib == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) ||
        d8_guid_eq(riid, &g_iid_idirect3dresource8) ||
        d8_guid_eq(riid, &g_iid_idirect3dindexbuffer8)) {
        ib_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE ib_GetDevice(
    IDirect3DIndexBuffer8 *This, IDirect3DDevice8 **ppDevice)
{
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    if (ppDevice == NULL) return D3DERR_INVALIDCALL;
    *ppDevice = NULL;
    if (ib == NULL || ib->dev == NULL || ib->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&ib->dev->iface);
    *ppDevice = &ib->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE ib_SetPrivateData(
    IDirect3DIndexBuffer8 *This, REFGUID guid, const void *data, DWORD size, DWORD flags)
{
    (void)This; (void)guid; (void)data; (void)size; (void)flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE ib_GetPrivateData(
    IDirect3DIndexBuffer8 *This, REFGUID guid, void *data, DWORD *size)
{
    (void)This; (void)guid; (void)data; (void)size;
    return D3DERR_NOTFOUND;
}

static HRESULT STDMETHODCALLTYPE ib_FreePrivateData(
    IDirect3DIndexBuffer8 *This, REFGUID guid)
{
    (void)This; (void)guid;
    return D3DERR_NOTFOUND;
}

static DWORD STDMETHODCALLTYPE ib_SetPriority(IDirect3DIndexBuffer8 *This, DWORD prio) {
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    DWORD old;
    if (ib == NULL) return 0u;
    old = ib->priority;
    ib->priority = prio;
    return old;
}

static DWORD STDMETHODCALLTYPE ib_GetPriority(IDirect3DIndexBuffer8 *This) {
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    return (ib != NULL) ? ib->priority : 0u;
}

static void STDMETHODCALLTYPE ib_PreLoad(IDirect3DIndexBuffer8 *This) {
    (void)This;
}

static D3DRESOURCETYPE STDMETHODCALLTYPE ib_GetType(IDirect3DIndexBuffer8 *This) {
    (void)This;
    return D3DRTYPE_INDEXBUFFER;
}

static HRESULT STDMETHODCALLTYPE ib_Lock(
    IDirect3DIndexBuffer8 *This, UINT OffsetToLock, UINT SizeToLock,
    BYTE **ppbData, DWORD Flags)
{
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK |
                                  D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE);
    if (ib == NULL || ppbData == NULL || (Flags & ~allowed) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (OffsetToLock > ib->length || SizeToLock > ib->length - OffsetToLock) {
        return D3DERR_INVALIDCALL;
    }
    ib->lock_count++;
    *ppbData = ib->data + OffsetToLock;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE ib_Unlock(IDirect3DIndexBuffer8 *This) {
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    if (ib == NULL || ib->lock_count == 0u) return D3DERR_INVALIDCALL;
    ib->lock_count--;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE ib_GetDesc(
    IDirect3DIndexBuffer8 *This, D3DINDEXBUFFER_DESC *pDesc)
{
    GxpD3d8IndexBuffer *ib = ib_from_iface(This);
    if (ib == NULL || pDesc == NULL) return D3DERR_INVALIDCALL;
    pDesc->Format = ib->format;
    pDesc->Type = D3DRTYPE_INDEXBUFFER;
    pDesc->Usage = ib->usage;
    pDesc->Pool = ib->pool;
    pDesc->Size = ib->length;
    return D3D_OK;
}

static const IDirect3DIndexBuffer8Vtbl g_ib8_vtbl = {
    ib_QueryInterface,
    ib_AddRef,
    ib_Release,
    ib_GetDevice,
    ib_SetPrivateData,
    ib_GetPrivateData,
    ib_FreePrivateData,
    ib_SetPriority,
    ib_GetPriority,
    ib_PreLoad,
    ib_GetType,
    ib_Lock,
    ib_Unlock,
    ib_GetDesc
};

/* =========================================================================
 * Pixel shader subset helpers (PS 1.1 hardware-backed 3-program subset)
 * ========================================================================= */

static GxpD3d8PixelShader *ps_lookup(GxpD3d8Device *dev, DWORD handle) {
    DWORD slot_num;
    GxpD3d8PixelShader *ps;
    if (dev == NULL || handle == 0u) {
        return NULL;
    }
    slot_num = handle & 0xFFu;
    if (slot_num == 0u || slot_num > GXP_D3D8_MAX_PIXEL_SHADERS) {
        return NULL;
    }
    ps = &dev->ps_slots[slot_num - 1u];
    if (ps->used == 0u || ps->handle != handle || ps->bytecode == NULL) {
        return NULL;
    }
    return ps;
}

static void ps_clear_sb_all(GxpD3d8Device *dev) {
    if (dev == NULL) return;
    d8_zero(dev->ps_sb, (DWORD)sizeof(dev->ps_sb));
    dev->ps_sb_rec_has = 0u;
    dev->ps_sb_rec_handle = 0u;
}

static void ps_free_all(GxpD3d8Device *dev) {
    DWORD i;
    if (dev == NULL) return;
    dev->current_ps = 0u;
    ps_clear_sb_all(dev);
    for (i = 0u; i < GXP_D3D8_MAX_PIXEL_SHADERS; ++i) {
        if (dev->ps_slots[i].bytecode != NULL) {
            GlobalFree(dev->ps_slots[i].bytecode);
            dev->ps_slots[i].bytecode = NULL;
        }
    }
    d8_zero(dev->ps_slots, (DWORD)sizeof(dev->ps_slots));
}

static HRESULT ps_active_bridge_mode(GxpD3d8Device *dev, DWORD *out_mode) {
    GxpD3d8PixelShader *ps;
    if (dev == NULL || out_mode == NULL) return D3DERR_INVALIDCALL;
    if (dev->current_ps == 0u) {
        *out_mode = GXP_D3D8_PS_NONE;
        return D3D_OK;
    }
    ps = ps_lookup(dev, dev->current_ps);
    if (ps == NULL) {
        *out_mode = GXP_D3D8_PS_NONE;
        return D3DERR_INVALIDCALL;
    }
    switch (ps->mode) {
    case GXP_PS1_DIFFUSE:  *out_mode = GXP_D3D8_PS_DIFFUSE;  return D3D_OK;
    case GXP_PS1_TEXTURE:  *out_mode = GXP_D3D8_PS_TEXTURE;  return D3D_OK;
    case GXP_PS1_MODULATE: *out_mode = GXP_D3D8_PS_MODULATE; return D3D_OK;
    default:
        *out_mode = GXP_D3D8_PS_NONE;
        return D3DERR_NOTAVAILABLE;
    }
}

/* =========================================================================
 * IDirect3DDevice8 implementation
 * ========================================================================= */

static void device_unbind_all(GxpD3d8Device *dev) {
    GxpD3d8Texture *t = dev->tex0;
    GxpD3d8VertexBuffer *vb = dev->stream0_vb;
    GxpD3d8IndexBuffer *ib = dev->indices_ib;

    dev->tex0 = NULL;
    dev->stream0_vb = NULL;
    dev->stream0_stride = 0u;
    dev->indices_ib = NULL;
    dev->base_vertex_index = 0u;

    if (dev->d7 != NULL) {
        (void)gxp_d3d7_set_texture(dev->d7, NULL);
    }
    if (t != NULL) tex_Release(&t->iface);
    if (vb != NULL) vb_Release(&vb->iface);
    if (ib != NULL) ib_Release(&ib->iface);
}

static HRESULT STDMETHODCALLTYPE dev_QueryInterface(
    IDirect3DDevice8 *This, REFIID riid, void **ppv)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (dev == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) ||
        d8_guid_eq(riid, &g_iid_idirect3ddevice8)) {
        dev_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dev_AddRef(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return 0u;
    return d8_atomic_add(&dev->ext_ref, 1);
}

static ULONG STDMETHODCALLTYPE dev_Release(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    ULONG rc;
    if (dev == NULL) return 0u;
    rc = d8_atomic_add(&dev->ext_ref, -1);
    if (rc == 0u) {
        GxpD3d8Root *root = dev->root;
        void *d7 = dev->d7;
        DWORD *stage = dev->bb_stage;

        device_unbind_all(dev);
        ps_free_all(dev);
        dev->active = 0u;
        dev->in_scene = 0u;
        dev->d7 = NULL;
        dev->root = NULL;
        dev->bb_stage = NULL;
        dev->bb_surf.magic = 0u;
        dev->ds_surf.magic = 0u;

        if (d7 != NULL) gxp_d3d7_destroy(d7);
        if (stage != NULL) GlobalFree(stage);
        if (root != NULL) IDirect3D8_Release(&root->iface);
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE dev_TestCooperativeLevel(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    return d8_hw_ready() ? D3D_OK : D3DERR_DEVICELOST;
}

static UINT STDMETHODCALLTYPE dev_GetAvailableTextureMem(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    return (dev != NULL && d8_hw_ready()) ? (16u * 1024u * 1024u) : 0u;
}

static HRESULT STDMETHODCALLTYPE dev_ResourceManagerDiscardBytes(
    IDirect3DDevice8 *This, DWORD Bytes)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    (void)Bytes;
    return (dev != NULL) ? D3D_OK : D3DERR_INVALIDCALL;
}

static HRESULT STDMETHODCALLTYPE dev_GetDirect3D(
    IDirect3DDevice8 *This, IDirect3D8 **ppD3D8)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppD3D8 == NULL) return D3DERR_INVALIDCALL;
    *ppD3D8 = NULL;
    if (dev == NULL || dev->root == NULL) return D3DERR_INVALIDCALL;
    IDirect3D8_AddRef(&dev->root->iface);
    *ppD3D8 = &dev->root->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetDeviceCaps(
    IDirect3DDevice8 *This, D3DCAPS8 *pCaps)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pCaps == NULL) return D3DERR_INVALIDCALL;
    fill_caps8(pCaps);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetDisplayMode(
    IDirect3DDevice8 *This, D3DDISPLAYMODE *pMode)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMode == NULL) return D3DERR_INVALIDCALL;
    query_desktop_mode(pMode);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetCreationParameters(
    IDirect3DDevice8 *This, D3DDEVICE_CREATION_PARAMETERS *pParams)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pParams == NULL) return D3DERR_INVALIDCALL;
    pParams->AdapterOrdinal = D3DADAPTER_DEFAULT;
    pParams->DeviceType = D3DDEVTYPE_HAL;
    pParams->hFocusWindow = dev->focus_hwnd;
    pParams->BehaviorFlags = dev->behavior_flags;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetCursorProperties(
    IDirect3DDevice8 *This, UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8 *pCursorBitmap)
{
    (void)This; (void)XHotSpot; (void)YHotSpot; (void)pCursorBitmap;
    return D3DERR_NOTAVAILABLE;
}

static void STDMETHODCALLTYPE dev_SetCursorPosition(
    IDirect3DDevice8 *This, UINT XScreenSpace, UINT YScreenSpace, DWORD Flags)
{
    (void)This; (void)XScreenSpace; (void)YScreenSpace; (void)Flags;
}

static WINBOOL STDMETHODCALLTYPE dev_ShowCursor(IDirect3DDevice8 *This, WINBOOL bShow) {
    (void)This; (void)bShow;
    return FALSE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateAdditionalSwapChain(
    IDirect3DDevice8 *This, D3DPRESENT_PARAMETERS *pPP, IDirect3DSwapChain8 **pSwapChain)
{
    (void)This; (void)pPP;
    if (pSwapChain != NULL) *pSwapChain = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_Reset(
    IDirect3DDevice8 *This, D3DPRESENT_PARAMETERS *pPP)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    UINT w = 0u, h = 0u;
    D3DFORMAT bb_fmt = D3DFMT_UNKNOWN;
    D3DFORMAT ds_fmt = D3DFMT_UNKNOWN;
    HWND hwnd = NULL;
    BOOL lockable = FALSE, has_depth = FALSE;
    void *new_d7 = NULL;
    HRESULT hr;

    if (dev == NULL || pPP == NULL || dev->in_scene != 0u ||
        dev->bb_surf.locked != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (!d8_hw_ready()) return D3DERR_DEVICELOST;
    if (!validate_and_resolve_pp(dev->focus_hwnd, pPP, &w, &h, &bb_fmt, &hwnd,
                                 &lockable, &has_depth, &ds_fmt)) {
        return D3DERR_INVALIDCALL;
    }

    device_unbind_all(dev);
    if (dev->bb_stage != NULL) {
        GlobalFree(dev->bb_stage);
        dev->bb_stage = NULL;
    }
    if (dev->d7 != NULL) {
        gxp_d3d7_destroy(dev->d7);
        dev->d7 = NULL;
    }

    hr = gxp_d3d7_create((DWORD)w, (DWORD)h, has_depth ? 1 : 0, &new_d7);
    if (FAILED(hr) || new_d7 == NULL) {
        ps_free_all(dev);
        dev->active = 0u;
        return hr;
    }

    dev->d7 = new_d7;
    dev->hwnd = hwnd;
    dev->windowed = pPP->Windowed;
    dev->width = w;
    dev->height = h;
    dev->bb_format = bb_fmt;
    dev->lockable_bb = lockable;
    dev->has_depth = has_depth;
    dev->ds_format = ds_fmt;
    dev->swap_effect = pPP->SwapEffect;
    dev->active = 1u;
    dev->in_scene = 0u;
    dev->recording_sb = 0u;
    dev->current_fvf = 0u;
    dev->current_ps = 0u;
    ps_clear_sb_all(dev);
    init_device_surfaces(dev);

    pPP->BackBufferWidth = w;
    pPP->BackBufferHeight = h;
    pPP->BackBufferFormat = bb_fmt;
    pPP->BackBufferCount = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_Present(
    IDirect3DDevice8 *This, const RECT *pSrcRect, const RECT *pDstRect,
    HWND hDestWindowOverride, const RGNDATA *pDirtyRegion)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    INT dx = 0, dy = 0;

    if (dev == NULL || dev->in_scene != 0u || dev->bb_surf.locked != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (pDirtyRegion != NULL) {
        return D3DERR_NOTAVAILABLE;
    }

    if (dev->windowed == FALSE) {
        if (pSrcRect != NULL || pDstRect != NULL) {
            return D3DERR_INVALIDCALL;
        }
        return gxp_d3d7_present(dev->d7, NULL, 0, 0);
    }

    if (pSrcRect != NULL) {
        if (pSrcRect->left != 0 || pSrcRect->top != 0 ||
            pSrcRect->right != (LONG)dev->width ||
            pSrcRect->bottom != (LONG)dev->height) {
            return D3DERR_NOTAVAILABLE;
        }
    }
    if (pDstRect != NULL) {
        if ((pDstRect->right - pDstRect->left) != (LONG)dev->width ||
            (pDstRect->bottom - pDstRect->top) != (LONG)dev->height) {
            return D3DERR_NOTAVAILABLE;
        }
        dx = (INT)pDstRect->left;
        dy = (INT)pDstRect->top;
    }

    {
        HWND hwnd = (hDestWindowOverride != NULL) ? hDestWindowOverride : dev->hwnd;
        HDC hdc;
        HRESULT hr;
        if (hwnd == NULL || !IsWindow(hwnd)) return D3DERR_INVALIDCALL;
        hdc = GetDC(hwnd);
        if (hdc == NULL) return D3DERR_INVALIDCALL;
        hr = gxp_d3d7_present(dev->d7, hdc, dx, dy);
        ReleaseDC(hwnd, hdc);
        return hr;
    }
}

static HRESULT STDMETHODCALLTYPE dev_GetBackBuffer(
    IDirect3DDevice8 *This, UINT BackBuffer, D3DBACKBUFFER_TYPE Type,
    IDirect3DSurface8 **ppBackBuffer)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppBackBuffer == NULL) return D3DERR_INVALIDCALL;
    *ppBackBuffer = NULL;
    if (dev == NULL || BackBuffer != 0u || Type != D3DBACKBUFFER_TYPE_MONO) {
        return D3DERR_INVALIDCALL;
    }
    dev_AddRef(This);
    *ppBackBuffer = &dev->bb_surf.iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetRasterStatus(
    IDirect3DDevice8 *This, D3DRASTER_STATUS *pRasterStatus)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    unsigned t;
    if (dev == NULL || pRasterStatus == NULL) return D3DERR_INVALIDCALL;
    t = g9_timing();
    if (t == 0u) return D3DERR_DEVICELOST;
    if ((t & 0x00FFFFFFu) >= 65536u) {
        pRasterStatus->InVBlank = TRUE;
        pRasterStatus->ScanLine = 0u;
    } else {
        pRasterStatus->InVBlank = FALSE;
        pRasterStatus->ScanLine = ((t & 0x0000FFFFu) * (UINT)dev->height) >> 16;
    }
    return D3D_OK;
}

static void STDMETHODCALLTYPE dev_SetGammaRamp(
    IDirect3DDevice8 *This, DWORD Flags, const D3DGAMMARAMP *pRamp)
{
    (void)This; (void)Flags; (void)pRamp;
}

static void STDMETHODCALLTYPE dev_GetGammaRamp(
    IDirect3DDevice8 *This, D3DGAMMARAMP *pRamp)
{
    UINT i;
    (void)This;
    if (pRamp == NULL) return;
    for (i = 0u; i < 256u; ++i) {
        WORD v = (WORD)(i << 8);
        pRamp->red[i] = v;
        pRamp->green[i] = v;
        pRamp->blue[i] = v;
    }
}

static HRESULT STDMETHODCALLTYPE dev_CreateTexture(
    IDirect3DDevice8 *This, UINT Width, UINT Height, UINT Levels,
    DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8 **ppTexture)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD fmt_id, bpp, full_levels, n_levels, i;
    GxpD3d8Texture *tex;
    GxpD3d8TexLevel bridge_lv[GXP_D3D8_MAX_MIP_LEVELS];
    UINT cw, ch;

    if (ppTexture == NULL) return D3DERR_INVALIDCALL;
    *ppTexture = NULL;
    if (dev == NULL) return D3DERR_INVALIDCALL;

    if (Usage != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if (Pool != D3DPOOL_DEFAULT && Pool != D3DPOOL_MANAGED &&
        Pool != D3DPOOL_SYSTEMMEM && Pool != D3DPOOL_SCRATCH) {
        return D3DERR_INVALIDCALL;
    }
    if (Width == 0u || Height == 0u ||
        Width > GXP_D3D8_MAX_TEX_DIM || Height > GXP_D3D8_MAX_TEX_DIM) {
        return D3DERR_INVALIDCALL;
    }
    fmt_id = d8_fmt_to_bridge(Format);
    bpp = d8_fmt_bpp(Format);
    if (fmt_id == GXP_D3D8_FMT_NONE || bpp == 0u) {
        return D3DERR_NOTAVAILABLE;
    }

    full_levels = d8_full_mip_count(Width, Height);
    n_levels = (Levels == 0u) ? full_levels : (DWORD)Levels;
    if (n_levels > full_levels || n_levels > GXP_D3D8_MAX_MIP_LEVELS) {
        return D3DERR_INVALIDCALL;
    }

    tex = (GxpD3d8Texture *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                       (SIZE_T)sizeof(GxpD3d8Texture));
    if (tex == NULL) return E_OUTOFMEMORY;

    tex->iface.lpVtbl = (IDirect3DTexture8Vtbl *)&g_tex8_vtbl;
    tex->magic = GXP_D3D8_TEX_MAGIC;
    tex->refcount = 1;
    tex->dev = dev;
    tex->width = Width;
    tex->height = Height;
    tex->level_count = n_levels;
    tex->format = Format;
    tex->usage = Usage;
    tex->pool = Pool;
    tex->dirty = 1u;

    cw = Width;
    ch = Height;
    for (i = 0u; i < n_levels; ++i) {
        DWORD pitch = (DWORD)cw * bpp;
        BYTE *bits = (BYTE *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                         (SIZE_T)pitch * (SIZE_T)ch);
        if (bits == NULL) {
            DWORD j;
            for (j = 0u; j < i; ++j) {
                GlobalFree(tex->levels[j].bits);
            }
            GlobalFree(tex);
            return E_OUTOFMEMORY;
        }
        tex->levels[i].iface.lpVtbl = (IDirect3DSurface8Vtbl *)&g_surf8_vtbl;
        tex->levels[i].magic = GXP_D3D8_SURF_MAGIC;
        tex->levels[i].kind = SURF_KIND_TEX_LEVEL;
        tex->levels[i].dev = dev;
        tex->levels[i].owner_tex = tex;
        tex->levels[i].level_idx = (UINT)i;
        tex->levels[i].width = cw;
        tex->levels[i].height = ch;
        tex->levels[i].format = Format;
        tex->levels[i].usage = Usage;
        tex->levels[i].pool = Pool;
        tex->levels[i].pitch = pitch;
        tex->levels[i].bits = bits;

        bridge_lv[i].width = (DWORD)cw;
        bridge_lv[i].height = (DWORD)ch;
        bridge_lv[i].pitch = pitch;
        bridge_lv[i].bits = bits;

        if (cw > 1u) cw >>= 1;
        if (ch > 1u) ch >>= 1;
    }

    tex->d3d7_adapter = gxp_d3d7_tex_create(fmt_id, n_levels, bridge_lv,
                                            tex, tex_on_d3d7_addref,
                                            tex_on_d3d7_release);
    if (tex->d3d7_adapter == NULL) {
        for (i = 0u; i < n_levels; ++i) {
            GlobalFree(tex->levels[i].bits);
        }
        GlobalFree(tex);
        return E_OUTOFMEMORY;
    }

    (void)d8_atomic_add(&dev->child_count, 1);
    *ppTexture = &tex->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateVolumeTexture(
    IDirect3DDevice8 *This, UINT w, UINT h, UINT d, UINT lv,
    DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DVolumeTexture8 **pp)
{
    (void)This; (void)w; (void)h; (void)d; (void)lv; (void)u; (void)f; (void)p;
    if (pp != NULL) *pp = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateCubeTexture(
    IDirect3DDevice8 *This, UINT e, UINT lv, DWORD u,
    D3DFORMAT f, D3DPOOL p, IDirect3DCubeTexture8 **pp)
{
    (void)This; (void)e; (void)lv; (void)u; (void)f; (void)p;
    if (pp != NULL) *pp = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateVertexBuffer(
    IDirect3DDevice8 *This, UINT Length, DWORD Usage, DWORD FVF,
    D3DPOOL Pool, IDirect3DVertexBuffer8 **ppVertexBuffer)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    const DWORD allowed_usage = (DWORD)(D3DUSAGE_WRITEONLY | D3DUSAGE_SOFTWAREPROCESSING |
                                        D3DUSAGE_DONOTCLIP | D3DUSAGE_DYNAMIC);
    GxpD3d8VertexBuffer *vb;

    if (ppVertexBuffer == NULL) return D3DERR_INVALIDCALL;
    *ppVertexBuffer = NULL;
    if (dev == NULL || Length == 0u || Length > (16u * 1024u * 1024u)) {
        return D3DERR_INVALIDCALL;
    }
    if ((Usage & ~allowed_usage) != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if (Pool != D3DPOOL_DEFAULT && Pool != D3DPOOL_MANAGED && Pool != D3DPOOL_SYSTEMMEM) {
        return D3DERR_INVALIDCALL;
    }
    if (FVF != 0u && !gxp_d3d7_decode_fvf(FVF, NULL)) {
        return D3DERR_INVALIDCALL;
    }

    vb = (GxpD3d8VertexBuffer *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                           (SIZE_T)sizeof(GxpD3d8VertexBuffer));
    if (vb == NULL) return E_OUTOFMEMORY;
    vb->data = (BYTE *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (SIZE_T)Length);
    if (vb->data == NULL) {
        GlobalFree(vb);
        return E_OUTOFMEMORY;
    }
    vb->iface.lpVtbl = (IDirect3DVertexBuffer8Vtbl *)&g_vb8_vtbl;
    vb->magic = GXP_D3D8_VB_MAGIC;
    vb->refcount = 1;
    vb->dev = dev;
    vb->length = Length;
    vb->usage = Usage;
    vb->fvf = FVF;
    vb->pool = Pool;

    (void)d8_atomic_add(&dev->child_count, 1);
    *ppVertexBuffer = &vb->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateIndexBuffer(
    IDirect3DDevice8 *This, UINT Length, DWORD Usage, D3DFORMAT Format,
    D3DPOOL Pool, IDirect3DIndexBuffer8 **ppIndexBuffer)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    const DWORD allowed_usage = (DWORD)(D3DUSAGE_WRITEONLY | D3DUSAGE_SOFTWAREPROCESSING |
                                        D3DUSAGE_DONOTCLIP | D3DUSAGE_DYNAMIC);
    GxpD3d8IndexBuffer *ib;

    if (ppIndexBuffer == NULL) return D3DERR_INVALIDCALL;
    *ppIndexBuffer = NULL;
    if (dev == NULL || Length == 0u || (Length & 1u) != 0u ||
        Length > (4u * 1024u * 1024u)) {
        return D3DERR_INVALIDCALL;
    }
    if ((Usage & ~allowed_usage) != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if (Format != D3DFMT_INDEX16) {
        return D3DERR_NOTAVAILABLE;
    }
    if (Pool != D3DPOOL_DEFAULT && Pool != D3DPOOL_MANAGED && Pool != D3DPOOL_SYSTEMMEM) {
        return D3DERR_INVALIDCALL;
    }

    ib = (GxpD3d8IndexBuffer *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                           (SIZE_T)sizeof(GxpD3d8IndexBuffer));
    if (ib == NULL) return E_OUTOFMEMORY;
    ib->data = (BYTE *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (SIZE_T)Length);
    if (ib->data == NULL) {
        GlobalFree(ib);
        return E_OUTOFMEMORY;
    }
    ib->iface.lpVtbl = (IDirect3DIndexBuffer8Vtbl *)&g_ib8_vtbl;
    ib->magic = GXP_D3D8_IB_MAGIC;
    ib->refcount = 1;
    ib->dev = dev;
    ib->length = Length;
    ib->usage = Usage;
    ib->format = Format;
    ib->pool = Pool;

    (void)d8_atomic_add(&dev->child_count, 1);
    *ppIndexBuffer = &ib->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateRenderTarget(
    IDirect3DDevice8 *This, UINT w, UINT h, D3DFORMAT f,
    D3DMULTISAMPLE_TYPE ms, WINBOOL lockable, IDirect3DSurface8 **pp)
{
    (void)This; (void)w; (void)h; (void)f; (void)ms; (void)lockable;
    if (pp != NULL) *pp = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateDepthStencilSurface(
    IDirect3DDevice8 *This, UINT w, UINT h, D3DFORMAT f,
    D3DMULTISAMPLE_TYPE ms, IDirect3DSurface8 **pp)
{
    (void)This; (void)w; (void)h; (void)f; (void)ms;
    if (pp != NULL) *pp = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateImageSurface(
    IDirect3DDevice8 *This, UINT Width, UINT Height, D3DFORMAT Format,
    IDirect3DSurface8 **ppSurface)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD bpp;
    DWORD pitch;
    GxpD3d8Surface *s;

    if (ppSurface == NULL) return D3DERR_INVALIDCALL;
    *ppSurface = NULL;
    if (dev == NULL || Width == 0u || Height == 0u ||
        Width > 1280u || Height > 800u) {
        return D3DERR_INVALIDCALL;
    }
    bpp = d8_fmt_bpp(Format);
    if (d8_fmt_to_bridge(Format) == GXP_D3D8_FMT_NONE || bpp == 0u) {
        return D3DERR_NOTAVAILABLE;
    }

    pitch = (DWORD)Width * bpp;
    s = (GxpD3d8Surface *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                      (SIZE_T)sizeof(GxpD3d8Surface));
    if (s == NULL) return E_OUTOFMEMORY;
    s->bits = (BYTE *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                  (SIZE_T)pitch * (SIZE_T)Height);
    if (s->bits == NULL) {
        GlobalFree(s);
        return E_OUTOFMEMORY;
    }

    s->iface.lpVtbl = (IDirect3DSurface8Vtbl *)&g_surf8_vtbl;
    s->magic = GXP_D3D8_SURF_MAGIC;
    s->refcount = 1;
    s->kind = SURF_KIND_IMAGE;
    s->dev = dev;
    s->width = Width;
    s->height = Height;
    s->format = Format;
    s->usage = 0u;
    s->pool = D3DPOOL_SYSTEMMEM;
    s->pitch = pitch;

    (void)d8_atomic_add(&dev->child_count, 1);
    *ppSurface = &s->iface;
    return D3D_OK;
}

static HRESULT copy_mem_rect(
    GxpD3d8Surface *src, UINT sx0, UINT sy0,
    GxpD3d8Surface *dst, UINT dx0, UINT dy0,
    UINT rw, UINT rh, DWORD bpp)
{
    DWORD row_bytes = (DWORD)rw * bpp;
    UINT y;
    if (src == dst && dy0 > sy0) {
        for (y = rh; y > 0u; --y) {
            BYTE *d = dst->bits + (dy0 + y - 1u) * dst->pitch + dx0 * bpp;
            const BYTE *s = src->bits + (sy0 + y - 1u) * src->pitch + sx0 * bpp;
            d8_copy(d, s, row_bytes);
        }
    } else if (src == dst && dy0 == sy0 && dx0 > sx0) {
        for (y = 0u; y < rh; ++y) {
            BYTE *d = dst->bits + (dy0 + y) * dst->pitch + dx0 * bpp;
            const BYTE *s = src->bits + (sy0 + y) * src->pitch + sx0 * bpp;
            DWORD k;
            for (k = row_bytes; k > 0u; --k) d[k - 1u] = s[k - 1u];
        }
    } else {
        for (y = 0u; y < rh; ++y) {
            d8_copy(dst->bits + (dy0 + y) * dst->pitch + dx0 * bpp,
                    src->bits + (sy0 + y) * src->pitch + sx0 * bpp,
                    row_bytes);
        }
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CopyRects(
    IDirect3DDevice8 *This,
    IDirect3DSurface8 *pSourceSurface, const RECT *pSourceRectsArray,
    UINT cRects, IDirect3DSurface8 *pDestinationSurface,
    const POINT *pDestPointsArray)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8Surface *src = surf_from_iface(pSourceSurface);
    GxpD3d8Surface *dst = surf_from_iface(pDestinationSurface);
    DWORD bpp;
    RECT full_rect;
    POINT zero_pt = { 0, 0 };
    const RECT *rects;
    const POINT *pts;
    UINT count, i;

    if (dev == NULL || src == NULL || dst == NULL) return D3DERR_INVALIDCALL;
    if (src->dev != dev || dst->dev != dev) return D3DERR_INVALIDCALL;
    if (dev->in_scene != 0u) return D3DERR_INVALIDCALL;
    if (src->kind == SURF_KIND_DEPTH || dst->kind == SURF_KIND_DEPTH) {
        return D3DERR_INVALIDCALL;
    }
    if (src->locked != 0u || dst->locked != 0u) return D3DERR_INVALIDCALL;
    if (src->format != dst->format) return D3DERR_INVALIDCALL;
    bpp = d8_fmt_bpp(src->format);
    if (bpp == 0u) return D3DERR_INVALIDCALL;

    if (cRects == 0u) {
        if (pSourceRectsArray != NULL || pDestPointsArray != NULL) {
            return D3DERR_INVALIDCALL;
        }
        full_rect.left = 0;
        full_rect.top = 0;
        full_rect.right = (LONG)src->width;
        full_rect.bottom = (LONG)src->height;
        rects = &full_rect;
        pts = &zero_pt;
        count = 1u;
    } else {
        if (pSourceRectsArray == NULL) return D3DERR_INVALIDCALL;
        rects = pSourceRectsArray;
        pts = pDestPointsArray;
        count = cRects;
    }

    /* Validate all rectangles before mutating destination. */
    for (i = 0u; i < count; ++i) {
        LONG rw = rects[i].right - rects[i].left;
        LONG rh = rects[i].bottom - rects[i].top;
        LONG dx = (pts != NULL) ? pts[i].x : rects[i].left;
        LONG dy = (pts != NULL) ? pts[i].y : rects[i].top;
        if (rects[i].left < 0 || rects[i].top < 0 || rw <= 0 || rh <= 0 ||
            (UINT)rects[i].right > src->width || (UINT)rects[i].bottom > src->height ||
            dx < 0 || dy < 0 ||
            (UINT)(dx + rw) > dst->width || (UINT)(dy + rh) > dst->height) {
            return D3DERR_INVALIDCALL;
        }
    }

    for (i = 0u; i < count; ++i) {
        UINT sx0 = (UINT)rects[i].left;
        UINT sy0 = (UINT)rects[i].top;
        UINT rw = (UINT)(rects[i].right - rects[i].left);
        UINT rh = (UINT)(rects[i].bottom - rects[i].top);
        UINT dx0 = (pts != NULL) ? (UINT)pts[i].x : sx0;
        UINT dy0 = (pts != NULL) ? (UINT)pts[i].y : sy0;
        HRESULT hr;

        if (src->kind == SURF_KIND_BACKBUFFER && dst->kind != SURF_KIND_BACKBUFFER) {
            hr = read_backbuffer_rect(dev, sx0, sy0, rw, rh,
                                      dst->bits, dst->pitch, dx0, dy0);
        } else if (src->kind != SURF_KIND_BACKBUFFER && dst->kind == SURF_KIND_BACKBUFFER) {
            if (!gxp_d3d7_blit_rect((DWORD)dx0, (DWORD)dy0, (DWORD)rw, (DWORD)rh,
                                    (const DWORD *)(src->bits + sy0 * src->pitch) + sx0,
                                    src->pitch / 4u)) {
                return D3DERR_DRIVERINTERNALERROR;
            }
            hr = D3D_OK;
        } else if (src->kind == SURF_KIND_BACKBUFFER && dst->kind == SURF_KIND_BACKBUFFER) {
            hr = ensure_bb_stage(dev);
            if (FAILED(hr)) return hr;
            hr = read_backbuffer_rect(dev, sx0, sy0, rw, rh,
                                      (BYTE *)dev->bb_stage, dst->pitch, 0u, 0u);
            if (FAILED(hr)) return hr;
            if (!gxp_d3d7_blit_rect((DWORD)dx0, (DWORD)dy0, (DWORD)rw, (DWORD)rh,
                                    dev->bb_stage, (DWORD)dev->width)) {
                return D3DERR_DRIVERINTERNALERROR;
            }
        } else {
            hr = copy_mem_rect(src, sx0, sy0, dst, dx0, dy0, rw, rh, bpp);
        }
        if (FAILED(hr)) return hr;
    }

    if (dst->kind == SURF_KIND_TEX_LEVEL && dst->owner_tex != NULL) {
        dst->owner_tex->dirty = 1u;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_UpdateTexture(
    IDirect3DDevice8 *This,
    IDirect3DBaseTexture8 *pSourceTexture,
    IDirect3DBaseTexture8 *pDestinationTexture)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8Texture *src = tex_from_iface((IDirect3DTexture8 *)pSourceTexture);
    GxpD3d8Texture *dst = tex_from_iface((IDirect3DTexture8 *)pDestinationTexture);
    DWORD src_start = 0u, i;

    if (dev == NULL || src == NULL || dst == NULL) return D3DERR_INVALIDCALL;
    if (src->dev != dev || dst->dev != dev) return D3DERR_INVALIDCALL;
    if (src->pool != D3DPOOL_SYSTEMMEM || dst->pool != D3DPOOL_DEFAULT) {
        return D3DERR_INVALIDCALL;
    }
    if (src->format != dst->format || src->level_count < dst->level_count) {
        return D3DERR_INVALIDCALL;
    }

    while (src_start < src->level_count &&
           (src->levels[src_start].width != dst->levels[0].width ||
            src->levels[src_start].height != dst->levels[0].height)) {
        ++src_start;
    }
    if (src_start + dst->level_count > src->level_count) {
        return D3DERR_INVALIDCALL;
    }

    for (i = 0u; i < dst->level_count; ++i) {
        GxpD3d8Surface *sl = &src->levels[src_start + i];
        GxpD3d8Surface *dl = &dst->levels[i];
        if (sl->locked != 0u || dl->locked != 0u ||
            sl->width != dl->width || sl->height != dl->height) {
            return D3DERR_INVALIDCALL;
        }
        d8_copy(dl->bits, sl->bits, dl->pitch * (DWORD)dl->height);
    }

    dst->dirty = 1u;
    if (dev->tex0 == dst) {
        return sync_bound_texture(dev);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetFrontBuffer(
    IDirect3DDevice8 *This, IDirect3DSurface8 *pDestSurface)
{
    (void)This; (void)pDestSurface;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderTarget(
    IDirect3DDevice8 *This, IDirect3DSurface8 *pRT, IDirect3DSurface8 *pZ)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (pRT != NULL && pRT != &dev->bb_surf.iface) return D3DERR_NOTAVAILABLE;
    if (pZ != NULL && (!dev->has_depth || pZ != &dev->ds_surf.iface)) {
        return D3DERR_NOTAVAILABLE;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderTarget(
    IDirect3DDevice8 *This, IDirect3DSurface8 **ppRT)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppRT == NULL) return D3DERR_INVALIDCALL;
    *ppRT = NULL;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    dev_AddRef(This);
    *ppRT = &dev->bb_surf.iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetDepthStencilSurface(
    IDirect3DDevice8 *This, IDirect3DSurface8 **ppZ)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppZ == NULL) return D3DERR_INVALIDCALL;
    *ppZ = NULL;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (!dev->has_depth) return D3DERR_NOTFOUND;
    dev_AddRef(This);
    *ppZ = &dev->ds_surf.iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_BeginScene(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL || dev->bb_surf.locked != 0u) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_begin_scene(dev->d7);
    if (SUCCEEDED(hr)) dev->in_scene = 1u;
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_EndScene(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_end_scene(dev->d7);
    if (SUCCEEDED(hr)) dev->in_scene = 0u;
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_Clear(
    IDirect3DDevice8 *This, DWORD Count, const D3DRECT *pRects,
    DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if ((Flags & D3DCLEAR_ZBUFFER) != 0u && !dev->has_depth) {
        return D3DERR_INVALIDCALL;
    }
    if ((Flags & D3DCLEAR_STENCIL) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    return gxp_d3d7_clear(dev->d7, Count, pRects, Flags, (DWORD)Color, Z, Stencil);
}

static HRESULT STDMETHODCALLTYPE dev_SetTransform(
    IDirect3DDevice8 *This, D3DTRANSFORMSTATETYPE State, const D3DMATRIX *pMatrix)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMatrix == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_transform(dev->d7, (DWORD)State, pMatrix);
}

static HRESULT STDMETHODCALLTYPE dev_GetTransform(
    IDirect3DDevice8 *This, D3DTRANSFORMSTATETYPE State, D3DMATRIX *pMatrix)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMatrix == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_transform(dev->d7, (DWORD)State, pMatrix);
}

static HRESULT STDMETHODCALLTYPE dev_MultiplyTransform(
    IDirect3DDevice8 *This, D3DTRANSFORMSTATETYPE State, const D3DMATRIX *pMatrix)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMatrix == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_mul_transform(dev->d7, (DWORD)State, pMatrix);
}

static HRESULT STDMETHODCALLTYPE dev_SetViewport(
    IDirect3DDevice8 *This, const D3DVIEWPORT8 *pViewport)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pViewport == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_viewport(dev->d7, pViewport);
}

static HRESULT STDMETHODCALLTYPE dev_GetViewport(
    IDirect3DDevice8 *This, D3DVIEWPORT8 *pViewport)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pViewport == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_viewport(dev->d7, pViewport);
}

static HRESULT STDMETHODCALLTYPE dev_SetMaterial(
    IDirect3DDevice8 *This, const D3DMATERIAL8 *pMaterial)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMaterial == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_material(dev->d7, pMaterial);
}

static HRESULT STDMETHODCALLTYPE dev_GetMaterial(
    IDirect3DDevice8 *This, D3DMATERIAL8 *pMaterial)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pMaterial == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_material(dev->d7, pMaterial);
}

static HRESULT STDMETHODCALLTYPE dev_SetLight(
    IDirect3DDevice8 *This, DWORD Index, const D3DLIGHT8 *pLight)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pLight == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_light(dev->d7, Index, pLight);
}

static HRESULT STDMETHODCALLTYPE dev_GetLight(
    IDirect3DDevice8 *This, DWORD Index, D3DLIGHT8 *pLight)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pLight == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_light(dev->d7, Index, pLight);
}

static HRESULT STDMETHODCALLTYPE dev_LightEnable(
    IDirect3DDevice8 *This, DWORD Index, WINBOOL Enable)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_light_enable(dev->d7, Index, Enable);
}

static HRESULT STDMETHODCALLTYPE dev_GetLightEnable(
    IDirect3DDevice8 *This, DWORD Index, WINBOOL *pEnable)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pEnable == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_light_enable(dev->d7, Index, pEnable);
}

static HRESULT STDMETHODCALLTYPE dev_SetClipPlane(
    IDirect3DDevice8 *This, DWORD Index, const float *pPlane)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pPlane == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_clip_plane(dev->d7, Index, pPlane);
}

static HRESULT STDMETHODCALLTYPE dev_GetClipPlane(
    IDirect3DDevice8 *This, DWORD Index, float *pPlane)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pPlane == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_clip_plane(dev->d7, Index, pPlane);
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderState(
    IDirect3DDevice8 *This, D3DRENDERSTATETYPE State, DWORD Value)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (State == D3DRS_ZENABLE && !dev->has_depth && Value == (DWORD)D3DZB_TRUE) {
        return gxp_d3d7_set_render_state(dev->d7, (DWORD)D3DRS_ZENABLE, (DWORD)D3DZB_FALSE);
    }
    return gxp_d3d7_set_render_state(dev->d7, (DWORD)State, Value);
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderState(
    IDirect3DDevice8 *This, D3DRENDERSTATETYPE State, DWORD *pValue)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pValue == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_render_state(dev->d7, (DWORD)State, pValue);
}

static void sync_dev_tex0_from_d7(GxpD3d8Device *dev) {
    GxpD3d8Texture *cur = (GxpD3d8Texture *)gxp_d3d7_get_texture_owner(dev->d7);
    GxpD3d8Texture *old = dev->tex0;
    if (cur == old) {
        return;
    }
    if (cur != NULL) {
        tex_AddRef(&cur->iface);
        cur->dirty = 0u;
    }
    dev->tex0 = cur;
    if (old != NULL) {
        tex_Release(&old->iface);
    }
}

static HRESULT STDMETHODCALLTYPE dev_BeginStateBlock(IDirect3DDevice8 *This) {
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_begin_sb(dev->d7);
    if (SUCCEEDED(hr)) {
        dev->recording_sb = 1u;
        dev->ps_sb_rec_has = 0u;
        dev->ps_sb_rec_handle = 0u;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_EndStateBlock(
    IDirect3DDevice8 *This, DWORD *pToken)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL || pToken == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_end_sb(dev->d7, pToken);
    if (SUCCEEDED(hr)) {
        dev->recording_sb = 0u;
        if (*pToken >= 1u && *pToken <= GXP_D3D8_MAX_STATEBLOCKS) {
            dev->ps_sb[*pToken - 1u].has_ps = dev->ps_sb_rec_has;
            dev->ps_sb[*pToken - 1u].ps_handle = dev->ps_sb_rec_handle;
        }
        dev->ps_sb_rec_has = 0u;
        dev->ps_sb_rec_handle = 0u;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_ApplyStateBlock(
    IDirect3DDevice8 *This, DWORD Token)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD has_ps = 0u;
    DWORD ps_handle = 0u;
    HRESULT hr;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (Token >= 1u && Token <= GXP_D3D8_MAX_STATEBLOCKS) {
        has_ps = dev->ps_sb[Token - 1u].has_ps;
        ps_handle = dev->ps_sb[Token - 1u].ps_handle;
        if (has_ps != 0u && ps_handle != 0u && ps_lookup(dev, ps_handle) == NULL) {
            return D3DERR_INVALIDCALL;
        }
    }
    hr = gxp_d3d7_apply_sb(dev->d7, Token);
    if (SUCCEEDED(hr)) {
        sync_dev_tex0_from_d7(dev);
        if (has_ps != 0u) {
            dev->current_ps = ps_handle;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_CaptureStateBlock(
    IDirect3DDevice8 *This, DWORD Token)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_capture_sb(dev->d7, Token);
    if (SUCCEEDED(hr) && Token >= 1u && Token <= GXP_D3D8_MAX_STATEBLOCKS &&
        dev->ps_sb[Token - 1u].has_ps != 0u) {
        dev->ps_sb[Token - 1u].ps_handle = dev->current_ps;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_DeleteStateBlock(
    IDirect3DDevice8 *This, DWORD Token)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_delete_sb(dev->d7, Token);
    if (SUCCEEDED(hr) && Token >= 1u && Token <= GXP_D3D8_MAX_STATEBLOCKS) {
        dev->ps_sb[Token - 1u].has_ps = 0u;
        dev->ps_sb[Token - 1u].ps_handle = 0u;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_CreateStateBlock(
    IDirect3DDevice8 *This, D3DSTATEBLOCKTYPE Type, DWORD *pToken)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (dev == NULL || pToken == NULL) return D3DERR_INVALIDCALL;
    hr = gxp_d3d7_create_sb(dev->d7, (DWORD)Type, pToken);
    if (SUCCEEDED(hr) && *pToken >= 1u && *pToken <= GXP_D3D8_MAX_STATEBLOCKS) {
        if (Type == D3DSBT_ALL || Type == D3DSBT_PIXELSTATE) {
            dev->ps_sb[*pToken - 1u].has_ps = 1u;
            dev->ps_sb[*pToken - 1u].ps_handle = dev->current_ps;
        } else {
            dev->ps_sb[*pToken - 1u].has_ps = 0u;
            dev->ps_sb[*pToken - 1u].ps_handle = 0u;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_SetClipStatus(
    IDirect3DDevice8 *This, const D3DCLIPSTATUS8 *pClipStatus)
{
    (void)This; (void)pClipStatus;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetClipStatus(
    IDirect3DDevice8 *This, D3DCLIPSTATUS8 *pClipStatus)
{
    (void)This; (void)pClipStatus;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetTexture(
    IDirect3DDevice8 *This, DWORD Stage, IDirect3DBaseTexture8 **ppTexture)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppTexture == NULL) return D3DERR_INVALIDCALL;
    *ppTexture = NULL;
    if (dev == NULL || Stage >= 8u) return D3DERR_INVALIDCALL;
    if (Stage != 0u) return D3D_OK;
    if (dev->tex0 != NULL) {
        tex_AddRef(&dev->tex0->iface);
        *ppTexture = (IDirect3DBaseTexture8 *)&dev->tex0->iface;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetTexture(
    IDirect3DDevice8 *This, DWORD Stage, IDirect3DBaseTexture8 *pTexture)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8Texture *tex = NULL;
    GxpD3d8Texture *old_tex;
    HRESULT hr;

    if (dev == NULL || Stage >= 8u) return D3DERR_INVALIDCALL;
    if (Stage != 0u) {
        return (pTexture == NULL) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }

    if (pTexture != NULL) {
        tex = tex_from_iface((IDirect3DTexture8 *)pTexture);
        if (tex == NULL || tex->dev != dev) return D3DERR_INVALIDCALL;
        if (tex->pool == D3DPOOL_SYSTEMMEM || tex->pool == D3DPOOL_SCRATCH) {
            return D3DERR_INVALIDCALL;
        }
    }

    hr = gxp_d3d7_set_texture(dev->d7, (tex != NULL) ? tex->d3d7_adapter : NULL);
    if (FAILED(hr)) return hr;

    if (dev->recording_sb != 0u) {
        return D3D_OK;
    }

    if (tex != NULL) {
        tex_AddRef(&tex->iface);
        tex->dirty = 0u;
    }
    old_tex = dev->tex0;
    dev->tex0 = tex;
    if (old_tex != NULL) {
        tex_Release(&old_tex->iface);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetTextureStageState(
    IDirect3DDevice8 *This, DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD *pValue)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pValue == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_get_tss(dev->d7, Stage, (DWORD)Type, pValue);
}

static HRESULT STDMETHODCALLTYPE dev_SetTextureStageState(
    IDirect3DDevice8 *This, DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    return gxp_d3d7_set_tss(dev->d7, Stage, (DWORD)Type, Value);
}

static HRESULT STDMETHODCALLTYPE dev_ValidateDevice(
    IDirect3DDevice8 *This, DWORD *pNumPasses)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD ps_mode = GXP_D3D8_PS_NONE;
    HRESULT hr;
    if (dev == NULL || pNumPasses == NULL) return D3DERR_INVALIDCALL;
    hr = ps_active_bridge_mode(dev, &ps_mode);
    if (FAILED(hr)) {
        *pNumPasses = 0u;
        return hr;
    }
    return gxp_d3d7_validate_device(dev->d7, ps_mode, pNumPasses);
}

static HRESULT STDMETHODCALLTYPE dev_GetInfo(
    IDirect3DDevice8 *This, DWORD DevInfoID, void *pDevInfoStruct, DWORD DevInfoStructSize)
{
    (void)This; (void)DevInfoID; (void)pDevInfoStruct; (void)DevInfoStructSize;
    return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE dev_SetPaletteEntries(
    IDirect3DDevice8 *This, UINT PaletteNumber, const PALETTEENTRY *pEntries)
{
    (void)This; (void)PaletteNumber; (void)pEntries;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetPaletteEntries(
    IDirect3DDevice8 *This, UINT PaletteNumber, PALETTEENTRY *pEntries)
{
    (void)This; (void)PaletteNumber; (void)pEntries;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetCurrentTexturePalette(
    IDirect3DDevice8 *This, UINT PaletteNumber)
{
    (void)This; (void)PaletteNumber;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetCurrentTexturePalette(
    IDirect3DDevice8 *This, UINT *PaletteNumber)
{
    (void)This; (void)PaletteNumber;
    return D3DERR_NOTAVAILABLE;
}

static int prim_elem_count(D3DPRIMITIVETYPE pt, UINT prim_count, DWORD *out_elems) {
    if (prim_count == 0u || prim_count > GXP_D3D8_MAX_PRIMS) return 0;
    if (pt == D3DPT_TRIANGLELIST) {
        if ((DWORD)prim_count > GXP_D3D8_MAX_INDICES / 3u) return 0;
        *out_elems = (DWORD)prim_count * 3u;
        return 1;
    }
    if (pt == D3DPT_TRIANGLESTRIP || pt == D3DPT_TRIANGLEFAN) {
        if ((DWORD)prim_count > GXP_D3D8_MAX_INDICES - 2u) return 0;
        *out_elems = (DWORD)prim_count + 2u;
        return 1;
    }
    return 0;
}

static HRESULT submit_vertices_packed(
    GxpD3d8Device *dev,
    D3DPRIMITIVETYPE pt,
    const BYTE *src_verts,
    UINT src_stride,
    DWORD vcount,
    const WORD *indices,
    DWORD icount)
{
    DWORD fvf_stride = 0u;
    DWORD ps_mode = GXP_D3D8_PS_NONE;
    HRESULT hr;

    if (dev->current_fvf == 0u || !gxp_d3d7_decode_fvf(dev->current_fvf, &fvf_stride)) {
        return D3DERR_INVALIDCALL;
    }
    if (src_verts == NULL || src_stride < fvf_stride || vcount == 0u ||
        vcount > GXP_D3D8_MAX_VERTICES) {
        return D3DERR_INVALIDCALL;
    }

    hr = ps_active_bridge_mode(dev, &ps_mode);
    if (FAILED(hr)) return hr;

    hr = sync_bound_texture(dev);
    if (FAILED(hr)) return hr;

    if (src_stride == fvf_stride) {
        if (indices != NULL) {
            return gxp_d3d7_draw_indexed_prim(dev->d7, (DWORD)pt, dev->current_fvf,
                                              ps_mode, src_verts, vcount, indices, icount);
        }
        return gxp_d3d7_draw_prim(dev->d7, (DWORD)pt, dev->current_fvf,
                                  ps_mode, src_verts, vcount);
    }

    {
        BYTE *packed = (BYTE *)GlobalAlloc(GMEM_FIXED, (SIZE_T)vcount * (SIZE_T)fvf_stride);
        DWORD i;
        if (packed == NULL) return E_OUTOFMEMORY;
        for (i = 0u; i < vcount; ++i) {
            d8_copy(packed + i * fvf_stride, src_verts + i * src_stride, fvf_stride);
        }
        if (indices != NULL) {
            hr = gxp_d3d7_draw_indexed_prim(dev->d7, (DWORD)pt, dev->current_fvf,
                                            ps_mode, packed, vcount, indices, icount);
        } else {
            hr = gxp_d3d7_draw_prim(dev->d7, (DWORD)pt, dev->current_fvf,
                                    ps_mode, packed, vcount);
        }
        GlobalFree(packed);
        return hr;
    }
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitive(
    IDirect3DDevice8 *This, D3DPRIMITIVETYPE PrimitiveType,
    UINT StartVertex, UINT PrimitiveCount)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD vcount = 0u;

    if (dev == NULL || dev->stream0_vb == NULL || dev->stream0_stride == 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (PrimitiveType == D3DPT_POINTLIST || PrimitiveType == D3DPT_LINELIST ||
        PrimitiveType == D3DPT_LINESTRIP) {
        return D3DERR_NOTAVAILABLE;
    }
    if (!prim_elem_count(PrimitiveType, PrimitiveCount, &vcount)) {
        return D3DERR_INVALIDCALL;
    }
    if (StartVertex > dev->stream0_vb->length / dev->stream0_stride ||
        vcount > (dev->stream0_vb->length / dev->stream0_stride) - StartVertex) {
        return D3DERR_INVALIDCALL;
    }

    return submit_vertices_packed(
        dev, PrimitiveType,
        dev->stream0_vb->data + StartVertex * dev->stream0_stride,
        dev->stream0_stride, vcount, NULL, 0u);
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitive(
    IDirect3DDevice8 *This, D3DPRIMITIVETYPE PrimitiveType,
    UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD icount = 0u;
    DWORD max_verts, max_idx;
    DWORD total_vcount;

    if (dev == NULL || dev->stream0_vb == NULL || dev->stream0_stride == 0u ||
        dev->indices_ib == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if (PrimitiveType == D3DPT_POINTLIST || PrimitiveType == D3DPT_LINELIST ||
        PrimitiveType == D3DPT_LINESTRIP) {
        return D3DERR_NOTAVAILABLE;
    }
    if (!prim_elem_count(PrimitiveType, primCount, &icount) || NumVertices == 0u) {
        return D3DERR_INVALIDCALL;
    }
    max_verts = dev->stream0_vb->length / dev->stream0_stride;
    if (dev->base_vertex_index > max_verts) return D3DERR_INVALIDCALL;
    max_verts -= dev->base_vertex_index;
    if (minIndex > max_verts || NumVertices > max_verts - minIndex) {
        return D3DERR_INVALIDCALL;
    }
    total_vcount = (DWORD)minIndex + (DWORD)NumVertices;

    max_idx = dev->indices_ib->length / 2u;
    if (startIndex > max_idx || icount > max_idx - startIndex) {
        return D3DERR_INVALIDCALL;
    }

    return submit_vertices_packed(
        dev, PrimitiveType,
        dev->stream0_vb->data + dev->base_vertex_index * dev->stream0_stride,
        dev->stream0_stride, total_vcount,
        ((const WORD *)dev->indices_ib->data) + startIndex, icount);
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitiveUP(
    IDirect3DDevice8 *This, D3DPRIMITIVETYPE PrimitiveType,
    UINT PrimitiveCount, const void *pVertexStreamZeroData,
    UINT VertexStreamZeroStride)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD vcount = 0u;
    HRESULT hr;

    if (dev == NULL || pVertexStreamZeroData == NULL) return D3DERR_INVALIDCALL;
    if (PrimitiveType == D3DPT_POINTLIST || PrimitiveType == D3DPT_LINELIST ||
        PrimitiveType == D3DPT_LINESTRIP) {
        return D3DERR_NOTAVAILABLE;
    }
    if (!prim_elem_count(PrimitiveType, PrimitiveCount, &vcount)) {
        return D3DERR_INVALIDCALL;
    }

    hr = submit_vertices_packed(dev, PrimitiveType,
                                (const BYTE *)pVertexStreamZeroData,
                                VertexStreamZeroStride, vcount, NULL, 0u);
    if (SUCCEEDED(hr) && dev->stream0_vb != NULL) {
        GxpD3d8VertexBuffer *old = dev->stream0_vb;
        dev->stream0_vb = NULL;
        dev->stream0_stride = 0u;
        vb_Release(&old->iface);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitiveUP(
    IDirect3DDevice8 *This, D3DPRIMITIVETYPE PrimitiveType,
    UINT MinVertexIndex, UINT NumVertexIndices, UINT PrimitiveCount,
    const void *pIndexData, D3DFORMAT IndexDataFormat,
    const void *pVertexStreamZeroData, UINT VertexStreamZeroStride)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    DWORD icount = 0u;
    DWORD total_vcount;
    HRESULT hr;

    if (dev == NULL || pIndexData == NULL || pVertexStreamZeroData == NULL ||
        NumVertexIndices == 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (IndexDataFormat != D3DFMT_INDEX16) {
        return D3DERR_NOTAVAILABLE;
    }
    if (PrimitiveType == D3DPT_POINTLIST || PrimitiveType == D3DPT_LINELIST ||
        PrimitiveType == D3DPT_LINESTRIP) {
        return D3DERR_NOTAVAILABLE;
    }
    if (!prim_elem_count(PrimitiveType, PrimitiveCount, &icount)) {
        return D3DERR_INVALIDCALL;
    }
    if ((DWORD)MinVertexIndex > GXP_D3D8_MAX_VERTICES ||
        (DWORD)NumVertexIndices > GXP_D3D8_MAX_VERTICES - (DWORD)MinVertexIndex) {
        return D3DERR_INVALIDCALL;
    }
    total_vcount = (DWORD)MinVertexIndex + (DWORD)NumVertexIndices;

    hr = submit_vertices_packed(dev, PrimitiveType,
                                (const BYTE *)pVertexStreamZeroData,
                                VertexStreamZeroStride, total_vcount,
                                (const WORD *)pIndexData, icount);
    if (SUCCEEDED(hr)) {
        if (dev->stream0_vb != NULL) {
            GxpD3d8VertexBuffer *old_vb = dev->stream0_vb;
            dev->stream0_vb = NULL;
            dev->stream0_stride = 0u;
            vb_Release(&old_vb->iface);
        }
        if (dev->indices_ib != NULL) {
            GxpD3d8IndexBuffer *old_ib = dev->indices_ib;
            dev->indices_ib = NULL;
            dev->base_vertex_index = 0u;
            ib_Release(&old_ib->iface);
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_ProcessVertices(
    IDirect3DDevice8 *This, UINT s, UINT d, UINT c,
    IDirect3DVertexBuffer8 *vb, DWORD flags)
{
    (void)This; (void)s; (void)d; (void)c; (void)vb; (void)flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateVertexShader(
    IDirect3DDevice8 *This, const DWORD *decl, const DWORD *func,
    DWORD *pHandle, DWORD Usage)
{
    (void)This; (void)decl; (void)func; (void)Usage;
    if (pHandle != NULL) *pHandle = 0u;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetVertexShader(
    IDirect3DDevice8 *This, DWORD Handle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (Handle == 0u) {
        dev->current_fvf = 0u;
        return D3D_OK;
    }
    if ((Handle & 1u) != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if (!gxp_d3d7_decode_fvf(Handle, NULL)) {
        return D3DERR_INVALIDCALL;
    }
    dev->current_fvf = Handle;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetVertexShader(
    IDirect3DDevice8 *This, DWORD *pHandle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pHandle == NULL) return D3DERR_INVALIDCALL;
    *pHandle = dev->current_fvf;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_DeleteVertexShader(
    IDirect3DDevice8 *This, DWORD Handle)
{
    (void)This; (void)Handle;
    return D3DERR_INVALIDCALL;
}

static HRESULT STDMETHODCALLTYPE dev_SetVertexShaderConstant(
    IDirect3DDevice8 *This, DWORD reg, const void *data, DWORD count)
{
    (void)This; (void)reg; (void)data; (void)count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderConstant(
    IDirect3DDevice8 *This, DWORD reg, void *data, DWORD count)
{
    (void)This; (void)reg; (void)data; (void)count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderDeclaration(
    IDirect3DDevice8 *This, DWORD h, void *data, DWORD *sz)
{
    (void)This; (void)h; (void)data; (void)sz;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderFunction(
    IDirect3DDevice8 *This, DWORD h, void *data, DWORD *sz)
{
    (void)This; (void)h; (void)data; (void)sz;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetStreamSource(
    IDirect3DDevice8 *This, UINT StreamNumber,
    IDirect3DVertexBuffer8 *pStreamData, UINT Stride)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8VertexBuffer *vb = NULL;
    GxpD3d8VertexBuffer *old_vb;

    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (StreamNumber != 0u) {
        return (pStreamData == NULL) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    if (pStreamData != NULL) {
        vb = vb_from_iface(pStreamData);
        if (vb == NULL || vb->dev != dev || Stride == 0u || Stride > 256u) {
            return D3DERR_INVALIDCALL;
        }
        vb_AddRef(&vb->iface);
    }
    old_vb = dev->stream0_vb;
    dev->stream0_vb = vb;
    dev->stream0_stride = (vb != NULL) ? Stride : 0u;
    if (old_vb != NULL) vb_Release(&old_vb->iface);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetStreamSource(
    IDirect3DDevice8 *This, UINT StreamNumber,
    IDirect3DVertexBuffer8 **ppStreamData, UINT *pStride)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppStreamData != NULL) *ppStreamData = NULL;
    if (pStride != NULL) *pStride = 0u;
    if (dev == NULL || ppStreamData == NULL || pStride == NULL) return D3DERR_INVALIDCALL;
    if (StreamNumber != 0u) return D3D_OK;
    if (dev->stream0_vb != NULL) {
        vb_AddRef(&dev->stream0_vb->iface);
        *ppStreamData = &dev->stream0_vb->iface;
        *pStride = dev->stream0_stride;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetIndices(
    IDirect3DDevice8 *This, IDirect3DIndexBuffer8 *pIndexData, UINT BaseVertexIndex)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8IndexBuffer *ib = NULL;
    GxpD3d8IndexBuffer *old_ib;

    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (pIndexData != NULL) {
        ib = ib_from_iface(pIndexData);
        if (ib == NULL || ib->dev != dev) return D3DERR_INVALIDCALL;
        ib_AddRef(&ib->iface);
    }
    old_ib = dev->indices_ib;
    dev->indices_ib = ib;
    dev->base_vertex_index = (ib != NULL) ? BaseVertexIndex : 0u;
    if (old_ib != NULL) ib_Release(&old_ib->iface);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetIndices(
    IDirect3DDevice8 *This, IDirect3DIndexBuffer8 **ppIndexData, UINT *pBaseVertexIndex)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (ppIndexData != NULL) *ppIndexData = NULL;
    if (pBaseVertexIndex != NULL) *pBaseVertexIndex = 0u;
    if (dev == NULL || ppIndexData == NULL || pBaseVertexIndex == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if (dev->indices_ib != NULL) {
        ib_AddRef(&dev->indices_ib->iface);
        *ppIndexData = &dev->indices_ib->iface;
        *pBaseVertexIndex = dev->base_vertex_index;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreatePixelShader(
    IDirect3DDevice8 *This, const DWORD *func, DWORD *pHandle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    unsigned words = 0u;
    GxpPs1Mode mode;
    DWORD i, slot_idx = GXP_D3D8_MAX_PIXEL_SHADERS;
    DWORD gen, handle;
    DWORD *copy;

    if (pHandle != NULL) *pHandle = 0u;
    if (dev == NULL || func == NULL || pHandle == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if (!d8_hw_ready()) {
        return D3DERR_NOTAVAILABLE;
    }

    mode = gxp_ps1_decode(func, &words);
    if (mode != GXP_PS1_DIFFUSE && mode != GXP_PS1_TEXTURE && mode != GXP_PS1_MODULATE) {
        return ((func[0] & 0xFFFF0000u) == 0xFFFF0000u)
            ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    }
    if (words == 0u || words > GXP_PS1_MAX_WORDS) {
        return D3DERR_INVALIDCALL;
    }

    for (i = 0u; i < GXP_D3D8_MAX_PIXEL_SHADERS; ++i) {
        if (dev->ps_slots[i].used == 0u) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx >= GXP_D3D8_MAX_PIXEL_SHADERS) {
        return D3DERR_OUTOFVIDEOMEMORY;
    }

    copy = (DWORD *)GlobalAlloc(GMEM_FIXED, (SIZE_T)words * sizeof(DWORD));
    if (copy == NULL) {
        return E_OUTOFMEMORY;
    }
    d8_copy(copy, func, (DWORD)words * (DWORD)sizeof(DWORD));

    gen = (dev->next_ps_gen + 1u) & 0x00FFFFFFu;
    if (gen == 0u) {
        gen = 1u;
    }
    dev->next_ps_gen = gen;
    handle = (gen << 8) | (slot_idx + 1u);

    dev->ps_slots[slot_idx].used = 1u;
    dev->ps_slots[slot_idx].handle = handle;
    dev->ps_slots[slot_idx].mode = mode;
    dev->ps_slots[slot_idx].word_count = (DWORD)words;
    dev->ps_slots[slot_idx].bytecode = copy;

    *pHandle = handle;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetPixelShader(
    IDirect3DDevice8 *This, DWORD Handle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL) return D3DERR_INVALIDCALL;
    if (Handle != 0u && ps_lookup(dev, Handle) == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if (dev->recording_sb != 0u) {
        dev->ps_sb_rec_has = 1u;
        dev->ps_sb_rec_handle = Handle;
        return D3D_OK;
    }
    dev->current_ps = Handle;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetPixelShader(
    IDirect3DDevice8 *This, DWORD *pHandle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    if (dev == NULL || pHandle == NULL) return D3DERR_INVALIDCALL;
    *pHandle = dev->current_ps;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_DeletePixelShader(
    IDirect3DDevice8 *This, DWORD Handle)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8PixelShader *ps = ps_lookup(dev, Handle);
    if (dev == NULL || ps == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if (dev->current_ps == Handle) {
        dev->current_ps = 0u;
    }
    if (ps->bytecode != NULL) {
        GlobalFree(ps->bytecode);
    }
    d8_zero(ps, (DWORD)sizeof(*ps));
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetPixelShaderConstant(
    IDirect3DDevice8 *This, DWORD reg, const void *data, DWORD count)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    (void)reg; (void)count;
    if (dev == NULL || data == NULL) return D3DERR_INVALIDCALL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetPixelShaderConstant(
    IDirect3DDevice8 *This, DWORD reg, void *data, DWORD count)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    (void)reg; (void)count;
    if (dev == NULL || data == NULL) return D3DERR_INVALIDCALL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetPixelShaderFunction(
    IDirect3DDevice8 *This, DWORD h, void *data, DWORD *sz)
{
    GxpD3d8Device *dev = dev_from_iface(This);
    GxpD3d8PixelShader *ps = ps_lookup(dev, h);
    DWORD need;
    if (dev == NULL || sz == NULL || ps == NULL) {
        return D3DERR_INVALIDCALL;
    }
    need = ps->word_count * (DWORD)sizeof(DWORD);
    if (data == NULL) {
        *sz = need;
        return D3D_OK;
    }
    if (*sz < need) {
        *sz = need;
        return D3DERR_MOREDATA;
    }
    d8_copy(data, ps->bytecode, need);
    *sz = need;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_DrawRectPatch(
    IDirect3DDevice8 *This, UINT h, const float *segs, const D3DRECTPATCH_INFO *info)
{
    (void)This; (void)h; (void)segs; (void)info;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_DrawTriPatch(
    IDirect3DDevice8 *This, UINT h, const float *segs, const D3DTRIPATCH_INFO *info)
{
    (void)This; (void)h; (void)segs; (void)info;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_DeletePatch(IDirect3DDevice8 *This, UINT h) {
    (void)This; (void)h;
    return D3DERR_NOTAVAILABLE;
}

static const IDirect3DDevice8Vtbl g_dev8_vtbl = {
    dev_QueryInterface,
    dev_AddRef,
    dev_Release,
    dev_TestCooperativeLevel,
    dev_GetAvailableTextureMem,
    dev_ResourceManagerDiscardBytes,
    dev_GetDirect3D,
    dev_GetDeviceCaps,
    dev_GetDisplayMode,
    dev_GetCreationParameters,
    dev_SetCursorProperties,
    dev_SetCursorPosition,
    dev_ShowCursor,
    dev_CreateAdditionalSwapChain,
    dev_Reset,
    dev_Present,
    dev_GetBackBuffer,
    dev_GetRasterStatus,
    dev_SetGammaRamp,
    dev_GetGammaRamp,
    dev_CreateTexture,
    dev_CreateVolumeTexture,
    dev_CreateCubeTexture,
    dev_CreateVertexBuffer,
    dev_CreateIndexBuffer,
    dev_CreateRenderTarget,
    dev_CreateDepthStencilSurface,
    dev_CreateImageSurface,
    dev_CopyRects,
    dev_UpdateTexture,
    dev_GetFrontBuffer,
    dev_SetRenderTarget,
    dev_GetRenderTarget,
    dev_GetDepthStencilSurface,
    dev_BeginScene,
    dev_EndScene,
    dev_Clear,
    dev_SetTransform,
    dev_GetTransform,
    dev_MultiplyTransform,
    dev_SetViewport,
    dev_GetViewport,
    dev_SetMaterial,
    dev_GetMaterial,
    dev_SetLight,
    dev_GetLight,
    dev_LightEnable,
    dev_GetLightEnable,
    dev_SetClipPlane,
    dev_GetClipPlane,
    dev_SetRenderState,
    dev_GetRenderState,
    dev_BeginStateBlock,
    dev_EndStateBlock,
    dev_ApplyStateBlock,
    dev_CaptureStateBlock,
    dev_DeleteStateBlock,
    dev_CreateStateBlock,
    dev_SetClipStatus,
    dev_GetClipStatus,
    dev_GetTexture,
    dev_SetTexture,
    dev_GetTextureStageState,
    dev_SetTextureStageState,
    dev_ValidateDevice,
    dev_GetInfo,
    dev_SetPaletteEntries,
    dev_GetPaletteEntries,
    dev_SetCurrentTexturePalette,
    dev_GetCurrentTexturePalette,
    dev_DrawPrimitive,
    dev_DrawIndexedPrimitive,
    dev_DrawPrimitiveUP,
    dev_DrawIndexedPrimitiveUP,
    dev_ProcessVertices,
    dev_CreateVertexShader,
    dev_SetVertexShader,
    dev_GetVertexShader,
    dev_DeleteVertexShader,
    dev_SetVertexShaderConstant,
    dev_GetVertexShaderConstant,
    dev_GetVertexShaderDeclaration,
    dev_GetVertexShaderFunction,
    dev_SetStreamSource,
    dev_GetStreamSource,
    dev_SetIndices,
    dev_GetIndices,
    dev_CreatePixelShader,
    dev_SetPixelShader,
    dev_GetPixelShader,
    dev_DeletePixelShader,
    dev_SetPixelShaderConstant,
    dev_GetPixelShaderConstant,
    dev_GetPixelShaderFunction,
    dev_DrawRectPatch,
    dev_DrawTriPatch,
    dev_DeletePatch
};

/* =========================================================================
 * IDirect3D8 implementation
 * ========================================================================= */

static const struct { UINT w; UINT h; } g_d3d8_modes[] = {
    { 320u, 240u },
    { 512u, 384u },
    { 640u, 480u }
};

static ULONG STDMETHODCALLTYPE d3d8_AddRef(IDirect3D8 *This) {
    GxpD3d8Root *r = (GxpD3d8Root *)This;
    if (r == NULL) return 0u;
    return d8_atomic_add(&r->refcount, 1);
}

static ULONG STDMETHODCALLTYPE d3d8_Release(IDirect3D8 *This) {
    GxpD3d8Root *r = (GxpD3d8Root *)This;
    ULONG rc;
    if (r == NULL) return 0u;
    rc = d8_atomic_add(&r->refcount, -1);
    if (rc == 0u) {
        GlobalFree(r);
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE d3d8_QueryInterface(
    IDirect3D8 *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    *ppv = NULL;
    if (This == NULL || riid == NULL) return E_INVALIDARG;
    if (d8_guid_eq(riid, &g_iid_iunknown) || d8_guid_eq(riid, &g_iid_idirect3d8)) {
        d3d8_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE d3d8_RegisterSoftwareDevice(
    IDirect3D8 *This, void *pInitializeFunction)
{
    (void)This; (void)pInitializeFunction;
    return D3DERR_NOTAVAILABLE;
}

static UINT STDMETHODCALLTYPE d3d8_GetAdapterCount(IDirect3D8 *This) {
    (void)This;
    return 1u;
}

static HRESULT STDMETHODCALLTYPE d3d8_GetAdapterIdentifier(
    IDirect3D8 *This, UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8 *pId)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT || pId == NULL) {
        return D3DERR_INVALIDCALL;
    }
    if ((Flags & ~(DWORD)D3DENUM_NO_WHQL_LEVEL) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    d8_zero(pId, (DWORD)sizeof(*pId));
    d8_copy_cstr(pId->Driver, MAX_DEVICE_IDENTIFIER_STRING, "GXPGPU.DLL");
    d8_copy_cstr(pId->Description, MAX_DEVICE_IDENTIFIER_STRING, g9_renderer());
    pId->DriverVersion.HighPart = 0x00050000;
    pId->DriverVersion.LowPart = 0x00080001u;
    if (d8_hw_ready()) {
        pId->VendorId = 0x106Bu;
        pId->DeviceId = 0x6031u;
        pId->Revision = 1u;
    }
    d8_copy(&pId->DeviceIdentifier, &g_gxp_d3d8_adapter_guid, (DWORD)sizeof(GUID));
    pId->WHQLLevel = 0u;
    return D3D_OK;
}

static UINT STDMETHODCALLTYPE d3d8_GetAdapterModeCount(IDirect3D8 *This, UINT Adapter) {
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT) return 0u;
    return (UINT)(sizeof(g_d3d8_modes) / sizeof(g_d3d8_modes[0]));
}

static HRESULT STDMETHODCALLTYPE d3d8_EnumAdapterModes(
    IDirect3D8 *This, UINT Adapter, UINT Mode, D3DDISPLAYMODE *pMode)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT || pMode == NULL ||
        Mode >= (UINT)(sizeof(g_d3d8_modes) / sizeof(g_d3d8_modes[0]))) {
        return D3DERR_INVALIDCALL;
    }
    pMode->Width = g_d3d8_modes[Mode].w;
    pMode->Height = g_d3d8_modes[Mode].h;
    pMode->RefreshRate = d8_live_refresh_hz();
    pMode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d8_GetAdapterDisplayMode(
    IDirect3D8 *This, UINT Adapter, D3DDISPLAYMODE *pMode)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT || pMode == NULL) {
        return D3DERR_INVALIDCALL;
    }
    query_desktop_mode(pMode);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d8_CheckDeviceType(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE CheckType,
    D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, WINBOOL Windowed)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT) return D3DERR_INVALIDCALL;
    if (CheckType != D3DDEVTYPE_HAL || !d8_hw_ready()) return D3DERR_NOTAVAILABLE;
    if (DisplayFormat != D3DFMT_X8R8G8B8) return D3DERR_NOTAVAILABLE;
    if (Windowed != FALSE && BackBufferFormat == D3DFMT_UNKNOWN) return D3D_OK;
    return d8_is_rt_fmt(BackBufferFormat) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d8_CheckDeviceFormat(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE DeviceType,
    D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType,
    D3DFORMAT CheckFormat)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT) return D3DERR_INVALIDCALL;
    if (DeviceType != D3DDEVTYPE_HAL || !d8_hw_ready()) return D3DERR_NOTAVAILABLE;
    if (AdapterFormat != D3DFMT_X8R8G8B8) return D3DERR_NOTAVAILABLE;

    if ((Usage & D3DUSAGE_DEPTHSTENCIL) != 0u) {
        if (Usage != D3DUSAGE_DEPTHSTENCIL || RType != D3DRTYPE_SURFACE) {
            return D3DERR_NOTAVAILABLE;
        }
        return (CheckFormat == D3DFMT_D16) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    if ((Usage & D3DUSAGE_RENDERTARGET) != 0u) {
        if (Usage != D3DUSAGE_RENDERTARGET || RType != D3DRTYPE_SURFACE) {
            return D3DERR_NOTAVAILABLE;
        }
        return d8_is_rt_fmt(CheckFormat) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    if (Usage != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if (RType == D3DRTYPE_TEXTURE || RType == D3DRTYPE_SURFACE) {
        return (d8_fmt_to_bridge(CheckFormat) != GXP_D3D8_FMT_NONE)
            ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d8_CheckDeviceMultiSampleType(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE DeviceType,
    D3DFORMAT SurfaceFormat, WINBOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType)
{
    (void)This; (void)Windowed;
    if (Adapter != D3DADAPTER_DEFAULT) return D3DERR_INVALIDCALL;
    if (DeviceType != D3DDEVTYPE_HAL || !d8_hw_ready()) return D3DERR_NOTAVAILABLE;
    if (MultiSampleType != D3DMULTISAMPLE_NONE) return D3DERR_NOTAVAILABLE;
    if (d8_is_rt_fmt(SurfaceFormat) || SurfaceFormat == D3DFMT_D16) return D3D_OK;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d8_CheckDepthStencilMatch(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE DeviceType,
    D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat,
    D3DFORMAT DepthStencilFormat)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT) return D3DERR_INVALIDCALL;
    if (DeviceType != D3DDEVTYPE_HAL || !d8_hw_ready()) return D3DERR_NOTAVAILABLE;
    if (AdapterFormat != D3DFMT_X8R8G8B8 || !d8_is_rt_fmt(RenderTargetFormat)) {
        return D3DERR_NOTAVAILABLE;
    }
    return (DepthStencilFormat == D3DFMT_D16) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d8_GetDeviceCaps(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8 *pCaps)
{
    (void)This;
    if (Adapter != D3DADAPTER_DEFAULT || pCaps == NULL) return D3DERR_INVALIDCALL;
    if (DeviceType != D3DDEVTYPE_HAL || !d8_hw_ready()) return D3DERR_NOTAVAILABLE;
    fill_caps8(pCaps);
    return D3D_OK;
}

static HMONITOR STDMETHODCALLTYPE d3d8_GetAdapterMonitor(
    IDirect3D8 *This, UINT Adapter)
{
    (void)This; (void)Adapter;
    return NULL;
}

static HRESULT STDMETHODCALLTYPE d3d8_CreateDevice(
    IDirect3D8 *This, UINT Adapter, D3DDEVTYPE DeviceType,
    HWND hFocusWindow, DWORD BehaviorFlags,
    D3DPRESENT_PARAMETERS *pPP, IDirect3DDevice8 **ppDevice)
{
    GxpD3d8Root *root = (GxpD3d8Root *)This;
    const DWORD allowed_beh = (DWORD)(
        D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED |
        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MIXED_VERTEXPROCESSING);
    UINT w = 0u, h = 0u;
    D3DFORMAT bb_fmt = D3DFMT_UNKNOWN;
    D3DFORMAT ds_fmt = D3DFMT_UNKNOWN;
    HWND hwnd = NULL;
    BOOL lockable = FALSE, has_depth = FALSE;
    void *d7 = NULL;
    HRESULT hr;

    if (ppDevice == NULL) return D3DERR_INVALIDCALL;
    *ppDevice = NULL;
    if (root == NULL || pPP == NULL || Adapter != D3DADAPTER_DEFAULT) {
        return D3DERR_INVALIDCALL;
    }
    if (DeviceType != D3DDEVTYPE_HAL || !d8_hw_ready()) {
        return D3DERR_NOTAVAILABLE;
    }
    if ((BehaviorFlags & (DWORD)(D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE)) != 0u) {
        return D3DERR_NOTAVAILABLE;
    }
    if ((BehaviorFlags & ~allowed_beh) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if ((BehaviorFlags & (DWORD)(D3DCREATE_SOFTWARE_VERTEXPROCESSING |
                                 D3DCREATE_MIXED_VERTEXPROCESSING)) == 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (!validate_and_resolve_pp(hFocusWindow, pPP, &w, &h, &bb_fmt, &hwnd,
                                 &lockable, &has_depth, &ds_fmt)) {
        return D3DERR_INVALIDCALL;
    }
    if (g_dev.active != 0u) {
        return D3DERR_OUTOFVIDEOMEMORY;
    }

    hr = gxp_d3d7_create((DWORD)w, (DWORD)h, has_depth ? 1 : 0, &d7);
    if (FAILED(hr) || d7 == NULL) {
        return hr;
    }

    d8_zero(&g_dev, (DWORD)sizeof(g_dev));
    g_dev.iface.lpVtbl = (IDirect3DDevice8Vtbl *)&g_dev8_vtbl;
    g_dev.ext_ref = 1;
    g_dev.active = 1u;
    g_dev.root = root;
    g_dev.d7 = d7;
    g_dev.focus_hwnd = (hFocusWindow != NULL) ? hFocusWindow : hwnd;
    g_dev.hwnd = hwnd;
    g_dev.behavior_flags = BehaviorFlags;
    g_dev.windowed = pPP->Windowed;
    g_dev.width = w;
    g_dev.height = h;
    g_dev.bb_format = bb_fmt;
    g_dev.lockable_bb = lockable;
    g_dev.has_depth = has_depth;
    g_dev.ds_format = ds_fmt;
    g_dev.swap_effect = pPP->SwapEffect;
    init_device_surfaces(&g_dev);

    d3d8_AddRef(This);

    pPP->BackBufferWidth = w;
    pPP->BackBufferHeight = h;
    pPP->BackBufferFormat = bb_fmt;
    pPP->BackBufferCount = 1u;

    *ppDevice = &g_dev.iface;
    return D3D_OK;
}

static const IDirect3D8Vtbl g_d3d8_vtbl = {
    d3d8_QueryInterface,
    d3d8_AddRef,
    d3d8_Release,
    d3d8_RegisterSoftwareDevice,
    d3d8_GetAdapterCount,
    d3d8_GetAdapterIdentifier,
    d3d8_GetAdapterModeCount,
    d3d8_EnumAdapterModes,
    d3d8_GetAdapterDisplayMode,
    d3d8_CheckDeviceType,
    d3d8_CheckDeviceFormat,
    d3d8_CheckDeviceMultiSampleType,
    d3d8_CheckDepthStencilMatch,
    d3d8_GetDeviceCaps,
    d3d8_GetAdapterMonitor,
    d3d8_CreateDevice
};

/* =========================================================================
 * Exported entrypoint and DLL main
 * ========================================================================= */

IDirect3D8 *WINAPI Direct3DCreate8(UINT SDKVersion) {
    GxpD3d8Root *root;
    if (SDKVersion != GXP_D3D8_SDK_81 && SDKVersion != GXP_D3D8_SDK_80) {
        return NULL;
    }
    root = (GxpD3d8Root *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                     (SIZE_T)sizeof(GxpD3d8Root));
    if (root == NULL) {
        return NULL;
    }
    root->iface.lpVtbl = (IDirect3D8Vtbl *)&g_d3d8_vtbl;
    root->refcount = 1;
    root->sdk_version = SDKVersion;
    return &root->iface;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_d3d8_data_anchor ^= 1u;
        DisableThreadLibraryCalls(hinst);
        (void)gxp_d3d7_dllmain(hinst, reason, reserved);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (reserved == NULL) {
            ps_free_all(&g_dev);
            if (g_dev.bb_stage != NULL) {
                GlobalFree(g_dev.bb_stage);
                g_dev.bb_stage = NULL;
            }
            g_dev.active = 0u;
            g_dev.in_scene = 0u;
            g_dev.ext_ref = 0;
            g_dev.d7 = NULL;
            g_dev.tex0 = NULL;
            g_dev.stream0_vb = NULL;
            g_dev.indices_ib = NULL;
            (void)gxp_d3d7_dllmain(hinst, reason, reserved);
        }
    }
    return TRUE;
}
