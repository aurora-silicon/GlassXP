/* DirectDraw 2D + Direct3D 7 HAL + Direct3D 7 RGB software conformance
 * backends via dynamically loaded ddraw.dll.
 * Tolerates DirectDraw 1/7 entry differences, 16/24/32bpp surfaces, explicit
 * vs implicit Z-buffers, and managed/sysmem/vidmem texture pools.
 */
#define DIRECTDRAW_VERSION 0x0700
#define DIRECT3D_VERSION   0x0700
#define COBJMACROS
#include "gxpdraw.h"
#include <ddraw.h>
#include <d3d.h>

/* Local GUIDs so we link cleanly under -nostdlib without -ldxguid. */
static const GUID GXP_IID_IDirectDraw7 = {
    0x15e65ec0u, 0x3b9cu, 0x11d2u,
    { 0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b }
};
static const GUID GXP_IID_IDirect3D7 = {
    0xf5049e77u, 0x4861u, 0x11d2u,
    { 0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8 }
};
static const GUID GXP_IID_IDirect3DRGBDevice = {
    0xa4665c60u, 0x2673u, 0x11cfu,
    { 0xa3, 0x1a, 0x00, 0xaa, 0x00, 0xb9, 0x33, 0x56 }
};
static const GUID GXP_IID_IDirect3DHALDevice = {
    0x84e63de0u, 0x46aau, 0x11cfu,
    { 0x81, 0x6f, 0x00, 0x00, 0xc0, 0x20, 0x15, 0x6e }
};
static const GUID GXP_IID_IDirect3DTnLHalDevice = {
    0xf5049e78u, 0x4861u, 0x11d2u,
    { 0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8 }
};

typedef HRESULT (WINAPI *PFN_DirectDrawCreateEx)(GUID *, void **, REFIID, IUnknown *);
typedef HRESULT (WINAPI *PFN_DirectDrawCreate)(GUID *, LPDIRECTDRAW *, IUnknown *);

typedef struct {
    float x, y, z, rhw;
    DWORD color;
    DWORD specular;
    float u, v;
} D3d7Vertex;

#define D3D7_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)

static void *dd_sym(HMODULE hm, const char *name) {
    union {
        FARPROC fp;
        void *vp;
    } u;
    u.fp = GetProcAddress(hm, name);
    return u.vp;
}

static int guid_eq(const GUID *a, const GUID *b) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0; i < sizeof(GUID); ++i)
        if (pa[i] != pb[i])
            return 0;
    return 1;
}

static void describe_ddpf(const DDPIXELFORMAT *pf, GxpBackendResult *res) {
    unsigned rb = 0, gb = 0, bb = 0;
    gxp_mask_info(pf->dwRBitMask, NULL, &rb);
    gxp_mask_info(pf->dwGBitMask, NULL, &gb);
    gxp_mask_info(pf->dwBBitMask, NULL, &bb);
    res->r_bits = rb;
    res->g_bits = gb;
    res->b_bits = bb;

    if (pf->dwRGBBitCount == 32) {
        gxp_strlcpy(res->pixel_format,
                    (pf->dwFlags & DDPF_ALPHAPIXELS) ? "A8R8G8B8" : "X8R8G8B8",
                    sizeof(res->pixel_format));
    } else if (pf->dwRGBBitCount == 24) {
        gxp_strlcpy(res->pixel_format, "R8G8B8", sizeof(res->pixel_format));
    } else if (pf->dwRGBBitCount == 16) {
        if (gb == 6)
            gxp_strlcpy(res->pixel_format, "R5G6B5", sizeof(res->pixel_format));
        else if (rb == 5 && gb == 5 && bb == 5)
            gxp_strlcpy(res->pixel_format, "X1R5G5B5", sizeof(res->pixel_format));
        else
            gxp_strlcpy(res->pixel_format, "RGB16", sizeof(res->pixel_format));
    } else {
        gxp_strlcpy(res->pixel_format, "OTHER", sizeof(res->pixel_format));
    }
}

static void write_dd_pixel(uint8_t *row, unsigned x, unsigned bpp, uint32_t px) {
    if (bpp == 32) {
        ((uint32_t *)row)[x] = px;
    } else if (bpp == 24) {
        row[x * 3 + 0] = (uint8_t)(px & 0xFFu);
        row[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFFu);
        row[x * 3 + 2] = (uint8_t)((px >> 16) & 0xFFu);
    } else if (bpp == 16) {
        ((uint16_t *)row)[x] = (uint16_t)(px & 0xFFFFu);
    }
}

static void fill_sprite_surface(void *bits, int pitch, const DDPIXELFORMAT *pf) {
    uint32_t c_top = gxp_pack_rgb_masks(pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
                                        pf->dwRGBAlphaBitMask,
                                        GXP_DD_TOP_R, GXP_DD_TOP_G, GXP_DD_TOP_B, 255);
    uint32_t c_bot = gxp_pack_rgb_masks(pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
                                        pf->dwRGBAlphaBitMask,
                                        GXP_DD_BOT_R, GXP_DD_BOT_G, GXP_DD_BOT_B, 255);
    uint32_t c_key = gxp_pack_rgb_masks(pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
                                        pf->dwRGBAlphaBitMask,
                                        GXP_DD_KEY_R, GXP_DD_KEY_G, GXP_DD_KEY_B, 255);
    uint8_t *base = (uint8_t *)bits;
    for (unsigned y = 0; y < 32; ++y) {
        uint8_t *row = base + (int)y * pitch;
        for (unsigned x = 0; x < 32; ++x) {
            uint32_t px;
            if (x >= 8 && x < 24 && y >= 8 && y < 24)
                px = c_key;
            else if (y < 16)
                px = c_top;
            else
                px = c_bot;
            write_dd_pixel(row, x, pf->dwRGBBitCount, px);
        }
    }
}

static HRESULT create_dd7(HMODULE hm, IDirectDraw7 **out_dd7, IDirectDraw **out_dd1) {
    *out_dd7 = NULL;
    if (out_dd1)
        *out_dd1 = NULL;

    PFN_DirectDrawCreateEx pEx = (PFN_DirectDrawCreateEx)dd_sym(hm, "DirectDrawCreateEx");
    if (pEx) {
        HRESULT hr = pEx(NULL, (void **)out_dd7, &GXP_IID_IDirectDraw7, NULL);
        if (SUCCEEDED(hr) && *out_dd7)
            return S_OK;
    }

    PFN_DirectDrawCreate pCr = (PFN_DirectDrawCreate)dd_sym(hm, "DirectDrawCreate");
    if (!pCr)
        return E_NOINTERFACE;

    IDirectDraw *dd1 = NULL;
    HRESULT hr = pCr(NULL, &dd1, NULL);
    if (FAILED(hr) || !dd1)
        return hr;

    hr = IDirectDraw_QueryInterface(dd1, &GXP_IID_IDirectDraw7, (void **)out_dd7);
    if (SUCCEEDED(hr) && *out_dd7) {
        IDirectDraw_Release(dd1);
        return S_OK;
    }

    if (out_dd1) {
        *out_dd1 = dd1;
        return S_OK;
    }
    IDirectDraw_Release(dd1);
    return hr;
}

