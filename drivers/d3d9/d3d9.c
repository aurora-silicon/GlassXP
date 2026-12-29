/*
 * D3D9.DLL - GlassXP application-local Direct3D 9 fixed-function converter
 * backed by GXPGPU.DLL (G9R1 AGX ABI) on Windows 2000 SP4 / XP SP3 x86.
 *
 * Reuses the local ../graphics/core/ fixed-function math, FVF decoding,
 * homogeneous 6-plane frustum + 6 user clip-plane clipping, viewport
 * projection, 2D clipping, sampling, and lighting math headers.
 *
 * Strictly fail-closed when live G9R1 hardware (T6031) is unavailable:
 * no software rasterizer fallback, no faked hardware/pixels, and no silent
 * success on unsupported states, formats, shaders, or device types.
 */

#ifndef G9D3D9_HOST_E2E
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
#ifndef CONST_VTABLE
#define CONST_VTABLE
#endif
#ifndef D3D_DISABLE_9EX
#define D3D_DISABLE_9EX
#endif
#include <windows.h>
#include <d3d9.h>
#else
#include "d3d9_host_shim.h"
#endif

/* Adapt local ../graphics/core/d3d/g9xd3d_pipe.h for D3D9 compilation. */
typedef struct G9D3D7ViewportCompat {
    DWORD dwX;
    DWORD dwY;
    DWORD dwWidth;
    DWORD dwHeight;
    float dvMinZ;
    float dvMaxZ;
} D3DVIEWPORT7;

#ifndef D3DFVF_RESERVED1
#define D3DFVF_RESERVED1 0x0020u
#endif

#include "g9xd3d_pipe.h"
#include "g9xgpu.h"
#include "sampling.h"
#include "lighting_math.h"
#include "../graphics/gxp_ps1.h"

/* Freestanding memcpy/memset for compiler-emitted struct operations. */
#ifndef G9D3D9_HOST_E2E
__attribute__((used))
void *memset(void *dst, int c, size_t n) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    size_t i;
    for (i = 0u; i < n; ++i)
        p[i] = (unsigned char)c;
    return dst;
}

__attribute__((used))
void *memcpy(void *dst, const void *src, size_t n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;
    for (i = 0u; i < n; ++i)
        d[i] = s[i];
    return dst;
}
#endif

#define G9D3D9_MAX_TEX_DIM     256u
#define G9D3D9_MAX_MIP_LEVELS  9u
#define G9D3D9_MIP_BANK_TEXELS 87381u
#define G9D3D9_MAX_VERTICES    65535u
#define G9D3D9_MAX_PRIMS       65535u
#define G9D3D9_MAX_INDICES     196605u
#define G9D3D9_MAX_STRIDE      4096u
#define G9D3D9_UV_LIMIT        32.0f
#define G9D3D9_LIGHTS          8u
#define G9D3D9_LIGHT_SLOTS     32u
#define G9D3D9_MAX_STAGES      8u
#define G9D3D9_MAX_SAMPLERS    16u
#define G9D3D9_AVAIL_TEX_MEM   (16u * 1024u * 1024u)

