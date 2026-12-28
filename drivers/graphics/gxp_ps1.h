/* Bounded, freestanding SM1 (ps_1_1 / ps_1_2 / ps_1_3) pixel shader bytecode
 * decoder shared by drivers/d3d8 and drivers/d3d9.
 *
 * Accepts only the exact shader forms supported honestly by the GlassXP fixed
 * pipeline without faking capability:
 *   - mov r0, v0              -> GXP_PS1_DIFFUSE
 *   - tex t0; mov r0, t0      -> GXP_PS1_TEXTURE
 *   - tex t0; mul r0, t0, v0  -> GXP_PS1_MODULATE
 *   - tex t0; mul r0, v0, t0  -> GXP_PS1_MODULATE
 * with optional bounded D3DSIO_COMMENT metadata blocks between instructions.
 *
 * Decodes strictly sequentially with no unbounded pre-scan and no speculative
 * reads beyond the current validated instruction's required tokens.
 */
#ifndef GLASSXP_PS1_H
#define GLASSXP_PS1_H

#include <stdint.h>

typedef enum {
    GXP_PS1_INVALID  = 0,
    GXP_PS1_DIFFUSE  = 1,
    GXP_PS1_TEXTURE  = 2,
    GXP_PS1_MODULATE = 3
} GxpPs1Mode;

#define GXP_PS1_MAX_WORDS    256u
#define GXP_PS1_MAX_COMMENTS 8u

#define GXP_PS1_VER_1_1      0xFFFF0101u
#define GXP_PS1_VER_1_2      0xFFFF0102u
#define GXP_PS1_VER_1_3      0xFFFF0103u

#define GXP_PS1_OP_MOV       0x00000001u
#define GXP_PS1_OP_MUL       0x00000005u
#define GXP_PS1_OP_TEX       0x00000042u
#define GXP_PS1_OP_COMMENT   0x0000FFFEu
#define GXP_PS1_OP_END       0x0000FFFFu

/* SM1 parameter tokens require bit 31 (0x80000000) set, bits [15:11] == 0
 * (no SM2+ extended register type bits, no relative addressing, no reserved
 * bits), and register number [10:0] == 0.
 *
 * Destination tokens require D3DSP_WRITEMASK_ALL (0x000F0000), dstmod == 0,
 * and dstshift == 0:
 *   r0 (D3DSPR_TEMP    = 0 << 28): 0x800F0000
 *   t0 (D3DSPR_TEXTURE = 3 << 28): 0xB00F0000
 *
 * Source tokens require D3DSP_NOSWIZZLE (0x00E40000) and D3DSPSM_NONE (0):
 *   v0 (D3DSPR_INPUT   = 1 << 28): 0x90E40000
 *   t0 (D3DSPR_TEXTURE = 3 << 28): 0xB0E40000
 */
#define GXP_PS1_DST_R0       0x800F0000u
#define GXP_PS1_DST_T0       0xB00F0000u
#define GXP_PS1_SRC_V0       0x90E40000u
#define GXP_PS1_SRC_T0       0xB0E40000u

static inline uint32_t gxp_ps1_read_u32(const uint8_t *bytes, unsigned idx) {
    unsigned off = idx * 4u;
    return ((uint32_t)bytes[off + 0u])
         | ((uint32_t)bytes[off + 1u] << 8)
         | ((uint32_t)bytes[off + 2u] << 16)
         | ((uint32_t)bytes[off + 3u] << 24);
}

