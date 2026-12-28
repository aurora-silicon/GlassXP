/* Optional Direct3D 9 pixel readback conformance backend.
 * Dynamically loads d3d9.dll so stock Windows 2000 Pro SP4 (which lacks
 * DirectX 9) cleanly reports unavailable without crashing.
 */
#define COBJMACROS
#include "gxpdraw.h"
#include <d3d9.h>

typedef IDirect3D9 *(WINAPI *PFN_Direct3DCreate9)(UINT);

typedef struct {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
} D3d9Vertex;

#define D3D9_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

#define D3D9_PS_DST(rtype, num) \
    (0x80000000u | ((DWORD)(rtype) << 28) | (DWORD)D3DSP_WRITEMASK_ALL | (DWORD)(num))
#define D3D9_PS_SRC(rtype, num) \
    (0x80000000u | ((DWORD)(rtype) << 28) | (DWORD)D3DSP_NOSWIZZLE | (DWORD)(num))

#define D3D9_PS_TFACTOR_R 32u
#define D3D9_PS_TFACTOR_G 224u
#define D3D9_PS_TFACTOR_B 224u
#define D3D9_PS_TFACTOR_RGB 0x20E0E0u

#define D3D9_PS_DIFF_R 200u
#define D3D9_PS_DIFF_G 56u
#define D3D9_PS_DIFF_B 176u
#define D3D9_PS_DIFF_RGB 0xC838B0u

#define D3D9_PS_MOD_TL_RGB 0xE8140Au
#define D3D9_PS_MOD_TR_RGB 0x28740Au
#define D3D9_PS_MOD_BL_RGB 0x28343Au
#define D3D9_PS_MOD_BR_RGB 0xE8740Au

static void *d3d9_sym(HMODULE hm, const char *name) {
    union {
        FARPROC fp;
        void *vp;
    } u;
    u.fp = GetProcAddress(hm, name);
    return u.vp;
}

typedef struct {
    unsigned bpp;
    uint32_t r_mask, g_mask, b_mask, a_mask;
    const char *name;
} D3d9FmtInfo;

static int d3d9_fmt_info(D3DFORMAT fmt, D3d9FmtInfo *out) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8:
        *out = (D3d9FmtInfo){ 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u, "A8R8G8B8" };
        return 1;
    case D3DFMT_X8R8G8B8:
        *out = (D3d9FmtInfo){ 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0u, "X8R8G8B8" };
        return 1;
    case D3DFMT_A8B8G8R8:
        *out = (D3d9FmtInfo){ 32, 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u, "A8B8G8R8" };
        return 1;
    case D3DFMT_X8B8G8R8:
        *out = (D3d9FmtInfo){ 32, 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0u, "X8B8G8R8" };
        return 1;
    case D3DFMT_R8G8B8:
        *out = (D3d9FmtInfo){ 24, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0u, "R8G8B8" };
        return 1;
    case D3DFMT_R5G6B5:
        *out = (D3d9FmtInfo){ 16, 0xF800u, 0x07E0u, 0x001Fu, 0u, "R5G6B5" };
        return 1;
    case D3DFMT_X1R5G5B5:
        *out = (D3d9FmtInfo){ 16, 0x7C00u, 0x03E0u, 0x001Fu, 0u, "X1R5G5B5" };
        return 1;
    case D3DFMT_A1R5G5B5:
        *out = (D3d9FmtInfo){ 16, 0x7C00u, 0x03E0u, 0x001Fu, 0x8000u, "A1R5G5B5" };
        return 1;
    default:
        return 0;
    }
}

static unsigned d3d9_depth_bits(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_D32:
    case D3DFMT_D32F_LOCKABLE: return 32;
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
    case D3DFMT_D24X4S4: return 24;
    case D3DFMT_D16:
    case D3DFMT_D16_LOCKABLE: return 16;
    case D3DFMT_D15S1: return 15;
    default: return 0;
    }
}

static D3DFORMAT pick_d3d9_depth(IDirect3D9 *d3d, D3DDEVTYPE devtype,
                                 D3DFORMAT adapter_fmt, D3DFORMAT bb_fmt) {
    static const D3DFORMAT candidates[] = {
        D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D16, D3DFMT_D15S1, D3DFMT_D32
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (SUCCEEDED(IDirect3D9_CheckDeviceFormat(d3d, D3DADAPTER_DEFAULT, devtype,
                          adapter_fmt, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE,
                          candidates[i])) &&
            SUCCEEDED(IDirect3D9_CheckDepthStencilMatch(d3d, D3DADAPTER_DEFAULT, devtype,
                          adapter_fmt, bb_fmt, candidates[i]))) {
            return candidates[i];
        }
    }
    return D3DFMT_D16;
}

