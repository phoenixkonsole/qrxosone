/* Float functions for ggml on the 68100EC64's FPU. AROS 64's m.library is built for soft float: every
 * expf of a softmax or SiLU went through dozens of library calls. These replace the C library's for
 * the programs of this port (libqrxllama.a comes before libm), computed in double on the FPU:
 *   expf      ARM optimized-routines' method: a 32-entry table of 2^(i/32), a cubic polynomial
 *             (0.502 ULP), exactly as https://github.com/ARM-software/optimized-routines math/expf.c
 *   expm1f    a polynomial near 0, else expf - 1 in double
 *   logf      x = m * 2^e with m in [sqrt(1/2), sqrt(2)), log(m) = 2 atanh((m-1)/(m+1)) as an odd series
 *   sinf/cosf musl's float kernels (__sindf, __cosdf) after a reduction by pi/2 in double
 *   tanhf     from expm1
 * All are within 1 ULP of the correctly rounded result (tests/mathtest.c compares them with the
 * host's libm). QRXM_PREFIX renames them for that test. */
#include <stdint.h>
#include <string.h>

#ifdef QRXM_PREFIX
#define F(name) qrxm_##name
#else
#define F(name) name
#endif

static inline double asdouble(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static inline uint64_t asuint64(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static inline uint32_t asuint(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* 2^(i/32) - (i << 47), the exponent bits added back from k */
static const uint64_t exp2_32[32] = {
    0x3ff0000000000000ULL, 0x3fefd9b0d3158574ULL, 0x3fefb5586cf9890fULL, 0x3fef9301d0125b51ULL,
    0x3fef72b83c7d517bULL, 0x3fef54873168b9aaULL, 0x3fef387a6e756238ULL, 0x3fef1e9df51fdee1ULL,
    0x3fef06fe0a31b715ULL, 0x3feef1a7373aa9cbULL, 0x3feedea64c123422ULL, 0x3feece086061892dULL,
    0x3feebfdad5362a27ULL, 0x3feeb42b569d4f82ULL, 0x3feeab07dd485429ULL, 0x3feea47eb03a5585ULL,
    0x3feea09e667f3bcdULL, 0x3fee9f75e8ec5f74ULL, 0x3feea11473eb0187ULL, 0x3feea589994cce13ULL,
    0x3feeace5422aa0dbULL, 0x3feeb737b0cdc5e5ULL, 0x3feec49182a3f090ULL, 0x3feed503b23e255dULL,
    0x3feee89f995ad3adULL, 0x3feeff76f2fb5e47ULL, 0x3fef199bdd85529cULL, 0x3fef3720dcef9069ULL,
    0x3fef5818dcfba487ULL, 0x3fef7c97337b9b5fULL, 0x3fefa4afa2a490daULL, 0x3fefd0765b6e4540ULL,
};
#define EXP_N 32
#define INV_LN2_N (0x1.71547652b82fep0 * EXP_N)

/* e^x in double for |x| below 104 (the core of expf) */
static inline double exp_core(double xd)
{
    static const double C0 = 0x1.c6af84b912394p-5 / EXP_N / EXP_N / EXP_N;
    static const double C1 = 0x1.ebfce50fac4f3p-3 / EXP_N / EXP_N;
    static const double C2 = 0x1.62e42ff0c52d6p-1 / EXP_N;
    double z = INV_LN2_N * xd;
    double kd = __builtin_rint(z);
    int64_t ki = (int64_t)kd;
    double r = z - kd;
    uint64_t t = exp2_32[ki & (EXP_N - 1)];
    t += (uint64_t)ki << (52 - 5);
    double s = asdouble(t);
    double p = C0 * r + C1, r2 = r * r, y = C2 * r + 1.0;
    y = p * r2 + y;
    return y * s;
}

float F(expf)(float x)
{
    if (x != x) return x + x;                              /* NaN */
    if (x > 0x1.62e42ep6f) return __builtin_inff();       /* above 88.72: overflow */
    if (x < -0x1.9fe368p6f) return 0.0f;                  /* below -103.97: underflow */
    return (float)exp_core((double)x);
}

float F(expm1f)(float x)
{
    if (x != x) return x + x;
    if (x > 0x1.62e42ep6f) return __builtin_inff();
    if (x < -17.4f) return -1.0f;
    double xd = x;
    if (xd > -0.3 && xd < 0.3) {                           /* Taylor to x^9: relative error below 2^-30 */
        double x2 = xd * xd;
        double p = 1.0 / 362880;
        p = p * xd + 1.0 / 40320;
        p = p * xd + 1.0 / 5040;
        p = p * xd + 1.0 / 720;
        p = p * xd + 1.0 / 120;
        p = p * xd + 1.0 / 24;
        p = p * xd + 1.0 / 6;
        p = p * xd + 0.5;
        return (float)(xd + x2 * p);
    }
    return (float)(exp_core(xd) - 1.0);
}

float F(logf)(float x)
{
    uint32_t ix = asuint(x);
    if (ix == 0 || ix == 0x80000000u) return -__builtin_inff();
    if (ix >> 31) return __builtin_nanf("");               /* negative */
    if (ix >= 0x7f800000u) return x + x;                   /* inf, NaN */
    double xd = x;
    int e;
    uint64_t u = asuint64(xd);                             /* float subnormals are normal doubles */
    e = (int)((u >> 52) & 0x7ff) - 1023;
    double m = asdouble((u & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL);   /* [1, 2) */
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    double s = (m - 1.0) / (m + 1.0), s2 = s * s;          /* |s| <= 0.1716 */
    double p = 2.0 / 13;
    p = p * s2 + 2.0 / 11;
    p = p * s2 + 2.0 / 9;
    p = p * s2 + 2.0 / 7;
    p = p * s2 + 2.0 / 5;
    p = p * s2 + 2.0 / 3;
    p = p * s2 + 2.0;
    return (float)(e * 0.6931471805599453 + s * p);
}

/* musl's kernels: |x| <= pi/4 in double */
static inline double sindf(double x)
{
    static const double S1 = -0x15555554cbac77.0p-55, S2 = 0x111110896efbb2.0p-59,
                        S3 = -0x1a00f9e2cae774.0p-65, S4 = 0x16cd878c3b46a7.0p-71;
    double z = x * x, w = z * z, r = S3 + z * S4, s = z * x;
    return (x + s * (S1 + z * S2)) + s * w * r;
}
static inline double cosdf(double x)
{
    static const double C0 = -0x1ffffffd0c5e81.0p-54, C1 = 0x155553e1053a42.0p-57,
                        C2 = -0x16c087e80f1e27.0p-62, C3 = 0x199342e0ee5069.0p-68;
    double z = x * x, w = z * z, r = C2 + z * C3;
    return ((1.0 + z * C0) + w * C1) + (w * z) * r;
}
/* x = n * pi/2 + y: musl's __rem_pio2f for |x| < 2^28 pi/2 (rope's angles are far below) */
static inline int rem_pio2(float x, double *y)
{
    static const double invpio2 = 6.36619772367581382433e-01, pio2_1 = 1.57079631090164184570e+00,
                        pio2_1t = 1.58932547735281966916e-08;
    double fn = __builtin_rint((double)x * invpio2);
    *y = (double)x - fn * pio2_1 - fn * pio2_1t;
    return (int)(int64_t)fn;
}
float F(sinf)(float x)
{
    if (x != x || x == __builtin_inff() || x == -__builtin_inff()) return x - x;
    double y;
    int n = rem_pio2(x, &y);
    switch (n & 3) {
    case 0: return (float)sindf(y);
    case 1: return (float)cosdf(y);
    case 2: return (float)-sindf(y);
    default: return (float)-cosdf(y);
    }
}
float F(cosf)(float x)
{
    if (x != x || x == __builtin_inff() || x == -__builtin_inff()) return x - x;
    double y;
    int n = rem_pio2(x, &y);
    switch (n & 3) {
    case 0: return (float)cosdf(y);
    case 1: return (float)-sindf(y);
    case 2: return (float)-cosdf(y);
    default: return (float)sindf(y);
    }
}

float F(tanhf)(float x)
{
    if (x != x) return x + x;
    double xd = x, a = xd < 0 ? -xd : xd;
    if (a > 9.1) return x < 0 ? -1.0f : 1.0f;
    double em1;
    if (a < 0.15) {                                        /* expm1(2a) by its series, no cancellation */
        double t = 2 * a, p = 1.0 / 40320;
        p = p * t + 1.0 / 5040; p = p * t + 1.0 / 720; p = p * t + 1.0 / 120;
        p = p * t + 1.0 / 24; p = p * t + 1.0 / 6; p = p * t + 0.5;
        em1 = t + t * t * p;
    } else em1 = exp_core(2 * a) - 1.0;
    double r = em1 / (em1 + 2.0);
    return (float)(x < 0 ? -r : r);
}

/* rounding and the small ones the compiler leaves to the library (tools/armithlon/ec64-llvm/README.md:
 * round, fmin/fmax are calls): ggml's quantize_row_q8_0 rounds every activation with roundf */
float F(roundf)(float x)
{
    float t = __builtin_truncf(x);                         /* fintrz */
    float d = x - t;                                       /* exact */
    if (d >= 0.5f) t += 1.0f;
    else if (d <= -0.5f) t -= 1.0f;
    return t;
}
long F(lroundf)(float x) { return (long)F(roundf)(x); }
float F(fmaxf)(float x, float y)
{
    if (x != x) return y;
    if (y != y) return x;
    return x > y ? x : y;
}
float F(fminf)(float x, float y)
{
    if (x != x) return y;
    if (y != y) return x;
    return x < y ? x : y;
}
float F(exp2f)(float x)
{
    if (x != x) return x + x;
    if (x >= 128.0f) return __builtin_inff();
    if (x < -150.0f) return 0.0f;
    return (float)exp_core((double)x * 0.6931471805599453);
}
float F(log2f)(float x)
{
    uint32_t ix = asuint(x);
    if (ix == 0 || ix == 0x80000000u) return -__builtin_inff();
    if (ix >> 31) return __builtin_nanf("");
    if (ix >= 0x7f800000u) return x + x;
    uint64_t u = asuint64((double)x);
    int e = (int)((u >> 52) & 0x7ff) - 1023;
    double m = asdouble((u & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL);
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    double s = (m - 1.0) / (m + 1.0), s2 = s * s;
    double p = 2.0 / 13;
    p = p * s2 + 2.0 / 11; p = p * s2 + 2.0 / 9; p = p * s2 + 2.0 / 7; p = p * s2 + 2.0 / 5; p = p * s2 + 2.0 / 3; p = p * s2 + 2.0;
    return (float)(e + s * p * 1.4426950408889634);
}
