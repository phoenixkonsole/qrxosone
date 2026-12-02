/*
 * QRXMorphOS: the IEEE math libraries of AmigaOS (mathieeedoubbas, mathieeedoubtrans,
 * mathieeesingbas, mathieeesingtrans) on the host's floating point.
 *
 * They take and give a double in D0/D1 (D0 the high word) and a second one in D2/D3, a single
 * in D0 (and D1). The result's high word is the call's result (D0), its low word goes to D1.
 * For 68k callers (QRXOS3) the condition codes are set as the real libraries leave them
 * (N and Z of the result for Cmp, Tst, Fix and the arithmetic), so code that branches right
 * after the call works. AmigaOS 3.x programs compiled for a 68881-less 68020 (gcc
 * -msoft-float, SAS/C MATH=IEEE) call these for every floating-point operation.
 */
#include "qrx_mos.h"

#include <math.h>
#include <string.h>

static double dget(qrx_mos_t *m, unsigned hi, unsigned lo)
{
    uint64_t b = ((uint64_t)QRX_D(hi) << 32) | QRX_D(lo);
    double d;
    memcpy(&d, &b, 8);
    return d;
}

static float fget(qrx_mos_t *m, unsigned r)
{
    uint32_t b = QRX_D(r);
    float f;
    memcpy(&f, &b, 4);
    return f;
}

/* N and Z of the 68k condition codes (QRXOS3 only: for MorphOS PPC callers cr is the PPC's) */
static void cc(qrx_mos_t *m, int32_t v)
{
    if (m->cpu68)
        m->ppc.cpu.cr = (m->ppc.cpu.cr & ~0x0Fu) | (v < 0 ? 8u : 0u) | (v == 0 ? 4u : 0u);
}

static uint32_t dret(qrx_mos_t *m, double d)
{
    uint64_t b;
    memcpy(&b, &d, 8);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)b);
    cc(m, d < 0 ? -1 : d == 0 ? 0 : 1);
    return (uint32_t)(b >> 32);
}

static uint32_t fret(qrx_mos_t *m, float f)
{
    uint32_t b;
    memcpy(&b, &f, 4);
    cc(m, f < 0 ? -1 : f == 0 ? 0 : 1);
    return b;
}

static int32_t sat(double d)
{
    if (d != d)
        return 0;
    if (d >= 2147483647.0)
        return 0x7FFFFFFF;
    if (d <= -2147483648.0)
        return (int32_t)0x80000000u;
    return (int32_t)d;   /* towards zero, as IEEEDPFix */
}

static uint32_t icc(qrx_mos_t *m, int32_t v)
{
    cc(m, v);
    return (uint32_t)v;
}

#define DA dget(m, 0, 1)
#define DB dget(m, 2, 3)
#define FA fget(m, 0)
#define FB fget(m, 1)

/* ------------------------------------------------------------ mathieeedoubbas */
static uint32_t dp_fix(qrx_mos_t *m) { return icc(m, sat(DA)); }
static uint32_t dp_flt(qrx_mos_t *m) { return dret(m, (double)(int32_t)QRX_D(0)); }
static uint32_t dp_cmp(qrx_mos_t *m) { double a = DA, b = DB; return icc(m, a > b ? 1 : a < b ? -1 : 0); }
static uint32_t dp_tst(qrx_mos_t *m) { double a = DA; return icc(m, a > 0 ? 1 : a < 0 ? -1 : 0); }
static uint32_t dp_abs(qrx_mos_t *m) { return dret(m, fabs(DA)); }
static uint32_t dp_neg(qrx_mos_t *m) { return dret(m, -DA); }
static uint32_t dp_add(qrx_mos_t *m) { return dret(m, DA + DB); }
static uint32_t dp_sub(qrx_mos_t *m) { return dret(m, DA - DB); }
static uint32_t dp_mul(qrx_mos_t *m) { return dret(m, DA * DB); }
static uint32_t dp_div(qrx_mos_t *m) { return dret(m, DA / DB); }
static uint32_t dp_floor(qrx_mos_t *m) { return dret(m, floor(DA)); }
static uint32_t dp_ceil(qrx_mos_t *m) { return dret(m, ceil(DA)); }

static const qrx_mos_func_t doubbas_funcs[] = {
    { -30, "IEEEDPFix", dp_fix, 0 },
    { -36, "IEEEDPFlt", dp_flt, 0 },
    { -42, "IEEEDPCmp", dp_cmp, 0 },
    { -48, "IEEEDPTst", dp_tst, 0 },
    { -54, "IEEEDPAbs", dp_abs, 0 },
    { -60, "IEEEDPNeg", dp_neg, 0 },
    { -66, "IEEEDPAdd", dp_add, 0 },
    { -72, "IEEEDPSub", dp_sub, 0 },
    { -78, "IEEEDPMul", dp_mul, 0 },
    { -84, "IEEEDPDiv", dp_div, 0 },
    { -90, "IEEEDPFloor", dp_floor, 0 },
    { -96, "IEEEDPCeil", dp_ceil, 0 },
};
const qrx_mos_libdef_t qrx_mos_mathieeedoubbas_lib = {
    "mathieeedoubbas.library", 40, 0, 256, doubbas_funcs, sizeof(doubbas_funcs) / sizeof(doubbas_funcs[0])
};

