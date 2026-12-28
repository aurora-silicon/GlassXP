#ifndef G9_GEOMETRY_CLIP_H
#define G9_GEOMETRY_CLIP_H

/* Freestanding C99 clip, project, and cull stage matching gl/g9xgl.c
 * (clip_poly_plane, project_vertex, submit_triangle_ex).
 * Caller defines G9Clip, G9Screen, and G9Viewport before including this header. */

#define G9_CLIP_MAX   12u
#define G9_CLIP_MAX_W 1280u
#define G9_CLIP_MAX_H 800u

static int G9ClipFinite(float v)
{
    return (v >= -1.0e30f) && (v <= 1.0e30f);
}

static float G9ClipClamp(float v, float lo, float hi)
{
    if (!(v > lo)) return lo;
    if (v >= hi) return hi;
    return v;
}

static int G9ClipValidVert(const G9Clip *v)
{
    return G9ClipFinite(v->x) && G9ClipFinite(v->y) &&
           G9ClipFinite(v->z) && G9ClipFinite(v->w) &&
           G9ClipFinite(v->r) && G9ClipFinite(v->g) &&
           G9ClipFinite(v->b) && G9ClipFinite(v->a) &&
           G9ClipFinite(v->u) && G9ClipFinite(v->v);
}

static int G9ClipValidVp(const G9Viewport *vp)
{
    if (vp->x < 0 || vp->y < 0)
        return 0;
    if (vp->width == 0u || vp->height == 0u || vp->fb_height == 0u)
        return 0;
    if (vp->width > G9_CLIP_MAX_W || vp->fb_height > G9_CLIP_MAX_H ||
        vp->height > vp->fb_height)
        return 0;
    if ((unsigned)vp->x > G9_CLIP_MAX_W - vp->width ||
        (unsigned)vp->y > vp->fb_height - vp->height)
        return 0;
    if (!G9ClipFinite(vp->near_z) || !G9ClipFinite(vp->far_z))
        return 0;
    if (vp->cull > 3u)
        return 0;
    return 1;
}

static void G9ClipCopy(G9Clip *dst, const G9Clip *src)
{
    dst->x = src->x; dst->y = src->y; dst->z = src->z; dst->w = src->w;
    dst->r = src->r; dst->g = src->g; dst->b = src->b; dst->a = src->a;
    dst->u = src->u; dst->v = src->v;
}

static void G9ClipLerp(G9Clip *out, const G9Clip *a, const G9Clip *b, float t)
{
    out->x = a->x + (b->x - a->x) * t;
    out->y = a->y + (b->y - a->y) * t;
    out->z = a->z + (b->z - a->z) * t;
    out->w = a->w + (b->w - a->w) * t;
    out->r = a->r + (b->r - a->r) * t;
    out->g = a->g + (b->g - a->g) * t;
    out->b = a->b + (b->b - a->b) * t;
    out->a = a->a + (b->a - a->a) * t;
    out->u = a->u + (b->u - a->u) * t;
    out->v = a->v + (b->v - a->v) * t;
}

static float G9ClipDist(const G9Clip *v, unsigned plane)
{
    switch (plane) {
    case 0u: return v->w + v->z; /* near:   z >= -w */
    case 1u: return v->w - v->z; /* far:    z <=  w */
    case 2u: return v->w + v->x; /* left:   x >= -w */
    case 3u: return v->w - v->x; /* right:  x <=  w */
    case 4u: return v->w + v->y; /* bottom: y >= -w */
    default: return v->w - v->y; /* top:    y <=  w */
    }
}

static unsigned G9ClipOutcode(const G9Clip *v)
{
    unsigned code = 0u;
    if (v->w + v->x < 0.0f) code |= 1u;
    if (v->w - v->x < 0.0f) code |= 2u;
    if (v->w + v->y < 0.0f) code |= 4u;
    if (v->w - v->y < 0.0f) code |= 8u;
    if (v->w + v->z < 0.0f) code |= 16u;
    if (v->w - v->z < 0.0f) code |= 32u;
    return code;
}

static unsigned G9ClipPlane(const G9Clip *in, unsigned in_count,
                            G9Clip *out, unsigned plane)
{
    unsigned out_count = 0u;
    unsigned i;
    if (in_count < 3u || in_count > G9_CLIP_MAX)
        return 0u;
    for (i = 0u; i < in_count; i++) {
        const G9Clip *a = &in[i];
        const G9Clip *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        float da = G9ClipDist(a, plane);
        float db = G9ClipDist(b, plane);
        int in_a = (da >= 0.0f);
        int in_b = (db >= 0.0f);

        if (in_a && in_b) {
            if (out_count >= G9_CLIP_MAX)
                return 0u;
            G9ClipCopy(&out[out_count++], b);
        } else if (in_a && !in_b) {
            float denom = da - db;
            float t = (denom > 0.0f) ? G9ClipClamp(da / denom, 0.0f, 1.0f) : 0.0f;
            if (out_count >= G9_CLIP_MAX)
                return 0u;
            G9ClipLerp(&out[out_count++], a, b, t);
        } else if (!in_a && in_b) {
            float denom = db - da;
            float t = (denom > 0.0f) ? G9ClipClamp(db / denom, 0.0f, 1.0f) : 0.0f;
            if (out_count + 2u > G9_CLIP_MAX)
                return 0u;
            G9ClipLerp(&out[out_count++], b, a, t);
            G9ClipCopy(&out[out_count++], b);
        }
    }
    return out_count;
}

