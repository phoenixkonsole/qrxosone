/*
 * qrxarmcore: the 32-bit ARM (A32) interpreter of QRXAROS86 (see qrxarmcore.h).
 *
 * Decoding follows the ARM state encoding tables of the ARMv7-A Arm ARM: data processing and
 * miscellaneous, load/store word and byte, media, block transfers, branches, coprocessor (VFP on
 * cp10/cp11, the user registers of cp15) and supervisor call. Guest memory is little endian and read
 * byte by byte, so the same code runs on the big-endian 68100EC64.
 */
#include "qrxarmcore.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef armcpu C;

/* ------------------------------------------------------------------ memory */
void arm_init(armcpu *c)
{
    memset(c, 0, sizeof(*c));
    c->excl_addr = (uint64_t)-1;
}

void arm_free(armcpu *c)
{
    unsigned i, k;
    for (i = 0; i < ARM_L1; i++)
        if (c->l1[i]) {
            for (k = 0; k < ARM_L2; k++)
                free(c->l1[i][k]);
            free(c->l1[i]);
            c->l1[i] = NULL;
        }
}

int arm_map(armcpu *c, uint32_t addr, uint64_t size)
{
    uint64_t a = addr & ~(uint64_t)0xFFF, end = (uint64_t)addr + size;
    if (end > 0x100000000ull)
        return 0;
    for (; a < end; a += 4096) {
        uint8_t ***l2 = &c->l1[a >> 22];
        uint8_t **pp;
        if (!*l2 && !(*l2 = (uint8_t **)calloc(ARM_L2, sizeof(uint8_t *))))
            return 0;
        pp = &(*l2)[(a >> 12) & (ARM_L2 - 1)];
        if (!*pp && !(*pp = (uint8_t *)calloc(1, 4096)))
            return 0;
    }
    return 1;
}

static inline uint8_t *hp(C *c, uint32_t a)
{
    uint8_t **l2 = c->l1[a >> 22];
    uint8_t *p;
    if (!l2)
        return NULL;
    p = l2[(a >> 12) & (ARM_L2 - 1)];
    return p ? p + (a & 0xFFF) : NULL;
}

uint8_t *arm_host_ptr(armcpu *c, uint32_t addr) { return hp(c, addr); }

int arm_read_mem(armcpu *c, uint32_t addr, void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n) {
        uint8_t *p = hp(c, addr);
        uint32_t k = 4096 - (addr & 0xFFF);
        if (!p)
            return 0;
        if (k > n) k = n;
        memcpy(d, p, k);
        d += k; addr += k; n -= k;
    }
    return 1;
}

int arm_write_mem(armcpu *c, uint32_t addr, const void *src, uint32_t n)
{
    const uint8_t *s = (const uint8_t *)src;
    while (n) {
        uint8_t *p = hp(c, addr);
        uint32_t k = 4096 - (addr & 0xFFF);
        if (!p)
            return 0;
        if (k > n) k = n;
        memcpy(p, s, k);
        s += k; addr += k; n -= k;
    }
    return 1;
}

static void fault(C *c, uint32_t a)
{
    c->fault = ARM_FAULT;
    c->fault_addr = a;
    longjmp(*(jmp_buf *)c->jb, 1);
}

