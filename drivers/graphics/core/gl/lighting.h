/* Glass9x G9XGL fixed-function OpenGL 1.1 vertex lighting and fog.
 *
 * Designed to be #include'd at the END of drivers/graphics/gl/g9xgl.c after
 * removing the legacy glLightfv/glMaterialfv stubs. Uses only freestanding
 * C99 + x87/i486 helpers already present in g9xgl.c (zero CRT, libm, libgcc).
 *
 * Does NOT define glNormal* (owned by core g9xgl.c / sibling agent).
 *
 * Required forward declarations in g9xgl.c (after ClipVert / G9GlContext):
 *   static void light_reset(void);
 *   static int  light_get(GLenum pname, GLfloat *values);
 *   static int  light_enable(GLenum cap, int enabled);
 *   static inline int light_is_enabled(GLenum cap, GLboolean *out_enabled);
 *   static void light_vertex(G9GlContext *ctx, ClipVert *vertex,
 *                            const float *obj_xyzw,
 *                            const float *current_normal);
 */
#ifndef GLASS9X_GL_LIGHTING_H
#define GLASS9X_GL_LIGHTING_H

#define G9L_MAX_LIGHTS 8u

typedef struct {
    int enabled;
    float ambient[4];
    float diffuse[4];
    float specular[4];
    float position[4];       /* Stored in eye coordinates at glLight* time */
    float spot_direction[3]; /* Stored in eye coordinates at glLight* time */
    float spot_exponent;     /* [0, 128] */
    float spot_cutoff;       /* [0, 90] or 180 */
    float spot_cos_cutoff;   /* cos(spot_cutoff deg), or -1 for 180 */
    float const_atten;       /* >= 0 */
    float linear_atten;      /* >= 0 */
    float quad_atten;        /* >= 0 */
} G9LightSource;

typedef struct {
    float ambient[4];
    float diffuse[4];
    float specular[4];
    float emission[4];
    float shininess;         /* [0, 128] */
} G9LightMaterial;

typedef struct {
    int initialized;

    /* Lighting enable & light model */
    int lighting_enabled;
    int normalize_enabled;
    int color_material_enabled;
    GLenum color_material_face;
    GLenum color_material_mode;
    int local_viewer;
    int two_side;            /* Always 0; nonzero rejected with GL_INVALID_OPERATION */
    float model_ambient[4];

    /* 8 fixed-function light sources and front/back material state */
    G9LightSource lights[G9L_MAX_LIGHTS];
    G9LightMaterial front_mat;
    G9LightMaterial back_mat;

    /* Cached upper-left 3x3 modelview and its inverse-transpose normal matrix */
    int norm_mat_valid;
    float cached_mv3[9];
    float normal_mat[9];     /* Row-major 3x3: ne_r = sum_c normal_mat[r*3+c]*n_c */

    /* Fog state */
    int fog_enabled;
    GLenum fog_mode;         /* GL_EXP (default), GL_EXP2, GL_LINEAR */
    float fog_density;       /* >= 0, default 1.0 */
    float fog_start;         /* default 0.0 */
    float fog_end;           /* default 1.0 */
    float fog_index;         /* default 0.0 */
    float fog_color[4];      /* Clamped [0, 1], default (0, 0, 0, 0) */
} G9LightState;

static G9LightState g_light;

/* ---- Freestanding math & conversion helpers (no CRT, no libm, i486) ---- */

static float g9l_clamp01f(float v) {
    if (!(v > 0.0f))
        return 0.0f;
    if (v >= 1.0f)
        return 1.0f;
    return v;
}

static float g9l_fabsf(float v) {
    return (v < 0.0f) ? -v : v;
}

static void g9l_set4(float *dst, float c0, float c1, float c2, float c3) {
    dst[0] = c0;
    dst[1] = c1;
    dst[2] = c2;
    dst[3] = c3;
}

static float g9l_int_to_color(GLint v) {
    double d = (double)v / 2147483647.0;
    if (d < -1.0)
        d = -1.0;
    return (float)d;
}

static GLint g9l_color_to_int(float c) {
    double d;
    if (!(c >= -1.0f)) {
        if (c < -1.0f)
            return (-2147483647 - 1);
        return 0;
    }
    if (c >= 1.0f)
        return 2147483647;
    d = (double)c * 2147483647.0;
    return (d >= 0.0) ? (GLint)(d + 0.5) : (GLint)(d - 0.5);
}

static GLint g9l_float_to_int(float v) {
    double d;
    if (!(v > -2147483648.0f)) {
        if (v <= -2147483648.0f)
            return (-2147483647 - 1);
        return 0;
    }
    if (v >= 2147483520.0f)
        return 2147483647;
    d = (double)v;
    return (d >= 0.0) ? (GLint)(d + 0.5) : (GLint)(d - 0.5);
}

#include "../lighting_math.h"

static void g9l_ensure_init(void) {
    if (!g_light.initialized)
        light_reset();
}

static void g9l_init_material(G9LightMaterial *mat) {
    g9l_set4(mat->ambient,  0.2f, 0.2f, 0.2f, 1.0f);
    g9l_set4(mat->diffuse,  0.8f, 0.8f, 0.8f, 1.0f);
    g9l_set4(mat->specular, 0.0f, 0.0f, 0.0f, 1.0f);
    g9l_set4(mat->emission, 0.0f, 0.0f, 0.0f, 1.0f);
    mat->shininess = 0.0f;
}

/* ---- Core integration hooks called by g9xgl.c ---- */

