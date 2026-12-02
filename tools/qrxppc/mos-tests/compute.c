/*
 * CPU differential test: the same source is built natively for the host
 * and as a MorphOS PPC program; both outputs must be identical.  It covers
 * what compilers emit for integer, bit, string, recursion, switch tables,
 * 64-bit and floating-point code.
 */
#ifdef QRX_NATIVE
#include <stdio.h>
#include <string.h>
typedef unsigned long ULONG;
static void out(const char *name, unsigned long v) { printf("%s=%08lx\n", name, v & 0xFFFFFFFFul); }
#else
#include "mos.h"
static void out(const char *name, unsigned long v) { Printf("%s=%08lx\n", (ULONG)name, v); }
#endif

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

static u32 crc_table[256];

static void crc_init(void)
{
    u32 i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

static u32 crc32(const unsigned char *p, u32 n)
{
    u32 c = 0xFFFFFFFFu;
    while (n--)
        c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static u32 rng_state = 12345;
static u32 rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void sort(s32 *a, int n)
{
    int i, j;
    for (i = 1; i < n; i++) {
        s32 v = a[i];
        for (j = i - 1; j >= 0 && a[j] > v; j--)
            a[j + 1] = a[j];
        a[j + 1] = v;
    }
}

static u32 fib(u32 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

static u32 classify(u32 v)
{
    switch (v % 9) {
    case 0: return v * 3;
    case 1: return v ^ 0x55;
    case 2: return v << 3;
    case 3: return v >> 2;
    case 4: return ~v;
    case 5: return v + 1000;
    case 6: return v & 0xF0F0;
    case 7: return (u32)-(s32)v;
    default: return v | 0x80000000u;
    }
}

static u32 bits(u32 x)
{
    u32 r = 0, i;
    for (i = 0; i < 32; i++) {
        u32 y = x * (i + 1);
        r += (u32)__builtin_popcount(y);
        r ^= (u32)__builtin_clz(y | 1);
        r += (y >> (i & 31)) | (y << ((32 - i) & 31));
        r += (u32)((s32)y >> (i & 31));
        r += (u32)(signed char)y + (u32)(short)y;
        r ^= (y & 0x00FF00FFu) | ((y >> 8) & 0xFF00FF00u);
    }
    return r;
}

static u64 mix64(u64 a, u64 b)
{
    u64 r = a * b + (a >> 7) - (b << 3);
    r ^= r >> 29;
    return r + (a | b) - (s64)(a & b) / 2;
}

static int dtoi(double d) { return (int)d; }

static u32 floats(void)
{
    double acc = 0.0, x = 0.5;
    float f = 1.25f, g = 3.0f;
    u32 i, r = 0;
    for (i = 1; i <= 50; i++) {
        acc += x * i - acc / (i + 1.0);
        x = x * 1.01 + 0.001;
        f = f * g - f / 2.5f;
        if (f > 1000.0f) f = f / 777.0f;
        r += (u32)dtoi(acc * 100.0);
        r ^= (u32)dtoi(f * 1000.0f);
        r += (acc > 10.0) + (f < 3.0f);
    }
    r += (u32)dtoi(__builtin_sqrt(12345.0) * 1000.0);
    r += (u32)(int)(-acc);
    r += (u32)(unsigned)(acc * 7.0);
    r += (u32)dtoi((double)(s32)0x7FFF0000 / 3.0);
    /* fused multiply-add must round once (fmadd/fmsub/fnmadd/fnmsub) */
    {
        volatile double a = 1.0 + 1e-15, b = 1.0 - 1e-15, c = -1.0;
        double e = __builtin_fma(a, b, c);
        r += (u32)dtoi(e * 1e33);
        r += (u32)dtoi(__builtin_fma(a, 3.0, -b) * 1e6);
        r += (u32)dtoi(-__builtin_fma(a, b, 2.0) * 1e6);
        r += (u32)dtoi((float)__builtin_fmaf(1.5f, 2.25f, 0.125f) * 1e3f);
    }
    return r;
}

static char text[512];

static u32 strings(void)
{
    u32 i, h = 5381;
    for (i = 0; i < sizeof(text) - 1; i++)
        text[i] = (char)('a' + (rng() % 26));
    text[sizeof(text) - 1] = 0;
    memcpy(text + 10, text + 100, 77);
    for (i = 0; text[i]; i++)
        h = h * 33 + (unsigned char)text[i];
    return h + (u32)strlen(text);
}

struct pt { short x; char tag; int y; } __attribute__((packed));
static struct pt pts[16];

static u32 unaligned(void)
{
    u32 i, r = 0;
    for (i = 0; i < 16; i++) {
        pts[i].x = (short)(i * 1000);
        pts[i].tag = (char)i;
        pts[i].y = (int)(i * 123456789u);
    }
    for (i = 0; i < 16; i++)
        r = r * 31 + (u32)pts[i].y + (u32)pts[i].x + (u32)pts[i].tag;
    return r;
}


/* crypto-style code: what NSS' self-tests run (carry chains, mulhwu, rotates) */
static u32 rotr(u32 x, u32 n) { return (x >> n) | (x << (32 - n)); }

static u32 sha256_words(const unsigned char *msg, u32 len, u32 *h)
{
    static const u32 k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    static unsigned char blk[128];
    u32 w[64], a, b, c, d, e, f, g, hh, i, j, t1, t2, nblk = (len + 9 + 63) / 64, bl;
    h[0]=0x6a09e667; h[1]=0xbb67ae85; h[2]=0x3c6ef372; h[3]=0xa54ff53a;
    h[4]=0x510e527f; h[5]=0x9b05688c; h[6]=0x1f83d9ab; h[7]=0x5be0cd19;
    for (bl = 0; bl < nblk; bl++) {
        for (i = 0; i < 64; i++) {
            u32 pos = bl * 64 + i;
            blk[i] = pos < len ? msg[pos] : pos == len ? 0x80 : 0;
        }
        if (bl == nblk - 1) {
            u64 bits = (u64)len * 8;
            for (i = 0; i < 8; i++)
                blk[63 - i] = (unsigned char)(bits >> (8 * i));
        }
        for (i = 0; i < 16; i++)
            w[i] = (u32)blk[i*4] << 24 | (u32)blk[i*4+1] << 16 | (u32)blk[i*4+2] << 8 | blk[i*4+3];
        for (i = 16; i < 64; i++) {
            u32 s0 = rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ (w[i-15] >> 3);
            u32 s1 = rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        a=h[0]; b=h[1]; c=h[2]; d=h[3]; e=h[4]; f=h[5]; g=h[6]; hh=h[7];
        for (j = 0; j < 64; j++) {
            t1 = hh + (rotr(e,6) ^ rotr(e,11) ^ rotr(e,25)) + ((e & f) ^ (~e & g)) + k[j] + w[j];
            t2 = (rotr(a,2) ^ rotr(a,13) ^ rotr(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    return h[0] ^ h[7];
}

/* multi-word multiply with 64-bit partial products and carries */
static u32 mpmul(void)
{
    u32 x[8], y[8], z[16], i, j, r = 0;
    for (i = 0; i < 8; i++) {
        x[i] = 0xFFFFFFFFu - i * 0x01010101u;
        y[i] = 0xF0E1D2C3u ^ (i * 0x9E3779B9u);
    }
    for (i = 0; i < 16; i++)
        z[i] = 0;
    for (i = 0; i < 8; i++) {
        u64 carry = 0;
        for (j = 0; j < 8; j++) {
            u64 t = (u64)x[i] * y[j] + z[i + j] + carry;
            z[i + j] = (u32)t;
            carry = t >> 32;
        }
        z[i + 8] = (u32)carry;
    }
    for (i = 0; i < 16; i++)
        r = r * 0x01000193u ^ z[i];
    return r;
}

/* 64-bit modular exponentiation, as in prime tests (u64 % u64: __umoddi3) */
static u64 mulmod(u64 a, u64 b, u64 m)
{
    u64 r = 0;
    a %= m;
    while (b) {
        if (b & 1) {
            r += a;
            if (r >= m || r < a)
                r -= m;
        }
        a <<= 1;
        if (a >= m)
            a -= m;
        b >>= 1;
    }
    return r;
}

static u32 modexp(void)
{
    u64 m = 0xFFFFFFFFFFFFFFC5ull, b = 0x123456789ABCDEFull, e = 0xFEDCBA9876543ull, r = 1;
    while (e) {
        if (e & 1)
            r = mulmod(r, b, m);
        b = mulmod(b, b, m);
        e >>= 1;
    }
    return (u32)r ^ (u32)(r >> 32) ^ (u32)(0xFFFFFFFFFFFFull / 0x12345ull);
}

static int run(void)
{
    static unsigned char buf[4096];
    static s32 arr[300];
    u32 i, sum = 0;
    u64 m = 0x0123456789ABCDEFull;
    crc_init();
    for (i = 0; i < sizeof(buf); i++)
        buf[i] = (unsigned char)(rng() >> 7);
    out("crc32", crc32(buf, sizeof(buf)));
    for (i = 0; i < 300; i++)
        arr[i] = (s32)(rng() % 20001) - 10000;
    sort(arr, 300);
    for (i = 0; i < 300; i++)
        sum = sum * 7 + (u32)arr[i];
    out("sorted", sum);
    out("ordered", (u32)(arr[0] <= arr[150] && arr[150] <= arr[299]));
    out("fib20", fib(20));
    sum = 0;
    for (i = 0; i < 500; i++)
        sum += classify(i * 2654435761u);
    out("switch", sum);
    out("bits", bits(0xDEADBEEF));
    for (i = 0; i < 20; i++)
        m = mix64(m, i * 0x9E3779B97F4A7C15ull);
    out("u64lo", (u32)m);
    out("u64hi", (u32)(m >> 32));
    out("mul64", (u32)(((u64)0xFFFFFFFFu * 0xFFFFFFFFu) >> 20));
    out("floats", floats());
    out("strings", strings());
    out("packed", unaligned());
    {
        u32 h[8];
        out("sha256", sha256_words((const unsigned char *)"The quick brown fox jumps over the lazy dog, twice over the lazy dog.", 69, h));
        out("sha256h3", h[3]);
    }
    out("mpmul", mpmul());
    out("modexp", modexp());
    return 0;
}

#ifdef QRX_NATIVE
int main(void) { return run(); }
#else
int main(char *args, ULONG len) { (void)args; (void)len; return run(); }
#endif
