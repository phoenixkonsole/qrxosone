#include <stdio.h>
#include <sys/time.h>
#include <stdlib.h>
/*
 * QRXPPC - portable PPC32 interpreter core (P1.3 reference).
 *
 * The decoder is intentionally table-free so every unsupported instruction
 * fails visibly with QRX_PPC_ILLEGAL instead of silently doing nothing.
 * Memory is a flat, explicitly sized byte array; all multi-byte accesses are
 * big-endian and alignment-checked, independent of host endianness.  FPU
 * arithmetic and FPSCR state live in qrx_ppc_fpu.c.
 */
#include "qrx_ppc.h"
#include "qrx_ppc_fpu.h"

#include <math.h>
#include <string.h>

#define XER_SO 0x80000000u
#define XER_OV 0x40000000u
#define XER_CA 0x20000000u

#define RT ((insn >> 21) & 0x1Fu)
#define RS RT
#define RA ((insn >> 16) & 0x1Fu)
#define RB ((insn >> 11) & 0x1Fu)
#define SH ((insn >> 11) & 0x1Fu)
#define MB ((insn >> 6) & 0x1Fu)
#define ME ((insn >> 1) & 0x1Fu)
#define RC (insn & 1u)
#define OE ((insn >> 10) & 1u)
#define UIMM (insn & 0xFFFFu)
#define SIMM ((int32_t)(int16_t)(insn & 0xFFFFu))

static int mem_allowed(qrx_ppc_t *p, uint32_t addr, uint32_t bytes,
                       unsigned access)
{
    if (addr > p->mem.size || bytes > p->mem.size - addr ||
        (p->access && !(p->access_floor && addr >= p->access_floor) &&
         !p->access(p->access_ctx, addr, bytes, access))) {
        p->fault_addr = addr;
        return 0;
    }
    return 1;
}

/* Aligned big-endian words of guest memory: one load on a big-endian host
 * (the 68k of QRX OS One), a load and a byte swap on a little-endian one. */
static inline uint32_t be_ld32(const uint8_t *d)
{
    uint32_t v;
    memcpy(&v, __builtin_assume_aligned(d, 4), 4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = __builtin_bswap32(v);
#endif
    return v;
}

static inline uint32_t be_ld16(const uint8_t *d)
{
    uint16_t v;
    memcpy(&v, __builtin_assume_aligned(d, 2), 2);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = __builtin_bswap16(v);
#endif
    return v;
}

static inline void be_st32(uint8_t *d, uint32_t v)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = __builtin_bswap32(v);
#endif
    memcpy(__builtin_assume_aligned(d, 4), &v, 4);
}

static inline void be_st16(uint8_t *d, uint32_t x)
{
    uint16_t v = (uint16_t)x;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = __builtin_bswap16(v);
#endif
    memcpy(__builtin_assume_aligned(d, 2), &v, 2);
}

static int mem_read(qrx_ppc_t *p, uint32_t addr, unsigned bytes, uint32_t *out)
{
    uint32_t v = 0;
    unsigned i;

    if (bytes > 4 || !mem_allowed(p, addr, bytes, QRX_PPC_ACCESS_READ)) {
        p->fault_addr = addr;
        return 0;
    }
    if (bytes == 4 && !(addr & 3u))
        v = be_ld32(p->mem.data + addr);
    else if (bytes == 2 && !(addr & 1u))
        v = be_ld16(p->mem.data + addr);
    else
        for (i = 0; i < bytes; i++)
            v = (v << 8) | p->mem.data[addr + i];
    *out = v;
    return 1;
}

static int mem_write(qrx_ppc_t *p, uint32_t addr, unsigned bytes, uint32_t v)
{
    unsigned i;

    if (bytes > 4 || !mem_allowed(p, addr, bytes, QRX_PPC_ACCESS_WRITE)) {
        p->fault_addr = addr;
        return 0;
    }
    if (bytes == 4 && !(addr & 3u))
        be_st32(p->mem.data + addr, v);
    else if (bytes == 2 && !(addr & 1u))
        be_st16(p->mem.data + addr, v);
    else
        for (i = 0; i < bytes; i++)
            p->mem.data[addr + bytes - 1 - i] = (uint8_t)(v >> (i * 8));
    return 1;
}

static void cr_set(qrx_ppc_t *p, unsigned n, uint32_t v)
{
    uint32_t shift = 28 - n * 4;
    uint32_t mask = 0xFu << shift;

    p->cpu.cr = (p->cpu.cr & ~mask) | ((v & 0xFu) << shift);
}

static int cr_bit(uint32_t cr, unsigned bi)
{
    return (int)((cr >> (31 - bi)) & 1u);
}

static int mem_read64(qrx_ppc_t *p, uint32_t addr, uint64_t *out)
{
    uint64_t v = 0;
    unsigned i;

    if (!mem_allowed(p, addr, 8u, QRX_PPC_ACCESS_READ)) {
        p->fault_addr = addr;
        return 0;
    }
    for (i = 0; i < 8; i++)
        v = (v << 8) | p->mem.data[addr + i];
    *out = v;
    return 1;
}

static int mem_write64(qrx_ppc_t *p, uint32_t addr, uint64_t v)
{
    unsigned i;

    if (!mem_allowed(p, addr, 8u, QRX_PPC_ACCESS_WRITE)) {
        p->fault_addr = addr;
        return 0;
    }
    for (i = 0; i < 8; i++)
        p->mem.data[addr + 7 - i] = (uint8_t)(v >> (i * 8));
    return 1;
}

static void set_cr0_result(qrx_ppc_t *p, uint32_t value)
{
    int32_t v = (int32_t)value;
    uint32_t cr = 0;

    if (v < 0)
        cr |= 8;
    else if (v > 0)
        cr |= 4;
    else
        cr |= 2;
    if (p->cpu.xer & XER_SO)
        cr |= 1;
    cr_set(p, 0, cr);
}

static void set_cr_compare_s(qrx_ppc_t *p, unsigned field, int32_t a, int32_t b)
{
    uint32_t cr = 0;

    if (a < b)
        cr |= 8;
    else if (a > b)
        cr |= 4;
    else
        cr |= 2;
    if (p->cpu.xer & XER_SO)
        cr |= 1;
    cr_set(p, field, cr);
}

static void set_cr_compare_u(qrx_ppc_t *p, unsigned field, uint32_t a, uint32_t b)
{
    uint32_t cr = 0;

    if (a < b)
        cr |= 8;
    else if (a > b)
        cr |= 4;
    else
        cr |= 2;
    if (p->cpu.xer & XER_SO)
        cr |= 1;
    cr_set(p, field, cr);
}

static void set_ca(qrx_ppc_t *p, unsigned ca)
{
    p->cpu.xer = (p->cpu.xer & ~XER_CA) | (ca ? XER_CA : 0);
}

static unsigned get_ca(const qrx_ppc_t *p)
{
    return (p->cpu.xer & XER_CA) ? 1u : 0u;
}

static void set_ov(qrx_ppc_t *p, int ov)
{
    /* OV is set or cleared; SO is sticky (set with OV, cleared only by mtxer/mcrxr) */
    p->cpu.xer = (p->cpu.xer & ~XER_OV) | (ov ? (XER_OV | XER_SO) : 0);
}

static uint32_t add_carry(uint32_t a, uint32_t b, uint32_t cin, unsigned *ca)
{
    uint64_t s = (uint64_t)a + b + cin;

    *ca = (unsigned)((s >> 32) & 1u);
    return (uint32_t)s;
}

static uint32_t sub_carry(uint32_t a, uint32_t b, uint32_t cin, unsigned *ca)
{
    uint64_t s = (uint64_t)a + (uint32_t)~b + cin;

    *ca = (unsigned)((s >> 32) & 1u);
    return (uint32_t)s;
}

