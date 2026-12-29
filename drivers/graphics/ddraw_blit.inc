/* SPDX-License-Identifier: MIT
 * NT5 additions to the pinned DirectDraw converter. Keep ordinary SRCCOPY on
 * the existing fast path. Convert the key to a texture alpha mask. Let the
 * GPU sample and test it when the target can own a render context.
 */
#include "protocol.h"
#ifndef DDCKEY_SRCBLT
/* The pinned host ABI shim omits these DirectDraw SDK constants. */
#define DDCAPS_NOHARDWARE 0x02000000u
#define DDCKEY_SRCBLT 0x8u
#define DDCKEY_COLORSPACE 0x1u
#define DDCKEYCAPS_SRCBLT 0x200u
#define DDCKEYCAPS_SRCBLTCLRSPACE 0x400u
#endif

/* Source and destination are XRGB. For offscreen video memory use a
 * temporary render target covering just the dirty rectangle. Complete
 * readback before publishing any changes to the backing store. */
static HRESULT nt_gpu_sprite(G9DDSurface7 *dst, DWORD dx, DWORD dy, DWORD w, DWORD h,
                             const DWORD *pixels, DWORD pitch, DWORD sw, DWORD sh,
                             DWORD keyed, DWORD lo, DWORD hi)
{
    const int primary = dst->is_primary != 0u;
    const float x = primary ? (float)dx : 0.0f, y = primary ? (float)dy : 0.0f;
    const float r = x + (float)w, b = y + (float)h;
    const unsigned flags = G9_TEX | G9_REPLACE | (keyed ? G9_ALPHA(4u, 128u) : 0u);
    const G9VertexEx v[] = {
        {x, y, 0, 0xffffffffu, 0, 0}, {r, y, 0, 0xffffffffu, 1, 0},
        {r, b, 0, 0xffffffffu, 1, 1}, {x, y, 0, 0xffffffffu, 0, 0},
        {r, b, 0, 0xffffffffu, 1, 1}, {x, b, 0, 0xffffffffu, 0, 1}
    };
    unsigned *tex = GlobalAlloc(GMEM_FIXED, sw * sh * (DWORD)sizeof(*tex));
    DWORD *result = NULL;
    HRESULT hr = DDERR_GENERIC;
    if (!tex) return DDERR_OUTOFMEMORY;
    for (DWORD j = 0; j < sh; ++j)
        for (DWORD i = 0; i < sw; ++i) {
            DWORD c = pixels[j * pitch + i] & 0x00ffffffu;
            tex[j * sw + i] = keyed && c >= lo && c <= hi ? 0u : (unsigned)opaque_xrgb(c);
        }
    if (!primary) {
        result = GlobalAlloc(GMEM_FIXED, w * h * (DWORD)sizeof(*result));
        if (!result) { hr = DDERR_OUTOFMEMORY; goto done; }
        if (!g9_begin(w, h)) { hr = DDERR_SURFACEBUSY; goto done; }
        if (keyed && !gpu_blit_tiled(0, 0, w, h, dst->pixels + dy * dst->w + dx, dst->w))
            goto close;
    }
    if (!g9_texture(sw, sh, tex) || !g9_triangle_ex(v, flags) ||
        !g9_triangle_ex(v + 3, flags)) goto close;
    if (primary) {
        dst->has_gpu_content = dst->staging_dirty = 1u;
        if (!present_primary(dst)) goto close;
    } else {
        if (!gpu_read_rect(dst, 0, 0, w, h, result, w, 0, 0)) goto close;
        copy_ram_rect(dst->pixels, dst->w, dx, dy, result, w, 0, 0, w, h, 1);
    }
    hr = DD_OK;
close:
    if (!primary) g9_end();
done:
    if (result) GlobalFree(result);
    GlobalFree(tex);
    return hr;
}

static HRESULT nt_read_plane(G9DDSurface7 *s, DWORD x, DWORD y, DWORD w, DWORD h,
                             const DWORD **plane)
{
    if (s->is_primary) {
        if (primary_blocked_by_scene(s) || !s->staging)
            return DDERR_SURFACEBUSY;
        if (primary_owns_direct_gpu(s)) {
            if (!gpu_read_rect(s, x, y, w, h, s->staging, s->w, x, y))
                return DDERR_GENERIC;
        } else if (!primary_uses_staging(s)) {
            return DDERR_SURFACEBUSY;
        }
        *plane = s->staging;
    } else {
        if (surf_is_active_offscreen_d3d(s)) {
            if (s->dd->active_d3d->in_scene)
                return DDERR_SURFACEBUSY;
            if (!sync_offscreen_d3d_readback(s))
                return DDERR_GENERIC;
        }
        if (!s->pixels) return DDERR_SURFACEBUSY;
        *plane = s->pixels;
    }
    return DD_OK;
}

