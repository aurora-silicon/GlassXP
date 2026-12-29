/* Optional Direct3D 8 pixel readback conformance backend.
 * Dynamically loads d3d8.dll so stock Windows 2000 Pro SP4 (which lacks
 * DirectX 8) cleanly reports unavailable without crashing.
 */
#define COBJMACROS
#include "gxpdraw.h"
#include <d3d8.h>

typedef IDirect3D8 *(WINAPI *PFN_Direct3DCreate8)(UINT);

typedef struct {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
} D3d8Vertex;

#define D3D8_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static void *d3d8_sym(HMODULE hm, const char *name) {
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
} D3d8FmtInfo;

static int d3d8_fmt_info(D3DFORMAT fmt, D3d8FmtInfo *out) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8:
        *out = (D3d8FmtInfo){ 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u, "A8R8G8B8" };
        return 1;
    case D3DFMT_X8R8G8B8:
        *out = (D3d8FmtInfo){ 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0u, "X8R8G8B8" };
        return 1;
    case D3DFMT_R8G8B8:
        *out = (D3d8FmtInfo){ 24, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0u, "R8G8B8" };
        return 1;
    case D3DFMT_R5G6B5:
        *out = (D3d8FmtInfo){ 16, 0xF800u, 0x07E0u, 0x001Fu, 0u, "R5G6B5" };
        return 1;
    case D3DFMT_X1R5G5B5:
        *out = (D3d8FmtInfo){ 16, 0x7C00u, 0x03E0u, 0x001Fu, 0u, "X1R5G5B5" };
        return 1;
    case D3DFMT_A1R5G5B5:
        *out = (D3d8FmtInfo){ 16, 0x7C00u, 0x03E0u, 0x001Fu, 0x8000u, "A1R5G5B5" };
        return 1;
    default:
        return 0;
    }
}

static unsigned d3d8_depth_bits(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_D32:   return 32;
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
    case D3DFMT_D24X4S4: return 24;
    case D3DFMT_D16:
    case D3DFMT_D16_LOCKABLE: return 16;
    case D3DFMT_D15S1: return 15;
    default: return 0;
    }
}

static D3DFORMAT pick_d3d8_depth(IDirect3D8 *d3d, D3DDEVTYPE devtype,
                                 D3DFORMAT adapter_fmt, D3DFORMAT bb_fmt) {
    static const D3DFORMAT candidates[] = {
        D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D16, D3DFMT_D15S1, D3DFMT_D32
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (SUCCEEDED(IDirect3D8_CheckDeviceFormat(d3d, D3DADAPTER_DEFAULT, devtype,
                          adapter_fmt, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE,
                          candidates[i])) &&
            SUCCEEDED(IDirect3D8_CheckDepthStencilMatch(d3d, D3DADAPTER_DEFAULT, devtype,
                          adapter_fmt, bb_fmt, candidates[i]))) {
            return candidates[i];
        }
    }
    return D3DFMT_D16;
}