static HRESULT try_create_d3d9_dev(IDirect3D9 *d3d, HWND hwnd, D3DDEVTYPE devtype,
                                   D3DFORMAT adapter_fmt, IDirect3DDevice9 **out_dev,
                                   D3DFORMAT *out_zfmt, int *out_lockable) {
    *out_dev = NULL;
    D3DCAPS9 caps;
    memset(&caps, 0, sizeof(caps));
    HRESULT hr = IDirect3D9_GetDeviceCaps(d3d, D3DADAPTER_DEFAULT, devtype, &caps);
    if (FAILED(hr))
        return hr;

    D3DFORMAT bb_fmts[3];
    int n_bb = 0;
    bb_fmts[n_bb++] = adapter_fmt;
    if (adapter_fmt == D3DFMT_R8G8B8)
        bb_fmts[n_bb++] = D3DFMT_X8R8G8B8;
    bb_fmts[n_bb++] = D3DFMT_UNKNOWN;

    DWORD vp_modes[2];
    int n_vp = 0;
    if (devtype == D3DDEVTYPE_HAL && (caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT))
        vp_modes[n_vp++] = D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;
    vp_modes[n_vp++] = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;

    static const DWORD pp_flags[2] = { D3DPRESENTFLAG_LOCKABLE_BACKBUFFER, 0 };

    for (int b = 0; b < n_bb; ++b) {
        D3DFORMAT match_fmt = (bb_fmts[b] == D3DFMT_UNKNOWN) ? adapter_fmt : bb_fmts[b];
        D3DFORMAT zfmt = pick_d3d9_depth(d3d, devtype, adapter_fmt, match_fmt);
        for (int f = 0; f < 2; ++f) {
            for (int v = 0; v < n_vp; ++v) {
                D3DPRESENT_PARAMETERS pp;
                memset(&pp, 0, sizeof(pp));
                pp.Windowed = TRUE;
                pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
                pp.BackBufferWidth = GXP_SCENE_W;
                pp.BackBufferHeight = GXP_SCENE_H;
                pp.BackBufferFormat = bb_fmts[b];
                pp.BackBufferCount = 1;
                pp.hDeviceWindow = hwnd;
                pp.EnableAutoDepthStencil = TRUE;
                pp.AutoDepthStencilFormat = zfmt;
                pp.Flags = pp_flags[f];

                hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, devtype, hwnd,
                                             vp_modes[v], &pp, out_dev);
                if (SUCCEEDED(hr) && *out_dev) {
                    *out_zfmt = zfmt;
                    *out_lockable = (pp_flags[f] != 0);
                    return S_OK;
                }
            }
        }
    }
    return hr;
}

static IDirect3DTexture9 *create_d3d9_tex(IDirect3DDevice9 *dev, GxpBackendResult *res) {
    static const D3DFORMAT fmts[] = {
        D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_R5G6B5, D3DFMT_A1R5G5B5, D3DFMT_X1R5G5B5
    };
    uint8_t *rgba = (uint8_t *)gxp_alloc((size_t)GXP_TEX_W * GXP_TEX_H * 4u);
    if (!rgba)
        return NULL;
    gxp_fill_texture_rgba(rgba);

    IDirect3DTexture9 *tex = NULL;
    IDirect3DTexture9 *stage = NULL;
    D3d9FmtInfo fi;
    memset(&fi, 0, sizeof(fi));
    int needs_update = 0;

    for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); ++i) {
        if (!d3d9_fmt_info(fmts[i], &fi))
            continue;
        if (SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                          fmts[i], D3DPOOL_MANAGED, &tex, NULL)) && tex)
            break;
        if (SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                          fmts[i], D3DPOOL_DEFAULT, &tex, NULL)) && tex) {
            if (SUCCEEDED(IDirect3DDevice9_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                              fmts[i], D3DPOOL_SYSTEMMEM, &stage, NULL)) && stage) {
                needs_update = 1;
                break;
            }
            IDirect3DTexture9_Release(tex);
            tex = NULL;
        }
    }

    if (!tex) {
        gxp_free(rgba);
        return NULL;
    }

    IDirect3DTexture9 *fill_t = needs_update ? stage : tex;
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    if (FAILED(IDirect3DTexture9_LockRect(fill_t, 0, &lr, NULL, 0))) {
        if (stage) IDirect3DTexture9_Release(stage);
        IDirect3DTexture9_Release(tex);
        gxp_free(rgba);
        return NULL;
    }

    uint8_t *base = (uint8_t *)lr.pBits;
    for (unsigned y = 0; y < GXP_TEX_H; ++y) {
        uint8_t *row = base + (int)y * lr.Pitch;
        for (unsigned x = 0; x < GXP_TEX_W; ++x) {
            const uint8_t *s = rgba + (y * GXP_TEX_W + x) * 4u;
            uint32_t px = gxp_pack_rgb_masks(fi.r_mask, fi.g_mask, fi.b_mask, fi.a_mask,
                                             s[0], s[1], s[2], s[3]);
            if (fi.bpp == 32)
                ((uint32_t *)row)[x] = px;
            else if (fi.bpp == 16)
                ((uint16_t *)row)[x] = (uint16_t)(px & 0xFFFFu);
        }
    }
    IDirect3DTexture9_UnlockRect(fill_t, 0);
    gxp_free(rgba);

    if (needs_update) {
        HRESULT hr = IDirect3DDevice9_UpdateTexture(dev, (IDirect3DBaseTexture9 *)stage,
                                                    (IDirect3DBaseTexture9 *)tex);
        IDirect3DTexture9_Release(stage);
        if (FAILED(hr)) {
            IDirect3DTexture9_Release(tex);
            return NULL;
        }
    }
    gxp_strlcpy(res->tex_format, fi.name, sizeof(res->tex_format));
    size_t n = gxp_strlen(res->tex_format);
    if (n + 1 < sizeof(res->tex_format)) {
        res->tex_format[n++] = '/';
        res->tex_format[n] = '\0';
    }
    if (n < sizeof(res->tex_format))
        gxp_strlcpy(res->tex_format + n, needs_update ? "default" : "managed",
                    sizeof(res->tex_format) - n);
    return tex;
}