static int add_overflow(int32_t a, int32_t b, int32_t r)
{
    return ((a ^ r) & (b ^ r)) < 0;
}

static int sub_overflow(int32_t a, int32_t b, int32_t r)
{
    return ((a ^ b) & (a ^ r)) < 0;
}

static uint32_t rotl32(uint32_t v, unsigned n)
{
    n &= 31u;
    if (n == 0)
        return v;
    return (v << n) | (v >> (32 - n));
}

static uint32_t mask_mb_me(unsigned mb, unsigned me)
{
    uint32_t mask = 0;
    unsigned b;

    for (b = 0; b < 32; b++) {
        int in_range = (mb <= me) ? (b >= mb && b <= me)
                                  : (b >= mb || b <= me);
        if (in_range)
            mask |= 1u << (31 - b);
    }
    return mask;
}

static unsigned count_leading_zeroes(uint32_t v)
{
    unsigned n = 0;

    if (v == 0)
        return 32;
    while ((v & 0x80000000u) == 0) {
        v <<= 1;
        n++;
    }
    return n;
}

static uint32_t spr_get(const qrx_ppc_t *p, uint32_t spr)
{
    switch (spr) {
    case 1:   return p->cpu.xer;
    case 8:   return p->cpu.lr;
    case 9:   return p->cpu.ctr;
    case 26:  return p->cpu.srr0;
    case 27:  return p->cpu.srr1;
    case 256: return p->cpu.vrsave;
    case 287: return 0; /* PVR: no claim of a specific G4 stepping */
    default:  return 0;
    }
}

static void spr_set(qrx_ppc_t *p, uint32_t spr, uint32_t v)
{
    switch (spr) {
    case 1:  p->cpu.xer = v; break;
    case 8:  p->cpu.lr = v; break;
    case 9:  p->cpu.ctr = v; break;
    case 26: p->cpu.srr0 = v; break;
    case 27: p->cpu.srr1 = v; break;
    case 256: p->cpu.vrsave = v; break;
    default: break;
    }
}

static double fpr_get_d(const qrx_ppc_t *p, unsigned r)
{
    double d;
    uint64_t u = p->cpu.fpr[r];

    memcpy(&d, &u, sizeof(d));
    return d;
}

static void fpr_set_d(qrx_ppc_t *p, unsigned r, double d)
{
    uint64_t u;

    memcpy(&u, &d, sizeof(u));
    p->cpu.fpr[r] = u;
}

static int trap_condition(unsigned to, uint32_t a, uint32_t b)
{
    return ((to & 0x10u) && (int32_t)a < (int32_t)b) ||
           ((to & 0x08u) && (int32_t)a > (int32_t)b) ||
           ((to & 0x04u) && a == b) ||
           ((to & 0x02u) && a < b) ||
           ((to & 0x01u) && a > b);
}

static void do_branch(qrx_ppc_t *p, uint32_t target, int link)
{
    if (link)
        p->cpu.lr = p->cpu.pc;
    p->cpu.pc = target;
}

/*
 * BO bit meanings used by the PowerPC bc/bclr/bcctr forms:
 *   0x10: ignore the CR bit
 *   0x08: branch if the selected CR bit is true
 *   0x04: leave CTR alone (else decrement it)
 *   0x02: after decrementing, branch if CTR == 0
 * BO=20 is the unconditional form used by blr/bctr.
 */
static int branch_condition(qrx_ppc_t *p, unsigned bo, unsigned bi)
{
    int ctr_ok = 1;
    int cr_ok = 1;

    if ((bo & 0x14u) == 0x14u)
        return 1;

    /* BO0 (0x10) set: ignore the CR bit; BO2 (0x04) set: leave CTR alone. */
    if (!(bo & 0x04u)) {
        p->cpu.ctr--;
        ctr_ok = (bo & 0x02u) ? (p->cpu.ctr == 0) : (p->cpu.ctr != 0);
    }
    if (!(bo & 0x10u)) {
        int bit = cr_bit(p->cpu.cr, bi);
        int want = (bo & 0x08u) ? 1 : 0;
        cr_ok = (bit == want);
    }
    return ctr_ok && cr_ok;
}

static qrx_ppc_status_t fail_at(qrx_ppc_t *p, qrx_ppc_status_t status,
                                uint32_t pc)
{
    p->status = status;
    p->cpu.pc = pc;
    return status;
}

/* ---- AltiVec: the part G4 builds of Mac OS X libraries use without asking (vector loads and stores of
 * saved registers and of zeroed structures, logic, permutes, splats). Anything else is illegal. ---- */
static qrx_ppc_status_t vec_ldst(qrx_ppc_t *p, uint32_t insn, unsigned xo, uint32_t pc0)
{
    unsigned vt = (insn >> 21) & 31u, ra = (insn >> 16) & 31u, rb = (insn >> 11) & 31u;
    uint32_t ea = (ra ? p->cpu.gpr[ra] : 0u) + p->cpu.gpr[rb];
    uint8_t *v = p->cpu.vr[vt];
    switch (xo) {
    case 6: case 38: {   /* lvsl, lvsr: the permute control for an unaligned address */
        unsigned sh = ea & 15u;
        for (unsigned i = 0; i < 16; i++) v[i] = (uint8_t)(xo == 6 ? sh + i : 16u - sh + i);
        return QRX_PPC_OK;
    }
    case 103: case 359:  /* lvx, lvxl */
        ea &= ~15u;
        if (!mem_allowed(p, ea, 16, QRX_PPC_ACCESS_READ)) return fail_at(p, QRX_PPC_FAULT, pc0);
        memcpy(v, p->mem.data + ea, 16);
        return QRX_PPC_OK;
    case 231: case 487:  /* stvx, stvxl */
        ea &= ~15u;
        if (!mem_allowed(p, ea, 16, QRX_PPC_ACCESS_WRITE)) return fail_at(p, QRX_PPC_FAULT, pc0);
        memcpy(p->mem.data + ea, v, 16);
        return QRX_PPC_OK;
    case 7: case 39: case 71: {      /* lvebx, lvehx, lvewx: one element at its place in the register */
        unsigned n = xo == 7 ? 1u : xo == 39 ? 2u : 4u;
        ea &= ~(n - 1u);
        if (!mem_allowed(p, ea, n, QRX_PPC_ACCESS_READ)) return fail_at(p, QRX_PPC_FAULT, pc0);
        memcpy(v + (ea & 15u), p->mem.data + ea, n);
        return QRX_PPC_OK;
    }
    case 135: case 167: case 199: {  /* stvebx, stvehx, stvewx */
        unsigned n = xo == 135 ? 1u : xo == 167 ? 2u : 4u;
        ea &= ~(n - 1u);
        if (!mem_allowed(p, ea, n, QRX_PPC_ACCESS_WRITE)) return fail_at(p, QRX_PPC_FAULT, pc0);
        memcpy(p->mem.data + ea, v + (ea & 15u), n);
        return QRX_PPC_OK;
    }
    }
    return fail_at(p, QRX_PPC_ILLEGAL, pc0);
}

