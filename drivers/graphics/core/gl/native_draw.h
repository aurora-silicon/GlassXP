/* Batch only state the native vertex engine implements. Legacy firmware,
 * non-fill modes and special raster operations use the existing GL path. */
#include "native_light.h"

/* G9V1 carries binary32. Compare absolute values as unsigned magnitudes so
 * forwarding a vertex doesn't have to run the x87 interpreter. Both signs
 * of NaN and infinity sort above every finite bound. Use the float literals
 * themselves for the inclusive bounds, including the rounding of 1e12f. */
static inline unsigned native_bits(float value) {
    union { float f; unsigned u; } word = { .f = value };
    return word.u;
}

static inline int native_in_range(float value, float bound) {
    return (native_bits(value) & 0x7fffffffu) <= native_bits(bound);
}

static inline void native_color(float *out, float value) {
    unsigned u = native_bits(value);
    /* Match clamp01f: negative, -0 and unordered -> +0, +infinity -> 1. */
    if (u > 0x7f800000u) u = 0;
    else if (u > 0x3f800000u) u = 0x3f800000u;
    __builtin_memcpy(out, &u, sizeof(u));
}

static void native_begin(G9GlContext *ctx) {
    G9Geometry *d = &ctx->geometry;
    ctx->capture_vertices = 0;
    if (ctx->prim_mode < GL_TRIANGLES || ctx->prim_mode > GL_POLYGON ||
        ctx->poly_mode_front != GL_FILL || ctx->poly_mode_back != GL_FILL ||
        ctx->poly_offset_fill || ctx->clip_plane_mask || ctx->scissor_enabled ||
        ctx->color_logic_op || color_write_rgb_mask(ctx) != 7 || sf_active() ||
        g_game.poly_stipple_enabled || ctx->texgen_any || !ctx->tex_mat_identity ||
        ctx->vp_x < 0 || ctx->vp_y < 0 || ctx->vp_w <= 0 || ctx->vp_h <= 0 ||
        (unsigned)ctx->vp_w > ctx->fb_width || (unsigned)ctx->vp_h > ctx->fb_height ||
        (unsigned)ctx->vp_x > ctx->fb_width - (unsigned)ctx->vp_w ||
        (unsigned)ctx->vp_y > ctx->fb_height - (unsigned)ctx->vp_h ||
        !g9_geometry_supported()) return;
    d->version = G9_GEOMETRY_V1;
    d->mode = ctx->prim_mode;
    d->count = d->levels = d->mip = d->mag_linear = d->min_linear = d->color_or = 0;
    d->flat = ctx->shade_model == GL_FLAT;
    if (!fragment_flags(ctx,&d->flags)) return;
    if (d->flags & G9_TEX) {
        const G9GlTexObj *tex = active_tex_obj(ctx);
        unsigned total;
        if (!tex || active_tex_is_1d(ctx)) return;
        if (uses_mips(tex)) {
            if (!g9_chain_supported()) return;
            d->levels = mip_chain_count(tex,&total);
            if (!d->levels || total > G9_MAX_TEXELS) return;
            d->mip = uses_mip_linear(tex) ? 2u : 1u;
        }
        d->mag_linear = tex->mag_filter == GL_LINEAR;
        d->min_linear = tex->min_filter == GL_LINEAR || tex->min_filter == GL_LINEAR_MIPMAP_LINEAR ||
                        tex->min_filter == GL_LINEAR_MIPMAP_NEAREST;
        apply_tex_replace_semantics(tex,&d->flags,&d->color_or,1);
    }
    if (g_light.lighting_enabled) zero_bytes(&d->light,sizeof(d->light));
    if (!native_light_state(ctx,&d->light)) return;
    for (unsigned i=0; i<16; ++i) {
        if (!native_in_range(ctx->mvp[i], 1.0e12f)) return;
        d->mvp[i] = ctx->mvp[i];
    }
    d->vp.x=ctx->vp_x; d->vp.y=ctx->vp_y;
    d->vp.width=(unsigned)ctx->vp_w; d->vp.height=(unsigned)ctx->vp_h; d->vp.fb_height=ctx->fb_height;
    d->vp.near_z=ctx->depth_near; d->vp.far_z=ctx->depth_far;
    d->vp.ccw=ctx->front_face == GL_CCW;
    d->vp.cull=!ctx->cull_enabled ? 0u : ctx->cull_mode == GL_FRONT ? 1u :
               ctx->cull_mode == GL_BACK ? 2u : 3u;
    ctx->capture_vertices=1;
}