static int G9ProjectVert(const G9Viewport *vp, const G9Clip *v, G9Screen *out)
{
    float inv_w;
    if (!(v->w > 1.0e-30f) || !G9ClipFinite(v->w))
        return 0;
    inv_w = 1.0f / v->w;
    if (!G9ClipFinite(inv_w))
        return 0;
    out->invw = inv_w;
    out->x = (float)vp->x + (v->x * inv_w + 1.0f) * 0.5f * (float)vp->width;
    out->y = (float)vp->fb_height -
        ((float)vp->y + (v->y * inv_w + 1.0f) * 0.5f * (float)vp->height);
    out->z = G9ClipClamp(vp->near_z + (v->z * inv_w + 1.0f) * 0.5f *
                         (vp->far_z - vp->near_z), 0.0f, 1.0f);
    out->r = v->r;
    out->g = v->g;
    out->b = v->b;
    out->a = v->a;
    out->u = v->u;
    out->v = v->v;
    return G9ClipFinite(out->x) && G9ClipFinite(out->y) && G9ClipFinite(out->z);
}

static int G9ClipCull(const G9Viewport *vp, const G9Screen *v, unsigned count)
{
    float area_gl = 0.0f;
    unsigned i;
    int is_front;
    if (count < 3u || count > G9_CLIP_MAX)
        return 0;
    if (vp->cull == 0u)
        return 1;
    if (vp->cull == 3u)
        return 0;
    for (i = 1u; i + 1u < count; i++) {
        float dx1 = v[i].x - v[0].x;
        float dy1 = v[i].y - v[0].y;
        float dx2 = v[i + 1u].x - v[0].x;
        float dy2 = v[i + 1u].y - v[0].y;
        area_gl += -(dx1 * dy2 - dy1 * dx2);
    }
    if (!G9ClipFinite(area_gl) || area_gl == 0.0f)
        return 0;
    is_front = vp->ccw ? (area_gl > 0.0f) : (area_gl < 0.0f);
    if ((vp->cull == 1u && is_front) || (vp->cull == 2u && !is_front))
        return 0;
    return 1;
}

static unsigned G9Project(const G9Viewport *vp, const G9Clip *v0,
                          const G9Clip *v1, const G9Clip *v2, G9Screen *out)
{
    unsigned o0, o1, o2, count, i;
    float vx0, vx1, vy0, vy1;

    if (!vp || !v0 || !v1 || !v2 || !out)
        return 0u;
    if (!G9ClipValidVp(vp) || vp->cull == 3u)
        return 0u;
    if (!G9ClipValidVert(v0) || !G9ClipValidVert(v1) || !G9ClipValidVert(v2))
        return 0u;

    o0 = G9ClipOutcode(v0);
    o1 = G9ClipOutcode(v1);
    o2 = G9ClipOutcode(v2);
    if ((o0 & o1 & o2) != 0u)
        return 0u;

    if ((o0 | o1 | o2) == 0u && v0->w > 0.0f && v1->w > 0.0f && v2->w > 0.0f) {
        if (!G9ProjectVert(vp, v0, &out[0]) ||
            !G9ProjectVert(vp, v1, &out[1]) ||
            !G9ProjectVert(vp, v2, &out[2]))
            return 0u;
        count = 3u;
    } else {
        G9Clip cbuf_a[G9_CLIP_MAX];
        G9Clip cbuf_b[G9_CLIP_MAX];
        G9Clip *in_p = cbuf_a;
        G9Clip *out_p = cbuf_b;
        unsigned plane;

        G9ClipCopy(&cbuf_a[0], v0);
        G9ClipCopy(&cbuf_a[1], v1);
        G9ClipCopy(&cbuf_a[2], v2);
        count = 3u;

        for (plane = 0u; plane < 6u && count >= 3u; plane++) {
            G9Clip *tmp;
            count = G9ClipPlane(in_p, count, out_p, plane);
            tmp = in_p;
            in_p = out_p;
            out_p = tmp;
        }
        if (count < 3u || count > G9_CLIP_MAX)
            return 0u;
        for (i = 0u; i < count; i++) {
            if (!G9ProjectVert(vp, &in_p[i], &out[i]))
                return 0u;
        }
    }

    if (!G9ClipCull(vp, out, count))
        return 0u;

    vx0 = (float)vp->x;
    vx1 = (float)vp->x + (float)vp->width;
    vy0 = (float)vp->fb_height - ((float)vp->y + (float)vp->height);
    vy1 = (float)vp->fb_height - (float)vp->y;
    for (i = 0u; i < count; i++) {
        out[i].x = G9ClipClamp(out[i].x, vx0, vx1);
        out[i].y = G9ClipClamp(out[i].y, vy0, vy1);
    }
    return count;
}

#undef G9_CLIP_MAX
#undef G9_CLIP_MAX_W
#undef G9_CLIP_MAX_H

#endif
