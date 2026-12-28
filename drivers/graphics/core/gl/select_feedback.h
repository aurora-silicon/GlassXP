/* Glass9x G9XGL OpenGL 1.1 Selection and Feedback Modes (Section 5.2 & 5.3).
 *
 * Included by g9xgl.c after pixel_transfer.h. Pure freestanding C99 / i486.
 */
#ifndef GLASS9X_GL_SELECT_FEEDBACK_H
#define GLASS9X_GL_SELECT_FEEDBACK_H

#define G9SF_MAX_NAME_STACK 64u

typedef struct {
    GLenum render_mode;

    GLuint *select_buf;
    GLsizei select_size;
    unsigned select_pos;
    int select_hits;
    int select_overflow;
    GLuint name_stack[G9SF_MAX_NAME_STACK];
    unsigned name_top;
    int hit_flag;
    float hit_zmin;
    float hit_zmax;

    GLfloat *feedback_buf;
    GLsizei feedback_size;
    GLenum feedback_type;
    unsigned feedback_pos;
    int feedback_overflow;
    int feedback_line_reset;
} G9SelectFeedbackState;

static G9SelectFeedbackState g_sf;

static void sf_reset(void) {
    zero_bytes(&g_sf, (unsigned)sizeof(g_sf));
    g_sf.render_mode = GL_RENDER;
    g_sf.feedback_type = GL_2D;
    g_sf.feedback_line_reset = 1;
}

static void sf_reset_line_flag(void) {
    g_sf.feedback_line_reset = 1;
}

static int sf_active(void) {
    return (g_sf.render_mode != GL_RENDER) ? 1 : 0;
}

static const void *sf_get_select_ptr(void) {
    return (const void *)g_sf.select_buf;
}

static const void *sf_get_feedback_ptr(void) {
    return (const void *)g_sf.feedback_buf;
}

static GLuint sf_z_to_u32(float z) {
    double d = (double)clamp01f(z) * 4294967295.0 + 0.5;
    if (d >= 4294967295.0)
        return 0xFFFFFFFFu;
    if (d >= 2147483648.0)
        return 0x80000000u + (GLuint)(GLint)(d - 2147483648.0);
    if (d <= 0.0)
        return 0u;
    return (GLuint)(GLint)d;
}

static void sf_flush_hit(void) {
    unsigned need, i;
    if (!g_sf.hit_flag)
        return;
    g_sf.hit_flag = 0;
    need = 3u + g_sf.name_top;
    if (g_sf.select_buf && !g_sf.select_overflow &&
        g_sf.select_size > 0 &&
        g_sf.select_pos <= (unsigned)g_sf.select_size &&
        need <= (unsigned)g_sf.select_size - g_sf.select_pos) {
        g_sf.select_buf[g_sf.select_pos++] = (GLuint)g_sf.name_top;
        g_sf.select_buf[g_sf.select_pos++] = sf_z_to_u32(g_sf.hit_zmin);
        g_sf.select_buf[g_sf.select_pos++] = sf_z_to_u32(g_sf.hit_zmax);
        for (i = 0u; i < g_sf.name_top; i++)
            g_sf.select_buf[g_sf.select_pos++] = g_sf.name_stack[i];
        g_sf.select_hits++;
    } else {
        g_sf.select_overflow = 1;
    }
}

static void sf_record_select_z(float z) {
    float cz = clamp01f(z);
    if (!g_sf.hit_flag) {
        g_sf.hit_flag = 1;
        g_sf.hit_zmin = cz;
        g_sf.hit_zmax = cz;
    } else {
        if (cz < g_sf.hit_zmin) g_sf.hit_zmin = cz;
        if (cz > g_sf.hit_zmax) g_sf.hit_zmax = cz;
    }
}

static void sf_fb_push(float v) {
    if (g_sf.feedback_buf && g_sf.feedback_size > 0 &&
        g_sf.feedback_pos < (unsigned)g_sf.feedback_size) {
        g_sf.feedback_buf[g_sf.feedback_pos++] = v;
    } else {
        g_sf.feedback_overflow = 1;
    }
}