static void native_attributes(G9GlContext *ctx, const G9Input *v) {
    for (unsigned k=0; k<4; ++k) ctx->cur_color[k]=v->color[k];
    for (unsigned k=0; k<3; ++k) ctx->cur_normal[k]=v->normal[k];
    ctx->cur_texcoord[0]=v->uv[0]; ctx->cur_texcoord[1]=v->uv[1];
    ctx->cur_texcoord[3]=1;
}

/* Nothing reaches the device until End. Replay the prefix just once when
 * a vertex or a legal mid-primitive material change needs the GL path. */
static void native_replay(G9GlContext *ctx) {
    if (!ctx->capture_vertices) return;
    ctx->capture_vertices=0;
    G9Input saved;
    for (unsigned k=0; k<4; ++k) saved.color[k]=ctx->cur_color[k];
    for (unsigned k=0; k<3; ++k) saved.normal[k]=ctx->cur_normal[k];
    saved.uv[0]=ctx->cur_texcoord[0]; saved.uv[1]=ctx->cur_texcoord[1];
    float q=ctx->cur_texcoord[3];
    for (unsigned i=0; i<ctx->geometry.count; ++i) {
        const G9Input *v=&ctx->geometry.vertices[i];
        native_attributes(ctx,v);
        emit_vertex(ctx,v->position[0],v->position[1],v->position[2],v->position[3]);
    }
    native_attributes(ctx,&saved);
    ctx->cur_texcoord[3]=q;
}

static int native_append(G9GlContext *ctx,float x,float y,float z,float w) {
    G9Geometry *d=&ctx->geometry;
    if (d->count == G9_MAX_VERTICES) return 0;
    G9Input *v=d->vertices+d->count;
    v->position[0]=x; v->position[1]=y; v->position[2]=z; v->position[3]=w;
    for (unsigned k=0; k<4; ++k) {
        if (!native_in_range(v->position[k], 1.0e12f)) return 0;
        native_color(&v->color[k], ctx->cur_color[k]);
    }
    for (unsigned k=0; k<3; ++k) {
        v->normal[k]=d->light.enabled ? ctx->cur_normal[k] : 0;
        if (!native_in_range(v->normal[k], 1.0e12f)) return 0;
    }
    if ((d->flags & G9_TEX) && native_bits(ctx->cur_texcoord[3]) != native_bits(1.0f)) return 0;
    for (unsigned k=0; k<2; ++k) {
        v->uv[k]=(d->flags & G9_TEX) ? ctx->cur_texcoord[k] : 0;
        if (!native_in_range(v->uv[k], 32.0f)) return 0;
    }
    ++d->count;
    return 1;
}

static void native_end(G9GlContext *ctx) {
    if (!ctx->capture_vertices) return;
    G9Geometry *d=&ctx->geometry;
    if (d->count && (d->flags & G9_TEX)) {
        const G9GlTexObj *tex=active_tex_obj(ctx);
        if (!(d->mip ? sync_chain(ctx,tex,0) : sync_level(ctx,tex,0,0))) {
            native_replay(ctx);
            return;
        }
    }
    ctx->capture_vertices=0;
    if (d->count && !g9_geometry(d)) set_error(ctx,GL_INVALID_OPERATION);
}
