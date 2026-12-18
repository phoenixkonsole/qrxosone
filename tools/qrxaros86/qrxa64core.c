/*
 * qrxa64core: the AArch64 interpreter of QRXAROS86 (see qrxa64core.h).
 *
 * Decoding follows the A64 encoding index of the Arm ARM: data processing (immediate), branches,
 * exceptions and system, loads and stores, data processing (register), scalar floating point and
 * Advanced SIMD. Guest memory is little endian and read byte by byte where an access is not
 * aligned to its page, so the same code runs on the big-endian 68100EC64.
 */
#include "qrxa64core.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef a64cpu C;

/* ------------------------------------------------------------------ memory */
void a64_init(a64cpu *c)
{
    memset(c, 0, sizeof(*c));
    c->excl_addr = (uint64_t)-1;
}

void a64_free(a64cpu *c)
{
    unsigned i, k;
    for (i = 0; i < A64_L1; i++)
        if (c->l1[i]) {
            for (k = 0; k < A64_L2; k++)
                free(c->l1[i][k]);
            free(c->l1[i]);
            c->l1[i] = NULL;
        }
}

int a64_map(a64cpu *c, uint64_t addr, uint64_t size)
{
    uint64_t a = addr & ~(uint64_t)0xFFF, end = addr + size;
    if (end > 0x100000000ull)
        return 0;
    for (; a < end; a += 4096) {
        uint8_t ***l2 = &c->l1[a >> 22];
        uint8_t **pp;
        if (!*l2 && !(*l2 = (uint8_t **)calloc(A64_L2, sizeof(uint8_t *))))
            return 0;
        pp = &(*l2)[(a >> 12) & (A64_L2 - 1)];
        if (!*pp && !(*pp = (uint8_t *)calloc(1, 4096)))
            return 0;
    }
    return 1;
}

static inline uint8_t *hp(C *c, uint64_t a)
{
    uint8_t **l2;
    uint8_t *p;
    if (a >> 32)
        return NULL;
    l2 = c->l1[a >> 22];
    if (!l2)
        return NULL;
    p = l2[(a >> 12) & (A64_L2 - 1)];
    return p ? p + (a & 0xFFF) : NULL;
}

uint8_t *a64_host_ptr(a64cpu *c, uint64_t addr) { return hp(c, addr); }

int a64_read_mem(a64cpu *c, uint64_t addr, void *dst, uint64_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n) {
        uint8_t *p = hp(c, addr);
        uint64_t k = 4096 - (addr & 0xFFF);
        if (!p)
            return 0;
        if (k > n) k = n;
        memcpy(d, p, k);
        d += k; addr += k; n -= k;
    }
    return 1;
}

int a64_write_mem(a64cpu *c, uint64_t addr, const void *src, uint64_t n)
{
    const uint8_t *s = (const uint8_t *)src;
    while (n) {
        uint8_t *p = hp(c, addr);
        uint64_t k = 4096 - (addr & 0xFFF);
        if (!p)
            return 0;
        if (k > n) k = n;
        memcpy(p, s, k);
        s += k; addr += k; n -= k;
    }
    return 1;
}

static void fault(C *c, uint64_t a)
{
    c->fault = A64_FAULT;
    c->fault_addr = a;
    longjmp(*(jmp_buf *)c->jb, 1);
}

static uint64_t rd(C *c, uint64_t a, unsigned size)
{
    uint8_t *p = hp(c, a), b[8];
    uint64_t v = 0;
    unsigned i;
    if (p && (a & 0xFFF) + size <= 4096) {
        for (i = size; i--;)
            v = v << 8 | p[i];
        return v;
    }
    for (i = 0; i < size; i++) {
        uint8_t *q = hp(c, a + i);
        if (!q) fault(c, a + i);
        b[i] = *q;
    }
    for (i = size; i--;)
        v = v << 8 | b[i];
    return v;
}

static void wr(C *c, uint64_t a, unsigned size, uint64_t v)
{
    uint8_t *p = hp(c, a);
    unsigned i;
    if (p && (a & 0xFFF) + size <= 4096) {
        for (i = 0; i < size; i++, v >>= 8)
            p[i] = (uint8_t)v;
        return;
    }
    for (i = 0; i < size; i++)
        if (!hp(c, a + i)) fault(c, a + i);
    for (i = 0; i < size; i++, v >>= 8)
        *hp(c, a + i) = (uint8_t)v;
}

/* ---------------------------------------------------------------- registers */
#define BITS(x, hi, lo) (((x) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u))
#define BIT(x, n) (((x) >> (n)) & 1u)

static inline uint64_t X(C *c, unsigned r) { return r == 31 ? 0 : c->x[r]; }
static inline uint64_t XS(C *c, unsigned r) { return r == 31 ? c->sp : c->x[r]; }
static inline void SX(C *c, unsigned r, uint64_t v) { if (r != 31) c->x[r] = v; }
static inline void SXS(C *c, unsigned r, uint64_t v) { if (r == 31) c->sp = v; else c->x[r] = v; }
static inline uint64_t trunc_sf(uint64_t v, int sf) { return sf ? v : (uint32_t)v; }
static inline uint64_t sext(uint64_t v, unsigned bits) { return bits >= 64 ? v : (uint64_t)((int64_t)(v << (64 - bits)) >> (64 - bits)); }
static inline uint64_t ones(unsigned n) { return n >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << n) - 1); }

static void set_nzcv(C *c, unsigned f) { c->n = f >> 3 & 1; c->z = f >> 2 & 1; c->cv_c = f >> 1 & 1; c->v = f & 1; }
static unsigned get_nzcv(C *c) { return c->n << 3 | c->z << 2 | c->cv_c << 1 | c->v; }

static int cond(C *c, unsigned cd)
{
    int r;
    switch (cd >> 1) {
    case 0: r = c->z; break;
    case 1: r = c->cv_c; break;
    case 2: r = c->n; break;
    case 3: r = c->v; break;
    case 4: r = c->cv_c && !c->z; break;
    case 5: r = c->n == c->v; break;
    case 6: r = c->n == c->v && !c->z; break;
    default: r = 1;
    }
    if ((cd & 1) && cd != 15) r = !r;
    return r;
}

static uint64_t addc(C *c, uint64_t a, uint64_t b, unsigned cin, int sf, int setf)
{
    uint64_t r;
    if (sf) {
        uint64_t r1 = a + b;
        unsigned c1 = r1 < a;
        r = r1 + cin;
        if (setf) {
            c->cv_c = c1 | (r < r1);
            c->v = (unsigned)(((a ^ r) & (b ^ r)) >> 63);
            c->n = (unsigned)(r >> 63);
            c->z = r == 0;
        }
    } else {
        uint64_t w = (uint64_t)(uint32_t)a + (uint32_t)b + cin;
        r = (uint32_t)w;
        if (setf) {
            c->cv_c = (unsigned)(w >> 32) & 1;
            c->v = (unsigned)((((uint32_t)a ^ (uint32_t)r) & ((uint32_t)b ^ (uint32_t)r)) >> 31);
            c->n = (unsigned)(r >> 31);
            c->z = r == 0;
        }
    }
    return r;
}

static uint64_t shift_reg(uint64_t v, unsigned type, unsigned amt, int sf)
{
    unsigned w = sf ? 64 : 32;
    v = trunc_sf(v, sf);
    amt %= w;
    if (!amt) return v;
    switch (type) {
    case 0: return trunc_sf(v << amt, sf);
    case 1: return v >> amt;
    case 2: return sf ? (uint64_t)((int64_t)v >> amt) : (uint32_t)((int32_t)(uint32_t)v >> amt);
    default: return trunc_sf(v >> amt | v << (w - amt), sf);
    }
}

static uint64_t extend_reg(uint64_t v, unsigned opt, unsigned sh)
{
    switch (opt) {
    case 0: v = (uint8_t)v; break;
    case 1: v = (uint16_t)v; break;
    case 2: v = (uint32_t)v; break;
    case 4: v = (uint64_t)(int64_t)(int8_t)v; break;
    case 5: v = (uint64_t)(int64_t)(int16_t)v; break;
    case 6: v = (uint64_t)(int64_t)(int32_t)v; break;
    default: break;
    }
    return v << sh;
}

static uint64_t ror_e(uint64_t v, unsigned r, unsigned e)
{
    v &= ones(e);
    r %= e;
    return r ? ((v >> r) | (v << (e - r))) & ones(e) : v;
}

static uint64_t replicate(uint64_t v, unsigned e)
{
    while (e < 64) { v |= v << e; e *= 2; }
    return v;
}

/* DecodeBitMasks: 0 when reserved */
static int bitmasks(unsigned N, unsigned imms, unsigned immr, int immediate, unsigned dsize, uint64_t *wm, uint64_t *tm)
{
    unsigned x = N << 6 | (~imms & 0x3F), len = 0, levels, S, R, esize, d;
    int i;
    for (i = 6; i >= 0; i--) if (x >> i & 1) { len = (unsigned)i; break; }
    if (i < 0 || len < 1) return 0;
    levels = (1u << len) - 1;
    if (immediate && (imms & levels) == levels) return 0;
    S = imms & levels;
    R = immr & levels;
    esize = 1u << len;
    if (esize > dsize) return 0;
    d = (S - R) & levels;
    *wm = replicate(ror_e(ones(S + 1), R, esize), esize) & ones(dsize);
    *tm = replicate(ones(d + 1), esize) & ones(dsize);
    return 1;
}

static void mul64(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo)
{
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    *lo = (mid << 32) | (uint32_t)ll;
    *hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}

static uint64_t clz64(uint64_t v, unsigned w)
{
    unsigned n = 0;
    while (n < w && !(v >> (w - 1 - n) & 1)) n++;
    return n;
}

static uint64_t rev_bytes(uint64_t v, unsigned container, unsigned w)
{
    uint64_t r = 0;
    unsigned off, i;
    for (off = 0; off < w; off += container)
        for (i = 0; i < container / 8; i++)
            r |= ((v >> (off + 8 * i)) & 0xFF) << (off + container - 8 - 8 * i);
    return r;
}

static int undef(C *c, uint32_t insn)
{
    c->fault = A64_UNDEF;
    c->fault_insn = insn;
    return 0;
}

/* ------------------------------------------------------ data processing imm */
static int dp_imm(C *c, uint32_t in)
{
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), sf = BIT(in, 31);
    unsigned op = BITS(in, 25, 23);
    switch (op) {
    case 0: case 1: {   /* ADR, ADRP */
        uint64_t imm = sext((uint64_t)(BITS(in, 23, 5) << 2 | BITS(in, 30, 29)), 21);
        if (BIT(in, 31)) SX(c, rd, (c->pc & ~(uint64_t)0xFFF) + (imm << 12));
        else SX(c, rd, c->pc + imm);
        return 1;
    }
    case 2: {           /* ADD/SUB immediate */
        uint64_t imm = BITS(in, 21, 10), a = XS(c, rn), r;
        unsigned sub = BIT(in, 30), S = BIT(in, 29);
        if (BIT(in, 22)) imm <<= 12;
        r = sub ? addc(c, a, ~imm, 1, sf, S) : addc(c, a, imm, 0, sf, S);
        r = trunc_sf(r, sf);
        if (S) SX(c, rd, r); else SXS(c, rd, r);
        return 1;
    }
    case 4: {           /* logical immediate */
        uint64_t wm, tm, r, a = X(c, rn);
        unsigned opc = BITS(in, 30, 29);
        if (!sf && BIT(in, 22)) return undef(c, in);
        if (!bitmasks(BIT(in, 22), BITS(in, 15, 10), BITS(in, 21, 16), 1, sf ? 64 : 32, &wm, &tm)) return undef(c, in);
        switch (opc) {
        case 0: r = a & wm; break;
        case 1: r = a | wm; break;
        case 2: r = a ^ wm; break;
        default: r = a & wm; break;
        }
        r = trunc_sf(r, sf);
        if (opc == 3) {
            c->n = (unsigned)(r >> (sf ? 63 : 31)) & 1; c->z = r == 0; c->cv_c = 0; c->v = 0;
            SX(c, rd, r);
        } else SXS(c, rd, r);
        return 1;
    }
    case 5: {           /* MOVN, MOVZ, MOVK */
        unsigned opc = BITS(in, 30, 29), hw = BITS(in, 22, 21) * 16;
        uint64_t imm = (uint64_t)BITS(in, 20, 5) << hw, r;
        if (opc == 0) r = ~imm;
        else if (opc == 2) r = imm;
        else if (opc == 3) r = (X(c, rd) & ~((uint64_t)0xFFFF << hw)) | imm;
        else return undef(c, in);
        SX(c, rd, trunc_sf(r, sf));
        return 1;
    }
    case 6: {           /* SBFM, BFM, UBFM */
        unsigned opc = BITS(in, 30, 29), N = BIT(in, 22), immr = BITS(in, 21, 16), imms = BITS(in, 15, 10);
        unsigned w = sf ? 64 : 32;
        uint64_t wm, tm, src = X(c, rn), dst, bot, top;
        if (opc == 3 || N != sf || !bitmasks(N, imms, immr, 0, w, &wm, &tm)) return undef(c, in);
        dst = opc == 1 ? X(c, rd) : 0;
        bot = (dst & ~wm) | (ror_e(src, immr, w) & wm);
        if (opc == 0) top = (src >> imms & 1) ? ones(w) : 0;
        else top = dst;
        SX(c, rd, trunc_sf((top & ~tm) | (bot & tm), sf));
        return 1;
    }
    case 7: {           /* EXTR */
        unsigned lsb = BITS(in, 15, 10), w = sf ? 64 : 32;
        uint64_t hi = trunc_sf(X(c, rn), sf), lo2 = trunc_sf(X(c, BITS(in, 20, 16)), sf);
        /* result = (Rn:Rm) >> lsb */
        SX(c, rd, lsb ? trunc_sf((lo2 >> lsb) | (hi << (w - lsb)), sf) : lo2);
        return 1;
    }
    }
    return undef(c, in);
}

