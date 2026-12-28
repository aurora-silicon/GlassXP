/* Glass9x G9XGL OpenGL 1.1 Pixel Store, Pixel Transfer, Pixel Maps, Pixel Zoom,
 * Expanded Formats/Types, 1D/Proxy/Copy Textures, glGetTexImage & glCopyPixels.
 *
 * Included by g9xgl.c after lighting.h. Pure freestanding C99 / i486 / no CRT.
 */
#ifndef GLASS9X_GL_PIXEL_TRANSFER_H
#define GLASS9X_GL_PIXEL_TRANSFER_H

#define G9GL_MAX_PIXEL_MAP 256u

enum {
    G9PX_MAP_I_TO_I = 0,
    G9PX_MAP_S_TO_S = 1,
    G9PX_MAP_I_TO_R = 2,
    G9PX_MAP_I_TO_G = 3,
    G9PX_MAP_I_TO_B = 4,
    G9PX_MAP_I_TO_A = 5,
    G9PX_MAP_R_TO_R = 6,
    G9PX_MAP_G_TO_G = 7,
    G9PX_MAP_B_TO_B = 8,
    G9PX_MAP_A_TO_A = 9,
    G9PX_MAP_COUNT  = 10
};

typedef struct {
    int map_color;
    int map_stencil;
    GLint index_shift;
    GLint index_offset;
    float r_scale, g_scale, b_scale, a_scale, d_scale;
    float r_bias,  g_bias,  b_bias,  a_bias,  d_bias;
    float zoom_x, zoom_y;
} G9PixelTransferState;

typedef struct {
    unsigned size;
    float fval[G9GL_MAX_PIXEL_MAP];
    GLuint uval[G9GL_MAX_PIXEL_MAP];
} G9PixelMapTable;

typedef struct {
    G9PixelTransferState xfer;
    G9PixelMapTable maps[G9PX_MAP_COUNT];
} G9PixelState;

static G9PixelState g_px;

static void px_store_init(G9GlPixelStore *st) {
    st->swap_bytes = 0;
    st->lsb_first = 0;
    st->row_length = 0;
    st->skip_rows = 0;
    st->skip_pixels = 0;
    st->alignment = 4;
}

static int px_store_is_default(const G9GlPixelStore *st) {
    return !st->swap_bytes && !st->lsb_first &&
           st->row_length == 0 && st->skip_rows == 0 && st->skip_pixels == 0;
}

static void px_reset(void) {
    unsigned i;
    zero_bytes(&g_px, (unsigned)sizeof(g_px));
    g_px.xfer.r_scale = 1.0f;
    g_px.xfer.g_scale = 1.0f;
    g_px.xfer.b_scale = 1.0f;
    g_px.xfer.a_scale = 1.0f;
    g_px.xfer.d_scale = 1.0f;
    g_px.xfer.zoom_x = 1.0f;
    g_px.xfer.zoom_y = 1.0f;
    for (i = 0u; i < G9PX_MAP_COUNT; i++) {
        g_px.maps[i].size = 1u;
        g_px.maps[i].fval[0] = 0.0f;
        g_px.maps[i].uval[0] = 0u;
    }
}

static int px_transfer_is_identity(void) {
    const G9PixelTransferState *t = &g_px.xfer;
    return !t->map_color &&
           t->r_scale == 1.0f && t->g_scale == 1.0f &&
           t->b_scale == 1.0f && t->a_scale == 1.0f &&
           t->r_bias == 0.0f && t->g_bias == 0.0f &&
           t->b_bias == 0.0f && t->a_bias == 0.0f;
}

static int px_map_index(GLenum map, int *is_int_map, int *need_pow2) {
    *is_int_map = 0;
    *need_pow2 = 0;
    switch (map) {
    case GL_PIXEL_MAP_I_TO_I: *is_int_map = 1; *need_pow2 = 1; return G9PX_MAP_I_TO_I;
    case GL_PIXEL_MAP_S_TO_S: *is_int_map = 1; *need_pow2 = 1; return G9PX_MAP_S_TO_S;
    case GL_PIXEL_MAP_I_TO_R: *need_pow2 = 1; return G9PX_MAP_I_TO_R;
    case GL_PIXEL_MAP_I_TO_G: *need_pow2 = 1; return G9PX_MAP_I_TO_G;
    case GL_PIXEL_MAP_I_TO_B: *need_pow2 = 1; return G9PX_MAP_I_TO_B;
    case GL_PIXEL_MAP_I_TO_A: *need_pow2 = 1; return G9PX_MAP_I_TO_A;
    case GL_PIXEL_MAP_R_TO_R: return G9PX_MAP_R_TO_R;
    case GL_PIXEL_MAP_G_TO_G: return G9PX_MAP_G_TO_G;
    case GL_PIXEL_MAP_B_TO_B: return G9PX_MAP_B_TO_B;
    case GL_PIXEL_MAP_A_TO_A: return G9PX_MAP_A_TO_A;
    default: return -1;
    }
}

static float px_lookup_color_map(unsigned map_idx, float v) {
    const G9PixelMapTable *m = &g_px.maps[map_idx];
    float cv = clamp01f(v);
    unsigned idx;
    if (m->size <= 1u)
        return m->fval[0];
    idx = (unsigned)(int)(cv * (float)(m->size - 1u) + 0.5f);
    if (idx >= m->size)
        idx = m->size - 1u;
    return m->fval[idx];
}

static void px_apply_rgba_transfer(float *r, float *g, float *b, float *a) {
    const G9PixelTransferState *t = &g_px.xfer;
    *r = clamp01f((*r) * t->r_scale + t->r_bias);
    *g = clamp01f((*g) * t->g_scale + t->g_bias);
    *b = clamp01f((*b) * t->b_scale + t->b_bias);
    *a = clamp01f((*a) * t->a_scale + t->a_bias);
    if (t->map_color) {
        *r = px_lookup_color_map(G9PX_MAP_R_TO_R, *r);
        *g = px_lookup_color_map(G9PX_MAP_G_TO_G, *g);
        *b = px_lookup_color_map(G9PX_MAP_B_TO_B, *b);
        *a = px_lookup_color_map(G9PX_MAP_A_TO_A, *a);
    }
}

static void px_index_to_rgba(unsigned idx_val, float *r, float *g, float *b, float *a) {
    const G9PixelTransferState *t = &g_px.xfer;
    unsigned v = idx_val;
    if (t->index_shift > 0) {
        unsigned sh = (unsigned)t->index_shift;
        v = (sh < 32u) ? (v << sh) : 0u;
    } else if (t->index_shift < 0) {
        unsigned sh = (unsigned)(-t->index_shift);
        v = (sh < 32u) ? (v >> sh) : 0u;
    }
    v = (unsigned)((int)v + t->index_offset);
    *r = g_px.maps[G9PX_MAP_I_TO_R].fval[v & (g_px.maps[G9PX_MAP_I_TO_R].size - 1u)];
    *g = g_px.maps[G9PX_MAP_I_TO_G].fval[v & (g_px.maps[G9PX_MAP_I_TO_G].size - 1u)];
    *b = g_px.maps[G9PX_MAP_I_TO_B].fval[v & (g_px.maps[G9PX_MAP_I_TO_B].size - 1u)];
    *a = g_px.maps[G9PX_MAP_I_TO_A].fval[v & (g_px.maps[G9PX_MAP_I_TO_A].size - 1u)];
}

