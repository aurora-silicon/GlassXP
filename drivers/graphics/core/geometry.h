#ifndef G9_GEOMETRY_H
#define G9_GEOMETRY_H
/* G9V1. The prefix and count active vertices are little-endian 32-bit
 * words. No pointers, guest buffer offsets, shaders or MMIO addresses. */
#include "geometry_light.h"
#define G9_MAX_VERTICES 32u
#define G9_TRIANGLES 4u
#define G9_STRIP 5u
#define G9_FAN 6u
#define G9_QUADS 7u
#define G9_QUAD_STRIP 8u
#define G9_POLYGON 9u
typedef struct {
    int x,y;
    unsigned width,height,fb_height;
    float near_z,far_z;
    unsigned cull,ccw;
} G9Viewport;
typedef struct {
    float position[4], color[4], uv[2], normal[3];
} G9Input;
typedef struct {
    unsigned version, count, mode, flags, flat, color_or;
    unsigned mag_linear, min_linear, mip, levels;
    float mvp[16];
    G9Viewport vp;
    G9NativeLight light;
    G9Input vertices[G9_MAX_VERTICES];
} G9Geometry;
/* Omit the lighting block entirely on unlit draws. */
#define G9_LIGHT_WORDS ((unsigned)(sizeof(G9NativeLight)/4u))
#define G9_PREFIX_WORDS (G9_GEOMETRY_WORDS(0) - G9_LIGHT_WORDS)
#define G9_GEOMETRY_WORDS(n) ((unsigned)((sizeof(G9Geometry) - \
    (G9_MAX_VERTICES - (n)) * sizeof(G9Input)) / 4u))
#endif