static HRESULT d3d9_draw_quad(IDirect3DDevice9 *dev, float x0, float y0, float x1, float y1,
                              float z, DWORD color, float u0, float v0, float u1, float v1) {
    float ax0 = x0 - 0.5f, ay0 = y0 - 0.5f;
    float ax1 = x1 - 0.5f, ay1 = y1 - 0.5f;
    D3d9Vertex v[6] = {
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay0, z, 1.0f, color, u1, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay1, z, 1.0f, color, u0, v1 }
    };
    return IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, v, sizeof(D3d9Vertex));
}

static unsigned d3d9_abs_u8(unsigned a, unsigned b) {
    return (a >= b) ? (a - b) : (b - a);
}

static unsigned d3d9_flat_tol(unsigned bits) {
    unsigned base = 4u;
    if (bits == 0u || bits >= 8u)
        return base;
    return base + (1u << (8u - bits));
}

static int d3d9_readback_rt(IDirect3DDevice9 *dev, IDirect3DSurface9 *rt,
                            IDirect3DSurface9 **io_sys, const D3DSURFACE_DESC *rtd,
                            const D3d9FmtInfo *rt_fi, uint32_t *canvas,
                            GxpBackendResult *res, int record_path, HRESULT *out_hr) {
    int read_ok = 0;
    HRESULT hr = S_OK;
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));

    if (!*io_sys) {
        (void)IDirect3DDevice9_CreateOffscreenPlainSurface(dev, rtd->Width, rtd->Height,
                      rtd->Format, D3DPOOL_SYSTEMMEM, io_sys, NULL);
    }
    if (*io_sys) {
        hr = IDirect3DDevice9_GetRenderTargetData(dev, rt, *io_sys);
        if (SUCCEEDED(hr) &&
            SUCCEEDED(IDirect3DSurface9_LockRect(*io_sys, &lr, NULL, D3DLOCK_READONLY))) {
            if (record_path)
                gxp_strlcpy(res->readback_path, "GetRenderTargetData", sizeof(res->readback_path));
            read_ok = gxp_decode_surface_masks(lr.pBits, lr.Pitch, GXP_SCENE_W, GXP_SCENE_H,
                                               rt_fi->bpp, rt_fi->r_mask, rt_fi->g_mask,
                                               rt_fi->b_mask, canvas);
            IDirect3DSurface9_UnlockRect(*io_sys);
        }
    }

    if (!read_ok) {
        hr = IDirect3DSurface9_LockRect(rt, &lr, NULL, D3DLOCK_READONLY);
        if (SUCCEEDED(hr)) {
            if (record_path)
                gxp_strlcpy(res->readback_path, "LockRect_RenderTarget", sizeof(res->readback_path));
            read_ok = gxp_decode_surface_masks(lr.pBits, lr.Pitch, GXP_SCENE_W, GXP_SCENE_H,
                                               rt_fi->bpp, rt_fi->r_mask, rt_fi->g_mask,
                                               rt_fi->b_mask, canvas);
            IDirect3DSurface9_UnlockRect(rt);
        }
    }

    if (out_hr)
        *out_hr = hr;
    return read_ok;
}

typedef struct {
    unsigned x;
    unsigned y;
    uint32_t expected_rgb;
} D3d9PsSample;

static int d3d9_check_ps_group(const uint32_t *canvas, const D3d9PsSample *samples,
                               unsigned count, const char *probe_name,
                               GxpBackendResult *res) {
    unsigned tr = d3d9_flat_tol(res->r_bits ? res->r_bits : 8u);
    unsigned tg = d3d9_flat_tol(res->g_bits ? res->g_bits : 8u);
    unsigned tb = d3d9_flat_tol(res->b_bits ? res->b_bits : 8u);
    unsigned max_tol = tr;
    if (tg > max_tol) max_tol = tg;
    if (tb > max_tol) max_tol = tb;

    int group_ok = 1;
    uint32_t rep_exp = samples[0].expected_rgb & 0xFFFFFFu;
    uint32_t rep_act = canvas[samples[0].y * GXP_SCENE_W + samples[0].x] & 0xFFFFFFu;
    unsigned rep_md = 0u;
    int rep_ok = 1;

    for (unsigned i = 0u; i < count; ++i) {
        uint32_t act = canvas[samples[i].y * GXP_SCENE_W + samples[i].x] & 0xFFFFFFu;
        uint32_t exp = samples[i].expected_rgb & 0xFFFFFFu;
        unsigned dr = d3d9_abs_u8((act >> 16) & 0xFFu, (exp >> 16) & 0xFFu);
        unsigned dg = d3d9_abs_u8((act >> 8) & 0xFFu,  (exp >> 8) & 0xFFu);
        unsigned db = d3d9_abs_u8(act & 0xFFu,         exp & 0xFFu);
        unsigned md = dr;
        if (dg > md) md = dg;
        if (db > md) md = db;
        int ok = (dr <= tr) && (dg <= tg) && (db <= tb);
        if (!ok)
            group_ok = 0;
        if (i == 0u || (!ok && rep_ok) || (ok == rep_ok && md > rep_md)) {
            rep_exp = exp;
            rep_act = act;
            rep_md = md;
            rep_ok = ok;
        }
    }

    if (probe_name && res->checks_total < GXP_MAX_PROBES) {
        GxpProbeResult *pr = &res->probes[res->checks_total++];
        pr->name = probe_name;
        pr->expected_rgb = rep_exp;
        pr->actual_rgb = rep_act;
        pr->max_delta = rep_md;
        pr->tol = max_tol;
        pr->passed = group_ok;
        if (group_ok)
            ++res->checks_passed;
        if (rep_md > res->max_channel_delta)
            res->max_channel_delta = rep_md;
    }
    return group_ok;
}

