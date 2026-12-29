/* Glass9x G9XGL OpenGL 1.1 1D & 2D Bezier Evaluators (Section 5.1).
 *
 * Included by g9xgl.c after select_feedback.h. Pure freestanding C99 / i486.
 */
#ifndef GLASS9X_GL_EVALUATORS_H
#define GLASS9X_GL_EVALUATORS_H

#define G9EV_MAX_ORDER 8u
#define G9EV_NUM_MAPS  9u

enum {
    G9EV_VERTEX_3 = 0,
    G9EV_VERTEX_4 = 1,
    G9EV_INDEX    = 2,
    G9EV_COLOR_4  = 3,
    G9EV_NORMAL   = 4,
    G9EV_TEX_1    = 5,
    G9EV_TEX_2    = 6,
    G9EV_TEX_3    = 7,
    G9EV_TEX_4    = 8
};

typedef struct {
    int enabled;
    float u1, u2;
    unsigned order;
    float pts[G9EV_MAX_ORDER][4];
} G9EvalMap1;

typedef struct {
    int enabled;
    float u1, u2, v1, v2;
    unsigned uorder, vorder;
    float pts[G9EV_MAX_ORDER][G9EV_MAX_ORDER][4];
} G9EvalMap2;

typedef struct {
    G9EvalMap1 map1[G9EV_NUM_MAPS];
    G9EvalMap2 map2[G9EV_NUM_MAPS];
    int auto_normal;
    GLint grid1_n;
    float grid1_u1, grid1_u2;
    GLint grid2_un, grid2_vn;
    float grid2_u1, grid2_u2, grid2_v1, grid2_v2;
} G9EvalState;

static G9EvalState g_eval;

static unsigned ev_map_comps(unsigned idx) {
    static const unsigned k[G9EV_NUM_MAPS] = { 3u, 4u, 1u, 4u, 3u, 1u, 2u, 3u, 4u };
    return (idx < G9EV_NUM_MAPS) ? k[idx] : 0u;
}

static int ev_map1_index(GLenum target) {
    switch (target) {
    case GL_MAP1_VERTEX_3:        return G9EV_VERTEX_3;
    case GL_MAP1_VERTEX_4:        return G9EV_VERTEX_4;
    case GL_MAP1_INDEX:           return G9EV_INDEX;
    case GL_MAP1_COLOR_4:         return G9EV_COLOR_4;
    case GL_MAP1_NORMAL:          return G9EV_NORMAL;
    case GL_MAP1_TEXTURE_COORD_1: return G9EV_TEX_1;
    case GL_MAP1_TEXTURE_COORD_2: return G9EV_TEX_2;
    case GL_MAP1_TEXTURE_COORD_3: return G9EV_TEX_3;
    case GL_MAP1_TEXTURE_COORD_4: return G9EV_TEX_4;
    default: return -1;
    }
}

static int ev_map2_index(GLenum target) {
    switch (target) {
    case GL_MAP2_VERTEX_3:        return G9EV_VERTEX_3;
    case GL_MAP2_VERTEX_4:        return G9EV_VERTEX_4;
    case GL_MAP2_INDEX:           return G9EV_INDEX;
    case GL_MAP2_COLOR_4:         return G9EV_COLOR_4;
    case GL_MAP2_NORMAL:          return G9EV_NORMAL;
    case GL_MAP2_TEXTURE_COORD_1: return G9EV_TEX_1;
    case GL_MAP2_TEXTURE_COORD_2: return G9EV_TEX_2;
    case GL_MAP2_TEXTURE_COORD_3: return G9EV_TEX_3;
    case GL_MAP2_TEXTURE_COORD_4: return G9EV_TEX_4;
    default: return -1;
    }
}

static void ev_default_pt(unsigned idx, float out[4]) {
    out[0] = 0.0f; out[1] = 0.0f; out[2] = 0.0f; out[3] = 1.0f;
    if (idx == G9EV_INDEX) {
        out[0] = 1.0f;
    } else if (idx == G9EV_COLOR_4) {
        out[0] = 1.0f; out[1] = 1.0f; out[2] = 1.0f; out[3] = 1.0f;
    } else if (idx == G9EV_NORMAL) {
        out[2] = 1.0f;
    }
}

