/* Local graphics core Direct3D 7 fixed-function core embedded inside GlassXP
 * D3D8.DLL, plus the D3D8 <-> D3D7 enum/surface translation bridge.
 */
#define DllMain g9d3d7_dllmain
#include "g9xd3d.c"
#undef DllMain

#include "d3d7_bridge.h"

/* Compile-time layout assertions for shared D3D7/D3D8 binary structures. */
typedef char gxp_d3d7_chk_vp[(sizeof(D3DVIEWPORT7) == 24u) ? 1 : -1];
typedef char gxp_d3d7_chk_mat[(sizeof(D3DMATERIAL7) == 68u) ? 1 : -1];
typedef char gxp_d3d7_chk_light[(sizeof(D3DLIGHT7) == 104u) ? 1 : -1];
typedef char gxp_d3d7_chk_rect[(sizeof(D3DRECT) == 16u) ? 1 : -1];
typedef char gxp_d3d7_chk_sb[(G9D3D_MAX_STATEBLOCKS == GXP_D3D8_MAX_STATEBLOCKS) ? 1 : -1];

/* =========================================================================
 * D3D7 -> D3D8 HRESULT translation
 * ========================================================================= */

static HRESULT map_d3d7_hr(HRESULT hr) {
    if (SUCCEEDED(hr)) {
        return GXP_D3D8_OK;
    }
    switch (hr) {
    case D3DERR_WRONGTEXTUREFORMAT:
    case D3DERR_UNSUPPORTEDCOLOROPERATION:
    case D3DERR_UNSUPPORTEDCOLORARG:
    case D3DERR_UNSUPPORTEDALPHAOPERATION:
    case D3DERR_UNSUPPORTEDALPHAARG:
    case D3DERR_TOOMANYOPERATIONS:
    case D3DERR_CONFLICTINGTEXTUREFILTER:
    case D3DERR_UNSUPPORTEDFACTORVALUE:
    case D3DERR_CONFLICTINGRENDERSTATE:
    case D3DERR_UNSUPPORTEDTEXTUREFILTER:
    case DDERR_OUTOFVIDEOMEMORY:
        return GXP_D3D8_ERR_OUTOFVIDEOMEMORY;
    case DDERR_UNSUPPORTED:
        return GXP_D3D8_ERR_NOTAVAILABLE;
    case D3DERR_INITFAILED:
        return GXP_D3D8_ERR_OUTOFVIDEOMEMORY;
    default:
        return GXP_D3D8_ERR_INVALIDCALL;
    }
}

/* =========================================================================
 * Lightweight IDirectDrawSurface7 mip-chain adapter for D3D8 textures
 * ========================================================================= */

typedef struct GxpD3d7TexChain GxpD3d7TexChain;

typedef struct GxpD3d7TexNode {
    IDirectDrawSurface7 iface;
    GxpD3d7TexChain *chain;
    DWORD level_idx;
} GxpD3d7TexNode;

struct GxpD3d7TexChain {
    volatile LONG refcount;
    DWORD fmt_id;
    DWORD level_count;
    GxpD3d8TexLevel levels[GXP_D3D8_MAX_MIP_LEVELS];
    GxpD3d7TexNode nodes[GXP_D3D8_MAX_MIP_LEVELS];
    void *owner_ctx;
    GxpD3d8RefCallback on_addref;
    GxpD3d8RefCallback on_release;
};

static const IDirectDrawSurface7Vtbl g_d3d7_tex_vtbl;

static void fill_ddpf_for_fmt(DWORD fmt_id, DDPIXELFORMAT *pf) {
    zero_bytes(pf, (DWORD)sizeof(*pf));
    pf->dwSize = (DWORD)sizeof(DDPIXELFORMAT);
    switch (fmt_id) {
    case GXP_D3D8_FMT_A8R8G8B8:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 32u;
        pf->dwRBitMask = 0x00FF0000u;
        pf->dwGBitMask = 0x0000FF00u;
        pf->dwBBitMask = 0x000000FFu;
        pf->dwRGBAlphaBitMask = 0xFF000000u;
        break;
    case GXP_D3D8_FMT_X8R8G8B8:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 32u;
        pf->dwRBitMask = 0x00FF0000u;
        pf->dwGBitMask = 0x0000FF00u;
        pf->dwBBitMask = 0x000000FFu;
        pf->dwRGBAlphaBitMask = 0u;
        break;
    case GXP_D3D8_FMT_R5G6B5:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16u;
        pf->dwRBitMask = 0xF800u;
        pf->dwGBitMask = 0x07E0u;
        pf->dwBBitMask = 0x001Fu;
        pf->dwRGBAlphaBitMask = 0u;
        break;
    case GXP_D3D8_FMT_A1R5G5B5:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 16u;
        pf->dwRBitMask = 0x7C00u;
        pf->dwGBitMask = 0x03E0u;
        pf->dwBBitMask = 0x001Fu;
        pf->dwRGBAlphaBitMask = 0x8000u;
        break;
    case GXP_D3D8_FMT_X1R5G5B5:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16u;
        pf->dwRBitMask = 0x7C00u;
        pf->dwGBitMask = 0x03E0u;
        pf->dwBBitMask = 0x001Fu;
        pf->dwRGBAlphaBitMask = 0u;
        break;
    case GXP_D3D8_FMT_A4R4G4B4:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 16u;
        pf->dwRBitMask = 0x0F00u;
        pf->dwGBitMask = 0x00F0u;
        pf->dwBBitMask = 0x000Fu;
        pf->dwRGBAlphaBitMask = 0xF000u;
        break;
    default:
        break;
    }
}

