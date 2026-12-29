/* Glass9x G9XGL OpenGL 1.1 Display List Compiler & Executor (Section 5.4).
 *
 * Included LAST in g9xgl.c so execution can invoke all GL entry points cleanly.
 * Pure freestanding C99 / i486 / GlobalAlloc-backed with a 16 MiB cap.
 */
#ifndef GLASS9X_GL_DISPLAY_LIST_H
#define GLASS9X_GL_DISPLAY_LIST_H

#define G9DL_MAX_LISTS       4096u
#define G9DL_MAX_NESTING     64u
#define G9DL_MAX_TOTAL_BYTES (16u * 1024u * 1024u)

typedef struct {
    int used;
    GLuint id;
    unsigned char *data;
    unsigned len;
} G9DListSlot;

typedef struct {
    G9DListSlot slots[G9DL_MAX_LISTS];
    GLuint next_id;
    GLuint list_base;

    int compiling;
    int exec_also;
    int paused;
    GLuint build_id;
    unsigned char *build_buf;
    unsigned build_len;
    unsigned build_cap;
    int build_oom;

    unsigned total_bytes;
    unsigned call_depth;
} G9DListState;

static G9DListState g_dl;

static void dlist_free_all(void) {
    unsigned i;
    for (i = 0u; i < G9DL_MAX_LISTS; i++) {
        if (g_dl.slots[i].data)
            GlobalFree((HGLOBAL)g_dl.slots[i].data);
        g_dl.slots[i].data = NULL;
        g_dl.slots[i].used = 0;
        g_dl.slots[i].id = 0u;
        g_dl.slots[i].len = 0u;
    }
    if (g_dl.build_buf) {
        GlobalFree((HGLOBAL)g_dl.build_buf);
        g_dl.build_buf = NULL;
    }
    zero_bytes(&g_dl, (unsigned)sizeof(g_dl));
    g_dl.next_id = 1u;
}

static void dlist_reset(void) {
    dlist_free_all();
}

static int dlist_compiling(void) {
    return (g_dl.compiling && !g_dl.paused) ? 1 : 0;
}

static int dlist_exec_also(void) {
    return g_dl.exec_also ? 1 : 0;
}

static int dlist_pause(int pause_val) {
    int prev = g_dl.paused;
    g_dl.paused = pause_val;
    return prev;
}

static int dlist_find_slot(GLuint id) {
    unsigned i;
    if (id == 0u) return -1;
    for (i = 0u; i < G9DL_MAX_LISTS; i++) {
        if (g_dl.slots[i].used && g_dl.slots[i].id == id)
            return (int)i;
    }
    return -1;
}

static int dlist_alloc_slot(GLuint id) {
    unsigned i;
    int existing = dlist_find_slot(id);
    if (existing >= 0) return existing;
    for (i = 0u; i < G9DL_MAX_LISTS; i++) {
        if (!g_dl.slots[i].used) {
            g_dl.slots[i].used = 1;
            g_dl.slots[i].id = id;
            g_dl.slots[i].data = NULL;
            g_dl.slots[i].len = 0u;
            return (int)i;
        }
    }
    return -1;
}

static unsigned char *dlist_reserve(unsigned op, unsigned payload_bytes) {
    unsigned aligned = (payload_bytes + 3u) & ~3u;
    unsigned need = 8u + aligned;
    unsigned char *dst;

    if (g_dl.build_oom)
        return NULL;
    if (need > G9DL_MAX_TOTAL_BYTES ||
        g_dl.total_bytes + g_dl.build_len + need > G9DL_MAX_TOTAL_BYTES) {
        g_dl.build_oom = 1;
        return NULL;
    }
    if (g_dl.build_len + need > g_dl.build_cap) {
        unsigned new_cap = (g_dl.build_cap == 0u) ? 4096u : (g_dl.build_cap * 2u);
        unsigned char *nb;
        while (new_cap < g_dl.build_len + need)
            new_cap *= 2u;
        if (g_dl.total_bytes + new_cap > G9DL_MAX_TOTAL_BYTES)
            new_cap = g_dl.build_len + need;
        nb = (unsigned char *)GlobalAlloc(GMEM_FIXED, (SIZE_T)new_cap);
        if (!nb) {
            g_dl.build_oom = 1;
            return NULL;
        }
        if (g_dl.build_buf) {
            game_copy_bytes(nb, g_dl.build_buf, g_dl.build_len);
            GlobalFree((HGLOBAL)g_dl.build_buf);
        }
        g_dl.build_buf = nb;
        g_dl.build_cap = new_cap;
    }

    dst = g_dl.build_buf + g_dl.build_len;
    g_dl.build_len += need;
    ((unsigned *)dst)[0] = op;
    ((unsigned *)dst)[1] = aligned;
    if (aligned > 0u)
        zero_bytes(dst + 8u, aligned);
    return dst + 8u;
}

static void dlist_rec_op0(unsigned op) {
    (void)dlist_reserve(op, 0u);
}

static void dlist_rec_u1(unsigned op, GLuint a) {
    unsigned char *p = dlist_reserve(op, 4u);
    if (p) ((GLuint *)p)[0] = a;
}

static void dlist_rec_u2(unsigned op, GLuint a, GLuint b) {
    unsigned char *p = dlist_reserve(op, 8u);
    if (p) { ((GLuint *)p)[0] = a; ((GLuint *)p)[1] = b; }
}

static void dlist_rec_u3(unsigned op, GLuint a, GLuint b, GLuint c) {
    unsigned char *p = dlist_reserve(op, 12u);
    if (p) { ((GLuint *)p)[0] = a; ((GLuint *)p)[1] = b; ((GLuint *)p)[2] = c; }
}

static void dlist_rec_u4(unsigned op, GLuint a, GLuint b, GLuint c, GLuint d) {
    unsigned char *p = dlist_reserve(op, 16u);
    if (p) {
        ((GLuint *)p)[0] = a; ((GLuint *)p)[1] = b;
        ((GLuint *)p)[2] = c; ((GLuint *)p)[3] = d;
    }
}

static void dlist_rec_i1(unsigned op, GLint a) {
    dlist_rec_u1(op, (GLuint)a);
}

