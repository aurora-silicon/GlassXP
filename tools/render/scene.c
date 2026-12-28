/* Canonical 128x128 conformance scene data, pixel-format conversion,
 * tolerance-aware readback evaluation, and optional PPM image dumps.
 */
#include "gxpdraw.h"

/* 13 independent 3D pixel probes covering clear, coverage, Gouraud shading,
 * Z-buffer reject/pass, alpha-test color+depth preservation, alpha blend,
 * and 4-quadrant 2D texture mapping.
 */
static const GxpProbeSpec PROBES_3D[] = {
    { "bg_corner",    4,   4, GXP_BG_RGB,      0 },
    { "bg_outside",  48,  48, GXP_BG_RGB,      0 },
    { "tri_solid",   18,  18, GXP_TRI_RGB,     0 },
    { "grad_top",    94,  24, 0xA63F3Bu,       1 },
    { "grad_bl",     80,  48, 0x3A3FA7u,       1 },
    { "depth_reject",20,  80, GXP_ZBASE_RGB,   0 },
    { "depth_pass",  46,  80, GXP_ZNEAR_RGB,   0 },
    { "alpha_cutout",20, 106, GXP_APASS_RGB,   0 },
    { "alpha_blend", 46, 106, GXP_BLENDED_RGB, 1 },
    { "tex_tl",      81,  81, GXP_TEX_TL_RGB,  0 },
    { "tex_tr",     107,  81, GXP_TEX_TR_RGB,  0 },
    { "tex_bl",      81, 107, GXP_TEX_BL_RGB,  0 },
    { "tex_br",     107, 107, GXP_TEX_BR_RGB,  0 }
};

/* 8 independent DirectDraw 2D probes covering full colorfill, subrect
 * colorfill, opaque Blt copy, source colorkey Blt, and stretched Blt.
 */
static const GxpProbeSpec PROBES_DDRAW[] = {
    { "dd_bg",          4,   4, GXP_BG_RGB,      0 },
    { "dd_fill_rect",  32,  32, GXP_TRI_RGB,     0 },
    { "dd_copy_top",   88,  12, GXP_DD_TOP_RGB,  0 },
    { "dd_copy_mid",   88,  24, GXP_DD_KEY_RGB,  0 },
    { "dd_copy_bot",   88,  36, GXP_DD_BOT_RGB,  0 },
    { "dd_ckey_pass",  32,  84, GXP_DD_TOP_RGB,  0 },
    { "dd_ckey_skip",  32,  96, GXP_APASS_RGB,   0 },
    { "dd_stretch_bot",96, 108, GXP_DD_BOT_RGB,  0 }
};

void gxp_result_init(GxpBackendResult *r, const char *id, const char *dll_name) {
    memset(r, 0, sizeof(*r));
    r->id = id;
    r->status = GXP_STATUS_UNAVAILABLE;
    r->rclass = GXP_CLASS_NONE;
    gxp_strlcpy(r->reason, "uninitialized", sizeof(r->reason));
    gxp_strlcpy(r->mod.name, dll_name, sizeof(r->mod.name));
    gxp_strlcpy(r->mod.sha256, "none", sizeof(r->mod.sha256));
    gxp_strlcpy(r->canvas_sha256, "none", sizeof(r->canvas_sha256));
}

void gxp_set_error(GxpBackendResult *r, const char *reason, DWORD hr, DWORD win32_err) {
    r->status = GXP_STATUS_ERROR;
    r->pixels_passed = 0;
    r->accelerated = 0;
    gxp_strlcpy(r->reason, reason, sizeof(r->reason));
    r->hresult = hr;
    r->win32_err = win32_err;
}

void gxp_set_unavailable(GxpBackendResult *r, const char *reason, DWORD hr, DWORD win32_err) {
    r->status = GXP_STATUS_UNAVAILABLE;
    r->available = 0;
    r->pixels_passed = 0;
    r->accelerated = 0;
    r->rclass = GXP_CLASS_NONE;
    gxp_strlcpy(r->reason, reason, sizeof(r->reason));
    r->hresult = hr;
    r->win32_err = win32_err;
}

void gxp_classify_pass(GxpBackendResult *r, int is_software_impl) {
    r->available = 1;
    r->pixels_passed = 1;
    gxp_strlcpy(r->reason, "ok", sizeof(r->reason));
    if (is_software_impl) {
        r->rclass = GXP_CLASS_SOFTWARE;
        r->accelerated = 0;
        r->status = (r->mod.origin == GXP_ORIGIN_APP_LOCAL)
                        ? GXP_STATUS_PASS_CONVERTER_SW
                        : GXP_STATUS_PASS_SOFTWARE;
    } else {
        r->accelerated = 1;
        r->status = GXP_STATUS_PASS_ACCEL;
        r->rclass = (r->mod.origin == GXP_ORIGIN_APP_LOCAL)
                        ? GXP_CLASS_CONVERTER
                        : GXP_CLASS_HARDWARE;
    }
}