static int dd_looks_non_hw_name(const char *driver, const char *desc) {
    if (gxp_looks_software_name(driver, desc))
        return 1;
    if ((driver && gxp_stristr(driver, "unavailable")) ||
        (desc && gxp_stristr(desc, "unavailable")))
        return 1;
    return 0;
}

static int dd_caps_has_hal(DWORD hal_caps) {
    const DWORD req = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL);
    return ((hal_caps & DDCAPS_NOHARDWARE) == 0u) &&
           ((hal_caps & req) == req);
}

static int dd_lock_pitch(LONG lPitch, unsigned width, unsigned bpp) {
    return (lPitch != 0) ? (int)lPitch : (int)(width * (bpp / 8u));
}

static void record_dd7_ident(IDirectDraw7 *dd7, GxpBackendResult *res) {
    DDDEVICEIDENTIFIER2 *ident = (DDDEVICEIDENTIFIER2 *)gxp_alloc(sizeof(DDDEVICEIDENTIFIER2));
    if (!ident)
        return;
    if (SUCCEEDED(IDirectDraw7_GetDeviceIdentifier(dd7, ident, 0))) {
        gxp_sanitize_copy(res->driver, ident->szDriver, sizeof(res->driver));
        gxp_sanitize_copy(res->device_name, ident->szDescription, sizeof(res->device_name));
    }
    gxp_free(ident);
}

/* ---- DirectDraw 2D backend ---- */

typedef struct {
    const GxpRunConfig *cfg;
    GxpBackendResult *res;
    HMODULE hm;
} DdrawArgs;

static void run_ddraw_v1_fallback(const GxpRunConfig *cfg, GxpBackendResult *res,
                                  IDirectDraw *dd1, HWND hwnd) {
    HRESULT hr = IDirectDraw_SetCooperativeLevel(dd1, hwnd, DDSCL_NORMAL);
    if (FAILED(hr)) {
        gxp_set_error(res, "set_coop_failed", (DWORD)hr, 0);
        return;
    }

    DDCAPS *hal = (DDCAPS *)gxp_alloc(sizeof(DDCAPS));
    DDCAPS *hel = (DDCAPS *)gxp_alloc(sizeof(DDCAPS));
    uint32_t *canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));
    IDirectDrawSurface *dst = NULL, *src = NULL;

    if (!hal || !hel || !canvas) {
        gxp_set_error(res, "out_of_memory", 0, 0);
        goto done;
    }

    hal->dwSize = sizeof(DDCAPS);
    hel->dwSize = sizeof(DDCAPS);
    if (SUCCEEDED(IDirectDraw_GetCaps(dd1, hal, hel))) {
        res->hal_caps = hal->dwCaps;
        res->hel_caps = hel->dwCaps;
    }
    int has_hal = dd_caps_has_hal(res->hal_caps) &&
                  !dd_looks_non_hw_name(res->driver, res->device_name);
    res->hal_available = has_hal;

    DDSURFACEDESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    sd.dwWidth = GXP_SCENE_W;
    sd.dwHeight = GXP_SCENE_H;

    hr = E_FAIL;
    if (has_hal) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
        hr = IDirectDraw_CreateSurface(dd1, &sd, &dst, NULL);
    }
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
        hr = IDirectDraw_CreateSurface(dd1, &sd, &dst, NULL);
    }
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        hr = IDirectDraw_CreateSurface(dd1, &sd, &dst, NULL);
    }
    if (FAILED(hr) || !dst) {
        if (hr == DDERR_NODIRECTDRAWHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "create_surface_failed", (DWORD)hr, 0);
        goto done;
    }

    DDSCAPS scaps;
    memset(&scaps, 0, sizeof(scaps));
    IDirectDrawSurface_GetCaps(dst, &scaps);
    int in_vidmem = (scaps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0;
    gxp_strlcpy(res->surface_mem, in_vidmem ? "vidmem" : "sysmem", sizeof(res->surface_mem));

    sd.dwWidth = 32;
    sd.dwHeight = 32;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN |
                        (in_vidmem ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    hr = IDirectDraw_CreateSurface(dd1, &sd, &src, NULL);
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        hr = IDirectDraw_CreateSurface(dd1, &sd, &src, NULL);
    }
    if (FAILED(hr) || !src) {
        gxp_set_error(res, "create_src_surface_failed", (DWORD)hr, 0);
        goto done;
    }

    DDPIXELFORMAT pf;
    memset(&pf, 0, sizeof(pf));
    pf.dwSize = sizeof(pf);
    hr = IDirectDrawSurface_GetPixelFormat(dst, &pf);
    if (FAILED(hr)) {
        gxp_set_error(res, "get_pixel_format_failed", (DWORD)hr, 0);
        goto done;
    }
    describe_ddpf(&pf, res);
    if (!(pf.dwFlags & DDPF_RGB) || pf.dwRGBBitCount < 15 ||
        res->r_bits < 5 || res->g_bits < 5 || res->b_bits < 5) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto done;
    }

    DDSURFACEDESC lock;
    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface_Lock(src, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) {
        gxp_set_error(res, "lock_src_failed", (DWORD)hr, 0);
        goto done;
    }
    fill_sprite_surface(lock.lpSurface, dd_lock_pitch(lock.lPitch, 32u, pf.dwRGBBitCount), &pf);
    IDirectDrawSurface_Unlock(src, lock.lpSurface);

    DDBLTFX fx;
    memset(&fx, 0, sizeof(fx));
    fx.dwSize = sizeof(fx);

    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_BG_R, GXP_BG_G, GXP_BG_B, 255);
    hr = IDirectDrawSurface_Blt(dst, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_bg_failed", (DWORD)hr, 0); goto done; }

    RECT rc_rect = { 8, 8, 56, 56 };
    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    hr = IDirectDrawSurface_Blt(dst, &rc_rect, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_rect_failed", (DWORD)hr, 0); goto done; }

    RECT rc_copy = { 72, 8, 104, 40 };
    hr = IDirectDrawSurface_Blt(dst, &rc_copy, src, NULL, DDBLT_WAIT, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "blt_copy_failed", (DWORD)hr, 0); goto done; }

    RECT rc_amber = { 8, 72, 56, 120 };
    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255);
    hr = IDirectDrawSurface_Blt(dst, &rc_amber, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_ckey_bg_failed", (DWORD)hr, 0); goto done; }

    DDCOLORKEY ck;
    uint32_t key_px = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                         pf.dwRGBAlphaBitMask,
                                         GXP_DD_KEY_R, GXP_DD_KEY_G, GXP_DD_KEY_B, 255);
    ck.dwColorSpaceLowValue = key_px;
    ck.dwColorSpaceHighValue = key_px;
    hr = IDirectDrawSurface_SetColorKey(src, DDCKEY_SRCBLT, &ck);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOCOLORKEYHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "set_colorkey_failed", (DWORD)hr, 0);
        goto done;
    }

    RECT rc_ckey = { 16, 80, 48, 112 };
    hr = IDirectDrawSurface_Blt(dst, &rc_ckey, src, NULL, DDBLT_KEYSRC | DDBLT_WAIT, NULL);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOCOLORKEYHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "blt_colorkey_failed", (DWORD)hr, 0);
        goto done;
    }

    RECT rc_strip = { 0, 0, 8, 32 };
    RECT rc_stretch = { 72, 72, 120, 120 };
    hr = IDirectDrawSurface_Blt(dst, &rc_stretch, src, &rc_strip, DDBLT_WAIT, NULL);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOSTRETCHHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "blt_stretch_failed", (DWORD)hr, 0);
        goto done;
    }

    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface_Lock(dst, NULL, &lock, DDLOCK_READONLY | DDLOCK_WAIT, NULL);
    if (FAILED(hr))
        hr = IDirectDrawSurface_Lock(dst, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "lock_readback_failed", (DWORD)hr, 0); goto done; }

    gxp_strlcpy(res->readback_path, "IDirectDrawSurface_Lock", sizeof(res->readback_path));
    int dec_ok = gxp_decode_surface_masks(lock.lpSurface,
                                          dd_lock_pitch(lock.lPitch, GXP_SCENE_W, pf.dwRGBBitCount),
                                          GXP_SCENE_W, GXP_SCENE_H, pf.dwRGBBitCount,
                                          pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                          canvas);
    IDirectDrawSurface_Unlock(dst, lock.lpSurface);
    if (!dec_ok) {
        gxp_set_error(res, "decode_surface_failed", 0, 0);
        goto done;
    }

    int is_sw = (!has_hal || !in_vidmem ||
                 dd_looks_non_hw_name(res->driver, res->device_name));
    gxp_evaluate_ddraw(cfg, res, canvas, is_sw);