static void dlist_rec_i2(unsigned op, GLint a, GLint b) {
    dlist_rec_u2(op, (GLuint)a, (GLuint)b);
}

static void dlist_rec_i4(unsigned op, GLint a, GLint b, GLint c, GLint d) {
    dlist_rec_u4(op, (GLuint)a, (GLuint)b, (GLuint)c, (GLuint)d);
}

static void dlist_rec_f1(unsigned op, float a) {
    unsigned char *p = dlist_reserve(op, 4u);
    if (p) ((float *)p)[0] = a;
}

static void dlist_rec_f2(unsigned op, float a, float b) {
    unsigned char *p = dlist_reserve(op, 8u);
    if (p) { ((float *)p)[0] = a; ((float *)p)[1] = b; }
}

static void dlist_rec_f3(unsigned op, float a, float b, float c) {
    unsigned char *p = dlist_reserve(op, 12u);
    if (p) { ((float *)p)[0] = a; ((float *)p)[1] = b; ((float *)p)[2] = c; }
}

static void dlist_rec_f4(unsigned op, float a, float b, float c, float d) {
    unsigned char *p = dlist_reserve(op, 16u);
    if (p) {
        ((float *)p)[0] = a; ((float *)p)[1] = b;
        ((float *)p)[2] = c; ((float *)p)[3] = d;
    }
}

static void dlist_rec_f6(unsigned op, float a, float b, float c,
                         float d, float e, float f) {
    unsigned char *p = dlist_reserve(op, 24u);
    if (p) {
        ((float *)p)[0] = a; ((float *)p)[1] = b; ((float *)p)[2] = c;
        ((float *)p)[3] = d; ((float *)p)[4] = e; ((float *)p)[5] = f;
    }
}

static void dlist_rec_u1f1(unsigned op, GLuint a, float f0) {
    unsigned char *p = dlist_reserve(op, 8u);
    if (p) { ((GLuint *)p)[0] = a; ((float *)p)[1] = f0; }
}

static void dlist_rec_u1f2(unsigned op, GLuint a, float f0, float f1) {
    unsigned char *p = dlist_reserve(op, 12u);
    if (p) { ((GLuint *)p)[0] = a; ((float *)p)[1] = f0; ((float *)p)[2] = f1; }
}

static void dlist_rec_u1f4(unsigned op, GLuint a, const float *fv) {
    unsigned char *p = dlist_reserve(op, 20u);
    if (p) {
        ((GLuint *)p)[0] = a;
        ((float *)p)[1] = fv[0]; ((float *)p)[2] = fv[1];
        ((float *)p)[3] = fv[2]; ((float *)p)[4] = fv[3];
    }
}

static void dlist_rec_u2f1(unsigned op, GLuint a, GLuint b, float f0) {
    unsigned char *p = dlist_reserve(op, 12u);
    if (p) { ((GLuint *)p)[0] = a; ((GLuint *)p)[1] = b; ((float *)p)[2] = f0; }
}

static void dlist_rec_u2f4(unsigned op, GLuint a, GLuint b, const float *fv) {
    unsigned char *p = dlist_reserve(op, 24u);
    if (p) {
        ((GLuint *)p)[0] = a; ((GLuint *)p)[1] = b;
        ((float *)p)[2] = fv[0]; ((float *)p)[3] = fv[1];
        ((float *)p)[4] = fv[2]; ((float *)p)[5] = fv[3];
    }
}

static void dlist_rec_mat16(unsigned op, const float *m) {
    unsigned char *p = dlist_reserve(op, 64u);
    if (p) game_copy_bytes(p, m, 64u);
}

static void dlist_rec_clip_plane(GLenum plane, const double *eq) {
    unsigned char *p = dlist_reserve(G9DL_CLIP_PLANE, 36u);
    if (p) {
        ((GLuint *)p)[0] = (GLuint)plane;
        game_copy_bytes(p + 4u, eq, 32u);
    }
}

static void dlist_rec_poly_stipple(const G9GlContext *ctx, const GLubyte *mask) {
    unsigned char *p;
    GLubyte unpacked[128];
    unsigned row, col, stride;
    if (!mask) return;
    stride = px_row_stride_bytes(&ctx->unpack, 32u, 1u, 0u);
    zero_bytes(unpacked, 128u);
    for (row = 0u; row < 32u; row++) {
        const unsigned char *srow = mask + ((unsigned)ctx->unpack.skip_rows + row) * stride;
        for (col = 0u; col < 32u; col++) {
            unsigned sc = (unsigned)ctx->unpack.skip_pixels + col;
            unsigned bit = ctx->unpack.lsb_first ? (sc & 7u) : (7u - (sc & 7u));
            if (((unsigned)srow[sc >> 3] >> bit) & 1u)
                unpacked[row * 4u + (col >> 3)] |= (GLubyte)(0x80u >> (col & 7u));
        }
    }
    p = dlist_reserve(G9DL_POLY_STIPPLE, 128u);
    if (p) game_copy_bytes(p, unpacked, 128u);
}

static void dlist_rec_pixel_map(GLenum map, GLsizei mapsize, const float *vals) {
    unsigned bytes = 8u + (unsigned)mapsize * 4u;
    unsigned char *p = dlist_reserve(G9DL_PIXEL_MAP, bytes);
    if (p) {
        ((GLuint *)p)[0] = (GLuint)map;
        ((GLuint *)p)[1] = (GLuint)mapsize;
        game_copy_bytes(p + 8u, vals, (unsigned)mapsize * 4u);
    }
}

static void dlist_rec_prioritize(GLsizei n, const GLuint *texs, const GLclampf *prios) {
    unsigned bytes = 4u + (unsigned)n * 8u;
    unsigned char *p = dlist_reserve(G9DL_PRIORITIZE_TEX, bytes);
    if (p) {
        ((GLuint *)p)[0] = (GLuint)n;
        game_copy_bytes(p + 4u, texs, (unsigned)n * 4u);
        game_copy_bytes(p + 4u + (unsigned)n * 4u, prios, (unsigned)n * 4u);
    }
}

