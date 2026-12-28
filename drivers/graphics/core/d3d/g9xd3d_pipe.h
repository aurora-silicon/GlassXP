#ifndef GLASS9X_D3D7_PIPE_H
#define GLASS9X_D3D7_PIPE_H

/*
 * Internal freestanding Direct3D 7 fixed-function math, FVF decoding,
 * homogeneous frustum clipping, viewport mapping, and 2D screen clipping
 * helpers for G9XD3D.DLL (pure C99, i486 + x87, zero CRT dependencies).
 */

#define G9D3D_COORD_LIMIT    8191.0f
#define G9D3D_CLIP_MAX_VERTS 20u
#define G9D3D_SCR_MAX_VERTS  24u
#define G9D3D_W_MIN          1.0e-30f
#define G9D3D_MAX_CLIPPLANES 6u

typedef struct G9D3DFvfLayout {
    DWORD stride;
    DWORD is_transformed;
    DWORD has_normal;
    DWORD normal_off;
    DWORD has_reserved1;
    DWORD has_diffuse;
    DWORD diffuse_off;
    DWORD has_specular;
    DWORD specular_off;
    DWORD tex_count;
    DWORD uv_off;
} G9D3DFvfLayout;

typedef struct G9D3DClipVert {
    float x;
    float y;
    float z;
    float w;
    float wx;
    float wy;
    float wz;
    float a;
    float r;
    float g;
    float b;
    float tu;
    float tv;
    float fog;
} G9D3DClipVert;

typedef struct G9D3DScreenVert {
    float sx;
    float sy;
    float sz;
    float a;
    float r;
    float g;
    float b;
    float tu;
    float tv;
    float rhw, fog;
} G9D3DScreenVert;

static int g9d3d_float_is_finite(float v) {
    union {
        float f;
        DWORD u;
    } bits;
    bits.f = v;
    return (bits.u & 0x7F800000u) != 0x7F800000u;
}

static float g9d3d_clampf(float v, float lo, float hi) {
    if (v <= lo) {
        return lo;
    }
    if (v >= hi) {
        return hi;
    }
    return v;
}

static double g9d3d_clamp01d(double v) {
    if (v <= 0.0) {
        return 0.0;
    }
    if (v >= 1.0) {
        return 1.0;
    }
    return v;
}

static unsigned g9d3d_clamp_u8_f(float v) {
    if (v <= 0.0f) {
        return 0u;
    }
    if (v >= 255.0f) {
        return 255u;
    }
    return (unsigned)(int)(v + 0.5f);
}

static DWORD g9d3d_pack_argb_f(float a, float r, float g, float b) {
    return ((DWORD)g9d3d_clamp_u8_f(a) << 24) |
           ((DWORD)g9d3d_clamp_u8_f(r) << 16) |
           ((DWORD)g9d3d_clamp_u8_f(g) << 8)  |
           (DWORD)g9d3d_clamp_u8_f(b);
}

static void g9d3d_unpack_argb_f(
    D3DCOLOR c,
    float *out_a,
    float *out_r,
    float *out_g,
    float *out_b)
{
    *out_a = (float)((c >> 24) & 0xFFu);
    *out_r = (float)((c >> 16) & 0xFFu);
    *out_g = (float)((c >> 8)  & 0xFFu);
    *out_b = (float)(c & 0xFFu);
}

static void g9d3d_copy_clip_vert(G9D3DClipVert *dst, const G9D3DClipVert *src) {
    dst->x = src->x;
    dst->y = src->y;
    dst->z = src->z;
    dst->w = src->w;
    dst->wx = src->wx;
    dst->wy = src->wy;
    dst->wz = src->wz;
    dst->a = src->a;
    dst->r = src->r;
    dst->g = src->g;
    dst->b = src->b;
    dst->fog = src->fog;
    dst->tu = src->tu;
    dst->tv = src->tv;
}

static double g9d3d_sqrt(double x) {
#if defined(__i386__)
    double result;
    __asm__("fsqrt" : "=t"(result) : "0"(x));
    return result;
#else
    return __builtin_sqrt(x);
#endif
}

