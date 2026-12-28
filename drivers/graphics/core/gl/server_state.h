/* Shared attribute stack slots covering all OpenGL 1.1 server state outside
 * the core fields saved directly in game_extras.h. */
typedef struct {
    G9LightState lights;
    int alpha_test;
    GLenum alpha_func;
    GLfloat alpha_ref;
    GLfloat point_size, line_width;
    GLfloat normal[3];
    GLfloat texcoord[4];

    /* GL_COLOR_BUFFER_BIT / GL_ENABLE_BIT */
    int color_mask[4];
    GLuint index_mask;
    float clear_index;
    GLenum draw_buffer;
    int dither_enabled;
    int color_logic_op;
    int index_logic_op;
    GLenum logic_op_mode;

    /* GL_ACCUM_BUFFER_BIT */
    float accum_clear[4];

    /* GL_STENCIL_BUFFER_BIT */
    GLint stencil_clear, stencil_ref;
    GLuint stencil_value_mask, stencil_write_mask;
    GLenum stencil_func, stencil_fail, stencil_zfail, stencil_zpass;

    /* GL_POLYGON_BIT / GL_ENABLE_BIT */
    GLenum poly_mode_front, poly_mode_back;
    float poly_offset_factor, poly_offset_units;
    int poly_offset_fill, poly_offset_line, poly_offset_point;

    /* GL_TRANSFORM_BIT / GL_ENABLE_BIT */
    double clip_planes[6][4];
    unsigned clip_plane_mask;

    /* GL_TEXTURE_BIT / GL_ENABLE_BIT */
    int tex1d_enabled;
    GLuint tex1d_binding_name;
    GLenum tex1d_wrap_s, tex1d_min_filter, tex1d_mag_filter;
    float tex1d_priority, tex1d_border_color[4];
    float tex2d_priority, tex2d_border_color[4];
    float tex_env_color[4];
    G9TexGenCoord texgen[4];

    /* GL_PIXEL_MODE_BIT */
    G9PixelTransferState px_xfer;
    GLenum read_buffer;

    /* GL_HINT_BIT */
    GLenum hints[5];

    /* GL_LIST_BIT */
    GLuint list_base;

    /* GL_EVAL_BIT / GL_ENABLE_BIT */
    int map1_enabled[G9EV_NUM_MAPS];
    int map2_enabled[G9EV_NUM_MAPS];
    int auto_normal;
    GLint grid1_n;
    float grid1_u1, grid1_u2;
    GLint grid2_un, grid2_vn;
    float grid2_u1, grid2_u2, grid2_v1, grid2_v2;
} G9ServerSlot;

static G9ServerSlot g_server_slots[16];