static inline GxpPs1Mode gxp_ps1_decode(const void *code, unsigned *word_count) {
    const uint8_t *bytes;
    uint32_t ver;
    unsigned pos;
    unsigned comments;
    int has_tex;
    GxpPs1Mode mode;

    if (word_count) {
        *word_count = 0u;
    }
    if (!code) {
        return GXP_PS1_INVALID;
    }

    bytes = (const uint8_t *)code;
    ver = gxp_ps1_read_u32(bytes, 0u);
    if (ver != GXP_PS1_VER_1_1 &&
        ver != GXP_PS1_VER_1_2 &&
        ver != GXP_PS1_VER_1_3) {
        return GXP_PS1_INVALID;
    }

    pos = 1u;
    comments = 0u;
    has_tex = 0;
    mode = GXP_PS1_INVALID;

    for (;;) {
        uint32_t tok;

        if (pos >= GXP_PS1_MAX_WORDS) {
            return GXP_PS1_INVALID;
        }
        tok = gxp_ps1_read_u32(bytes, pos);

        /* Bounded D3DSIO_COMMENT: bit 31 == 0, opcode == 0xFFFE,
         * bits [30:16] == payload DWORD count. */
        if ((tok & 0x8000FFFFu) == GXP_PS1_OP_COMMENT) {
            unsigned cwords = (unsigned)((tok >> 16) & 0x7FFFu);
            unsigned min_tail = (mode == GXP_PS1_INVALID) ? 4u : 1u;
            if (comments >= GXP_PS1_MAX_COMMENTS) {
                return GXP_PS1_INVALID;
            }
            if (pos + 1u + min_tail > GXP_PS1_MAX_WORDS ||
                cwords > (GXP_PS1_MAX_WORDS - pos - 1u - min_tail)) {
                return GXP_PS1_INVALID;
            }
            pos += 1u + cwords;
            comments++;
            continue;
        }

        if (tok == GXP_PS1_OP_END) {
            if (mode == GXP_PS1_INVALID) {
                return GXP_PS1_INVALID;
            }
            if (word_count) {
                *word_count = pos + 1u;
            }
            return mode;
        }

        if (tok == GXP_PS1_OP_TEX) {
            uint32_t dst;
            /* tex t0 may appear at most once and must precede arithmetic. */
            if (has_tex || mode != GXP_PS1_INVALID) {
                return GXP_PS1_INVALID;
            }
            /* Need tex(1) + dst(1) + arith(>=3) + end(1) = 6 words from pos. */
            if (pos + 6u > GXP_PS1_MAX_WORDS) {
                return GXP_PS1_INVALID;
            }
            dst = gxp_ps1_read_u32(bytes, pos + 1u);
            if (dst != GXP_PS1_DST_T0) {
                return GXP_PS1_INVALID;
            }
            has_tex = 1;
            pos += 2u;
            continue;
        }

        if (tok == GXP_PS1_OP_MOV) {
            uint32_t dst;
            uint32_t src0;
            /* Exactly one arithmetic output instruction is permitted. */
            if (mode != GXP_PS1_INVALID) {
                return GXP_PS1_INVALID;
            }
            /* Need mov(1) + dst(1) + src0(1) + end(1) = 4 words from pos. */
            if (pos + 4u > GXP_PS1_MAX_WORDS) {
                return GXP_PS1_INVALID;
            }
            dst = gxp_ps1_read_u32(bytes, pos + 1u);
            if (dst != GXP_PS1_DST_R0) {
                return GXP_PS1_INVALID;
            }
            src0 = gxp_ps1_read_u32(bytes, pos + 2u);
            if (!has_tex) {
                if (src0 != GXP_PS1_SRC_V0) {
                    return GXP_PS1_INVALID;
                }
                mode = GXP_PS1_DIFFUSE;
            } else {
                if (src0 != GXP_PS1_SRC_T0) {
                    return GXP_PS1_INVALID;
                }
                mode = GXP_PS1_TEXTURE;
            }
            pos += 3u;
            continue;
        }

        if (tok == GXP_PS1_OP_MUL) {
            uint32_t dst;
            uint32_t src0;
            uint32_t src1;
            /* mul requires prior tex t0 and must be the sole output op. */
            if (!has_tex || mode != GXP_PS1_INVALID) {
                return GXP_PS1_INVALID;
            }
            /* Need mul(1) + dst(1) + src0(1) + src1(1) + end(1) = 5 words. */
            if (pos + 5u > GXP_PS1_MAX_WORDS) {
                return GXP_PS1_INVALID;
            }
            dst = gxp_ps1_read_u32(bytes, pos + 1u);
            if (dst != GXP_PS1_DST_R0) {
                return GXP_PS1_INVALID;
            }
            src0 = gxp_ps1_read_u32(bytes, pos + 2u);
            if (src0 != GXP_PS1_SRC_T0 && src0 != GXP_PS1_SRC_V0) {
                return GXP_PS1_INVALID;
            }
            src1 = gxp_ps1_read_u32(bytes, pos + 3u);
            if (src0 == GXP_PS1_SRC_T0) {
                if (src1 != GXP_PS1_SRC_V0) {
                    return GXP_PS1_INVALID;
                }
            } else {
                if (src1 != GXP_PS1_SRC_T0) {
                    return GXP_PS1_INVALID;
                }
            }
            mode = GXP_PS1_MODULATE;
            pos += 4u;
            continue;
        }

        return GXP_PS1_INVALID;
    }
}

#endif /* GLASSXP_PS1_H */