static void dlist_rec_copy_tex(unsigned op, GLenum target, GLint level, GLint intfmt,
                               GLint xoff, GLint yoff, GLint x, GLint y,
                               GLsizei w, GLsizei h, GLint border) {
    unsigned char *p = dlist_reserve(op, 40u);
    if (p) {
        GLint *ip = (GLint *)p;
        ip[0] = (GLint)target; ip[1] = level; ip[2] = intfmt;
        ip[3] = xoff; ip[4] = yoff; ip[5] = x; ip[6] = y;
        ip[7] = (GLint)w; ip[8] = (GLint)h; ip[9] = border;
    }
}

static void dlist_rec_tex_image(int is_1d, GLint level, GLint internalformat,
                                GLsizei width, GLsizei height, GLint border,
                                GLenum format, GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    int internal_mode = G9GL_TEX_FMT_RGBA;
    unsigned comps = 0u, tbytes = 0u, n_px;
    unsigned char *p;
    if (!ctx) return;
    if (level < 0 || level >= G9GL_LEVELS || width < 0 || height < 0 || border != 0)
        return;
    if (!parse_tex_internal_format(internalformat, &internal_mode))
        return;
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes))
        return;
    if (width && height && !G9_FITS_IMAGE((unsigned)width, (unsigned)height))
        return;
    n_px = (pixels && width > 0 && height > 0) ? ((unsigned)width * (unsigned)height) : 0u;
    p = dlist_reserve(is_1d ? G9DL_TEX_IMAGE_1D : G9DL_TEX_IMAGE_2D, 24u + n_px * 4u);
    if (!p) return;
    ((GLint *)p)[0] = level;
    ((GLint *)p)[1] = internalformat;
    ((GLint *)p)[2] = (GLint)width;
    ((GLint *)p)[3] = (GLint)height;
    ((GLint *)p)[4] = border;
    ((GLint *)p)[5] = (pixels ? 1 : 0);
    if (n_px > 0u) {
        px_unpack_rect_argb((unsigned *)(p + 24u), (unsigned)width, 0u, 0u,
                            (unsigned)width, (unsigned)height,
                            G9GL_TEX_FMT_RGBA, format, type, &ctx->unpack, pixels);
    }
}

static void dlist_rec_tex_subimage(int is_1d, GLint level, GLint xoff, GLint yoff,
                                   GLsizei width, GLsizei height,
                                   GLenum format, GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    unsigned comps = 0u, tbytes = 0u, n_px;
    unsigned char *p;
    if (!ctx || width <= 0 || height <= 0 || !pixels) return;
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes)) return;
    if (!G9_FITS_IMAGE((unsigned)width, (unsigned)height)) return;
    n_px = (unsigned)width * (unsigned)height;
    p = dlist_reserve(is_1d ? G9DL_TEX_SUB_1D : G9DL_TEX_SUB_2D, 20u + n_px * 4u);
    if (!p) return;
    ((GLint *)p)[0] = level;
    ((GLint *)p)[1] = xoff;
    ((GLint *)p)[2] = yoff;
    ((GLint *)p)[3] = (GLint)width;
    ((GLint *)p)[4] = (GLint)height;
    px_unpack_rect_argb((unsigned *)(p + 20u), (unsigned)width, 0u, 0u,
                        (unsigned)width, (unsigned)height,
                        G9GL_TEX_FMT_RGBA, format, type, &ctx->unpack, pixels);
}

static void dlist_rec_bitmap(const G9GlContext *ctx, GLsizei w, GLsizei h,
                             GLfloat xorig, GLfloat yorig,
                             GLfloat xmove, GLfloat ymove, const GLubyte *bitmap) {
    unsigned row_b = (w > 0 && h > 0 && bitmap) ? (((unsigned)w + 7u) >> 3) : 0u;
    unsigned total = (row_b > 0u && h > 0) ? (row_b * (unsigned)h) : 0u;
    unsigned char *p;
    if (w < 0 || h < 0) return;
    p = dlist_reserve(G9DL_BITMAP, 28u + total);
    if (!p) return;
    ((GLint *)p)[0] = (GLint)w;
    ((GLint *)p)[1] = (GLint)h;
    ((float *)p)[2] = xorig;
    ((float *)p)[3] = yorig;
    ((float *)p)[4] = xmove;
    ((float *)p)[5] = ymove;
    ((GLint *)p)[6] = (bitmap ? 1 : 0);
    if (total > 0u) {
        unsigned src_stride = px_row_stride_bytes(&ctx->unpack, (unsigned)w, 1u, 0u);
        unsigned row, col;
        unsigned char *dst = p + 28u;
        for (row = 0u; row < (unsigned)h; row++) {
            const unsigned char *srow = bitmap + ((unsigned)ctx->unpack.skip_rows + row) * src_stride;
            unsigned char *drow = dst + row * row_b;
            for (col = 0u; col < (unsigned)w; col++) {
                unsigned sc = (unsigned)ctx->unpack.skip_pixels + col;
                unsigned bit = ctx->unpack.lsb_first ? (sc & 7u) : (7u - (sc & 7u));
                if (((unsigned)srow[sc >> 3] >> bit) & 1u)
                    drow[col >> 3] |= (unsigned char)(0x80u >> (col & 7u));
            }
        }
    }
}

static void dlist_rec_draw_pixels(const G9GlContext *ctx, GLsizei w, GLsizei h,
                                  GLenum format, GLenum type, const GLvoid *pixels) {
    unsigned n_px;
    unsigned char *p;
    if (w <= 0 || h <= 0 || !pixels || (unsigned)w > G9GL_MAX_W || (unsigned)h > G9GL_MAX_H)
        return;
    n_px = (unsigned)w * (unsigned)h;
    p = dlist_reserve(G9DL_DRAW_PIXELS, 8u + n_px * 4u);
    if (!p) return;
    ((GLint *)p)[0] = (GLint)w;
    ((GLint *)p)[1] = (GLint)h;
    px_unpack_rect_argb((unsigned *)(p + 8u), (unsigned)w, 0u, 0u,
                        (unsigned)w, (unsigned)h, G9GL_TEX_FMT_RGBA,
                        format, type, &ctx->unpack, pixels);
}