static void eval_reset(void) {
    unsigned i;
    zero_bytes(&g_eval, (unsigned)sizeof(g_eval));
    for (i = 0u; i < G9EV_NUM_MAPS; i++) {
        g_eval.map1[i].u1 = 0.0f;
        g_eval.map1[i].u2 = 1.0f;
        g_eval.map1[i].order = 1u;
        ev_default_pt(i, g_eval.map1[i].pts[0]);

        g_eval.map2[i].u1 = 0.0f;
        g_eval.map2[i].u2 = 1.0f;
        g_eval.map2[i].v1 = 0.0f;
        g_eval.map2[i].v2 = 1.0f;
        g_eval.map2[i].uorder = 1u;
        g_eval.map2[i].vorder = 1u;
        ev_default_pt(i, g_eval.map2[i].pts[0][0]);
    }
    g_eval.auto_normal = 0;
    g_eval.grid1_n = 1;
    g_eval.grid1_u1 = 0.0f;
    g_eval.grid1_u2 = 1.0f;
    g_eval.grid2_un = 1;
    g_eval.grid2_vn = 1;
    g_eval.grid2_u1 = 0.0f;
    g_eval.grid2_u2 = 1.0f;
    g_eval.grid2_v1 = 0.0f;
    g_eval.grid2_v2 = 1.0f;
}

static int eval_enable(GLenum cap, int enable) {
    int idx;
    if (cap == GL_AUTO_NORMAL) {
        g_eval.auto_normal = enable ? 1 : 0;
        return 1;
    }
    idx = ev_map1_index(cap);
    if (idx >= 0) {
        g_eval.map1[idx].enabled = enable ? 1 : 0;
        return 1;
    }
    idx = ev_map2_index(cap);
    if (idx >= 0) {
        g_eval.map2[idx].enabled = enable ? 1 : 0;
        return 1;
    }
    return 0;
}