done:
    if (src) IDirectDrawSurface_Release(src);
    if (dst) IDirectDrawSurface_Release(dst);
    gxp_free(canvas);
    gxp_free(hel);
    gxp_free(hal);
}

static void ddraw_body(void *arg) {
    DdrawArgs *a = (DdrawArgs *)arg;
    const GxpRunConfig *cfg = a->cfg;
    GxpBackendResult *res = a->res;

    HWND hwnd = gxp_create_window("GXPDRAW DirectDraw", 0);
    IDirectDraw7 *dd7 = NULL;
    IDirectDraw *dd1 = NULL;
    IDirectDrawSurface7 *dst = NULL, *src = NULL;
    DDCAPS *hal = (DDCAPS *)gxp_alloc(sizeof(DDCAPS));
    DDCAPS *hel = (DDCAPS *)gxp_alloc(sizeof(DDCAPS));
    uint32_t *canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));

    if (!hwnd || !hal || !hel || !canvas) {
        gxp_set_error(res, "init_alloc_failed", 0, GetLastError());
        goto cleanup;
    }

    HRESULT hr = create_dd7(a->hm, &dd7, &dd1);
    if (FAILED(hr) || (!dd7 && !dd1)) {
        gxp_set_unavailable(res, "ddraw_create_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    if (!dd7 && dd1) {
        gxp_strlcpy(res->version, "DDraw1", sizeof(res->version));
        run_ddraw_v1_fallback(cfg, res, dd1, hwnd);
        goto cleanup;
    }

    gxp_strlcpy(res->version, "DDraw7", sizeof(res->version));
    record_dd7_ident(dd7, res);

    if (res->mod.origin == GXP_ORIGIN_APP_LOCAL &&
        gxp_stristr(res->device_name, "unavailable")) {
        gxp_set_unavailable(res, "hw_unavailable", 0, 0);
        goto cleanup;
    }

    hr = IDirectDraw7_SetCooperativeLevel(dd7, hwnd, DDSCL_NORMAL);
    if (FAILED(hr)) {
        gxp_set_error(res, "set_coop_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hal->dwSize = sizeof(DDCAPS);
    hel->dwSize = sizeof(DDCAPS);
    if (SUCCEEDED(IDirectDraw7_GetCaps(dd7, hal, hel))) {
        res->hal_caps = hal->dwCaps;
        res->hel_caps = hel->dwCaps;
    }
    int has_hal = dd_caps_has_hal(res->hal_caps) &&
                  !dd_looks_non_hw_name(res->driver, res->device_name);
    res->hal_available = has_hal;

    DDSURFACEDESC2 sd;
    memset(&sd, 0, sizeof(sd));
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    sd.dwWidth = GXP_SCENE_W;
    sd.dwHeight = GXP_SCENE_H;

    hr = E_FAIL;
    if (has_hal) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
        hr = IDirectDraw7_CreateSurface(dd7, &sd, &dst, NULL);
    }
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
        hr = IDirectDraw7_CreateSurface(dd7, &sd, &dst, NULL);
    }
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        hr = IDirectDraw7_CreateSurface(dd7, &sd, &dst, NULL);
    }
    if (FAILED(hr) || !dst) {
        if (hr == DDERR_NODIRECTDRAWHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "create_surface_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DDSCAPS2 scaps;
    memset(&scaps, 0, sizeof(scaps));
    IDirectDrawSurface7_GetCaps(dst, &scaps);
    int in_vidmem = (scaps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0;
    gxp_strlcpy(res->surface_mem, in_vidmem ? "vidmem" : "sysmem", sizeof(res->surface_mem));

    sd.dwWidth = 32;
    sd.dwHeight = 32;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN |
                        (in_vidmem ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    hr = IDirectDraw7_CreateSurface(dd7, &sd, &src, NULL);
    if (FAILED(hr)) {
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        hr = IDirectDraw7_CreateSurface(dd7, &sd, &src, NULL);
    }
    if (FAILED(hr) || !src) {
        gxp_set_error(res, "create_src_surface_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DDPIXELFORMAT pf;
    memset(&pf, 0, sizeof(pf));
    pf.dwSize = sizeof(pf);
    hr = IDirectDrawSurface7_GetPixelFormat(dst, &pf);
    if (FAILED(hr)) {
        gxp_set_error(res, "get_pixel_format_failed", (DWORD)hr, 0);
        goto cleanup;
    }
    describe_ddpf(&pf, res);
    if (!(pf.dwFlags & DDPF_RGB) || pf.dwRGBBitCount < 15 ||
        res->r_bits < 5 || res->g_bits < 5 || res->b_bits < 5) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto cleanup;
    }

    DDSURFACEDESC2 lock;
    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface7_Lock(src, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) {
        gxp_set_error(res, "lock_src_failed", (DWORD)hr, 0);
        goto cleanup;
    }
    fill_sprite_surface(lock.lpSurface, dd_lock_pitch(lock.lPitch, 32u, pf.dwRGBBitCount), &pf);
    IDirectDrawSurface7_Unlock(src, NULL);

    DDBLTFX fx;
    memset(&fx, 0, sizeof(fx));
    fx.dwSize = sizeof(fx);

    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_BG_R, GXP_BG_G, GXP_BG_B, 255);
    hr = IDirectDrawSurface7_Blt(dst, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_bg_failed", (DWORD)hr, 0); goto cleanup; }

    RECT rc_rect = { 8, 8, 56, 56 };
    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    hr = IDirectDrawSurface7_Blt(dst, &rc_rect, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_rect_failed", (DWORD)hr, 0); goto cleanup; }

    RECT rc_copy = { 72, 8, 104, 40 };
    hr = IDirectDrawSurface7_Blt(dst, &rc_copy, src, NULL, DDBLT_WAIT, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "blt_copy_failed", (DWORD)hr, 0); goto cleanup; }

    RECT rc_amber = { 8, 72, 56, 120 };
    fx.dwFillColor = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                        pf.dwRGBAlphaBitMask, GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255);
    hr = IDirectDrawSurface7_Blt(dst, &rc_amber, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) { gxp_set_error(res, "blt_fill_ckey_bg_failed", (DWORD)hr, 0); goto cleanup; }

    DDCOLORKEY ck;
    uint32_t key_px = gxp_pack_rgb_masks(pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                         pf.dwRGBAlphaBitMask,
                                         GXP_DD_KEY_R, GXP_DD_KEY_G, GXP_DD_KEY_B, 255);
    ck.dwColorSpaceLowValue = key_px;
    ck.dwColorSpaceHighValue = key_px;
    hr = IDirectDrawSurface7_SetColorKey(src, DDCKEY_SRCBLT, &ck);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOCOLORKEYHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "set_colorkey_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    RECT rc_ckey = { 16, 80, 48, 112 };
    hr = IDirectDrawSurface7_Blt(dst, &rc_ckey, src, NULL, DDBLT_KEYSRC | DDBLT_WAIT, NULL);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOCOLORKEYHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "blt_colorkey_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    RECT rc_strip = { 0, 0, 8, 32 };
    RECT rc_stretch = { 72, 72, 120, 120 };
    hr = IDirectDrawSurface7_Blt(dst, &rc_stretch, src, &rc_strip, DDBLT_WAIT, NULL);
    if (FAILED(hr)) {
        if (!has_hal && hr == DDERR_NOSTRETCHHW)
            gxp_set_unavailable(res, "no_ddraw_hw", (DWORD)hr, 0);
        else
            gxp_set_error(res, "blt_stretch_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface7_Lock(dst, NULL, &lock, DDLOCK_READONLY | DDLOCK_WAIT, NULL);
    if (FAILED(hr))
        hr = IDirectDrawSurface7_Lock(dst, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) { gxp_set_error(res, "lock_readback_failed", (DWORD)hr, 0); goto cleanup; }

    gxp_strlcpy(res->readback_path, "IDirectDrawSurface7_Lock", sizeof(res->readback_path));
    int dec_ok = gxp_decode_surface_masks(lock.lpSurface,
                                          dd_lock_pitch(lock.lPitch, GXP_SCENE_W, pf.dwRGBBitCount),
                                          GXP_SCENE_W, GXP_SCENE_H, pf.dwRGBBitCount,
                                          pf.dwRBitMask, pf.dwGBitMask, pf.dwBBitMask,
                                          canvas);
    IDirectDrawSurface7_Unlock(dst, NULL);
    if (!dec_ok) {
        gxp_set_error(res, "decode_surface_failed", 0, 0);
        goto cleanup;
    }

    int is_sw = (!has_hal || !in_vidmem ||
                 dd_looks_non_hw_name(res->driver, res->device_name));
    gxp_evaluate_ddraw(cfg, res, canvas, is_sw);

cleanup:
    if (src) IDirectDrawSurface7_Release(src);
    if (dst) IDirectDrawSurface7_Release(dst);
    if (dd7) IDirectDraw7_Release(dd7);
    if (dd1) IDirectDraw_Release(dd1);
    gxp_free(canvas);
    gxp_free(hel);
    gxp_free(hal);
    if (hwnd) gxp_destroy_window(hwnd);
}

/* ---- Direct3D 7 HAL & RGB backends ---- */

typedef struct {
    int want_hal;
    int found_tnl;
    int found_hal;
    int found_rgb;
    char name[96];
    char desc[128];
} D3d7EnumDevCtx;

static HRESULT CALLBACK enum_d3d7_dev_cb(char *desc, char *name,
                                         D3DDEVICEDESC7 *ddesc, void *ctx_ptr) {
    D3d7EnumDevCtx *c = (D3d7EnumDevCtx *)ctx_ptr;
    if (!ddesc)
        return D3DENUMRET_OK;
    if (guid_eq(&ddesc->deviceGUID, &GXP_IID_IDirect3DTnLHalDevice)) {
        c->found_tnl = 1;
        if (c->want_hal) {
            gxp_sanitize_copy(c->name, name, sizeof(c->name));
            gxp_sanitize_copy(c->desc, desc, sizeof(c->desc));
        }
    } else if (guid_eq(&ddesc->deviceGUID, &GXP_IID_IDirect3DHALDevice)) {
        c->found_hal = 1;
        if (c->want_hal && !c->found_tnl) {
            gxp_sanitize_copy(c->name, name, sizeof(c->name));
            gxp_sanitize_copy(c->desc, desc, sizeof(c->desc));
        }
    } else if (guid_eq(&ddesc->deviceGUID, &GXP_IID_IDirect3DRGBDevice)) {
        c->found_rgb = 1;
        if (!c->want_hal) {
            gxp_sanitize_copy(c->name, name, sizeof(c->name));
            gxp_sanitize_copy(c->desc, desc, sizeof(c->desc));
        }
    }
    return D3DENUMRET_OK;
}

typedef struct {
    int found;
    int best_score;
    DDPIXELFORMAT pf;
} D3d7FmtPick;

static HRESULT CALLBACK enum_zbuf_cb(DDPIXELFORMAT *pf, void *ctx_ptr) {
    D3d7FmtPick *p = (D3d7FmtPick *)ctx_ptr;
    if (!pf || !(pf->dwFlags & DDPF_ZBUFFER))
        return D3DENUMRET_OK;
    int score = 0;
    if (pf->dwZBufferBitDepth == 24) score = 30;
    else if (pf->dwZBufferBitDepth == 32) score = 25;
    else if (pf->dwZBufferBitDepth == 16) score = 20;
    else score = 10;
    if (!(pf->dwFlags & DDPF_STENCILBUFFER))
        score += 5;
    if (!p->found || score > p->best_score) {
        p->found = 1;
        p->best_score = score;
        p->pf = *pf;
    }
    return D3DENUMRET_OK;
}

#define D3D7_MAX_TEX_FMTS 8

typedef struct {
    unsigned count;
    int scores[D3D7_MAX_TEX_FMTS];
    DDPIXELFORMAT fmts[D3D7_MAX_TEX_FMTS];
} D3d7TexFmtList;

static HRESULT CALLBACK enum_tex_cb(DDPIXELFORMAT *pf, void *ctx_ptr) {
    D3d7TexFmtList *list = (D3d7TexFmtList *)ctx_ptr;
    if (!pf || !(pf->dwFlags & DDPF_RGB))
        return D3DENUMRET_OK;
    /* Strictly require uncompressed direct RGB (optionally with straight alpha).
     * Rejects palettized, FOURCC/compressed, luminance, bump, YUV, premult, Z.
     */
    if ((pf->dwFlags & ~(DDPF_RGB | DDPF_ALPHAPIXELS)) != 0u)
        return D3DENUMRET_OK;
    if ((pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBAlphaBitMask == 0u)
        return D3DENUMRET_OK;
    if (pf->dwRGBBitCount != 16u && pf->dwRGBBitCount != 24u && pf->dwRGBBitCount != 32u)
        return D3DENUMRET_OK;

    unsigned rb = 0, gb = 0, bb = 0;
    gxp_mask_info(pf->dwRBitMask, NULL, &rb);
    gxp_mask_info(pf->dwGBitMask, NULL, &gb);
    gxp_mask_info(pf->dwBBitMask, NULL, &bb);
    if (rb < 4 || gb < 4 || bb < 4)
        return D3DENUMRET_OK;

    /* Prefer opaque 32-bit X8R8G8B8 (matches opaque 4-quadrant scene texture
     * and avoids alpha-channel quirks), then 32-bit A8R8G8B8, then 16-bit/24-bit.
     */
    int score = 0;
    if (pf->dwRGBBitCount == 32u)
        score = (pf->dwFlags & DDPF_ALPHAPIXELS) ? 50 : 55;
    else if (pf->dwRGBBitCount == 16u)
        score = (pf->dwFlags & DDPF_ALPHAPIXELS) ? 30 : ((gb == 6) ? 40 : 35);
    else if (pf->dwRGBBitCount == 24u)
        score = 25;

    unsigned pos = list->count;
    if (pos < D3D7_MAX_TEX_FMTS) {
        list->count++;
    } else if (score <= list->scores[D3D7_MAX_TEX_FMTS - 1]) {
        return D3DENUMRET_OK;
    } else {
        pos = D3D7_MAX_TEX_FMTS - 1;
    }
    while (pos > 0 && score > list->scores[pos - 1]) {
        list->scores[pos] = list->scores[pos - 1];
        list->fmts[pos] = list->fmts[pos - 1];
        --pos;
    }
    list->scores[pos] = score;
    list->fmts[pos] = *pf;
    return D3DENUMRET_OK;
}

static HRESULT d3d7_draw_quad(IDirect3DDevice7 *dev, float x0, float y0, float x1, float y1,
                              float z, DWORD color, float u0, float v0, float u1, float v1) {
    float ax0 = x0 - 0.5f, ay0 = y0 - 0.5f;
    float ax1 = x1 - 0.5f, ay1 = y1 - 0.5f;
    D3d7Vertex v[6] = {
        { ax0, ay0, z, 1.0f, color, 0u, u0, v0 },
        { ax1, ay0, z, 1.0f, color, 0u, u1, v0 },
        { ax1, ay1, z, 1.0f, color, 0u, u1, v1 },
        { ax0, ay0, z, 1.0f, color, 0u, u0, v0 },
        { ax1, ay1, z, 1.0f, color, 0u, u1, v1 },
        { ax0, ay1, z, 1.0f, color, 0u, u0, v1 }
    };
    return IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3D7_FVF, v, 6, 0);
}

static void format_ddpf_tag(const DDPIXELFORMAT *pf, const char *pool_tag,
                            char *out, size_t cap) {
    GxpBackendResult tmp;
    memset(&tmp, 0, sizeof(tmp));
    describe_ddpf(pf, &tmp);
    gxp_strlcpy(out, tmp.pixel_format, cap);
    size_t n = gxp_strlen(out);
    if (n + 1 < cap) {
        out[n++] = '/';
        out[n] = '\0';
    }
    if (n < cap)
        gxp_strlcpy(out + n, pool_tag, cap - n);
}

static IDirectDrawSurface7 *d3d7_try_build_texture(IDirectDraw7 *dd7, IDirect3DDevice7 *dev,
                                                   const DDPIXELFORMAT *tpf,
                                                   const uint8_t *rgba,
                                                   DWORD caps, DWORD caps2,
                                                   int staged_load,
                                                   const char *pool_tag,
                                                   GxpBackendResult *res) {
    IDirectDrawSurface7 *tex = NULL;
    IDirectDrawSurface7 *stage = NULL;
    DDSURFACEDESC2 td;
    memset(&td, 0, sizeof(td));
    td.dwSize = sizeof(td);
    td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_TEXTURESTAGE;
    td.dwWidth = GXP_TEX_W;
    td.dwHeight = GXP_TEX_H;
    td.ddpfPixelFormat = *tpf;
    td.ddsCaps.dwCaps = caps;
    td.ddsCaps.dwCaps2 = caps2;
    td.dwTextureStage = 0;

    HRESULT hr = IDirectDraw7_CreateSurface(dd7, &td, &tex, NULL);
    if (FAILED(hr)) {
        td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        hr = IDirectDraw7_CreateSurface(dd7, &td, &tex, NULL);
    }
    if (FAILED(hr) || !tex)
        return NULL;

    if (staged_load) {
        DDSURFACEDESC2 sd = td;
        sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
        sd.ddsCaps.dwCaps2 = 0;
        hr = IDirectDraw7_CreateSurface(dd7, &sd, &stage, NULL);
        if (FAILED(hr) || !stage) {
            IDirectDrawSurface7_Release(tex);
            return NULL;
        }
    }

    IDirectDrawSurface7 *fill_target = staged_load ? stage : tex;
    DDPIXELFORMAT actual_pf;
    memset(&actual_pf, 0, sizeof(actual_pf));
    actual_pf.dwSize = sizeof(actual_pf);
    if (FAILED(IDirectDrawSurface7_GetPixelFormat(fill_target, &actual_pf)) ||
        !(actual_pf.dwFlags & DDPF_RGB) || actual_pf.dwRGBBitCount < 16u ||
        actual_pf.dwRBitMask == 0u || actual_pf.dwGBitMask == 0u || actual_pf.dwBBitMask == 0u) {
        actual_pf = *tpf;
    }

    DDSURFACEDESC2 lock;
    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface7_Lock(fill_target, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr) || !lock.lpSurface) {
        if (stage) IDirectDrawSurface7_Release(stage);
        IDirectDrawSurface7_Release(tex);
        return NULL;
    }

    int pitch = (lock.lPitch != 0)
                    ? (int)lock.lPitch
                    : (int)(GXP_TEX_W * (actual_pf.dwRGBBitCount / 8u));
    uint8_t *base = (uint8_t *)lock.lpSurface;
    for (unsigned y = 0; y < GXP_TEX_H; ++y) {
        uint8_t *row = base + (int)y * pitch;
        for (unsigned x = 0; x < GXP_TEX_W; ++x) {
            const uint8_t *s = rgba + (y * GXP_TEX_W + x) * 4u;
            uint32_t px = gxp_pack_rgb_masks(actual_pf.dwRBitMask, actual_pf.dwGBitMask,
                                             actual_pf.dwBBitMask, actual_pf.dwRGBAlphaBitMask,
                                             s[0], s[1], s[2], s[3]);
            write_dd_pixel(row, x, actual_pf.dwRGBBitCount, px);
        }
    }
    hr = IDirectDrawSurface7_Unlock(fill_target, NULL);
    if (FAILED(hr)) {
        if (stage) IDirectDrawSurface7_Release(stage);
        IDirectDrawSurface7_Release(tex);
        return NULL;
    }

    if (staged_load) {
        hr = IDirect3DDevice7_Load(dev, tex, NULL, stage, NULL, 0);
        IDirectDrawSurface7_Release(stage);
        if (FAILED(hr)) {
            IDirectDrawSurface7_Release(tex);
            return NULL;
        }
    }

    /* Verify that the D3D7 device actually accepts binding this texture. */
    hr = IDirect3DDevice7_SetTexture(dev, 0, tex);
    if (FAILED(hr)) {
        res->tex_set_hr = (DWORD)hr;
        IDirectDrawSurface7_Release(tex);
        return NULL;
    }
    IDirect3DDevice7_SetTexture(dev, 0, NULL);
    res->tex_set_hr = 0;
    format_ddpf_tag(&actual_pf, pool_tag, res->tex_format, sizeof(res->tex_format));
    return tex;
}

static IDirectDrawSurface7 *d3d7_create_texture(IDirectDraw7 *dd7, IDirect3DDevice7 *dev,
                                                int is_hal, GxpBackendResult *res) {
    D3d7TexFmtList list;
    memset(&list, 0, sizeof(list));
    IDirect3DDevice7_EnumTextureFormats(dev, enum_tex_cb, &list);

    if (list.count == 0) {
        /* Fallback candidates when EnumTextureFormats yields no RGB format. */
        DDPIXELFORMAT *f0 = &list.fmts[list.count++];
        f0->dwSize = sizeof(*f0);
        f0->dwFlags = DDPF_RGB;
        f0->dwRGBBitCount = 32;
        f0->dwRBitMask = 0x00FF0000u;
        f0->dwGBitMask = 0x0000FF00u;
        f0->dwBBitMask = 0x000000FFu;

        DDPIXELFORMAT *f1 = &list.fmts[list.count++];
        f1->dwSize = sizeof(*f1);
        f1->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        f1->dwRGBBitCount = 32;
        f1->dwRBitMask = 0x00FF0000u;
        f1->dwGBitMask = 0x0000FF00u;
        f1->dwBBitMask = 0x000000FFu;
        f1->dwRGBAlphaBitMask = 0xFF000000u;

        DDPIXELFORMAT *f2 = &list.fmts[list.count++];
        f2->dwSize = sizeof(*f2);
        f2->dwFlags = DDPF_RGB;
        f2->dwRGBBitCount = 16;
        f2->dwRBitMask = 0xF800u;
        f2->dwGBitMask = 0x07E0u;
        f2->dwBBitMask = 0x001Fu;
    }

    uint8_t *rgba = (uint8_t *)gxp_alloc((size_t)GXP_TEX_W * GXP_TEX_H * 4u);
    if (!rgba)
        return NULL;
    gxp_fill_texture_rgba(rgba);

    IDirectDrawSurface7 *tex = NULL;
    for (unsigned i = 0; i < list.count && !tex; ++i) {
        const DDPIXELFORMAT *pf = &list.fmts[i];
        if (is_hal) {
            tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                         DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, 0,
                                         "managed", res);
            if (!tex)
                tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                             DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0, 1,
                                             "vidmem", res);
            if (!tex)
                tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                             DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0, 0,
                                             "sysmem", res);
        } else {
            tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                         DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0, 0,
                                         "sysmem", res);
            if (!tex)
                tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                             DDSCAPS_TEXTURE, 0, 0,
                                             "default", res);
            if (!tex)
                tex = d3d7_try_build_texture(dd7, dev, pf, rgba,
                                             DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, 0,
                                             "managed", res);
        }
    }

    gxp_free(rgba);
    return tex;
}

