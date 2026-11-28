/* The 68100EC64 FPU (clang -mhard-float) against soft float (compiler-rt), bit for bit.
 * One source, built three times (run-fpu-tests.sh):
 *   -DFPU_OPS -DSFX=hw -mhard-float   the operations on the FPU
 *   -DFPU_OPS -DSFX=sw                the same operations in soft float
 *   (neither)                         the driver: calls both and compares the bits; it does no
 *                                     floating point itself
 * The driver runs in the reference core (runc, test_ functions; HOST_TEST gives the counts) or
 * as an AROS program in the guest (FPU_MAIN, prints the counts and the first differences).
 * sqrt, trunc, floor, ceil and rint have integer reference versions in the soft float build, so
 * no C library is needed. The two builds call each other's functions too (float and double
 * arguments in stack slots, results in D0, varargs). */
typedef unsigned long long u64;
typedef long long i64;
typedef unsigned u32;

#define CAT2(a, b) a##_##b
#define CAT(a, b) CAT2(a, b)

/* the result of an operation that is not defined for these inputs (an int cast out of range) */
#define SKIP 0x5c1b5c1b5c1b5c1bull

enum { D_ADD, D_SUB, D_MUL, D_DIV, D_SQRT, D_ABS, D_NEG, D_COPYSIGN, D_CMP, D_BRANCH, D_SELECT,
       D_ISEL, D_TOF, D_TRUNC, D_FLOOR, D_CEIL, D_RINT, D_TOI32, D_TOU32, D_TOI64, D_TOU64, D_MADD,
       D_ABI, D_NOPS };
enum { I_I32_F, I_I32_D, I_U32_F, I_U32_D, I_I64_F, I_I64_D, I_U64_F, I_U64_D, I_I16_F, I_U8_D,
       I_U16_F, I_NOPS };

#ifdef FPU_OPS
#define F(n) CAT(n, SFX)
#ifdef FPU_HW
#define O(n) CAT(n, sw)
#else
#define O(n) CAT(n, hw)
#endif

static double d_(u64 u) { union { u64 u; double d; } x = { u }; return x.d; }
static u64 db(double d) { union { double d; u64 u; } x = { d }; return x.u; }
static float f_(u64 u) { union { u32 u; float f; } x = { (u32)u }; return x.f; }
static u64 fb(float f) { union { float f; u32 u; } x = { f }; return x.u; }
/* the bits with every NaN as one pattern, for results hashed together: the bits of NaNs may
 * differ (they are counted apart for the single results) */
static u64 cdb(double d)
{
    u64 u = db(d);
    return (u & 0x7fffffffffffffffull) > 0x7ff0000000000000ull ? 0x7ff8000000000000ull : u;
}
static u64 cfb(float f)
{
    u64 u = fb(f);
    return (u & 0x7fffffffu) > 0x7f800000u ? 0x7fc00000u : u;
}