static void save_extra_state(unsigned depth, GLbitfield mask) {
    G9ServerSlot *dst = &g_server_slots[depth];
    G9GlContext *ctx = active_ctx();
    unsigned i, j;

    if (mask & GL_POINT_BIT) dst->point_size = ctx->point_size;
    if (mask & GL_LINE_BIT) dst->line_width = ctx->line_width;
    if (mask & (GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT)) {
        dst->alpha_test = ctx->alpha_test;
        dst->alpha_func = ctx->alpha_func;
        dst->alpha_ref = ctx->alpha_ref;
        dst->dither_enabled = ctx->dither_enabled;
        dst->color_logic_op = ctx->color_logic_op;
        dst->index_logic_op = ctx->index_logic_op;
        dst->logic_op_mode = ctx->logic_op_mode;
        for (i = 0u; i < 4u; i++) dst->color_mask[i] = ctx->color_mask[i];
        dst->index_mask = ctx->index_mask;
        dst->clear_index = ctx->clear_index;
        dst->draw_buffer = ctx->draw_buffer;
    }
    if (mask & GL_ACCUM_BUFFER_BIT) {
        for (i = 0u; i < 4u; i++) dst->accum_clear[i] = ctx->accum_clear[i];
    }
    if (mask & GL_STENCIL_BUFFER_BIT) {
        dst->stencil_clear = ctx->stencil_clear;
        dst->stencil_ref = ctx->stencil_ref;
        dst->stencil_value_mask = ctx->stencil_value_mask;
        dst->stencil_write_mask = ctx->stencil_write_mask;
        dst->stencil_func = ctx->stencil_func;
        dst->stencil_fail = ctx->stencil_fail;
        dst->stencil_zfail = ctx->stencil_zfail;
        dst->stencil_zpass = ctx->stencil_zpass;
    }
    if (mask & GL_CURRENT_BIT) {
        for (i = 0u; i < 3u; i++) dst->normal[i] = ctx->cur_normal[i];
        for (i = 0u; i < 4u; i++) dst->texcoord[i] = ctx->cur_texcoord[i];
    }
    if (mask & (GL_ENABLE_BIT | GL_POLYGON_BIT)) {
        dst->poly_mode_front = ctx->poly_mode_front;
        dst->poly_mode_back = ctx->poly_mode_back;
        dst->poly_offset_factor = ctx->poly_offset_factor;
        dst->poly_offset_units = ctx->poly_offset_units;
        dst->poly_offset_fill = ctx->poly_offset_fill;
        dst->poly_offset_line = ctx->poly_offset_line;
        dst->poly_offset_point = ctx->poly_offset_point;
    }
    if (mask & (GL_ENABLE_BIT | GL_TRANSFORM_BIT)) {
        dst->clip_plane_mask = ctx->clip_plane_mask;
        for (i = 0u; i < 6u; i++)
            for (j = 0u; j < 4u; j++)
                dst->clip_planes[i][j] = ctx->clip_planes[i][j];
    }
    if (mask & (GL_ENABLE_BIT | GL_TEXTURE_BIT)) {
        const G9GlTexObj *t1 = bound_tex_1d(ctx);
        const G9GlTexObj *t2 = bound_tex(ctx);
        dst->tex1d_enabled = ctx->tex1d_enabled;
        dst->tex1d_binding_name = t1->name;
        dst->tex1d_wrap_s = t1->wrap_s;
        dst->tex1d_min_filter = t1->min_filter;
        dst->tex1d_mag_filter = t1->mag_filter;
        dst->tex1d_priority = t1->priority;
        dst->tex2d_priority = t2->priority;
        for (i = 0u; i < 4u; i++) {
            dst->tex1d_border_color[i] = t1->border_color[i];
            dst->tex2d_border_color[i] = t2->border_color[i];
            dst->tex_env_color[i] = ctx->tex_env_color[i];
            dst->texgen[i] = ctx->texgen[i];
        }
    }
    if (mask & GL_PIXEL_MODE_BIT) {
        dst->px_xfer = g_px.xfer;
        dst->read_buffer = ctx->read_buffer;
    }
    if (mask & GL_HINT_BIT) {
        for (i = 0u; i < 5u; i++) dst->hints[i] = ctx->hints[i];
    }
    if (mask & GL_LIST_BIT) {
        dst->list_base = g_dl_get_list_base();
    }
    if (mask & (GL_ENABLE_BIT | GL_EVAL_BIT)) {
        for (i = 0u; i < G9EV_NUM_MAPS; i++) {
            dst->map1_enabled[i] = g_eval.map1[i].enabled;
            dst->map2_enabled[i] = g_eval.map2[i].enabled;
        }
        dst->auto_normal = g_eval.auto_normal;
        dst->grid1_n = g_eval.grid1_n;
        dst->grid1_u1 = g_eval.grid1_u1;
        dst->grid1_u2 = g_eval.grid1_u2;
        dst->grid2_un = g_eval.grid2_un;
        dst->grid2_vn = g_eval.grid2_vn;
        dst->grid2_u1 = g_eval.grid2_u1;
        dst->grid2_u2 = g_eval.grid2_u2;
        dst->grid2_v1 = g_eval.grid2_v1;
        dst->grid2_v2 = g_eval.grid2_v2;
    }
    if (mask & (GL_ENABLE_BIT | GL_LIGHTING_BIT | GL_FOG_BIT | GL_TRANSFORM_BIT))
        dst->lights = g_light;
}