/* ------------------------------------------------- branches, system, SVC */
static int sysreg(C *c, uint32_t in)
{
    unsigned L = BIT(in, 21), rt = BITS(in, 4, 0), sr = BITS(in, 20, 5);
    if ((in & 0xFFFFF0FF) == 0xD503305F) { c->excl_addr = (uint64_t)-1; return 1; }   /* CLREX */
    if ((in & 0xFFFFF01F) == 0xD503201F) return 1;                     /* HINT (NOP, YIELD...) */
    if ((in & 0xFFFFF01F) == 0xD503301F) return 1;                     /* DSB, DMB, ISB */
    if (BITS(in, 31, 22) != 0x354 || !BIT(in, 20)) {
        if ((in & 0xFFF8F01F) == 0xD500401F) return 1;                 /* MSR (immediate): PSTATE fields */
        return undef(c, in);
    }
    /* MRS/MSR (register): o0 op1 CRn CRm op2 in bits 19..5 */
    switch (sr | 0x8000) {
    case 0xDE82:                                                        /* TPIDR_EL0 (3,3,13,0,2) */
        if (L) SX(c, rt, c->tpidr); else c->tpidr = X(c, rt);
        return 1;
    case 0xDA20:                                                        /* FPCR (3,3,4,4,0) */
        if (L) SX(c, rt, c->fpcr); else c->fpcr = (uint32_t)X(c, rt);
        return 1;
    case 0xDA21:                                                        /* FPSR (3,3,4,4,1) */
        if (L) SX(c, rt, c->fpsr); else c->fpsr = (uint32_t)X(c, rt);
        return 1;
    case 0xDA10:                                                        /* NZCV (3,3,4,2,0) */
        if (L) SX(c, rt, (uint64_t)get_nzcv(c) << 28); else set_nzcv(c, (unsigned)(X(c, rt) >> 28) & 15);
        return 1;
    case 0xD801:                                                        /* CTR_EL0 (3,3,0,0,1) */
        if (L) SX(c, rt, 0x8444C004u);
        return 1;
    case 0xD807:                                                        /* DCZID_EL0 (3,3,0,0,7): DC ZVA off */
        if (L) SX(c, rt, 0x10);
        return 1;
    case 0xDF02:                                                        /* CNTVCT_EL0 (3,3,14,0,2) */
    case 0xDF01:
        if (L) SX(c, rt, c->icount);
        return 1;
    case 0xDF00:                                                        /* CNTFRQ_EL0 */
        if (L) SX(c, rt, 100000000u);
        return 1;
    case 0xC000:                                                        /* MIDR_EL1 */
        if (L) SX(c, rt, 0x410FD034u);
        return 1;
    }
    if ((in & 0xFFF80000) == 0xD5080000) return 1;                      /* SYS: DC/IC cache maintenance */
    return undef(c, in);
}

static int branch(C *c, uint32_t in, int *jumped)
{
    if ((in & 0x7C000000) == 0x14000000) {                              /* B, BL */
        uint64_t off = sext((uint64_t)BITS(in, 25, 0) << 2, 28);
        if (BIT(in, 31)) c->x[30] = c->pc + 4;
        c->pc += off; *jumped = 1;
        return 1;
    }
    if ((in & 0x7E000000) == 0x34000000) {                              /* CBZ, CBNZ */
        uint64_t v = trunc_sf(X(c, BITS(in, 4, 0)), BIT(in, 31));
        if ((v == 0) != BIT(in, 24)) { c->pc += sext((uint64_t)BITS(in, 23, 5) << 2, 21); *jumped = 1; }
        return 1;
    }
    if ((in & 0x7E000000) == 0x36000000) {                              /* TBZ, TBNZ */
        unsigned b = BIT(in, 31) << 5 | BITS(in, 23, 19);
        if (((X(c, BITS(in, 4, 0)) >> b) & 1) == BIT(in, 24)) { c->pc += sext((uint64_t)BITS(in, 18, 5) << 2, 16); *jumped = 1; }
        return 1;
    }
    if ((in & 0xFF000010) == 0x54000000) {                              /* B.cond */
        if (cond(c, BITS(in, 3, 0))) { c->pc += sext((uint64_t)BITS(in, 23, 5) << 2, 21); *jumped = 1; }
        return 1;
    }
    if ((in & 0xFE1FFC1F) == 0xD61F0000) {                              /* BR, BLR, RET */
        unsigned opc = BITS(in, 24, 21);
        uint64_t t = X(c, BITS(in, 9, 5));
        if (opc == 1) c->x[30] = c->pc + 4;
        else if (opc != 0 && opc != 2) return undef(c, in);
        c->pc = t; *jumped = 1;
        return 1;
    }
    if ((in & 0xFFFFFBFF) == 0xD61F0BFF || (in & 0xFFFFFBE0) == 0xD63F0800 || (in & 0xFFFFFBE0) == 0xD61F0800 ||
        (in & 0xFFFFFBFF) == 0xD65F0BFF) {                               /* pointer authentication forms: plain */
        unsigned opc = BITS(in, 24, 21);
        uint64_t t = opc == 2 ? c->x[30] : X(c, BITS(in, 9, 5));
        if (opc == 1) c->x[30] = c->pc + 4;
        c->pc = t; *jumped = 1;
        return 1;
    }
    if ((in & 0xFFE0001F) == 0xD4000001) {                              /* SVC #imm */
        c->pc += 4; *jumped = 1;
        if (!c->svc_hook || !c->svc_hook(c, BITS(in, 20, 5))) return undef(c, in);
        return 1;
    }
    if ((in & 0xFFE0001F) == 0xD4200000) {                              /* BRK */
        c->fault = A64_BRK; c->fault_insn = in;
        return 0;
    }
    if ((in & 0xFFC00000) == 0xD5000000) return sysreg(c, in);
    return undef(c, in);
}

/* ------------------------------------------------- data processing (reg) */
static int dp_reg(C *c, uint32_t in)
{
    unsigned sf = BIT(in, 31), rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16);
    unsigned w = sf ? 64 : 32;
    if ((in & 0x1F000000) == 0x0A000000) {                              /* logical (shifted register) */
        unsigned opc = BITS(in, 30, 29), N = BIT(in, 21);
        uint64_t a = X(c, rn), b = shift_reg(X(c, rm), BITS(in, 23, 22), BITS(in, 15, 10), sf), r;
        if (!sf && BIT(in, 15)) return undef(c, in);
        if (N) b = ~b;
        switch (opc) {
        case 0: case 3: r = a & b; break;
        case 1: r = a | b; break;
        default: r = a ^ b; break;
        }
        r = trunc_sf(r, sf);
        if (opc == 3) { c->n = (unsigned)(r >> (w - 1)) & 1; c->z = r == 0; c->cv_c = 0; c->v = 0; }
        SX(c, rd, r);
        return 1;
    }
    if ((in & 0x1F200000) == 0x0B000000) {                              /* add/sub (shifted register) */
        unsigned sub = BIT(in, 30), S = BIT(in, 29);
        uint64_t b = shift_reg(X(c, rm), BITS(in, 23, 22), BITS(in, 15, 10), sf);
        uint64_t r = sub ? addc(c, X(c, rn), ~b, 1, sf, S) : addc(c, X(c, rn), b, 0, sf, S);
        SX(c, rd, trunc_sf(r, sf));
        return 1;
    }
    if ((in & 0x1F200000) == 0x0B200000) {                              /* add/sub (extended register) */
        unsigned sub = BIT(in, 30), S = BIT(in, 29), sh = BITS(in, 12, 10);
        uint64_t b = extend_reg(X(c, rm), BITS(in, 15, 13), sh);
        uint64_t r = sub ? addc(c, XS(c, rn), ~b, 1, sf, S) : addc(c, XS(c, rn), b, 0, sf, S);
        r = trunc_sf(r, sf);
        if (S) SX(c, rd, r); else SXS(c, rd, r);
        return 1;
    }
    if ((in & 0x1FE0FC00) == 0x1A000000) {                              /* ADC, ADCS, SBC, SBCS */
        unsigned sub = BIT(in, 30), S = BIT(in, 29);
        uint64_t b = X(c, rm);
        SX(c, rd, trunc_sf(addc(c, X(c, rn), sub ? ~b : b, c->cv_c, sf, S), sf));
        return 1;
    }
    if ((in & 0x1FE00410) == 0x1A400000) {                              /* CCMN, CCMP (register/immediate) */
        unsigned sub = BIT(in, 30);
        uint64_t b = BIT(in, 11) ? rm : X(c, rm);
        if (cond(c, BITS(in, 15, 12))) {
            if (sub) addc(c, X(c, rn), ~b, 1, sf, 1); else addc(c, X(c, rn), b, 0, sf, 1);
        } else set_nzcv(c, BITS(in, 3, 0));
        return 1;
    }
    if ((in & 0x1FE00800) == 0x1A800000) {                              /* CSEL, CSINC, CSINV, CSNEG */
        unsigned op = BIT(in, 30), o2 = BIT(in, 10);
        uint64_t r;
        if (cond(c, BITS(in, 15, 12))) r = X(c, rn);
        else {
            r = X(c, rm);
            if (op) r = ~r;
            if (o2) r += 1;
        }
        SX(c, rd, trunc_sf(r, sf));
        return 1;
    }
    if ((in & 0x1F000000) == 0x1B000000) {                              /* data processing, 3 sources */
        unsigned op31 = BITS(in, 23, 21), o0 = BIT(in, 15), ra = BITS(in, 14, 10);
        uint64_t a = X(c, rn), b = X(c, rm), acc = X(c, ra), r, hi, lo;
        switch (op31) {
        case 0: r = o0 ? acc - a * b : acc + a * b; SX(c, rd, trunc_sf(r, sf)); return 1;   /* MADD, MSUB */
        case 1: case 5: {                                               /* SMADDL/SMSUBL, UMADDL/UMSUBL */
            uint64_t p = op31 == 1 ? (uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b) : (uint64_t)(uint32_t)a * (uint32_t)b;
            SX(c, rd, o0 ? acc - p : acc + p);
            return 1;
        }
        case 2: case 6:                                                 /* SMULH, UMULH */
            mul64(a, b, &hi, &lo);
            if (op31 == 2) {
                if ((int64_t)a < 0) hi -= b;
                if ((int64_t)b < 0) hi -= a;
            }
            SX(c, rd, hi);
            return 1;
        }
        return undef(c, in);
    }
    if ((in & 0x5FE00000) == 0x1AC00000) {                              /* data processing, 2 sources */
        unsigned opc = BITS(in, 15, 10);
        uint64_t a = trunc_sf(X(c, rn), sf), b = trunc_sf(X(c, rm), sf), r;
        switch (opc) {
        case 2: r = b ? a / b : 0; break;                               /* UDIV */
        case 3:                                                          /* SDIV */
            if (!b) r = 0;
            else if (sf) r = ((int64_t)a == INT64_MIN && (int64_t)b == -1) ? a : (uint64_t)((int64_t)a / (int64_t)b);
            else r = ((int32_t)a == INT32_MIN && (int32_t)b == -1) ? a : (uint32_t)((int32_t)a / (int32_t)b);
            break;
        case 8: r = shift_reg(a, 0, (unsigned)(b % w), sf); break;
        case 9: r = shift_reg(a, 1, (unsigned)(b % w), sf); break;
        case 10: r = shift_reg(a, 2, (unsigned)(b % w), sf); break;
        case 11: r = shift_reg(a, 3, (unsigned)(b % w), sf); break;
        default:
            if (opc >= 16 && opc <= 23) {                               /* CRC32B/H/W/X, CRC32CB/H/W/X */
                unsigned sz = 1u << (opc & 3), i;
                uint32_t crc = (uint32_t)X(c, rn), poly = (opc & 4) ? 0x82F63B78u : 0xEDB88320u;
                uint64_t v = X(c, rm);
                for (i = 0; i < sz * 8; i++) {
                    uint32_t bit = (crc ^ (uint32_t)(v >> i)) & 1;
                    crc = (crc >> 1) ^ (bit ? poly : 0);
                }
                SX(c, rd, crc);
                return 1;
            }
            return undef(c, in);
        }
        SX(c, rd, trunc_sf(r, sf));
        return 1;
    }
    if ((in & 0x5FFF0000) == 0x5AC00000) {                              /* data processing, 1 source */
        unsigned opc = BITS(in, 15, 10);
        uint64_t a = trunc_sf(X(c, rn), sf), r = 0;
        unsigned i;
        switch (opc) {
        case 0: for (i = 0; i < w; i++) if (a >> i & 1) r |= (uint64_t)1 << (w - 1 - i); break;   /* RBIT */
        case 1: r = rev_bytes(a, 16, w); break;                         /* REV16 */
        case 2: r = sf ? rev_bytes(a, 32, w) : rev_bytes(a, 32, 32); break;   /* REV32 / REV (W) */
        case 3: r = rev_bytes(a, 64, 64); break;                        /* REV (X) */
        case 4: r = clz64(a, w); break;                                 /* CLZ */
        case 5: {                                                        /* CLS */
            uint64_t t = (a >> 1) ^ a;
            r = clz64(t & ones(w - 1), w - 1);
            break;
        }
        default: return undef(c, in);
        }
        SX(c, rd, trunc_sf(r, sf));
        return 1;
    }
    return undef(c, in);
}

