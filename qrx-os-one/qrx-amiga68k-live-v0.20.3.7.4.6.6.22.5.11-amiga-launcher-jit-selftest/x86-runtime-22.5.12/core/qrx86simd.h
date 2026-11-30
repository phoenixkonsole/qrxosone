/* QRX OS One - qrx86core SIMD unit: MMX, SSE, SSE2, SSE3, SSSE3.
 * Included by qrx86core.c (it needs the decoder, the memory accessors and the
 * lazy flags).  Chromium/CEF (Spotify), current glibc/MSVC runtimes, ffmpeg and
 * Skia select these paths through CPUID, and x86-64 code needs SSE2 anyway.
 *
 * Register layout: xmm[r][i] is bits 32i..32i+31 of XMMr in host byte order,
 * mmx[r][i] the same for MMr.  Memory is little-endian bytes, so a 16-byte load
 * is four ld32 (one host load + byte swap on the 68k).  Byte and word lanes are
 * reached with shifts inside a dword, so the code is the same on big- and
 * little-endian hosts; the hot integer forms (PADD/PSUB/logic/compare) work on
 * whole dwords (SWAR) instead of single bytes.
 *
 * Floating point: NaN results follow the x86 rules by bit pattern (first source
 * NaN quieted, else second; invalid -> default NaN FFC00000 / FFF8000000000000),
 * independent of the host FPU.  Single precision is computed in double and
 * rounded once, which is exact for + - * / sqrt.  MXCSR.RC is honoured by every
 * conversion; arithmetic always rounds to nearest; exception flags are not
 * accumulated (MXCSR reads back what LDMXCSR wrote); DAZ/FTZ are ignored.
 * MMX registers are separate from the x87 stack (an MMX instruction empties
 * nothing and EMMS marks the x87 tags empty, as programs expect). */

#ifndef SIMD_ADDR
#define SIMD_ADDR uint32_t               /* guest address type of the including core */
#endif
#ifndef SIMD_HAS66
#define SIMD_HAS66(p) ((p)->osz == 16)   /* the 66 prefix (the x86-64 core keeps it apart from REX.W) */
#endif
#ifndef SIMD_MASKMOV_ADDR
#define SIMD_MASKMOV_ADDR(c, p) (seg_base(c, p, X86_DS) + ((p)->asz == 16 ? ((c)->r[X86_EDI] & 0xFFFF) : (c)->r[X86_EDI]))
#endif
#ifndef SIMD_NXMM
#define SIMD_NXMM 8
#endif

#define SIMD_F_NAN(u)  (((u) & 0x7FFFFFFFu) > 0x7F800000u)
#define SIMD_D_NAN(u)  (((u) & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull)
#define SIMD_F_QNAN    0xFFC00000u
#define SIMD_D_QNAN    0xFFF8000000000000ull

enum { PF_NONE, PF_F3, PF_F2, PF_66 };

X86_INLINE uint64_t simd_q(const uint32_t *v, int i) { return (uint64_t)v[2 * i] | ((uint64_t)v[2 * i + 1] << 32); }
X86_INLINE void simd_setq(uint32_t *v, int i, uint64_t q) { v[2 * i] = (uint32_t)q; v[2 * i + 1] = (uint32_t)(q >> 32); }
X86_INLINE uint32_t simd_b(const uint32_t *v, int i) { return (v[i >> 2] >> ((i & 3) * 8)) & 0xFFu; }
X86_INLINE uint32_t simd_w(const uint32_t *v, int i) { return (v[i >> 1] >> ((i & 1) * 16)) & 0xFFFFu; }
X86_INLINE void simd_setb(uint32_t *v, int i, uint32_t x) { int s = (i & 3) * 8; v[i >> 2] = (v[i >> 2] & ~(0xFFu << s)) | ((x & 0xFFu) << s); }
X86_INLINE void simd_setw(uint32_t *v, int i, uint32_t x) { int s = (i & 1) * 16; v[i >> 1] = (v[i >> 1] & ~(0xFFFFu << s)) | ((x & 0xFFFFu) << s); }

/* ---------------------------------------------------------------- memory */
static void simd_load(x86cpu *c, SIMD_ADDR a, uint32_t *v, int bytes)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - (uint32_t)bytes) {
        const uint8_t *q = rptr(c, a);
        v[0] = ld32(q);
        if (bytes >= 8) v[1] = ld32(q + 4);
        if (bytes == 16) { v[2] = ld32(q + 8); v[3] = ld32(q + 12); }
        return;
    }
    v[0] = m_r32(c, a);
    if (bytes >= 8) v[1] = m_r32(c, a + 4);
    if (bytes == 16) { v[2] = m_r32(c, a + 8); v[3] = m_r32(c, a + 12); }
}
static void simd_store(x86cpu *c, SIMD_ADDR a, const uint32_t *v, int bytes)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - (uint32_t)bytes) {
        uint8_t *q = wptr(c, a);
        st32(q, v[0]);
        if (bytes >= 8) st32(q + 4, v[1]);
        if (bytes == 16) { st32(q + 8, v[2]); st32(q + 12, v[3]); }
        return;
    }
    /* crossing a page: check both pages before the first byte changes */
    (void)wptr(c, a); (void)wptr(c, a + (uint32_t)bytes - 1u);
    m_w32(c, a, v[0]);
    if (bytes >= 8) m_w32(c, a + 4, v[1]);
    if (bytes == 16) { m_w32(c, a + 8, v[2]); m_w32(c, a + 12, v[3]); }
}

/* source operand: register (MMX or XMM) or `bytes` of memory, upper lanes 0 */
X86_INLINE void simd_src(x86cpu *c, const modrm_t *m, int x, int bytes, uint32_t *v)
{
    if (m->isreg) {
        const uint32_t *r = x ? c->xmm[m->rm] : c->mmx[m->rm & 7];
        v[0] = r[0]; v[1] = r[1];
        if (x) { v[2] = r[2]; v[3] = r[3]; } else v[2] = v[3] = 0;
        return;
    }
    v[1] = v[2] = v[3] = 0;
    simd_load(c, m->addr, v, bytes);
}

/* ---------------------------------------------------------------- floats */
static float simd_u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t simd_f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double simd_u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t simd_d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

/* round a double to float with MXCSR.RC without host rounding modes (fallback) */
static __attribute__((unused)) uint32_t simd_d2f_rc(double d, unsigned rc)
{
    float f = (float)d;
    uint32_t u = simd_f2u(f);
    double back;
    if (!rc || d != d) return u;
    back = (double)f;
    if (back == d) return u;
    /* nudge one ulp toward the wanted direction; works through FLT_MAX/inf too */
    if (rc == 1) { if (back > d) u = (u & 0x80000000u) ? u + 1 : (u ? u - 1 : 0x80000001u); }
    else if (rc == 2) { if (back < d) u = (u & 0x80000000u) ? (u == 0x80000000u ? 1u : u - 1) : u + 1; }
    else { if (back > 0 ? back > d : back < d) u = (u & 0x7FFFFFFFu) ? u - 1 : u; }
    return u;
}
static uint32_t simd_d2f_dir(double d, unsigned rc);
static uint32_t simd_d2f(x86cpu *c, double d)
{
    unsigned rc = (c->mxcsr >> 13) & 3u;
    return rc ? simd_d2f_dir(d, rc) : simd_f2u((float)d);
}