/* Fill 16x16 RGBA texture with 4 crisp 8x8 colored quadrants. */
void gxp_fill_texture_rgba(uint8_t *rgba_16x16) {
    for (unsigned y = 0; y < GXP_TEX_H; ++y) {
        for (unsigned x = 0; x < GXP_TEX_W; ++x) {
            uint8_t r, g, b;
            if (y < GXP_TEX_H / 2) {
                if (x < GXP_TEX_W / 2) {
                    r = GXP_TEX_TL_R; g = GXP_TEX_TL_G; b = GXP_TEX_TL_B;
                } else {
                    r = GXP_TEX_TR_R; g = GXP_TEX_TR_G; b = GXP_TEX_TR_B;
                }
            } else {
                if (x < GXP_TEX_W / 2) {
                    r = GXP_TEX_BL_R; g = GXP_TEX_BL_G; b = GXP_TEX_BL_B;
                } else {
                    r = GXP_TEX_BR_R; g = GXP_TEX_BR_G; b = GXP_TEX_BR_B;
                }
            }
            unsigned off = (y * GXP_TEX_W + x) * 4u;
            rgba_16x16[off + 0] = r;
            rgba_16x16[off + 1] = g;
            rgba_16x16[off + 2] = b;
            rgba_16x16[off + 3] = 255u;
        }
    }
}

void gxp_mask_info(uint32_t mask, unsigned *shift, unsigned *bits) {
    unsigned s = 0, b = 0;
    if (mask != 0u) {
        while ((mask & 1u) == 0u) {
            mask >>= 1;
            ++s;
        }
        while ((mask & 1u) != 0u) {
            mask >>= 1;
            ++b;
        }
    }
    if (shift) *shift = s;
    if (bits)  *bits = b;
}

static uint32_t scale_to_bits(uint8_t v, unsigned bits) {
    if (bits == 0) return 0;
    if (bits >= 8) return (uint32_t)v << (bits - 8u);
    uint32_t maxv = (1u << bits) - 1u;
    return ((uint32_t)v * maxv + 127u) / 255u;
}

static uint8_t expand_from_bits(uint32_t v, unsigned bits) {
    if (bits == 0) return 0;
    if (bits >= 8) return (uint8_t)(v >> (bits - 8u));
    uint32_t maxv = (1u << bits) - 1u;
    return (uint8_t)((v * 255u + (maxv / 2u)) / maxv);
}

uint32_t gxp_pack_rgb_masks(uint32_t r_mask, uint32_t g_mask, uint32_t b_mask,
                            uint32_t a_mask, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    unsigned rs, rb, gs, gb, bs, bb, as, ab;
    gxp_mask_info(r_mask, &rs, &rb);
    gxp_mask_info(g_mask, &gs, &gb);
    gxp_mask_info(b_mask, &bs, &bb);
    gxp_mask_info(a_mask, &as, &ab);

    uint32_t px = 0;
    px |= (scale_to_bits(r, rb) << rs) & r_mask;
    px |= (scale_to_bits(g, gb) << gs) & g_mask;
    px |= (scale_to_bits(b, bb) << bs) & b_mask;
    if (a_mask)
        px |= (scale_to_bits(a, ab) << as) & a_mask;
    return px;
}

uint32_t gxp_unpack_rgb_masks(uint32_t px, uint32_t r_mask, uint32_t g_mask, uint32_t b_mask) {
    unsigned rs, rb, gs, gb, bs, bb;
    gxp_mask_info(r_mask, &rs, &rb);
    gxp_mask_info(g_mask, &gs, &gb);
    gxp_mask_info(b_mask, &bs, &bb);

    uint8_t r = expand_from_bits((px & r_mask) >> rs, rb);
    uint8_t g = expand_from_bits((px & g_mask) >> gs, gb);
    uint8_t b = expand_from_bits((px & b_mask) >> bs, bb);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

int gxp_decode_surface_masks(const void *src_bits, int pitch, unsigned width, unsigned height,
                             unsigned bpp, uint32_t r_mask, uint32_t g_mask, uint32_t b_mask,
                             uint32_t *dst_rgb) {
    if (!src_bits || !dst_rgb || width != GXP_SCENE_W || height != GXP_SCENE_H)
        return 0;
    if (bpp != 16 && bpp != 24 && bpp != 32)
        return 0;
    if (r_mask == 0 || g_mask == 0 || b_mask == 0)
        return 0;

    const uint8_t *base = (const uint8_t *)src_bits;
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *row = base + (int)y * pitch;
        uint32_t *out = dst_rgb + y * width;
        if (bpp == 32) {
            const uint32_t *p = (const uint32_t *)row;
            for (unsigned x = 0; x < width; ++x)
                out[x] = gxp_unpack_rgb_masks(p[x], r_mask, g_mask, b_mask);
        } else if (bpp == 24) {
            for (unsigned x = 0; x < width; ++x) {
                uint32_t px = (uint32_t)row[x * 3] |
                              ((uint32_t)row[x * 3 + 1] << 8) |
                              ((uint32_t)row[x * 3 + 2] << 16);
                out[x] = gxp_unpack_rgb_masks(px, r_mask, g_mask, b_mask);
            }
        } else {
            const uint16_t *p = (const uint16_t *)row;
            for (unsigned x = 0; x < width; ++x)
                out[x] = gxp_unpack_rgb_masks((uint32_t)p[x], r_mask, g_mask, b_mask);
        }
    }
    return 1;
}