/* ----------------------------------------------------------- SIMD lanes */
static inline uint64_t lane(const a64vreg *v, unsigned esz, unsigned i)
{
    unsigned bit = i * esz * 8;
    uint64_t w = v->d[bit >> 6] >> (bit & 63);
    return esz == 8 ? w : w & ones(esz * 8);
}

static inline void setlane(a64vreg *v, unsigned esz, unsigned i, uint64_t x)
{
    unsigned bit = i * esz * 8;
    uint64_t m = ones(esz * 8) << (bit & 63);
    v->d[bit >> 6] = (v->d[bit >> 6] & ~m) | ((x << (bit & 63)) & m);
}

/* load or store one SIMD&FP register of size bytes (1..16) at a */
static void vld(C *c, unsigned t, uint64_t a, unsigned size)
{
    a64vreg *v = &c->vr[t];
    if (size == 16) { uint64_t lo = rd(c, a, 8), hi = rd(c, a + 8, 8); v->d[0] = lo; v->d[1] = hi; }
    else { v->d[0] = rd(c, a, size); v->d[1] = 0; }
}

static void vst(C *c, unsigned t, uint64_t a, unsigned size)
{
    a64vreg *v = &c->vr[t];
    if (size == 16) { wr(c, a, 8, v->d[0]); wr(c, a + 8, 8, v->d[1]); }
    else wr(c, a, size, v->d[0] & ones(size * 8));
}

/* ------------------------------------------------------- loads and stores */
static void ld_int(C *c, unsigned rt, uint64_t a, unsigned size, unsigned opc, int vreg)
{
    /* opc: 0 store, 1 load (zero extend), 2 load signed to 64, 3 load signed to 32 */
    if (vreg) {
        if (opc & 1) vld(c, rt, a, size); else vst(c, rt, a, size);
        return;
    }
    if (opc == 0) { wr(c, a, size, X(c, rt)); return; }
    {
        uint64_t v = rd(c, a, size);
        if (opc == 2) v = sext(v, size * 8);
        else if (opc == 3) v = (uint32_t)sext(v, size * 8);
        SX(c, rt, v);
    }
}

static unsigned ldst_size(uint32_t in, int vreg, unsigned *opc)
{
    unsigned size = BITS(in, 31, 30), o = BITS(in, 23, 22);
    if (vreg) {
        unsigned bytes = 1u << size;
        if (o & 2) { bytes = 16; }
        *opc = o & 1;
        return bytes;
    }
    *opc = o;
    return 1u << size;
}

static int atomic_op(C *c, uint32_t in)
{
    /* LDADD, LDCLR, LDEOR, LDSET, LDSMAX.., SWP: size 111 0 00 A R 1 Rs o3 opc 00 Rn Rt */
    unsigned size = 1u << BITS(in, 31, 30), rs = BITS(in, 20, 16), rn = BITS(in, 9, 5), rt = BITS(in, 4, 0);
    unsigned o3 = BIT(in, 15), opc = BITS(in, 14, 12), w = size * 8;
    uint64_t a = XS(c, rn), old = rd(c, a, size), v = X(c, rs) & ones(w), r;
    if (o3) {
        if (opc != 0) return undef(c, in);
        r = v;                                                          /* SWP */
    } else switch (opc) {
        case 0: r = old + v; break;
        case 1: r = old & ~v; break;
        case 2: r = old ^ v; break;
        case 3: r = old | v; break;
        case 4: r = (int64_t)sext(old, w) > (int64_t)sext(v, w) ? old : v; break;
        case 5: r = (int64_t)sext(old, w) < (int64_t)sext(v, w) ? old : v; break;
        case 6: r = old > v ? old : v; break;
        default: r = old < v ? old : v; break;
    }
    wr(c, a, size, r);
    SX(c, rt, old);
    return 1;
}

static int ld_struct(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), L = BIT(in, 22), rn = BITS(in, 9, 5), rt = BITS(in, 4, 0), rm = BITS(in, 20, 16);
    unsigned size = BITS(in, 11, 10), post = BIT(in, 23), esz = 1u << size;
    uint64_t a = XS(c, rn), start = a;
    if (!BIT(in, 24)) {                                                  /* multiple structures */
        unsigned opcode = BITS(in, 15, 12), nregs, selem, elems = (Q ? 16 : 8) / esz, r, e, s;
        switch (opcode) {
        case 0: nregs = 4; selem = 4; break;
        case 2: nregs = 4; selem = 1; break;
        case 4: nregs = 3; selem = 3; break;
        case 6: nregs = 3; selem = 1; break;
        case 7: nregs = 1; selem = 1; break;
        case 8: nregs = 2; selem = 2; break;
        case 10: nregs = 2; selem = 1; break;
        default: return undef(c, in);
        }
        if (selem == 1) {
            for (r = 0; r < nregs; r++) {
                unsigned t = (rt + r) & 31;
                for (e = 0; e < elems; e++, a += esz) {
                    if (L) setlane(&c->vr[t], esz, e, rd(c, a, esz));
                    else wr(c, a, esz, lane(&c->vr[t], esz, e));
                }
                if (L && !Q) c->vr[t].d[1] = 0;
            }
        } else {
            for (e = 0; e < elems; e++)
                for (s = 0; s < selem; s++, a += esz) {
                    unsigned t = (rt + s) & 31;
                    if (L) setlane(&c->vr[t], esz, e, rd(c, a, esz));
                    else wr(c, a, esz, lane(&c->vr[t], esz, e));
                }
            if (L && !Q) for (s = 0; s < selem; s++) c->vr[(rt + s) & 31].d[1] = 0;
        }
    } else {                                                             /* single structure */
        unsigned opcode = BITS(in, 15, 13), S = BIT(in, 12), R = BIT(in, 21);
        unsigned selem = ((opcode & 1) << 1 | R) + 1, scale = opcode >> 1, idx, s;
        if (scale == 3) {                                                /* LDnR: load and replicate */
            unsigned elems = (Q ? 16 : 8) / esz, e;
            if (!L) return undef(c, in);
            for (s = 0; s < selem; s++, a += esz) {
                uint64_t v = rd(c, a, esz);
                unsigned t = (rt + s) & 31;
                for (e = 0; e < elems; e++) setlane(&c->vr[t], esz, e, v);
                if (!Q) c->vr[t].d[1] = 0;
            }
        } else {
            if (scale == 0) { esz = 1; idx = Q << 3 | S << 2 | size; }
            else if (scale == 1) { esz = 2; idx = Q << 2 | S << 1 | (size >> 1); }
            else if (!(size & 1)) { esz = 4; idx = Q << 1 | S; }
            else { esz = 8; idx = Q; }
            for (s = 0; s < selem; s++, a += esz) {
                unsigned t = (rt + s) & 31;
                if (L) setlane(&c->vr[t], esz, idx, rd(c, a, esz));
                else wr(c, a, esz, lane(&c->vr[t], esz, idx));
            }
        }
    }
    if (post) SXS(c, rn, start + (rm == 31 ? a - start : X(c, rm)));
    return 1;
}

static int ldst(C *c, uint32_t in)
{
    unsigned rt = BITS(in, 4, 0), rn = BITS(in, 9, 5), vreg = BIT(in, 26), opc, size;
    if ((in & 0xBF9F0000) == 0x0C000000 || (in & 0xBF800000) == 0x0C800000 ||
        (in & 0xBF9F0000) == 0x0D000000 || (in & 0xBF800000) == 0x0D800000)
        return ld_struct(c, in);
    if ((in & 0x3F000000) == 0x08000000) {                               /* exclusives, acquire/release */
        unsigned sz = 1u << BITS(in, 31, 30), L = BIT(in, 22), o2 = BIT(in, 23), o1 = BIT(in, 21);
        unsigned rs = BITS(in, 20, 16), rt2 = BITS(in, 14, 10);
        uint64_t a = XS(c, rn);
        if (o2 && o1) {                                                  /* CAS, CASA, CASL, CASAL */
            uint64_t old = rd(c, a, sz), cmp = X(c, rs) & ones(sz * 8);
            if (old == cmp) wr(c, a, sz, X(c, rt));
            SX(c, rs, old);
            return 1;
        }
        if (!o2 && o1) {                                                 /* LDXP/STXP */
            if (L) { SX(c, rt, rd(c, a, sz == 8 ? 8 : 4)); SX(c, rt2, rd(c, a + (sz == 8 ? 8 : 4), sz == 8 ? 8 : 4)); c->excl_addr = a; }
            else {
                unsigned e = sz == 8 ? 8 : 4;
                if (c->excl_addr == a) { wr(c, a, e, X(c, rt)); wr(c, a + e, e, X(c, rt2)); SX(c, rs, 0); }
                else SX(c, rs, 1);
                c->excl_addr = (uint64_t)-1;
            }
            return 1;
        }
        if (L) {                                                          /* LDXR, LDAXR, LDAR, LDLAR */
            SX(c, rt, rd(c, a, sz));
            if (!o2) c->excl_addr = a;
        } else if (o2) wr(c, a, sz, X(c, rt));                            /* STLR, STLLR */
        else {                                                            /* STXR, STLXR */
            if (c->excl_addr == a) { wr(c, a, sz, X(c, rt)); SX(c, rs, 0); }
            else SX(c, rs, 1);
            c->excl_addr = (uint64_t)-1;
        }
        return 1;
    }
    if ((in & 0x3B000000) == 0x18000000) {                               /* load register (literal) */
        uint64_t a = c->pc + sext((uint64_t)BITS(in, 23, 5) << 2, 21);
        unsigned o = BITS(in, 31, 30);
        if (vreg) vld(c, rt, a, o == 0 ? 4 : o == 1 ? 8 : 16);
        else if (o == 0) SX(c, rt, rd(c, a, 4));
        else if (o == 1) SX(c, rt, rd(c, a, 8));
        else if (o == 2) SX(c, rt, sext(rd(c, a, 4), 32));
        return 1;                                                         /* PRFM (literal): nothing */
    }
    if ((in & 0x3A000000) == 0x28000000) {                               /* load/store pair */
        unsigned o = BITS(in, 31, 30), mode = BITS(in, 24, 23), L = BIT(in, 22), rt2 = BITS(in, 14, 10);
        unsigned sz = vreg ? (4u << o) : (o & 2 ? 8 : 4);
        int64_t off = (int64_t)sext(BITS(in, 21, 15), 7) * (int64_t)sz;
        uint64_t base = XS(c, rn), a = mode == 1 ? base : base + (uint64_t)off;
        if (vreg) {
            if (L) { vld(c, rt, a, sz); vld(c, rt2, a + sz, sz); }
            else { vst(c, rt, a, sz); vst(c, rt2, a + sz, sz); }
        } else if (L) {
            uint64_t v1 = rd(c, a, sz), v2 = rd(c, a + sz, sz);
            if (o == 1) { v1 = sext(v1, 32); v2 = sext(v2, 32); }                /* LDPSW */
            SX(c, rt, v1); SX(c, rt2, v2);
        } else { wr(c, a, sz, X(c, rt)); wr(c, a + sz, sz, X(c, rt2)); }
        if (mode == 1) SXS(c, rn, base + (uint64_t)off);
        else if (mode == 3) SXS(c, rn, a);
        return 1;
    }
    if ((in & 0x3B200C00) == 0x38200800) {                               /* register offset */
        unsigned opt = BITS(in, 15, 13), S = BIT(in, 12);
        size = ldst_size(in, vreg, &opc);
        {
            unsigned sh = S ? (vreg && size == 16 ? 4 : BITS(in, 31, 30)) : 0;
            uint64_t a = XS(c, rn) + extend_reg(X(c, BITS(in, 20, 16)), opt, sh);
            if (!vreg && BITS(in, 31, 30) == 3 && opc == 2) return 1;      /* PRFM */
            ld_int(c, rt, a, size, opc, vreg);
        }
        return 1;
    }
    if ((in & 0x3B200C00) == 0x38200000 && !vreg)                         /* atomic memory operations */
        return atomic_op(c, in);
    if ((in & 0x3B200000) == 0x38000000) {                               /* unscaled, pre/post-indexed */
        unsigned mode = BITS(in, 11, 10);
        int64_t off = (int64_t)sext(BITS(in, 20, 12), 9);
        uint64_t base = XS(c, rn), a = mode == 1 ? base : base + (uint64_t)off;
        size = ldst_size(in, vreg, &opc);
        if (!vreg && BITS(in, 31, 30) == 3 && opc == 2) return 1;          /* PRFUM */
        ld_int(c, rt, a, size, opc, vreg);
        if (mode == 1 || mode == 3) SXS(c, rn, base + (uint64_t)off);
        return 1;
    }
    if ((in & 0x3B000000) == 0x39000000) {                               /* unsigned offset */
        size = ldst_size(in, vreg, &opc);
        if (!vreg && BITS(in, 31, 30) == 3 && opc == 2) return 1;          /* PRFM */
        ld_int(c, rt, XS(c, rn) + (uint64_t)BITS(in, 21, 10) * size, size, opc, vreg);
        return 1;
    }
    return undef(c, in);
}