static int eval_is_enabled(GLenum cap, GLboolean *out) {
    int idx;
    if (cap == GL_AUTO_NORMAL) {
        *out = g_eval.auto_normal ? GL_TRUE : GL_FALSE;
        return 1;
    }
    idx = ev_map1_index(cap);
    if (idx >= 0) {
        *out = g_eval.map1[idx].enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    idx = ev_map2_index(cap);
    if (idx >= 0) {
        *out = g_eval.map2[idx].enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    return 0;
}

static int eval_get(GLenum pname, GLfloat *v) {
    int idx;
    if (pname == GL_AUTO_NORMAL) { v[0] = (GLfloat)g_eval.auto_normal; return 1; }
    if (pname == GL_MAX_EVAL_ORDER) { v[0] = (GLfloat)G9EV_MAX_ORDER; return 1; }
    if (pname == GL_MAP1_GRID_DOMAIN) {
        v[0] = g_eval.grid1_u1; v[1] = g_eval.grid1_u2; return 2;
    }
    if (pname == GL_MAP1_GRID_SEGMENTS) { v[0] = (GLfloat)g_eval.grid1_n; return 1; }
    if (pname == GL_MAP2_GRID_DOMAIN) {
        v[0] = g_eval.grid2_u1; v[1] = g_eval.grid2_u2;
        v[2] = g_eval.grid2_v1; v[3] = g_eval.grid2_v2;
        return 4;
    }
    if (pname == GL_MAP2_GRID_SEGMENTS) {
        v[0] = (GLfloat)g_eval.grid2_un; v[1] = (GLfloat)g_eval.grid2_vn; return 2;
    }
    idx = ev_map1_index(pname);
    if (idx >= 0) { v[0] = (GLfloat)g_eval.map1[idx].enabled; return 1; }
    idx = ev_map2_index(pname);
    if (idx >= 0) { v[0] = (GLfloat)g_eval.map2[idx].enabled; return 1; }
    return 0;
}

/* De Casteljau 1D Bezier evaluation + optional derivative wrt normalized t. */
static void ev_decasteljau(const float *pts, unsigned order,
                           unsigned k, float t, float *out, float *deriv) {
    float work[G9EV_MAX_ORDER][4];
    float omt = 1.0f - t;
    unsigned i, r, c;

    for (i = 0u; i < order; i++)
        for (c = 0u; c < k; c++)
            work[i][c] = pts[i * 4u + c];

    if (order == 1u) {
        for (c = 0u; c < k; c++) {
            out[c] = work[0][c];
            if (deriv) deriv[c] = 0.0f;
        }
        return;
    }

    for (r = order - 1u; r >= 2u; r--) {
        for (i = 0u; i < r; i++)
            for (c = 0u; c < k; c++)
                work[i][c] = omt * work[i][c] + t * work[i + 1u][c];
    }

    if (deriv) {
        float scale = (float)(order - 1u);
        for (c = 0u; c < k; c++)
            deriv[c] = scale * (work[1][c] - work[0][c]);
    }
    for (c = 0u; c < k; c++)
        out[c] = omt * work[0][c] + t * work[1][c];
}

static void ev_eval_map1(const G9EvalMap1 *m, unsigned k, float u, float *out) {
    float span = m->u2 - m->u1;
    float t = (span != 0.0f) ? ((u - m->u1) / span) : 0.0f;
    ev_decasteljau(&m->pts[0][0], m->order, k, t, out, NULL);
}

static void ev_eval_map2(const G9EvalMap2 *m, unsigned k, float u, float v,
                         float *out, float *du, float *dv) {
    float uspan = m->u2 - m->u1;
    float vspan = m->v2 - m->v1;
    float tu = (uspan != 0.0f) ? ((u - m->u1) / uspan) : 0.0f;
    float tv = (vspan != 0.0f) ? ((v - m->v1) / vspan) : 0.0f;
    float col_val[G9EV_MAX_ORDER][4];
    float col_dv[G9EV_MAX_ORDER][4];
    unsigned i;

    for (i = 0u; i < m->uorder; i++)
        ev_decasteljau(&m->pts[i][0][0], m->vorder, k, tv, col_val[i], dv ? col_dv[i] : NULL);

    ev_decasteljau(&col_val[0][0], m->uorder, k, tu, out, du);
    if (dv) {
        ev_decasteljau(&col_dv[0][0], m->uorder, k, tu, dv, NULL);
        if (uspan != 0.0f && du) {
            unsigned c;
            float inv_u = 1.0f / uspan;
            for (c = 0u; c < k; c++) du[c] *= inv_u;
        }
        if (vspan != 0.0f) {
            unsigned c;
            float inv_v = 1.0f / vspan;
            for (c = 0u; c < k; c++) dv[c] *= inv_v;
        }
    }
}

/* ---- Map definition & query entry points ---- */

static void ev_set_map1(G9GlContext *ctx, GLenum target, double u1, double u2,
                        GLint stride, GLint order, const void *points, int is_dbl) {
    int idx;
    unsigned k, i, c;
    G9EvalMap1 *m;

    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = ev_map1_index(target);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    k = ev_map_comps((unsigned)idx);
    if (u1 == u2 || order < 1 || (unsigned)order > G9EV_MAX_ORDER ||
        stride < (GLint)k || !points) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    m = &g_eval.map1[idx];
    m->u1 = (float)u1;
    m->u2 = (float)u2;
    m->order = (unsigned)order;
    for (i = 0u; i < (unsigned)order; i++) {
        for (c = 0u; c < k; c++) {
            unsigned off = i * (unsigned)stride + c;
            m->pts[i][c] = is_dbl ? (float)((const GLdouble *)points)[off]
                                  : ((const GLfloat *)points)[off];
        }
    }
}

static void ev_set_map2(G9GlContext *ctx, GLenum target,
                        double u1, double u2, GLint ustride, GLint uorder,
                        double v1, double v2, GLint vstride, GLint vorder,
                        const void *points, int is_dbl) {
    int idx;
    unsigned k, i, j, c;
    G9EvalMap2 *m;

    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = ev_map2_index(target);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    k = ev_map_comps((unsigned)idx);
    if (u1 == u2 || v1 == v2 ||
        uorder < 1 || (unsigned)uorder > G9EV_MAX_ORDER ||
        vorder < 1 || (unsigned)vorder > G9EV_MAX_ORDER ||
        ustride < (GLint)k || vstride < (GLint)k || !points) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    m = &g_eval.map2[idx];
    m->u1 = (float)u1;
    m->u2 = (float)u2;
    m->v1 = (float)v1;
    m->v2 = (float)v2;
    m->uorder = (unsigned)uorder;
    m->vorder = (unsigned)vorder;
    for (i = 0u; i < (unsigned)uorder; i++) {
        for (j = 0u; j < (unsigned)vorder; j++) {
            for (c = 0u; c < k; c++) {
                unsigned off = i * (unsigned)ustride + j * (unsigned)vstride + c;
                m->pts[i][j][c] = is_dbl ? (float)((const GLdouble *)points)[off]
                                         : ((const GLfloat *)points)[off];
            }
        }
    }
}

void APIENTRY glMap1f(GLenum target, GLfloat u1, GLfloat u2, GLint stride,
                      GLint order, const GLfloat *points) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_map1(target, u1, u2, stride, order, points, 0);
        if (!dlist_exec_also()) return;
    }
    ev_set_map1(ctx, target, (double)u1, (double)u2, stride, order, points, 0);
}