/* ---- Format & type classification ---- */

static int px_format_components(GLenum format, unsigned *out_comps) {
    switch (format) {
    case GL_COLOR_INDEX:
    case GL_RED:
    case GL_GREEN:
    case GL_BLUE:
    case GL_ALPHA:
    case GL_LUMINANCE:
        *out_comps = 1u;
        return 1;
    case GL_LUMINANCE_ALPHA:
        *out_comps = 2u;
        return 1;
    case GL_RGB:
    case GL_BGR_EXT:
        *out_comps = 3u;
        return 1;
    case GL_RGBA:
    case GL_BGRA_EXT:
        *out_comps = 4u;
        return 1;
    default:
        return 0;
    }
}

static int px_type_bytes(GLenum type, unsigned *out_bytes) {
    switch (type) {
    case GL_BITMAP:
        *out_bytes = 0u;
        return 1;
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
        *out_bytes = 1u;
        return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        *out_bytes = 2u;
        return 1;
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT:
        *out_bytes = 4u;
        return 1;
    default:
        return 0;
    }
}

static int px_validate_format_type(G9GlContext *ctx, GLenum format, GLenum type,
                                   int allow_color_index, unsigned *out_comps,
                                   unsigned *out_tbytes) {
    if (format == GL_DEPTH_COMPONENT || format == GL_STENCIL_INDEX) {
        if (!px_type_bytes(type, out_tbytes)) {
            set_error(ctx, GL_INVALID_ENUM);
            return 0;
        }
        if (type == GL_BITMAP && format != GL_STENCIL_INDEX) {
            set_error(ctx, GL_INVALID_ENUM);
            return 0;
        }
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }
    if (!px_format_components(format, out_comps)) {
        set_error(ctx, GL_INVALID_ENUM);
        return 0;
    }
    if (!px_type_bytes(type, out_tbytes)) {
        set_error(ctx, GL_INVALID_ENUM);
        return 0;
    }
    if (type == GL_BITMAP && format != GL_COLOR_INDEX) {
        set_error(ctx, GL_INVALID_ENUM);
        return 0;
    }
    if (format == GL_COLOR_INDEX && !allow_color_index) {
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }
    return 1;
}

/* ---- Scalar pixel read/write with optional byte swapping ---- */

