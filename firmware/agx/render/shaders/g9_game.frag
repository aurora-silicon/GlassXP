#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_control_flow_attributes : enable

/*
 * Native G15C GLSL fragment shading include for canonical G9R1 packets.
 *
 * Direct port of drivers/graphics/host/triangle.cl draw_pixel (excluding VGA
 * Mode 12). Wrapper supplies #version, globals, main(), and:
 *   uint g9_word(uint index);   // packet[index], base is absolute word offset
 *   uint g9_texel(uint index);  // 0-based texture/upload texel word
 *
 * Uses exact Q4 signed 64-bit edge tests and restoring-division interpolation
 * with no general 64-bit divide and no scratch-spilling constant tables.
 */

uint g9_word(uint index);
uint g9_texel(uint index);

int64_t g9_edge(ivec2 a, ivec2 b, ivec2 p)
{
    return int64_t(b.x - a.x) * int64_t(p.y - a.y) -
           int64_t(b.y - a.y) * int64_t(p.x - a.x);
}

bool g9_outside(int64_t w, ivec2 a, ivec2 b)
{
    return w < int64_t(0) ||
           (w == int64_t(0) && (b.y > a.y || (b.y == a.y && b.x < a.x)));
}

/* Exact round-half-up interpolation for nonnegative weights without 64-bit div. */
uint g9_attribute(uint64_t wa, uint64_t wb, uint64_t area,
                  uint a, uint b, uint c, uint bits)
{
    uint64_t wc = area - wa - wb;
    uint64_t r = wa * uint64_t(a) + wb * uint64_t(b) + wc * uint64_t(c) + (area >> 1u);
    uint value = 0u;
    [[dont_unroll]]
    for (uint bit = bits; bit > 0u; --bit) {
        uint shift = bit - 1u;
        uint64_t weight = area << shift;
        if (r >= weight) {
            r -= weight;
            value |= 1u << shift;
        }
    }
    return value;
}

/* Exact for all 0 <= x <= 65025 (255 * 255): equals (x + 127u) / 255u. */
uint g9_div255(uint x)
{
    uint t = x + 128u;
    return (t + (t >> 8u)) >> 8u;
}

uint g9_texel_coord(uint q, uint size, bool repeat)
{
    uint fraction = repeat ? (q & 1023u) : (clamp(q, 32768u, 33791u) - 32768u);
    return (fraction * size) >> 10u;
}

uvec3 g9_footprint(uint q, uint size, bool repeat)
{
    uint pos = repeat ? (q & 1023u) : (clamp(q, 32768u, 33792u) - 32768u);
    uint s = pos * size + 512u;
    uint hi = s >> 10u;
    uint lo = (hi != 0u) ? (hi - 1u) : (repeat ? (size - 1u) : 0u);
    uint hi_tap = (hi < size) ? hi : (repeat ? 0u : (size - 1u));
    return uvec3(lo, hi_tap, s & 1023u);
}

bool g9_valid_draw_flags(uint f)
{
    return ((f & ~0xffff78ffu) == 0u) &&
           (((f & 0xb0000000u) == 0u) || ((f & 1u) != 0u)) &&
           (((f & 1u) != 0u) || ((f & 224u) == 0u)) &&
           (((f & 0x00ff7000u) == 0u) || ((f & 0x800u) != 0u)) &&
           (((f & 0x03000000u) == 0u) || ((f & 2u) != 0u)) &&
           (((f & 0x0c000000u) == 0u) || ((f & 8u) != 0u));
}

bool g9_valid_fx(uint f, uint x)
{
    return (((f & 0x80000000u) != 0u) || ((x & 0xfc000000u) == 0u)) &&
           (((x & 1023u) != 0u) == ((f & 0x20000000u) != 0u)) &&
           (((x & 0x03fffc00u) == 0u) || ((f & 0x40000000u) != 0u));
}