/* integer part with MXCSR.RC (or truncation), exact for every double */
static double simd_rint(double v, unsigned rc)
{
    double f;
    switch (rc) {
    case 1: return floor(v);
    case 2: return ceil(v);
    case 3: return v < 0 ? ceil(v) : floor(v);
    default:
        f = floor(v);
        if (v - f > 0.5) return f + 1.0;
        if (v - f < 0.5) return f;
        return fmod(f, 2.0) == 0.0 ? f : f + 1.0;
    }
}
static uint32_t simd_d2i32(x86cpu *c, double v, int trunc)
{
    double r;
    if (v != v) return 0x80000000u;
    r = simd_rint(v, trunc ? 3u : (c->mxcsr >> 13) & 3u);
    if (r >= 2147483648.0 || r < -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)r;
}
static uint32_t simd_f2i32(x86cpu *c, uint32_t u, int trunc)
{
    if (SIMD_F_NAN(u)) return 0x80000000u;
    return simd_d2i32(c, (double)simd_u2f(u), trunc);
}
/* float -> double and back with x86 NaN handling */
static uint64_t simd_fd(uint32_t u)
{
    if (SIMD_F_NAN(u)) return ((uint64_t)(u & 0x80000000u) << 32) | 0x7FF8000000000000ull | ((uint64_t)(u & 0x003FFFFFu) << 29);
    return simd_d2u((double)simd_u2f(u));
}
static uint32_t simd_df(x86cpu *c, uint64_t u)
{
    if (SIMD_D_NAN(u)) return (uint32_t)(u >> 32 & 0x80000000u) | 0x7FC00000u | (uint32_t)((u >> 29) & 0x003FFFFFu);
    return simd_d2f(c, simd_u2d(u));
}

enum { FOP_ADD, FOP_MUL, FOP_SUB, FOP_MIN, FOP_DIV, FOP_MAX, FOP_SQRT };

/* Directed rounding (MXCSR.RC != 0, rare): the host FPU itself rounds the one operation.
 * Volatile operands keep the arithmetic between the two mode switches. */
#if defined(__mc68000__) || defined(__m68k__)
static unsigned simd_rnd_set(unsigned rc)
{
    static const unsigned mode[4] = { 0x00, 0x20, 0x30, 0x10 };   /* FPCR RND: RN RM RP RZ */
    unsigned old, nw;
    __asm__ volatile("fmove.l %%fpcr,%0" : "=d"(old) :: "memory");
    nw = (old & ~0x30u) | mode[rc & 3];
    __asm__ volatile("fmove.l %0,%%fpcr" :: "d"(nw) : "memory");
    return old;
}
static void simd_rnd_restore(unsigned old) { __asm__ volatile("fmove.l %0,%%fpcr" :: "d"(old) : "memory"); }
#define SIMD_HAVE_RND 1
#elif defined(__STDC_IEC_559__) || defined(__x86_64__) || defined(__i386__) || defined(__aarch64__) || defined(__arm64__)
#include <fenv.h>
static unsigned simd_rnd_set(unsigned rc)
{
    static const int mode[4] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    unsigned old = (unsigned)fegetround();
    fesetround(mode[rc & 3]);
    return old;
}
static void simd_rnd_restore(unsigned old) { fesetround((int)old); }
#define SIMD_HAVE_RND 1
#endif

/* one double operation (not min/max/sqrt) with rounding mode rc */
static double simd_arith_rc(double x, double y, int op, unsigned rc)
{
#ifdef SIMD_HAVE_RND
    volatile double vx = x, vy = y, vr;
    unsigned old = simd_rnd_set(rc);
    switch (op) {
    case FOP_ADD: vr = vx + vy; break;
    case FOP_SUB: vr = vx - vy; break;
    case FOP_MUL: vr = vx * vy; break;
    default: vr = vx / vy; break;
    }
    simd_rnd_restore(old);
    return vr;
#else
    (void)rc;
    return op == FOP_ADD ? x + y : op == FOP_SUB ? x - y : op == FOP_MUL ? x * y : x / y;
#endif
}
/* double -> float with rounding mode rc through the host FPU */
static uint32_t simd_d2f_dir(double d, unsigned rc)
{
#ifdef SIMD_HAVE_RND
    volatile double vd = d;
    volatile float vf;
    unsigned old = simd_rnd_set(rc);
    vf = (float)vd;
    simd_rnd_restore(old);
    return simd_f2u(vf);
#else
    return simd_d2f_rc(d, rc);
#endif
}
/* exact a*b = p + e: the host FMA where there is one (AArch64), else Veltkamp/Dekker
 * (normal range), compiled without FMA contraction, which would break it */
#if defined(__FP_FAST_FMA)
static void simd_two_prod(double a, double b, double *p, double *e)
{
    *p = a * b;
    *e = __builtin_fma(a, b, -*p);
}
#else
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static void simd_two_prod(double a, double b, double *p, double *e)
{
    const double split = 134217729.0;           /* 2^27 + 1 */
    double t, ah, al, bh, bl;
    *p = a * b;
    t = split * a; ah = t - (t - a); al = a - ah;
    t = split * b; bh = t - (t - b); bl = b - bh;
    *e = ((ah * bh - *p) + ah * bl + al * bh) + al * bl;
}
#endif
static uint64_t simd_dnext(uint64_t u, int up)       /* next double toward +inf (up) or -inf */
{
    if (!(u << 1)) return up ? 1u : 0x8000000000000001ull;
    return ((u >> 63) == 0) == (up != 0) ? u + 1 : u - 1;
}
static uint32_t simd_fnext(uint32_t u, int up)
{
    if (!(u << 1)) return up ? 1u : 0x80000001u;
    return ((u >> 31) == 0) == (up != 0) ? u + 1 : u - 1;
}
/* square root with rounding mode rc: the nearest root s, then the sign of x - s*s */
static double simd_sqrt_rc(double x, unsigned rc, double *resid)
{
    double s = sqrt(x), xs = x, ss = s, p, e;
    /* keep s*s and its error term inside the normal range: scale by even powers of two */
    if (x > 0x1p600) { xs = x * 0x1p-600; ss = s * 0x1p-300; }
    else if (x < 0x1p-600) { xs = x * 0x1p600; ss = s * 0x1p300; }
    simd_two_prod(ss, ss, &p, &e);
    *resid = (xs - p) - e;
    (void)rc;
    return s;
}
static uint32_t simd_fop(uint32_t a, uint32_t b, int op, unsigned rc)
{
    double x, y, r;
    if (op == FOP_MIN || op == FOP_MAX) {
        float fa = simd_u2f(a), fb = simd_u2f(b);
        if (SIMD_F_NAN(a) || SIMD_F_NAN(b)) return b;
        return (op == FOP_MIN ? fa < fb : fa > fb) ? a : b;
    }
    if (op == FOP_SQRT) {
        if (SIMD_F_NAN(b)) return b | 0x00400000u;
        if ((b & 0x80000000u) && (b & 0x7FFFFFFFu)) return SIMD_F_QNAN;
        if (!rc) return simd_f2u((float)sqrt((double)simd_u2f(b)));
        {   double res, s = simd_sqrt_rc((double)simd_u2f(b), rc, &res);
            uint32_t f = simd_d2f_dir(s, rc);
            /* s exactly a float but the root is not: one step in the wanted direction */
            if (res != 0 && (double)simd_u2f(f) == s) {
                if (rc == 1 && res < 0) f = simd_fnext(f, 0);
                else if ((rc == 2 && res > 0)) f = simd_fnext(f, 1);
                else if (rc == 3 && res < 0) f = simd_fnext(f, 0);
            }
            return f; }
    }
    if (SIMD_F_NAN(a)) return a | 0x00400000u;
    if (SIMD_F_NAN(b)) return b | 0x00400000u;
    x = simd_u2f(a); y = simd_u2f(b);
    if (rc) {
        /* float + - * of floats is exact in double; / and huge exponent gaps are
         * rounded in the same direction twice, which composes */
        r = simd_arith_rc(x, y, op, rc);
        if (r != r) return SIMD_F_QNAN;
        return simd_d2f_dir(r, rc);
    }
    switch (op) {
    case FOP_ADD: r = x + y; break;
    case FOP_SUB: r = x - y; break;
    case FOP_MUL: r = x * y; break;
    default: r = x / y; break;
    }
    if (r != r) return SIMD_F_QNAN;
    return simd_f2u((float)r);
}
static uint64_t simd_dop(uint64_t a, uint64_t b, int op, unsigned rc)
{
    double x = simd_u2d(a), y = simd_u2d(b), r;
    if (op == FOP_MIN || op == FOP_MAX) {
        if (SIMD_D_NAN(a) || SIMD_D_NAN(b)) return b;
        return (op == FOP_MIN ? x < y : x > y) ? a : b;
    }
    if (op == FOP_SQRT) {
        if (SIMD_D_NAN(b)) return b | 0x0008000000000000ull;
        if ((b >> 63) && (b << 1)) return SIMD_D_QNAN;
        if (!rc) return simd_d2u(sqrt(y));
        {   double res, s = simd_sqrt_rc(y, rc, &res);
            uint64_t u = simd_d2u(s);
            if (res != 0 && s == s && !(s - s != 0)) {
                if (rc == 1 && res < 0) u = simd_dnext(u, 0);
                else if (rc == 2 && res > 0) u = simd_dnext(u, 1);
                else if (rc == 3 && res < 0) u = simd_dnext(u, 0);
            }
            return u; }
    }
    if (SIMD_D_NAN(a)) return a | 0x0008000000000000ull;
    if (SIMD_D_NAN(b)) return b | 0x0008000000000000ull;
    if (rc) r = simd_arith_rc(x, y, op, rc);
    else switch (op) {
    case FOP_ADD: r = x + y; break;
    case FOP_SUB: r = x - y; break;
    case FOP_MUL: r = x * y; break;
    default: r = x / y; break;
    }
    if (r != r) return SIMD_D_QNAN;
    return simd_d2u(r);
}
static int simd_fcmp(double x, double y, int nan, int pred)
{
    switch (pred & 7) {
    case 0: return !nan && x == y;
    case 1: return !nan && x < y;
    case 2: return !nan && x <= y;
    case 3: return nan;
    case 4: return nan || x != y;
    case 5: return nan || !(x < y);
    case 6: return nan || !(x <= y);
    default: return !nan;
    }
}
/* 1/x and 1/sqrt(x) approximations: exact values rounded to 12 significant bits
 * would differ from Intel's tables; the exact single-precision result is within
 * the documented 1.5*2^-12 relative error */
