/* Service 14: ggml's matrix products for llama.cpp on QRX OS One 64, computed on the host. See
 * qrx_ggml_door.h. The kernels follow ggml's reference code (ggml/src/ggml-cpu/quants.c, vec.cpp)
 * in their order of summation, so results equal the guest's own up to the rounding of float sums. */
#include "qrx_ggml_door.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* ggml_type numbers (ggml.h) */
enum { T_F32 = 0, T_F16 = 1, T_Q4_0 = 2, T_Q4_1 = 3, T_Q5_0 = 6, T_Q5_1 = 7, T_Q8_0 = 8, T_Q8_1 = 9 };
#define SUPPORTED ((1u << T_F32) | (1u << T_F16) | (1u << T_Q4_0) | (1u << T_Q4_1) | (1u << T_Q5_0) | (1u << T_Q5_1) | (1u << T_Q8_0))

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint64_t be64w(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

/* fp16 (big endian in guest RAM) to float through a table of all 65536 values */
static float h2f_table[65536];
static pthread_once_t h2f_once = PTHREAD_ONCE_INIT;
static float h2f_compute(uint16_t h)
{
    uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu, f;
    if (e == 0) {
        if (m == 0) f = s;
        else {                                   /* subnormal: normalise */
            e = 1;
            while (!(m & 0x400u)) { m <<= 1; e--; }
            m &= 0x3FFu;
            f = s | (e + 112u) << 23 | m << 13;
        }
    } else if (e == 31) f = s | 0x7F800000u | m << 13;
    else f = s | (e + 112u) << 23 | m << 13;
    float r;
    memcpy(&r, &f, 4);
    return r;
}
static void h2f_init(void) { for (uint32_t i = 0; i < 65536; i++) h2f_table[i] = h2f_compute((uint16_t)i); }
static inline float h2f(const uint8_t *p) { return h2f_table[(uint16_t)(p[0] << 8 | p[1])]; }
static inline float bef(const uint8_t *p) { uint32_t v = be32(p); float f; memcpy(&f, &v, 4); return f; }

/* one dot product of K elements: weight row x, activation row y */
static float dot_q4_0_q8_0(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    float sumf = 0;
    for (int ib = 0; ib < K / 32; ib++, x += 18, y += 34) {
        const uint8_t *qs = x + 2;
        const int8_t *yq = (const int8_t *)(y + 2);
        int sumi0 = 0, sumi1 = 0;
        for (int j = 0; j < 16; j++) {
            sumi0 += ((qs[j] & 0x0F) - 8) * yq[j];
            sumi1 += ((qs[j] >> 4) - 8) * yq[j + 16];
        }
        sumf += (float)(sumi0 + sumi1) * h2f(x) * h2f(y);
    }
    return sumf;
}
static float dot_q4_1_q8_1(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    float sumf = 0;
    for (int ib = 0; ib < K / 32; ib++, x += 20, y += 36) {
        const uint8_t *qs = x + 4;
        const int8_t *yq = (const int8_t *)(y + 4);
        int sumi0 = 0, sumi1 = 0;
        for (int j = 0; j < 16; j++) {
            sumi0 += (qs[j] & 0x0F) * yq[j];
            sumi1 += (qs[j] >> 4) * yq[j + 16];
        }
        sumf += (h2f(x) * h2f(y)) * (float)(sumi0 + sumi1) + h2f(x + 2) * h2f(y + 2);
    }
    return sumf;
}
static float dot_q5_0_q8_0(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    float sumf = 0;
    for (int ib = 0; ib < K / 32; ib++, x += 22, y += 34) {
        uint32_t qh = be32(x + 2);               /* the guest reads it as a native (big endian) word */
        const uint8_t *qs = x + 6;
        const int8_t *yq = (const int8_t *)(y + 2);
        int sumi0 = 0, sumi1 = 0;
        for (int j = 0; j < 16; j++) {
            const uint8_t xh0 = ((qh & (1u << (j + 0))) >> (j + 0)) << 4;
            const uint8_t xh1 = ((qh & (1u << (j + 16))) >> (j + 12));
            sumi0 += (int8_t)(((qs[j] & 0x0F) | xh0) - 16) * yq[j];
            sumi1 += (int8_t)(((qs[j] >> 4) | xh1) - 16) * yq[j + 16];
        }
        sumf += (h2f(x) * h2f(y)) * (float)(sumi0 + sumi1);
    }
    return sumf;
}
static float dot_q5_1_q8_1(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    float sumf = 0;
    for (int ib = 0; ib < K / 32; ib++, x += 24, y += 36) {
        uint32_t qh = be32(x + 4);
        const uint8_t *qs = x + 8;
        const int8_t *yq = (const int8_t *)(y + 4);
        int sumi0 = 0, sumi1 = 0;
        for (int j = 0; j < 16; j++) {
            const uint8_t xh0 = ((qh >> (j + 0)) << 4) & 0x10;
            const uint8_t xh1 = ((qh >> (j + 12))) & 0x10;
            sumi0 += ((qs[j] & 0x0F) | xh0) * yq[j];
            sumi1 += ((qs[j] >> 4) | xh1) * yq[j + 16];
        }
        sumf += (h2f(x) * h2f(y)) * (float)(sumi0 + sumi1) + h2f(x + 2) * h2f(y + 2);
    }
    return sumf;
}
static float dot_q8_0_q8_0(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    float sumf = 0;
    for (int ib = 0; ib < K / 32; ib++, x += 34, y += 34) {
        const int8_t *xq = (const int8_t *)(x + 2), *yq = (const int8_t *)(y + 2);
        int sumi = 0;
        for (int j = 0; j < 32; j++) sumi += xq[j] * yq[j];
        sumf += (float)sumi * (h2f(x) * h2f(y));
    }
    return sumf;
}
static float dot_f16_f32(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    double sumf = 0;                             /* ggml_float, as ggml_vec_dot_f16_f32 */
    for (int i = 0; i < K; i++) sumf += (double)(h2f(x + 2 * i) * bef(y + 4 * i));
    return (float)sumf;
}
static float dot_f32_f32(int K, const uint8_t *restrict x, const uint8_t *restrict y)
{
    double sumf = 0;
    for (int i = 0; i < K; i++) sumf += (double)(bef(x + 4 * i) * bef(y + 4 * i));
    return (float)sumf;
}

/* Version 2: the activation row may come as F32 (big endian) for the quantized weights; it is quantized
 * here to Q8_0 or Q8_1 exactly as ggml's quantize_row_q8_0_ref / q8_1_ref do (the same float
 * operations, ggml's fp32 to fp16 rounding), into a buffer of the calling host thread. */
static inline uint32_t f2bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float bits2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint16_t f2h(float f)                    /* ggml_compute_fp32_to_fp16 */
{
    const float scale_to_inf = 0x1.0p+112f, scale_to_zero = 0x1.0p-110f;
    float base = (fabsf(f) * scale_to_inf) * scale_to_zero;
    const uint32_t w = f2bits(f), shl1_w = w + w, sign = w & 0x80000000u;
    uint32_t bias = shl1_w & 0xFF000000u;
    if (bias < 0x71000000u) bias = 0x71000000u;
    base = bits2f((bias >> 1) + 0x07800000u) + base;
    const uint32_t bits = f2bits(base);
    const uint32_t exp_bits = (bits >> 13) & 0x00007C00u, mantissa_bits = bits & 0x00000FFFu;
    return (uint16_t)((sign >> 16) | (shl1_w > 0xFF000000u ? 0x7E00u : exp_bits + mantissa_bits));
}
static void put_h(uint8_t *p, uint16_t h) { p[0] = (uint8_t)(h >> 8); p[1] = (uint8_t)h; }
/* K floats (big endian) at y into blocks of 34 (Q8_0) or 36 (Q8_1) bytes, fp16 fields big endian */
static void quantize_act(const uint8_t *y, int K, uint8_t *out, int q81)
{
    for (int i = 0; i < K / 32; i++, out += q81 ? 36 : 34) {
        float x[32], amax = 0.0f;
        for (int j = 0; j < 32; j++) { x[j] = bef(y + 4 * (i * 32 + j)); float a = fabsf(x[j]); amax = amax > a ? amax : a; }
        const float d = amax / ((1 << 7) - 1);
        const float id = d ? 1.0f / d : 0.0f;
        put_h(out, f2h(d));
        int8_t *qs = (int8_t *)(out + (q81 ? 4 : 2));
        int sum = 0;
        if (q81) {
            for (int j = 0; j < 16; j++) {
                qs[j] = (int8_t)roundf(x[j] * id);
                qs[16 + j] = (int8_t)roundf(x[16 + j] * id);
                sum += qs[j]; sum += qs[16 + j];
            }
            put_h(out + 2, f2h(sum * d));
        } else
            for (int j = 0; j < 32; j++) qs[j] = (int8_t)roundf(x[j] * id);
    }
}
static __thread uint8_t *act_buf;
static __thread size_t act_cap;

typedef float (*dot_fn)(int, const uint8_t *, const uint8_t *);
/* the kernel of a pair, its block (elements) and the bytes of a block of either row */
static dot_fn kernel_of(uint32_t t0, uint32_t t1, int *blk, int *b0, int *b1)
{
    switch (t0) {
    case T_Q4_0: if (t1 != T_Q8_0) return 0; *blk = 32; *b0 = 18; *b1 = 34; return dot_q4_0_q8_0;
    case T_Q4_1: if (t1 != T_Q8_1) return 0; *blk = 32; *b0 = 20; *b1 = 36; return dot_q4_1_q8_1;
    case T_Q5_0: if (t1 != T_Q8_0) return 0; *blk = 32; *b0 = 22; *b1 = 34; return dot_q5_0_q8_0;
    case T_Q5_1: if (t1 != T_Q8_1) return 0; *blk = 32; *b0 = 24; *b1 = 36; return dot_q5_1_q8_1;
    case T_Q8_0: if (t1 != T_Q8_0) return 0; *blk = 32; *b0 = 34; *b1 = 34; return dot_q8_0_q8_0;
    case T_F16:  if (t1 != T_F32) return 0;  *blk = 1;  *b0 = 2;  *b1 = 4;  return dot_f16_f32;
    case T_F32:  if (t1 != T_F32) return 0;  *blk = 1;  *b0 = 4;  *b1 = 4;  return dot_f32_f32;
    }
    return 0;
}

int qrx_ggml_door_available(void) { return getenv("QRX_GGML_DOOR_OFF") == NULL; }

void qrx_ggml_door_call(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    pthread_once(&h2f_once, h2f_init);
    uint32_t op = be32(q + 12);
    if (!qrx_ggml_door_available()) { put_be32(q + 48, 0); put_be32(q + 52, 0); put_be32(q + 64, 1); return; }
    if (op == QRX_GGML_OP_INFO) { put_be32(q + 48, 2); put_be32(q + 52, SUPPORTED); return; }
    if (op != QRX_GGML_OP_MATVEC) return;
    put_be32(q + 64, 1);                         /* not done, until it is */
    uint32_t t0 = be32(q + 16), t1 = be32(q + 20), K = be32(q + 24), nb01 = be32(q + 36);
    uint32_t r0 = be32(q + 40), r1 = be32(q + 44);
    uint64_t xa = be64w(q + 28), ya = be64w(q + 48), da = be64w(q + 56);
    int blk, b0, b1;
    /* an F32 activation row for quantized weights: quantize it here */
    int act_q = 0;
    if (t1 == T_F32 && (t0 == T_Q4_0 || t0 == T_Q5_0 || t0 == T_Q8_0)) { act_q = 1; t1 = T_Q8_0; }
    else if (t1 == T_F32 && (t0 == T_Q4_1 || t0 == T_Q5_1)) { act_q = 2; t1 = T_Q8_1; }
    dot_fn f = kernel_of(t0, t1, &blk, &b0, &b1);
    if (!f || K == 0 || K % (uint32_t)blk || r1 <= r0 || r1 - r0 > (1u << 24)) return;
    uint64_t row0 = (uint64_t)(K / blk) * b0, row1 = act_q ? (uint64_t)K * 4 : (uint64_t)(K / blk) * b1;
    /* everything inside guest RAM, no wrap */
    if (xa >= ram_size || ya >= ram_size || da >= ram_size) return;
    if ((uint64_t)nb01 < row0) return;
    if (xa + (uint64_t)(r1 - 1) * nb01 + row0 > ram_size || ya + row1 > ram_size || da + (uint64_t)r1 * 4 > ram_size) return;
    const uint8_t *y = ram + ya;
    uint8_t *d = ram + da;
    if (act_q) {
        size_t need = (size_t)(K / 32) * (act_q == 2 ? 36 : 34);
        if (act_cap < need) {
            uint8_t *nb = realloc(act_buf, need);
            if (!nb) return;
            act_buf = nb; act_cap = need;
        }
        quantize_act(y, (int)K, act_buf, act_q == 2);
        y = act_buf;
    }
    for (uint32_t r = r0; r < r1; r++) {
        float v = f((int)K, ram + xa + (uint64_t)r * nb01, y);
        uint32_t bits;
        memcpy(&bits, &v, 4);
        put_be32(d + (uint64_t)r * 4, bits);
    }
    put_be32(q + 64, 0);
}