void g9_shade(uint base, ivec2 pixel, inout uint color, inout uint depth)
{
    if (uint(pixel.x) >= 1280u || uint(pixel.y) >= 800u || base > 0xffffffe8u) {
        return;
    }

    uint flags = g9_word(base + 9u);

    /* Rect fill (256) and rect copy (512); VGA (1024) fails closed below. */
    if (flags == 256u || flags == 512u) {
        uint rx = g9_word(base + 0u);
        uint ry = g9_word(base + 1u);
        uint rw = g9_word(base + 2u);
        uint rh = g9_word(base + 3u);
        if (rw == 0u || rh == 0u || rw > 1280u || rh > 800u ||
            rx > 1280u - rw || ry > 800u - rh) {
            return;
        }
        if (flags == 512u && (rw > 256u || rh > 256u)) {
            return;
        }
        uint sx = uint(pixel.x) - rx;
        uint sy = uint(pixel.y) - ry;
        if (sx < rw && sy < rh) {
            uint val = (flags == 256u) ? g9_word(base + 4u) : g9_texel(sy * rw + sx);
            color = val | 0xff000000u;
        }
        return;
    }

    if (!g9_valid_draw_flags(flags)) {
        return;
    }

    uint ax_u = g9_word(base + 0u);
    uint ay_u = g9_word(base + 1u);
    uint bx_u = g9_word(base + 3u);
    uint by_u = g9_word(base + 4u);
    uint cx_u = g9_word(base + 6u);
    uint cy_u = g9_word(base + 7u);
    if (((ax_u | ay_u | bx_u | by_u | cx_u | cy_u) >> 18u) != 0u) {
        return;
    }

    ivec2 p = pixel * 16 + 8;
    ivec2 a = ivec2(int(ax_u) - 131072, int(ay_u) - 131072);
    ivec2 b = ivec2(int(bx_u) - 131072, int(by_u) - 131072);
    ivec2 c = ivec2(int(cx_u) - 131072, int(cy_u) - 131072);

    int64_t area = g9_edge(a, b, c);
    if (area == int64_t(0)) {
        return;
    }
    bool flip = area < int64_t(0);
    if (flip) {
        ivec2 tmp = a;
        a = b;
        b = tmp;
        area = -area;
    }

    int64_t wa_s = g9_edge(b, c, p);
    if (g9_outside(wa_s, b, c)) {
        return;
    }
    int64_t wb_s = g9_edge(c, a, p);
    if (g9_outside(wb_s, c, a)) {
        return;
    }
    if (g9_outside(area - wa_s - wb_s, a, b)) {
        return;
    }
    if (flip) {
        int64_t tmp = wa_s;
        wa_s = wb_s;
        wb_s = tmp;
    }

    uint64_t wa = uint64_t(wa_s);
    uint64_t wb = uint64_t(wb_s);
    uint64_t uarea = uint64_t(area);

    /* Validate FX words inside coverage so they do not stay live across edges. */
    if ((flags & 0xf0000000u) != 0u) {
        if (!g9_valid_fx(flags, g9_word(base + 21u)) ||
            !g9_valid_fx(flags, g9_word(base + 22u)) ||
            !g9_valid_fx(flags, g9_word(base + 23u))) {
            return;
        }
    }

    /* 16-bit Z interpolation and depth test. */
    uint z = 0u;
    if ((flags & 6u) != 0u) {
        uint z0 = g9_word(base + 10u);
        uint z1 = g9_word(base + 13u);
        uint z2 = g9_word(base + 16u);
        if (((z0 | z1 | z2) >> 16u) != 0u) {
            return;
        }
        z = g9_attribute(wa, wb, uarea, z0, z1, z2, 16u);
        if ((flags & 2u) != 0u) {
            uint old_z = depth & 0xffffu;
            if ((z < old_z && ((flags & 0x02000000u) != 0u)) ||
                (z > old_z && ((flags & 0x01000000u) == 0u)) ||
                (z == old_z && ((flags & 16u) == 0u))) {
                return;
            }
        }
    }

    /* Texture fetch, nearest/bilinear filtering, perspective UV, and mipmaps. */
    uint tex = 0xffffffffu;
    if ((flags & 1u) != 0u) {
        uint w = g9_word(base + 19u);
        uint h = g9_word(base + 20u);
        if (w == 0u || h == 0u || w > 1024u || h > 1024u || w * h > 131072u) {
            return;
        }

        uint offset = 0u;
        uint frac = 0u;
        if ((flags & 0x80000000u) != 0u) {
            uint fx0 = g9_word(base + 21u);
            uint fx1 = g9_word(base + 22u);
            uint fx2 = g9_word(base + 23u);
            if ((fx2 >> 28u) != 0u) {
                return;
            }
            uint level = fx0 >> 26u;
            frac = (fx1 >> 26u) | ((fx2 >> 26u) << 6u);
            uint tw = w;
            uint th = h;
            uint total = 0u;
            uint levels = 0u;
            uint lw = w;
            uint lh = h;
            [[dont_unroll]]
            for (uint k = 0u; k < 12u; ++k) {
                uint sz = tw * th;
                if (sz > 131072u - total) {
                    return;
                }
                if (k == level) {
                    offset = total;
                    lw = tw;
                    lh = th;
                }
                total += sz;
                levels += 1u;
                if (tw == 1u && th == 1u) {
                    break;
                }
                tw = max(tw >> 1u, 1u);
                th = max(th >> 1u, 1u);
            }
            if (level + uint(frac != 0u) >= levels) {
                return;
            }
            w = lw;
            h = lh;
        }

        uint64_t ra = wa;
        uint64_t rb = wb;
        uint64_t sum = uarea;
        if ((flags & 0x20000000u) != 0u) {
            uint64_t wc = uarea - wa - wb;
            ra = wa * uint64_t(g9_word(base + 21u) & 1023u);
            rb = wb * uint64_t(g9_word(base + 22u) & 1023u);
            sum = ra + rb + wc * uint64_t(g9_word(base + 23u) & 1023u);
        }

        uint u0 = g9_word(base + 11u);
        uint u1 = g9_word(base + 14u);
        uint u2 = g9_word(base + 17u);
        if (u0 > 65536u || u1 > 65536u || u2 > 65536u) {
            return;
        }
        uint u = g9_attribute(ra, rb, sum, u0, u1, u2, 17u);

        uint v0 = g9_word(base + 12u);
        uint v1 = g9_word(base + 15u);
        uint v2 = g9_word(base + 18u);
        if (v0 > 65536u || v1 > 65536u || v2 > 65536u) {
            return;
        }
        uint v = g9_attribute(ra, rb, sum, v0, v1, v2, 17u);

        bool rep_u = (flags & 64u) != 0u;
        bool rep_v = (flags & 128u) != 0u;
        bool linear = (flags & 0x10000000u) != 0u;
        uint passes = (frac != 0u) ? 2u : 1u;
        [[dont_unroll]]
        for (uint pass = 0u; pass < passes; ++pass) {
            uint sampled;
            if (linear) {
                uvec3 s = g9_footprint(u, w, rep_u);
                uvec3 t = g9_footprint(v, h, rep_v);
                uint row0 = offset + t.x * w;
                uint row1 = offset + t.y * w;
                uint t00 = g9_texel(row0 + s.x);
                uint t01 = g9_texel(row0 + s.y);
                uint t10 = g9_texel(row1 + s.x);
                uint t11 = g9_texel(row1 + s.y);
                uint wx0 = 1024u - s.z;
                uint wy0 = 1024u - t.z;
                sampled = 0u;
                [[dont_unroll]]
                for (uint sh = 0u; sh < 32u; sh += 8u) {
                    uint top = ((t00 >> sh) & 255u) * wx0 + ((t01 >> sh) & 255u) * s.z;
                    uint bot = ((t10 >> sh) & 255u) * wx0 + ((t11 >> sh) & 255u) * s.z;
                    uint ch = (top * wy0 + bot * t.z + 524288u) >> 20u;
                    sampled |= ch << sh;
                }
            } else {
                sampled = g9_nearest(offset + g9_texel_coord(v, h, rep_v) * w +
                                   g9_texel_coord(u, w, rep_u));
            }
            if (pass != 0u) {
                uint blended = 0u;
                uint w0 = 256u - frac;
                [[dont_unroll]]
                for (uint sh = 0u; sh < 32u; sh += 8u) {
                    uint a0 = (tex >> sh) & 255u;
                    uint b0 = (sampled >> sh) & 255u;
                    blended |= (((a0 * w0 + b0 * frac + 128u) >> 8u) << sh);
                }
                tex = blended;
            } else {
                tex = sampled;
            }
            offset += w * h;
            w = max(w >> 1u, 1u);
            h = max(h >> 1u, 1u);
        }
    }

    /* Per-pixel fog factor. */
    uint fog = 255u;
    if ((flags & 0x40000000u) != 0u) {
        fog = g9_attribute(wa, wb, uarea,
                           (g9_word(base + 21u) >> 10u) & 255u,
                           (g9_word(base + 22u) >> 10u) & 255u,
                           (g9_word(base + 23u) >> 10u) & 255u, 8u);
    }

    /* Modulate, alpha test, fog, and blend across A, R, G, B. */
    uint out_color = 0xff000000u;
    uint alpha = 255u;
    uint prev = color;
    [[dont_unroll]]
    for (uint ch = 4u; ch > 0u; --ch) {
        uint idx = ch - 1u;
        uint shift = idx << 3u;
        uint channel = (tex >> shift) & 255u;
        if ((flags & 32u) == 0u) {
            uint val = g9_attribute(wa, wb, uarea,
                                    (g9_word(base + 2u) >> shift) & 255u,
                                    (g9_word(base + 5u) >> shift) & 255u,
                                    (g9_word(base + 8u) >> shift) & 255u, 8u);
            channel = g9_div255(channel * val);
        }
        if (idx == 3u) {
            alpha = channel;
            if ((flags & 0x800u) != 0u) {
                uint ref = (flags >> 16u) & 255u;
                uint cmp = (alpha > ref) ? 2u : uint(alpha == ref);
                if ((flags & (0x1000u << cmp)) == 0u) {
                    return;
                }
            }
        } else {
            if ((flags & 0x40000000u) != 0u) {
                uint fog_c = (g9_word(base + 21u + idx) >> 18u) & 255u;
                channel = g9_div255(channel * fog + fog_c * (255u - fog));
            }
            if ((flags & 8u) != 0u) {
                uint back = (prev >> shift) & 255u;
                uint blend = flags & 0x0c000000u;
                if (blend == 0x0c000000u) {
                    channel = g9_div255(channel * back);
                } else if (blend == 0x04000000u) {
                    channel = min(255u, channel + back);
                } else if (blend == 0x08000000u) {
                    channel = g9_div255((255u - channel) * back);
                } else {
                    channel = g9_div255(alpha * channel + (255u - alpha) * back);
                }
            }
            out_color |= channel << shift;
        }
    }

    if ((flags & 4u) != 0u) {
        depth = z;
    }
    color = out_color;
}