static void sf_fb_vertex(const G9GlContext *ctx, const ScreenVert *sv) {
    float y_gl = (float)ctx->fb_height - sv->y;
    sf_fb_push(sv->x);
    sf_fb_push(y_gl);
    if (g_sf.feedback_type == GL_2D)
        return;
    sf_fb_push(clamp01f(sv->z));
    if (g_sf.feedback_type == GL_3D)
        return;
    if (g_sf.feedback_type == GL_4D_COLOR_TEXTURE) {
        float wc = (sv->invw > 1.0e-30f) ? (1.0f / sv->invw) : 1.0f;
        sf_fb_push(wc);
    }
    sf_fb_push(clamp01f(sv->r));
    sf_fb_push(clamp01f(sv->g));
    sf_fb_push(clamp01f(sv->b));
    sf_fb_push(clamp01f(sv->a));
    if (g_sf.feedback_type == GL_3D_COLOR)
        return;
    sf_fb_push(sv->u);
    sf_fb_push(sv->v);
    sf_fb_push(0.0f);
    sf_fb_push(1.0f);
}

static void sf_fb_raster_token(float token, float rx, float ry, float rz, float rw,
                               const float rgba[4], const float tc[4]) {
    sf_fb_push(token);
    sf_fb_push(rx);
    sf_fb_push(ry);
    if (g_sf.feedback_type == GL_2D)
        return;
    sf_fb_push(clamp01f(rz));
    if (g_sf.feedback_type == GL_3D)
        return;
    if (g_sf.feedback_type == GL_4D_COLOR_TEXTURE)
        sf_fb_push(rw);
    sf_fb_push(clamp01f(rgba[0]));
    sf_fb_push(clamp01f(rgba[1]));
    sf_fb_push(clamp01f(rgba[2]));
    sf_fb_push(clamp01f(rgba[3]));
    if (g_sf.feedback_type == GL_3D_COLOR)
        return;
    sf_fb_push(tc[0]);
    sf_fb_push(tc[1]);
    sf_fb_push(tc[2]);
    sf_fb_push(tc[3]);
}

static void sf_submit_point(const G9GlContext *ctx, const ScreenVert *pt) {
    if (g_sf.render_mode == GL_SELECT) {
        sf_record_select_z(pt->z);
    } else if (g_sf.render_mode == GL_FEEDBACK) {
        sf_fb_push((float)GL_POINT_TOKEN);
        sf_fb_vertex(ctx, pt);
    }
}

static void sf_submit_line(const G9GlContext *ctx, const ScreenVert *a,
                           const ScreenVert *b) {
    if (g_sf.render_mode == GL_SELECT) {
        sf_record_select_z(a->z);
        sf_record_select_z(b->z);
    } else if (g_sf.render_mode == GL_FEEDBACK) {
        sf_fb_push(g_sf.feedback_line_reset ? (float)GL_LINE_RESET_TOKEN
                                            : (float)GL_LINE_TOKEN);
        g_sf.feedback_line_reset = 0;
        sf_fb_vertex(ctx, a);
        sf_fb_vertex(ctx, b);
    }
}

static void sf_submit_polygon(const G9GlContext *ctx, const ScreenVert *verts,
                              unsigned count) {
    unsigned i;
    if (g_sf.render_mode == GL_SELECT) {
        for (i = 0u; i < count; i++)
            sf_record_select_z(verts[i].z);
    } else if (g_sf.render_mode == GL_FEEDBACK) {
        sf_fb_push((float)GL_POLYGON_TOKEN);
        sf_fb_push((float)count);
        for (i = 0u; i < count; i++)
            sf_fb_vertex(ctx, &verts[i]);
    }
}

static void sf_submit_raster(float token, float rx, float ry, float rz, float rw,
                             const float *rgba, const float *tc) {
    if (g_sf.render_mode == GL_SELECT) {
        sf_record_select_z(rz);
    } else if (g_sf.render_mode == GL_FEEDBACK) {
        sf_fb_raster_token(token, rx, ry, rz, rw, rgba, tc);
    }
}

/* ---- Public Selection & Feedback Entry Points ---- */

void APIENTRY glSelectBuffer(GLsizei size, GLuint *buffer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin || g_sf.render_mode == GL_SELECT) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (size < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    g_sf.select_buf = buffer;
    g_sf.select_size = size;
    g_sf.select_pos = 0u;
    g_sf.select_hits = 0;
    g_sf.select_overflow = 0;
}

