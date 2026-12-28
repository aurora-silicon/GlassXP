/* Glass9x G9XGL OpenGL 1.1 game/benchmark extras module (included at END of g9xgl.c).
 *
 * Implements:
 * - Raster position family: glRasterPos{2,3,4}{s,i,f,d}[v] (full MV+Proj transform,
 *   6-plane frustum clipping, viewport/depth-range mapping with clip-space w_c,
 *   eye-space distance, and associated color/texcoord snapshots)
 * - Line stippling: glLineStipple, GL_LINE_STIPPLE enable/query, stipple counter
 *   reset/step API, and G9XGPU-backed stippled line rasterizer
 * - Polygon stippling: glPolygonStipple, glGetPolygonStipple, GL_POLYGON_STIPPLE
 *   enable/query, and G9XGPU-backed scan-converted stippled triangle rasterizer
 * - Server attribute stack: glPushAttrib / glPopAttrib (16-deep) covering all
 *   implemented server state in g9xgl.c + game_extras.h plus optional sibling hooks
 *
 * Freestanding C99 / Win9x i486 / no CRT / no libgcc / one static state struct.
 */
#ifndef GLASS9X_GL_GAME_EXTRAS_H
#define GLASS9X_GL_GAME_EXTRAS_H

#if defined(__GNUC__)
#define G9GAME_UNUSED __attribute__((__unused__))
#else
#define G9GAME_UNUSED
#endif

#define G9GAME_ATTRIB_STACK_MAX 16u

#define G9GAME_EN_CULL          0x01u
#define G9GAME_EN_SCISSOR       0x02u
#define G9GAME_EN_DEPTH         0x04u
#define G9GAME_EN_BLEND         0x08u
#define G9GAME_EN_TEX2D         0x10u
#define G9GAME_EN_LINE_STIPPLE  0x20u
#define G9GAME_EN_POLY_STIPPLE  0x40u

enum {
    G9GAME_STIPPLE_ALL_ONE  = 0,
    G9GAME_STIPPLE_ALL_ZERO = 1,
    G9GAME_STIPPLE_MIXED    = 2
};

typedef struct {
    GLbitfield mask;

    /* GL_CURRENT_BIT */
    float cur_color[4];
    float cur_texcoord[4];
    float cur_index;
    int   cur_edge_flag;
    float raster_pos[4];
    float raster_color[4];
    float raster_texcoord[4];
    float raster_distance;
    float raster_index;
    int   raster_valid;

    /* GL_LINE_BIT */
    int      line_stipple_enabled;
    GLint    line_stipple_factor;
    GLushort line_stipple_pattern;

    /* GL_POLYGON_BIT */
    int    cull_enabled;
    GLenum cull_mode;
    GLenum front_face;
    int    poly_stipple_enabled;

    /* GL_POLYGON_STIPPLE_BIT */
    GLubyte poly_stipple[128];
    int     poly_stipple_class;

    /* GL_LIGHTING_BIT */
    GLenum shade_model;

    /* GL_DEPTH_BUFFER_BIT */
    int    depth_test_enabled;
    GLenum depth_func;
    float  clear_depth;
    int    depth_mask;

    /* GL_VIEWPORT_BIT */
    GLint   vp_x, vp_y;
    GLsizei vp_w, vp_h;
    float   depth_near, depth_far;

    /* GL_TRANSFORM_BIT */
    GLenum matrix_mode;

    /* GL_ENABLE_BIT */
    unsigned enable_bits;

    /* GL_COLOR_BUFFER_BIT */
    int      blend_enabled;
    GLenum   blend_src;
    GLenum   blend_dst;
    float    clear_rgba[4];
    unsigned clear_argb;

    /* GL_TEXTURE_BIT */
    int    tex2d_enabled;
    GLenum tex_env_mode;
    GLuint tex_binding_name;
    GLenum tex_wrap_s;
    GLenum tex_wrap_t;
    GLenum tex_min_filter;
    GLenum tex_mag_filter;

    /* GL_SCISSOR_BIT */
    int     scissor_enabled;
    GLint   sc_x, sc_y;
    GLsizei sc_w, sc_h;
} G9GameAttribEntry;

typedef struct {
    /* Current raster position state (OpenGL 1.1 Section 2.12) */
    float raster_pos[4];
    int   raster_valid;
    float raster_distance;
    float raster_color[4];
    float raster_texcoord[4];
    float raster_index;

    /* Line stipple state (OpenGL 1.1 Section 3.4.2) */
    int      line_stipple_enabled;
    GLint    line_stipple_factor;
    GLushort line_stipple_pattern;
    unsigned line_stipple_counter;

    /* Polygon stipple state (OpenGL 1.1 Section 3.5.2) */
    int     poly_stipple_enabled;
    GLubyte poly_stipple[128];
    int     poly_stipple_class;

    /* Server attribute stack (OpenGL 1.1 Section 6.1.14) */
    G9GameAttribEntry attrib_stack[G9GAME_ATTRIB_STACK_MAX];
    unsigned          attrib_top;
} G9GameState;

/* Single external static state object owned by this module. */
static G9GameState g_game;

/* ---- Freestanding byte & math helpers (zero CRT / zero libgcc) ---- */

static void game_copy_bytes(void *dst, const void *src, unsigned n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    unsigned i;
    for (i = 0u; i < n; i++)
        d[i] = s[i];
}

static void game_fill_bytes(void *dst, unsigned char val, unsigned n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    unsigned i;
    for (i = 0u; i < n; i++)
        d[i] = val;
}

static int game_floor_i(float v) {
    int i = (int)v;
    if ((float)i > v)
        i--;
    return i;
}

static int game_ceil_i(float v) {
    int i = (int)v;
    if ((float)i < v)
        i++;
    return i;
}

static int game_fixed16(float f) {
    return (int)(f * 16.0f + ((f < 0.0f) ? -0.5f : 0.5f));
}

