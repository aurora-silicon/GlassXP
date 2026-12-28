/* Aliased point and line assembly. Shares user clip planes, frustum clipping,
 * viewport, texture binding, color mask, logic op, select/feedback, and
 * fragment state with filled triangles. */

static void submit_line_ex(G9GlContext *ctx, const ClipVert *a, const ClipVert *b,
                           float z_offset) {
    ClipVert p = *a, q = *b;
    ScreenVert first, last;
    unsigned flags, cp;

    for (cp = 0u; cp < 6u; cp++) {
        if ((ctx->clip_plane_mask & (1u << cp)) == 0u)
            continue;
        float dp = clip_user_dist(ctx, &p, cp);
        float dq = clip_user_dist(ctx, &q, cp);
        if (!is_finite_f(dp) || !is_finite_f(dq) || (dp < 0.0f && dq < 0.0f))
            return;
        if (dp < 0.0f) p = lerp_clip_vert(&p, &q, dp / (dp - dq));
        else if (dq < 0.0f) q = lerp_clip_vert(&q, &p, dq / (dq - dp));
    }

    for (unsigned plane = 0u; plane < 6u; ++plane) {
        float dp = clip_plane_dist(&p, plane), dq = clip_plane_dist(&q, plane);
        if (!is_finite_f(dp) || !is_finite_f(dq) || (dp < 0.0f && dq < 0.0f))
            return;
        if (dp < 0.0f) p = lerp_clip_vert(&p, &q, dp / (dp - dq));
        else if (dq < 0.0f) q = lerp_clip_vert(&q, &p, dq / (dq - dp));
    }
    if (!project_vertex(ctx, &p, &first) || !project_vertex(ctx, &q, &last))
        return;

    if (z_offset != 0.0f) {
        first.z = clamp01f(first.z + z_offset);
        last.z = clamp01f(last.z + z_offset);
    }

    if (g_sf.render_mode != GL_RENDER) {
        sf_submit_line(ctx, &first, &last);
        return;
    }

    if (!fragment_flags(ctx, &flags))
        return;

    /* Bound conversion to integer pixel coordinates even for huge viewports. */
    if (first.x < -8192.0f || first.x > 8192.0f || first.y < -8192.0f || first.y > 8192.0f ||
        last.x < -8192.0f || last.x > 8192.0f || last.y < -8192.0f || last.y > 8192.0f)
        return;

    {
        int rgb_mask = color_write_rgb_mask(ctx);
        int lop = active_logic_op(ctx);
        unsigned *snap = NULL;
        int sx0 = 0, sy0 = 0, sw = 0, sh = 0;

        if (lop >= 0 && lop != (int)GL_COPY) {
            if (lop == (int)GL_NOOP) {
                rgb_mask = 0;
            } else if (ctx->depth_test_enabled || ctx->alpha_test) {
                set_error(ctx, GL_INVALID_OPERATION);
                return;
            }
        }

        if (rgb_mask == 0) {
            if (!ctx->depth_test_enabled || !ctx->depth_mask)
                return;
            if (!ctx->alpha_test) {
                flags = (flags & ~(G9_TEX | G9_REPLACE | G9_REPEAT_U | G9_REPEAT_V |
                                   0x0c000000u)) | G9_BLEND;
                first.a = 0.0f;
                last.a = 0.0f;
                game_draw_stippled_line(ctx, &first, &last,
                                        ctx->line_width > 8.0f ? 8.0f : ctx->line_width,
                                        flags, 0x00000000u);
                return;
            }
        }

        if ((rgb_mask != 7 || (lop >= 0 && lop != (int)GL_COPY && lop != (int)GL_NOOP))) {
            if (!snapshot_clip_box(ctx, &snap, &sx0, &sy0, &sw, &sh))
                return;
            if (lop >= 0 && lop != (int)GL_COPY && lop != (int)GL_NOOP)
                flags &= ~(G9_BLEND | 0x0c000000u);
        }

        game_draw_stippled_line(ctx, &first, &last,
                                ctx->line_width > 8.0f ? 8.0f : ctx->line_width, flags,
                                pack_argba(b->r, b->g, b->b, b->a));

        if (snap)
            apply_masked_or_logic_restore(ctx, snap, sx0, sy0, sw, sh, rgb_mask, lop);
    }
}

static void submit_line(G9GlContext *ctx, const ClipVert *a, const ClipVert *b) {
    submit_line_ex(ctx, a, b, 0.0f);
}