static uint32_t simd_rcp(uint32_t b, int rsq)
{
    if (SIMD_F_NAN(b)) return b | 0x00400000u;
    if (!(b & 0x7F800000u)) return (b & 0x80000000u) | 0x7F800000u;     /* zero and denormal inputs count as 0 */
    if (rsq) {
        if (b & 0x80000000u) return SIMD_F_QNAN;
        return simd_f2u((float)(1.0 / sqrt((double)simd_u2f(b))));
    }
    if ((b & 0x7F800000u) >= 0x7E800000u) return b & 0x80000000u;      /* the reciprocal would be denormal: 0 */
    return simd_f2u((float)(1.0 / (double)simd_u2f(b)));
}

/* ---------------------------------------------------------------- integer lanes */
static inline int32_t sat16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static inline int32_t sat8(int32_t v) { return v > 127 ? 127 : v < -128 ? -128 : v; }
static inline uint32_t satu8(int32_t v) { return v > 255 ? 255u : v < 0 ? 0u : (uint32_t)v; }
static inline uint32_t satu16(int32_t v) { return v > 65535 ? 65535u : v < 0 ? 0u : (uint32_t)v; }

/* SWAR helpers on one dword */
X86_INLINE uint32_t swar_addb(uint32_t a, uint32_t b) { return ((a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu)) ^ ((a ^ b) & 0x80808080u); }
X86_INLINE uint32_t swar_subb(uint32_t a, uint32_t b) { return ((a | 0x80808080u) - (b & 0x7F7F7F7Fu)) ^ ((a ^ ~b) & 0x80808080u); }
X86_INLINE uint32_t swar_addw(uint32_t a, uint32_t b) { return ((a & 0x7FFF7FFFu) + (b & 0x7FFF7FFFu)) ^ ((a ^ b) & 0x80008000u); }
X86_INLINE uint32_t swar_subw(uint32_t a, uint32_t b) { return ((a | 0x80008000u) - (b & 0x7FFF7FFFu)) ^ ((a ^ ~b) & 0x80008000u); }
X86_INLINE uint32_t swar_eqb(uint32_t a, uint32_t b)
{   uint32_t x = a ^ b, t = ((x & 0x7F7F7F7Fu) + 0x7F7F7F7Fu) | x;   /* high bit set where byte != 0 */
    t = ~t & 0x80808080u; return (t << 1) - (t >> 7); }
X86_INLINE uint32_t swar_eqw(uint32_t a, uint32_t b)
{   uint32_t x = a ^ b, t = ((x & 0x7FFF7FFFu) + 0x7FFF7FFFu) | x;
    t = ~t & 0x80008000u; return (t << 1) - (t >> 15); }