static void light_reset(void) {
    unsigned i;

    zero_bytes(&g_light, (unsigned)sizeof(g_light));
    g_light.initialized = 1;

    g_light.lighting_enabled = 0;
    g_light.normalize_enabled = 0;
    g_light.color_material_enabled = 0;
    g_light.color_material_face = GL_FRONT_AND_BACK;
    g_light.color_material_mode = GL_AMBIENT_AND_DIFFUSE;
    g_light.local_viewer = 0;
    g_light.two_side = 0;
    g9l_set4(g_light.model_ambient, 0.2f, 0.2f, 0.2f, 1.0f);

    for (i = 0u; i < G9L_MAX_LIGHTS; i++) {
        G9LightSource *lt = &g_light.lights[i];
        lt->enabled = 0;
        g9l_set4(lt->ambient, 0.0f, 0.0f, 0.0f, 1.0f);
        if (i == 0u) {
            g9l_set4(lt->diffuse,  1.0f, 1.0f, 1.0f, 1.0f);
            g9l_set4(lt->specular, 1.0f, 1.0f, 1.0f, 1.0f);
        } else {
            g9l_set4(lt->diffuse,  0.0f, 0.0f, 0.0f, 1.0f);
            g9l_set4(lt->specular, 0.0f, 0.0f, 0.0f, 1.0f);
        }
        g9l_set4(lt->position, 0.0f, 0.0f, 1.0f, 0.0f);
        lt->spot_direction[0] = 0.0f;
        lt->spot_direction[1] = 0.0f;
        lt->spot_direction[2] = -1.0f;
        lt->spot_exponent = 0.0f;
        lt->spot_cutoff = 180.0f;
        lt->spot_cos_cutoff = -1.0f;
        lt->const_atten = 1.0f;
        lt->linear_atten = 0.0f;
        lt->quad_atten = 0.0f;
    }

    g9l_init_material(&g_light.front_mat);
    g9l_init_material(&g_light.back_mat);
    g_light.norm_mat_valid = 0;

    g_light.fog_enabled = 0;
    g_light.fog_mode = GL_EXP;
    g_light.fog_density = 1.0f;
    g_light.fog_start = 0.0f;
    g_light.fog_end = 1.0f;
    g_light.fog_index = 0.0f;
    g9l_set4(g_light.fog_color, 0.0f, 0.0f, 0.0f, 0.0f);
}

static void g9l_apply_material_vec4(GLenum face, GLenum pname,
                                    float c0, float c1, float c2, float c3);

static void light_color_material_sync(const float *rgba) {
    g9l_ensure_init();
    if (!g_light.color_material_enabled || !rgba)
        return;
    g9l_apply_material_vec4(g_light.color_material_face,
                            g_light.color_material_mode,
                            rgba[0], rgba[1], rgba[2], rgba[3]);
}

static int light_fog_active(void) {
    g9l_ensure_init();
    return g_light.fog_enabled ? 1 : 0;
}

static unsigned light_fog_color_argb(void) {
    g9l_ensure_init();
    return pack_argb(g_light.fog_color[0], g_light.fog_color[1], g_light.fog_color[2]);
}