#ifdef FPU_HW
#define SQRT(x) __builtin_sqrt(x)
#define SQRTF(x) __builtin_sqrtf(x)
#define TRUNC(x) __builtin_trunc(x)
#define TRUNCF(x) __builtin_truncf(x)
#define FLOOR(x) __builtin_floor(x)
#define FLOORF(x) __builtin_floorf(x)
#define CEIL(x) __builtin_ceil(x)
#define CEILF(x) __builtin_ceilf(x)
#define RINT(x) __builtin_rint(x)
#define RINTF(x) __builtin_rintf(x)
#else
/* Integer reference versions (round to nearest even for sqrt and rint). */
static u64 isqrt128(unsigned __int128 m, unsigned __int128 *rem)
{
    unsigned __int128 r = 0, bit = (unsigned __int128)1 << 126;
    while (bit > m) bit >>= 2;
    while (bit) {
        if (m >= r + bit) { m -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    *rem = m;
    return (u64)r;
}
/* bits of sqrt for a format with mant bits of fraction and exponent bias */
static u64 ref_sqrt_bits(u64 x, int mant, int ebits)
{
    u64 sign = x >> (mant + ebits), emax = (1ull << ebits) - 1, bias = emax >> 1;
    u64 e = (x >> mant) & emax, m = x & ((1ull << mant) - 1);
    u64 qnan = emax << mant | 1ull << (mant - 1);
    if (e == emax) return m ? x | 1ull << (mant - 1) : (sign ? qnan : x);
    if (!e && !m) return x;
    if (sign) return qnan;
    int ex;
    if (!e) {   /* denormal: normalize */
        ex = 1 - (int)bias;
        while (!(m >> mant)) { m <<= 1; ex--; }
    } else {
        m |= 1ull << mant;
        ex = (int)e - (int)bias;
    }
    /* value = m * 2^(ex - mant), m in [2^mant, 2^(mant+1)) */
    if (ex & 1) { m <<= 1; ex--; }
    unsigned __int128 rem, M = (unsigned __int128)m << mant;
    u64 r = isqrt128(M, &rem);   /* in [2^mant, 2^(mant+1)) */
    if (rem > r) r++;            /* no ties: (r + 1/2)^2 is never an integer */
    int re = ex / 2 + (int)bias;
    if (r >> (mant + 1)) { r >>= 1; re++; }
    return (u64)re << mant | (r & ((1ull << mant) - 1));
}
/* kind: 0 trunc, 1 floor, 2 ceil, 3 rint */
static u64 ref_round_bits(u64 x, int mant, int ebits, int kind)
{
    u64 emax = (1ull << ebits) - 1, bias = emax >> 1, signbit = 1ull << (mant + ebits);
    u64 e = (x >> mant) & emax, sign = x & signbit, mag = x & (signbit - 1);
    u64 one = bias << mant;
    if (e == emax) return mag > (emax << mant) ? x | 1ull << (mant - 1) : x;
    int ue = (int)e - (int)bias;
    if (ue >= mant) return x;
    if (mag == 0) return x;
    if (ue < 0) {
        switch (kind) {
        case 0: return sign;
        case 1: return sign ? sign | one : 0;
        case 2: return sign ? sign : one;
        default: return (ue == -1 && mag != (u64)(bias - 1) << mant) ? sign | one : sign;
        }
    }
    u64 unit = 1ull << (mant - ue), mask = unit - 1, frac = mag & mask, t = mag & ~mask;
    int up;
    switch (kind) {
    case 0: up = 0; break;
    case 1: up = sign && frac; break;
    case 2: up = !sign && frac; break;
    default: up = frac > unit / 2 || (frac == unit / 2 && (t & unit)); break;
    }
    if (up) t += unit;   /* an integer: a carry into the exponent is right */
    return sign | t;
}
#define SQRT(x) d_(ref_sqrt_bits(db(x), 52, 11))
#define SQRTF(x) f_(ref_sqrt_bits(fb(x), 23, 8))
#define TRUNC(x) d_(ref_round_bits(db(x), 52, 11, 0))
#define TRUNCF(x) f_(ref_round_bits(fb(x), 23, 8, 0))
#define FLOOR(x) d_(ref_round_bits(db(x), 52, 11, 1))
#define FLOORF(x) f_(ref_round_bits(fb(x), 23, 8, 1))
#define CEIL(x) d_(ref_round_bits(db(x), 52, 11, 2))
#define CEILF(x) f_(ref_round_bits(fb(x), 23, 8, 2))
#define RINT(x) d_(ref_round_bits(db(x), 52, 11, 3))
#define RINTF(x) f_(ref_round_bits(fb(x), 23, 8, 3))
#endif

static u64 rotl(u64 v, int n) { return v << n | v >> (64 - n); }
__attribute__((noinline)) static u64 tick(u64 h, int k) { return rotl(h, 5) ^ (u64)k; }

/* called from the other build: arguments of every kind in the stack slots */
__attribute__((noinline)) double F(abi_d)(float a, double b, int c, float d, double e, long f)
{
    return (a * b + c) / d - e + (double)f;
}
__attribute__((noinline)) float F(abi_f)(float a, float b, short c) { return a * b - c; }
__attribute__((noinline)) double F(vsum)(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    double s = 0;
    for (int i = 0; i < n; i++) s = s * 3 + __builtin_va_arg(ap, double);
    __builtin_va_end(ap);
    return s;
}
double O(abi_d)(float, double, int, float, double, long);
float O(abi_f)(float, float, short);
double O(vsum)(int, ...);

#define CMPBITS(a, b)                                                                           \
    ((u64)(a < b) | (u64)(a <= b) << 1 | (u64)(a > b) << 2 | (u64)(a >= b) << 3 |             \
     (u64)(a == b) << 4 | (u64)(a != b) << 5 | (u64)__builtin_isunordered(a, b) << 6 |         \
     (u64)__builtin_islessgreater(a, b) << 7 | (u64)!(a < b) << 8 | (u64)!(a >= b) << 9 |     \
     (u64)(a != a) << 10 | (u64)!(a > b) << 11 | (u64)!(a <= b) << 12 | (u64)!(a == b) << 13)
#define BRANCHES(a, b, h)                                                                       \
    do {                                                                                        \
        if (a < b) h = tick(h, 1);                                                              \
        if (a <= b) h = tick(h, 2);                                                             \
        if (a > b) h = tick(h, 3);                                                              \
        if (a >= b) h = tick(h, 4);                                                             \
        if (a == b) h = tick(h, 5);                                                             \
        if (a != b) h = tick(h, 6);                                                             \
        if (!(a < b)) h = tick(h, 7);                                                           \
        if (!(a >= b)) h = tick(h, 8);                                                          \
        if (__builtin_isunordered(a, b)) h = tick(h, 9);                                        \
        if (__builtin_islessgreater(a, b)) h = tick(h, 10);                                     \
        if (a < b && b < a + a) h = tick(h, 11);                                                \
        if (a == b || a < 0) h = tick(h, 12);                                                   \
    } while (0)

u64 F(dop)(int op, u64 ab, u64 bb)
{
    double a = d_(ab), b = d_(bb);
    switch (op) {
    case D_ADD: return db(a + b);
    case D_SUB: return db(a - b);
    case D_MUL: return db(a * b);
    case D_DIV: return db(a / b);
    case D_SQRT: return db(SQRT(a));
    case D_ABS: return db(__builtin_fabs(a));
    case D_NEG: return db(-a);
    case D_COPYSIGN: return db(__builtin_copysign(a, b));
    case D_CMP: return CMPBITS(a, b);
    case D_BRANCH: { u64 h = 1; BRANCHES(a, b, h); return h; }
    case D_SELECT: {
        double x = a < b ? a : b, y = a >= b ? a : -b, z = !(a > b) ? 2.5 : a;
        return cdb(x) ^ rotl(cdb(y), 7) ^ rotl(cdb(z), 19);
    }
    case D_ISEL: return (a < b ? 5 : 9) + (a != b ? 100 : 300) + (u64)(a > 1.0 ? ab : bb) * 3;
    case D_TOF: return fb((float)a);
    case D_TRUNC: return db(TRUNC(a));
    case D_FLOOR: return db(FLOOR(a));
    case D_CEIL: return db(CEIL(a));
    case D_RINT: return db(RINT(a));
    case D_TOI32: return a > -2147483649.0 && a < 2147483648.0 ? (u64)(i64)(int)a : SKIP;
    case D_TOU32: return a > -1.0 && a < 4294967296.0 ? (u64)(unsigned)a : SKIP;
    case D_TOI64: return a >= -9223372036854775808.0 && a < 9223372036854775808.0 ? (u64)(i64)a : SKIP;
    case D_TOU64: return a > -1.0 && a < 18446744073709551616.0 ? (u64)a : SKIP;
    case D_MADD: return cdb(a * b + 0.75) ^ rotl(cdb((a + b) * (a - b) / 3.0), 11);
    case D_ABI:
        return cdb(O(abi_d)((float)a, b, 7, (float)b, a, -3)) ^ rotl(cdb(O(vsum)(4, a, b, 0.25, -a)), 3) ^
               rotl(cfb(O(abi_f)((float)a, (float)b, 2)), 13);
    }
    return 0;
}

u64 F(fop)(int op, u64 ab, u64 bb)
{
    float a = f_(ab), b = f_(bb);
    switch (op) {
    case D_ADD: return fb(a + b);
    case D_SUB: return fb(a - b);
    case D_MUL: return fb(a * b);
    case D_DIV: return fb(a / b);
    case D_SQRT: return fb(SQRTF(a));
    case D_ABS: return fb(__builtin_fabsf(a));
    case D_NEG: return fb(-a);
    case D_COPYSIGN: return fb(__builtin_copysignf(a, b));
    case D_CMP: return CMPBITS(a, b);
    case D_BRANCH: { u64 h = 1; BRANCHES(a, b, h); return h; }
    case D_SELECT: {
        float x = a < b ? a : b, y = a >= b ? a : -b, z = !(a > b) ? 2.5f : a;
        return cfb(x) ^ rotl(cfb(y), 7) ^ rotl(cfb(z), 19);
    }
    case D_ISEL: return (a < b ? 5 : 9) + (a != b ? 100 : 300) + (u64)(a > 1.0f ? ab : bb) * 3;
    case D_TOF: return db((double)a);   /* float -> double */
    case D_TRUNC: return fb(TRUNCF(a));
    case D_FLOOR: return fb(FLOORF(a));
    case D_CEIL: return fb(CEILF(a));
    case D_RINT: return fb(RINTF(a));
    case D_TOI32: return a > -2147483904.0f && a < 2147483648.0f ? (u64)(i64)(int)a : SKIP;
    case D_TOU32: return a > -1.0f && a < 4294967296.0f ? (u64)(unsigned)a : SKIP;
    case D_TOI64: return a >= -9223372036854775808.0f && a < 9223372036854775808.0f ? (u64)(i64)a : SKIP;
    case D_TOU64: return a > -1.0f && a < 18446744073709551616.0f ? (u64)a : SKIP;
    case D_MADD: return cfb(a * b + 0.75f) ^ rotl(cfb((a + b) * (a - b) / 3.0f), 11);
    case D_ABI:
        return cdb(O(abi_d)(a, b, -2, b, a, 5)) ^ rotl(cfb(O(abi_f)(a, b, -9)), 13) ^
               rotl(cdb(O(vsum)(3, (double)a, (double)b, (double)(a * b))), 29);
    }
    return 0;
}

u64 F(iop)(int op, u64 v)
{
    switch (op) {
    case I_I32_F: return fb((float)(int)v);
    case I_I32_D: return db((double)(int)v);
    case I_U32_F: return fb((float)(unsigned)v);
    case I_U32_D: return db((double)(unsigned)v);
    case I_I64_F: return fb((float)(i64)v);
    case I_I64_D: return db((double)(i64)v);
    case I_U64_F: return fb((float)v);
    case I_U64_D: return db((double)v);
    case I_I16_F: return fb((float)(short)v);
    case I_U8_D: return db((double)(unsigned char)v);
    case I_U16_F: return fb((float)(unsigned short)v);
    }
    return 0;
}

/* many values live at once (spills), loops, float and double mixed */
u64 F(stress)(u64 seed)
{
    double acc[12];
    float facc[6];
    for (int i = 0; i < 12; i++) acc[i] = (double)(i64)(seed % 1000 + i) / 7.0;
    for (int i = 0; i < 6; i++) facc[i] = (float)(i + 1) * 0.3f;
    double a0 = acc[0], a1 = acc[1], a2 = acc[2], a3 = acc[3], a4 = acc[4], a5 = acc[5];
    double a6 = acc[6], a7 = acc[7], a8 = acc[8], a9 = acc[9], a10 = acc[10], a11 = acc[11];
    float f0 = facc[0], f1 = facc[1], f2 = facc[2], f3 = facc[3], f4 = facc[4], f5 = facc[5];
    for (int k = 0; k < 50; k++) {
        double t = a0 * a1 - a2 / (a3 + 1.0);
        a0 = a1 + t * 0.5; a1 = a2 - a4 * 0.25; a2 = a3 * 1.0001 + a5;
        a3 = a4 - a6 * a7 * 1e-3; a4 = a5 + a8; a5 = a6 * 0.999 - a9;
        a6 = a7 + a10 * 0.01; a7 = a8 - a11 * 0.02; a8 = a9 + (double)f0;
        a9 = a10 * 0.5 + (double)f1; a10 = a11 - t; a11 = a0 + a1 + a2 + a3 + a4 + a5 + a6;
        f0 = f1 * 1.5f - f2; f1 = f2 + (float)a3 * 1e-6f; f2 = f3 * f4 / (f5 + 2.0f);
        f3 = f4 - 0.125f; f4 = f5 + f0 * 0.5f; f5 = (float)(a11 * 1e-9) + f3;
        if (a11 > 1e100 || a11 < -1e100) { a11 *= 1e-100; a0 *= 0.5; }
        if (f2 != f2 || f2 > 1e20f || f2 < -1e20f) f2 = 1.0f;
    }
    u64 h = 0;
    double all[12] = { a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11 };
    float fall[6] = { f0, f1, f2, f3, f4, f5 };
    for (int i = 0; i < 12; i++) h = rotl(h, 9) ^ cdb(all[i]);
    for (int i = 0; i < 6; i++) h = rotl(h, 9) ^ cfb(fall[i]);
    return h;
}

/* a pixel blend (GEGL-like): float RGBA over, clamp, to 8 bits */
u64 F(blend)(u64 seed)
{
    static float src[64 * 4], dst[64 * 4];
    unsigned char out[64 * 4];
    u64 s = seed;
    for (int i = 0; i < 64 * 4; i++) {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        src[i] = (float)(s >> 40) / 16777216.0f * 1.2f - 0.1f;
        dst[i] = (float)(s >> 20 & 0xffffff) / 16777216.0f;
    }
    for (int p = 0; p < 64; p++) {
        float sa = src[p * 4 + 3], da = dst[p * 4 + 3];
        float oa = sa + da * (1.0f - sa);
        for (int c = 0; c < 3; c++) {
            float v = oa > 0.0f ? (src[p * 4 + c] * sa + dst[p * 4 + c] * da * (1.0f - sa)) / oa : 0.0f;
            v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
            out[p * 4 + c] = (unsigned char)(int)(v * 255.0f + 0.5f);
        }
        out[p * 4 + 3] = (unsigned char)(int)((oa < 0.0f ? 0.0f : oa > 1.0f ? 1.0f : oa) * 255.0f + 0.5f);
    }
    u64 h = 0;
    for (int i = 0; i < 64 * 4; i++) h = rotl(h, 3) ^ out[i];
    return h;
}

#else /* the driver */

#ifdef HOST_TEST
/* the host only counts the comparisons */
#define DECL(sfx)                                                                               \
    static u64 CAT(dop, sfx)(int op, u64 a, u64 b) { (void)op; (void)a; (void)b; return 0; }    \
    static u64 CAT(fop, sfx)(int op, u64 a, u64 b) { (void)op; (void)a; (void)b; return 0; }    \
    static u64 CAT(iop, sfx)(int op, u64 a) { (void)op; (void)a; return 0; }                    \
    static u64 CAT(stress, sfx)(u64 s) { (void)s; return 0; }                                  \
    static u64 CAT(blend, sfx)(u64 s) { (void)s; return 0; }
#else
#define DECL(sfx)                                                                               \
    u64 CAT(dop, sfx)(int, u64, u64);                                                           \
    u64 CAT(fop, sfx)(int, u64, u64);                                                           \
    u64 CAT(iop, sfx)(int, u64);                                                                \
    u64 CAT(stress, sfx)(u64);                                                                  \
    u64 CAT(blend, sfx)(u64);
#endif
DECL(hw)
DECL(sw)

#ifdef FPU_MAIN
#include <stdio.h>
#endif

static const u64 dvals[] = {
    0, 0x8000000000000000ull, 0x3ff0000000000000ull /* 1 */, 0xbff0000000000000ull /* -1 */,
    0x3fe0000000000000ull /* 0.5 */, 0x3ff8000000000000ull /* 1.5 */, 0x4004000000000000ull /* 2.5 */,
    0xc004000000000000ull /* -2.5 */, 0xbfe0000000000000ull /* -0.5 */, 0x3fe0000000000001ull,
    1 /* smallest denormal */, 0x000fffffffffffffull /* largest denormal */, 0x8000000000000003ull,
    0x0010000000000000ull /* smallest normal */, 0x7fefffffffffffffull /* largest */, 0xffefffffffffffffull,
    0x7ff0000000000000ull /* inf */, 0xfff0000000000000ull /* -inf */, 0x7ff8000000000000ull /* qNaN */,
    0xfff8000000000000ull, 0x7ff8000000012345ull /* qNaN with a payload */, 0x3fd5555555555555ull /* 1/3 */,
    0x400921fb54442d18ull /* pi */, 0x4340000000000000ull /* 2^53 */, 0x4340000000000001ull,
    0x433fffffffffffffull, 0x43e0000000000000ull /* 2^63 */, 0xc3e0000000000000ull, 0x43efffffffffffffull,
    0x43f0000000000000ull /* 2^64 */, 0x41dfffffffe00000ull /* 2^31 - 0.5 ... */, 0x41dfffffffc00000ull,
    0xc1e0000000100000ull /* -2^31 - 0.5 */, 0x41efffffffe00000ull /* 2^32 - 0.5 */, 0x3fb999999999999aull /* 0.1 */,
    0x4330000000000001ull /* 2^52 + 1 */, 0xc32fffffffffffffull, 0x0000000000123456ull, 0x47efffffe0000000ull /* FLT_MAX */,
    0x47efffffe8000000ull, 0x3690000000000000ull /* float denormal range */, 0x36a0000000000001ull,
    0x4415af1d78b58c40ull /* 1e20 */, 0x7e37e43c8800759cull /* 1e300 */, 0x01a56e1fc2f8f359ull /* 1e-300 */,
};
static const u32 fvals[] = {
    0, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x3f000000u, 0x3fc00000u, 0x40200000u, 0xc0200000u,
    0xbf000000u, 0x3f000001u, 1, 0x007fffffu, 0x80000003u, 0x00800000u, 0x7f7fffffu, 0xff7fffffu,
    0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc00000u, 0x7fc12345u, 0x3eaaaaabu, 0x40490fdbu,
    0x4b800000u /* 2^24 */, 0x4b800001u, 0x4b7fffffu, 0x5f000000u /* 2^63 */, 0xdf000000u, 0x5f7fffffu,
    0x5f800000u /* 2^64 */, 0x4effffffu, 0x4f000000u /* 2^31 */, 0xcf000000u, 0xcf000001u,
    0x4f7fffffu, 0x4f800000u /* 2^32 */, 0x3dcccccdu /* 0.1 */, 0x4b000001u, 0x00012345u, 0x60ad78ecu /* 1e20 */,
};
static const u64 ivals[] = {
    0, 1, 2, 3, 0xffffffffffffffffull, 0x7fffffffull, 0x80000000ull, 0xffffffffull, 0xffffffff80000000ull,
    0x1000001ull /* 2^24 + 1 */, 0x1000003ull, 0xffffffffff000001ull, 0x20000000000001ull /* 2^53 + 1 */,
    0x20000000000003ull, 0x7fffffffffffffffull, 0x8000000000000000ull, 0x8000000000000001ull,
    0xfffffffffffff001ull, 0xfffffffffffffc00ull, 0x7ffffffffffffc00ull, 0x7ffffffffffffe00ull,
    0x7ffffffffffffdffull, 0xffffffffffffffffull >> 1 >> 9, 0x123456789abcdefull, 0x8000008000000001ull,
    0x10000017fffffffull, 0xffff7fffull, 0x8000ull, 0x7fffull, 0xffffull, 0x80ull, 0xffffff7fffffffffull,
};
#define N(a) (sizeof(a) / sizeof((a)[0]))

static u64 total, bad, nandiff;
static unsigned nanbyop[4][32];   /* NaN bit differences by kind (double, float, int, other) and op */
#ifndef FPU_MAIN
/* the first differences, for a debugger or a loader to read: what (0 double, 1 float, 2 int,
 * 3 other), op, a, b, fpu, soft */
u64 fpu_diag[32][6];
#endif
static int isnan_bits(u64 v, int width)
{
    return width == 64 ? (v & 0x7fffffffffffffffull) > 0x7ff0000000000000ull
                       : (v & 0x7fffffffu) > 0x7f800000u && v <= 0xffffffffu;
}
/* width: 64 or 32 for a double or float result (NaN bits may differ), 0 for others */
static void check(const char *what, int op, u64 a, u64 b, u64 h, u64 s, int width)
{
    total++;
    if (h == s) return;
    if (width && isnan_bits(h, width) && isnan_bits(s, width)) {
#ifdef FPU_MAIN
        if (nandiff < 8)
            printf("NaN bits %s op %d a %016llx b %016llx: fpu %016llx soft %016llx\n", what, op, a, b, h, s);
#endif
        nandiff++;
        nanbyop[what[0] == 'd' ? 0 : what[0] == 'f' ? 1 : what[0] == 'i' ? 2 : 3][op & 31]++;
        return;
    }
#ifndef FPU_MAIN
    if (bad < 32) {
        u64 *d = fpu_diag[bad];
        d[0] = what[0] == 'd' ? 0 : what[0] == 'f' ? 1 : what[0] == 'i' ? 2 : 3;
        d[1] = (u64)op; d[2] = a; d[3] = b; d[4] = h; d[5] = s;
    }
#endif
#ifdef FPU_MAIN
    if (bad < 40) printf("DIFF %s op %d a %016llx b %016llx: fpu %016llx soft %016llx\n", what, op, a, b, h, s);
#endif
    bad++;
}
static int width_of(int op, int isfloat)
{
    switch (op) {
    case D_CMP: case D_BRANCH: case D_SELECT: case D_ISEL: case D_TOI32: case D_TOU32:
    case D_TOI64: case D_TOU64: case D_MADD: case D_ABI:
        return 0;
    case D_TOF: return isfloat ? 64 : 32;
    default: return isfloat ? 32 : 64;
    }
}
static u64 lcg = 0x853c49e6748fea9bull;
static u64 rnd(void)
{
    lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
    return lcg ^ lcg >> 29;
}
static void run_all(void)
{
    total = bad = nandiff = 0;
    for (int op = 0; op < D_NOPS; op++)
        for (unsigned i = 0; i < N(dvals); i++)
            for (unsigned j = 0; j < N(dvals); j++)
                check("double", op, dvals[i], dvals[j], dop_hw(op, dvals[i], dvals[j]),
                      dop_sw(op, dvals[i], dvals[j]), width_of(op, 0));
    for (int op = 0; op < D_NOPS; op++)
        for (unsigned i = 0; i < N(fvals); i++)
            for (unsigned j = 0; j < N(fvals); j++)
                check("float", op, fvals[i], fvals[j], fop_hw(op, fvals[i], fvals[j]),
                      fop_sw(op, fvals[i], fvals[j]), width_of(op, 1));
    /* random bit patterns, and random numbers of similar size (close results, rounding) */
    for (int k = 0; k < 3000; k++) {
        u64 a = rnd(), b = rnd();
        if (k & 1) b = (a & 0xfff0000000000000ull) | (b & 0x000fffffffffffffull);
        for (int op = 0; op < D_NOPS; op++) {
            if (op == D_ABI && k % 16) continue;
            check("double", op, a, b, dop_hw(op, a, b), dop_sw(op, a, b), width_of(op, 0));
            u64 fa = a >> 32, fb = (k & 1) ? (fa & 0xff800000u) | (b & 0x7fffff) : b >> 32;
            check("float", op, fa, fb, fop_hw(op, fa, fb), fop_sw(op, fa, fb), width_of(op, 1));
        }
    }
    for (int op = 0; op < I_NOPS; op++) {
        int width = (op == I_I32_F || op == I_U32_F || op == I_I64_F || op == I_U64_F || op == I_I16_F ||
                     op == I_U16_F) ? 32 : 64;
        for (unsigned i = 0; i < N(ivals); i++)
            check("int", op, ivals[i], 0, iop_hw(op, ivals[i]), iop_sw(op, ivals[i]), width);
        for (int k = 0; k < 3000; k++) {
            u64 v = rnd() >> (k % 64);
            if (k & 1) v = ~v;
            check("int", op, v, 0, iop_hw(op, v), iop_sw(op, v), width);
        }
    }
    for (u64 s = 1; s <= 40; s++) {
        check("stress", 0, s, 0, stress_hw(s), stress_sw(s), 0);
        check("blend", 0, s, 0, blend_hw(s), blend_sw(s), 0);
    }
}

#ifdef FPU_MAIN
int main(void)
{
    run_all();
    static const char *kind[] = { "double", "float", "int", "other" };
    for (int k = 0; k < 4; k++)
        for (int op = 0; op < 32; op++)
            if (nanbyop[k][op]) printf("NaN bit differences %s op %d: %u\n", kind[k], op, nanbyop[k][op]);
    printf("fputests: %llu comparisons, %llu differ, %llu NaN results with other NaN bits\n", total, bad, nandiff);
    printf("%s\n", bad ? "FAIL" : "PASS");
    return bad ? 10 : 0;
}
#else
i64 test_fpu_total(void) { run_all(); return (i64)total; }
i64 test_fpu_bad(void) { run_all(); return (i64)bad; }
#ifdef HOST_TEST
#include <stdio.h>
int main(void) { printf("fpu_total %llx\nfpu_bad 0\n", (u64)test_fpu_total()); return 0; }
#endif
#endif
#endif