/* the many byte/word lane operations of 0F 60..FF and 0F 38; n = lanes of 32 bits */
static void simd_int_op(x86cpu *c, uint8_t op, uint32_t *d, const uint32_t *s, int n)
{
    uint32_t r[4];
    int i, nb = n * 4, nw = n * 2;
    switch (op) {
    case 0xFC: for (i = 0; i < n; i++) d[i] = swar_addb(d[i], s[i]); return;
    case 0xFD: for (i = 0; i < n; i++) d[i] = swar_addw(d[i], s[i]); return;
    case 0xFE: for (i = 0; i < n; i++) d[i] += s[i]; return;
    case 0xD4: for (i = 0; i < n / 2; i++) simd_setq(d, i, simd_q(d, i) + simd_q(s, i)); return;
    case 0xF8: for (i = 0; i < n; i++) d[i] = swar_subb(d[i], s[i]); return;
    case 0xF9: for (i = 0; i < n; i++) d[i] = swar_subw(d[i], s[i]); return;
    case 0xFA: for (i = 0; i < n; i++) d[i] -= s[i]; return;
    case 0xFB: for (i = 0; i < n / 2; i++) simd_setq(d, i, simd_q(d, i) - simd_q(s, i)); return;
    case 0xDB: for (i = 0; i < n; i++) d[i] &= s[i]; return;
    case 0xDF: for (i = 0; i < n; i++) d[i] = ~d[i] & s[i]; return;
    case 0xEB: for (i = 0; i < n; i++) d[i] |= s[i]; return;
    case 0xEF: for (i = 0; i < n; i++) d[i] ^= s[i]; return;
    case 0x74: for (i = 0; i < n; i++) d[i] = swar_eqb(d[i], s[i]); return;
    case 0x75: for (i = 0; i < n; i++) d[i] = swar_eqw(d[i], s[i]); return;
    case 0x76: for (i = 0; i < n; i++) d[i] = d[i] == s[i] ? 0xFFFFFFFFu : 0; return;
    case 0x64: for (i = 0; i < nb; i++) simd_setb(d, i, (int8_t)simd_b(d, i) > (int8_t)simd_b(s, i) ? 0xFF : 0); return;
    case 0x65: for (i = 0; i < nw; i++) simd_setw(d, i, (int16_t)simd_w(d, i) > (int16_t)simd_w(s, i) ? 0xFFFF : 0); return;
    case 0x66: for (i = 0; i < n; i++) d[i] = (int32_t)d[i] > (int32_t)s[i] ? 0xFFFFFFFFu : 0; return;
    /* saturating add/sub */
    case 0xEC: for (i = 0; i < nb; i++) simd_setb(d, i, (uint32_t)sat8((int8_t)simd_b(d, i) + (int8_t)simd_b(s, i))); return;
    case 0xED: for (i = 0; i < nw; i++) simd_setw(d, i, (uint32_t)sat16((int16_t)simd_w(d, i) + (int16_t)simd_w(s, i))); return;
    case 0xE8: for (i = 0; i < nb; i++) simd_setb(d, i, (uint32_t)sat8((int8_t)simd_b(d, i) - (int8_t)simd_b(s, i))); return;
    case 0xE9: for (i = 0; i < nw; i++) simd_setw(d, i, (uint32_t)sat16((int16_t)simd_w(d, i) - (int16_t)simd_w(s, i))); return;
    case 0xDC: for (i = 0; i < nb; i++) simd_setb(d, i, satu8((int32_t)(simd_b(d, i) + simd_b(s, i)))); return;
    case 0xDD: for (i = 0; i < nw; i++) simd_setw(d, i, satu16((int32_t)(simd_w(d, i) + simd_w(s, i)))); return;
    case 0xD8: for (i = 0; i < nb; i++) simd_setb(d, i, satu8((int32_t)simd_b(d, i) - (int32_t)simd_b(s, i))); return;
    case 0xD9: for (i = 0; i < nw; i++) simd_setw(d, i, satu16((int32_t)simd_w(d, i) - (int32_t)simd_w(s, i))); return;
    /* min/max/avg */
    case 0xDA: for (i = 0; i < nb; i++) { uint32_t a = simd_b(d, i), b = simd_b(s, i); simd_setb(d, i, a < b ? a : b); } return;
    case 0xDE: for (i = 0; i < nb; i++) { uint32_t a = simd_b(d, i), b = simd_b(s, i); simd_setb(d, i, a > b ? a : b); } return;
    case 0xEA: for (i = 0; i < nw; i++) { int16_t a = (int16_t)simd_w(d, i), b = (int16_t)simd_w(s, i); simd_setw(d, i, (uint16_t)(a < b ? a : b)); } return;
    case 0xEE: for (i = 0; i < nw; i++) { int16_t a = (int16_t)simd_w(d, i), b = (int16_t)simd_w(s, i); simd_setw(d, i, (uint16_t)(a > b ? a : b)); } return;
    case 0xE0: for (i = 0; i < nb; i++) simd_setb(d, i, (simd_b(d, i) + simd_b(s, i) + 1) >> 1); return;
    case 0xE3: for (i = 0; i < nw; i++) simd_setw(d, i, (simd_w(d, i) + simd_w(s, i) + 1) >> 1); return;
    /* multiplies */
    case 0xD5: for (i = 0; i < nw; i++) simd_setw(d, i, simd_w(d, i) * simd_w(s, i)); return;
    case 0xE5: for (i = 0; i < nw; i++) simd_setw(d, i, (uint32_t)(((int32_t)(int16_t)simd_w(d, i) * (int16_t)simd_w(s, i)) >> 16)); return;
    case 0xE4: for (i = 0; i < nw; i++) simd_setw(d, i, (simd_w(d, i) * simd_w(s, i)) >> 16); return;
    case 0xF4: for (i = 0; i < n / 2; i++) simd_setq(d, i, (uint64_t)d[2 * i] * s[2 * i]); return;
    case 0xF5: for (i = 0; i < n; i++) {
            int32_t lo = (int16_t)simd_w(d, 2 * i) * (int16_t)simd_w(s, 2 * i);
            int32_t hi = (int16_t)simd_w(d, 2 * i + 1) * (int16_t)simd_w(s, 2 * i + 1);
            r[i] = (uint32_t)lo + (uint32_t)hi; }
        for (i = 0; i < n; i++) d[i] = r[i];
        return;
    case 0xF6: for (i = 0; i < n / 2; i++) {
            uint32_t sum = 0; int k;
            for (k = 0; k < 8; k++) { int t = (int)simd_b(d, 8 * i + k) - (int)simd_b(s, 8 * i + k); sum += (uint32_t)(t < 0 ? -t : t); }
            simd_setq(d, i, sum); }
        return;
    /* unpack */
    case 0x60: for (i = nb / 2 - 1; i >= 0; i--) { uint32_t a = simd_b(d, i), b = simd_b(s, i); simd_setb(d, 2 * i, a); simd_setb(d, 2 * i + 1, b); } return;
    case 0x61: for (i = nw / 2 - 1; i >= 0; i--) { uint32_t a = simd_w(d, i), b = simd_w(s, i); simd_setw(d, 2 * i, a); simd_setw(d, 2 * i + 1, b); } return;
    case 0x62: for (i = n / 2 - 1; i >= 0; i--) { uint32_t a = d[i], b = s[i]; d[2 * i] = a; d[2 * i + 1] = b; } return;
    case 0x68: for (i = 0; i < nb / 2; i++) { r[0] = simd_b(d, nb / 2 + i); r[1] = simd_b(s, nb / 2 + i); simd_setb(d, 2 * i, r[0]); simd_setb(d, 2 * i + 1, r[1]); } return;
    case 0x69: for (i = 0; i < nw / 2; i++) { r[0] = simd_w(d, nw / 2 + i); r[1] = simd_w(s, nw / 2 + i); simd_setw(d, 2 * i, r[0]); simd_setw(d, 2 * i + 1, r[1]); } return;
    case 0x6A: for (i = 0; i < n / 2; i++) { r[0] = d[n / 2 + i]; r[1] = s[n / 2 + i]; d[2 * i] = r[0]; d[2 * i + 1] = r[1]; } return;
    case 0x6C: d[2] = s[0]; d[3] = s[1]; return;                                  /* punpcklqdq */
    case 0x6D: d[0] = d[2]; d[1] = d[3]; d[2] = s[2]; d[3] = s[3]; return;        /* punpckhqdq */
    /* pack */
    case 0x63: case 0x67: {
        uint32_t t[16]; int k = 0;
        for (i = 0; i < nw; i++) t[k++] = op == 0x63 ? (uint32_t)sat8((int16_t)simd_w(d, i)) : satu8((int16_t)simd_w(d, i));
        for (i = 0; i < nw; i++) t[k++] = op == 0x63 ? (uint32_t)sat8((int16_t)simd_w(s, i)) : satu8((int16_t)simd_w(s, i));
        for (i = 0; i < k; i++) simd_setb(d, i, t[i]);
        return; }
    case 0x6B: {
        uint32_t t[8]; int k = 0;
        for (i = 0; i < n; i++) t[k++] = (uint32_t)sat16((int32_t)d[i]);
        for (i = 0; i < n; i++) t[k++] = (uint32_t)sat16((int32_t)s[i]);
        for (i = 0; i < k; i++) simd_setw(d, i, t[i]);
        return; }
    }
    FAULT(c, X86_FAULT_UD, c->cur_eip, "unsupported MMX/SSE2 integer opcode");
}

/* shifts by a count (immediate or register); kind: 0 srl, 1 sra, 2 sll; esz 16/32/64 */
static void simd_shift(uint32_t *d, int n, int kind, int esz, uint64_t cnt)
{
    int i;
    if (esz == 16) {
        for (i = 0; i < n * 2; i++) {
            uint32_t v = simd_w(d, i);
            if (kind == 1) v = cnt > 15 ? (uint32_t)((int16_t)v >> 15) : (uint32_t)((int16_t)v >> cnt);
            else if (cnt > 15) v = 0;
            else v = kind ? v << cnt : v >> cnt;
            simd_setw(d, i, v);
        }
    } else if (esz == 32) {
        for (i = 0; i < n; i++) {
            if (kind == 1) d[i] = (uint32_t)((int32_t)d[i] >> (cnt > 31 ? 31 : cnt));
            else if (cnt > 31) d[i] = 0;
            else d[i] = kind ? d[i] << cnt : d[i] >> cnt;
        }
    } else {
        for (i = 0; i < n / 2; i++) {
            uint64_t v = simd_q(d, i);
            v = cnt > 63 ? 0 : kind ? v << cnt : v >> cnt;
            simd_setq(d, i, v);
        }
    }
}
/* PSRLDQ / PSLLDQ: whole register by bytes */
static void simd_bshift(uint32_t *d, unsigned cnt, int left)
{
    uint32_t t[4];
    int i;
    if (cnt > 16) cnt = 16;
    for (i = 0; i < 4; i++) t[i] = d[i];
    for (i = 0; i < 16; i++) {
        int src = left ? i - (int)cnt : i + (int)cnt;
        simd_setb(d, i, src >= 0 && src < 16 ? simd_b(t, src) : 0);
    }
}