/* ------------------------------------------------------- floating point */
static inline float f32(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
static inline double f64(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static inline uint32_t b32(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static inline uint64_t b64(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }

/* a scalar FP register as double (type 0 single, 1 double, 3 half) */
static double fget(C *c, unsigned r, unsigned type)
{
    if (type == 1) return f64(c->vr[r].d[0]);
    if (type == 3) {   /* IEEE half */
        uint32_t h = (uint32_t)c->vr[r].d[0] & 0xFFFF, s = h >> 15, e = (h >> 10) & 31, f = h & 1023;
        double v;
        if (e == 0) v = ldexp((double)f, -24);
        else if (e == 31) v = f ? NAN : INFINITY;
        else v = ldexp((double)(f | 1024), (int)e - 25);
        return s ? -v : v;
    }
    return (double)f32((uint32_t)c->vr[r].d[0]);
}

static void fset(C *c, unsigned r, unsigned type, double v)
{
    c->vr[r].d[1] = 0;
    if (type == 1) c->vr[r].d[0] = b64(v);
    else if (type == 3) {
        float f = (float)v;
        uint32_t b = b32(f), s = (b >> 16) & 0x8000, e = (b >> 23) & 255, m = b & 0x7FFFFF;
        uint32_t h;
        if (e == 255) h = s | 0x7C00 | (m ? 0x200 : 0);
        else if (e > 142) h = s | 0x7C00;
        else if (e < 113) h = s | (uint32_t)lrint(ldexp(fabs(v), 24));
        else h = s | (e - 112) << 10 | (uint32_t)((m + 0x1000) >> 13);
        c->vr[r].d[0] = h & 0xFFFF;
    } else c->vr[r].d[0] = b32((float)v);
}

/* the raw bits of a single kept as float (no double round trip for single ops) */
static double fround(double v, unsigned type) { return type == 0 ? (double)(float)v : v; }

static double frint_mode(double v, unsigned mode)
{
    switch (mode) {
    case 0: return nearbyint(v);              /* N: ties to even (default rounding mode) */
    case 1: return floor(v);                  /* M */
    case 2: return ceil(v);                   /* P */
    case 3: return trunc(v);                  /* Z */
    default: return round(v);                 /* A: ties away */
    }
}

static uint64_t fcvt_int(double v, int sgn, unsigned bits, unsigned mode)
{
    double r;
    if (isnan(v)) return 0;
    r = frint_mode(v, mode);
    if (sgn) {
        double lim = ldexp(1.0, (int)bits - 1);
        if (r >= lim) return bits == 64 ? (uint64_t)INT64_MAX : (uint64_t)((1ull << (bits - 1)) - 1);
        if (r < -lim) return bits == 64 ? (uint64_t)INT64_MIN : (uint64_t)(uint32_t)(1u << (bits - 1));
        return bits == 64 ? (uint64_t)(int64_t)r : (uint64_t)(uint32_t)(int32_t)r;
    } else {
        double lim = ldexp(1.0, (int)bits);
        if (r <= 0) return 0;
        if (r >= lim) return bits == 64 ? ~(uint64_t)0 : 0xFFFFFFFFu;
        return (uint64_t)r;
    }
}

static unsigned fcmp_flags(double a, double b)
{
    if (isnan(a) || isnan(b)) return 3;
    if (a == b) return 6;
    return a < b ? 8 : 2;
}

static double fminmax(double a, double b, int max, int nm)
{
    if (isnan(a) || isnan(b)) {
        if (nm) { if (isnan(a) && !isnan(b)) return b; if (isnan(b) && !isnan(a)) return a; }
        return NAN;
    }
    if (a == b && a == 0) return max ? (signbit(a) ? b : a) : (signbit(a) ? a : b);
    return max ? (a > b ? a : b) : (a < b ? a : b);
}

static uint64_t vfp_expand_imm(unsigned imm8, unsigned type)
{
    unsigned sign = imm8 >> 7, b6 = (imm8 >> 6) & 1, rest = imm8 & 0x3F;
    if (type == 1) {
        uint64_t exp = ((uint64_t)(!b6) << 10) | (b6 ? 0x3FC : 0) | ((rest >> 4) & 3);
        return (uint64_t)sign << 63 | exp << 52 | (uint64_t)(rest & 15) << 48;
    } else {
        uint32_t exp = ((uint32_t)(!b6) << 7) | (b6 ? 0x7C : 0) | ((rest >> 4) & 3);
        return (uint32_t)sign << 31 | exp << 23 | (uint32_t)(rest & 15) << 19;
    }
}

static int fp_scalar(C *c, uint32_t in)
{
    unsigned type = BITS(in, 23, 22), rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16);
    unsigned sf = BIT(in, 31);
    if ((in & 0x5F000000) == 0x1F000000) {                               /* FMADD, FMSUB, FNMADD, FNMSUB */
        unsigned o1 = BIT(in, 21), o0 = BIT(in, 15), ra = BITS(in, 14, 10);
        double a = fget(c, ra, type), n = fget(c, rn, type), m2 = fget(c, rm, type), r;
        if (o0) n = -n;
        if (o1) a = -a;
        r = type == 0 ? (double)fmaf((float)n, (float)m2, (float)a) : fma(n, m2, a);
        fset(c, rd, type, r);
        return 1;
    }
    if (!BIT(in, 21)) {                                                   /* FP <-> fixed point */
        unsigned rmode = BITS(in, 20, 19), opc = BITS(in, 18, 16), scale = 64 - BITS(in, 15, 10);
        if (opc == 2 || opc == 3) {                                       /* SCVTF, UCVTF (fixed) */
            uint64_t v = X(c, rn);
            double d = opc == 2 ? (sf ? (double)(int64_t)v : (double)(int32_t)v) : (sf ? (double)v : (double)(uint32_t)v);
            fset(c, rd, type, fround(ldexp(d, -(int)scale), type));
            return 1;
        }
        if ((opc == 0 || opc == 1) && rmode == 3) {                       /* FCVTZS, FCVTZU (fixed) */
            SX(c, rd, fcvt_int(ldexp(fget(c, rn, type), (int)scale), opc == 0, sf ? 64 : 32, 3));
            return 1;
        }
        return undef(c, in);
    }
    if (BITS(in, 15, 10) == 0) {                                          /* FP <-> integer */
        unsigned rmode = BITS(in, 20, 19), opc = BITS(in, 18, 16);
        if (opc == 6 || opc == 7) {                                       /* FMOV general */
            if (rmode == 1) {                                             /* FMOV Xd, Vn.D[1] / Vd.D[1], Xn */
                if (opc == 6) SX(c, rd, c->vr[rn].d[1]); else c->vr[rd].d[1] = X(c, rn);
                return 1;
            }
            if (opc == 6) SX(c, rd, type == 1 ? c->vr[rn].d[0] : type == 3 ? (c->vr[rn].d[0] & 0xFFFF) : (uint32_t)c->vr[rn].d[0]);
            else { c->vr[rd].d[0] = type == 1 ? X(c, rn) : type == 3 ? (X(c, rn) & 0xFFFF) : (uint32_t)X(c, rn); c->vr[rd].d[1] = 0; }
            return 1;
        }
        if (opc == 2 || opc == 3) {                                       /* SCVTF, UCVTF */
            uint64_t v = X(c, rn);
            double d;
            if (opc == 2) d = sf ? (double)(int64_t)v : (double)(int32_t)v;
            else d = sf ? (double)v : (double)(uint32_t)v;
            if (type == 0) {   /* round straight from the integer to single */
                float f = opc == 2 ? (sf ? (float)(int64_t)v : (float)(int32_t)v) : (sf ? (float)v : (float)(uint32_t)v);
                c->vr[rd].d[0] = b32(f); c->vr[rd].d[1] = 0;
            } else fset(c, rd, type, d);
            return 1;
        }
        if (opc <= 1 || opc == 4 || opc == 5) {                           /* FCVT[NPMZA][SU] */
            unsigned mode = (opc >= 4) ? 4 : (rmode == 0 ? 0 : rmode == 1 ? 2 : rmode == 2 ? 1 : 3);
            SX(c, rd, fcvt_int(fget(c, rn, type), !(opc & 1), sf ? 64 : 32, mode));
            return 1;
        }
        return undef(c, in);
    }
    if (BITS(in, 14, 10) == 0x10) {                                       /* 1 source */
        unsigned opc = BITS(in, 20, 15);
        double a = fget(c, rn, type), r;
        switch (opc) {
        case 0: c->vr[rd] = c->vr[rn];                                    /* FMOV (register) */
            if (type == 1) c->vr[rd].d[1] = 0; else { c->vr[rd].d[0] &= type == 3 ? 0xFFFF : 0xFFFFFFFFu; c->vr[rd].d[1] = 0; }
            return 1;
        case 1: if (type == 1) { c->vr[rd].d[0] = c->vr[rn].d[0] & ~(1ull << 63); c->vr[rd].d[1] = 0; }
                else { c->vr[rd].d[0] = (uint32_t)c->vr[rn].d[0] & 0x7FFFFFFFu; c->vr[rd].d[1] = 0; } return 1;   /* FABS */
        case 2: if (type == 1) { c->vr[rd].d[0] = c->vr[rn].d[0] ^ (1ull << 63); c->vr[rd].d[1] = 0; }
                else { c->vr[rd].d[0] = (uint32_t)c->vr[rn].d[0] ^ 0x80000000u; c->vr[rd].d[1] = 0; } return 1;   /* FNEG */
        case 3: r = type == 0 ? (double)sqrtf((float)a) : sqrt(a); break;   /* FSQRT */
        case 4: fset(c, rd, 0, a); return 1;                              /* FCVT to single */
        case 5: fset(c, rd, 1, a); return 1;                              /* FCVT to double */
        case 7: fset(c, rd, 3, a); return 1;                              /* FCVT to half */
        case 8: r = nearbyint(a); break;                                  /* FRINTN */
        case 9: r = ceil(a); break;                                       /* FRINTP */
        case 10: r = floor(a); break;                                     /* FRINTM */
        case 11: r = trunc(a); break;                                     /* FRINTZ */
        case 12: r = round(a); break;                                     /* FRINTA */
        case 14: case 15: r = nearbyint(a); break;                        /* FRINTX, FRINTI */
        default: return undef(c, in);
        }
        fset(c, rd, type, r);
        return 1;
    }
    if (BITS(in, 13, 10) == 8) {                                          /* FCMP, FCMPE */
        double a = fget(c, rn, type), b = (BIT(in, 3) ? 0.0 : fget(c, rm, type));
        set_nzcv(c, fcmp_flags(a, b));
        return 1;
    }
    if (BITS(in, 12, 10) == 4) {                                          /* FMOV (immediate) */
        c->vr[rd].d[0] = vfp_expand_imm(BITS(in, 20, 13), type);
        c->vr[rd].d[1] = 0;
        return 1;
    }
    switch (BITS(in, 11, 10)) {
    case 1:                                                               /* FCCMP, FCCMPE */
        if (cond(c, BITS(in, 15, 12))) set_nzcv(c, fcmp_flags(fget(c, rn, type), fget(c, rm, type)));
        else set_nzcv(c, BITS(in, 3, 0));
        return 1;
    case 2: {                                                             /* 2 sources */
        double a = fget(c, rn, type), b = fget(c, rm, type), r;
        switch (BITS(in, 15, 12)) {
        case 0: r = type == 0 ? (double)((float)a * (float)b) : a * b; break;
        case 1: r = type == 0 ? (double)((float)a / (float)b) : a / b; break;
        case 2: r = type == 0 ? (double)((float)a + (float)b) : a + b; break;
        case 3: r = type == 0 ? (double)((float)a - (float)b) : a - b; break;
        case 4: r = fminmax(a, b, 1, 0); break;
        case 5: r = fminmax(a, b, 0, 0); break;
        case 6: r = fminmax(a, b, 1, 1); break;
        case 7: r = fminmax(a, b, 0, 1); break;
        case 8: r = -(type == 0 ? (double)((float)a * (float)b) : a * b); break;
        default: return undef(c, in);
        }
        fset(c, rd, type, r);
        return 1;
    }
    default:                                                              /* FCSEL */
        if (cond(c, BITS(in, 15, 12))) c->vr[rd] = c->vr[rn]; else c->vr[rd] = c->vr[rm];
        if (type == 1) c->vr[rd].d[1] = 0; else { c->vr[rd].d[0] &= 0xFFFFFFFFu; c->vr[rd].d[1] = 0; }
        return 1;
    }
}

/* ----------------------------------------------------------- Advanced SIMD */
static inline int64_t sl(uint64_t v, unsigned esz) { return (int64_t)sext(v, esz * 8); }

static uint64_t sat_s(int64_t v, unsigned bits, int *q)
{
    int64_t hi = bits >= 64 ? INT64_MAX : (int64_t)((1ull << (bits - 1)) - 1), lo = -hi - 1;
    if (v > hi) { *q = 1; return (uint64_t)hi & ones(bits); }
    if (v < lo) { *q = 1; return (uint64_t)lo & ones(bits); }
    return (uint64_t)v & ones(bits);
}

static uint64_t sat_u(int64_t v, unsigned bits, int *q)
{
    uint64_t hi = ones(bits);
    if (v < 0) { *q = 1; return 0; }
    if ((uint64_t)v > hi) { *q = 1; return hi; }
    return (uint64_t)v;
}

/* shifts by a signed register amount (SSHL/USHL/SRSHL/URSHL), one element */
static uint64_t vshl(uint64_t v, int64_t sh, unsigned esz, int sgn, int round)
{
    unsigned bits = esz * 8;
    if (sh >= 0) return sh >= (int64_t)bits ? 0 : (v << sh) & ones(bits);
    sh = -sh;
    if (sgn) {
        int64_t x = sl(v, esz);
        if (sh > (int64_t)bits) sh = bits;
        if (round) { int64_t r = sh >= 64 ? 0 : ((x >> (sh - 1)) & 1); return (uint64_t)((sh >= 64 ? (x < 0 ? -1 : 0) : (x >> sh)) + r) & ones(bits); }
        return (uint64_t)(sh >= 64 ? (x < 0 ? -1 : 0) : (x >> sh)) & ones(bits);
    }
    if (sh > (int64_t)bits) return 0;
    {
        uint64_t r = round ? ((v >> (sh - 1)) & 1) : 0;
        return ((sh >= 64 ? 0 : v >> sh) + r) & ones(bits);
    }
}

static uint64_t int3(C *c, unsigned opc, unsigned U, unsigned esz, uint64_t a, uint64_t b, uint64_t d, int *ok)
{
    unsigned bits = esz * 8;
    int q = 0;
    int64_t sa = sl(a, esz), sb = sl(b, esz);
    (void)c;
    switch (opc) {
    case 0x00: return U ? ((a + b) >> 1) & ones(bits) : (uint64_t)((sa + sb) >> 1) & ones(bits);   /* xHADD (no 64-bit) */
    case 0x01: return U ? sat_u((int64_t)(a + b), bits, &q) : sat_s(sa + sb, bits, &q);           /* xQADD */
    case 0x02: return U ? ((a + b + 1) >> 1) & ones(bits) : (uint64_t)((sa + sb + 1) >> 1) & ones(bits);
    case 0x04: return U ? ((a - b) >> 1) & ones(bits) : (uint64_t)((sa - sb) >> 1) & ones(bits);
    case 0x05: return U ? (a < b ? 0 : a - b) : sat_s(sa - sb, bits, &q);                            /* xQSUB */
    case 0x06: return (U ? a > b : sa > sb) ? ones(bits) : 0;                                        /* CMGT, CMHI */
    case 0x07: return (U ? a >= b : sa >= sb) ? ones(bits) : 0;                                      /* CMGE, CMHS */
    case 0x08: return vshl(a, (int8_t)b, esz, !U, 0);                                                /* SSHL, USHL */
    case 0x0A: return vshl(a, (int8_t)b, esz, !U, 1);                                                /* SRSHL, URSHL */
    case 0x0C: return U ? (a > b ? a : b) : (uint64_t)(sa > sb ? sa : sb) & ones(bits);              /* xMAX */
    case 0x0D: return U ? (a < b ? a : b) : (uint64_t)(sa < sb ? sa : sb) & ones(bits);              /* xMIN */
    case 0x0E: return U ? (a > b ? a - b : b - a) : (uint64_t)(sa > sb ? sa - sb : sb - sa) & ones(bits);   /* xABD */
    case 0x0F: return (d + (U ? (a > b ? a - b : b - a) : (uint64_t)(sa > sb ? sa - sb : sb - sa))) & ones(bits);   /* xABA */
    case 0x10: return (U ? a - b : a + b) & ones(bits);                                              /* ADD, SUB */
    case 0x11: return U ? (a == b ? ones(bits) : 0) : ((a & b) ? ones(bits) : 0);                   /* CMEQ, CMTST */
    case 0x12: return (U ? d - a * b : d + a * b) & ones(bits);                                      /* MLA, MLS */
    case 0x13:
        if (!U) return (a * b) & ones(bits);                                                         /* MUL */
        {   uint64_t r = 0; unsigned i; for (i = 0; i < bits; i++) if (b >> i & 1) r ^= a << i; return r & ones(bits); }   /* PMUL */
    case 0x16: {                                                                                     /* SQDMULH, SQRDMULH */
        int64_t p = sa * sb * 2 + (U ? ((int64_t)1 << (bits - 1)) : 0);
        if (bits == 32) {   /* 2*a*b may exceed 64 bits only for INT32_MIN^2 */
            if (sa == INT32_MIN && sb == INT32_MIN) return 0x7FFFFFFF;
        }
        return sat_s(p >> bits, bits, &q);
    }
    }
    *ok = 0;
    return 0;
}

static int simd_fp3(C *c, uint32_t in, unsigned Q, unsigned U, unsigned scalar)
{
    unsigned sz = BIT(in, 22), op = BIT(in, 23), opc = BITS(in, 15, 11), rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16);
    unsigned esz = sz ? 8 : 4, n = scalar ? 1 : (Q ? 16 : 8) / esz, i;
    a64vreg r = c->vr[rd], A = c->vr[rn], B = c->vr[rm];
    for (i = 0; i < n; i++) {
        double a, b, x = 0;
        uint64_t la, lb;
        int pair = U && !op && (opc == 0x1A || opc == 0x1E || opc == 0x18);   /* FADDP, FMAXP, FMAXNMP */
        int pairmin = U && op && (opc == 0x1E || opc == 0x18);                 /* FMINP, FMINNMP */
        if (pair || pairmin) {
            unsigned k = 2 * i;
            const a64vreg *src = k < n ? &A : &B;
            if (k >= n) k -= n;
            la = lane(src, esz, k); lb = lane(src, esz, k + 1);
        } else { la = lane(&A, esz, i); lb = lane(&B, esz, i); }
        a = sz ? f64(la) : f32((uint32_t)la);
        b = sz ? f64(lb) : f32((uint32_t)lb);
#define FR(v) (sz ? (v) : (double)(float)(v))
        switch (opc << 2 | U << 1 | op) {
        case 0x1A << 2 | 0: x = FR(a + b); break;                     /* FADD */
        case 0x1A << 2 | 1: x = FR(a - b); break;                     /* FSUB */
        case 0x1A << 2 | 2: x = FR(a + b); break;                     /* FADDP */
        case 0x1A << 2 | 3: x = fabs(FR(a - b)); break;               /* FABD */
        case 0x1B << 2 | 2: case 0x1B << 2 | 0: x = FR(a * b); break; /* FMUL, FMULX */
        case 0x1F << 2 | 2: x = FR(a / b); break;                     /* FDIV */
        case 0x19 << 2 | 0: case 0x19 << 2 | 1: {                     /* FMLA, FMLS */
            uint64_t ld = lane(&r, esz, i);
            double dd = sz ? f64(ld) : f32((uint32_t)ld);
            if (op) a = -a;
            x = sz ? fma(a, b, dd) : (double)fmaf((float)a, (float)b, (float)dd);
            break;
        }
        case 0x1E << 2 | 0: case 0x1E << 2 | 2: x = fminmax(a, b, 1, 0); break;   /* FMAX, FMAXP */
        case 0x1E << 2 | 1: case 0x1E << 2 | 3: x = fminmax(a, b, 0, 0); break;   /* FMIN, FMINP */
        case 0x18 << 2 | 0: case 0x18 << 2 | 2: x = fminmax(a, b, 1, 1); break;   /* FMAXNM(P) */
        case 0x18 << 2 | 1: case 0x18 << 2 | 3: x = fminmax(a, b, 0, 1); break;   /* FMINNM(P) */
        case 0x1C << 2 | 0: setlane(&r, esz, i, a == b ? ones(esz * 8) : 0); continue;   /* FCMEQ */
        case 0x1C << 2 | 2: setlane(&r, esz, i, a >= b ? ones(esz * 8) : 0); continue;   /* FCMGE */
        case 0x1C << 2 | 3: setlane(&r, esz, i, a > b ? ones(esz * 8) : 0); continue;    /* FCMGT */
        case 0x1D << 2 | 2: setlane(&r, esz, i, fabs(a) >= fabs(b) ? ones(esz * 8) : 0); continue;   /* FACGE */
        case 0x1D << 2 | 3: setlane(&r, esz, i, fabs(a) > fabs(b) ? ones(esz * 8) : 0); continue;    /* FACGT */
        case 0x1F << 2 | 0: x = 2.0 - a * b; break;                   /* FRECPS */
        case 0x1F << 2 | 1: x = (3.0 - a * b) / 2.0; break;           /* FRSQRTS */
        default: return undef(c, in);
        }
#undef FR
        setlane(&r, esz, i, sz ? b64(x) : b32((float)x));
    }
    if (scalar) { r.d[1] = 0; if (esz == 4) r.d[0] &= 0xFFFFFFFFu; }
    else if (!Q) r.d[1] = 0;
    c->vr[rd] = r;
    return 1;
}

static int simd_three_same(C *c, uint32_t in, int scalar)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), size = BITS(in, 23, 22), opc = BITS(in, 15, 11);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16), esz = 1u << size, n, i;
    a64vreg r, A = c->vr[rn], B = c->vr[rm], D = c->vr[rd];
    int ok = 1;
    if (opc >= 0x18) return simd_fp3(c, in, Q, U, (unsigned)scalar);
    if (opc == 0x03) {                                                    /* logical */
        unsigned k;
        for (k = 0; k < 2; k++) {
            uint64_t a = A.d[k], b = B.d[k], d = D.d[k], x;
            switch (U << 2 | size) {
            case 0: x = a & b; break;
            case 1: x = a & ~b; break;
            case 2: x = a | b; break;
            case 3: x = a | ~b; break;
            case 4: x = a ^ b; break;
            case 5: x = (d & a) | (~d & b); break;                        /* BSL */
            case 6: x = (d & ~b) | (a & b); break;                        /* BIT */
            default: x = (d & b) | (a & ~b); break;                       /* BIF */
            }
            r.d[k] = x;
        }
        if (!Q) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    if (opc == 0x14 || opc == 0x15 || (opc == 0x17 && !U)) {              /* pairwise: xMAXP, xMINP, ADDP */
        n = (Q ? 16 : 8) / esz;
        r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) {
            unsigned k = 2 * i;
            const a64vreg *src = k < n ? &A : &B;
            uint64_t a, b, x;
            if (k >= n) k -= n;
            a = lane(src, esz, k); b = lane(src, esz, k + 1);
            if (opc == 0x17) x = (a + b) & ones(esz * 8);
            else x = int3(c, opc == 0x14 ? 0x0C : 0x0D, U, esz, a, b, 0, &ok);
            setlane(&r, esz, i, x);
        }
        if (!Q) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    n = scalar ? 1 : (Q ? 16 : 8) / esz;
    r.d[0] = r.d[1] = 0;
    for (i = 0; i < n && ok; i++)
        setlane(&r, esz, i, int3(c, opc, U, esz, lane(&A, esz, i), lane(&B, esz, i), lane(&D, esz, i), &ok));
    if (!ok) return undef(c, in);
    if (!Q && !scalar) r.d[1] = 0;
    c->vr[rd] = r;
    return 1;
}

