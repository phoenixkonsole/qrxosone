/* Float-heavy loops for comparing soft float, host floating point ($AFnn, qrxhostfp's hostfp.S)
 * and the FPU (-mhard-float) in the guest (run-fpubench.sh). Prints the time of each loop
 * (gettimeofday) and a checksum of its results, which must be the same in all three builds.
 * Usage: fpubench [repeats]   (0 runs nothing: the baseline for instruction counts) */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <sys/time.h>

#define N 4096
static float fa[N], fb[N], fc[N], fy[N];
static double da[N], db[N];
static int iv[N];
static float px[N * 4], py[N * 4];
static unsigned char out8[N * 4];

static long long usec(void)
{
    struct timeval tv;
    gettimeofday(&tv, 0);
    return (long long)tv.tv_sec * 1000000 + tv.tv_usec;
}
static unsigned long long sumf(const float *p, int n)
{
    unsigned long long h = 0;
    for (int i = 0; i < n; i++) {
        union { float f; unsigned u; } x = { p[i] };
        h = (h << 5 | h >> 59) ^ x.u;
    }
    return h;
}

__attribute__((noinline)) static void k_madd(void)
{
    for (int i = 0; i < N; i++) fy[i] = fa[i] * fb[i] + fc[i];
}
__attribute__((noinline)) static void k_sqrt(void)
{
    for (int i = 0; i < N; i++) fy[i] = sqrtf(fa[i] * fa[i] + fb[i] * fb[i]);
}
__attribute__((noinline)) static void k_conv(void)
{
    for (int i = 0; i < N; i++) {
        iv[i] = (int)(fa[i] * 255.0f) + (int)db[i];
        fy[i] = (float)iv[i] * (1.0f / 255.0f) + (float)(i & 255);
    }
}
__attribute__((noinline)) static void k_blend(void)
{
    for (int p = 0; p < N; p++) {
        const float *s = px + p * 4, *d = py + p * 4;
        float sa = s[3], da_ = d[3], oa = sa + da_ * (1.0f - sa);
        for (int c = 0; c < 3; c++) {
            float v = oa > 0.0f ? (s[c] * sa + d[c] * da_ * (1.0f - sa)) / oa : 0.0f;
            v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
            out8[p * 4 + c] = (unsigned char)(int)(v * 255.0f + 0.5f);
        }
        out8[p * 4 + 3] = (unsigned char)(int)(oa * 255.0f + 0.5f);
    }
}
__attribute__((noinline)) static void k_poly(void)
{
    for (int i = 0; i < N; i++) {
        double x = da[i];
        db[i] = ((((x * 0.0083 - 0.1666) * x + 0.5) * x - 1.0) * x + 2.0) / (1.0 + x * x);
    }
}

int main(int argc, char **argv)
{
    int reps = argc > 1 ? atoi(argv[1]) : 20;
    for (int i = 0; i < N; i++) {
        fa[i] = (float)(i % 97) * 0.013f - 0.4f;
        fb[i] = (float)(i % 89) * 0.021f + 0.1f;
        fc[i] = (float)(i % 13) * 0.5f;
        da[i] = (double)(i % 101) * 0.01 - 0.5;
        db[i] = (double)(i % 7) * 3.0;
    }
    for (int i = 0; i < N * 4; i++) {
        px[i] = (float)(i * 7 % 256) / 255.0f;
        py[i] = (float)(i * 13 % 256) / 255.0f;
    }
    if (reps <= 0) { printf("baseline\n"); return 0; }
    static const struct { const char *name; void (*f)(void); } k[] = {
        { "madd  y=a*b+c (float)", k_madd }, { "sqrt  sqrtf(a*a+b*b)", k_sqrt },
        { "conv  float<->int", k_conv },    { "blend RGBA over, to u8", k_blend },
        { "poly  double rational", k_poly },
    };
    long long total = 0;
    for (int j = 0; j < 5; j++) {
        long long t0 = usec();
        for (int r = 0; r < reps; r++) k[j].f();
        long long t = usec() - t0;
        total += t;
        unsigned long long h = sumf(fy, N) ^ sumf((const float *)db, 2 * N) ^ (unsigned long long)out8[77] ^
                               (unsigned long long)iv[1000] << 8;
        printf("%-24s %8lld us for %d x %d  (%5.2f us per element)  check %016llx\n", k[j].name, t, reps, N,
               (double)t / reps / N, h);
    }
    printf("total %lld us\n", total);
    return 0;
}