static qrx_ppc_status_t vec_op(qrx_ppc_t *p, uint32_t insn, uint32_t pc0)
{
    unsigned vd = (insn >> 21) & 31u, va = (insn >> 16) & 31u, vb = (insn >> 11) & 31u, vc = (insn >> 6) & 31u;
    uint8_t r[16], *a = p->cpu.vr[va], *b = p->cpu.vr[vb], *c = p->cpu.vr[vc];
    unsigned i;
    switch (insn & 0x3Fu) {   /* VA forms */
    case 42: for (i = 0; i < 16; i++) r[i] = (uint8_t)((a[i] & ~c[i]) | (b[i] & c[i])); goto done;   /* vsel */
    case 43: for (i = 0; i < 16; i++) { unsigned k = c[i] & 31u; r[i] = k < 16 ? a[k] : b[k - 16]; } goto done; /* vperm */
    case 44: {                                                                                        /* vsldoi */
        unsigned sh = (insn >> 6) & 15u;
        for (i = 0; i < 16; i++)
            r[i] = i + sh < 16 ? a[i + sh] : b[i + sh - 16];
        goto done;
    }
    }
    switch (insn & 0x7FFu) {  /* VX forms */
    case 1028: for (i = 0; i < 16; i++) r[i] = a[i] & b[i]; break;           /* vand */
    case 1092: for (i = 0; i < 16; i++) r[i] = a[i] & (uint8_t)~b[i]; break; /* vandc */
    case 1156: for (i = 0; i < 16; i++) r[i] = a[i] | b[i]; break;           /* vor */
    case 1220: for (i = 0; i < 16; i++) r[i] = a[i] ^ b[i]; break;           /* vxor */
    case 1284: for (i = 0; i < 16; i++) r[i] = (uint8_t)~(a[i] | b[i]); break; /* vnor */
    case 524: for (i = 0; i < 16; i++) r[i] = b[va & 15u]; break;            /* vspltb */
    case 588: for (i = 0; i < 16; i++) r[i] = b[(va & 7u) * 2 + (i & 1u)]; break;   /* vsplth */
    case 652: for (i = 0; i < 16; i++) r[i] = b[(va & 3u) * 4 + (i & 3u)]; break;   /* vspltw */
    case 780: case 844: case 908: {                                          /* vspltisb, vspltish, vspltisw */
        int32_t s = (int32_t)(va << 27) >> 27;
        unsigned n = (insn & 0x7FFu) == 780 ? 1u : (insn & 0x7FFu) == 844 ? 2u : 4u;
        for (i = 0; i < 16; i++)
            r[i] = (uint8_t)((uint32_t)s >> (8u * (n - 1u - (i % n))));
        break;
    }
    case 1540: memset(r, 0, 12); r[12] = (uint8_t)(p->cpu.vscr >> 24); r[13] = (uint8_t)(p->cpu.vscr >> 16);  /* mfvscr */
               r[14] = (uint8_t)(p->cpu.vscr >> 8); r[15] = (uint8_t)p->cpu.vscr; break;
    case 1604: p->cpu.vscr = (uint32_t)b[12] << 24 | (uint32_t)b[13] << 16 | (uint32_t)b[14] << 8 | b[15];   /* mtvscr */
               return QRX_PPC_OK;
    default: return fail_at(p, QRX_PPC_ILLEGAL, pc0);
    }
done:
    memcpy(p->cpu.vr[vd], r, 16);
    return QRX_PPC_OK;
}

/* ------------------------------------------------------------------------
 * Forms added for compiled code (QRXMorphOS): CR logic, indexed and
 * byte-reversed loads/stores, string moves, reservations, dcbz, MSR and
 * the FP A-form arithmetic of both precisions.
 */
static qrx_ppc_status_t cr_form(qrx_ppc_t *p, uint32_t insn, unsigned xo,
                                uint32_t pc0)
{
    unsigned bt = RT, ba = RA, bb = RB;
    int a = cr_bit(p->cpu.cr, ba), b = cr_bit(p->cpu.cr, bb), r;

    switch (xo) {
    case 0: { /* mcrf */
        unsigned d = (insn >> 23) & 7u, sfield = (insn >> 18) & 7u;
        cr_set(p, d, (p->cpu.cr >> (28 - sfield * 4)) & 0xFu);
        return QRX_PPC_OK;
    }
    case 150: /* isync */
        return QRX_PPC_OK;
    case 257: r = a & b; break;           /* crand */
    case 129: r = a & !b; break;          /* crandc */
    case 289: r = !(a ^ b); break;        /* creqv */
    case 225: r = !(a & b); break;        /* crnand */
    case 33:  r = !(a | b); break;        /* crnor */
    case 449: r = a | b; break;           /* cror */
    case 417: r = a | !b; break;          /* crorc */
    case 193: r = a ^ b; break;           /* crxor */
    default:
        return fail_at(p, QRX_PPC_ILLEGAL, pc0);
    }
    if (r)
        p->cpu.cr |= 0x80000000u >> bt;
    else
        p->cpu.cr &= ~(0x80000000u >> bt);
    return QRX_PPC_OK;
}

static uint32_t bswap32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}