static int simd_three_diff(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), size = BITS(in, 23, 22), opc = BITS(in, 15, 12);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16), esz = 1u << size, wsz = esz * 2;
    unsigned n = 8 / esz, i, off = Q ? n : 0;
    a64vreg r = c->vr[rd], A = c->vr[rn], B = c->vr[rm], D = c->vr[rd];
    if (opc == 4 || opc == 6) {                                           /* ADDHN, SUBHN (narrow, high half) */
        for (i = 0; i < n; i++) {
            uint64_t a = lane(&A, wsz, i), b = lane(&B, wsz, i), x = opc == 4 ? a + b : a - b;
            if (U) x += (uint64_t)1 << (esz * 8 - 1);
            setlane(&r, esz, off + i, (x >> (esz * 8)) & ones(esz * 8));
        }
        if (!Q) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    r.d[0] = r.d[1] = 0;
    for (i = 0; i < n; i++) {
        uint64_t a, b, d = lane(&D, wsz, i), x;
        int64_t sa, sb;
        if (opc == 1 || opc == 3) a = lane(&A, wsz, i);                   /* xADDW, xSUBW: Vn is wide */
        else a = lane(&A, esz, off + i);
        b = lane(&B, esz, off + i);
        sa = (opc == 1 || opc == 3) ? (int64_t)a : sl(a, esz);
        sb = sl(b, esz);
        if (U) { sa = (int64_t)a; sb = (int64_t)b; }
        else if (opc == 1 || opc == 3) sa = sl(a, wsz);
        switch (opc) {
        case 0: case 1: x = (uint64_t)(sa + sb); break;
        case 2: case 3: x = (uint64_t)(sa - sb); break;
        case 5: x = d + (uint64_t)(sa > sb ? sa - sb : sb - sa); break;   /* xABAL */
        case 7: x = (uint64_t)(sa > sb ? sa - sb : sb - sa); break;       /* xABDL */
        case 8: x = d + (uint64_t)(sa * sb); break;                       /* xMLAL */
        case 10: x = d - (uint64_t)(sa * sb); break;                      /* xMLSL */
        case 12: x = (uint64_t)(sa * sb); break;                          /* xMULL */
        case 9: case 11: case 13: {                                        /* SQDMLAL, SQDMLSL, SQDMULL */
            int q = 0;
            int64_t p = sa * sb * 2;
            x = opc == 13 ? (uint64_t)p : opc == 9 ? (uint64_t)((int64_t)sext(d, wsz * 8) + p) : (uint64_t)((int64_t)sext(d, wsz * 8) - p);
            x = sat_s((int64_t)x, wsz * 8, &q);
            break;
        }
        case 14: {                                                         /* PMULL (8-bit and 64-bit) */
            unsigned k;
            if (esz == 8) {
                uint64_t lo = 0, hi = 0;
                a = lane(&A, 8, Q); b = lane(&B, 8, Q);
                for (k = 0; k < 64; k++) if (b >> k & 1) { lo ^= a << k; if (k) hi ^= a >> (64 - k); }
                c->vr[rd].d[0] = lo; c->vr[rd].d[1] = hi;
                return 1;
            }
            x = 0;
            for (k = 0; k < esz * 8; k++) if (b >> k & 1) x ^= a << k;
            break;
        }
        default: return undef(c, in);
        }
        setlane(&r, wsz, i, x & ones(wsz * 8));
    }
    c->vr[rd] = r;
    return 1;
}