static int d3d9_verify_ps_object(IDirect3DDevice9 *dev, const DWORD *bc, unsigned words,
                                 IDirect3DPixelShader9 **out_ps, GxpBackendResult *res) {
    *out_ps = NULL;
    HRESULT hr = IDirect3DDevice9_CreatePixelShader(dev, bc, out_ps);
    if (FAILED(hr) || !*out_ps) {
        gxp_set_error(res, "ps1_create_failed", (DWORD)hr, 0);
        return 0;
    }

    IDirect3DDevice9 *ps_dev = NULL;
    hr = IDirect3DPixelShader9_GetDevice(*out_ps, &ps_dev);
    if (FAILED(hr) || ps_dev != dev) {
        if (ps_dev) IDirect3DDevice9_Release(ps_dev);
        gxp_set_error(res, "ps1_get_device_failed", (DWORD)hr, 0);
        return 0;
    }
    IDirect3DDevice9_Release(ps_dev);

    UINT sz = 0u;
    UINT exp_bytes = words * 4u;
    hr = IDirect3DPixelShader9_GetFunction(*out_ps, NULL, &sz);
    if (FAILED(hr) || sz != exp_bytes) {
        gxp_set_error(res, "ps1_get_func_size_failed", (DWORD)hr, sz);
        return 0;
    }

    DWORD copy[16];
    UINT copy_sz = sizeof(copy);
    if (exp_bytes > copy_sz) {
        gxp_set_error(res, "ps1_get_func_buf_small", 0, exp_bytes);
        return 0;
    }
    hr = IDirect3DPixelShader9_GetFunction(*out_ps, copy, &copy_sz);
    if (FAILED(hr) || copy_sz != exp_bytes) {
        gxp_set_error(res, "ps1_get_func_copy_failed", (DWORD)hr, copy_sz);
        return 0;
    }
    for (unsigned i = 0u; i < words; ++i) {
        if (copy[i] != bc[i]) {
            gxp_set_error(res, "ps1_get_func_mismatch", copy[i], i);
            return 0;
        }
    }
    return 1;
}