static HRESULT try_create_d3d8_dev(IDirect3D8 *d3d, HWND hwnd, D3DDEVTYPE devtype,
                                   D3DFORMAT adapter_fmt, IDirect3DDevice8 **out_dev,
                                   D3DFORMAT *out_zfmt, int *out_lockable) {
    *out_dev = NULL;
    D3DCAPS8 caps;
    memset(&caps, 0, sizeof(caps));
    HRESULT hr = IDirect3D8_GetDeviceCaps(d3d, D3DADAPTER_DEFAULT, devtype, &caps);
    if (FAILED(hr))
        return hr;

    D3DFORMAT bb_fmts[2];
    int n_bb = 0;
    bb_fmts[n_bb++] = adapter_fmt;
    if (adapter_fmt == D3DFMT_R8G8B8)
        bb_fmts[n_bb++] = D3DFMT_X8R8G8B8;

    DWORD vp_modes[2];
    int n_vp = 0;
    if (devtype == D3DDEVTYPE_HAL && (caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT))
        vp_modes[n_vp++] = D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;
    vp_modes[n_vp++] = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;

    static const DWORD pp_flags[2] = { D3DPRESENTFLAG_LOCKABLE_BACKBUFFER, 0 };

    for (int b = 0; b < n_bb; ++b) {
        D3DFORMAT zfmt = pick_d3d8_depth(d3d, devtype, adapter_fmt, bb_fmts[b]);
        for (int f = 0; f < 2; ++f) {
            for (int v = 0; v < n_vp; ++v) {
                D3DPRESENT_PARAMETERS pp;
                memset(&pp, 0, sizeof(pp));
                pp.Windowed = TRUE;
                pp.SwapEffect = (pp_flags[f] ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_DISCARD);
                pp.BackBufferWidth = GXP_SCENE_W;
                pp.BackBufferHeight = GXP_SCENE_H;
                pp.BackBufferFormat = bb_fmts[b];
                pp.BackBufferCount = 1;
                pp.hDeviceWindow = hwnd;
                pp.EnableAutoDepthStencil = TRUE;
                pp.AutoDepthStencilFormat = zfmt;
                pp.Flags = pp_flags[f];

                hr = IDirect3D8_CreateDevice(d3d, D3DADAPTER_DEFAULT, devtype, hwnd,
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

static IDirect3DTexture8 *create_d3d8_tex(IDirect3DDevice8 *dev, GxpBackendResult *res) {
    static const D3DFORMAT fmts[] = {
        D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_R5G6B5, D3DFMT_A1R5G5B5, D3DFMT_X1R5G5B5
    };
    uint8_t *rgba = (uint8_t *)gxp_alloc((size_t)GXP_TEX_W * GXP_TEX_H * 4u);
    if (!rgba)
        return NULL;
    gxp_fill_texture_rgba(rgba);

    IDirect3DTexture8 *tex = NULL;
    IDirect3DTexture8 *stage = NULL;
    D3d8FmtInfo fi;
    memset(&fi, 0, sizeof(fi));
    int needs_update = 0;

    for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); ++i) {
        if (!d3d8_fmt_info(fmts[i], &fi))
            continue;
        if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                          fmts[i], D3DPOOL_MANAGED, &tex)) && tex)
            break;
        if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                          fmts[i], D3DPOOL_DEFAULT, &tex)) && tex) {
            if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, GXP_TEX_W, GXP_TEX_H, 1, 0,
                              fmts[i], D3DPOOL_SYSTEMMEM, &stage)) && stage) {
                needs_update = 1;
                break;
            }
            IDirect3DTexture8_Release(tex);
            tex = NULL;
        }
    }

    if (!tex) {
        gxp_free(rgba);
        return NULL;
    }

    IDirect3DTexture8 *fill_t = needs_update ? stage : tex;
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    if (FAILED(IDirect3DTexture8_LockRect(fill_t, 0, &lr, NULL, 0))) {
        if (stage) IDirect3DTexture8_Release(stage);
        IDirect3DTexture8_Release(tex);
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
    IDirect3DTexture8_UnlockRect(fill_t, 0);
    gxp_free(rgba);

    if (needs_update) {
        HRESULT hr = IDirect3DDevice8_UpdateTexture(dev, (IDirect3DBaseTexture8 *)stage,
                                                    (IDirect3DBaseTexture8 *)tex);
        IDirect3DTexture8_Release(stage);
        if (FAILED(hr)) {
            IDirect3DTexture8_Release(tex);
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

static HRESULT d3d8_draw_quad(IDirect3DDevice8 *dev, float x0, float y0, float x1, float y1,
                              float z, DWORD color, float u0, float v0, float u1, float v1) {
    float ax0 = x0 - 0.5f, ay0 = y0 - 0.5f;
    float ax1 = x1 - 0.5f, ay1 = y1 - 0.5f;
    D3d8Vertex v[6] = {
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay0, z, 1.0f, color, u1, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay0, z, 1.0f, color, u0, v0 },
        { ax1, ay1, z, 1.0f, color, u1, v1 },
        { ax0, ay1, z, 1.0f, color, u0, v1 }
    };
    return IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, v, sizeof(D3d8Vertex));
}

static int d3d8_streq_ci(const char *a, const char *b) {
    if (!a || !b)
        return 0;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + ('a' - 'A')) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + ('a' - 'A')) : *b;
        if (ca != cb)
            return 0;
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static unsigned d3d8_abs_u8(unsigned a, unsigned b) {
    return (a >= b) ? (a - b) : (b - a);
}

static unsigned d3d8_chan_tol(unsigned bits) {
    if (bits == 0u || bits >= 8u)
        return 4u;
    return 4u + (1u << (8u - bits));
}

static int d3d8_readback_canvas(IDirect3DDevice8 *dev, IDirect3DSurface8 *bb,
                                IDirect3DSurface8 *sys, const D3d8FmtInfo *bb_fi,
                                int lockable_bb, uint32_t *canvas,
                                GxpBackendResult *res, HRESULT *out_hr) {
    D3DLOCKED_RECT lr;
    HRESULT hr = S_OK;
    int read_ok = 0;

    if (sys) {
        hr = IDirect3DDevice8_CopyRects(dev, bb, NULL, 0, sys, NULL);
        if (SUCCEEDED(hr)) {
            memset(&lr, 0, sizeof(lr));
            hr = IDirect3DSurface8_LockRect(sys, &lr, NULL, D3DLOCK_READONLY);
            if (SUCCEEDED(hr)) {
                gxp_strlcpy(res->readback_path, "CopyRects_ImageSurface", sizeof(res->readback_path));
                read_ok = gxp_decode_surface_masks(lr.pBits, lr.Pitch, GXP_SCENE_W, GXP_SCENE_H,
                                                   bb_fi->bpp, bb_fi->r_mask, bb_fi->g_mask,
                                                   bb_fi->b_mask, canvas);
                IDirect3DSurface8_UnlockRect(sys);
            }
        }
    }

    if (!read_ok && lockable_bb) {
        memset(&lr, 0, sizeof(lr));
        hr = IDirect3DSurface8_LockRect(bb, &lr, NULL, D3DLOCK_READONLY);
        if (SUCCEEDED(hr)) {
            gxp_strlcpy(res->readback_path, "LockRect_BackBuffer", sizeof(res->readback_path));
            read_ok = gxp_decode_surface_masks(lr.pBits, lr.Pitch, GXP_SCENE_W, GXP_SCENE_H,
                                               bb_fi->bpp, bb_fi->r_mask, bb_fi->g_mask,
                                               bb_fi->b_mask, canvas);
            IDirect3DSurface8_UnlockRect(bb);
        }
    }

    if (out_hr)
        *out_hr = hr;
    return read_ok;
}