static int game_edge(int ax, int ay, int bx, int by, int px, int py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static int game_exclusive(int ax, int ay, int bx, int by) {
    return (by > ay || (by == ay && bx < ax)) ? 1 : 0;
}

static int game_classify_poly_stipple(const GLubyte pat[128]) {
    unsigned all_or = 0u;
    unsigned all_and = 0xFFu;
    unsigned i;
    for (i = 0u; i < 128u; i++) {
        unsigned b = (unsigned)pat[i];
        all_or |= b;
        all_and &= b;
    }
    if (all_and == 0xFFu)
        return G9GAME_STIPPLE_ALL_ONE;
    if (all_or == 0u)
        return G9GAME_STIPPLE_ALL_ZERO;
    return G9GAME_STIPPLE_MIXED;
}

/* ---- Module lifecycle & state query hooks ---- */

static G9GAME_UNUSED void game_reset(void) {
    zero_bytes(&g_game, (unsigned)sizeof(g_game));

    g_game.raster_pos[0] = 0.0f;
    g_game.raster_pos[1] = 0.0f;
    g_game.raster_pos[2] = 0.0f;
    g_game.raster_pos[3] = 1.0f;
    g_game.raster_valid = 1;
    g_game.raster_distance = 0.0f;
    g_game.raster_color[0] = 1.0f;
    g_game.raster_color[1] = 1.0f;
    g_game.raster_color[2] = 1.0f;
    g_game.raster_color[3] = 1.0f;
    g_game.raster_texcoord[0] = 0.0f;
    g_game.raster_texcoord[1] = 0.0f;
    g_game.raster_texcoord[2] = 0.0f;
    g_game.raster_texcoord[3] = 1.0f;
    g_game.raster_index = 1.0f;

    g_game.line_stipple_enabled = 0;
    g_game.line_stipple_factor = 1;
    g_game.line_stipple_pattern = 0xFFFFu;
    g_game.line_stipple_counter = 0u;

    g_game.poly_stipple_enabled = 0;
    game_fill_bytes(g_game.poly_stipple, 0xFFu, 128u);
    g_game.poly_stipple_class = G9GAME_STIPPLE_ALL_ONE;

    g_game.attrib_top = 0u;
}

static G9GAME_UNUSED int game_get(GLenum pname, GLfloat *values) {
    if (!values)
        return 0;
    switch (pname) {
    case GL_CURRENT_RASTER_POSITION:
        values[0] = g_game.raster_pos[0];
        values[1] = g_game.raster_pos[1];
        values[2] = g_game.raster_pos[2];
        values[3] = g_game.raster_pos[3];
        return 4;
    case GL_CURRENT_RASTER_POSITION_VALID:
        values[0] = g_game.raster_valid ? 1.0f : 0.0f;
        return 1;
    case GL_CURRENT_RASTER_COLOR:
        values[0] = g_game.raster_color[0];
        values[1] = g_game.raster_color[1];
        values[2] = g_game.raster_color[2];
        values[3] = g_game.raster_color[3];
        return 4;
    case GL_CURRENT_RASTER_TEXTURE_COORDS:
        values[0] = g_game.raster_texcoord[0];
        values[1] = g_game.raster_texcoord[1];
        values[2] = g_game.raster_texcoord[2];
        values[3] = g_game.raster_texcoord[3];
        return 4;
    case GL_CURRENT_RASTER_DISTANCE:
        values[0] = g_game.raster_distance;
        return 1;
    case GL_CURRENT_RASTER_INDEX:
        values[0] = g_game.raster_index;
        return 1;
    case GL_LINE_STIPPLE:
        values[0] = g_game.line_stipple_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_LINE_STIPPLE_PATTERN:
        values[0] = (GLfloat)(unsigned)g_game.line_stipple_pattern;
        return 1;
    case GL_LINE_STIPPLE_REPEAT:
        values[0] = (GLfloat)g_game.line_stipple_factor;
        return 1;
    case GL_POLYGON_STIPPLE:
        values[0] = g_game.poly_stipple_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_ATTRIB_STACK_DEPTH:
        values[0] = (GLfloat)g_game.attrib_top;
        return 1;
    case GL_MAX_ATTRIB_STACK_DEPTH:
        values[0] = (GLfloat)G9GAME_ATTRIB_STACK_MAX;
        return 1;
    default:
        return 0;
    }
}

static G9GAME_UNUSED int game_enable(GLenum cap, int enable) {
    if (cap == GL_POLYGON_STIPPLE) {
        g_game.poly_stipple_enabled = enable ? 1 : 0;
        return 1;
    }
    if (cap == GL_LINE_STIPPLE) {
        g_game.line_stipple_enabled = enable ? 1 : 0;
        return 1;
    }
    return 0;
}

static G9GAME_UNUSED int game_is_enabled(GLenum cap, int *out_enabled) {
    if (cap == GL_POLYGON_STIPPLE) {
        if (out_enabled)
            *out_enabled = g_game.poly_stipple_enabled ? 1 : 0;
        return 1;
    }
    if (cap == GL_LINE_STIPPLE) {
        if (out_enabled)
            *out_enabled = g_game.line_stipple_enabled ? 1 : 0;
        return 1;
    }
    return 0;
}

/* ---- Internal raster position helpers for sibling pixel/bitmap modules ---- */

static G9GAME_UNUSED int game_get_raster_pos(float *x, float *y, float *z, float *w) {
    if (x) *x = g_game.raster_pos[0];
    if (y) *y = g_game.raster_pos[1];
    if (z) *z = g_game.raster_pos[2];
    if (w) *w = g_game.raster_pos[3];
    return g_game.raster_valid;
}

static G9GAME_UNUSED void game_get_raster_color(float rgba[4]) {
    if (!rgba)
        return;
    rgba[0] = g_game.raster_color[0];
    rgba[1] = g_game.raster_color[1];
    rgba[2] = g_game.raster_color[2];
    rgba[3] = g_game.raster_color[3];
}

static G9GAME_UNUSED void game_get_raster_texcoord(float st[4]) {
    if (!st)
        return;
    st[0] = g_game.raster_texcoord[0];
    st[1] = g_game.raster_texcoord[1];
    st[2] = g_game.raster_texcoord[2];
    st[3] = g_game.raster_texcoord[3];
}

static G9GAME_UNUSED void game_advance_raster_pos(float dx, float dy) {
    if (!g_game.raster_valid)
        return;
    if (is_finite_f(dx))
        g_game.raster_pos[0] += dx;
    if (is_finite_f(dy))
        g_game.raster_pos[1] += dy;
}

/* =========================================================================
 * OpenGL 1.1 Raster Position Family (glRasterPos{2,3,4}{s,i,f,d}[v])
 * ========================================================================= */

static void game_raster_pos_4f(float x, float y, float z, float w) {
    G9GlContext *ctx = active_ctx();
    const float *mv;
    const float *pr;
    float xe, ye, ze, we;
    float xc, yc, zc, wc;
    float inv_w, x_ndc, y_ndc, z_ndc;
    float dist;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_RASTER_POS4F, x, y, z, w);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    if (!is_finite_f(x) || !is_finite_f(y) || !is_finite_f(z) || !is_finite_f(w)) {
        g_game.raster_valid = 0;
        return;
    }

    mv = ctx->mv_stack[ctx->mv_top];
    xe = mv[0] * x + mv[4] * y + mv[8]  * z + mv[12] * w;
    ye = mv[1] * x + mv[5] * y + mv[9]  * z + mv[13] * w;
    ze = mv[2] * x + mv[6] * y + mv[10] * z + mv[14] * w;
    we = mv[3] * x + mv[7] * y + mv[11] * z + mv[15] * w;

    if (!is_finite_f(xe) || !is_finite_f(ye) || !is_finite_f(ze) || !is_finite_f(we)) {
        g_game.raster_valid = 0;
        return;
    }

#ifdef G9GL_EXTRA_RASTER_CLIP
    if (!G9GL_EXTRA_RASTER_CLIP(xe, ye, ze, we)) {
        g_game.raster_valid = 0;
        return;
    }
#endif

    pr = ctx->proj_stack[ctx->proj_top];
    xc = pr[0] * xe + pr[4] * ye + pr[8]  * ze + pr[12] * we;
    yc = pr[1] * xe + pr[5] * ye + pr[9]  * ze + pr[13] * we;
    zc = pr[2] * xe + pr[6] * ye + pr[10] * ze + pr[14] * we;
    wc = pr[3] * xe + pr[7] * ye + pr[11] * ze + pr[15] * we;

    if (!is_finite_f(xc) || !is_finite_f(yc) || !is_finite_f(zc) || !is_finite_f(wc) ||
        !(wc > 1.0e-30f) ||
        xc < -wc || xc > wc ||
        yc < -wc || yc > wc ||
        zc < -wc || zc > wc) {
        g_game.raster_valid = 0;
        return;
    }

    inv_w = 1.0f / wc;
    x_ndc = xc * inv_w;
    y_ndc = yc * inv_w;
    z_ndc = zc * inv_w;

    g_game.raster_pos[0] = (float)ctx->vp_x + (x_ndc + 1.0f) * 0.5f * (float)ctx->vp_w;
    g_game.raster_pos[1] = (float)ctx->vp_y + (y_ndc + 1.0f) * 0.5f * (float)ctx->vp_h;
    g_game.raster_pos[2] = clamp01f(ctx->depth_near +
                                    (z_ndc + 1.0f) * 0.5f * (ctx->depth_far - ctx->depth_near));
    g_game.raster_pos[3] = wc;
    g_game.raster_valid = 1;

    dist = g9_sqrtf(xe * xe + ye * ye + ze * ze);
    if (we != 1.0f) {
        float awe = (we < 0.0f) ? -we : we;
        dist = (awe > 1.0e-30f) ? (dist / awe) : 0.0f;
    }
    g_game.raster_distance = is_finite_f(dist) ? dist : 0.0f;

#ifdef G9GL_EXTRA_RASTER_COLOR
    G9GL_EXTRA_RASTER_COLOR(xe, ye, ze, we, g_game.raster_color);
    g_game.raster_color[0] = clamp01f(g_game.raster_color[0]);
    g_game.raster_color[1] = clamp01f(g_game.raster_color[1]);
    g_game.raster_color[2] = clamp01f(g_game.raster_color[2]);
    g_game.raster_color[3] = clamp01f(g_game.raster_color[3]);
#else
    g_game.raster_color[0] = clamp01f(ctx->cur_color[0]);
    g_game.raster_color[1] = clamp01f(ctx->cur_color[1]);
    g_game.raster_color[2] = clamp01f(ctx->cur_color[2]);
    g_game.raster_color[3] = clamp01f(ctx->cur_color[3]);
#endif

    {
        float obj[4], eye[4], tc[4];
        obj[0] = x; obj[1] = y; obj[2] = z; obj[3] = w;
        eye[0] = xe; eye[1] = ye; eye[2] = ze; eye[3] = we;
        compute_vertex_texcoord(ctx, obj, eye, tc);
        g_game.raster_texcoord[0] = tc[0];
        g_game.raster_texcoord[1] = tc[1];
        g_game.raster_texcoord[2] = tc[2];
        g_game.raster_texcoord[3] = tc[3];
    }
    g_game.raster_index = ctx->cur_index;
}