void APIENTRY glFeedbackBuffer(GLsizei size, GLenum type, GLfloat *buffer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin || g_sf.render_mode == GL_FEEDBACK) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (size < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    switch (type) {
    case GL_2D:
    case GL_3D:
    case GL_3D_COLOR:
    case GL_3D_COLOR_TEXTURE:
    case GL_4D_COLOR_TEXTURE:
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    g_sf.feedback_buf = buffer;
    g_sf.feedback_size = size;
    g_sf.feedback_type = type;
    g_sf.feedback_pos = 0u;
    g_sf.feedback_overflow = 0;
}

GLint APIENTRY glRenderMode(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    GLint result = 0;
    if (!ctx) return 0;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }
    if (mode != GL_RENDER && mode != GL_SELECT && mode != GL_FEEDBACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return 0;
    }
    if (mode == GL_SELECT && (!g_sf.select_buf || g_sf.select_size == 0)) {
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }
    if (mode == GL_FEEDBACK && (!g_sf.feedback_buf || g_sf.feedback_size == 0)) {
        set_error(ctx, GL_INVALID_OPERATION);
        return 0;
    }

    if (g_sf.render_mode == GL_SELECT) {
        sf_flush_hit();
        result = g_sf.select_overflow ? -1 : g_sf.select_hits;
    } else if (g_sf.render_mode == GL_FEEDBACK) {
        result = g_sf.feedback_overflow ? -1 : (GLint)g_sf.feedback_pos;
    }

    g_sf.render_mode = mode;
    g_sf.name_top = 0u;
    g_sf.hit_flag = 0;
    g_sf.select_pos = 0u;
    g_sf.select_hits = 0;
    g_sf.select_overflow = 0;
    g_sf.feedback_pos = 0u;
    g_sf.feedback_overflow = 0;
    g_sf.feedback_line_reset = 1;
    return result;
}

void APIENTRY glInitNames(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_INIT_NAMES);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (g_sf.render_mode != GL_SELECT) return;
    sf_flush_hit();
    g_sf.name_top = 0u;
}

void APIENTRY glPushName(GLuint name) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_PUSH_NAME, name);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (g_sf.render_mode != GL_SELECT) return;
    sf_flush_hit();
    if (g_sf.name_top >= G9SF_MAX_NAME_STACK) {
        set_error(ctx, GL_STACK_OVERFLOW);
        return;
    }
    g_sf.name_stack[g_sf.name_top++] = name;
}

void APIENTRY glPopName(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_POP_NAME);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (g_sf.render_mode != GL_SELECT) return;
    sf_flush_hit();
    if (g_sf.name_top == 0u) {
        set_error(ctx, GL_STACK_UNDERFLOW);
        return;
    }
    g_sf.name_top--;
}

void APIENTRY glLoadName(GLuint name) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_LOAD_NAME, name);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (g_sf.render_mode != GL_SELECT) return;
    if (g_sf.name_top == 0u) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    sf_flush_hit();
    g_sf.name_stack[g_sf.name_top - 1u] = name;
}

void APIENTRY glPassThrough(GLfloat token) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(G9DL_PASS_THROUGH, token);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (g_sf.render_mode != GL_FEEDBACK) return;
    sf_fb_push((float)GL_PASS_THROUGH_TOKEN);
    sf_fb_push(token);
}

static int sf_get(GLenum pname, GLfloat *v) {
    switch (pname) {
    case GL_RENDER_MODE:           v[0] = (GLfloat)g_sf.render_mode; return 1;
    case GL_NAME_STACK_DEPTH:      v[0] = (GLfloat)g_sf.name_top; return 1;
    case GL_MAX_NAME_STACK_DEPTH:  v[0] = (GLfloat)G9SF_MAX_NAME_STACK; return 1;
    case GL_SELECTION_BUFFER_SIZE: v[0] = (GLfloat)g_sf.select_size; return 1;
    case GL_FEEDBACK_BUFFER_SIZE:  v[0] = (GLfloat)g_sf.feedback_size; return 1;
    case GL_FEEDBACK_BUFFER_TYPE:  v[0] = (GLfloat)g_sf.feedback_type; return 1;
    default: return 0;
    }
}

#endif /* GLASS9X_GL_SELECT_FEEDBACK_H */