static unsigned abs_diff_u8(unsigned a, unsigned b) {
    return (a >= b) ? (a - b) : (b - a);
}

static unsigned channel_tol(unsigned bits, int interpolated) {
    unsigned base = interpolated ? 8u : 4u;
    if (bits == 0 || bits >= 8u)
        return base;
    unsigned quant = 1u << (8u - bits);
    return base + quant;
}

static void hash_canvas_rgb(const uint32_t *canvas_rgb, char out_hex[65]) {
    GxpSha256 sha;
    uint8_t row_bytes[GXP_SCENE_W * 3];
    gxp_sha256_init(&sha);
    for (unsigned y = 0; y < GXP_SCENE_H; ++y) {
        const uint32_t *row = canvas_rgb + y * GXP_SCENE_W;
        for (unsigned x = 0; x < GXP_SCENE_W; ++x) {
            uint32_t c = row[x];
            row_bytes[x * 3 + 0] = (uint8_t)((c >> 16) & 0xFFu);
            row_bytes[x * 3 + 1] = (uint8_t)((c >> 8) & 0xFFu);
            row_bytes[x * 3 + 2] = (uint8_t)(c & 0xFFu);
        }
        gxp_sha256_update(&sha, row_bytes, sizeof(row_bytes));
    }
    uint8_t digest[32];
    gxp_sha256_final(&sha, digest);
    gxp_sha256_hex(digest, out_hex);
}

void gxp_dump_ppm(const GxpRunConfig *cfg, const char *backend_id, const uint32_t *canvas_rgb) {
    if (!cfg->dump_ppm || !cfg->dump_prefix[0] || !canvas_rgb)
        return;
    char path[MAX_PATH];
    size_t p = gxp_strlen(cfg->dump_prefix);
    gxp_strlcpy(path, cfg->dump_prefix, sizeof(path));
    if (p + 1 < sizeof(path)) {
        path[p++] = '_';
        path[p] = '\0';
    }
    if (p < sizeof(path))
        gxp_strlcpy(path + p, backend_id, sizeof(path) - p);
    p = gxp_strlen(path);
    if (p < sizeof(path))
        gxp_strlcpy(path + p, ".ppm", sizeof(path) - p);

    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;

    static const char hdr[] = "P6\n128 128\n255\n";
    DWORD written = 0;
    WriteFile(h, hdr, (DWORD)(sizeof(hdr) - 1), &written, NULL);

    uint8_t row_bytes[GXP_SCENE_W * 3];
    for (unsigned y = 0; y < GXP_SCENE_H; ++y) {
        const uint32_t *row = canvas_rgb + y * GXP_SCENE_W;
        for (unsigned x = 0; x < GXP_SCENE_W; ++x) {
            uint32_t c = row[x];
            row_bytes[x * 3 + 0] = (uint8_t)((c >> 16) & 0xFFu);
            row_bytes[x * 3 + 1] = (uint8_t)((c >> 8) & 0xFFu);
            row_bytes[x * 3 + 2] = (uint8_t)(c & 0xFFu);
        }
        WriteFile(h, row_bytes, sizeof(row_bytes), &written, NULL);
    }
    CloseHandle(h);
}