static void restore_extra_state(unsigned depth, GLbitfield mask) {
    const G9ServerSlot *src = &g_server_slots[depth];
    const G9LightState *ls = &src->lights;
    G9GlContext *ctx = active_ctx();
    unsigned i, j;

    if (mask & GL_POINT_BIT) ctx->point_size = src->point_size;
    if (mask & GL_LINE_BIT) ctx->line_width = src->line_width;
    if (mask & GL_CURRENT_BIT) {
        for (i = 0u; i < 3u; i++) ctx->cur_normal[i] = src->normal[i];
        for (i = 0u; i < 4u; i++) ctx->cur_texcoord[i] = src->texcoord[i];
    }
    if (mask & (GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT)) {
        ctx->alpha_test = src->alpha_test;
        ctx->dither_enabled = src->dither_enabled;
        ctx->color_logic_op = src->color_logic_op;
        ctx->index_logic_op = src->index_logic_op;
    }
    if (mask & GL_COLOR_BUFFER_BIT) {
        ctx->alpha_func = src->alpha_func;
        ctx->alpha_ref = src->alpha_ref;
        ctx->logic_op_mode = src->logic_op_mode;
        for (i = 0u; i < 4u; i++) ctx->color_mask[i] = src->color_mask[i];
        ctx->index_mask = src->index_mask;
        ctx->clear_index = src->clear_index;
        ctx->draw_buffer = src->draw_buffer;
    }
    if (mask & GL_ACCUM_BUFFER_BIT) {
        for (i = 0u; i < 4u; i++) ctx->accum_clear[i] = src->accum_clear[i];
    }
    if (mask & GL_STENCIL_BUFFER_BIT) {
        ctx->stencil_clear = src->stencil_clear;
        ctx->stencil_ref = src->stencil_ref;
        ctx->stencil_value_mask = src->stencil_value_mask;
        ctx->stencil_write_mask = src->stencil_write_mask;
        ctx->stencil_func = src->stencil_func;
        ctx->stencil_fail = src->stencil_fail;
        ctx->stencil_zfail = src->stencil_zfail;
        ctx->stencil_zpass = src->stencil_zpass;
    }
    if (mask & (GL_ENABLE_BIT | GL_POLYGON_BIT)) {
        ctx->poly_offset_fill = src->poly_offset_fill;
        ctx->poly_offset_line = src->poly_offset_line;
        ctx->poly_offset_point = src->poly_offset_point;
    }
    if (mask & GL_POLYGON_BIT) {
        ctx->poly_mode_front = src->poly_mode_front;
        ctx->poly_mode_back = src->poly_mode_back;
        ctx->poly_offset_factor = src->poly_offset_factor;
        ctx->poly_offset_units = src->poly_offset_units;
    }
    if (mask & (GL_ENABLE_BIT | GL_TRANSFORM_BIT)) {
        g_light.normalize_enabled = ls->normalize_enabled;
        ctx->clip_plane_mask = src->clip_plane_mask;
    }
    if (mask & GL_TRANSFORM_BIT) {
        for (i = 0u; i < 6u; i++)
            for (j = 0u; j < 4u; j++)
                ctx->clip_planes[i][j] = src->clip_planes[i][j];
    }
    if (mask & (GL_ENABLE_BIT | GL_LIGHTING_BIT)) {
        g_light.lighting_enabled = ls->lighting_enabled;
        g_light.color_material_enabled = ls->color_material_enabled;
        for (i = 0u; i < G9L_MAX_LIGHTS; i++)
            g_light.lights[i].enabled = ls->lights[i].enabled;
    }
    if (mask & GL_LIGHTING_BIT) {
        g_light.color_material_face = ls->color_material_face;
        g_light.color_material_mode = ls->color_material_mode;
        g_light.local_viewer = ls->local_viewer;
        g_light.two_side = ls->two_side;
        for (i = 0u; i < 4u; i++) g_light.model_ambient[i] = ls->model_ambient[i];
        for (i = 0u; i < G9L_MAX_LIGHTS; i++) g_light.lights[i] = ls->lights[i];
        g_light.front_mat = ls->front_mat;
        g_light.back_mat = ls->back_mat;
        g_light.norm_mat_valid = 0;
    }
    if (mask & (GL_ENABLE_BIT | GL_FOG_BIT)) g_light.fog_enabled = ls->fog_enabled;
    if (mask & GL_FOG_BIT) {
        g_light.fog_mode = ls->fog_mode;
        g_light.fog_density = ls->fog_density;
        g_light.fog_start = ls->fog_start;
        g_light.fog_end = ls->fog_end;
        g_light.fog_index = ls->fog_index;
        for (i = 0u; i < 4u; i++) g_light.fog_color[i] = ls->fog_color[i];
    }
    if (mask & (GL_ENABLE_BIT | GL_TEXTURE_BIT)) {
        ctx->tex1d_enabled = src->tex1d_enabled;
        for (i = 0u; i < 4u; i++) ctx->texgen[i].enabled = src->texgen[i].enabled;
    }
    if (mask & GL_TEXTURE_BIT) {
        G9GlTexObj *t2 = bound_tex(ctx);
        G9GlTexObj *t1;
        t2->priority = src->tex2d_priority;
        for (i = 0u; i < 4u; i++) {
            t2->border_color[i] = src->tex2d_border_color[i];
            ctx->tex_env_color[i] = src->tex_env_color[i];
            ctx->texgen[i] = src->texgen[i];
        }
        if (src->tex1d_binding_name == 0u) {
            ctx->bound_tex1d_slot = 0u;
            t1 = &ctx->tex1d_zero;
        } else {
            int s1 = find_tex_slot(ctx, src->tex1d_binding_name);
            if (s1 < 0) s1 = alloc_tex_slot(ctx, src->tex1d_binding_name);
            if (s1 > 0) {
                ctx->bound_tex1d_slot = (unsigned)s1;
                t1 = &ctx->textures[s1];
                t1->instantiated = 1;
                t1->target_bound = GL_TEXTURE_1D;
            } else {
                ctx->bound_tex1d_slot = 0u;
                t1 = &ctx->tex1d_zero;
                set_error(ctx, GL_OUT_OF_MEMORY);
            }
        }
        t1->wrap_s = src->tex1d_wrap_s;
        t1->min_filter = src->tex1d_min_filter;
        t1->mag_filter = src->tex1d_mag_filter;
        t1->priority = src->tex1d_priority;
        for (i = 0u; i < 4u; i++) t1->border_color[i] = src->tex1d_border_color[i];
    }
    if (mask & (GL_ENABLE_BIT | GL_TEXTURE_BIT))
        ctx->texgen_any = ctx->texgen[0].enabled || ctx->texgen[1].enabled ||
                          ctx->texgen[2].enabled || ctx->texgen[3].enabled;
    if (mask & GL_PIXEL_MODE_BIT) {
        g_px.xfer = src->px_xfer;
        ctx->read_buffer = src->read_buffer;
    }
    if (mask & GL_HINT_BIT) {
        for (i = 0u; i < 5u; i++) ctx->hints[i] = src->hints[i];
    }
    if (mask & GL_LIST_BIT) {
        g_dl_set_list_base(src->list_base);
    }
    if (mask & (GL_ENABLE_BIT | GL_EVAL_BIT)) {
        for (i = 0u; i < G9EV_NUM_MAPS; i++) {
            g_eval.map1[i].enabled = src->map1_enabled[i];
            g_eval.map2[i].enabled = src->map2_enabled[i];
        }
        g_eval.auto_normal = src->auto_normal;
    }
    if (mask & GL_EVAL_BIT) {
        g_eval.grid1_n = src->grid1_n;
        g_eval.grid1_u1 = src->grid1_u1;
        g_eval.grid1_u2 = src->grid1_u2;
        g_eval.grid2_un = src->grid2_un;
        g_eval.grid2_vn = src->grid2_vn;
        g_eval.grid2_u1 = src->grid2_u1;
        g_eval.grid2_u2 = src->grid2_u2;
        g_eval.grid2_v1 = src->grid2_v1;
        g_eval.grid2_v2 = src->grid2_v2;
    }
}

#define G9GL_EXTRA_PUSH_ATTRIB(depth, mask) save_extra_state((depth), (mask))
#define G9GL_EXTRA_POP_ATTRIB(depth, mask) restore_extra_state((depth), (mask))
#define G9GL_EXTRA_RASTER_CLIP(xe, ye, ze, we) clip_eye_point_ok((xe), (ye), (ze), (we))
#define G9GL_EXTRA_RASTER_COLOR(xe, ye, ze, we, out) light_eval_raster_color((xe), (ye), (ze), (we), (out))