typedef struct {
    const GxpRunConfig *cfg;
    GxpBackendResult *res;
    HMODULE hm;
    int is_hal;
} D3d7Args;

static void d3d7_body(void *arg) {
    D3d7Args *a = (D3d7Args *)arg;
    const GxpRunConfig *cfg = a->cfg;
    GxpBackendResult *res = a->res;
    int is_hal = a->is_hal;

    HWND hwnd = gxp_create_window(is_hal ? "GXPDRAW D3D7 HAL" : "GXPDRAW D3D7 RGB", 0);
    IDirectDraw7 *dd7 = NULL;
    IDirect3D7 *d3d7 = NULL;
    IDirectDrawSurface7 *rt = NULL, *zbuf = NULL, *tex = NULL;
    IDirect3DDevice7 *dev = NULL;
    uint32_t *canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));

    if (!hwnd || !canvas) {
        gxp_set_error(res, "init_alloc_failed", 0, GetLastError());
        goto cleanup;
    }

    HRESULT hr = create_dd7(a->hm, &dd7, NULL);
    if (FAILED(hr) || !dd7) {
        gxp_set_unavailable(res, "no_ddraw7", (DWORD)hr, 0);
        goto cleanup;
    }
    gxp_strlcpy(res->version, "D3D7", sizeof(res->version));
    record_dd7_ident(dd7, res);

    if (is_hal && res->mod.origin == GXP_ORIGIN_APP_LOCAL &&
        gxp_stristr(res->device_name, "unavailable")) {
        gxp_set_unavailable(res, "hw_unavailable", 0, 0);
        goto cleanup;
    }

    hr = IDirectDraw7_SetCooperativeLevel(dd7, hwnd, DDSCL_NORMAL);
    if (FAILED(hr)) {
        gxp_set_error(res, "set_coop_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    hr = IDirectDraw7_QueryInterface(dd7, &GXP_IID_IDirect3D7, (void **)&d3d7);
    if (FAILED(hr) || !d3d7) {
        gxp_set_unavailable(res, "no_d3d7_interface", (DWORD)hr, 0);
        goto cleanup;
    }

    D3d7EnumDevCtx edev;
    memset(&edev, 0, sizeof(edev));
    edev.want_hal = is_hal;
    IDirect3D7_EnumDevices(d3d7, enum_d3d7_dev_cb, &edev);
    if (edev.name[0])
        gxp_strlcpy(res->renderer, edev.name, sizeof(res->renderer));
    if (edev.desc[0] && !res->device_name[0])
        gxp_strlcpy(res->device_name, edev.desc, sizeof(res->device_name));

    const GUID *dev_guid;
    if (is_hal) {
        if (edev.found_tnl) {
            dev_guid = &GXP_IID_IDirect3DTnLHalDevice;
            gxp_strlcpy(res->d3d_devtype, "TnLHAL", sizeof(res->d3d_devtype));
        } else {
            dev_guid = &GXP_IID_IDirect3DHALDevice;
            gxp_strlcpy(res->d3d_devtype, "HAL", sizeof(res->d3d_devtype));
        }
    } else {
        dev_guid = &GXP_IID_IDirect3DRGBDevice;
        gxp_strlcpy(res->d3d_devtype, "RGB", sizeof(res->d3d_devtype));
    }

    DDSURFACEDESC2 rtd;
    memset(&rtd, 0, sizeof(rtd));
    rtd.dwSize = sizeof(rtd);
    rtd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    rtd.dwWidth = GXP_SCENE_W;
    rtd.dwHeight = GXP_SCENE_H;

    int rt_in_vidmem = 0;
    if (is_hal) {
        rtd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        hr = IDirectDraw7_CreateSurface(dd7, &rtd, &rt, NULL);
        if (FAILED(hr)) {
            rtd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE;
            hr = IDirectDraw7_CreateSurface(dd7, &rtd, &rt, NULL);
        }
        if (FAILED(hr) || !rt) {
            gxp_set_unavailable(res, "no_hal_render_target", (DWORD)hr, 0);
            goto cleanup;
        }
    } else {
        rtd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
        hr = IDirectDraw7_CreateSurface(dd7, &rtd, &rt, NULL);
        if (FAILED(hr) || !rt) {
            gxp_set_unavailable(res, "no_rgb_render_target", (DWORD)hr, 0);
            goto cleanup;
        }
    }

    DDSCAPS2 rt_caps;
    memset(&rt_caps, 0, sizeof(rt_caps));
    IDirectDrawSurface7_GetCaps(rt, &rt_caps);
    rt_in_vidmem = (rt_caps.dwCaps & DDSCAPS_VIDEOMEMORY) != 0;
    gxp_strlcpy(res->surface_mem, rt_in_vidmem ? "vidmem" : "sysmem", sizeof(res->surface_mem));

    DDPIXELFORMAT rt_pf;
    memset(&rt_pf, 0, sizeof(rt_pf));
    rt_pf.dwSize = sizeof(rt_pf);
    hr = IDirectDrawSurface7_GetPixelFormat(rt, &rt_pf);
    if (FAILED(hr)) {
        gxp_set_error(res, "get_rt_pixel_format_failed", (DWORD)hr, 0);
        goto cleanup;
    }
    describe_ddpf(&rt_pf, res);
    if (!(rt_pf.dwFlags & DDPF_RGB) || rt_pf.dwRGBBitCount < 15 ||
        res->r_bits < 5 || res->g_bits < 5 || res->b_bits < 5) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto cleanup;
    }

    /* Enumerate and attach Z-buffer (tolerating implicit-Z converters if absent) */
    D3d7FmtPick zpick;
    memset(&zpick, 0, sizeof(zpick));
    IDirect3D7_EnumZBufferFormats(d3d7, dev_guid, enum_zbuf_cb, &zpick);
    if (zpick.found) {
        DDSURFACEDESC2 zd;
        memset(&zd, 0, sizeof(zd));
        zd.dwSize = sizeof(zd);
        zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        zd.dwWidth = GXP_SCENE_W;
        zd.dwHeight = GXP_SCENE_H;
        zd.ddpfPixelFormat = zpick.pf;
        zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER |
                            ((is_hal && rt_in_vidmem) ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        if (SUCCEEDED(IDirectDraw7_CreateSurface(dd7, &zd, &zbuf, NULL)) && zbuf) {
            if (SUCCEEDED(IDirectDrawSurface7_AddAttachedSurface(rt, zbuf))) {
                res->depth_bits = zpick.pf.dwZBufferBitDepth;
            } else {
                IDirectDrawSurface7_Release(zbuf);
                zbuf = NULL;
            }
        }
    }

    hr = IDirect3D7_CreateDevice(d3d7, dev_guid, rt, &dev);
    if (FAILED(hr) && is_hal && dev_guid == &GXP_IID_IDirect3DTnLHalDevice) {
        dev_guid = &GXP_IID_IDirect3DHALDevice;
        gxp_strlcpy(res->d3d_devtype, "HAL", sizeof(res->d3d_devtype));
        hr = IDirect3D7_CreateDevice(d3d7, dev_guid, rt, &dev);
    }
    if (FAILED(hr) || !dev) {
        gxp_set_unavailable(res, is_hal ? "no_hal_device" : "no_rgb_device", (DWORD)hr, 0);
        goto cleanup;
    }
    res->hal_available = is_hal;

    D3DDEVICEDESC7 dev_caps;
    memset(&dev_caps, 0, sizeof(dev_caps));
    if (SUCCEEDED(IDirect3DDevice7_GetCaps(dev, &dev_caps))) {
        res->d3d_dev_caps = dev_caps.dwDevCaps;
        res->d3d_texop_caps = dev_caps.dwTextureOpCaps;
    }

    D3DVIEWPORT7 vp = { 0, 0, GXP_SCENE_W, GXP_SCENE_H, 0.0f, 1.0f };
    IDirect3DDevice7_SetViewport(dev, &vp);

    DWORD bg_col = GXP_D3DCOLOR(GXP_BG_R, GXP_BG_G, GXP_BG_B, 255);
    hr = IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                bg_col, 1.0f, 0);
    if (FAILED(hr) && !zbuf)
        hr = IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET, bg_col, 1.0f, 0);
    if (FAILED(hr)) {
        gxp_set_error(res, "clear_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    tex = d3d7_create_texture(dd7, dev, is_hal, res);
    if (!tex) {
        gxp_set_error(res, "create_texture_failed", res->tex_set_hr, 0);
        goto cleanup;
    }

    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SPECULARENABLE, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_FOGENABLE, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_DITHERENABLE, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZFUNC, D3DCMP_LESS);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);

    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_MINFILTER, D3DTFN_POINT);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTexture(dev, 0, NULL);
    IDirect3DDevice7_SetTexture(dev, 1, NULL);

    hr = IDirect3DDevice7_BeginScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "begin_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    /* Pass 1: Solid triangle */
    DWORD tri_col = GXP_D3DCOLOR(GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    D3d7Vertex tri[3] = {
        {  7.5f,  7.5f, 0.50f, 1.0f, tri_col, 0u, 0.0f, 0.0f },
        { 55.5f,  7.5f, 0.50f, 1.0f, tri_col, 0u, 0.0f, 0.0f },
        {  7.5f, 55.5f, 0.50f, 1.0f, tri_col, 0u, 0.0f, 0.0f }
    };
    hr = IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3D7_FVF, tri, 3, 0);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_tri_failed", (DWORD)hr, 0); goto cleanup; }

    /* Pass 2: Smooth Gouraud RGB triangle */
    D3d7Vertex grad[3] = {
        {  93.5f,  7.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_A_R, GXP_GRAD_A_G, GXP_GRAD_A_B, 255), 0u, 0.0f, 0.0f },
        { 121.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_B_R, GXP_GRAD_B_G, GXP_GRAD_B_B, 255), 0u, 0.0f, 0.0f },
        {  65.5f, 55.5f, 0.50f, 1.0f, GXP_D3DCOLOR(GXP_GRAD_C_R, GXP_GRAD_C_G, GXP_GRAD_C_B, 255), 0u, 0.0f, 0.0f }
    };
    hr = IDirect3DDevice7_DrawPrimitive(dev, D3DPT_TRIANGLELIST, D3D7_FVF, grad, 3, 0);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_grad_failed", (DWORD)hr, 0); goto cleanup; }

    /* Pass 3: Z-buffer + Alpha test + Alpha blend */
    hr = d3d7_draw_quad(dev, 8.0f, 68.0f, 60.0f, 120.0f, 0.50f,
                        GXP_D3DCOLOR(GXP_ZBASE_R, GXP_ZBASE_G, GXP_ZBASE_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d7_draw_quad(dev, 8.0f, 68.0f, 34.0f, 94.0f, 0.80f,
                            GXP_D3DCOLOR(GXP_ZFAR_R, GXP_ZFAR_G, GXP_ZFAR_B, 255), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d7_draw_quad(dev, 34.0f, 68.0f, 60.0f, 94.0f, 0.25f,
                            GXP_D3DCOLOR(GXP_ZNEAR_R, GXP_ZNEAR_G, GXP_ZNEAR_B, 255), 0, 0, 1, 1);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_depth_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHAREF, 128);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
    hr = d3d7_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.10f,
                        GXP_D3DCOLOR(GXP_AREJ_R, GXP_AREJ_G, GXP_AREJ_B, GXP_AREJ_A), 0, 0, 1, 1);
    if (SUCCEEDED(hr))
        hr = d3d7_draw_quad(dev, 8.0f, 94.0f, 34.0f, 120.0f, 0.30f,
                            GXP_D3DCOLOR(GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255), 0, 0, 1, 1);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_alphatest_failed", (DWORD)hr, 0); goto cleanup; }

    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    hr = d3d7_draw_quad(dev, 34.0f, 94.0f, 60.0f, 120.0f, 0.25f,
                        GXP_D3DCOLOR(GXP_BLEND_R, GXP_BLEND_G, GXP_BLEND_B, GXP_BLEND_A), 0, 0, 1, 1);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_blend_failed", (DWORD)hr, 0); goto cleanup; }

    /* Pass 4: Textured 4-quadrant quad.
     * Configure canonical D3D7 stage-0 TSS (matching power-on defaults) before
     * binding the texture, verify SetTexture succeeds, and validate via
     * ValidateDevice with safe fallbacks for strict D3D7 RGB/HAL rasterizers.
     */
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_TEXCOORDINDEX, 0);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_CURRENT);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    IDirect3DDevice7_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice7_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    hr = IDirect3DDevice7_SetTexture(dev, 0, tex);
    res->tex_set_hr = (DWORD)hr;
    if (FAILED(hr)) {
        IDirect3DDevice7_EndScene(dev);
        gxp_set_error(res, "set_texture_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DWORD val_passes = 0;
    HRESULT vhr = IDirect3DDevice7_ValidateDevice(dev, &val_passes);
    if (FAILED(vhr)) {
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        vhr = IDirect3DDevice7_ValidateDevice(dev, &val_passes);
    }
    if (FAILED(vhr)) {
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        vhr = IDirect3DDevice7_ValidateDevice(dev, &val_passes);
    }
    res->has_validate_diag = 1;
    res->validate_hr = (DWORD)vhr;
    res->validate_passes = (unsigned)val_passes;

    hr = d3d7_draw_quad(dev, 68.0f, 68.0f, 120.0f, 120.0f, 0.40f,
                        GXP_D3DCOLOR(255, 255, 255, 255), 0.0f, 0.0f, 1.0f, 1.0f);
    IDirect3DDevice7_SetTexture(dev, 0, NULL);
    if (FAILED(hr)) { IDirect3DDevice7_EndScene(dev); gxp_set_error(res, "draw_tex_failed", (DWORD)hr, 0); goto cleanup; }

    hr = IDirect3DDevice7_EndScene(dev);
    if (FAILED(hr)) {
        gxp_set_error(res, "end_scene_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    DDSURFACEDESC2 lock;
    memset(&lock, 0, sizeof(lock));
    lock.dwSize = sizeof(lock);
    hr = IDirectDrawSurface7_Lock(rt, NULL, &lock, DDLOCK_READONLY | DDLOCK_WAIT, NULL);
    if (FAILED(hr))
        hr = IDirectDrawSurface7_Lock(rt, NULL, &lock, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) {
        gxp_set_error(res, "lock_readback_failed", (DWORD)hr, 0);
        goto cleanup;
    }

    gxp_strlcpy(res->readback_path, "IDirectDrawSurface7_Lock", sizeof(res->readback_path));
    int dec_ok = gxp_decode_surface_masks(lock.lpSurface,
                                          dd_lock_pitch(lock.lPitch, GXP_SCENE_W, rt_pf.dwRGBBitCount),
                                          GXP_SCENE_W, GXP_SCENE_H, rt_pf.dwRGBBitCount,
                                          rt_pf.dwRBitMask, rt_pf.dwGBitMask, rt_pf.dwBBitMask,
                                          canvas);
    IDirectDrawSurface7_Unlock(rt, NULL);
    if (!dec_ok) {
        gxp_set_error(res, "decode_surface_failed", 0, 0);
        goto cleanup;
    }

    int is_software = (!is_hal) ||
                      !rt_in_vidmem ||
                      ((res->d3d_dev_caps & D3DDEVCAPS_HWRASTERIZATION) == 0u) ||
                      dd_looks_non_hw_name(res->driver, res->device_name) ||
                      dd_looks_non_hw_name(res->renderer, res->device_name);
    gxp_evaluate_3d(cfg, res, canvas, is_software);

cleanup:
    if (tex)  IDirectDrawSurface7_Release(tex);
    if (dev)  IDirect3DDevice7_Release(dev);
    if (zbuf) IDirectDrawSurface7_Release(zbuf);
    if (rt)   IDirectDrawSurface7_Release(rt);
    if (d3d7) IDirect3D7_Release(d3d7);
    if (dd7)  IDirectDraw7_Release(dd7);
    gxp_free(canvas);
    if (hwnd) gxp_destroy_window(hwnd);
}

static void copy_mod_meta(GxpBackendResult *dst, const GxpModuleInfo *src) {
    dst->mod = *src;
    dst->mod.handle = NULL;
}

void gxp_run_ddraw_suite(const GxpRunConfig *cfg,
                         int run_ddraw, GxpBackendResult *res_ddraw,
                         int run_d3d7_hal, GxpBackendResult *res_d3d7_hal,
                         int run_d3d7_rgb, GxpBackendResult *res_d3d7_rgb) {
    if (run_ddraw)    gxp_result_init(res_ddraw,    "ddraw",    "ddraw.dll");
    if (run_d3d7_hal) gxp_result_init(res_d3d7_hal, "d3d7_hal", "ddraw.dll");
    if (run_d3d7_rgb) gxp_result_init(res_d3d7_rgb, "d3d7_rgb", "ddraw.dll");

    GxpModuleInfo mod;
    if (!gxp_load_module(cfg, "ddraw.dll", &mod)) {
        GxpBackendResult *targets[3] = {
            run_ddraw ? res_ddraw : NULL,
            run_d3d7_hal ? res_d3d7_hal : NULL,
            run_d3d7_rgb ? res_d3d7_rgb : NULL
        };
        for (int i = 0; i < 3; ++i) {
            if (!targets[i]) continue;
            copy_mod_meta(targets[i], &mod);
            if (mod.app_local_present)
                gxp_set_error(targets[i], "app_local_load_failed", 0, mod.load_err);
            else
                gxp_set_unavailable(targets[i], "dll_not_found", 0, mod.load_err);
        }
        return;
    }

    if (run_ddraw) {
        copy_mod_meta(res_ddraw, &mod);
        DdrawArgs args = { cfg, res_ddraw, mod.handle };
        DWORD ec = 0, ea = 0;
        if (gxp_seh_call(ddraw_body, &args, &ec, &ea)) {
            res_ddraw->exc_code = ec;
            res_ddraw->exc_addr = ea;
            gxp_set_error(res_ddraw, "seh_exception", 0, 0);
        }
    }

    if (run_d3d7_hal) {
        copy_mod_meta(res_d3d7_hal, &mod);
        D3d7Args args = { cfg, res_d3d7_hal, mod.handle, 1 };
        DWORD ec = 0, ea = 0;
        if (gxp_seh_call(d3d7_body, &args, &ec, &ea)) {
            res_d3d7_hal->exc_code = ec;
            res_d3d7_hal->exc_addr = ea;
            gxp_set_error(res_d3d7_hal, "seh_exception", 0, 0);
        }
    }

    if (run_d3d7_rgb) {
        copy_mod_meta(res_d3d7_rgb, &mod);
        D3d7Args args = { cfg, res_d3d7_rgb, mod.handle, 0 };
        DWORD ec = 0, ea = 0;
        if (gxp_seh_call(d3d7_body, &args, &ec, &ea)) {
            res_d3d7_rgb->exc_code = ec;
            res_d3d7_rgb->exc_addr = ea;
            gxp_set_error(res_d3d7_rgb, "seh_exception", 0, 0);
        }
    }

    gxp_unload_module(&mod);
}
