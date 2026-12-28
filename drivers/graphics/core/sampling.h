/* Shared GL / D3D7 sampler. Coordinates remain normalized until the
 * rasterizer. Mixed filters use a triangle footprint, not per-pixel LOD. */
#include "protocol.h"

#include "sample_math.h"

static inline int g9_sampled_mip(const G9VertexEx *v, unsigned flags, const float *rhw,
                      unsigned w, unsigned h, int mag_linear, int min_linear,
                      const float *fog, unsigned color, unsigned level, unsigned fraction)
{
    unsigned fx[3];
    if (!g9_sample_fx(fx, &flags, v, flags, rhw, w, h, mag_linear, min_linear,
                      fog, color, level, fraction)) return 0;
    return flags & G9_EFFECTS ? g9_triangle_fx(v, flags, fx) : g9_triangle_ex(v,flags);
}

static inline int g9_sampled(const G9VertexEx *v, unsigned flags, const float *rhw,
                             unsigned w, unsigned h, int mag_linear, int min_linear,
                             const float *fog, unsigned color)
{
    return g9_sampled_mip(v,flags,rhw,w,h,mag_linear,min_linear,fog,color,0,0);
}