static int d3d8_check_ps_bytecode(IDirect3DDevice8 *dev, DWORD handle,
                                  const DWORD *expected, unsigned word_count) {
    DWORD need = word_count * (DWORD)sizeof(DWORD);
    DWORD sz = 0u;
    DWORD got[16];
    HRESULT hr;
    unsigned i;

    if (word_count == 0u || word_count > 16u)
        return 0;

    hr = IDirect3DDevice8_GetPixelShaderFunction(dev, handle, NULL, &sz);
    if (FAILED(hr) || sz != need)
        return 0;

    sz = (DWORD)sizeof(DWORD);
    hr = IDirect3DDevice8_GetPixelShaderFunction(dev, handle, got, &sz);
    if (hr != D3DERR_MOREDATA || sz != need)
        return 0;

    memset(got, 0, sizeof(got));
    sz = (DWORD)sizeof(got);
    hr = IDirect3DDevice8_GetPixelShaderFunction(dev, handle, got, &sz);
    if (FAILED(hr) || sz != need)
        return 0;

    for (i = 0u; i < word_count; ++i) {
        if (got[i] != expected[i])
            return 0;
    }
    return 1;
}

/* GlassXP app-local hardware PS 1.1 subset E2E verification.
 * Runs a second 128x128 GPU pass after the canonical 13-probe scene so stock
 * system runtime tests and canonical canvas hashes stay untouched while
 * proving real AGX hardware pixel output for all 3 PS 1.1 programs, distinct
 * from fixed-function state (cyan TFACTOR), plus rejection and unbind/restore.
 */