/* Compile-time ABI layout checks against <d3d9.h> and <g9xgpu.h>. */
typedef char g9d3d9_chk_mat[(sizeof(D3DMATRIX) == 64u) ? 1 : -1];
typedef char g9d3d9_chk_vp[(sizeof(D3DVIEWPORT9) == 24u) ? 1 : -1];
typedef char g9d3d9_chk_g9v[(sizeof(G9Vertex) == 16u) ? 1 : -1];
typedef char g9d3d9_chk_g9ve[(sizeof(G9VertexEx) == 24u) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_d3d9[(sizeof(IDirect3D9Vtbl) == 17u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_sc[(sizeof(IDirect3DSwapChain9Vtbl) == 10u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_surf[(sizeof(IDirect3DSurface9Vtbl) == 17u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_vb[(sizeof(IDirect3DVertexBuffer9Vtbl) == 14u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_ib[(sizeof(IDirect3DIndexBuffer9Vtbl) == 14u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_tex[(sizeof(IDirect3DTexture9Vtbl) == 22u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_ps[(sizeof(IDirect3DPixelShader9Vtbl) == 5u * sizeof(void *)) ? 1 : -1];
typedef char g9d3d9_chk_vtbl_dev[(sizeof(IDirect3DDevice9Vtbl) == 119u * sizeof(void *)) ? 1 : -1];

#ifndef G9D3D9_HOST_E2E
/* Non-zero initialized writable global guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_d3d9_data_anchor = 0x39443347u;
#endif

enum {
    G9D3D9_CSRC_WHITE     = 0u,
    G9D3D9_CSRC_DIFFUSE   = 1u,
    G9D3D9_CSRC_TFACTOR   = 2u,
    G9D3D9_CSRC_DIFF_X_TF = 3u,
    G9D3D9_CSRC_TF_X_TF   = 4u,
    G9D3D9_CSRC_BLACK     = 5u
};

enum {
    G9D3D9_ASRC_OPAQUE    = 0u,
    G9D3D9_ASRC_ZERO      = 1u,
    G9D3D9_ASRC_DIFFUSE   = 2u,
    G9D3D9_ASRC_TFACTOR   = 3u,
    G9D3D9_ASRC_DIFF_X_TF = 4u,
    G9D3D9_ASRC_TF_X_TF   = 5u
};

enum {
    SURF_BACKBUFFER = 1u,
    SURF_DEPTH      = 2u,
    SURF_OFFSCREEN  = 3u,
    SURF_TEXLEVEL   = 4u
};

typedef struct G9D3D9Object G9D3D9Object;
typedef struct G9D3D9Device G9D3D9Device;
typedef struct G9D3D9Surface G9D3D9Surface;
typedef struct G9D3D9Texture G9D3D9Texture;
typedef struct G9D3D9VertexBuffer G9D3D9VertexBuffer;
typedef struct G9D3D9IndexBuffer G9D3D9IndexBuffer;
typedef struct G9D3D9PixelShader G9D3D9PixelShader;
typedef struct G9D3D9SwapChain G9D3D9SwapChain;

struct G9D3D9Object {
    IDirect3D9 iface;
    volatile LONG refcount;
    UINT sdk_version;
};

struct G9D3D9SwapChain {
    IDirect3DSwapChain9 iface;
    G9D3D9Device *dev;
};

struct G9D3D9Surface {
    IDirect3DSurface9 iface;
    volatile LONG refcount;
    DWORD kind;
    G9D3D9Device *dev;
    G9D3D9Texture *owner_tex;
    UINT level;
    D3DSURFACE_DESC desc;
    BYTE *bits;
    UINT pitch;
    DWORD locked;
    DWORD lock_flags;
    RECT lock_rect;
    DWORD priority;
};

struct G9D3D9Texture {
    IDirect3DTexture9 iface;
    volatile LONG refcount;
    G9D3D9Device *dev;
    UINT width;
    UINT height;
    UINT levels;
    DWORD usage;
    D3DFORMAT format;
    D3DPOOL pool;
    DWORD lod;
    DWORD priority;
    DWORD gen;
    UINT mip_w[G9D3D9_MAX_MIP_LEVELS];
    UINT mip_h[G9D3D9_MAX_MIP_LEVELS];
    UINT mip_pitch[G9D3D9_MAX_MIP_LEVELS];
    BYTE *mip_bits[G9D3D9_MAX_MIP_LEVELS];
    G9D3D9Surface level_surfs[G9D3D9_MAX_MIP_LEVELS];
};

struct G9D3D9VertexBuffer {
    IDirect3DVertexBuffer9 iface;
    volatile LONG refcount;
    G9D3D9Device *dev;
    D3DVERTEXBUFFER_DESC desc;
    BYTE *data;
    DWORD locked;
    DWORD priority;
};

struct G9D3D9IndexBuffer {
    IDirect3DIndexBuffer9 iface;
    volatile LONG refcount;
    G9D3D9Device *dev;
    D3DINDEXBUFFER_DESC desc;
    BYTE *data;
    DWORD locked;
    DWORD priority;
};

struct G9D3D9PixelShader {
    IDirect3DPixelShader9 iface;
    volatile LONG refcount;
    G9D3D9Device *dev;
    DWORD dev_gen;
    GxpPs1Mode mode;
    DWORD *bytecode;
    UINT bytecode_bytes;
};

struct G9D3D9Device {
    IDirect3DDevice9 iface;
    volatile LONG refcount;
    DWORD active;
    DWORD gen;
    DWORD in_scene;
    G9D3D9Object *parent;
    D3DDEVICE_CREATION_PARAMETERS creation;
    D3DPRESENT_PARAMETERS pp;
    HWND device_wnd;
    DWORD width;
    DWORD height;
    D3DFORMAT bb_format;
    DWORD has_depth;
    DWORD depth_attached;
    G9D3D9SwapChain swapchain;
    G9D3D9Surface backbuffer;
    G9D3D9Surface depth_stencil;
    D3DVIEWPORT9 viewport;
    RECT scissor_rect;
    DWORD scissor_test;
    D3DMATRIX mat_world;
    D3DMATRIX mat_view;
    D3DMATRIX mat_proj;
    D3DMATRIX mat_tex0;
    D3DMATRIX mat_wv;
    D3DMATRIX mat_wvp;
    DWORD wvp_dirty;
    DWORD cull_mode;
    DWORD shade_mode;
    DWORD fill_mode;
    DWORD z_enable;
    DWORD z_write_enable;
    DWORD z_func;
    float depth_bias;
    DWORD alpha_blend_enable;
    DWORD src_blend;
    DWORD dest_blend;
    DWORD blend_op;
    DWORD alpha_test;
    DWORD alpha_ref;
    DWORD alpha_func;
    DWORD clipping;
    DWORD clip_plane_enable;
    float clip_planes[G9D3D_MAX_CLIPPLANES][4];
    DWORD lighting;
    DWORD ambient;
    DWORD normalize;
    DWORD color_vertex;
    DWORD diffuse_source;
    DWORD ambient_source;
    DWORD emissive_source;
    D3DMATERIAL9 material;
    D3DLIGHT9 lights[G9D3D9_LIGHT_SLOTS];
    DWORD light_defined;
    DWORD light_enabled;
    double to_light[G9D3D9_LIGHT_SLOTS][3];
    double spot_inner[G9D3D9_LIGHT_SLOTS];
    double spot_outer[G9D3D9_LIGHT_SLOTS];
    DWORD fog_enable;
    DWORD fog_color;
    DWORD fog_vertex_mode;
    DWORD range_fog;
    float fog_start;
    float fog_end;
    float fog_density;
    DWORD texture_factor;
    DWORD tss_colorop;
    DWORD tss_colorarg1;
    DWORD tss_colorarg2;
    DWORD tss_alphaop;
    DWORD tss_alphaarg1;
    DWORD tss_alphaarg2;
    DWORD tss_texcoord_index;
    DWORD tss_tex_transform;
    DWORD samp_address_u;
    DWORD samp_address_v;
    DWORD samp_address_w;
    DWORD samp_magfilter;
    DWORD samp_minfilter;
    DWORD samp_mipfilter;
    DWORD samp_max_mip_level;
    float samp_mip_lod_bias;
    G9D3D9Texture *tex0;
    G9D3D9Texture *tex0_uploaded_ptr;
    DWORD tex0_uploaded_gen;
    DWORD tex0_has_alpha;
    DWORD tex0_levels;
    DWORD tex0_gpu_level;
    DWORD tex0_mip_w[G9D3D9_MAX_MIP_LEVELS];
    DWORD tex0_mip_h[G9D3D9_MAX_MIP_LEVELS];
    DWORD tex0_mip_off[G9D3D9_MAX_MIP_LEVELS];
    DWORD fvf;
    G9D3D9VertexBuffer *vb0;
    UINT vb0_offset;
    UINT vb0_stride;
    G9D3D9IndexBuffer *ib;
    G9D3D9PixelShader *pixel_shader;
};

typedef struct G9D3D9TlVert {
    float sx, sy, sz, rhw, fog;
    DWORD color;
    float tu, tv;
} G9D3D9TlVert;

typedef struct G9D3D9XyzVert {
    float x, y, z;
    DWORD color;
    DWORD specular;
    float fog;
    float tu, tv;
} G9D3D9XyzVert;

typedef struct G9D3D9DrawState {
    unsigned g9_flags;
    DWORD rgb_src;
    DWORD rgb_mod1;
    DWORD rgb_mod2;
    DWORD alpha_src;
    DWORD alpha_mod1;
    DWORD alpha_mod2;
    DWORD z_never;
} G9D3D9DrawState;

typedef struct G9D3D9Lighting {
    const G9D3D9Device *dev;
    double normal[3][3];
} G9D3D9Lighting;

typedef struct G9D3D9TexGen {
    DWORD gen;
    DWORD idx;
    DWORD xform;
    double cam_normal[3][3];
    int has_cam_normal;
} G9D3D9TexGen;

/* Scratch buffers in .bss so uploads/clipping never probe stack > 4 KiB. */
static unsigned g_tex_bank[G9D3D9_MIP_BANK_TEXELS];
static G9D3DClipVert g_clip_a[G9D3D_CLIP_MAX_VERTS];
static G9D3DClipVert g_clip_b[G9D3D_CLIP_MAX_VERTS];
static G9D3DScreenVert g_scr_a[G9D3D_SCR_MAX_VERTS];
static G9D3DScreenVert g_scr_b[G9D3D_SCR_MAX_VERTS];
static G9D3D9Device g_device;
static DWORD g_device_gen = 0u;

/* Standard COM & Direct3D 9 IIDs (no uuid.lib / dxguid.lib needed). */
static const GUID g_iid_iunknown = {
    0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID g_iid_idirect3d9 = {
    0x81bdcbcau, 0x64d4u, 0x426du, { 0xaeu, 0x8du, 0xadu, 0x01u, 0x47u, 0xf4u, 0x27u, 0x5cu }
};
static const GUID g_iid_idirect3ddevice9 = {
    0xd0223b96u, 0xbf7au, 0x43fdu, { 0x92u, 0xbdu, 0xa4u, 0x3bu, 0x0du, 0x82u, 0xb9u, 0xebu }
};
static const GUID g_iid_idirect3dswapchain9 = {
    0x794950f2u, 0xadfcu, 0x458au, { 0x90u, 0x5eu, 0x10u, 0xa1u, 0x0bu, 0x0bu, 0x50u, 0x3bu }
};
static const GUID g_iid_idirect3dresource9 = {
    0x05eec05du, 0x8f7du, 0x4362u, { 0xb9u, 0x99u, 0xd1u, 0xbau, 0xf3u, 0x57u, 0xc7u, 0x04u }
};
static const GUID g_iid_idirect3dsurface9 = {
    0x0cfbaf3au, 0x9ff6u, 0x429au, { 0x99u, 0xb3u, 0xa2u, 0x79u, 0x6au, 0xf8u, 0xb8u, 0x9bu }
};
static const GUID g_iid_idirect3dvertexbuffer9 = {
    0xb64bb1b5u, 0xfd70u, 0x4df6u, { 0xbfu, 0x91u, 0x19u, 0xd0u, 0xa1u, 0x24u, 0x55u, 0xe3u }
};
static const GUID g_iid_idirect3dindexbuffer9 = {
    0x7c9dd65eu, 0xd3f7u, 0x4529u, { 0xacu, 0xeeu, 0x78u, 0x58u, 0x30u, 0xacu, 0xdeu, 0x35u }
};
static const GUID g_iid_idirect3dbasetexture9 = {
    0x580ca87eu, 0x1d3cu, 0x4d54u, { 0x99u, 0x1du, 0xb7u, 0xd3u, 0xe3u, 0xc2u, 0x98u, 0xceu }
};
static const GUID g_iid_idirect3dtexture9 = {
    0x85c31227u, 0x3de5u, 0x4f00u, { 0x9bu, 0x3au, 0xf1u, 0x1au, 0xc3u, 0x8cu, 0x18u, 0xb5u }
};
static const GUID g_iid_idirect3dpixelshader9 = {
    0x6d3bdbdcu, 0x5b02u, 0x4415u, { 0xb8u, 0x52u, 0xceu, 0x5eu, 0x8bu, 0xccu, 0xb2u, 0x89u }
};
static const GUID g_dev_ident_guid = {
    0x47585039u, 0x6031u, 0x4439u, { 0x47u, 0x39u, 0x52u, 0x31u, 0x44u, 0x33u, 0x44u, 0x39u }
};

/* Forward vtable declarations */
static const IDirect3D9Vtbl g_d3d9_vtbl;
static const IDirect3DDevice9Vtbl g_dev_vtbl;
static const IDirect3DSwapChain9Vtbl g_sc_vtbl;
static const IDirect3DSurface9Vtbl g_surf_vtbl;
static const IDirect3DTexture9Vtbl g_tex_vtbl;
static const IDirect3DVertexBuffer9Vtbl g_vb_vtbl;
static const IDirect3DIndexBuffer9Vtbl g_ib_vtbl;
static const IDirect3DPixelShader9Vtbl g_ps_vtbl;

/* =========================================================================
 * Freestanding utilities
 * ========================================================================= */

static void zero_bytes(void *ptr, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < len; ++i)
        p[i] = 0u;
}

static void copy_bytes(void *dst, const void *src, DWORD len) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    DWORD i;
    for (i = 0u; i < len; ++i)
        d[i] = s[i];
}

static void str_copy_n(char *dst, const char *src, DWORD cap) {
    DWORD i = 0u;
    if (cap == 0u)
        return;
    if (src) {
        while (i + 1u < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static char ascii_low(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int str_contains_ci(const char *hay, const char *needle) {
    const char *h;
    if (!hay || !needle || !*needle)
        return 0;
    for (h = hay; *h; ++h) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b && ascii_low(*a) == ascii_low(*b)) {
            ++a;
            ++b;
        }
        if (!*b)
            return 1;
    }
    return 0;
}

static int guid_eq(const GUID *a, const GUID *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    DWORD i;
    if (!a || !b)
        return 0;
    for (i = 0u; i < (DWORD)sizeof(GUID); ++i) {
        if (pa[i] != pb[i])
            return 0;
    }
    return 1;
}

static void *d3d9_alloc(SIZE_T bytes) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes ? bytes : 1u);
}

static void d3d9_free(void *ptr) {
    if (ptr)
        HeapFree(GetProcessHeap(), 0u, ptr);
}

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

static int hw_is_ready(void) {
    const char *r = g9_renderer();
    if (!r || r[0] == '\0')
        return 0;
    if (str_contains_ci(r, "unavailable"))
        return 0;
    return 1;
}

static UINT live_refresh_rate(void) {
    unsigned t = g9_timing();
    unsigned hz = t >> 24;
    return (hz != 0u) ? (UINT)hz : 60u;
}

static UINT fmt_bpp(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
    case D3DFMT_A8B8G8R8:
    case D3DFMT_X8B8G8R8:
        return 4u;
    case D3DFMT_R5G6B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A4R4G4B4:
        return 2u;
    default:
        return 0u;
    }
}

static int fmt_is_supported_rt(D3DFORMAT fmt) {
    return (fmt == D3DFMT_X8R8G8B8 || fmt == D3DFMT_A8R8G8B8) ? 1 : 0;
}

static int fmt_is_supported_tex(D3DFORMAT fmt) {
    return (fmt_bpp(fmt) != 0u) ? 1 : 0;
}

static DWORD fmt_has_alpha(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_A8B8G8R8:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_A4R4G4B4:
        return 1u;
    default:
        return 0u;
    }
}

static unsigned unpack_tex_pixel(D3DFORMAT fmt, const BYTE *p) {
    if (fmt_bpp(fmt) == 2u) {
        unsigned w16 = (unsigned)p[0] | ((unsigned)p[1] << 8);
        if (fmt == D3DFMT_R5G6B5) {
            unsigned r = ((w16 >> 11) & 31u);
            unsigned g = ((w16 >> 5) & 63u);
            unsigned b = (w16 & 31u);
            return 0xFF000000u |
                   (((r * 255u + 15u) / 31u) << 16) |
                   (((g * 255u + 31u) / 63u) << 8) |
                   ((b * 255u + 15u) / 31u);
        }
        if (fmt == D3DFMT_A4R4G4B4) {
            unsigned a = ((w16 >> 12) & 15u) * 17u;
            unsigned r = ((w16 >> 8) & 15u) * 17u;
            unsigned g = ((w16 >> 4) & 15u) * 17u;
            unsigned b = (w16 & 15u) * 17u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
        {
            unsigned a = (fmt == D3DFMT_A1R5G5B5 && (w16 & 0x8000u) == 0u) ? 0u : 255u;
            unsigned r = (((w16 >> 10) & 31u) * 255u + 15u) / 31u;
            unsigned g = (((w16 >> 5) & 31u) * 255u + 15u) / 31u;
            unsigned b = ((w16 & 31u) * 255u + 15u) / 31u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    {
        unsigned px = (unsigned)p[0] |
                      ((unsigned)p[1] << 8) |
                      ((unsigned)p[2] << 16) |
                      ((unsigned)p[3] << 24);
        if (fmt == D3DFMT_A8R8G8B8)
            return px;
        if (fmt == D3DFMT_X8R8G8B8)
            return 0xFF000000u | (px & 0x00FFFFFFu);
        if (fmt == D3DFMT_A8B8G8R8)
            return (px & 0xFF00FF00u) | ((px & 0x000000FFu) << 16) | ((px & 0x00FF0000u) >> 16);
        return 0xFF000000u | (px & 0x0000FF00u) | ((px & 0x000000FFu) << 16) | ((px & 0x00FF0000u) >> 16);
    }
}

static unsigned opaque_argb(D3DCOLOR c) {
    return 0xFF000000u | ((unsigned)c & 0x00FFFFFFu);
}

static UINT compute_max_mip_levels(UINT w, UINT h) {
    UINT n = 1u;
    while ((w > 1u || h > 1u) && n < G9D3D9_MAX_MIP_LEVELS) {
        if (w > 1u) w >>= 1;
        if (h > 1u) h >>= 1;
        ++n;
    }
    return n;
}

static int validate_lock_rect(UINT surf_w, UINT surf_h, const RECT *in, RECT *out) {
    if (!in) {
        out->left = 0;
        out->top = 0;
        out->right = (LONG)surf_w;
        out->bottom = (LONG)surf_h;
        return 1;
    }
    if (in->left < 0 || in->top < 0 ||
        in->right <= in->left || in->bottom <= in->top ||
        (UINT)in->right > surf_w || (UINT)in->bottom > surf_h) {
        return 0;
    }
    *out = *in;
    return 1;
}

static G9D3D9Device *dev_from_iface(IDirect3DDevice9 *iface) {
    if (iface != &g_device.iface || g_device.active == 0u || g_device.refcount <= 0)
        return NULL;
    return &g_device;
}

/* =========================================================================
 * Honest Device Caps
 * ========================================================================= */

static void fill_device_caps(D3DCAPS9 *caps) {
    zero_bytes(caps, (DWORD)sizeof(*caps));
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = D3DADAPTER_DEFAULT;
    caps->Caps = 0u;
    caps->Caps2 = D3DCAPS2_CANMANAGERESOURCE;
    caps->Caps3 = D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM;
    caps->PresentationIntervals =
        D3DPRESENT_INTERVAL_DEFAULT | D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_IMMEDIATE;
    caps->DevCaps =
        D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
        D3DDEVCAPS_TEXTURESYSTEMMEMORY |
        D3DDEVCAPS_TEXTUREVIDEOMEMORY |
        D3DDEVCAPS_DRAWPRIMTLVERTEX |
        D3DDEVCAPS_DRAWPRIMITIVES2 |
        D3DDEVCAPS_HWRASTERIZATION;
    caps->PrimitiveMiscCaps =
        D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
        D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_MASKZ |
        D3DPMISCCAPS_CLIPTLVERTS;
    caps->RasterCaps =
        D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX |
        D3DPRASTERCAPS_FOGRANGE | D3DPRASTERCAPS_MIPMAPLODBIAS |
        D3DPRASTERCAPS_DEPTHBIAS | D3DPRASTERCAPS_SCISSORTEST;
    caps->AlphaCmpCaps =
        D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL |
        D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL |
        D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    caps->ZCmpCaps = caps->AlphaCmpCaps;
    caps->SrcBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA |
        D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_BOTHSRCALPHA;
    caps->DestBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
        D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_INVSRCALPHA;
    caps->ShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
        D3DPSHADECAPS_FOGGOURAUD;
    caps->TextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
        D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE | D3DPTEXTURECAPS_MIPMAP;
    caps->TextureFilterCaps =
        D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
        D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR |
        D3DPTFILTERCAPS_MIPFPOINT;
    caps->TextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV;
    caps->MaxTextureWidth = G9D3D9_MAX_TEX_DIM;
    caps->MaxTextureHeight = G9D3D9_MAX_TEX_DIM;
    caps->MaxTextureRepeat = 32u;
    caps->MaxAnisotropy = 1u;
    caps->FVFCaps = G9D3D9_MAX_STAGES;
    caps->TextureOpCaps =
        D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 |
        D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE;
    caps->MaxTextureBlendStages = 1u;
    caps->MaxSimultaneousTextures = 1u;
    caps->VertexProcessingCaps =
        D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 |
        D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS;
    caps->MaxActiveLights = G9D3D9_LIGHTS;
    caps->MaxUserClipPlanes = G9D3D_MAX_CLIPPLANES;
    caps->MaxPrimitiveCount = G9D3D9_MAX_PRIMS;
    caps->MaxVertexIndex = G9D3D9_MAX_VERTICES;
    caps->MaxStreams = 1u;
    caps->MaxStreamStride = G9D3D9_MAX_STRIDE;
    caps->VertexShaderVersion = D3DVS_VERSION(0u, 0u);
    caps->PixelShaderVersion = D3DPS_VERSION(0u, 0u);
    caps->NumSimultaneousRTs = 1u;
    caps->MasterAdapterOrdinal = 0u;
    caps->AdapterOrdinalInGroup = 0u;
    caps->NumberOfAdaptersInGroup = 1u;
}

/* =========================================================================
 * Fixed-function lighting, combiner, clipping, and G9R1 rasterization
 * ========================================================================= */

static int valid_rgba(const D3DCOLORVALUE *c) {
    return g9d3d_float_is_finite(c->r) && g9d3d_float_is_finite(c->g) &&
           g9d3d_float_is_finite(c->b) && g9d3d_float_is_finite(c->a);
}

static unsigned count_bits32(DWORD mask) {
    unsigned n = 0u;
    while (mask != 0u) {
        n += (mask & 1u);
        mask >>= 1;
    }
    return n;
}

static HRESULT validate_light_params(DWORD index, const D3DLIGHT9 *light, double *out_len) {
    const D3DVECTOR *v;
    if (!light || index >= G9D3D9_LIGHT_SLOTS)
        return D3DERR_INVALIDCALL;
    if (light->Type != D3DLIGHT_DIRECTIONAL &&
        light->Type != D3DLIGHT_POINT &&
        light->Type != D3DLIGHT_SPOT) {
        return D3DERR_INVALIDCALL;
    }
    v = (light->Type != D3DLIGHT_DIRECTIONAL) ? &light->Position : &light->Direction;
    if (!valid_rgba(&light->Diffuse) || !valid_rgba(&light->Ambient) ||
        !valid_rgba(&light->Specular) ||
        !g9d3d_float_is_finite(v->x) || !g9d3d_float_is_finite(v->y) ||
        !g9d3d_float_is_finite(v->z)) {
        return D3DERR_INVALIDCALL;
    }
    if (light->Type != D3DLIGHT_DIRECTIONAL) {
        if (!g9d3d_float_is_finite(light->Range) || light->Range < 0.0f ||
            !g9d3d_float_is_finite(light->Attenuation0) || light->Attenuation0 < 0.0f ||
            !g9d3d_float_is_finite(light->Attenuation1) || light->Attenuation1 < 0.0f ||
            !g9d3d_float_is_finite(light->Attenuation2) || light->Attenuation2 < 0.0f ||
            (light->Attenuation0 == 0.0f && light->Attenuation1 == 0.0f &&
             light->Attenuation2 == 0.0f)) {
            return D3DERR_INVALIDCALL;
        }
        if (light->Type == D3DLIGHT_POINT) {
            if (out_len) *out_len = 0.0;
            return D3D_OK;
        }
        v = &light->Direction;
        if (!g9d3d_float_is_finite(v->x) || !g9d3d_float_is_finite(v->y) ||
            !g9d3d_float_is_finite(v->z) ||
            !g9d3d_float_is_finite(light->Theta) || light->Theta < 0.0f ||
            !g9d3d_float_is_finite(light->Phi) || light->Phi < light->Theta ||
            light->Phi > 3.14159265f ||
            !g9d3d_float_is_finite(light->Falloff) || light->Falloff < 0.0f) {
            return D3DERR_INVALIDCALL;
        }
    }
    {
        double x = (double)v->x, y = (double)v->y, z = (double)v->z;
        double len = g9d3d_sqrt(x * x + y * y + z * z);
        if (len == 0.0)
            return D3DERR_INVALIDCALL;
        if (out_len) *out_len = len;
    }
    return D3D_OK;
}

static D3DCOLORVALUE mat_color_src(DWORD source, D3DCOLORVALUE fallback,
                                   int has_c1, DWORD c1, int has_c2, DWORD c2) {
    DWORD color;
    D3DCOLORVALUE c;
    if (source == D3DMCS_COLOR1 && has_c1)
        color = c1;
    else if (source == D3DMCS_COLOR2 && has_c2)
        color = c2;
    else
        return fallback;
    c.r = (float)((color >> 16) & 255u) / 255.0f;
    c.g = (float)((color >> 8) & 255u) / 255.0f;
    c.b = (float)(color & 255u) / 255.0f;
    c.a = (float)((color >> 24) & 255u) / 255.0f;
    return c;
}

static int shade_xyz_vert(const G9D3D9Lighting *lit, const BYTE *normal_ptr,
                          int has_color, int has_spec, G9D3D9XyzVert *v) {
    const G9D3D9Device *dev = lit->dev;
    float normal[3];
    double n[3];
    unsigned k;

    copy_bytes(normal, normal_ptr, (DWORD)sizeof(normal));
    for (k = 0u; k < 3u; ++k) {
        if (!g9d3d_float_is_finite(normal[k]))
            return 0;
    }
    for (k = 0u; k < 3u; ++k) {
        n[k] = (double)normal[0] * lit->normal[0][k] +
               (double)normal[1] * lit->normal[1][k] +
               (double)normal[2] * lit->normal[2][k];
    }
    if (dev->normalize) {
        double len = g9d3d_sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0.0) {
            n[0] /= len; n[1] /= len; n[2] /= len;
        }
    }

    {
        const D3DMATERIAL9 *m = &dev->material;
        int v1 = (dev->color_vertex != 0u && has_color) ? 1 : 0;
        int v2 = (dev->color_vertex != 0u && has_spec) ? 1 : 0;
        D3DCOLORVALUE md = mat_color_src(dev->diffuse_source, m->Diffuse, v1, v->color, v2, v->specular);
        D3DCOLORVALUE ma = mat_color_src(dev->ambient_source, m->Ambient, v1, v->color, v2, v->specular);
        D3DCOLORVALUE me = mat_color_src(dev->emissive_source, m->Emissive, v1, v->color, v2, v->specular);
        D3DCOLORVALUE amb = mat_color_src(D3DMCS_COLOR1, ma, 1, dev->ambient, 0, 0u);
        double r = (double)me.r + (double)ma.r * (double)amb.r;
        double g = (double)me.g + (double)ma.g * (double)amb.g;
        double b = (double)me.b + (double)ma.b * (double)amb.b;

        for (k = 0u; k < G9D3D9_LIGHT_SLOTS; ++k) {
            const D3DLIGHT9 *l;
            double f, atten = 1.0;
            if ((dev->light_enabled & (1u << k)) == 0u)
                continue;
            l = &dev->lights[k];
            if (l->Type == D3DLIGHT_DIRECTIONAL) {
                const double *tl = dev->to_light[k];
                f = n[0] * tl[0] + n[1] * tl[1] + n[2] * tl[2];
            } else {
                const D3DMATRIX *w = &dev->mat_world;
                double x = (double)v->x, y = (double)v->y, z = (double)v->z;
                double dx = (double)l->Position.x - (x * (double)w->_11 + y * (double)w->_21 + z * (double)w->_31 + (double)w->_41);
                double dy = (double)l->Position.y - (x * (double)w->_12 + y * (double)w->_22 + z * (double)w->_32 + (double)w->_42);
                double dz = (double)l->Position.z - (x * (double)w->_13 + y * (double)w->_23 + z * (double)w->_33 + (double)w->_43);
                double d2 = dx * dx + dy * dy + dz * dz;
                double d = g9d3d_sqrt(d2);
                double scale;
                if (d > (double)l->Range)
                    continue;
                scale = (double)l->Attenuation0 + d * (double)l->Attenuation1 + d2 * (double)l->Attenuation2;
                if (scale <= 0.0)
                    continue;
                atten = 1.0 / scale;
                if (l->Type == D3DLIGHT_SPOT) {
                    const double *tl = dev->to_light[k];
                    double rho, inner, outer;
                    if (d == 0.0)
                        continue;
                    rho = (tl[0] * dx + tl[1] * dy + tl[2] * dz) / d;
                    inner = dev->spot_inner[k];
                    outer = dev->spot_outer[k];
                    if (rho < inner) {
                        if (rho <= outer || inner <= outer)
                            continue;
                        atten *= (double)g9l_powf((float)((rho - outer) / (inner - outer)), l->Falloff);
                    }
                }
                f = (d > 0.0) ? ((n[0] * dx + n[1] * dy + n[2] * dz) / d) : 0.0;
            }
            if (f < 0.0) f = 0.0;
            r += atten * ((double)ma.r * (double)l->Ambient.r + (double)md.r * (double)l->Diffuse.r * f);
            g += atten * ((double)ma.g * (double)l->Ambient.g + (double)md.g * (double)l->Diffuse.g * f);
            b += atten * ((double)ma.b * (double)l->Ambient.b + (double)md.b * (double)l->Diffuse.b * f);
        }
        v->color = g9d3d_pack_argb_f((float)(255.0 * g9d3d_clamp01d((double)md.a)),
                                     (float)(255.0 * g9d3d_clamp01d(r)),
                                     (float)(255.0 * g9d3d_clamp01d(g)),
                                     (float)(255.0 * g9d3d_clamp01d(b)));
    }
    return 1;
}

static int ensure_wvp(G9D3D9Device *dev) {
    if (dev->wvp_dirty == 0u)
        return g9d3d_mat_is_finite(&dev->mat_wvp) && g9d3d_mat_is_finite(&dev->mat_wv);
    if (!g9d3d_mat_mul(&dev->mat_wv, &dev->mat_world, &dev->mat_view))
        return 0;
    if (!g9d3d_mat_mul(&dev->mat_wvp, &dev->mat_wv, &dev->mat_proj))
        return 0;
    dev->wvp_dirty = 0u;
    return 1;
}

static int decode_d3d9_fvf(DWORD fvf, G9D3DFvfLayout *out) {
    if (fvf == 0u)
        return 0;
    if ((fvf & (DWORD)(D3DFVF_PSIZE | D3DFVF_LASTBETA_UBYTE4 | D3DFVF_LASTBETA_D3DCOLOR)) != 0u)
        return 0;
    return g9d3d_decode_fvf(fvf, 0, out);
}

static void get_active_clip_rect(const G9D3D9Device *dev, LONG *x0, LONG *y0, LONG *x1, LONG *y1) {
    LONG lx0 = (LONG)dev->viewport.X;
    LONG ly0 = (LONG)dev->viewport.Y;
    LONG lx1 = (LONG)(dev->viewport.X + dev->viewport.Width);
    LONG ly1 = (LONG)(dev->viewport.Y + dev->viewport.Height);
    if (dev->scissor_test != 0u) {
        if (dev->scissor_rect.left > lx0) lx0 = dev->scissor_rect.left;
        if (dev->scissor_rect.top > ly0) ly0 = dev->scissor_rect.top;
        if (dev->scissor_rect.right < lx1) lx1 = dev->scissor_rect.right;
        if (dev->scissor_rect.bottom < ly1) ly1 = dev->scissor_rect.bottom;
    }
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 > (LONG)dev->width) lx1 = (LONG)dev->width;
    if (ly1 > (LONG)dev->height) ly1 = (LONG)dev->height;
    *x0 = lx0; *y0 = ly0; *x1 = lx1; *y1 = ly1;
}

static int is_full_clip_rect(const G9D3D9Device *dev) {
    LONG x0, y0, x1, y1;
    get_active_clip_rect(dev, &x0, &y0, &x1, &y1);
    return (x0 == 0 && y0 == 0 && x1 == (LONG)dev->width && y1 == (LONG)dev->height) ? 1 : 0;
}

static unsigned apply_arg_mods(unsigned argb, DWORD mods) {
    unsigned a = (argb >> 24) & 255u;
    unsigned r = (argb >> 16) & 255u;
    unsigned g = (argb >> 8) & 255u;
    unsigned b = argb & 255u;
    if ((mods & D3DTA_ALPHAREPLICATE) != 0u) {
        r = a; g = a; b = a;
    }
    if ((mods & D3DTA_COMPLEMENT) != 0u) {
        a = 255u - a; r = 255u - r; g = 255u - g; b = 255u - b;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static unsigned mul_rgb_u8(unsigned a, unsigned b) {
    unsigned r = (((a >> 16) & 255u) * ((b >> 16) & 255u) + 127u) / 255u;
    unsigned g = (((a >> 8) & 255u) * ((b >> 8) & 255u) + 127u) / 255u;
    unsigned bl = ((a & 255u) * (b & 255u) + 127u) / 255u;
    return (r << 16) | (g << 8) | bl;
}

static unsigned format_vertex_argb(const G9D3D9Device *dev, const G9D3D9DrawState *st, D3DCOLOR c) {
    unsigned rgb, alpha;
    unsigned diff = (unsigned)c;
    unsigned tf = (unsigned)dev->texture_factor;

    switch (st->rgb_src) {
    case G9D3D9_CSRC_WHITE:
        rgb = 0x00FFFFFFu;
        break;
    case G9D3D9_CSRC_BLACK:
        rgb = 0x00000000u;
        break;
    case G9D3D9_CSRC_TFACTOR:
        rgb = apply_arg_mods(tf, st->rgb_mod1) & 0x00FFFFFFu;
        break;
    case G9D3D9_CSRC_DIFF_X_TF:
        rgb = mul_rgb_u8(apply_arg_mods(diff, st->rgb_mod1),
                         apply_arg_mods(tf, st->rgb_mod2));
        break;
    case G9D3D9_CSRC_TF_X_TF:
        rgb = mul_rgb_u8(apply_arg_mods(tf, st->rgb_mod1),
                         apply_arg_mods(tf, st->rgb_mod2));
        break;
    default:
        rgb = apply_arg_mods(diff, st->rgb_mod1) & 0x00FFFFFFu;
        break;
    }

    switch (st->alpha_src) {
    case G9D3D9_ASRC_ZERO:
        alpha = 0u;
        break;
    case G9D3D9_ASRC_DIFFUSE:
        alpha = (apply_arg_mods(diff, st->alpha_mod1) >> 24) & 255u;
        break;
    case G9D3D9_ASRC_TFACTOR:
        alpha = (apply_arg_mods(tf, st->alpha_mod1) >> 24) & 255u;
        break;
    case G9D3D9_ASRC_DIFF_X_TF: {
        unsigned a1 = (apply_arg_mods(diff, st->alpha_mod1) >> 24) & 255u;
        unsigned a2 = (apply_arg_mods(tf, st->alpha_mod2) >> 24) & 255u;
        alpha = (a1 * a2 + 127u) / 255u;
        break;
    }
    case G9D3D9_ASRC_TF_X_TF: {
        unsigned a1 = (apply_arg_mods(tf, st->alpha_mod1) >> 24) & 255u;
        unsigned a2 = (apply_arg_mods(tf, st->alpha_mod2) >> 24) & 255u;
        alpha = (a1 * a2 + 127u) / 255u;
        break;
    }
    default:
        alpha = 255u;
        break;
    }
    return (alpha << 24) | rgb;
}

typedef struct G9D3D9ChanPlan {
    DWORD uses_tex;
    DWORD src;
    DWORD mod1;
    DWORD mod2;
} G9D3D9ChanPlan;

static int arg_kind(DWORD arg) {
    DWORD sel = arg & (DWORD)D3DTA_SELECTMASK;
    if (sel == (DWORD)D3DTA_TEXTURE) return 2;
    if (sel == (DWORD)D3DTA_TFACTOR) return 1;
    if (sel == (DWORD)D3DTA_DIFFUSE || sel == (DWORD)D3DTA_CURRENT) return 0;
    return -1;
}

static HRESULT plan_stage_channel(DWORD op, DWORD arg1, DWORD arg2,
                                  int tex_bound, int is_alpha, G9D3D9ChanPlan *out) {
    HRESULT bad_arg = is_alpha ? D3DERR_UNSUPPORTEDALPHAARG : D3DERR_UNSUPPORTEDCOLORARG;
    HRESULT bad_op = is_alpha ? D3DERR_UNSUPPORTEDALPHAOPERATION : D3DERR_UNSUPPORTEDCOLOROPERATION;

    out->uses_tex = 0u;
    out->src = G9D3D9_CSRC_DIFFUSE;
    out->mod1 = 0u;
    out->mod2 = 0u;

    if (op == (DWORD)D3DTOP_DISABLE)
        return D3D_OK;

    if (op == (DWORD)D3DTOP_SELECTARG1 || op == (DWORD)D3DTOP_SELECTARG2) {
        DWORD a = (op == (DWORD)D3DTOP_SELECTARG1) ? arg1 : arg2;
        DWORD mods = a & ~(DWORD)D3DTA_SELECTMASK;
        int k = arg_kind(a);
        if (k < 0) return bad_arg;
        if (k == 2) {
            if (mods != 0u) return bad_arg;
            if (tex_bound) {
                out->uses_tex = 1u;
                out->src = G9D3D9_CSRC_WHITE;
            } else {
                out->uses_tex = 0u;
                out->src = G9D3D9_CSRC_DIFFUSE;
            }
            return D3D_OK;
        }
        out->src = (k == 1) ? G9D3D9_CSRC_TFACTOR : G9D3D9_CSRC_DIFFUSE;
        out->mod1 = mods;
        return D3D_OK;
    }

    if (op == (DWORD)D3DTOP_MODULATE) {
        int k1 = arg_kind(arg1);
        int k2 = arg_kind(arg2);
        DWORD m1 = arg1 & ~(DWORD)D3DTA_SELECTMASK;
        DWORD m2 = arg2 & ~(DWORD)D3DTA_SELECTMASK;
        if (k1 < 0 || k2 < 0) return bad_arg;
        if ((k1 == 2 && m1 != 0u) || (k2 == 2 && m2 != 0u)) return bad_arg;
        if (k1 == 2 && k2 == 2) return bad_arg;
        if (k1 == 0 && k2 == 0) return bad_arg;
        if (k1 == 2 || k2 == 2) {
            int other_k = (k1 == 2) ? k2 : k1;
            DWORD other_m = (k1 == 2) ? m2 : m1;
            out->uses_tex = tex_bound ? 1u : 0u;
            out->src = (other_k == 1) ? G9D3D9_CSRC_TFACTOR : G9D3D9_CSRC_DIFFUSE;
            out->mod1 = other_m;
            return D3D_OK;
        }
        if (k1 == 1 && k2 == 1) {
            out->src = G9D3D9_CSRC_TF_X_TF;
            out->mod1 = m1;
            out->mod2 = m2;
            return D3D_OK;
        }
        out->src = G9D3D9_CSRC_DIFF_X_TF;
        out->mod1 = (k1 == 0) ? m1 : m2;
        out->mod2 = (k1 == 1) ? m1 : m2;
        return D3D_OK;
    }
    return bad_op;
}

static DWORD map_alpha_src(DWORD csrc) {
    switch (csrc) {
    case G9D3D9_CSRC_DIFFUSE:   return G9D3D9_ASRC_DIFFUSE;
    case G9D3D9_CSRC_TFACTOR:   return G9D3D9_ASRC_TFACTOR;
    case G9D3D9_CSRC_DIFF_X_TF: return G9D3D9_ASRC_DIFF_X_TF;
    case G9D3D9_CSRC_TF_X_TF:   return G9D3D9_ASRC_TF_X_TF;
    default:                    return G9D3D9_ASRC_OPAQUE;
    }
}

static HRESULT resolve_draw_state(const G9D3D9Device *dev, G9D3D9DrawState *out) {
    unsigned flags = 0u;
    DWORD z_never = 0u;
    DWORD blend_active = 0u;
    int zero_one_depth = 0;
    int tex_bound = (dev->tex0 != NULL) ? 1 : 0;
    DWORD tex_has_alpha = tex_bound ? fmt_has_alpha(dev->tex0->format) : 0u;
    G9D3D9ChanPlan cp, ap;
    HRESULT hr;

    zero_bytes(out, (DWORD)sizeof(*out));
    out->rgb_src = G9D3D9_CSRC_DIFFUSE;
    out->alpha_src = G9D3D9_ASRC_OPAQUE;

    if (dev->depth_attached != 0u && dev->z_enable == D3DZB_TRUE) {
        if (dev->z_func == (DWORD)D3DCMP_NEVER) {
            z_never = 1u;
        } else {
            if (dev->z_func != (DWORD)D3DCMP_ALWAYS)
                flags |= G9_ZCOMPARE(dev->z_func - (DWORD)D3DCMP_NEVER);
            if (dev->z_write_enable != 0u)
                flags |= G9_ZWRITE;
        }
    }

    if (dev->alpha_blend_enable != 0u) {
        if (dev->blend_op != (DWORD)D3DBLENDOP_ADD)
            return D3DERR_CONFLICTINGRENDERSTATE;
        if (dev->src_blend == (DWORD)D3DBLEND_BOTHSRCALPHA ||
            (dev->src_blend == (DWORD)D3DBLEND_SRCALPHA &&
             dev->dest_blend == (DWORD)D3DBLEND_INVSRCALPHA)) {
            flags |= G9_BLEND;
            blend_active = 1u;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ONE &&
                   dev->dest_blend == (DWORD)D3DBLEND_ONE) {
            flags |= G9_ADD;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                   dev->dest_blend == (DWORD)D3DBLEND_INVSRCCOLOR) {
            flags |= G9_INV_SRC_COLOR;
        } else if ((dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                    dev->dest_blend == (DWORD)D3DBLEND_SRCCOLOR) ||
                   (dev->src_blend == (DWORD)D3DBLEND_DESTCOLOR &&
                    dev->dest_blend == (DWORD)D3DBLEND_ZERO)) {
            flags |= G9_MULTIPLY;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                   dev->dest_blend == (DWORD)D3DBLEND_ONE) {
            if (dev->alpha_test != 0u)
                return D3DERR_CONFLICTINGRENDERSTATE;
            flags |= G9_BLEND;
            zero_one_depth = 1;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ONE &&
                   dev->dest_blend == (DWORD)D3DBLEND_ZERO) {
            blend_active = 0u;
        } else {
            return D3DERR_CONFLICTINGRENDERSTATE;
        }
    }

    if (dev->pixel_shader != NULL) {
        GxpPs1Mode ps_mode = dev->pixel_shader->mode;
        if (ps_mode != GXP_PS1_DIFFUSE &&
            ps_mode != GXP_PS1_TEXTURE &&
            ps_mode != GXP_PS1_MODULATE) {
            return D3DERR_INVALIDCALL;
        }
        if (dev->alpha_test != 0u)
            flags |= G9_ALPHA(dev->alpha_func - (DWORD)D3DCMP_NEVER, dev->alpha_ref);
        if (zero_one_depth) {
            out->g9_flags = flags;
            out->rgb_src = G9D3D9_CSRC_WHITE;
            out->alpha_src = G9D3D9_ASRC_ZERO;
            out->z_never = z_never;
            return D3D_OK;
        }
        if (ps_mode == GXP_PS1_DIFFUSE) {
            out->rgb_src = G9D3D9_CSRC_DIFFUSE;
            out->alpha_src = G9D3D9_ASRC_DIFFUSE;
        } else if (ps_mode == GXP_PS1_TEXTURE) {
            if (tex_bound) {
                flags |= G9_TEX | G9_REPLACE;
                out->rgb_src = G9D3D9_CSRC_WHITE;
                out->alpha_src = G9D3D9_ASRC_OPAQUE;
                if (dev->samp_address_u == (DWORD)D3DTADDRESS_WRAP)
                    flags |= G9_REPEAT_U;
                if (dev->samp_address_v == (DWORD)D3DTADDRESS_WRAP)
                    flags |= G9_REPEAT_V;
            } else {
                out->rgb_src = G9D3D9_CSRC_BLACK;
                out->alpha_src = G9D3D9_ASRC_OPAQUE;
            }
        } else {
            if (tex_bound) {
                flags |= G9_TEX;
                out->rgb_src = G9D3D9_CSRC_DIFFUSE;
                out->alpha_src = G9D3D9_ASRC_DIFFUSE;
                if (dev->samp_address_u == (DWORD)D3DTADDRESS_WRAP)
                    flags |= G9_REPEAT_U;
                if (dev->samp_address_v == (DWORD)D3DTADDRESS_WRAP)
                    flags |= G9_REPEAT_V;
            } else {
                out->rgb_src = G9D3D9_CSRC_BLACK;
                out->alpha_src = G9D3D9_ASRC_DIFFUSE;
            }
        }
        out->g9_flags = flags;
        out->z_never = z_never;
        return D3D_OK;
    }

    if (dev->tss_colorop == (DWORD)D3DTOP_DISABLE) {
        cp.uses_tex = 0u; cp.src = G9D3D9_CSRC_DIFFUSE; cp.mod1 = 0u; cp.mod2 = 0u;
        ap.uses_tex = 0u; ap.src = G9D3D9_CSRC_DIFFUSE; ap.mod1 = 0u; ap.mod2 = 0u;
    } else {
        hr = plan_stage_channel(dev->tss_colorop, dev->tss_colorarg1, dev->tss_colorarg2,
                                tex_bound, 0, &cp);
        if (FAILED(hr)) return hr;
        hr = plan_stage_channel(dev->tss_alphaop, dev->tss_alphaarg1, dev->tss_alphaarg2,
                                tex_bound, 1, &ap);
        if (FAILED(hr)) return hr;
    }

    if (dev->alpha_test != 0u)
        flags |= G9_ALPHA(dev->alpha_func - (DWORD)D3DCMP_NEVER, dev->alpha_ref);

    if (zero_one_depth) {
        out->g9_flags = flags;
        out->rgb_src = G9D3D9_CSRC_WHITE;
        out->alpha_src = G9D3D9_ASRC_ZERO;
        out->z_never = z_never;
        return D3D_OK;
    }

    {
        int needs_alpha = (dev->alpha_test != 0u || blend_active != 0u) ? 1 : 0;
        if (cp.uses_tex == 0u) {
            if (needs_alpha && ap.uses_tex != 0u)
                return D3DERR_UNSUPPORTEDALPHAOPERATION;
            out->rgb_src = cp.src;
            out->rgb_mod1 = cp.mod1;
            out->rgb_mod2 = cp.mod2;
            if (needs_alpha) {
                out->alpha_src = map_alpha_src(ap.src);
                out->alpha_mod1 = ap.mod1;
                out->alpha_mod2 = ap.mod2;
            } else {
                out->alpha_src = G9D3D9_ASRC_OPAQUE;
            }
        } else {
            flags |= G9_TEX;
            if (cp.src == G9D3D9_CSRC_WHITE) {
                if (!needs_alpha || (ap.uses_tex != 0u && ap.src == G9D3D9_CSRC_WHITE)) {
                    flags |= G9_REPLACE;
                    out->rgb_src = G9D3D9_CSRC_WHITE;
                    out->alpha_src = G9D3D9_ASRC_OPAQUE;
                } else if (ap.uses_tex != 0u || tex_has_alpha == 0u) {
                    out->rgb_src = G9D3D9_CSRC_WHITE;
                    out->alpha_src = map_alpha_src(ap.src);
                    out->alpha_mod1 = ap.mod1;
                    out->alpha_mod2 = ap.mod2;
                } else {
                    return D3DERR_UNSUPPORTEDALPHAOPERATION;
                }
            } else {
                out->rgb_src = cp.src;
                out->rgb_mod1 = cp.mod1;
                out->rgb_mod2 = cp.mod2;
                if (!needs_alpha || (ap.uses_tex != 0u && ap.src == G9D3D9_CSRC_WHITE)) {
                    out->alpha_src = G9D3D9_ASRC_OPAQUE;
                } else if (ap.uses_tex != 0u || tex_has_alpha == 0u) {
                    out->alpha_src = map_alpha_src(ap.src);
                    out->alpha_mod1 = ap.mod1;
                    out->alpha_mod2 = ap.mod2;
                } else {
                    return D3DERR_UNSUPPORTEDALPHAOPERATION;
                }
            }

            if (dev->samp_address_u == (DWORD)D3DTADDRESS_WRAP)
                flags |= G9_REPEAT_U;
            if (dev->samp_address_v == (DWORD)D3DTADDRESS_WRAP)
                flags |= G9_REPEAT_V;
        }
    }

    out->g9_flags = flags;
    out->z_never = z_never;
    return D3D_OK;
}

static int ensure_tex0_unpacked(G9D3D9Device *dev) {
    G9D3D9Texture *tex = dev->tex0;
    DWORD lvl, off = 0u;

    if (!tex)
        return 0;
    if (dev->tex0_uploaded_ptr == tex && dev->tex0_uploaded_gen == tex->gen)
        return 1;

    for (lvl = 0u; lvl < tex->levels; ++lvl) {
        UINT w = tex->mip_w[lvl];
        UINT h = tex->mip_h[lvl];
        UINT pitch = tex->mip_pitch[lvl];
        UINT bpp = fmt_bpp(tex->format);
        UINT x, y;
        const BYTE *src = tex->mip_bits[lvl];
        if (!src || off + w * h > G9D3D9_MIP_BANK_TEXELS)
            return 0;
        dev->tex0_mip_w[lvl] = w;
        dev->tex0_mip_h[lvl] = h;
        dev->tex0_mip_off[lvl] = off;
        for (y = 0u; y < h; ++y) {
            const BYTE *row = src + y * pitch;
            unsigned *dst = &g_tex_bank[off + y * w];
            for (x = 0u; x < w; ++x)
                dst[x] = unpack_tex_pixel(tex->format, row + x * bpp);
        }
        off += w * h;
    }

    if (!g9_texture((unsigned)dev->tex0_mip_w[0], (unsigned)dev->tex0_mip_h[0], &g_tex_bank[0]))
        return 0;
    dev->tex0_uploaded_ptr = tex;
    dev->tex0_uploaded_gen = tex->gen;
    dev->tex0_has_alpha = fmt_has_alpha(tex->format);
    dev->tex0_levels = tex->levels;
    dev->tex0_gpu_level = 0u;
    return 1;
}

static int sync_gpu_mip_level(G9D3D9Device *dev, DWORD level) {
    if (!ensure_tex0_unpacked(dev))
        return 0;
    if (level >= dev->tex0_levels)
        level = dev->tex0_levels - 1u;
    if (dev->tex0_gpu_level == level)
        return 1;
    if (!g9_texture((unsigned)dev->tex0_mip_w[level],
                    (unsigned)dev->tex0_mip_h[level],
                    &g_tex_bank[dev->tex0_mip_off[level]])) {
        return 0;
    }
    dev->tex0_gpu_level = level;
    return 1;
}

static HRESULT emit_raw_triangle_unculled(G9D3D9Device *dev, const G9D3D9DrawState *st,
                                          const G9D3D9TlVert *a, const G9D3D9TlVert *b,
                                          const G9D3D9TlVert *c, D3DCOLOR prov_color,
                                          float prov_fog) {
    unsigned c0, c1, c2;

    if (dev->shade_mode == D3DSHADE_FLAT) {
        unsigned flat = format_vertex_argb(dev, st, prov_color);
        c0 = c1 = c2 = flat;
    } else {
        c0 = format_vertex_argb(dev, st, a->color);
        c1 = format_vertex_argb(dev, st, b->color);
        c2 = format_vertex_argb(dev, st, c->color);
    }

    if (st->g9_flags == 0u && dev->fog_enable == 0u) {
        G9Vertex tri[3];
        tri[0].x = a->sx; tri[0].y = a->sy; tri[0].z = a->sz; tri[0].argb = c0;
        tri[1].x = b->sx; tri[1].y = b->sy; tri[1].z = b->sz; tri[1].argb = c1;
        tri[2].x = c->sx; tri[2].y = c->sy; tri[2].z = c->sz; tri[2].argb = c2;
        return g9_triangle(tri) ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
    }

    {
        G9VertexEx tri[3];
        int use_uv = ((st->g9_flags & G9_TEX) != 0u) ? 1 : 0;
        int mag_lin = (dev->samp_magfilter == (DWORD)D3DTEXF_LINEAR) ? 1 : 0;
        int min_lin = (dev->samp_minfilter == (DWORD)D3DTEXF_LINEAR) ? 1 : 0;
        float z0 = a->sz, z1 = b->sz, z2 = c->sz;

        if (dev->depth_bias != 0.0f && (st->g9_flags & (G9_ZTEST | G9_ZWRITE)) != 0u) {
            z0 = g9d3d_clampf(z0 + dev->depth_bias, 0.0f, 1.0f);
            z1 = g9d3d_clampf(z1 + dev->depth_bias, 0.0f, 1.0f);
            z2 = g9d3d_clampf(z2 + dev->depth_bias, 0.0f, 1.0f);
        }

        tri[0].x = a->sx; tri[0].y = a->sy; tri[0].z = z0; tri[0].argb = c0;
        tri[0].u = use_uv ? g9d3d_clampf(a->tu, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;
        tri[0].v = use_uv ? g9d3d_clampf(a->tv, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;
        tri[1].x = b->sx; tri[1].y = b->sy; tri[1].z = z1; tri[1].argb = c1;
        tri[1].u = use_uv ? g9d3d_clampf(b->tu, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;
        tri[1].v = use_uv ? g9d3d_clampf(b->tv, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;
        tri[2].x = c->sx; tri[2].y = c->sy; tri[2].z = z2; tri[2].argb = c2;
        tri[2].u = use_uv ? g9d3d_clampf(c->tu, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;
        tri[2].v = use_uv ? g9d3d_clampf(c->tv, -G9D3D9_UV_LIMIT, G9D3D9_UV_LIMIT) : 0.0f;

        if (use_uv) {
            DWORD level = 0u;
            if (!ensure_tex0_unpacked(dev))
                return D3DERR_DRIVERINTERNALERROR;
            if (dev->samp_mipfilter == (DWORD)D3DTEXF_POINT && dev->tex0_levels > 1u) {
                double rho2 = g9_footprint2(tri, (unsigned)dev->tex0_mip_w[0], (unsigned)dev->tex0_mip_h[0]);
                double rho2_b = rho2;
                if (dev->samp_mip_lod_bias != 0.0f) {
                    double cl = (double)g9d3d_clampf(dev->samp_mip_lod_bias, -16.0f, 16.0f);
                    rho2_b = rho2 * (double)g9l_expf(2.0 * cl * 0.69314718055994530942);
                }
                {
                    double rem = rho2_b;
                    while (rem > 2.0 && level + 1u < dev->tex0_levels) {
                        ++level;
                        rem *= 0.25;
                    }
                }
                if (level < dev->samp_max_mip_level)
                    level = dev->samp_max_mip_level;
                if (level >= dev->tex0_levels)
                    level = dev->tex0_levels - 1u;
                if (mag_lin != min_lin) {
                    int lin = (rho2_b > 1.0) ? min_lin : mag_lin;
                    mag_lin = lin;
                    min_lin = lin;
                }
            }
            if (!sync_gpu_mip_level(dev, level))
                return D3DERR_DRIVERINTERNALERROR;
        }

        {
            const float rhw[3] = { a->rhw, b->rhw, c->rhw };
            int use_persp = (a->rhw > 0.0f && b->rhw > 0.0f && c->rhw > 0.0f) ? 1 : 0;
            float fog_v[3];
            if (dev->shade_mode == D3DSHADE_FLAT) {
                fog_v[0] = fog_v[1] = fog_v[2] = prov_fog;
            } else {
                fog_v[0] = a->fog; fog_v[1] = b->fog; fog_v[2] = c->fog;
            }
            if (!g9_sampled(tri, st->g9_flags, use_persp ? rhw : NULL,
                            use_uv ? (unsigned)dev->tex0_mip_w[dev->tex0_gpu_level] : 1u,
                            use_uv ? (unsigned)dev->tex0_mip_h[dev->tex0_gpu_level] : 1u,
                            mag_lin, min_lin,
                            dev->fog_enable ? fog_v : NULL, dev->fog_color)) {
                return D3DERR_DRIVERINTERNALERROR;
            }
        }
    }
    return D3D_OK;
}

static HRESULT emit_screen_polygon(G9D3D9Device *dev, const G9D3D9DrawState *st,
                                   const G9D3DScreenVert *poly, DWORD count,
                                   D3DCOLOR prov_color, float prov_fog,
                                   LONG cx0, LONG cy0, LONG cx1, LONG cy1, int clamp_rect) {
    double area2;
    float fx0 = (float)cx0, fy0 = (float)cy0, fx1 = (float)cx1, fy1 = (float)cy1;
    DWORD i;

    if (count < 3u)
        return D3D_OK;

    area2 = g9d3d_poly_signed_area2(poly, count);
    if (!g9d3d_float_is_finite((float)area2) || area2 == 0.0)
        return D3D_OK;
    if (dev->cull_mode == D3DCULL_CCW && area2 < 0.0)
        return D3D_OK;
    if (dev->cull_mode == D3DCULL_CW && area2 > 0.0)
        return D3D_OK;

    for (i = 1u; i + 1u < count; ++i) {
        const G9D3DScreenVert *sv0 = &poly[0];
        const G9D3DScreenVert *sv1 = &poly[i];
        const G9D3DScreenVert *sv2 = &poly[i + 1u];
        G9D3D9TlVert t0, t1, t2;
        double cross;
        HRESULT hr;

        t0.sx = clamp_rect ? g9d3d_clampf(sv0->sx, fx0, fx1) : sv0->sx;
        t0.sy = clamp_rect ? g9d3d_clampf(sv0->sy, fy0, fy1) : sv0->sy;
        t0.sz = g9d3d_clampf(sv0->sz, 0.0f, 1.0f);
        t0.rhw = sv0->rhw;
        t0.fog = g9d3d_clampf(sv0->fog, 0.0f, 1.0f);
        t0.color = g9d3d_pack_argb_f(sv0->a, sv0->r, sv0->g, sv0->b);
        t0.tu = sv0->tu; t0.tv = sv0->tv;

        t1.sx = clamp_rect ? g9d3d_clampf(sv1->sx, fx0, fx1) : sv1->sx;
        t1.sy = clamp_rect ? g9d3d_clampf(sv1->sy, fy0, fy1) : sv1->sy;
        t1.sz = g9d3d_clampf(sv1->sz, 0.0f, 1.0f);
        t1.rhw = sv1->rhw;
        t1.fog = g9d3d_clampf(sv1->fog, 0.0f, 1.0f);
        t1.color = g9d3d_pack_argb_f(sv1->a, sv1->r, sv1->g, sv1->b);
        t1.tu = sv1->tu; t1.tv = sv1->tv;

        t2.sx = clamp_rect ? g9d3d_clampf(sv2->sx, fx0, fx1) : sv2->sx;
        t2.sy = clamp_rect ? g9d3d_clampf(sv2->sy, fy0, fy1) : sv2->sy;
        t2.sz = g9d3d_clampf(sv2->sz, 0.0f, 1.0f);
        t2.rhw = sv2->rhw;
        t2.fog = g9d3d_clampf(sv2->fog, 0.0f, 1.0f);
        t2.color = g9d3d_pack_argb_f(sv2->a, sv2->r, sv2->g, sv2->b);
        t2.tu = sv2->tu; t2.tv = sv2->tv;

        cross = ((double)t1.sx - (double)t0.sx) * ((double)t2.sy - (double)t0.sy) -
                ((double)t1.sy - (double)t0.sy) * ((double)t2.sx - (double)t0.sx);
        if (cross == 0.0 ||
            (area2 > 0.0 && cross < 0.0) ||
            (area2 < 0.0 && cross > 0.0)) {
            continue;
        }
        hr = emit_raw_triangle_unculled(dev, st, &t0, &t1, &t2, prov_color, prov_fog);
        if (FAILED(hr))
            return hr;
    }
    return D3D_OK;
}

static void tl_to_screen_vert(const G9D3D9TlVert *v, G9D3DScreenVert *out) {
    out->sx = v->sx; out->sy = v->sy; out->sz = v->sz;
    out->fog = v->fog; out->rhw = v->rhw;
    g9d3d_unpack_argb_f(v->color, &out->a, &out->r, &out->g, &out->b);
    out->tu = v->tu; out->tv = v->tv;
}

static HRESULT submit_tl_triangle(G9D3D9Device *dev, const G9D3D9DrawState *st,
                                  const G9D3D9TlVert *a, const G9D3D9TlVert *b,
                                  const G9D3D9TlVert *c, D3DCOLOR prov_color, float prov_fog) {
    LONG cx0, cy0, cx1, cy1;
    double cross = ((double)b->sx - (double)a->sx) * ((double)c->sy - (double)a->sy) -
                   ((double)b->sy - (double)a->sy) * ((double)c->sx - (double)a->sx);

    if (!g9d3d_float_is_finite((float)cross) || cross == 0.0)
        return D3D_OK;
    if (dev->cull_mode == D3DCULL_CCW && cross < 0.0)
        return D3D_OK;
    if (dev->cull_mode == D3DCULL_CW && cross > 0.0)
        return D3D_OK;

    get_active_clip_rect(dev, &cx0, &cy0, &cx1, &cy1);
    if (cx0 >= cx1 || cy0 >= cy1)
        return D3D_OK;

    if (is_full_clip_rect(dev))
        return emit_raw_triangle_unculled(dev, st, a, b, c, prov_color, prov_fog);

    {
        float fx0 = (float)cx0, fy0 = (float)cy0, fx1 = (float)cx1, fy1 = (float)cy1;
        const G9D3DScreenVert *poly = NULL;
        DWORD count;

        if (a->sx >= fx0 && a->sx <= fx1 && a->sy >= fy0 && a->sy <= fy1 &&
            b->sx >= fx0 && b->sx <= fx1 && b->sy >= fy0 && b->sy <= fy1 &&
            c->sx >= fx0 && c->sx <= fx1 && c->sy >= fy0 && c->sy <= fy1) {
            return emit_raw_triangle_unculled(dev, st, a, b, c, prov_color, prov_fog);
        }

        tl_to_screen_vert(a, &g_scr_a[0]);
        tl_to_screen_vert(b, &g_scr_a[1]);
        tl_to_screen_vert(c, &g_scr_a[2]);
        count = g9d3d_clip_polygon_2d(g_scr_a, g_scr_b, 3u,
                                      (double)cx0, (double)cy0, (double)cx1, (double)cy1, &poly);
        if (count < 3u)
            return D3D_OK;
        return emit_screen_polygon(dev, st, poly, count, prov_color, prov_fog,
                                   cx0, cy0, cx1, cy1, 1);
    }
}

static float eval_vertex_fog(const G9D3D9Device *dev, const G9D3D9XyzVert *v) {
    float eye[4];
    double ex, ey, ez, d;

    g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
    if (eye[3] != 1.0f && eye[3] != 0.0f) {
        double invw = 1.0 / (double)eye[3];
        ex = (double)eye[0] * invw; ey = (double)eye[1] * invw; ez = (double)eye[2] * invw;
    } else {
        ex = (double)eye[0]; ey = (double)eye[1]; ez = (double)eye[2];
    }

    d = (dev->range_fog != 0u) ? g9d3d_sqrt(ex * ex + ey * ey + ez * ez) : ((ez < 0.0) ? -ez : ez);

    if (dev->fog_vertex_mode == (DWORD)D3DFOG_LINEAR) {
        double start = (double)dev->fog_start, end = (double)dev->fog_end;
        if (end == start)
            return (d < end) ? 1.0f : 0.0f;
        return g9d3d_clampf((float)((end - d) / (end - start)), 0.0f, 1.0f);
    }
    if (dev->fog_vertex_mode == (DWORD)D3DFOG_EXP)
        return g9d3d_clampf(g9l_expf(-(double)dev->fog_density * d), 0.0f, 1.0f);
    if (dev->fog_vertex_mode == (DWORD)D3DFOG_EXP2) {
        double u = (double)dev->fog_density * d;
        return (u >= 10.0) ? 0.0f : g9d3d_clampf(g9l_expf(-(u * u)), 0.0f, 1.0f);
    }
    return v->fog;
}

static void xyz_to_clip_vert(const G9D3D9Device *dev, const G9D3D9XyzVert *v, G9D3DClipVert *out) {
    float clip[4], world[4];
    g9d3d_mat_transform_xyz(&dev->mat_wvp, v->x, v->y, v->z, clip);
    out->x = clip[0]; out->y = clip[1]; out->z = clip[2]; out->w = clip[3];
    if (dev->clip_plane_enable != 0u) {
        g9d3d_mat_transform_xyz(&dev->mat_world, v->x, v->y, v->z, world);
        out->wx = world[0]; out->wy = world[1]; out->wz = world[2];
    } else {
        out->wx = 0.0f; out->wy = 0.0f; out->wz = 0.0f;
    }
    out->fog = (dev->fog_enable != 0u && dev->fog_vertex_mode != (DWORD)D3DFOG_NONE)
        ? eval_vertex_fog(dev, v) : v->fog;
    g9d3d_unpack_argb_f(v->color, &out->a, &out->r, &out->g, &out->b);
    out->tu = v->tu; out->tv = v->tv;
}

static HRESULT submit_xyz_triangle(G9D3D9Device *dev, const G9D3D9DrawState *st,
                                   const G9D3D9XyzVert *v0, const G9D3D9XyzVert *v1,
                                   const G9D3D9XyzVert *v2, D3DCOLOR prov_color, int prov_idx) {
    G9D3DClipVert c0, c1, c2;
    DWORD o0, o1, o2, count;
    const G9D3DClipVert *clipped = NULL;
    const G9D3DScreenVert *poly = NULL;
    D3DVIEWPORT7 vp7;
    LONG cx0, cy0, cx1, cy1;
    float prov_fog;

    get_active_clip_rect(dev, &cx0, &cy0, &cx1, &cy1);
    if (cx0 >= cx1 || cy0 >= cy1)
        return D3D_OK;

    vp7.dwX = dev->viewport.X;
    vp7.dwY = dev->viewport.Y;
    vp7.dwWidth = dev->viewport.Width;
    vp7.dwHeight = dev->viewport.Height;
    vp7.dvMinZ = dev->viewport.MinZ;
    vp7.dvMaxZ = dev->viewport.MaxZ;

    xyz_to_clip_vert(dev, v0, &c0);
    xyz_to_clip_vert(dev, v1, &c1);
    xyz_to_clip_vert(dev, v2, &c2);
    prov_fog = (prov_idx == 1) ? c1.fog : c0.fog;

    o0 = g9d3d_clip_outcode(&c0);
    o1 = g9d3d_clip_outcode(&c1);
    o2 = g9d3d_clip_outcode(&c2);
    if ((o0 & o1 & o2) != 0u)
        return D3D_OK;

    g9d3d_copy_clip_vert(&g_clip_a[0], &c0);
    g9d3d_copy_clip_vert(&g_clip_a[1], &c1);
    g9d3d_copy_clip_vert(&g_clip_a[2], &c2);

    if (dev->clip_plane_enable == 0u && (o0 | o1 | o2) == 0u &&
        c0.w > G9D3D_W_MIN && c1.w > G9D3D_W_MIN && c2.w > G9D3D_W_MIN) {
        clipped = g_clip_a;
        count = 3u;
    } else {
        count = g9d3d_clip_polygon_frustum(g_clip_a, g_clip_b, 3u,
                                           dev->clip_plane_enable, dev->clip_planes, &clipped);
        if (count < 3u)
            return D3D_OK;
    }

    if (!g9d3d_project_to_viewport(clipped, count, &vp7, 1, g_scr_a))
        return D3D_OK;

    if (dev->scissor_test != 0u) {
        count = g9d3d_clip_polygon_2d(g_scr_a, g_scr_b, count,
                                      (double)cx0, (double)cy0, (double)cx1, (double)cy1, &poly);
        if (count < 3u)
            return D3D_OK;
    } else {
        poly = g_scr_a;
    }
    return emit_screen_polygon(dev, st, poly, count, prov_color, prov_fog,
                               cx0, cy0, cx1, cy1, 1);
}

static int compute_xyz_uv(const G9D3D9Device *dev, const G9D3D9TexGen *tg,
                          const G9D3D9XyzVert *v, const BYTE *normal_ptr,
                          float raw_u, float raw_v, float *out_u, float *out_v) {
    double in0 = 0.0, in1 = 0.0, in2 = 0.0;
    int is_3d = 0;

    if (tg->gen == D3DTSS_TCI_PASSTHRU) {
        in0 = (double)raw_u;
        in1 = (double)raw_v;
    } else {
        is_3d = 1;
        if (tg->gen == D3DTSS_TCI_CAMERASPACEPOSITION) {
            float eye[4];
            g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
            if (!g9d3d_float_is_finite(eye[0]) || !g9d3d_float_is_finite(eye[1]) ||
                !g9d3d_float_is_finite(eye[2]) || !g9d3d_float_is_finite(eye[3]))
                return 0;
            if (eye[3] != 1.0f && eye[3] != 0.0f) {
                double invw = 1.0 / (double)eye[3];
                in0 = (double)eye[0] * invw; in1 = (double)eye[1] * invw; in2 = (double)eye[2] * invw;
            } else {
                in0 = (double)eye[0]; in1 = (double)eye[1]; in2 = (double)eye[2];
            }
        } else {
            float normal[3];
            double nc[3];
            unsigned k;
            if (!normal_ptr || !tg->has_cam_normal)
                return 0;
            copy_bytes(normal, normal_ptr, (DWORD)sizeof(normal));
            for (k = 0u; k < 3u; ++k) {
                if (!g9d3d_float_is_finite(normal[k]))
                    return 0;
            }
            for (k = 0u; k < 3u; ++k) {
                nc[k] = (double)normal[0] * tg->cam_normal[0][k] +
                        (double)normal[1] * tg->cam_normal[1][k] +
                        (double)normal[2] * tg->cam_normal[2][k];
            }
            if (tg->gen == D3DTSS_TCI_CAMERASPACENORMAL) {
                if (dev->normalize) {
                    double len = g9d3d_sqrt(nc[0] * nc[0] + nc[1] * nc[1] + nc[2] * nc[2]);
                    if (len > 0.0) { nc[0] /= len; nc[1] /= len; nc[2] /= len; }
                }
                in0 = nc[0]; in1 = nc[1]; in2 = nc[2];
            } else {
                float eye[4];
                double e[3], elen, nlen, dot;
                g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
                if (!g9d3d_float_is_finite(eye[0]) || !g9d3d_float_is_finite(eye[1]) ||
                    !g9d3d_float_is_finite(eye[2]) || !g9d3d_float_is_finite(eye[3]))
                    return 0;
                if (eye[3] != 1.0f && eye[3] != 0.0f) {
                    double invw = 1.0 / (double)eye[3];
                    e[0] = (double)eye[0] * invw; e[1] = (double)eye[1] * invw; e[2] = (double)eye[2] * invw;
                } else {
                    e[0] = (double)eye[0]; e[1] = (double)eye[1]; e[2] = (double)eye[2];
                }
                elen = g9d3d_sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
                if (elen > 0.0) { e[0] /= elen; e[1] /= elen; e[2] /= elen; }
                nlen = g9d3d_sqrt(nc[0] * nc[0] + nc[1] * nc[1] + nc[2] * nc[2]);
                if (nlen > 0.0) { nc[0] /= nlen; nc[1] /= nlen; nc[2] /= nlen; }
                dot = e[0] * nc[0] + e[1] * nc[1] + e[2] * nc[2];
                in0 = e[0] - 2.0 * dot * nc[0];
                in1 = e[1] - 2.0 * dot * nc[1];
                in2 = e[2] - 2.0 * dot * nc[2];
            }
        }
    }

    if (tg->xform == (DWORD)D3DTTFF_COUNT2) {
        const D3DMATRIX *m = &dev->mat_tex0;
        if (!is_3d) {
            *out_u = (float)(in0 * (double)m->_11 + in1 * (double)m->_21 + (double)m->_31);
            *out_v = (float)(in0 * (double)m->_12 + in1 * (double)m->_22 + (double)m->_32);
        } else {
            *out_u = (float)(in0 * (double)m->_11 + in1 * (double)m->_21 +
                             in2 * (double)m->_31 + (double)m->_41);
            *out_v = (float)(in0 * (double)m->_12 + in1 * (double)m->_22 +
                             in2 * (double)m->_32 + (double)m->_42);
        }
    } else {
        *out_u = (float)in0;
        *out_v = (float)in1;
    }
    return 1;
}

static void read_tl_vert(const BYTE *base, UINT stride, DWORD idx,
                         const G9D3DFvfLayout *layout, DWORD uv_idx, G9D3D9TlVert *out) {
    const BYTE *p = base + idx * stride;
    float pos[4], uv[2];
    DWORD color = 0xFFFFFFFFu;

    copy_bytes(pos, p, 16u);
    /* Direct3D 9 screen coordinates place pixel centers at integers (x, y),
     * while G9R1 evaluates pixel centers at (x + 0.5, y + 0.5). */
    out->sx = pos[0] + 0.5f;
    out->sy = pos[1] + 0.5f;
    out->sz = pos[2];
    out->rhw = pos[3];
    out->fog = layout->has_specular ? ((float)p[layout->specular_off + 3u] / 255.0f) : 1.0f;
    if (layout->has_diffuse != 0u)
        copy_bytes(&color, p + layout->diffuse_off, 4u);
    out->color = color;
    if (uv_idx < layout->tex_count) {
        copy_bytes(uv, p + layout->uv_off + uv_idx * 8u, 8u);
        out->tu = uv[0]; out->tv = uv[1];
    } else {
        out->tu = 0.0f; out->tv = 0.0f;
    }
}

static int read_xyz_vert(const G9D3D9Device *dev, const G9D3D9Lighting *lit,
                         const G9D3D9TexGen *tg, const BYTE *base, UINT stride,
                         DWORD idx, const G9D3DFvfLayout *layout, G9D3D9XyzVert *out) {
    const BYTE *p = base + idx * stride;
    float pos[3], uv[2];
    DWORD color = 0xFFFFFFFFu, spec = 0xFF000000u;
    const BYTE *normal_ptr = layout->has_normal ? (p + layout->normal_off) : NULL;

    uv[0] = 0.0f; uv[1] = 0.0f;
    copy_bytes(pos, p, 12u);
    if (layout->has_diffuse != 0u)
        copy_bytes(&color, p + layout->diffuse_off, 4u);
    if (layout->has_specular != 0u)
        copy_bytes(&spec, p + layout->specular_off, 4u);
    if (tg && tg->gen == D3DTSS_TCI_PASSTHRU && tg->idx < layout->tex_count)
        copy_bytes(uv, p + layout->uv_off + tg->idx * 8u, 8u);

    out->x = pos[0]; out->y = pos[1]; out->z = pos[2];
    out->color = color; out->specular = spec;
    out->fog = layout->has_specular ? ((float)((spec >> 24) & 0xFFu) / 255.0f) : 1.0f;

    if (tg) {
        if (!compute_xyz_uv(dev, tg, out, normal_ptr, uv[0], uv[1], &out->tu, &out->tv))
            return 0;
    } else {
        out->tu = 0.0f; out->tv = 0.0f;
    }

    if (!lit)
        return 1;
    return shade_xyz_vert(lit, normal_ptr, layout->has_diffuse != 0u,
                          layout->has_specular != 0u, out);
}

static int validate_uv(float u, float v) {
    return g9d3d_float_is_finite(u) && g9d3d_float_is_finite(v) &&
           u >= -G9D3D9_UV_LIMIT && u <= G9D3D9_UV_LIMIT &&
           v >= -G9D3D9_UV_LIMIT && v <= G9D3D9_UV_LIMIT;
}

static int validate_tl_vert(const G9D3D9TlVert *v, DWORD check_uv) {
    if (!g9d3d_float_is_finite(v->sx) || !g9d3d_float_is_finite(v->sy) ||
        !g9d3d_float_is_finite(v->sz) || !g9d3d_float_is_finite(v->rhw))
        return 0;
    if (v->sx < -G9D3D_COORD_LIMIT || v->sx > G9D3D_COORD_LIMIT ||
        v->sy < -G9D3D_COORD_LIMIT || v->sy > G9D3D_COORD_LIMIT ||
        v->sz < 0.0f || v->sz > 1.0f || v->rhw < 0.0f)
        return 0;
    if (check_uv && !validate_uv(v->tu, v->tv))
        return 0;
    return 1;
}

static int validate_xyz_vert(const G9D3D9Device *dev, const G9D3D9XyzVert *v, DWORD check_uv) {
    float clip[4];
    if (!g9d3d_float_is_finite(v->x) || !g9d3d_float_is_finite(v->y) || !g9d3d_float_is_finite(v->z))
        return 0;
    g9d3d_mat_transform_xyz(&dev->mat_wvp, v->x, v->y, v->z, clip);
    if (!g9d3d_float_is_finite(clip[0]) || !g9d3d_float_is_finite(clip[1]) ||
        !g9d3d_float_is_finite(clip[2]) || !g9d3d_float_is_finite(clip[3]))
        return 0;
    if (check_uv && !validate_uv(v->tu, v->tv))
        return 0;
    return 1;
}

static int read_index_val(const void *indices, D3DFORMAT idx_fmt, DWORD pos, INT base_vtx,
                          DWORD max_verts, DWORD *out_idx) {
    DWORD raw;
    INT signed_idx;
    if (!indices) {
        raw = pos;
    } else if (idx_fmt == D3DFMT_INDEX16) {
        raw = (DWORD)((const WORD *)indices)[pos];
    } else {
        raw = ((const DWORD *)indices)[pos];
    }
    if (raw > 0x7FFFFFFFu)
        return 0;
    signed_idx = (INT)raw + base_vtx;
    if (signed_idx < 0 || (DWORD)signed_idx >= max_verts)
        return 0;
    *out_idx = (DWORD)signed_idx;
    return 1;
}

static HRESULT draw_triangles(G9D3D9Device *dev, D3DPRIMITIVETYPE prim_type,
                              UINT prim_count, const BYTE *vdata, UINT vstride,
                              DWORD max_verts, const void *indices, D3DFORMAT idx_fmt,
                              INT base_vtx) {
    G9D3DFvfLayout layout;
    G9D3D9DrawState state;
    G9D3D9Lighting prepared;
    const G9D3D9Lighting *lit = NULL;
    G9D3D9TexGen tg;
    const G9D3D9TexGen *tg_ptr = NULL;
    DWORD elem_count, uv_idx, check_uv, i;
    HRESULT hr;

    if (dev->in_scene == 0u)
        return D3DERR_INVALIDCALL;
    if (!vdata || prim_count == 0u || prim_count > G9D3D9_MAX_PRIMS)
        return D3DERR_INVALIDCALL;
    if (indices && idx_fmt != D3DFMT_INDEX16 && idx_fmt != D3DFMT_INDEX32)
        return D3DERR_INVALIDCALL;

    switch (prim_type) {
    case D3DPT_TRIANGLELIST:
        elem_count = prim_count * 3u;
        break;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN:
        elem_count = prim_count + 2u;
        break;
    case D3DPT_POINTLIST:
    case D3DPT_LINELIST:
    case D3DPT_LINESTRIP:
        return D3DERR_NOTAVAILABLE;
    default:
        return D3DERR_INVALIDCALL;
    }

    if (elem_count > G9D3D9_MAX_INDICES)
        return D3DERR_INVALIDCALL;
    if (!decode_d3d9_fvf(dev->fvf, &layout))
        return D3DERR_INVALIDCALL;
    if (vstride < layout.stride || vstride > G9D3D9_MAX_STRIDE)
        return D3DERR_INVALIDCALL;

    hr = resolve_draw_state(dev, &state);
    if (FAILED(hr))
        return hr;

    uv_idx = dev->tss_texcoord_index & 0x0000FFFFu;
    zero_bytes(&tg, (DWORD)sizeof(tg));
    tg.gen = dev->tss_texcoord_index & 0xFFFF0000u;
    tg.idx = uv_idx;
    tg.xform = dev->tss_tex_transform;

    if (!layout.is_transformed && dev->lighting != 0u) {
        if (!layout.has_normal)
            return D3DERR_NOTAVAILABLE;
        if (!g9d3d_mat_inv_transpose_3x3(prepared.normal, &dev->mat_world))
            return D3DERR_INVALIDCALL;
        prepared.dev = dev;
        lit = &prepared;
    }

    if (!layout.is_transformed && !ensure_wvp(dev))
        return D3DERR_INVALIDCALL;

    if ((state.g9_flags & G9_TEX) != 0u && !layout.is_transformed) {
        if (tg.gen == D3DTSS_TCI_CAMERASPACENORMAL ||
            tg.gen == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) {
            if (!layout.has_normal)
                return D3DERR_NOTAVAILABLE;
            if (!g9d3d_mat_inv_transpose_3x3(tg.cam_normal, &dev->mat_wv))
                return D3DERR_INVALIDCALL;
            tg.has_cam_normal = 1;
        }
        tg_ptr = &tg;
    }

    check_uv = ((state.g9_flags & G9_TEX) != 0u &&
                (layout.is_transformed
                    ? (uv_idx < layout.tex_count)
                    : (tg.gen != D3DTSS_TCI_PASSTHRU ||
                       tg.xform != (DWORD)D3DTTFF_DISABLE ||
                       uv_idx < layout.tex_count))) ? 1u : 0u;

    /* Atomic pre-validation so invalid inputs never leave partial draws. */
    for (i = 0u; i < elem_count; ++i) {
        DWORD vidx = 0u;
        if (!read_index_val(indices, idx_fmt, i, base_vtx, max_verts, &vidx))
            return D3DERR_INVALIDCALL;
        if (layout.is_transformed) {
            G9D3D9TlVert v;
            read_tl_vert(vdata, vstride, vidx, &layout, uv_idx, &v);
            if (!validate_tl_vert(&v, check_uv))
                return D3DERR_INVALIDCALL;
        } else {
            G9D3D9XyzVert v;
            if (!read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, vidx, &layout, &v) ||
                !validate_xyz_vert(dev, &v, check_uv)) {
                return D3DERR_INVALIDCALL;
            }
        }
    }

    if (state.z_never != 0u)
        return D3D_OK;

    if (layout.is_transformed) {
        if (prim_type == D3DPT_TRIANGLELIST) {
            for (i = 0u; i < elem_count; i += 3u) {
                DWORD i0 = 0u, i1 = 0u, i2 = 0u;
                G9D3D9TlVert v0, v1, v2;
                (void)read_index_val(indices, idx_fmt, i, base_vtx, max_verts, &i0);
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_tl_vert(vdata, vstride, i0, &layout, uv_idx, &v0);
                read_tl_vert(vdata, vstride, i1, &layout, uv_idx, &v1);
                read_tl_vert(vdata, vstride, i2, &layout, uv_idx, &v2);
                hr = submit_tl_triangle(dev, &state, &v0, &v1, &v2, v0.color, v0.fog);
                if (FAILED(hr)) return hr;
            }
        } else if (prim_type == D3DPT_TRIANGLESTRIP) {
            for (i = 0u; i + 2u < elem_count; ++i) {
                DWORD i0 = 0u, i1 = 0u, i2 = 0u;
                G9D3D9TlVert v0, v1, v2;
                (void)read_index_val(indices, idx_fmt, i, base_vtx, max_verts, &i0);
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_tl_vert(vdata, vstride, i0, &layout, uv_idx, &v0);
                if ((i & 1u) == 0u) {
                    read_tl_vert(vdata, vstride, i1, &layout, uv_idx, &v1);
                    read_tl_vert(vdata, vstride, i2, &layout, uv_idx, &v2);
                } else {
                    read_tl_vert(vdata, vstride, i2, &layout, uv_idx, &v1);
                    read_tl_vert(vdata, vstride, i1, &layout, uv_idx, &v2);
                }
                hr = submit_tl_triangle(dev, &state, &v0, &v1, &v2, v0.color, v0.fog);
                if (FAILED(hr)) return hr;
            }
        } else {
            DWORD i0 = 0u;
            G9D3D9TlVert hub;
            (void)read_index_val(indices, idx_fmt, 0u, base_vtx, max_verts, &i0);
            read_tl_vert(vdata, vstride, i0, &layout, uv_idx, &hub);
            for (i = 0u; i + 2u < elem_count; ++i) {
                DWORD i1 = 0u, i2 = 0u;
                G9D3D9TlVert v1, v2;
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_tl_vert(vdata, vstride, i1, &layout, uv_idx, &v1);
                read_tl_vert(vdata, vstride, i2, &layout, uv_idx, &v2);
                hr = submit_tl_triangle(dev, &state, &hub, &v1, &v2, v1.color, v1.fog);
                if (FAILED(hr)) return hr;
            }
        }
    } else {
        if (prim_type == D3DPT_TRIANGLELIST) {
            for (i = 0u; i < elem_count; i += 3u) {
                DWORD i0 = 0u, i1 = 0u, i2 = 0u;
                G9D3D9XyzVert v0, v1, v2;
                (void)read_index_val(indices, idx_fmt, i, base_vtx, max_verts, &i0);
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i0, &layout, &v0);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i1, &layout, &v1);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i2, &layout, &v2);
                hr = submit_xyz_triangle(dev, &state, &v0, &v1, &v2, v0.color, 0);
                if (FAILED(hr)) return hr;
            }
        } else if (prim_type == D3DPT_TRIANGLESTRIP) {
            for (i = 0u; i + 2u < elem_count; ++i) {
                DWORD i0 = 0u, i1 = 0u, i2 = 0u;
                G9D3D9XyzVert v0, v1, v2;
                (void)read_index_val(indices, idx_fmt, i, base_vtx, max_verts, &i0);
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i0, &layout, &v0);
                if ((i & 1u) == 0u) {
                    read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i1, &layout, &v1);
                    read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i2, &layout, &v2);
                } else {
                    read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i2, &layout, &v1);
                    read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i1, &layout, &v2);
                }
                hr = submit_xyz_triangle(dev, &state, &v0, &v1, &v2, v0.color, 0);
                if (FAILED(hr)) return hr;
            }
        } else {
            DWORD i0 = 0u;
            G9D3D9XyzVert hub;
            (void)read_index_val(indices, idx_fmt, 0u, base_vtx, max_verts, &i0);
            read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i0, &layout, &hub);
            for (i = 0u; i + 2u < elem_count; ++i) {
                DWORD i1 = 0u, i2 = 0u;
                G9D3D9XyzVert v1, v2;
                (void)read_index_val(indices, idx_fmt, i + 1u, base_vtx, max_verts, &i1);
                (void)read_index_val(indices, idx_fmt, i + 2u, base_vtx, max_verts, &i2);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i1, &layout, &v1);
                read_xyz_vert(dev, lit, tg_ptr, vdata, vstride, i2, &layout, &v2);
                hr = submit_xyz_triangle(dev, &state, &hub, &v1, &v2, v1.color, 1);
                if (FAILED(hr)) return hr;
            }
        }
    }

    return D3D_OK;
}

static HRESULT clear_subrect(DWORD x0, DWORD y0, DWORD x1, DWORD y1,
                             DWORD flags, D3DCOLOR color, float z) {
    int want_color = ((flags & D3DCLEAR_TARGET) != 0u) ? 1 : 0;
    int want_depth = ((flags & D3DCLEAR_ZBUFFER) != 0u) ? 1 : 0;

    if (x0 >= x1 || y0 >= y1)
        return D3D_OK;
    if (want_color && !want_depth) {
        return g9_blit((unsigned)x0, (unsigned)y0,
                       (unsigned)(x1 - x0), (unsigned)(y1 - y0),
                       opaque_argb(color), NULL, 0u)
            ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
    }
    {
        G9VertexEx t1[3], t2[3];
        unsigned clear_flags = want_color ? (unsigned)G9_ZWRITE : (unsigned)(G9_ZWRITE | G9_BLEND);
        unsigned clear_col = want_color ? opaque_argb(color) : 0x00000000u;
        float fx0 = (float)x0, fy0 = (float)y0, fx1 = (float)x1, fy1 = (float)y1;

        t1[0].x = fx0; t1[0].y = fy0; t1[0].z = z; t1[0].argb = clear_col; t1[0].u = 0.0f; t1[0].v = 0.0f;
        t1[1].x = fx1; t1[1].y = fy0; t1[1].z = z; t1[1].argb = clear_col; t1[1].u = 0.0f; t1[1].v = 0.0f;
        t1[2].x = fx1; t1[2].y = fy1; t1[2].z = z; t1[2].argb = clear_col; t1[2].u = 0.0f; t1[2].v = 0.0f;

        t2[0].x = fx0; t2[0].y = fy0; t2[0].z = z; t2[0].argb = clear_col; t2[0].u = 0.0f; t2[0].v = 0.0f;
        t2[1].x = fx1; t2[1].y = fy1; t2[1].z = z; t2[1].argb = clear_col; t2[1].u = 0.0f; t2[1].v = 0.0f;
        t2[2].x = fx0; t2[2].y = fy1; t2[2].z = z; t2[2].argb = clear_col; t2[2].u = 0.0f; t2[2].v = 0.0f;

        if (!g9_triangle_ex(t1, clear_flags) || !g9_triangle_ex(t2, clear_flags))
            return D3DERR_DRIVERINTERNALERROR;
    }
    return D3D_OK;
}

static int readback_gpu_rect(DWORD x0, DWORD y0, DWORD x1, DWORD y1,
                             unsigned *dst_base, DWORD dst_pitch_pixels) {
    DWORD x, y;
    for (y = y0; y < y1; ++y) {
        unsigned *row = dst_base + y * dst_pitch_pixels;
        for (x = x0; x < x1; ++x) {
            unsigned px = 0u;
            if (!g9_read((unsigned)x, (unsigned)y, &px))
                return 0;
            row[x] = px;
        }
    }
    return 1;
}

static int upload_gpu_rect_tiled(DWORD x0, DWORD y0, DWORD w, DWORD h,
                                 const unsigned *src_top_left, DWORD pitch_pixels) {
    DWORD ty, tx;
    for (ty = 0u; ty < h; ty += G9_TILE) {
        DWORD th = h - ty;
        if (th > G9_TILE) th = G9_TILE;
        for (tx = 0u; tx < w; tx += G9_TILE) {
            DWORD tw = w - tx;
            if (tw > G9_TILE) tw = G9_TILE;
            if (!g9_blit((unsigned)(x0 + tx), (unsigned)(y0 + ty),
                         (unsigned)tw, (unsigned)th, 0u,
                         src_top_left + ty * pitch_pixels + tx,
                         (unsigned)pitch_pixels)) {
                return 0;
            }
        }
    }
    return 1;
}

static HRESULT present_device_impl(G9D3D9Device *dev, const RECT *src_rect,
                                   const RECT *dst_rect, HWND wnd_override,
                                   const RGNDATA *dirty_region) {
    HWND target_wnd;
    HDC hdc;

    if (dirty_region != NULL)
        return D3DERR_INVALIDCALL;

    if (!dev->pp.Windowed) {
        if (src_rect != NULL || dst_rect != NULL)
            return D3DERR_INVALIDCALL;
        return g9_present(NULL, 0, 0) ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
    }

    target_wnd = wnd_override ? wnd_override : dev->device_wnd;
    if (!target_wnd || !IsWindow(target_wnd))
        return D3DERR_INVALIDCALL;

    hdc = GetDC(target_wnd);
    if (!hdc)
        return D3DERR_DRIVERINTERNALERROR;

    if (!src_rect && !dst_rect) {
        int ok = g9_present(hdc, 0, 0);
        ReleaseDC(target_wnd, hdc);
        return ok ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
    }

    /* Subrect or scaled presentation: read live GPU pixels and StretchDIBits. */
    {
        RECT sr, dr;
        RECT cli;
        unsigned *buf;
        BITMAPINFO bmi;
        int ok;

        if (src_rect) {
            if (!validate_lock_rect(dev->width, dev->height, src_rect, &sr)) {
                ReleaseDC(target_wnd, hdc);
                return D3DERR_INVALIDCALL;
            }
        } else {
            sr.left = 0; sr.top = 0; sr.right = (LONG)dev->width; sr.bottom = (LONG)dev->height;
        }

        if (dst_rect) {
            dr = *dst_rect;
            if (dr.right <= dr.left || dr.bottom <= dr.top) {
                ReleaseDC(target_wnd, hdc);
                return D3DERR_INVALIDCALL;
            }
        } else {
            if (!GetClientRect(target_wnd, &cli) || cli.right <= cli.left || cli.bottom <= cli.top) {
                dr.left = 0; dr.top = 0; dr.right = (LONG)dev->width; dr.bottom = (LONG)dev->height;
            } else {
                dr = cli;
            }
        }

        buf = (unsigned *)d3d9_alloc((SIZE_T)dev->width * (SIZE_T)dev->height * 4u);
        if (!buf) {
            ReleaseDC(target_wnd, hdc);
            return E_OUTOFMEMORY;
        }
        if (!readback_gpu_rect(0u, 0u, dev->width, dev->height, buf, dev->width)) {
            d3d9_free(buf);
            ReleaseDC(target_wnd, hdc);
            return D3DERR_DRIVERINTERNALERROR;
        }
        zero_bytes(&bmi, (DWORD)sizeof(bmi));
        bmi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = (LONG)dev->width;
        bmi.bmiHeader.biHeight = -(LONG)dev->height;
        bmi.bmiHeader.biPlanes = 1u;
        bmi.bmiHeader.biBitCount = 32u;
        bmi.bmiHeader.biCompression = BI_RGB;
        ok = (StretchDIBits(hdc,
                            (int)dr.left, (int)dr.top,
                            (int)(dr.right - dr.left), (int)(dr.bottom - dr.top),
                            (int)sr.left, (int)(dev->height - (DWORD)sr.bottom),
                            (int)(sr.right - sr.left), (int)(sr.bottom - sr.top),
                            buf, &bmi, DIB_RGB_COLORS, SRCCOPY) > 0) ? 1 : 0;
        d3d9_free(buf);
        ReleaseDC(target_wnd, hdc);
        return ok ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
    }
}

/* =========================================================================
 * IDirect3DSurface9 implementation (17 slots)
 * ========================================================================= */

static G9D3D9Surface *surf_from_iface(IDirect3DSurface9 *iface) {
    if (!iface || iface->lpVtbl != &g_surf_vtbl)
        return NULL;
    return (G9D3D9Surface *)iface;
}

static ULONG STDMETHODCALLTYPE dev_AddRef(IDirect3DDevice9 *This);
static ULONG STDMETHODCALLTYPE dev_Release(IDirect3DDevice9 *This);
static ULONG STDMETHODCALLTYPE tex_AddRef(IDirect3DTexture9 *This);
static ULONG STDMETHODCALLTYPE tex_Release(IDirect3DTexture9 *This);
static ULONG STDMETHODCALLTYPE d3d9_AddRef(IDirect3D9 *This);
static ULONG STDMETHODCALLTYPE d3d9_Release(IDirect3D9 *This);

static HRESULT STDMETHODCALLTYPE surf_QueryInterface(IDirect3DSurface9 *This, REFIID riid, void **ppv) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!s || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) ||
        guid_eq(riid, &g_iid_idirect3dresource9) ||
        guid_eq(riid, &g_iid_idirect3dsurface9)) {
        This->lpVtbl->AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE surf_AddRef(IDirect3DSurface9 *This) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!s) return 0u;
    if (s->kind == SURF_BACKBUFFER || s->kind == SURF_DEPTH)
        return dev_AddRef(&s->dev->iface);
    if (s->kind == SURF_TEXLEVEL)
        return tex_AddRef(&s->owner_tex->iface);
    return atomic_add_u32(&s->refcount, 1);
}

static ULONG STDMETHODCALLTYPE surf_Release(IDirect3DSurface9 *This) {
    G9D3D9Surface *s = surf_from_iface(This);
    ULONG rem;
    if (!s) return 0u;
    if (s->kind == SURF_BACKBUFFER || s->kind == SURF_DEPTH)
        return dev_Release(&s->dev->iface);
    if (s->kind == SURF_TEXLEVEL)
        return tex_Release(&s->owner_tex->iface);
    rem = atomic_add_u32(&s->refcount, -1);
    if (rem == 0u) {
        d3d9_free(s->bits);
        s->bits = NULL;
        s->iface.lpVtbl = NULL;
        d3d9_free(s);
    }
    return rem;
}

static HRESULT STDMETHODCALLTYPE surf_GetDevice(IDirect3DSurface9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!s || !s->dev || s->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&s->dev->iface);
    *ppDev = &s->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_SetPrivateData(IDirect3DSurface9 *This, REFGUID g, const void *d, DWORD sz, DWORD f) {
    (void)This; (void)g; (void)d; (void)sz; (void)f;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE surf_GetPrivateData(IDirect3DSurface9 *This, REFGUID g, void *d, DWORD *sz) {
    (void)This; (void)g; (void)d; (void)sz;
    return D3DERR_NOTFOUND;
}
static HRESULT STDMETHODCALLTYPE surf_FreePrivateData(IDirect3DSurface9 *This, REFGUID g) {
    (void)This; (void)g;
    return D3DERR_NOTFOUND;
}
static DWORD STDMETHODCALLTYPE surf_SetPriority(IDirect3DSurface9 *This, DWORD pri) {
    G9D3D9Surface *s = surf_from_iface(This);
    DWORD old;
    if (!s) return 0u;
    old = s->priority;
    s->priority = pri;
    return old;
}
static DWORD STDMETHODCALLTYPE surf_GetPriority(IDirect3DSurface9 *This) {
    G9D3D9Surface *s = surf_from_iface(This);
    return s ? s->priority : 0u;
}
static void STDMETHODCALLTYPE surf_PreLoad(IDirect3DSurface9 *This) { (void)This; }
static D3DRESOURCETYPE STDMETHODCALLTYPE surf_GetType(IDirect3DSurface9 *This) {
    (void)This;
    return D3DRTYPE_SURFACE;
}

static HRESULT STDMETHODCALLTYPE surf_GetContainer(IDirect3DSurface9 *This, REFIID riid, void **ppCont) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!ppCont) return E_POINTER;
    *ppCont = NULL;
    if (!s || !riid) return D3DERR_INVALIDCALL;
    if (s->kind == SURF_TEXLEVEL && s->owner_tex)
        return s->owner_tex->iface.lpVtbl->QueryInterface(&s->owner_tex->iface, riid, ppCont);
    if (s->kind == SURF_BACKBUFFER && s->dev && s->dev->active)
        return s->dev->swapchain.iface.lpVtbl->QueryInterface(&s->dev->swapchain.iface, riid, ppCont);
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE surf_GetDesc(IDirect3DSurface9 *This, D3DSURFACE_DESC *pDesc) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!s || !pDesc) return D3DERR_INVALIDCALL;
    *pDesc = s->desc;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_LockRect(IDirect3DSurface9 *This, D3DLOCKED_RECT *lr,
                                               const RECT *rect, DWORD flags) {
    G9D3D9Surface *s = surf_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK | D3DLOCK_NOOVERWRITE |
                                  D3DLOCK_DISCARD | D3DLOCK_DONOTWAIT | D3DLOCK_NO_DIRTY_UPDATE);
    RECT r;
    UINT bpp;

    if (!s || !lr || (flags & ~allowed) != 0u)
        return D3DERR_INVALIDCALL;
    if (s->locked != 0u)
        return D3DERR_INVALIDCALL;
    if (s->kind == SURF_DEPTH)
        return D3DERR_INVALIDCALL;
    if (s->kind == SURF_TEXLEVEL && s->owner_tex &&
        s->owner_tex->pool == D3DPOOL_DEFAULT &&
        (s->owner_tex->usage & D3DUSAGE_DYNAMIC) == 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (s->kind == SURF_BACKBUFFER) {
        if (!s->dev || s->dev->active == 0u ||
            (s->dev->pp.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) == 0u) {
            return D3DERR_INVALIDCALL;
        }
    }
    if (!validate_lock_rect(s->desc.Width, s->desc.Height, rect, &r))
        return D3DERR_INVALIDCALL;

    bpp = fmt_bpp(s->desc.Format);
    if (bpp == 0u)
        return D3DERR_INVALIDCALL;

    if (s->kind == SURF_BACKBUFFER) {
        if (!s->bits) {
            s->pitch = s->desc.Width * 4u;
            s->bits = (BYTE *)d3d9_alloc((SIZE_T)s->pitch * (SIZE_T)s->desc.Height);
            if (!s->bits)
                return E_OUTOFMEMORY;
        }
        if (!readback_gpu_rect((DWORD)r.left, (DWORD)r.top, (DWORD)r.right, (DWORD)r.bottom,
                               (unsigned *)s->bits, s->desc.Width)) {
            return D3DERR_DRIVERINTERNALERROR;
        }
    } else if (!s->bits) {
        return D3DERR_INVALIDCALL;
    }

    s->locked = 1u;
    s->lock_flags = flags;
    s->lock_rect = r;
    lr->Pitch = (INT)s->pitch;
    lr->pBits = s->bits + (UINT)r.top * s->pitch + (UINT)r.left * bpp;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_UnlockRect(IDirect3DSurface9 *This) {
    G9D3D9Surface *s = surf_from_iface(This);
    if (!s || s->locked == 0u)
        return D3DERR_INVALIDCALL;
    s->locked = 0u;

    if (s->kind == SURF_BACKBUFFER && (s->lock_flags & D3DLOCK_READONLY) == 0u) {
        DWORD x0 = (DWORD)s->lock_rect.left;
        DWORD y0 = (DWORD)s->lock_rect.top;
        DWORD w = (DWORD)(s->lock_rect.right - s->lock_rect.left);
        DWORD h = (DWORD)(s->lock_rect.bottom - s->lock_rect.top);
        const unsigned *src = (const unsigned *)s->bits + y0 * s->desc.Width + x0;
        if (!upload_gpu_rect_tiled(x0, y0, w, h, src, s->desc.Width))
            return D3DERR_DRIVERINTERNALERROR;
    } else if (s->kind == SURF_TEXLEVEL && s->owner_tex &&
               (s->lock_flags & D3DLOCK_READONLY) == 0u) {
        s->owner_tex->gen++;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE surf_GetDC(IDirect3DSurface9 *This, HDC *phdc) {
    (void)This;
    if (phdc) *phdc = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE surf_ReleaseDC(IDirect3DSurface9 *This, HDC hdc) {
    (void)This; (void)hdc;
    return D3DERR_NOTAVAILABLE;
}

static const IDirect3DSurface9Vtbl g_surf_vtbl = {
    surf_QueryInterface, surf_AddRef, surf_Release,
    surf_GetDevice, surf_SetPrivateData, surf_GetPrivateData, surf_FreePrivateData,
    surf_SetPriority, surf_GetPriority, surf_PreLoad, surf_GetType,
    surf_GetContainer, surf_GetDesc, surf_LockRect, surf_UnlockRect,
    surf_GetDC, surf_ReleaseDC
};

/* =========================================================================
 * IDirect3DTexture9 implementation (22 slots)
 * ========================================================================= */

static G9D3D9Texture *tex_from_iface(IDirect3DTexture9 *iface) {
    if (!iface || iface->lpVtbl != &g_tex_vtbl)
        return NULL;
    return (G9D3D9Texture *)iface;
}

static HRESULT STDMETHODCALLTYPE tex_QueryInterface(IDirect3DTexture9 *This, REFIID riid, void **ppv) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!t || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) ||
        guid_eq(riid, &g_iid_idirect3dresource9) ||
        guid_eq(riid, &g_iid_idirect3dbasetexture9) ||
        guid_eq(riid, &g_iid_idirect3dtexture9)) {
        tex_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE tex_AddRef(IDirect3DTexture9 *This) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!t) return 0u;
    return atomic_add_u32(&t->refcount, 1);
}

static ULONG STDMETHODCALLTYPE tex_Release(IDirect3DTexture9 *This) {
    G9D3D9Texture *t = tex_from_iface(This);
    ULONG rem;
    if (!t) return 0u;
    rem = atomic_add_u32(&t->refcount, -1);
    if (rem == 0u) {
        UINT i;
        if (t->dev && t->dev->tex0_uploaded_ptr == t) {
            t->dev->tex0_uploaded_ptr = NULL;
            t->dev->tex0_uploaded_gen = 0u;
        }
        for (i = 0u; i < t->levels; ++i) {
            d3d9_free(t->mip_bits[i]);
            t->mip_bits[i] = NULL;
            t->level_surfs[i].iface.lpVtbl = NULL;
        }
        t->iface.lpVtbl = NULL;
        d3d9_free(t);
    }
    return rem;
}

static HRESULT STDMETHODCALLTYPE tex_GetDevice(IDirect3DTexture9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!t || !t->dev || t->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&t->dev->iface);
    *ppDev = &t->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE tex_SetPrivateData(IDirect3DTexture9 *This, REFGUID g, const void *d, DWORD sz, DWORD f) {
    (void)This; (void)g; (void)d; (void)sz; (void)f;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE tex_GetPrivateData(IDirect3DTexture9 *This, REFGUID g, void *d, DWORD *sz) {
    (void)This; (void)g; (void)d; (void)sz;
    return D3DERR_NOTFOUND;
}
static HRESULT STDMETHODCALLTYPE tex_FreePrivateData(IDirect3DTexture9 *This, REFGUID g) {
    (void)This; (void)g;
    return D3DERR_NOTFOUND;
}
static DWORD STDMETHODCALLTYPE tex_SetPriority(IDirect3DTexture9 *This, DWORD pri) {
    G9D3D9Texture *t = tex_from_iface(This);
    DWORD old;
    if (!t) return 0u;
    old = t->priority;
    t->priority = pri;
    return old;
}
static DWORD STDMETHODCALLTYPE tex_GetPriority(IDirect3DTexture9 *This) {
    G9D3D9Texture *t = tex_from_iface(This);
    return t ? t->priority : 0u;
}
static void STDMETHODCALLTYPE tex_PreLoad(IDirect3DTexture9 *This) { (void)This; }
static D3DRESOURCETYPE STDMETHODCALLTYPE tex_GetType(IDirect3DTexture9 *This) {
    (void)This;
    return D3DRTYPE_TEXTURE;
}
static DWORD STDMETHODCALLTYPE tex_SetLOD(IDirect3DTexture9 *This, DWORD lod) {
    G9D3D9Texture *t = tex_from_iface(This);
    DWORD old;
    if (!t) return 0u;
    old = t->lod;
    t->lod = (lod < t->levels) ? lod : (t->levels - 1u);
    return old;
}
static DWORD STDMETHODCALLTYPE tex_GetLOD(IDirect3DTexture9 *This) {
    G9D3D9Texture *t = tex_from_iface(This);
    return t ? t->lod : 0u;
}
static DWORD STDMETHODCALLTYPE tex_GetLevelCount(IDirect3DTexture9 *This) {
    G9D3D9Texture *t = tex_from_iface(This);
    return t ? (DWORD)t->levels : 0u;
}
static HRESULT STDMETHODCALLTYPE tex_SetAutoGenFilterType(IDirect3DTexture9 *This, D3DTEXTUREFILTERTYPE f) {
    (void)This; (void)f;
    return D3DERR_INVALIDCALL;
}
static D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE tex_GetAutoGenFilterType(IDirect3DTexture9 *This) {
    (void)This;
    return D3DTEXF_NONE;
}
static void STDMETHODCALLTYPE tex_GenerateMipSubLevels(IDirect3DTexture9 *This) { (void)This; }

static HRESULT STDMETHODCALLTYPE tex_GetLevelDesc(IDirect3DTexture9 *This, UINT level, D3DSURFACE_DESC *pDesc) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!t || !pDesc || level >= t->levels)
        return D3DERR_INVALIDCALL;
    *pDesc = t->level_surfs[level].desc;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE tex_GetSurfaceLevel(IDirect3DTexture9 *This, UINT level, IDirect3DSurface9 **ppSurf) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!ppSurf) return D3DERR_INVALIDCALL;
    *ppSurf = NULL;
    if (!t || level >= t->levels)
        return D3DERR_INVALIDCALL;
    tex_AddRef(This);
    *ppSurf = &t->level_surfs[level].iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE tex_LockRect(IDirect3DTexture9 *This, UINT level,
                                              D3DLOCKED_RECT *lr, const RECT *rect, DWORD flags) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!t || level >= t->levels)
        return D3DERR_INVALIDCALL;
    return surf_LockRect(&t->level_surfs[level].iface, lr, rect, flags);
}

static HRESULT STDMETHODCALLTYPE tex_UnlockRect(IDirect3DTexture9 *This, UINT level) {
    G9D3D9Texture *t = tex_from_iface(This);
    if (!t || level >= t->levels)
        return D3DERR_INVALIDCALL;
    return surf_UnlockRect(&t->level_surfs[level].iface);
}

static HRESULT STDMETHODCALLTYPE tex_AddDirtyRect(IDirect3DTexture9 *This, const RECT *dirty) {
    G9D3D9Texture *t = tex_from_iface(This);
    RECT r;
    if (!t) return D3DERR_INVALIDCALL;
    if (!validate_lock_rect(t->width, t->height, dirty, &r))
        return D3DERR_INVALIDCALL;
    t->gen++;
    return D3D_OK;
}

static const IDirect3DTexture9Vtbl g_tex_vtbl = {
    tex_QueryInterface, tex_AddRef, tex_Release,
    tex_GetDevice, tex_SetPrivateData, tex_GetPrivateData, tex_FreePrivateData,
    tex_SetPriority, tex_GetPriority, tex_PreLoad, tex_GetType,
    tex_SetLOD, tex_GetLOD, tex_GetLevelCount,
    tex_SetAutoGenFilterType, tex_GetAutoGenFilterType, tex_GenerateMipSubLevels,
    tex_GetLevelDesc, tex_GetSurfaceLevel, tex_LockRect, tex_UnlockRect, tex_AddDirtyRect
};

/* =========================================================================
 * IDirect3DVertexBuffer9 & IDirect3DIndexBuffer9 (14 slots each)
 * ========================================================================= */

static G9D3D9VertexBuffer *vb_from_iface(IDirect3DVertexBuffer9 *iface) {
    if (!iface || iface->lpVtbl != &g_vb_vtbl) return NULL;
    return (G9D3D9VertexBuffer *)iface;
}

static HRESULT STDMETHODCALLTYPE vb_QueryInterface(IDirect3DVertexBuffer9 *This, REFIID riid, void **ppv) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!vb || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) ||
        guid_eq(riid, &g_iid_idirect3dresource9) ||
        guid_eq(riid, &g_iid_idirect3dvertexbuffer9)) {
        This->lpVtbl->AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE vb_AddRef(IDirect3DVertexBuffer9 *This) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    return vb ? atomic_add_u32(&vb->refcount, 1) : 0u;
}
static ULONG STDMETHODCALLTYPE vb_Release(IDirect3DVertexBuffer9 *This) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    ULONG rem;
    if (!vb) return 0u;
    rem = atomic_add_u32(&vb->refcount, -1);
    if (rem == 0u) {
        d3d9_free(vb->data);
        vb->data = NULL;
        vb->iface.lpVtbl = NULL;
        d3d9_free(vb);
    }
    return rem;
}
static HRESULT STDMETHODCALLTYPE vb_GetDevice(IDirect3DVertexBuffer9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!vb || !vb->dev || vb->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&vb->dev->iface);
    *ppDev = &vb->dev->iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE vb_SetPrivateData(IDirect3DVertexBuffer9 *This, REFGUID g, const void *d, DWORD sz, DWORD f) {
    (void)This; (void)g; (void)d; (void)sz; (void)f; return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE vb_GetPrivateData(IDirect3DVertexBuffer9 *This, REFGUID g, void *d, DWORD *sz) {
    (void)This; (void)g; (void)d; (void)sz; return D3DERR_NOTFOUND;
}
static HRESULT STDMETHODCALLTYPE vb_FreePrivateData(IDirect3DVertexBuffer9 *This, REFGUID g) {
    (void)This; (void)g; return D3DERR_NOTFOUND;
}
static DWORD STDMETHODCALLTYPE vb_SetPriority(IDirect3DVertexBuffer9 *This, DWORD pri) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    DWORD old;
    if (!vb) return 0u;
    old = vb->priority; vb->priority = pri; return old;
}
static DWORD STDMETHODCALLTYPE vb_GetPriority(IDirect3DVertexBuffer9 *This) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    return vb ? vb->priority : 0u;
}
static void STDMETHODCALLTYPE vb_PreLoad(IDirect3DVertexBuffer9 *This) { (void)This; }
static D3DRESOURCETYPE STDMETHODCALLTYPE vb_GetType(IDirect3DVertexBuffer9 *This) {
    (void)This; return D3DRTYPE_VERTEXBUFFER;
}
static HRESULT STDMETHODCALLTYPE vb_Lock(IDirect3DVertexBuffer9 *This, UINT off, UINT sz, void **ppb, DWORD flags) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK | D3DLOCK_NOOVERWRITE |
                                  D3DLOCK_DISCARD | D3DLOCK_DONOTWAIT);
    if (!vb || !ppb || (flags & ~allowed) != 0u || vb->locked != 0u)
        return D3DERR_INVALIDCALL;
    if (off > vb->desc.Size || sz > vb->desc.Size - off)
        return D3DERR_INVALIDCALL;
    if (off == 0u && sz == 0u)
        sz = vb->desc.Size;
    vb->locked = 1u;
    *ppb = vb->data + off;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE vb_Unlock(IDirect3DVertexBuffer9 *This) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    if (!vb || vb->locked == 0u) return D3DERR_INVALIDCALL;
    vb->locked = 0u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE vb_GetDesc(IDirect3DVertexBuffer9 *This, D3DVERTEXBUFFER_DESC *pDesc) {
    G9D3D9VertexBuffer *vb = vb_from_iface(This);
    if (!vb || !pDesc) return D3DERR_INVALIDCALL;
    *pDesc = vb->desc;
    return D3D_OK;
}

