/* One lane per pixel, clockwise winding after normalization. The host has
 * checked each Q4 coordinate before dispatch. All products fit signed 64 bits.
 * Fixed point, bounded texture taps and one independent depth word per lane. */
static inline long edge(int2 a, int2 b, int2 p)
{
    return (long)(b.x-a.x)*(p.y-a.y) - (long)(b.y-a.y)*(p.x-a.x);
}

static inline int outside(long w, int2 a, int2 b)
{
    return w < 0 || (w == 0 && (b.y > a.y || (b.y == a.y && b.x < a.x)));
}

/* Interpolate bounded nonnegative attributes without a general 64-bit
 * divide (Mesa lowers that to a scratch-using helper on G15C). */
static inline uint attribute(long wa, long wb, long wc, long area,
                             uint a, uint b, uint c, uint bits)
{
    long r = wa*a + wb*b + wc*c + (area >> 1);
    uint value = 0;
    #pragma clang loop unroll(disable)
    for (uint bit = bits; bit > 0; --bit) {
        long weight = area << (bit-1);
        if (r >= weight) {
            r -= weight;
            value |= 1u << (bit-1);
        }
    }
    return value;
}

static inline uint texel(uint q, uint size, uint repeat)
{
    uint fraction = repeat ? q & 1023u : clamp(q,32768u,33791u)-32768u;
    return (fraction*size) >> 10;
}

/* Reduce to one period before taking neighbors at the half-texel offset. */
static inline uint3 footprint(uint q, uint size, uint repeat)
{
    uint pos = repeat ? q & 1023u : clamp(q,32768u,33792u)-32768u;
    uint s = pos*size + 512u;
    uint hi = s >> 10;
    uint lo = hi ? hi-1u : (repeat ? size-1u : 0u);
    return (uint3)(lo, hi<size ? hi : (repeat ? 0u : size-1u), s&1023u);
}