static GLushort px_load_u16(const unsigned char *p, int swap) {
    if (swap)
        return (GLushort)(((unsigned)p[0] << 8) | (unsigned)p[1]);
    return (GLushort)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static GLuint px_load_u32(const unsigned char *p, int swap) {
    if (swap) {
        return ((GLuint)p[0] << 24) | ((GLuint)p[1] << 16) |
               ((GLuint)p[2] << 8)  | (GLuint)p[3];
    }
    return (GLuint)p[0] | ((GLuint)p[1] << 8) |
           ((GLuint)p[2] << 16) | ((GLuint)p[3] << 24);
}

static void px_store_u16(unsigned char *p, GLushort v, int swap) {
    if (swap) {
        p[0] = (unsigned char)((v >> 8) & 0xFFu);
        p[1] = (unsigned char)(v & 0xFFu);
    } else {
        p[0] = (unsigned char)(v & 0xFFu);
        p[1] = (unsigned char)((v >> 8) & 0xFFu);
    }
}

static void px_store_u32(unsigned char *p, GLuint v, int swap) {
    if (swap) {
        p[0] = (unsigned char)((v >> 24) & 0xFFu);
        p[1] = (unsigned char)((v >> 16) & 0xFFu);
        p[2] = (unsigned char)((v >> 8) & 0xFFu);
        p[3] = (unsigned char)(v & 0xFFu);
    } else {
        p[0] = (unsigned char)(v & 0xFFu);
        p[1] = (unsigned char)((v >> 8) & 0xFFu);
        p[2] = (unsigned char)((v >> 16) & 0xFFu);
        p[3] = (unsigned char)((v >> 24) & 0xFFu);
    }
}

static float px_read_norm_comp(const unsigned char *p, GLenum type, int swap) {
    switch (type) {
    case GL_UNSIGNED_BYTE:
        return (float)((double)p[0] / 255.0);
    case GL_BYTE: {
        union { unsigned char u; GLbyte s; } c;
        c.u = p[0];
        return (float)((double)(2 * (int)c.s + 1) / 255.0);
    }
    case GL_UNSIGNED_SHORT:
        return (float)((double)px_load_u16(p, swap) / 65535.0);
    case GL_SHORT: {
        union { GLushort u; GLshort s; } c;
        c.u = px_load_u16(p, swap);
        return (float)((double)(2 * (int)c.s + 1) / 65535.0);
    }
    case GL_UNSIGNED_INT:
        return (float)(g9gl_arr_u32_to_double(px_load_u32(p, swap)) / 4294967295.0);
    case GL_INT: {
        union { GLuint u; GLint s; } c;
        c.u = px_load_u32(p, swap);
        return (float)((2.0 * (double)c.s + 1.0) / 4294967295.0);
    }
    case GL_FLOAT: {
        union { GLuint u; float f; } c;
        c.u = px_load_u32(p, swap);
        return c.f;
    }
    default:
        return 0.0f;
    }
}

static unsigned px_read_index_comp(const unsigned char *p, GLenum type, int swap) {
    switch (type) {
    case GL_UNSIGNED_BYTE:  return (unsigned)p[0];
    case GL_BYTE: {
        union { unsigned char u; GLbyte s; } c;
        c.u = p[0];
        return (unsigned)(int)c.s;
    }
    case GL_UNSIGNED_SHORT: return (unsigned)px_load_u16(p, swap);
    case GL_SHORT: {
        union { GLushort u; GLshort s; } c;
        c.u = px_load_u16(p, swap);
        return (unsigned)(int)c.s;
    }
    case GL_UNSIGNED_INT:   return (unsigned)px_load_u32(p, swap);
    case GL_INT: {
        union { GLuint u; GLint s; } c;
        c.u = px_load_u32(p, swap);
        return (unsigned)c.s;
    }
    case GL_FLOAT: {
        union { GLuint u; float f; } c;
        c.u = px_load_u32(p, swap);
        if (!(c.f >= 0.0f && c.f <= 2147483520.0f))
            return 0u;
        return (unsigned)(int)(c.f + 0.5f);
    }
    default:
        return 0u;
    }
}

static void px_write_norm_comp(unsigned char *p, GLenum type, int swap, float f) {
    float cf = clamp01f(f);
    switch (type) {
    case GL_UNSIGNED_BYTE:
        p[0] = (unsigned char)float_to_u8(cf);
        break;
    case GL_BYTE: {
        int iv = (int)((double)cf * 127.0 + 0.5);
        if (iv > 127) iv = 127;
        p[0] = (unsigned char)(GLbyte)iv;
        break;
    }
    case GL_UNSIGNED_SHORT: {
        unsigned uv = (unsigned)(int)((double)cf * 65535.0 + 0.5);
        if (uv > 65535u) uv = 65535u;
        px_store_u16(p, (GLushort)uv, swap);
        break;
    }
    case GL_SHORT: {
        int iv = (int)((double)cf * 32767.0 + 0.5);
        if (iv > 32767) iv = 32767;
        px_store_u16(p, (GLushort)(GLshort)iv, swap);
        break;
    }
    case GL_UNSIGNED_INT: {
        double d = (double)cf * 4294967295.0 + 0.5;
        GLuint uv;
        if (d >= 4294967295.0) {
            uv = 0xFFFFFFFFu;
        } else if (d >= 2147483648.0) {
            uv = 0x80000000u + (GLuint)(GLint)(d - 2147483648.0);
        } else {
            uv = (GLuint)(GLint)d;
        }
        px_store_u32(p, uv, swap);
        break;
    }
    case GL_INT: {
        GLint iv = g9gl_arr_normf_to_glint(cf);
        px_store_u32(p, (GLuint)iv, swap);
        break;
    }
    case GL_FLOAT: {
        union { GLuint u; float fv; } c;
        c.fv = cf;
        px_store_u32(p, c.u, swap);
        break;
    }
    default:
        break;
    }
}

static unsigned px_row_stride_bytes(const G9GlPixelStore *st, unsigned width,
                                    unsigned comps, unsigned tbytes) {
    unsigned row_w = (st->row_length > 0) ? (unsigned)st->row_length : width;
    unsigned align = (unsigned)st->alignment;
    unsigned raw;
    if (tbytes == 0u) /* GL_BITMAP */
        raw = (row_w + 7u) >> 3;
    else
        raw = row_w * comps * tbytes;
    return (raw + (align - 1u)) & ~(align - 1u);
}

static void px_unpack_rect_argb(unsigned *dst, unsigned dst_pitch,
                                unsigned xoff, unsigned yoff,
                                unsigned w, unsigned h,
                                int internal_mode, GLenum format, GLenum type,
                                const G9GlPixelStore *st, const void *src_void) {
    const unsigned char *src = (const unsigned char *)src_void;
    unsigned comps = 0u, tbytes = 0u;
    unsigned stride, row, col;

    (void)px_format_components(format, &comps);
    (void)px_type_bytes(type, &tbytes);

    /* Fast path: default unpack store, identity transfer, GL_UNSIGNED_BYTE,
     * classic texture formats (zero float overhead for hot uploads). */
    if (type == GL_UNSIGNED_BYTE && px_store_is_default(st) &&
        px_transfer_is_identity() &&
        (format == GL_RGBA || format == GL_RGB || format == GL_BGRA_EXT ||
         format == GL_BGR_EXT || format == GL_LUMINANCE ||
         format == GL_LUMINANCE_ALPHA || format == GL_ALPHA)) {
        unsigned align = (unsigned)st->alignment;
        unsigned row_bytes = w * comps;
        stride = (row_bytes + (align - 1u)) & ~(align - 1u);
        if (format == GL_RGBA && (internal_mode == G9GL_TEX_FMT_RGBA ||
                                  internal_mode == G9GL_TEX_FMT_RGB)) {
            const unsigned mask = internal_mode == G9GL_TEX_FMT_RGB ? 0xff000000u : 0u;
            for (row = 0; row < h; ++row) {
                const unsigned char *in = src + row * stride;
                unsigned *out = dst + (yoff + row) * dst_pitch + xoff;
                for (col = 0; col < w; ++col) {
                    unsigned v;
                    __builtin_memcpy(&v, in + 4u * col, 4);
                    out[col] = __builtin_bswap32((v << 8) | (v >> 24)) | mask;
                }
            }
            return;
        }
        for (row = 0u; row < h; row++) {
            const unsigned char *srow = src + row * stride;
            unsigned *drow = dst + (yoff + row) * dst_pitch + xoff;
            for (col = 0u; col < w; col++) {
                const unsigned char *p = srow + col * comps;
                unsigned r = 255u, g = 255u, b = 255u, a = 255u;
                if (format == GL_RGBA) {
                    r = p[0]; g = p[1]; b = p[2]; a = p[3];
                } else if (format == GL_RGB) {
                    r = p[0]; g = p[1]; b = p[2]; a = 255u;
                } else if (format == GL_BGRA_EXT) {
                    b = p[0]; g = p[1]; r = p[2]; a = p[3];
                } else if (format == GL_BGR_EXT) {
                    b = p[0]; g = p[1]; r = p[2]; a = 255u;
                } else if (format == GL_LUMINANCE) {
                    r = g = b = p[0]; a = 255u;
                } else if (format == GL_LUMINANCE_ALPHA) {
                    r = g = b = p[0]; a = p[1];
                } else {
                    r = g = b = 0u; a = p[0];
                }
                if (internal_mode == G9GL_TEX_FMT_RGB) {
                    a = 255u;
                } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE) {
                    g = r; b = r; a = 255u;
                } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE_ALPHA) {
                    g = r; b = r;
                } else if (internal_mode == G9GL_TEX_FMT_ALPHA) {
                    r = 255u; g = 255u; b = 255u;
                } else if (internal_mode == G9GL_TEX_FMT_INTENSITY) {
                    g = r; b = r; a = r;
                }
                drow[col] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        return;
    }

    stride = px_row_stride_bytes(st, w, comps, tbytes);
    for (row = 0u; row < h; row++) {
        const unsigned char *srow = src + ((unsigned)st->skip_rows + row) * stride;
        unsigned *drow = dst + (yoff + row) * dst_pitch + xoff;
        for (col = 0u; col < w; col++) {
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
            unsigned sc = (unsigned)st->skip_pixels + col;

            if (format == GL_COLOR_INDEX) {
                unsigned idx_val;
                if (type == GL_BITMAP) {
                    unsigned byte_v = (unsigned)srow[sc >> 3];
                    unsigned bit = st->lsb_first ? (sc & 7u) : (7u - (sc & 7u));
                    idx_val = (byte_v >> bit) & 1u;
                } else {
                    idx_val = px_read_index_comp(srow + sc * tbytes, type, st->swap_bytes);
                }
                px_index_to_rgba(idx_val, &r, &g, &b, &a);
            } else {
                const unsigned char *p = srow + sc * comps * tbytes;
                if (format == GL_RGBA) {
                    r = px_read_norm_comp(p, type, st->swap_bytes);
                    g = px_read_norm_comp(p + tbytes, type, st->swap_bytes);
                    b = px_read_norm_comp(p + tbytes * 2u, type, st->swap_bytes);
                    a = px_read_norm_comp(p + tbytes * 3u, type, st->swap_bytes);
                } else if (format == GL_RGB) {
                    r = px_read_norm_comp(p, type, st->swap_bytes);
                    g = px_read_norm_comp(p + tbytes, type, st->swap_bytes);
                    b = px_read_norm_comp(p + tbytes * 2u, type, st->swap_bytes);
                } else if (format == GL_BGRA_EXT) {
                    b = px_read_norm_comp(p, type, st->swap_bytes);
                    g = px_read_norm_comp(p + tbytes, type, st->swap_bytes);
                    r = px_read_norm_comp(p + tbytes * 2u, type, st->swap_bytes);
                    a = px_read_norm_comp(p + tbytes * 3u, type, st->swap_bytes);
                } else if (format == GL_BGR_EXT) {
                    b = px_read_norm_comp(p, type, st->swap_bytes);
                    g = px_read_norm_comp(p + tbytes, type, st->swap_bytes);
                    r = px_read_norm_comp(p + tbytes * 2u, type, st->swap_bytes);
                } else if (format == GL_RED) {
                    r = px_read_norm_comp(p, type, st->swap_bytes);
                } else if (format == GL_GREEN) {
                    g = px_read_norm_comp(p, type, st->swap_bytes);
                } else if (format == GL_BLUE) {
                    b = px_read_norm_comp(p, type, st->swap_bytes);
                } else if (format == GL_ALPHA) {
                    a = px_read_norm_comp(p, type, st->swap_bytes);
                } else if (format == GL_LUMINANCE) {
                    r = g = b = px_read_norm_comp(p, type, st->swap_bytes);
                } else { /* GL_LUMINANCE_ALPHA */
                    r = g = b = px_read_norm_comp(p, type, st->swap_bytes);
                    a = px_read_norm_comp(p + tbytes, type, st->swap_bytes);
                }
                px_apply_rgba_transfer(&r, &g, &b, &a);
            }

            if (internal_mode == G9GL_TEX_FMT_RGB) {
                a = 1.0f;
            } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE) {
                g = r; b = r; a = 1.0f;
            } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE_ALPHA) {
                g = r; b = r;
            } else if (internal_mode == G9GL_TEX_FMT_ALPHA) {
                r = 1.0f; g = 1.0f; b = 1.0f;
            } else if (internal_mode == G9GL_TEX_FMT_INTENSITY) {
                g = r; b = r; a = r;
            }
            drow[col] = pack_argba(r, g, b, a);
        }
    }
}

