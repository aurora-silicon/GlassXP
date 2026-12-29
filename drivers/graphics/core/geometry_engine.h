/* Only compiled into grouped backends. Expand bounded, untrusted draw
 * records on the ARM CPU. The GPU still sees canonical G9R1 triangles. */
#define G9_NATIVE_ENGINE 1
#include "draw_types.h"
#include "geometry.h"
#include "sample_math.h"
typedef struct { float x,y,z,w,r,g,b,a,u,v; } G9Clip;
typedef struct { float x,y,z,invw,r,g,b,a,u,v; } G9Screen;
#include "geometry_clip.h"

static int G9Range(float v, float bound) {
    return v >= -bound && v <= bound;
}

static int G9ValidGeometry(const G9Surface *s, const G9Geometry *d) {
    const G9Viewport *vp = &d->vp;
    if (d->version != G9_GEOMETRY_V1 || !d->count || d->count > G9_MAX_VERTICES ||
        d->mode < G9_TRIANGLES || d->mode > G9_POLYGON ||
        !G9_VALID_DRAW_FLAGS(d->flags) || (d->flags & G9_EFFECTS) ||
        d->flat > 1 || d->mag_linear > 1 || d->min_linear > 1 || d->mip > 2 ||
        (d->color_or && d->color_or != 0xffffff && d->color_or != 0xff000000u) ||
        vp->ccw > 1 || vp->cull > 3 || vp->fb_height != s->height ||
        vp->x < 0 || vp->y < 0 || !vp->width || !vp->height ||
        vp->width > s->width || vp->height > s->height ||
        (unsigned)vp->x > s->width - vp->width || (unsigned)vp->y > s->height - vp->height ||
        !(vp->near_z >= 0 && vp->near_z <= 1 && vp->far_z >= 0 && vp->far_z <= 1) ||
        !G9LightValid(&d->light)) return 0;
    if (d->flags & G9_TEX) {
        if (!G9_FITS_IMAGE(s->tw,s->th)) return 0;
        if (d->mip ? (!s->levels || d->levels != s->levels || d->levels > 11)
                   : (s->levels || d->levels)) return 0;
    } else if ((d->flags & 224u) || d->levels || d->mip || d->color_or) return 0;
    for (unsigned i=0; i<16; ++i)
        if (!G9Range(d->mvp[i],1.0e12f)) return 0;
    for (unsigned i=0; i<d->count; ++i) {
        const G9Input *v = d->vertices+i;
        for (unsigned k=0; k<4; ++k)
            if (!G9Range(v->position[k],1.0e12f) || !G9Range(v->color[k],1.0e12f)) return 0;
        for (unsigned k=0; k<3; ++k)
            if (!G9Range(v->normal[k],1.0e12f)) return 0;
        if (!G9Range(v->uv[0],32) || !G9Range(v->uv[1],32)) return 0;
    }
    return 1;
}

static float G9Sat(float f) { return !(f > 0) ? 0 : f < 1 ? f : 1; }
static unsigned G9Byte(float f) { return (unsigned)(G9Sat(f)*255.0f+0.5f); }
static unsigned G9Color(float r, float g, float b, float a) {
    return G9Byte(a)<<24 | G9Byte(r)<<16 | G9Byte(g)<<8 | G9Byte(b);
}

static void G9Transform(const G9Geometry *d, unsigned index, G9Clip *c) {
    const G9Input *v = d->vertices+index;
    float rgba[4], xyzw[4];
    for (unsigned k=0; k<4; ++k) {
        const float *m = d->mvp+k, *p = v->position;
        xyzw[k] = m[0]*p[0] + m[4]*p[1] + m[8]*p[2] + m[12]*p[3];
        rgba[k] = G9Sat(v->color[k]);
    }
    if (d->light.enabled) G9ApplyLight(&d->light,v->normal,rgba);
    c->x=xyzw[0]; c->y=xyzw[1]; c->z=xyzw[2]; c->w=xyzw[3];
    c->r=rgba[0]; c->g=rgba[1]; c->b=rgba[2]; c->a=rgba[3];
    c->u=v->uv[0]; c->v=v->uv[1];
}

