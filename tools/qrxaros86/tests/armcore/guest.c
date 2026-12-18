/*
 * The guest side of the qrxarmcore test: plain C functions compiled twice, for ARM (linked into the
 * image the interpreter runs) and for the host (the reference). Under __arm__ a few functions use
 * inline assembly for instructions compilers seldom emit; the #else branch is the C reference.
 * Only fixed-width types: char signedness and long size differ between the two.
 */
#include <stdint.h>
#include <stdarg.h>

#define T __attribute__((noinline, used))

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;

/* ------------------------------------------------------------- integers */
T u32 t_arith(u32 a, u32 b, u32 c)
{
    u32 r = a + b * 3u - c;
    r ^= (a << (b & 31)) | (c >> (a & 31));
    r += (u32)((s32)b >> (c & 31));
    r += (a >> 7 | a << 25);                                          /* ROR */
    r -= (b & ~c) | (a & 0xFF00FF00u);
    r += (s32)a < (s32)b ? 17u : 0x1234u;
    r += a < c ? r * 5 : ~r;
    r += (s32)a > 0 ? (u32)-(s32)a : a;
    r ^= ~b;
    r += (u32)((s32)c / 8) + (c % 32u);
    r += (a == b) + (a != c) * 2 + ((s32)b >= (s32)c) * 4 + (b <= c) * 8;
    return r;
}

T u64 t_add64(u64 a, u64 b)
{
    u64 r = a + b;
    r ^= a - (b << 3);
    r += (s64)a < (s64)b ? a >> 13 : (u64)((s64)b >> 7);
    r += a > b ? 1 : 2;
    return r;
}

T u64 t_shift64(u64 a, u32 n)
{
    n &= 63;
    return (a << n) ^ (a >> (63 - n)) ^ (u64)((s64)a >> (n / 2));
}

T s32 t_sdiv(s32 a, s32 b) { return a / b + (a % b) * 1000; }
T u32 t_udiv(u32 a, u32 b) { return a / b + (a % b) * 7u; }

T u64 t_mul64(u32 a, u32 b, u32 c, u32 d)
{
    u64 r = (u64)a * b;
    r += (u64)((s64)(s32)c * (s32)d);
    r ^= (u64)a * b + (u64)c;                                        /* UMLAL */
    r += (u32)(a * b + c);                                            /* MLA */
    r += (u32)(d - a * c);                                            /* MLS on v7 */
    r += (u64)(((s64)(s32)a * (s32)b) >> 32);                         /* SMMUL-able */
    return r;
}

T u64 t_div64(u64 a, u64 b) { return (a / b) ^ ((a % b) << 1); }
T s64 t_sdiv64(s64 a, s64 b) { return (a / b) * 3 + (a % b); }

/* bitfields */
struct bf { u32 a : 3, b : 7, c : 12, d : 10; };
struct sbf { s32 a : 5, b : 9, c : 18; };
T u32 t_bitfield(u32 x, u32 y)
{
    volatile struct bf f;
    volatile struct sbf s;
    u32 r;
    f.a = x; f.b = y >> 3; f.c = x ^ y; f.d = y * 7;
    s.a = (s32)x; s.b = (s32)(y >> 5); s.c = (s32)(x * 3);
    r = f.a + f.b * 3 + f.c * 5 + f.d * 11;
    r += (u32)(s.a * 13 + s.b * 17 + s.c);
    r += (x >> 5) & 0x3FF;                                            /* UBFX */
    r += (u32)(((s32)(x << 4)) >> 20);                                /* SBFX */
    r ^= (x & ~0xFF0u) | ((y << 4) & 0xFF0u);                        /* BFI */
    return r;
}

/* byte and halfword loads with sign extension */
static volatile signed char g_sb[8] = { -1, 2, -128, 127, -5, 6, -7, 8 };
static volatile unsigned char g_ub[8] = { 255, 2, 128, 127, 251, 6, 249, 8 };
static volatile int16_t g_sh[4] = { -1, 32767, -32768, 1234 };
static volatile uint16_t g_uh[4] = { 65535, 32767, 32768, 1234 };
T s32 t_bytes(u32 k)
{
    s32 r = 0;
    u32 i;
    for (i = 0; i < 8; i++) {
        r = r * 3 + g_sb[(i + k) & 7] + g_ub[(i * 3 + k) & 7];
        r += g_sh[(i + k) & 3] - g_uh[(i ^ k) & 3];
    }
    g_sb[k & 7] = (signed char)r;
    g_sh[k & 3] = (int16_t)(r >> 3);
    r += g_sb[k & 7] + g_sh[k & 3];
    return r;
}