static void px_pack_pixel(unsigned char *dst_row, unsigned col, unsigned argb,
                          GLenum format, GLenum type, const G9GlPixelStore *st,
                          int apply_transfer) {
    float r = (float)((argb >> 16) & 0xFFu) * (1.0f / 255.0f);
    float g = (float)((argb >> 8) & 0xFFu) * (1.0f / 255.0f);
    float b = (float)(argb & 0xFFu) * (1.0f / 255.0f);
    float a = (float)((argb >> 24) & 0xFFu) * (1.0f / 255.0f);
    unsigned comps = 0u, tbytes = 0u;
    unsigned char *p;

    if (apply_transfer && !px_transfer_is_identity())
        px_apply_rgba_transfer(&r, &g, &b, &a);

    (void)px_format_components(format, &comps);
    (void)px_type_bytes(type, &tbytes);
    p = dst_row + ((unsigned)st->skip_pixels + col) * comps * tbytes;

    switch (format) {
    case GL_RED:
        px_write_norm_comp(p, type, st->swap_bytes, r);
        break;
    case GL_GREEN:
        px_write_norm_comp(p, type, st->swap_bytes, g);
        break;
    case GL_BLUE:
        px_write_norm_comp(p, type, st->swap_bytes, b);
        break;
    case GL_ALPHA:
        px_write_norm_comp(p, type, st->swap_bytes, a);
        break;
    case GL_LUMINANCE:
        px_write_norm_comp(p, type, st->swap_bytes, clamp01f(r + g + b));
        break;
    case GL_LUMINANCE_ALPHA:
        px_write_norm_comp(p, type, st->swap_bytes, clamp01f(r + g + b));
        px_write_norm_comp(p + tbytes, type, st->swap_bytes, a);
        break;
    case GL_RGB:
        px_write_norm_comp(p, type, st->swap_bytes, r);
        px_write_norm_comp(p + tbytes, type, st->swap_bytes, g);
        px_write_norm_comp(p + tbytes * 2u, type, st->swap_bytes, b);
        break;
    case GL_BGR_EXT:
        px_write_norm_comp(p, type, st->swap_bytes, b);
        px_write_norm_comp(p + tbytes, type, st->swap_bytes, g);
        px_write_norm_comp(p + tbytes * 2u, type, st->swap_bytes, r);
        break;
    case GL_RGBA:
        px_write_norm_comp(p, type, st->swap_bytes, r);
        px_write_norm_comp(p + tbytes, type, st->swap_bytes, g);
        px_write_norm_comp(p + tbytes * 2u, type, st->swap_bytes, b);
        px_write_norm_comp(p + tbytes * 3u, type, st->swap_bytes, a);
        break;
    case GL_BGRA_EXT:
        px_write_norm_comp(p, type, st->swap_bytes, b);
        px_write_norm_comp(p + tbytes, type, st->swap_bytes, g);
        px_write_norm_comp(p + tbytes * 2u, type, st->swap_bytes, r);
        px_write_norm_comp(p + tbytes * 3u, type, st->swap_bytes, a);
        break;
    default:
        break;
    }
}

static unsigned px_apply_internal_mode_argb(unsigned argb, int internal_mode) {
    unsigned r = (argb >> 16) & 0xFFu;
    unsigned g = (argb >> 8) & 0xFFu;
    unsigned b = argb & 0xFFu;
    unsigned a = (argb >> 24) & 0xFFu;
    if (internal_mode == G9GL_TEX_FMT_RGB) {
        a = 255u;
    } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE) {
        g = r; b = r; a = 255u;
    } else if (internal_mode == G9GL_TEX_FMT_LUMINANCE_ALPHA) {
        g = r; b = r;
    } else if (internal_mode == G9GL_TEX_FMT_ALPHA) {
        r = 255u; g = 255u; b = 255u;
    } else if (internal_mode == G9GL_TEX_FMT_INTENSITY) {
        g = r; b = r; a = r;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* ---- Pixel Store / Transfer / Map / Zoom Public Entry Points ---- */

void APIENTRY glPixelStorei(GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_PACK_SWAP_BYTES:   ctx->pack.swap_bytes = (param != 0) ? 1 : 0; break;
    case GL_PACK_LSB_FIRST:    ctx->pack.lsb_first = (param != 0) ? 1 : 0; break;
    case GL_PACK_ROW_LENGTH:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->pack.row_length = param;
        break;
    case GL_PACK_SKIP_ROWS:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->pack.skip_rows = param;
        break;
    case GL_PACK_SKIP_PIXELS:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->pack.skip_pixels = param;
        break;
    case GL_PACK_ALIGNMENT:
        if (param != 1 && param != 2 && param != 4 && param != 8) {
            set_error(ctx, GL_INVALID_VALUE);
            return;
        }
        ctx->pack.alignment = param;
        break;
    case GL_UNPACK_SWAP_BYTES: ctx->unpack.swap_bytes = (param != 0) ? 1 : 0; break;
    case GL_UNPACK_LSB_FIRST:  ctx->unpack.lsb_first = (param != 0) ? 1 : 0; break;
    case GL_UNPACK_ROW_LENGTH:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->unpack.row_length = param;
        break;
    case GL_UNPACK_SKIP_ROWS:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->unpack.skip_rows = param;
        break;
    case GL_UNPACK_SKIP_PIXELS:
        if (param < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
        ctx->unpack.skip_pixels = param;
        break;
    case GL_UNPACK_ALIGNMENT:
        if (param != 1 && param != 2 && param != 4 && param != 8) {
            set_error(ctx, GL_INVALID_VALUE);
            return;
        }
        ctx->unpack.alignment = param;
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glPixelStoref(GLenum pname, GLfloat param) {
    GLint ip;
    if (pname == GL_PACK_SWAP_BYTES || pname == GL_PACK_LSB_FIRST ||
        pname == GL_UNPACK_SWAP_BYTES || pname == GL_UNPACK_LSB_FIRST) {
        ip = (param != 0.0f) ? 1 : 0;
    } else if (!(param >= -2147483520.0f && param <= 2147483520.0f)) {
        ip = -1;
    } else {
        ip = (param >= 0.0f) ? (GLint)(param + 0.5f) : (GLint)(param - 0.5f);
    }
    glPixelStorei(pname, ip);
}

void APIENTRY glPixelTransferf(GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_PIXEL_TRANSFERF, pname, param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_MAP_COLOR:    g_px.xfer.map_color = (param != 0.0f) ? 1 : 0; break;
    case GL_MAP_STENCIL:  g_px.xfer.map_stencil = (param != 0.0f) ? 1 : 0; break;
    case GL_INDEX_SHIFT:  g_px.xfer.index_shift = g9l_float_to_int(param); break;
    case GL_INDEX_OFFSET: g_px.xfer.index_offset = g9l_float_to_int(param); break;
    case GL_RED_SCALE:    g_px.xfer.r_scale = param; break;
    case GL_GREEN_SCALE:  g_px.xfer.g_scale = param; break;
    case GL_BLUE_SCALE:   g_px.xfer.b_scale = param; break;
    case GL_ALPHA_SCALE:  g_px.xfer.a_scale = param; break;
    case GL_DEPTH_SCALE:  g_px.xfer.d_scale = param; break;
    case GL_RED_BIAS:     g_px.xfer.r_bias = param; break;
    case GL_GREEN_BIAS:   g_px.xfer.g_bias = param; break;
    case GL_BLUE_BIAS:    g_px.xfer.b_bias = param; break;
    case GL_ALPHA_BIAS:   g_px.xfer.a_bias = param; break;
    case GL_DEPTH_BIAS:   g_px.xfer.d_bias = param; break;
    default: set_error(ctx, GL_INVALID_ENUM); break;
    }
}

void APIENTRY glPixelTransferi(GLenum pname, GLint param) {
    glPixelTransferf(pname, (GLfloat)param);
}

void APIENTRY glPixelZoom(GLfloat xfactor, GLfloat yfactor) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f2(G9DL_PIXEL_ZOOM, xfactor, yfactor);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    g_px.xfer.zoom_x = xfactor;
    g_px.xfer.zoom_y = yfactor;
}

static int px_validate_map_write(G9GlContext *ctx, GLenum map, GLsizei mapsize,
                                 const void *values, int *out_idx, int *out_is_int) {
    int need_pow2 = 0;
    int idx;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return 0; }
    idx = px_map_index(map, out_is_int, &need_pow2);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return 0; }
    if (mapsize < 1 || (unsigned)mapsize > G9GL_MAX_PIXEL_MAP || !values) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    if (need_pow2 && (((unsigned)mapsize & ((unsigned)mapsize - 1u)) != 0u)) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    *out_idx = idx;
    return 1;
}