static qrx_ppc_status_t x_form_ext(qrx_ppc_t *p, uint32_t insn, unsigned xo,
                                   uint32_t pc0)
{
    uint32_t base = RA ? p->cpu.gpr[RA] : 0u;
    uint32_t ea = base + p->cpu.gpr[RB];
    uint32_t v;
    unsigned bytes = 0;
    int store = 0, update = 0, sign = 0;

    switch (xo) {
    case 23:  bytes = 4; break;                         /* lwzx */
    case 55:  bytes = 4; update = 1; break;             /* lwzux */
    case 87:  bytes = 1; break;                         /* lbzx */
    case 119: bytes = 1; update = 1; break;             /* lbzux */
    case 279: bytes = 2; break;                         /* lhzx */
    case 311: bytes = 2; update = 1; break;             /* lhzux */
    case 343: bytes = 2; sign = 1; break;               /* lhax */
    case 375: bytes = 2; sign = 1; update = 1; break;   /* lhaux */
    case 151: bytes = 4; store = 1; break;              /* stwx */
    case 183: bytes = 4; store = 1; update = 1; break;  /* stwux */
    case 215: bytes = 1; store = 1; break;              /* stbx */
    case 247: bytes = 1; store = 1; update = 1; break;  /* stbux */
    case 407: bytes = 2; store = 1; break;              /* sthx */
    case 439: bytes = 2; store = 1; update = 1; break;  /* sthux */
    default: break;
    }
    if (bytes) {
        if (update && RA == 0)
            return fail_at(p, QRX_PPC_ILLEGAL, pc0);
        if (!p->real_hw &&
            ((bytes == 4 && (ea & 3u)) || (bytes == 2 && (ea & 1u)))) {
            p->fault_addr = ea;
            return fail_at(p, QRX_PPC_FAULT, pc0);
        }
        if (store) {
            if (!mem_write(p, ea, bytes, p->cpu.gpr[RS]))
                return fail_at(p, QRX_PPC_FAULT, pc0);
        } else {
            if (!mem_read(p, ea, bytes, &v))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            if (sign)
                v = (uint32_t)(int32_t)(int16_t)v;
            p->cpu.gpr[RT] = v;
        }
        if (update)
            p->cpu.gpr[RA] = ea;
        return QRX_PPC_OK;
    }

    switch (xo) {
    case 534: /* lwbrx */
        if (!mem_read(p, ea, 4, &v))
            return fail_at(p, QRX_PPC_FAULT, pc0);
        p->cpu.gpr[RT] = bswap32(v);
        return QRX_PPC_OK;
    case 790: /* lhbrx */
        if (!mem_read(p, ea, 2, &v))
            return fail_at(p, QRX_PPC_FAULT, pc0);
        p->cpu.gpr[RT] = ((v & 0xFFu) << 8) | (v >> 8);
        return QRX_PPC_OK;
    case 662: /* stwbrx */
        if (!mem_write(p, ea, 4, bswap32(p->cpu.gpr[RS])))
            return fail_at(p, QRX_PPC_FAULT, pc0);
        return QRX_PPC_OK;
    case 918: /* sthbrx */
        v = p->cpu.gpr[RS];
        if (!mem_write(p, ea, 2, ((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu)))
            return fail_at(p, QRX_PPC_FAULT, pc0);
        return QRX_PPC_OK;
    case 20: /* lwarx */
        if (!mem_read(p, ea, 4, &v))
            return fail_at(p, QRX_PPC_FAULT, pc0);
        p->cpu.gpr[RT] = v;
        p->resv_addr = ea;
        p->resv_valid = 1;
        return QRX_PPC_OK;
    case 150: { /* stwcx. */
        unsigned so = (p->cpu.xer & XER_SO) ? 1u : 0u;
        if (p->resv_valid && p->resv_addr == ea) {
            if (!mem_write(p, ea, 4, p->cpu.gpr[RS]))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            cr_set(p, 0, 2u | so);
        } else {
            cr_set(p, 0, so);
        }
        p->resv_valid = 0;
        return QRX_PPC_OK;
    }
    case 1014: { /* dcbz: 32-byte cache line on the G4 */
        uint32_t line = ea & ~31u, i;
        for (i = 0; i < 32; i += 4)
            if (!mem_write(p, line + i, 4, 0))
                return fail_at(p, QRX_PPC_FAULT, pc0);
        return QRX_PPC_OK;
    }
    case 597: /* lswi */
    case 533: { /* lswx */
        uint32_t n, i, reg = RT, addr;
        if (xo == 597) {
            n = RB ? RB : 32u;
            addr = base;
        } else {
            n = p->cpu.xer & 0x7Fu;
            addr = ea;
        }
        for (i = 0; i < n; i++) {
            uint32_t byte;
            if ((i & 3u) == 0)
                p->cpu.gpr[reg] = 0;
            if (!mem_read(p, addr + i, 1, &byte))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            p->cpu.gpr[reg] |= byte << (24 - (i & 3u) * 8);
            if ((i & 3u) == 3)
                reg = (reg + 1u) & 31u;
        }
        return QRX_PPC_OK;
    }
    case 725: /* stswi */
    case 661: { /* stswx */
        uint32_t n, i, reg = RS, addr;
        if (xo == 725) {
            n = RB ? RB : 32u;
            addr = base;
        } else {
            n = p->cpu.xer & 0x7Fu;
            addr = ea;
        }
        for (i = 0; i < n; i++) {
            if (!mem_write(p, addr + i, 1,
                           (p->cpu.gpr[reg] >> (24 - (i & 3u) * 8)) & 0xFFu))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            if ((i & 3u) == 3)
                reg = (reg + 1u) & 31u;
        }
        return QRX_PPC_OK;
    }
    case 83: /* mfmsr */
        p->cpu.gpr[RT] = p->cpu.msr;
        return QRX_PPC_OK;
    case 146: /* mtmsr */
        p->cpu.msr = p->cpu.gpr[RS];
        return QRX_PPC_OK;
    case 512: { /* mcrxr */
        cr_set(p, (insn >> 23) & 7u, p->cpu.xer >> 28);
        p->cpu.xer &= 0x0FFFFFFFu;
        return QRX_PPC_OK;
    }
    case 595: /* mfsr */
    case 659: /* mfsrin */
        p->cpu.gpr[RT] = 0;
        return QRX_PPC_OK;
    case 210: /* mtsr */
    case 242: /* mtsrin */
        return QRX_PPC_OK;
    /* FP indexed loads and stores */
    case 535: case 567: case 599: case 631:
    case 663: case 695: case 727: case 759: case 983: {
        int upd = (xo == 567 || xo == 631 || xo == 695 || xo == 759);
        int st = (xo >= 663);
        int dbl = (xo == 599 || xo == 631 || xo == 727 || xo == 759);
        unsigned fr = RT;
        if (upd && RA == 0)
            return fail_at(p, QRX_PPC_ILLEGAL, pc0);
        if (!p->real_hw && (ea & 3u)) {
            p->fault_addr = ea;
            return fail_at(p, QRX_PPC_FAULT, pc0);
        }
        if (xo == 983) { /* stfiwx */
            if (!mem_write(p, ea, 4, (uint32_t)p->cpu.fpr[fr]))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            return QRX_PPC_OK;
        }
        if (!st) {
            if (dbl) {
                uint64_t u;
                if (!mem_read64(p, ea, &u))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
                p->cpu.fpr[fr] = u;
            } else {
                uint32_t u;
                float f;
                if (!mem_read(p, ea, 4, &u))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
                memcpy(&f, &u, sizeof(f));
                fpr_set_d(p, fr, (double)f);
            }
        } else if (dbl) {
            if (!mem_write64(p, ea, p->cpu.fpr[fr]))
                return fail_at(p, QRX_PPC_FAULT, pc0);
        } else {
            float f = (float)fpr_get_d(p, fr);
            uint32_t u;
            memcpy(&u, &f, sizeof(u));
            if (!mem_write(p, ea, 4, u))
                return fail_at(p, QRX_PPC_FAULT, pc0);
        }
        if (upd)
            p->cpu.gpr[RA] = ea;
        return QRX_PPC_OK;
    }
    default:
        return fail_at(p, QRX_PPC_ILLEGAL, pc0);
    }
}

static uint64_t bits_of(double d)
{
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

/* A-form arithmetic: fdiv 18, fsub 20, fadd 21, fsqrt 22, fsel 23,
 * fres 24, fmul 25, frsqrte 26, fmsub 28, fmadd 29, fnmsub 30, fnmadd 31.
 * Single precision (opcode 59) rounds the result to single. */
static qrx_ppc_status_t fp_aform(qrx_ppc_t *p, uint32_t insn, int single,
                                 uint32_t pc0)
{
    unsigned xo = (insn >> 1) & 0x1Fu;
    unsigned frt = RT, fra = RA, frb = RB, frc = (insn >> 6) & 0x1Fu;
    uint64_t ua = p->cpu.fpr[fra], ub = p->cpu.fpr[frb], uc = p->cpu.fpr[frc];
    double a = fpr_get_d(p, fra), b = fpr_get_d(p, frb), c = fpr_get_d(p, frc);
    uint64_t result;

    switch (xo) {
    case 18: result = qrx_fp_div(p, ua, ub); break;
    case 20: result = qrx_fp_add(p, ua, ub, 1); break;
    case 21: result = qrx_fp_add(p, ua, ub, 0); break;
    case 25: result = qrx_fp_mul(p, ua, uc); break;
    case 22: result = bits_of(sqrt(b)); break;
    case 23: /* fsel: frD = frA >= 0.0 ? frC : frB (no exceptions) */
        p->cpu.fpr[frt] = (a >= 0.0) ? uc : ub;
        if (insn & 1u)
            cr_set(p, 1, p->cpu.fpscr >> 28);
        return QRX_PPC_OK;
    case 24: result = bits_of(1.0 / b); single = 1; break;
    case 26: result = bits_of(1.0 / sqrt(b)); break;
    case 28: result = bits_of(fma(a, c, -b)); break;
    case 29: result = bits_of(fma(a, c, b)); break;
    case 30: result = bits_of(-fma(a, c, -b)); break;
    case 31: result = bits_of(-fma(a, c, b)); break;
    default:
        return fail_at(p, QRX_PPC_ILLEGAL, pc0);
    }
    if (single)
        result = qrx_fp_frsp(p, result);
    p->cpu.fpr[frt] = result;
    qrx_fp_class(p, result);
    if (insn & 1u)
        cr_set(p, 1, p->cpu.fpscr >> 28);
    return QRX_PPC_OK;
}

qrx_ppc_status_t qrx_ppc_step(qrx_ppc_t *p)
{
    uint32_t insn;
    uint32_t pc0 = p->cpu.pc;
    unsigned op;

    p->status = QRX_PPC_OK;
    p->fault_addr = 0;

    if (!mem_allowed(p, pc0, 4u, QRX_PPC_ACCESS_EXEC))
        return fail_at(p, QRX_PPC_FAULT, pc0);
    /* An execute-only segment need not also have read permission. */
    if (!(pc0 & 3u))
        insn = be_ld32(p->mem.data + pc0);
    else
        insn = ((uint32_t)p->mem.data[pc0] << 24) |
               ((uint32_t)p->mem.data[pc0 + 1u] << 16) |
               ((uint32_t)p->mem.data[pc0 + 2u] << 8) |
               (uint32_t)p->mem.data[pc0 + 3u];

    p->cpu.pc = pc0 + 4;
    op = insn >> 26;

    switch (op) {
    case 4:   /* AltiVec */
        return vec_op(p, insn, pc0) == QRX_PPC_OK ? (p->status = QRX_PPC_OK) : p->status;
    /* twi */
    case 3: {
        unsigned to = (insn >> 21) & 0x1Fu;
        if (trap_condition(to, p->cpu.gpr[RA], (uint32_t)SIMM)) {
            p->cpu.srr0 = pc0;
            p->cpu.srr1 = p->cpu.msr;
            p->status = QRX_PPC_TRAP;
            return QRX_PPC_TRAP;
        }
        break;
    }
    /* mulli */
    case 7:
        p->cpu.gpr[RT] = (uint32_t)((int32_t)p->cpu.gpr[RA] * SIMM);
        break;
    /* subfic */
    case 8: {
        unsigned ca;
        uint32_t r = sub_carry((uint32_t)SIMM, p->cpu.gpr[RA], 1, &ca);
        p->cpu.gpr[RT] = r;
        set_ca(p, ca);
        break;
    }
    /* cmpli */
    case 10: {
        unsigned field = (insn >> 23) & 7u;
        unsigned l = (insn >> 21) & 1u;
        uint32_t a = p->cpu.gpr[RA];
        uint32_t b = UIMM;
        if (l) {
            a &= 0xFFFFu;
            b &= 0xFFFFu;
        }
        set_cr_compare_u(p, field, a, b);
        break;
    }
    /* cmpi */
    case 11: {
        unsigned field = (insn >> 23) & 7u;
        unsigned l = (insn >> 21) & 1u;
        int32_t a = (int32_t)p->cpu.gpr[RA];
        int32_t b = SIMM;
        if (l) {
            a = (int16_t)a;
            b = (int16_t)b;
        }
        set_cr_compare_s(p, field, a, b);
        break;
    }
    /* addic / addic. */
    case 12:
    case 13: {
        unsigned ca;
        uint32_t r = add_carry(p->cpu.gpr[RA], (uint32_t)SIMM, 0, &ca);   /* no RA=0 rule */
        p->cpu.gpr[RT] = r;
        set_ca(p, ca);
        if (op == 13)
            set_cr0_result(p, r);
        break;
    }
    /* addi (RA = 0 means the literal zero, not r0) */
    case 14:
        p->cpu.gpr[RT] = (RA ? p->cpu.gpr[RA] : 0u) + (uint32_t)SIMM;
        break;
    /* addis */
    case 15:
        p->cpu.gpr[RT] = (RA ? p->cpu.gpr[RA] : 0u) + ((uint32_t)SIMM << 16);
        break;
    /* bc / bcl */
    case 16: {
        unsigned bo = (insn >> 21) & 0x1Fu;
        unsigned bi = (insn >> 16) & 0x1Fu;
        int32_t disp = (int32_t)(insn & 0x0000FFFCu);
        uint32_t target;

        /* BD is bits 16..29: the 16-bit field (insn & 0xFFFC) has its sign
         * at 0x8000 (checking 0x2000 broke every branch beyond 8 KB) */
        if (disp & 0x00008000)
            disp |= (int32_t)0xFFFF0000u;
        target = (insn & 2u) ? (uint32_t)disp
                             : (uint32_t)((int32_t)pc0 + disp);
        /* LK=1 sets LR whether or not the branch is taken */
        if (insn & 1u)
            p->cpu.lr = pc0 + 4u;
        if (branch_condition(p, bo, bi))
            p->cpu.pc = target;
        break;
    }
    /* sc */
    case 17:
        p->cpu.srr0 = pc0;
        p->cpu.srr1 = p->cpu.msr;
        p->status = QRX_PPC_TRAP;
        return QRX_PPC_TRAP;
    /* b / bl / ba / bla */
    case 18: {
        int32_t disp = (int32_t)(insn & 0x03FFFFFCu);
        uint32_t target;

        if (disp & 0x02000000)
            disp |= (int32_t)0xFC000000u;
        target = (insn & 2u) ? (uint32_t)disp
                             : (uint32_t)((int32_t)pc0 + disp);
        do_branch(p, target, (int)(insn & 1u));
        break;
    }
    /* bclr / bcctr */
    case 19: {
        unsigned bo = (insn >> 21) & 0x1Fu;
        unsigned bi = (insn >> 16) & 0x1Fu;
        unsigned xo = (insn >> 1) & 0x3FFu;
        uint32_t target;

        /* the target is read before LK changes LR (blrl), and LK=1 sets LR
         * whether or not it branches.  Its two low bits are kept (a real
         * CPU ignores them): QRXMorphOS' HLE call addresses use them. */
        if (xo == 16)
            target = p->cpu.lr;
        else if (xo == 528)
            target = p->cpu.ctr;
        else
            return cr_form(p, insn, xo, pc0);
        if (insn & 1u)
            p->cpu.lr = pc0 + 4u;
        if (branch_condition(p, bo, bi))
            p->cpu.pc = target;
        break;
    }
    /* rlwimi */
    case 20: {
        uint32_t mask = mask_mb_me(MB, ME);
        uint32_t rotated = rotl32(p->cpu.gpr[RS], SH);
        uint32_t r = (p->cpu.gpr[RA] & ~mask) | (rotated & mask);
        p->cpu.gpr[RA] = r;
        if (RC)
            set_cr0_result(p, r);
        break;
    }
    /* rlwinm */
    case 21: {
        uint32_t mask = mask_mb_me(MB, ME);
        uint32_t r = rotl32(p->cpu.gpr[RS], SH) & mask;
        p->cpu.gpr[RA] = r;
        if (RC)
            set_cr0_result(p, r);
        break;
    }
    /* rlwnm */
    case 23: {
        uint32_t mask = mask_mb_me(MB, ME);
        uint32_t r = rotl32(p->cpu.gpr[RS], p->cpu.gpr[RB] & 31u) & mask;
        p->cpu.gpr[RA] = r;
        if (RC)
            set_cr0_result(p, r);
        break;
    }
    /* ori / oris / xori / xoris */
    case 24:
        p->cpu.gpr[RA] = p->cpu.gpr[RS] | UIMM;
        break;
    case 25:
        p->cpu.gpr[RA] = p->cpu.gpr[RS] | (UIMM << 16);
        break;
    case 26:
        p->cpu.gpr[RA] = p->cpu.gpr[RS] ^ UIMM;
        break;
    case 27:
        p->cpu.gpr[RA] = p->cpu.gpr[RS] ^ (UIMM << 16);
        break;
    /* andi. / andis. */
    case 28: {
        uint32_t r = p->cpu.gpr[RS] & UIMM;
        p->cpu.gpr[RA] = r;
        set_cr0_result(p, r);
        break;
    }
    case 29: {
        uint32_t r = p->cpu.gpr[RS] & (UIMM << 16);
        p->cpu.gpr[RA] = r;
        set_cr0_result(p, r);
        break;
    }
    /* Integer load/store */
    case 32: /* lwz */
    case 33: /* lwzu */
    case 34: /* lbz */
    case 35: /* lbzu */
    case 36: /* stw */
    case 37: /* stwu */
    case 38: /* stb */
    case 39: /* stbu */
    case 40: /* lhz */
    case 41: /* lhzu */
    case 42: /* lha */
    case 43: /* lhau */
    case 44: /* sth */
    case 45: /* sthu */
    case 46: /* lmw */
    case 47: /* stmw */
    {
        uint32_t ea = (RA ? p->cpu.gpr[RA] : 0) + (uint32_t)SIMM;
        int update = (op == 33 || op == 35 || op == 37 || op == 39 ||
                      op == 41 || op == 43 || op == 45);
        int store = (op == 36 || op == 37 || op == 38 || op == 39 ||
                     op == 44 || op == 45 || op == 47);
        unsigned bytes = (op == 32 || op == 33 || op == 36 || op == 37 ||
                          op == 46 || op == 47) ? 4 :
                         (op == 34 || op == 35 || op == 38 || op == 39) ? 1 : 2;
        uint32_t v = 0;

        if (update && RA == 0)
            return fail_at(p, QRX_PPC_FAULT, pc0);
        if (!p->real_hw &&
            ((bytes == 4 && (ea & 3u)) || (bytes == 2 && (ea & 1u)))) {
            p->fault_addr = ea;
            return fail_at(p, QRX_PPC_FAULT, pc0);
        }

        if (op == 46) { /* lmw */
            uint32_t i;
            for (i = RT; i < 32; i++) {
                if (!mem_read(p, ea + (i - RT) * 4u, 4, &v))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
                p->cpu.gpr[i] = v;
            }
            break;
        }
        if (op == 47) { /* stmw */
            uint32_t i;
            for (i = RT; i < 32; i++) {
                if (!mem_write(p, ea + (i - RT) * 4u, 4, p->cpu.gpr[i]))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
            }
            break;
        }
        if (!store) {
            if (!mem_read(p, ea, bytes, &v))
                return fail_at(p, QRX_PPC_FAULT, pc0);
            if (op == 42 || op == 43)
                v = (uint32_t)(int32_t)(int16_t)v;
            p->cpu.gpr[RT] = v;
        } else {
            if (!mem_write(p, ea, bytes, p->cpu.gpr[RT]))
                return fail_at(p, QRX_PPC_FAULT, pc0);
        }
        if (update)
            p->cpu.gpr[RA] = ea;
        break;
    }
    /* Floating-point load/store: lfs, lfsu, lfd, lfdu, stfs, stfsu, stfd, stfdu */
    case 48:
    case 49:
    case 50:
    case 51:
    case 52:
    case 53:
    case 54:
    case 55: {
        uint32_t ea = (RA ? p->cpu.gpr[RA] : 0) + (uint32_t)SIMM;
        int update = (op == 49 || op == 51 || op == 53 || op == 55);
        int store = (op >= 52);
        int dbl = (op == 50 || op == 51 || op == 54 || op == 55);
        unsigned frt = RT;

        if (update && RA == 0)
            return fail_at(p, QRX_PPC_FAULT, pc0);
        if (!p->real_hw && (ea & 3u)) {
            p->fault_addr = ea;
            return fail_at(p, QRX_PPC_FAULT, pc0);
        }
        if (!store) {
            if (dbl) {
                uint64_t u;
                if (!mem_read64(p, ea, &u))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
                p->cpu.fpr[frt] = u;
            } else {
                uint32_t u;
                float f;
                if (!mem_read(p, ea, 4, &u))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
                memcpy(&f, &u, sizeof(f));
                fpr_set_d(p, frt, (double)f);
            }
        } else {
            if (dbl) {
                if (!mem_write64(p, ea, p->cpu.fpr[frt]))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
            } else {
                float f = (float)fpr_get_d(p, frt);
                uint32_t u;
                memcpy(&u, &f, sizeof(u));
                if (!mem_write(p, ea, 4, u))
                    return fail_at(p, QRX_PPC_FAULT, pc0);
            }
        }
        if (update)
            p->cpu.gpr[RA] = ea;
        break;
    }
    /* X-form */
    case 31: {
        unsigned xo = (insn >> 1) & 0x3FFu;
        uint32_t a = p->cpu.gpr[RA];
        uint32_t b = p->cpu.gpr[RB];
        uint32_t s = p->cpu.gpr[RS];  /* source of logical/shift forms */
        uint32_t r = 0;

        /* isel rD,rA,rB,crb (A-form, extended opcode 15 in bits 26-30; Book E and Power ISA 2.03:
         * the e5500 of the X5000 and the PA6T have it, and AmigaOS 4 programs built for them use it,
         * V-MPlayer among them): rD = CR[crb] ? (rA|0) : rB */
        if (((insn >> 1) & 0x1Fu) == 15u) {
            unsigned crb = (insn >> 6) & 0x1Fu;
            p->cpu.gpr[RT] = (p->cpu.cr >> (31u - crb)) & 1u ? (RA ? a : 0u) : b;
            break;
        }
        /* XO-form arithmetic with OE=1 (addo, subfo, mullwo, ...): bit 10
         * is part of the 10-bit X-form field; the cases test OE themselves */
        if (xo & 0x200u) {
            switch (xo & 0x1FFu) {
            case 8: case 10: case 40: case 104: case 136: case 138:
            case 200: case 202: case 232: case 234: case 235: case 266:
            case 459: case 491:
                xo &= 0x1FFu;
                break;
            default:
                break;
            }
        }
        switch (xo) {
        case 0: { /* cmp */
            unsigned field = (insn >> 23) & 7u;
            unsigned l = (insn >> 21) & 1u;
            int32_t sa = (int32_t)a;
            int32_t sb = (int32_t)b;
            if (l) {
                sa = (int16_t)sa;
                sb = (int16_t)sb;
            }
            set_cr_compare_s(p, field, sa, sb);
            break;
        }
        case 4: { /* tw */
            unsigned to = (insn >> 21) & 0x1Fu;
            if (trap_condition(to, a, b)) {
                p->cpu.srr0 = pc0;
                p->cpu.srr1 = p->cpu.msr;
                p->status = QRX_PPC_TRAP;
                return QRX_PPC_TRAP;
            }
            break;
        }
        case 8: { /* subfc */
            unsigned ca;
            r = sub_carry(b, a, 1, &ca);
            set_ca(p, ca);
            if (OE)
                set_ov(p, sub_overflow((int32_t)b, (int32_t)a, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 10: { /* addc */
            unsigned ca;
            r = add_carry(a, b, 0, &ca);
            set_ca(p, ca);
            if (OE)
                set_ov(p, add_overflow((int32_t)a, (int32_t)b, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 11: /* mulhwu */
            r = (uint32_t)(((uint64_t)a * b) >> 32);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 19: /* mfcr */
            p->cpu.gpr[RT] = p->cpu.cr;
            break;
        case 24: { /* slw: rA = rS << rB[26:31] */
            unsigned sh = b & 63u;
            r = (sh & 32u) ? 0u : (s << sh);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 26: /* cntlzw */
            r = count_leading_zeroes(p->cpu.gpr[RS]);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 28: /* and: rA = rS op rB */
            r = s & b;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 32: { /* cmpl */
            unsigned field = (insn >> 23) & 7u;
            unsigned l = (insn >> 21) & 1u;
            if (l) {
                a &= 0xFFFFu;
                b &= 0xFFFFu;
            }
            set_cr_compare_u(p, field, a, b);
            break;
        }
        case 40: { /* subf */
            r = b - a;
            if (OE)
                set_ov(p, sub_overflow((int32_t)b, (int32_t)a, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 60: /* andc: rA = rS op rB */
            r = s & ~b;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 75: /* mulhw */
            r = (uint32_t)(((int64_t)(int32_t)a * (int32_t)b) >> 32);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 104: { /* neg */
            r = 0u - a;
            if (OE)
                set_ov(p, a == 0x80000000u);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 124: /* nor: rA = rS op rB */
            r = ~(s | b);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 136: { /* subfe */
            unsigned ca;
            r = sub_carry(b, a, get_ca(p), &ca);
            set_ca(p, ca);
            if (OE)
                set_ov(p, sub_overflow((int32_t)b, (int32_t)a, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 138: { /* adde */
            unsigned ca;
            r = add_carry(a, b, get_ca(p), &ca);
            set_ca(p, ca);
            if (OE)
                set_ov(p, add_overflow((int32_t)a, (int32_t)b, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 144: { /* mtcrf */
            unsigned crm = (insn >> 12) & 0xFFu;
            unsigned i;
            for (i = 0; i < 8; i++) {
                if (crm & (0x80u >> i))
                    cr_set(p, i, (p->cpu.gpr[RS] >> (28 - i * 4)) & 0xFu);
            }
            break;
        }
        case 200: { /* subfze: XER[CA] is the carry out */
            unsigned ca;
            r = add_carry(~a, 0u, get_ca(p), &ca);
            set_ca(p, ca);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 202: { /* addze: XER[CA] is the carry out */
            unsigned ca;
            r = add_carry(a, 0u, get_ca(p), &ca);
            set_ca(p, ca);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 232: { /* subfme: XER[CA] is the carry out */
            unsigned ca;
            r = add_carry(~a, 0xFFFFFFFFu, get_ca(p), &ca);
            set_ca(p, ca);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 234: { /* addme: XER[CA] is the carry out */
            unsigned ca;
            r = add_carry(a, 0xFFFFFFFFu, get_ca(p), &ca);
            set_ca(p, ca);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 235: { /* mullw */
            int64_t prod = (int64_t)(int32_t)a * (int32_t)b;
            r = (uint32_t)prod;
            if (OE)
                set_ov(p, prod < INT32_MIN || prod > INT32_MAX);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 266: { /* add */
            r = a + b;
            if (OE)
                set_ov(p, add_overflow((int32_t)a, (int32_t)b, (int32_t)r));
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 284: /* eqv: rA = rS op rB */
            r = ~(s ^ b);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 316: /* xor: rA = rS op rB */
            r = s ^ b;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 339: { /* mfspr */
            uint32_t spr = ((insn >> 16) & 0x1Fu) |
                           ((insn >> 6) & 0x3E0u);
            p->cpu.gpr[RT] = spr_get(p, spr);
            break;
        }
        case 371: { /* mftb (TBL 268, TBU 269) */
            uint32_t tbr = ((insn >> 16) & 0x1Fu) | ((insn >> 6) & 0x3E0u);
            /* real_hw: the time base runs at QRX_PPC_TB_HZ of host time */
            uint64_t tb = p->real_hw ? qrx_ppc_host_tb() : 0u;
            p->cpu.gpr[RT] = tbr == 269u ? (uint32_t)(tb >> 32) : (uint32_t)tb;
            break;
        }
        case 412: /* orc: rA = rS op rB */
            r = s | ~b;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 444: /* or: rA = rS op rB */
            r = s | b;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 459: { /* divwu */
            if (b == 0 && !p->real_hw)
                return fail_at(p, QRX_PPC_FAULT, pc0);
            r = b ? a / b : 0u;
            p->cpu.gpr[RT] = r;
            if (OE)
                set_ov(p, 0);
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 467: { /* mtspr */
            uint32_t spr = ((insn >> 16) & 0x1Fu) |
                           ((insn >> 6) & 0x3E0u);
            spr_set(p, spr, p->cpu.gpr[RS]);
            break;
        }
        case 476: /* nand: rA = rS op rB */
            r = ~(s & b);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 491: { /* divw */
            int32_t sa = (int32_t)a;
            int32_t sb = (int32_t)b;
            int ov = 0;

            if (sb == 0 && !p->real_hw)
                return fail_at(p, QRX_PPC_FAULT, pc0);
            if (sb == 0) {
                r = 0u;
                ov = 1;
            } else if (sa == INT32_MIN && sb == -1) {
                r = (uint32_t)INT32_MIN;
                ov = 1;
            } else {
                r = (uint32_t)(sa / sb);
            }
            if (OE)
                set_ov(p, ov);
            p->cpu.gpr[RT] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 536: { /* srw */
            unsigned sh = b & 63u;
            r = (sh & 32u) ? 0u : (s >> sh);
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 598: /* sync */
        case 854: /* eieio */
        case 54:  /* dcbst */
        case 86:  /* dcbf */
        case 246: /* dcbtst */
        case 278: /* dcbt */
        case 470: /* dcbi */
        case 758: /* dcba */
        case 982: /* icbi */
        case 306: /* tlbie */
        case 566: /* tlbsync */
            break;      /* no caches or TLB to keep */
        case 6: case 38: case 7: case 39: case 71: case 103: case 359:   /* AltiVec loads */
        case 135: case 167: case 199: case 231: case 487:              /* and stores */
            if (vec_ldst(p, insn, xo, pc0) != QRX_PPC_OK)
                return p->status;
            break;
        case 342: /* dst (AltiVec stream hint) */
        case 374: /* dstst */
        case 822: /* dss */
            break;
        default: {
            qrx_ppc_status_t xs = x_form_ext(p, insn, xo, pc0);
            if (xs != QRX_PPC_OK)
                return xs;
            break;
        }
        case 792: { /* sraw: CA = negative and 1-bits shifted out */
            unsigned sh = b & 63u;
            if (sh & 32u) {
                r = (uint32_t)((int32_t)s >> 31);
                set_ca(p, s >> 31);
            } else {
                r = sh ? (uint32_t)((int32_t)s >> sh) : s;
                set_ca(p, sh && (s & 0x80000000u) && (s & ((1u << sh) - 1u)));
            }
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 824: { /* srawi */
            unsigned sh = SH;
            int32_t sa = (int32_t)s;
            r = sh ? (uint32_t)(sa >> sh) : s;
            set_ca(p, sh && sa < 0 && (s & ((1u << sh) - 1u)));
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        case 922: /* extsh */
            r = (uint32_t)(int32_t)(int16_t)s;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        case 954: /* extsb */
            r = (uint32_t)(int32_t)(int8_t)s;
            p->cpu.gpr[RA] = r;
            if (RC)
                set_cr0_result(p, r);
            break;
        }
        break;
    }
    /* Floating-point arithmetic (A-form).  Single-precision variants use
     * the same XO values in this reference core and are currently evaluated
     * in double precision. */
    case 59: {
        /* Single-precision A-form; real_hw rounds to single, the strict
         * reference mode keeps the historical double-precision result. */
        qrx_ppc_status_t fs;
        if (!p->real_hw) {
            unsigned xo = (insn >> 1) & 0x1Fu;
            unsigned frt = RT;
            uint64_t ua = p->cpu.fpr[RA];
            uint64_t ub = p->cpu.fpr[RB];
            uint64_t result;
            switch (xo) {
            case 18: result = qrx_fp_div(p, ua, ub); break;
            case 20: result = qrx_fp_add(p, ua, ub, 1); break;
            case 21: result = qrx_fp_add(p, ua, ub, 0); break;
            case 23: /* fsel: select on the sign bit of FRC */
                result = (p->cpu.fpr[(insn >> 6) & 0x1Fu] & 0x8000000000000000ull) ? ub : ua;
                break;
            case 25: result = qrx_fp_mul(p, ua, ub); break;
            default:
                return fail_at(p, QRX_PPC_ILLEGAL, pc0);
            }
            p->cpu.fpr[frt] = result;
            qrx_fp_class(p, result);
            break;
        }
        fs = fp_aform(p, insn, 1, pc0);
        if (fs != QRX_PPC_OK)
            return fs;
        break;
    }
    /* Floating-point X-form */
    case 63: {
        unsigned xo = (insn >> 1) & 0x3FFu;
        unsigned frt = RT;
        unsigned fra = RA;
        unsigned frb = RB;
        uint64_t ua = p->cpu.fpr[fra];
        uint64_t ub = p->cpu.fpr[frb];

        if ((xo & 0x1Fu) >= 18u) {
            qrx_ppc_status_t fs = fp_aform(p, insn, 0, pc0);
            if (fs != QRX_PPC_OK)
                return fs;
            break;
        }
        switch (xo) {
        case 0: /* fcmpu */
            qrx_fp_compare(p, (insn >> 23) & 7u, ua, ub, 0);
            break;
        case 32: /* fcmpo */
            qrx_fp_compare(p, (insn >> 23) & 7u, ua, ub, 1);
            break;
        case 12: /* frsp */
            p->cpu.fpr[frt] = qrx_fp_frsp(p, ub);
            break;
        case 14: /* fctiw */
            p->cpu.fpr[frt] = qrx_fp_fctiw(p, ub, 0);
            break;
        case 15: /* fctiwz */
            p->cpu.fpr[frt] = qrx_fp_fctiw(p, ub, 1);
            break;
        case 40: /* fneg */
            p->cpu.fpr[frt] = ub ^ 0x8000000000000000ull;
            qrx_fp_class(p, p->cpu.fpr[frt]);
            break;
        case 72: /* fmr */
            p->cpu.fpr[frt] = ub;
            qrx_fp_class(p, p->cpu.fpr[frt]);
            break;
        case 136: /* fnabs */
            p->cpu.fpr[frt] = ub | 0x8000000000000000ull;
            qrx_fp_class(p, p->cpu.fpr[frt]);
            break;
        case 264: /* fabs */
            p->cpu.fpr[frt] = ub & ~0x8000000000000000ull;
            qrx_fp_class(p, p->cpu.fpr[frt]);
            break;
        case 583: /* mffs */
            p->cpu.fpr[frt] = p->cpu.fpscr;
            break;
        case 711: /* mtfsf; FM selects 4-bit FPSCR fields */
            qrx_fp_mtfsf(p, p->cpu.fpr[frb], (insn >> 17) & 0xFFu);
            break;
        case 38: /* mtfsb1 */
            p->cpu.fpscr |= 0x80000000u >> frt;
            break;
        case 70: /* mtfsb0 */
            p->cpu.fpscr &= ~(0x80000000u >> frt);
            break;
        case 134: { /* mtfsfi */
            unsigned field = (insn >> 23) & 7u, sh = 28u - field * 4u;
            p->cpu.fpscr = (p->cpu.fpscr & ~(0xFu << sh)) |
                           (((insn >> 12) & 0xFu) << sh);
            break;
        }
        case 64: { /* mcrfs: copy a field, clear its exception bits */
            unsigned d = (insn >> 23) & 7u, sfield = (insn >> 18) & 7u;
            unsigned sh = 28u - sfield * 4u;
            cr_set(p, d, (p->cpu.fpscr >> sh) & 0xFu);
            p->cpu.fpscr &= ~((0xFu << sh) & 0x9FF80700u);
            break;
        }
        default:
            return fail_at(p, QRX_PPC_ILLEGAL, pc0);
        }
        if (p->real_hw && (insn & 1u))
            cr_set(p, 1, p->cpu.fpscr >> 28);
        break;
    }

    default:
        return fail_at(p, QRX_PPC_ILLEGAL, pc0);
    }

    p->status = QRX_PPC_OK;
    return QRX_PPC_OK;
}

void qrx_ppc_init(qrx_ppc_t *p, uint8_t *mem, uint32_t size)
{
    memset(p, 0, sizeof(*p));
    p->mem.data = mem;
    p->mem.size = size;
    p->status = QRX_PPC_OK;
}

#ifdef QRX_PPC_DEBUG
struct qrx_ppc_ring_ent { uint32_t pc, r[32]; };
static struct qrx_ppc_ring_ent qrx_ppc_ring[1u << 20];
static uint32_t qrx_ppc_ring_pos;
#include <string.h>
void qrx_ppc_dump_ring(unsigned n)
{
    unsigned i;
    if (n > (1u << 20))
        n = 1u << 20;
    for (i = n; i > 0; i--) {
        struct qrx_ppc_ring_ent *e = &qrx_ppc_ring[(qrx_ppc_ring_pos - i) & 0xFFFFFu];
        fprintf(stderr, "RING %08x r3=%08x r4=%08x r5=%08x r6=%08x r9=%08x r10=%08x r26=%08x r27=%08x r28=%08x r29=%08x r30=%08x r31=%08x\n",
                e->pc, e->r[3], e->r[4], e->r[5], e->r[6], e->r[9], e->r[10], e->r[26], e->r[27], e->r[28], e->r[29], e->r[30], e->r[31]);
    }
}
#endif

int64_t qrx_ppc_tb_offset;

uint64_t qrx_ppc_host_tb(void)
{
    static uint64_t last;
    struct timeval tv;
    uint64_t t;
    gettimeofday(&tv, NULL);
    t = ((uint64_t)tv.tv_sec * 1000000u + (uint64_t)tv.tv_usec) * (QRX_PPC_TB_HZ / 1000000u) +
        (uint64_t)qrx_ppc_tb_offset;
    if (t <= last)
        t = last + 1;   /* never backwards, never the same twice */
    last = t;
    return t;
}

qrx_ppc_status_t qrx_ppc_run(qrx_ppc_t *p, uint32_t max_insns)
{
    qrx_ppc_status_t status = QRX_PPC_OK;

    p->insns = 0;
    while (p->insns < max_insns) {
        if (p->cpu.pc == 0) {
            p->status = QRX_PPC_HALT;
            return QRX_PPC_HALT;
        }
#ifdef QRX_PPC_DEBUG   /* the last instructions, for qrx_ppc_dump_ring() */
        qrx_ppc_ring[qrx_ppc_ring_pos & 0xFFFFFu].pc = p->cpu.pc;
        memcpy(qrx_ppc_ring[qrx_ppc_ring_pos & 0xFFFFFu].r, p->cpu.gpr, sizeof(p->cpu.gpr));
        qrx_ppc_ring_pos++;
#endif
#ifdef QRX_PPC_DEBUG   /* QRX_DBG_PC=hex: registers each time pc reaches it */
        { static uint32_t dbg_pc = 1; static int dbg_n;
          if (dbg_pc == 1) { const char *e = getenv("QRX_DBG_PC"); dbg_pc = e ? (uint32_t)strtoul(e, 0, 16) : 0; }
          if (dbg_pc && p->cpu.pc == dbg_pc && dbg_n++ < 40)
              fprintf(stderr, "DBG pc %08x r1 %08x r3 %08x r4 %08x r5 %08x r6 %08x lr %08x\n", p->cpu.pc,
                      p->cpu.gpr[1], p->cpu.gpr[3], p->cpu.gpr[4], p->cpu.gpr[5], p->cpu.gpr[6], p->cpu.lr); }
#endif
        status = qrx_ppc_step(p);
        p->insns++;
        if (status != QRX_PPC_OK) {
            p->tb += p->insns;
            return status;
        }
    }
    p->tb += p->insns;
    p->status = QRX_PPC_OK;
    return QRX_PPC_OK;
}
