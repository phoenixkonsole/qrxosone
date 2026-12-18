/* QRX OS One - qrx86core x87 FPU (host doubles), shared by the IA-32 core (qrx86core.c)
 * and the x86-64 core (qrx64core.c). Included after the decoder and memory accessors;
 * X87_ADDR is the guest address type of the including core. */
#ifndef X87_ADDR
#define X87_ADDR uint32_t
#endif
/* ======================================================================= x87 */
#define ST(i) c->st[(c->top + (i)) & 7]
static void fpush(x86cpu *c, double v)
{
    c->top = (c->top - 1) & 7;
    c->st[c->top] = v;
    c->st_exact[c->top] = 0;
    c->ftw &= (uint16_t)~(3u << (c->top * 2));
}
static void fpop(x86cpu *c)
{
    c->ftw |= (uint16_t)(3u << (c->top * 2));
    c->top = (c->top + 1) & 7;
}
static void fset_cc(x86cpu *c, int c3, int c2, int c1, int c0)
{
    c->fsw = (uint16_t)((c->fsw & ~0x4700u) | (c3 ? 0x4000u : 0) | (c2 ? 0x400u : 0) | (c1 ? 0x200u : 0) | (c0 ? 0x100u : 0));
}
static void fcompare(x86cpu *c, double a, double b)
{
    if (a != a || b != b) fset_cc(c, 1, 1, 0, 1);
    else if (a > b) fset_cc(c, 0, 0, 0, 0);
    else if (a < b) fset_cc(c, 0, 0, 0, 1);
    else fset_cc(c, 1, 0, 0, 0);
}
static void fcomi(x86cpu *c, double a, double b)
{
    uint32_t v;
    if (a != a || b != b) v = X86_ZF | X86_PF | X86_CF;
    else if (a > b) v = 0;
    else if (a < b) v = X86_CF;
    else v = X86_ZF;
    set_arith(c, X86_ZF | X86_PF | X86_CF | X86_OF | X86_SF | X86_AF, v);
}
static double fround(x86cpu *c, double v)
{
    double f;
    switch ((c->fcw >> 10) & 3) {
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
static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static uint64_t m_r64(x86cpu *c, X87_ADDR a) { return (uint64_t)m_r32(c, a) | ((uint64_t)m_r32(c, a + 4) << 32); }
static void m_w64(x86cpu *c, X87_ADDR a, uint64_t v) { m_w32(c, a, (uint32_t)v); m_w32(c, a + 4, (uint32_t)(v >> 32)); }

static double bits2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
#define X87_INDEFINITE 0xFFF8000000000000ull
static double ld80(x86cpu *c, X87_ADDR a)
{
    uint64_t man = m_r64(c, a);
    uint16_t se = m_r16(c, a + 8);
    int e = se & 0x7FFF, neg = se >> 15;
    double v;
    if (e == 0 && man == 0) v = 0.0;
    else if (e == 0x7FFF) v = (man << 1) ? bits2d(0x7FF8000000000000ull | ((man >> 11) & 0xFFFFFFFFFFFFFull)) : bits2d(0x7FF0000000000000ull);
    else v = ldexp((double)man, e - 16383 - 63);
    return neg ? -v : v;
}
static void st80(x86cpu *c, X87_ADDR a, double v)
{
    uint64_t man = 0;
    int e = 0, neg = signbit(v) ? 1 : 0;
    if (neg) v = -v;
    if (v != v) { e = 0x7FFF; man = 0xC000000000000000ull; }
    else if (isinf(v)) { e = 0x7FFF; man = 0x8000000000000000ull; }
    else if (v != 0.0) {
        int ex;
        double fr = frexp(v, &ex);            /* v = fr * 2^ex, 0.5 <= fr < 1 */
        man = x86_d2u64(ldexp(fr, 64));
        e = ex - 1 + 16383;
    }
    m_w64(c, a, man);
    m_w16(c, a + 8, (uint16_t)(e | (neg << 15)));
}
static int64_t fto_int(x86cpu *c, double v, int bits, int trunc)
{
    double r = trunc ? (v < 0 ? ceil(v) : floor(v)) : fround(c, v);
    double lim = bits == 16 ? 32768.0 : bits == 32 ? 2147483648.0 : 9223372036854775808.0;
    if (r != r || r >= lim || r < -lim) return bits == 16 ? -32768 : bits == 32 ? (int64_t)INT32_MIN : INT64_MIN;
    return x86_d2i64(r);
}
/* x87 NaN semantics, independent of the host FPU (the 68k FPU's default NaN is
 * 7FFF...FFFF, x86 uses the negative "real indefinite" FFF8000000000000) */
static double nanfix(double r, double a, double b)
{
    uint64_t ua, ub;
    int na, nb;
    if (r == r) return r;
    memcpy(&ua, &a, 8); memcpy(&ub, &b, 8);
    na = a != a; nb = b != b;
    if (na && nb) return bits2d(((ua & 0xFFFFFFFFFFFFFull) >= (ub & 0xFFFFFFFFFFFFFull) ? ua : ub) | 0x0008000000000000ull);
    if (na) return bits2d(ua | 0x0008000000000000ull);
    if (nb) return bits2d(ub | 0x0008000000000000ull);
    return bits2d(X87_INDEFINITE);
}
static void fpu_arith(double *dst, double src, int op)
{
    double a = *dst;
    switch (op) {
    case 0: *dst = *dst + src; break;
    case 1: *dst = *dst * src; break;
    case 4: *dst = *dst - src; break;
    case 5: *dst = src - *dst; break;
    case 6: *dst = *dst / src; break;
    case 7: *dst = src / *dst; break;
    }
    *dst = nanfix(*dst, a, src);
}
static void fxam(x86cpu *c)
{
    /* classify by bit pattern only (host FPU compares on NaN/inf are not trusted) */
    uint64_t u = d2u(ST(0));
    uint64_t ex = (u >> 52) & 0x7FF, mant = u & 0xFFFFFFFFFFFFFull;
    int empty = ((c->ftw >> (c->top * 2)) & 3) == 3;
    int sign = (int)(u >> 63);
    if (empty) fset_cc(c, 1, 0, sign, 1);
    else if (ex == 0x7FF && mant) fset_cc(c, 0, 0, sign, 1);          /* NaN */
    else if (ex == 0x7FF) fset_cc(c, 0, 1, sign, 1);                  /* infinity */
    else if (!ex && !mant) fset_cc(c, 1, 0, sign, 0);                 /* zero */
    else if (!ex) fset_cc(c, 1, 1, sign, 0);                          /* denormal */
    else fset_cc(c, 0, 1, sign, 0);
}

/* FSIN/FCOS/FPTAN/FSINCOS: |x| >= 2^63 leaves ST(0) unchanged with C2 = 1; inf -> default NaN */
static int trig_range(x86cpu *c)
{
    double v = ST(0);
    if (isinf(v)) { ST(0) = bits2d(X87_INDEFINITE); fset_cc(c, 0, 0, 0, 0); return 1; }
    if (fabs(v) >= 9223372036854775808.0) { fset_cc(c, 0, 1, 0, 0); return 1; }
    return 0;
}

/* D9 E0..FF without a memory operand (constants, FXAM, transcendental and the like): only the
 * x87 state. 0 for a code that is not one of these. The host JIT calls it directly. */
static int fpu_d9_misc(x86cpu *c, uint8_t sub)
{
            switch (sub) {
            case 0xD0: return 1;                                         /* FNOP */
            case 0xE0: ST(0) = -ST(0); return 1;
            case 0xE1: ST(0) = fabs(ST(0)); return 1;
            case 0xE4: fcompare(c, ST(0), 0.0); return 1;
            case 0xE5: fxam(c); return 1;
            case 0xE8: fpush(c, 1.0); return 1;
            case 0xE9: fpush(c, 3.321928094887362347870); return 1;     /* log2(10) */
            case 0xEA: fpush(c, 1.442695040888963407360); return 1;     /* log2(e) */
            case 0xEB: fpush(c, 3.141592653589793238463); return 1;
            case 0xEC: fpush(c, 0.301029995663981195214); return 1;     /* log10(2) */
            case 0xED: fpush(c, 0.693147180559945309417); return 1;     /* ln(2) */
            case 0xEE: fpush(c, 0.0); return 1;
            case 0xF0: { double a = ST(0); ST(0) = nanfix(expm1(a * 0.693147180559945309417), a, a); return 1; }
            case 0xF1: { double a = ST(0), b = ST(1); ST(1) = nanfix(b * (log(a) / 0.693147180559945309417), a, b); fpop(c); return 1; }
            case 0xF2: if (trig_range(c)) return 1; { double a = ST(0); ST(0) = nanfix(tan(a), a, a); } fpush(c, 1.0); fset_cc(c, 0, 0, 0, 0); return 1;
            case 0xF3: { double a = ST(0), b = ST(1); ST(1) = nanfix(atan2(b, a), a, b); fpop(c); return 1; }
            case 0xF4: {                                               /* FXTRACT */
                double v = ST(0);
                if (isnan(v)) { fpush(c, v); return 1; }
                if (isinf(v)) { ST(0) = INFINITY; fpush(c, v); return 1; }      /* exponent +inf, significand v */
                if (v == 0.0) { ST(0) = -INFINITY; fpush(c, v); return 1; }     /* exponent -inf, significand v */
                int e = 0; double fr = frexp(v, &e); ST(0) = (double)(e - 1); fpush(c, fr * 2.0); return 1;
            }
            case 0xF5: case 0xF8: {
                double a = ST(0), b = ST(1), r, q;
                r = sub == 0xF8 ? fmod(a, b) : remainder(a, b);
                q = (a - r) / b;
                ST(0) = r;
                { int64_t qi = fabs(q) < 9.2e18 ? x86_d2i64(fabs(q)) : 0; fset_cc(c, (qi >> 1) & 1, 0, qi & 1, (qi >> 2) & 1); }
                return 1;
            }
            case 0xF6: c->top = (c->top - 1) & 7; return 1;
            case 0xF7: c->top = (c->top + 1) & 7; return 1;
            case 0xF9: { double a = ST(0), b = ST(1); ST(1) = nanfix(b * (log1p(a) / 0.693147180559945309417), a, b); fpop(c); return 1; }
            case 0xFA: { double a = ST(0); ST(0) = nanfix(a < 0 ? bits2d(X87_INDEFINITE) : qm_sqrt(a), a, a); return 1; }
            case 0xFB: { double v = ST(0); if (trig_range(c)) return 1; ST(0) = nanfix(sin(v), v, v); fpush(c, nanfix(cos(v), v, v)); fset_cc(c, 0, 0, 0, 0); return 1; }
            case 0xFC: ST(0) = fround(c, ST(0)); return 1;
            case 0xFD: { double s = ST(1); s = s < 0 ? ceil(s) : floor(s); ST(0) = ldexp(ST(0), (int)s); return 1; }
            case 0xFE: if (trig_range(c)) return 1; { double a = ST(0); ST(0) = nanfix(sin(a), a, a); } fset_cc(c, 0, 0, 0, 0); return 1;
            case 0xFF: if (trig_range(c)) return 1; { double a = ST(0); ST(0) = nanfix(cos(a), a, a); } fset_cc(c, 0, 0, 0, 0); return 1;
            }
    return 0;
}

static void fpu_exec(x86cpu *c, const prefix_t *p, uint8_t op)
{
    modrm_t m;
    int grp;
    decode_modrm(c, p, &m);
    grp = m.reg;
    if (!m.isreg) {
        X87_ADDR a = m.addr;
        switch (op) {
        case 0xD8: case 0xDC: case 0xDA: case 0xDE: {
            double v;
            if (op == 0xD8) v = u2f(m_r32(c, a));
            else if (op == 0xDC) v = u2d(m_r64(c, a));
            else if (op == 0xDA) v = (double)(int32_t)m_r32(c, a);
            else v = (double)(int16_t)m_r16(c, a);
            if (grp == 2 || grp == 3) { fcompare(c, ST(0), v); if (grp == 3) fpop(c); }
            else fpu_arith(&ST(0), v, grp);
            return;
        }
        case 0xD9:
            switch (grp) {
            case 0: fpush(c, u2f(m_r32(c, a))); return;
            case 2: m_w32(c, a, f2u((float)ST(0))); return;
            case 3: m_w32(c, a, f2u((float)ST(0))); fpop(c); return;
            case 4: { /* FLDENV: 28 bytes, protected 32-bit format */
                c->fcw = m_r16(c, a); c->fsw = m_r16(c, a + 4); c->top = (c->fsw >> 11) & 7; c->ftw = m_r16(c, a + 8); return; }
            case 5: c->fcw = m_r16(c, a); return;
            case 6: { int i; uint16_t sw = (uint16_t)((c->fsw & ~0x3800u) | (c->top << 11));
                m_w32(c, a, c->fcw | 0xFFFF0000u); m_w32(c, a + 4, sw | 0xFFFF0000u); m_w32(c, a + 8, c->ftw | 0xFFFF0000u);
                for (i = 12; i < 28; i += 4) m_w32(c, a + i, 0);
                return; }
            case 7: m_w16(c, a, c->fcw); return;
            }
            break;
        case 0xDB:
            switch (grp) {
            case 0: fpush(c, (double)(int32_t)m_r32(c, a)); return;
            case 1: m_w32(c, a, (uint32_t)(int32_t)fto_int(c, ST(0), 32, 1)); fpop(c); return;
            case 2: m_w32(c, a, (uint32_t)(int32_t)fto_int(c, ST(0), 32, 0)); return;
            case 3: m_w32(c, a, (uint32_t)(int32_t)fto_int(c, ST(0), 32, 0)); fpop(c); return;
            case 5: fpush(c, ld80(c, a)); return;
            case 7: st80(c, a, ST(0)); fpop(c); return;
            }
            break;
        case 0xDD:
            switch (grp) {
            case 0: fpush(c, u2d(m_r64(c, a))); return;
            case 1: m_w64(c, a, (uint64_t)fto_int(c, ST(0), 64, 1)); fpop(c); return;
            case 2: m_w64(c, a, d2u(ST(0))); return;
            case 3: m_w64(c, a, d2u(ST(0))); fpop(c); return;
            case 4: { int i; /* FRSTOR (108 bytes) */
                c->fcw = m_r16(c, a); c->fsw = m_r16(c, a + 4); c->top = (c->fsw >> 11) & 7; c->ftw = m_r16(c, a + 8);
                for (i = 0; i < 8; i++) c->st[(c->top + i) & 7] = ld80(c, a + 28 + i * 10);
                return; }
            case 6: { int i; uint16_t sw = (uint16_t)((c->fsw & ~0x3800u) | (c->top << 11));
                m_w32(c, a, c->fcw | 0xFFFF0000u); m_w32(c, a + 4, sw | 0xFFFF0000u); m_w32(c, a + 8, c->ftw | 0xFFFF0000u);
                for (i = 12; i < 28; i += 4) m_w32(c, a + i, 0);
                for (i = 0; i < 8; i++) st80(c, a + 28 + i * 10, c->st[(c->top + i) & 7]);
                c->fcw = 0x037F; c->fsw = 0; c->ftw = 0xFFFF; c->top = 0; return; }
            case 7: m_w16(c, a, (uint16_t)((c->fsw & ~0x3800u) | (c->top << 11))); return;
            }
            break;
        case 0xDF:
            switch (grp) {
            case 0: fpush(c, (double)(int16_t)m_r16(c, a)); return;
            case 1: m_w16(c, a, (uint16_t)(int16_t)fto_int(c, ST(0), 16, 1)); fpop(c); return;
            case 2: m_w16(c, a, (uint16_t)(int16_t)fto_int(c, ST(0), 16, 0)); return;
            case 3: m_w16(c, a, (uint16_t)(int16_t)fto_int(c, ST(0), 16, 0)); fpop(c); return;
            case 5: {
                int64_t v = (int64_t)m_r64(c, a);
                fpush(c, (double)v);
                c->st_int[c->top] = v; c->st_was[c->top] = c->st[c->top]; c->st_exact[c->top] = 1;
                return; }
            case 4: {                                        /* FBLD m80bcd: 18 digits, sign in byte 9 */
                int i; double v = 0;
                for (i = 8; i >= 0; i--) { uint8_t b = m_r8(c, a + (unsigned)i); v = v * 100.0 + (double)((b >> 4) * 10 + (b & 15)); }
                fpush(c, (m_r8(c, a + 9) & 0x80) ? -v : v);
                return; }
            case 6: {                                        /* FBSTP m80bcd, rounded as the control word says */
                int64_t v = fto_int(c, ST(0), 64, 0);
                uint64_t u = v < 0 ? (uint64_t)-v : (uint64_t)v;
                int i;
                if (u > 999999999999999999ull) {             /* out of range: the packed-BCD indefinite */
                    for (i = 0; i < 7; i++) m_w8(c, a + (unsigned)i, 0);
                    m_w8(c, a + 7, 0xC0); m_w8(c, a + 8, 0xFF); m_w8(c, a + 9, 0xFF);
                } else {
                    for (i = 0; i < 9; i++) { uint8_t lo = (uint8_t)(u % 10); u /= 10; m_w8(c, a + (unsigned)i, (uint8_t)(((u % 10) << 4) | lo)); u /= 10; }
                    m_w8(c, a + 9, v < 0 ? 0x80 : 0);
                }
                fpop(c);
                return; }
            case 7:
                if (c->st_exact[c->top] && !memcmp(&c->st_was[c->top], &c->st[c->top], sizeof(double))) m_w64(c, a, (uint64_t)c->st_int[c->top]);
                else m_w64(c, a, (uint64_t)fto_int(c, ST(0), 64, 0));
                fpop(c);
                return;
            }
            break;
        }
        FAULT(c, X86_FAULT_UD, c->cur_eip, "unsupported x87 memory form");
    }
    /* register forms */
    {
        int i = m.rm;
        uint8_t sub = (uint8_t)(0xC0 | (m.reg << 3) | m.rm);
        switch (op) {
        case 0xD8:
            if (grp == 2 || grp == 3) { fcompare(c, ST(0), ST(i)); if (grp == 3) fpop(c); }
            else fpu_arith(&ST(0), ST(i), grp);
            return;
        case 0xDC:
            if (grp == 2 || grp == 3) { fcompare(c, ST(0), ST(i)); if (grp == 3) fpop(c); return; }
            { static const int map[8] = { 0, 1, 2, 3, 5, 4, 7, 6 }; fpu_arith(&ST(i), ST(0), map[grp]); }
            return;
        case 0xDE:
            if (grp == 3 && i == 1) { fcompare(c, ST(0), ST(1)); fpop(c); fpop(c); return; }
            { static const int map[8] = { 0, 1, 2, 3, 5, 4, 7, 6 }; fpu_arith(&ST(i), ST(0), map[grp]); fpop(c); }
            return;
        case 0xD9:
            if (grp == 0) { double v = ST(i); fpush(c, v); return; }
            if (grp == 1) {
                double t = ST(0);
                int p0 = c->top & 7, pi = (c->top + i) & 7;
                int64_t si = c->st_int[p0];
                double sw = c->st_was[p0];
                uint8_t se = c->st_exact[p0];
                ST(0) = ST(i); ST(i) = t;
                c->st_int[p0] = c->st_int[pi]; c->st_was[p0] = c->st_was[pi]; c->st_exact[p0] = c->st_exact[pi];
                c->st_int[pi] = si; c->st_was[pi] = sw; c->st_exact[pi] = se;
                return;
            }
            if (fpu_d9_misc(c, sub)) return;
            break;
        case 0xDA:
            if (grp <= 3) {     /* FCMOVB/E/BE/U */
                static const int cc[4] = { 2, 4, 6, 10 };
                if (cond(c, cc[grp])) ST(0) = ST(i);
                return;
            }
            if (sub == 0xE9) { fcompare(c, ST(0), ST(1)); fpop(c); fpop(c); return; }   /* FUCOMPP */
            break;
        case 0xDB:
            if (grp <= 3) {     /* FCMOVNB/NE/NBE/NU */
                static const int cc[4] = { 3, 5, 7, 11 };
                if (cond(c, cc[grp])) ST(0) = ST(i);
                return;
            }
            if (sub == 0xE2) { c->fsw &= 0x7F00u; return; }                              /* FNCLEX */
            if (sub == 0xE3) { c->fcw = 0x037F; c->fsw = 0; c->ftw = 0xFFFF; c->top = 0; return; } /* FNINIT */
            if (grp == 5 || grp == 6) { fcomi(c, ST(0), ST(i)); return; }               /* FUCOMI/FCOMI */
            if (sub == 0xE0 || sub == 0xE1 || sub == 0xE4) return;                       /* FENI/FDISI/FSETPM */
            break;
        case 0xDD:
            if (grp == 0) { c->ftw |= (uint16_t)(3u << (((c->top + i) & 7) * 2)); return; }  /* FFREE */
            if (grp == 2) { ST(i) = ST(0); return; }
            if (grp == 3) { ST(i) = ST(0); fpop(c); return; }
            if (grp == 4 || grp == 5) { fcompare(c, ST(0), ST(i)); if (grp == 5) fpop(c); return; }
            break;
        case 0xDF:
            if (sub == 0xE0) { reg_set(c, X86_EAX, 16, (uint16_t)((c->fsw & ~0x3800u) | (c->top << 11))); return; }
            if (grp == 5 || grp == 6) { fcomi(c, ST(0), ST(i)); fpop(c); return; }      /* FUCOMIP/FCOMIP */
            if (grp == 0) { c->ftw |= (uint16_t)(3u << (((c->top + i) & 7) * 2)); fpop(c); return; }
            break;
        }
    }
    FAULT(c, X86_FAULT_UD, c->cur_eip, "unsupported x87 register form");
}

