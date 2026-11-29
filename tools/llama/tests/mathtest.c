/* Compares the port's float functions (qrx/compat/qrxmath.c, built with QRXM_PREFIX) with the host's
 * libm, in ULP, over a dense sweep of each function's useful range and its edges. On the host:
 *   cc -O2 -DQRXM_PREFIX tests/mathtest.c qrx/compat/qrxmath.c -lm && ./a.out */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
float qrxm_expf(float), qrxm_expm1f(float), qrxm_logf(float), qrxm_sinf(float), qrxm_cosf(float), qrxm_tanhf(float);
float qrxm_roundf(float), qrxm_exp2f(float), qrxm_log2f(float), qrxm_fmaxf(float, float), qrxm_fminf(float, float);
static float fmax1(float x) { return qrxm_fmaxf(x, 0.25f); }
static double rfmax1(double x) { return fmax(x, 0.25); }
static float fmin1(float x) { return qrxm_fminf(x, 0.25f); }
static double rfmin1(double x) { return fmin(x, 0.25); }

static int64_t ord(float f) { int32_t i; memcpy(&i, &f, 4); return i < 0 ? (int64_t)INT32_MIN - i : i; }
static int64_t ulp(float a, float b)
{
    if (isnan(a) && isnan(b)) return 0;
    if (isnan(a) || isnan(b)) return 1 << 30;
    int64_t d = ord(a) - ord(b);
    return d < 0 ? -d : d;
}
static int run(const char *name, float (*f)(float), double (*ref)(double), float lo, float hi, int n, int lim)
{
    int64_t worst = 0;
    float at = 0;
    for (int i = 0; i <= n; i++) {
        float x = lo + (hi - lo) * (float)i / n;
        float want = (float)ref((double)x), got = f(x);
        int64_t u = ulp(got, want);
        if (u > worst) { worst = u; at = x; }
    }
    float edges[] = { 0.0f, -0.0f, INFINITY, -INFINITY, NAN, 1e-30f, -1e-30f, 1e-40f, 88.7f, 89.0f, -103.0f, -104.0f, 1e4f, -1e4f };
    for (unsigned i = 0; i < sizeof edges / sizeof edges[0]; i++) {
        float x = edges[i];
        if (!strcmp(name, "logf") && x < 0) continue;
        int64_t u = ulp(f(x), (float)ref((double)x));
        if (u > worst) { worst = u; at = x; }
    }
    printf("%-6s [%g, %g]: worst %lld ULP at %g %s\n", name, lo, hi, (long long)worst, at, worst <= lim ? "ok" : "FAIL");
    return worst > lim;
}
int main(void)
{
    int bad = 0;
    bad += run("expf", qrxm_expf, exp, -110, 90, 2000000, 1);
    bad += run("expm1f", qrxm_expm1f, expm1, -20, 20, 2000000, 1);
    bad += run("logf", qrxm_logf, log, 1e-6f, 1e6f, 2000000, 1);
    bad += run("logf", qrxm_logf, log, 0.5f, 2.0f, 2000000, 1);
    bad += run("sinf", qrxm_sinf, sin, -10000, 10000, 2000000, 1);
    bad += run("cosf", qrxm_cosf, cos, -10000, 10000, 2000000, 1);
    bad += run("tanhf", qrxm_tanhf, tanh, -12, 12, 2000000, 1);
    bad += run("roundf", qrxm_roundf, round, -300, 300, 2000000, 0);
    bad += run("roundf", qrxm_roundf, round, -1e9f, 1e9f, 2000000, 0);
    bad += run("exp2f", qrxm_exp2f, exp2, -155, 130, 2000000, 1);
    bad += run("log2f", qrxm_log2f, log2, 1e-6f, 1e6f, 2000000, 1);
    bad += run("fmaxf", fmax1, rfmax1, -2, 2, 200000, 0);
    bad += run("fminf", fmin1, rfmin1, -2, 2, 200000, 0);
    printf(bad ? "%d FAILED\n" : "all within 1 ULP\n", bad);
    return bad != 0;
}