static const IDirect3DVertexBuffer9Vtbl g_vb_vtbl = {
    vb_QueryInterface, vb_AddRef, vb_Release,
    vb_GetDevice, vb_SetPrivateData, vb_GetPrivateData, vb_FreePrivateData,
    vb_SetPriority, vb_GetPriority, vb_PreLoad, vb_GetType,
    vb_Lock, vb_Unlock, vb_GetDesc
};

static G9D3D9IndexBuffer *ib_from_iface(IDirect3DIndexBuffer9 *iface) {
    if (!iface || iface->lpVtbl != &g_ib_vtbl) return NULL;
    return (G9D3D9IndexBuffer *)iface;
}

static HRESULT STDMETHODCALLTYPE ib_QueryInterface(IDirect3DIndexBuffer9 *This, REFIID riid, void **ppv) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!ib || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) ||
        guid_eq(riid, &g_iid_idirect3dresource9) ||
        guid_eq(riid, &g_iid_idirect3dindexbuffer9)) {
        This->lpVtbl->AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE ib_AddRef(IDirect3DIndexBuffer9 *This) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    return ib ? atomic_add_u32(&ib->refcount, 1) : 0u;
}
static ULONG STDMETHODCALLTYPE ib_Release(IDirect3DIndexBuffer9 *This) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    ULONG rem;
    if (!ib) return 0u;
    rem = atomic_add_u32(&ib->refcount, -1);
    if (rem == 0u) {
        d3d9_free(ib->data);
        ib->data = NULL;
        ib->iface.lpVtbl = NULL;
        d3d9_free(ib);
    }
    return rem;
}
static HRESULT STDMETHODCALLTYPE ib_GetDevice(IDirect3DIndexBuffer9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!ib || !ib->dev || ib->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&ib->dev->iface);
    *ppDev = &ib->dev->iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE ib_SetPrivateData(IDirect3DIndexBuffer9 *This, REFGUID g, const void *d, DWORD sz, DWORD f) {
    (void)This; (void)g; (void)d; (void)sz; (void)f; return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE ib_GetPrivateData(IDirect3DIndexBuffer9 *This, REFGUID g, void *d, DWORD *sz) {
    (void)This; (void)g; (void)d; (void)sz; return D3DERR_NOTFOUND;
}
static HRESULT STDMETHODCALLTYPE ib_FreePrivateData(IDirect3DIndexBuffer9 *This, REFGUID g) {
    (void)This; (void)g; return D3DERR_NOTFOUND;
}
static DWORD STDMETHODCALLTYPE ib_SetPriority(IDirect3DIndexBuffer9 *This, DWORD pri) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    DWORD old;
    if (!ib) return 0u;
    old = ib->priority; ib->priority = pri; return old;
}
static DWORD STDMETHODCALLTYPE ib_GetPriority(IDirect3DIndexBuffer9 *This) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    return ib ? ib->priority : 0u;
}
static void STDMETHODCALLTYPE ib_PreLoad(IDirect3DIndexBuffer9 *This) { (void)This; }
static D3DRESOURCETYPE STDMETHODCALLTYPE ib_GetType(IDirect3DIndexBuffer9 *This) {
    (void)This; return D3DRTYPE_INDEXBUFFER;
}
static HRESULT STDMETHODCALLTYPE ib_Lock(IDirect3DIndexBuffer9 *This, UINT off, UINT sz, void **ppb, DWORD flags) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    const DWORD allowed = (DWORD)(D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK | D3DLOCK_NOOVERWRITE |
                                  D3DLOCK_DISCARD | D3DLOCK_DONOTWAIT);
    if (!ib || !ppb || (flags & ~allowed) != 0u || ib->locked != 0u)
        return D3DERR_INVALIDCALL;
    if (off > ib->desc.Size || sz > ib->desc.Size - off)
        return D3DERR_INVALIDCALL;
    if (off == 0u && sz == 0u)
        sz = ib->desc.Size;
    ib->locked = 1u;
    *ppb = ib->data + off;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE ib_Unlock(IDirect3DIndexBuffer9 *This) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    if (!ib || ib->locked == 0u) return D3DERR_INVALIDCALL;
    ib->locked = 0u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE ib_GetDesc(IDirect3DIndexBuffer9 *This, D3DINDEXBUFFER_DESC *pDesc) {
    G9D3D9IndexBuffer *ib = ib_from_iface(This);
    if (!ib || !pDesc) return D3DERR_INVALIDCALL;
    *pDesc = ib->desc;
    return D3D_OK;
}

