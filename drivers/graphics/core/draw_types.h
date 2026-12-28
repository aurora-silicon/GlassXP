#ifndef G9_DRAW_TYPES_H
#define G9_DRAW_TYPES_H
/* Additional fixed function states, implemented on the same surface. */
typedef struct { float x,y,z; unsigned argb; float u,v; } G9VertexEx;
#define G9_TEX 1u
#define G9_ZTEST 2u
#define G9_ZWRITE 4u
#define G9_BLEND 8u
#define G9_LEQUAL 16u
#define G9_REPLACE 32u
#define G9_REPEAT_U 64u
#define G9_REPEAT_V 128u
/* mask = (GL comparison - GL_NEVER) or (D3D comparison - D3DCMP_NEVER). */
#define G9_ALPHA(mask,ref) (0x800u | ((unsigned)(mask) << 12) | ((unsigned)(ref) << 16))
/* Comparison bits are shared by GL and D3D7. A legacy Z test already
 * accepts LESS, so encode that bit inverted and preserve the equality bit. */
#define G9_ZCOMPARE(mask) (G9_ZTEST | (((mask) & 2u) ? G9_LEQUAL : 0u) | \
    (((mask) & 4u) ? 0x01000000u : 0u) | (((mask) & 1u) ? 0u : 0x02000000u))
#define G9_ADD (G9_BLEND | 0x04000000u)
#define G9_MULTIPLY (G9_BLEND | 0x0c000000u)
#define G9_INV_SRC_COLOR (G9_BLEND | 0x08000000u)
#endif