void APIENTRY glMap1d(GLenum target, GLdouble u1, GLdouble u2, GLint stride,
                      GLint order, const GLdouble *points) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_map1(target, (float)u1, (float)u2, stride, order, points, 1);
        if (!dlist_exec_also()) return;
    }
    ev_set_map1(ctx, target, u1, u2, stride, order, points, 1);
}

void APIENTRY glMap2f(GLenum target, GLfloat u1, GLfloat u2, GLint ustride,
                      GLint uorder, GLfloat v1, GLfloat v2, GLint vstride,
                      GLint vorder, const GLfloat *points) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_map2(target, u1, u2, ustride, uorder, v1, v2, vstride, vorder, points, 0);
        if (!dlist_exec_also()) return;
    }
    ev_set_map2(ctx, target, (double)u1, (double)u2, ustride, uorder,
                (double)v1, (double)v2, vstride, vorder, points, 0);
}

void APIENTRY glMap2d(GLenum target, GLdouble u1, GLdouble u2, GLint ustride,
                      GLint uorder, GLdouble v1, GLdouble v2, GLint vstride,
                      GLint vorder, const GLdouble *points) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_map2(target, (float)u1, (float)u2, ustride, uorder,
                       (float)v1, (float)v2, vstride, vorder, points, 1);
        if (!dlist_exec_also()) return;
    }
    ev_set_map2(ctx, target, u1, u2, ustride, uorder, v1, v2, vstride, vorder, points, 1);
}