static int light_enable(GLenum cap, int enabled) {
    int flag = enabled ? 1 : 0;

    g9l_ensure_init();
    if (cap == GL_LIGHTING) {
        g_light.lighting_enabled = flag;
        return 1;
    }
    if (cap == GL_NORMALIZE) {
        g_light.normalize_enabled = flag;
        return 1;
    }
    if (cap == GL_COLOR_MATERIAL) {
        g_light.color_material_enabled = flag;
        if (flag) {
            G9GlContext *ctx = active_ctx();
            if (ctx)
                light_color_material_sync(ctx->cur_color);
        }
        return 1;
    }
    if (cap == GL_FOG) {
        g_light.fog_enabled = flag;
        return 1;
    }
    if (cap >= GL_LIGHT0 && cap < (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        g_light.lights[cap - GL_LIGHT0].enabled = flag;
        return 1;
    }
    return 0;
}

static inline int light_is_enabled(GLenum cap, GLboolean *out_enabled) {
    g9l_ensure_init();
    if (cap == GL_LIGHTING) {
        if (out_enabled) *out_enabled = g_light.lighting_enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    if (cap == GL_NORMALIZE) {
        if (out_enabled) *out_enabled = g_light.normalize_enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    if (cap == GL_COLOR_MATERIAL) {
        if (out_enabled) *out_enabled = g_light.color_material_enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    if (cap == GL_FOG) {
        if (out_enabled) *out_enabled = g_light.fog_enabled ? GL_TRUE : GL_FALSE;
        return 1;
    }
    if (cap >= GL_LIGHT0 && cap < (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        if (out_enabled) {
            *out_enabled = g_light.lights[cap - GL_LIGHT0].enabled ? GL_TRUE : GL_FALSE;
        }
        return 1;
    }
    return 0;
}

/* Query lighting/fog state into values[0..3]. Returns component count (1 or 4),
 * or 0 if pname is not owned by lighting/fog. */
static int light_get(GLenum pname, GLfloat *values) {
    g9l_ensure_init();

    if (pname >= GL_LIGHT0 && pname < (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        if (values)
            values[0] = g_light.lights[pname - GL_LIGHT0].enabled ? 1.0f : 0.0f;
        return 1;
    }

    switch (pname) {
    case GL_LIGHTING:
        if (values) values[0] = g_light.lighting_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_NORMALIZE:
        if (values) values[0] = g_light.normalize_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_FOG:
        if (values) values[0] = g_light.fog_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_COLOR_MATERIAL:
        if (values) values[0] = g_light.color_material_enabled ? 1.0f : 0.0f;
        return 1;
    case GL_COLOR_MATERIAL_FACE:
        if (values) values[0] = (GLfloat)g_light.color_material_face;
        return 1;
    case GL_COLOR_MATERIAL_PARAMETER:
        if (values) values[0] = (GLfloat)g_light.color_material_mode;
        return 1;
    case GL_MAX_LIGHTS:
        if (values) values[0] = (GLfloat)G9L_MAX_LIGHTS;
        return 1;
    case GL_LIGHT_MODEL_LOCAL_VIEWER:
        if (values) values[0] = g_light.local_viewer ? 1.0f : 0.0f;
        return 1;
    case GL_LIGHT_MODEL_TWO_SIDE:
        if (values) values[0] = 0.0f;
        return 1;
    case GL_LIGHT_MODEL_AMBIENT:
        if (values) {
            values[0] = g_light.model_ambient[0];
            values[1] = g_light.model_ambient[1];
            values[2] = g_light.model_ambient[2];
            values[3] = g_light.model_ambient[3];
        }
        return 4;
    case GL_FOG_MODE:
        if (values) values[0] = (GLfloat)g_light.fog_mode;
        return 1;
    case GL_FOG_DENSITY:
        if (values) values[0] = g_light.fog_density;
        return 1;
    case GL_FOG_START:
        if (values) values[0] = g_light.fog_start;
        return 1;
    case GL_FOG_END:
        if (values) values[0] = g_light.fog_end;
        return 1;
    case GL_FOG_INDEX:
        if (values) values[0] = g_light.fog_index;
        return 1;
    case GL_FOG_COLOR:
        if (values) {
            values[0] = g_light.fog_color[0];
            values[1] = g_light.fog_color[1];
            values[2] = g_light.fog_color[2];
            values[3] = g_light.fog_color[3];
        }
        return 4;
    default:
        return 0;
    }
}

/* ---- Normal transform & per-vertex lighting + fog evaluation ---- */

static void g9l_update_normal_matrix(const float *m) {
    float cur[9];
    int same = g_light.norm_mat_valid;
    unsigned i;

    cur[0] = m[0]; cur[1] = m[4]; cur[2] = m[8];
    cur[3] = m[1]; cur[4] = m[5]; cur[5] = m[9];
    cur[6] = m[2]; cur[7] = m[6]; cur[8] = m[10];

    if (same) {
        for (i = 0u; i < 9u; i++) {
            if (cur[i] != g_light.cached_mv3[i]) {
                same = 0;
                break;
            }
        }
    }
    if (same)
        return;

    for (i = 0u; i < 9u; i++)
        g_light.cached_mv3[i] = cur[i];

    {
        double a00 = (double)cur[0], a01 = (double)cur[1], a02 = (double)cur[2];
        double a10 = (double)cur[3], a11 = (double)cur[4], a12 = (double)cur[5];
        double a20 = (double)cur[6], a21 = (double)cur[7], a22 = (double)cur[8];

        /* Cofactor matrix C of upper-left 3x3 A: (A^-1)^T = C / det(A). */
        double c00 = a11 * a22 - a12 * a21;
        double c01 = a12 * a20 - a10 * a22;
        double c02 = a10 * a21 - a11 * a20;

        double c10 = a02 * a21 - a01 * a22;
        double c11 = a00 * a22 - a02 * a20;
        double c12 = a01 * a20 - a00 * a21;

        double c20 = a01 * a12 - a02 * a11;
        double c21 = a02 * a10 - a00 * a12;
        double c22 = a00 * a11 - a01 * a10;

        double det = a00 * c00 + a01 * c01 + a02 * c02;
        double abs_det = (det < 0.0) ? -det : det;
        double inv_det = (abs_det > 1.0e-300) ? (1.0 / det) : 1.0;

        g_light.normal_mat[0] = (float)(c00 * inv_det);
        g_light.normal_mat[1] = (float)(c01 * inv_det);
        g_light.normal_mat[2] = (float)(c02 * inv_det);
        g_light.normal_mat[3] = (float)(c10 * inv_det);
        g_light.normal_mat[4] = (float)(c11 * inv_det);
        g_light.normal_mat[5] = (float)(c12 * inv_det);
        g_light.normal_mat[6] = (float)(c20 * inv_det);
        g_light.normal_mat[7] = (float)(c21 * inv_det);
        g_light.normal_mat[8] = (float)(c22 * inv_det);
    }

    g_light.norm_mat_valid = 1;
}

static void light_vertex(G9GlContext *ctx, ClipVert *vertex,
                         const float *obj_xyzw, const float *current_normal) {
    const float *m;
    float ex, ey, ez, ew;
    float vx, vy, vz;

    g9l_ensure_init();
    if (!ctx || !vertex || !obj_xyzw)
        return;
    if (!g_light.lighting_enabled && !g_light.fog_enabled)
        return;

    m = ctx->mv_stack[ctx->mv_top];
    ex = m[0] * obj_xyzw[0] + m[4] * obj_xyzw[1] + m[8]  * obj_xyzw[2] + m[12] * obj_xyzw[3];
    ey = m[1] * obj_xyzw[0] + m[5] * obj_xyzw[1] + m[9]  * obj_xyzw[2] + m[13] * obj_xyzw[3];
    ez = m[2] * obj_xyzw[0] + m[6] * obj_xyzw[1] + m[10] * obj_xyzw[2] + m[14] * obj_xyzw[3];
    ew = m[3] * obj_xyzw[0] + m[7] * obj_xyzw[1] + m[11] * obj_xyzw[2] + m[15] * obj_xyzw[3];

    if (ew == 1.0f) {
        vx = ex;
        vy = ey;
        vz = ez;
    } else if (g9l_fabsf(ew) > 1.0e-30f) {
        float inv_ew = 1.0f / ew;
        vx = ex * inv_ew;
        vy = ey * inv_ew;
        vz = ez * inv_ew;
    } else {
        vx = ex;
        vy = ey;
        vz = ez;
    }

    if (g_light.lighting_enabled) {
        const G9LightMaterial *mat = &g_light.front_mat;
        const float *nm;
        float onx = current_normal ? current_normal[0] : 0.0f;
        float ony = current_normal ? current_normal[1] : 0.0f;
        float onz = current_normal ? current_normal[2] : 1.0f;
        float nx, ny, nz;
        float view_x, view_y, view_z;
        float sum_r, sum_g, sum_b;
        unsigned i;

        g9l_update_normal_matrix(m);
        nm = g_light.normal_mat;
        nx = nm[0] * onx + nm[1] * ony + nm[2] * onz;
        ny = nm[3] * onx + nm[4] * ony + nm[5] * onz;
        nz = nm[6] * onx + nm[7] * ony + nm[8] * onz;

        if (!is_finite_f(nx) || !is_finite_f(ny) || !is_finite_f(nz)) {
            nx = 0.0f;
            ny = 0.0f;
            nz = 0.0f;
        } else if (g_light.normalize_enabled) {
            float nlen = g9_sqrtf(nx * nx + ny * ny + nz * nz);
            if (nlen > 1.0e-30f) {
                float inv_nlen = 1.0f / nlen;
                nx *= inv_nlen;
                ny *= inv_nlen;
                nz *= inv_nlen;
            } else {
                nx = 0.0f;
                ny = 0.0f;
                nz = 0.0f;
            }
        }

        if (g_light.local_viewer) {
            float vlen = g9_sqrtf(vx * vx + vy * vy + vz * vz);
            if (vlen > 1.0e-30f) {
                float inv_vlen = -1.0f / vlen;
                view_x = vx * inv_vlen;
                view_y = vy * inv_vlen;
                view_z = vz * inv_vlen;
            } else {
                view_x = 0.0f;
                view_y = 0.0f;
                view_z = 1.0f;
            }
        } else {
            view_x = 0.0f;
            view_y = 0.0f;
            view_z = 1.0f;
        }

        sum_r = mat->emission[0] + mat->ambient[0] * g_light.model_ambient[0];
        sum_g = mat->emission[1] + mat->ambient[1] * g_light.model_ambient[1];
        sum_b = mat->emission[2] + mat->ambient[2] * g_light.model_ambient[2];

        for (i = 0u; i < G9L_MAX_LIGHTS; i++) {
            const G9LightSource *lt = &g_light.lights[i];
            float lx, ly, lz;
            float att = 1.0f;
            float spot = 1.0f;
            float f_att;
            float lr, lg, lb;
            float ndotl;

            if (!lt->enabled)
                continue;

            if (lt->position[3] == 0.0f || !(g9l_fabsf(lt->position[3]) > 1.0e-30f)) {
                /* Directional light at infinity: no distance attenuation or spotlight. */
                float llen = g9_sqrtf(lt->position[0] * lt->position[0] +
                                      lt->position[1] * lt->position[1] +
                                      lt->position[2] * lt->position[2]);
                if (llen > 1.0e-30f) {
                    float inv_llen = 1.0f / llen;
                    lx = lt->position[0] * inv_llen;
                    ly = lt->position[1] * inv_llen;
                    lz = lt->position[2] * inv_llen;
                } else {
                    lx = 0.0f;
                    ly = 0.0f;
                    lz = 0.0f;
                }
            } else {
                /* Positional light: vector from vertex to light, attenuation, spotlight. */
                float inv_lw = 1.0f / lt->position[3];
                float plx = lt->position[0] * inv_lw;
                float ply = lt->position[1] * inv_lw;
                float plz = lt->position[2] * inv_lw;
                float dx = plx - vx;
                float dy = ply - vy;
                float dz = plz - vz;
                float dist = g9_sqrtf(dx * dx + dy * dy + dz * dz);
                float denom = lt->const_atten +
                              lt->linear_atten * dist +
                              lt->quad_atten * dist * dist;

                if (dist > 1.0e-30f) {
                    float inv_d = 1.0f / dist;
                    lx = dx * inv_d;
                    ly = dy * inv_d;
                    lz = dz * inv_d;
                } else {
                    lx = 0.0f;
                    ly = 0.0f;
                    lz = 0.0f;
                }
                att = (denom > 1.0e-30f) ? (1.0f / denom) : 0.0f;

                if (lt->spot_cutoff != 180.0f) {
                    float sdx = lt->spot_direction[0];
                    float sdy = lt->spot_direction[1];
                    float sdz = lt->spot_direction[2];
                    float slen = g9_sqrtf(sdx * sdx + sdy * sdy + sdz * sdz);
                    float spot_dot = 0.0f;
                    if (slen > 1.0e-30f) {
                        float inv_slen = 1.0f / slen;
                        /* Vector from light to vertex is -L. */
                        spot_dot = ((-lx) * sdx + (-ly) * sdy + (-lz) * sdz) * inv_slen;
                    }
                    if (spot_dot < lt->spot_cos_cutoff || spot_dot < 0.0f) {
                        spot = 0.0f;
                    } else if (lt->spot_exponent == 0.0f) {
                        spot = 1.0f;
                    } else {
                        spot = g9l_powf(spot_dot, lt->spot_exponent);
                    }
                }
            }

            f_att = att * spot;
            if (!(f_att > 0.0f))
                continue;

            lr = mat->ambient[0] * lt->ambient[0];
            lg = mat->ambient[1] * lt->ambient[1];
            lb = mat->ambient[2] * lt->ambient[2];

            ndotl = nx * lx + ny * ly + nz * lz;
            if (ndotl > 0.0f) {
                float hx, hy, hz, hlen, ndoth, spec;

                lr += ndotl * mat->diffuse[0] * lt->diffuse[0];
                lg += ndotl * mat->diffuse[1] * lt->diffuse[1];
                lb += ndotl * mat->diffuse[2] * lt->diffuse[2];

                hx = lx + view_x;
                hy = ly + view_y;
                hz = lz + view_z;
                hlen = g9_sqrtf(hx * hx + hy * hy + hz * hz);
                ndoth = (hlen > 1.0e-30f)
                            ? ((nx * hx + ny * hy + nz * hz) / hlen)
                            : 0.0f;
                if (mat->shininess == 0.0f) {
                    spec = 1.0f;
                } else if (ndoth > 0.0f) {
                    spec = g9l_powf(ndoth, mat->shininess);
                } else {
                    spec = 0.0f;
                }

                lr += spec * mat->specular[0] * lt->specular[0];
                lg += spec * mat->specular[1] * lt->specular[1];
                lb += spec * mat->specular[2] * lt->specular[2];
            }

            sum_r += f_att * lr;
            sum_g += f_att * lg;
            sum_b += f_att * lb;
        }

        vertex->r = g9l_clamp01f(sum_r);
        vertex->g = g9l_clamp01f(sum_g);
        vertex->b = g9l_clamp01f(sum_b);
        /* OpenGL 1.1 Section 2.13.1: lit alpha is material diffuse alpha. */
        vertex->a = g9l_clamp01f(mat->diffuse[3]);
    }

    if (g_light.fog_enabled) {
        float c = g9l_fabsf(vz);
        float f = 1.0f;
        float one_minus_f;

        if (!is_finite_f(c))
            c = 0.0f;

        if (g_light.fog_mode == GL_LINEAR) {
            float span = g_light.fog_end - g_light.fog_start;
            if (g9l_fabsf(span) > 1.0e-30f)
                f = (g_light.fog_end - c) / span;
            else
                f = (c <= g_light.fog_start) ? 1.0f : 0.0f;
        } else if (g_light.fog_mode == GL_EXP) {
            f = g9l_expf(-((double)g_light.fog_density * (double)c));
        } else { /* GL_EXP2 */
            double dc = (double)g_light.fog_density * (double)c;
            f = g9l_expf(-(dc * dc));
        }

        f = g9l_clamp01f(f);
        vertex->fog = f;
        one_minus_f = 1.0f - f;

        /* For textured triangles, G9_FOG blends post-texture in hardware
         * (raster.h) so GL_REPLACE and GL_MODULATE both fog accurately.
         * Untextured draws keep per-vertex fog so legacy G9_DRAW traces
         * stay bit-identical. */
        if (!ctx->tex2d_enabled && !ctx->tex1d_enabled) {
            /* OpenGL 1.1 Section 3.10: fog blends RGB only; alpha is untouched. */
            vertex->r = g9l_clamp01f(f * vertex->r + one_minus_f * g_light.fog_color[0]);
            vertex->g = g9l_clamp01f(f * vertex->g + one_minus_f * g_light.fog_color[1]);
            vertex->b = g9l_clamp01f(f * vertex->b + one_minus_f * g_light.fog_color[2]);
        }
    } else {
        vertex->fog = 1.0f;
    }
}

static void light_eval_raster_color(float xe, float ye, float ze, float we,
                                    float *out_rgba) {
    G9GlContext *ctx = active_ctx();
    g9l_ensure_init();
    if (!ctx) return;
    if (!g_light.lighting_enabled) {
        out_rgba[0] = clamp01f(ctx->cur_color[0]);
        out_rgba[1] = clamp01f(ctx->cur_color[1]);
        out_rgba[2] = clamp01f(ctx->cur_color[2]);
        out_rgba[3] = clamp01f(ctx->cur_color[3]);
        return;
    }
    {
        /* Temporarily evaluate lighting in eye space via a synthetic ClipVert. */
        ClipVert cv;
        int saved_fog = g_light.fog_enabled;
        const float *m = ctx->mv_stack[ctx->mv_top];
        float saved_m[16];
        float eye_pt[4];
        eye_pt[0] = xe; eye_pt[1] = ye; eye_pt[2] = ze; eye_pt[3] = we;
        g9l_update_normal_matrix(m);
        copy_mat(saved_m, m);
        /* Evaluate with pre-transformed eye point while preserving cached normal_mat. */
        cv.r = clamp01f(ctx->cur_color[0]);
        cv.g = clamp01f(ctx->cur_color[1]);
        cv.b = clamp01f(ctx->cur_color[2]);
        cv.a = clamp01f(ctx->cur_color[3]);
        cv.fog = 1.0f;
        g_light.fog_enabled = 0;
        {
            /* Direct eye-space evaluation reusing the exact normal matrix from mv. */
            float id[16];
            float saved_nmat[9];
            unsigned k;
            for (k = 0u; k < 9u; k++) saved_nmat[k] = g_light.normal_mat[k];
            identity_mat(id);
            copy_mat(ctx->mv_stack[ctx->mv_top], id);
            g_light.norm_mat_valid = 1;
            for (k = 0u; k < 9u; k++) {
                g_light.cached_mv3[k] = (k == 0u || k == 4u || k == 8u) ? 1.0f : 0.0f;
                g_light.normal_mat[k] = saved_nmat[k];
            }
            light_vertex(ctx, &cv, eye_pt, ctx->cur_normal);
            copy_mat(ctx->mv_stack[ctx->mv_top], saved_m);
            g_light.norm_mat_valid = 0;
        }
        g_light.fog_enabled = saved_fog;
        out_rgba[0] = cv.r;
        out_rgba[1] = cv.g;
        out_rgba[2] = cv.b;
        out_rgba[3] = cv.a;
    }
}

void APIENTRY glColorMaterial(GLenum face, GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_COLOR_MATERIAL, face, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    g9l_ensure_init();
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (mode != GL_EMISSION && mode != GL_AMBIENT && mode != GL_DIFFUSE &&
        mode != GL_SPECULAR && mode != GL_AMBIENT_AND_DIFFUSE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    g_light.color_material_face = face;
    g_light.color_material_mode = mode;
    if (g_light.color_material_enabled)
        light_color_material_sync(ctx->cur_color);
}

/* ---- Internal parameter setters with strict OpenGL 1.1 validation ---- */

static int g9l_set_light_scalar(G9GlContext *ctx, G9LightSource *lt,
                                GLenum pname, float val) {
    switch (pname) {
    case GL_SPOT_EXPONENT:
        if (!(val >= 0.0f && val <= 128.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
            return 1;
        }
        lt->spot_exponent = val;
        return 1;
    case GL_SPOT_CUTOFF:
        if (!((val >= 0.0f && val <= 90.0f) || val == 180.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
            return 1;
        }
        lt->spot_cutoff = val;
        if (val == 180.0f) {
            lt->spot_cos_cutoff = -1.0f;
        } else if (val == 90.0f) {
            lt->spot_cos_cutoff = 0.0f;
        } else if (val == 0.0f) {
            lt->spot_cos_cutoff = 1.0f;
        } else {
            float s_ign, c_val;
            g9_sincos_deg((double)val, &s_ign, &c_val);
            lt->spot_cos_cutoff = c_val;
        }
        return 1;
    case GL_CONSTANT_ATTENUATION:
        if (!(val >= 0.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
            return 1;
        }
        lt->const_atten = val;
        return 1;
    case GL_LINEAR_ATTENUATION:
        if (!(val >= 0.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
            return 1;
        }
        lt->linear_atten = val;
        return 1;
    case GL_QUADRATIC_ATTENUATION:
        if (!(val >= 0.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
            return 1;
        }
        lt->quad_atten = val;
        return 1;
    default:
        return 0;
    }
}

static void g9l_apply_material_vec4(GLenum face, GLenum pname,
                                    float c0, float c1, float c2, float c3) {
    int do_front = (face == GL_FRONT || face == GL_FRONT_AND_BACK);
    int do_back = (face == GL_BACK || face == GL_FRONT_AND_BACK);

    if (do_front) {
        if (pname == GL_AMBIENT || pname == GL_AMBIENT_AND_DIFFUSE)
            g9l_set4(g_light.front_mat.ambient, c0, c1, c2, c3);
        if (pname == GL_DIFFUSE || pname == GL_AMBIENT_AND_DIFFUSE)
            g9l_set4(g_light.front_mat.diffuse, c0, c1, c2, c3);
        if (pname == GL_SPECULAR)
            g9l_set4(g_light.front_mat.specular, c0, c1, c2, c3);
        if (pname == GL_EMISSION)
            g9l_set4(g_light.front_mat.emission, c0, c1, c2, c3);
    }
    if (do_back) {
        if (pname == GL_AMBIENT || pname == GL_AMBIENT_AND_DIFFUSE)
            g9l_set4(g_light.back_mat.ambient, c0, c1, c2, c3);
        if (pname == GL_DIFFUSE || pname == GL_AMBIENT_AND_DIFFUSE)
            g9l_set4(g_light.back_mat.diffuse, c0, c1, c2, c3);
        if (pname == GL_SPECULAR)
            g9l_set4(g_light.back_mat.specular, c0, c1, c2, c3);
        if (pname == GL_EMISSION)
            g9l_set4(g_light.back_mat.emission, c0, c1, c2, c3);
    }
}

static void g9l_set_material_shininess(G9GlContext *ctx, GLenum face, float val) {
    if (!(val >= 0.0f && val <= 128.0f)) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (face == GL_FRONT || face == GL_FRONT_AND_BACK)
        g_light.front_mat.shininess = val;
    if (face == GL_BACK || face == GL_FRONT_AND_BACK)
        g_light.back_mat.shininess = val;
}

/* =========================================================================
 * OpenGL 1.1 Lighting, Material, LightModel & Fog Public Entry Points
 * ========================================================================= */

void APIENTRY glLightf(GLenum light, GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();
    G9LightSource *lt;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u2f1(G9DL_LIGHTF, light, pname, param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    if (light < GL_LIGHT0 || light >= (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    lt = &g_light.lights[light - GL_LIGHT0];
    if (!g9l_set_light_scalar(ctx, lt, pname, param))
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glLighti(GLenum light, GLenum pname, GLint param) {
    glLightf(light, pname, (GLfloat)param);
}

void APIENTRY glLightfv(GLenum light, GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    G9LightSource *lt;
    const float *m;

    if (!ctx)
        return;
    if (dlist_compiling()) {
        if (params) {
            float fv[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            if (pname == GL_AMBIENT || pname == GL_DIFFUSE ||
                pname == GL_SPECULAR || pname == GL_POSITION) {
                fv[0] = params[0]; fv[1] = params[1]; fv[2] = params[2]; fv[3] = params[3];
            } else if (pname == GL_SPOT_DIRECTION) {
                fv[0] = params[0]; fv[1] = params[1]; fv[2] = params[2];
            } else {
                fv[0] = params[0];
            }
            dlist_rec_u2f4(G9DL_LIGHTFV, light, pname, fv);
        }
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    if (light < GL_LIGHT0 || light >= (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    lt = &g_light.lights[light - GL_LIGHT0];
    if (g9l_set_light_scalar(ctx, lt, pname, params[0]))
        return;

    switch (pname) {
    case GL_AMBIENT:
        g9l_set4(lt->ambient, params[0], params[1], params[2], params[3]);
        break;
    case GL_DIFFUSE:
        g9l_set4(lt->diffuse, params[0], params[1], params[2], params[3]);
        break;
    case GL_SPECULAR:
        g9l_set4(lt->specular, params[0], params[1], params[2], params[3]);
        break;
    case GL_POSITION:
        m = ctx->mv_stack[ctx->mv_top];
        lt->position[0] = m[0] * params[0] + m[4] * params[1] + m[8]  * params[2] + m[12] * params[3];
        lt->position[1] = m[1] * params[0] + m[5] * params[1] + m[9]  * params[2] + m[13] * params[3];
        lt->position[2] = m[2] * params[0] + m[6] * params[1] + m[10] * params[2] + m[14] * params[3];
        lt->position[3] = m[3] * params[0] + m[7] * params[1] + m[11] * params[2] + m[15] * params[3];
        break;
    case GL_SPOT_DIRECTION:
        m = ctx->mv_stack[ctx->mv_top];
        /* OpenGL 1.1 Section 2.13.2: transformed by upper-left 3x3 of modelview. */
        lt->spot_direction[0] = m[0] * params[0] + m[4] * params[1] + m[8]  * params[2];
        lt->spot_direction[1] = m[1] * params[0] + m[5] * params[1] + m[9]  * params[2];
        lt->spot_direction[2] = m[2] * params[0] + m[6] * params[1] + m[10] * params[2];
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glLightiv(GLenum light, GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (light < GL_LIGHT0 || light >= (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
        fv[0] = g9l_int_to_color(params[0]);
        fv[1] = g9l_int_to_color(params[1]);
        fv[2] = g9l_int_to_color(params[2]);
        fv[3] = g9l_int_to_color(params[3]);
        glLightfv(light, pname, fv);
        break;
    case GL_POSITION:
        fv[0] = (GLfloat)params[0];
        fv[1] = (GLfloat)params[1];
        fv[2] = (GLfloat)params[2];
        fv[3] = (GLfloat)params[3];
        glLightfv(light, pname, fv);
        break;
    case GL_SPOT_DIRECTION:
        fv[0] = (GLfloat)params[0];
        fv[1] = (GLfloat)params[1];
        fv[2] = (GLfloat)params[2];
        glLightfv(light, pname, fv);
        break;
    case GL_SPOT_EXPONENT:
    case GL_SPOT_CUTOFF:
    case GL_CONSTANT_ATTENUATION:
    case GL_LINEAR_ATTENUATION:
    case GL_QUADRATIC_ATTENUATION:
        glLightf(light, pname, (GLfloat)params[0]);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glGetLightfv(GLenum light, GLenum pname, GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    const G9LightSource *lt;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    if (light < GL_LIGHT0 || light >= (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    lt = &g_light.lights[light - GL_LIGHT0];
    switch (pname) {
    case GL_AMBIENT:
        g9l_set4(params, lt->ambient[0], lt->ambient[1], lt->ambient[2], lt->ambient[3]);
        break;
    case GL_DIFFUSE:
        g9l_set4(params, lt->diffuse[0], lt->diffuse[1], lt->diffuse[2], lt->diffuse[3]);
        break;
    case GL_SPECULAR:
        g9l_set4(params, lt->specular[0], lt->specular[1], lt->specular[2], lt->specular[3]);
        break;
    case GL_POSITION:
        g9l_set4(params, lt->position[0], lt->position[1], lt->position[2], lt->position[3]);
        break;
    case GL_SPOT_DIRECTION:
        params[0] = lt->spot_direction[0];
        params[1] = lt->spot_direction[1];
        params[2] = lt->spot_direction[2];
        break;
    case GL_SPOT_EXPONENT:
        params[0] = lt->spot_exponent;
        break;
    case GL_SPOT_CUTOFF:
        params[0] = lt->spot_cutoff;
        break;
    case GL_CONSTANT_ATTENUATION:
        params[0] = lt->const_atten;
        break;
    case GL_LINEAR_ATTENUATION:
        params[0] = lt->linear_atten;
        break;
    case GL_QUADRATIC_ATTENUATION:
        params[0] = lt->quad_atten;
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glGetLightiv(GLenum light, GLenum pname, GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (light < GL_LIGHT0 || light >= (GLenum)(GL_LIGHT0 + G9L_MAX_LIGHTS)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    prev_err = ctx->error;
    glGetLightfv(light, pname, fv);
    if (ctx->error != prev_err)
        return;

    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
        params[0] = g9l_color_to_int(fv[0]);
        params[1] = g9l_color_to_int(fv[1]);
        params[2] = g9l_color_to_int(fv[2]);
        params[3] = g9l_color_to_int(fv[3]);
        break;
    case GL_POSITION:
        params[0] = g9l_float_to_int(fv[0]);
        params[1] = g9l_float_to_int(fv[1]);
        params[2] = g9l_float_to_int(fv[2]);
        params[3] = g9l_float_to_int(fv[3]);
        break;
    case GL_SPOT_DIRECTION:
        params[0] = g9l_float_to_int(fv[0]);
        params[1] = g9l_float_to_int(fv[1]);
        params[2] = g9l_float_to_int(fv[2]);
        break;
    default:
        params[0] = g9l_float_to_int(fv[0]);
        break;
    }
}

/* OpenGL 1.1 Section 2.6.3: glMaterial* IS permitted inside glBegin/glEnd. */
void APIENTRY glMaterialf(GLenum face, GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u2f1(G9DL_MATERIALF, face, pname, param);
        if (!dlist_exec_also()) return;
    }
    g9l_ensure_init();
    native_replay(ctx);
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (pname == GL_SHININESS) {
        g9l_set_material_shininess(ctx, face, param);
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glMateriali(GLenum face, GLenum pname, GLint param) {
    glMaterialf(face, pname, (GLfloat)param);
}

void APIENTRY glMaterialfv(GLenum face, GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        if (params) {
            float fv[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            if (pname == GL_SHININESS) {
                fv[0] = params[0];
            } else {
                fv[0] = params[0]; fv[1] = params[1]; fv[2] = params[2]; fv[3] = params[3];
            }
            dlist_rec_u2f4(G9DL_MATERIALFV, face, pname, fv);
        }
        if (!dlist_exec_also()) return;
    }
    g9l_ensure_init();
    native_replay(ctx);
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
    case GL_EMISSION:
    case GL_AMBIENT_AND_DIFFUSE:
        g9l_apply_material_vec4(face, pname, params[0], params[1], params[2], params[3]);
        break;
    case GL_SHININESS:
        g9l_set_material_shininess(ctx, face, params[0]);
        break;
    case GL_COLOR_INDEXES:
        /* Context is RGBA-only; reject color-index material cleanly. */
        set_error(ctx, GL_INVALID_OPERATION);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glMaterialiv(GLenum face, GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];

    if (!ctx)
        return;
    if (dlist_compiling()) {
        if (params) {
            float dl_fv[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            if (pname == GL_SHININESS) {
                dl_fv[0] = (GLfloat)params[0];
            } else {
                dl_fv[0] = g9l_int_to_color(params[0]);
                dl_fv[1] = g9l_int_to_color(params[1]);
                dl_fv[2] = g9l_int_to_color(params[2]);
                dl_fv[3] = g9l_int_to_color(params[3]);
            }
            dlist_rec_u2f4(G9DL_MATERIALFV, face, pname, dl_fv);
        }
        if (!dlist_exec_also()) return;
    }
    g9l_ensure_init();
    native_replay(ctx);
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    switch (pname) {
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
    case GL_EMISSION:
    case GL_AMBIENT_AND_DIFFUSE:
        fv[0] = g9l_int_to_color(params[0]);
        fv[1] = g9l_int_to_color(params[1]);
        fv[2] = g9l_int_to_color(params[2]);
        fv[3] = g9l_int_to_color(params[3]);
        g9l_apply_material_vec4(face, pname, fv[0], fv[1], fv[2], fv[3]);
        break;
    case GL_SHININESS:
        g9l_set_material_shininess(ctx, face, (GLfloat)params[0]);
        break;
    case GL_COLOR_INDEXES:
        set_error(ctx, GL_INVALID_OPERATION);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glGetMaterialfv(GLenum face, GLenum pname, GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    const G9LightMaterial *mat;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    if (face != GL_FRONT && face != GL_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    mat = (face == GL_FRONT) ? &g_light.front_mat : &g_light.back_mat;
    switch (pname) {
    case GL_AMBIENT:
        g9l_set4(params, mat->ambient[0], mat->ambient[1], mat->ambient[2], mat->ambient[3]);
        break;
    case GL_DIFFUSE:
        g9l_set4(params, mat->diffuse[0], mat->diffuse[1], mat->diffuse[2], mat->diffuse[3]);
        break;
    case GL_SPECULAR:
        g9l_set4(params, mat->specular[0], mat->specular[1], mat->specular[2], mat->specular[3]);
        break;
    case GL_EMISSION:
        g9l_set4(params, mat->emission[0], mat->emission[1], mat->emission[2], mat->emission[3]);
        break;
    case GL_SHININESS:
        params[0] = mat->shininess;
        break;
    case GL_COLOR_INDEXES:
        set_error(ctx, GL_INVALID_OPERATION);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glGetMaterialiv(GLenum face, GLenum pname, GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (face != GL_FRONT && face != GL_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    prev_err = ctx->error;
    glGetMaterialfv(face, pname, fv);
    if (ctx->error != prev_err)
        return;

    if (pname == GL_SHININESS) {
        params[0] = g9l_float_to_int(fv[0]);
    } else {
        params[0] = g9l_color_to_int(fv[0]);
        params[1] = g9l_color_to_int(fv[1]);
        params[2] = g9l_color_to_int(fv[2]);
        params[3] = g9l_color_to_int(fv[3]);
    }
}

void APIENTRY glLightModeli(GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_LIGHT_MODELF, pname, (float)param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    switch (pname) {
    case GL_LIGHT_MODEL_LOCAL_VIEWER:
        g_light.local_viewer = (param != 0) ? 1 : 0;
        break;
    case GL_LIGHT_MODEL_TWO_SIDE:
        if (param == 0) {
            g_light.two_side = 0;
        } else {
            /* Two-sided lighting requires dual front/back colors across clipping
             * and face selection; reject nonzero instead of false success. */
            set_error(ctx, GL_INVALID_OPERATION);
        }
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glLightModelf(GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_LIGHT_MODELF, pname, param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    switch (pname) {
    case GL_LIGHT_MODEL_LOCAL_VIEWER:
        g_light.local_viewer = (param != 0.0f) ? 1 : 0;
        break;
    case GL_LIGHT_MODEL_TWO_SIDE:
        if (param == 0.0f) {
            g_light.two_side = 0;
        } else {
            set_error(ctx, GL_INVALID_OPERATION);
        }
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glLightModelfv(GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        if (dlist_compiling()) {
            if (params) dlist_rec_u1f4(G9DL_LIGHT_MODELFV, pname, params);
            if (!dlist_exec_also()) return;
        }
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    g9l_ensure_init();
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        g9l_set4(g_light.model_ambient, params[0], params[1], params[2], params[3]);
    } else {
        glLightModelf(pname, params[0]);
    }
}

void APIENTRY glLightModeliv(GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        if (dlist_compiling()) {
            if (params) {
                float fv[4];
                fv[0] = g9l_int_to_color(params[0]);
                fv[1] = g9l_int_to_color(params[1]);
                fv[2] = g9l_int_to_color(params[2]);
                fv[3] = g9l_int_to_color(params[3]);
                dlist_rec_u1f4(G9DL_LIGHT_MODELFV, pname, fv);
            }
            if (!dlist_exec_also()) return;
        }
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    g9l_ensure_init();
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        g9l_set4(g_light.model_ambient,
                 g9l_int_to_color(params[0]),
                 g9l_int_to_color(params[1]),
                 g9l_int_to_color(params[2]),
                 g9l_int_to_color(params[3]));
    } else {
        glLightModeli(pname, params[0]);
    }
}

void APIENTRY glFogi(GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_FOGF, pname, (float)param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    switch (pname) {
    case GL_FOG_MODE:
        if (param == (GLint)GL_LINEAR ||
            param == (GLint)GL_EXP ||
            param == (GLint)GL_EXP2) {
            g_light.fog_mode = (GLenum)param;
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
        break;
    case GL_FOG_DENSITY:
        if (param < 0) {
            set_error(ctx, GL_INVALID_VALUE);
        } else {
            g_light.fog_density = (float)param;
        }
        break;
    case GL_FOG_START:
        g_light.fog_start = (float)param;
        break;
    case GL_FOG_END:
        g_light.fog_end = (float)param;
        break;
    case GL_FOG_INDEX:
        /* Context is RGBA-only; reject color-index fog cleanly. */
        set_error(ctx, GL_INVALID_OPERATION);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glFogf(GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_FOGF, pname, param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    g9l_ensure_init();
    switch (pname) {
    case GL_FOG_MODE:
        if (param == (GLfloat)GL_LINEAR) {
            g_light.fog_mode = GL_LINEAR;
        } else if (param == (GLfloat)GL_EXP) {
            g_light.fog_mode = GL_EXP;
        } else if (param == (GLfloat)GL_EXP2) {
            g_light.fog_mode = GL_EXP2;
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
        break;
    case GL_FOG_DENSITY:
        if (!(param >= 0.0f)) {
            set_error(ctx, GL_INVALID_VALUE);
        } else {
            g_light.fog_density = param;
        }
        break;
    case GL_FOG_START:
        g_light.fog_start = param;
        break;
    case GL_FOG_END:
        g_light.fog_end = param;
        break;
    case GL_FOG_INDEX:
        set_error(ctx, GL_INVALID_OPERATION);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glFogfv(GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (pname == GL_FOG_COLOR) {
        if (dlist_compiling()) {
            if (params) dlist_rec_u1f4(G9DL_FOGFV, pname, params);
            if (!dlist_exec_also()) return;
        }
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    g9l_ensure_init();
    if (pname == GL_FOG_COLOR) {
        g9l_set4(g_light.fog_color,
                 g9l_clamp01f(params[0]),
                 g9l_clamp01f(params[1]),
                 g9l_clamp01f(params[2]),
                 g9l_clamp01f(params[3]));
    } else {
        glFogf(pname, params[0]);
    }
}

void APIENTRY glFogiv(GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();

    if (!ctx)
        return;
    if (pname == GL_FOG_COLOR) {
        if (dlist_compiling()) {
            if (params) {
                float fv[4];
                fv[0] = g9l_int_to_color(params[0]);
                fv[1] = g9l_int_to_color(params[1]);
                fv[2] = g9l_int_to_color(params[2]);
                fv[3] = g9l_int_to_color(params[3]);
                dlist_rec_u1f4(G9DL_FOGFV, pname, fv);
            }
            if (!dlist_exec_also()) return;
        }
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    g9l_ensure_init();
    if (pname == GL_FOG_COLOR) {
        g9l_set4(g_light.fog_color,
                 g9l_clamp01f(g9l_int_to_color(params[0])),
                 g9l_clamp01f(g9l_int_to_color(params[1])),
                 g9l_clamp01f(g9l_int_to_color(params[2])),
                 g9l_clamp01f(g9l_int_to_color(params[3])));
    } else {
        glFogi(pname, params[0]);
    }
}

#endif /* GLASS9X_GL_LIGHTING_H */