static HRESULT STDMETHODCALLTYPE texnode_QueryInterface(
    IDirectDrawSurface7 *This, REFIID riid, void **ppv)
{
    (void)This; (void)riid;
    if (ppv != NULL) {
        *ppv = NULL;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE texnode_AddRef(IDirectDrawSurface7 *This) {
    GxpD3d7TexNode *node = (GxpD3d7TexNode *)This;
    GxpD3d7TexChain *ch;
    ULONG rc;
    if (node == NULL || node->chain == NULL) {
        return 0u;
    }
    ch = node->chain;
    rc = atomic_add_u32(&ch->refcount, 1);
    if (ch->on_addref != NULL) {
        ch->on_addref(ch->owner_ctx);
    }
    return rc;
}

static ULONG STDMETHODCALLTYPE texnode_Release(IDirectDrawSurface7 *This) {
    GxpD3d7TexNode *node = (GxpD3d7TexNode *)This;
    GxpD3d7TexChain *ch;
    GxpD3d8RefCallback on_rel;
    void *ctx;
    ULONG rc;
    if (node == NULL || node->chain == NULL) {
        return 0u;
    }
    ch = node->chain;
    on_rel = ch->on_release;
    ctx = ch->owner_ctx;
    rc = atomic_add_u32(&ch->refcount, -1);
    if (rc == 0u) {
        GlobalFree(ch);
    }
    if (on_rel != NULL) {
        on_rel(ctx);
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE texnode_GetAttachedSurface(
    IDirectDrawSurface7 *This, LPDDSCAPS2 caps, LPDIRECTDRAWSURFACE7 *out)
{
    GxpD3d7TexNode *node = (GxpD3d7TexNode *)This;
    GxpD3d7TexChain *ch;
    if (out != NULL) {
        *out = NULL;
    }
    if (node == NULL || node->chain == NULL || caps == NULL || out == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    ch = node->chain;
    if (node->level_idx + 1u >= ch->level_count) {
        return DDERR_NOTFOUND;
    }
    if ((caps->dwCaps & (DDSCAPS_TEXTURE | DDSCAPS_MIPMAP)) == 0u) {
        return DDERR_NOTFOUND;
    }
    (void)texnode_AddRef(&ch->nodes[node->level_idx + 1u].iface);
    *out = &ch->nodes[node->level_idx + 1u].iface;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE texnode_GetSurfaceDesc(
    IDirectDrawSurface7 *This, LPDDSURFACEDESC2 desc)
{
    GxpD3d7TexNode *node = (GxpD3d7TexNode *)This;
    GxpD3d7TexChain *ch;
    const GxpD3d8TexLevel *lv;
    if (node == NULL || node->chain == NULL || desc == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    ch = node->chain;
    lv = &ch->levels[node->level_idx];
    zero_bytes(desc, (DWORD)sizeof(*desc));
    desc->dwSize = (DWORD)sizeof(DDSURFACEDESC2);
    desc->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    desc->dwWidth = lv->width;
    desc->dwHeight = lv->height;
    desc->lPitch = (LONG)lv->pitch;
    desc->ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
    if (ch->level_count > 1u) {
        desc->ddsCaps.dwCaps |= DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
        if (node->level_idx == 0u) {
            desc->dwFlags |= DDSD_MIPMAPCOUNT;
            desc->dwMipMapCount = ch->level_count;
        } else {
            desc->ddsCaps.dwCaps2 = DDSCAPS2_MIPMAPSUBLEVEL;
        }
    }
    fill_ddpf_for_fmt(ch->fmt_id, &desc->ddpfPixelFormat);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE texnode_Lock(
    IDirectDrawSurface7 *This, LPRECT rect, LPDDSURFACEDESC2 desc,
    DWORD flags, HANDLE ev)
{
    GxpD3d7TexNode *node = (GxpD3d7TexNode *)This;
    HRESULT hr;
    (void)rect; (void)flags; (void)ev;
    if (node == NULL || node->chain == NULL || desc == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = texnode_GetSurfaceDesc(This, desc);
    if (FAILED(hr)) {
        return hr;
    }
    desc->lpSurface = node->chain->levels[node->level_idx].bits;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE texnode_Unlock(
    IDirectDrawSurface7 *This, LPRECT rect)
{
    (void)This; (void)rect;
    return DD_OK;
}

static const IDirectDrawSurface7Vtbl g_d3d7_tex_vtbl = {
    .QueryInterface = texnode_QueryInterface,
    .AddRef = texnode_AddRef,
    .Release = texnode_Release,
    .GetAttachedSurface = texnode_GetAttachedSurface,
    .GetSurfaceDesc = texnode_GetSurfaceDesc,
    .Lock = texnode_Lock,
    .Unlock = texnode_Unlock
};

/* =========================================================================
 * Public bridge API called by d3d8.c
 * ========================================================================= */

BOOL gxp_d3d7_dllmain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    return g9d3d7_dllmain(hinst, reason, reserved);
}

HRESULT gxp_d3d7_create(DWORD width, DWORD height, int auto_z, void **out_dev) {
    IDirect3DDevice7 *d7 = NULL;
    HRESULT hr;
    if (out_dev == NULL) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }
    *out_dev = NULL;
    hr = G9D3DCreateDevice7(width, height, &d7);
    if (FAILED(hr) || d7 == NULL) {
        return map_d3d7_hr(hr);
    }
    /* Direct3D 8 defaults ZENABLE to TRUE when EnableAutoDepthStencil is set. */
    hr = IDirect3DDevice7_SetRenderState(d7, D3DRENDERSTATE_ZENABLE,
                                         auto_z ? (DWORD)D3DZB_TRUE : (DWORD)D3DZB_FALSE);
    if (FAILED(hr)) {
        IDirect3DDevice7_Release(d7);
        return map_d3d7_hr(hr);
    }
    *out_dev = (void *)d7;
    return GXP_D3D8_OK;
}

void gxp_d3d7_destroy(void *dev) {
    if (dev != NULL) {
        IDirect3DDevice7_Release((IDirect3DDevice7 *)dev);
    }
}

HRESULT gxp_d3d7_begin_scene(void *dev) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_BeginScene((IDirect3DDevice7 *)dev));
}

HRESULT gxp_d3d7_end_scene(void *dev) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_EndScene((IDirect3DDevice7 *)dev));
}

HRESULT gxp_d3d7_clear(void *dev, DWORD count, const void *rects16,
                       DWORD flags, DWORD color, float z, DWORD stencil) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_Clear((IDirect3DDevice7 *)dev,
                                              count,
                                              (D3DRECT *)(ULONG_PTR)rects16,
                                              flags, (D3DCOLOR)color,
                                              (D3DVALUE)z, stencil));
}

HRESULT gxp_d3d7_set_viewport(void *dev, const void *vp24) {
    D3DVIEWPORT7 vp;
    if (dev == NULL || vp24 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    copy_bytes(&vp, vp24, (DWORD)sizeof(vp));
    return map_d3d7_hr(IDirect3DDevice7_SetViewport((IDirect3DDevice7 *)dev, &vp));
}

HRESULT gxp_d3d7_get_viewport(void *dev, void *vp24) {
    D3DVIEWPORT7 vp;
    HRESULT hr;
    if (dev == NULL || vp24 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    hr = IDirect3DDevice7_GetViewport((IDirect3DDevice7 *)dev, &vp);
    if (SUCCEEDED(hr)) {
        copy_bytes(vp24, &vp, (DWORD)sizeof(vp));
    }
    return map_d3d7_hr(hr);
}

static int translate_transform_state(DWORD d3d8_state, D3DTRANSFORMSTATETYPE *out) {
    if (d3d8_state == 256u) {
        *out = D3DTRANSFORMSTATE_WORLD;
        return 1;
    }
    if (d3d8_state >= 257u && d3d8_state <= 259u) {
        *out = (D3DTRANSFORMSTATETYPE)(D3DTRANSFORMSTATE_WORLD1 + (d3d8_state - 257u));
        return 1;
    }
    if (d3d8_state == 2u || d3d8_state == 3u ||
        (d3d8_state >= 16u && d3d8_state <= 23u)) {
        *out = (D3DTRANSFORMSTATETYPE)d3d8_state;
        return 1;
    }
    return 0;
}

HRESULT gxp_d3d7_set_transform(void *dev, DWORD d3d8_state, const void *mat64) {
    D3DTRANSFORMSTATETYPE st;
    D3DMATRIX m;
    if (dev == NULL || mat64 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    if (!translate_transform_state(d3d8_state, &st)) return GXP_D3D8_ERR_INVALIDCALL;
    copy_bytes(&m, mat64, (DWORD)sizeof(m));
    return map_d3d7_hr(IDirect3DDevice7_SetTransform((IDirect3DDevice7 *)dev, st, &m));
}

HRESULT gxp_d3d7_get_transform(void *dev, DWORD d3d8_state, void *mat64) {
    D3DTRANSFORMSTATETYPE st;
    D3DMATRIX m;
    HRESULT hr;
    if (dev == NULL || mat64 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    if (!translate_transform_state(d3d8_state, &st)) return GXP_D3D8_ERR_INVALIDCALL;
    hr = IDirect3DDevice7_GetTransform((IDirect3DDevice7 *)dev, st, &m);
    if (SUCCEEDED(hr)) {
        copy_bytes(mat64, &m, (DWORD)sizeof(m));
    }
    return map_d3d7_hr(hr);
}

HRESULT gxp_d3d7_mul_transform(void *dev, DWORD d3d8_state, const void *mat64) {
    D3DTRANSFORMSTATETYPE st;
    D3DMATRIX m;
    if (dev == NULL || mat64 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    if (!translate_transform_state(d3d8_state, &st)) return GXP_D3D8_ERR_INVALIDCALL;
    copy_bytes(&m, mat64, (DWORD)sizeof(m));
    return map_d3d7_hr(IDirect3DDevice7_MultiplyTransform((IDirect3DDevice7 *)dev, st, &m));
}

HRESULT gxp_d3d7_set_material(void *dev, const void *mat68) {
    D3DMATERIAL7 m;
    if (dev == NULL || mat68 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    copy_bytes(&m, mat68, (DWORD)sizeof(m));
    return map_d3d7_hr(IDirect3DDevice7_SetMaterial((IDirect3DDevice7 *)dev, &m));
}

HRESULT gxp_d3d7_get_material(void *dev, void *mat68) {
    D3DMATERIAL7 m;
    HRESULT hr;
    if (dev == NULL || mat68 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    hr = IDirect3DDevice7_GetMaterial((IDirect3DDevice7 *)dev, &m);
    if (SUCCEEDED(hr)) {
        copy_bytes(mat68, &m, (DWORD)sizeof(m));
    }
    return map_d3d7_hr(hr);
}

HRESULT gxp_d3d7_set_light(void *dev, DWORD index, const void *light104) {
    D3DLIGHT7 l;
    if (dev == NULL || light104 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    copy_bytes(&l, light104, (DWORD)sizeof(l));
    return map_d3d7_hr(IDirect3DDevice7_SetLight((IDirect3DDevice7 *)dev, index, &l));
}

HRESULT gxp_d3d7_get_light(void *dev, DWORD index, void *light104) {
    D3DLIGHT7 l;
    HRESULT hr;
    if (dev == NULL || light104 == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    hr = IDirect3DDevice7_GetLight((IDirect3DDevice7 *)dev, index, &l);
    if (SUCCEEDED(hr)) {
        copy_bytes(light104, &l, (DWORD)sizeof(l));
    }
    return map_d3d7_hr(hr);
}

HRESULT gxp_d3d7_light_enable(void *dev, DWORD index, BOOL enable) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_LightEnable((IDirect3DDevice7 *)dev, index, enable));
}

HRESULT gxp_d3d7_get_light_enable(void *dev, DWORD index, BOOL *enable) {
    if (dev == NULL || enable == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_GetLightEnable((IDirect3DDevice7 *)dev, index, enable));
}

HRESULT gxp_d3d7_set_clip_plane(void *dev, DWORD index, const float plane[4]) {
    D3DVALUE eq[4];
    DWORD i;
    if (dev == NULL || plane == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    for (i = 0u; i < 4u; ++i) eq[i] = (D3DVALUE)plane[i];
    return map_d3d7_hr(IDirect3DDevice7_SetClipPlane((IDirect3DDevice7 *)dev, index, eq));
}

HRESULT gxp_d3d7_get_clip_plane(void *dev, DWORD index, float plane[4]) {
    D3DVALUE eq[4];
    HRESULT hr;
    DWORD i;
    if (dev == NULL || plane == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    hr = IDirect3DDevice7_GetClipPlane((IDirect3DDevice7 *)dev, index, eq);
    if (SUCCEEDED(hr)) {
        for (i = 0u; i < 4u; ++i) plane[i] = (float)eq[i];
    }
    return map_d3d7_hr(hr);
}

HRESULT gxp_d3d7_set_render_state(void *dev, DWORD d3d8_rs, DWORD value) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;

    /* Handle D3D8-specific render states cleanly without faking unsupported modes. */
    switch (d3d8_rs) {
    case 153u: /* D3DRS_SOFTWAREVERTEXPROCESSING */
        return (value != 0u) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    case 168u: /* D3DRS_COLORWRITEENABLE */
        return (value == 0x0Fu || value == 0x07u) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    case 171u: /* D3DRS_BLENDOP */
        return (value == 1u) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE; /* D3DBLENDOP_ADD */
    case 142u: /* D3DRS_LOCALVIEWER (harmless while SPECULARENABLE == FALSE) */
        return GXP_D3D8_OK;
    case 146u: /* D3DRS_SPECULARMATERIALSOURCE */
        return (value <= 2u) ? GXP_D3D8_OK : GXP_D3D8_ERR_INVALIDCALL;
    case 30u:  /* D3DRS_ZVISIBLE */
    case 156u: /* D3DRS_POINTSPRITEENABLE */
    case 157u: /* D3DRS_POINTSCALEENABLE */
    case 161u: /* D3DRS_MULTISAMPLEANTIALIAS */
    case 167u: /* D3DRS_INDEXEDVERTEXBLENDENABLE */
        return (value == 0u) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    case 162u: /* D3DRS_MULTISAMPLEMASK */
        return (value == 0xFFFFFFFFu) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    default:
        break;
    }

    /* Reject legacy D3D7-only render state IDs that do not exist in D3D8. */
    if (d3d8_rs <= 6u || d3d8_rs == 11u || d3d8_rs == 12u || d3d8_rs == 13u ||
        d3d8_rs == 17u || d3d8_rs == 18u || d3d8_rs == 21u || d3d8_rs == 41u ||
        d3d8_rs == 42u || d3d8_rs == 44u || d3d8_rs == 45u || d3d8_rs == 46u) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }

    return map_d3d7_hr(IDirect3DDevice7_SetRenderState((IDirect3DDevice7 *)dev,
                                                       (D3DRENDERSTATETYPE)d3d8_rs,
                                                       value));
}

HRESULT gxp_d3d7_get_render_state(void *dev, DWORD d3d8_rs, DWORD *value) {
    if (dev == NULL || value == NULL) return GXP_D3D8_ERR_INVALIDCALL;

    switch (d3d8_rs) {
    case 153u: *value = 1u; return GXP_D3D8_OK;
    case 168u: *value = 0x0Fu; return GXP_D3D8_OK;
    case 171u: *value = 1u; return GXP_D3D8_OK;
    case 142u: *value = 1u; return GXP_D3D8_OK;
    case 146u: *value = 2u; return GXP_D3D8_OK;
    case 30u:
    case 156u:
    case 157u:
    case 161u:
    case 167u:
        *value = 0u; return GXP_D3D8_OK;
    case 162u: *value = 0xFFFFFFFFu; return GXP_D3D8_OK;
    default:
        break;
    }

    if (d3d8_rs <= 6u || d3d8_rs == 11u || d3d8_rs == 12u || d3d8_rs == 13u ||
        d3d8_rs == 17u || d3d8_rs == 18u || d3d8_rs == 21u || d3d8_rs == 41u ||
        d3d8_rs == 42u || d3d8_rs == 44u || d3d8_rs == 45u || d3d8_rs == 46u) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }

    return map_d3d7_hr(IDirect3DDevice7_GetRenderState((IDirect3DDevice7 *)dev,
                                                       (D3DRENDERSTATETYPE)d3d8_rs,
                                                       value));
}

HRESULT gxp_d3d7_set_tss(void *dev, DWORD stage, DWORD d3d8_tss, DWORD value) {
    DWORD mapped = value;
    if (dev == NULL || stage >= G9D3D_MAX_STAGES) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }

    if (stage != 0u) {
        if ((d3d8_tss == (DWORD)D3DTSS_COLOROP || d3d8_tss == (DWORD)D3DTSS_ALPHAOP) &&
            value == (DWORD)D3DTOP_DISABLE) {
            return GXP_D3D8_OK;
        }
        return GXP_D3D8_ERR_NOTAVAILABLE;
    }

    if (d3d8_tss == 12u) { /* Removed D3D7 D3DTSS_ADDRESS */
        return GXP_D3D8_ERR_INVALIDCALL;
    }
    if (d3d8_tss == 25u) { /* D3DTSS_ADDRESSW */
        return (value == (DWORD)D3DTADDRESS_WRAP || value == (DWORD)D3DTADDRESS_CLAMP)
            ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    }
    if (d3d8_tss == 28u) { /* D3DTSS_RESULTARG */
        return (value == (DWORD)D3DTA_CURRENT) ? GXP_D3D8_OK : GXP_D3D8_ERR_NOTAVAILABLE;
    }
    if (d3d8_tss == 26u || d3d8_tss == 27u) { /* COLORARG0 / ALPHAARG0 */
        return GXP_D3D8_ERR_NOTAVAILABLE;
    }

    /* Translate D3D8 D3DTEXTUREFILTERTYPE (0=NONE, 1=POINT, 2=LINEAR) to D3D7. */
    if (d3d8_tss == (DWORD)D3DTSS_MAGFILTER) {
        if (value == 0u || value == 1u) mapped = (DWORD)D3DTFG_POINT;
        else if (value == 2u) mapped = (DWORD)D3DTFG_LINEAR;
        else if (value <= 5u) return GXP_D3D8_ERR_UNSUPPORTEDTEXFILTER;
        else return GXP_D3D8_ERR_INVALIDCALL;
    } else if (d3d8_tss == (DWORD)D3DTSS_MINFILTER) {
        if (value == 0u || value == 1u) mapped = (DWORD)D3DTFN_POINT;
        else if (value == 2u) mapped = (DWORD)D3DTFN_LINEAR;
        else if (value <= 5u) return GXP_D3D8_ERR_UNSUPPORTEDTEXFILTER;
        else return GXP_D3D8_ERR_INVALIDCALL;
    } else if (d3d8_tss == (DWORD)D3DTSS_MIPFILTER) {
        if (value == 0u) mapped = (DWORD)D3DTFP_NONE;
        else if (value == 1u) mapped = (DWORD)D3DTFP_POINT;
        else if (value <= 5u) return GXP_D3D8_ERR_UNSUPPORTEDTEXFILTER;
        else return GXP_D3D8_ERR_INVALIDCALL;
    }

    return map_d3d7_hr(IDirect3DDevice7_SetTextureStageState((IDirect3DDevice7 *)dev,
                                                             stage,
                                                             (D3DTEXTURESTAGESTATETYPE)d3d8_tss,
                                                             mapped));
}

HRESULT gxp_d3d7_get_tss(void *dev, DWORD stage, DWORD d3d8_tss, DWORD *value) {
    DWORD raw = 0u;
    HRESULT hr;
    if (dev == NULL || value == NULL || stage >= G9D3D_MAX_STAGES) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }
    if (stage != 0u) {
        if (d3d8_tss == (DWORD)D3DTSS_COLOROP || d3d8_tss == (DWORD)D3DTSS_ALPHAOP) {
            *value = (DWORD)D3DTOP_DISABLE;
            return GXP_D3D8_OK;
        }
        return GXP_D3D8_ERR_NOTAVAILABLE;
    }
    if (d3d8_tss == 12u) return GXP_D3D8_ERR_INVALIDCALL;
    if (d3d8_tss == 25u) { *value = (DWORD)D3DTADDRESS_WRAP; return GXP_D3D8_OK; }
    if (d3d8_tss == 28u) { *value = (DWORD)D3DTA_CURRENT; return GXP_D3D8_OK; }
    if (d3d8_tss == 26u || d3d8_tss == 27u) return GXP_D3D8_ERR_NOTAVAILABLE;

    hr = IDirect3DDevice7_GetTextureStageState((IDirect3DDevice7 *)dev,
                                               stage,
                                               (D3DTEXTURESTAGESTATETYPE)d3d8_tss,
                                               &raw);
    if (FAILED(hr)) {
        return map_d3d7_hr(hr);
    }
    if (d3d8_tss == (DWORD)D3DTSS_MAGFILTER) {
        *value = (raw == (DWORD)D3DTFG_LINEAR) ? 2u : 1u;
    } else if (d3d8_tss == (DWORD)D3DTSS_MINFILTER) {
        *value = (raw == (DWORD)D3DTFN_LINEAR) ? 2u : 1u;
    } else if (d3d8_tss == (DWORD)D3DTSS_MIPFILTER) {
        *value = (raw == (DWORD)D3DTFP_POINT) ? 1u : 0u;
    } else {
        *value = raw;
    }
    return GXP_D3D8_OK;
}

void *gxp_d3d7_tex_create(DWORD fmt_id, DWORD level_count,
                          const GxpD3d8TexLevel *levels,
                          void *owner_ctx,
                          GxpD3d8RefCallback on_addref,
                          GxpD3d8RefCallback on_release)
{
    GxpD3d7TexChain *ch;
    DWORD i;
    if (levels == NULL || level_count == 0u || level_count > GXP_D3D8_MAX_MIP_LEVELS) {
        return NULL;
    }
    ch = (GxpD3d7TexChain *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                        (SIZE_T)sizeof(GxpD3d7TexChain));
    if (ch == NULL) {
        return NULL;
    }
    ch->refcount = 1;
    ch->fmt_id = fmt_id;
    ch->level_count = level_count;
    ch->owner_ctx = owner_ctx;
    ch->on_addref = on_addref;
    ch->on_release = on_release;
    for (i = 0u; i < level_count; ++i) {
        ch->levels[i] = levels[i];
        ch->nodes[i].iface.lpVtbl = (IDirectDrawSurface7Vtbl *)&g_d3d7_tex_vtbl;
        ch->nodes[i].chain = ch;
        ch->nodes[i].level_idx = i;
    }
    return (void *)ch;
}

void gxp_d3d7_tex_release(void *tex_adapter) {
    GxpD3d7TexChain *ch = (GxpD3d7TexChain *)tex_adapter;
    if (ch == NULL) {
        return;
    }
    /* Release the owner's own reference without re-entering owner callbacks. */
    if (atomic_add_u32(&ch->refcount, -1) == 0u) {
        GlobalFree(ch);
    }
}

HRESULT gxp_d3d7_set_texture(void *dev, void *tex_adapter) {
    GxpD3d7TexChain *ch = (GxpD3d7TexChain *)tex_adapter;
    IDirectDrawSurface7 *surf = (ch != NULL) ? &ch->nodes[0].iface : NULL;
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_SetTexture((IDirect3DDevice7 *)dev, 0u, surf));
}

void *gxp_d3d7_get_texture_owner(void *dev) {
    G9D3DDevice7 *d7 = device_from_iface((IDirect3DDevice7 *)dev);
    GxpD3d7TexNode *node;
    if (d7 == NULL || d7->tex0 == NULL) {
        return NULL;
    }
    node = (GxpD3d7TexNode *)d7->tex0;
    return (node->chain != NULL) ? node->chain->owner_ctx : NULL;
}

typedef struct GxpPsSavedState {
    int active;
    DWORD tss_colorop;
    DWORD tss_colorarg1;
    DWORD tss_colorarg2;
    DWORD tss_alphaop;
    DWORD tss_alphaarg1;
    DWORD tss_alphaarg2;
    DWORD texture_factor;
} GxpPsSavedState;

/* Lower a validated PS1.1 program mode directly onto G9D3DDevice7 combiner
 * fields without touching state-block recording or user-visible TSS state.
 * Unbound tex0 under tex t0 lowers to D3D8 PS1.1 (0, 0, 0, 1) semantics.
 */
static HRESULT ps_begin_lower(G9D3DDevice7 *d7, DWORD ps_mode, GxpPsSavedState *saved) {
    saved->active = 0;
    if (d7 == NULL) {
        return GXP_D3D8_ERR_INVALIDCALL;
    }
    if (ps_mode == GXP_D3D8_PS_NONE) {
        return GXP_D3D8_OK;
    }

    saved->tss_colorop    = d7->tss_colorop;
    saved->tss_colorarg1  = d7->tss_colorarg1;
    saved->tss_colorarg2  = d7->tss_colorarg2;
    saved->tss_alphaop    = d7->tss_alphaop;
    saved->tss_alphaarg1  = d7->tss_alphaarg1;
    saved->tss_alphaarg2  = d7->tss_alphaarg2;
    saved->texture_factor = d7->texture_factor;

    switch (ps_mode) {
    case GXP_D3D8_PS_DIFFUSE:
        d7->tss_colorop   = (DWORD)D3DTOP_DISABLE;
        d7->tss_colorarg1 = (DWORD)D3DTA_DIFFUSE;
        d7->tss_colorarg2 = (DWORD)D3DTA_CURRENT;
        d7->tss_alphaop   = (DWORD)D3DTOP_DISABLE;
        d7->tss_alphaarg1 = (DWORD)D3DTA_DIFFUSE;
        d7->tss_alphaarg2 = (DWORD)D3DTA_CURRENT;
        saved->active = 1;
        return GXP_D3D8_OK;

    case GXP_D3D8_PS_TEXTURE:
        if (d7->tex0 != NULL) {
            d7->tss_colorop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_colorarg1 = (DWORD)D3DTA_TEXTURE;
            d7->tss_colorarg2 = (DWORD)D3DTA_DIFFUSE;
            d7->tss_alphaop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_alphaarg1 = (DWORD)D3DTA_TEXTURE;
            d7->tss_alphaarg2 = (DWORD)D3DTA_DIFFUSE;
        } else {
            d7->texture_factor = 0xFF000000u;
            d7->tss_colorop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_colorarg1 = (DWORD)D3DTA_TFACTOR;
            d7->tss_colorarg2 = (DWORD)D3DTA_DIFFUSE;
            d7->tss_alphaop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_alphaarg1 = (DWORD)D3DTA_TFACTOR;
            d7->tss_alphaarg2 = (DWORD)D3DTA_DIFFUSE;
        }
        saved->active = 1;
        return GXP_D3D8_OK;

    case GXP_D3D8_PS_MODULATE:
        if (d7->tex0 != NULL) {
            d7->tss_colorop   = (DWORD)D3DTOP_MODULATE;
            d7->tss_colorarg1 = (DWORD)D3DTA_TEXTURE;
            d7->tss_colorarg2 = (DWORD)D3DTA_DIFFUSE;
            d7->tss_alphaop   = (DWORD)D3DTOP_MODULATE;
            d7->tss_alphaarg1 = (DWORD)D3DTA_TEXTURE;
            d7->tss_alphaarg2 = (DWORD)D3DTA_DIFFUSE;
        } else {
            d7->texture_factor = 0xFF000000u;
            d7->tss_colorop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_colorarg1 = (DWORD)D3DTA_TFACTOR;
            d7->tss_colorarg2 = (DWORD)D3DTA_DIFFUSE;
            d7->tss_alphaop   = (DWORD)D3DTOP_SELECTARG1;
            d7->tss_alphaarg1 = (DWORD)D3DTA_DIFFUSE;
            d7->tss_alphaarg2 = (DWORD)D3DTA_DIFFUSE;
        }
        saved->active = 1;
        return GXP_D3D8_OK;

    default:
        return GXP_D3D8_ERR_NOTAVAILABLE;
    }
}

static void ps_end_lower(G9D3DDevice7 *d7, const GxpPsSavedState *saved) {
    if (d7 != NULL && saved->active != 0) {
        d7->tss_colorop    = saved->tss_colorop;
        d7->tss_colorarg1  = saved->tss_colorarg1;
        d7->tss_colorarg2  = saved->tss_colorarg2;
        d7->tss_alphaop    = saved->tss_alphaop;
        d7->tss_alphaarg1  = saved->tss_alphaarg1;
        d7->tss_alphaarg2  = saved->tss_alphaarg2;
        d7->texture_factor = saved->texture_factor;
    }
}

HRESULT gxp_d3d7_validate_device(void *dev, DWORD ps_mode, DWORD *passes) {
    G9D3DDevice7 *d7;
    GxpPsSavedState saved;
    HRESULT hr;
    if (dev == NULL || passes == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    d7 = device_from_iface((IDirect3DDevice7 *)dev);
    hr = ps_begin_lower(d7, ps_mode, &saved);
    if (FAILED(hr)) {
        *passes = 0u;
        return hr;
    }
    hr = map_d3d7_hr(IDirect3DDevice7_ValidateDevice((IDirect3DDevice7 *)dev, passes));
    ps_end_lower(d7, &saved);
    return hr;
}

int gxp_d3d7_decode_fvf(DWORD d3d8_fvf, DWORD *out_stride) {
    G9D3DFvfLayout layout;
    /* Reject programmable shader handles (bit 0), D3DFVF_PSIZE (0x20),
     * D3DFVF_LASTBETA_UBYTE4 (0x1000), and vertex-blend position masks. */
    if ((d3d8_fvf & 0x00001021u) != 0u) {
        return 0;
    }
    if (!g9d3d_decode_fvf(d3d8_fvf, 0, &layout)) {
        return 0;
    }
    if (out_stride != NULL) {
        *out_stride = layout.stride;
    }
    return 1;
}

HRESULT gxp_d3d7_draw_prim(void *dev, DWORD prim_type, DWORD fvf,
                           DWORD ps_mode, const void *verts, DWORD vcount) {
    G9D3DDevice7 *d7;
    GxpPsSavedState saved;
    HRESULT hr;
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    d7 = device_from_iface((IDirect3DDevice7 *)dev);
    hr = ps_begin_lower(d7, ps_mode, &saved);
    if (FAILED(hr)) return hr;
    hr = map_d3d7_hr(IDirect3DDevice7_DrawPrimitive((IDirect3DDevice7 *)dev,
                                                    (D3DPRIMITIVETYPE)prim_type,
                                                    fvf,
                                                    (void *)(ULONG_PTR)verts,
                                                    vcount, 0u));
    ps_end_lower(d7, &saved);
    return hr;
}

HRESULT gxp_d3d7_draw_indexed_prim(void *dev, DWORD prim_type, DWORD fvf,
                                   DWORD ps_mode, const void *verts, DWORD vcount,
                                   const WORD *indices, DWORD icount) {
    G9D3DDevice7 *d7;
    GxpPsSavedState saved;
    HRESULT hr;
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    d7 = device_from_iface((IDirect3DDevice7 *)dev);
    hr = ps_begin_lower(d7, ps_mode, &saved);
    if (FAILED(hr)) return hr;
    hr = map_d3d7_hr(IDirect3DDevice7_DrawIndexedPrimitive((IDirect3DDevice7 *)dev,
                                                           (D3DPRIMITIVETYPE)prim_type,
                                                           fvf,
                                                           (void *)(ULONG_PTR)verts,
                                                           vcount,
                                                           (WORD *)(ULONG_PTR)indices,
                                                           icount, 0u));
    ps_end_lower(d7, &saved);
    return hr;
}

HRESULT gxp_d3d7_present(void *dev, HDC hdc, INT x, INT y) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(G9D3DPresent((IDirect3DDevice7 *)dev, hdc, x, y));
}

HRESULT gxp_d3d7_read_pixel(void *dev, DWORD x, DWORD y, DWORD *argb) {
    D3DCOLOR c = 0u;
    HRESULT hr;
    if (dev == NULL || argb == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    hr = G9D3DReadPixel((IDirect3DDevice7 *)dev, x, y, &c);
    if (SUCCEEDED(hr)) {
        *argb = (DWORD)c;
    }
    return map_d3d7_hr(hr);
}

int gxp_d3d7_blit_rect(DWORD x, DWORD y, DWORD w, DWORD h,
                       const DWORD *argb_src, DWORD pitch_pixels) {
    /* Tile into <= G9_TILE (256x256) blocks required by g9_blit(). */
    DWORD oy;
    for (oy = 0u; oy < h; oy += G9_TILE) {
        DWORD th = h - oy;
        DWORD ox;
        if (th > G9_TILE) th = G9_TILE;
        for (ox = 0u; ox < w; ox += G9_TILE) {
            DWORD tw = w - ox;
            if (tw > G9_TILE) tw = G9_TILE;
            if (!g9_blit((unsigned)(x + ox), (unsigned)(y + oy),
                         (unsigned)tw, (unsigned)th, 0u,
                         (const unsigned *)(argb_src + oy * pitch_pixels + ox),
                         (unsigned)pitch_pixels)) {
                return 0;
            }
        }
    }
    return 1;
}

HRESULT gxp_d3d7_begin_sb(void *dev) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_BeginStateBlock((IDirect3DDevice7 *)dev));
}

HRESULT gxp_d3d7_end_sb(void *dev, DWORD *token) {
    if (dev == NULL || token == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_EndStateBlock((IDirect3DDevice7 *)dev, token));
}

HRESULT gxp_d3d7_apply_sb(void *dev, DWORD token) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_ApplyStateBlock((IDirect3DDevice7 *)dev, token));
}

HRESULT gxp_d3d7_capture_sb(void *dev, DWORD token) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_CaptureStateBlock((IDirect3DDevice7 *)dev, token));
}

HRESULT gxp_d3d7_delete_sb(void *dev, DWORD token) {
    if (dev == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_DeleteStateBlock((IDirect3DDevice7 *)dev, token));
}

HRESULT gxp_d3d7_create_sb(void *dev, DWORD type, DWORD *token) {
    if (dev == NULL || token == NULL) return GXP_D3D8_ERR_INVALIDCALL;
    return map_d3d7_hr(IDirect3DDevice7_CreateStateBlock((IDirect3DDevice7 *)dev,
                                                         (D3DSTATEBLOCKTYPE)type, token));
}