static void ev_get_map_common(G9GlContext *ctx, GLenum target, GLenum query,
                              void *out, int out_kind) {
    /* out_kind: 0=float, 1=double, 2=int */
    int idx1, idx2;
    unsigned k, i, j, c, pos = 0u;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!out) { set_error(ctx, GL_INVALID_VALUE); return; }

    idx1 = ev_map1_index(target);
    idx2 = (idx1 < 0) ? ev_map2_index(target) : -1;
    if (idx1 < 0 && idx2 < 0) { set_error(ctx, GL_INVALID_ENUM); return; }

    if (idx1 >= 0) {
        const G9EvalMap1 *m = &g_eval.map1[idx1];
        k = ev_map_comps((unsigned)idx1);
        if (query == GL_ORDER) {
            if (out_kind == 0) ((GLfloat *)out)[0] = (GLfloat)m->order;
            else if (out_kind == 1) ((GLdouble *)out)[0] = (GLdouble)m->order;
            else ((GLint *)out)[0] = (GLint)m->order;
        } else if (query == GL_DOMAIN) {
            float dom[2] = { m->u1, m->u2 };
            for (i = 0u; i < 2u; i++) {
                if (out_kind == 0) ((GLfloat *)out)[i] = dom[i];
                else if (out_kind == 1) ((GLdouble *)out)[i] = (GLdouble)dom[i];
                else ((GLint *)out)[i] = g9l_float_to_int(dom[i]);
            }
        } else if (query == GL_COEFF) {
            for (i = 0u; i < m->order; i++) {
                for (c = 0u; c < k; c++, pos++) {
                    float val = m->pts[i][c];
                    if (out_kind == 0) ((GLfloat *)out)[pos] = val;
                    else if (out_kind == 1) ((GLdouble *)out)[pos] = (GLdouble)val;
                    else ((GLint *)out)[pos] = g9l_float_to_int(val);
                }
            }
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
    } else {
        const G9EvalMap2 *m = &g_eval.map2[idx2];
        k = ev_map_comps((unsigned)idx2);
        if (query == GL_ORDER) {
            unsigned ord[2] = { m->uorder, m->vorder };
            for (i = 0u; i < 2u; i++) {
                if (out_kind == 0) ((GLfloat *)out)[i] = (GLfloat)ord[i];
                else if (out_kind == 1) ((GLdouble *)out)[i] = (GLdouble)ord[i];
                else ((GLint *)out)[i] = (GLint)ord[i];
            }
        } else if (query == GL_DOMAIN) {
            float dom[4] = { m->u1, m->u2, m->v1, m->v2 };
            for (i = 0u; i < 4u; i++) {
                if (out_kind == 0) ((GLfloat *)out)[i] = dom[i];
                else if (out_kind == 1) ((GLdouble *)out)[i] = (GLdouble)dom[i];
                else ((GLint *)out)[i] = g9l_float_to_int(dom[i]);
            }
        } else if (query == GL_COEFF) {
            for (i = 0u; i < m->uorder; i++) {
                for (j = 0u; j < m->vorder; j++) {
                    for (c = 0u; c < k; c++, pos++) {
                        float val = m->pts[i][j][c];
                        if (out_kind == 0) ((GLfloat *)out)[pos] = val;
                        else if (out_kind == 1) ((GLdouble *)out)[pos] = (GLdouble)val;
                        else ((GLint *)out)[pos] = g9l_float_to_int(val);
                    }
                }
            }
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
    }
}

void APIENTRY glGetMapfv(GLenum target, GLenum query, GLfloat *v) {
    G9GlContext *ctx = active_ctx();
    if (ctx) ev_get_map_common(ctx, target, query, v, 0);
}

void APIENTRY glGetMapdv(GLenum target, GLenum query, GLdouble *v) {
    G9GlContext *ctx = active_ctx();
    if (ctx) ev_get_map_common(ctx, target, query, v, 1);
}

void APIENTRY glGetMapiv(GLenum target, GLenum query, GLint *v) {
    G9GlContext *ctx = active_ctx();
    if (ctx) ev_get_map_common(ctx, target, query, v, 2);
}

/* ---- EvalCoord / MapGrid / EvalPoint / EvalMesh ---- */

static void ev_exec_coord1(float u) {
    float val[4];
    int saved_pause = dlist_pause(1);

    if (g_eval.map1[G9EV_COLOR_4].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_COLOR_4], 4u, u, val);
        glColor4f(val[0], val[1], val[2], val[3]);
    }
    if (g_eval.map1[G9EV_INDEX].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_INDEX], 1u, u, val);
        glIndexf(val[0]);
    }
    if (g_eval.map1[G9EV_NORMAL].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_NORMAL], 3u, u, val);
        glNormal3f(val[0], val[1], val[2]);
    }
    if (g_eval.map1[G9EV_TEX_4].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_TEX_4], 4u, u, val);
        glTexCoord4f(val[0], val[1], val[2], val[3]);
    } else if (g_eval.map1[G9EV_TEX_3].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_TEX_3], 3u, u, val);
        glTexCoord3f(val[0], val[1], val[2]);
    } else if (g_eval.map1[G9EV_TEX_2].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_TEX_2], 2u, u, val);
        glTexCoord2f(val[0], val[1]);
    } else if (g_eval.map1[G9EV_TEX_1].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_TEX_1], 1u, u, val);
        glTexCoord1f(val[0]);
    }

    if (g_eval.map1[G9EV_VERTEX_4].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_VERTEX_4], 4u, u, val);
        glVertex4f(val[0], val[1], val[2], val[3]);
    } else if (g_eval.map1[G9EV_VERTEX_3].enabled) {
        ev_eval_map1(&g_eval.map1[G9EV_VERTEX_3], 3u, u, val);
        glVertex3f(val[0], val[1], val[2]);
    }

    (void)dlist_pause(saved_pause);
}