/* struct copy (LDM/STM, memcpy) */
struct big { u32 v[13]; uint16_t h; unsigned char c; };
static struct big g_big;
static struct big mkbig(u32 s)
{
    struct big b;
    u32 i;
    for (i = 0; i < 13; i++) b.v[i] = s * (i + 1) ^ (s >> i);
    b.h = (uint16_t)s; b.c = (unsigned char)(s >> 8);
    return b;
}
T u32 t_struct(u32 s)
{
    struct big a = mkbig(s), b;
    u32 r = 0, i;
    g_big = a;
    b = g_big;
    b.v[3] += 7;
    a = b;
    for (i = 0; i < 13; i++) r = r * 31 + a.v[i];
    return r + a.h + a.c;
}

/* recursion */
T u32 t_fib(u32 n) { return n < 2 ? n : t_fib(n - 1) + t_fib(n - 2); }
static u32 ack(u32 m, u32 n) { return m == 0 ? n + 1 : n == 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)); }
T u32 t_ack(u32 m, u32 n) { return ack(m, n); }

/* switch tables */
T s32 t_switch(s32 x)
{
    switch (x) {
    case 0: return 11;
    case 1: return 23;
    case 2: return -5;
    case 3: return 99;
    case 4: return x * 7;
    case 5: return 1234;
    case 6: return -77;
    case 7: return 8;
    case 8: return 0x10000;
    case 9: return 31337;
    case 10: return x + 1000;
    case 11: return -1;
    case 13: return 13013;
    default: return x * 2 + 1;
    }
}
T u32 t_switch2(u32 k, u32 x)
{
    switch (k) {
    case 0: x = x * 3 + 1; break;
    case 1: x ^= x >> 3; break;
    case 2: x = t_fib(x & 7); break;
    case 3: x = x << 5 | x >> 27; break;
    case 4: x -= 12345; break;
    case 5: x = ~x; break;
    case 6: x = x / 7 + t_fib(x & 3); break;
    case 7: x = (u32)t_switch((s32)(x & 15)); break;
    case 8: x |= 0x80000000u; break;
    case 9: x = x * x - 3; break;
    case 10: x = t_ack(1, x & 3); break;
    default: x = 0;
    }
    return x + k;
}
T s32 t_switch_sum(s32 n)
{
    s32 r = 0, i;
    for (i = -2; i < n; i++) r = r * 3 + t_switch(i);
    return r;
}

/* varargs */
static double va_sum(int n, ...)
{
    va_list ap;
    double r = 0;
    int i;
    va_start(ap, n);
    for (i = 0; i < n; i++) {
        if (i % 3 == 1) r += va_arg(ap, double);
        else if (i % 3 == 2) r += (double)va_arg(ap, s64);
        else r += va_arg(ap, int);
    }
    va_end(ap);
    return r;
}
T u32 t_varargs(s32 a)
{
    double d = va_sum(8, a, 2.5, (s64)a * 1000000007LL, -a, 0.25 * a, (s64)-3, 7, 1e3);
    u64 b;
    __builtin_memcpy(&b, &d, 8);
    return (u32)b ^ (u32)(b >> 32);
}