/* ---------------------------------------------------------------- SSSE3 (0F 38) */
static void simd_ssse3(x86cpu *c, uint8_t op, uint32_t *d, const uint32_t *s, int n)
{
    uint32_t t[4];
    int i, nb = n * 4, nw = n * 2;
    switch (op) {
    case 0x00:                                                         /* pshufb */
        for (i = 0; i < n; i++) t[i] = d[i];
        for (i = 0; i < nb; i++) { uint32_t k = simd_b(s, i); simd_setb(d, i, (k & 0x80) ? 0 : simd_b(t, (int)(k & (uint32_t)(nb - 1)))); }
        return;
    case 0x01: case 0x02: case 0x03: case 0x05: case 0x06: case 0x07: {  /* phadd/phsub w, d, sw */
        uint32_t r[8]; int k = 0, sub = op >= 5, sat = (op & 3) == 3, dw = (op & 3) == 2;
        const uint32_t *src[2] = { d, s };
        int h;
        for (h = 0; h < 2; h++) {
            if (dw) for (i = 0; i < n; i += 2) r[k++] = sub ? src[h][i] - src[h][i + 1] : src[h][i] + src[h][i + 1];
            else for (i = 0; i < nw; i += 2) {
                int32_t a = (int16_t)simd_w(src[h], i), b = (int16_t)simd_w(src[h], i + 1), v = sub ? a - b : a + b;
                r[k++] = (uint32_t)(sat ? sat16(v) : v) & 0xFFFFu;
            }
        }
        if (dw) for (i = 0; i < k; i++) d[i] = r[i];
        else for (i = 0; i < k; i++) simd_setw(d, i, r[i]);
        return; }
    case 0x04:                                                         /* pmaddubsw */
        for (i = 0; i < nw; i++) {
            int32_t v = (int32_t)simd_b(d, 2 * i) * (int8_t)simd_b(s, 2 * i) + (int32_t)simd_b(d, 2 * i + 1) * (int8_t)simd_b(s, 2 * i + 1);
            simd_setw(d, i, (uint32_t)sat16(v));
        }
        return;
    case 0x08: for (i = 0; i < nb; i++) { int8_t v = (int8_t)simd_b(d, i), k = (int8_t)simd_b(s, i); simd_setb(d, i, (uint32_t)(k < 0 ? -v : k ? v : 0)); } return;
    case 0x09: for (i = 0; i < nw; i++) { int16_t v = (int16_t)simd_w(d, i), k = (int16_t)simd_w(s, i); simd_setw(d, i, (uint32_t)(k < 0 ? -v : k ? v : 0)); } return;
    case 0x0A: for (i = 0; i < n; i++) { int32_t k = (int32_t)s[i]; d[i] = k < 0 ? 0u - d[i] : k ? d[i] : 0; } return;
    case 0x0B: for (i = 0; i < nw; i++) {                              /* pmulhrsw */
            int32_t v = (int16_t)simd_w(d, i) * (int16_t)simd_w(s, i);
            simd_setw(d, i, (uint32_t)(((v >> 14) + 1) >> 1)); }
        return;
    case 0x1C: for (i = 0; i < nb; i++) { int8_t v = (int8_t)simd_b(s, i); simd_setb(d, i, (uint32_t)(v < 0 ? -v : v)); } return;
    case 0x1D: for (i = 0; i < nw; i++) { int16_t v = (int16_t)simd_w(s, i); simd_setw(d, i, (uint32_t)(v < 0 ? -v : v)); } return;
    case 0x1E: for (i = 0; i < n; i++) { int32_t v = (int32_t)s[i]; d[i] = v < 0 ? 0u - (uint32_t)v : (uint32_t)v; } return;
    }
    FAULT(c, X86_FAULT_UD, c->cur_eip, "unsupported 0F 38 opcode");
}

/* ---------------------------------------------------------------- FXSAVE / FXRSTOR */
static void simd_fxsave(x86cpu *c, SIMD_ADDR a)
{
    uint32_t z[4] = { 0, 0, 0, 0 };
    int i;
    uint32_t tw = 0;
    (void)wptr(c, a); (void)wptr(c, a + 511u);
    for (i = 0; i < 8; i++) if (((c->ftw >> (2 * i)) & 3u) != 3u) tw |= 1u << i;
    m_w16(c, a, c->fcw);
    m_w16(c, a + 2, (uint16_t)((c->fsw & ~0x3800u) | ((unsigned)c->top << 11)));
    m_w16(c, a + 4, (uint16_t)tw);
    m_w16(c, a + 6, 0);
    for (i = 8; i < 24; i += 4) m_w32(c, a + (uint32_t)i, 0);
    m_w32(c, a + 24, c->mxcsr);
    m_w32(c, a + 28, 0x0000FFFFu);
    for (i = 0; i < 8; i++) { st80(c, a + 32 + (uint32_t)i * 16, c->st[(c->top + i) & 7]); m_w32(c, a + 42 + (uint32_t)i * 16, 0); m_w16(c, a + 46 + (uint32_t)i * 16, 0); }
    for (i = 0; i < SIMD_NXMM; i++) simd_store(c, a + 160 + (uint32_t)i * 16, c->xmm[i], 16);
    for (i = 160 + 16 * SIMD_NXMM; i < 512; i += 16) simd_store(c, a + (uint32_t)i, z, 16);
}
static void simd_fxrstor(x86cpu *c, SIMD_ADDR a)
{
    int i;
    uint32_t tw;
    c->fcw = m_r16(c, a);
    c->fsw = m_r16(c, a + 2);
    c->top = (c->fsw >> 11) & 7;
    tw = m_r16(c, a + 4) & 0xFFu;
    c->ftw = 0;
    for (i = 0; i < 8; i++) if (!(tw & (1u << i))) c->ftw |= (uint16_t)(3u << (2 * i));
    c->mxcsr = m_r32(c, a + 24) & 0xFFFFu;
    for (i = 0; i < 8; i++) { c->st[(c->top + i) & 7] = ld80(c, a + 32 + (uint32_t)i * 16); c->st_exact[(c->top + i) & 7] = 0; }
    for (i = 0; i < SIMD_NXMM; i++) simd_load(c, a + 160 + (uint32_t)i * 16, c->xmm[i], 16);
}