static void d3d9_verify_glassxp_ps1(IDirect3DDevice9 *dev, IDirect3DTexture9 *tex,
                                    IDirect3DSurface9 *rt, IDirect3DSurface9 **io_sys,
                                    const D3DSURFACE_DESC *rtd, const D3d9FmtInfo *rt_fi,
                                    const D3DCAPS9 *dev_caps, uint32_t *canvas,
                                    GxpBackendResult *res) {
    static const DWORD ps_diff_bc[5] = {
        (DWORD)D3DPS_VERSION(1u, 1u),
        (DWORD)D3DSIO_MOV, D3D9_PS_DST(D3DSPR_TEMP, 0u), D3D9_PS_SRC(D3DSPR_INPUT, 0u),
        (DWORD)D3DPS_END()
    };
    static const DWORD ps_tex_bc[7] = {
        (DWORD)D3DPS_VERSION(1u, 1u),
        (DWORD)D3DSIO_TEX, D3D9_PS_DST(D3DSPR_TEXTURE, 0u),
        (DWORD)D3DSIO_MOV, D3D9_PS_DST(D3DSPR_TEMP, 0u), D3D9_PS_SRC(D3DSPR_TEXTURE, 0u),
        (DWORD)D3DPS_END()
    };
    static const DWORD ps_mod_bc[8] = {
        (DWORD)D3DPS_VERSION(1u, 1u),
        (DWORD)D3DSIO_TEX, D3D9_PS_DST(D3DSPR_TEXTURE, 0u),
        (DWORD)D3DSIO_MUL, D3D9_PS_DST(D3DSPR_TEMP, 0u),
        D3D9_PS_SRC(D3DSPR_TEXTURE, 0u), D3D9_PS_SRC(D3DSPR_INPUT, 0u),
        (DWORD)D3DPS_END()
    };
    static const DWORD ps_bad_add_bc[6] = {
        (DWORD)D3DPS_VERSION(1u, 1u),
        (DWORD)D3DSIO_ADD, D3D9_PS_DST(D3DSPR_TEMP, 0u),
        D3D9_PS_SRC(D3DSPR_INPUT, 0u), D3D9_PS_SRC(D3DSPR_CONST, 0u),
        (DWORD)D3DPS_END()
    };
    static const DWORD ps_bad_v20_bc[5] = {
        (DWORD)D3DPS_VERSION(2u, 0u),
        (DWORD)D3DSIO_MOV, D3D9_PS_DST(D3DSPR_COLOROUT, 0u), D3D9_PS_SRC(D3DSPR_INPUT, 0u),
        (DWORD)D3DPS_END()
    };

    IDirect3DPixelShader9 *ps_diff = NULL;
    IDirect3DPixelShader9 *ps_tex = NULL;
    IDirect3DPixelShader9 *ps_mod = NULL;
    IDirect3DPixelShader9 *cur = NULL;
    IDirect3DPixelShader9 *bad_ps = NULL;
    int in_scene = 0;

    /* Narrow PS 1.1 subset must NOT advertise full PS 1.1+ capability/version. */
    if (dev_caps->PixelShaderVersion != (DWORD)D3DPS_VERSION(0u, 0u)) {
        gxp_set_error(res, "ps1_caps_overclaimed", dev_caps->PixelShaderVersion, 0);
        return;
    }

    /* Unsupported PS programs and shader constants must be rejected cleanly. */
    bad_ps = (IDirect3DPixelShader9 *)(uintptr_t)1u;
    HRESULT hr = IDirect3DDevice9_CreatePixelShader(dev, ps_bad_add_bc, &bad_ps);
    if (SUCCEEDED(hr) || bad_ps != NULL) {
        if (bad_ps && bad_ps != (IDirect3DPixelShader9 *)(uintptr_t)1u)
            IDirect3DPixelShader9_Release(bad_ps);
        gxp_set_error(res, "ps1_reject_add_failed", (DWORD)hr, 0);
        return;
    }
    bad_ps = (IDirect3DPixelShader9 *)(uintptr_t)1u;
    hr = IDirect3DDevice9_CreatePixelShader(dev, ps_bad_v20_bc, &bad_ps);
    if (SUCCEEDED(hr) || bad_ps != NULL) {
        if (bad_ps && bad_ps != (IDirect3DPixelShader9 *)(uintptr_t)1u)
            IDirect3DPixelShader9_Release(bad_ps);
        gxp_set_error(res, "ps1_reject_v20_failed", (DWORD)hr, 0);
        return;
    }
    {
        float dummy_c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        if (SUCCEEDED(IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, dummy_c, 1))) {
            gxp_set_error(res, "ps1_reject_const_failed", 0, 0);
            return;
        }
    }

    if (!d3d9_verify_ps_object(dev, ps_diff_bc, 5u, &ps_diff, res) ||
        !d3d9_verify_ps_object(dev, ps_tex_bc, 7u, &ps_tex, res) ||
        !d3d9_verify_ps_object(dev, ps_mod_bc, 8u, &ps_mod, res)) {
        goto ps_cleanup;
    }

    hr = IDirect3DDevice9_BeginScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_begin_scene_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    in_scene = 1;

    hr = IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                GXP_D3DCOLOR(GXP_BG_R, GXP_BG_G, GXP_BG_B, 255), 1.0f, 0);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_clear_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_TEXTUREFACTOR,
        GXP_D3DCOLOR(D3D9_PS_TFACTOR_R, D3D9_PS_TFACTOR_G, D3D9_PS_TFACTOR_B, 255));

    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    /* Deliberately conflicting fixed-function state (TFACTOR = cyan 0x20E0E0) with tex0 bound. */
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
    IDirect3DDevice9_SetFVF(dev, D3D9_FVF);
    hr = IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_set_texture_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* Quadrant A [8..56, 8..56]: ps_diff (mov r0, v0) ignores tex0 and TFACTOR. */
    hr = IDirect3DDevice9_SetPixelShader(dev, ps_diff);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_set_diff_failed", (DWORD)hr, 0); goto ps_cleanup; }
    cur = NULL;
    hr = IDirect3DDevice9_GetPixelShader(dev, &cur);
    if (FAILED(hr) || cur != ps_diff) {
        if (cur) IDirect3DPixelShader9_Release(cur);
        gxp_set_error(res, "ps1_get_diff_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    IDirect3DPixelShader9_Release(cur);
    {
        DWORD passes = 0u;
        hr = IDirect3DDevice9_ValidateDevice(dev, &passes);
        if (FAILED(hr) || passes != 1u) {
            gxp_set_error(res, "ps1_validate_diff_failed", (DWORD)hr, passes);
            goto ps_cleanup;
        }
    }
    hr = d3d9_draw_quad(dev, 8.0f, 8.0f, 56.0f, 56.0f, 0.5f,
                        GXP_D3DCOLOR(D3D9_PS_DIFF_R, D3D9_PS_DIFF_G, D3D9_PS_DIFF_B, 255),
                        0.0f, 0.0f, 1.0f, 1.0f);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_draw_diff_failed", (DWORD)hr, 0); goto ps_cleanup; }

    /* Quadrant B [72..120, 8..56]: ps_tex (tex t0; mov r0, t0) overrides COLOROP=DISABLE
     * and ignores non-white diffuse v0 (64, 64, 240). */
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    hr = IDirect3DDevice9_SetPixelShader(dev, ps_tex);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_set_tex_failed", (DWORD)hr, 0); goto ps_cleanup; }
    cur = NULL;
    hr = IDirect3DDevice9_GetPixelShader(dev, &cur);
    if (FAILED(hr) || cur != ps_tex) {
        if (cur) IDirect3DPixelShader9_Release(cur);
        gxp_set_error(res, "ps1_get_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    IDirect3DPixelShader9_Release(cur);
    {
        DWORD passes = 0u;
        hr = IDirect3DDevice9_ValidateDevice(dev, &passes);
        if (FAILED(hr) || passes != 1u) {
            gxp_set_error(res, "ps1_validate_tex_failed", (DWORD)hr, passes);
            goto ps_cleanup;
        }
    }
    hr = d3d9_draw_quad(dev, 72.0f, 8.0f, 120.0f, 56.0f, 0.5f,
                        GXP_D3DCOLOR(64, 64, 240, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_draw_tex_failed", (DWORD)hr, 0); goto ps_cleanup; }

    /* Quadrant C [8..56, 72..120]: ps_mod (tex t0; mul r0, t0, v0) overrides TFACTOR
     * and survives caller Release() while bound on device. */
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    hr = IDirect3DDevice9_SetPixelShader(dev, ps_mod);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_set_mod_failed", (DWORD)hr, 0); goto ps_cleanup; }
    IDirect3DPixelShader9_Release(ps_mod);
    ps_mod = NULL;
    cur = NULL;
    hr = IDirect3DDevice9_GetPixelShader(dev, &cur);
    if (FAILED(hr) || !cur) {
        if (cur) IDirect3DPixelShader9_Release(cur);
        gxp_set_error(res, "ps1_bound_lifetime_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    IDirect3DPixelShader9_Release(cur);
    {
        DWORD passes = 0u;
        hr = IDirect3DDevice9_ValidateDevice(dev, &passes);
        if (FAILED(hr) || passes != 1u) {
            gxp_set_error(res, "ps1_validate_mod_failed", (DWORD)hr, passes);
            goto ps_cleanup;
        }
    }
    hr = d3d9_draw_quad(dev, 8.0f, 72.0f, 56.0f, 120.0f, 0.5f,
                        GXP_D3DCOLOR(255, 128, 64, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_draw_mod_failed", (DWORD)hr, 0); goto ps_cleanup; }

    /* Quadrant D [72..120, 72..120]: unbind (NULL) restores fixed-function TFACTOR (0x20E0E0). */
    hr = IDirect3DDevice9_SetPixelShader(dev, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_unbind_failed", (DWORD)hr, 0); goto ps_cleanup; }
    cur = (IDirect3DPixelShader9 *)(uintptr_t)1u;
    hr = IDirect3DDevice9_GetPixelShader(dev, &cur);
    if (FAILED(hr) || cur != NULL) {
        if (cur && cur != (IDirect3DPixelShader9 *)(uintptr_t)1u)
            IDirect3DPixelShader9_Release(cur);
        gxp_set_error(res, "ps1_get_unbind_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = d3d9_draw_quad(dev, 72.0f, 72.0f, 120.0f, 120.0f, 0.5f,
                        GXP_D3DCOLOR(255, 128, 64, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "ps1_draw_restore_failed", (DWORD)hr, 0); goto ps_cleanup; }

    hr = IDirect3DDevice9_EndScene(dev);
    in_scene = 0;
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_end_scene_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    if (!d3d9_readback_rt(dev, rt, io_sys, rtd, rt_fi, canvas, res, 0, &hr)) {
        gxp_set_error(res, "ps1_readback_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    static const D3d9PsSample diff_samples[2] = {
        { 20u, 20u, D3D9_PS_DIFF_RGB },
        { 44u, 44u, D3D9_PS_DIFF_RGB }
    };
    static const D3d9PsSample tex_samples[4] = {
        {  84u, 20u, GXP_TEX_TL_RGB },
        { 108u, 20u, GXP_TEX_TR_RGB },
        {  84u, 44u, GXP_TEX_BL_RGB },
        { 108u, 44u, GXP_TEX_BR_RGB }
    };
    static const D3d9PsSample mod_samples[4] = {
        { 20u,  84u, D3D9_PS_MOD_TL_RGB },
        { 44u,  84u, D3D9_PS_MOD_TR_RGB },
        { 20u, 108u, D3D9_PS_MOD_BL_RGB },
        { 44u, 108u, D3D9_PS_MOD_BR_RGB }
    };
    static const D3d9PsSample restore_samples[3] = {
        {  64u,  64u, GXP_BG_RGB },
        {  84u,  84u, D3D9_PS_TFACTOR_RGB },
        { 108u, 108u, D3D9_PS_TFACTOR_RGB }
    };

    int ok_diff = d3d9_check_ps_group(canvas, diff_samples, 2u, "ps1_diffuse", res);
    int ok_tex  = d3d9_check_ps_group(canvas, tex_samples, 4u, "ps1_texture", res);
    int ok_mod  = d3d9_check_ps_group(canvas, mod_samples, 4u, "ps1_modulate", res);
    if (!ok_diff || !ok_tex || !ok_mod) {
        res->status = GXP_STATUS_FAIL_PIXELS;
        res->pixels_passed = 0;
        res->accelerated = 0;
        gxp_strlcpy(res->reason, "pixel_mismatch", sizeof(res->reason));
    } else if (!d3d9_check_ps_group(canvas, restore_samples, 3u, NULL, res)) {
        gxp_set_error(res, "ps1_restore_mismatch", canvas[84u * GXP_SCENE_W + 84u] & 0xFFFFFFu, 0);
    }

ps_cleanup:
    if (in_scene)
        IDirect3DDevice9_EndScene(dev);
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    if (ps_mod)  IDirect3DPixelShader9_Release(ps_mod);
    if (ps_tex)  IDirect3DPixelShader9_Release(ps_tex);
    if (ps_diff) IDirect3DPixelShader9_Release(ps_diff);
}

typedef struct {
    const GxpRunConfig *cfg;
    GxpBackendResult *res;
} D3d9Args;

static void d3d9_body(void *arg) {
    D3d9Args *a = (D3d9Args *)arg;
    const GxpRunConfig *cfg = a->cfg;
    GxpBackendResult *res = a->res;

    if (!gxp_load_module(cfg, "d3d9.dll", &res->mod)) {
        if (res->mod.app_local_present)
            gxp_set_error(res, "app_local_load_failed", 0, res->mod.load_err);
        else
            gxp_set_unavailable(res, "dll_not_found", 0, res->mod.load_err);
        return;
    }

    PFN_Direct3DCreate9 pCreate9 = (PFN_Direct3DCreate9)d3d9_sym(res->mod.handle, "Direct3DCreate9");
    if (!pCreate9) {
        gxp_set_error(res, "missing_Direct3DCreate9", 0, GetLastError());
        gxp_unload_module(&res->mod);
        return;
    }

    IDirect3D9 *d3d = pCreate9(32u);
    if (d3d) {
        res->sdk_version = 32u;
    } else {
        d3d = pCreate9(31u);
        if (d3d)
            res->sdk_version = 31u;
    }
    if (!d3d) {
        gxp_set_unavailable(res, "Direct3DCreate9_null", 0, 0);
        gxp_unload_module(&res->mod);
        return;
    }
    gxp_strlcpy(res->version, (res->sdk_version == 32u) ? "D3D9.0c" : "D3D9.0", sizeof(res->version));

    HWND hwnd = gxp_create_window("GXPDRAW D3D9", 0);
    D3DADAPTER_IDENTIFIER9 *ident = (D3DADAPTER_IDENTIFIER9 *)gxp_alloc(sizeof(D3DADAPTER_IDENTIFIER9));
    uint32_t *canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));
    IDirect3DDevice9 *dev = NULL;
    IDirect3DTexture9 *tex = NULL;
    IDirect3DSurface9 *rt = NULL, *sys = NULL;

    if (!hwnd || !ident || !canvas) {
        gxp_set_error(res, "init_alloc_failed", 0, GetLastError());
        goto cleanup;
    }

    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, D3DADAPTER_DEFAULT, 0, ident))) {
        gxp_sanitize_copy(res->driver, ident->Driver, sizeof(res->driver));
        gxp_sanitize_copy(res->device_name, ident->Description, sizeof(res->device_name));
    }

    D3DDISPLAYMODE dmode;
    memset(&dmode, 0, sizeof(dmode));
    HRESULT hr = IDirect3D9_GetAdapterDisplayMode(d3d, D3DADAPTER_DEFAULT, &dmode);
    if (FAILED(hr)) {
        gxp_set_unavailable(res, "no_display_mode", (DWORD)hr, 0);
        goto cleanup;
    }

    D3d9FmtInfo mode_fi;
    if (!d3d9_fmt_info(dmode.Format, &mode_fi)) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto cleanup;
    }

    D3DFORMAT zfmt = D3DFMT_D16;
    int lockable_bb = 0;
    int is_hal = 1;
    hr = try_create_d3d9_dev(d3d, hwnd, D3DDEVTYPE_HAL, dmode.Format, &dev, &zfmt, &lockable_bb);
    if (SUCCEEDED(hr) && dev) {
        res->hal_available = 1;
        gxp_strlcpy(res->d3d_devtype, "HAL", sizeof(res->d3d_devtype));
    } else {
        HRESULT hal_hr = hr;
        is_hal = 0;
        res->hal_available = 0;
        hr = try_create_d3d9_dev(d3d, hwnd, D3DDEVTYPE_REF, dmode.Format, &dev, &zfmt, &lockable_bb);
        if (FAILED(hr) || !dev) {
            gxp_set_unavailable(res, "no_hal_device", (DWORD)hal_hr, 0);
            goto cleanup;
        }
        gxp_strlcpy(res->d3d_devtype, "REF", sizeof(res->d3d_devtype));
    }
    D3DCAPS9 dev_caps;
    memset(&dev_caps, 0, sizeof(dev_caps));
    if (SUCCEEDED(IDirect3DDevice9_GetDeviceCaps(dev, &dev_caps)))
        res->d3d_dev_caps = dev_caps.DevCaps;
    if (!is_hal) {
        int ref_dll_loaded = (GetModuleHandleA("d3dref9.dll") != NULL);
        gxp_strlcpy(res->d3d_ref_dll, ref_dll_loaded ? "loaded" : "missing",
                    sizeof(res->d3d_ref_dll));
    }

    res->depth_bits = d3d9_depth_bits(zfmt);

    tex = create_d3d9_tex(dev, res);
    if (!tex) {
        gxp_set_error(res, "create_texture_failed", 0, 0);
        goto cleanup;
    }

    D3DVIEWPORT9 vp = { 0, 0, GXP_SCENE_W, GXP_SCENE_H, 0.0f, 1.0f };
    IDirect3DDevice9_SetViewport(dev, &vp);

    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SPECULARENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_DITHERENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZWRITEENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ZFUNC, D3DCMP_LESS);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);

    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    IDirect3DDevice9_SetTexture(dev, 1, NULL);
    IDirect3DDevice9_SetVertexShader(dev, NULL);
    IDirect3DDevice9_SetPixelShader(dev, NULL);
    IDirect3DDevice9_SetFVF(dev, D3D9_FVF);

    hr = IDirect3DDevice9_BeginScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "begin_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hr = IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                GXP_D3DCOLOR(GXP_BG_R, GXP_BG_G, GXP_BG_B, 255), 1.0f, 0);
    if (FAILED(hr)) {
        IDirect3DDevice9_EndScene(dev);
        gxp_set_error(res, "clear_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DWORD tri_col = GXP_D3DCOLOR(GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    D3d9Vertex tri[3] = {
        {  7.5f,  7.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f },
        { 55.5f,  7.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f },
        {  7.5f, 55.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f }
    };
    hr = IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, tri, sizeof(D3d9Vertex));
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_tri_failed", (DWORD)hr, 0); goto cleanup; }

    D3d9Vertex grad[3] = {
        {  93.5f,  7.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_A_R, GXP_GRAD_A_G, GXP_GRAD_A_B, 255), 0.0f, 0.0f },
        { 121.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_B_R, GXP_GRAD_B_G, GXP_GRAD_B_B, 255), 0.0f, 0.0f },
        {  65.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_C_R, GXP_GRAD_C_G, GXP_GRAD_C_B, 255), 0.0f, 0.0f }
    };
    hr = IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, grad, sizeof(D3d9Vertex));
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_grad_failed", (DWORD)hr, 0); goto cleanup; }

    hr = d3d9_draw_quad(dev, 8.0f, 68.0f, 60.0f, 120.0f, 0.50f,
                        GXP_D3DCOLOR(GXP_ZBASE_R, GXP_ZBASE_G, GXP_ZBASE_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d9_draw_quad(dev, 8.0f, 68.0f, 34.0f, 94.0f, 0.80f,
                            GXP_D3DCOLOR(GXP_ZFAR_R, GXP_ZFAR_G, GXP_ZFAR_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d9_draw_quad(dev, 34.0f, 68.0f, 60.0f, 94.0f, 0.25f,
                            GXP_D3DCOLOR(GXP_ZNEAR_R, GXP_ZNEAR_G, GXP_ZNEAR_B, 255), 0, 0, 1, 1);
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_depth_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHAREF, 128);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE);
    hr = d3d9_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.10f,
                        GXP_D3DCOLOR(GXP_AREJ_R, GXP_AREJ_G, GXP_AREJ_B, GXP_AREJ_A), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d9_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.30f,
                            GXP_D3DCOLOR(GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255), 0, 0, 1, 1);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_alphatest_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    hr = d3d9_draw_quad(dev, 34.0f, 94.0f, 60.0f, 120.0f, 0.25f,
                        GXP_D3DCOLOR(GXP_BLEND_R, GXP_BLEND_G, GXP_BLEND_B, GXP_BLEND_A), 0, 0, 1, 1);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_blend_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_CURRENT);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    hr = IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex);
    res->tex_set_hr = (DWORD)hr;
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "set_texture_failed", (DWORD)hr, 0); goto cleanup; }

    DWORD val_passes = 0;
    HRESULT vhr = IDirect3DDevice9_ValidateDevice(dev, &val_passes);
    res->has_validate_diag = 1;
    res->validate_hr = (DWORD)vhr;
    res->validate_passes = (unsigned)val_passes;

    hr = d3d9_draw_quad(dev, 68.0f, 68.0f, 120.0f, 120.0f, 0.40f,
                        GXP_D3DCOLOR(255, 255, 255, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    IDirect3DDevice9_SetTexture(dev, 0, NULL);
    if (FAILED(hr)) { IDirect3DDevice9_EndScene(dev); gxp_set_error(res, "draw_tex_failed", (DWORD)hr, 0); goto cleanup; }

    hr = IDirect3DDevice9_EndScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "end_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hr = IDirect3DDevice9_GetRenderTarget(dev, 0, &rt);
    if (FAILED(hr) || !rt)
        hr = IDirect3DDevice9_GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &rt);
    if (FAILED(hr) || !rt) {
        gxp_set_error(res, "get_render_target_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    D3DSURFACE_DESC rtd;
    memset(&rtd, 0, sizeof(rtd));
    IDirect3DSurface9_GetDesc(rt, &rtd);
    D3d9FmtInfo rt_fi;
    if (!d3d9_fmt_info(rtd.Format, &rt_fi)) {
        gxp_set_error(res, "unsupported_rt_format", 0, 0);
        goto cleanup;
    }
    gxp_strlcpy(res->pixel_format, rt_fi.name, sizeof(res->pixel_format));
    gxp_mask_info(rt_fi.r_mask, NULL, &res->r_bits);
    gxp_mask_info(rt_fi.g_mask, NULL, &res->g_bits);
    gxp_mask_info(rt_fi.b_mask, NULL, &res->b_bits);

    (void)lockable_bb;
    if (!d3d9_readback_rt(dev, rt, &sys, &rtd, &rt_fi, canvas, res, 1, &hr)) {
        gxp_set_error(res, "readback_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    int is_software = (!is_hal) || gxp_looks_software_name(res->driver, res->device_name);
    gxp_evaluate_3d(cfg, res, canvas, is_software);

    if (res->pixels_passed &&
        res->mod.origin == GXP_ORIGIN_APP_LOCAL &&
        is_hal && !is_software &&
        gxp_stricmp(res->driver, "GXPGPU.DLL") == 0) {
        d3d9_verify_glassxp_ps1(dev, tex, rt, &sys, &rtd, &rt_fi, &dev_caps, canvas, res);
    }

cleanup:
    if (sys) IDirect3DSurface9_Release(sys);
    if (rt)  IDirect3DSurface9_Release(rt);
    if (tex) IDirect3DTexture9_Release(tex);
    if (dev) IDirect3DDevice9_Release(dev);
    if (d3d) IDirect3D9_Release(d3d);
    gxp_free(canvas);
    gxp_free(ident);
    if (hwnd) gxp_destroy_window(hwnd);
    gxp_unload_module(&res->mod);
}

void gxp_run_d3d9(const GxpRunConfig *cfg, GxpBackendResult *res) {
    gxp_result_init(res, "d3d9", "d3d9.dll");
    D3d9Args args = { cfg, res };
    DWORD ec = 0, ea = 0;
    if (gxp_seh_call(d3d9_body, &args, &ec, &ea)) {
        res->exc_code = ec;
        res->exc_addr = ea;
        gxp_set_error(res, "seh_exception", 0, 0);
        gxp_unload_module(&res->mod);
    }
}