static void dlist_rec_copy_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum type) {
    unsigned char *p = dlist_reserve(G9DL_COPY_PIXELS, 20u);
    if (p) {
        ((GLint *)p)[0] = x; ((GLint *)p)[1] = y;
        ((GLint *)p)[2] = (GLint)w; ((GLint *)p)[3] = (GLint)h;
        ((GLuint *)p)[4] = (GLuint)type;
    }
}

static void dlist_rec_map1(GLenum target, float u1, float u2, GLint stride,
                           GLint order, const void *points, int is_dbl) {
    int idx = ev_map1_index(target);
    unsigned k, i, c;
    unsigned char *p;
    if (idx < 0 || order < 1 || (unsigned)order > G9EV_MAX_ORDER || !points) return;
    k = ev_map_comps((unsigned)idx);
    if (stride < (GLint)k) return;
    p = dlist_reserve(G9DL_MAP1, 16u + (unsigned)order * k * 4u);
    if (!p) return;
    ((GLuint *)p)[0] = (GLuint)target;
    ((float *)p)[1] = u1;
    ((float *)p)[2] = u2;
    ((GLint *)p)[3] = order;
    for (i = 0u; i < (unsigned)order; i++) {
        for (c = 0u; c < k; c++) {
            unsigned off = i * (unsigned)stride + c;
            ((float *)(p + 16u))[i * k + c] =
                is_dbl ? (float)((const GLdouble *)points)[off]
                       : ((const GLfloat *)points)[off];
        }
    }
}

static void dlist_rec_map2(GLenum target, float u1, float u2, GLint ustride, GLint uorder,
                           float v1, float v2, GLint vstride, GLint vorder,
                           const void *points, int is_dbl) {
    int idx = ev_map2_index(target);
    unsigned k, i, j, c;
    unsigned char *p;
    if (idx < 0 || uorder < 1 || (unsigned)uorder > G9EV_MAX_ORDER ||
        vorder < 1 || (unsigned)vorder > G9EV_MAX_ORDER || !points)
        return;
    k = ev_map_comps((unsigned)idx);
    if (ustride < (GLint)k || vstride < (GLint)k) return;
    p = dlist_reserve(G9DL_MAP2, 28u + (unsigned)uorder * (unsigned)vorder * k * 4u);
    if (!p) return;
    ((GLuint *)p)[0] = (GLuint)target;
    ((float *)p)[1] = u1; ((float *)p)[2] = u2;
    ((GLint *)p)[3] = uorder;
    ((float *)p)[4] = v1; ((float *)p)[5] = v2;
    ((GLint *)p)[6] = vorder;
    for (i = 0u; i < (unsigned)uorder; i++) {
        for (j = 0u; j < (unsigned)vorder; j++) {
            for (c = 0u; c < k; c++) {
                unsigned off = i * (unsigned)ustride + j * (unsigned)vstride + c;
                ((float *)(p + 28u))[(i * (unsigned)vorder + j) * k + c] =
                    is_dbl ? (float)((const GLdouble *)points)[off]
                           : ((const GLfloat *)points)[off];
            }
        }
    }
}

static void dlist_rec_map_grid2(GLint un, float u1, float u2,
                                GLint vn, float v1, float v2) {
    unsigned char *p = dlist_reserve(G9DL_MAP_GRID2F, 24u);
    if (p) {
        ((GLint *)p)[0] = un; ((float *)p)[1] = u1; ((float *)p)[2] = u2;
        ((GLint *)p)[3] = vn; ((float *)p)[4] = v1; ((float *)p)[5] = v2;
    }
}

static void dlist_rec_eval_mesh1(GLenum mode, GLint i1, GLint i2) {
    unsigned char *p = dlist_reserve(G9DL_EVAL_MESH1, 12u);
    if (p) { ((GLuint *)p)[0] = (GLuint)mode; ((GLint *)p)[1] = i1; ((GLint *)p)[2] = i2; }
}

static void dlist_rec_eval_mesh2(GLenum mode, GLint i1, GLint i2, GLint j1, GLint j2) {
    unsigned char *p = dlist_reserve(G9DL_EVAL_MESH2, 20u);
    if (p) {
        ((GLuint *)p)[0] = (GLuint)mode;
        ((GLint *)p)[1] = i1; ((GLint *)p)[2] = i2;
        ((GLint *)p)[3] = j1; ((GLint *)p)[4] = j2;
    }
}

/* ---- CallLists offset decoding helper ---- */

static GLint dlist_decode_list_offset(GLenum type, const unsigned char *base, unsigned idx) {
    switch (type) {
    case GL_BYTE: {
        union { unsigned char u; GLbyte s; } c;
        c.u = base[idx];
        return (GLint)c.s;
    }
    case GL_UNSIGNED_BYTE:
        return (GLint)base[idx];
    case GL_SHORT:
        return (GLint)g9gl_arr_read_i16(base + idx * 2u);
    case GL_UNSIGNED_SHORT:
        return (GLint)g9gl_arr_read_u16(base + idx * 2u);
    case GL_INT:
        return g9gl_arr_read_i32(base + idx * 4u);
    case GL_UNSIGNED_INT:
        return (GLint)g9gl_arr_read_u32(base + idx * 4u);
    case GL_FLOAT:
        return g9l_float_to_int(g9gl_arr_read_f32(base + idx * 4u));
    case GL_2_BYTES:
        return (GLint)(((unsigned)base[idx * 2u] << 8) | (unsigned)base[idx * 2u + 1u]);
    case GL_3_BYTES:
        return (GLint)(((unsigned)base[idx * 3u] << 16) |
                       ((unsigned)base[idx * 3u + 1u] << 8) |
                       (unsigned)base[idx * 3u + 2u]);
    case GL_4_BYTES:
        return (GLint)(((unsigned)base[idx * 4u] << 24) |
                       ((unsigned)base[idx * 4u + 1u] << 16) |
                       ((unsigned)base[idx * 4u + 2u] << 8) |
                       (unsigned)base[idx * 4u + 3u]);
    default:
        return 0;
    }
}

