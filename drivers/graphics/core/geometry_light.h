/* Bounded freestanding directional lighting state and evaluator for Glass9x.
 *
 * Self-contained pure freestanding C without includes:
 * - Only 32-bit unsigned and float types in G9NativeLight and engine math.
 * - Zero heap, zero libc/libm/libgcc, zero pointers in struct.
 * - Fixed 56-word (224-byte) layout, multiple of 4 words and <= 64 words,
 *   with unsigned enabled as the first member.
 *
 * Split include guards allow including once for G9NativeLight layout and a
 * second time with G9_NATIVE_ENGINE defined for G9LightValid / G9ApplyLight.
 */
#ifndef GLASS9X_GEOMETRY_LIGHT_TYPES_H
#define GLASS9X_GEOMETRY_LIGHT_TYPES_H

#define G9_NATIVE_LIGHT_MAX   4u
#define G9_NATIVE_LIGHT_WORDS 56u

typedef struct {
    unsigned enabled;
    unsigned normalize;
    unsigned light_count;
    unsigned reserved;
    float normal_mat[9];
    float base_rgb[3];
    float alpha;
    float light_dir[G9_NATIVE_LIGHT_MAX][3];
    float light_amb[G9_NATIVE_LIGHT_MAX][3];
    float light_diff[G9_NATIVE_LIGHT_MAX][3];
    unsigned pad[3];
} G9NativeLight;

typedef char g9_light_chk_u32[(sizeof(unsigned) == 4u) ? 1 : -1];
typedef char g9_light_chk_f32[(sizeof(float) == 4u) ? 1 : -1];
typedef char g9_light_chk_size[(sizeof(G9NativeLight) == G9_NATIVE_LIGHT_WORDS * 4u) ? 1 : -1];
typedef char g9_light_chk_mult4[((sizeof(G9NativeLight) % 16u) == 0u) ? 1 : -1];
typedef char g9_light_chk_limit[(sizeof(G9NativeLight) <= 64u * 4u) ? 1 : -1];

#endif /* GLASS9X_GEOMETRY_LIGHT_TYPES_H */

#if defined(G9_NATIVE_ENGINE) && !defined(GLASS9X_GEOMETRY_LIGHT_ENGINE_H)
#define GLASS9X_GEOMETRY_LIGHT_ENGINE_H

static unsigned g9_light_f32_bits(float v) {
    union {
        float f;
        unsigned u;
    } cvt;
    cvt.f = v;
    return cvt.u;
}

static int g9_light_f32_finite(float v) {
    unsigned u = g9_light_f32_bits(v);
    if ((u & 0x7F800000u) == 0x7F800000u)
        return 0;
    return (v >= -1.0e30f) && (v <= 1.0e30f);
}

static float g9_light_clamp01f(float v) {
    if (!(v > 0.0f))
        return 0.0f;
    if (v >= 1.0f)
        return 1.0f;
    return v;
}

/* Pure 32-bit IEEE-754 single-precision sqrt (matches g9_sqrtf, guards Inf/NaN). */
static float g9_light_sqrtf(float x) {
    union {
        float f;
        unsigned u;
    } cvt;
    float y;
    unsigned i;
    cvt.f = x;
    if ((cvt.u & 0x7F800000u) == 0x7F800000u || !(x > 0.0f))
        return 0.0f;
    cvt.u = (cvt.u >> 1) + 0x1FC00000u;
    y = cvt.f;
    for (i = 0u; i < 5u; i++)
        y = 0.5f * (y + x / y);
    return y;
}

