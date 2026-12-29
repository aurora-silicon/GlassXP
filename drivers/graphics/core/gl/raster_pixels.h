/* Pixel rectangles & bitmaps (glDrawBuffer, glReadBuffer, glBitmap,
 * glDrawPixels, glCopyPixels).
 *
 * Preserves the exact G9_FILL_RECT / G9_COPY_RECT g9_blit fast path when
 * simple default raster state holds (preserving GLTEST states [256,256,512]),
 * while supporting full pixel store/transfer/maps/zoom, color mask, logic op,
 * fragment tests (depth/alpha/blend/tex/fog), and select/feedback tokens.
 */

static GLenum drawable_buffer(const G9GlContext *ctx) {
    return ctx->double_buffer ? GL_BACK : GL_FRONT;
}

static void select_buffer(GLenum mode, int reading) {
    G9GlContext *ctx = active_ctx();
    GLenum buffer;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(reading ? G9DL_READ_BUFFER : G9DL_DRAW_BUFFER, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    buffer = drawable_buffer(ctx);
    if (!reading && mode == GL_NONE) {
        ctx->draw_buffer = GL_NONE;
        return;
    }
    if (!reading && !ctx->double_buffer && mode == GL_FRONT_AND_BACK) {
        ctx->draw_buffer = GL_FRONT_AND_BACK;
        return;
    }
    if (mode == buffer || mode == (buffer == GL_BACK ? GL_BACK_LEFT : GL_FRONT_LEFT)) {
        if (reading) ctx->read_buffer = mode;
        else ctx->draw_buffer = mode;
        return;
    }
    if ((!reading && (mode == GL_NONE || mode == GL_FRONT_AND_BACK)) ||
        (mode >= GL_FRONT_LEFT && mode <= GL_RIGHT) ||
        (mode >= GL_AUX0 && mode <= GL_AUX3))
        set_error(ctx, GL_INVALID_OPERATION);
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glDrawBuffer(GLenum mode) { select_buffer(mode, 0); }
void APIENTRY glReadBuffer(GLenum mode) { select_buffer(mode, 1); }

/* Limit offsets before integer conversion and source arithmetic. The source
 * row stride still uses the full, unclipped width and unpack pixel store. */
typedef struct {
    int x, y, left, bottom, right, top;
    unsigned stride;
} PixelRect;

static int clip_pixels(G9GlContext *ctx, PixelRect *rect, GLsizei w, GLsizei h,
                       float x, float y, unsigned bpp, int pixel_center) {
    float left, top, right, bottom;
    unsigned row_w, row, mask = (unsigned)ctx->unpack.alignment - 1u;
    if (!w || !h || !is_finite_f(x) || !is_finite_f(y) ||
        x >= (float)ctx->fb_width + 0.5f || y >= (float)ctx->fb_height + 0.5f ||
        x < -(float)w - 0.5f || y < -(float)h - 0.5f ||
        !compute_clip_box_g9(ctx, &left, &top, &right, &bottom))
        return 0;
    if ((unsigned)w > 0x3fffffffu || (unsigned)h > 0x3fffffffu) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    row_w = (ctx->unpack.row_length > 0) ? (unsigned)ctx->unpack.row_length : (unsigned)w;
    row = bpp ? row_w * bpp : ((row_w + 7u) >> 3);
    if (row > 0x7fffffffu - mask) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    rect->stride = (row + mask) & ~mask;
    if ((unsigned)h > 0x7fffffffu / rect->stride) {
        set_error(ctx, GL_INVALID_VALUE);
        return 0;
    }
    if (pixel_center) {
        /* OpenGL 1.1 3.6.4: pixel center (gx + 0.5) inside [x, x + 1). */
        rect->x = game_ceil_i(x - 0.5f);
        rect->y = game_ceil_i(y - 0.5f);
    } else {
        /* OpenGL 1.1 3.7: glBitmap lower-left uses floor(xr - xorig). */
        rect->x = (int)x;
        rect->y = (int)y;
        if (x < (float)rect->x) --rect->x;
        if (y < (float)rect->y) --rect->y;
    }
    rect->left = (int)left - rect->x;
    rect->bottom = (int)ctx->fb_height - (int)bottom - rect->y;
    rect->right = (int)right - rect->x;
    rect->top = (int)ctx->fb_height - (int)top - rect->y;
    if (rect->left < 0) rect->left = 0;
    if (rect->bottom < 0) rect->bottom = 0;
    if (rect->right > w) rect->right = w;
    if (rect->top > h) rect->top = h;
    return rect->left < rect->right && rect->bottom < rect->top;
}

static int simple_raster_fast(G9GlContext *ctx) {
    if (ctx->depth_test_enabled || ctx->tex2d_enabled || ctx->tex1d_enabled ||
        ctx->alpha_test || light_fog_active() ||
        (ctx->blend_enabled && (ctx->blend_src != GL_ONE || ctx->blend_dst != GL_ZERO)) ||
        color_write_rgb_mask(ctx) != 7 ||
        active_logic_op(ctx) >= 0)
        return 0;
    return 1;
}

/* Emit a single RGBA pixel at GL bottom-left (gx, gy) honoring scissor,
 * color mask, logic op, and full fragment pipeline (depth/alpha/blend/tex). */
static int raster_put_pixel(G9GlContext *ctx, int gx, int gy, float rz,
                            unsigned argb, const float rtc[4],
                            unsigned frag_flags, int rgb_mask, int lop) {
    int g9y;
    if (gx < 0 || gy < 0 || gx >= (int)ctx->fb_width || gy >= (int)ctx->fb_height)
        return 1;
    g9y = (int)ctx->fb_height - 1 - gy;

    if (lop >= 0 && lop != (int)GL_COPY) {
        if (lop == (int)GL_NOOP) {
            rgb_mask = 0;
        } else if (ctx->depth_test_enabled || ctx->alpha_test) {
            set_error(ctx, GL_INVALID_OPERATION);
            return 0;
        } else {
            unsigned dst_argb = 0xFF000000u, out_argb;
            (void)g9_read((unsigned)gx, (unsigned)g9y, &dst_argb);
            out_argb = apply_logic_op_argb(argb, dst_argb, (GLenum)lop);
            out_argb = merge_rgb_mask(out_argb, dst_argb, rgb_mask);
            return g9_blit((unsigned)gx, (unsigned)g9y, 1u, 1u, out_argb, NULL, 0u);
        }
    }

    if (rgb_mask == 0) {
        if (!ctx->depth_test_enabled || !ctx->depth_mask)
            return 1;
        if (!ctx->alpha_test) {
            unsigned zf = (frag_flags & ~(G9_TEX | G9_REPLACE | G9_REPEAT_U | G9_REPEAT_V |
                                          0x0c000000u)) | G9_BLEND;
            return game_emit_single_pixel(ctx, gx, g9y, rz, 0x00000000u, 0.0f, 0.0f, zf);
        }
        {
            unsigned old_px = 0xFF000000u;
            (void)g9_read((unsigned)gx, (unsigned)g9y, &old_px);
            if (!game_emit_single_pixel(ctx, gx, g9y, rz, argb, rtc[0], rtc[1], frag_flags))
                return 0;
            return g9_blit((unsigned)gx, (unsigned)g9y, 1u, 1u, old_px, NULL, 0u);
        }
    }

    if (frag_flags == 0u && rgb_mask == 7)
        return g9_blit((unsigned)gx, (unsigned)g9y, 1u, 1u, argb | 0xFF000000u, NULL, 0u);

    if (rgb_mask != 7) {
        unsigned old_px = 0xFF000000u, new_px = 0xFF000000u;
        (void)g9_read((unsigned)gx, (unsigned)g9y, &old_px);
        if (!game_emit_single_pixel(ctx, gx, g9y, rz, argb, rtc[0], rtc[1], frag_flags))
            return 0;
        (void)g9_read((unsigned)gx, (unsigned)g9y, &new_px);
        return g9_blit((unsigned)gx, (unsigned)g9y, 1u, 1u,
                       merge_rgb_mask(new_px, old_px, rgb_mask), NULL, 0u);
    }

    return game_emit_single_pixel(ctx, gx, g9y, rz, argb, rtc[0], rtc[1], frag_flags);
}

/* Draw an already-unpacked w*h ARGB image at raster position (x0, y0, z0)
 * obeying zoom_x/zoom_y, scissor, fragment state, color mask, and logic op. */
static void raster_draw_argb_image(G9GlContext *ctx, unsigned w, unsigned h,
                                   const unsigned *src_argb,
                                   float x0, float y0, float z0,
                                   const float rtc[4]) {
    float zx = g_px.xfer.zoom_x;
    float zy = g_px.xfer.zoom_y;
    float left, top, right, bottom;
    int clip_x0, clip_x1, clip_y0_gl, clip_y1_gl;
    unsigned flags = 0u;
    int rgb_mask = color_write_rgb_mask(ctx);
    int lop = active_logic_op(ctx);
    unsigned sy, sx;

    if (!compute_clip_box_g9(ctx, &left, &top, &right, &bottom))
        return;
    if (!is_finite_f(zx) || !is_finite_f(zy) || zx == 0.0f || zy == 0.0f)
        return;

    /* Fast path: zoom == (1, 1) and simple opaque overwrite -> exact G9_COPY_RECT! */
    if (zx == 1.0f && zy == 1.0f && simple_raster_fast(ctx)) {
        PixelRect rect;
        if (!clip_pixels(ctx, &rect, (GLsizei)w, (GLsizei)h, x0, y0, 4u, 1))
            return;
        ctx->gpu_tex_valid = 0;
        for (int y = rect.bottom; y < rect.top; ++y) {
            const unsigned *srow = src_argb + (unsigned)y * w;
            for (int x = rect.left; x < rect.right; ) {
                unsigned tile[256];
                unsigned n = (unsigned)(rect.right - x);
                unsigned k;
                if (n > 256u) n = 256u;
                for (k = 0u; k < n; k++)
                    tile[k] = srow[(unsigned)x + k] | 0xFF000000u;
                if (!g9_blit((unsigned)(rect.x + x),
                             ctx->fb_height - 1u - (unsigned)(rect.y + y),
                             n, 1u, 0u, tile, n)) {
                    set_error(ctx, GL_INVALID_OPERATION);
                    return;
                }
                x += (int)n;
            }
        }
        return;
    }

    if (!fragment_flags(ctx, &flags))
        return;
    if (flags & G9_TEX) {
        const G9GlTexObj *tex = active_tex_obj(ctx);
        if (!sync_level(ctx, tex, 0u, active_tex_is_1d(ctx))) {
            set_error(ctx, GL_INVALID_OPERATION);
            return;
        }
    }

    clip_x0 = (int)left;
    clip_x1 = (int)right;
    clip_y0_gl = (int)ctx->fb_height - (int)bottom;
    clip_y1_gl = (int)ctx->fb_height - (int)top;

    for (sy = 0u; sy < h; sy++) {
        float y_a = y0 + (float)sy * zy;
        float y_b = y0 + (float)(sy + 1u) * zy;
        float y_lo = (y_a < y_b) ? y_a : y_b;
        float y_hi = (y_a > y_b) ? y_a : y_b;
        int gy0 = game_ceil_i(y_lo - 0.5f);
        int gy1 = game_ceil_i(y_hi - 0.5f);
        if (gy0 < clip_y0_gl) gy0 = clip_y0_gl;
        if (gy1 > clip_y1_gl) gy1 = clip_y1_gl;
        if (gy0 >= gy1) continue;

        for (sx = 0u; sx < w; sx++) {
            float x_a = x0 + (float)sx * zx;
            float x_b = x0 + (float)(sx + 1u) * zx;
            float x_lo = (x_a < x_b) ? x_a : x_b;
            float x_hi = (x_a > x_b) ? x_a : x_b;
            int gx0 = game_ceil_i(x_lo - 0.5f);
            int gx1 = game_ceil_i(x_hi - 0.5f);
            unsigned argb = src_argb[sy * w + sx];
            int gy, gx;
            if (gx0 < clip_x0) gx0 = clip_x0;
            if (gx1 > clip_x1) gx1 = clip_x1;
            if (gx0 >= gx1) continue;

            if (flags == 0u && rgb_mask == 7 && lop < 0) {
                int g9_y0 = (int)ctx->fb_height - gy1;
                if (!g9_blit((unsigned)gx0, (unsigned)g9_y0,
                             (unsigned)(gx1 - gx0), (unsigned)(gy1 - gy0),
                             argb | 0xFF000000u, NULL, 0u)) {
                    set_error(ctx, GL_INVALID_OPERATION);
                    return;
                }
            } else {
                for (gy = gy0; gy < gy1; gy++) {
                    for (gx = gx0; gx < gx1; gx++) {
                        if (!raster_put_pixel(ctx, gx, gy, z0, argb, rtc, flags, rgb_mask, lop))
                            return;
                    }
                }
            }
        }
    }
}

void APIENTRY glBitmap(GLsizei width, GLsizei height, GLfloat xorig, GLfloat yorig,
                       GLfloat xmove, GLfloat ymove, const GLubyte *bitmap) {
    G9GlContext *ctx = active_ctx();
    PixelRect rect;
    float x0, y0, z0, w0, rgb[4], rtc[4];

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_bitmap(ctx, width, height, xorig, yorig, xmove, ymove, bitmap);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!game_get_raster_pos(&x0, &y0, &z0, &w0)) return;
    game_get_raster_color(rgb);
    game_get_raster_texcoord(rtc);

    if (g_sf.render_mode != GL_RENDER) {
        if (width > 0 && height > 0)
            sf_submit_raster((float)GL_BITMAP_TOKEN, x0, y0, z0, w0, rgb, rtc);
        game_advance_raster_pos(xmove, ymove);
        return;
    }

    if (clip_pixels(ctx, &rect, width, height, x0 - xorig, y0 - yorig, 0u, 0)) {
        if (!bitmap) { set_error(ctx, GL_INVALID_VALUE); return; }

        if (simple_raster_fast(ctx)) {
            unsigned color = pack_argb(rgb[0], rgb[1], rgb[2]);
            for (int y = rect.bottom; y < rect.top; ++y) {
                const GLubyte *bits = bitmap + ((unsigned)ctx->unpack.skip_rows + (unsigned)y) * rect.stride;
                int first = -1;
                for (int x = rect.left; x <= rect.right; ++x) {
                    int set = 0;
                    if (x < rect.right) {
                        unsigned sc = (unsigned)ctx->unpack.skip_pixels + (unsigned)x;
                        unsigned bit = ctx->unpack.lsb_first ? (sc & 7u) : (7u - (sc & 7u));
                        set = (int)(((unsigned)bits[sc >> 3] >> bit) & 1u);
                    }
                    if (set) {
                        if (first < 0) first = x;
                    } else if (first >= 0) {
                        if (!g9_blit((unsigned)(rect.x + first),
                                     ctx->fb_height - 1u - (unsigned)(rect.y + y),
                                     (unsigned)(x - first), 1u, color, NULL, 0u)) {
                            set_error(ctx, GL_INVALID_OPERATION);
                            return;
                        }
                        first = -1;
                    }
                }
            }
        } else {
            unsigned flags = 0u;
            int rgb_mask = color_write_rgb_mask(ctx);
            int lop = active_logic_op(ctx);
            unsigned argb = pack_argba(rgb[0], rgb[1], rgb[2], rgb[3]);
            if (fragment_flags(ctx, &flags)) {
                if (flags & G9_TEX) {
                    const G9GlTexObj *tex = active_tex_obj(ctx);
                    if (!sync_level(ctx, tex, 0u, active_tex_is_1d(ctx))) {
                        set_error(ctx, GL_INVALID_OPERATION);
                        return;
                    }
                }
                for (int y = rect.bottom; y < rect.top; ++y) {
                    const GLubyte *bits = bitmap + ((unsigned)ctx->unpack.skip_rows + (unsigned)y) * rect.stride;
                    for (int x = rect.left; x < rect.right; ++x) {
                        unsigned sc = (unsigned)ctx->unpack.skip_pixels + (unsigned)x;
                        unsigned bit = ctx->unpack.lsb_first ? (sc & 7u) : (7u - (sc & 7u));
                        if (((unsigned)bits[sc >> 3] >> bit) & 1u) {
                            if (!raster_put_pixel(ctx, rect.x + x, rect.y + y, z0,
                                                  argb, rtc, flags, rgb_mask, lop))
                                return;
                        }
                    }
                }
            }
        }
    }
    game_advance_raster_pos(xmove, ymove);
}

void APIENTRY glDrawPixels(GLsizei width, GLsizei height, GLenum format,
                           GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    unsigned comps = 0u, tbytes = 0u;
    float x0, y0, z0, w0, rgb[4], rtc[4];

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_draw_pixels(ctx, width, height, format, type, pixels);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes)) return;
    if (width == 0 || height == 0) return;
    if (!pixels) { set_error(ctx, GL_INVALID_VALUE); return; }

    if (!game_get_raster_pos(&x0, &y0, &z0, &w0)) return;
    game_get_raster_color(rgb);
    game_get_raster_texcoord(rtc);

    if (g_sf.render_mode != GL_RENDER) {
        sf_submit_raster((float)GL_DRAW_PIXEL_TOKEN, x0, y0, z0, w0, rgb, rtc);
        return;
    }

    /* Fast path for unzoomed simple RGBA/RGB/BGR/BGRA/LUMINANCE/LA GL_UNSIGNED_BYTE:
     * keeps zero heap allocation and exact G9_COPY_RECT behavior for GLTEST! */
    if (g_px.xfer.zoom_x == 1.0f && g_px.xfer.zoom_y == 1.0f &&
        simple_raster_fast(ctx) && type == GL_UNSIGNED_BYTE &&
        px_store_is_default(&ctx->unpack) && px_transfer_is_identity() &&
        format != GL_COLOR_INDEX && format != GL_ALPHA) {
        PixelRect rect;
        if (!clip_pixels(ctx, &rect, width, height, x0, y0, comps, 1))
            return;
        ctx->gpu_tex_valid = 0;
        for (int y = rect.bottom; y < rect.top; ++y) {
            const GLubyte *row = (const GLubyte *)pixels + (unsigned)y * rect.stride;
            for (int x = rect.left; x < rect.right; ) {
                unsigned tile[256];
                unsigned n = (unsigned)(rect.right - x);
                if (n > 256u) n = 256u;
                G9GlPixelStore tmp_st;
                px_store_init(&tmp_st);
                tmp_st.alignment = 1;
                px_unpack_rect_argb(tile, n, 0u, 0u, n, 1u, G9GL_TEX_FMT_RGB,
                                    format, type, &tmp_st, row + (unsigned)x * comps);
                if (!g9_blit((unsigned)(rect.x + x),
                             ctx->fb_height - 1u - (unsigned)(rect.y + y),
                             n, 1u, 0u, tile, n)) {
                    set_error(ctx, GL_INVALID_OPERATION);
                    return;
                }
                x += (int)n;
            }
        }
        return;
    }

    if ((unsigned)width > G9GL_MAX_W * 4u || (unsigned)height > G9GL_MAX_H * 4u) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    {
        unsigned count = (unsigned)width * (unsigned)height;
        unsigned *buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)(count * sizeof(unsigned)));
        if (!buf) { set_error(ctx, GL_OUT_OF_MEMORY); return; }
        px_unpack_rect_argb(buf, (unsigned)width, 0u, 0u,
                            (unsigned)width, (unsigned)height,
                            G9GL_TEX_FMT_RGBA, format, type, &ctx->unpack, pixels);
        raster_draw_argb_image(ctx, (unsigned)width, (unsigned)height, buf,
                               x0, y0, z0, rtc);
        GlobalFree((HGLOBAL)buf);
    }
}

