static uint64_t m_acos(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_acos(a)); }
static uint64_t m_acosf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_acos(a)); }
static uint64_t m_asin(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_asin(a)); }
static uint64_t m_asinf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_asin(a)); }
static uint64_t m_atan(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_atan(a)); }
static uint64_t m_atanf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_atan(a)); }
static uint64_t m_cos(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_cos(a)); }
static uint64_t m_cosf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_cos(a)); }
static uint64_t m_sin(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_sin(a)); }
static uint64_t m_sinf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_sin(a)); }
static uint64_t m_tan(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_tan(a)); }
static uint64_t m_tanf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_tan(a)); }
static uint64_t m_acosh(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_log(a+qm_sqrt(a*a-1))); }
static uint64_t m_acoshf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_log(a+qm_sqrt(a*a-1))); }
static uint64_t m_asinh(qa_ctx *q) { MA; double a = M_D(); return M_RD((a<0?-1:1)*qm_log(fabs_(a)+qm_sqrt(a*a+1))); }
static uint64_t m_asinhf(qa_ctx *q) { MA; double a = M_F(); return M_RF((a<0?-1:1)*qm_log(fabs_(a)+qm_sqrt(a*a+1))); }
static uint64_t m_atanh(qa_ctx *q) { MA; double a = M_D(); return M_RD(0.5*qm_log1p(2*a/(1-a))); }
static uint64_t m_atanhf(qa_ctx *q) { MA; double a = M_F(); return M_RF(0.5*qm_log1p(2*a/(1-a))); }
static uint64_t m_cosh(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_cosh(a)); }
static uint64_t m_coshf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_cosh(a)); }
static uint64_t m_sinh(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_sinh(a)); }
static uint64_t m_sinhf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_sinh(a)); }
static uint64_t m_tanh(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_tanh(a)); }
static uint64_t m_tanhf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_tanh(a)); }
static uint64_t m_exp(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_exp(a)); }
static uint64_t m_expf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_exp(a)); }
static uint64_t m_exp2(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_pow(2.0,a)); }
static uint64_t m_exp2f(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_pow(2.0,a)); }
static uint64_t m_expm1(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_expm1(a)); }
static uint64_t m_expm1f(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_expm1(a)); }
static uint64_t m_log(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_log(a)); }
static uint64_t m_logf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_log(a)); }
static uint64_t m_log10(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_log10(a)); }
static uint64_t m_log10f(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_log10(a)); }
static uint64_t m_log1p(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_log1p(a)); }
static uint64_t m_log1pf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_log1p(a)); }
static uint64_t m_log2(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_log(a)/0.69314718055994530942); }
static uint64_t m_log2f(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_log(a)/0.69314718055994530942); }
static uint64_t m_logb(qa_ctx *q) { MA; double a = M_D(); return M_RD((double)ilogb_(a)); }
static uint64_t m_logbf(qa_ctx *q) { MA; double a = M_F(); return M_RF((double)ilogb_(a)); }
static uint64_t m_cbrt(qa_ctx *q) { MA; double a = M_D(); return M_RD((a<0?-qm_pow(-a,1.0/3):qm_pow(a,1.0/3))); }
static uint64_t m_cbrtf(qa_ctx *q) { MA; double a = M_F(); return M_RF((a<0?-qm_pow(-a,1.0/3):qm_pow(a,1.0/3))); }
static uint64_t m_fabs(qa_ctx *q) { MA; double a = M_D(); return M_RD(fabs_(a)); }
static uint64_t m_fabsf(qa_ctx *q) { MA; double a = M_F(); return M_RF(fabs_(a)); }
static uint64_t m_sqrt(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_sqrt(a)); }
static uint64_t m_sqrtf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_sqrt(a)); }
static uint64_t m_erf(qa_ctx *q) { MA; double a = M_D(); return M_RD(erf_(a)); }
static uint64_t m_erff(qa_ctx *q) { MA; double a = M_F(); return M_RF(erf_(a)); }
static uint64_t m_erfc(qa_ctx *q) { MA; double a = M_D(); return M_RD(1.0-erf_(a)); }
static uint64_t m_erfcf(qa_ctx *q) { MA; double a = M_F(); return M_RF(1.0-erf_(a)); }
static uint64_t m_tgamma(qa_ctx *q) { MA; double a = M_D(); return M_RD(tgamma_(a)); }
static uint64_t m_tgammaf(qa_ctx *q) { MA; double a = M_F(); return M_RF(tgamma_(a)); }
static uint64_t m_ceil(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_ceil(a)); }
static uint64_t m_ceilf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_ceil(a)); }
static uint64_t m_floor(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_floor(a)); }
static uint64_t m_floorf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_floor(a)); }
static uint64_t m_nearbyint(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_rint(a)); }
static uint64_t m_nearbyintf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_rint(a)); }
static uint64_t m_rint(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_rint(a)); }
static uint64_t m_rintf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_rint(a)); }
static uint64_t m_round(qa_ctx *q) { MA; double a = M_D(); return M_RD(round_(a)); }
static uint64_t m_roundf(qa_ctx *q) { MA; double a = M_F(); return M_RF(round_(a)); }
static uint64_t m_trunc(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_trunc(a)); }
static uint64_t m_truncf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_trunc(a)); }
static uint64_t m_significand(qa_ctx *q) { MA; double a = M_D(); return M_RD(qm_ldexp(a,-ilogb_(a))); }
static uint64_t m_significandf(qa_ctx *q) { MA; double a = M_F(); return M_RF(qm_ldexp(a,-ilogb_(a))); }
static uint64_t m_atan2(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_atan2(a,b)); }
static uint64_t m_atan2f(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_atan2(a,b)); }
static uint64_t m_hypot(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_sqrt(a*a+b*b)); }
static uint64_t m_hypotf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_sqrt(a*a+b*b)); }
static uint64_t m_pow(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_pow(a,b)); }
static uint64_t m_powf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_pow(a,b)); }
static uint64_t m_fmod(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_fmod(a,b)); }
static uint64_t m_fmodf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_fmod(a,b)); }
static uint64_t m_remainder(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_remainder(a,b)); }
static uint64_t m_remainderf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_remainder(a,b)); }
static uint64_t m_copysign(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(copysign_(a,b)); }
static uint64_t m_copysignf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(copysign_(a,b)); }
static uint64_t m_nextafter(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(nextafter_(a,b)); }
static uint64_t m_nextafterf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(nextafter_(a,b)); }
static uint64_t m_fdim(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD((a>b?a-b:0.0)); }
static uint64_t m_fdimf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF((a>b?a-b:0.0)); }
static uint64_t m_fmax(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD((a!=a?b:b!=b?a:a>b?a:b)); }
static uint64_t m_fmaxf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF((a!=a?b:b!=b?a:a>b?a:b)); }
static uint64_t m_fmin(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD((a!=a?b:b!=b?a:a<b?a:b)); }
static uint64_t m_fminf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF((a!=a?b:b!=b?a:a<b?a:b)); }
static uint64_t m_scalb(qa_ctx *q) { MA; double a = M_D(), b = M_D(); return M_RD(qm_ldexp(a,(int)b)); }
static uint64_t m_scalbf(qa_ctx *q) { MA; double a = M_F(), b = M_F(); return M_RF(qm_ldexp(a,(int)b)); }
static uint64_t m_ilogb(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(ilogb_(a)); }
static uint64_t m_ilogbf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(ilogb_(a)); }
static uint64_t m_lrint(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)((int64_t)qm_rint(a)); }
static uint64_t m_lrintf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)((int64_t)qm_rint(a)); }
static uint64_t m_llrint(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)((int64_t)qm_rint(a)); }
static uint64_t m_llrintf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)((int64_t)qm_rint(a)); }
static uint64_t m_lround(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)((int64_t)round_(a)); }
static uint64_t m_lroundf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)((int64_t)round_(a)); }
static uint64_t m_llround(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)((int64_t)round_(a)); }
static uint64_t m_llroundf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)((int64_t)round_(a)); }
static uint64_t m_u_fpclassifyd(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)(fpclass_(a)); }
static uint64_t m_u_fpclassifyf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)(fpclass_(a)); }
static uint64_t m_u_isfinite(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)((fpclass_(a)>=3)); }
static uint64_t m_u_isfinitef(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)((fpclass_(a)>=3)); }
static uint64_t m_u_isinf(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)((fpclass_(a)==1?(a<0?-1:1):0)); }
static uint64_t m_u_isinff(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)((fpclass_(a)==1?(a<0?-1:1):0)); }
static uint64_t m_u_isnan(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)((a!=a)); }
static uint64_t m_u_isnanf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)((a!=a)); }
static uint64_t m_u_isnormal(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)((fpclass_(a)==4)); }
static uint64_t m_u_isnormalf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)((fpclass_(a)==4)); }
static uint64_t m_u_signbit(qa_ctx *q) { MA; double a = M_D(); return (uint64_t)(int64_t)((int)(qm_bits_(a)>>63)); }
static uint64_t m_u_signbitf(qa_ctx *q) { MA; double a = M_F(); return (uint64_t)(int64_t)((int)(qm_bits_(a)>>63)); }
static uint64_t m_fma(qa_ctx *q) { MA; double a = M_D(), b = M_D(), c = M_D(); return M_RD(a*b+c); }
static uint64_t m_ldexp(qa_ctx *q) { MA; double a = M_D(); int i = (int)M_I(); return M_RD(qm_ldexp(a,i)); }
static uint64_t m_scalbn(qa_ctx *q) { MA; double a = M_D(); int i = (int)M_I(); return M_RD(qm_ldexp(a,i)); }
static uint64_t m_scalbln(qa_ctx *q) { MA; double a = M_D(); long i = (long)M_I(); return M_RD(qm_ldexp(a,(int)i)); }
static uint64_t m_frexp(qa_ctx *q) { MA; double a = M_D(); uint64_t p = M_I(); int e = 0; double r = qm_frexp(a,&e); if (p) qa_wr32(q,p,(uint32_t)e); return M_RD(r); }
static uint64_t m_modf(qa_ctx *q) { MA; double a = M_D(); uint64_t p = M_I(); double ip = 0; double r = qm_modf(a,&ip); if (p) M_STD(p,ip); return M_RD(r); }
static uint64_t m_remquo(qa_ctx *q) { MA; double a = M_D(), b = M_D(); uint64_t p = M_I(); int e = 0; double r = qm_remquo(a,b,&e); if (p) qa_wr32(q,p,(uint32_t)e); return M_RD(r); }
static uint64_t m_sincos(qa_ctx *q) { MA; double a = M_D(); uint64_t p1 = M_I(), p2 = M_I(); if (p1) M_STD(p1,qm_sin(a)); if (p2) M_STD(p2,qm_cos(a)); return 0; }
static uint64_t m_nan(qa_ctx *q) { (void)q; return M_RD(qnan_()); }
static uint64_t m_fmaf(qa_ctx *q) { MA; double a = M_F(), b = M_F(), c = M_F(); return M_RF(a*b+c); }
static uint64_t m_ldexpf(qa_ctx *q) { MA; double a = M_F(); int i = (int)M_I(); return M_RF(qm_ldexp(a,i)); }
static uint64_t m_scalbnf(qa_ctx *q) { MA; double a = M_F(); int i = (int)M_I(); return M_RF(qm_ldexp(a,i)); }
static uint64_t m_scalblnf(qa_ctx *q) { MA; double a = M_F(); long i = (long)M_I(); return M_RF(qm_ldexp(a,(int)i)); }
static uint64_t m_frexpf(qa_ctx *q) { MA; double a = M_F(); uint64_t p = M_I(); int e = 0; double r = qm_frexp(a,&e); if (p) qa_wr32(q,p,(uint32_t)e); return M_RF(r); }
static uint64_t m_modff(qa_ctx *q) { MA; double a = M_F(); uint64_t p = M_I(); double ip = 0; double r = qm_modf(a,&ip); if (p) M_STF(p,ip); return M_RF(r); }
static uint64_t m_remquof(qa_ctx *q) { MA; double a = M_F(), b = M_F(); uint64_t p = M_I(); int e = 0; double r = qm_remquo(a,b,&e); if (p) qa_wr32(q,p,(uint32_t)e); return M_RF(r); }
static uint64_t m_sincosf(qa_ctx *q) { MA; double a = M_F(); uint64_t p1 = M_I(), p2 = M_I(); if (p1) M_STF(p1,qm_sin(a)); if (p2) M_STF(p2,qm_cos(a)); return 0; }
static uint64_t m_nanf(qa_ctx *q) { (void)q; return M_RF(qnan_()); }
static uint64_t m_feclearexcept(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_feraiseexcept(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fesetexceptflag(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fetestexcept(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fegetround(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fesetround(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fegetenv(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_feholdexcept(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fesetenv(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_feupdateenv(qa_ctx *q) { (void)q; return 0; }
static uint64_t m_fegetexceptflag(qa_ctx *q) { (void)q; return 0; }
#define M_IMPL { "acos", m_acos }, { "acosf", m_acosf }, { "asin", m_asin }, { "asinf", m_asinf }, { "atan", m_atan }, { "atanf", m_atanf }, { "cos", m_cos }, { "cosf", m_cosf }, { "sin", m_sin }, { "sinf", m_sinf }, { "tan", m_tan }, { "tanf", m_tanf }, { "acosh", m_acosh }, { "acoshf", m_acoshf }, { "asinh", m_asinh }, { "asinhf", m_asinhf }, { "atanh", m_atanh }, { "atanhf", m_atanhf }, { "cosh", m_cosh }, { "coshf", m_coshf }, { "sinh", m_sinh }, { "sinhf", m_sinhf }, { "tanh", m_tanh }, { "tanhf", m_tanhf }, { "exp", m_exp }, { "expf", m_expf }, { "exp2", m_exp2 }, { "exp2f", m_exp2f }, { "expm1", m_expm1 }, { "expm1f", m_expm1f }, { "log", m_log }, { "logf", m_logf }, { "log10", m_log10 }, { "log10f", m_log10f }, { "log1p", m_log1p }, { "log1pf", m_log1pf }, { "log2", m_log2 }, { "log2f", m_log2f }, { "logb", m_logb }, { "logbf", m_logbf }, { "cbrt", m_cbrt }, { "cbrtf", m_cbrtf }, { "fabs", m_fabs }, { "fabsf", m_fabsf }, { "sqrt", m_sqrt }, { "sqrtf", m_sqrtf }, { "erf", m_erf }, { "erff", m_erff }, { "erfc", m_erfc }, { "erfcf", m_erfcf }, { "tgamma", m_tgamma }, { "tgammaf", m_tgammaf }, { "ceil", m_ceil }, { "ceilf", m_ceilf }, { "floor", m_floor }, { "floorf", m_floorf }, { "nearbyint", m_nearbyint }, { "nearbyintf", m_nearbyintf }, { "rint", m_rint }, { "rintf", m_rintf }, { "round", m_round }, { "roundf", m_roundf }, { "trunc", m_trunc }, { "truncf", m_truncf }, { "significand", m_significand }, { "significandf", m_significandf }, { "atan2", m_atan2 }, { "atan2f", m_atan2f }, { "hypot", m_hypot }, { "hypotf", m_hypotf }, { "pow", m_pow }, { "powf", m_powf }, { "fmod", m_fmod }, { "fmodf", m_fmodf }, { "remainder", m_remainder }, { "remainderf", m_remainderf }, { "copysign", m_copysign }, { "copysignf", m_copysignf }, { "nextafter", m_nextafter }, { "nextafterf", m_nextafterf }, { "fdim", m_fdim }, { "fdimf", m_fdimf }, { "fmax", m_fmax }, { "fmaxf", m_fmaxf }, { "fmin", m_fmin }, { "fminf", m_fminf }, { "scalb", m_scalb }, { "scalbf", m_scalbf }, { "ilogb", m_ilogb }, { "ilogbf", m_ilogbf }, { "lrint", m_lrint }, { "lrintf", m_lrintf }, { "llrint", m_llrint }, { "llrintf", m_llrintf }, { "lround", m_lround }, { "lroundf", m_lroundf }, { "llround", m_llround }, { "llroundf", m_llroundf }, { "__fpclassifyd", m_u_fpclassifyd }, { "__fpclassifyf", m_u_fpclassifyf }, { "__isfinite", m_u_isfinite }, { "__isfinitef", m_u_isfinitef }, { "__isinf", m_u_isinf }, { "__isinff", m_u_isinff }, { "__isnan", m_u_isnan }, { "__isnanf", m_u_isnanf }, { "__isnormal", m_u_isnormal }, { "__isnormalf", m_u_isnormalf }, { "__signbit", m_u_signbit }, { "__signbitf", m_u_signbitf }, { "fma", m_fma }, { "ldexp", m_ldexp }, { "scalbn", m_scalbn }, { "scalbln", m_scalbln }, { "frexp", m_frexp }, { "modf", m_modf }, { "remquo", m_remquo }, { "sincos", m_sincos }, { "nan", m_nan }, { "fmaf", m_fmaf }, { "ldexpf", m_ldexpf }, { "scalbnf", m_scalbnf }, { "scalblnf", m_scalblnf }, { "frexpf", m_frexpf }, { "modff", m_modff }, { "remquof", m_remquof }, { "sincosf", m_sincosf }, { "nanf", m_nanf }, { "feclearexcept", m_feclearexcept }, { "feraiseexcept", m_feraiseexcept }, { "fesetexceptflag", m_fesetexceptflag }, { "fetestexcept", m_fetestexcept }, { "fegetround", m_fegetround }, { "fesetround", m_fesetround }, { "fegetenv", m_fegetenv }, { "feholdexcept", m_feholdexcept }, { "fesetenv", m_fesetenv }, { "feupdateenv", m_feupdateenv }, { "fegetexceptflag", m_fegetexceptflag }