/* floating point */
T float t_fops(float a, float b)
{
    float r = a * b + a / b - (a - b);
    r = r * 0.5f + __builtin_fabsf(b) - -a;
    if (a < b) r += 1.0f;
    if (a >= b) r -= 2.0f;
    if (r == a) r = 0;
    return __builtin_sqrtf(__builtin_fabsf(r)) + r * a;
}
T double t_dops(double a, double b)
{
    double r = a * b + a / b - (a - b);
    r = r * 0.5 + __builtin_fabs(b) - -a;
    if (a < b) r += 1.0;
    if (a > b) r -= 2.0;
    if (a <= b) r *= 1.5;
    if (r != a) r += 0.125;
    return __builtin_sqrt(__builtin_fabs(r)) + r * a - 3.75;
}
T double t_poly(double x, s32 n)
{
    double r = 0, p = 1;
    s32 i;
    for (i = 0; i < n; i++) { r += p / (i + 1); p *= -x; }
    return r;
}
T u32 t_fcmp(double a, double b)
{
    u32 r = 0;
    r |= (a < b) << 0; r |= (a <= b) << 1; r |= (a > b) << 2; r |= (a >= b) << 3;
    r |= (a == b) << 4; r |= (a != b) << 5; r |= (!(a < b)) << 6; r |= (!(a >= b)) << 7;
    r |= ((float)a < (float)b) << 8; r |= ((float)a == (float)b) << 9; r |= ((float)a > 0.0f) << 10;
    r |= (a == 0.0) << 11; r |= (a < 0.0) << 12;
    return r;
}
T s32 t_d2i(double d) { return (s32)d; }
T u32 t_d2u(double d) { return (u32)d; }
T s32 t_f2i(float f) { return (s32)f; }
T u32 t_f2u(float f) { return (u32)f; }
T double t_i2d(s32 i) { return (double)i; }
T double t_u2d(u32 i) { return (double)i; }
T float t_i2f(s32 i) { return (float)i; }
T float t_u2f(u32 i) { return (float)i; }
T double t_f2d(float f) { return (double)f; }
T float t_d2f(double d) { return (float)d; }
T double t_fmix(float a, double b, s32 c)
{
    float f = a * (float)c;
    double d = b * (double)f + (double)(a / 3.0f);
    return d - (double)(s32)(d * 0.5) + (double)(float)d;
}
T double t_consts(double x) { return x * 2.0 + 0.5 - 1.25 * x + x / 10.0 - 31.0 + 0.125f; }
static double darr[16];
static float farr[16];
T double t_farray(s32 n)
{
    double r = 0;
    s32 i;
    for (i = 0; i < 16; i++) { darr[i] = i * 1.5 - n; farr[i] = (float)(i * i) / 7.0f; }
    for (i = 0; i < 16; i++) r = r * 0.75 + darr[(i * 5) & 15] * farr[(i + n) & 15];
    return r;
}
/* many live FP registers: VPUSH/VPOP, VLDM/VSTM, d16..d31 on VFPv3-D32 */
T double t_fregs(double a)
{
    double v0 = a, v1 = a * 2, v2 = a * 3, v3 = a + 1, v4 = a - 1, v5 = a * a, v6 = a / 7, v7 = a + 0.5;
    double v8 = a * 1.25, v9 = a - 2, v10 = a * 9, v11 = 1 / (a + 3), v12 = a * a * a, v13 = a + 11, v14 = a * 0.1, v15 = a - 0.3;
    double v16 = t_poly(a * 0.01, 5);
    return v0 + v1 * v2 - v3 * v4 + v5 / (v6 + 1) - v7 * v8 + v9 * v10 - v11 + v12 * v13 - v14 * v15 + v16;
}

