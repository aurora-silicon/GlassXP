#ifndef GLASS9X_PROTOCOL_H
#define GLASS9X_PROTOCOL_H
/* G9R1. All transfers are aligned 32-bit x86 port operations. No guest
 * pointers, DMA addresses, file names, or arbitrary shader programs. */
#define G9_BASE 0x50a0u
#define G9_DATA (G9_BASE + 4u)
#define G9_STATUS (G9_BASE + 8u)
#define G9_MAGIC 0x31523947u
#define G9_MAX_W 1280u
#define G9_MAX_H 800u
#define G9_POINT_BIAS 131072u
#define G9_OPEN 1u
#define G9_CLEAR 2u
#define G9_DRAW 3u
#define G9_READ 4u
#define G9_SHOW 5u
#define G9_CLOSE 6u
#define G9_DRAW_EX 7u
#define G9_Z_CLEAR 8u
#define G9_UPLOAD 9u
#define G9_BIND 10u
#define G9_RECT 11u
#define G9_DRAW_FX 12u
#define G9_QUERY_STREAM 13u
/* Only negotiated clients can defer submissions. READ, SHOW, CLOSE, and
 * every state change are implicit fences. DRAIN exposes glFinish. */
#define G9_ENABLE_GROUPS 14u
#define G9_DRAIN 15u
#define G9_QUERY_CHAIN 16u
#define G9_UPLOAD_CHAIN 17u
#define G9_QUERY_GEOMETRY 18u
#define G9_UPLOAD_GEOMETRY 19u
#define G9_DRAW_GEOMETRY 20u
#define G9_GEOMETRY_V1 0x31563947u
#define G9_CHAIN_V1 0x314d3947u
#define G9_GROUP_V1 0x31423947u
/* Internal queue capacity. The guest wire format and all fences stay
 * identical. Only the native game bundle has the extended command map. */
#ifdef G9_GAME_RENDER
#define G9_GROUP_LIMIT 60u
#else
#define G9_GROUP_LIMIT 16u
#endif
#define G9_COMMAND_OFFSET (G9_WORDS + G9_MAX_TEXELS)
#define G9_STREAM_V1 0x31533947u /* G9S1: restartable dword strings */
#define G9_ADAPTER (G9_BASE + 12u)
#define G9_TIMING (G9_BASE + 16u)
#define G9_T6031 0x47396031u
#define G9_COMPARATOR 0x47390001u
#define G9_LINEAR 0x10000000u
#define G9_PERSP 0x20000000u
#define G9_FOG 0x40000000u
#define G9_MIP_LINEAR 0x80000000u
#define G9_EFFECTS (G9_LINEAR | G9_PERSP | G9_FOG | G9_MIP_LINEAR)
/* FX adds three words after the 19 guest words. Each holds a 10-bit
 * relative reciprocal W, 8-bit fog factor and one B,G,R byte. */
#define G9_VALID_FX(f,x) ( (((f) & G9_MIP_LINEAR) || !((x) & ~0x03ffffffu)) && \
    (!!((x) & 1023u) == !!((f) & G9_PERSP)) && \
    (!((x) & 0x03fffc00u) || ((f) & G9_FOG)) )
#define G9_TILE 256u
/* Includes 512 x 256 console backgrounds. Rectangle transfers retain
 * the smaller per-axis tile limit. The GPU packet also holds G9_WORDS. */
#define G9_MAX_TEXELS (512u * 256u)
#define G9_FITS_IMAGE(w,h) ((w) && (h) && (w)<=1024u && (h)<=1024u && (w)*(h)<=G9_MAX_TEXELS)
#define G9_WORDS 24u
#define G9_FILL_RECT 256u
#define G9_COPY_RECT 512u
/* Triangle alpha comparison uses bits 12..14 as the less/equal/greater
 * acceptance mask. Bit 11 distinguishes NEVER from disabled. Bits 8..10
 * are reserved for fill, copy and desktop commands. Bits 16..23 are the
 * reference. Bits 24/25 accept greater and reject less respectively.
 * Bits 26..27 select source-alpha, add, inverse-source-color or multiply. */
#define G9_VALID_DRAW_FLAGS(f) ( \
    !((f) & ~0xffff78ffu) && (!((f) & (G9_LINEAR|G9_PERSP|G9_MIP_LINEAR)) || ((f)&1u)) && \
    (!((f) & 0x00ff7000u) || ((f) & 0x800u)) && \
    (!((f) & 0x03000000u) || ((f) & 2u)) && \
    (!((f) & 0x0c000000u) || ((f) & 8u)))

/* Full, tightly packed chain, ending at 1x1. The top six bits of each
 * effect word carry level, low six fraction bits and high two bits.
 * Reject noncanonical encodings and interpolation past the last level. */
#define G9_MIP_LEVEL(fx) ((fx)[0] >> 26)
#define G9_MIP_WEIGHT(fx) (((fx)[1] >> 26) | (((fx)[2] >> 26) << 6))
#define G9_VALID_MIP(fx,n) (!((fx)[2] >> 28) && \
    G9_MIP_LEVEL(fx) + (G9_MIP_WEIGHT(fx) != 0u) < (n))

static inline unsigned G9ChainWords(unsigned w, unsigned h, unsigned *levels)
{
    unsigned words = 0, n = 0;
    if (!G9_FITS_IMAGE(w,h)) return 0;
    for (;;) {
        if (w*h > G9_MAX_TEXELS - words) return 0;
        words += w*h;
        ++n;
        if (w == 1 && h == 1) break;
        if (w > 1) w >>= 1;
        if (h > 1) h >>= 1;
    }
    if (levels) *levels = n;
    return words;
}
#endif