void APIENTRY glPixelMapfv(GLenum map, GLsizei mapsize, const GLfloat *values) {
    G9GlContext *ctx = active_ctx();
    int idx = 0, is_int = 0;
    GLsizei i;
    if (!ctx) return;
    if (dlist_compiling()) {
        if (mapsize > 0 && (unsigned)mapsize <= G9GL_MAX_PIXEL_MAP && values)
            dlist_rec_pixel_map(map, mapsize, values);
        if (!dlist_exec_also()) return;
    }
    if (!px_validate_map_write(ctx, map, mapsize, values, &idx, &is_int))
        return;
    g_px.maps[idx].size = (unsigned)mapsize;
    for (i = 0; i < mapsize; i++) {
        if (is_int) {
            GLint iv = g9l_float_to_int(values[i]);
            g_px.maps[idx].uval[i] = (iv >= 0) ? (GLuint)iv : 0u;
            g_px.maps[idx].fval[i] = (float)g_px.maps[idx].uval[i];
        } else {
            g_px.maps[idx].fval[i] = clamp01f(values[i]);
            g_px.maps[idx].uval[i] = 0u;
        }
    }
}

void APIENTRY glPixelMapuiv(GLenum map, GLsizei mapsize, const GLuint *values) {
    G9GlContext *ctx = active_ctx();
    int idx = 0, is_int = 0;
    GLsizei i;
    if (!ctx) return;
    if (dlist_compiling()) {
        float tmp[G9GL_MAX_PIXEL_MAP];
        int d_idx = 0, d_int = 0, d_pow = 0;
        d_idx = px_map_index(map, &d_int, &d_pow);
        if (d_idx >= 0 && mapsize > 0 && (unsigned)mapsize <= G9GL_MAX_PIXEL_MAP && values) {
            for (i = 0; i < mapsize; i++) {
                tmp[i] = d_int ? (float)g9gl_arr_u32_to_double(values[i])
                               : (float)(g9gl_arr_u32_to_double(values[i]) / 4294967295.0);
            }
            dlist_rec_pixel_map(map, mapsize, tmp);
        }
        if (!dlist_exec_also()) return;
    }
    if (!px_validate_map_write(ctx, map, mapsize, values, &idx, &is_int))
        return;
    g_px.maps[idx].size = (unsigned)mapsize;
    for (i = 0; i < mapsize; i++) {
        if (is_int) {
            g_px.maps[idx].uval[i] = values[i];
            g_px.maps[idx].fval[i] = (float)g9gl_arr_u32_to_double(values[i]);
        } else {
            g_px.maps[idx].fval[i] = clamp01f((float)(g9gl_arr_u32_to_double(values[i]) / 4294967295.0));
            g_px.maps[idx].uval[i] = 0u;
        }
    }
}

void APIENTRY glPixelMapusv(GLenum map, GLsizei mapsize, const GLushort *values) {
    G9GlContext *ctx = active_ctx();
    int idx = 0, is_int = 0;
    GLsizei i;
    if (!ctx) return;
    if (dlist_compiling()) {
        float tmp[G9GL_MAX_PIXEL_MAP];
        int d_idx = 0, d_int = 0, d_pow = 0;
        d_idx = px_map_index(map, &d_int, &d_pow);
        if (d_idx >= 0 && mapsize > 0 && (unsigned)mapsize <= G9GL_MAX_PIXEL_MAP && values) {
            for (i = 0; i < mapsize; i++)
                tmp[i] = d_int ? (float)values[i] : (float)((double)values[i] / 65535.0);
            dlist_rec_pixel_map(map, mapsize, tmp);
        }
        if (!dlist_exec_also()) return;
    }
    if (!px_validate_map_write(ctx, map, mapsize, values, &idx, &is_int))
        return;
    g_px.maps[idx].size = (unsigned)mapsize;
    for (i = 0; i < mapsize; i++) {
        if (is_int) {
            g_px.maps[idx].uval[i] = (GLuint)values[i];
            g_px.maps[idx].fval[i] = (float)values[i];
        } else {
            g_px.maps[idx].fval[i] = clamp01f((float)((double)values[i] / 65535.0));
            g_px.maps[idx].uval[i] = 0u;
        }
    }
}

void APIENTRY glGetPixelMapfv(GLenum map, GLfloat *values) {
    G9GlContext *ctx = active_ctx();
    int idx, is_int = 0, need_pow2 = 0;
    unsigned i;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = px_map_index(map, &is_int, &need_pow2);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!values) { set_error(ctx, GL_INVALID_VALUE); return; }
    for (i = 0u; i < g_px.maps[idx].size; i++)
        values[i] = g_px.maps[idx].fval[i];
}