static void ev_exec_coord2(float u, float v) {
    float val[4], du[4], dv[4];
    int saved_pause = dlist_pause(1);

    if (g_eval.map2[G9EV_COLOR_4].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_COLOR_4], 4u, u, v, val, NULL, NULL);
        glColor4f(val[0], val[1], val[2], val[3]);
    }
    if (g_eval.map2[G9EV_INDEX].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_INDEX], 1u, u, v, val, NULL, NULL);
        glIndexf(val[0]);
    }
    if (!g_eval.auto_normal && g_eval.map2[G9EV_NORMAL].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_NORMAL], 3u, u, v, val, NULL, NULL);
        glNormal3f(val[0], val[1], val[2]);
    }
    if (g_eval.map2[G9EV_TEX_4].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_TEX_4], 4u, u, v, val, NULL, NULL);
        glTexCoord4f(val[0], val[1], val[2], val[3]);
    } else if (g_eval.map2[G9EV_TEX_3].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_TEX_3], 3u, u, v, val, NULL, NULL);
        glTexCoord3f(val[0], val[1], val[2]);
    } else if (g_eval.map2[G9EV_TEX_2].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_TEX_2], 2u, u, v, val, NULL, NULL);
        glTexCoord2f(val[0], val[1]);
    } else if (g_eval.map2[G9EV_TEX_1].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_TEX_1], 1u, u, v, val, NULL, NULL);
        glTexCoord1f(val[0]);
    }

    if (g_eval.map2[G9EV_VERTEX_4].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_VERTEX_4], 4u, u, v, val,
                     g_eval.auto_normal ? du : NULL,
                     g_eval.auto_normal ? dv : NULL);
        if (g_eval.auto_normal) {
            float tx = val[3] * du[0] - val[0] * du[3];
            float ty = val[3] * du[1] - val[1] * du[3];
            float tz = val[3] * du[2] - val[2] * du[3];
            float bx = val[3] * dv[0] - val[0] * dv[3];
            float by = val[3] * dv[1] - val[1] * dv[3];
            float bz = val[3] * dv[2] - val[2] * dv[3];
            float nx = ty * bz - tz * by;
            float ny = tz * bx - tx * bz;
            float nz = tx * by - ty * bx;
            float len = g9_sqrtf(nx * nx + ny * ny + nz * nz);
            if (len > 1.0e-30f) {
                float inv = 1.0f / len;
                glNormal3f(nx * inv, ny * inv, nz * inv);
            } else {
                glNormal3f(0.0f, 0.0f, 0.0f);
            }
        }
        glVertex4f(val[0], val[1], val[2], val[3]);
    } else if (g_eval.map2[G9EV_VERTEX_3].enabled) {
        ev_eval_map2(&g_eval.map2[G9EV_VERTEX_3], 3u, u, v, val,
                     g_eval.auto_normal ? du : NULL,
                     g_eval.auto_normal ? dv : NULL);
        if (g_eval.auto_normal) {
            float nx = du[1] * dv[2] - du[2] * dv[1];
            float ny = du[2] * dv[0] - du[0] * dv[2];
            float nz = du[0] * dv[1] - du[1] * dv[0];
            float len = g9_sqrtf(nx * nx + ny * ny + nz * nz);
            if (len > 1.0e-30f) {
                float inv = 1.0f / len;
                glNormal3f(nx * inv, ny * inv, nz * inv);
            } else {
                glNormal3f(0.0f, 0.0f, 0.0f);
            }
        }
        glVertex3f(val[0], val[1], val[2]);
    }

    (void)dlist_pause(saved_pause);
}

void APIENTRY glEvalCoord1f(GLfloat u) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(G9DL_EVAL_COORD1F, u);
        if (!dlist_exec_also()) return;
    }
    ev_exec_coord1(u);
}

void APIENTRY glEvalCoord1d(GLdouble u) { glEvalCoord1f((GLfloat)u); }
void APIENTRY glEvalCoord1fv(const GLfloat *u) { if (u) glEvalCoord1f(u[0]); }
void APIENTRY glEvalCoord1dv(const GLdouble *u) { if (u) glEvalCoord1f((GLfloat)u[0]); }

void APIENTRY glEvalCoord2f(GLfloat u, GLfloat v) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f2(G9DL_EVAL_COORD2F, u, v);
        if (!dlist_exec_also()) return;
    }
    ev_exec_coord2(u, v);
}

void APIENTRY glEvalCoord2d(GLdouble u, GLdouble v) { glEvalCoord2f((GLfloat)u, (GLfloat)v); }
void APIENTRY glEvalCoord2fv(const GLfloat *u) { if (u) glEvalCoord2f(u[0], u[1]); }
void APIENTRY glEvalCoord2dv(const GLdouble *u) { if (u) glEvalCoord2f((GLfloat)u[0], (GLfloat)u[1]); }