static void evaluate_probes(const GxpRunConfig *cfg, GxpBackendResult *r,
                            const uint32_t *canvas_rgb,
                            const GxpProbeSpec *specs, unsigned count,
                            int is_software_impl) {
    r->available = 1;
    r->has_canvas = 1;
    hash_canvas_rgb(canvas_rgb, r->canvas_sha256);
    gxp_dump_ppm(cfg, r->id, canvas_rgb);

    unsigned rbits = r->r_bits ? r->r_bits : 8u;
    unsigned gbits = r->g_bits ? r->g_bits : 8u;
    unsigned bbits = r->b_bits ? r->b_bits : 8u;

    r->checks_total = count;
    r->checks_passed = 0;
    r->max_channel_delta = 0;

    for (unsigned i = 0; i < count && i < GXP_MAX_PROBES; ++i) {
        const GxpProbeSpec *sp = &specs[i];
        uint32_t actual = canvas_rgb[sp->y * GXP_SCENE_W + sp->x] & 0xFFFFFFu;
        uint32_t exp = sp->expected_rgb & 0xFFFFFFu;

        unsigned dr = abs_diff_u8((actual >> 16) & 0xFFu, (exp >> 16) & 0xFFu);
        unsigned dg = abs_diff_u8((actual >> 8) & 0xFFu,  (exp >> 8) & 0xFFu);
        unsigned db = abs_diff_u8(actual & 0xFFu,         exp & 0xFFu);

        unsigned tr = channel_tol(rbits, sp->is_interpolated);
        unsigned tg = channel_tol(gbits, sp->is_interpolated);
        unsigned tb = channel_tol(bbits, sp->is_interpolated);

        unsigned md = dr;
        if (dg > md) md = dg;
        if (db > md) md = db;
        if (md > r->max_channel_delta)
            r->max_channel_delta = md;

        unsigned max_tol = tr;
        if (tg > max_tol) max_tol = tg;
        if (tb > max_tol) max_tol = tb;

        int ok = (dr <= tr) && (dg <= tg) && (db <= tb);
        r->probes[i].name = sp->name;
        r->probes[i].expected_rgb = exp;
        r->probes[i].actual_rgb = actual;
        r->probes[i].max_delta = md;
        r->probes[i].tol = max_tol;
        r->probes[i].passed = ok;
        if (ok)
            ++r->checks_passed;
    }

    if (r->checks_passed == r->checks_total) {
        gxp_classify_pass(r, is_software_impl);
    } else {
        r->status = GXP_STATUS_FAIL_PIXELS;
        r->pixels_passed = 0;
        r->accelerated = 0;
        r->rclass = is_software_impl
                        ? GXP_CLASS_SOFTWARE
                        : ((r->mod.origin == GXP_ORIGIN_APP_LOCAL)
                               ? GXP_CLASS_CONVERTER
                               : GXP_CLASS_HARDWARE);
        gxp_strlcpy(r->reason, "pixel_mismatch", sizeof(r->reason));
    }
}

void gxp_evaluate_3d(const GxpRunConfig *cfg, GxpBackendResult *r,
                     const uint32_t *canvas_rgb, int is_software_impl) {
    evaluate_probes(cfg, r, canvas_rgb, PROBES_3D,
                    (unsigned)(sizeof(PROBES_3D) / sizeof(PROBES_3D[0])),
                    is_software_impl);
}

void gxp_evaluate_ddraw(const GxpRunConfig *cfg, GxpBackendResult *r,
                        const uint32_t *canvas_rgb, int is_software_impl) {
    evaluate_probes(cfg, r, canvas_rgb, PROBES_DDRAW,
                    (unsigned)(sizeof(PROBES_DDRAW) / sizeof(PROBES_DDRAW[0])),
                    is_software_impl);
}

const char *gxp_status_str(GxpStatus s) {
    switch (s) {
    case GXP_STATUS_UNAVAILABLE:       return "unavailable";
    case GXP_STATUS_PASS_SOFTWARE:     return "pass_software";
    case GXP_STATUS_PASS_CONVERTER_SW: return "pass_converter_sw";
    case GXP_STATUS_PASS_ACCEL:        return "pass_accel";
    case GXP_STATUS_FAIL_PIXELS:       return "fail_pixels";
    case GXP_STATUS_ERROR:             return "error";
    default:                           return "error";
    }
}

const char *gxp_origin_str(GxpModuleOrigin o) {
    switch (o) {
    case GXP_ORIGIN_MISSING:   return "missing";
    case GXP_ORIGIN_APP_LOCAL: return "app_local";
    case GXP_ORIGIN_SYSTEM:    return "system";
    case GXP_ORIGIN_OTHER:     return "other";
    default:                   return "other";
    }
}

const char *gxp_class_str(GxpRendererClass c) {
    switch (c) {
    case GXP_CLASS_NONE:      return "none";
    case GXP_CLASS_SOFTWARE:  return "software";
    case GXP_CLASS_CONVERTER: return "converter";
    case GXP_CLASS_HARDWARE:  return "hardware";
    default:                  return "none";
    }
}
