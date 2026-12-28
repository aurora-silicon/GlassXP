#ifndef G9_LIGHTING_MATH_H
#define G9_LIGHTING_MATH_H

/* Pure C IEEE-754 / x87 range-reduced exp(x) -> float (no libm, no 64-bit div). */
static float g9l_expf(double x) {
    static const double INV_LN2 = 1.44269504088896340736;
    static const double LN2 = 0.69314718055994530942;
    union { float f; unsigned u; } scale;
    double r, poly;
    int k;

    if (!(x > -87.0))
        return 0.0f;
    if (x >= 88.0)
        return 1.0e30f;

    k = (x >= 0.0) ? (int)(x * INV_LN2 + 0.5) : (int)(x * INV_LN2 - 0.5);
    if (k < -126)
        return 0.0f;
    if (k > 127)
        return 1.0e30f;

    r = x - (double)k * LN2;
    poly = 1.0 + r * (1.0 + r * ((1.0 / 2.0) + r * ((1.0 / 6.0) +
           r * ((1.0 / 24.0) + r * ((1.0 / 120.0) + r * ((1.0 / 720.0) +
           r * ((1.0 / 5040.0) + r * ((1.0 / 40320.0) +
           r * (1.0 / 362880.0)))))))));

    scale.u = (unsigned)(k + 127) << 23;
    return (float)(poly * (double)scale.f);
}

/* Pure C IEEE-754 / x87 pow(base, exponent) for base >= 0, exponent >= 0.
 * Follows OpenGL 1.1 convention: 0^0 == 1. */
static float g9l_powf(float base, float exponent) {
    static const double LN2 = 0.69314718055994530942;
    union { float f; unsigned u; } cvt;
    float b;
    double m, t, t2, ln_m, ln_b;
    int exp2;

    if (exponent == 0.0f)
        return 1.0f;
    if (!(base > 0.0f))
        return 0.0f;
    if (exponent == 1.0f)
        return base;
    if (base == 1.0f)
        return 1.0f;
    if (base > 1.0e30f)
        return 1.0e30f;

    b = base;
    exp2 = 0;
    if (b < 1.1754944e-38f) {
        b *= 16777216.0f;
        exp2 -= 24;
    }

    cvt.f = b;
    exp2 += (int)((cvt.u >> 23) & 0xFFu) - 127;
    cvt.u = (cvt.u & 0x007FFFFFu) | 0x3F800000u;
    m = (double)cvt.f;

    if (m > 1.4142135623730951) {
        m *= 0.5;
        exp2 += 1;
    }

    t = (m - 1.0) / (m + 1.0);
    t2 = t * t;
    ln_m = 2.0 * t * (1.0 + t2 * ((1.0 / 3.0) + t2 * ((1.0 / 5.0) +
           t2 * ((1.0 / 7.0) + t2 * ((1.0 / 9.0) + t2 * (1.0 / 11.0))))));
    ln_b = (double)exp2 * LN2 + ln_m;
    return g9l_expf((double)exponent * ln_b);
}

#endif