void APIENTRY glGetPixelMapuiv(GLenum map, GLuint *values) {
    G9GlContext *ctx = active_ctx();
    int idx, is_int = 0, need_pow2 = 0;
    unsigned i;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = px_map_index(map, &is_int, &need_pow2);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!values) { set_error(ctx, GL_INVALID_VALUE); return; }
    for (i = 0u; i < g_px.maps[idx].size; i++) {
        if (is_int) {
            values[i] = g_px.maps[idx].uval[i];
        } else {
            double d = (double)clamp01f(g_px.maps[idx].fval[i]) * 4294967295.0 + 0.5;
            if (d >= 4294967295.0)
                values[i] = 0xFFFFFFFFu;
            else if (d >= 2147483648.0)
                values[i] = 0x80000000u + (GLuint)(GLint)(d - 2147483648.0);
            else
                values[i] = (GLuint)(GLint)d;
        }
    }
}

void APIENTRY glGetPixelMapusv(GLenum map, GLushort *values) {
    G9GlContext *ctx = active_ctx();
    int idx, is_int = 0, need_pow2 = 0;
    unsigned i;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = px_map_index(map, &is_int, &need_pow2);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!values) { set_error(ctx, GL_INVALID_VALUE); return; }
    for (i = 0u; i < g_px.maps[idx].size; i++) {
        if (is_int) {
            values[i] = (GLushort)(g_px.maps[idx].uval[i] & 0xFFFFu);
        } else {
            unsigned uv = (unsigned)(int)((double)clamp01f(g_px.maps[idx].fval[i]) * 65535.0 + 0.5);
            if (uv > 65535u) uv = 65535u;
            values[i] = (GLushort)uv;
        }
    }
}

/* ---- 1D/2D Texture Image, CopyTex, Proxy, GetTexImage, Priority/Residency ---- */

static unsigned px_total_tex_texels(const G9GlContext *ctx, const G9GlLevel *skip) {
    unsigned total = 0u, i, j;
    for (j = 0u; j < G9GL_LEVELS; j++) {
        const G9GlLevel *im = &ctx->tex1d_zero.image[j];
        if (im != skip) total += im->width * im->height;
    }
    for (i = 0u; i < G9GL_MAX_TEXTURES; i++) {
        const G9GlTexObj *other = &ctx->textures[i];
        if (!other->used) continue;
        for (j = 0u; j < G9GL_LEVELS; j++) {
            const G9GlLevel *im = &other->image[j];
            if (im != skip) total += im->width * im->height;
        }
    }
    return total;
}

static void px_set_proxy_level(G9GlLevel *im, int ok, unsigned w, unsigned h,
                               int internal_mode, GLint internalformat) {
    zero_bytes(im, (unsigned)sizeof(*im));
    if (ok) {
        im->width = w;
        im->height = h;
        im->internal_mode = internal_mode;
        im->internal_format = internalformat;
    }
}

static void px_tex_image_common(G9GlContext *ctx, int is_1d, int is_proxy,
                                GLint level, GLint internalformat,
                                GLsizei width, GLsizei height, GLint border,
                                GLenum format, GLenum type, const GLvoid *pixels) {
    G9GlTexObj *tex;
    G9GlLevel *image;
    int internal_mode = G9GL_TEX_FMT_RGBA;
    unsigned comps = 0u, tbytes = 0u;
    unsigned count, i;
    unsigned *buf;

    if (level < 0 || level >= G9GL_LEVELS) {
        if (is_proxy) return;
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (border < 0 || border > 1) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!parse_tex_internal_format(internalformat, &internal_mode)) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes))
        return;
    if (width < 0 || height < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    if (is_proxy) {
        G9GlLevel *pim = is_1d ? &ctx->proxy_1d[level] : &ctx->proxy_2d[level];
        int ok = (border == 0) &&
                 width <= (1024 >> level) && height <= (is_1d ? 1 : (1024 >> level)) &&
                 (width == 0 || height == 0 || G9_FITS_IMAGE((unsigned)width, (unsigned)height));
        px_set_proxy_level(pim, ok, (unsigned)width, (unsigned)height,
                           internal_mode, internalformat);
        return;
    }

    if (border != 0) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (width > (1024 >> level) || height > (is_1d ? 1 : (1024 >> level)) ||
        (width && height && !G9_FITS_IMAGE((unsigned)width, (unsigned)height))) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    tex = is_1d ? bound_tex_1d(ctx) : bound_tex(ctx);
    image = &tex->image[level];
    if (width == 0 || height == 0) {
        free_level(image);
        image->internal_mode = internal_mode;
        tex->gen++;
        if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name &&
            ctx->gpu_tex_is_1d == is_1d)
            ctx->gpu_tex_valid = 0;
        return;
    }

    count = (unsigned)width * (unsigned)height;
    if (px_total_tex_texels(ctx, image) + count > 32u * 1024u * 1024u / sizeof(unsigned)) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)(count * sizeof(unsigned)));
    if (!buf) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }

    if (pixels) {
        px_unpack_rect_argb(buf, (unsigned)width, 0u, 0u,
                            (unsigned)width, (unsigned)height,
                            internal_mode, format, type, &ctx->unpack, pixels);
    } else {
        unsigned fill = (internal_mode == G9GL_TEX_FMT_RGB ||
                         internal_mode == G9GL_TEX_FMT_LUMINANCE)
                            ? 0xFF000000u
                            : (internal_mode == G9GL_TEX_FMT_ALPHA
                                   ? 0x00FFFFFFu
                                   : 0x00000000u);
        for (i = 0u; i < count; i++)
            buf[i] = fill;
    }

    free_level(image);
    image->internal_format = internalformat;
    image->argb = buf;
    image->width = (unsigned)width;
    image->height = (unsigned)height;
    image->internal_mode = internal_mode;
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name &&
        ctx->gpu_tex_is_1d == is_1d)
        ctx->gpu_tex_valid = 0;
}

void APIENTRY glTexImage1D(GLenum target, GLint level, GLint internalformat,
                           GLsizei width, GLint border,
                           GLenum format, GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling() && target == GL_TEXTURE_1D) {
        dlist_rec_tex_image(1, level, internalformat, width, 1, border, format, type, pixels);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_PROXY_TEXTURE_1D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    px_tex_image_common(ctx, 1, target == GL_PROXY_TEXTURE_1D, level, internalformat,
                        width, 1, border, format, type, pixels);
}

void APIENTRY glTexSubImage1D(GLenum target, GLint level, GLint xoffset,
                              GLsizei width, GLenum format, GLenum type,
                              const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    G9GlTexObj *tex;
    G9GlLevel *image;
    unsigned comps = 0u, tbytes = 0u;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_tex_subimage(1, level, xoffset, 0, width, 1, format, type, pixels);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes)) return;
    tex = bound_tex_1d(ctx);
    image = &tex->image[level];
    if (!image->argb || image->width == 0u) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (xoffset < 0 || width < 0 ||
        (unsigned)xoffset > image->width ||
        (unsigned)width > image->width - (unsigned)xoffset) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (width == 0) return;
    if (!pixels) { set_error(ctx, GL_INVALID_VALUE); return; }
    px_unpack_rect_argb(image->argb, image->width, (unsigned)xoffset, 0u,
                        (unsigned)width, 1u, image->internal_mode,
                        format, type, &ctx->unpack, pixels);
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name && ctx->gpu_tex_is_1d)
        ctx->gpu_tex_valid = 0;
}

