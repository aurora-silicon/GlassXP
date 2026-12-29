/* Glass9x guest OpenGL 1.1 -> native ARM64 directional lighting state packer.
 *
 * Included by g9xgl.c AFTER lighting.h (and sibling modules) with G9NativeLight
 * already defined via ../geometry_light.h.
 *
 * Supported native lighting subset (exact parity with gl/lighting.h):
 * - Unlit draws (GL_LIGHTING disabled, GL_FOG disabled, GL_COLOR_MATERIAL disabled):
 *   sets l->enabled = 0 and returns 1.
 * - Lit draws (GL_LIGHTING enabled, GL_FOG disabled, GL_COLOR_MATERIAL disabled,
 *   GL_LIGHT_MODEL_TWO_SIDE == 0, GL_LIGHT_MODEL_LOCAL_VIEWER == 0):
 *   0..G9_NATIVE_LIGHT_MAX (4) simultaneously enabled directional lights
 *   (eye-space position.w == 0) among GL_LIGHT0..GL_LIGHT7, zero effective
 *   specular (mat->specular[c] == 0 || lt->specular[c] == 0 for c = 0..2),
 *   GL_NORMALIZE supported, inverse-transpose 3x3 normal matrix, front material
 *   emission/ambient/diffuse/alpha and global ambient.
 * - All other configurations (fog, color material, positional/spot lights,
 *   non-zero specular, >4 active lights, local viewer, two-side, or non-finite
 *   state) return 0 to force legacy per-vertex lighting without modifying *l.
 */
#ifndef GLASS9X_GL_NATIVE_LIGHT_H
#define GLASS9X_GL_NATIVE_LIGHT_H

static int g9nl_f32_ieee_finite(float v) {
    union {
        float f;
        unsigned u;
    } cvt;
    cvt.f = v;
    return ((cvt.u & 0x7F800000u) != 0x7F800000u) ? 1 : 0;
}

static int g9nl_f32_finite(float v) {
    if (!g9nl_f32_ieee_finite(v))
        return 0;
    return is_finite_f(v);
}

/* Populate G9NativeLight from active OpenGL 1.1 lighting state.
 * Entire *l is zeroed by caller. Returns 1 if supported, 0 to force legacy. */