static double g9d3d_cos(double x) {
#if defined(__i386__)
    double result;
    __asm__("fcos" : "=t"(result) : "0"(x));
    return result;
#else
    return __builtin_cos(x);
#endif
}

static void g9d3d_copy_screen_vert(G9D3DScreenVert *dst, const G9D3DScreenVert *src) {
    dst->rhw = src->rhw;
    dst->sx = src->sx;
    dst->sy = src->sy;
    dst->sz = src->sz;
    dst->a = src->a;
    dst->r = src->r;
    dst->g = src->g;
    dst->b = src->b;
    dst->fog = src->fog;
    dst->tu = src->tu;
    dst->tv = src->tv;
}

/* =========================================================================
 * Row-major 4x4 Direct3D matrix operations (row vectors: v' = v * M)
 * ========================================================================= */

static void g9d3d_mat_to_array(float out[16], const D3DMATRIX *m) {
    out[0]  = m->_11; out[1]  = m->_12; out[2]  = m->_13; out[3]  = m->_14;
    out[4]  = m->_21; out[5]  = m->_22; out[6]  = m->_23; out[7]  = m->_24;
    out[8]  = m->_31; out[9]  = m->_32; out[10] = m->_33; out[11] = m->_34;
    out[12] = m->_41; out[13] = m->_42; out[14] = m->_43; out[15] = m->_44;
}

static void g9d3d_mat_from_array(D3DMATRIX *dst, const float in[16]) {
    dst->_11 = in[0];  dst->_12 = in[1];  dst->_13 = in[2];  dst->_14 = in[3];
    dst->_21 = in[4];  dst->_22 = in[5];  dst->_23 = in[6];  dst->_24 = in[7];
    dst->_31 = in[8];  dst->_32 = in[9];  dst->_33 = in[10]; dst->_34 = in[11];
    dst->_41 = in[12]; dst->_42 = in[13]; dst->_43 = in[14]; dst->_44 = in[15];
}

static void g9d3d_mat_identity(D3DMATRIX *m) {
    float id[16];
    DWORD i;
    for (i = 0u; i < 16u; ++i) {
        id[i] = 0.0f;
    }
    id[0] = 1.0f;
    id[5] = 1.0f;
    id[10] = 1.0f;
    id[15] = 1.0f;
    g9d3d_mat_from_array(m, id);
}

static void g9d3d_mat_copy(D3DMATRIX *dst, const D3DMATRIX *src) {
    float tmp[16];
    g9d3d_mat_to_array(tmp, src);
    g9d3d_mat_from_array(dst, tmp);
}

static int g9d3d_mat_is_finite(const D3DMATRIX *m) {
    float f[16];
    DWORD i;
    g9d3d_mat_to_array(f, m);
    for (i = 0u; i < 16u; ++i) {
        if (!g9d3d_float_is_finite(f[i])) {
            return 0;
        }
    }
    return 1;
}

/* Row-major multiply: out = a * b (safe when out aliases a or b).
 * Returns 0 without mutating out if any entry overflows to non-finite. */
static int g9d3d_mat_mul(D3DMATRIX *out, const D3DMATRIX *a, const D3DMATRIX *b) {
    float fa[16];
    float fb[16];
    float fr[16];
    DWORD r, c, k;

    g9d3d_mat_to_array(fa, a);
    g9d3d_mat_to_array(fb, b);
    for (r = 0u; r < 4u; ++r) {
        for (c = 0u; c < 4u; ++c) {
            double sum = 0.0;
            float fsum;
            for (k = 0u; k < 4u; ++k) {
                sum += (double)fa[r * 4u + k] * (double)fb[k * 4u + c];
            }
            fsum = (float)sum;
            if (!g9d3d_float_is_finite(fsum)) {
                return 0;
            }
            fr[r * 4u + c] = fsum;
        }
    }
    g9d3d_mat_from_array(out, fr);
    return 1;
}