static void px_read_fb_to_tex(G9GlContext *ctx, unsigned *dst, unsigned dst_pitch,
                              unsigned xoff, unsigned yoff,
                              GLint x, GLint y, unsigned w, unsigned h,
                              int internal_mode) {
    int do_xfer = !px_transfer_is_identity();
    unsigned row, col;
    for (row = 0u; row < h; row++) {
        GLint gl_y = y + (GLint)row;
        unsigned *drow = dst + (yoff + row) * dst_pitch + xoff;
        for (col = 0u; col < w; col++) {
            GLint gl_x = x + (GLint)col;
            unsigned argb = 0xFF000000u;
            if (gl_x >= 0 && gl_x < (GLint)ctx->fb_width &&
                gl_y >= 0 && gl_y < (GLint)ctx->fb_height) {
                (void)g9_read((unsigned)gl_x, (ctx->fb_height - 1u) - (unsigned)gl_y, &argb);
                argb |= 0xFF000000u;
            }
            if (do_xfer) {
                float r = (float)((argb >> 16) & 0xFFu) * (1.0f / 255.0f);
                float g = (float)((argb >> 8) & 0xFFu) * (1.0f / 255.0f);
                float b = (float)(argb & 0xFFu) * (1.0f / 255.0f);
                float a = 1.0f;
                px_apply_rgba_transfer(&r, &g, &b, &a);
                argb = pack_argba(r, g, b, a);
            }
            drow[col] = px_apply_internal_mode_argb(argb, internal_mode);
        }
    }
}

static void px_copy_tex_image_common(G9GlContext *ctx, int is_1d, GLint level,
                                     GLenum internalFormat, GLint x, GLint y,
                                     GLsizei width, GLsizei height, GLint border) {
    G9GlTexObj *tex;
    G9GlLevel *image;
    int internal_mode = G9GL_TEX_FMT_RGBA;
    unsigned count;
    unsigned *buf;

    if (level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (border < 0 || border > 1) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (border != 0) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0 || width > (1024 >> level) ||
        height > (is_1d ? 1 : (1024 >> level)) ||
        (width && height && !G9_FITS_IMAGE((unsigned)width, (unsigned)height))) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (internalFormat == 1u || internalFormat == 2u ||
        internalFormat == 3u || internalFormat == 4u ||
        !parse_tex_internal_format((GLint)internalFormat, &internal_mode)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }

    tex = is_1d ? bound_tex_1d(ctx) : bound_tex(ctx);
    image = &tex->image[level];
    if (width == 0 || height == 0) {
        free_level(image);
        image->internal_mode = internal_mode;
        tex->gen++;
        if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name &&
            ctx->gpu_tex_is_1d == is_1d)
            ctx->gpu_tex_valid = 0;
        return;
    }

    count = (unsigned)width * (unsigned)height;
    if (px_total_tex_texels(ctx, image) + count > 32u * 1024u * 1024u / sizeof(unsigned)) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)(count * sizeof(unsigned)));
    if (!buf) { set_error(ctx, GL_OUT_OF_MEMORY); return; }

    px_read_fb_to_tex(ctx, buf, (unsigned)width, 0u, 0u, x, y,
                      (unsigned)width, (unsigned)height, internal_mode);

    free_level(image);
    image->internal_format = (GLint)internalFormat;
    image->argb = buf;
    image->width = (unsigned)width;
    image->height = (unsigned)height;
    image->internal_mode = internal_mode;
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name &&
        ctx->gpu_tex_is_1d == is_1d)
        ctx->gpu_tex_valid = 0;
}

void APIENTRY glCopyTexImage1D(GLenum target, GLint level, GLenum internalFormat,
                               GLint x, GLint y, GLsizei width, GLint border) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_copy_tex(G9DL_COPY_TEX_IMAGE_1D, target, level, (GLint)internalFormat,
                           0, 0, x, y, width, 1, border);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D) { set_error(ctx, GL_INVALID_ENUM); return; }
    px_copy_tex_image_common(ctx, 1, level, internalFormat, x, y, width, 1, border);
}

void APIENTRY glCopyTexImage2D(GLenum target, GLint level, GLenum internalFormat,
                               GLint x, GLint y, GLsizei width, GLsizei height,
                               GLint border) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_copy_tex(G9DL_COPY_TEX_IMAGE_2D, target, level, (GLint)internalFormat,
                           0, 0, x, y, width, height, border);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_2D) { set_error(ctx, GL_INVALID_ENUM); return; }
    px_copy_tex_image_common(ctx, 0, level, internalFormat, x, y, width, height, border);
}

void APIENTRY glCopyTexSubImage1D(GLenum target, GLint level, GLint xoffset,
                                  GLint x, GLint y, GLsizei width) {
    G9GlContext *ctx = active_ctx();
    G9GlTexObj *tex;
    G9GlLevel *image;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_copy_tex(G9DL_COPY_TEX_SUB_1D, target, level, 0,
                           xoffset, 0, x, y, width, 1, 0);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    tex = bound_tex_1d(ctx);
    image = &tex->image[level];
    if (!image->argb || image->width == 0u) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (xoffset < 0 || width < 0 || (unsigned)xoffset > image->width ||
        (unsigned)width > image->width - (unsigned)xoffset) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (width == 0) return;
    px_read_fb_to_tex(ctx, image->argb, image->width, (unsigned)xoffset, 0u,
                      x, y, (unsigned)width, 1u, image->internal_mode);
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name && ctx->gpu_tex_is_1d)
        ctx->gpu_tex_valid = 0;
}

void APIENTRY glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset,
                                  GLint yoffset, GLint x, GLint y,
                                  GLsizei width, GLsizei height) {
    G9GlContext *ctx = active_ctx();
    G9GlTexObj *tex;
    G9GlLevel *image;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_copy_tex(G9DL_COPY_TEX_SUB_2D, target, level, 0,
                           xoffset, yoffset, x, y, width, height, 0);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_2D) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    tex = bound_tex(ctx);
    image = &tex->image[level];
    if (!image->argb || image->width == 0u || image->height == 0u) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (xoffset < 0 || yoffset < 0 || width < 0 || height < 0 ||
        (unsigned)xoffset > image->width || (unsigned)yoffset > image->height ||
        (unsigned)width > image->width - (unsigned)xoffset ||
        (unsigned)height > image->height - (unsigned)yoffset) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (width == 0 || height == 0) return;
    px_read_fb_to_tex(ctx, image->argb, image->width, (unsigned)xoffset, (unsigned)yoffset,
                      x, y, (unsigned)width, (unsigned)height, image->internal_mode);
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name && !ctx->gpu_tex_is_1d)
        ctx->gpu_tex_valid = 0;
}