void APIENTRY glCopyPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum type) {
    G9GlContext *ctx = active_ctx();
    float x0, y0, z0, w0, rgb[4], rtc[4];
    unsigned count, row, col;
    unsigned *buf;
    int do_xfer;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_copy_pixels(x, y, width, height, type);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (type == GL_DEPTH || type == GL_STENCIL) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (type != GL_COLOR) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (width == 0 || height == 0) return;
    if (!game_get_raster_pos(&x0, &y0, &z0, &w0)) return;
    game_get_raster_color(rgb);
    game_get_raster_texcoord(rtc);

    if (g_sf.render_mode != GL_RENDER) {
        sf_submit_raster((float)GL_COPY_PIXEL_TOKEN, x0, y0, z0, w0, rgb, rtc);
        return;
    }

    if ((unsigned)width > G9GL_MAX_W * 2u || (unsigned)height > G9GL_MAX_H * 2u) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }
    count = (unsigned)width * (unsigned)height;
    buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)(count * sizeof(unsigned)));
    if (!buf) { set_error(ctx, GL_OUT_OF_MEMORY); return; }

    do_xfer = !px_transfer_is_identity();
    for (row = 0u; row < (unsigned)height; row++) {
        GLint gl_y = y + (GLint)row;
        for (col = 0u; col < (unsigned)width; col++) {
            GLint gl_x = x + (GLint)col;
            unsigned argb = 0xFF000000u;
            if (gl_x >= 0 && gl_x < (GLint)ctx->fb_width &&
                gl_y >= 0 && gl_y < (GLint)ctx->fb_height) {
                (void)g9_read((unsigned)gl_x, (ctx->fb_height - 1u) - (unsigned)gl_y, &argb);
                argb |= 0xFF000000u;
            }
            if (do_xfer) {
                float r = (float)((argb >> 16) & 0xFFu) * (1.0f / 255.0f);
                float g = (float)((argb >> 8) & 0xFFu) * (1.0f / 255.0f);
                float b = (float)(argb & 0xFFu) * (1.0f / 255.0f);
                float a = 1.0f;
                px_apply_rgba_transfer(&r, &g, &b, &a);
                argb = pack_argba(r, g, b, a);
            }
            buf[row * (unsigned)width + col] = argb;
        }
    }

    raster_draw_argb_image(ctx, (unsigned)width, (unsigned)height, buf,
                           x0, y0, z0, rtc);
    GlobalFree((HGLOBAL)buf);
}