static int simd_two_misc(C *c, uint32_t in, int scalar)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), size = BITS(in, 23, 22), opc = BITS(in, 16, 12);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), esz = 1u << size, n, i, bits = esz * 8;
    a64vreg r, A = c->vr[rn];
    int q = 0;
    r.d[0] = r.d[1] = 0;
    n = scalar ? 1 : (Q ? 16 : 8) / esz;
    switch (opc) {
    case 0x00: case 0x01: {                                               /* REV64, REV32, REV16 */
        unsigned cont = opc == 1 ? 2 : U ? 4 : 8, per = cont / esz, k;
        if (esz >= cont) return undef(c, in);
        for (i = 0; i < n; i += per)
            for (k = 0; k < per; k++) setlane(&r, esz, i + k, lane(&A, esz, i + per - 1 - k));
        break;
    }
    case 0x02: case 0x06: {                                               /* xADDLP, xADALP */
        a64vreg D = c->vr[rd];
        for (i = 0; i < n / 2; i++) {
            uint64_t a = lane(&A, esz, 2 * i), b = lane(&A, esz, 2 * i + 1);
            uint64_t x = U ? a + b : (uint64_t)(sl(a, esz) + sl(b, esz));
            if (opc == 6) x += lane(&D, esz * 2, i);
            setlane(&r, esz * 2, i, x & ones(bits * 2));
        }
        break;
    }
    case 0x04:                                                            /* CLS, CLZ */
        for (i = 0; i < n; i++) {
            uint64_t a = lane(&A, esz, i);
            setlane(&r, esz, i, U ? clz64(a, bits) : clz64(((a >> 1) ^ a) & ones(bits - 1), bits - 1));
        }
        break;
    case 0x05:                                                            /* CNT, NOT, RBIT */
        for (i = 0; i < (Q ? 16u : 8u); i++) {
            uint64_t a = lane(&A, 1, i), x = 0;
            unsigned k;
            if (!U) { for (k = 0; k < 8; k++) x += a >> k & 1; }
            else if (size == 0) x = ~a & 0xFF;
            else for (k = 0; k < 8; k++) if (a >> k & 1) x |= 1u << (7 - k);
            setlane(&r, 1, i, x);
        }
        break;
    case 0x07:                                                            /* SQABS, SQNEG */
        for (i = 0; i < n; i++) { int64_t a = sl(lane(&A, esz, i), esz); setlane(&r, esz, i, sat_s(U ? -a : (a < 0 ? -a : a), bits, &q)); }
        break;
    case 0x08: case 0x09: case 0x0A:                                      /* CMGT/CMGE/CMEQ/CMLE/CMLT #0 */
        for (i = 0; i < n; i++) {
            int64_t a = sl(lane(&A, esz, i), esz);
            int t = opc == 8 ? (U ? a >= 0 : a > 0) : opc == 9 ? (U ? a <= 0 : a == 0) : a < 0;
            setlane(&r, esz, i, t ? ones(bits) : 0);
        }
        break;
    case 0x0B:                                                            /* ABS, NEG */
        for (i = 0; i < n; i++) { int64_t a = sl(lane(&A, esz, i), esz); setlane(&r, esz, i, (uint64_t)(U ? -a : (a < 0 ? -a : a)) & ones(bits)); }
        break;
    case 0x12: case 0x14: {                                               /* XTN, SQXTUN, SQXTN, UQXTN */
        unsigned off = Q ? 8 / esz : 0;
        r = c->vr[rd];
        if (scalar) { r.d[0] = r.d[1] = 0; off = 0; }
        for (i = 0; i < (scalar ? 1u : 8 / esz); i++) {
            uint64_t a = lane(&A, esz * 2, i), x;
            if (opc == 0x12 && !U) x = a & ones(bits);
            else if (opc == 0x12) x = sat_u(sl(a, esz * 2), bits, &q);
            else if (!U) x = sat_s(sl(a, esz * 2), bits, &q);
            else x = a > ones(bits) ? ones(bits) : a;
            setlane(&r, esz, off + i, x);
        }
        if (!Q || scalar) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    case 0x13:                                                            /* SHLL */
        if (!U) return undef(c, in);
        for (i = 0; i < 8 / esz; i++) setlane(&r, esz * 2, i, lane(&A, esz, (Q ? 8 / esz : 0) + i) << bits);
        c->vr[rd] = r;
        return 1;
    default: {
        /* floating point: size<1> and opc (with U) */
        unsigned sz = BIT(in, 22), fesz = sz ? 8 : 4, fn = scalar ? 1 : (Q ? 16 : 8) / fesz, hi = BIT(in, 23);
        unsigned key = opc << 2 | U << 1 | hi;
        if (key == (0x16 << 2 | 0 << 1 | 0) || key == (0x16 << 2 | 1 << 1 | 0)) {   /* FCVTN, FCVTXN */
            unsigned off = Q ? (sz ? 2 : 4) : 0, k;
            r = c->vr[rd];
            for (k = 0; k < (sz ? 2u : 4u); k++) {
                if (sz) setlane(&r, 4, off + k, b32((float)f64(lane(&A, 8, k))));
                else { /* to half */ a64vreg t; c->vr[31 & rd].d[0] = c->vr[rd].d[0]; t = r; (void)t; return undef(c, in); }
            }
            if (!Q) r.d[1] = 0;
            c->vr[rd] = r;
            return 1;
        }
        if (key == (0x17 << 2 | 0)) {                                     /* FCVTL */
            unsigned off = Q ? 2 : 0, k;
            if (!sz) return undef(c, in);
            for (k = 0; k < 2; k++) setlane(&r, 8, k, b64((double)f32((uint32_t)lane(&A, 4, off + k))));
            c->vr[rd] = r;
            return 1;
        }
        for (i = 0; i < fn; i++) {
            uint64_t la = lane(&A, fesz, i), x;
            double a = sz ? f64(la) : f32((uint32_t)la), v;
            switch (key) {
            case 0x0F << 2 | 0 << 1 | 1: x = la & ~((uint64_t)1 << (fesz * 8 - 1)); break;   /* FABS */
            case 0x0F << 2 | 1 << 1 | 1: x = la ^ ((uint64_t)1 << (fesz * 8 - 1)); break;    /* FNEG */
            case 0x1F << 2 | 1 << 1 | 1: v = sz ? sqrt(a) : (double)sqrtf((float)a); x = sz ? b64(v) : b32((float)v); break;   /* FSQRT */
            case 0x1D << 2 | 0 << 1 | 0: x = sz ? b64((double)(int64_t)la) : b32((float)(int32_t)la); break;     /* SCVTF */
            case 0x1D << 2 | 1 << 1 | 0: x = sz ? b64((double)la) : b32((float)(uint32_t)la); break;            /* UCVTF */
            case 0x1B << 2 | 0 << 1 | 1: x = fcvt_int(a, 1, fesz * 8, 3); break;           /* FCVTZS */
            case 0x1B << 2 | 1 << 1 | 1: x = fcvt_int(a, 0, fesz * 8, 3); break;           /* FCVTZU */
            case 0x1A << 2 | 0 << 1 | 0: x = fcvt_int(a, 1, fesz * 8, 0); break;           /* FCVTNS */
            case 0x1A << 2 | 1 << 1 | 0: x = fcvt_int(a, 0, fesz * 8, 0); break;           /* FCVTNU */
            case 0x1B << 2 | 0 << 1 | 0: x = fcvt_int(a, 1, fesz * 8, 1); break;           /* FCVTMS */
            case 0x1A << 2 | 0 << 1 | 1: x = fcvt_int(a, 1, fesz * 8, 2); break;           /* FCVTPS */
            case 0x1C << 2 | 0 << 1 | 0: x = fcvt_int(a, 1, fesz * 8, 4); break;           /* FCVTAS */
            case 0x18 << 2 | 0 << 1 | 0: case 0x18 << 2 | 0 << 1 | 1: case 0x19 << 2 | 0 << 1 | 0:
            case 0x19 << 2 | 0 << 1 | 1: case 0x18 << 2 | 1 << 1 | 0: case 0x19 << 2 | 1 << 1 | 0: case 0x19 << 2 | 1 << 1 | 1: {
                /* FRINTN (18,0,0) FRINTP (18,0,1) FRINTM (19,0,0) FRINTZ (19,0,1) FRINTA (18,1,0) FRINTX (19,1,0) FRINTI (19,1,1) */
                unsigned mode = key == (0x18 << 2) ? 0 : key == (0x18 << 2 | 1) ? 2 : key == (0x19 << 2) ? 1 :
                                key == (0x19 << 2 | 1) ? 3 : key == (0x18 << 2 | 2) ? 4 : 0;
                v = frint_mode(a, mode);
                x = sz ? b64(v) : b32((float)v);
                break;
            }
            case 0x0C << 2 | 0 << 1 | 1: x = a > 0 ? ones(fesz * 8) : 0; break;           /* FCMGT #0 */
            case 0x0C << 2 | 1 << 1 | 1: x = a >= 0 ? ones(fesz * 8) : 0; break;          /* FCMGE #0 */
            case 0x0D << 2 | 0 << 1 | 1: x = a == 0 ? ones(fesz * 8) : 0; break;          /* FCMEQ #0 */
            case 0x0D << 2 | 1 << 1 | 1: x = a <= 0 ? ones(fesz * 8) : 0; break;          /* FCMLE #0 */
            case 0x0E << 2 | 0 << 1 | 1: x = a < 0 ? ones(fesz * 8) : 0; break;           /* FCMLT #0 */
            case 0x1D << 2 | 0 << 1 | 1: v = 1.0 / a; x = sz ? b64(v) : b32((float)v); break;            /* FRECPE */
            case 0x1D << 2 | 1 << 1 | 1: v = 1.0 / sqrt(a); x = sz ? b64(v) : b32((float)v); break;      /* FRSQRTE */
            default: return undef(c, in);
            }
            setlane(&r, fesz, i, x);
        }
        if (!Q || scalar) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    }
    if (!Q || scalar) r.d[1] = 0;
    c->vr[rd] = r;
    return 1;
}

static int simd_across(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), size = BITS(in, 23, 22), opc = BITS(in, 16, 12);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), esz = 1u << size, n = (Q ? 16 : 8) / esz, i;
    a64vreg A = c->vr[rn];
    uint64_t acc;
    int64_t sacc;
    if (opc == 0x0C || opc == 0x0F) {                                     /* FMAXNMV, FMINNMV, FMAXV, FMINV (single) */
        double x = f32((uint32_t)lane(&A, 4, 0));
        for (i = 1; i < 4; i++) x = fminmax(x, f32((uint32_t)lane(&A, 4, i)), !BIT(in, 23), opc == 0x0C);
        c->vr[rd].d[0] = b32((float)x); c->vr[rd].d[1] = 0;
        return 1;
    }
    acc = lane(&A, esz, 0);
    sacc = sl(acc, esz);
    for (i = 1; i < n; i++) {
        uint64_t a = lane(&A, esz, i);
        int64_t s = sl(a, esz);
        switch (opc) {
        case 0x03: acc += a; sacc += s; break;                            /* xADDLV */
        case 0x0A: if (a > acc) acc = a; if (s > sacc) sacc = s; break;   /* xMAXV */
        case 0x1A: if (a < acc) acc = a; if (s < sacc) sacc = s; break;   /* xMINV */
        case 0x1B: acc += a; break;                                       /* ADDV */
        default: return undef(c, in);
        }
    }
    c->vr[rd].d[1] = 0;
    if (opc == 0x03) c->vr[rd].d[0] = U ? acc : (uint64_t)sacc & ones(esz * 16);
    else if (opc == 0x1B) c->vr[rd].d[0] = acc & ones(esz * 8);
    else c->vr[rd].d[0] = (U ? acc : (uint64_t)sacc) & ones(esz * 8);
    if (n == 1) return undef(c, in);
    return 1;
}

