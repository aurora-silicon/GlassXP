static double g9_footprint2(const G9VertexEx *v, unsigned w, unsigned h)
{
    double x1=v[1].x-v[0].x, x2=v[2].x-v[0].x;
    double y1=v[1].y-v[0].y, y2=v[2].y-v[0].y;
    double u1=(v[1].u-v[0].u)*(double)w, u2=(v[2].u-v[0].u)*(double)w;
    double t1=(v[1].v-v[0].v)*(double)h, t2=(v[2].v-v[0].v)*(double)h;
    double det=x1*y2-x2*y1;
    double ux=u1*y2-u2*y1, tx=t1*y2-t2*y1;
    double uy=u2*x1-u1*x2, ty=t2*x1-t1*x2;
    double dx=ux*ux+tx*tx, dy=uy*uy+ty*ty;
    return det ? (dx>dy ? dx : dy)/(det*det) : 0;
}

static inline int g9_sample_fx(unsigned fx[3], unsigned *out, const G9VertexEx *v, unsigned flags, const float *rhw,
                      unsigned w, unsigned h, int mag_linear, int min_linear,
                      const float *fog, unsigned color, unsigned level, unsigned fraction)
{
    fx[0] = fx[1] = fx[2] = 0;
    if (flags & G9_TEX) {
        if (mag_linear == min_linear ? mag_linear :
            (g9_footprint2(v,w,h)>1.0 ? min_linear : mag_linear)) flags |= G9_LINEAR;
        if (rhw && (rhw[0]!=rhw[1] || rhw[0]!=rhw[2])) {
            float max_w = rhw[0] > rhw[1] ? rhw[0] : rhw[1];
            if (rhw[2] > max_w) max_w = rhw[2];
            flags |= G9_PERSP;
            for (unsigned i=0; i<3; ++i) {
                if (!(rhw[i]>0 && rhw[i]<=3.402823466e38f)) return 0;
                unsigned q=(unsigned)((rhw[i]/max_w)*1023.0f+0.5f);
                fx[i]=q ? q : 1u;
            }
        }
    }
    if (fog) {
        flags |= G9_FOG;
        for (unsigned i=0; i<3; ++i) {
            if (!(fog[i]>=0 && fog[i]<=1)) return 0;
            fx[i] |= ((unsigned)(fog[i]*255.0f+0.5f)<<10) |
                     (((color>>(i*8))&255u)<<18);
        }
    }
    if (level || fraction) {
        if (!(flags & G9_TEX) || level > 10u || fraction > 255u) return 0;
        flags |= G9_MIP_LINEAR;
        fx[0] |= level << 26;
        fx[1] |= (fraction & 63u) << 26;
        fx[2] |= (fraction >> 6) << 26;
    }
    *out = flags;
    return 1;
}

/* Pure freestanding 0.5 * log2(r) for r in [1.0, 4.0) (max error < 1e-6). */
static double half_log2_1_to_4(double r) {
    double base = 0.0;
    double t, t2, sum;
    if (r >= 2.0) {
        r *= 0.5;
        base = 0.5;
    }
    t = (r - 1.0) / (r + 1.0);
    t2 = t * t;
    sum = t * (1.0 + t2 * ((1.0 / 3.0) + t2 * ((1.0 / 5.0) +
          t2 * ((1.0 / 7.0) + t2 * (1.0 / 9.0)))));
    return base + sum * 1.44269504088896340736;
}

static inline void g9_select_filter(const G9VertexEx *tri, unsigned w, unsigned h,
                                    int mag_lin, int min_lin, int mips, int mip_lin,
                                    unsigned max_lvl, unsigned *out_level, unsigned *out_frac,
                                    int *out_linear, int *out_use_chain) {
    *out_level = 0u;
    *out_frac = 0u;
    *out_use_chain = 0;

    if (!mips) {
        if (mag_lin == min_lin)
            *out_linear = mag_lin;
        else
            *out_linear = (g9_footprint2(tri, w,
                                         h) > 1.0)
                              ? min_lin : mag_lin;
        return;
    }

    {
        /* OpenGL 1.1 Section 3.8.6: c = 0.5 (rho^2 = 2.0) iff mag == GL_LINEAR
         * and min is GL_NEAREST_MIPMAP_NEAREST or GL_NEAREST_MIPMAP_LINEAR;
         * otherwise c = 0.0 (rho^2 = 1.0). */
        double rho2 = g9_footprint2(tri, w,
                                    h);
        double thresh = (mag_lin && !min_lin) ? 2.0 : 1.0;
        int is_min = (rho2 > thresh);
        *out_linear = is_min ? min_lin : mag_lin;

        if (!is_min || max_lvl == 0u) {
            if (mip_lin && max_lvl > 0u)
                *out_use_chain = 1;
            return;
        }

        if (!mip_lin) {
            unsigned n = 0u;
            double r = rho2;
            while (r > 2.0 && n < max_lvl) {
                ++n;
                r *= 0.25;
            }
            *out_level = n;
            return;
        }

        *out_use_chain = 1;
        {
            unsigned n = 0u;
            double r = rho2;
            while (r >= 4.0 && n < max_lvl) {
                ++n;
                r *= 0.25;
            }
            if (n >= max_lvl) {
                *out_level = max_lvl;
                *out_frac = 0u;
            } else {
                double f = (r > 1.0) ? half_log2_1_to_4(r) : 0.0;
                unsigned q = (unsigned)(int)(f * 256.0 + 0.5);
                if (q >= 256u) {
                    q = 0u;
                    ++n;
                    if (n > max_lvl) n = max_lvl;
                }
                *out_level = n;
                *out_frac = (n >= max_lvl) ? 0u : q;
            }
        }
    }
}