static int dlist_valid_call_type(GLenum type) {
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE:
    case GL_SHORT: case GL_UNSIGNED_SHORT:
    case GL_INT: case GL_UNSIGNED_INT:
    case GL_FLOAT:
    case GL_2_BYTES: case GL_3_BYTES: case GL_4_BYTES:
        return 1;
    default:
        return 0;
    }
}

/* ---- Bytecode Execution ---- */

static void dlist_execute_slot(G9GlContext *ctx, const G9DListSlot *slot) {
    unsigned pos = 0u;
    int saved_pause;

    if (!slot || !slot->data || slot->len == 0u)
        return;
    if (g_dl.call_depth >= G9DL_MAX_NESTING)
        return;

    g_dl.call_depth++;
    saved_pause = dlist_pause(1);

    while (pos + 8u <= slot->len) {
        const unsigned char *hdr = slot->data + pos;
        unsigned op = ((const unsigned *)hdr)[0];
        unsigned sz = ((const unsigned *)hdr)[1];
        const unsigned char *p = hdr + 8u;
        const GLuint *u = (const GLuint *)p;
        const GLint *iv = (const GLint *)p;
        const float *f = (const float *)p;
        pos += 8u + sz;
        if (pos > slot->len)
            break;

        switch (op) {
        case G9DL_BEGIN:          glBegin(u[0]); break;
        case G9DL_END:            glEnd(); break;
        case G9DL_VERTEX4F:       glVertex4f(f[0], f[1], f[2], f[3]); break;
        case G9DL_COLOR4F:        glColor4f(f[0], f[1], f[2], f[3]); break;
        case G9DL_NORMAL3F:       glNormal3f(f[0], f[1], f[2]); break;
        case G9DL_TEXCOORD4F:     glTexCoord4f(f[0], f[1], f[2], f[3]); break;
        case G9DL_EDGE_FLAG:      glEdgeFlag((GLboolean)(u[0] ? GL_TRUE : GL_FALSE)); break;
        case G9DL_INDEXF:         glIndexf(f[0]); break;
        case G9DL_RECTF:          glRectf(f[0], f[1], f[2], f[3]); break;
        case G9DL_MATRIX_MODE:    glMatrixMode(u[0]); break;
        case G9DL_LOAD_IDENTITY:  glLoadIdentity(); break;
        case G9DL_LOAD_MATRIXF:   glLoadMatrixf(f); break;
        case G9DL_MULT_MATRIXF:   glMultMatrixf(f); break;
        case G9DL_PUSH_MATRIX:    glPushMatrix(); break;
        case G9DL_POP_MATRIX:     glPopMatrix(); break;
        case G9DL_TRANSLATEF:     glTranslatef(f[0], f[1], f[2]); break;
        case G9DL_SCALEF:         glScalef(f[0], f[1], f[2]); break;
        case G9DL_ROTATEF:        glRotatef(f[0], f[1], f[2], f[3]); break;
        case G9DL_ORTHO:          glOrtho(f[0], f[1], f[2], f[3], f[4], f[5]); break;
        case G9DL_FRUSTUM:        glFrustum(f[0], f[1], f[2], f[3], f[4], f[5]); break;
        case G9DL_ENABLE:         glEnable(u[0]); break;
        case G9DL_DISABLE:        glDisable(u[0]); break;
        case G9DL_CULL_FACE:      glCullFace(u[0]); break;
        case G9DL_FRONT_FACE:     glFrontFace(u[0]); break;
        case G9DL_SHADE_MODEL:    glShadeModel(u[0]); break;
        case G9DL_POLYGON_MODE:   glPolygonMode(u[0], u[1]); break;
        case G9DL_POLYGON_OFFSET: glPolygonOffset(f[0], f[1]); break;
        case G9DL_HINT:           glHint(u[0], u[1]); break;
        case G9DL_VIEWPORT:       glViewport(iv[0], iv[1], (GLsizei)iv[2], (GLsizei)iv[3]); break;
        case G9DL_DEPTH_RANGE:    glDepthRange(f[0], f[1]); break;
        case G9DL_SCISSOR:        glScissor(iv[0], iv[1], (GLsizei)iv[2], (GLsizei)iv[3]); break;
        case G9DL_CLEAR_COLOR:    glClearColor(f[0], f[1], f[2], f[3]); break;
        case G9DL_CLEAR_DEPTH:    glClearDepth(f[0]); break;
        case G9DL_CLEAR_INDEX:    glClearIndex(f[0]); break;
        case G9DL_CLEAR_STENCIL:  glClearStencil(iv[0]); break;
        case G9DL_CLEAR_ACCUM:    glClearAccum(f[0], f[1], f[2], f[3]); break;
        case G9DL_CLEAR:          glClear(u[0]); break;
        case G9DL_DEPTH_FUNC:     glDepthFunc(u[0]); break;
        case G9DL_DEPTH_MASK:     glDepthMask((GLboolean)(u[0] ? GL_TRUE : GL_FALSE)); break;
        case G9DL_COLOR_MASK:
            glColorMask((GLboolean)(u[0] ? GL_TRUE : GL_FALSE),
                        (GLboolean)(u[1] ? GL_TRUE : GL_FALSE),
                        (GLboolean)(u[2] ? GL_TRUE : GL_FALSE),
                        (GLboolean)(u[3] ? GL_TRUE : GL_FALSE));
            break;
        case G9DL_INDEX_MASK:     glIndexMask(u[0]); break;
        case G9DL_STENCIL_FUNC:   glStencilFunc(u[0], iv[1], u[2]); break;
        case G9DL_STENCIL_MASK:   glStencilMask(u[0]); break;
        case G9DL_STENCIL_OP:     glStencilOp(u[0], u[1], u[2]); break;
        case G9DL_ACCUM:          glAccum(u[0], f[1]); break;
        case G9DL_BLEND_FUNC:     glBlendFunc(u[0], u[1]); break;
        case G9DL_ALPHA_FUNC:     glAlphaFunc(u[0], f[1]); break;
        case G9DL_LOGIC_OP:       glLogicOp(u[0]); break;
        case G9DL_DRAW_BUFFER:    glDrawBuffer(u[0]); break;
        case G9DL_READ_BUFFER:    glReadBuffer(u[0]); break;
        case G9DL_LINE_WIDTH:     glLineWidth(f[0]); break;
        case G9DL_POINT_SIZE:     glPointSize(f[0]); break;
        case G9DL_LINE_STIPPLE:   glLineStipple(iv[0], (GLushort)u[1]); break;
        case G9DL_POLY_STIPPLE: {
            G9GlPixelStore saved_u = ctx->unpack;
            px_store_init(&ctx->unpack);
            ctx->unpack.alignment = 1;
            glPolygonStipple((const GLubyte *)p);
            ctx->unpack = saved_u;
            break;
        }
        case G9DL_BIND_TEXTURE:   glBindTexture(u[0], u[1]); break;
        case G9DL_TEX_PARAMI:     glTexParameteri(u[0], u[1], iv[2]); break;
        case G9DL_TEX_PARAMF:     glTexParameterf(u[0], u[1], f[2]); break;
        case G9DL_TEX_PARAMFV:    glTexParameterfv(u[0], u[1], f + 2); break;
        case G9DL_TEX_ENVI:       glTexEnvi(u[0], u[1], iv[2]); break;
        case G9DL_TEX_ENVFV:      glTexEnvfv(u[0], u[1], f + 2); break;
        case G9DL_TEX_GENI:       glTexGeni(u[0], u[1], iv[2]); break;
        case G9DL_TEX_GENFV:      glTexGenfv(u[0], u[1], f + 2); break;
        case G9DL_PRIORITIZE_TEX: {
            GLsizei n = (GLsizei)u[0];
            glPrioritizeTextures(n, u + 1, (const GLclampf *)(p + 4u + (unsigned)n * 4u));
            break;
        }
        case G9DL_TEX_IMAGE_1D:
        case G9DL_TEX_IMAGE_2D: {
            G9GlPixelStore saved_u = ctx->unpack;
            G9PixelTransferState saved_x = g_px.xfer;
            px_store_init(&ctx->unpack);
            ctx->unpack.alignment = 1;
            g_px.xfer.map_color = 0;
            g_px.xfer.r_scale = g_px.xfer.g_scale = g_px.xfer.b_scale = g_px.xfer.a_scale = 1.0f;
            g_px.xfer.r_bias = g_px.xfer.g_bias = g_px.xfer.b_bias = g_px.xfer.a_bias = 0.0f;
            {
                const void *px = iv[5] ? (const void *)(p + 24u) : NULL;
                if (op == G9DL_TEX_IMAGE_1D)
                    glTexImage1D(GL_TEXTURE_1D, iv[0], iv[1], (GLsizei)iv[2], iv[4],
                                 GL_BGRA_EXT, GL_UNSIGNED_BYTE, px);
                else
                    glTexImage2D(GL_TEXTURE_2D, iv[0], iv[1], (GLsizei)iv[2], (GLsizei)iv[3],
                                 iv[4], GL_BGRA_EXT, GL_UNSIGNED_BYTE, px);
            }
            ctx->unpack = saved_u;
            g_px.xfer = saved_x;
            break;
        }
        case G9DL_TEX_SUB_1D:
        case G9DL_TEX_SUB_2D: {
            G9GlPixelStore saved_u = ctx->unpack;
            G9PixelTransferState saved_x = g_px.xfer;
            px_store_init(&ctx->unpack);
            ctx->unpack.alignment = 1;
            g_px.xfer.map_color = 0;
            g_px.xfer.r_scale = g_px.xfer.g_scale = g_px.xfer.b_scale = g_px.xfer.a_scale = 1.0f;
            g_px.xfer.r_bias = g_px.xfer.g_bias = g_px.xfer.b_bias = g_px.xfer.a_bias = 0.0f;
            if (op == G9DL_TEX_SUB_1D)
                glTexSubImage1D(GL_TEXTURE_1D, iv[0], iv[1], (GLsizei)iv[3],
                                GL_BGRA_EXT, GL_UNSIGNED_BYTE, p + 20u);
            else
                glTexSubImage2D(GL_TEXTURE_2D, iv[0], iv[1], iv[2], (GLsizei)iv[3],
                                (GLsizei)iv[4], GL_BGRA_EXT, GL_UNSIGNED_BYTE, p + 20u);
            ctx->unpack = saved_u;
            g_px.xfer = saved_x;
            break;
        }
        case G9DL_COPY_TEX_IMAGE_1D:
            glCopyTexImage1D((GLenum)iv[0], iv[1], (GLenum)iv[2], iv[5], iv[6], (GLsizei)iv[7], iv[9]);
            break;
        case G9DL_COPY_TEX_IMAGE_2D:
            glCopyTexImage2D((GLenum)iv[0], iv[1], (GLenum)iv[2], iv[5], iv[6],
                             (GLsizei)iv[7], (GLsizei)iv[8], iv[9]);
            break;
        case G9DL_COPY_TEX_SUB_1D:
            glCopyTexSubImage1D((GLenum)iv[0], iv[1], iv[3], iv[5], iv[6], (GLsizei)iv[7]);
            break;
        case G9DL_COPY_TEX_SUB_2D:
            glCopyTexSubImage2D((GLenum)iv[0], iv[1], iv[3], iv[4], iv[5], iv[6],
                                (GLsizei)iv[7], (GLsizei)iv[8]);
            break;
        case G9DL_LIGHTF:         glLightf(u[0], u[1], f[2]); break;
        case G9DL_LIGHTFV:        glLightfv(u[0], u[1], f + 2); break;
        case G9DL_MATERIALF:      glMaterialf(u[0], u[1], f[2]); break;
        case G9DL_MATERIALFV:     glMaterialfv(u[0], u[1], f + 2); break;
        case G9DL_LIGHT_MODELF:   glLightModelf(u[0], f[1]); break;
        case G9DL_LIGHT_MODELFV:  glLightModelfv(u[0], f + 1); break;
        case G9DL_COLOR_MATERIAL: glColorMaterial(u[0], u[1]); break;
        case G9DL_FOGF:           glFogf(u[0], f[1]); break;
        case G9DL_FOGFV:          glFogfv(u[0], f + 1); break;
        case G9DL_CLIP_PLANE: {
            double eq[4];
            game_copy_bytes(eq, p + 4u, 32u);
            glClipPlane(u[0], eq);
            break;
        }
        case G9DL_RASTER_POS4F:   glRasterPos4f(f[0], f[1], f[2], f[3]); break;
        case G9DL_BITMAP: {
            G9GlPixelStore saved_u = ctx->unpack;
            px_store_init(&ctx->unpack);
            ctx->unpack.alignment = 1;
            glBitmap((GLsizei)iv[0], (GLsizei)iv[1], f[2], f[3], f[4], f[5],
                     iv[6] ? (const GLubyte *)(p + 28u) : NULL);
            ctx->unpack = saved_u;
            break;
        }
        case G9DL_DRAW_PIXELS: {
            G9GlPixelStore saved_u = ctx->unpack;
            G9PixelTransferState saved_x = g_px.xfer;
            px_store_init(&ctx->unpack);
            ctx->unpack.alignment = 1;
            g_px.xfer.map_color = 0;
            g_px.xfer.r_scale = g_px.xfer.g_scale = g_px.xfer.b_scale = g_px.xfer.a_scale = 1.0f;
            g_px.xfer.r_bias = g_px.xfer.g_bias = g_px.xfer.b_bias = g_px.xfer.a_bias = 0.0f;
            glDrawPixels((GLsizei)iv[0], (GLsizei)iv[1], GL_BGRA_EXT, GL_UNSIGNED_BYTE, p + 8u);
            ctx->unpack = saved_u;
            g_px.xfer = saved_x;
            break;
        }
        case G9DL_COPY_PIXELS:
            glCopyPixels(iv[0], iv[1], (GLsizei)iv[2], (GLsizei)iv[3], u[4]);
            break;
        case G9DL_PIXEL_ZOOM:      glPixelZoom(f[0], f[1]); break;
        case G9DL_PIXEL_TRANSFERF: glPixelTransferf(u[0], f[1]); break;
        case G9DL_PIXEL_MAP:       glPixelMapfv(u[0], (GLsizei)u[1], f + 2); break;
        case G9DL_PUSH_ATTRIB:     glPushAttrib(u[0]); break;
        case G9DL_POP_ATTRIB:      glPopAttrib(); break;
        case G9DL_LIST_BASE:       glListBase(u[0]); break;
        case G9DL_CALL_LIST:       glCallList(u[0]); break;
        case G9DL_CALL_LISTS: {
            GLsizei n = (GLsizei)u[0];
            GLsizei i;
            for (i = 0; i < n; i++)
                glCallList(g_dl.list_base + (GLuint)iv[1 + i]);
            break;
        }
        case G9DL_INIT_NAMES:      glInitNames(); break;
        case G9DL_PUSH_NAME:       glPushName(u[0]); break;
        case G9DL_POP_NAME:        glPopName(); break;
        case G9DL_LOAD_NAME:       glLoadName(u[0]); break;
        case G9DL_PASS_THROUGH:    glPassThrough(f[0]); break;
        case G9DL_MAP1: {
            int idx = ev_map1_index(u[0]);
            GLint k = (idx >= 0) ? (GLint)ev_map_comps((unsigned)idx) : 1;
            glMap1f(u[0], f[1], f[2], k, iv[3], f + 4);
            break;
        }
        case G9DL_MAP2: {
            int idx = ev_map2_index(u[0]);
            GLint k = (idx >= 0) ? (GLint)ev_map_comps((unsigned)idx) : 1;
            glMap2f(u[0], f[1], f[2], iv[6] * k, iv[3], f[4], f[5], k, iv[6], f + 7);
            break;
        }
        case G9DL_MAP_GRID1F:      glMapGrid1f(iv[0], f[1], f[2]); break;
        case G9DL_MAP_GRID2F:      glMapGrid2f(iv[0], f[1], f[2], iv[3], f[4], f[5]); break;
        case G9DL_EVAL_COORD1F:    glEvalCoord1f(f[0]); break;
        case G9DL_EVAL_COORD2F:    glEvalCoord2f(f[0], f[1]); break;
        case G9DL_EVAL_POINT1:     glEvalPoint1(iv[0]); break;
        case G9DL_EVAL_POINT2:     glEvalPoint2(iv[0], iv[1]); break;
        case G9DL_EVAL_MESH1:      glEvalMesh1(u[0], iv[1], iv[2]); break;
        case G9DL_EVAL_MESH2:      glEvalMesh2(u[0], iv[1], iv[2], iv[3], iv[4]); break;
        default: break;
        }
    }

    (void)dlist_pause(saved_pause);
    g_dl.call_depth--;
}