static uint32_t rd(C *c, uint32_t a, unsigned size)
{
    uint8_t *p = hp(c, a), b[4];
    uint32_t v = 0;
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

static void wr(C *c, uint32_t a, unsigned size, uint32_t v)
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

static uint64_t rd64(C *c, uint32_t a)
{
    uint32_t lo = rd(c, a, 4);
    return (uint64_t)rd(c, a + 4, 4) << 32 | lo;
}

static void wr64(C *c, uint32_t a, uint64_t v)
{
    if (!hp(c, a)) fault(c, a);
    if (!hp(c, a + 7)) fault(c, a + 7);
    wr(c, a, 4, (uint32_t)v);
    wr(c, a + 4, 4, (uint32_t)(v >> 32));
}

/* ---------------------------------------------------------------- registers */
#define BITS(x, hi, lo) (((x) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u))
#define BIT(x, n) (((x) >> (n)) & 1u)

#define NEXT 1              /* step results: 0 fault/stop, NEXT fall through, JUMP the pc was written */
#define JUMP 2

/* a register as an operand: the pc reads as the current instruction + 8 */
static inline uint32_t R(C *c, unsigned r) { return r == 15 ? c->r[15] + 8 : c->r[r]; }
static inline uint32_t ror32(uint32_t v, unsigned r) { r &= 31; return r ? v >> r | v << (32 - r) : v; }
static inline int32_t sx(uint32_t v, unsigned bits) { return bits >= 32 ? (int32_t)v : (int32_t)(v << (32 - bits)) >> (32 - bits); }

static int undef(C *c, uint32_t in)
{
    c->fault = ARM_UNDEF;
    c->fault_insn = in;
    return 0;
}

static int thumb(C *c, uint32_t in, uint32_t target)
{
    c->fault = ARM_UNDEF;
    c->fault_thumb = 1;
    c->fault_insn = in;
    c->fault_addr = target;
    return 0;
}

/* BXWritePC / LoadWritePC / ALUWritePC (ARMv7: all interwork) */
static int bxwrite(C *c, uint32_t in, uint32_t v)
{
    if (v & 1) return thumb(c, in, v);
    c->r[15] = v & ~3u;
    return JUMP;
}

static int setr(C *c, uint32_t in, unsigned rd, uint32_t v)
{
    if (rd == 15) return bxwrite(c, in, v);
    c->r[rd] = v;
    return NEXT;
}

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

static uint32_t apsr(C *c)
{
    return c->n << 31 | c->z << 30 | c->cv_c << 29 | c->v << 28 | c->q << 27 | (c->ge & 15) << 16 | 0x10;
}

static void set_apsr(C *c, uint32_t v, unsigned mask)
{
    if (mask & 8) { c->n = v >> 31; c->z = v >> 30 & 1; c->cv_c = v >> 29 & 1; c->v = v >> 28 & 1; c->q = v >> 27 & 1; }
    if (mask & 4) c->ge = v >> 16 & 15;
}

static void set_nz(C *c, uint32_t r) { c->n = r >> 31; c->z = r == 0; }

static uint32_t addc(C *c, uint32_t a, uint32_t b, unsigned cin, int setf)
{
    uint64_t w = (uint64_t)a + b + cin;
    uint32_t r = (uint32_t)w;
    if (setf) {
        c->cv_c = (unsigned)(w >> 32) & 1;
        c->v = ((a ^ r) & (b ^ r)) >> 31;
        set_nz(c, r);
    }
    return r;
}

/* shift by a register amount (0..255) with the carry out */
static uint32_t shift_c(uint32_t v, unsigned type, unsigned amt, unsigned cin, unsigned *co)
{
    if (amt == 0) { *co = cin; return v; }
    switch (type) {
    case 0:
        if (amt < 32) { *co = (v >> (32 - amt)) & 1; return v << amt; }
        *co = amt == 32 ? (v & 1) : 0;
        return 0;
    case 1:
        if (amt < 32) { *co = (v >> (amt - 1)) & 1; return v >> amt; }
        *co = amt == 32 ? v >> 31 : 0;
        return 0;
    case 2:
        if (amt < 32) { *co = (v >> (amt - 1)) & 1; return (uint32_t)((int32_t)v >> amt); }
        *co = v >> 31;
        return (v >> 31) ? 0xFFFFFFFFu : 0;
    default:
        amt &= 31;
        if (amt == 0) { *co = v >> 31; return v; }
        v = ror32(v, amt);
        *co = v >> 31;
        return v;
    }
}

/* shift by an immediate (imm5 encoding: LSR/ASR #0 mean 32, ROR #0 is RRX) */
static uint32_t shift_imm(uint32_t v, unsigned type, unsigned imm5, unsigned cin, unsigned *co)
{
    if (type == 3 && imm5 == 0) { *co = v & 1; return cin << 31 | v >> 1; }
    if ((type == 1 || type == 2) && imm5 == 0) imm5 = 32;
    return shift_c(v, type, imm5, cin, co);
}

static int32_t ssat(int64_t v, unsigned bits, int *sat)
{
    int64_t max = ((int64_t)1 << (bits - 1)) - 1, min = -max - 1;
    if (v > max) { *sat = 1; return (int32_t)max; }
    if (v < min) { *sat = 1; return (int32_t)min; }
    return (int32_t)v;
}

static uint32_t usat(int64_t v, unsigned bits, int *sat)
{
    int64_t max = ((int64_t)1 << bits) - 1;
    if (v > max) { *sat = 1; return (uint32_t)max; }
    if (v < 0) { *sat = 1; return 0; }
    return (uint32_t)v;
}

static uint32_t clz32(uint32_t v)
{
    uint32_t n = 0;
    if (!v) return 32;
    while (!(v & 0x80000000u)) { v <<= 1; n++; }
    return n;
}

static uint32_t rbit32(uint32_t v)
{
    uint32_t r = 0;
    unsigned i;
    for (i = 0; i < 32; i++, v >>= 1)
        r = r << 1 | (v & 1);
    return r;
}

static uint32_t bswap32(uint32_t v) { return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }

/* ----------------------------------------------------------- data processing */
static int dp(C *c, uint32_t in)
{
    unsigned op = BITS(in, 24, 21), S = BIT(in, 20), rn = BITS(in, 19, 16), rd = BITS(in, 15, 12);
    uint32_t a = R(c, rn), b, r;
    unsigned sc, logic = 0;
    if (BIT(in, 25)) {
        unsigned rot = BITS(in, 11, 8) * 2;
        b = ror32(BITS(in, 7, 0), rot);
        sc = rot ? b >> 31 : c->cv_c;
    } else if (BIT(in, 4))
        b = shift_c(R(c, BITS(in, 3, 0)), BITS(in, 6, 5), R(c, BITS(in, 11, 8)) & 0xFF, c->cv_c, &sc);
    else
        b = shift_imm(R(c, BITS(in, 3, 0)), BITS(in, 6, 5), BITS(in, 11, 7), c->cv_c, &sc);
    if (S && rd == 15 && (op < 8 || op > 11)) return undef(c, in);   /* exception return: not in user mode */
    switch (op) {
    case 0: case 8: r = a & b; logic = 1; break;
    case 1: case 9: r = a ^ b; logic = 1; break;
    case 2: case 10: r = addc(c, a, ~b, 1, S); break;
    case 3: r = addc(c, b, ~a, 1, S); break;
    case 4: case 11: r = addc(c, a, b, 0, S); break;
    case 5: r = addc(c, a, b, c->cv_c, S); break;
    case 6: r = addc(c, a, ~b, c->cv_c, S); break;
    case 7: r = addc(c, b, ~a, c->cv_c, S); break;
    case 12: r = a | b; logic = 1; break;
    case 13: r = b; logic = 1; break;
    case 14: r = a & ~b; logic = 1; break;
    default: r = ~b; logic = 1; break;
    }
    if (S && logic) { set_nz(c, r); c->cv_c = sc; }
    if (op >= 8 && op <= 11) return NEXT;
    return setr(c, in, rd, r);
}

/* ---------------------------------------------------- miscellaneous (op 10xx0) */
static int halfmul(C *c, uint32_t in)
{
    unsigned op = BITS(in, 22, 21), rd = BITS(in, 19, 16), ra = BITS(in, 15, 12), x = BIT(in, 5), y = BIT(in, 6);
    uint32_t n = R(c, BITS(in, 3, 0)), m = R(c, BITS(in, 11, 8));
    int32_t nh = (int16_t)(n >> (x * 16)), mh = (int16_t)(m >> (y * 16));
    int64_t r;
    switch (op) {
    case 0:                                                           /* SMLAxy */
        r = (int64_t)(nh * mh) + (int32_t)R(c, ra);
        if (r != (int32_t)r) c->q = 1;
        c->r[rd] = (uint32_t)r;
        break;
    case 1:                                                           /* SMLAWy / SMULWy */
        r = ((int64_t)(int32_t)n * (int16_t)(m >> (y * 16))) >> 16;
        if (!x) { r += (int32_t)R(c, ra); if (r != (int32_t)r) c->q = 1; }
        c->r[rd] = (uint32_t)r;
        break;
    case 2: {                                                         /* SMLALxy */
        uint64_t acc = (uint64_t)c->r[rd] << 32 | c->r[ra];
        acc += (uint64_t)(int64_t)(nh * mh);
        c->r[ra] = (uint32_t)acc; c->r[rd] = (uint32_t)(acc >> 32);
        break;
    }
    default:                                                          /* SMULxy */
        c->r[rd] = (uint32_t)(nh * mh);
    }
    return NEXT;
}

static int misc(C *c, uint32_t in)
{
    unsigned op = BITS(in, 22, 21), op2 = BITS(in, 6, 4), rd = BITS(in, 15, 12), rm = BITS(in, 3, 0), rn = BITS(in, 19, 16);
    if (BIT(in, 7)) return halfmul(c, in);
    switch (op2) {
    case 0:
        if (BIT(in, 22)) return undef(c, in);                         /* SPSR */
        if (op & 1) { set_apsr(c, R(c, rm), BITS(in, 19, 16)); return NEXT; }   /* MSR (register) */
        c->r[rd] = apsr(c);                                           /* MRS */
        return NEXT;
    case 1:
        if (op == 1) return bxwrite(c, in, R(c, rm));                 /* BX */
        if (op == 3) { c->r[rd] = clz32(R(c, rm)); return NEXT; }     /* CLZ */
        break;
    case 3:
        if (op == 1) {                                                /* BLX (register) */
            uint32_t t = R(c, rm);
            if (t & 1) return thumb(c, in, t);
            c->r[14] = c->r[15] + 4;
            c->r[15] = t & ~3u;
            return JUMP;
        }
        break;
    case 5: {                                                         /* QADD, QSUB, QDADD, QDSUB */
        int sat = 0;
        int64_t m = (int32_t)R(c, rm), n = (int32_t)R(c, rn);
        if (op & 2) n = ssat(2 * n, 32, &sat);
        c->r[rd] = (uint32_t)ssat((op & 1) ? m - n : m + n, 32, &sat);
        if (sat) c->q = 1;
        return NEXT;
    }
    case 7:
        if (op == 1) {                                                /* BKPT */
            c->fault = ARM_BRK; c->fault_insn = in;
            c->brk_imm = BITS(in, 19, 8) << 4 | BITS(in, 3, 0);
            return 0;
        }
        break;
    }
    return undef(c, in);
}

/* ---------------------------------------------------------------- multiply */
static int mul(C *c, uint32_t in)
{
    unsigned op = BITS(in, 23, 21), S = BIT(in, 20), rd = BITS(in, 19, 16), ra = BITS(in, 15, 12);
    uint32_t n = R(c, BITS(in, 3, 0)), m = R(c, BITS(in, 11, 8)), r;
    uint64_t w;
    switch (op) {
    case 0: r = n * m; break;
    case 1: r = n * m + R(c, ra); break;
    case 3: if (S) return undef(c, in); r = R(c, ra) - n * m; break;  /* MLS */
    case 2:                                                           /* UMAAL */
        if (S) return undef(c, in);
        w = (uint64_t)n * m + c->r[ra] + c->r[rd];
        c->r[ra] = (uint32_t)w; c->r[rd] = (uint32_t)(w >> 32);
        return NEXT;
    default:
        if (op & 2) w = (uint64_t)((int64_t)(int32_t)n * (int32_t)m);
        else w = (uint64_t)n * m;
        if (op & 1) w += (uint64_t)c->r[rd] << 32 | c->r[ra];
        c->r[ra] = (uint32_t)w; c->r[rd] = (uint32_t)(w >> 32);
        if (S) { c->n = (uint32_t)(w >> 63); c->z = w == 0; }
        return NEXT;
    }
    c->r[rd] = r;
    if (S) set_nz(c, r);
    return NEXT;
}

/* ----------------------------------------------------- synchronization primitives */
static int sync_op(C *c, uint32_t in)
{
    unsigned rn = BITS(in, 19, 16), rx = BITS(in, 15, 12), rt = BITS(in, 3, 0), op = BITS(in, 23, 20);
    uint32_t a = c->r[rn];
    if ((in & 0x0FB00FF0) == 0x01000090) {                            /* SWP, SWPB */
        unsigned sz = BIT(in, 22) ? 1 : 4;
        uint32_t v = rd(c, a, sz);
        wr(c, a, sz, R(c, rt));
        c->r[rx] = v;
        return NEXT;
    }
    if (op < 8 || rn == 15) return undef(c, in);
    {
        unsigned sz = (op >> 1 & 3) == 0 ? 4 : (op >> 1 & 3) == 1 ? 8 : (op >> 1 & 3) == 2 ? 1 : 2;
        if (op & 1) {                                                 /* LDREX{,D,B,H} */
            if (sz == 8) {
                uint64_t v = rd64(c, a);
                c->r[rx] = (uint32_t)v; c->r[(rx + 1) & 15] = (uint32_t)(v >> 32);
            } else c->r[rx] = rd(c, a, sz);
            c->excl_addr = a;
        } else {                                                      /* STREX{,D,B,H} Rd, Rt, [Rn] */
            if (c->excl_addr == a) {
                if (sz == 8) wr64(c, a, (uint64_t)c->r[(rt + 1) & 15] << 32 | c->r[rt]);
                else wr(c, a, sz, c->r[rt]);
                c->r[rx] = 0;
            } else c->r[rx] = 1;
            c->excl_addr = (uint64_t)-1;
        }
    }
    return NEXT;
}

/* --------------------------------------------------------- loads and stores */
static int extra_ldst(C *c, uint32_t in)
{
    unsigned P = BIT(in, 24), U = BIT(in, 23), I = BIT(in, 22), W = BIT(in, 21), L = BIT(in, 20);
    unsigned rn = BITS(in, 19, 16), rt = BITS(in, 15, 12), op2 = BITS(in, 6, 5);
    uint32_t off = I ? (BITS(in, 11, 8) << 4 | BITS(in, 3, 0)) : R(c, BITS(in, 3, 0));
    uint32_t base = R(c, rn), oa = U ? base + off : base - off, a = P ? oa : base, v = 0, v2 = 0;
    switch (L << 2 | op2) {
    case 1: wr(c, a, 2, R(c, rt)); break;                                         /* STRH */
    case 2: if (rt & 1) return undef(c, in); v = rd(c, a, 4); v2 = rd(c, a + 4, 4); break;   /* LDRD */
    case 3: if (rt & 1) return undef(c, in); wr64(c, a, (uint64_t)R(c, rt + 1) << 32 | R(c, rt)); break;   /* STRD */
    case 5: v = rd(c, a, 2); break;                                               /* LDRH */
    case 6: v = (uint32_t)(int8_t)rd(c, a, 1); break;                             /* LDRSB */
    case 7: v = (uint32_t)(int16_t)rd(c, a, 2); break;                            /* LDRSH */
    default: return undef(c, in);
    }
    if ((!P || W) && rn != 15) c->r[rn] = oa;
    if (L || op2 == 2) {
        if (op2 == 2 && !L) { c->r[rt] = v; return setr(c, in, rt + 1, v2); }
        return setr(c, in, rt, v);
    }
    return NEXT;
}

static int ldst(C *c, uint32_t in)
{
    unsigned P = BIT(in, 24), U = BIT(in, 23), B = BIT(in, 22), W = BIT(in, 21), L = BIT(in, 20);
    unsigned rn = BITS(in, 19, 16), rt = BITS(in, 15, 12), sc;
    uint32_t off, base = R(c, rn), oa, a, v = 0;
    if (BIT(in, 25)) off = shift_imm(R(c, BITS(in, 3, 0)), BITS(in, 6, 5), BITS(in, 11, 7), c->cv_c, &sc);
    else off = BITS(in, 11, 0);
    oa = U ? base + off : base - off;
    a = P ? oa : base;
    if (L) v = rd(c, a, B ? 1 : 4);
    else wr(c, a, B ? 1 : 4, R(c, rt));
    if ((!P || W) && rn != 15) c->r[rn] = oa;
    return L ? setr(c, in, rt, v) : NEXT;
}

static int ldm(C *c, uint32_t in)
{
    unsigned P = BIT(in, 24), U = BIT(in, 23), W = BIT(in, 21), L = BIT(in, 20), rn = BITS(in, 19, 16);
    unsigned list = BITS(in, 15, 0), n = 0, i;
    uint32_t base = c->r[rn], a, nb, v[16];
    if (BIT(in, 22) || rn == 15) return undef(c, in);                 /* user-bank / exception return forms */
    for (i = 0; i < 16; i++) n += list >> i & 1;
    a = U ? (P ? base + 4 : base) : (P ? base - 4 * n : base - 4 * n + 4);
    nb = U ? base + 4 * n : base - 4 * n;
    if (L) {
        for (i = 0; i < 16; i++)
            if (list >> i & 1) { v[i] = rd(c, a, 4); a += 4; }
        if (W) c->r[rn] = nb;
        for (i = 0; i < 15; i++)
            if (list >> i & 1) c->r[i] = v[i];
        if (list & 0x8000) return bxwrite(c, in, v[15]);
        return NEXT;
    }
    for (i = 0; i < 16; i++)
        if (list >> i & 1) { wr(c, a, 4, R(c, i)); a += 4; }
    if (W) c->r[rn] = nb;
    return NEXT;
}

/* ------------------------------------------------------------------- media */
static uint32_t lane(uint32_t v, unsigned esz, unsigned i, int sgn)
{
    uint32_t x = (v >> (i * esz)) & (esz == 8 ? 0xFFu : 0xFFFFu);
    return sgn ? (uint32_t)sx(x, esz) : x;
}

static int paddsub(C *c, uint32_t in)
{
    unsigned u = BIT(in, 22), kind = BITS(in, 21, 20), op2 = BITS(in, 7, 5), i;
    unsigned esz = op2 >= 4 ? 8 : 16, lanes = 32 / esz, ge = 0;
    uint32_t a = R(c, BITS(in, 19, 16)), b = R(c, BITS(in, 3, 0)), res = 0, mask = esz == 8 ? 0xFFu : 0xFFFFu;
    if (!kind || op2 == 5 || op2 == 6) return undef(c, in);
    for (i = 0; i < lanes; i++) {
        int64_t x = (int32_t)lane(a, esz, i, !u), y, s;
        int add, sat = 0;
        uint32_t r;
        switch (op2) {
        case 1: y = (int32_t)lane(b, esz, i ^ 1, !u); add = i == 1; break;   /* ASX */
        case 2: y = (int32_t)lane(b, esz, i ^ 1, !u); add = i == 0; break;   /* SAX */
        case 3: case 7: y = (int32_t)lane(b, esz, i, !u); add = 0; break;
        default: y = (int32_t)lane(b, esz, i, !u); add = 1; break;
        }
        s = add ? x + y : x - y;
        if (kind == 1) {
            r = (uint32_t)s;
            if (u ? (add ? s >= ((int64_t)1 << esz) : s >= 0) : s >= 0)
                ge |= (esz == 16 ? 3u : 1u) << (i * esz / 8);
        } else if (kind == 2) r = u ? usat(s, esz, &sat) : (uint32_t)ssat(s, esz, &sat);
        else r = (uint32_t)(s >> 1);
        res |= (r & mask) << (i * esz);
    }
    if (kind == 1) c->ge = ge;
    return setr(c, in, BITS(in, 15, 12), res);
}

static int pack_sat_rev(C *c, uint32_t in)
{
    unsigned o = BITS(in, 22, 20), op2 = BITS(in, 7, 5), rd = BITS(in, 15, 12), rn = BITS(in, 19, 16), rm = BITS(in, 3, 0);
    uint32_t m = R(c, rm), r;
    int sat = 0;
    if (op2 == 3) {                                                   /* extend (and add) with rotation */
        uint32_t v = ror32(m, BITS(in, 11, 10) * 8), add = rn == 15 ? 0 : R(c, rn);
        switch (o) {
        case 0: case 4: {                                             /* SXTAB16, UXTAB16 */
            uint32_t lo = o ? (v & 0xFF) : (uint32_t)(int8_t)v, hi = o ? (v >> 16 & 0xFF) : (uint32_t)(int8_t)(v >> 16);
            r = ((add + lo) & 0xFFFF) | ((add >> 16) + hi) << 16;
            break;
        }
        case 2: r = add + (uint32_t)(int8_t)v; break;                /* SXTAB */
        case 3: r = add + (uint32_t)(int16_t)v; break;               /* SXTAH */
        case 6: r = add + (v & 0xFF); break;                          /* UXTAB */
        case 7: r = add + (v & 0xFFFF); break;                        /* UXTAH */
        default: return undef(c, in);
        }
        return setr(c, in, rd, r);
    }
    if (o == 0 && !(op2 & 1)) {                                       /* PKHBT, PKHTB */
        unsigned imm = BITS(in, 11, 7), sc;
        uint32_t n = R(c, rn);
        if (BIT(in, 6)) r = (n & 0xFFFF0000u) | (shift_imm(m, 2, imm, 0, &sc) & 0xFFFF);
        else r = (n & 0xFFFF) | (m << imm & 0xFFFF0000u);
        return setr(c, in, rd, r);
    }
    if (o == 0 && op2 == 5) {                                         /* SEL */
        uint32_t n = R(c, rn);
        unsigned i;
        r = 0;
        for (i = 0; i < 4; i++)
            r |= ((c->ge >> i & 1) ? n : m) & (0xFFu << (8 * i));
        return setr(c, in, rd, r);
    }
    if ((o & 2) && !(op2 & 1)) {                                      /* SSAT, USAT */
        unsigned sh = BIT(in, 6), imm = BITS(in, 11, 7), satb = BITS(in, 20, 16), sc;
        int64_t v = (int32_t)shift_imm(m, sh ? 2 : 0, imm, 0, &sc);
        r = (o & 4) ? usat(v, satb, &sat) : (uint32_t)ssat(v, satb + 1, &sat);
        if (sat) c->q = 1;
        return setr(c, in, rd, r);
    }
    if ((o == 2 || o == 6) && op2 == 1) {                             /* SSAT16, USAT16 */
        unsigned satb = BITS(in, 19, 16), i;
        r = 0;
        for (i = 0; i < 2; i++) {
            int64_t v = (int16_t)(m >> (16 * i));
            uint32_t x = o == 6 ? usat(v, satb, &sat) : (uint32_t)ssat(v, satb + 1, &sat);
            r |= (x & 0xFFFF) << (16 * i);
        }
        if (sat) c->q = 1;
        return setr(c, in, rd, r);
    }
    if (o == 3 && op2 == 1) return setr(c, in, rd, bswap32(m));                                   /* REV */
    if (o == 3 && op2 == 5) return setr(c, in, rd, (m >> 8 & 0x00FF00FFu) | (m << 8 & 0xFF00FF00u));   /* REV16 */
    if (o == 7 && op2 == 1) return setr(c, in, rd, rbit32(m));                                    /* RBIT */
    if (o == 7 && op2 == 5) return setr(c, in, rd, (uint32_t)(int16_t)((m & 0xFF) << 8 | (m >> 8 & 0xFF)));   /* REVSH */
    return undef(c, in);
}

static int smul(C *c, uint32_t in)
{
    unsigned o = BITS(in, 22, 20), op2 = BITS(in, 7, 5), rd = BITS(in, 19, 16), ra = BITS(in, 15, 12);
    uint32_t n = R(c, BITS(in, 3, 0)), m = R(c, BITS(in, 11, 8));
    if ((o == 1 || o == 3) && op2 == 0) {                             /* SDIV, UDIV */
        uint32_t r;
        if (m == 0) r = 0;
        else if (o == 3) r = n / m;
        else if (n == 0x80000000u && m == 0xFFFFFFFFu) r = n;
        else r = (uint32_t)((int32_t)n / (int32_t)m);
        return setr(c, in, rd, r);
    }
    if ((o == 0 || o == 4) && op2 < 4) {                              /* SMLAD/SMUAD/SMLSD/SMUSD, SMLALD/SMLSLD */
        int64_t p1, p2, s;
        if (BIT(in, 5)) m = ror32(m, 16);
        p1 = (int64_t)(int16_t)n * (int16_t)m;
        p2 = (int64_t)(int16_t)(n >> 16) * (int16_t)(m >> 16);
        s = (op2 & 2) ? p1 - p2 : p1 + p2;
        if (o == 4) {
            uint64_t acc = ((uint64_t)c->r[rd] << 32 | c->r[ra]) + (uint64_t)s;
            c->r[ra] = (uint32_t)acc; c->r[rd] = (uint32_t)(acc >> 32);
            return NEXT;
        }
        if (ra != 15) s += (int32_t)c->r[ra];
        if (s != (int32_t)s) c->q = 1;
        return setr(c, in, rd, (uint32_t)s);
    }
    if (o == 5 && ((op2 >> 1) == 0 || (op2 >> 1) == 3)) {             /* SMMLA/SMMUL, SMMLS (R: rounded) */
        int64_t p = (int64_t)(int32_t)n * (int32_t)m;
        uint64_t acc = ra == 15 ? 0 : (uint64_t)c->r[ra] << 32;
        acc = (op2 >> 1) ? acc - (uint64_t)p : acc + (uint64_t)p;
        if (BIT(in, 5)) acc += 0x80000000u;
        return setr(c, in, rd, (uint32_t)(acc >> 32));
    }
    return undef(c, in);
}

static int media(C *c, uint32_t in)
{
    unsigned op1 = BITS(in, 24, 20), op2 = BITS(in, 7, 5), rd = BITS(in, 15, 12), rn = BITS(in, 3, 0);
    if (op1 < 8) return paddsub(c, in);
    if ((op1 & 0x18) == 0x08) return pack_sat_rev(c, in);
    if ((op1 & 0x18) == 0x10) return smul(c, in);
    if (op1 == 0x18 && op2 == 0) {                                    /* USAD8, USADA8 */
        uint32_t a = R(c, rn), b = R(c, BITS(in, 11, 8)), s = 0;
        unsigned i, ra = BITS(in, 15, 12);
        for (i = 0; i < 4; i++) {
            int x = (int)(a >> (8 * i) & 0xFF) - (int)(b >> (8 * i) & 0xFF);
            s += (uint32_t)(x < 0 ? -x : x);
        }
        if (ra != 15) s += c->r[ra];
        return setr(c, in, BITS(in, 19, 16), s);
    }
    if (((op1 & 0x1E) == 0x1A || (op1 & 0x1E) == 0x1E) && (op2 & 3) == 2) {   /* SBFX, UBFX */
        unsigned lsb = BITS(in, 11, 7), w = BITS(in, 20, 16) + 1;
        uint32_t v = R(c, rn) >> lsb;
        if (lsb + w > 32) return undef(c, in);
        v = (op1 & 4) ? (w == 32 ? v : v & ((1u << w) - 1)) : (uint32_t)sx(v, w);
        return setr(c, in, rd, v);
    }
    if ((op1 & 0x1E) == 0x1C && (op2 & 3) == 0) {                     /* BFI, BFC */
        unsigned msb = BITS(in, 20, 16), lsb = BITS(in, 11, 7);
        uint32_t mask, src;
        if (msb < lsb) return undef(c, in);
        mask = ((2u << (msb - lsb)) - 1) << lsb;
        src = rn == 15 ? 0 : R(c, rn) << lsb;
        return setr(c, in, rd, (R(c, rd) & ~mask) | (src & mask));
    }
    return undef(c, in);
}

/* -------------------------------------------------------------------- VFP */
static inline float f32(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
static inline double f64(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static inline uint32_t b32(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static inline uint64_t b64(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }

static inline uint32_t sreg(C *c, unsigned n) { uint64_t d = c->d[n >> 1]; return (n & 1) ? (uint32_t)(d >> 32) : (uint32_t)d; }
static inline void set_sreg(C *c, unsigned n, uint32_t v)
{
    uint64_t *d = &c->d[n >> 1];
    if (n & 1) *d = (*d & 0xFFFFFFFFull) | (uint64_t)v << 32;
    else *d = (*d & ~0xFFFFFFFFull) | v;
}

static double fget(C *c, unsigned r, int dbl) { return dbl ? f64(c->d[r]) : (double)f32(sreg(c, r)); }
static void fset(C *c, unsigned r, int dbl, double v) { if (dbl) c->d[r] = b64(v); else set_sreg(c, r, b32((float)v)); }
static double fr(double v, int dbl) { return dbl ? v : (double)(float)v; }

static uint64_t vfp_expand_imm(unsigned imm8, int dbl)
{
    unsigned sign = imm8 >> 7, b6 = (imm8 >> 6) & 1, rest = imm8 & 0x3F;
    if (dbl) {
        uint64_t exp = ((uint64_t)(!b6) << 10) | (b6 ? 0x3FC : 0) | ((rest >> 4) & 3);
        return (uint64_t)sign << 63 | exp << 52 | (uint64_t)(rest & 15) << 48;
    } else {
        uint32_t exp = ((uint32_t)(!b6) << 7) | (b6 ? 0x7C : 0) | ((rest >> 4) & 3);
        return (uint32_t)sign << 31 | exp << 23 | (uint32_t)(rest & 15) << 19;
    }
}

static unsigned fcmp_flags(double a, double b)
{
    if (isnan(a) || isnan(b)) return 3;
    if (a == b) return 6;
    return a < b ? 8 : 2;
}

/* FPSCR.RMode: 0 nearest, 1 +inf, 2 -inf, 3 zero */
static double fround_mode(double v, unsigned mode)
{
    switch (mode) {
    case 0: return nearbyint(v);
    case 1: return ceil(v);
    case 2: return floor(v);
    default: return trunc(v);
    }
}

static uint32_t f2i(double v, int sgn, unsigned bits, unsigned mode)
{
    double r;
    if (isnan(v)) return 0;
    r = fround_mode(v, mode);
    if (sgn) {
        double lim = ldexp(1.0, (int)bits - 1);
        if (r >= lim) return (uint32_t)(((uint64_t)1 << (bits - 1)) - 1);
        if (r < -lim) return (uint32_t)-(int64_t)((uint64_t)1 << (bits - 1));
        return (uint32_t)(int32_t)r;
    } else {
        double lim = ldexp(1.0, (int)bits);
        if (r <= 0) return 0;
        if (r >= lim) return (uint32_t)(((uint64_t)1 << bits) - 1);
        return (uint32_t)r;
    }
}

static double half_to_d(uint32_t h)
{
    uint32_t s = h >> 15 & 1, e = (h >> 10) & 31, f = h & 1023;
    double v;
    if (e == 0) v = ldexp((double)f, -24);
    else if (e == 31) v = f ? NAN : INFINITY;
    else v = ldexp((double)(f | 1024), (int)e - 25);
    return s ? -v : v;
}

static uint32_t d_to_half(double v)
{
    uint32_t s = signbit(v) ? 0x8000 : 0;
    double a = fabs(v);
    int e;
    if (isnan(v)) return s | 0x7E00;
    if (a >= 65520.0) return s | 0x7C00;
    if (a < ldexp(1.0, -14)) return s | (uint32_t)nearbyint(ldexp(a, 24));        /* subnormal (rounds up into normal) */
    frexp(a, &e);                                                                   /* a = m * 2^e, m in [0.5,1) */
    {
        uint32_t m = (uint32_t)nearbyint(ldexp(a, 11 - e));                         /* 11 significant bits */
        if (m == 2048) { m = 1024; e++; }
        return s | (uint32_t)(e + 14) << 10 | (m & 1023);
    }
}

static int vldst(C *c, uint32_t in)
{
    unsigned P = BIT(in, 24), U = BIT(in, 23), D = BIT(in, 22), W = BIT(in, 21), L = BIT(in, 20);
    unsigned rn = BITS(in, 19, 16), vd = BITS(in, 15, 12), dbl = BIT(in, 8), imm8 = BITS(in, 7, 0), i, cnt, first;
    uint32_t base = rn == 15 ? ((c->r[15] + 8) & ~3u) : c->r[rn], a;
    if (P && !W) {                                                    /* VLDR, VSTR */
        a = U ? base + imm8 * 4 : base - imm8 * 4;
        if (dbl) { unsigned r = D << 4 | vd; if (L) c->d[r] = rd64(c, a); else wr64(c, a, c->d[r]); }
        else { unsigned r = vd << 1 | D; if (L) set_sreg(c, r, rd(c, a, 4)); else wr(c, a, 4, sreg(c, r)); }
        return NEXT;
    }
    if (P == U || (W && rn == 15)) return undef(c, in);
    cnt = dbl ? imm8 / 2 : imm8;
    first = dbl ? (D << 4 | vd) : (vd << 1 | D);
    if (!cnt || first + cnt > 32u) return undef(c, in);
    a = P ? base - imm8 * 4 : base;                                   /* DB : IA */
    for (i = 0; i < cnt; i++) {
        if (dbl) { if (L) c->d[first + i] = rd64(c, a); else wr64(c, a, c->d[first + i]); a += 8; }
        else { if (L) set_sreg(c, first + i, rd(c, a, 4)); else wr(c, a, 4, sreg(c, first + i)); a += 4; }
    }
    if (W) c->r[rn] = U ? base + imm8 * 4 : base - imm8 * 4;
    return NEXT;
}

static int vmov64(C *c, uint32_t in)
{
    unsigned op = BIT(in, 20), rt2 = BITS(in, 19, 16), rt = BITS(in, 15, 12), m = BITS(in, 3, 0), M = BIT(in, 5);
    if ((in & 0xD0) != 0x10 || rt == 15 || rt2 == 15) return undef(c, in);
    if (BIT(in, 8)) {
        unsigned dm = M << 4 | m;
        if (op) { c->r[rt] = (uint32_t)c->d[dm]; c->r[rt2] = (uint32_t)(c->d[dm] >> 32); }
        else c->d[dm] = (uint64_t)c->r[rt2] << 32 | c->r[rt];
    } else {
        unsigned sm = m << 1 | M;
        if (sm == 31) return undef(c, in);
        if (op) { c->r[rt] = sreg(c, sm); c->r[rt2] = sreg(c, sm + 1); }
        else { set_sreg(c, sm, c->r[rt]); set_sreg(c, sm + 1, c->r[rt2]); }
    }
    return NEXT;
}

static int vxfer(C *c, uint32_t in)
{
    unsigned L = BIT(in, 20), C8 = BIT(in, 8), A = BITS(in, 23, 21), rt = BITS(in, 15, 12);
    if (!C8 && A == 0) {                                              /* VMOV Sn <-> Rt */
        unsigned sn = BITS(in, 19, 16) << 1 | BIT(in, 7);
        if (rt == 15) return undef(c, in);
        if (L) c->r[rt] = sreg(c, sn); else set_sreg(c, sn, c->r[rt]);
        return NEXT;
    }
    if (!C8 && A == 7) {                                              /* VMRS, VMSR */
        unsigned reg = BITS(in, 19, 16);
        if (L) {
            uint32_t v;
            switch (reg) {
            case 0: v = 0x410330C0u; break;                           /* FPSID */
            case 1: v = c->fpscr; break;
            case 6: v = 0; break;                                     /* MVFR1: no Advanced SIMD */
            case 7: v = 0x10110222u; break;                           /* MVFR0: VFPv3-D32, single+double, div, sqrt */
            case 8: v = 0x40000000u; break;                           /* FPEXC: EN */
            default: return undef(c, in);
            }
            if (rt == 15) { if (reg != 1) return undef(c, in); set_apsr(c, (v & 0xF0000000u) | (c->q << 27), 8); }
            else c->r[rt] = v;
        } else {
            if (rt == 15) return undef(c, in);
            if (reg == 1) c->fpscr = c->r[rt];
            else if (reg != 8) return undef(c, in);
        }
        return NEXT;
    }
    if (C8 && !BIT(in, 23) && !BIT(in, 22) && BITS(in, 6, 5) == 0) {   /* VMOV.32 Dn[x] <-> Rt */
        unsigned dn = BIT(in, 7) << 4 | BITS(in, 19, 16), x = BIT(in, 21);
        if (rt == 15) return undef(c, in);
        if (L) c->r[rt] = (uint32_t)(c->d[dn] >> (32 * x));
        else if (x) c->d[dn] = (c->d[dn] & 0xFFFFFFFFull) | (uint64_t)c->r[rt] << 32;
        else c->d[dn] = (c->d[dn] & ~0xFFFFFFFFull) | c->r[rt];
        return NEXT;
    }
    return undef(c, in);
}

static void set_fpflags(C *c, unsigned f) { c->fpscr = (c->fpscr & 0x0FFFFFFFu) | f << 28; }

static int vdp(C *c, uint32_t in)
{
    int dbl = (int)BIT(in, 8);
    unsigned opc1 = BITS(in, 23, 20) & 0xB, op6 = BIT(in, 6);
    unsigned D = BIT(in, 22), N = BIT(in, 7), M = BIT(in, 5), vd = BITS(in, 15, 12), vn = BITS(in, 19, 16), vm = BITS(in, 3, 0);
    unsigned d = dbl ? (D << 4 | vd) : (vd << 1 | D), n = dbl ? (N << 4 | vn) : (vn << 1 | N), m = dbl ? (M << 4 | vm) : (vm << 1 | M);
    double dv, nv, mv, r, p;
    if (opc1 != 0xB) {
        dv = fget(c, d, dbl); nv = fget(c, n, dbl); mv = fget(c, m, dbl);
        switch (opc1) {
        case 0: p = fr(nv * mv, dbl); r = op6 ? dv - p : dv + p; break;                 /* VMLA, VMLS */
        case 1: p = fr(nv * mv, dbl); r = op6 ? -dv - p : -dv + p; break;               /* VNMLA, VNMLS */
        case 2: r = fr(nv * mv, dbl); if (op6) r = -r; break;                           /* VMUL, VNMUL */
        case 3: r = op6 ? nv - mv : nv + mv; break;                                     /* VADD, VSUB */
        case 8: if (op6) return undef(c, in); r = nv / mv; break;                       /* VDIV */
        case 9: case 10: {                                                              /* VFNMS/VFNMA, VFMA/VFMS */
            double a = opc1 == 9 ? -dv : dv, x = op6 ? -nv : nv;                          /* VFNMA: -d - n*m, VFNMS: -d + n*m */
            r = dbl ? fma(x, mv, a) : (double)fmaf((float)x, (float)mv, (float)a);
            break;
        }
        default: return undef(c, in);
        }
        fset(c, d, dbl, r);
        return NEXT;
    }
    if (!op6) {                                                       /* VMOV (immediate) */
        uint64_t imm = vfp_expand_imm(BITS(in, 19, 16) << 4 | BITS(in, 3, 0), dbl);
        if (dbl) c->d[d] = imm; else set_sreg(c, d, (uint32_t)imm);
        return NEXT;
    }
    switch (vn) {                                                     /* opc2 */
    case 0:
    case 1:
        if (dbl) {
            uint64_t x = c->d[m];
            if (vn == 0) c->d[d] = N ? x & ~(1ull << 63) : x;                             /* VABS : VMOV */
            else if (!N) c->d[d] = x ^ (1ull << 63);                                      /* VNEG */
            else c->d[d] = b64(sqrt(f64(x)));                                             /* VSQRT */
        } else {
            uint32_t x = sreg(c, m);
            if (vn == 0) set_sreg(c, d, N ? x & 0x7FFFFFFFu : x);
            else if (!N) set_sreg(c, d, x ^ 0x80000000u);
            else set_sreg(c, d, b32(sqrtf(f32(x))));
        }
        return NEXT;
    case 2: case 3: {                                                 /* VCVTB/VCVTT half <-> single */
        unsigned sd = vd << 1 | D, sm = vm << 1 | M, top = N;
        if (dbl) return undef(c, in);
        if (vn == 2) set_sreg(c, sd, b32((float)half_to_d(sreg(c, sm) >> (16 * top) & 0xFFFF)));
        else {
            uint32_t h = d_to_half((double)f32(sreg(c, sm))), old = sreg(c, sd);
            set_sreg(c, sd, top ? (old & 0xFFFF) | h << 16 : (old & 0xFFFF0000u) | h);
        }
        return NEXT;
    }
    case 4: case 5: {                                                 /* VCMP{E} (register, #0.0) */
        double a = fget(c, d, dbl), b = vn == 5 ? 0.0 : fget(c, m, dbl);
        if (vn == 5 && BITS(in, 5, 0)) return undef(c, in);
        set_fpflags(c, fcmp_flags(a, b));
        return NEXT;
    }
    case 7:                                                           /* VCVT f64 <-> f32 */
        if (!N) return undef(c, in);
        if (dbl) set_sreg(c, vd << 1 | D, b32((float)f64(c->d[m])));
        else c->d[D << 4 | vd] = b64((double)f32(sreg(c, vm << 1 | M)));
        return NEXT;
    case 8: {                                                         /* VCVT int -> float */
        uint32_t x = sreg(c, vm << 1 | M);
        fset(c, d, dbl, N ? (double)(int32_t)x : (double)x);
        return NEXT;
    }
    case 10: case 11: case 14: case 15: {                             /* VCVT float <-> fixed point */
        unsigned to_fixed = BIT(in, 18), uns = BIT(in, 16), size = N ? 32 : 16;
        unsigned imm = BITS(in, 3, 0) << 1 | M;
        int frac = (int)size - (int)imm;
        if (frac < 0) return undef(c, in);
        if (to_fixed) {
            uint32_t res = f2i(ldexp(fget(c, d, dbl), frac), !uns, size, 3);
            res = uns ? (size == 16 ? res & 0xFFFF : res) : (uint32_t)sx(res, size);
            if (dbl) c->d[d] = uns ? (uint64_t)res : (uint64_t)(int64_t)(int32_t)res;
            else set_sreg(c, d, res);
        } else {
            uint32_t raw = dbl ? (uint32_t)c->d[d] : sreg(c, d);
            double v = uns ? (double)(size == 16 ? raw & 0xFFFF : raw) : (double)sx(raw, size);
            fset(c, d, dbl, ldexp(v, -frac));
        }
        return NEXT;
    }
    case 12: case 13: {                                               /* VCVT{R} float -> int */
        unsigned mode = N ? 3 : (c->fpscr >> 22 & 3);
        set_sreg(c, vd << 1 | D, f2i(fget(c, m, dbl), vn == 13, 32, mode));
        return NEXT;
    }
    }
    return undef(c, in);
}

/* ------------------------------------------------------------- coprocessor */
static int cp15(C *c, uint32_t in)
{
    unsigned opc1 = BITS(in, 23, 21), L = BIT(in, 20), crn = BITS(in, 19, 16), rt = BITS(in, 15, 12);
    unsigned opc2 = BITS(in, 7, 5), crm = BITS(in, 3, 0);
    if (opc1 == 0 && crn == 13 && crm == 0 && (opc2 == 2 || opc2 == 3)) {   /* TPIDRURW, TPIDRURO */
        uint32_t *p = opc2 == 3 ? &c->tpidruro : &c->tpidrurw;
        if (rt == 15) return undef(c, in);
        if (L) c->r[rt] = *p; else *p = c->r[rt];
        return NEXT;
    }
    if (!L && opc1 == 0 && crn == 7 && ((crm == 10 && (opc2 == 4 || opc2 == 5)) || (crm == 5 && opc2 == 4)))
        return NEXT;                                                  /* CP15DSB, CP15DMB, CP15ISB */
    return undef(c, in);
}

static int cop(C *c, uint32_t in)
{
    unsigned cp = BITS(in, 11, 8);
    if (cp == 10 || cp == 11) {
        if (BITS(in, 27, 25) == 6) {
            if ((in & 0x0FE00000) == 0x0C400000) return vmov64(c, in);
            return vldst(c, in);
        }
        if (BIT(in, 4)) return vxfer(c, in);
        return vdp(c, in);
    }
    if (cp == 15 && BITS(in, 27, 24) == 14 && BIT(in, 4)) return cp15(c, in);
    return undef(c, in);
}

/* -------------------------------------------------------------- the loop */
static int uncond(C *c, uint32_t in)
{
    if ((in & 0xFE000000) == 0xFA000000)                              /* BLX (immediate): always to Thumb */
        return thumb(c, in, (c->r[15] + 8 + (uint32_t)(sx(in & 0xFFFFFF, 24) * 4) + (BIT(in, 24) << 1)) | 1);
    if (in == 0xF57FF01F) { c->excl_addr = (uint64_t)-1; return NEXT; }   /* CLREX */
    if ((in & 0xFFFFFFF0) == 0xF57FF040 || (in & 0xFFFFFFF0) == 0xF57FF050 || (in & 0xFFFFFFF0) == 0xF57FF060)
        return NEXT;                                                  /* DSB, DMB, ISB */
    if ((in & 0xFC30F000) == 0xF410F000 && !((in & 0x02000010) == 0x02000010))
        return NEXT;                                                  /* PLD, PLDW, PLI */
    return undef(c, in);
}

static int step(C *c, uint32_t in)
{
    unsigned cd = in >> 28;
    if (cd == 15) return uncond(c, in);
    if (cd != 14 && !cond(c, cd)) return NEXT;
    switch (BITS(in, 27, 25)) {
    case 0:
        if ((in & 0x90) == 0x90) {
            if (BITS(in, 6, 5) == 0) return BIT(in, 24) ? sync_op(c, in) : mul(c, in);
            return extra_ldst(c, in);
        }
        if ((in & 0x01900000) == 0x01000000) return misc(c, in);
        return dp(c, in);
    case 1:
        if ((in & 0x01B00000) == 0x01000000) {                        /* MOVW, MOVT */
            unsigned rd = BITS(in, 15, 12);
            uint32_t imm = BITS(in, 19, 16) << 12 | BITS(in, 11, 0);
            if (rd == 15) return undef(c, in);
            c->r[rd] = BIT(in, 22) ? (c->r[rd] & 0xFFFF) | imm << 16 : imm;
            return NEXT;
        }
        if ((in & 0x01B00000) == 0x01200000) {                        /* MSR (immediate), hints */
            unsigned mask = BITS(in, 19, 16);
            if (BIT(in, 22)) return undef(c, in);
            if (mask) set_apsr(c, ror32(BITS(in, 7, 0), BITS(in, 11, 8) * 2), mask);
            return NEXT;                                              /* NOP, YIELD, WFE, WFI, SEV, DBG */
        }
        return dp(c, in);
    case 2:
        return ldst(c, in);
    case 3:
        return BIT(in, 4) ? media(c, in) : ldst(c, in);
    case 4:
        return ldm(c, in);
    case 5: {                                                         /* B, BL */
        uint32_t off = (uint32_t)sx(in & 0xFFFFFF, 24) << 2;
        if (BIT(in, 24)) c->r[14] = c->r[15] + 4;
        c->r[15] = c->r[15] + 8 + off;
        return JUMP;
    }
    case 6:
        return cop(c, in);
    default:
        if (BIT(in, 24)) {                                            /* SVC #imm24 */
            c->r[15] += 4;
            if (!c->svc_hook || !c->svc_hook(c, in & 0xFFFFFF)) return undef(c, in);
            return JUMP;
        }
        return cop(c, in);
    }
}

int arm_run(armcpu *c, uint32_t stop_pc)
{
    jmp_buf jb;
    void *volatile old = c->jb;
    c->jb = &jb;
    c->fault = ARM_OK;
    c->fault_thumb = 0;
    if (setjmp(jb)) {
        c->jb = old;
        return c->fault;
    }
    while (!c->stop) {
        uint32_t pc = c->r[15], in;
        int r;
        if (pc == stop_pc) break;
        c->fault_pc = pc;
        if (pc & 3) {
            if (pc & 1) thumb(c, 0, pc);
            else { c->fault = ARM_FAULT; c->fault_addr = pc; }
            break;
        }
        c->fault_insn = 0;
        in = rd(c, pc, 4);
        c->fault_insn = in;
        r = step(c, in);
        if (!r) break;
        if (r == NEXT) c->r[15] = pc + 4;
        c->icount++;
    }
    c->jb = old;
    if (c->stop && c->fault == ARM_OK) return ARM_STOPPED;
    return c->fault;
}

void arm_describe_fault(armcpu *c, char *buf, size_t n)
{
    switch (c->fault) {
    case ARM_FAULT:
        snprintf(buf, n, "ARM: memory fault at 0x%08lx, pc 0x%08lx, insn 0x%08lx (lr 0x%08lx, sp 0x%08lx)",
                 (unsigned long)c->fault_addr, (unsigned long)c->fault_pc, (unsigned long)c->fault_insn,
                 (unsigned long)c->r[14], (unsigned long)c->r[13]);
        break;
    case ARM_UNDEF:
        if (c->fault_thumb)
            snprintf(buf, n, "ARM: Thumb state not supported: branch to 0x%08lx at 0x%08lx (insn 0x%08lx, lr 0x%08lx)",
                     (unsigned long)c->fault_addr, (unsigned long)c->fault_pc, (unsigned long)c->fault_insn,
                     (unsigned long)c->r[14]);
        else
            snprintf(buf, n, "ARM: instruction 0x%08lx at 0x%08lx not implemented (lr 0x%08lx)", (unsigned long)c->fault_insn,
                     (unsigned long)c->fault_pc, (unsigned long)c->r[14]);
        break;
    case ARM_BRK:
        snprintf(buf, n, "ARM: BKPT #0x%lx at 0x%08lx (lr 0x%08lx)", (unsigned long)c->brk_imm, (unsigned long)c->fault_pc,
                 (unsigned long)c->r[14]);
        break;
    default:
        snprintf(buf, n, "ARM: stopped at 0x%08lx", (unsigned long)c->r[15]);
    }
}