void APIENTRY glGetTexImage(GLenum target, GLint level, GLenum format,
                            GLenum type, GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    const G9GlLevel *image;
    unsigned comps = 0u, tbytes = 0u, stride, row, col;
    unsigned char *base;

    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= G9GL_LEVELS) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!px_validate_format_type(ctx, format, type, 0, &comps, &tbytes))
        return;
    image = (target == GL_TEXTURE_1D)
                ? &bound_tex_1d(ctx)->image[level]
                : &bound_tex(ctx)->image[level];
    if (!image->argb || image->width == 0u || image->height == 0u)
        return;
    if (!pixels) { set_error(ctx, GL_INVALID_VALUE); return; }

    stride = px_row_stride_bytes(&ctx->pack, image->width, comps, tbytes);
    base = (unsigned char *)pixels;
    for (row = 0u; row < image->height; row++) {
        unsigned char *dst_row = base + ((unsigned)ctx->pack.skip_rows + row) * stride;
        const unsigned *srow = image->argb + row * image->width;
        for (col = 0u; col < image->width; col++) {
            px_pack_pixel(dst_row, col, srow[col], format, type, &ctx->pack, 0);
        }
    }
}

void APIENTRY glGetTexLevelParameterfv(GLenum target, GLint level, GLenum pname,
                                       GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    GLint iv = 0;
    GLenum prev_err;
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    prev_err = ctx->error;
    glGetTexLevelParameteriv(target, level, pname, &iv);
    if (ctx->error == prev_err)
        *params = (GLfloat)iv;
}

void APIENTRY glPrioritizeTextures(GLsizei n, const GLuint *textures,
                                   const GLclampf *priorities) {
    G9GlContext *ctx = active_ctx();
    GLsizei i;
    if (!ctx) return;
    if (dlist_compiling()) {
        if (n > 0 && textures && priorities)
            dlist_rec_prioritize(n, textures, priorities);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (n < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (n == 0) return;
    if (!textures || !priorities) { set_error(ctx, GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        int slot;
        if (textures[i] == 0u) continue;
        slot = find_tex_slot(ctx, textures[i]);
        if (slot > 0 && ctx->textures[slot].instantiated)
            ctx->textures[slot].priority = clamp01f(priorities[i]);
    }
}

GLboolean APIENTRY glAreTexturesResident(GLsizei n, const GLuint *textures,
                                         GLboolean *residences) {
    G9GlContext *ctx = active_ctx();
    GLsizei i;
    if (!ctx) return GL_FALSE;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return GL_FALSE; }
    if (n < 0) { set_error(ctx, GL_INVALID_VALUE); return GL_FALSE; }
    if (n == 0) return GL_TRUE;
    if (!textures || !residences) { set_error(ctx, GL_INVALID_VALUE); return GL_FALSE; }
    for (i = 0; i < n; i++) {
        int slot;
        if (textures[i] == 0u) {
            set_error(ctx, GL_INVALID_VALUE);
            return GL_FALSE;
        }
        slot = find_tex_slot(ctx, textures[i]);
        if (slot <= 0 || !ctx->textures[slot].instantiated) {
            set_error(ctx, GL_INVALID_VALUE);
            return GL_FALSE;
        }
    }
    /* All instantiated textures in our 32 MiB table are resident; per OpenGL 1.1
     * Section 3.8.2, residences[] is left undisturbed when returning GL_TRUE. */
    return GL_TRUE;
}

static int px_get(const G9GlContext *ctx, GLenum pname, GLfloat *v) {
    switch (pname) {
    case GL_PACK_SWAP_BYTES:   v[0] = (GLfloat)ctx->pack.swap_bytes; return 1;
    case GL_PACK_LSB_FIRST:    v[0] = (GLfloat)ctx->pack.lsb_first; return 1;
    case GL_PACK_ROW_LENGTH:   v[0] = (GLfloat)ctx->pack.row_length; return 1;
    case GL_PACK_SKIP_ROWS:    v[0] = (GLfloat)ctx->pack.skip_rows; return 1;
    case GL_PACK_SKIP_PIXELS:  v[0] = (GLfloat)ctx->pack.skip_pixels; return 1;
    case GL_UNPACK_SWAP_BYTES: v[0] = (GLfloat)ctx->unpack.swap_bytes; return 1;
    case GL_UNPACK_LSB_FIRST:  v[0] = (GLfloat)ctx->unpack.lsb_first; return 1;
    case GL_UNPACK_ROW_LENGTH: v[0] = (GLfloat)ctx->unpack.row_length; return 1;
    case GL_UNPACK_SKIP_ROWS:  v[0] = (GLfloat)ctx->unpack.skip_rows; return 1;
    case GL_UNPACK_SKIP_PIXELS: v[0] = (GLfloat)ctx->unpack.skip_pixels; return 1;
    case GL_MAP_COLOR:         v[0] = (GLfloat)g_px.xfer.map_color; return 1;
    case GL_MAP_STENCIL:       v[0] = (GLfloat)g_px.xfer.map_stencil; return 1;
    case GL_INDEX_SHIFT:       v[0] = (GLfloat)g_px.xfer.index_shift; return 1;
    case GL_INDEX_OFFSET:      v[0] = (GLfloat)g_px.xfer.index_offset; return 1;
    case GL_RED_SCALE:         v[0] = g_px.xfer.r_scale; return 1;
    case GL_GREEN_SCALE:       v[0] = g_px.xfer.g_scale; return 1;
    case GL_BLUE_SCALE:        v[0] = g_px.xfer.b_scale; return 1;
    case GL_ALPHA_SCALE:       v[0] = g_px.xfer.a_scale; return 1;
    case GL_DEPTH_SCALE:       v[0] = g_px.xfer.d_scale; return 1;
    case GL_RED_BIAS:          v[0] = g_px.xfer.r_bias; return 1;
    case GL_GREEN_BIAS:        v[0] = g_px.xfer.g_bias; return 1;
    case GL_BLUE_BIAS:         v[0] = g_px.xfer.b_bias; return 1;
    case GL_ALPHA_BIAS:        v[0] = g_px.xfer.a_bias; return 1;
    case GL_DEPTH_BIAS:        v[0] = g_px.xfer.d_bias; return 1;
    case GL_ZOOM_X:            v[0] = g_px.xfer.zoom_x; return 1;
    case GL_ZOOM_Y:            v[0] = g_px.xfer.zoom_y; return 1;
    case GL_MAX_PIXEL_MAP_TABLE: v[0] = (GLfloat)G9GL_MAX_PIXEL_MAP; return 1;
    case GL_PIXEL_MAP_I_TO_I_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_I_TO_I].size; return 1;
    case GL_PIXEL_MAP_S_TO_S_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_S_TO_S].size; return 1;
    case GL_PIXEL_MAP_I_TO_R_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_I_TO_R].size; return 1;
    case GL_PIXEL_MAP_I_TO_G_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_I_TO_G].size; return 1;
    case GL_PIXEL_MAP_I_TO_B_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_I_TO_B].size; return 1;
    case GL_PIXEL_MAP_I_TO_A_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_I_TO_A].size; return 1;
    case GL_PIXEL_MAP_R_TO_R_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_R_TO_R].size; return 1;
    case GL_PIXEL_MAP_G_TO_G_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_G_TO_G].size; return 1;
    case GL_PIXEL_MAP_B_TO_B_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_B_TO_B].size; return 1;
    case GL_PIXEL_MAP_A_TO_A_SIZE: v[0] = (GLfloat)g_px.maps[G9PX_MAP_A_TO_A].size; return 1;
    default: return 0;
    }
}

#endif /* GLASS9X_GL_PIXEL_TRANSFER_H */