/* ---- Public Display List Entry Points ---- */

GLuint APIENTRY glGenLists(GLsizei range) {
    G9GlContext *ctx = active_ctx();
    unsigned free_slots = 0u, i;
    GLuint base;
    GLsizei k;

    if (!ctx) return 0u;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return 0u; }
    if (range < 0) { set_error(ctx, GL_INVALID_VALUE); return 0u; }
    if (range == 0) return 0u;

    for (i = 0u; i < G9DL_MAX_LISTS; i++) {
        if (!g_dl.slots[i].used)
            free_slots++;
    }
    if ((unsigned)range > free_slots)
        return 0u;

    base = g_dl.next_id;
    if (base == 0u) base = 1u;
    for (;;) {
        int ok = 1;
        if (base + (GLuint)range < base) {
            base = 1u;
            continue;
        }
        for (k = 0; k < range; k++) {
            if (dlist_find_slot(base + (GLuint)k) >= 0) {
                base = base + (GLuint)k + 1u;
                if (base == 0u) base = 1u;
                ok = 0;
                break;
            }
        }
        if (ok) break;
    }

    g_dl.next_id = base + (GLuint)range;
    if (g_dl.next_id == 0u) g_dl.next_id = 1u;
    for (k = 0; k < range; k++)
        (void)dlist_alloc_slot(base + (GLuint)k);
    return base;
}