static void submit_point_ex(G9GlContext *ctx, const ClipVert *v, float z_offset) {
    float left, top, right, bottom;
    ScreenVert pt;
    unsigned flags, cp;

    for (cp = 0u; cp < 6u; cp++) {
        if ((ctx->clip_plane_mask & (1u << cp)) != 0u) {
            float d = clip_user_dist(ctx, v, cp);
            if (!is_finite_f(d) || d < 0.0f)
                return;
        }
    }

    if (clip_outcode(v) || !project_vertex(ctx, v, &pt))
        return;

    if (z_offset != 0.0f)
        pt.z = clamp01f(pt.z + z_offset);

    if (g_sf.render_mode != GL_RENDER) {
        sf_submit_point(ctx, &pt);
        return;
    }

    if (!compute_clip_box_g9(ctx, &left, &top, &right, &bottom) ||
        pt.x < left - 8.0f || pt.x > right + 8.0f || pt.y < top - 8.0f || pt.y > bottom + 8.0f ||
        !fragment_flags(ctx, &flags))
        return;

    if (flags & G9_TEX) {
        const G9GlTexObj *tex = active_tex_obj(ctx);
        if (!is_finite_f(pt.u) || !is_finite_f(pt.v)) return;
        if (!sync_level(ctx, tex, 0u, active_tex_is_1d(ctx))) {
            set_error(ctx, GL_INVALID_OPERATION);
            return;
        }
    }

    /* Round odd widths to pixel centers, even widths to pixel boundaries.
     * Do this in GL coordinates before flipping Y, including exact ties. */
    int size = ctx->point_size >= 8.0f ? 8 : (int)(ctx->point_size + 0.5f);
    if (size < 1) size = 1;
    float bias = (size & 1) ? 0.0f : 0.5f;
    int x0 = game_floor_i(pt.x + bias) - size / 2;
    int y0 = (int)ctx->fb_height - game_floor_i((float)ctx->fb_height - pt.y + bias)
             + size / 2 - size;
    int x1 = x0 + size, y1 = y0 + size;
    if (x0 < left) x0 = (int)left;
    if (y0 < top) y0 = (int)top;
    if (x1 > right) x1 = (int)right;
    if (y1 > bottom) y1 = (int)bottom;
    if (x0 >= x1 || y0 >= y1) return;

    {
        int rgb_mask = color_write_rgb_mask(ctx);
        int lop = active_logic_op(ctx);
        unsigned color = pack_argba(pt.r, pt.g, pt.b, pt.a);
        unsigned *snap = NULL;
        int sx0 = x0, sy0 = y0, sw = x1 - x0, sh = y1 - y0;

        if (lop >= 0 && lop != (int)GL_COPY) {
            if (lop == (int)GL_NOOP) {
                rgb_mask = 0;
            } else if (ctx->depth_test_enabled || ctx->alpha_test) {
                set_error(ctx, GL_INVALID_OPERATION);
                return;
            } else {
                /* Exact per-pixel bitwise logic op on covered rect. */
                int py, px;
                unsigned src_argb = color;
                for (py = y0; py < y1; py++) {
                    for (px = x0; px < x1; px++) {
                        unsigned dst_argb = 0xFF000000u, out_argb;
                        (void)g9_read((unsigned)px, (unsigned)py, &dst_argb);
                        out_argb = apply_logic_op_argb(src_argb, dst_argb, (GLenum)lop);
                        out_argb = merge_rgb_mask(out_argb, dst_argb, rgb_mask);
                        (void)g9_blit((unsigned)px, (unsigned)py, 1u, 1u, out_argb, NULL, 0u);
                    }
                }
                return;
            }
        }

        if (rgb_mask == 0) {
            if (!ctx->depth_test_enabled || !ctx->depth_mask)
                return;
            if (!ctx->alpha_test) {
                flags = (flags & ~(G9_TEX | G9_REPLACE | G9_REPEAT_U | G9_REPEAT_V |
                                   0x0c000000u)) | G9_BLEND;
                color = 0x00000000u;
            } else {
                if (!snapshot_rect(ctx, &snap, sx0, sy0, sw, sh))
                    return;
            }
        } else if (rgb_mask != 7) {
            if (!snapshot_rect(ctx, &snap, sx0, sy0, sw, sh))
                return;
        }

        {
            float tv = active_tex_is_1d(ctx) ? 0.5f : pt.v;
            if (x1 - x0 == 1 && y1 - y0 == 1)
                game_emit_single_pixel(ctx, x0, y0, pt.z, color, pt.u, tv, flags);
            else
                game_emit_solid_rect(ctx, (float)x0, (float)y0, (float)x1, (float)y1,
                                     pt.z, color, pt.u, tv, flags);
        }

        if (snap)
            apply_masked_or_logic_restore(ctx, snap, sx0, sy0, sw, sh, rgb_mask, -1);
    }
}

static void submit_point(G9GlContext *ctx, const ClipVert *v) {
    submit_point_ex(ctx, v, 0.0f);
}
