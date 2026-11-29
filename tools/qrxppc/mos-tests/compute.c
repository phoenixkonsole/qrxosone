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
    return 0;
}

#ifdef QRX_NATIVE
int main(void) { return run(); }
#else
int main(char *args, ULONG len) { (void)args; (void)len; return run(); }
#endif