static int simd_copy(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), op = BIT(in, 29), imm5 = BITS(in, 20, 16), imm4 = BITS(in, 14, 11);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), size = 0, esz, idx, n, i;
    while (size < 4 && !(imm5 >> size & 1)) size++;
    if (size > 3) return undef(c, in);
    esz = 1u << size;
    idx = imm5 >> (size + 1);
    n = (Q ? 16 : 8) / esz;
    if (op) {                                                             /* INS (element) */
        unsigned src = imm4 >> size;
        setlane(&c->vr[rd], esz, idx, lane(&c->vr[rn], esz, src));
        return 1;
    }
    switch (imm4) {
    case 0: {                                                             /* DUP (element) */
        uint64_t v = lane(&c->vr[rn], esz, idx);
        a64vreg r; r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) setlane(&r, esz, i, v);
        c->vr[rd] = r;
        return 1;
    }
    case 1: {                                                             /* DUP (general) */
        uint64_t v = X(c, rn) & ones(esz * 8);
        a64vreg r; r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) setlane(&r, esz, i, v);
        c->vr[rd] = r;
        return 1;
    }
    case 3: setlane(&c->vr[rd], esz, idx, X(c, rn)); return 1;            /* INS (general) */
    case 5: { uint64_t v = sext(lane(&c->vr[rn], esz, idx), esz * 8); SX(c, rd, Q ? v : (uint32_t)v); return 1; }   /* SMOV */
    case 7: SX(c, rd, lane(&c->vr[rn], esz, idx)); return 1;              /* UMOV */
    }
    return undef(c, in);
}

static uint64_t expand_imm(unsigned op, unsigned cmode, unsigned imm8)
{
    uint64_t imm = 0;
    unsigned i;
    switch (cmode >> 1) {
    case 0: imm = replicate((uint64_t)imm8, 32); break;
    case 1: imm = replicate((uint64_t)imm8 << 8, 32); break;
    case 2: imm = replicate((uint64_t)imm8 << 16, 32); break;
    case 3: imm = replicate((uint64_t)imm8 << 24, 32); break;
    case 4: imm = replicate((uint64_t)imm8, 16); break;
    case 5: imm = replicate((uint64_t)imm8 << 8, 16); break;
    case 6: imm = (cmode & 1) ? replicate((uint64_t)imm8 << 16 | 0xFFFF, 32) : replicate((uint64_t)imm8 << 8 | 0xFF, 32); break;
    case 7:
        if (!(cmode & 1) && !op) imm = replicate(imm8, 8);
        else if (!(cmode & 1) && op) { for (i = 0; i < 8; i++) if (imm8 >> i & 1) imm |= (uint64_t)0xFF << (8 * i); }
        else if (!op) imm = replicate(vfp_expand_imm(imm8, 0), 32);
        else imm = vfp_expand_imm(imm8, 1);
        break;
    }
    return imm;
}

static int simd_modimm(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), op = BIT(in, 29), cmode = BITS(in, 15, 12), rd = BITS(in, 4, 0);
    unsigned imm8 = BITS(in, 18, 16) << 5 | BITS(in, 9, 5);
    uint64_t imm = expand_imm(op, cmode, imm8);
    a64vreg *v = &c->vr[rd];
    int orr_bic = (cmode < 12 && (cmode & 1));
    if (orr_bic) {
        if (op) { v->d[0] &= ~imm; v->d[1] &= ~imm; }
        else { v->d[0] |= imm; v->d[1] |= imm; }
    } else {
        if (op && cmode < 14) imm = ~imm;                                 /* MVNI */
        v->d[0] = imm;
        v->d[1] = imm;
    }
    if (!Q) v->d[1] = 0;
    return 1;
}

static int simd_shift_imm(C *c, uint32_t in, int scalar)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), immh = BITS(in, 22, 19), immb = BITS(in, 18, 16), opc = BITS(in, 15, 11);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), esz, n, i, bits, sh = immh << 3 | immb;
    a64vreg r, A = c->vr[rn], D = c->vr[rd];
    int q = 0;
    if (immh & 8) esz = 8; else if (immh & 4) esz = 4; else if (immh & 2) esz = 2; else esz = 1;
    bits = esz * 8;
    r.d[0] = r.d[1] = 0;
    if (opc >= 0x10 && opc <= 0x13) {                                     /* narrowing: SHRN.., SQSHRN.., SQSHRUN.. */
        unsigned nsz = esz, wsz = esz * 2, rsh = 2 * nsz * 8 - sh, off;
        if (immh & 8) return undef(c, in);
        r = D;
        off = (Q && !scalar) ? 8 / nsz : 0;
        if (scalar) r.d[0] = r.d[1] = 0;
        for (i = 0; i < (scalar ? 1u : 8 / nsz); i++) {
            uint64_t a = lane(&A, wsz, i), x;
            int64_t s = sl(a, wsz);
            int rnd = opc & 1;
            if (rnd) { s += (int64_t)1 << (rsh - 1); a += (uint64_t)1 << (rsh - 1); }
            if (opc == 0x10 && !U) x = (a >> rsh) & ones(nsz * 8);                 /* SHRN */
            else if (opc == 0x11 && !U) x = (a >> rsh) & ones(nsz * 8);            /* RSHRN */
            else if (opc <= 0x11) x = sat_u(s >> rsh, nsz * 8, &q);                /* SQSHRUN, SQRSHRUN */
            else if (!U) x = sat_s(s >> rsh, nsz * 8, &q);                         /* SQSHRN, SQRSHRN */
            else { uint64_t t = a >> rsh; x = t > ones(nsz * 8) ? ones(nsz * 8) : t; }   /* UQSHRN */
            setlane(&r, nsz, off + i, x);
        }
        if (!Q || scalar) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    if (opc == 0x14) {                                                    /* SSHLL, USHLL (SXTL, UXTL) */
        unsigned lsh = sh - bits, off = Q ? 8 / esz : 0;
        if (immh & 8) return undef(c, in);
        for (i = 0; i < 8 / esz; i++) {
            uint64_t a = lane(&A, esz, off + i);
            uint64_t x = U ? a : (uint64_t)sl(a, esz);
            setlane(&r, esz * 2, i, (x << lsh) & ones(bits * 2));
        }
        c->vr[rd] = r;
        return 1;
    }
    n = scalar ? 1 : (Q ? 16 : 8) / esz;
    for (i = 0; i < n; i++) {
        uint64_t a = lane(&A, esz, i), d = lane(&D, esz, i), x;
        unsigned rsh = 2 * bits - sh, lsh = sh - bits;
        switch (opc) {
        case 0x00: x = vshl(a, -(int64_t)rsh, esz, !U, 0); break;                  /* SSHR, USHR */
        case 0x02: x = (d + vshl(a, -(int64_t)rsh, esz, !U, 0)) & ones(bits); break;   /* SSRA, USRA */
        case 0x04: x = vshl(a, -(int64_t)rsh, esz, !U, 1); break;                  /* SRSHR, URSHR */
        case 0x06: x = (d + vshl(a, -(int64_t)rsh, esz, !U, 1)) & ones(bits); break;   /* SRSRA, URSRA */
        case 0x08: {                                                                /* SRI */
            uint64_t m = rsh >= bits ? 0 : ones(bits) >> rsh;
            if (!U) return undef(c, in);
            x = (d & ~m) | ((rsh >= 64 ? 0 : a >> rsh) & m);
            break;
        }
        case 0x0A:                                                                  /* SHL, SLI */
            if (U) { uint64_t m = (ones(bits) << lsh) & ones(bits); x = (d & ~m) | ((a << lsh) & m); }
            else x = (a << lsh) & ones(bits);
            break;
        case 0x0C: x = U ? sat_u(sl(a, esz) * ((int64_t)1 << lsh), bits, &q) : 0; break;   /* SQSHLU */
        case 0x0E:                                                                  /* SQSHL, UQSHL (immediate) */
            if (U) { x = (lsh && a > (ones(bits) >> lsh)) ? ones(bits) : (a << lsh) & ones(bits); }
            else x = sat_s(sl(a, esz) * ((int64_t)1 << lsh), bits, &q);
            break;
        case 0x1C: {                                                                /* SCVTF, UCVTF (fixed) */
            double v = U ? (double)a : (double)sl(a, esz);
            v = ldexp(v, -(int)rsh);
            x = esz == 8 ? b64(v) : b32((float)v);
            break;
        }
        case 0x1F: {                                                                /* FCVTZS, FCVTZU (fixed) */
            double v = esz == 8 ? f64(a) : f32((uint32_t)a);
            x = fcvt_int(ldexp(v, (int)rsh), !U, bits, 3);
            break;
        }
        default: return undef(c, in);
        }
        setlane(&r, esz, i, x);
    }
    if (!Q || scalar) r.d[1] = 0;
    c->vr[rd] = r;
    return 1;
}