static HRESULT nt_sprite_blt(G9DDSurface7 *dst, RECT d, G9DDSurface7 *src, RECT s,
                             int clip_window, DWORD flags, const DDBLTFX *fx)
{
    const DWORD sw = (DWORD)(s.right - s.left), sh = (DWORD)(s.bottom - s.top);
    const DWORD dw = (DWORD)d.right - (DWORD)d.left, dh = (DWORD)d.bottom - (DWORD)d.top;
    const DWORD *pixels, *background = NULL;
    const DWORD key_flags = flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE);
    DWORD dx, dy, w, h, xskip, yskip, lo = 0, hi = 0;
    const int packed = g9_is565(&src->pf);
    HRESULT hr;
    G9DDSurface7 image;
    if ((dst->caps.dwCaps | src->caps.dwCaps) & DDSCAPS_ZBUFFER) return DDERR_NOZBUFFERHW;
    if (!surf_same_rgb_order(dst, src)) return DDERR_NOCOLORCONVHW;
    if (key_flags) {
        const DDCOLORKEY *key;
        DWORD mask = src->pf.dwRBitMask | src->pf.dwGBitMask | src->pf.dwBBitMask;
        if (key_flags == DDBLT_KEYSRC) {
            if (!src->nt_has_key) return DDERR_NOCOLORKEY;
            key = &src->nt_key;
        } else {
            if (key_flags != DDBLT_KEYSRCOVERRIDE || !fx || fx->dwSize != sizeof(*fx))
                return DDERR_INVALIDPARAMS;
            key = &fx->ddckSrcColorkey;
        }
        lo = key->dwColorSpaceLowValue & mask;
        hi = key->dwColorSpaceHighValue & mask;
        if (hi < lo) return DDERR_INVALIDPARAMS;
    }
    /* Bounds on surface extents are 2048x2048. Limit the unclipped span
     * separately so the source index products fit in a DWORD. */
    if (!dw || !dh || dw > 65535u || dh > 65535u) return DDERR_INVALIDRECT;
    if (clip_window) {
        POINT org = {0, 0};
        long long x, y;
        if (!ClientToScreen(dst->clipper->hwnd, &org)) return DDERR_GENERIC;
        x = (long long)d.left - org.x;
        y = (long long)d.top - org.y;
        if (x >= dst->w || y >= dst->h || x + dw <= 0 || y + dh <= 0) return DD_OK;
        dx = x < 0 ? 0u : (DWORD)x;
        dy = y < 0 ? 0u : (DWORD)y;
        xskip = x < 0 ? (DWORD)-x : 0u;
        yskip = y < 0 ? (DWORD)-y : 0u;
    } else {
        if (!valid_rect_in_bounds(&d, dst->w, dst->h)) return DDERR_INVALIDRECT;
        dx = (DWORD)d.left;
        dy = (DWORD)d.top;
        xskip = yskip = 0u;
    }
    w = dw - xskip;
    h = dh - yskip;
    if (w > dst->w - dx) w = dst->w - dx;
    if (h > dst->h - dy) h = dst->h - dy;

    hr = nt_read_plane(src, (DWORD)s.left, (DWORD)s.top, sw, sh, &pixels);
    if (FAILED(hr)) return hr;
    /* Do not disturb another surface, D3D scene, or partially clipped UVs.
     * A failed hardware submission is never retried through the RAM path. */
    if (dw == w && dh == h && G9_FITS_IMAGE(sw, sh) && w <= G9_MAX_W && h <= G9_MAX_H &&
        !packed && !surf_has_alpha(dst) && !surf_has_alpha(src) &&
        ((dst->is_primary && dst->dd->gpu_owner == G9DD_GPU_PRIMARY &&
          primary_owns_direct_gpu(dst)) ||
         (!dst->is_primary && dst->pixels && !g_gpu_dd &&
          dst->dd->gpu_owner == G9DD_GPU_NONE &&
          (dst->caps.dwCaps & DDSCAPS_OFFSCREENPLAIN) &&
          (dst->caps.dwCaps & DDSCAPS_VIDEOMEMORY)))) {
        return nt_gpu_sprite(dst, dx, dy, w, h,
                             pixels + (DWORD)s.top * src->w + (DWORD)s.left,
                             src->w, sw, sh, key_flags, lo, hi);
    }
    if (key_flags) {
        hr = nt_read_plane(dst, dx, dy, w, h, &background);
        if (FAILED(hr)) return hr;
    }
    /* Materialize the clipped result before any write, including self blits.
     * A temporary RAM plane avoids changing the COM surface or its ownership. */
    zero_bytes(&image, sizeof(image));
    image.dd = dst->dd;
    image.pf = dst->pf;
    image.w = w;
    image.h = h;
    image.pixels = (DWORD *)GlobalAlloc(GMEM_FIXED, w * h * (DWORD)sizeof(DWORD));
    if (!image.pixels) return DDERR_OUTOFMEMORY;
    for (DWORD y = 0; y < h; ++y) {
        DWORD sy = (DWORD)s.top + ((y + yskip) * 2u + 1u) * sh / (2u * dh);
        const DWORD *row = pixels + sy * src->w + (DWORD)s.left;
        for (DWORD x = 0; x < w; ++x) {
            DWORD color = row[((x + xskip) * 2u + 1u) * sw / (2u * dw)];
            if (!surf_has_alpha(src)) color = opaque_xrgb(color);
            if (background) {
                DWORD value = packed ? ((color >> 8) & 0xf800u) | ((color >> 5) & 0x7e0u) |
                                      ((color >> 3) & 31u) : color & 0x00ffffffu;
                if (value >= lo && value <= hi)
                    color = background[(dy + y) * dst->w + dx + x];
            }
            image.pixels[y * w + x] = color;
        }
    }
    hr = execute_rect_copy(dst, dx, dy, &image, 0, 0, w, h);
    GlobalFree(image.pixels);
    return hr;
}
