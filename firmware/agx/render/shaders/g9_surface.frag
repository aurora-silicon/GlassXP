#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

/* Firmware-owned compact draw packet and previous surface. There are no
 * guest-provided GPU addresses. These match g9_render_submit.h. */
layout(buffer_reference, scalar, buffer_reference_align = 4) readonly buffer Words {
    uint data[];
};
uint g9_word(uint index) { Words src = Words(0x5000000000ul); return src.data[index]; }
uint g9_texel(uint index) { return g9_word(24u + index); }
uint g9_plane(uint index) { Words src = Words(0x5800000000ul); return src.data[index]; }

#ifdef G9_HW_TEXEL
/* R32_UINT view of the same fixed read-only packet. Keep all filtering
 * arithmetic in integers, including the fallback for bilinear samples. */
layout(set = 0, binding = 0) uniform usampler2D g9_atlas;
uint g9_nearest(uint index) {
    uint idx = min(index, 131071u);
    return texelFetch(g9_atlas, ivec2(int(idx & 511u), int(idx >> 9u)), 0).r;
}
#else
#define g9_nearest g9_texel
#endif
#include "g9_game.frag"

/* xy are sample-space coordinates of the compact target, z distinguishes
 * the reload triangle from draw geometry. All vertices have w=1. */
layout(location = 0) in vec4 sample_pos;
layout(location = 0) out vec4 out_color;

uint planar(uvec2 p) {
    uint off = p.y * 80u + (p.x >> 3);
    uint shift = 8u * (off & 3u) + 7u - (p.x & 7u);
    uint idx = 0u;
    for (uint i=0u; i<4u; ++i)
        idx |= ((g9_texel(16u + i * 16384u + (off >> 2)) >> shift) & 1u) << i;
    return g9_texel(idx);
}

void main() {
    uvec2 local = uvec2(max(sample_pos.xy, vec2(0.0)));
    uint sx = g9_word(1u), sy = g9_word(2u);
    uint width = g9_word(3u), height = g9_word(4u);
    uint rows = g9_word(6u);
    bool depth_row = local.y >= rows;
    uvec2 pixel = uvec2(sx, sy) + uvec2(local.x, local.y - (depth_row ? rows : 0u));
    uint result = 0u;
    if (local.x < g9_word(5u) && pixel.x < width && pixel.y < height) {
        uint flags = g9_word(7u);
        if (flags == 1024u) {
            result = planar(pixel);
        } else {
            uint offset = pixel.y * width + pixel.x;
            uint color = g9_plane(offset);
            uint depth = (flags & 6u) != 0u ? g9_plane(width * height + offset) : 0u;
            if (sample_pos.z > 0.5) {
                /* The last covered primitive owns the sample. Reconstruct
                 * overlapping predecessors in guest order, without racing
                 * a depth write or reading a live render target. */
                // Each tile holds two words of ordered command bits after
                // the 60 command slots. Rectangles always use command 0.
                uint count = min(g9_word(0u), 60u);
                uvec2 candidates = uvec2(1u, 0u);
                if (count > 1u) {
                    uvec2 tile = pixel >> min(g9_word(8u), 5u);
                    uint index = min(tile.y * g9_word(9u) + tile.x, 1279u);
                    uint at = 24u + 131072u + 60u * 24u + 2u * index;
                    candidates = uvec2(g9_word(at), g9_word(at + 1u));
                }
                while (any(notEqual(candidates, uvec2(0u)))) {
                    bool first = candidates.x != 0u;
                    uint bits = first ? candidates.x : candidates.y;
                    uint i = uint(findLSB(bits)) + (first ? 0u : 32u);
                    if (i >= count) break;
                    if (first) candidates.x &= bits - 1u;
                    else candidates.y &= bits - 1u;
                    g9_shade(24u + 131072u + i * 24u, ivec2(pixel), color, depth);
                }
            }
            result = depth_row ? depth : color;
        }
    }
    /* BGRA8 PBE writes the exact little-endian packed word, including
     * depth's high byte and untouched alpha. */
    out_color = vec4((result >> 16) & 255u, (result >> 8) & 255u,
                     result & 255u, result >> 24) * (1.0 / 255.0);
}