static int G9LightValid(const G9NativeLight *l) {
    unsigned i, c;

    if (!l)
        return 0;
    if (l->reserved != 0u || l->pad[0] != 0u || l->pad[1] != 0u || l->pad[2] != 0u)
        return 0;

    if (l->enabled == 0u) {
        if (l->normalize != 0u || l->light_count != 0u)
            return 0;
        for (i = 0u; i < 9u; i++) {
            if (g9_light_f32_bits(l->normal_mat[i]) != 0u)
                return 0;
        }
        for (c = 0u; c < 3u; c++) {
            if (g9_light_f32_bits(l->base_rgb[c]) != 0u)
                return 0;
        }
        if (g9_light_f32_bits(l->alpha) != 0u)
            return 0;
        for (i = 0u; i < G9_NATIVE_LIGHT_MAX; i++) {
            for (c = 0u; c < 3u; c++) {
                if (g9_light_f32_bits(l->light_dir[i][c]) != 0u ||
                    g9_light_f32_bits(l->light_amb[i][c]) != 0u ||
                    g9_light_f32_bits(l->light_diff[i][c]) != 0u)
                    return 0;
            }
        }
        return 1;
    }

    if (l->enabled != 1u || l->normalize > 1u || l->light_count > G9_NATIVE_LIGHT_MAX)
        return 0;

    for (i = 0u; i < 9u; i++) {
        if (!g9_light_f32_finite(l->normal_mat[i]))
            return 0;
    }
    for (c = 0u; c < 3u; c++) {
        if (!g9_light_f32_finite(l->base_rgb[c]))
            return 0;
    }
    if (!g9_light_f32_finite(l->alpha) || l->alpha < 0.0f || l->alpha > 1.0f)
        return 0;

    for (i = 0u; i < l->light_count; i++) {
        float dx = l->light_dir[i][0];
        float dy = l->light_dir[i][1];
        float dz = l->light_dir[i][2];
        float len2;
        if (!g9_light_f32_finite(dx) || !g9_light_f32_finite(dy) || !g9_light_f32_finite(dz))
            return 0;
        if (dx < -1.01f || dx > 1.01f ||
            dy < -1.01f || dy > 1.01f ||
            dz < -1.01f || dz > 1.01f)
            return 0;
        if (!(dx == 0.0f && dy == 0.0f && dz == 0.0f)) {
            len2 = dx * dx + dy * dy + dz * dz;
            if (!(len2 >= 0.999f && len2 <= 1.001f))
                return 0;
        }
        for (c = 0u; c < 3u; c++) {
            if (!g9_light_f32_finite(l->light_amb[i][c]) ||
                !g9_light_f32_finite(l->light_diff[i][c]))
                return 0;
        }
    }

    for (i = l->light_count; i < G9_NATIVE_LIGHT_MAX; i++) {
        for (c = 0u; c < 3u; c++) {
            if (g9_light_f32_bits(l->light_dir[i][c]) != 0u ||
                g9_light_f32_bits(l->light_amb[i][c]) != 0u ||
                g9_light_f32_bits(l->light_diff[i][c]) != 0u)
                return 0;
        }
    }

    return 1;
}

static void G9ApplyLight(const G9NativeLight *l, const float *normal, float *rgba) {
    const float *nm;
    float onx, ony, onz;
    float nx, ny, nz;
    float sum_r, sum_g, sum_b;
    unsigned count, i;

    if (!l || !rgba || l->enabled != 1u)
        return;

    onx = normal ? normal[0] : 0.0f;
    ony = normal ? normal[1] : 0.0f;
    onz = normal ? normal[2] : 1.0f;

    nm = l->normal_mat;
    nx = nm[0] * onx + nm[1] * ony + nm[2] * onz;
    ny = nm[3] * onx + nm[4] * ony + nm[5] * onz;
    nz = nm[6] * onx + nm[7] * ony + nm[8] * onz;

    if (!g9_light_f32_finite(nx) || !g9_light_f32_finite(ny) || !g9_light_f32_finite(nz)) {
        nx = 0.0f;
        ny = 0.0f;
        nz = 0.0f;
    } else if (l->normalize) {
        float nlen = g9_light_sqrtf(nx * nx + ny * ny + nz * nz);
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

    sum_r = l->base_rgb[0];
    sum_g = l->base_rgb[1];
    sum_b = l->base_rgb[2];

    count = (l->light_count <= G9_NATIVE_LIGHT_MAX) ? l->light_count : G9_NATIVE_LIGHT_MAX;
    for (i = 0u; i < count; i++) {
        float lr = l->light_amb[i][0];
        float lg = l->light_amb[i][1];
        float lb = l->light_amb[i][2];
        float ndotl = nx * l->light_dir[i][0] +
                      ny * l->light_dir[i][1] +
                      nz * l->light_dir[i][2];
        if (ndotl > 0.0f) {
            lr += ndotl * l->light_diff[i][0];
            lg += ndotl * l->light_diff[i][1];
            lb += ndotl * l->light_diff[i][2];
        }
        sum_r += lr;
        sum_g += lg;
        sum_b += lb;
    }

    rgba[0] = g9_light_clamp01f(sum_r);
    rgba[1] = g9_light_clamp01f(sum_g);
    rgba[2] = g9_light_clamp01f(sum_b);
    rgba[3] = g9_light_clamp01f(l->alpha);
}

#endif /* defined(G9_NATIVE_ENGINE) && !defined(GLASS9X_GEOMETRY_LIGHT_ENGINE_H) */