/* ---------------------------------------------------------------- dispatcher */
/* the 0F-map opcodes of MMX/SSE*; returns 0 when op is none of them */
static int simd_exec(x86cpu *c, const prefix_t *p, uint8_t op, uint32_t start)
{
    modrm_t m;
    uint32_t s[4], *d;
    int pf = p->rep == 0xF3 ? PF_F3 : p->rep == 0xF2 ? PF_F2 : SIMD_HAS66(p) ? PF_66 : PF_NONE;
    int i;
    (void)start;
    c->simd_live = 1;
    switch (op) {
    /* ---------------------------------------------------- moves */
    case 0x10: case 0x11: decode_modrm(c, p, &m); {
        int bytes = pf == PF_F3 ? 4 : pf == PF_F2 ? 8 : 16;
        uint32_t *x = c->xmm[m.reg];
        if (op == 0x10) {
            if (m.isreg) { const uint32_t *r = c->xmm[m.rm]; for (i = 0; i < bytes / 4; i++) x[i] = r[i]; }
            else { s[1] = s[2] = s[3] = 0; simd_load(c, m.addr, s, bytes); for (i = 0; i < 4; i++) x[i] = s[i]; }
        } else {
            if (m.isreg) { uint32_t *r = c->xmm[m.rm]; for (i = 0; i < bytes / 4; i++) r[i] = x[i]; }
            else simd_store(c, m.addr, x, bytes);
        }
        return 1; }
    case 0x12: case 0x16: decode_modrm(c, p, &m); d = c->xmm[m.reg];
        if (pf == PF_F2) { simd_src(c, &m, 1, 8, s); d[0] = d[2] = s[0]; d[1] = d[3] = s[1]; return 1; }         /* movddup */
        if (pf == PF_F3) { simd_src(c, &m, 1, 16, s); i = op == 0x16;                                        /* movsldup/movshdup */
            d[0] = d[1] = s[i]; d[2] = d[3] = s[2 + i]; return 1; }
        if (m.isreg) {
            const uint32_t *r = c->xmm[m.rm];
            if (op == 0x12) { d[0] = r[2]; d[1] = r[3]; } else { d[2] = r[0]; d[3] = r[1]; }               /* movhlps / movlhps */
        } else simd_load(c, m.addr, d + (op == 0x16 ? 2 : 0), 8);                                            /* movlps/pd movhps/pd */
        return 1;
    case 0x13: case 0x17: decode_modrm(c, p, &m);
        if (m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "movlps/movhps store to register");
        simd_store(c, m.addr, c->xmm[m.reg] + (op == 0x17 ? 2 : 0), 8);
        return 1;
    case 0x14: case 0x15: decode_modrm(c, p, &m); simd_src(c, &m, 1, 16, s); d = c->xmm[m.reg];
        if (pf == PF_66) { if (op == 0x14) { d[2] = s[0]; d[3] = s[1]; } else { d[0] = d[2]; d[1] = d[3]; d[2] = s[2]; d[3] = s[3]; } }
        else if (op == 0x14) { d[3] = s[1]; d[2] = d[1]; d[1] = s[0]; }
        else { d[0] = d[2]; d[1] = s[2]; d[2] = d[3]; d[3] = s[3]; }
        return 1;
    case 0x28: case 0x29: case 0x2B: decode_modrm(c, p, &m);
        if (op == 0x28) { simd_src(c, &m, 1, 16, s); for (i = 0; i < 4; i++) c->xmm[m.reg][i] = s[i]; }
        else if (m.isreg) { for (i = 0; i < 4; i++) c->xmm[m.rm][i] = c->xmm[m.reg][i]; }
        else simd_store(c, m.addr, c->xmm[m.reg], 16);
        return 1;
    case 0x6E: decode_modrm(c, p, &m); {
        uint32_t v = m.isreg ? c->r[m.rm] : m_r32(c, m.addr);
        if (pf == PF_66) { d = c->xmm[m.reg]; d[0] = v; d[1] = d[2] = d[3] = 0; }
        else { d = c->mmx[m.reg & 7]; d[0] = v; d[1] = 0; }
        return 1; }
    case 0x7E: decode_modrm(c, p, &m);
        if (pf == PF_F3) { simd_src(c, &m, 1, 8, s); d = c->xmm[m.reg]; d[0] = s[0]; d[1] = s[1]; d[2] = d[3] = 0; return 1; }
        { uint32_t v = pf == PF_66 ? c->xmm[m.reg][0] : c->mmx[m.reg & 7][0];
          if (m.isreg) c->r[m.rm] = v; else m_w32(c, m.addr, v); }
        return 1;
    case 0x6F: decode_modrm(c, p, &m);
        if (pf == PF_NONE) { simd_src(c, &m, 0, 8, s); c->mmx[m.reg & 7][0] = s[0]; c->mmx[m.reg & 7][1] = s[1]; }
        else { simd_src(c, &m, 1, 16, s); for (i = 0; i < 4; i++) c->xmm[m.reg][i] = s[i]; }
        return 1;
    case 0x7F: case 0xE7: decode_modrm(c, p, &m);
        if (pf == PF_NONE) {
            if (m.isreg) { c->mmx[m.rm & 7][0] = c->mmx[m.reg & 7][0]; c->mmx[m.rm & 7][1] = c->mmx[m.reg & 7][1]; }
            else simd_store(c, m.addr, c->mmx[m.reg & 7], 8);
        } else {
            if (m.isreg) { if (op == 0xE7) FAULT(c, X86_FAULT_UD, c->cur_eip, "movntdq to register"); for (i = 0; i < 4; i++) c->xmm[m.rm][i] = c->xmm[m.reg][i]; }
            else simd_store(c, m.addr, c->xmm[m.reg], 16);
        }
        return 1;
    case 0xD6: decode_modrm(c, p, &m);
        if (pf == PF_66) {
            if (m.isreg) { d = c->xmm[m.rm]; d[0] = c->xmm[m.reg][0]; d[1] = c->xmm[m.reg][1]; d[2] = d[3] = 0; }
            else simd_store(c, m.addr, c->xmm[m.reg], 8);
        } else if (pf == PF_F3 && m.isreg) { d = c->xmm[m.reg]; d[0] = c->mmx[m.rm & 7][0]; d[1] = c->mmx[m.rm & 7][1]; d[2] = d[3] = 0; }   /* movq2dq */
        else if (pf == PF_F2 && m.isreg) { c->mmx[m.reg & 7][0] = c->xmm[m.rm][0]; c->mmx[m.reg & 7][1] = c->xmm[m.rm][1]; }              /* movdq2q */
        else FAULT(c, X86_FAULT_UD, c->cur_eip, "0F D6");
        return 1;
    case 0xF0: decode_modrm(c, p, &m);                                                     /* lddqu */
        if (pf != PF_F2 || m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "0F F0");
        simd_load(c, m.addr, c->xmm[m.reg], 16);
        return 1;
    case 0xC3: decode_modrm(c, p, &m);                                                     /* movnti */
        if (m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "movnti to register");
        m_w32(c, m.addr, c->r[m.reg]);
        return 1;
    case 0x50: decode_modrm(c, p, &m);                                                     /* movmskps/pd */
        if (!m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "movmsk from memory");
        s[0] = 0; d = c->xmm[m.rm];
        if (pf == PF_66) s[0] = (d[1] >> 31) | ((d[3] >> 31) << 1);
        else for (i = 0; i < 4; i++) s[0] |= (d[i] >> 31) << i;
        c->r[m.reg] = s[0];
        return 1;
    case 0xD7: decode_modrm(c, p, &m);                                                     /* pmovmskb */
        if (!m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "pmovmskb from memory");
        { int nb = pf == PF_66 ? 16 : 8; uint32_t v = 0; d = pf == PF_66 ? c->xmm[m.rm] : c->mmx[m.rm & 7];
          for (i = 0; i < nb; i++) v |= ((d[i >> 2] >> ((i & 3) * 8 + 7)) & 1u) << i;
          c->r[m.reg] = v; }
        return 1;
    case 0xF7: decode_modrm(c, p, &m);                                                     /* maskmovq / maskmovdqu */
        if (!m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "maskmov from memory");
        { int nb = pf == PF_66 ? 16 : 8; uint32_t *v = pf == PF_66 ? c->xmm[m.reg] : c->mmx[m.reg & 7], *k = pf == PF_66 ? c->xmm[m.rm] : c->mmx[m.rm & 7];
          SIMD_ADDR a = SIMD_MASKMOV_ADDR(c, p);
          for (i = 0; i < nb; i++) if (simd_b(k, i) & 0x80) m_w8(c, a + (uint32_t)i, (uint8_t)simd_b(v, i)); }
        return 1;
    case 0xC4: decode_modrm(c, p, &m); {                                                   /* pinsrw */
        uint32_t v = m.isreg ? c->r[m.rm] : m_r16(c, m.addr), k = fetch8(c);
        if (pf == PF_66) simd_setw(c->xmm[m.reg], (int)(k & 7), v); else simd_setw(c->mmx[m.reg & 7], (int)(k & 3), v);
        return 1; }
    case 0xC5: decode_modrm(c, p, &m); {                                                   /* pextrw */
        uint32_t k = fetch8(c);
        if (!m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "pextrw from memory");
        c->r[m.reg] = pf == PF_66 ? simd_w(c->xmm[m.rm], (int)(k & 7)) : simd_w(c->mmx[m.rm & 7], (int)(k & 3));
        return 1; }
    case 0x70: decode_modrm(c, p, &m); {                                                   /* pshufw/d/lw/hw */
        uint32_t k;
        simd_src(c, &m, pf != PF_NONE, pf == PF_NONE ? 8 : 16, s);
        k = fetch8(c);
        if (pf == PF_NONE) { uint32_t t[2] = { 0, 0 }; for (i = 0; i < 4; i++) simd_setw(t, i, simd_w(s, (int)((k >> (2 * i)) & 3))); c->mmx[m.reg & 7][0] = t[0]; c->mmx[m.reg & 7][1] = t[1]; }
        else if (pf == PF_66) { d = c->xmm[m.reg]; for (i = 0; i < 4; i++) d[i] = s[(k >> (2 * i)) & 3]; }
        else { uint32_t t[4]; int base = pf == PF_F3 ? 4 : 0; for (i = 0; i < 4; i++) t[i] = s[i];
            for (i = 0; i < 4; i++) simd_setw(t, base + i, simd_w(s, base + (int)((k >> (2 * i)) & 3)));
            for (i = 0; i < 4; i++) c->xmm[m.reg][i] = t[i]; }
        return 1; }
    case 0xC6: decode_modrm(c, p, &m); {                                                   /* shufps / shufpd */
        uint32_t k, t[4];
        simd_src(c, &m, 1, 16, s); k = fetch8(c); d = c->xmm[m.reg];
        if (pf == PF_66) { int a = k & 1, b = (k >> 1) & 1; t[0] = d[2 * a]; t[1] = d[2 * a + 1]; t[2] = s[2 * b]; t[3] = s[2 * b + 1]; }
        else { t[0] = d[k & 3]; t[1] = d[(k >> 2) & 3]; t[2] = s[(k >> 4) & 3]; t[3] = s[(k >> 6) & 3]; }
        for (i = 0; i < 4; i++) d[i] = t[i];
        return 1; }
    case 0x71: case 0x72: case 0x73: decode_modrm(c, p, &m); {                             /* shift by immediate */
        uint32_t k = fetch8(c);
        int x = pf == PF_66, n = x ? 4 : 2;
        if (!m.isreg) FAULT(c, X86_FAULT_UD, c->cur_eip, "SIMD shift group with memory");
        d = x ? c->xmm[m.rm] : c->mmx[m.rm & 7];
        if (op == 0x73 && x && (m.reg == 3 || m.reg == 7)) { simd_bshift(d, k, m.reg == 7); return 1; }
        if (m.reg != 2 && m.reg != 6 && !(m.reg == 4 && op != 0x73)) FAULT(c, X86_FAULT_UD, c->cur_eip, "SIMD shift group");
        simd_shift(d, n, m.reg == 2 ? 0 : m.reg == 4 ? 1 : 2, op == 0x71 ? 16 : op == 0x72 ? 32 : 64, k);
        return 1; }
    case 0xD1: case 0xD2: case 0xD3: case 0xE1: case 0xE2: case 0xF1: case 0xF2: case 0xF3: {
        int x = pf == PF_66;
        uint64_t cnt;
        decode_modrm(c, p, &m); simd_src(c, &m, x, x ? 16 : 8, s);
        cnt = simd_q(s, 0);
        d = x ? c->xmm[m.reg] : c->mmx[m.reg & 7];
        simd_shift(d, x ? 4 : 2, op < 0xE0 ? 0 : op < 0xF0 ? 1 : 2, (op & 3) == 1 ? 16 : (op & 3) == 2 ? 32 : 64, cnt);
        return 1; }
    case 0x77: c->ftw = 0xFFFF; return 1;                                                  /* emms */
    case 0xAE: decode_modrm(c, p, &m);
        if (m.isreg) { if (m.reg >= 5) return 1; FAULT(c, X86_FAULT_UD, c->cur_eip, "0F AE /r"); }  /* fences */
        switch (m.reg) {
        case 0: simd_fxsave(c, m.addr); return 1;
        case 1: simd_fxrstor(c, m.addr); return 1;
        case 2: c->mxcsr = m_r32(c, m.addr) & 0xFFFFu; return 1;
        case 3: m_w32(c, m.addr, c->mxcsr); return 1;
        case 7: return 1;                                                                  /* clflush */
        }
        FAULT(c, X86_FAULT_UD, c->cur_eip, "0F AE");
    /* ---------------------------------------------------- floating point */
    case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        unsigned rc = (c->mxcsr >> 13) & 3u;
        int k, o = op == 0x51 ? FOP_SQRT : op == 0x58 ? FOP_ADD : op == 0x59 ? FOP_MUL : op == 0x5C ? FOP_SUB :
                   op == 0x5D ? FOP_MIN : op == 0x5E ? FOP_DIV : FOP_MAX;
        decode_modrm(c, p, &m); d = c->xmm[m.reg];
        switch (pf) {
        case PF_NONE: simd_src(c, &m, 1, 16, s); for (k = 0; k < 4; k++) d[k] = simd_fop(d[k], s[k], o, rc); break;
        case PF_F3: simd_src(c, &m, 1, 4, s); d[0] = simd_fop(d[0], s[0], o, rc); break;
        case PF_66: simd_src(c, &m, 1, 16, s); for (k = 0; k < 2; k++) simd_setq(d, k, simd_dop(simd_q(d, k), simd_q(s, k), o, rc)); break;
        default: simd_src(c, &m, 1, 8, s); simd_setq(d, 0, simd_dop(simd_q(d, 0), simd_q(s, 0), o, rc)); break;
        }
        return 1; }
    case 0x52: case 0x53: decode_modrm(c, p, &m); d = c->xmm[m.reg];
        if (pf == PF_F3) { simd_src(c, &m, 1, 4, s); d[0] = simd_rcp(s[0], op == 0x52); }
        else if (pf == PF_NONE) { simd_src(c, &m, 1, 16, s); for (i = 0; i < 4; i++) d[i] = simd_rcp(s[i], op == 0x52); }
        else FAULT(c, X86_FAULT_UD, c->cur_eip, "rcp/rsqrt prefix");
        return 1;
    case 0x54: case 0x55: case 0x56: case 0x57: decode_modrm(c, p, &m); simd_src(c, &m, 1, 16, s); d = c->xmm[m.reg];
        for (i = 0; i < 4; i++) d[i] = op == 0x54 ? d[i] & s[i] : op == 0x55 ? ~d[i] & s[i] : op == 0x56 ? d[i] | s[i] : d[i] ^ s[i];
        return 1;
    case 0x7C: case 0x7D: case 0xD0: decode_modrm(c, p, &m); simd_src(c, &m, 1, 16, s); d = c->xmm[m.reg]; {   /* hadd/hsub/addsub */
        int sub = op == 0x7D;
        unsigned rc = (c->mxcsr >> 13) & 3u;
        if (pf == PF_66) {
            uint64_t a0 = simd_q(d, 0), a1 = simd_q(d, 1), b0 = simd_q(s, 0), b1 = simd_q(s, 1), r0, r1;
            if (op == 0xD0) { r0 = simd_dop(a0, b0, FOP_SUB, rc); r1 = simd_dop(a1, b1, FOP_ADD, rc); }
            else { r0 = simd_dop(a0, a1, sub ? FOP_SUB : FOP_ADD, rc); r1 = simd_dop(b0, b1, sub ? FOP_SUB : FOP_ADD, rc); }
            simd_setq(d, 0, r0); simd_setq(d, 1, r1);
        } else if (pf == PF_F2) {
            uint32_t r[4];
            if (op == 0xD0) for (i = 0; i < 4; i++) r[i] = simd_fop(d[i], s[i], (i & 1) ? FOP_ADD : FOP_SUB, rc);
            else { int o = sub ? FOP_SUB : FOP_ADD; r[0] = simd_fop(d[0], d[1], o, rc); r[1] = simd_fop(d[2], d[3], o, rc); r[2] = simd_fop(s[0], s[1], o, rc); r[3] = simd_fop(s[2], s[3], o, rc); }
            for (i = 0; i < 4; i++) d[i] = r[i];
        } else FAULT(c, X86_FAULT_UD, c->cur_eip, "hadd/addsub prefix");
        return 1; }
    case 0xC2: decode_modrm(c, p, &m); {                                                   /* cmpps/ss/pd/sd */
        int bytes = pf == PF_F3 ? 4 : pf == PF_F2 ? 8 : 16, k, pred;
        simd_src(c, &m, 1, bytes, s); pred = fetch8(c) & 7; d = c->xmm[m.reg];
        if (pf == PF_NONE || pf == PF_F3) {
            for (k = 0; k < (pf == PF_F3 ? 1 : 4); k++)
                d[k] = simd_fcmp(simd_u2f(d[k]), simd_u2f(s[k]), SIMD_F_NAN(d[k]) || SIMD_F_NAN(s[k]), pred) ? 0xFFFFFFFFu : 0;
        } else {
            for (k = 0; k < (pf == PF_F2 ? 1 : 2); k++) {
                uint64_t a = simd_q(d, k), b = simd_q(s, k);
                simd_setq(d, k, simd_fcmp(simd_u2d(a), simd_u2d(b), SIMD_D_NAN(a) || SIMD_D_NAN(b), pred) ? ~0ull : 0);
            }
        }
        return 1; }
    case 0x2E: case 0x2F: decode_modrm(c, p, &m);                                          /* (u)comiss / (u)comisd */
        if (pf == PF_66) { uint64_t a = simd_q(c->xmm[m.reg], 0), b; simd_src(c, &m, 1, 8, s); b = simd_q(s, 0);
            if (SIMD_D_NAN(a) || SIMD_D_NAN(b)) set_arith(c, X86_ARITH, X86_ZF | X86_PF | X86_CF);
            else fcomi(c, simd_u2d(a), simd_u2d(b)); }
        else { uint32_t a = c->xmm[m.reg][0]; simd_src(c, &m, 1, 4, s);
            if (SIMD_F_NAN(a) || SIMD_F_NAN(s[0])) set_arith(c, X86_ARITH, X86_ZF | X86_PF | X86_CF);
            else fcomi(c, simd_u2f(a), simd_u2f(s[0])); }
        return 1;
    /* ---------------------------------------------------- conversions */
    case 0x2A: decode_modrm(c, p, &m); d = c->xmm[m.reg];
        if (pf == PF_F3 || pf == PF_F2) {
            int32_t v = (int32_t)(m.isreg ? c->r[m.rm] : m_r32(c, m.addr));
            if (pf == PF_F3) d[0] = simd_d2f(c, (double)v); else simd_setq(d, 0, simd_d2u((double)v));
        } else {
            simd_src(c, &m, 0, 8, s);                                                      /* mm/m64 */
            if (pf == PF_66) { simd_setq(d, 0, simd_d2u((double)(int32_t)s[0])); simd_setq(d, 1, simd_d2u((double)(int32_t)s[1])); }
            else { d[0] = simd_d2f(c, (double)(int32_t)s[0]); d[1] = simd_d2f(c, (double)(int32_t)s[1]); }
        }
        return 1;
    case 0x2C: case 0x2D: decode_modrm(c, p, &m); {
        int tr = op == 0x2C;
        if (pf == PF_F3) { simd_src(c, &m, 1, 4, s); c->r[m.reg] = simd_f2i32(c, s[0], tr); }
        else if (pf == PF_F2) { uint64_t v; simd_src(c, &m, 1, 8, s); v = simd_q(s, 0); c->r[m.reg] = SIMD_D_NAN(v) ? 0x80000000u : simd_d2i32(c, simd_u2d(v), tr); }
        else if (pf == PF_66) { uint32_t r0, r1; uint64_t v0, v1; simd_src(c, &m, 1, 16, s); v0 = simd_q(s, 0); v1 = simd_q(s, 1);
            r0 = SIMD_D_NAN(v0) ? 0x80000000u : simd_d2i32(c, simd_u2d(v0), tr); r1 = SIMD_D_NAN(v1) ? 0x80000000u : simd_d2i32(c, simd_u2d(v1), tr);
            c->mmx[m.reg & 7][0] = r0; c->mmx[m.reg & 7][1] = r1; }
        else { simd_src(c, &m, 1, 8, s); c->mmx[m.reg & 7][0] = simd_f2i32(c, s[0], tr); c->mmx[m.reg & 7][1] = simd_f2i32(c, s[1], tr); }
        return 1; }
    case 0x5A: decode_modrm(c, p, &m); d = c->xmm[m.reg];
        switch (pf) {
        case PF_NONE: simd_src(c, &m, 1, 8, s); { uint64_t a = simd_fd(s[0]), b = simd_fd(s[1]); simd_setq(d, 0, a); simd_setq(d, 1, b); } break;
        case PF_66: simd_src(c, &m, 1, 16, s); d[0] = simd_df(c, simd_q(s, 0)); d[1] = simd_df(c, simd_q(s, 1)); d[2] = d[3] = 0; break;
        case PF_F3: simd_src(c, &m, 1, 4, s); simd_setq(d, 0, simd_fd(s[0])); break;
        default: simd_src(c, &m, 1, 8, s); d[0] = simd_df(c, simd_q(s, 0)); break;
        }
        return 1;
    case 0x5B: decode_modrm(c, p, &m); simd_src(c, &m, 1, 16, s); d = c->xmm[m.reg];
        if (pf == PF_NONE) for (i = 0; i < 4; i++) d[i] = simd_d2f(c, (double)(int32_t)s[i]);
        else if (pf == PF_66 || pf == PF_F3) for (i = 0; i < 4; i++) d[i] = simd_f2i32(c, s[i], pf == PF_F3);
        else FAULT(c, X86_FAULT_UD, c->cur_eip, "0F 5B prefix");
        return 1;
    case 0xE6: decode_modrm(c, p, &m); d = c->xmm[m.reg];
        if (pf == PF_F3) { simd_src(c, &m, 1, 8, s); { uint64_t a = simd_d2u((double)(int32_t)s[0]), b = simd_d2u((double)(int32_t)s[1]); simd_setq(d, 0, a); simd_setq(d, 1, b); } }
        else if (pf == PF_66 || pf == PF_F2) { uint64_t v0, v1; simd_src(c, &m, 1, 16, s); v0 = simd_q(s, 0); v1 = simd_q(s, 1);
            d[0] = SIMD_D_NAN(v0) ? 0x80000000u : simd_d2i32(c, simd_u2d(v0), pf == PF_66);
            d[1] = SIMD_D_NAN(v1) ? 0x80000000u : simd_d2i32(c, simd_u2d(v1), pf == PF_66); d[2] = d[3] = 0; }
        else FAULT(c, X86_FAULT_UD, c->cur_eip, "0F E6 prefix");
        return 1;
    /* ---------------------------------------------------- three-byte maps */
    case 0x38: {
        uint8_t o2 = fetch8(c);
        int x = pf == PF_66;
        if (pf == PF_F2 || pf == PF_F3) FAULT(c, X86_FAULT_UD, c->cur_eip, "0F 38 with F2/F3 (SSE4.2/MOVBE not provided)");
        decode_modrm(c, p, &m); simd_src(c, &m, x, x ? 16 : 8, s);
        simd_ssse3(c, o2, x ? c->xmm[m.reg] : c->mmx[m.reg & 7], s, x ? 4 : 2);
        return 1; }
    case 0x3A: {
        uint8_t o2 = fetch8(c);
        int x = pf == PF_66, nb = x ? 16 : 8;
        uint32_t k, t[8];
        if (o2 != 0x0F) FAULT(c, X86_FAULT_UD, c->cur_eip, "0F 3A opcode (SSE4.1 not provided)");
        decode_modrm(c, p, &m); simd_src(c, &m, x, nb, s); k = fetch8(c);
        d = x ? c->xmm[m.reg] : c->mmx[m.reg & 7];
        /* palignr: (dest:src) >> k bytes */
        for (i = 0; i < nb / 4; i++) { t[i] = s[i]; t[nb / 4 + i] = d[i]; }
        for (i = 0; i < nb; i++) { unsigned b = (unsigned)i + k; simd_setb(d, i, b < (unsigned)(2 * nb) ? simd_b(t, (int)b) : 0); }
        return 1; }
    default:
        if ((op >= 0x60 && op <= 0x6D) || (op >= 0x74 && op <= 0x76) || (op >= 0xD4 && op <= 0xFE)) {
            int x = pf == PF_66;
            if (!x && (op == 0x6C || op == 0x6D || pf != PF_NONE)) return 0;
            decode_modrm(c, p, &m);
            /* MMX punpckl* read 32 bits of memory */
            simd_src(c, &m, x, x ? 16 : (op >= 0x60 && op <= 0x62) ? 4 : 8, s);
            simd_int_op(c, op, x ? c->xmm[m.reg] : c->mmx[m.reg & 7], s, x ? 4 : 2);
            return 1;
        }
        return 0;
    }
}