GLboolean APIENTRY glIsList(GLuint list) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return GL_FALSE;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return GL_FALSE; }
    return (dlist_find_slot(list) >= 0) ? GL_TRUE : GL_FALSE;
}

void APIENTRY glDeleteLists(GLuint list, GLsizei range) {
    G9GlContext *ctx = active_ctx();
    GLsizei k;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (range < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    for (k = 0; k < range; k++) {
        int s = dlist_find_slot(list + (GLuint)k);
        if (s >= 0) {
            if (g_dl.slots[s].data) {
                g_dl.total_bytes -= g_dl.slots[s].len;
                GlobalFree((HGLOBAL)g_dl.slots[s].data);
            }
            zero_bytes(&g_dl.slots[s], (unsigned)sizeof(g_dl.slots[s]));
        }
    }
}

void APIENTRY glNewList(GLuint list, GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin || g_dl.compiling) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (list == 0u) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (mode != GL_COMPILE && mode != GL_COMPILE_AND_EXECUTE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (g_dl.build_buf) {
        GlobalFree((HGLOBAL)g_dl.build_buf);
        g_dl.build_buf = NULL;
    }
    g_dl.compiling = 1;
    g_dl.exec_also = (mode == GL_COMPILE_AND_EXECUTE) ? 1 : 0;
    g_dl.paused = 0;
    g_dl.build_id = list;
    g_dl.build_len = 0u;
    g_dl.build_cap = 0u;
    g_dl.build_oom = 0;
}

void APIENTRY glEndList(void) {
    G9GlContext *ctx = active_ctx();
    int s;
    unsigned char *final_buf = NULL;
    if (!ctx) return;
    if (ctx->in_begin || !g_dl.compiling) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g_dl.compiling = 0;
    g_dl.exec_also = 0;
    g_dl.paused = 0;

    if (g_dl.build_oom) {
        if (g_dl.build_buf) {
            GlobalFree((HGLOBAL)g_dl.build_buf);
            g_dl.build_buf = NULL;
        }
        g_dl.build_len = g_dl.build_cap = 0u;
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }

    s = dlist_alloc_slot(g_dl.build_id);
    if (s < 0) {
        if (g_dl.build_buf) {
            GlobalFree((HGLOBAL)g_dl.build_buf);
            g_dl.build_buf = NULL;
        }
        g_dl.build_len = g_dl.build_cap = 0u;
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }

    if (g_dl.build_len > 0u) {
        final_buf = (unsigned char *)GlobalAlloc(GMEM_FIXED, (SIZE_T)g_dl.build_len);
        if (!final_buf) {
            GlobalFree((HGLOBAL)g_dl.build_buf);
            g_dl.build_buf = NULL;
            g_dl.build_len = g_dl.build_cap = 0u;
            set_error(ctx, GL_OUT_OF_MEMORY);
            return;
        }
        game_copy_bytes(final_buf, g_dl.build_buf, g_dl.build_len);
    }
    if (g_dl.build_buf) {
        GlobalFree((HGLOBAL)g_dl.build_buf);
        g_dl.build_buf = NULL;
    }
    if (g_dl.slots[s].data) {
        g_dl.total_bytes -= g_dl.slots[s].len;
        GlobalFree((HGLOBAL)g_dl.slots[s].data);
    }
    g_dl.slots[s].data = final_buf;
    g_dl.slots[s].len = g_dl.build_len;
    g_dl.total_bytes += g_dl.build_len;
    g_dl.build_len = g_dl.build_cap = 0u;
}

void APIENTRY glListBase(GLuint base) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_LIST_BASE, base);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    g_dl.list_base = base;
}