static void d3d8_run_ps1_e2e(IDirect3DDevice8 *dev, IDirect3DTexture8 *tex,
                             IDirect3DSurface8 *bb, IDirect3DSurface8 *sys,
                             const D3d8FmtInfo *bb_fi, int lockable_bb,
                             const D3DCAPS8 *dev_caps, uint32_t *canvas,
                             GxpBackendResult *res) {
    static const DWORD ps_diffuse_bc[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_texture_bc[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_TEX,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_modulate_bc[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_TEX,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        D3DSIO_MUL,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_TEXTURE | (DWORD)D3DSP_NOSWIZZLE | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_reject_const_bc[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_CONST | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_reject_add_bc[] = {
        D3DPS_VERSION(1, 1),
        D3DSIO_ADD,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const DWORD ps_reject_ver14_bc[] = {
        D3DPS_VERSION(1, 4),
        D3DSIO_MOV,
        0x80000000u | (DWORD)D3DSPR_TEMP | (DWORD)D3DSP_WRITEMASK_ALL | 0u,
        0x80000000u | (DWORD)D3DSPR_INPUT | (DWORD)D3DSP_NOSWIZZLE | 0u,
        D3DPS_END()
    };
    static const float const_zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    /* Fixed-function sentinel = bright cyan TFACTOR (0x20E0E0).
     * Every PS1.1 quadrant produces a well-separated distinct color:
     *   ps1_diffuse  : v0 = 0xD030D0 (magenta) while tex0=TL red & FF=cyan
     *   ps1_texture  : t0 = 0x28E828 (green)   while v0=blue & FF=cyan
     *   ps1_modulate : t0(0xE8E828) * v0(0xFF66FF) = 0xE85D28 (orange)
     *   restore      : unbind PS -> FF cyan 0x20E0E0 while v0=magenta & tex0=red
     */
    const uint32_t ff_cyan_rgb  = 0x20E0E0u;
    const uint32_t ps_diff_rgb  = 0xD030D0u;
    const uint32_t ps_tex_rgb   = GXP_TEX_TR_RGB;
    const uint32_t ps_mod_rgb   = 0xE85D28u;

    DWORD h_diff = 0u, h_tex = 0u, h_mod = 0u, h_rej = 0xDEADBEEFu;
    DWORD cur_ps = 0xFFFFFFFFu, passes = 0u, tss_val = 0u, rs_val = 0u, qsz = 0u;
    HRESULT hr = S_OK;
    int in_scene = 0;

    /* 1. Subset must not falsely advertise full shader versions in caps. */
    if (dev_caps->PixelShaderVersion != D3DPS_VERSION(0, 0) ||
        dev_caps->VertexShaderVersion != D3DVS_VERSION(0, 0)) {
        gxp_set_error(res, "ps1_caps_overclaim", dev_caps->PixelShaderVersion, 0);
        return;
    }

    /* 2. Unsupported programs, constants, and bogus handles must fail closed. */
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_reject_const_bc, &h_rej);
    if (SUCCEEDED(hr) || h_rej != 0u) {
        gxp_set_error(res, "ps1_reject_const_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    h_rej = 0xDEADBEEFu;
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_reject_add_bc, &h_rej);
    if (SUCCEEDED(hr) || h_rej != 0u) {
        gxp_set_error(res, "ps1_reject_add_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    h_rej = 0xDEADBEEFu;
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_reject_ver14_bc, &h_rej);
    if (SUCCEEDED(hr) || h_rej != 0u) {
        gxp_set_error(res, "ps1_reject_ver_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    if (SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, 0x0000BEEFu)) ||
        SUCCEEDED(IDirect3DDevice8_DeletePixelShader(dev, 0x0000BEEFu)) ||
        SUCCEEDED(IDirect3DDevice8_DeletePixelShader(dev, 0u)) ||
        SUCCEEDED(IDirect3DDevice8_SetPixelShaderConstant(dev, 0u, const_zero, 1u))) {
        gxp_set_error(res, "ps1_reject_api_failed", 0, 0);
        goto ps_cleanup;
    }

    /* 3. Create all 3 supported PS1.1 programs and verify bytecode round-trip. */
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_diffuse_bc, &h_diff);
    if (FAILED(hr) || h_diff == 0u) {
        gxp_set_error(res, "ps1_create_diff_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_texture_bc, &h_tex);
    if (FAILED(hr) || h_tex == 0u) {
        gxp_set_error(res, "ps1_create_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = IDirect3DDevice8_CreatePixelShader(dev, ps_modulate_bc, &h_mod);
    if (FAILED(hr) || h_mod == 0u) {
        gxp_set_error(res, "ps1_create_mod_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    if (h_diff == h_tex || h_diff == h_mod || h_tex == h_mod) {
        gxp_set_error(res, "ps1_dup_handle", 0, 0);
        goto ps_cleanup;
    }
    if (!d3d8_check_ps_bytecode(dev, h_diff, ps_diffuse_bc,
                                (unsigned)(sizeof(ps_diffuse_bc) / sizeof(ps_diffuse_bc[0]))) ||
        !d3d8_check_ps_bytecode(dev, h_tex, ps_texture_bc,
                                (unsigned)(sizeof(ps_texture_bc) / sizeof(ps_texture_bc[0]))) ||
        !d3d8_check_ps_bytecode(dev, h_mod, ps_modulate_bc,
                                (unsigned)(sizeof(ps_modulate_bc) / sizeof(ps_modulate_bc[0])))) {
        gxp_set_error(res, "ps1_get_func_failed", 0, 0);
        goto ps_cleanup;
    }
    hr = IDirect3DDevice8_GetPixelShader(dev, &cur_ps);
    if (FAILED(hr) || cur_ps != 0u) {
        gxp_set_error(res, "ps1_initial_get_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* 4. Configure fixed-function sentinel state (cyan TFACTOR + bound tex0). */
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_TEXTUREFACTOR, 0xFF000000u | ff_cyan_rgb);

    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
    hr = IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_set_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    IDirect3DDevice8_SetVertexShader(dev, D3D8_FVF);

    hr = IDirect3DDevice8_BeginScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_begin_scene_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    in_scene = 1;

    hr = IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET,
                                GXP_D3DCOLOR(GXP_BG_R, GXP_BG_G, GXP_BG_B, 255), 1.0f, 0);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_clear_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* Quadrant TL (8..56, 8..56): ps_1_1 mov r0, v0 -> magenta 0xD030D0 */
    hr = IDirect3DDevice8_SetPixelShader(dev, h_diff);
    if (FAILED(hr) || FAILED(IDirect3DDevice8_GetPixelShader(dev, &cur_ps)) || cur_ps != h_diff) {
        gxp_set_error(res, "ps1_bind_diff_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    passes = 0u;
    hr = IDirect3DDevice8_ValidateDevice(dev, &passes);
    if (FAILED(hr) || passes != 1u) {
        gxp_set_error(res, "ps1_val_diff_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = d3d8_draw_quad(dev, 8.0f, 8.0f, 56.0f, 56.0f, 0.50f,
                        0xFF000000u | ps_diff_rgb, 0.05f, 0.05f, 0.45f, 0.45f);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_draw_diff_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* Quadrant TR (72..120, 8..56): ps_1_1 tex t0 + mov r0, t0 -> green 0x28E828 */
    hr = IDirect3DDevice8_SetPixelShader(dev, h_tex);
    if (FAILED(hr) || FAILED(IDirect3DDevice8_GetPixelShader(dev, &cur_ps)) || cur_ps != h_tex) {
        gxp_set_error(res, "ps1_bind_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    passes = 0u;
    hr = IDirect3DDevice8_ValidateDevice(dev, &passes);
    if (FAILED(hr) || passes != 1u) {
        gxp_set_error(res, "ps1_val_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = d3d8_draw_quad(dev, 72.0f, 8.0f, 120.0f, 56.0f, 0.50f,
                        GXP_D3DCOLOR(64, 64, 224, 255), 0.55f, 0.05f, 0.95f, 0.45f);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_draw_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* Quadrant BL (8..56, 72..120): ps_1_1 tex t0 + mul r0, t0, v0 -> orange 0xE85D28 */
    hr = IDirect3DDevice8_SetPixelShader(dev, h_mod);
    if (FAILED(hr) || FAILED(IDirect3DDevice8_GetPixelShader(dev, &cur_ps)) || cur_ps != h_mod) {
        gxp_set_error(res, "ps1_bind_mod_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    passes = 0u;
    hr = IDirect3DDevice8_ValidateDevice(dev, &passes);
    if (FAILED(hr) || passes != 1u) {
        gxp_set_error(res, "ps1_val_mod_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = d3d8_draw_quad(dev, 8.0f, 72.0f, 56.0f, 120.0f, 0.50f,
                        GXP_D3DCOLOR(255, 102, 255, 255), 0.55f, 0.55f, 0.95f, 0.95f);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_draw_mod_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* Quadrant BR (72..120, 72..120): unbind PS -> fixed-function cyan 0x20E0E0 restored */
    hr = IDirect3DDevice8_SetPixelShader(dev, 0u);
    if (FAILED(hr) || FAILED(IDirect3DDevice8_GetPixelShader(dev, &cur_ps)) || cur_ps != 0u) {
        gxp_set_error(res, "ps1_unbind_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    if (FAILED(IDirect3DDevice8_GetTextureStageState(dev, 0, D3DTSS_COLOROP, &tss_val)) ||
        tss_val != (DWORD)D3DTOP_SELECTARG1 ||
        FAILED(IDirect3DDevice8_GetTextureStageState(dev, 0, D3DTSS_COLORARG1, &tss_val)) ||
        tss_val != (DWORD)D3DTA_TFACTOR ||
        FAILED(IDirect3DDevice8_GetRenderState(dev, D3DRS_TEXTUREFACTOR, &rs_val)) ||
        rs_val != (0xFF000000u | ff_cyan_rgb)) {
        gxp_set_error(res, "ps1_ff_clobbered", tss_val, 0);
        goto ps_cleanup;
    }
    hr = d3d8_draw_quad(dev, 72.0f, 72.0f, 120.0f, 120.0f, 0.50f,
                        0xFF000000u | ps_diff_rgb, 0.05f, 0.05f, 0.45f, 0.45f);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_draw_restore_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    hr = IDirect3DDevice8_EndScene(dev);
    in_scene = 0;
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_end_scene_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    /* 5. Verify delete-while-bound auto-unbinds and invalidates handle. */
    hr = IDirect3DDevice8_SetPixelShader(dev, h_diff);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_rebind_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    hr = IDirect3DDevice8_DeletePixelShader(dev, h_diff);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_delete_bound_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    if (FAILED(IDirect3DDevice8_GetPixelShader(dev, &cur_ps)) || cur_ps != 0u ||
        SUCCEEDED(IDirect3DDevice8_SetPixelShader(dev, h_diff)) ||
        SUCCEEDED(IDirect3DDevice8_DeletePixelShader(dev, h_diff)) ||
        SUCCEEDED(IDirect3DDevice8_GetPixelShaderFunction(dev, h_diff, NULL, &qsz))) {
        h_diff = 0u;
        gxp_set_error(res, "ps1_stale_handle_accepted", 0, 0);
        goto ps_cleanup;
    }
    h_diff = 0u;

    hr = IDirect3DDevice8_DeletePixelShader(dev, h_tex);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_delete_tex_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    h_tex = 0u;

    hr = IDirect3DDevice8_DeletePixelShader(dev, h_mod);
    if (FAILED(hr)) {
        gxp_set_error(res, "ps1_delete_mod_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }
    h_mod = 0u;

    /* 6. Read back GPU pixels and append 3 PS1.1 probes + verify fixed restore. */
    if (!d3d8_readback_canvas(dev, bb, sys, bb_fi, lockable_bb, canvas, res, &hr)) {
        gxp_set_error(res, "readback_failed", (DWORD)hr, 0);
        goto ps_cleanup;
    }

    {
        const struct {
            const char *name;
            unsigned x;
            unsigned y;
            uint32_t expected_rgb;
        } ps_probes[3] = {
            { "ps1_diffuse",  32u, 32u, ps_diff_rgb },
            { "ps1_texture",  96u, 32u, ps_tex_rgb  },
            { "ps1_modulate", 32u, 96u, ps_mod_rgb  }
        };
        unsigned tr = d3d8_chan_tol(res->r_bits ? res->r_bits : 8u);
        unsigned tg = d3d8_chan_tol(res->g_bits ? res->g_bits : 8u);
        unsigned tb = d3d8_chan_tol(res->b_bits ? res->b_bits : 8u);
        unsigned max_tol = tr;
        int ps_all_ok = 1;
        unsigned i;

        if (tg > max_tol) max_tol = tg;
        if (tb > max_tol) max_tol = tb;

        for (i = 0u; i < 3u && res->checks_total < GXP_MAX_PROBES; ++i) {
            uint32_t actual = canvas[ps_probes[i].y * GXP_SCENE_W + ps_probes[i].x] & 0xFFFFFFu;
            uint32_t exp = ps_probes[i].expected_rgb & 0xFFFFFFu;
            unsigned dr = d3d8_abs_u8((actual >> 16) & 0xFFu, (exp >> 16) & 0xFFu);
            unsigned dg = d3d8_abs_u8((actual >> 8) & 0xFFu,  (exp >> 8) & 0xFFu);
            unsigned db = d3d8_abs_u8(actual & 0xFFu,         exp & 0xFFu);
            unsigned md = dr;
            int ok;
            GxpProbeResult *pr = &res->probes[res->checks_total++];

            if (dg > md) md = dg;
            if (db > md) md = db;
            if (md > res->max_channel_delta)
                res->max_channel_delta = md;

            ok = (dr <= tr) && (dg <= tg) && (db <= tb);
            pr->name = ps_probes[i].name;
            pr->expected_rgb = exp;
            pr->actual_rgb = actual;
            pr->max_delta = md;
            pr->tol = max_tol;
            pr->passed = ok;
            if (ok)
                ++res->checks_passed;
            else
                ps_all_ok = 0;
        }

        if (!ps_all_ok) {
            res->status = GXP_STATUS_FAIL_PIXELS;
            res->pixels_passed = 0;
            res->accelerated = 0;
            gxp_strlcpy(res->reason, "pixel_mismatch", sizeof(res->reason));
        } else {
            uint32_t rest_act = canvas[96u * GXP_SCENE_W + 96u] & 0xFFFFFFu;
            unsigned dr = d3d8_abs_u8((rest_act >> 16) & 0xFFu, (ff_cyan_rgb >> 16) & 0xFFu);
            unsigned dg = d3d8_abs_u8((rest_act >> 8) & 0xFFu,  (ff_cyan_rgb >> 8) & 0xFFu);
            unsigned db = d3d8_abs_u8(rest_act & 0xFFu,         ff_cyan_rgb & 0xFFu);
            if (dr > tr || dg > tg || db > tb) {
                gxp_set_error(res, "ps1_restore_mismatch", rest_act, 0);
            }
        }
    }

ps_cleanup:
    if (in_scene)
        IDirect3DDevice8_EndScene(dev);
    IDirect3DDevice8_SetPixelShader(dev, 0u);
    IDirect3DDevice8_SetTexture(dev, 0, NULL);
    if (h_diff) IDirect3DDevice8_DeletePixelShader(dev, h_diff);
    if (h_tex)  IDirect3DDevice8_DeletePixelShader(dev, h_tex);
    if (h_mod)  IDirect3DDevice8_DeletePixelShader(dev, h_mod);
}

typedef struct {
    const GxpRunConfig *cfg;
    GxpBackendResult *res;
} D3d8Args;

static void d3d8_body(void *arg) {
    D3d8Args *a = (D3d8Args *)arg;
    const GxpRunConfig *cfg = a->cfg;
    GxpBackendResult *res = a->res;

    if (!gxp_load_module(cfg, "d3d8.dll", &res->mod)) {
        if (res->mod.app_local_present)
            gxp_set_error(res, "app_local_load_failed", 0, res->mod.load_err);
        else
            gxp_set_unavailable(res, "dll_not_found", 0, res->mod.load_err);
        return;
    }

    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)d3d8_sym(res->mod.handle, "Direct3DCreate8");
    if (!pCreate8) {
        gxp_set_error(res, "missing_Direct3DCreate8", 0, GetLastError());
        gxp_unload_module(&res->mod);
        return;
    }

    IDirect3D8 *d3d = pCreate8(220u);
    if (d3d) {
        res->sdk_version = 220u;
    } else {
        d3d = pCreate8(120u);
        if (d3d)
            res->sdk_version = 120u;
    }
    if (!d3d) {
        gxp_set_unavailable(res, "Direct3DCreate8_null", 0, 0);
        gxp_unload_module(&res->mod);
        return;
    }
    gxp_strlcpy(res->version, (res->sdk_version == 220u) ? "D3D8.1" : "D3D8.0", sizeof(res->version));

    HWND hwnd = gxp_create_window("GXPDRAW D3D8", 0);
    D3DADAPTER_IDENTIFIER8 *ident = (D3DADAPTER_IDENTIFIER8 *)gxp_alloc(sizeof(D3DADAPTER_IDENTIFIER8));
    uint32_t *canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));
    IDirect3DDevice8 *dev = NULL;
    IDirect3DTexture8 *tex = NULL;
    IDirect3DSurface8 *bb = NULL, *sys = NULL;

    if (!hwnd || !ident || !canvas) {
        gxp_set_error(res, "init_alloc_failed", 0, GetLastError());
        goto cleanup;
    }

    if (SUCCEEDED(IDirect3D8_GetAdapterIdentifier(d3d, D3DADAPTER_DEFAULT, 0, ident))) {
        gxp_sanitize_copy(res->driver, ident->Driver, sizeof(res->driver));
        gxp_sanitize_copy(res->device_name, ident->Description, sizeof(res->device_name));
    }

    D3DDISPLAYMODE dmode;
    memset(&dmode, 0, sizeof(dmode));
    HRESULT hr = IDirect3D8_GetAdapterDisplayMode(d3d, D3DADAPTER_DEFAULT, &dmode);
    if (FAILED(hr)) {
        gxp_set_unavailable(res, "no_display_mode", (DWORD)hr, 0);
        goto cleanup;
    }

    D3d8FmtInfo mode_fi;
    if (!d3d8_fmt_info(dmode.Format, &mode_fi)) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto cleanup;
    }

    D3DFORMAT zfmt = D3DFMT_D16;
    int lockable_bb = 0;
    int is_hal = 1;
    HRESULT hal_hr = S_OK;
    hr = try_create_d3d8_dev(d3d, hwnd, D3DDEVTYPE_HAL, dmode.Format, &dev, &zfmt, &lockable_bb);
    if (SUCCEEDED(hr) && dev) {
        res->hal_available = 1;
        gxp_strlcpy(res->d3d_devtype, "HAL", sizeof(res->d3d_devtype));
    } else {
        hal_hr = hr;
        is_hal = 0;
        res->hal_available = 0;
        hr = try_create_d3d8_dev(d3d, hwnd, D3DDEVTYPE_REF, dmode.Format, &dev, &zfmt, &lockable_bb);
        if (FAILED(hr) || !dev) {
            gxp_set_unavailable(res, "no_hal_device", (DWORD)hal_hr, 0);
            goto cleanup;
        }
        gxp_strlcpy(res->d3d_devtype, "REF", sizeof(res->d3d_devtype));
    }

    D3DCAPS8 dev_caps;
    memset(&dev_caps, 0, sizeof(dev_caps));
    if (SUCCEEDED(IDirect3DDevice8_GetDeviceCaps(dev, &dev_caps)))
        res->d3d_dev_caps = dev_caps.DevCaps;

    if (!is_hal) {
        int ref_dll_loaded = (GetModuleHandleA("d3dref8.dll") != NULL) ||
                             (GetModuleHandleA("d3dref8d.dll") != NULL) ||
                             (GetModuleHandleA("d3d8ref.dll") != NULL);
        gxp_strlcpy(res->d3d_ref_dll, ref_dll_loaded ? "loaded" : "missing",
                    sizeof(res->d3d_ref_dll));
        if (res->mod.origin == GXP_ORIGIN_SYSTEM && !ref_dll_loaded) {
            /* Retail Microsoft d3d8.dll creates a built-in no-op Null Reference
             * Device when SDK-only d3dref8.dll is absent (Direct3D 9 separated
             * this into D3DDEVTYPE_NULLREF). Report unavailable rather than
             * running pixel readback against a non-rasterizing stub.
             */
            gxp_strlcpy(res->d3d_devtype, "NULLREF", sizeof(res->d3d_devtype));
            gxp_set_unavailable(res, "no_hal_null_ref", (DWORD)hal_hr, 0);
            goto cleanup;
        }
    }

    res->depth_bits = d3d8_depth_bits(zfmt);

    tex = create_d3d8_tex(dev, res);
    if (!tex) {
        gxp_set_error(res, "create_texture_failed", 0, 0);
        goto cleanup;
    }

    D3DVIEWPORT8 vp = { 0, 0, GXP_SCENE_W, GXP_SCENE_H, 0.0f, 1.0f };
    IDirect3DDevice8_SetViewport(dev, &vp);

    IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SPECULARENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_DITHERENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, D3DZB_TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZWRITEENABLE, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZFUNC, D3DCMP_LESS);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);

    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetTexture(dev, 0, NULL);
    IDirect3DDevice8_SetTexture(dev, 1, NULL);
    IDirect3DDevice8_SetVertexShader(dev, D3D8_FVF);

    hr = IDirect3DDevice8_BeginScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "begin_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hr = IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                GXP_D3DCOLOR(GXP_BG_R, GXP_BG_G, GXP_BG_B, 255), 1.0f, 0);
    if (FAILED(hr)) {
        IDirect3DDevice8_EndScene(dev);
        gxp_set_error(res, "clear_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DWORD tri_col = GXP_D3DCOLOR(GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    D3d8Vertex tri[3] = {
        {  7.5f,  7.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f },
        { 55.5f,  7.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f },
        {  7.5f, 55.5f, 0.50f, 1.0f, tri_col, 0.0f, 0.0f }
    };
    hr = IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, tri, sizeof(D3d8Vertex));
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_tri_failed", (DWORD)hr, 0); goto cleanup; }

    D3d8Vertex grad[3] = {
        {  93.5f,  7.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_A_R, GXP_GRAD_A_G, GXP_GRAD_A_B, 255), 0.0f, 0.0f },
        { 121.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_B_R, GXP_GRAD_B_G, GXP_GRAD_B_B, 255), 0.0f, 0.0f },
        {  65.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_C_R, GXP_GRAD_C_G, GXP_GRAD_C_B, 255), 0.0f, 0.0f }
    };
    hr = IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, grad, sizeof(D3d8Vertex));
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_grad_failed", (DWORD)hr, 0); goto cleanup; }

    hr = d3d8_draw_quad(dev, 8.0f, 68.0f, 60.0f, 120.0f, 0.50f,
                        GXP_D3DCOLOR(GXP_ZBASE_R, GXP_ZBASE_G, GXP_ZBASE_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d8_draw_quad(dev, 8.0f, 68.0f, 34.0f, 94.0f, 0.80f,
                            GXP_D3DCOLOR(GXP_ZFAR_R, GXP_ZFAR_G, GXP_ZFAR_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d8_draw_quad(dev, 34.0f, 68.0f, 60.0f, 94.0f, 0.25f,
                            GXP_D3DCOLOR(GXP_ZNEAR_R, GXP_ZNEAR_G, GXP_ZNEAR_B, 255), 0, 0, 1, 1);
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_depth_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHAREF, 128);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, TRUE);
    hr = d3d8_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.10f,
                        GXP_D3DCOLOR(GXP_AREJ_R, GXP_AREJ_G, GXP_AREJ_B, GXP_AREJ_A), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d8_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.30f,
                            GXP_D3DCOLOR(GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255), 0, 0, 1, 1);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_alphatest_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice8_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    hr = d3d8_draw_quad(dev, 34.0f, 94.0f, 60.0f, 120.0f, 0.25f,
                        GXP_D3DCOLOR(GXP_BLEND_R, GXP_BLEND_G, GXP_BLEND_B, GXP_BLEND_A), 0, 0, 1, 1);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_blend_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_CURRENT);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    hr = IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)tex);
    res->tex_set_hr = (DWORD)hr;
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "set_texture_failed", (DWORD)hr, 0); goto cleanup; }

    DWORD val_passes = 0;
    HRESULT vhr = IDirect3DDevice8_ValidateDevice(dev, &val_passes);
    res->has_validate_diag = 1;
    res->validate_hr = (DWORD)vhr;
    res->validate_passes = (unsigned)val_passes;

    hr = d3d8_draw_quad(dev, 68.0f, 68.0f, 120.0f, 120.0f, 0.40f,
                        GXP_D3DCOLOR(255, 255, 255, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    IDirect3DDevice8_SetTexture(dev, 0, NULL);
    if (FAILED(hr)) { IDirect3DDevice8_EndScene(dev); gxp_set_error(res, "draw_tex_failed", (DWORD)hr, 0); goto cleanup; }

    hr = IDirect3DDevice8_EndScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "end_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hr = IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    if (FAILED(hr) || !bb) {
        gxp_set_error(res, "get_backbuffer_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    D3DSURFACE_DESC bbd;
    memset(&bbd, 0, sizeof(bbd));
    IDirect3DSurface8_GetDesc(bb, &bbd);
    D3d8FmtInfo bb_fi;
    if (!d3d8_fmt_info(bbd.Format, &bb_fi)) {
        gxp_set_error(res, "unsupported_bb_format", 0, 0);
        goto cleanup;
    }
    gxp_strlcpy(res->pixel_format, bb_fi.name, sizeof(res->pixel_format));
    gxp_mask_info(bb_fi.r_mask, NULL, &res->r_bits);
    gxp_mask_info(bb_fi.g_mask, NULL, &res->g_bits);
    gxp_mask_info(bb_fi.b_mask, NULL, &res->b_bits);

    if (FAILED(IDirect3DDevice8_CreateImageSurface(dev, bbd.Width, bbd.Height,
                                                   bbd.Format, &sys))) {
        sys = NULL;
    }

    int read_ok = d3d8_readback_canvas(dev, bb, sys, &bb_fi, lockable_bb, canvas, res, &hr);

    if (!read_ok) {
        gxp_set_error(res, "readback_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    int is_software = (!is_hal) || gxp_looks_software_name(res->driver, res->device_name);
    gxp_evaluate_3d(cfg, res, canvas, is_software);

    /* Exercise the hardware-backed PS1.1 subset only on GlassXP app-local HAL.
     * Standard system runtime tests (Windows 2000/XP stock d3d8.dll) remain unchanged.
     */
    if (res->status == GXP_STATUS_PASS_ACCEL &&
        res->mod.origin == GXP_ORIGIN_APP_LOCAL &&
        is_hal && !is_software &&
        d3d8_streq_ci(res->driver, "GXPGPU.DLL")) {
        d3d8_run_ps1_e2e(dev, tex, bb, sys, &bb_fi, lockable_bb, &dev_caps, canvas, res);
    }

cleanup:
    if (sys) IDirect3DSurface8_Release(sys);
    if (bb)  IDirect3DSurface8_Release(bb);
    if (tex) IDirect3DTexture8_Release(tex);
    if (dev) IDirect3DDevice8_Release(dev);
    if (d3d) IDirect3D8_Release(d3d);
    gxp_free(canvas);
    gxp_free(ident);
    if (hwnd) gxp_destroy_window(hwnd);
    gxp_unload_module(&res->mod);
}

void gxp_run_d3d8(const GxpRunConfig *cfg, GxpBackendResult *res) {
    gxp_result_init(res, "d3d8", "d3d8.dll");
    D3d8Args args = { cfg, res };
    DWORD ec = 0, ea = 0;
    if (gxp_seh_call(d3d8_body, &args, &ec, &ea)) {
        res->exc_code = ec;
        res->exc_addr = ea;
        gxp_set_error(res, "seh_exception", 0, 0);
        gxp_unload_module(&res->mod);
    }
}
