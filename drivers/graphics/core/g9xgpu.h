#ifndef GLASS9X_GPU_H
#define GLASS9X_GPU_H
#ifdef __cplusplus
extern "C" {
#endif

/* One context per client process. Coordinates refer to pixel boundaries in
 * top-left origin, non-premultiplied opaque ARGB. Functions return 1 on
 * success, 0 on failure. The caller owns the HDC and the vertex array. */
typedef struct { float x, y, z; unsigned argb; } G9Vertex;
#include "draw_types.h"
#include "geometry.h"
int g9_geometry_supported(void);
int g9_geometry(const G9Geometry *draw);
const char *g9_renderer(void);
unsigned g9_timing(void);
int g9_triangle_fx(const G9VertexEx *v, unsigned flags, const unsigned *fx);
int g9_triangle_ex(const G9VertexEx *v, unsigned flags);
int g9_texture(unsigned w, unsigned h, const unsigned *argb);
int g9_depth_clear(float z);
/* Pitch is in pixels. NULL source selects a solid color. */
int g9_blit(unsigned x, unsigned y, unsigned w, unsigned h, unsigned argb,
            const unsigned *src, unsigned pitch);
int g9_begin(unsigned width, unsigned height);
int g9_clear(unsigned argb);
int g9_triangle(const G9Vertex *v);
int g9_read(unsigned x, unsigned y, unsigned *argb);
int g9_present(void *hdc, int x, int y);
int g9_flush(void);
int g9_chain_supported(void);
int g9_texture_chain(unsigned w, unsigned h, const unsigned *const *levels, unsigned count);
void g9_end(void);
#ifdef __cplusplus
}
#endif
#endif