static void g9d3d_mat_transform_xyz(
    const D3DMATRIX *m,
    float x,
    float y,
    float z,
    float out[4])
{
    double dx = (double)x;
    double dy = (double)y;
    double dz = (double)z;

    out[0] = (float)(dx * (double)m->_11 + dy * (double)m->_21 + dz * (double)m->_31 + (double)m->_41);
    out[1] = (float)(dx * (double)m->_12 + dy * (double)m->_22 + dz * (double)m->_32 + (double)m->_42);
    out[2] = (float)(dx * (double)m->_13 + dy * (double)m->_23 + dz * (double)m->_33 + (double)m->_43);
    out[3] = (float)(dx * (double)m->_14 + dy * (double)m->_24 + dz * (double)m->_34 + (double)m->_44);
}

static int g9d3d_mat_inv_transpose_3x3(double out[3][3], const D3DMATRIX *m) {
    double a = m->_11, b = m->_12, c = m->_13;
    double d = m->_21, e = m->_22, f = m->_23;
    double g = m->_31, h = m->_32, i = m->_33;
    /* Cofactors / det give the inverse transpose for a row-vector normal. */
    double co[3][3] = {
        { e * i - f * h, f * g - d * i, d * h - e * g },
        { c * h - b * i, a * i - c * g, b * g - a * h },
        { b * f - c * e, c * d - a * f, a * e - b * d }
    };
    double det = a * co[0][0] + b * co[0][1] + c * co[0][2];
    unsigned r, k;
    if (!det || !g9d3d_float_is_finite((float)det)) {
        return 0;
    }
    for (r = 0u; r < 3u; ++r) {
        for (k = 0u; k < 3u; ++k) {
            out[r][k] = co[r][k] / det;
            if (!g9d3d_float_is_finite((float)out[r][k])) {
                return 0;
            }
        }
    }
    return 1;
}

/* =========================================================================
 * Flexible Vertex Format (FVF) decoder
 * ========================================================================= */