void APIENTRY glMapGrid1f(GLint un, GLfloat u1, GLfloat u2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1f2(G9DL_MAP_GRID1F, (GLuint)un, u1, u2);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (un <= 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    g_eval.grid1_n = un;
    g_eval.grid1_u1 = u1;
    g_eval.grid1_u2 = u2;
}

void APIENTRY glMapGrid1d(GLint un, GLdouble u1, GLdouble u2) {
    glMapGrid1f(un, (GLfloat)u1, (GLfloat)u2);
}

void APIENTRY glMapGrid2f(GLint un, GLfloat u1, GLfloat u2,
                          GLint vn, GLfloat v1, GLfloat v2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_map_grid2(un, u1, u2, vn, v1, v2);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (un <= 0 || vn <= 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    g_eval.grid2_un = un;
    g_eval.grid2_u1 = u1;
    g_eval.grid2_u2 = u2;
    g_eval.grid2_vn = vn;
    g_eval.grid2_v1 = v1;
    g_eval.grid2_v2 = v2;
}

void APIENTRY glMapGrid2d(GLint un, GLdouble u1, GLdouble u2,
                          GLint vn, GLdouble v1, GLdouble v2) {
    glMapGrid2f(un, (GLfloat)u1, (GLfloat)u2, vn, (GLfloat)v1, (GLfloat)v2);
}

void APIENTRY glEvalPoint1(GLint i) {
    G9GlContext *ctx = active_ctx();
    float u;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_i1(G9DL_EVAL_POINT1, i);
        if (!dlist_exec_also()) return;
    }
    if (i == 0) u = g_eval.grid1_u1;
    else if (i == g_eval.grid1_n) u = g_eval.grid1_u2;
    else u = g_eval.grid1_u1 + ((float)i / (float)g_eval.grid1_n) * (g_eval.grid1_u2 - g_eval.grid1_u1);
    ev_exec_coord1(u);
}

void APIENTRY glEvalPoint2(GLint i, GLint j) {
    G9GlContext *ctx = active_ctx();
    float u, v;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_i2(G9DL_EVAL_POINT2, i, j);
        if (!dlist_exec_also()) return;
    }
    if (i == 0) u = g_eval.grid2_u1;
    else if (i == g_eval.grid2_un) u = g_eval.grid2_u2;
    else u = g_eval.grid2_u1 + ((float)i / (float)g_eval.grid2_un) * (g_eval.grid2_u2 - g_eval.grid2_u1);

    if (j == 0) v = g_eval.grid2_v1;
    else if (j == g_eval.grid2_vn) v = g_eval.grid2_v2;
    else v = g_eval.grid2_v1 + ((float)j / (float)g_eval.grid2_vn) * (g_eval.grid2_v2 - g_eval.grid2_v1);

    ev_exec_coord2(u, v);
}

void APIENTRY glEvalMesh1(GLenum mode, GLint i1, GLint i2) {
    G9GlContext *ctx = active_ctx();
    GLint i;
    int saved_pause;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_eval_mesh1(mode, i1, i2);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode != GL_POINT && mode != GL_LINE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    saved_pause = dlist_pause(1);
    glBegin((mode == GL_POINT) ? GL_POINTS : GL_LINE_STRIP);
    for (i = i1; i <= i2; i++)
        glEvalPoint1(i);
    glEnd();
    (void)dlist_pause(saved_pause);
}

void APIENTRY glEvalMesh2(GLenum mode, GLint i1, GLint i2, GLint j1, GLint j2) {
    G9GlContext *ctx = active_ctx();
    GLint i, j;
    int saved_pause;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_eval_mesh2(mode, i1, i2, j1, j2);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode != GL_POINT && mode != GL_LINE && mode != GL_FILL) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    saved_pause = dlist_pause(1);
    if (mode == GL_POINT) {
        glBegin(GL_POINTS);
        for (j = j1; j <= j2; j++)
            for (i = i1; i <= i2; i++)
                glEvalPoint2(i, j);
        glEnd();
    } else if (mode == GL_LINE) {
        for (j = j1; j <= j2; j++) {
            glBegin(GL_LINE_STRIP);
            for (i = i1; i <= i2; i++)
                glEvalPoint2(i, j);
            glEnd();
        }
        for (i = i1; i <= i2; i++) {
            glBegin(GL_LINE_STRIP);
            for (j = j1; j <= j2; j++)
                glEvalPoint2(i, j);
            glEnd();
        }
    } else {
        for (j = j1; j < j2; j++) {
            glBegin(GL_QUAD_STRIP);
            for (i = i1; i <= i2; i++) {
                glEvalPoint2(i, j);
                glEvalPoint2(i, j + 1);
            }
            glEnd();
        }
    }
    (void)dlist_pause(saved_pause);
}

#endif /* GLASS9X_GL_EVALUATORS_H */