static int game_check_raster_vec(const void *v) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return 0;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }
    if (!v) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    return 1;
}

void APIENTRY glRasterPos2d(GLdouble x, GLdouble y) {
    game_raster_pos_4f((float)x, (float)y, 0.0f, 1.0f);
}

void APIENTRY glRasterPos2dv(const GLdouble *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], 0.0f, 1.0f);
}

void APIENTRY glRasterPos2f(GLfloat x, GLfloat y) {
    game_raster_pos_4f(x, y, 0.0f, 1.0f);
}

void APIENTRY glRasterPos2fv(const GLfloat *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f(v[0], v[1], 0.0f, 1.0f);
}

void APIENTRY glRasterPos2i(GLint x, GLint y) {
    game_raster_pos_4f((float)x, (float)y, 0.0f, 1.0f);
}

void APIENTRY glRasterPos2iv(const GLint *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], 0.0f, 1.0f);
}

void APIENTRY glRasterPos2s(GLshort x, GLshort y) {
    game_raster_pos_4f((float)x, (float)y, 0.0f, 1.0f);
}

void APIENTRY glRasterPos2sv(const GLshort *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], 0.0f, 1.0f);
}

void APIENTRY glRasterPos3d(GLdouble x, GLdouble y, GLdouble z) {
    game_raster_pos_4f((float)x, (float)y, (float)z, 1.0f);
}

void APIENTRY glRasterPos3dv(const GLdouble *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], 1.0f);
}

void APIENTRY glRasterPos3f(GLfloat x, GLfloat y, GLfloat z) {
    game_raster_pos_4f(x, y, z, 1.0f);
}

void APIENTRY glRasterPos3fv(const GLfloat *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f(v[0], v[1], v[2], 1.0f);
}

void APIENTRY glRasterPos3i(GLint x, GLint y, GLint z) {
    game_raster_pos_4f((float)x, (float)y, (float)z, 1.0f);
}

void APIENTRY glRasterPos3iv(const GLint *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], 1.0f);
}

void APIENTRY glRasterPos3s(GLshort x, GLshort y, GLshort z) {
    game_raster_pos_4f((float)x, (float)y, (float)z, 1.0f);
}

void APIENTRY glRasterPos3sv(const GLshort *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], 1.0f);
}

void APIENTRY glRasterPos4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w) {
    game_raster_pos_4f((float)x, (float)y, (float)z, (float)w);
}

void APIENTRY glRasterPos4dv(const GLdouble *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
}

void APIENTRY glRasterPos4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    game_raster_pos_4f(x, y, z, w);
}

void APIENTRY glRasterPos4fv(const GLfloat *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f(v[0], v[1], v[2], v[3]);
}

void APIENTRY glRasterPos4i(GLint x, GLint y, GLint z, GLint w) {
    game_raster_pos_4f((float)x, (float)y, (float)z, (float)w);
}

void APIENTRY glRasterPos4iv(const GLint *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
}

void APIENTRY glRasterPos4s(GLshort x, GLshort y, GLshort z, GLshort w) {
    game_raster_pos_4f((float)x, (float)y, (float)z, (float)w);
}