static int G9EmitTriangle(G9Surface *s, const G9Geometry *d, unsigned flat,
                          const G9Screen *a, const G9Screen *b, const G9Screen *c) {
    const G9Screen *v[3] = {a,b,c};
    G9VertexEx tri[3];
    float rhw[3];
    unsigned *p = s->pending, flags = d->flags;
    CsmZeroMem(p, sizeof(s->pending));
    for (unsigned k=0; k<3; ++k) {
        const G9Screen *t = v[k];
        if (!(t->x >= 0 && t->x <= s->width && t->y >= 0 && t->y <= s->height &&
              t->invw > 0 && t->invw <= 1.0e30f)) return 0;
        unsigned color = d->flat ? flat : G9Color(t->r,t->g,t->b,t->a);
        p[3*k]   = G9_POINT_BIAS + (unsigned)(t->x*16.0f+0.5f);
        p[3*k+1] = G9_POINT_BIAS + (unsigned)(t->y*16.0f+0.5f);
        p[3*k+2] = color | d->color_or | (flags ? 0u : 0xff000000u);
        if (flags & (G9_ZTEST|G9_ZWRITE)) p[10+3*k] = (unsigned)(G9Sat(t->z)*65535.0f+0.5f);
        if (flags & G9_TEX) {
            if (!G9Range(t->u,32) || !G9Range(t->v,32)) return 0;
            p[11+3*k] = (unsigned)((t->u+32.0f)*1024.0f+0.5f);
            p[12+3*k] = (unsigned)((t->v+32.0f)*1024.0f+0.5f);
            tri[k].x=t->x; tri[k].y=t->y; tri[k].u=t->u; tri[k].v=t->v;
            rhw[k]=t->invw;
        }
    }
    if (flags & G9_TEX) {
        unsigned level, fraction;
        int linear, chain;
        g9_select_filter(tri,s->tw,s->th,d->mag_linear,d->min_linear,d->mip != 0,
                         d->mip == 2,d->levels ? d->levels-1 : 0,&level,&fraction,&linear,&chain);
        if (!g9_sample_fx(p+21,&flags,tri,flags,rhw,s->tw,s->th,linear,linear,0,0,level,fraction))
            return 0;
        if ((flags & G9_MIP_LINEAR) && !G9_VALID_MIP(p+21,s->levels)) return 0;
    }
    p[9]=flags; p[19]=s->tw; p[20]=s->th;
    return G9Queue(s);
}

static int G9GeometryTriangle(G9Surface *s, const G9Geometry *d, const G9Clip *v,
                              unsigned a, unsigned b, unsigned c, unsigned provoking) {
    G9Screen out[12];
    unsigned n = G9Project(&d->vp,v+a,v+b,v+c,out);
    const G9Clip *f = v+provoking;
    unsigned flat = d->flat ? G9Color(f->r,f->g,f->b,f->a) : 0;
    for (unsigned i=2; i<n; ++i)
        if (!G9EmitTriangle(s,d,flat,out,out+i-1,out+i)) return 0;
    return 1;
}

static int G9DrawGeometry(CSM_MACHINE *m, unsigned words) {
    G9Surface *s = &m->G9;
    G9Geometry draw;
    G9Clip v[G9_MAX_VERTICES];
    const unsigned *src = s->planes->upload;
    if (words < G9_PREFIX_WORDS || words > sizeof(draw)/4) return 0;
    CsmMoveMem(&draw,src,G9_PREFIX_WORDS*4);
    if (!draw.count || draw.count > G9_MAX_VERTICES) return 0;
    unsigned full = G9_GEOMETRY_WORDS(draw.count);
    if (words == full) {
        CsmMoveMem(&draw.light,src+G9_PREFIX_WORDS,sizeof(draw.light));
        if (!draw.light.enabled) return 0;
    } else if (words == full - G9_LIGHT_WORDS) {
        CsmZeroMem(&draw.light,sizeof(draw.light));
    } else return 0;
    unsigned bytes = draw.count * sizeof(G9Input);
    CsmMoveMem(draw.vertices,src+words-bytes/4,bytes);
    if (!G9ValidGeometry(s,&draw)) return 0;
    if (!(s->geometry_draws++ & 4095u))
        CsmLogMsg(m, "[G9VERT] draws=%u vertices=%u mode=%u lit=%u\n",
                  s->geometry_draws,draw.count,draw.mode,draw.light.enabled);
    for (unsigned i=0; i<draw.count; ++i) G9Transform(&draw,i,v+i);
    for (unsigned i=2; i<draw.count; ++i) {
        unsigned a=i-2, b=i-1, c=i, f=i;
        switch (draw.mode) {
        case G9_TRIANGLES: if (i%3 != 2) continue; break;
        case G9_STRIP: if (i & 1) { a=i-1; b=i-2; } break;
        case G9_FAN: a=0; break;
        case G9_POLYGON: a=f=0; break;
        case G9_QUADS:
        case G9_QUAD_STRIP:
            if (draw.mode == G9_QUADS ? i%4 != 3 : !(i&1)) continue;
            a=i-3; b=i-2; c=draw.mode == G9_QUADS ? i-1 : i;
            if (!G9GeometryTriangle(s,&draw,v,a,b,c,f)) goto fail;
            b=c; c=draw.mode == G9_QUADS ? i : i-1;
            break;
        }
        if (!G9GeometryTriangle(s,&draw,v,a,b,c,f)) goto fail;
    }
    return 1;
fail:
    /* Never retry after a possibly visible prefix. */
    s->failed=1;
    return 0;
}