static const IDirect3DIndexBuffer9Vtbl g_ib_vtbl = {
    ib_QueryInterface, ib_AddRef, ib_Release,
    ib_GetDevice, ib_SetPrivateData, ib_GetPrivateData, ib_FreePrivateData,
    ib_SetPriority, ib_GetPriority, ib_PreLoad, ib_GetType,
    ib_Lock, ib_Unlock, ib_GetDesc
};

/* =========================================================================
 * IDirect3DPixelShader9 implementation (5 slots)
 * ========================================================================= */

static G9D3D9PixelShader *ps_from_iface(IDirect3DPixelShader9 *iface) {
    if (!iface || iface->lpVtbl != &g_ps_vtbl)
        return NULL;
    return (G9D3D9PixelShader *)iface;
}

static HRESULT STDMETHODCALLTYPE ps_QueryInterface(IDirect3DPixelShader9 *This, REFIID riid, void **ppv) {
    G9D3D9PixelShader *ps = ps_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!ps || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) || guid_eq(riid, &g_iid_idirect3dpixelshader9)) {
        This->lpVtbl->AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ps_AddRef(IDirect3DPixelShader9 *This) {
    G9D3D9PixelShader *ps = ps_from_iface(This);
    return ps ? atomic_add_u32(&ps->refcount, 1) : 0u;
}

static ULONG STDMETHODCALLTYPE ps_Release(IDirect3DPixelShader9 *This) {
    G9D3D9PixelShader *ps = ps_from_iface(This);
    ULONG rem;
    if (!ps) return 0u;
    rem = atomic_add_u32(&ps->refcount, -1);
    if (rem == 0u) {
        d3d9_free(ps->bytecode);
        ps->bytecode = NULL;
        ps->bytecode_bytes = 0u;
        ps->iface.lpVtbl = NULL;
        d3d9_free(ps);
    }
    return rem;
}

static HRESULT STDMETHODCALLTYPE ps_GetDevice(IDirect3DPixelShader9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9PixelShader *ps = ps_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!ps || !ps->dev || ps->dev->active == 0u || ps->dev->gen != ps->dev_gen)
        return D3DERR_INVALIDCALL;
    dev_AddRef(&ps->dev->iface);
    *ppDev = &ps->dev->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE ps_GetFunction(IDirect3DPixelShader9 *This, void *pData, UINT *pSizeOfData) {
    G9D3D9PixelShader *ps = ps_from_iface(This);
    if (!ps || !pSizeOfData || !ps->bytecode || ps->bytecode_bytes == 0u)
        return D3DERR_INVALIDCALL;
    if (pData == NULL) {
        *pSizeOfData = ps->bytecode_bytes;
        return D3D_OK;
    }
    if (*pSizeOfData < ps->bytecode_bytes) {
        *pSizeOfData = ps->bytecode_bytes;
        return D3DERR_MOREDATA;
    }
    copy_bytes(pData, ps->bytecode, (DWORD)ps->bytecode_bytes);
    *pSizeOfData = ps->bytecode_bytes;
    return D3D_OK;
}

static const IDirect3DPixelShader9Vtbl g_ps_vtbl = {
    ps_QueryInterface, ps_AddRef, ps_Release,
    ps_GetDevice, ps_GetFunction
};

/* =========================================================================
 * IDirect3DSwapChain9 implementation (10 slots)
 * ========================================================================= */

static G9D3D9SwapChain *sc_from_iface(IDirect3DSwapChain9 *iface) {
    if (!iface || iface->lpVtbl != &g_sc_vtbl) return NULL;
    return (G9D3D9SwapChain *)iface;
}

static HRESULT STDMETHODCALLTYPE sc_QueryInterface(IDirect3DSwapChain9 *This, REFIID riid, void **ppv) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!sc || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) || guid_eq(riid, &g_iid_idirect3dswapchain9)) {
        dev_AddRef(&sc->dev->iface);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE sc_AddRef(IDirect3DSwapChain9 *This) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    return (sc && sc->dev) ? dev_AddRef(&sc->dev->iface) : 0u;
}
static ULONG STDMETHODCALLTYPE sc_Release(IDirect3DSwapChain9 *This) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    return (sc && sc->dev) ? dev_Release(&sc->dev->iface) : 0u;
}
static HRESULT STDMETHODCALLTYPE sc_Present(IDirect3DSwapChain9 *This, const RECT *sr, const RECT *dr,
                                            HWND wnd, const RGNDATA *dirty, DWORD flags) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    (void)flags;
    if (!sc || !sc->dev || sc->dev->active == 0u) return D3DERR_INVALIDCALL;
    return present_device_impl(sc->dev, sr, dr, wnd, dirty);
}
static HRESULT STDMETHODCALLTYPE sc_GetFrontBufferData(IDirect3DSwapChain9 *This, IDirect3DSurface9 *dst) {
    (void)This; (void)dst;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE sc_GetBackBuffer(IDirect3DSwapChain9 *This, UINT idx,
                                                  D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **ppSurf) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    if (!ppSurf) return D3DERR_INVALIDCALL;
    *ppSurf = NULL;
    if (!sc || !sc->dev || sc->dev->active == 0u) return D3DERR_INVALIDCALL;
    if (idx != 0u || type != D3DBACKBUFFER_TYPE_MONO) return D3DERR_INVALIDCALL;
    dev_AddRef(&sc->dev->iface);
    *ppSurf = &sc->dev->backbuffer.iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE sc_GetRasterStatus(IDirect3DSwapChain9 *This, D3DRASTER_STATUS *st) {
    (void)This; (void)st;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE sc_GetDisplayMode(IDirect3DSwapChain9 *This, D3DDISPLAYMODE *mode) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    int sx, sy;
    if (!sc || !sc->dev || sc->dev->active == 0u || !mode) return D3DERR_INVALIDCALL;
    sx = GetSystemMetrics(SM_CXSCREEN);
    sy = GetSystemMetrics(SM_CYSCREEN);
    mode->Width = (sx > 0) ? (UINT)sx : 640u;
    mode->Height = (sy > 0) ? (UINT)sy : 480u;
    mode->RefreshRate = live_refresh_rate();
    mode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE sc_GetDevice(IDirect3DSwapChain9 *This, IDirect3DDevice9 **ppDev) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!sc || !sc->dev || sc->dev->active == 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(&sc->dev->iface);
    *ppDev = &sc->dev->iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE sc_GetPresentParameters(IDirect3DSwapChain9 *This, D3DPRESENT_PARAMETERS *pp) {
    G9D3D9SwapChain *sc = sc_from_iface(This);
    if (!sc || !sc->dev || sc->dev->active == 0u || !pp) return D3DERR_INVALIDCALL;
    *pp = sc->dev->pp;
    return D3D_OK;
}

static const IDirect3DSwapChain9Vtbl g_sc_vtbl = {
    sc_QueryInterface, sc_AddRef, sc_Release,
    sc_Present, sc_GetFrontBufferData, sc_GetBackBuffer, sc_GetRasterStatus,
    sc_GetDisplayMode, sc_GetDevice, sc_GetPresentParameters
};

/* =========================================================================
 * Device state initialization & validation helpers
 * ========================================================================= */

static HRESULT validate_present_params(HWND focus_wnd, D3DPRESENT_PARAMETERS *pp,
                                       HWND *out_wnd, DWORD *out_w, DWORD *out_h,
                                       D3DFORMAT *out_fmt) {
    const DWORD allowed_flags = (DWORD)(D3DPRESENTFLAG_LOCKABLE_BACKBUFFER |
                                        D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL |
                                        D3DPRESENTFLAG_DEVICECLIP);
    HWND wnd;
    DWORD w, h;
    D3DFORMAT fmt;

    if (!pp) return D3DERR_INVALIDCALL;
    if ((pp->Flags & ~allowed_flags) != 0u)
        return D3DERR_INVALIDCALL;
    if (pp->MultiSampleType != D3DMULTISAMPLE_NONE || pp->MultiSampleQuality != 0u)
        return D3DERR_NOTAVAILABLE;
    if (pp->SwapEffect != D3DSWAPEFFECT_DISCARD &&
        pp->SwapEffect != D3DSWAPEFFECT_FLIP &&
        pp->SwapEffect != D3DSWAPEFFECT_COPY) {
        return D3DERR_INVALIDCALL;
    }
    if (pp->BackBufferCount > 1u)
        return D3DERR_INVALIDCALL;
    if (pp->EnableAutoDepthStencil != 0 && pp->AutoDepthStencilFormat != D3DFMT_D16)
        return D3DERR_NOTAVAILABLE;

    wnd = pp->hDeviceWindow ? pp->hDeviceWindow : focus_wnd;
    if (!wnd)
        return D3DERR_INVALIDCALL;

    w = pp->BackBufferWidth;
    h = pp->BackBufferHeight;
    if (pp->Windowed && (w == 0u || h == 0u)) {
        RECT rc;
        if (!GetClientRect(wnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top)
            return D3DERR_INVALIDCALL;
        if (w == 0u) w = (DWORD)(rc.right - rc.left);
        if (h == 0u) h = (DWORD)(rc.bottom - rc.top);
    }
    if (w == 0u || h == 0u || w > G9_MAX_W || h > G9_MAX_H)
        return D3DERR_INVALIDCALL;

    fmt = pp->BackBufferFormat;
    if (fmt == D3DFMT_UNKNOWN && pp->Windowed)
        fmt = D3DFMT_X8R8G8B8;
    if (!fmt_is_supported_rt(fmt))
        return D3DERR_NOTAVAILABLE;

    pp->BackBufferWidth = w;
    pp->BackBufferHeight = h;
    pp->BackBufferFormat = fmt;
    if (pp->BackBufferCount == 0u)
        pp->BackBufferCount = 1u;

    *out_wnd = wnd;
    *out_w = w;
    *out_h = h;
    *out_fmt = fmt;
    return D3D_OK;
}

static void init_device_default_state(G9D3D9Device *dev, HWND wnd, DWORD w, DWORD h,
                                      D3DFORMAT bb_fmt, const D3DPRESENT_PARAMETERS *pp) {
    dev->in_scene = 0u;
    dev->pp = *pp;
    dev->device_wnd = wnd;
    dev->width = w;
    dev->height = h;
    dev->bb_format = bb_fmt;
    dev->has_depth = pp->EnableAutoDepthStencil ? 1u : 0u;
    dev->depth_attached = dev->has_depth;

    dev->swapchain.iface.lpVtbl = &g_sc_vtbl;
    dev->swapchain.dev = dev;

    zero_bytes(&dev->backbuffer, (DWORD)sizeof(dev->backbuffer));
    dev->backbuffer.iface.lpVtbl = &g_surf_vtbl;
    dev->backbuffer.kind = SURF_BACKBUFFER;
    dev->backbuffer.dev = dev;
    dev->backbuffer.desc.Format = bb_fmt;
    dev->backbuffer.desc.Type = D3DRTYPE_SURFACE;
    dev->backbuffer.desc.Usage = D3DUSAGE_RENDERTARGET;
    dev->backbuffer.desc.Pool = D3DPOOL_DEFAULT;
    dev->backbuffer.desc.MultiSampleType = D3DMULTISAMPLE_NONE;
    dev->backbuffer.desc.Width = w;
    dev->backbuffer.desc.Height = h;

    zero_bytes(&dev->depth_stencil, (DWORD)sizeof(dev->depth_stencil));
    dev->depth_stencil.iface.lpVtbl = &g_surf_vtbl;
    dev->depth_stencil.kind = SURF_DEPTH;
    dev->depth_stencil.dev = dev;
    dev->depth_stencil.desc.Format = D3DFMT_D16;
    dev->depth_stencil.desc.Type = D3DRTYPE_SURFACE;
    dev->depth_stencil.desc.Usage = D3DUSAGE_DEPTHSTENCIL;
    dev->depth_stencil.desc.Pool = D3DPOOL_DEFAULT;
    dev->depth_stencil.desc.MultiSampleType = D3DMULTISAMPLE_NONE;
    dev->depth_stencil.desc.Width = w;
    dev->depth_stencil.desc.Height = h;

    dev->viewport.X = 0u; dev->viewport.Y = 0u;
    dev->viewport.Width = w; dev->viewport.Height = h;
    dev->viewport.MinZ = 0.0f; dev->viewport.MaxZ = 1.0f;

    dev->scissor_rect.left = 0; dev->scissor_rect.top = 0;
    dev->scissor_rect.right = (LONG)w; dev->scissor_rect.bottom = (LONG)h;
    dev->scissor_test = 0u;

    g9d3d_mat_identity(&dev->mat_world);
    g9d3d_mat_identity(&dev->mat_view);
    g9d3d_mat_identity(&dev->mat_proj);
    g9d3d_mat_identity(&dev->mat_tex0);
    g9d3d_mat_identity(&dev->mat_wv);
    g9d3d_mat_identity(&dev->mat_wvp);
    dev->wvp_dirty = 0u;

    dev->cull_mode = D3DCULL_CCW;
    dev->shade_mode = D3DSHADE_GOURAUD;
    dev->fill_mode = D3DFILL_SOLID;
    dev->z_enable = dev->has_depth ? D3DZB_TRUE : D3DZB_FALSE;
    dev->z_write_enable = 1u;
    dev->z_func = D3DCMP_LESSEQUAL;
    dev->depth_bias = 0.0f;
    dev->alpha_blend_enable = 0u;
    dev->src_blend = D3DBLEND_ONE;
    dev->dest_blend = D3DBLEND_ZERO;
    dev->blend_op = D3DBLENDOP_ADD;
    dev->alpha_test = 0u;
    dev->alpha_ref = 0u;
    dev->alpha_func = D3DCMP_ALWAYS;
    dev->clipping = 1u;
    dev->clip_plane_enable = 0u;
    zero_bytes(dev->clip_planes, (DWORD)sizeof(dev->clip_planes));

    dev->lighting = 1u;
    dev->ambient = 0u;
    dev->normalize = 0u;
    dev->color_vertex = 1u;
    dev->diffuse_source = D3DMCS_COLOR1;
    dev->ambient_source = D3DMCS_MATERIAL;
    dev->emissive_source = D3DMCS_MATERIAL;
    zero_bytes(&dev->material, (DWORD)sizeof(dev->material));
    zero_bytes(dev->lights, (DWORD)sizeof(dev->lights));
    dev->light_defined = 0u;
    dev->light_enabled = 0u;

    dev->fog_enable = 0u;
    dev->fog_color = 0u;
    dev->fog_vertex_mode = D3DFOG_NONE;
    dev->range_fog = 0u;
    dev->fog_start = 0.0f;
    dev->fog_end = 1.0f;
    dev->fog_density = 1.0f;

    dev->texture_factor = 0xFFFFFFFFu;
    dev->tss_colorop = D3DTOP_MODULATE;
    dev->tss_colorarg1 = D3DTA_TEXTURE;
    dev->tss_colorarg2 = D3DTA_CURRENT;
    dev->tss_alphaop = D3DTOP_SELECTARG1;
    dev->tss_alphaarg1 = D3DTA_TEXTURE;
    dev->tss_alphaarg2 = D3DTA_CURRENT;
    dev->tss_texcoord_index = 0u;
    dev->tss_tex_transform = D3DTTFF_DISABLE;

    dev->samp_address_u = D3DTADDRESS_WRAP;
    dev->samp_address_v = D3DTADDRESS_WRAP;
    dev->samp_address_w = D3DTADDRESS_WRAP;
    dev->samp_magfilter = D3DTEXF_POINT;
    dev->samp_minfilter = D3DTEXF_POINT;
    dev->samp_mipfilter = D3DTEXF_NONE;
    dev->samp_max_mip_level = 0u;
    dev->samp_mip_lod_bias = 0.0f;

    dev->tex0 = NULL;
    dev->tex0_uploaded_ptr = NULL;
    dev->tex0_uploaded_gen = 0u;
    dev->tex0_has_alpha = 0u;
    dev->tex0_levels = 0u;
    dev->tex0_gpu_level = 0u;
    dev->fvf = 0u;
    dev->vb0 = NULL;
    dev->vb0_offset = 0u;
    dev->vb0_stride = 0u;
    dev->ib = NULL;
    dev->pixel_shader = NULL;
}

static void unbind_device_resources(G9D3D9Device *dev) {
    if (dev->tex0) {
        G9D3D9Texture *t = dev->tex0;
        dev->tex0 = NULL;
        tex_Release(&t->iface);
    }
    if (dev->vb0) {
        G9D3D9VertexBuffer *vb = dev->vb0;
        dev->vb0 = NULL;
        vb_Release(&vb->iface);
    }
    if (dev->ib) {
        G9D3D9IndexBuffer *ib = dev->ib;
        dev->ib = NULL;
        ib_Release(&ib->iface);
    }
    if (dev->pixel_shader) {
        G9D3D9PixelShader *ps = dev->pixel_shader;
        dev->pixel_shader = NULL;
        ps_Release(&ps->iface);
    }
    dev->tex0_uploaded_ptr = NULL;
    dev->tex0_uploaded_gen = 0u;
    d3d9_free(dev->backbuffer.bits);
    dev->backbuffer.bits = NULL;
}

/* =========================================================================
 * IDirect3DDevice9 implementation (119 slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dev_QueryInterface(IDirect3DDevice9 *This, REFIID riid, void **ppv) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!dev || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) || guid_eq(riid, &g_iid_idirect3ddevice9)) {
        dev_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dev_AddRef(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    return dev ? atomic_add_u32(&dev->refcount, 1) : 0u;
}

static ULONG STDMETHODCALLTYPE dev_Release(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    ULONG rem;
    if (!dev) return 0u;
    rem = atomic_add_u32(&dev->refcount, -1);
    if (rem == 0u) {
        G9D3D9Object *parent = dev->parent;
        unbind_device_resources(dev);
        dev->parent = NULL;
        dev->in_scene = 0u;
        dev->active = 0u;
        g9_end();
        if (parent)
            d3d9_Release(&parent->iface);
    }
    return rem;
}

static HRESULT STDMETHODCALLTYPE dev_TestCooperativeLevel(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    return dev ? D3D_OK : D3DERR_INVALIDCALL;
}
static UINT STDMETHODCALLTYPE dev_GetAvailableTextureMem(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    return dev ? G9D3D9_AVAIL_TEX_MEM : 0u;
}
static HRESULT STDMETHODCALLTYPE dev_EvictManagedResources(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    dev->tex0_uploaded_ptr = NULL;
    dev->tex0_uploaded_gen = 0u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetDirect3D(IDirect3DDevice9 *This, IDirect3D9 **ppD3D9) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppD3D9) return D3DERR_INVALIDCALL;
    *ppD3D9 = NULL;
    if (!dev || !dev->parent) return D3DERR_INVALIDCALL;
    d3d9_AddRef(&dev->parent->iface);
    *ppD3D9 = &dev->parent->iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetDeviceCaps(IDirect3DDevice9 *This, D3DCAPS9 *pCaps) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !pCaps) return D3DERR_INVALIDCALL;
    fill_device_caps(pCaps);
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetDisplayMode(IDirect3DDevice9 *This, UINT sc_idx, D3DDISPLAYMODE *mode) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || sc_idx != 0u || !mode) return D3DERR_INVALIDCALL;
    return sc_GetDisplayMode(&dev->swapchain.iface, mode);
}
static HRESULT STDMETHODCALLTYPE dev_GetCreationParameters(IDirect3DDevice9 *This, D3DDEVICE_CREATION_PARAMETERS *p) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !p) return D3DERR_INVALIDCALL;
    *p = dev->creation;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetCursorProperties(IDirect3DDevice9 *This, UINT x, UINT y, IDirect3DSurface9 *bmp) {
    (void)This; (void)x; (void)y; (void)bmp;
    return D3DERR_NOTAVAILABLE;
}
static void STDMETHODCALLTYPE dev_SetCursorPosition(IDirect3DDevice9 *This, int x, int y, DWORD flags) {
    (void)This; (void)x; (void)y; (void)flags;
}
static WINBOOL STDMETHODCALLTYPE dev_ShowCursor(IDirect3DDevice9 *This, WINBOOL show) {
    (void)This; (void)show;
    return FALSE;
}
static HRESULT STDMETHODCALLTYPE dev_CreateAdditionalSwapChain(IDirect3DDevice9 *This, D3DPRESENT_PARAMETERS *pp, IDirect3DSwapChain9 **out) {
    (void)This; (void)pp;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetSwapChain(IDirect3DDevice9 *This, UINT idx, IDirect3DSwapChain9 **ppSC) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppSC) return D3DERR_INVALIDCALL;
    *ppSC = NULL;
    if (!dev || idx != 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(This);
    *ppSC = &dev->swapchain.iface;
    return D3D_OK;
}
static UINT STDMETHODCALLTYPE dev_GetNumberOfSwapChains(IDirect3DDevice9 *This) {
    return dev_from_iface(This) ? 1u : 0u;
}

static HRESULT STDMETHODCALLTYPE dev_Reset(IDirect3DDevice9 *This, D3DPRESENT_PARAMETERS *pp) {
    G9D3D9Device *dev = dev_from_iface(This);
    HWND wnd = NULL;
    DWORD w = 0u, h = 0u;
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    HRESULT hr;

    if (!dev || !pp) return D3DERR_INVALIDCALL;
    if (dev->in_scene != 0u || dev->backbuffer.locked != 0u)
        return D3DERR_INVALIDCALL;

    hr = validate_present_params(dev->creation.hFocusWindow, pp, &wnd, &w, &h, &fmt);
    if (FAILED(hr))
        return hr;

    unbind_device_resources(dev);
    g9_end();
    if (!g9_begin((unsigned)w, (unsigned)h)) {
        dev->active = 0u;
        return D3DERR_DEVICELOST;
    }

    init_device_default_state(dev, wnd, w, h, fmt, pp);
    (void)g9_clear(0xFF000000u);
    (void)g9_depth_clear(1.0f);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_Present(IDirect3DDevice9 *This, const RECT *sr, const RECT *dr,
                                             HWND wnd, const RGNDATA *dirty) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    return present_device_impl(dev, sr, dr, wnd, dirty);
}

static HRESULT STDMETHODCALLTYPE dev_GetBackBuffer(IDirect3DDevice9 *This, UINT sc_idx, UINT bb_idx,
                                                   D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **ppSurf) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppSurf) return D3DERR_INVALIDCALL;
    *ppSurf = NULL;
    if (!dev || sc_idx != 0u) return D3DERR_INVALIDCALL;
    return sc_GetBackBuffer(&dev->swapchain.iface, bb_idx, type, ppSurf);
}
static HRESULT STDMETHODCALLTYPE dev_GetRasterStatus(IDirect3DDevice9 *This, UINT sc_idx, D3DRASTER_STATUS *st) {
    (void)This; (void)sc_idx; (void)st;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetDialogBoxMode(IDirect3DDevice9 *This, WINBOOL en) {
    (void)This;
    return en ? D3DERR_NOTAVAILABLE : D3D_OK;
}
static void STDMETHODCALLTYPE dev_SetGammaRamp(IDirect3DDevice9 *This, UINT sc_idx, DWORD f, const D3DGAMMARAMP *r) {
    (void)This; (void)sc_idx; (void)f; (void)r;
}
static void STDMETHODCALLTYPE dev_GetGammaRamp(IDirect3DDevice9 *This, UINT sc_idx, D3DGAMMARAMP *r) {
    (void)This; (void)sc_idx; (void)r;
}

static HRESULT STDMETHODCALLTYPE dev_CreateTexture(IDirect3DDevice9 *This, UINT w, UINT h, UINT levels,
                                                   DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                   IDirect3DTexture9 **ppTex, HANDLE *shared) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Texture *tex;
    UINT max_lvls, actual_lvls, bpp, cw, ch, i;

    if (!ppTex) return D3DERR_INVALIDCALL;
    *ppTex = NULL;
    if (!dev || shared != NULL)
        return D3DERR_INVALIDCALL;
    if (w == 0u || h == 0u || w > G9D3D9_MAX_TEX_DIM || h > G9D3D9_MAX_TEX_DIM)
        return D3DERR_INVALIDCALL;
    if (!fmt_is_supported_tex(fmt))
        return D3DERR_NOTAVAILABLE;
    if (pool != D3DPOOL_DEFAULT && pool != D3DPOOL_MANAGED &&
        pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_SCRATCH) {
        return D3DERR_INVALIDCALL;
    }
    if ((usage & ~(DWORD)D3DUSAGE_DYNAMIC) != 0u)
        return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_DYNAMIC) != 0u && pool == D3DPOOL_MANAGED)
        return D3DERR_INVALIDCALL;

    max_lvls = compute_max_mip_levels(w, h);
    actual_lvls = (levels == 0u || levels > max_lvls) ? max_lvls : levels;
    bpp = fmt_bpp(fmt);

    tex = (G9D3D9Texture *)d3d9_alloc(sizeof(G9D3D9Texture));
    if (!tex)
        return E_OUTOFMEMORY;

    tex->iface.lpVtbl = &g_tex_vtbl;
    tex->refcount = 1;
    tex->dev = dev;
    tex->width = w;
    tex->height = h;
    tex->levels = actual_lvls;
    tex->usage = usage;
    tex->format = fmt;
    tex->pool = pool;
    tex->gen = 1u;

    cw = w;
    ch = h;
    for (i = 0u; i < actual_lvls; ++i) {
        UINT pitch = (cw * bpp + 3u) & ~3u;
        BYTE *buf = (BYTE *)d3d9_alloc((SIZE_T)pitch * (SIZE_T)ch);
        if (!buf) {
            UINT j;
            for (j = 0u; j < i; ++j)
                d3d9_free(tex->mip_bits[j]);
            d3d9_free(tex);
            return E_OUTOFMEMORY;
        }
        tex->mip_w[i] = cw;
        tex->mip_h[i] = ch;
        tex->mip_pitch[i] = pitch;
        tex->mip_bits[i] = buf;

        tex->level_surfs[i].iface.lpVtbl = &g_surf_vtbl;
        tex->level_surfs[i].kind = SURF_TEXLEVEL;
        tex->level_surfs[i].dev = dev;
        tex->level_surfs[i].owner_tex = tex;
        tex->level_surfs[i].level = i;
        tex->level_surfs[i].desc.Format = fmt;
        tex->level_surfs[i].desc.Type = D3DRTYPE_SURFACE;
        tex->level_surfs[i].desc.Usage = usage;
        tex->level_surfs[i].desc.Pool = pool;
        tex->level_surfs[i].desc.MultiSampleType = D3DMULTISAMPLE_NONE;
        tex->level_surfs[i].desc.Width = cw;
        tex->level_surfs[i].desc.Height = ch;
        tex->level_surfs[i].bits = buf;
        tex->level_surfs[i].pitch = pitch;

        if (cw > 1u) cw >>= 1;
        if (ch > 1u) ch >>= 1;
    }

    *ppTex = &tex->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateVolumeTexture(IDirect3DDevice9 *This, UINT w, UINT h, UINT d, UINT l,
                                                         DWORD u, D3DFORMAT f, D3DPOOL p,
                                                         IDirect3DVolumeTexture9 **out, HANDLE *sh) {
    (void)This; (void)w; (void)h; (void)d; (void)l; (void)u; (void)f; (void)p; (void)sh;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_CreateCubeTexture(IDirect3DDevice9 *This, UINT e, UINT l, DWORD u,
                                                       D3DFORMAT f, D3DPOOL p,
                                                       IDirect3DCubeTexture9 **out, HANDLE *sh) {
    (void)This; (void)e; (void)l; (void)u; (void)f; (void)p; (void)sh;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_CreateVertexBuffer(IDirect3DDevice9 *This, UINT len, DWORD usage,
                                                        DWORD fvf, D3DPOOL pool,
                                                        IDirect3DVertexBuffer9 **ppVB, HANDLE *shared) {
    G9D3D9Device *dev = dev_from_iface(This);
    const DWORD allowed = (DWORD)(D3DUSAGE_WRITEONLY | D3DUSAGE_SOFTWAREPROCESSING |
                                  D3DUSAGE_DONOTCLIP | D3DUSAGE_DYNAMIC);
    G9D3D9VertexBuffer *vb;
    BYTE *data;

    if (!ppVB) return D3DERR_INVALIDCALL;
    *ppVB = NULL;
    if (!dev || shared != NULL || len == 0u || len > (16u * 1024u * 1024u))
        return D3DERR_INVALIDCALL;
    if ((usage & ~allowed) != 0u)
        return D3DERR_NOTAVAILABLE;
    if (pool != D3DPOOL_DEFAULT && pool != D3DPOOL_MANAGED && pool != D3DPOOL_SYSTEMMEM)
        return D3DERR_INVALIDCALL;
    if (fvf != 0u) {
        G9D3DFvfLayout tmp;
        if (!decode_d3d9_fvf(fvf, &tmp))
            return D3DERR_INVALIDCALL;
    }

    vb = (G9D3D9VertexBuffer *)d3d9_alloc(sizeof(G9D3D9VertexBuffer));
    data = (BYTE *)d3d9_alloc(len);
    if (!vb || !data) {
        d3d9_free(data);
        d3d9_free(vb);
        return E_OUTOFMEMORY;
    }
    vb->iface.lpVtbl = &g_vb_vtbl;
    vb->refcount = 1;
    vb->dev = dev;
    vb->desc.Format = D3DFMT_VERTEXDATA;
    vb->desc.Type = D3DRTYPE_VERTEXBUFFER;
    vb->desc.Usage = usage;
    vb->desc.Pool = pool;
    vb->desc.Size = len;
    vb->desc.FVF = fvf;
    vb->data = data;
    *ppVB = &vb->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateIndexBuffer(IDirect3DDevice9 *This, UINT len, DWORD usage,
                                                       D3DFORMAT fmt, D3DPOOL pool,
                                                       IDirect3DIndexBuffer9 **ppIB, HANDLE *shared) {
    G9D3D9Device *dev = dev_from_iface(This);
    const DWORD allowed = (DWORD)(D3DUSAGE_WRITEONLY | D3DUSAGE_SOFTWAREPROCESSING |
                                  D3DUSAGE_DONOTCLIP | D3DUSAGE_DYNAMIC);
    G9D3D9IndexBuffer *ib;
    BYTE *data;

    if (!ppIB) return D3DERR_INVALIDCALL;
    *ppIB = NULL;
    if (!dev || shared != NULL || len == 0u || len > (16u * 1024u * 1024u))
        return D3DERR_INVALIDCALL;
    if ((usage & ~allowed) != 0u)
        return D3DERR_NOTAVAILABLE;
    if (fmt != D3DFMT_INDEX16 && fmt != D3DFMT_INDEX32)
        return D3DERR_INVALIDCALL;
    if (pool != D3DPOOL_DEFAULT && pool != D3DPOOL_MANAGED && pool != D3DPOOL_SYSTEMMEM)
        return D3DERR_INVALIDCALL;

    ib = (G9D3D9IndexBuffer *)d3d9_alloc(sizeof(G9D3D9IndexBuffer));
    data = (BYTE *)d3d9_alloc(len);
    if (!ib || !data) {
        d3d9_free(data);
        d3d9_free(ib);
        return E_OUTOFMEMORY;
    }
    ib->iface.lpVtbl = &g_ib_vtbl;
    ib->refcount = 1;
    ib->dev = dev;
    ib->desc.Format = fmt;
    ib->desc.Type = D3DRTYPE_INDEXBUFFER;
    ib->desc.Usage = usage;
    ib->desc.Pool = pool;
    ib->desc.Size = len;
    ib->data = data;
    *ppIB = &ib->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreateRenderTarget(IDirect3DDevice9 *This, UINT w, UINT h, D3DFORMAT f,
                                                        D3DMULTISAMPLE_TYPE ms, DWORD mq, WINBOOL lockable,
                                                        IDirect3DSurface9 **out, HANDLE *sh) {
    (void)This; (void)w; (void)h; (void)f; (void)ms; (void)mq; (void)lockable; (void)sh;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_CreateDepthStencilSurface(IDirect3DDevice9 *This, UINT w, UINT h, D3DFORMAT f,
                                                               D3DMULTISAMPLE_TYPE ms, DWORD mq, WINBOOL disc,
                                                               IDirect3DSurface9 **out, HANDLE *sh) {
    (void)This; (void)w; (void)h; (void)f; (void)ms; (void)mq; (void)disc; (void)sh;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_UpdateSurface(IDirect3DDevice9 *This, IDirect3DSurface9 *src_i,
                                                   const RECT *src_rc, IDirect3DSurface9 *dst_i,
                                                   const POINT *dst_pt) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Surface *src = surf_from_iface(src_i);
    G9D3D9Surface *dst = surf_from_iface(dst_i);
    RECT sr;
    UINT dx, dy, cw, ch, bpp, y;

    if (!dev || !src || !dst) return D3DERR_INVALIDCALL;
    if (src->dev != dev || dst->dev != dev) return D3DERR_INVALIDCALL;
    if (src->desc.Pool != D3DPOOL_SYSTEMMEM || dst->desc.Pool != D3DPOOL_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (src->desc.Format != dst->desc.Format || src->locked || dst->locked)
        return D3DERR_INVALIDCALL;
    if (!validate_lock_rect(src->desc.Width, src->desc.Height, src_rc, &sr))
        return D3DERR_INVALIDCALL;

    cw = (UINT)(sr.right - sr.left);
    ch = (UINT)(sr.bottom - sr.top);
    dx = dst_pt ? (UINT)dst_pt->x : 0u;
    dy = dst_pt ? (UINT)dst_pt->y : 0u;
    if ((dst_pt && (dst_pt->x < 0 || dst_pt->y < 0)) ||
        dx > dst->desc.Width || dy > dst->desc.Height ||
        cw > dst->desc.Width - dx || ch > dst->desc.Height - dy) {
        return D3DERR_INVALIDCALL;
    }

    bpp = fmt_bpp(src->desc.Format);
    if (bpp == 0u || !src->bits)
        return D3DERR_INVALIDCALL;

    if (dst->kind == SURF_BACKBUFFER) {
        if (bpp != 4u) return D3DERR_INVALIDCALL;
        if (!upload_gpu_rect_tiled(dx, dy, cw, ch,
                                   (const unsigned *)(src->bits + (UINT)sr.top * src->pitch + (UINT)sr.left * 4u),
                                   src->pitch / 4u)) {
            return D3DERR_DRIVERINTERNALERROR;
        }
        return D3D_OK;
    }

    if (!dst->bits)
        return D3DERR_INVALIDCALL;
    for (y = 0u; y < ch; ++y) {
        copy_bytes(dst->bits + (dy + y) * dst->pitch + dx * bpp,
                   src->bits + ((UINT)sr.top + y) * src->pitch + (UINT)sr.left * bpp,
                   cw * bpp);
    }
    if (dst->kind == SURF_TEXLEVEL && dst->owner_tex)
        dst->owner_tex->gen++;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_UpdateTexture(IDirect3DDevice9 *This, IDirect3DBaseTexture9 *src_i,
                                                   IDirect3DBaseTexture9 *dst_i) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Texture *src = tex_from_iface((IDirect3DTexture9 *)src_i);
    G9D3D9Texture *dst = tex_from_iface((IDirect3DTexture9 *)dst_i);
    UINT i, bpp;

    if (!dev || !src || !dst) return D3DERR_INVALIDCALL;
    if (src->dev != dev || dst->dev != dev) return D3DERR_INVALIDCALL;
    if (src->pool != D3DPOOL_SYSTEMMEM || dst->pool != D3DPOOL_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (src->format != dst->format || src->width != dst->width || src->height != dst->height)
        return D3DERR_INVALIDCALL;
    if (src->levels < dst->levels)
        return D3DERR_INVALIDCALL;

    bpp = fmt_bpp(src->format);
    for (i = 0u; i < dst->levels; ++i) {
        UINT y;
        if (src->level_surfs[i].locked || dst->level_surfs[i].locked)
            return D3DERR_INVALIDCALL;
        for (y = 0u; y < dst->mip_h[i]; ++y) {
            copy_bytes(dst->mip_bits[i] + y * dst->mip_pitch[i],
                       src->mip_bits[i] + y * src->mip_pitch[i],
                       dst->mip_w[i] * bpp);
        }
    }
    dst->gen++;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderTargetData(IDirect3DDevice9 *This,
                                                         IDirect3DSurface9 *rt_i,
                                                         IDirect3DSurface9 *dst_i) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Surface *rt = surf_from_iface(rt_i);
    G9D3D9Surface *dst = surf_from_iface(dst_i);

    if (!dev || !rt || !dst) return D3DERR_INVALIDCALL;
    if (rt != &dev->backbuffer || dst->dev != dev)
        return D3DERR_INVALIDCALL;
    if (dst->kind != SURF_OFFSCREEN || dst->desc.Pool != D3DPOOL_SYSTEMMEM)
        return D3DERR_INVALIDCALL;
    if (dst->desc.Width != dev->width || dst->desc.Height != dev->height ||
        dst->desc.Format != dev->bb_format || dst->locked || !dst->bits) {
        return D3DERR_INVALIDCALL;
    }

    if (!readback_gpu_rect(0u, 0u, dev->width, dev->height,
                           (unsigned *)dst->bits, dst->pitch / 4u)) {
        return D3DERR_DRIVERINTERNALERROR;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetFrontBufferData(IDirect3DDevice9 *This, UINT sc_idx, IDirect3DSurface9 *dst) {
    (void)This; (void)sc_idx; (void)dst;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_StretchRect(IDirect3DDevice9 *This, IDirect3DSurface9 *s, const RECT *sr,
                                                 IDirect3DSurface9 *d, const RECT *dr, D3DTEXTUREFILTERTYPE f) {
    (void)This; (void)s; (void)sr; (void)d; (void)dr; (void)f;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_ColorFill(IDirect3DDevice9 *This, IDirect3DSurface9 *surf_i,
                                               const RECT *rect, D3DCOLOR color) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Surface *s = surf_from_iface(surf_i);
    RECT r;

    if (!dev || !s || s->dev != dev || s->locked)
        return D3DERR_INVALIDCALL;
    if (s->desc.Pool != D3DPOOL_DEFAULT || s->kind != SURF_BACKBUFFER)
        return D3DERR_INVALIDCALL;
    if (!validate_lock_rect(s->desc.Width, s->desc.Height, rect, &r))
        return D3DERR_INVALIDCALL;
    return g9_blit((unsigned)r.left, (unsigned)r.top,
                   (unsigned)(r.right - r.left), (unsigned)(r.bottom - r.top),
                   opaque_argb(color), NULL, 0u)
        ? D3D_OK : D3DERR_DRIVERINTERNALERROR;
}

static HRESULT STDMETHODCALLTYPE dev_CreateOffscreenPlainSurface(IDirect3DDevice9 *This, UINT w, UINT h,
                                                                 D3DFORMAT fmt, D3DPOOL pool,
                                                                 IDirect3DSurface9 **ppSurf, HANDLE *shared) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Surface *s;
    UINT bpp, pitch;
    BYTE *bits;

    if (!ppSurf) return D3DERR_INVALIDCALL;
    *ppSurf = NULL;
    if (!dev || shared != NULL || w == 0u || h == 0u || w > G9_MAX_W || h > G9_MAX_H)
        return D3DERR_INVALIDCALL;
    if (!fmt_is_supported_tex(fmt))
        return D3DERR_NOTAVAILABLE;
    if (pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_SCRATCH && pool != D3DPOOL_DEFAULT)
        return D3DERR_INVALIDCALL;

    bpp = fmt_bpp(fmt);
    pitch = (w * bpp + 3u) & ~3u;
    s = (G9D3D9Surface *)d3d9_alloc(sizeof(G9D3D9Surface));
    bits = (BYTE *)d3d9_alloc((SIZE_T)pitch * (SIZE_T)h);
    if (!s || !bits) {
        d3d9_free(bits);
        d3d9_free(s);
        return E_OUTOFMEMORY;
    }

    s->iface.lpVtbl = &g_surf_vtbl;
    s->refcount = 1;
    s->kind = SURF_OFFSCREEN;
    s->dev = dev;
    s->desc.Format = fmt;
    s->desc.Type = D3DRTYPE_SURFACE;
    s->desc.Usage = 0u;
    s->desc.Pool = pool;
    s->desc.MultiSampleType = D3DMULTISAMPLE_NONE;
    s->desc.Width = w;
    s->desc.Height = h;
    s->bits = bits;
    s->pitch = pitch;

    *ppSurf = &s->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderTarget(IDirect3DDevice9 *This, DWORD idx, IDirect3DSurface9 *rt) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    if (idx != 0u || rt != &dev->backbuffer.iface)
        return D3DERR_INVALIDCALL;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetRenderTarget(IDirect3DDevice9 *This, DWORD idx, IDirect3DSurface9 **ppRT) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppRT) return D3DERR_INVALIDCALL;
    *ppRT = NULL;
    if (!dev || idx != 0u) return D3DERR_INVALIDCALL;
    dev_AddRef(This);
    *ppRT = &dev->backbuffer.iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetDepthStencilSurface(IDirect3DDevice9 *This, IDirect3DSurface9 *zs) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    if (zs == NULL) {
        dev->depth_attached = 0u;
        return D3D_OK;
    }
    if (dev->has_depth && zs == &dev->depth_stencil.iface) {
        dev->depth_attached = 1u;
        return D3D_OK;
    }
    return D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetDepthStencilSurface(IDirect3DDevice9 *This, IDirect3DSurface9 **ppZS) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppZS) return D3DERR_INVALIDCALL;
    *ppZS = NULL;
    if (!dev) return D3DERR_INVALIDCALL;
    if (!dev->depth_attached) return D3DERR_NOTFOUND;
    dev_AddRef(This);
    *ppZS = &dev->depth_stencil.iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_BeginScene(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || dev->in_scene != 0u)
        return D3DERR_INVALIDCALL;
    dev->in_scene = 1u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_EndScene(IDirect3DDevice9 *This) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || dev->in_scene == 0u)
        return D3DERR_INVALIDCALL;
    dev->in_scene = 0u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_Clear(IDirect3DDevice9 *This, DWORD count, const D3DRECT *rects,
                                           DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    const DWORD all_clear = (DWORD)(D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    G9D3D9Device *dev = dev_from_iface(This);
    LONG cx0, cy0, cx1, cy1;
    DWORD i;

    (void)stencil;
    if (!dev) return D3DERR_INVALIDCALL;
    if (flags == 0u || (flags & ~all_clear) != 0u)
        return D3DERR_INVALIDCALL;
    if ((flags & D3DCLEAR_STENCIL) != 0u)
        return D3DERR_INVALIDCALL;
    if ((flags & D3DCLEAR_ZBUFFER) != 0u) {
        if (!dev->depth_attached || !g9d3d_float_is_finite(z) || z < 0.0f || z > 1.0f)
            return D3DERR_INVALIDCALL;
    }
    if ((count == 0u && rects != NULL) || (count > 0u && rects == NULL))
        return D3DERR_INVALIDCALL;

    get_active_clip_rect(dev, &cx0, &cy0, &cx1, &cy1);
    if (cx0 >= cx1 || cy0 >= cy1)
        return D3D_OK;

    if (count == 0u) {
        if (cx0 == 0 && cy0 == 0 && cx1 == (LONG)dev->width && cy1 == (LONG)dev->height) {
            if ((flags & D3DCLEAR_TARGET) != 0u && !g9_clear(opaque_argb(color)))
                return D3DERR_DRIVERINTERNALERROR;
            if ((flags & D3DCLEAR_ZBUFFER) != 0u && !g9_depth_clear(z))
                return D3DERR_DRIVERINTERNALERROR;
            return D3D_OK;
        }
        return clear_subrect((DWORD)cx0, (DWORD)cy0, (DWORD)cx1, (DWORD)cy1, flags, color, z);
    }

    for (i = 0u; i < count; ++i) {
        if (rects[i].x1 >= rects[i].x2 || rects[i].y1 >= rects[i].y2)
            return D3DERR_INVALIDCALL;
    }
    for (i = 0u; i < count; ++i) {
        LONG rx0 = rects[i].x1, ry0 = rects[i].y1, rx1 = rects[i].x2, ry1 = rects[i].y2;
        HRESULT hr;
        if (rx0 < cx0) rx0 = cx0;
        if (ry0 < cy0) ry0 = cy0;
        if (rx1 > cx1) rx1 = cx1;
        if (ry1 > cy1) ry1 = cy1;
        if (rx0 >= rx1 || ry0 >= ry1)
            continue;
        if (rx0 == 0 && ry0 == 0 && rx1 == (LONG)dev->width && ry1 == (LONG)dev->height) {
            if ((flags & D3DCLEAR_TARGET) != 0u && !g9_clear(opaque_argb(color)))
                return D3DERR_DRIVERINTERNALERROR;
            if ((flags & D3DCLEAR_ZBUFFER) != 0u && !g9_depth_clear(z))
                return D3DERR_DRIVERINTERNALERROR;
        } else {
            hr = clear_subrect((DWORD)rx0, (DWORD)ry0, (DWORD)rx1, (DWORD)ry1, flags, color, z);
            if (FAILED(hr)) return hr;
        }
    }
    return D3D_OK;
}

static HRESULT resolve_transform_slot(G9D3D9Device *dev, D3DTRANSFORMSTATETYPE st, D3DMATRIX **out) {
    *out = NULL;
    switch ((DWORD)st) {
    case (DWORD)D3DTS_WORLD:      *out = &dev->mat_world; return D3D_OK;
    case (DWORD)D3DTS_VIEW:       *out = &dev->mat_view;  return D3D_OK;
    case (DWORD)D3DTS_PROJECTION: *out = &dev->mat_proj;  return D3D_OK;
    case (DWORD)D3DTS_TEXTURE0:   *out = &dev->mat_tex0;  return D3D_OK;
    default:                      return D3DERR_INVALIDCALL;
    }
}

static HRESULT STDMETHODCALLTYPE dev_SetTransform(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE st, const D3DMATRIX *m) {
    G9D3D9Device *dev = dev_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;
    if (!dev || !m) return D3DERR_INVALIDCALL;
    hr = resolve_transform_slot(dev, st, &slot);
    if (FAILED(hr)) return hr;
    if (!g9d3d_mat_is_finite(m)) return D3DERR_INVALIDCALL;
    g9d3d_mat_copy(slot, m);
    if (st != D3DTS_TEXTURE0) dev->wvp_dirty = 1u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetTransform(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE st, D3DMATRIX *m) {
    G9D3D9Device *dev = dev_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;
    if (!dev || !m) return D3DERR_INVALIDCALL;
    hr = resolve_transform_slot(dev, st, &slot);
    if (FAILED(hr)) return hr;
    g9d3d_mat_copy(m, slot);
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_MultiplyTransform(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE st, const D3DMATRIX *m) {
    G9D3D9Device *dev = dev_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;
    if (!dev || !m) return D3DERR_INVALIDCALL;
    hr = resolve_transform_slot(dev, st, &slot);
    if (FAILED(hr)) return hr;
    if (!g9d3d_mat_is_finite(m) || !g9d3d_mat_mul(slot, m, slot))
        return D3DERR_INVALIDCALL;
    if (st != D3DTS_TEXTURE0) dev->wvp_dirty = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetViewport(IDirect3DDevice9 *This, const D3DVIEWPORT9 *vp) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !vp) return D3DERR_INVALIDCALL;
    if (!g9d3d_float_is_finite(vp->MinZ) || !g9d3d_float_is_finite(vp->MaxZ) ||
        vp->MinZ < 0.0f || vp->MaxZ > 1.0f || vp->MinZ > vp->MaxZ)
        return D3DERR_INVALIDCALL;
    if (vp->Width == 0u || vp->Height == 0u ||
        vp->X >= dev->width || vp->Y >= dev->height ||
        vp->Width > dev->width - vp->X || vp->Height > dev->height - vp->Y)
        return D3DERR_INVALIDCALL;
    dev->viewport = *vp;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetViewport(IDirect3DDevice9 *This, D3DVIEWPORT9 *vp) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !vp) return D3DERR_INVALIDCALL;
    *vp = dev->viewport;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetMaterial(IDirect3DDevice9 *This, const D3DMATERIAL9 *m) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !m || !valid_rgba(&m->Diffuse) || !valid_rgba(&m->Ambient) ||
        !valid_rgba(&m->Specular) || !valid_rgba(&m->Emissive) ||
        !g9d3d_float_is_finite(m->Power) || m->Power < 0.0f)
        return D3DERR_INVALIDCALL;
    dev->material = *m;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetMaterial(IDirect3DDevice9 *This, D3DMATERIAL9 *m) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !m) return D3DERR_INVALIDCALL;
    *m = dev->material;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetLight(IDirect3DDevice9 *This, DWORD idx, const D3DLIGHT9 *l) {
    G9D3D9Device *dev = dev_from_iface(This);
    double len = 0.0;
    HRESULT hr;
    if (!dev) return D3DERR_INVALIDCALL;
    hr = validate_light_params(idx, l, &len);
    if (FAILED(hr)) return hr;
    dev->lights[idx] = *l;
    dev->light_defined |= (1u << idx);
    if (l->Type != D3DLIGHT_POINT) {
        if (l->Type == D3DLIGHT_SPOT) {
            dev->spot_inner[idx] = g9d3d_cos((double)l->Theta * 0.5);
            dev->spot_outer[idx] = g9d3d_cos((double)l->Phi * 0.5);
        }
        dev->to_light[idx][0] = -(double)l->Direction.x / len;
        dev->to_light[idx][1] = -(double)l->Direction.y / len;
        dev->to_light[idx][2] = -(double)l->Direction.z / len;
    }
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetLight(IDirect3DDevice9 *This, DWORD idx, D3DLIGHT9 *l) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !l || idx >= G9D3D9_LIGHT_SLOTS || (dev->light_defined & (1u << idx)) == 0u)
        return D3DERR_INVALIDCALL;
    *l = dev->lights[idx];
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_LightEnable(IDirect3DDevice9 *This, DWORD idx, WINBOOL en) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD bit;
    if (!dev || idx >= G9D3D9_LIGHT_SLOTS) return D3DERR_INVALIDCALL;
    bit = 1u << idx;
    if (en && (dev->light_enabled & bit) == 0u && count_bits32(dev->light_enabled) >= G9D3D9_LIGHTS)
        return D3DERR_NOTAVAILABLE;
    if ((dev->light_defined & bit) == 0u) {
        D3DLIGHT9 defl;
        zero_bytes(&defl, (DWORD)sizeof(defl));
        defl.Type = D3DLIGHT_DIRECTIONAL;
        defl.Diffuse.r = defl.Diffuse.g = defl.Diffuse.b = 1.0f;
        defl.Direction.z = 1.0f;
        (void)dev_SetLight(This, idx, &defl);
    }
    if (en) dev->light_enabled |= bit;
    else dev->light_enabled &= ~bit;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetLightEnable(IDirect3DDevice9 *This, DWORD idx, WINBOOL *en) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !en || idx >= G9D3D9_LIGHT_SLOTS || (dev->light_defined & (1u << idx)) == 0u)
        return D3DERR_INVALIDCALL;
    *en = (dev->light_enabled & (1u << idx)) ? TRUE : FALSE;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetClipPlane(IDirect3DDevice9 *This, DWORD idx, const float *plane) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD k;
    if (!dev || !plane || idx >= G9D3D_MAX_CLIPPLANES) return D3DERR_INVALIDCALL;
    for (k = 0u; k < 4u; ++k) {
        if (!g9d3d_float_is_finite(plane[k])) return D3DERR_INVALIDCALL;
    }
    for (k = 0u; k < 4u; ++k) dev->clip_planes[idx][k] = plane[k];
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetClipPlane(IDirect3DDevice9 *This, DWORD idx, float *plane) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD k;
    if (!dev || !plane || idx >= G9D3D_MAX_CLIPPLANES) return D3DERR_INVALIDCALL;
    for (k = 0u; k < 4u; ++k) plane[k] = dev->clip_planes[idx][k];
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderState(IDirect3DDevice9 *This, D3DRENDERSTATETYPE state, DWORD val) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;

    switch (state) {
    case D3DRS_CULLMODE:
        if (val == D3DCULL_NONE || val == D3DCULL_CW || val == D3DCULL_CCW) {
            dev->cull_mode = val;
            return D3D_OK;
        }
        return D3DERR_INVALIDCALL;
    case D3DRS_SHADEMODE:
        if (val == D3DSHADE_FLAT || val == D3DSHADE_GOURAUD) {
            dev->shade_mode = val;
            return D3D_OK;
        }
        return (val == D3DSHADE_PHONG) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_FILLMODE:
        if (val == D3DFILL_SOLID) {
            dev->fill_mode = val;
            return D3D_OK;
        }
        return (val == D3DFILL_POINT || val == D3DFILL_WIREFRAME) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_ZENABLE:
        if (val == D3DZB_FALSE || val == D3DZB_TRUE) {
            dev->z_enable = val;
            return D3D_OK;
        }
        return (val == D3DZB_USEW) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_ZWRITEENABLE:
        dev->z_write_enable = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_ZFUNC:
        if (val < D3DCMP_NEVER || val > D3DCMP_ALWAYS) return D3DERR_INVALIDCALL;
        dev->z_func = val;
        return D3D_OK;
    case D3DRS_DEPTHBIAS: {
        float b;
        copy_bytes(&b, &val, 4u);
        if (!g9d3d_float_is_finite(b)) return D3DERR_INVALIDCALL;
        dev->depth_bias = b;
        return D3D_OK;
    }
    case D3DRS_ALPHATESTENABLE:
        dev->alpha_test = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_ALPHAREF:
        dev->alpha_ref = val & 255u;
        return D3D_OK;
    case D3DRS_ALPHAFUNC:
        if (val < D3DCMP_NEVER || val > D3DCMP_ALWAYS) return D3DERR_INVALIDCALL;
        dev->alpha_func = val;
        return D3D_OK;
    case D3DRS_ALPHABLENDENABLE:
        dev->alpha_blend_enable = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_SRCBLEND:
        if (val == D3DBLEND_ZERO || val == D3DBLEND_ONE || val == D3DBLEND_SRCALPHA ||
            val == D3DBLEND_DESTCOLOR || val == D3DBLEND_BOTHSRCALPHA) {
            dev->src_blend = val;
            return D3D_OK;
        }
        return (val >= D3DBLEND_ZERO && val <= D3DBLEND_INVBLENDFACTOR) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_DESTBLEND:
        if (val == D3DBLEND_ZERO || val == D3DBLEND_ONE || val == D3DBLEND_SRCCOLOR ||
            val == D3DBLEND_INVSRCCOLOR || val == D3DBLEND_INVSRCALPHA) {
            dev->dest_blend = val;
            return D3D_OK;
        }
        return (val >= D3DBLEND_ZERO && val <= D3DBLEND_INVBLENDFACTOR) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_BLENDOP:
        if (val == D3DBLENDOP_ADD) {
            dev->blend_op = val;
            return D3D_OK;
        }
        return (val >= D3DBLENDOP_ADD && val <= D3DBLENDOP_MAX) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    case D3DRS_CLIPPING:
        dev->clipping = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_CLIPPLANEENABLE:
        if ((val & ~((1u << G9D3D_MAX_CLIPPLANES) - 1u)) != 0u) return D3DERR_NOTAVAILABLE;
        dev->clip_plane_enable = val;
        return D3D_OK;
    case D3DRS_LIGHTING:
        dev->lighting = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_AMBIENT:
        dev->ambient = val;
        return D3D_OK;
    case D3DRS_COLORVERTEX:
        dev->color_vertex = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_NORMALIZENORMALS:
        dev->normalize = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_DIFFUSEMATERIALSOURCE:
        if (val > D3DMCS_COLOR2) return D3DERR_INVALIDCALL;
        dev->diffuse_source = val;
        return D3D_OK;
    case D3DRS_AMBIENTMATERIALSOURCE:
        if (val > D3DMCS_COLOR2) return D3DERR_INVALIDCALL;
        dev->ambient_source = val;
        return D3D_OK;
    case D3DRS_EMISSIVEMATERIALSOURCE:
        if (val > D3DMCS_COLOR2) return D3DERR_INVALIDCALL;
        dev->emissive_source = val;
        return D3D_OK;
    case D3DRS_TEXTUREFACTOR:
        dev->texture_factor = val;
        return D3D_OK;
    case D3DRS_FOGENABLE:
        dev->fog_enable = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_FOGCOLOR:
        dev->fog_color = val;
        return D3D_OK;
    case D3DRS_FOGVERTEXMODE:
        if (val > D3DFOG_LINEAR) return D3DERR_INVALIDCALL;
        dev->fog_vertex_mode = val;
        return D3D_OK;
    case D3DRS_RANGEFOGENABLE:
        dev->range_fog = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_FOGSTART:
    case D3DRS_FOGEND: {
        float dist;
        copy_bytes(&dist, &val, 4u);
        if (!g9d3d_float_is_finite(dist)) return D3DERR_INVALIDCALL;
        if (state == D3DRS_FOGSTART) dev->fog_start = dist;
        else dev->fog_end = dist;
        return D3D_OK;
    }
    case D3DRS_FOGDENSITY: {
        float den;
        copy_bytes(&den, &val, 4u);
        if (!g9d3d_float_is_finite(den) || den < 0.0f) return D3DERR_INVALIDCALL;
        dev->fog_density = den;
        return D3D_OK;
    }
    case D3DRS_SCISSORTESTENABLE:
        dev->scissor_test = (val != 0u) ? 1u : 0u;
        return D3D_OK;
    case D3DRS_COLORWRITEENABLE:
        return (val == 0x0000000Fu) ? D3D_OK : D3DERR_NOTAVAILABLE;
    case D3DRS_SLOPESCALEDEPTHBIAS: {
        float s;
        copy_bytes(&s, &val, 4u);
        return (g9d3d_float_is_finite(s) && s == 0.0f) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    case D3DRS_FOGTABLEMODE:
    case D3DRS_SPECULARENABLE:
    case D3DRS_DITHERENABLE:
    case D3DRS_STENCILENABLE:
    case D3DRS_SEPARATEALPHABLENDENABLE:
    case D3DRS_VERTEXBLEND:
    case D3DRS_INDEXEDVERTEXBLENDENABLE:
    case D3DRS_SRGBWRITEENABLE:
    case D3DRS_MULTISAMPLEANTIALIAS:
    case D3DRS_LOCALVIEWER:
    case D3DRS_POINTSPRITEENABLE:
    case D3DRS_POINTSCALEENABLE:
    case D3DRS_ANTIALIASEDLINEENABLE:
    case D3DRS_TWOSIDEDSTENCILMODE:
    case D3DRS_ENABLEADAPTIVETESSELLATION:
    case D3DRS_WRAP0: case D3DRS_WRAP1: case D3DRS_WRAP2: case D3DRS_WRAP3:
    case D3DRS_WRAP4: case D3DRS_WRAP5: case D3DRS_WRAP6: case D3DRS_WRAP7:
        return (val == 0u) ? D3D_OK : D3DERR_NOTAVAILABLE;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderState(IDirect3DDevice9 *This, D3DRENDERSTATETYPE state, DWORD *val) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !val) return D3DERR_INVALIDCALL;
    switch (state) {
    case D3DRS_CULLMODE:             *val = dev->cull_mode; return D3D_OK;
    case D3DRS_SHADEMODE:            *val = dev->shade_mode; return D3D_OK;
    case D3DRS_FILLMODE:             *val = dev->fill_mode; return D3D_OK;
    case D3DRS_ZENABLE:              *val = dev->z_enable; return D3D_OK;
    case D3DRS_ZWRITEENABLE:         *val = dev->z_write_enable; return D3D_OK;
    case D3DRS_ZFUNC:                *val = dev->z_func; return D3D_OK;
    case D3DRS_DEPTHBIAS:            copy_bytes(val, &dev->depth_bias, 4u); return D3D_OK;
    case D3DRS_ALPHATESTENABLE:      *val = dev->alpha_test; return D3D_OK;
    case D3DRS_ALPHAREF:             *val = dev->alpha_ref; return D3D_OK;
    case D3DRS_ALPHAFUNC:            *val = dev->alpha_func; return D3D_OK;
    case D3DRS_ALPHABLENDENABLE:     *val = dev->alpha_blend_enable; return D3D_OK;
    case D3DRS_SRCBLEND:             *val = dev->src_blend; return D3D_OK;
    case D3DRS_DESTBLEND:            *val = dev->dest_blend; return D3D_OK;
    case D3DRS_BLENDOP:              *val = dev->blend_op; return D3D_OK;
    case D3DRS_CLIPPING:             *val = dev->clipping; return D3D_OK;
    case D3DRS_CLIPPLANEENABLE:      *val = dev->clip_plane_enable; return D3D_OK;
    case D3DRS_LIGHTING:             *val = dev->lighting; return D3D_OK;
    case D3DRS_AMBIENT:              *val = dev->ambient; return D3D_OK;
    case D3DRS_COLORVERTEX:          *val = dev->color_vertex; return D3D_OK;
    case D3DRS_NORMALIZENORMALS:     *val = dev->normalize; return D3D_OK;
    case D3DRS_DIFFUSEMATERIALSOURCE:*val = dev->diffuse_source; return D3D_OK;
    case D3DRS_AMBIENTMATERIALSOURCE:*val = dev->ambient_source; return D3D_OK;
    case D3DRS_EMISSIVEMATERIALSOURCE:*val = dev->emissive_source; return D3D_OK;
    case D3DRS_TEXTUREFACTOR:        *val = dev->texture_factor; return D3D_OK;
    case D3DRS_FOGENABLE:            *val = dev->fog_enable; return D3D_OK;
    case D3DRS_FOGCOLOR:             *val = dev->fog_color; return D3D_OK;
    case D3DRS_FOGVERTEXMODE:        *val = dev->fog_vertex_mode; return D3D_OK;
    case D3DRS_RANGEFOGENABLE:       *val = dev->range_fog; return D3D_OK;
    case D3DRS_FOGSTART:             copy_bytes(val, &dev->fog_start, 4u); return D3D_OK;
    case D3DRS_FOGEND:               copy_bytes(val, &dev->fog_end, 4u); return D3D_OK;
    case D3DRS_FOGDENSITY:           copy_bytes(val, &dev->fog_density, 4u); return D3D_OK;
    case D3DRS_SCISSORTESTENABLE:    *val = dev->scissor_test; return D3D_OK;
    case D3DRS_COLORWRITEENABLE:     *val = 0x0000000Fu; return D3D_OK;
    case D3DRS_SLOPESCALEDEPTHBIAS:
    case D3DRS_FOGTABLEMODE:
    case D3DRS_SPECULARENABLE:
    case D3DRS_DITHERENABLE:
    case D3DRS_STENCILENABLE:
    case D3DRS_SEPARATEALPHABLENDENABLE:
    case D3DRS_VERTEXBLEND:
    case D3DRS_INDEXEDVERTEXBLENDENABLE:
    case D3DRS_SRGBWRITEENABLE:
    case D3DRS_MULTISAMPLEANTIALIAS:
    case D3DRS_LOCALVIEWER:
    case D3DRS_POINTSPRITEENABLE:
    case D3DRS_POINTSCALEENABLE:
    case D3DRS_ANTIALIASEDLINEENABLE:
    case D3DRS_TWOSIDEDSTENCILMODE:
    case D3DRS_ENABLEADAPTIVETESSELLATION:
    case D3DRS_WRAP0: case D3DRS_WRAP1: case D3DRS_WRAP2: case D3DRS_WRAP3:
    case D3DRS_WRAP4: case D3DRS_WRAP5: case D3DRS_WRAP6: case D3DRS_WRAP7:
        *val = 0u;
        return D3D_OK;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT STDMETHODCALLTYPE dev_CreateStateBlock(IDirect3DDevice9 *This, D3DSTATEBLOCKTYPE t, IDirect3DStateBlock9 **ppSB) {
    (void)This; (void)t;
    if (ppSB) *ppSB = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_BeginStateBlock(IDirect3DDevice9 *This) {
    (void)This; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_EndStateBlock(IDirect3DDevice9 *This, IDirect3DStateBlock9 **ppSB) {
    (void)This;
    if (ppSB) *ppSB = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetClipStatus(IDirect3DDevice9 *This, const D3DCLIPSTATUS9 *cs) {
    (void)This; (void)cs; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetClipStatus(IDirect3DDevice9 *This, D3DCLIPSTATUS9 *cs) {
    (void)This; (void)cs; return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_GetTexture(IDirect3DDevice9 *This, DWORD stage, IDirect3DBaseTexture9 **ppTex) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!ppTex) return D3DERR_INVALIDCALL;
    *ppTex = NULL;
    if (!dev || stage >= G9D3D9_MAX_STAGES) return D3DERR_INVALIDCALL;
    if (stage == 0u && dev->tex0) {
        tex_AddRef(&dev->tex0->iface);
        *ppTex = (IDirect3DBaseTexture9 *)&dev->tex0->iface;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetTexture(IDirect3DDevice9 *This, DWORD stage, IDirect3DBaseTexture9 *pTex) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9Texture *tex = NULL;

    if (!dev || stage >= G9D3D9_MAX_STAGES) return D3DERR_INVALIDCALL;
    if (stage != 0u)
        return (pTex == NULL) ? D3D_OK : D3DERR_NOTAVAILABLE;

    if (pTex != NULL) {
        tex = tex_from_iface((IDirect3DTexture9 *)pTex);
        if (!tex || tex->dev != dev)
            return D3DERR_INVALIDCALL;
        if (tex->pool == D3DPOOL_SYSTEMMEM || tex->pool == D3DPOOL_SCRATCH)
            return D3DERR_INVALIDCALL;
    }

    if (tex != dev->tex0) {
        if (tex) tex_AddRef(&tex->iface);
        if (dev->tex0) tex_Release(&dev->tex0->iface);
        dev->tex0 = tex;
    }
    return D3D_OK;
}

static HRESULT validate_tex_op(DWORD op, int is_alpha) {
    if (op == (DWORD)D3DTOP_DISABLE || op == (DWORD)D3DTOP_SELECTARG1 ||
        op == (DWORD)D3DTOP_SELECTARG2 || op == (DWORD)D3DTOP_MODULATE)
        return D3D_OK;
    if (op >= (DWORD)D3DTOP_DISABLE && op <= (DWORD)D3DTOP_LERP)
        return is_alpha ? D3DERR_UNSUPPORTEDALPHAOPERATION : D3DERR_UNSUPPORTEDCOLOROPERATION;
    return D3DERR_INVALIDCALL;
}

static HRESULT validate_tex_arg(DWORD arg, int is_alpha) {
    DWORD sel = arg & (DWORD)D3DTA_SELECTMASK;
    DWORD mods = arg & ~(DWORD)D3DTA_SELECTMASK;
    if ((mods & ~(DWORD)(D3DTA_COMPLEMENT | D3DTA_ALPHAREPLICATE)) != 0u ||
        sel > (DWORD)D3DTA_CONSTANT) {
        return D3DERR_INVALIDCALL;
    }
    if (sel == (DWORD)D3DTA_SPECULAR || sel == (DWORD)D3DTA_TEMP || sel == (DWORD)D3DTA_CONSTANT)
        return is_alpha ? D3DERR_UNSUPPORTEDALPHAARG : D3DERR_UNSUPPORTEDCOLORARG;
    if (sel == (DWORD)D3DTA_TEXTURE && mods != 0u)
        return is_alpha ? D3DERR_UNSUPPORTEDALPHAARG : D3DERR_UNSUPPORTEDCOLORARG;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetTextureStageState(IDirect3DDevice9 *This, DWORD stage,
                                                          D3DTEXTURESTAGESTATETYPE type, DWORD *val) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !val || stage >= G9D3D9_MAX_STAGES) return D3DERR_INVALIDCALL;
    if (stage != 0u) {
        if (type == D3DTSS_COLOROP || type == D3DTSS_ALPHAOP) {
            *val = D3DTOP_DISABLE;
            return D3D_OK;
        }
        return D3DERR_NOTAVAILABLE;
    }
    switch (type) {
    case D3DTSS_COLOROP:               *val = dev->tss_colorop; return D3D_OK;
    case D3DTSS_COLORARG1:             *val = dev->tss_colorarg1; return D3D_OK;
    case D3DTSS_COLORARG2:             *val = dev->tss_colorarg2; return D3D_OK;
    case D3DTSS_ALPHAOP:               *val = dev->tss_alphaop; return D3D_OK;
    case D3DTSS_ALPHAARG1:             *val = dev->tss_alphaarg1; return D3D_OK;
    case D3DTSS_ALPHAARG2:             *val = dev->tss_alphaarg2; return D3D_OK;
    case D3DTSS_TEXCOORDINDEX:         *val = dev->tss_texcoord_index; return D3D_OK;
    case D3DTSS_TEXTURETRANSFORMFLAGS: *val = dev->tss_tex_transform; return D3D_OK;
    case D3DTSS_RESULTARG:             *val = D3DTA_CURRENT; return D3D_OK;
    default:                           return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT STDMETHODCALLTYPE dev_SetTextureStageState(IDirect3DDevice9 *This, DWORD stage,
                                                          D3DTEXTURESTAGESTATETYPE type, DWORD val) {
    G9D3D9Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (!dev || stage >= G9D3D9_MAX_STAGES) return D3DERR_INVALIDCALL;
    if (stage != 0u) {
        if (type == D3DTSS_COLOROP)
            return (val == (DWORD)D3DTOP_DISABLE) ? D3D_OK : D3DERR_UNSUPPORTEDCOLOROPERATION;
        if (type == D3DTSS_ALPHAOP)
            return (val == (DWORD)D3DTOP_DISABLE) ? D3D_OK : D3DERR_UNSUPPORTEDALPHAOPERATION;
        return D3DERR_NOTAVAILABLE;
    }
    switch (type) {
    case D3DTSS_COLOROP:
        hr = validate_tex_op(val, 0);
        if (SUCCEEDED(hr)) dev->tss_colorop = val;
        return hr;
    case D3DTSS_COLORARG1:
        hr = validate_tex_arg(val, 0);
        if (SUCCEEDED(hr)) dev->tss_colorarg1 = val;
        return hr;
    case D3DTSS_COLORARG2:
        hr = validate_tex_arg(val, 0);
        if (SUCCEEDED(hr)) dev->tss_colorarg2 = val;
        return hr;
    case D3DTSS_ALPHAOP:
        hr = validate_tex_op(val, 1);
        if (SUCCEEDED(hr)) dev->tss_alphaop = val;
        return hr;
    case D3DTSS_ALPHAARG1:
        hr = validate_tex_arg(val, 1);
        if (SUCCEEDED(hr)) dev->tss_alphaarg1 = val;
        return hr;
    case D3DTSS_ALPHAARG2:
        hr = validate_tex_arg(val, 1);
        if (SUCCEEDED(hr)) dev->tss_alphaarg2 = val;
        return hr;
    case D3DTSS_TEXCOORDINDEX: {
        DWORD idx = val & 0x0000FFFFu;
        DWORD gen = val & 0xFFFF0000u;
        if (idx >= G9D3D9_MAX_STAGES) return D3DERR_INVALIDCALL;
        if (gen != D3DTSS_TCI_PASSTHRU &&
            gen != D3DTSS_TCI_CAMERASPACENORMAL &&
            gen != D3DTSS_TCI_CAMERASPACEPOSITION &&
            gen != D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) {
            return D3DERR_NOTAVAILABLE;
        }
        dev->tss_texcoord_index = val;
        return D3D_OK;
    }
    case D3DTSS_TEXTURETRANSFORMFLAGS:
        if (val == (DWORD)D3DTTFF_DISABLE || val == (DWORD)D3DTTFF_COUNT2) {
            dev->tss_tex_transform = val;
            return D3D_OK;
        }
        return D3DERR_NOTAVAILABLE;
    case D3DTSS_RESULTARG:
        return (val == (DWORD)D3DTA_CURRENT) ? D3D_OK : D3DERR_UNSUPPORTEDCOLORARG;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT validate_address_mode(DWORD val) {
    if (val == (DWORD)D3DTADDRESS_WRAP || val == (DWORD)D3DTADDRESS_CLAMP)
        return D3D_OK;
    if (val >= (DWORD)D3DTADDRESS_WRAP && val <= (DWORD)D3DTADDRESS_MIRRORONCE)
        return D3DERR_NOTAVAILABLE;
    return D3DERR_INVALIDCALL;
}

static HRESULT STDMETHODCALLTYPE dev_GetSamplerState(IDirect3DDevice9 *This, DWORD samp,
                                                     D3DSAMPLERSTATETYPE type, DWORD *val) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !val || samp >= G9D3D9_MAX_SAMPLERS) return D3DERR_INVALIDCALL;
    if (samp != 0u) return D3DERR_NOTAVAILABLE;
    switch (type) {
    case D3DSAMP_ADDRESSU:      *val = dev->samp_address_u; return D3D_OK;
    case D3DSAMP_ADDRESSV:      *val = dev->samp_address_v; return D3D_OK;
    case D3DSAMP_ADDRESSW:      *val = dev->samp_address_w; return D3D_OK;
    case D3DSAMP_MAGFILTER:     *val = dev->samp_magfilter; return D3D_OK;
    case D3DSAMP_MINFILTER:     *val = dev->samp_minfilter; return D3D_OK;
    case D3DSAMP_MIPFILTER:     *val = dev->samp_mipfilter; return D3D_OK;
    case D3DSAMP_MIPMAPLODBIAS: copy_bytes(val, &dev->samp_mip_lod_bias, 4u); return D3D_OK;
    case D3DSAMP_MAXMIPLEVEL:   *val = dev->samp_max_mip_level; return D3D_OK;
    case D3DSAMP_MAXANISOTROPY: *val = 1u; return D3D_OK;
    case D3DSAMP_SRGBTEXTURE:   *val = 0u; return D3D_OK;
    default:                    return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT STDMETHODCALLTYPE dev_SetSamplerState(IDirect3DDevice9 *This, DWORD samp,
                                                     D3DSAMPLERSTATETYPE type, DWORD val) {
    G9D3D9Device *dev = dev_from_iface(This);
    HRESULT hr;
    if (!dev || samp >= G9D3D9_MAX_SAMPLERS) return D3DERR_INVALIDCALL;
    if (samp != 0u) return D3DERR_NOTAVAILABLE;
    switch (type) {
    case D3DSAMP_ADDRESSU:
        hr = validate_address_mode(val);
        if (SUCCEEDED(hr)) dev->samp_address_u = val;
        return hr;
    case D3DSAMP_ADDRESSV:
        hr = validate_address_mode(val);
        if (SUCCEEDED(hr)) dev->samp_address_v = val;
        return hr;
    case D3DSAMP_ADDRESSW:
        hr = validate_address_mode(val);
        if (SUCCEEDED(hr)) dev->samp_address_w = val;
        return hr;
    case D3DSAMP_MAGFILTER:
        if (val == (DWORD)D3DTEXF_POINT || val == (DWORD)D3DTEXF_LINEAR) {
            dev->samp_magfilter = val;
            return D3D_OK;
        }
        return D3DERR_UNSUPPORTEDTEXTUREFILTER;
    case D3DSAMP_MINFILTER:
        if (val == (DWORD)D3DTEXF_POINT || val == (DWORD)D3DTEXF_LINEAR) {
            dev->samp_minfilter = val;
            return D3D_OK;
        }
        return D3DERR_UNSUPPORTEDTEXTUREFILTER;
    case D3DSAMP_MIPFILTER:
        if (val == (DWORD)D3DTEXF_NONE || val == (DWORD)D3DTEXF_POINT) {
            dev->samp_mipfilter = val;
            return D3D_OK;
        }
        return D3DERR_UNSUPPORTEDTEXTUREFILTER;
    case D3DSAMP_MIPMAPLODBIAS: {
        float b;
        copy_bytes(&b, &val, 4u);
        if (!g9d3d_float_is_finite(b)) return D3DERR_INVALIDCALL;
        dev->samp_mip_lod_bias = b;
        return D3D_OK;
    }
    case D3DSAMP_MAXMIPLEVEL:
        dev->samp_max_mip_level = val;
        return D3D_OK;
    case D3DSAMP_MAXANISOTROPY:
        if (val == 1u) return D3D_OK;
        return (val == 0u) ? D3DERR_INVALIDCALL : D3DERR_NOTAVAILABLE;
    case D3DSAMP_SRGBTEXTURE:
        return (val == 0u) ? D3D_OK : D3DERR_NOTAVAILABLE;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static HRESULT STDMETHODCALLTYPE dev_ValidateDevice(IDirect3DDevice9 *This, DWORD *pNumPasses) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9DrawState st;
    HRESULT hr;
    if (!dev || !pNumPasses) return D3DERR_INVALIDCALL;
    hr = resolve_draw_state(dev, &st);
    if (FAILED(hr)) {
        *pNumPasses = 0u;
        return hr;
    }
    *pNumPasses = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetPaletteEntries(IDirect3DDevice9 *This, UINT n, const PALETTEENTRY *e) {
    (void)This; (void)n; (void)e; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetPaletteEntries(IDirect3DDevice9 *This, UINT n, PALETTEENTRY *e) {
    (void)This; (void)n; (void)e; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetCurrentTexturePalette(IDirect3DDevice9 *This, UINT n) {
    (void)This; (void)n; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetCurrentTexturePalette(IDirect3DDevice9 *This, UINT *n) {
    (void)This; (void)n; return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetScissorRect(IDirect3DDevice9 *This, const RECT *rc) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !rc || rc->left < 0 || rc->top < 0 || rc->right < rc->left || rc->bottom < rc->top)
        return D3DERR_INVALIDCALL;
    dev->scissor_rect = *rc;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetScissorRect(IDirect3DDevice9 *This, RECT *rc) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !rc) return D3DERR_INVALIDCALL;
    *rc = dev->scissor_rect;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetSoftwareVertexProcessing(IDirect3DDevice9 *This, WINBOOL bSw) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    return bSw ? D3D_OK : D3DERR_INVALIDCALL;
}
static WINBOOL STDMETHODCALLTYPE dev_GetSoftwareVertexProcessing(IDirect3DDevice9 *This) {
    return dev_from_iface(This) ? TRUE : FALSE;
}
static HRESULT STDMETHODCALLTYPE dev_SetNPatchMode(IDirect3DDevice9 *This, float n) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    return (n == 0.0f) ? D3D_OK : D3DERR_NOTAVAILABLE;
}
static float STDMETHODCALLTYPE dev_GetNPatchMode(IDirect3DDevice9 *This) {
    (void)This;
    return 0.0f;
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitive(IDirect3DDevice9 *This, D3DPRIMITIVETYPE pt,
                                                   UINT start_vtx, UINT prim_count) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD elem_count, avail_verts;
    if (!dev || !dev->vb0 || dev->vb0->locked || dev->vb0_stride == 0u)
        return D3DERR_INVALIDCALL;
    if (dev->vb0_offset >= dev->vb0->desc.Size)
        return D3DERR_INVALIDCALL;
    avail_verts = (dev->vb0->desc.Size - dev->vb0_offset) / dev->vb0_stride;
    if (pt == D3DPT_TRIANGLELIST) elem_count = prim_count * 3u;
    else if (pt == D3DPT_TRIANGLESTRIP || pt == D3DPT_TRIANGLEFAN) elem_count = prim_count + 2u;
    else return (pt >= D3DPT_POINTLIST && pt <= D3DPT_LINESTRIP) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    if (prim_count == 0u || start_vtx > avail_verts || elem_count > avail_verts - start_vtx)
        return D3DERR_INVALIDCALL;
    return draw_triangles(dev, pt, prim_count,
                          dev->vb0->data + dev->vb0_offset + start_vtx * dev->vb0_stride,
                          dev->vb0_stride, avail_verts - start_vtx,
                          NULL, D3DFMT_UNKNOWN, 0);
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitive(IDirect3DDevice9 *This, D3DPRIMITIVETYPE pt,
                                                          INT base_vtx, UINT min_idx, UINT num_verts,
                                                          UINT start_idx, UINT prim_count) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD idx_sz, avail_idx, avail_verts, elem_count;
    (void)min_idx; (void)num_verts;
    if (!dev || !dev->vb0 || !dev->ib || dev->vb0->locked || dev->ib->locked || dev->vb0_stride == 0u)
        return D3DERR_INVALIDCALL;
    if (dev->vb0_offset >= dev->vb0->desc.Size)
        return D3DERR_INVALIDCALL;
    idx_sz = (dev->ib->desc.Format == D3DFMT_INDEX16) ? 2u : 4u;
    avail_idx = dev->ib->desc.Size / idx_sz;
    avail_verts = (dev->vb0->desc.Size - dev->vb0_offset) / dev->vb0_stride;
    if (pt == D3DPT_TRIANGLELIST) elem_count = prim_count * 3u;
    else if (pt == D3DPT_TRIANGLESTRIP || pt == D3DPT_TRIANGLEFAN) elem_count = prim_count + 2u;
    else return (pt >= D3DPT_POINTLIST && pt <= D3DPT_LINESTRIP) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    if (prim_count == 0u || start_idx > avail_idx || elem_count > avail_idx - start_idx)
        return D3DERR_INVALIDCALL;
    return draw_triangles(dev, pt, prim_count,
                          dev->vb0->data + dev->vb0_offset,
                          dev->vb0_stride, avail_verts,
                          dev->ib->data + start_idx * idx_sz,
                          dev->ib->desc.Format, base_vtx);
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitiveUP(IDirect3DDevice9 *This, D3DPRIMITIVETYPE pt,
                                                     UINT prim_count, const void *data, UINT stride) {
    G9D3D9Device *dev = dev_from_iface(This);
    DWORD max_verts;
    HRESULT hr;
    if (!dev) return D3DERR_INVALIDCALL;
    /* Per D3D9 spec, DrawPrimitiveUP unbinds stream 0. */
    if (dev->vb0) {
        G9D3D9VertexBuffer *vb = dev->vb0;
        dev->vb0 = NULL;
        dev->vb0_offset = 0u;
        dev->vb0_stride = 0u;
        vb_Release(&vb->iface);
    }
    if (pt == D3DPT_TRIANGLELIST) max_verts = prim_count * 3u;
    else if (pt == D3DPT_TRIANGLESTRIP || pt == D3DPT_TRIANGLEFAN) max_verts = prim_count + 2u;
    else return (pt >= D3DPT_POINTLIST && pt <= D3DPT_LINESTRIP) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
    hr = draw_triangles(dev, pt, prim_count, (const BYTE *)data, stride,
                        max_verts, NULL, D3DFMT_UNKNOWN, 0);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitiveUP(IDirect3DDevice9 *This, D3DPRIMITIVETYPE pt,
                                                            UINT min_idx, UINT num_verts, UINT prim_count,
                                                            const void *idx_data, D3DFORMAT idx_fmt,
                                                            const void *vtx_data, UINT stride) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    if (dev->vb0) {
        G9D3D9VertexBuffer *vb = dev->vb0;
        dev->vb0 = NULL;
        dev->vb0_offset = 0u;
        dev->vb0_stride = 0u;
        vb_Release(&vb->iface);
    }
    if (dev->ib) {
        G9D3D9IndexBuffer *ib = dev->ib;
        dev->ib = NULL;
        ib_Release(&ib->iface);
    }
    if (!idx_data || num_verts == 0u || min_idx > 0x7FFFFFFFu - num_verts)
        return D3DERR_INVALIDCALL;
    return draw_triangles(dev, pt, prim_count, (const BYTE *)vtx_data, stride,
                          min_idx + num_verts, idx_data, idx_fmt, 0);
}

static HRESULT STDMETHODCALLTYPE dev_ProcessVertices(IDirect3DDevice9 *This, UINT s, UINT d, UINT c,
                                                     IDirect3DVertexBuffer9 *vb,
                                                     IDirect3DVertexDeclaration9 *decl, DWORD f) {
    (void)This; (void)s; (void)d; (void)c; (void)vb; (void)decl; (void)f;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_CreateVertexDeclaration(IDirect3DDevice9 *This, const D3DVERTEXELEMENT9 *e,
                                                             IDirect3DVertexDeclaration9 **out) {
    (void)This; (void)e;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetVertexDeclaration(IDirect3DDevice9 *This, IDirect3DVertexDeclaration9 *d) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    return (d == NULL) ? D3D_OK : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetVertexDeclaration(IDirect3DDevice9 *This, IDirect3DVertexDeclaration9 **out) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !out) return D3DERR_INVALIDCALL;
    *out = NULL;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetFVF(IDirect3DDevice9 *This, DWORD fvf) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3DFvfLayout tmp;
    if (!dev) return D3DERR_INVALIDCALL;
    if (fvf == 0u) {
        dev->fvf = 0u;
        return D3D_OK;
    }
    if (!decode_d3d9_fvf(fvf, &tmp))
        return D3DERR_INVALIDCALL;
    dev->fvf = fvf;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetFVF(IDirect3DDevice9 *This, DWORD *fvf) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !fvf) return D3DERR_INVALIDCALL;
    *fvf = dev->fvf;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_CreateVertexShader(IDirect3DDevice9 *This, const DWORD *bc,
                                                        IDirect3DVertexShader9 **out) {
    (void)This; (void)bc;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetVertexShader(IDirect3DDevice9 *This, IDirect3DVertexShader9 *s) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev) return D3DERR_INVALIDCALL;
    return (s == NULL) ? D3D_OK : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetVertexShader(IDirect3DDevice9 *This, IDirect3DVertexShader9 **out) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !out) return D3DERR_INVALIDCALL;
    *out = NULL;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetVertexShaderConstantF(IDirect3DDevice9 *This, UINT r, const float *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderConstantF(IDirect3DDevice9 *This, UINT r, float *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetVertexShaderConstantI(IDirect3DDevice9 *This, UINT r, const int *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderConstantI(IDirect3DDevice9 *This, UINT r, int *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_SetVertexShaderConstantB(IDirect3DDevice9 *This, UINT r, const WINBOOL *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetVertexShaderConstantB(IDirect3DDevice9 *This, UINT r, WINBOOL *d, UINT c) {
    (void)This; (void)r; (void)d; (void)c; return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE dev_SetStreamSource(IDirect3DDevice9 *This, UINT stream,
                                                     IDirect3DVertexBuffer9 *vb_i,
                                                     UINT off, UINT stride) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9VertexBuffer *vb = NULL;
    if (!dev) return D3DERR_INVALIDCALL;
    if (stream != 0u) return (vb_i == NULL) ? D3D_OK : D3DERR_NOTAVAILABLE;
    if (vb_i != NULL) {
        vb = vb_from_iface(vb_i);
        if (!vb || vb->dev != dev || stride == 0u || stride > G9D3D9_MAX_STRIDE || off >= vb->desc.Size)
            return D3DERR_INVALIDCALL;
    }
    if (vb != dev->vb0) {
        if (vb) vb_AddRef(&vb->iface);
        if (dev->vb0) vb_Release(&dev->vb0->iface);
        dev->vb0 = vb;
    }
    dev->vb0_offset = vb ? off : 0u;
    dev->vb0_stride = vb ? stride : 0u;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetStreamSource(IDirect3DDevice9 *This, UINT stream,
                                                     IDirect3DVertexBuffer9 **ppVB,
                                                     UINT *off, UINT *stride) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !ppVB || stream != 0u) return D3DERR_INVALIDCALL;
    *ppVB = NULL;
    if (dev->vb0) {
        vb_AddRef(&dev->vb0->iface);
        *ppVB = &dev->vb0->iface;
    }
    if (off) *off = dev->vb0_offset;
    if (stride) *stride = dev->vb0_stride;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetStreamSourceFreq(IDirect3DDevice9 *This, UINT s, UINT d) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || s != 0u) return D3DERR_INVALIDCALL;
    return (d == 1u) ? D3D_OK : D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_GetStreamSourceFreq(IDirect3DDevice9 *This, UINT s, UINT *d) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || s != 0u || !d) return D3DERR_INVALIDCALL;
    *d = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetIndices(IDirect3DDevice9 *This, IDirect3DIndexBuffer9 *ib_i) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9IndexBuffer *ib = NULL;
    if (!dev) return D3DERR_INVALIDCALL;
    if (ib_i != NULL) {
        ib = ib_from_iface(ib_i);
        if (!ib || ib->dev != dev)
            return D3DERR_INVALIDCALL;
    }
    if (ib != dev->ib) {
        if (ib) ib_AddRef(&ib->iface);
        if (dev->ib) ib_Release(&dev->ib->iface);
        dev->ib = ib;
    }
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetIndices(IDirect3DDevice9 *This, IDirect3DIndexBuffer9 **ppIB) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!dev || !ppIB) return D3DERR_INVALIDCALL;
    *ppIB = NULL;
    if (dev->ib) {
        ib_AddRef(&dev->ib->iface);
        *ppIB = &dev->ib->iface;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CreatePixelShader(IDirect3DDevice9 *This, const DWORD *bc,
                                                       IDirect3DPixelShader9 **out) {
    G9D3D9Device *dev = dev_from_iface(This);
    unsigned word_count = 0u;
    GxpPs1Mode mode;
    UINT byte_size;
    G9D3D9PixelShader *ps;
    DWORD *bc_copy;

    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!dev || !bc) return D3DERR_INVALIDCALL;

    mode = gxp_ps1_decode(bc, &word_count);
    if ((mode != GXP_PS1_DIFFUSE &&
         mode != GXP_PS1_TEXTURE &&
         mode != GXP_PS1_MODULATE) ||
        word_count == 0u || word_count > GXP_PS1_MAX_WORDS) {
        return D3DERR_INVALIDCALL;
    }

    byte_size = (UINT)(word_count * 4u);
    ps = (G9D3D9PixelShader *)d3d9_alloc(sizeof(G9D3D9PixelShader));
    bc_copy = (DWORD *)d3d9_alloc((SIZE_T)byte_size);
    if (!ps || !bc_copy) {
        d3d9_free(bc_copy);
        d3d9_free(ps);
        return E_OUTOFMEMORY;
    }

    copy_bytes(bc_copy, bc, (DWORD)byte_size);
    ps->iface.lpVtbl = &g_ps_vtbl;
    ps->refcount = 1;
    ps->dev = dev;
    ps->dev_gen = dev->gen;
    ps->mode = mode;
    ps->bytecode = bc_copy;
    ps->bytecode_bytes = byte_size;

    *out = &ps->iface;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetPixelShader(IDirect3DDevice9 *This, IDirect3DPixelShader9 *s) {
    G9D3D9Device *dev = dev_from_iface(This);
    G9D3D9PixelShader *ps = NULL;
    if (!dev) return D3DERR_INVALIDCALL;
    if (s != NULL) {
        ps = ps_from_iface(s);
        if (!ps || ps->dev != dev || ps->dev_gen != dev->gen)
            return D3DERR_INVALIDCALL;
        if (ps->mode != GXP_PS1_DIFFUSE &&
            ps->mode != GXP_PS1_TEXTURE &&
            ps->mode != GXP_PS1_MODULATE) {
            return D3DERR_INVALIDCALL;
        }
    }
    if (ps != dev->pixel_shader) {
        if (ps) ps_AddRef(&ps->iface);
        if (dev->pixel_shader) ps_Release(&dev->pixel_shader->iface);
        dev->pixel_shader = ps;
    }
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_GetPixelShader(IDirect3DDevice9 *This, IDirect3DPixelShader9 **out) {
    G9D3D9Device *dev = dev_from_iface(This);
    if (!out) return D3DERR_INVALIDCALL;
    *out = NULL;
    if (!dev) return D3DERR_INVALIDCALL;
    if (dev->pixel_shader) {
        ps_AddRef(&dev->pixel_shader->iface);
        *out = &dev->pixel_shader->iface;
    }
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE dev_SetPixelShaderConstantF(IDirect3DDevice9 *This, UINT r, const float *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetPixelShaderConstantF(IDirect3DDevice9 *This, UINT r, float *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_SetPixelShaderConstantI(IDirect3DDevice9 *This, UINT r, const int *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetPixelShaderConstantI(IDirect3DDevice9 *This, UINT r, int *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_SetPixelShaderConstantB(IDirect3DDevice9 *This, UINT r, const WINBOOL *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_GetPixelShaderConstantB(IDirect3DDevice9 *This, UINT r, WINBOOL *d, UINT c) {
    (void)r; (void)d; (void)c;
    return dev_from_iface(This) ? D3DERR_NOTAVAILABLE : D3DERR_INVALIDCALL;
}
static HRESULT STDMETHODCALLTYPE dev_DrawRectPatch(IDirect3DDevice9 *This, UINT h, const float *s, const D3DRECTPATCH_INFO *i) {
    (void)This; (void)h; (void)s; (void)i; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_DrawTriPatch(IDirect3DDevice9 *This, UINT h, const float *s, const D3DTRIPATCH_INFO *i) {
    (void)This; (void)h; (void)s; (void)i; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_DeletePatch(IDirect3DDevice9 *This, UINT h) {
    (void)This; (void)h; return D3DERR_NOTAVAILABLE;
}
static HRESULT STDMETHODCALLTYPE dev_CreateQuery(IDirect3DDevice9 *This, D3DQUERYTYPE t, IDirect3DQuery9 **out) {
    (void)This; (void)t;
    if (out) *out = NULL;
    return D3DERR_NOTAVAILABLE;
}

static const IDirect3DDevice9Vtbl g_dev_vtbl = {
    dev_QueryInterface, dev_AddRef, dev_Release,
    dev_TestCooperativeLevel, dev_GetAvailableTextureMem, dev_EvictManagedResources,
    dev_GetDirect3D, dev_GetDeviceCaps, dev_GetDisplayMode, dev_GetCreationParameters,
    dev_SetCursorProperties, dev_SetCursorPosition, dev_ShowCursor,
    dev_CreateAdditionalSwapChain, dev_GetSwapChain, dev_GetNumberOfSwapChains,
    dev_Reset, dev_Present, dev_GetBackBuffer, dev_GetRasterStatus,
    dev_SetDialogBoxMode, dev_SetGammaRamp, dev_GetGammaRamp,
    dev_CreateTexture, dev_CreateVolumeTexture, dev_CreateCubeTexture,
    dev_CreateVertexBuffer, dev_CreateIndexBuffer,
    dev_CreateRenderTarget, dev_CreateDepthStencilSurface,
    dev_UpdateSurface, dev_UpdateTexture, dev_GetRenderTargetData, dev_GetFrontBufferData,
    dev_StretchRect, dev_ColorFill, dev_CreateOffscreenPlainSurface,
    dev_SetRenderTarget, dev_GetRenderTarget, dev_SetDepthStencilSurface, dev_GetDepthStencilSurface,
    dev_BeginScene, dev_EndScene, dev_Clear,
    dev_SetTransform, dev_GetTransform, dev_MultiplyTransform,
    dev_SetViewport, dev_GetViewport,
    dev_SetMaterial, dev_GetMaterial,
    dev_SetLight, dev_GetLight, dev_LightEnable, dev_GetLightEnable,
    dev_SetClipPlane, dev_GetClipPlane,
    dev_SetRenderState, dev_GetRenderState,
    dev_CreateStateBlock, dev_BeginStateBlock, dev_EndStateBlock,
    dev_SetClipStatus, dev_GetClipStatus,
    dev_GetTexture, dev_SetTexture,
    dev_GetTextureStageState, dev_SetTextureStageState,
    dev_GetSamplerState, dev_SetSamplerState,
    dev_ValidateDevice,
    dev_SetPaletteEntries, dev_GetPaletteEntries,
    dev_SetCurrentTexturePalette, dev_GetCurrentTexturePalette,
    dev_SetScissorRect, dev_GetScissorRect,
    dev_SetSoftwareVertexProcessing, dev_GetSoftwareVertexProcessing,
    dev_SetNPatchMode, dev_GetNPatchMode,
    dev_DrawPrimitive, dev_DrawIndexedPrimitive,
    dev_DrawPrimitiveUP, dev_DrawIndexedPrimitiveUP,
    dev_ProcessVertices,
    dev_CreateVertexDeclaration, dev_SetVertexDeclaration, dev_GetVertexDeclaration,
    dev_SetFVF, dev_GetFVF,
    dev_CreateVertexShader, dev_SetVertexShader, dev_GetVertexShader,
    dev_SetVertexShaderConstantF, dev_GetVertexShaderConstantF,
    dev_SetVertexShaderConstantI, dev_GetVertexShaderConstantI,
    dev_SetVertexShaderConstantB, dev_GetVertexShaderConstantB,
    dev_SetStreamSource, dev_GetStreamSource,
    dev_SetStreamSourceFreq, dev_GetStreamSourceFreq,
    dev_SetIndices, dev_GetIndices,
    dev_CreatePixelShader, dev_SetPixelShader, dev_GetPixelShader,
    dev_SetPixelShaderConstantF, dev_GetPixelShaderConstantF,
    dev_SetPixelShaderConstantI, dev_GetPixelShaderConstantI,
    dev_SetPixelShaderConstantB, dev_GetPixelShaderConstantB,
    dev_DrawRectPatch, dev_DrawTriPatch, dev_DeletePatch, dev_CreateQuery
};

/* =========================================================================
 * IDirect3D9 implementation (17 slots)
 * ========================================================================= */

static G9D3D9Object *d3d9_from_iface(IDirect3D9 *iface) {
    if (!iface || iface->lpVtbl != &g_d3d9_vtbl) return NULL;
    return (G9D3D9Object *)iface;
}

static HRESULT STDMETHODCALLTYPE d3d9_QueryInterface(IDirect3D9 *This, REFIID riid, void **ppv) {
    G9D3D9Object *obj = d3d9_from_iface(This);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!obj || !riid) return E_INVALIDARG;
    if (guid_eq(riid, &g_iid_iunknown) || guid_eq(riid, &g_iid_idirect3d9)) {
        d3d9_AddRef(This);
        *ppv = This;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d3d9_AddRef(IDirect3D9 *This) {
    G9D3D9Object *obj = d3d9_from_iface(This);
    return obj ? atomic_add_u32(&obj->refcount, 1) : 0u;
}

static ULONG STDMETHODCALLTYPE d3d9_Release(IDirect3D9 *This) {
    G9D3D9Object *obj = d3d9_from_iface(This);
    ULONG rem;
    if (!obj) return 0u;
    rem = atomic_add_u32(&obj->refcount, -1);
    if (rem == 0u) {
        obj->iface.lpVtbl = NULL;
        d3d9_free(obj);
    }
    return rem;
}

static HRESULT STDMETHODCALLTYPE d3d9_RegisterSoftwareDevice(IDirect3D9 *This, void *fn) {
    (void)This; (void)fn;
    return D3DERR_NOTAVAILABLE;
}

static UINT STDMETHODCALLTYPE d3d9_GetAdapterCount(IDirect3D9 *This) {
    return d3d9_from_iface(This) ? 1u : 0u;
}

static HRESULT STDMETHODCALLTYPE d3d9_GetAdapterIdentifier(IDirect3D9 *This, UINT adapter,
                                                           DWORD flags, D3DADAPTER_IDENTIFIER9 *id) {
    G9D3D9Object *obj = d3d9_from_iface(This);
    const char *renderer;
    int live;

    if (!obj || adapter != D3DADAPTER_DEFAULT || !id || (flags & ~(DWORD)D3DENUM_WHQL_LEVEL) != 0u)
        return D3DERR_INVALIDCALL;

    zero_bytes(id, (DWORD)sizeof(*id));
    renderer = g9_renderer();
    live = hw_is_ready();

    str_copy_n(id->Driver, "GXPGPU.DLL", (DWORD)sizeof(id->Driver));
    str_copy_n(id->Description, renderer ? renderer : "GlassXP G9R1 (unavailable)",
               (DWORD)sizeof(id->Description));
    str_copy_n(id->DeviceName, "\\\\.\\DISPLAY1", (DWORD)sizeof(id->DeviceName));
    id->DriverVersion.HighPart = 0x00010000;
    id->DriverVersion.LowPart = 0x00000001u;
    id->VendorId = live ? 0x106Bu : 0u;
    id->DeviceId = live ? 0x6031u : 0u;
    copy_bytes(&id->DeviceIdentifier, &g_dev_ident_guid, (DWORD)sizeof(GUID));
    id->WHQLLevel = 0u;
    return D3D_OK;
}

typedef struct { UINT w, h; } G9ModeSpec;
static const G9ModeSpec g_std_modes[] = {
    { 320u, 240u }, { 640u, 480u }, { 800u, 600u }, { 1024u, 768u }, { 1280u, 800u }
};

static UINT STDMETHODCALLTYPE d3d9_GetAdapterModeCount(IDirect3D9 *This, UINT adapter, D3DFORMAT fmt) {
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return 0u;
    if (fmt != D3DFMT_X8R8G8B8 || !hw_is_ready())
        return 0u;
    return (UINT)(sizeof(g_std_modes) / sizeof(g_std_modes[0]));
}

static HRESULT STDMETHODCALLTYPE d3d9_EnumAdapterModes(IDirect3D9 *This, UINT adapter, D3DFORMAT fmt,
                                                       UINT mode_idx, D3DDISPLAYMODE *mode) {
    UINT count;
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT || !mode)
        return D3DERR_INVALIDCALL;
    count = d3d9_GetAdapterModeCount(This, adapter, fmt);
    if (mode_idx >= count)
        return D3DERR_INVALIDCALL;
    mode->Width = g_std_modes[mode_idx].w;
    mode->Height = g_std_modes[mode_idx].h;
    mode->RefreshRate = live_refresh_rate();
    mode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d9_GetAdapterDisplayMode(IDirect3D9 *This, UINT adapter,
                                                            D3DDISPLAYMODE *mode) {
    int sx, sy;
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT || !mode)
        return D3DERR_INVALIDCALL;
    sx = GetSystemMetrics(SM_CXSCREEN);
    sy = GetSystemMetrics(SM_CYSCREEN);
    mode->Width = (sx > 0) ? (UINT)sx : 640u;
    mode->Height = (sy > 0) ? (UINT)sy : 480u;
    mode->RefreshRate = live_refresh_rate();
    mode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d9_CheckDeviceType(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                      D3DFORMAT disp_fmt, D3DFORMAT bb_fmt, WINBOOL windowed) {
    (void)windowed;
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;
    if (disp_fmt == D3DFMT_X8R8G8B8 && fmt_is_supported_rt(bb_fmt))
        return D3D_OK;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d9_CheckDeviceFormat(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                        D3DFORMAT adapter_fmt, DWORD usage,
                                                        D3DRESOURCETYPE rtype, D3DFORMAT check_fmt) {
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready() || adapter_fmt != D3DFMT_X8R8G8B8)
        return D3DERR_NOTAVAILABLE;

    if (rtype == D3DRTYPE_TEXTURE) {
        if ((usage & ~(DWORD)D3DUSAGE_DYNAMIC) != 0u)
            return D3DERR_NOTAVAILABLE;
        return fmt_is_supported_tex(check_fmt) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    if (rtype == D3DRTYPE_SURFACE) {
        if (usage == D3DUSAGE_DEPTHSTENCIL)
            return (check_fmt == D3DFMT_D16) ? D3D_OK : D3DERR_NOTAVAILABLE;
        if (usage == D3DUSAGE_RENDERTARGET)
            return fmt_is_supported_rt(check_fmt) ? D3D_OK : D3DERR_NOTAVAILABLE;
        if (usage == 0u)
            return fmt_is_supported_tex(check_fmt) ? D3D_OK : D3DERR_NOTAVAILABLE;
        return D3DERR_NOTAVAILABLE;
    }
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d9_CheckDeviceMultiSampleType(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                                 D3DFORMAT fmt, WINBOOL windowed,
                                                                 D3DMULTISAMPLE_TYPE ms, DWORD *qual) {
    (void)windowed;
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;
    if (ms != D3DMULTISAMPLE_NONE)
        return D3DERR_NOTAVAILABLE;
    if (!fmt_is_supported_rt(fmt) && fmt != D3DFMT_D16)
        return D3DERR_NOTAVAILABLE;
    if (qual) *qual = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d9_CheckDepthStencilMatch(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                             D3DFORMAT adapter_fmt, D3DFORMAT rt_fmt,
                                                             D3DFORMAT ds_fmt) {
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;
    if (adapter_fmt == D3DFMT_X8R8G8B8 && fmt_is_supported_rt(rt_fmt) && ds_fmt == D3DFMT_D16)
        return D3D_OK;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d9_CheckDeviceFormatConversion(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                                  D3DFORMAT src_fmt, D3DFORMAT dst_fmt) {
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;
    return (fmt_is_supported_rt(src_fmt) && fmt_is_supported_rt(dst_fmt)) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT STDMETHODCALLTYPE d3d9_GetDeviceCaps(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                    D3DCAPS9 *pCaps) {
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT || !pCaps)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;
    fill_device_caps(pCaps);
    return D3D_OK;
}

typedef HMONITOR (WINAPI *PFN_MonitorFromPoint)(POINT, DWORD);

static HMONITOR STDMETHODCALLTYPE d3d9_GetAdapterMonitor(IDirect3D9 *This, UINT adapter) {
    HMODULE u32;
    if (!d3d9_from_iface(This) || adapter != D3DADAPTER_DEFAULT)
        return NULL;
    u32 = GetModuleHandleA("user32.dll");
    if (u32) {
        union { FARPROC fp; PFN_MonitorFromPoint fn; } u;
        u.fp = GetProcAddress(u32, "MonitorFromPoint");
        if (u.fn) {
            POINT pt = { 0, 0 };
            return u.fn(pt, MONITOR_DEFAULTTOPRIMARY);
        }
    }
    return NULL;
}

static HRESULT STDMETHODCALLTYPE d3d9_CreateDevice(IDirect3D9 *This, UINT adapter, D3DDEVTYPE dt,
                                                   HWND focus_wnd, DWORD behavior,
                                                   D3DPRESENT_PARAMETERS *pp,
                                                   IDirect3DDevice9 **ppDev) {
    G9D3D9Object *obj = d3d9_from_iface(This);
    const DWORD allowed_beh = (DWORD)(D3DCREATE_SOFTWARE_VERTEXPROCESSING |
                                      D3DCREATE_FPU_PRESERVE |
                                      D3DCREATE_MULTITHREADED |
                                      D3DCREATE_NOWINDOWCHANGES |
                                      D3DCREATE_DISABLE_DRIVER_MANAGEMENT |
                                      D3DCREATE_DISABLE_DRIVER_MANAGEMENT_EX |
                                      D3DCREATE_DISABLE_PSGP_THREADING);
    HWND wnd = NULL;
    DWORD w = 0u, h = 0u;
    D3DFORMAT bb_fmt = D3DFMT_UNKNOWN;
    HRESULT hr;

    if (!ppDev) return D3DERR_INVALIDCALL;
    *ppDev = NULL;
    if (!obj || adapter != D3DADAPTER_DEFAULT || !pp)
        return D3DERR_INVALIDCALL;
    if (dt != D3DDEVTYPE_HAL || !hw_is_ready())
        return D3DERR_NOTAVAILABLE;

    /* Honest software vertex processing requirement: no HW T&L is claimed. */
    if ((behavior & D3DCREATE_SOFTWARE_VERTEXPROCESSING) == 0u ||
        (behavior & ~allowed_beh) != 0u) {
        return D3DERR_INVALIDCALL;
    }
    if (g_device.active != 0u)
        return D3DERR_NOTAVAILABLE;

    hr = validate_present_params(focus_wnd, pp, &wnd, &w, &h, &bb_fmt);
    if (FAILED(hr))
        return hr;

    if (!g9_begin((unsigned)w, (unsigned)h))
        return D3DERR_NOTAVAILABLE;

    zero_bytes(&g_device, (DWORD)sizeof(g_device));
    if (++g_device_gen == 0u)
        ++g_device_gen;
    g_device.iface.lpVtbl = &g_dev_vtbl;
    g_device.refcount = 1;
    g_device.active = 1u;
    g_device.gen = g_device_gen;
    g_device.parent = obj;
    d3d9_AddRef(&obj->iface);

    g_device.creation.AdapterOrdinal = adapter;
    g_device.creation.DeviceType = dt;
    g_device.creation.hFocusWindow = focus_wnd ? focus_wnd : wnd;
    g_device.creation.BehaviorFlags = behavior;

    init_device_default_state(&g_device, wnd, w, h, bb_fmt, pp);
    if (!g9_clear(0xFF000000u) || !g9_depth_clear(1.0f)) {
        dev_Release(&g_device.iface);
        return D3DERR_DRIVERINTERNALERROR;
    }

    *ppDev = &g_device.iface;
    return D3D_OK;
}

static const IDirect3D9Vtbl g_d3d9_vtbl = {
    d3d9_QueryInterface, d3d9_AddRef, d3d9_Release,
    d3d9_RegisterSoftwareDevice, d3d9_GetAdapterCount, d3d9_GetAdapterIdentifier,
    d3d9_GetAdapterModeCount, d3d9_EnumAdapterModes, d3d9_GetAdapterDisplayMode,
    d3d9_CheckDeviceType, d3d9_CheckDeviceFormat, d3d9_CheckDeviceMultiSampleType,
    d3d9_CheckDepthStencilMatch, d3d9_CheckDeviceFormatConversion,
    d3d9_GetDeviceCaps, d3d9_GetAdapterMonitor, d3d9_CreateDevice
};

/* =========================================================================
 * DLL Exports & Entrypoint
 * ========================================================================= */

IDirect3D9 *WINAPI Direct3DCreate9(UINT sdk_version) {
    G9D3D9Object *obj;
    if (sdk_version != 32u && sdk_version != 31u)
        return NULL;
    obj = (G9D3D9Object *)d3d9_alloc(sizeof(G9D3D9Object));
    if (!obj)
        return NULL;
    obj->iface.lpVtbl = &g_d3d9_vtbl;
    obj->refcount = 1;
    obj->sdk_version = sdk_version;
    return &obj->iface;
}

int WINAPI D3DPERF_BeginEvent(D3DCOLOR color, const WCHAR *name) {
    (void)color; (void)name;
    return 0;
}
int WINAPI D3DPERF_EndEvent(void) {
    return 0;
}
DWORD WINAPI D3DPERF_GetStatus(void) {
    return 0u;
}
WINBOOL WINAPI D3DPERF_QueryRepeatFrame(void) {
    return FALSE;
}
void WINAPI D3DPERF_SetMarker(D3DCOLOR color, const WCHAR *name) {
    (void)color; (void)name;
}
void WINAPI D3DPERF_SetOptions(DWORD options) {
    (void)options;
}
void WINAPI D3DPERF_SetRegion(D3DCOLOR color, const WCHAR *name) {
    (void)color; (void)name;
}

#ifndef G9D3D9_HOST_E2E
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        (void)g_d3d9_data_anchor;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH && reserved == NULL) {
        if (g_device.active != 0u) {
            unbind_device_resources(&g_device);
            g_device.active = 0u;
            g9_end();
        }
    }
    return TRUE;
}
#endif