void APIENTRY glRasterPos4sv(const GLshort *v) {
    if (game_check_raster_vec(v))
        game_raster_pos_4f((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
}

/* =========================================================================
 * Low-Level G9XGPU Pixel / Horizontal-Run / Rect Emitters for Stippling
 * ========================================================================= */

static int game_emit_single_pixel(G9GlContext *ctx, int x, int y,
                                  float z, unsigned argb,
                                  float u, float v, unsigned flags) {
    float cz = clamp01f(z);
    float x0 = (float)x + 0.25f;
    float x1 = (float)x + 0.75f;
    float xm = (float)x + 0.5f;
    float y0 = (float)y + 0.25f;
    float y1 = (float)y + 0.75f;

    if (flags == 0u) {
        G9Vertex tri[3];
        tri[0].x = x0; tri[0].y = y0; tri[0].z = cz; tri[0].argb = argb;
        tri[1].x = x1; tri[1].y = y0; tri[1].z = cz; tri[1].argb = argb;
        tri[2].x = xm; tri[2].y = y1; tri[2].z = cz; tri[2].argb = argb;
        if (!g9_triangle(tri)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    } else {
        G9VertexEx tri[3];
        if ((flags & (G9_TEX | G9_REPLACE)) == (G9_TEX | G9_REPLACE))
            apply_tex_replace_semantics(active_tex_obj(ctx), &flags, &argb, 1u);
        tri[0].x = x0; tri[0].y = y0; tri[0].z = cz; tri[0].argb = argb; tri[0].u = u; tri[0].v = v;
        tri[1].x = x1; tri[1].y = y0; tri[1].z = cz; tri[1].argb = argb; tri[1].u = u; tri[1].v = v;
        tri[2].x = xm; tri[2].y = y1; tri[2].z = cz; tri[2].argb = argb; tri[2].u = u; tri[2].v = v;
        if ((flags & G9_TEX) != 0u) {
            normalize_tri_uv_axis(&tri[0].u, &tri[1].u, &tri[2].u,
                                  (flags & G9_REPEAT_U) != 0u);
            normalize_tri_uv_axis(&tri[0].v, &tri[1].v, &tri[2].v,
                                  (flags & G9_REPEAT_V) != 0u);
        }
        if (!g9_triangle_ex(tri, flags)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    }
    return 1;
}

static int game_emit_hrun_quad(G9GlContext *ctx, int x0, int x1, int y,
                               float zL, float zR,
                               unsigned argbL, unsigned argbR,
                               float uL, float uR, float vL, float vR,
                               unsigned flags) {
    float xL = (float)x0 + 0.25f;
    float xR = (float)x1 - 0.25f;
    float yT = (float)y + 0.25f;
    float yB = (float)y + 0.75f;
    float czL = clamp01f(zL);
    float czR = clamp01f(zR);

    if (flags == 0u) {
        G9Vertex t1[3], t2[3];
        t1[0].x = xL; t1[0].y = yT; t1[0].z = czL; t1[0].argb = argbL;
        t1[1].x = xR; t1[1].y = yT; t1[1].z = czR; t1[1].argb = argbR;
        t1[2].x = xR; t1[2].y = yB; t1[2].z = czR; t1[2].argb = argbR;

        t2[0].x = xL; t2[0].y = yT; t2[0].z = czL; t2[0].argb = argbL;
        t2[1].x = xR; t2[1].y = yB; t2[1].z = czR; t2[1].argb = argbR;
        t2[2].x = xL; t2[2].y = yB; t2[2].z = czL; t2[2].argb = argbL;

        if (!g9_triangle(t1) || !g9_triangle(t2)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    } else {
        G9VertexEx t1[3], t2[3];
        if ((flags & (G9_TEX | G9_REPLACE)) == (G9_TEX | G9_REPLACE)) {
            unsigned cols[2] = { argbL, argbR };
            apply_tex_replace_semantics(active_tex_obj(ctx), &flags, cols, 2u);
            argbL = cols[0];
            argbR = cols[1];
        }
        t1[0].x = xL; t1[0].y = yT; t1[0].z = czL; t1[0].argb = argbL; t1[0].u = uL; t1[0].v = vL;
        t1[1].x = xR; t1[1].y = yT; t1[1].z = czR; t1[1].argb = argbR; t1[1].u = uR; t1[1].v = vR;
        t1[2].x = xR; t1[2].y = yB; t1[2].z = czR; t1[2].argb = argbR; t1[2].u = uR; t1[2].v = vR;

        t2[0].x = xL; t2[0].y = yT; t2[0].z = czL; t2[0].argb = argbL; t2[0].u = uL; t2[0].v = vL;
        t2[1].x = xR; t2[1].y = yB; t2[1].z = czR; t2[1].argb = argbR; t2[1].u = uR; t2[1].v = vR;
        t2[2].x = xL; t2[2].y = yB; t2[2].z = czL; t2[2].argb = argbL; t2[2].u = uL; t2[2].v = vL;

        if ((flags & G9_TEX) != 0u) {
            normalize_tri_uv_axis(&t1[0].u, &t1[1].u, &t1[2].u,
                                  (flags & G9_REPEAT_U) != 0u);
            normalize_tri_uv_axis(&t1[0].v, &t1[1].v, &t1[2].v,
                                  (flags & G9_REPEAT_V) != 0u);
            normalize_tri_uv_axis(&t2[0].u, &t2[1].u, &t2[2].u,
                                  (flags & G9_REPEAT_U) != 0u);
            normalize_tri_uv_axis(&t2[0].v, &t2[1].v, &t2[2].v,
                                  (flags & G9_REPEAT_V) != 0u);
        }
        if (!g9_triangle_ex(t1, flags) || !g9_triangle_ex(t2, flags)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    }
    return 1;
}

static G9GAME_UNUSED int game_emit_solid_rect(G9GlContext *ctx,
                                              float xL, float yT,
                                              float xR, float yB,
                                              float z, unsigned argb,
                                              float u, float v,
                                              unsigned flags) {
    float cz = clamp01f(z);
    if (flags == 0u) {
        G9Vertex t1[3], t2[3];
        t1[0].x = xL; t1[0].y = yT; t1[0].z = cz; t1[0].argb = argb;
        t1[1].x = xR; t1[1].y = yT; t1[1].z = cz; t1[1].argb = argb;
        t1[2].x = xR; t1[2].y = yB; t1[2].z = cz; t1[2].argb = argb;

        t2[0].x = xL; t2[0].y = yT; t2[0].z = cz; t2[0].argb = argb;
        t2[1].x = xR; t2[1].y = yB; t2[1].z = cz; t2[1].argb = argb;
        t2[2].x = xL; t2[2].y = yB; t2[2].z = cz; t2[2].argb = argb;

        if (!g9_triangle(t1) || !g9_triangle(t2)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    } else {
        G9VertexEx t1[3], t2[3];
        if ((flags & (G9_TEX | G9_REPLACE)) == (G9_TEX | G9_REPLACE))
            apply_tex_replace_semantics(active_tex_obj(ctx), &flags, &argb, 1u);
        t1[0].x = xL; t1[0].y = yT; t1[0].z = cz; t1[0].argb = argb; t1[0].u = u; t1[0].v = v;
        t1[1].x = xR; t1[1].y = yT; t1[1].z = cz; t1[1].argb = argb; t1[1].u = u; t1[1].v = v;
        t1[2].x = xR; t1[2].y = yB; t1[2].z = cz; t1[2].argb = argb; t1[2].u = u; t1[2].v = v;

        t2[0].x = xL; t2[0].y = yT; t2[0].z = cz; t2[0].argb = argb; t2[0].u = u; t2[0].v = v;
        t2[1].x = xR; t2[1].y = yB; t2[1].z = cz; t2[1].argb = argb; t2[1].u = u; t2[1].v = v;
        t2[2].x = xL; t2[2].y = yB; t2[2].z = cz; t2[2].argb = argb; t2[2].u = u; t2[2].v = v;

        if ((flags & G9_TEX) != 0u) {
            normalize_tri_uv_axis(&t1[0].u, &t1[1].u, &t1[2].u,
                                  (flags & G9_REPEAT_U) != 0u);
            normalize_tri_uv_axis(&t1[0].v, &t1[1].v, &t1[2].v,
                                  (flags & G9_REPEAT_V) != 0u);
            normalize_tri_uv_axis(&t2[0].u, &t2[1].u, &t2[2].u,
                                  (flags & G9_REPEAT_U) != 0u);
            normalize_tri_uv_axis(&t2[0].v, &t2[1].v, &t2[2].v,
                                  (flags & G9_REPEAT_V) != 0u);
        }
        if (!g9_triangle_ex(t1, flags) || !g9_triangle_ex(t2, flags)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        }
    }
    return 1;
}

/* =========================================================================
 * OpenGL 1.1 Line Stippling (glLineStipple + Stippled Line Rasterizer)
 * ========================================================================= */

void APIENTRY glLineStipple(GLint factor, GLushort pattern) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_LINE_STIPPLE, (GLuint)factor, (GLuint)pattern);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (factor < 1)
        factor = 1;
    else if (factor > 256)
        factor = 256;
    g_game.line_stipple_factor = factor;
    g_game.line_stipple_pattern = pattern;
}

static G9GAME_UNUSED void game_line_stipple_reset(void) {
    g_game.line_stipple_counter = 0u;
}

static G9GAME_UNUSED int game_line_stipple_active(void) {
    return (g_game.line_stipple_enabled && g_game.line_stipple_pattern != 0xFFFFu) ? 1 : 0;
}

static G9GAME_UNUSED int game_line_stipple_step(void) {
    unsigned factor, period, bit;
    int keep;

    if (!g_game.line_stipple_enabled)
        return 1;

    factor = (g_game.line_stipple_factor >= 1) ? (unsigned)g_game.line_stipple_factor : 1u;
    period = factor * 16u;
    if (g_game.line_stipple_counter >= period)
        g_game.line_stipple_counter %= period;
    bit = (g_game.line_stipple_counter / factor) & 15u;
    keep = (((unsigned)g_game.line_stipple_pattern >> bit) & 1u) ? 1 : 0;
    g_game.line_stipple_counter++;
    if (g_game.line_stipple_counter >= period)
        g_game.line_stipple_counter = 0u;
    return keep;
}

static G9GAME_UNUSED void game_draw_stippled_line(G9GlContext *ctx,
                                                  const ScreenVert *v0,
                                                  const ScreenVert *v1,
                                                  float line_width,
                                                  unsigned flags,
                                                  unsigned flat_argb) {
    float cx0 = 0.0f, cy0 = 0.0f, cx1 = 0.0f, cy1 = 0.0f;
    float fb_h, y0_gl, y1_gl, dx, dy_gl, adx, ady;
    int clip_ok, lw;

    if (!ctx || !v0 || !v1)
        return;
    if (!is_finite_f(v0->x) || !is_finite_f(v0->y) || !is_finite_f(v0->z) ||
        !is_finite_f(v1->x) || !is_finite_f(v1->y) || !is_finite_f(v1->z))
        return;

    if ((flags & G9_TEX) != 0u) {
        if (!is_finite_f(v0->u) || !is_finite_f(v0->v) ||
            !is_finite_f(v1->u) || !is_finite_f(v1->v))
            return;
        if (!sync_level(ctx, active_tex_obj(ctx), 0u, active_tex_is_1d(ctx))) {
            set_error(ctx, GL_INVALID_OPERATION);
            return;
        }
    }

    clip_ok = compute_clip_box_g9(ctx, &cx0, &cy0, &cx1, &cy1);
    fb_h = (float)ctx->fb_height;
    y0_gl = fb_h - v0->y;
    y1_gl = fb_h - v1->y;
    dx = v1->x - v0->x;
    dy_gl = y1_gl - y0_gl;
    adx = (dx < 0.0f) ? -dx : dx;
    ady = (dy_gl < 0.0f) ? -dy_gl : dy_gl;

    if (!(adx > 0.0f || ady > 0.0f))
        return;
    if (adx > 8192.0f || ady > 8192.0f)
        return;

    lw = (line_width > 1.0f) ? (int)(line_width + 0.5f) : 1;
    if (lw > (int)G9GL_MAX_W)
        lw = (int)G9GL_MAX_W;

    if (adx >= ady) {
        int step = (dx > 0.0f) ? 1 : -1;
        int ix_start = (step > 0) ? game_ceil_i(v0->x - 0.5f) : game_floor_i(v0->x - 0.5f);
        int ix_stop  = (step > 0) ? game_ceil_i(v1->x - 0.5f) : game_floor_i(v1->x - 0.5f);
        int ix;

        for (ix = ix_start; (step > 0) ? (ix < ix_stop) : (ix > ix_stop); ix += step) {
            float t, y_at_gl, z, u, v;
            unsigned argb;
            int iy_gl, iy_g9;

            if (!game_line_stipple_step())
                continue;
            if (!clip_ok)
                continue;

            t = clamp01f(((float)ix + 0.5f - v0->x) / dx);
            y_at_gl = y0_gl + t * dy_gl;
            iy_gl = game_floor_i(y_at_gl);
            iy_g9 = (int)ctx->fb_height - 1 - iy_gl;

            z = clamp01f(v0->z + (v1->z - v0->z) * t);
            u = ((flags & G9_TEX) != 0u) ? (v0->u + (v1->u - v0->u) * t) : 0.0f;
            v = ((flags & G9_TEX) != 0u)
                    ? (active_tex_is_1d(ctx) ? 0.5f : (v0->v + (v1->v - v0->v) * t))
                    : 0.0f;
            if (ctx->shade_model == GL_FLAT) {
                argb = flat_argb;
            } else {
                float r = v0->r + (v1->r - v0->r) * t;
                float g = v0->g + (v1->g - v0->g) * t;
                float b = v0->b + (v1->b - v0->b) * t;
                float a = v0->a + (v1->a - v0->a) * t;
                argb = (flags == 0u) ? pack_argb(r, g, b) : pack_argba(r, g, b, a);
            }

            if ((float)ix + 0.5f < cx0 || (float)ix + 0.5f > cx1)
                continue;

            if (lw == 1) {
                if ((float)iy_g9 + 0.5f < cy0 || (float)iy_g9 + 0.5f > cy1)
                    continue;
                if (!game_emit_single_pixel(ctx, ix, iy_g9, z, argb, u, v, flags))
                    return;
            } else {
                int half = lw / 2;
                int gl_lo = ((lw & 1) != 0) ? (iy_gl - half) : (game_floor_i(y_at_gl + 0.5f) - half);
                int gl_hi = gl_lo + lw - 1;
                int g9_top = (int)ctx->fb_height - 1 - gl_hi;
                int g9_bot = (int)ctx->fb_height - 1 - gl_lo;
                int c_top = game_ceil_i(cy0 - 0.5f);
                int c_bot = game_floor_i(cy1 - 0.5f);
                if (g9_top < c_top) g9_top = c_top;
                if (g9_bot > c_bot) g9_bot = c_bot;
                if (g9_top <= g9_bot) {
                    if (!game_emit_solid_rect(ctx,
                                              (float)ix + 0.25f, (float)g9_top + 0.25f,
                                              (float)ix + 0.75f, (float)g9_bot + 0.75f,
                                              z, argb, u, v, flags))
                        return;
                }
            }
        }
    } else {
        int step = (dy_gl > 0.0f) ? 1 : -1;
        int iy_start = (step > 0) ? game_ceil_i(y0_gl - 0.5f) : game_floor_i(y0_gl - 0.5f);
        int iy_stop  = (step > 0) ? game_ceil_i(y1_gl - 0.5f) : game_floor_i(y1_gl - 0.5f);
        int iy_gl;

        for (iy_gl = iy_start; (step > 0) ? (iy_gl < iy_stop) : (iy_gl > iy_stop); iy_gl += step) {
            float t, x_at, z, u, v;
            unsigned argb;
            int ix, iy_g9;

            if (!game_line_stipple_step())
                continue;
            if (!clip_ok)
                continue;

            t = clamp01f(((float)iy_gl + 0.5f - y0_gl) / dy_gl);
            x_at = v0->x + t * dx;
            ix = game_floor_i(x_at);
            iy_g9 = (int)ctx->fb_height - 1 - iy_gl;

            z = clamp01f(v0->z + (v1->z - v0->z) * t);
            u = ((flags & G9_TEX) != 0u) ? (v0->u + (v1->u - v0->u) * t) : 0.0f;
            v = ((flags & G9_TEX) != 0u)
                    ? (active_tex_is_1d(ctx) ? 0.5f : (v0->v + (v1->v - v0->v) * t))
                    : 0.0f;
            if (ctx->shade_model == GL_FLAT) {
                argb = flat_argb;
            } else {
                float r = v0->r + (v1->r - v0->r) * t;
                float g = v0->g + (v1->g - v0->g) * t;
                float b = v0->b + (v1->b - v0->b) * t;
                float a = v0->a + (v1->a - v0->a) * t;
                argb = (flags == 0u) ? pack_argb(r, g, b) : pack_argba(r, g, b, a);
            }

            if ((float)iy_g9 + 0.5f < cy0 || (float)iy_g9 + 0.5f > cy1)
                continue;

            if (lw == 1) {
                if ((float)ix + 0.5f < cx0 || (float)ix + 0.5f > cx1)
                    continue;
                if (!game_emit_single_pixel(ctx, ix, iy_g9, z, argb, u, v, flags))
                    return;
            } else {
                int half = lw / 2;
                int x_lo = ((lw & 1) != 0) ? (ix - half) : (game_floor_i(x_at + 0.5f) - half);
                int x_hi = x_lo + lw - 1;
                int c_lo = game_ceil_i(cx0 - 0.5f);
                int c_hi = game_floor_i(cx1 - 0.5f);
                if (x_lo < c_lo) x_lo = c_lo;
                if (x_hi > c_hi) x_hi = c_hi;
                if (x_lo <= x_hi) {
                    if (!game_emit_solid_rect(ctx,
                                              (float)x_lo + 0.25f, (float)iy_g9 + 0.25f,
                                              (float)x_hi + 0.75f, (float)iy_g9 + 0.75f,
                                              z, argb, u, v, flags))
                        return;
                }
            }
        }
    }
}

/* =========================================================================
 * OpenGL 1.1 Polygon Stippling (glPolygonStipple, glGetPolygonStipple,
 * and Genuine Scan-Converted Stippled Triangle Rasterizer)
 * ========================================================================= */

void APIENTRY glPolygonStipple(const GLubyte *mask) {
    G9GlContext *ctx = active_ctx();
    unsigned stride, row, col;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_poly_stipple(ctx, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!mask) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    stride = px_row_stride_bytes(&ctx->unpack, 32u, 1u, 0u);
    if (px_store_is_default(&ctx->unpack)) {
        for (row = 0u; row < 32u; row++) {
            const GLubyte *src = mask + row * stride;
            GLubyte *dst = g_game.poly_stipple + row * 4u;
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = src[3];
        }
    } else {
        zero_bytes(g_game.poly_stipple, 128u);
        for (row = 0u; row < 32u; row++) {
            const GLubyte *src = mask + ((unsigned)ctx->unpack.skip_rows + row) * stride;
            for (col = 0u; col < 32u; col++) {
                unsigned sc = (unsigned)ctx->unpack.skip_pixels + col;
                unsigned bit = ctx->unpack.lsb_first ? (sc & 7u) : (7u - (sc & 7u));
                if (((unsigned)src[sc >> 3] >> bit) & 1u)
                    g_game.poly_stipple[row * 4u + (col >> 3)] |= (GLubyte)(0x80u >> (col & 7u));
            }
        }
    }
    g_game.poly_stipple_class = game_classify_poly_stipple(g_game.poly_stipple);
}

void APIENTRY glGetPolygonStipple(GLubyte *mask) {
    G9GlContext *ctx = active_ctx();
    unsigned stride, row, col;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!mask) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    stride = px_row_stride_bytes(&ctx->pack, 32u, 1u, 0u);
    if (px_store_is_default(&ctx->pack)) {
        for (row = 0u; row < 32u; row++) {
            const GLubyte *src = g_game.poly_stipple + row * 4u;
            GLubyte *dst = mask + row * stride;
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = src[3];
        }
    } else {
        for (row = 0u; row < 32u; row++) {
            GLubyte *dst = mask + ((unsigned)ctx->pack.skip_rows + row) * stride;
            for (col = 0u; col < 32u; col++) {
                unsigned dc = (unsigned)ctx->pack.skip_pixels + col;
                unsigned bit = ctx->pack.lsb_first ? (dc & 7u) : (7u - (dc & 7u));
                unsigned on = ((unsigned)g_game.poly_stipple[row * 4u + (col >> 3)] >> (7u - (col & 7u))) & 1u;
                if (on)
                    dst[dc >> 3] |= (GLubyte)(1u << bit);
                else
                    dst[dc >> 3] &= (GLubyte)~(1u << bit);
            }
        }
    }
}

static G9GAME_UNUSED int game_poly_stipple_active(void) {
    return (g_game.poly_stipple_enabled &&
            g_game.poly_stipple_class != G9GAME_STIPPLE_ALL_ONE) ? 1 : 0;
}

static G9GAME_UNUSED int game_poly_stipple_test(int x_gl, int y_gl) {
    unsigned row, col, byte_val;
    if (!g_game.poly_stipple_enabled ||
        g_game.poly_stipple_class == G9GAME_STIPPLE_ALL_ONE)
        return 1;
    if (g_game.poly_stipple_class == G9GAME_STIPPLE_ALL_ZERO)
        return 0;
    row = (unsigned)y_gl & 31u;
    col = (unsigned)x_gl & 31u;
    byte_val = (unsigned)g_game.poly_stipple[row * 4u + (col >> 3)];
    return (int)((byte_val >> (7u - (col & 7u))) & 1u);
}

typedef struct {
    int vx[3], vy[3];
    int area;
    double inv_area;
    float z[3];
    float r[3], g[3], b[3], a[3];
    float u[3], v[3];
    unsigned uq[3], vq[3];
    unsigned flags;
    unsigned flat_argb;
    int is_flat;
    int is_tex;
    int tex_varying;
} G9GameTriEval;

static void game_eval_tri_at(const G9GameTriEval *te, int fx, int fy,
                             float *out_z, unsigned *out_argb,
                             float *out_u, float *out_v) {
    int ea = game_edge(te->vx[1], te->vy[1], te->vx[2], te->vy[2], fx, fy);
    int eb = game_edge(te->vx[2], te->vy[2], te->vx[0], te->vy[0], fx, fy);
    int ec = te->area - ea - eb;
    double w0 = (double)ea * te->inv_area;
    double w1 = (double)eb * te->inv_area;
    double w2 = (double)ec * te->inv_area;

    *out_z = clamp01f((float)(w0 * (double)te->z[0] +
                              w1 * (double)te->z[1] +
                              w2 * (double)te->z[2]));
    if (te->is_flat) {
        *out_argb = te->flat_argb;
    } else {
        float cr = (float)(w0 * (double)te->r[0] + w1 * (double)te->r[1] + w2 * (double)te->r[2]);
        float cg = (float)(w0 * (double)te->g[0] + w1 * (double)te->g[1] + w2 * (double)te->g[2]);
        float cb = (float)(w0 * (double)te->b[0] + w1 * (double)te->b[1] + w2 * (double)te->b[2]);
        float ca = (float)(w0 * (double)te->a[0] + w1 * (double)te->a[1] + w2 * (double)te->a[2]);
        *out_argb = (te->flags == 0u) ? pack_argb(cr, cg, cb) : pack_argba(cr, cg, cb, ca);
    }

    if (te->is_tex) {
        /* Match raster.h integer quantized UV interpolation bit-for-bit. */
        double du = w0 * (double)te->uq[0] + w1 * (double)te->uq[1] + w2 * (double)te->uq[2];
        double dv = w0 * (double)te->vq[0] + w1 * (double)te->vq[1] + w2 * (double)te->vq[2];
        *out_u = (float)((du - 32768.0) * (1.0 / 1024.0));
        *out_v = (float)((dv - 32768.0) * (1.0 / 1024.0));
    } else {
        *out_u = 0.0f;
        *out_v = 0.0f;
    }
}

static int game_point_inside_bary(const G9GameTriEval *te, int fx, int fy) {
    int ea = game_edge(te->vx[1], te->vy[1], te->vx[2], te->vy[2], fx, fy);
    int eb = game_edge(te->vx[2], te->vy[2], te->vx[0], te->vy[0], fx, fy);
    int ec = te->area - ea - eb;
    return (ea >= 0 && eb >= 0 && ec >= 0) ? 1 : 0;
}

static int game_emit_stipple_run(G9GlContext *ctx, const G9GameTriEval *te,
                                 int y, int run_start, int run_end) {
    int py = y * 16 + 8;

    /* For textured triangles with varying UVs, emit pixel-exact single-pixel
     * primitives so G9Sample texel boundaries match raster.h bit-for-bit. */
    if (te->tex_varying) {
        int x;
        for (x = run_start; x < run_end; x++) {
            float z, u, v;
            unsigned argb;
            game_eval_tri_at(te, x * 16 + 8, py, &z, &argb, &u, &v);
            if (!game_emit_single_pixel(ctx, x, y, z, argb, u, v, te->flags))
                return 0;
        }
        return 1;
    }

    if (run_end - run_start == 1) {
        float z, u, v;
        unsigned argb;
        game_eval_tri_at(te, run_start * 16 + 8, py, &z, &argb, &u, &v);
        return game_emit_single_pixel(ctx, run_start, y, z, argb, u, v, te->flags);
    }

    /* Peel boundary pixels if quad endpoints (x0+0.25 or x1-0.25) lie outside
     * the triangle so attributes never extrapolate out of [0,1] / [-32,32]. */
    if (!game_point_inside_bary(te, run_start * 16 + 4, py)) {
        float z, u, v;
        unsigned argb;
        game_eval_tri_at(te, run_start * 16 + 8, py, &z, &argb, &u, &v);
        if (!game_emit_single_pixel(ctx, run_start, y, z, argb, u, v, te->flags))
            return 0;
        run_start++;
    }
    if (run_end - run_start >= 2 &&
        !game_point_inside_bary(te, run_end * 16 - 4, py)) {
        float z, u, v;
        unsigned argb;
        int last = run_end - 1;
        game_eval_tri_at(te, last * 16 + 8, py, &z, &argb, &u, &v);
        if (!game_emit_single_pixel(ctx, last, y, z, argb, u, v, te->flags))
            return 0;
        run_end--;
    }

    if (run_end <= run_start)
        return 1;
    if (run_end - run_start == 1) {
        float z, u, v;
        unsigned argb;
        game_eval_tri_at(te, run_start * 16 + 8, py, &z, &argb, &u, &v);
        return game_emit_single_pixel(ctx, run_start, y, z, argb, u, v, te->flags);
    }

    {
        float zL, zR, uL, uR, vL, vR;
        unsigned argbL, argbR;
        game_eval_tri_at(te, run_start * 16 + 4, py, &zL, &argbL, &uL, &vL);
        game_eval_tri_at(te, run_end * 16 - 4, py, &zR, &argbR, &uR, &vR);
        return game_emit_hrun_quad(ctx, run_start, run_end, y,
                                   zL, zR, argbL, argbR,
                                   uL, uR, vL, vR, te->flags);
    }
}

static G9GAME_UNUSED int game_submit_stippled_triangle(G9GlContext *ctx,
                                                       const ScreenVert *sv0,
                                                       const ScreenVert *sv1,
                                                       const ScreenVert *sv2,
                                                       float cx0, float cy0,
                                                       float cx1, float cy1,
                                                       unsigned flags,
                                                       unsigned flat_argb) {
    G9GameTriEval te;
    const ScreenVert *sv[3];
    int left, top, right, bottom;
    int e0, e1, e2;
    int y, x;
    unsigned k;

    if (!g_game.poly_stipple_enabled ||
        g_game.poly_stipple_class == G9GAME_STIPPLE_ALL_ONE)
        return 0;
    if (g_game.poly_stipple_class == G9GAME_STIPPLE_ALL_ZERO)
        return 1;

    sv[0] = sv0;
    sv[1] = sv1;
    sv[2] = sv2;

    left = (int)ctx->fb_width;
    top = (int)ctx->fb_height;
    right = 0;
    bottom = 0;

    for (k = 0u; k < 3u; k++) {
        float tx = sv[k]->x;
        float ty = sv[k]->y;
        int bx, by;
        if (tx < cx0) tx = cx0;
        if (tx > cx1) tx = cx1;
        if (ty < cy0) ty = cy0;
        if (ty > cy1) ty = cy1;
        te.vx[k] = game_fixed16(tx);
        te.vy[k] = game_fixed16(ty);
        te.z[k] = clamp01f(sv[k]->z);
        te.r[k] = clamp01f(sv[k]->r);
        te.g[k] = clamp01f(sv[k]->g);
        te.b[k] = clamp01f(sv[k]->b);
        te.a[k] = clamp01f(sv[k]->a);
        te.u[k] = sv[k]->u;
        te.v[k] = sv[k]->v;
        bx = te.vx[k] / 16;
        by = te.vy[k] / 16;
        if (bx < left) left = bx;
        if (bx + 1 > right) right = bx + 1;
        if (by < top) top = by;
        if (by + 1 > bottom) bottom = by + 1;
    }

    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int)ctx->fb_width) right = (int)ctx->fb_width;
    if (bottom > (int)ctx->fb_height) bottom = (int)ctx->fb_height;
    if (left >= right || top >= bottom)
        return 1;

    te.flags = flags;
    te.flat_argb = flat_argb;
    te.is_flat = (ctx->shade_model == GL_FLAT) ? 1 : 0;
    te.is_tex = ((flags & G9_TEX) != 0u) ? 1 : 0;
    te.tex_varying = 0;

    if (te.is_tex) {
        const G9GlTexObj *tex = active_tex_obj(ctx);
        int is_1d = active_tex_is_1d(ctx);
        G9VertexEx mip_tri[3];
        unsigned level = 0u, frac = 0u;
        int use_linear = 0, use_chain = 0;

        if (is_1d) {
            te.v[0] = 0.5f;
            te.v[1] = 0.5f;
            te.v[2] = 0.5f;
        }
        normalize_tri_uv_axis(&te.u[0], &te.u[1], &te.u[2],
                              (flags & G9_REPEAT_U) != 0u);
        normalize_tri_uv_axis(&te.v[0], &te.v[1], &te.v[2],
                              (flags & G9_REPEAT_V) != 0u);
        for (k = 0u; k < 3u; k++) {
            if (!(te.u[k] >= -32.0f && te.u[k] <= 32.0f &&
                  te.v[k] >= -32.0f && te.v[k] <= 32.0f)) {
                set_error(ctx, GL_INVALID_OPERATION);
                return 1;
            }
            te.uq[k] = (unsigned)((te.u[k] + 32.0f) * 1024.0f + 0.5f);
            te.vq[k] = (unsigned)((te.v[k] + 32.0f) * 1024.0f + 0.5f);
            mip_tri[k].x = (float)te.vx[k] * (1.0f / 16.0f);
            mip_tri[k].y = (float)te.vy[k] * (1.0f / 16.0f);
            mip_tri[k].z = te.z[k];
            mip_tri[k].argb = 0xFFFFFFFFu;
            mip_tri[k].u = te.u[k];
            mip_tri[k].v = te.v[k];
        }
        select_tex_level_and_filter(tex, mip_tri, &level, &frac, &use_linear, &use_chain);
        (void)use_linear;
        (void)use_chain;
        if (frac >= 128u && level + 1u < G9GL_LEVELS && tex->image[level + 1u].argb)
            ++level;
        if (!sync_level(ctx, tex, level, is_1d)) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 1;
        }
        if (te.uq[0] != te.uq[1] || te.uq[0] != te.uq[2] ||
            te.vq[0] != te.vq[1] || te.vq[0] != te.vq[2])
            te.tex_varying = 1;
    } else {
        te.uq[0] = te.uq[1] = te.uq[2] = 0u;
        te.vq[0] = te.vq[1] = te.vq[2] = 0u;
    }

    te.area = game_edge(te.vx[0], te.vy[0], te.vx[1], te.vy[1], te.vx[2], te.vy[2]);
    if (te.area == 0)
        return 1;
    if (te.area < 0) {
        int ti;
        float tf;
        unsigned tu;
        ti = te.vx[0]; te.vx[0] = te.vx[1]; te.vx[1] = ti;
        ti = te.vy[0]; te.vy[0] = te.vy[1]; te.vy[1] = ti;
        tf = te.z[0];  te.z[0]  = te.z[1];  te.z[1]  = tf;
        tf = te.r[0];  te.r[0]  = te.r[1];  te.r[1]  = tf;
        tf = te.g[0];  te.g[0]  = te.g[1];  te.g[1]  = tf;
        tf = te.b[0];  te.b[0]  = te.b[1];  te.b[1]  = tf;
        tf = te.a[0];  te.a[0]  = te.a[1];  te.a[1]  = tf;
        tf = te.u[0];  te.u[0]  = te.u[1];  te.u[1]  = tf;
        tf = te.v[0];  te.v[0]  = te.v[1];  te.v[1]  = tf;
        tu = te.uq[0]; te.uq[0] = te.uq[1]; te.uq[1] = tu;
        tu = te.vq[0]; te.vq[0] = te.vq[1]; te.vq[1] = tu;
        te.area = -te.area;
    }
    te.inv_area = 1.0 / (double)te.area;

    e0 = game_exclusive(te.vx[1], te.vy[1], te.vx[2], te.vy[2]);
    e1 = game_exclusive(te.vx[2], te.vy[2], te.vx[0], te.vy[0]);
    e2 = game_exclusive(te.vx[0], te.vy[0], te.vx[1], te.vy[1]);

    for (y = top; y < bottom; y++) {
        unsigned srow = ((ctx->fb_height - 1u) - (unsigned)y) & 31u;
        unsigned row_bits =
            ((unsigned)g_game.poly_stipple[srow * 4u + 0u] << 24) |
            ((unsigned)g_game.poly_stipple[srow * 4u + 1u] << 16) |
            ((unsigned)g_game.poly_stipple[srow * 4u + 2u] << 8)  |
            ((unsigned)g_game.poly_stipple[srow * 4u + 3u]);
        int py, px, ea, eb, da, db;
        int run_start = -1;

        if (row_bits == 0u)
            continue;

        py = y * 16 + 8;
        px = left * 16 + 8;
        ea = game_edge(te.vx[1], te.vy[1], te.vx[2], te.vy[2], px, py);
        eb = game_edge(te.vx[2], te.vy[2], te.vx[0], te.vy[0], px, py);
        da = 16 * (te.vy[1] - te.vy[2]);
        db = 16 * (te.vy[2] - te.vy[0]);

        for (x = left; x < right; x++, ea += da, eb += db) {
            int ec = te.area - ea - eb;
            int active = (ea >= e0 && eb >= e1 && ec >= e2) &&
                         (((row_bits >> (31u - ((unsigned)x & 31u))) & 1u) != 0u);
            if (active) {
                if (run_start < 0)
                    run_start = x;
            } else if (run_start >= 0) {
                if (!game_emit_stipple_run(ctx, &te, y, run_start, x))
                    return 1;
                run_start = -1;
            }
        }
        if (run_start >= 0) {
            if (!game_emit_stipple_run(ctx, &te, y, run_start, right))
                return 1;
        }
    }
    return 1;
}

/* =========================================================================
 * OpenGL 1.1 Server Attribute Stack (glPushAttrib / glPopAttrib)
 * ========================================================================= */

void APIENTRY glPushAttrib(GLbitfield mask) {
    G9GlContext *ctx = active_ctx();
    G9GameAttribEntry *e;
    unsigned depth;
    unsigned i;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_PUSH_ATTRIB, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (g_game.attrib_top >= G9GAME_ATTRIB_STACK_MAX) {
        set_error(ctx, GL_STACK_OVERFLOW);
        return;
    }

    mask &= (GLbitfield)GL_ALL_ATTRIB_BITS;
    depth = g_game.attrib_top;
    e = &g_game.attrib_stack[depth];
    zero_bytes(e, (unsigned)sizeof(*e));
    e->mask = mask;

    if ((mask & GL_CURRENT_BIT) != 0u) {
        for (i = 0u; i < 4u; i++) {
            e->cur_color[i] = ctx->cur_color[i];
            e->cur_texcoord[i] = ctx->cur_texcoord[i];
            e->raster_pos[i] = g_game.raster_pos[i];
            e->raster_color[i] = g_game.raster_color[i];
            e->raster_texcoord[i] = g_game.raster_texcoord[i];
        }
        e->cur_index = ctx->cur_index;
        e->cur_edge_flag = ctx->cur_edge_flag;
        e->raster_distance = g_game.raster_distance;
        e->raster_index = g_game.raster_index;
        e->raster_valid = g_game.raster_valid;
    }

    if ((mask & GL_LINE_BIT) != 0u) {
        e->line_stipple_enabled = g_game.line_stipple_enabled;
        e->line_stipple_factor = g_game.line_stipple_factor;
        e->line_stipple_pattern = g_game.line_stipple_pattern;
    }

    if ((mask & GL_POLYGON_BIT) != 0u) {
        e->cull_enabled = ctx->cull_enabled;
        e->cull_mode = ctx->cull_mode;
        e->front_face = ctx->front_face;
        e->poly_stipple_enabled = g_game.poly_stipple_enabled;
    }

    if ((mask & GL_POLYGON_STIPPLE_BIT) != 0u) {
        game_copy_bytes(e->poly_stipple, g_game.poly_stipple, 128u);
        e->poly_stipple_class = g_game.poly_stipple_class;
    }

    if ((mask & GL_LIGHTING_BIT) != 0u) {
        e->shade_model = ctx->shade_model;
    }

    if ((mask & GL_DEPTH_BUFFER_BIT) != 0u) {
        e->depth_test_enabled = ctx->depth_test_enabled;
        e->depth_func = ctx->depth_func;
        e->clear_depth = ctx->clear_depth;
        e->depth_mask = ctx->depth_mask;
    }

    if ((mask & GL_VIEWPORT_BIT) != 0u) {
        e->vp_x = ctx->vp_x;
        e->vp_y = ctx->vp_y;
        e->vp_w = ctx->vp_w;
        e->vp_h = ctx->vp_h;
        e->depth_near = ctx->depth_near;
        e->depth_far = ctx->depth_far;
    }

    if ((mask & GL_TRANSFORM_BIT) != 0u) {
        e->matrix_mode = ctx->matrix_mode;
    }

    if ((mask & GL_ENABLE_BIT) != 0u) {
        unsigned bits = 0u;
        if (ctx->cull_enabled)        bits |= G9GAME_EN_CULL;
        if (ctx->scissor_enabled)     bits |= G9GAME_EN_SCISSOR;
        if (ctx->depth_test_enabled)  bits |= G9GAME_EN_DEPTH;
        if (ctx->blend_enabled)       bits |= G9GAME_EN_BLEND;
        if (ctx->tex2d_enabled)       bits |= G9GAME_EN_TEX2D;
        if (g_game.line_stipple_enabled) bits |= G9GAME_EN_LINE_STIPPLE;
        if (g_game.poly_stipple_enabled) bits |= G9GAME_EN_POLY_STIPPLE;
        e->enable_bits = bits;
    }

    if ((mask & GL_COLOR_BUFFER_BIT) != 0u) {
        e->blend_enabled = ctx->blend_enabled;
        e->blend_src = ctx->blend_src;
        e->blend_dst = ctx->blend_dst;
        for (i = 0u; i < 4u; i++)
            e->clear_rgba[i] = ctx->clear_rgba[i];
        e->clear_argb = ctx->clear_argb;
    }

    if ((mask & GL_TEXTURE_BIT) != 0u) {
        const G9GlTexObj *tex = bound_tex(ctx);
        e->tex2d_enabled = ctx->tex2d_enabled;
        e->tex_env_mode = ctx->tex_env_mode;
        e->tex_binding_name = tex->name;
        e->tex_wrap_s = tex->wrap_s;
        e->tex_wrap_t = tex->wrap_t;
        e->tex_min_filter = tex->min_filter;
        e->tex_mag_filter = tex->mag_filter;
    }

    if ((mask & GL_SCISSOR_BIT) != 0u) {
        e->scissor_enabled = ctx->scissor_enabled;
        e->sc_x = ctx->sc_x;
        e->sc_y = ctx->sc_y;
        e->sc_w = ctx->sc_w;
        e->sc_h = ctx->sc_h;
    }

#ifdef G9GL_EXTRA_PUSH_ATTRIB
    G9GL_EXTRA_PUSH_ATTRIB(depth, mask);
#endif

    g_game.attrib_top = depth + 1u;
}

void APIENTRY glPopAttrib(void) {
    G9GlContext *ctx = active_ctx();
    const G9GameAttribEntry *e;
    GLbitfield mask;
    unsigned depth;
    unsigned i;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_POP_ATTRIB);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (g_game.attrib_top == 0u) {
        set_error(ctx, GL_STACK_UNDERFLOW);
        return;
    }

    depth = g_game.attrib_top - 1u;
    g_game.attrib_top = depth;
    e = &g_game.attrib_stack[depth];
    mask = e->mask;

    if ((mask & GL_ENABLE_BIT) != 0u) {
        ctx->cull_enabled        = ((e->enable_bits & G9GAME_EN_CULL) != 0u) ? 1 : 0;
        ctx->scissor_enabled     = ((e->enable_bits & G9GAME_EN_SCISSOR) != 0u) ? 1 : 0;
        ctx->depth_test_enabled  = ((e->enable_bits & G9GAME_EN_DEPTH) != 0u) ? 1 : 0;
        ctx->blend_enabled       = ((e->enable_bits & G9GAME_EN_BLEND) != 0u) ? 1 : 0;
        ctx->tex2d_enabled       = ((e->enable_bits & G9GAME_EN_TEX2D) != 0u) ? 1 : 0;
        g_game.line_stipple_enabled = ((e->enable_bits & G9GAME_EN_LINE_STIPPLE) != 0u) ? 1 : 0;
        g_game.poly_stipple_enabled = ((e->enable_bits & G9GAME_EN_POLY_STIPPLE) != 0u) ? 1 : 0;
    }

    if ((mask & GL_CURRENT_BIT) != 0u) {
        for (i = 0u; i < 4u; i++) {
            ctx->cur_color[i] = e->cur_color[i];
            ctx->cur_texcoord[i] = e->cur_texcoord[i];
            g_game.raster_pos[i] = e->raster_pos[i];
            g_game.raster_color[i] = e->raster_color[i];
            g_game.raster_texcoord[i] = e->raster_texcoord[i];
        }
        ctx->cur_index = e->cur_index;
        ctx->cur_edge_flag = e->cur_edge_flag;
        g_game.raster_distance = e->raster_distance;
        g_game.raster_index = e->raster_index;
        g_game.raster_valid = e->raster_valid;
    }

    if ((mask & GL_LINE_BIT) != 0u) {
        g_game.line_stipple_enabled = e->line_stipple_enabled;
        g_game.line_stipple_factor = e->line_stipple_factor;
        g_game.line_stipple_pattern = e->line_stipple_pattern;
    }

    if ((mask & GL_POLYGON_BIT) != 0u) {
        ctx->cull_enabled = e->cull_enabled;
        ctx->cull_mode = e->cull_mode;
        ctx->front_face = e->front_face;
        g_game.poly_stipple_enabled = e->poly_stipple_enabled;
    }

    if ((mask & GL_POLYGON_STIPPLE_BIT) != 0u) {
        game_copy_bytes(g_game.poly_stipple, e->poly_stipple, 128u);
        g_game.poly_stipple_class = e->poly_stipple_class;
    }

    if ((mask & GL_LIGHTING_BIT) != 0u) {
        ctx->shade_model = e->shade_model;
    }

    if ((mask & GL_DEPTH_BUFFER_BIT) != 0u) {
        ctx->depth_test_enabled = e->depth_test_enabled;
        ctx->depth_func = e->depth_func;
        ctx->clear_depth = e->clear_depth;
        ctx->depth_mask = e->depth_mask;
    }

    if ((mask & GL_VIEWPORT_BIT) != 0u) {
        ctx->vp_x = e->vp_x;
        ctx->vp_y = e->vp_y;
        ctx->vp_w = e->vp_w;
        ctx->vp_h = e->vp_h;
        ctx->depth_near = e->depth_near;
        ctx->depth_far = e->depth_far;
    }

    if ((mask & GL_TRANSFORM_BIT) != 0u) {
        ctx->matrix_mode = e->matrix_mode;
    }

    if ((mask & GL_COLOR_BUFFER_BIT) != 0u) {
        ctx->blend_enabled = e->blend_enabled;
        ctx->blend_src = e->blend_src;
        ctx->blend_dst = e->blend_dst;
        for (i = 0u; i < 4u; i++)
            ctx->clear_rgba[i] = e->clear_rgba[i];
        ctx->clear_argb = e->clear_argb;
    }

    if ((mask & GL_TEXTURE_BIT) != 0u) {
        int slot;
        ctx->tex2d_enabled = e->tex2d_enabled;
        ctx->tex_env_mode = e->tex_env_mode;
        slot = find_tex_slot(ctx, e->tex_binding_name);
        if (slot < 0) {
            slot = alloc_tex_slot(ctx, e->tex_binding_name);
        }
        if (slot >= 0) {
            G9GlTexObj *tex = &ctx->textures[slot];
            ctx->bound_tex_slot = (unsigned)slot;
            if (slot > 0) {
                tex->instantiated = 1;
                tex->target_bound = GL_TEXTURE_2D;
            }
            tex->wrap_s = e->tex_wrap_s;
            tex->wrap_t = e->tex_wrap_t;
            tex->min_filter = e->tex_min_filter;
            tex->mag_filter = e->tex_mag_filter;
        } else {
            ctx->bound_tex_slot = 0u;
            set_error(ctx, GL_OUT_OF_MEMORY);
        }
    }

    if ((mask & GL_SCISSOR_BIT) != 0u) {
        ctx->scissor_enabled = e->scissor_enabled;
        ctx->sc_x = e->sc_x;
        ctx->sc_y = e->sc_y;
        ctx->sc_w = e->sc_w;
        ctx->sc_h = e->sc_h;
    }

#ifdef G9GL_EXTRA_POP_ATTRIB
    G9GL_EXTRA_POP_ATTRIB(depth, mask);
#endif
}

#endif /* GLASS9X_GL_GAME_EXTRAS_H */