static int g9d3d_decode_fvf(DWORD fvf, int is_strided, G9D3DFvfLayout *out) {
    DWORD pos = fvf & (DWORD)D3DFVF_POSITION_MASK;
    DWORD tex_count = (fvf & (DWORD)D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    DWORD tex_fmt_bits = fvf >> 16;
    DWORD off = 0u;

    if ((fvf & (DWORD)(D3DFVF_RESERVED0 | D3DFVF_RESERVED2)) != 0u) {
        return 0;
    }
    if (pos != (DWORD)D3DFVF_XYZ && pos != (DWORD)D3DFVF_XYZRHW) {
        return 0;
    }
    if (pos == (DWORD)D3DFVF_XYZRHW) {
        if (is_strided != 0) {
            return 0;
        }
        if ((fvf & (DWORD)(D3DFVF_NORMAL | D3DFVF_RESERVED1)) != 0u) {
            return 0;
        }
        off = 16u;
    } else {
        if ((fvf & (DWORD)D3DFVF_NORMAL) != 0u &&
            (fvf & (DWORD)D3DFVF_RESERVED1) != 0u) {
            return 0;
        }
        if (is_strided != 0 && (fvf & (DWORD)D3DFVF_RESERVED1) != 0u) {
            return 0;
        }
        off = 12u;
    }
    if (tex_count > 8u || tex_fmt_bits != 0u) {
        return 0;
    }

    out->is_transformed = (pos == (DWORD)D3DFVF_XYZRHW) ? 1u : 0u;
    out->has_normal = 0u;
    out->normal_off = 0u;
    out->has_reserved1 = 0u;
    out->has_diffuse = 0u;
    out->diffuse_off = 0u;
    out->has_specular = 0u;
    out->specular_off = 0u;
    out->tex_count = tex_count;
    out->uv_off = 0u;

    if ((fvf & (DWORD)D3DFVF_NORMAL) != 0u) {
        out->has_normal = 1u;
        out->normal_off = off;
        off += 12u;
    }
    if ((fvf & (DWORD)D3DFVF_RESERVED1) != 0u) {
        out->has_reserved1 = 1u;
        off += 4u;
    }
    if ((fvf & (DWORD)D3DFVF_DIFFUSE) != 0u) {
        out->has_diffuse = 1u;
        out->diffuse_off = off;
        off += 4u;
    }
    if ((fvf & (DWORD)D3DFVF_SPECULAR) != 0u) {
        out->has_specular = 1u;
        out->specular_off = off;
        off += 4u;
    }
    if (tex_count > 0u) {
        out->uv_off = off;
        off += tex_count * 8u;
    }
    out->stride = off;
    return 1;
}

/* =========================================================================
 * Direct3D 7 homogeneous 6-plane frustum clipping
 * Canonical D3D7 clip volume: 0 <= z <= w, -w <= x <= w, -w <= y <= w, w > 0.
 * ========================================================================= */

static double g9d3d_clip_plane_dist(const G9D3DClipVert *v, DWORD plane) {
    switch (plane) {
    case 0u: return (double)v->z;                  /* Near:   z >= 0  */
    case 1u: return (double)v->w - (double)v->z;   /* Far:    z <= w  */
    case 2u: return (double)v->w + (double)v->x;   /* Left:   x >= -w */
    case 3u: return (double)v->w - (double)v->x;   /* Right:  x <= w  */
    case 4u: return (double)v->w + (double)v->y;   /* Bottom: y >= -w */
    default: return (double)v->w - (double)v->y;   /* Top:    y <= w  */
    }
}

static DWORD g9d3d_clip_outcode(const G9D3DClipVert *v) {
    DWORD code = 0u;
    if ((double)v->z < 0.0)                  code |= 1u;
    if ((double)v->w - (double)v->z < 0.0)   code |= 2u;
    if ((double)v->w + (double)v->x < 0.0)   code |= 4u;
    if ((double)v->w - (double)v->x < 0.0)   code |= 8u;
    if ((double)v->w + (double)v->y < 0.0)   code |= 16u;
    if ((double)v->w - (double)v->y < 0.0)   code |= 32u;
    return code;
}

static void g9d3d_lerp_clip_vert(
    G9D3DClipVert *out,
    const G9D3DClipVert *a,
    const G9D3DClipVert *b,
    double t)
{
    out->x  = (float)((double)a->x  + ((double)b->x  - (double)a->x)  * t);
    out->y  = (float)((double)a->y  + ((double)b->y  - (double)a->y)  * t);
    out->z  = (float)((double)a->z  + ((double)b->z  - (double)a->z)  * t);
    out->w  = (float)((double)a->w  + ((double)b->w  - (double)a->w)  * t);
    out->wx = (float)((double)a->wx + ((double)b->wx - (double)a->wx) * t);
    out->wy = (float)((double)a->wy + ((double)b->wy - (double)a->wy) * t);
    out->wz = (float)((double)a->wz + ((double)b->wz - (double)a->wz) * t);
    out->a  = (float)((double)a->a  + ((double)b->a  - (double)a->a)  * t);
    out->r  = (float)((double)a->r  + ((double)b->r  - (double)a->r)  * t);
    out->g  = (float)((double)a->g  + ((double)b->g  - (double)a->g)  * t);
    out->b  = (float)((double)a->b  + ((double)b->b  - (double)a->b)  * t);
    out->fog = (float)(a->fog + ((double)b->fog - a->fog) * t);
    out->tu = (float)((double)a->tu + ((double)b->tu - (double)a->tu) * t);
    out->tv = (float)((double)a->tv + ((double)b->tv - (double)a->tv) * t);
}

static DWORD g9d3d_clip_poly_user_plane(
    const G9D3DClipVert *in,
    DWORD in_count,
    G9D3DClipVert *out,
    const float plane[4])
{
    DWORD out_count = 0u;
    DWORD i;

    if (in_count < 3u) {
        return 0u;
    }
    for (i = 0u; i < in_count; ++i) {
        const G9D3DClipVert *a = &in[i];
        const G9D3DClipVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        double da = (double)plane[0] * (double)a->wx + (double)plane[1] * (double)a->wy +
                    (double)plane[2] * (double)a->wz + (double)plane[3];
        double db = (double)plane[0] * (double)b->wx + (double)plane[1] * (double)b->wy +
                    (double)plane[2] * (double)b->wz + (double)plane[3];
        int in_a = (da >= 0.0);
        int in_b = (db >= 0.0);

        if (in_a && in_b) {
            if (out_count < G9D3D_CLIP_MAX_VERTS) {
                g9d3d_copy_clip_vert(&out[out_count++], b);
            }
        } else if (in_a && !in_b) {
            if (da > 0.0 && out_count < G9D3D_CLIP_MAX_VERTS) {
                double denom = da - db;
                double t = (denom > 0.0) ? g9d3d_clamp01d(da / denom) : 0.0;
                g9d3d_lerp_clip_vert(&out[out_count++], a, b, t);
            }
        } else if (!in_a && in_b) {
            if (db > 0.0 && out_count < G9D3D_CLIP_MAX_VERTS) {
                double denom = db - da;
                double t = (denom > 0.0) ? g9d3d_clamp01d(db / denom) : 0.0;
                g9d3d_lerp_clip_vert(&out[out_count++], b, a, t);
            }
            if (out_count < G9D3D_CLIP_MAX_VERTS) {
                g9d3d_copy_clip_vert(&out[out_count++], b);
            }
        }
    }
    return out_count;
}

static DWORD g9d3d_clip_poly_plane(
    const G9D3DClipVert *in,
    DWORD in_count,
    G9D3DClipVert *out,
    DWORD plane)
{
    DWORD out_count = 0u;
    DWORD i;

    if (in_count < 3u) {
        return 0u;
    }
    for (i = 0u; i < in_count; ++i) {
        const G9D3DClipVert *a = &in[i];
        const G9D3DClipVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        double da = g9d3d_clip_plane_dist(a, plane);
        double db = g9d3d_clip_plane_dist(b, plane);
        int in_a = (da >= 0.0);
        int in_b = (db >= 0.0);

        if (in_a && in_b) {
            if (out_count < G9D3D_CLIP_MAX_VERTS) {
                g9d3d_copy_clip_vert(&out[out_count++], b);
            }
        } else if (in_a && !in_b) {
            if (da > 0.0 && out_count < G9D3D_CLIP_MAX_VERTS) {
                double denom = da - db;
                double t = (denom > 0.0) ? g9d3d_clamp01d(da / denom) : 0.0;
                g9d3d_lerp_clip_vert(&out[out_count++], a, b, t);
            }
        } else if (!in_a && in_b) {
            /* Always interpolate from inside vertex to outside vertex so
             * adjacent triangles sharing a clipped edge stay bit-identical. */
            if (db > 0.0 && out_count < G9D3D_CLIP_MAX_VERTS) {
                double denom = db - da;
                double t = (denom > 0.0) ? g9d3d_clamp01d(db / denom) : 0.0;
                g9d3d_lerp_clip_vert(&out[out_count++], b, a, t);
            }
            if (out_count < G9D3D_CLIP_MAX_VERTS) {
                g9d3d_copy_clip_vert(&out[out_count++], b);
            }
        }
    }
    return out_count;
}

static DWORD g9d3d_clip_polygon_frustum(
    G9D3DClipVert *buf_a,
    G9D3DClipVert *buf_b,
    DWORD count,
    DWORD user_mask,
    const float user_planes[G9D3D_MAX_CLIPPLANES][4],
    const G9D3DClipVert **out_ptr)
{
    G9D3DClipVert *in_p = buf_a;
    G9D3DClipVert *out_p = buf_b;
    DWORD plane;

    for (plane = 0u; plane < G9D3D_MAX_CLIPPLANES && count >= 3u; ++plane) {
        if ((user_mask & (1u << plane)) != 0u) {
            G9D3DClipVert *tmp;
            count = g9d3d_clip_poly_user_plane(in_p, count, out_p, user_planes[plane]);
            tmp = in_p;
            in_p = out_p;
            out_p = tmp;
        }
    }
    for (plane = 0u; plane < 6u && count >= 3u; ++plane) {
        G9D3DClipVert *tmp;
        count = g9d3d_clip_poly_plane(in_p, count, out_p, plane);
        tmp = in_p;
        in_p = out_p;
        out_p = tmp;
    }
    *out_ptr = in_p;
    return (count >= 3u) ? count : 0u;
}

/* =========================================================================
 * Viewport projection and 2D viewport clipping
 * ========================================================================= */

static int g9d3d_project_to_viewport(
    const G9D3DClipVert *src,
    DWORD count,
    const D3DVIEWPORT7 *vp,
    int clamp_to_vp,
    G9D3DScreenVert *dst)
{
    double vx = (double)vp->dwX;
    double vy = (double)vp->dwY;
    double vw = (double)vp->dwWidth;
    double vh = (double)vp->dwHeight;
    double vx1 = vx + vw;
    double vy1 = vy + vh;
    double minz = (double)vp->dvMinZ;
    double maxz = (double)vp->dvMaxZ;
    double zspan = maxz - minz;
    DWORD i;

    for (i = 0u; i < count; ++i) {
        double w = (double)src[i].w;
        double inv_w, x_ndc, y_ndc, z_ndc, sx, sy, sz;

        if (!(w > (double)G9D3D_W_MIN)) {
            return 0;
        }
        inv_w = 1.0 / w;
        x_ndc = (double)src[i].x * inv_w;
        y_ndc = (double)src[i].y * inv_w;
        z_ndc = (double)src[i].z * inv_w;

        if (clamp_to_vp != 0) {
            if (x_ndc < -1.0) x_ndc = -1.0;
            if (x_ndc >  1.0) x_ndc =  1.0;
            if (y_ndc < -1.0) y_ndc = -1.0;
            if (y_ndc >  1.0) y_ndc =  1.0;
            if (z_ndc <  0.0) z_ndc =  0.0;
            if (z_ndc >  1.0) z_ndc =  1.0;
        }

        sx = vx + (1.0 + x_ndc) * 0.5 * vw;
        sy = vy + (1.0 - y_ndc) * 0.5 * vh;
        sz = minz + z_ndc * zspan;

        if (clamp_to_vp != 0) {
            if (sx < vx)  sx = vx;
            if (sx > vx1) sx = vx1;
            if (sy < vy)  sy = vy;
            if (sy > vy1) sy = vy1;
            if (sz < 0.0) sz = 0.0;
            if (sz > 1.0) sz = 1.0;
        }

        dst[i].sx = (float)sx;
        dst[i].sy = (float)sy;
        dst[i].sz = (float)sz;
        dst[i].a = src[i].a;
        dst[i].r = src[i].r;
        dst[i].g = src[i].g;
        dst[i].b = src[i].b;
        dst[i].rhw = (float)inv_w;
        dst[i].fog = src[i].fog;
        dst[i].tu = src[i].tu;
        dst[i].tv = src[i].tv;

        if (!g9d3d_float_is_finite(dst[i].sx) ||
            !g9d3d_float_is_finite(dst[i].sy) ||
            !g9d3d_float_is_finite(dst[i].sz)) {
            return 0;
        }
    }
    return 1;
}

static double g9d3d_screen_edge_dist(
    const G9D3DScreenVert *v,
    DWORD edge,
    double x0,
    double y0,
    double x1,
    double y1)
{
    switch (edge) {
    case 0u: return (double)v->sx - x0;
    case 1u: return x1 - (double)v->sx;
    case 2u: return (double)v->sy - y0;
    default: return y1 - (double)v->sy;
    }
}

static void g9d3d_lerp_screen_vert(
    G9D3DScreenVert *out,
    const G9D3DScreenVert *a,
    const G9D3DScreenVert *b,
    double t)
{
    out->sx = (float)((double)a->sx + ((double)b->sx - (double)a->sx) * t);
    out->sy = (float)((double)a->sy + ((double)b->sy - (double)a->sy) * t);
    out->sz = (float)((double)a->sz + ((double)b->sz - (double)a->sz) * t);
    out->a  = (float)((double)a->a  + ((double)b->a  - (double)a->a)  * t);
    out->r  = (float)((double)a->r  + ((double)b->r  - (double)a->r)  * t);
    out->g  = (float)((double)a->g  + ((double)b->g  - (double)a->g)  * t);
    out->b  = (float)((double)a->b  + ((double)b->b  - (double)a->b)  * t);
    out->fog = (float)(a->fog + ((double)b->fog - a->fog) * t);
    out->rhw = (float)(a->rhw + ((double)b->rhw - a->rhw) * t);
    if (out->rhw > 0) t *= (double)b->rhw / out->rhw;
    out->tu = (float)((double)a->tu + ((double)b->tu - (double)a->tu) * t);
    out->tv = (float)((double)a->tv + ((double)b->tv - (double)a->tv) * t);
}

static DWORD g9d3d_clip_screen_edge(
    const G9D3DScreenVert *in,
    DWORD in_count,
    G9D3DScreenVert *out,
    DWORD edge,
    double x0,
    double y0,
    double x1,
    double y1)
{
    DWORD out_count = 0u;
    DWORD i;

    if (in_count < 3u) {
        return 0u;
    }
    for (i = 0u; i < in_count; ++i) {
        const G9D3DScreenVert *a = &in[i];
        const G9D3DScreenVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        double da = g9d3d_screen_edge_dist(a, edge, x0, y0, x1, y1);
        double db = g9d3d_screen_edge_dist(b, edge, x0, y0, x1, y1);
        int in_a = (da >= 0.0);
        int in_b = (db >= 0.0);

        if (in_a && in_b) {
            if (out_count < G9D3D_SCR_MAX_VERTS) {
                g9d3d_copy_screen_vert(&out[out_count++], b);
            }
        } else if (in_a && !in_b) {
            if (da > 0.0 && out_count < G9D3D_SCR_MAX_VERTS) {
                double denom = da - db;
                double t = (denom > 0.0) ? g9d3d_clamp01d(da / denom) : 0.0;
                g9d3d_lerp_screen_vert(&out[out_count++], a, b, t);
            }
        } else if (!in_a && in_b) {
            if (db > 0.0 && out_count < G9D3D_SCR_MAX_VERTS) {
                double denom = db - da;
                double t = (denom > 0.0) ? g9d3d_clamp01d(db / denom) : 0.0;
                g9d3d_lerp_screen_vert(&out[out_count++], b, a, t);
            }
            if (out_count < G9D3D_SCR_MAX_VERTS) {
                g9d3d_copy_screen_vert(&out[out_count++], b);
            }
        }
    }
    return out_count;
}

static DWORD g9d3d_clip_polygon_2d(
    G9D3DScreenVert *buf_a,
    G9D3DScreenVert *buf_b,
    DWORD count,
    double x0,
    double y0,
    double x1,
    double y1,
    const G9D3DScreenVert **out_ptr)
{
    G9D3DScreenVert *in_s = buf_a;
    G9D3DScreenVert *out_s = buf_b;
    DWORD edge;

    for (edge = 0u; edge < 4u && count >= 3u; ++edge) {
        G9D3DScreenVert *tmp;
        count = g9d3d_clip_screen_edge(in_s, count, out_s, edge, x0, y0, x1, y1);
        tmp = in_s;
        in_s = out_s;
        out_s = tmp;
    }
    *out_ptr = in_s;
    return (count >= 3u) ? count : 0u;
}

/* Twice the signed area in Y-down screen space: > 0 is CW (D3D front face). */
static double g9d3d_poly_signed_area2(const G9D3DScreenVert *verts, DWORD count) {
    double sum = 0.0;
    DWORD i;
    if (count < 3u) {
        return 0.0;
    }
    for (i = 1u; i + 1u < count; ++i) {
        double dx1 = (double)verts[i].sx - (double)verts[0].sx;
        double dy1 = (double)verts[i].sy - (double)verts[0].sy;
        double dx2 = (double)verts[i + 1u].sx - (double)verts[0].sx;
        double dy2 = (double)verts[i + 1u].sy - (double)verts[0].sy;
        sum += dx1 * dy2 - dy1 * dx2;
    }
    return sum;
}

#endif /* GLASS9X_D3D7_PIPE_H */