static int simd_permute(C *c, uint32_t in)
{
    unsigned Q = BIT(in, 30), size = BITS(in, 23, 22), opc = BITS(in, 14, 12);
    unsigned rd = BITS(in, 4, 0), rn = BITS(in, 9, 5), rm = BITS(in, 20, 16), esz = 1u << size, n = (Q ? 16 : 8) / esz, i;
    a64vreg r, A = c->vr[rn], B = c->vr[rm];
    unsigned part = opc >> 2;
    r.d[0] = r.d[1] = 0;
    for (i = 0; i < n; i++) {
        uint64_t x;
        switch (opc & 3) {
        case 1: { unsigned k = 2 * i + part; x = k < n ? lane(&A, esz, k) : lane(&B, esz, k - n); break; }   /* UZP */
        case 2: { unsigned p = i & ~1u; x = (i & 1) ? lane(&B, esz, p + part) : lane(&A, esz, p + part); break; }   /* TRN */
        case 3: { unsigned base = part * n / 2 + i / 2; x = (i & 1) ? lane(&B, esz, base) : lane(&A, esz, base); break; }   /* ZIP */
        default: return undef(c, in);
        }
        setlane(&r, esz, i, x);
    }
    c->vr[rd] = r;
    return 1;
}

static int simd_by_elem(C *c, uint32_t in, int scalar)
{
    unsigned Q = BIT(in, 30), U = BIT(in, 29), size = BITS(in, 23, 22), opc = BITS(in, 15, 12);
    unsigned L = BIT(in, 21), M = BIT(in, 20), H = BIT(in, 11), rd = BITS(in, 4, 0), rn = BITS(in, 9, 5);
    unsigned rm = BITS(in, 19, 16), esz, idx, n, i;
    a64vreg r, A = c->vr[rn], D = c->vr[rd];
    uint64_t e;
    int fp = (opc == 1 || opc == 5 || opc == 9) && !(U && opc != 9);
    if (fp) {                                                             /* FMLA, FMLS, FMUL, FMULX by element */
        unsigned sz = BIT(in, 22);
        esz = sz ? 8 : 4;
        idx = sz ? H : (H << 1 | L);
        rm |= M << 4;
        e = lane(&c->vr[rm], esz, idx);
        n = scalar ? 1 : (Q ? 16 : 8) / esz;
        r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) {
            uint64_t la = lane(&A, esz, i), ld = lane(&D, esz, i);
            double a = sz ? f64(la) : f32((uint32_t)la), b = sz ? f64(e) : f32((uint32_t)e), d = sz ? f64(ld) : f32((uint32_t)ld), x;
            if (opc == 9) x = sz ? a * b : (double)((float)a * (float)b);
            else { if (opc == 5) a = -a; x = sz ? fma(a, b, d) : (double)fmaf((float)a, (float)b, (float)d); }
            setlane(&r, esz, i, sz ? b64(x) : b32((float)x));
        }
        if (!Q || scalar) r.d[1] = 0;
        c->vr[rd] = r;
        return 1;
    }
    if (size == 1) { esz = 2; idx = H << 2 | L << 1 | M; }
    else if (size == 2) { esz = 4; idx = H << 1 | L; rm |= M << 4; }
    else return undef(c, in);
    e = lane(&c->vr[rm], esz, idx);
    r.d[0] = r.d[1] = 0;
    if (opc == 2 || opc == 6 || opc == 10 || opc == 3 || opc == 7 || opc == 11) {   /* long forms */
        unsigned off = Q ? 8 / esz : 0, wsz = esz * 2;
        for (i = 0; i < 8 / esz; i++) {
            uint64_t a = lane(&A, esz, off + i), d = lane(&D, wsz, i), x;
            int64_t p = U ? (int64_t)(a * e) : sl(a, esz) * sl(e, esz);
            int q = 0;
            switch (opc) {
            case 2: x = d + (uint64_t)p; break;
            case 6: x = d - (uint64_t)p; break;
            case 10: x = (uint64_t)p; break;
            case 3: x = sat_s(sl(d, wsz) + 2 * p, wsz * 8, &q); break;
            case 7: x = sat_s(sl(d, wsz) - 2 * p, wsz * 8, &q); break;
            default: x = sat_s(2 * p, wsz * 8, &q); break;
            }
            setlane(&r, wsz, i, x & ones(wsz * 8));
        }
        c->vr[rd] = r;
        return 1;
    }
    n = scalar ? 1 : (Q ? 16 : 8) / esz;
    for (i = 0; i < n; i++) {
        uint64_t a = lane(&A, esz, i), d = lane(&D, esz, i), x;
        int ok = 1;
        switch (opc) {
        case 0: x = int3(c, 0x12, 0, esz, a, e, d, &ok); break;           /* MLA */
        case 4: x = int3(c, 0x12, 1, esz, a, e, d, &ok); break;           /* MLS */
        case 8: x = (a * e) & ones(esz * 8); break;                       /* MUL */
        case 12: case 13: x = int3(c, 0x16, opc == 13, esz, a, e, d, &ok); break;   /* SQDMULH, SQRDMULH */
        default: return undef(c, in);
        }
        setlane(&r, esz, i, x);
    }
    if (!Q || scalar) r.d[1] = 0;
    c->vr[rd] = r;
    return 1;
}

static int simd(C *c, uint32_t in)
{
    if ((in & 0x9F200400) == 0x0E200400) return simd_three_same(c, in, 0);
    if ((in & 0x9F3E0C00) == 0x0E200800) return simd_two_misc(c, in, 0);
    if ((in & 0x9F3E0C00) == 0x0E300800) return simd_across(c, in);
    if ((in & 0x9F200C00) == 0x0E200000) return simd_three_diff(c, in);
    if ((in & 0x9FE08400) == 0x0E000400) return simd_copy(c, in);
    if ((in & 0xBF208C00) == 0x0E000800) return simd_permute(c, in);
    if ((in & 0xBFE08400) == 0x2E000000) {                                /* EXT */
        unsigned Q = BIT(in, 30), pos = BITS(in, 14, 11), n = Q ? 16 : 8, i;
        a64vreg r, A = c->vr[BITS(in, 9, 5)], B = c->vr[BITS(in, 20, 16)];
        if (!Q && pos >= 8) return undef(c, in);
        r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) setlane(&r, 1, i, i + pos < n ? lane(&A, 1, i + pos) : lane(&B, 1, i + pos - n));
        c->vr[BITS(in, 4, 0)] = r;
        return 1;
    }
    if ((in & 0xBF208C00) == 0x0E000000) {                                /* TBL, TBX */
        unsigned Q = BIT(in, 30), len = BITS(in, 14, 13) + 1, tbx = BIT(in, 12), rn = BITS(in, 9, 5), n = Q ? 16 : 8, i;
        a64vreg r = c->vr[BITS(in, 4, 0)], idx = c->vr[BITS(in, 20, 16)];
        if (!tbx) r.d[0] = r.d[1] = 0;
        for (i = 0; i < n; i++) {
            unsigned k = (unsigned)lane(&idx, 1, i);
            if (k < 16 * len) setlane(&r, 1, i, lane(&c->vr[(rn + k / 16) & 31], 1, k % 16));
        }
        if (!Q) r.d[1] = 0;
        c->vr[BITS(in, 4, 0)] = r;
        return 1;
    }
    if ((in & 0x9FF80400) == 0x0F000400) return simd_modimm(c, in);
    if ((in & 0x9F800400) == 0x0F000400) return simd_shift_imm(c, in, 0);
    if ((in & 0x9F000400) == 0x0F000000) return simd_by_elem(c, in, 0);
    /* scalar */
    if ((in & 0xDF200400) == 0x5E200400) return simd_three_same(c, in, 1);
    if ((in & 0xDF3E0C00) == 0x5E200800) return simd_two_misc(c, in, 1);
    if ((in & 0xDF3E0C00) == 0x5E300800) {                                /* scalar pairwise */
        unsigned U = BIT(in, 29), opc = BITS(in, 16, 12), sz = BIT(in, 22), rd = BITS(in, 4, 0), rn = BITS(in, 9, 5);
        a64vreg A = c->vr[rn];
        if (!U && opc == 0x1B) { c->vr[rd].d[0] = A.d[0] + A.d[1]; c->vr[rd].d[1] = 0; return 1; }   /* ADDP D */
        if (U && (opc == 0x0D || opc == 0x0F || opc == 0x0C)) {           /* FADDP, FMAXP, FMAXNMP / FMINP */
            unsigned esz = sz ? 8 : 4;
            double a = sz ? f64(lane(&A, 8, 0)) : f32((uint32_t)lane(&A, 4, 0));
            double b = sz ? f64(lane(&A, 8, 1)) : f32((uint32_t)lane(&A, 4, 1)), x;
            if (opc == 0x0D) x = sz ? a + b : (double)((float)a + (float)b);
            else x = fminmax(a, b, !BIT(in, 23), opc == 0x0C);
            c->vr[rd].d[1] = 0;
            c->vr[rd].d[0] = esz == 8 ? b64(x) : b32((float)x);
            return 1;
        }
        return undef(c, in);
    }
    if ((in & 0xFFE0FC00) == 0x5E000400) {                                /* DUP (element), scalar */
        unsigned imm5 = BITS(in, 20, 16), size = 0;
        uint64_t v;
        while (size < 4 && !(imm5 >> size & 1)) size++;
        if (size > 3) return undef(c, in);
        v = lane(&c->vr[BITS(in, 9, 5)], 1u << size, imm5 >> (size + 1));
        c->vr[BITS(in, 4, 0)].d[0] = v;
        c->vr[BITS(in, 4, 0)].d[1] = 0;
        return 1;
    }
    if ((in & 0xDF800400) == 0x5F000400) return simd_shift_imm(c, in, 1);
    if ((in & 0xDF000400) == 0x5F000000) return simd_by_elem(c, in, 1);
    if ((in & 0xDF200C00) == 0x5E200000) {                                /* scalar three different: SQDMULL etc. */
        return undef(c, in);
    }
    return undef(c, in);
}

/* -------------------------------------------------------------- the loop */
static int step(C *c, uint32_t in, int *jumped)
{
    unsigned op0 = BITS(in, 28, 25);
    if ((op0 & 0xE) == 0x8) return dp_imm(c, in);
    if ((op0 & 0xE) == 0xA) return branch(c, in, jumped);
    if ((op0 & 0x5) == 0x4) return ldst(c, in);
    if ((op0 & 0x7) == 0x5) return dp_reg(c, in);
    if ((op0 & 0x7) == 0x7) {
        if (BITS(in, 28, 25) == 0xF && !BIT(in, 30)) return fp_scalar(c, in);
        return simd(c, in);
    }
    return undef(c, in);
}

int a64_run(a64cpu *c, uint64_t stop_pc)
{
    jmp_buf jb;
    void *volatile old = c->jb;
    c->jb = &jb;
    c->fault = A64_OK;
    if (setjmp(jb)) {
        c->fault_pc = c->pc;
        c->jb = old;
        return c->fault;
    }
    while (!c->stop) {
        uint32_t in;
        int jumped = 0;
        if (c->pc == stop_pc) break;
        if (c->pc & 3) { c->fault = A64_FAULT; c->fault_addr = c->pc; c->fault_pc = c->pc; break; }
        in = (uint32_t)rd(c, c->pc, 4);
        if (!step(c, in, &jumped)) {
            c->fault_pc = c->pc;
            break;
        }
        if (!jumped) c->pc += 4;
        c->icount++;
    }
    c->jb = old;
    if (c->stop && c->fault == A64_OK) return A64_STOPPED;
    return c->fault;
}

void a64_describe_fault(a64cpu *c, char *buf, size_t n)
{
    switch (c->fault) {
    case A64_FAULT:
        snprintf(buf, n, "AArch64: memory fault at 0x%llx, pc 0x%llx (lr 0x%llx, sp 0x%llx)", (unsigned long long)c->fault_addr,
                 (unsigned long long)c->fault_pc, (unsigned long long)c->x[30], (unsigned long long)c->sp);
        break;
    case A64_UNDEF:
        snprintf(buf, n, "AArch64: instruction 0x%08x at 0x%llx not implemented (lr 0x%llx)", c->fault_insn,
                 (unsigned long long)c->fault_pc, (unsigned long long)c->x[30]);
        break;
    case A64_BRK:
        snprintf(buf, n, "AArch64: BRK at 0x%llx (lr 0x%llx)", (unsigned long long)c->fault_pc, (unsigned long long)c->x[30]);
        break;
    default:
        snprintf(buf, n, "AArch64: stopped at 0x%llx", (unsigned long long)c->pc);
    }
}