/* ---------------------------------------------------------- mathieeedoubtrans */
static uint32_t dt_atan(qrx_mos_t *m) { return dret(m, atan(DA)); }
static uint32_t dt_sin(qrx_mos_t *m) { return dret(m, sin(DA)); }
static uint32_t dt_cos(qrx_mos_t *m) { return dret(m, cos(DA)); }
static uint32_t dt_tan(qrx_mos_t *m) { return dret(m, tan(DA)); }
static uint32_t dt_sincos(qrx_mos_t *m)     /* sin returned, cos stored at A0 */
{
    double a = DA, c = cos(a);
    uint64_t b;
    uint32_t p = QRX_A(0);
    memcpy(&b, &c, 8);
    if (p) {
        qrx_mos_wr32(m, p, (uint32_t)(b >> 32));
        qrx_mos_wr32(m, p + 4, (uint32_t)b);
    }
    return dret(m, sin(a));
}
static uint32_t dt_sinh(qrx_mos_t *m) { return dret(m, sinh(DA)); }
static uint32_t dt_cosh(qrx_mos_t *m) { return dret(m, cosh(DA)); }
static uint32_t dt_tanh(qrx_mos_t *m) { return dret(m, tanh(DA)); }
static uint32_t dt_exp(qrx_mos_t *m) { return dret(m, exp(DA)); }
static uint32_t dt_log(qrx_mos_t *m) { return dret(m, log(DA)); }
static uint32_t dt_pow(qrx_mos_t *m) { return dret(m, pow(DA, DB)); }   /* y (D0/D1) to the x (D2/D3) */
static uint32_t dt_sqrt(qrx_mos_t *m) { return dret(m, sqrt(DA)); }
static uint32_t dt_tieee(qrx_mos_t *m) { return fret(m, (float)DA); }
static uint32_t dt_fieee(qrx_mos_t *m) { return dret(m, (double)FA); }
static uint32_t dt_asin(qrx_mos_t *m) { return dret(m, asin(DA)); }
static uint32_t dt_acos(qrx_mos_t *m) { return dret(m, acos(DA)); }
static uint32_t dt_log10(qrx_mos_t *m) { return dret(m, log10(DA)); }

static const qrx_mos_func_t doubtrans_funcs[] = {
    { -30, "IEEEDPAtan", dt_atan, 0 },
    { -36, "IEEEDPSin", dt_sin, 0 },
    { -42, "IEEEDPCos", dt_cos, 0 },
    { -48, "IEEEDPTan", dt_tan, 0 },
    { -54, "IEEEDPSincos", dt_sincos, 0 },
    { -60, "IEEEDPSinh", dt_sinh, 0 },
    { -66, "IEEEDPCosh", dt_cosh, 0 },
    { -72, "IEEEDPTanh", dt_tanh, 0 },
    { -78, "IEEEDPExp", dt_exp, 0 },
    { -84, "IEEEDPLog", dt_log, 0 },
    { -90, "IEEEDPPow", dt_pow, 0 },
    { -96, "IEEEDPSqrt", dt_sqrt, 0 },
    { -102, "IEEEDPTieee", dt_tieee, 0 },
    { -108, "IEEEDPFieee", dt_fieee, 0 },
    { -114, "IEEEDPAsin", dt_asin, 0 },
    { -120, "IEEEDPAcos", dt_acos, 0 },
    { -126, "IEEEDPLog10", dt_log10, 0 },
};
const qrx_mos_libdef_t qrx_mos_mathieeedoubtrans_lib = {
    "mathieeedoubtrans.library", 40, 0, 256, doubtrans_funcs, sizeof(doubtrans_funcs) / sizeof(doubtrans_funcs[0])
};

/* ------------------------------------------------------------ mathieeesingbas */
static uint32_t sp_fix(qrx_mos_t *m) { return icc(m, sat(FA)); }
static uint32_t sp_flt(qrx_mos_t *m) { return fret(m, (float)(int32_t)QRX_D(0)); }
static uint32_t sp_cmp(qrx_mos_t *m) { float a = FA, b = FB; return icc(m, a > b ? 1 : a < b ? -1 : 0); }
static uint32_t sp_tst(qrx_mos_t *m) { float a = FA; return icc(m, a > 0 ? 1 : a < 0 ? -1 : 0); }
static uint32_t sp_abs(qrx_mos_t *m) { return fret(m, fabsf(FA)); }
static uint32_t sp_neg(qrx_mos_t *m) { return fret(m, -FA); }
static uint32_t sp_add(qrx_mos_t *m) { return fret(m, FA + FB); }
static uint32_t sp_sub(qrx_mos_t *m) { return fret(m, FA - FB); }
static uint32_t sp_mul(qrx_mos_t *m) { return fret(m, FA * FB); }
static uint32_t sp_div(qrx_mos_t *m) { return fret(m, FA / FB); }
static uint32_t sp_floor(qrx_mos_t *m) { return fret(m, floorf(FA)); }
static uint32_t sp_ceil(qrx_mos_t *m) { return fret(m, ceilf(FA)); }