static int native_light_state(G9GlContext *ctx, G9NativeLight *l) {
    const G9LightMaterial *mat;
    float base_rgb[3];
    float alpha;
    float dirs[G9_NATIVE_LIGHT_MAX][3];
    float ambs[G9_NATIVE_LIGHT_MAX][3];
    float diffs[G9_NATIVE_LIGHT_MAX][3];
    unsigned count = 0u;
    unsigned i, c;

    if (!ctx || !l)
        return 0;

    g9l_ensure_init();

    if (g_light.fog_enabled || g_light.color_material_enabled)
        return 0;

    if (!g_light.lighting_enabled) {
        l->enabled = 0u;
        return 1;
    }

    if (g_light.two_side || g_light.local_viewer)
        return 0;
    if (ctx->mv_top >= G9GL_MV_STACK_MAX)
        return 0;

    mat = &g_light.front_mat;
    if (!g9nl_f32_finite(mat->shininess) ||
        mat->shininess < 0.0f || mat->shininess > 128.0f)
        return 0;

    for (c = 0u; c < 3u; c++) {
        float prod;
        if (!g9nl_f32_finite(mat->emission[c]) ||
            !g9nl_f32_finite(mat->ambient[c]) ||
            !g9nl_f32_finite(mat->diffuse[c]) ||
            !g9nl_f32_finite(mat->specular[c]) ||
            !g9nl_f32_finite(g_light.model_ambient[c]))
            return 0;
        prod = mat->ambient[c] * g_light.model_ambient[c];
        if (!g9nl_f32_finite(prod))
            return 0;
        base_rgb[c] = mat->emission[c] + prod;
        if (!g9nl_f32_finite(base_rgb[c]))
            return 0;
    }

    if (!g9nl_f32_finite(mat->diffuse[3]))
        return 0;
    alpha = g9l_clamp01f(mat->diffuse[3]);

    g9l_update_normal_matrix(ctx->mv_stack[ctx->mv_top]);
    for (i = 0u; i < 9u; i++) {
        if (!g9nl_f32_finite(g_light.normal_mat[i]))
            return 0;
    }

    for (i = 0u; i < G9L_MAX_LIGHTS; i++) {
        const G9LightSource *lt = &g_light.lights[i];
        float px, py, pz, len2, llen;
        float lx, ly, lz;

        if (!lt->enabled)
            continue;
        if (count >= G9_NATIVE_LIGHT_MAX)
            return 0;

        if (!g9nl_f32_finite(lt->position[0]) ||
            !g9nl_f32_finite(lt->position[1]) ||
            !g9nl_f32_finite(lt->position[2]) ||
            !g9nl_f32_finite(lt->position[3]) ||
            lt->position[3] != 0.0f)
            return 0;

        for (c = 0u; c < 3u; c++) {
            if (!g9nl_f32_finite(lt->specular[c]))
                return 0;
            if (mat->specular[c] != 0.0f && lt->specular[c] != 0.0f)
                return 0;
        }

        px = lt->position[0];
        py = lt->position[1];
        pz = lt->position[2];
        len2 = px * px + py * py + pz * pz;
        if (!g9nl_f32_ieee_finite(len2))
            return 0;
        llen = g9_sqrtf(len2);
        if (llen > 1.0e-30f) {
            float inv_llen = 1.0f / llen;
            float dlen2;
            lx = px * inv_llen;
            ly = py * inv_llen;
            lz = pz * inv_llen;
            if (!g9nl_f32_finite(lx) || !g9nl_f32_finite(ly) || !g9nl_f32_finite(lz))
                return 0;
            if (lx < -1.01f || lx > 1.01f ||
                ly < -1.01f || ly > 1.01f ||
                lz < -1.01f || lz > 1.01f)
                return 0;
            dlen2 = lx * lx + ly * ly + lz * lz;
            if (!(dlen2 >= 0.999f && dlen2 <= 1.001f))
                return 0;
        } else {
            lx = 0.0f;
            ly = 0.0f;
            lz = 0.0f;
        }

        dirs[count][0] = lx;
        dirs[count][1] = ly;
        dirs[count][2] = lz;

        for (c = 0u; c < 3u; c++) {
            float ap, dp;
            if (!g9nl_f32_finite(lt->ambient[c]) ||
                !g9nl_f32_finite(lt->diffuse[c]))
                return 0;
            ap = mat->ambient[c] * lt->ambient[c];
            dp = mat->diffuse[c] * lt->diffuse[c];
            if (!g9nl_f32_finite(ap) || !g9nl_f32_finite(dp))
                return 0;
            ambs[count][c] = ap;
            diffs[count][c] = dp;
        }

        count++;
    }

    l->enabled = 1u;
    l->normalize = g_light.normalize_enabled ? 1u : 0u;
    l->light_count = count;
    l->reserved = 0u;
    for (i = 0u; i < 9u; i++)
        l->normal_mat[i] = g_light.normal_mat[i];
    for (c = 0u; c < 3u; c++)
        l->base_rgb[c] = base_rgb[c];
    l->alpha = alpha;

    for (i = 0u; i < count; i++) {
        for (c = 0u; c < 3u; c++) {
            l->light_dir[i][c] = dirs[i][c];
            l->light_amb[i][c] = ambs[i][c];
            l->light_diff[i][c] = diffs[i][c];
        }
    }
    for (i = count; i < G9_NATIVE_LIGHT_MAX; i++) {
        for (c = 0u; c < 3u; c++) {
            l->light_dir[i][c] = 0.0f;
            l->light_amb[i][c] = 0.0f;
            l->light_diff[i][c] = 0.0f;
        }
    }
    l->pad[0] = 0u;
    l->pad[1] = 0u;
    l->pad[2] = 0u;
    return 1;
}

#endif /* GLASS9X_GL_NATIVE_LIGHT_H */