/* strings, qsort */
static u32 my_strlen(const char *s) { const char *p = s; while (*p) p++; return (u32)(p - s); }
static s32 my_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (s32)(unsigned char)*a - (s32)(unsigned char)*b;
}
static char *my_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++) != 0) continue; return r; }
static void my_qsort(void *base, u32 n, u32 sz, s32 (*cmp)(const void *, const void *))
{
    unsigned char *b = (unsigned char *)base, tmp[64];
    u32 i, j, k;
    if (n < 2) return;
    for (i = 1; i < n; i++) {                                         /* insertion sort, byte copies */
        for (k = 0; k < sz; k++) tmp[k] = b[i * sz + k];
        j = i;
        while (j > 0 && cmp(b + (j - 1) * sz, tmp) > 0) {
            for (k = 0; k < sz; k++) b[j * sz + k] = b[(j - 1) * sz + k];
            j--;
        }
        for (k = 0; k < sz; k++) b[j * sz + k] = tmp[k];
    }
}
static void my_qsort2(s32 *a, s32 lo, s32 hi)
{
    s32 i = lo, j = hi, p = a[(lo + hi) / 2], t;
    while (i <= j) {
        while (a[i] < p) i++;
        while (a[j] > p) j--;
        if (i <= j) { t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
    }
    if (lo < j) my_qsort2(a, lo, j);
    if (i < hi) my_qsort2(a, i, hi);
}
static s32 cmp_str(const void *a, const void *b) { return my_strcmp((const char *)a, (const char *)b); }
static s32 cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
T u32 t_strings(u32 seed)
{
    static const char *words[] = { "pear", "apple", "fig", "banana", "kiwi", "Zebra", "apricot", "", "grape", "\xE9t\xE9" };
    char buf[10][16];
    double dv[12];
    s32 iv[40];
    u32 r = 0, i, x = seed;
    for (i = 0; i < 10; i++) my_strcpy(buf[i], words[(i + seed) % 10]);
    my_qsort(buf, 10, 16, cmp_str);
    for (i = 0; i < 10; i++) r = r * 33 + my_strlen(buf[i]) + (unsigned char)buf[i][0];
    for (i = 0; i < 12; i++) { x = x * 1103515245u + 12345u; dv[i] = (double)(s32)x / 1000.0; }
    my_qsort(dv, 12, sizeof(double), cmp_dbl);
    for (i = 0; i < 12; i++) r = r * 7 + (u32)(s32)dv[i];
    for (i = 0; i < 40; i++) { x = x * 69069u + 1; iv[i] = (s32)(x >> 8) - 0x400000; }
    my_qsort2(iv, 0, 39);
    for (i = 0; i < 40; i++) r = r * 5 + (u32)iv[i];
    return r;
}

/* atomics (LDREX/STREX) */
static volatile u32 g_atom;
T u32 t_atomic(u32 n)
{
    u32 i, r = 0;
    g_atom = 5;
    for (i = 0; i < n; i++) r += __atomic_fetch_add(&g_atom, i, __ATOMIC_SEQ_CST);
    r += __atomic_exchange_n(&g_atom, 77u, __ATOMIC_SEQ_CST);
    {
        u32 exp = 77;
        r += __atomic_compare_exchange_n(&g_atom, &exp, 99u, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ? 1000 : 0;
    }
    return r + g_atom;
}

/* SVC: the host hook returns r0 * 3 + 1 */
T u32 t_svc(u32 x)
{
#ifdef __arm__
    register u32 r0 __asm__("r0") = x;
    __asm__ volatile("svc #0x42" : "+r"(r0) : : "memory");
    return r0 + 5;
#else
    return x * 3 + 1 + 5;
#endif
}

/* ------------------------------------------- media instructions via asm */
#ifdef __arm__
#define ASM2(insn, a, b) ({ u32 _r; __asm__ volatile(insn " %0, %1, %2" : "=r"(_r) : "r"(a), "r"(b)); _r; })
#define ASM1(insn, a) ({ u32 _r; __asm__ volatile(insn " %0, %1" : "=r"(_r) : "r"(a)); _r; })
#endif
__attribute__((unused)) static u32 sat_s(s64 v, int bits, int *q) { s64 mx = ((s64)1 << (bits - 1)) - 1; if (v > mx) { *q = 1; return (u32)mx; } if (v < -mx - 1) { *q = 1; return (u32)(-mx - 1); } return (u32)v; }
__attribute__((unused)) static u32 sat_u(s64 v, int bits, int *q) { s64 mx = ((s64)1 << bits) - 1; if (v > mx) { *q = 1; return (u32)mx; } if (v < 0) { *q = 1; return 0; } return (u32)v; }

T u32 t_media1(u32 a, u32 b)
{
    u32 r = 0;
#ifdef __arm__
    u32 q;
    r += ASM2("qadd", a, b);
    r ^= ASM2("qsub", a, b);
    r += ASM2("qdadd", a, b);
    r ^= ASM2("qdsub", a, b);
    r += ASM1("clz", a) + ASM1("rev", b) + ASM1("rev16", a) + ASM1("revsh", b);
    { u32 x; __asm__ volatile("ssat %0, #9, %1, lsl #3" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("usat %0, #7, %1, asr #2" : "=r"(x) : "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("ssat16 %0, #6, %1" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("usat16 %0, #5, %1" : "=r"(x) : "r"(b)); r += x * 3; }
    { u32 x; __asm__ volatile("uxtb %0, %1, ror #8" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("sxtb %0, %1, ror #16" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("uxth %0, %1, ror #24" : "=r"(x) : "r"(b)); r += x; }
    { u32 x; __asm__ volatile("sxth %0, %1" : "=r"(x) : "r"(b)); r += x; }
    { u32 x; __asm__ volatile("uxtab %0, %1, %2, ror #8" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("sxtah %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("uxtb16 %0, %1" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("sxtab16 %0, %1, %2, ror #8" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("pkhbt %0, %1, %2, lsl #4" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("pkhtb %0, %1, %2, asr #12" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("pkhtb %0, %1, %2, asr #32" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    __asm__ volatile("mrs %0, apsr" : "=r"(q));
    r += (q >> 27) & 1;
    __asm__ volatile("msr APSR_nzcvq, %0" : : "r"(0));
#else
    int q = 0, z = 0;
    s32 sa = (s32)a, sb = (s32)b;
    r += sat_s((s64)sa + sb, 32, &q);
    r ^= sat_s((s64)sa - sb, 32, &q);
    r += sat_s((s64)sa + (s32)sat_s(2 * (s64)sb, 32, &q), 32, &q);
    r ^= sat_s((s64)sa - (s32)sat_s(2 * (s64)sb, 32, &q), 32, &q);
    {
        u32 c = 0, x = a;
        if (!x) c = 32; else while (!(x & 0x80000000u)) { x <<= 1; c++; }
        r += c + (b >> 24 | (b >> 8 & 0xFF00) | (b << 8 & 0xFF0000) | b << 24) + ((a >> 8 & 0x00FF00FF) | (a << 8 & 0xFF00FF00)) +
             (u32)(int16_t)((b & 0xFF) << 8 | (b >> 8 & 0xFF));
    }
    r += sat_s((s64)(s32)(a << 3), 9, &q);
    r ^= sat_u((s64)((s32)b >> 2), 7, &q);
    r += (sat_s((int16_t)a, 6, &q) & 0xFFFF) | sat_s((int16_t)(a >> 16), 6, &q) << 16;
    r += ((sat_u((int16_t)b, 5, &q) & 0xFFFF) | sat_u((int16_t)(b >> 16), 5, &q) << 16) * 3;
    r += (a >> 8) & 0xFF;
    r += (u32)(signed char)(a >> 16);
    r += (b >> 24 | b << 8) & 0xFFFF;
    r += (u32)(int16_t)b;
    r ^= a + ((b >> 8) & 0xFF);
    r += a + (u32)(int16_t)b;
    r += a & 0x00FF00FF;
    {
        u32 v = b >> 8 | b << 24;
        r += ((a + (u32)(signed char)v) & 0xFFFF) | (((a >> 16) + (u32)(signed char)(v >> 16)) << 16);
    }
    r += (a & 0xFFFF) | ((b << 4) & 0xFFFF0000u);
    r ^= (a & 0xFFFF0000u) | (((u32)((s32)b >> 12)) & 0xFFFF);
    r += (a & 0xFFFF0000u) | (((u32)((s32)b >> 31)) & 0xFFFF);
    r += (u32)q;
    (void)z;
#endif
    return r;
}

T u32 t_media2(u32 a, u32 b, u32 c)
{
    u32 r = 0;
#ifdef __arm__
    u32 q;
    { u32 x; __asm__ volatile("smulbb %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("smultb %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("smlabt %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 x; __asm__ volatile("smlatt %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 x; __asm__ volatile("smulwb %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("smlawt %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 lo = c, hi = a; __asm__ volatile("smlalbt %0, %1, %2, %3" : "+r"(lo), "+r"(hi) : "r"(a), "r"(b)); r += lo ^ hi; }
    { u32 x; __asm__ volatile("smmul %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("smmulr %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("smmla %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 x; __asm__ volatile("smmlsr %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 x; __asm__ volatile("smuad %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("smusdx %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("smlad %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 x; __asm__ volatile("smlsdx %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    { u32 lo = c, hi = b; __asm__ volatile("smlald %0, %1, %2, %3" : "+r"(lo), "+r"(hi) : "r"(a), "r"(b)); r += lo * 3 + hi; }
    { u32 lo = c, hi = b; __asm__ volatile("smlsldx %0, %1, %2, %3" : "+r"(lo), "+r"(hi) : "r"(a), "r"(b)); r ^= lo + hi * 5; }
    { u32 lo = c, hi = b; __asm__ volatile("umaal %0, %1, %2, %3" : "+r"(lo), "+r"(hi) : "r"(a), "r"(b)); r += lo + hi * 7; }
    { u32 x; __asm__ volatile("usada8 %0, %1, %2, %3" : "=r"(x) : "r"(a), "r"(b), "r"(c)); r += x; }
    __asm__ volatile("mrs %0, apsr" : "=r"(q));
    r += (q >> 27) & 1;
    __asm__ volatile("msr APSR_nzcvq, %0" : : "r"(0));
#else
    int q = 0;
    s32 al = (int16_t)a, ah = (int16_t)(a >> 16), bl = (int16_t)b, bh = (int16_t)(b >> 16);
    s64 t;
    r += (u32)(al * bl);
    r ^= (u32)(ah * bl);
    t = (s64)(al * bh) + (s32)c; if (t != (s32)t) q = 1; r += (u32)t;
    t = (s64)(ah * bh) + (s32)c; if (t != (s32)t) q = 1; r += (u32)t;
    r ^= (u32)(((s64)(s32)a * bl) >> 16);
    t = (((s64)(s32)a * bh) >> 16) + (s32)c; if (t != (s32)t) q = 1; r += (u32)t;
    { u64 acc = ((u64)a << 32 | c) + (u64)(s64)(al * bh); r += (u32)acc ^ (u32)(acc >> 32); }
    { s64 p = (s64)(s32)a * (s32)b;
      r += (u32)((u64)p >> 32);
      r ^= (u32)(((u64)p + 0x80000000u) >> 32);
      r += (u32)((((u64)c << 32) + (u64)p) >> 32);
      r += (u32)((((u64)c << 32) - (u64)p + 0x80000000u) >> 32); }
    t = (s64)al * bl + (s64)ah * bh; if (t != (s32)t) q = 1; r += (u32)t;
    r ^= (u32)((s64)al * bh - (s64)ah * bl);
    t = (s64)al * bl + (s64)ah * bh + (s32)c; if (t != (s32)t) q = 1; r += (u32)t;
    t = (s64)al * bh - (s64)ah * bl + (s32)c; if (t != (s32)t) q = 1; r += (u32)t;
    { u64 acc = ((u64)b << 32 | c) + (u64)((s64)al * bl + (s64)ah * bh); r += (u32)acc * 3 + (u32)(acc >> 32); }
    { u64 acc = ((u64)b << 32 | c) + (u64)((s64)al * bh - (s64)ah * bl); r ^= (u32)acc + (u32)(acc >> 32) * 5; }
    { u64 w = (u64)a * b + c + b; r += (u32)w + (u32)(w >> 32) * 7; }
    { u32 s = c, i; for (i = 0; i < 4; i++) { s32 d = (s32)(a >> (8 * i) & 0xFF) - (s32)(b >> (8 * i) & 0xFF); s += (u32)(d < 0 ? -d : d); } r += s; }
    r += (u32)q;
#endif
    return r;
}

/* parallel add/subtract with GE and SEL, RBIT, bitfield asm */
T u32 t_media3(u32 a, u32 b)
{
    u32 r = 0;
#ifdef __arm__
    { u32 x, y; __asm__ volatile("uadd8 %0, %2, %3\n\tsel %1, %2, %3" : "=&r"(x), "=r"(y) : "r"(a), "r"(b)); r += x ^ y; }
    { u32 x, y; __asm__ volatile("ssub16 %0, %2, %3\n\tsel %1, %2, %3" : "=&r"(x), "=r"(y) : "r"(a), "r"(b)); r += x * 3 + y; }
    { u32 x, y; __asm__ volatile("usax %0, %2, %3\n\tsel %1, %2, %3" : "=&r"(x), "=r"(y) : "r"(a), "r"(b)); r ^= x + y; }
    { u32 x; __asm__ volatile("qadd8 %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("uqsub16 %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
    { u32 x; __asm__ volatile("shasx %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r ^= x; }
    { u32 x; __asm__ volatile("uhsub8 %0, %1, %2" : "=r"(x) : "r"(a), "r"(b)); r += x; }
#if __ARM_ARCH >= 7
    r += ASM1("rbit", a);
    { u32 x = b; __asm__ volatile("bfc %0, #4, #9" : "+r"(x)); r += x; }
    { u32 x = b; __asm__ volatile("bfi %0, %1, #31, #1" : "+r"(x) : "r"(a)); r ^= x; }
    { u32 x; __asm__ volatile("sbfx %0, %1, #0, #32" : "=r"(x) : "r"(a)); r += x; }
    { u32 x; __asm__ volatile("ubfx %0, %1, #31, #1" : "=r"(x) : "r"(a)); r += x; }
#else
    r += 0x5EED;
#endif
#else
    unsigned i, ge = 0;
    u32 x = 0, y = 0;
    for (i = 0; i < 4; i++) { u32 s = (a >> 8 * i & 0xFF) + (b >> 8 * i & 0xFF); x |= (s & 0xFF) << 8 * i; if (s >= 256) ge |= 1u << i; }
    for (i = 0; i < 4; i++) y |= ((ge >> i & 1) ? a : b) & (0xFFu << 8 * i);
    r += x ^ y;
    x = y = ge = 0;
    for (i = 0; i < 2; i++) { s32 s = (int16_t)(a >> 16 * i) - (int16_t)(b >> 16 * i); x |= ((u32)s & 0xFFFF) << 16 * i; if (s >= 0) ge |= 3u << 2 * i; }
    for (i = 0; i < 4; i++) y |= ((ge >> i & 1) ? a : b) & (0xFFu << 8 * i);
    r += x * 3 + y;
    x = y = ge = 0;
    { s32 lo = (s32)(a & 0xFFFF) + (s32)(b >> 16), hi = (s32)(a >> 16) - (s32)(b & 0xFFFF);
      x = ((u32)lo & 0xFFFF) | (u32)hi << 16;
      if (lo >= 0x10000) ge |= 3;
      if (hi >= 0) ge |= 12; }
    for (i = 0; i < 4; i++) y |= ((ge >> i & 1) ? a : b) & (0xFFu << 8 * i);
    r ^= x + y;
    { int q = 0; x = 0; for (i = 0; i < 4; i++) x |= (sat_s((signed char)(a >> 8 * i) + (signed char)(b >> 8 * i), 8, &q) & 0xFF) << 8 * i; r += x; }
    { int q = 0; x = 0; for (i = 0; i < 2; i++) x |= (sat_u((s64)(a >> 16 * i & 0xFFFF) - (b >> 16 * i & 0xFFFF), 16, &q) & 0xFFFF) << 16 * i; r += x; }
    { s32 lo = ((s32)(int16_t)a - (int16_t)(b >> 16)) >> 1, hi = ((s32)(int16_t)(a >> 16) + (int16_t)b) >> 1; r ^= ((u32)lo & 0xFFFF) | (u32)hi << 16; }
    x = 0; for (i = 0; i < 4; i++) x |= (((u32)((s32)(a >> 8 * i & 0xFF) - (s32)(b >> 8 * i & 0xFF)) >> 1) & 0xFF) << 8 * i; r += x;
#ifdef V7REF
    { u32 v = 0; for (i = 0; i < 32; i++) v |= (a >> i & 1) << (31 - i); r += v; }
    r += b & ~(0x1FFu << 4);
    r ^= (b & 0x7FFFFFFF) | (a << 31);
    r += a;
    r += a >> 31;
#else
    r += 0x5EED;
#endif
#endif
    return r;
}

/* VFP corners through asm: VCVTR with FPSCR rounding, VNMLA family, VMOV imm, fixed point (v3) */
T u32 t_vfpasm(float a, double b)
{
    u32 r = 0;
#ifdef __arm__
    u32 fp;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fp));
    { float x; __asm__ volatile("vcvtr.s32.f32 %0, %1" : "=t"(x) : "t"(a)); u32 i; __asm__ volatile("vmov %0, %1" : "=r"(i) : "t"(x)); r += i; }
    __asm__ volatile("vmsr fpscr, %0" : : "r"((fp & ~0xC00000u) | 0x400000u));   /* RP */
    { float x; __asm__ volatile("vcvtr.s32.f64 %0, %P1" : "=t"(x) : "w"(b)); u32 i; __asm__ volatile("vmov %0, %1" : "=r"(i) : "t"(x)); r ^= i; }
    __asm__ volatile("vmsr fpscr, %0" : : "r"((fp & ~0xC00000u) | 0x800000u));   /* RM */
    { float x; __asm__ volatile("vcvtr.u32.f32 %0, %1" : "=t"(x) : "t"(a)); u32 i; __asm__ volatile("vmov %0, %1" : "=r"(i) : "t"(x)); r += i * 3; }
    __asm__ volatile("vmsr fpscr, %0" : : "r"(fp));
    { double d = b; __asm__ volatile("vnmla.f64 %P0, %P1, %P2" : "+w"(d) : "w"(b), "w"(1.5)); r += (u32)(s32)d; }
    { double d = b; __asm__ volatile("vnmls.f64 %P0, %P1, %P2" : "+w"(d) : "w"(b), "w"(0.5)); r ^= (u32)(s32)(d * 16); }
    { float d = a; __asm__ volatile("vmls.f32 %0, %1, %2" : "+t"(d) : "t"(a), "t"(2.0f)); r += (u32)(s32)(d * 64); }
    { float d = a; __asm__ volatile("vnmul.f32 %0, %1, %2" : "=t"(d) : "t"(a), "t"(3.0f)); r += (u32)(s32)d; }
    { u32 lo, hi; __asm__ volatile("vmov %0, %1, %P2" : "=r"(lo), "=r"(hi) : "w"(b)); r += lo ^ hi; }
#if __ARM_ARCH >= 7
    { double d; __asm__ volatile("vmov.f64 %P0, #-2.75" : "=w"(d)); r += (u32)(s32)(d * b); }
    { float f; __asm__ volatile("vmov.f32 %0, #0.1875" : "=t"(f)); r += (u32)(s32)(f * a * 100); }
    { float x = a; u32 i; __asm__ volatile("vcvt.s32.f32 %0, %0, #8" : "+t"(x)); __asm__ volatile("vmov %0, %1" : "=r"(i) : "t"(x)); r += i; }
    { float x; __asm__ volatile("vmov %0, %1\n\tvcvt.f32.u16 %0, %0, #4" : "=t"(x) : "r"(0x12345u)); r += (u32)(x * 1000); }
    { double x = b; u32 lo, hi; __asm__ volatile("vcvt.s16.f64 %P0, %P0, #3" : "+w"(x)); __asm__ volatile("vmov %0, %1, %P2" : "=r"(lo), "=r"(hi) : "w"(x)); r ^= lo + hi; }
#else
    r += 0xF00;
#endif
    { u32 flags; __asm__ volatile("vcmpe.f32 %1, #0\n\tvmrs APSR_nzcv, fpscr\n\tmrs %0, apsr" : "=r"(flags) : "t"(a) : "cc"); r += flags >> 28; }
#else
    s32 ra = (s32)__builtin_nearbyintf(a);
    r += (u32)ra;
    r ^= (u32)(s32)__builtin_ceil(b);
    r += (a < 0 ? 0 : (u32)__builtin_floorf(a)) * 3;
    { double d = -b - b * 1.5; r += (u32)(s32)d; }
    { double d = -b + b * 0.5; r ^= (u32)(s32)(d * 16); }
    { float d = a - a * 2.0f; r += (u32)(s32)(d * 64); }
    { float d = -(a * 3.0f); r += (u32)(s32)d; }
    { u64 bits; __builtin_memcpy(&bits, &b, 8); r += (u32)bits ^ (u32)(bits >> 32); }
#ifdef V7REF
    r += (u32)(s32)(-2.75 * b);
    r += (u32)(s32)(0.1875f * a * 100);
    r += (u32)(s32)(a * 256.0f);
    r += (u32)((float)0x2345u / 16.0f * 1000);
    { s32 v = (s32)(b * 8.0); if (v > 32767) v = 32767; if (v < -32768) v = -32768;
      u64 x = (u64)(s64)v; r ^= (u32)x + (u32)(x >> 32); }
#else
    r += 0xF00;
#endif
    r += a < 0 ? 8 : a == 0 ? 6 : a > 0 ? 2 : 3;
#endif
    return r;
}

/* a Thumb function: calling it must stop the interpreter with ARM_UNDEF (Thumb state) */
#ifdef __arm__
__attribute__((target("thumb"), noinline)) u32 thumb_fn(u32 x) { return x + 1; }
T u32 t_thumb(u32 x) { u32 (*volatile f)(u32) = thumb_fn; return f(x); }
T u32 t_bkpt(u32 x) { __asm__ volatile("bkpt #0x1234"); return x; }
#endif