static const qrx_mos_func_t singbas_funcs[] = {
    { -30, "IEEESPFix", sp_fix, 0 },
    { -36, "IEEESPFlt", sp_flt, 0 },
    { -42, "IEEESPCmp", sp_cmp, 0 },
    { -48, "IEEESPTst", sp_tst, 0 },
    { -54, "IEEESPAbs", sp_abs, 0 },
    { -60, "IEEESPNeg", sp_neg, 0 },
    { -66, "IEEESPAdd", sp_add, 0 },
    { -72, "IEEESPSub", sp_sub, 0 },
    { -78, "IEEESPMul", sp_mul, 0 },
    { -84, "IEEESPDiv", sp_div, 0 },
    { -90, "IEEESPFloor", sp_floor, 0 },
    { -96, "IEEESPCeil", sp_ceil, 0 },
};
const qrx_mos_libdef_t qrx_mos_mathieeesingbas_lib = {
    "mathieeesingbas.library", 40, 0, 256, singbas_funcs, sizeof(singbas_funcs) / sizeof(singbas_funcs[0])
};

/* ---------------------------------------------------------- mathieeesingtrans */
static uint32_t st_atan(qrx_mos_t *m) { return fret(m, atanf(FA)); }
static uint32_t st_sin(qrx_mos_t *m) { return fret(m, sinf(FA)); }
static uint32_t st_cos(qrx_mos_t *m) { return fret(m, cosf(FA)); }
static uint32_t st_tan(qrx_mos_t *m) { return fret(m, tanf(FA)); }
static uint32_t st_sincos(qrx_mos_t *m)
{
    float a = FA, c = cosf(a);
    uint32_t b;
    memcpy(&b, &c, 4);
    if (QRX_A(0))
        qrx_mos_wr32(m, QRX_A(0), b);
    return fret(m, sinf(a));
}
static uint32_t st_sinh(qrx_mos_t *m) { return fret(m, sinhf(FA)); }
static uint32_t st_cosh(qrx_mos_t *m) { return fret(m, coshf(FA)); }
static uint32_t st_tanh(qrx_mos_t *m) { return fret(m, tanhf(FA)); }
static uint32_t st_exp(qrx_mos_t *m) { return fret(m, expf(FA)); }
static uint32_t st_log(qrx_mos_t *m) { return fret(m, logf(FA)); }
static uint32_t st_pow(qrx_mos_t *m) { return fret(m, powf(FA, FB)); }   /* y (D0) to the x (D1) */
static uint32_t st_sqrt(qrx_mos_t *m) { return fret(m, sqrtf(FA)); }
static uint32_t st_ident(qrx_mos_t *m) { return fret(m, FA); }           /* Tieee, Fieee */
static uint32_t st_asin(qrx_mos_t *m) { return fret(m, asinf(FA)); }
static uint32_t st_acos(qrx_mos_t *m) { return fret(m, acosf(FA)); }
static uint32_t st_log10(qrx_mos_t *m) { return fret(m, log10f(FA)); }

static const qrx_mos_func_t singtrans_funcs[] = {
    { -30, "IEEESPAtan", st_atan, 0 },
    { -36, "IEEESPSin", st_sin, 0 },
    { -42, "IEEESPCos", st_cos, 0 },
    { -48, "IEEESPTan", st_tan, 0 },
    { -54, "IEEESPSincos", st_sincos, 0 },
    { -60, "IEEESPSinh", st_sinh, 0 },
    { -66, "IEEESPCosh", st_cosh, 0 },
    { -72, "IEEESPTanh", st_tanh, 0 },
    { -78, "IEEESPExp", st_exp, 0 },
    { -84, "IEEESPLog", st_log, 0 },
    { -90, "IEEESPPow", st_pow, 0 },
    { -96, "IEEESPSqrt", st_sqrt, 0 },
    { -102, "IEEESPTieee", st_ident, 0 },
    { -108, "IEEESPFieee", st_ident, 0 },
    { -114, "IEEESPAsin", st_asin, 0 },
    { -120, "IEEESPAcos", st_acos, 0 },
    { -126, "IEEESPLog10", st_log10, 0 },
};
const qrx_mos_libdef_t qrx_mos_mathieeesingtrans_lib = {
    "mathieeesingtrans.library", 40, 0, 256, singtrans_funcs, sizeof(singtrans_funcs) / sizeof(singtrans_funcs[0])
};