void APIENTRY glCallList(GLuint list) {
    G9GlContext *ctx = active_ctx();
    int s;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_CALL_LIST, list);
        if (!dlist_exec_also()) return;
    }
    s = dlist_find_slot(list);
    if (s >= 0)
        dlist_execute_slot(ctx, &g_dl.slots[s]);
}

void APIENTRY glCallLists(GLsizei n, GLenum type, const GLvoid *lists) {
    G9GlContext *ctx = active_ctx();
    GLsizei i;
    if (!ctx) return;
    if (n < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!dlist_valid_call_type(type)) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (n == 0) return;
    if (!lists) { set_error(ctx, GL_INVALID_VALUE); return; }

    if (dlist_compiling()) {
        unsigned char *p = dlist_reserve(G9DL_CALL_LISTS, 4u + (unsigned)n * 4u);
        if (p) {
            ((GLuint *)p)[0] = (GLuint)n;
            for (i = 0; i < n; i++) {
                ((GLint *)p)[1 + i] = dlist_decode_list_offset(type,
                                                               (const unsigned char *)lists,
                                                               (unsigned)i);
            }
        }
        if (!dlist_exec_also()) return;
    }

    for (i = 0; i < n; i++) {
        GLint off = dlist_decode_list_offset(type, (const unsigned char *)lists, (unsigned)i);
        GLuint id = g_dl.list_base + (GLuint)off;
        int s = dlist_find_slot(id);
        if (s >= 0)
            dlist_execute_slot(ctx, &g_dl.slots[s]);
    }
}

static GLuint g_dl_get_list_base(void) {
    return g_dl.list_base;
}

static void g_dl_set_list_base(GLuint base) {
    g_dl.list_base = base;
}

static int dlist_get(GLenum pname, GLfloat *v) {
    switch (pname) {
    case GL_LIST_BASE:        v[0] = (GLfloat)g_dl.list_base; return 1;
    case GL_LIST_INDEX:       v[0] = g_dl.compiling ? (GLfloat)g_dl.build_id : 0.0f; return 1;
    case GL_LIST_MODE:
        v[0] = g_dl.compiling
                   ? (GLfloat)(g_dl.exec_also ? GL_COMPILE_AND_EXECUTE : GL_COMPILE)
                   : 0.0f;
        return 1;
    case GL_MAX_LIST_NESTING: v[0] = (GLfloat)G9DL_MAX_NESTING; return 1;
    default: return 0;
    }
}

#endif /* GLASS9X_GL_DISPLAY_LIST_H */