static inline void draw_pixel(__global const uint *packet, __global const uint *texels,
                              __global uint *dst, uint width, uint height, uint x, uint y)
{
    uint i = y*width+x, flags = packet[9];
    /* Mode 12 desktop. Each plane is 64 KiB, with 80 bytes per row.
     * The first sixteen words after the header hold the active palette. */
    if (flags == 1024u) {
        uint offset = y*80u + (x >> 3);
        __global const uchar *vram = (__global const uchar *)(texels+16);
        uint shift = 7u-(x & 7u);
        uint index = ((vram[offset] >> shift)&1u) |
                    (((vram[65536u+offset] >> shift)&1u)<<1) |
                    (((vram[131072u+offset] >> shift)&1u)<<2) |
                    (((vram[196608u+offset] >> shift)&1u)<<3);
        dst[i] = texels[index];
        return;
    }
    if (flags == 256u || flags == 512u) {
        uint sx = x-packet[0], sy = y-packet[1];
        if (sx < packet[2] && sy < packet[3]) {
            uint pixel = flags == 256u ? packet[4] : texels[sy*packet[2]+sx];
            dst[i] = pixel | 0xff000000u;
        }
        return;
    }
    int2 p = (int2)(x*16u + 8u, y*16u + 8u);
    int2 a = convert_int2(vload2(0, packet)) - 131072;
    int2 b = convert_int2(vload2(0, packet+3)) - 131072;
    int2 c = convert_int2(vload2(0, packet+6)) - 131072;
    long area = edge(a,b,c);
    if (area == 0) return;
    int flip = area < 0;
    if (flip) {
        int2 t = a; a = b; b = t;
        area = -area;
    }
    long wa = edge(b,c,p), wb = edge(c,a,p), wc = edge(a,b,p);
    if (outside(wa,b,c) || outside(wb,c,a) || outside(wc,a,b)) return;
    if (flip) { long t = wa; wa = wb; wb = t; }
    /* Keep attributes inside the coverage test. Hoisting them above the
     * loop spills registers to scratch, which this BSP does not map. */
    __global volatile const uint *attrs = packet;
    uint z = 0;
    if (flags & 6u) {
        z = attribute(wa,wb,wc,area,attrs[10],attrs[13],attrs[16],16);
        uint zi = width*height+i;
        if (flags & 2u) {
            uint old = dst[zi];
            if ((z < old && (flags & 0x02000000u)) ||
                (z > old && !(flags & 0x01000000u)) ||
                (z == old && !(flags & 16u))) return;
        }
    }
    uint tex = 0xffffffffu;
    if (flags & 1u) {
        long ra=wa, rb=wb, rc=wc;
        if (flags & 0x20000000u) {
            ra *= attrs[21]&1023u;
            rb *= attrs[22]&1023u;
            rc *= attrs[23]&1023u;
        }
        long sum=ra+rb+rc;
        uint u = attribute(ra,rb,rc,sum,attrs[11],attrs[14],attrs[17],17);
        uint v = attribute(ra,rb,rc,sum,attrs[12],attrs[15],attrs[18],17);
        uint w = attrs[19], h = attrs[20];
        /* The host validated the entire chain and both levels. This loop
         * keeps one sampler live, independent of filter and LOD. */
        uint offset = 0, frac = 0;
        if (flags & 0x80000000u) {
            uint level = attrs[21] >> 26;
            frac = (attrs[22] >> 26) | ((attrs[23] >> 26) << 6);
            #pragma clang loop unroll(disable)
            for (uint k=0; k<level; ++k) {
                offset += w*h;
                w=max(w>>1,1u); h=max(h>>1,1u);
            }
        }
        #pragma clang loop unroll(disable)
        for (uint pass=0; pass<= (frac != 0u); ++pass) {
            uint sampled;
            if (flags & 0x10000000u) {
                uint3 s = footprint(u,w,flags&64u), t = footprint(v,h,flags&128u);
                uint4 tl = convert_uint4(as_uchar4(texels[offset+t.x*w+s.x]));
                uint4 tr = convert_uint4(as_uchar4(texels[offset+t.x*w+s.y]));
                uint4 bl = convert_uint4(as_uchar4(texels[offset+t.y*w+s.x]));
                uint4 br = convert_uint4(as_uchar4(texels[offset+t.y*w+s.y]));
                uint4 top = tl*(1024u-s.z)+tr*s.z, bottom = bl*(1024u-s.z)+br*s.z;
                sampled = as_uint(convert_uchar4((top*(1024u-t.z)+bottom*t.z+524288u)>>20));
            } else sampled = texels[offset+texel(v,h,flags&128u)*w + texel(u,w,flags&64u)];
            if (pass) {
                uint4 a = convert_uint4(as_uchar4(tex));
                uint4 b = convert_uint4(as_uchar4(sampled));
                tex = as_uint(convert_uchar4((a*(256u-frac)+b*frac+128u)>>8));
            } else tex = sampled;
            offset += w*h;
            w=max(w>>1,1u); h=max(h>>1,1u);
        }
    }
    uint fog = 255u;
    if (flags & 0x40000000u)
        fog = attribute(wa,wb,wc,area,(attrs[21]>>10)&255u,(attrs[22]>>10)&255u,
                        (attrs[23]>>10)&255u,8);
    uint color = 0xff000000u, alpha = 255u, prev = dst[i];
    #pragma clang loop unroll(disable)
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint channel = (tex >> shift) & 255u;
        if (!(flags & 32u)) {
            uint val = attribute(wa,wb,wc,area,(attrs[2] >> shift)&255u,
                                 (attrs[5] >> shift)&255u,(attrs[8] >> shift)&255u,8);
            channel = (channel*val + 127u)/255u;
        }
        if (shift == 24) alpha = channel;
        else {
            if (flags & 0x40000000u)
                channel = (channel*fog+((attrs[21+shift/8]>>18)&255u)*(255u-fog)+127u)/255u;
            if (flags & 8u) {
                uint back = (prev >> shift) & 255u;
                if ((flags & 0x0c000000u) == 0x0c000000u)
                    channel = (channel*back + 127u)/255u;
                else if (flags & 0x04000000u)
                    channel = min(255u, channel + back);
                else if (flags & 0x08000000u)
                    channel = ((255u-channel)*back + 127u)/255u;
                else
                    channel = (alpha*channel + (255u-alpha)*back + 127u)/255u;
            }
            color |= channel << shift;
        }
    }
    if (flags & 0x800u) {
        uint ref = (flags >> 16) & 255u;
        uint cmp = (alpha > ref) ? 2u : (uint)(alpha == ref);
        if (!(flags & (0x1000u << cmp))) return;
    }
    if (flags & 4u) dst[width*height+i] = z;
    dst[i] = color;
}

__attribute__((reqd_work_group_size(8, 8, 1)))
__kernel void g9_triangle(__global const uint *packet, __global uint *dst,
                          uint width, uint height)
{
    /* The BSP supplies a bounded count and dispatch origin. Even with a
     * full 512 x 256 image the draw records follow the fixed texel slot.
     * Each lane owns its color and depth words for the entire ordered run. */
    uint x = (uint)get_global_id(0), y = (uint)get_global_id(1);
    uint count = min(packet[0], 16u);
    x += packet[1]; y += packet[2];
    if (x >= width || y >= height) return;
    #pragma clang loop unroll(disable)
    for (uint k = 0; k < count; ++k)
        draw_pixel(packet + 24u + 131072u + k * 24u, packet + 24u, dst, width, height, x, y);
}
