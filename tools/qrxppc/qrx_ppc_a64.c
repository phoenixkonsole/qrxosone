/*
 * QRXPPC JIT for AArch64 hosts: PPC32 basic blocks -> AArch64 code (see qrx_ppc_a64.h).
 *
 * A block is  uint32_t block(qrx_ppc_t *p, uint8_t *mem, uint32_t size, uint32_t floor)
 * and returns how many PPC instructions it ran; it leaves the next pc in p->cpu.pc.
 * Registers of the generated code: X0 p, X1 guest memory, W2 its size, W3 the lowest address
 * the access policy allows without asking (0: all), W9-W17 scratch. PPC registers stay in
 * qrx_ppc_t; each instruction loads what it reads and stores what it writes. Only caller-saved
 * registers are used, so a block has no prologue and no stack.
 *
 * Guest memory: an access at ea runs when floor <= ea and ea + size <= mem.size; otherwise the
 * block ends before that instruction and the interpreter runs it (and faults, or asks the
 * policy). Big-endian PPC data on a little-endian host: REV/REV16.
 *
 * Translated (anything else ends the block before it, and the interpreter runs it):
 *   addi addis addic addic. subfic mulli, andi. andis. ori oris xori xoris,
 *   add subf neg and andc or orc xor nor nand eqv extsb extsh cntlzw slw srw srawi, the carry
 *   forms addc adde addze addme subfc subfe subfze subfme (OE=0), mullw mulhw mulhwu, divw divwu
 *   (a zero divisor or INT_MIN/-1 leaves for the interpreter), rlwinm rlwimi rlwnm (all with Rc),
 *   cmp cmpi cmpl cmpli (L=0), mfcr mtcrf, mfspr/mtspr of LR CTR XER,
 *   lbz lhz lha lwz stb sth stw and their indexed and update forms, b bc bclr bcctr (+l),
 *   sync isync eieio dcbt dcbtst dcbf dcbst.
 */
#include "qrx_ppc_a64.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__aarch64__) || defined(__arm64__)
#include <sys/mman.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#endif

#define ARENA (32u << 20)
#define HASH_BITS 16
#define MAX_BLOCK 64
#define NO_PC 0xFFFFFFFFu

#define GPR(n) ((uint32_t)(offsetof(qrx_ppc_t, cpu.gpr) + 4u * (n)))
#define OFF_PC ((uint32_t)offsetof(qrx_ppc_t, cpu.pc))
#define OFF_LR ((uint32_t)offsetof(qrx_ppc_t, cpu.lr))
#define OFF_CTR ((uint32_t)offsetof(qrx_ppc_t, cpu.ctr))
#define OFF_CR ((uint32_t)offsetof(qrx_ppc_t, cpu.cr))
#define OFF_XER ((uint32_t)offsetof(qrx_ppc_t, cpu.xer))

typedef uint32_t (*block_fn)(qrx_ppc_t *, uint8_t *, uint32_t, uint32_t);

typedef struct {
    uint32_t pc;
    uint32_t n;          /* 0: not translated, the interpreter runs it */
    uint32_t off;
} entry_t;

struct qrx_a64 {
    uint8_t *code;
    uint32_t used;
    uint8_t *mem;        /* the guest memory the translations are for */
    uint32_t size, floor;
    entry_t hash[1u << HASH_BITS];
    qrx_a64_stats_t st;
};

/* ------------------------------------------------------------------ emitter */

typedef struct {
    uint32_t *buf;
    uint32_t n, cap;
    int fail;
    struct { uint32_t at; uint32_t k; uint32_t pc; } exits[MAX_BLOCK * 3];
    unsigned nexits;
} em_t;

static void E(em_t *e, uint32_t w)
{
    if (e->n >= e->cap) {
        e->fail = 1;
        return;
    }
    e->buf[e->n++] = w;
}

/* Wd = value */
static void mov32(em_t *e, unsigned rd, uint32_t v)
{
    E(e, 0x52800000u | (v & 0xFFFFu) << 5 | rd);              /* movz wd,#lo */
    if (v >> 16)
        E(e, 0x72A00000u | (v >> 16) << 5 | rd);              /* movk wd,#hi,lsl 16 */
}
static void ldrw(em_t *e, unsigned rt, uint32_t off) { E(e, 0xB9400000u | (off / 4u) << 10 | 0u << 5 | rt); }
static void strw(em_t *e, unsigned rt, uint32_t off) { E(e, 0xB9000000u | (off / 4u) << 10 | 0u << 5 | rt); }
static void ldgpr(em_t *e, unsigned rt, unsigned g) { ldrw(e, rt, GPR(g)); }
static void stgpr(em_t *e, unsigned rt, unsigned g) { strw(e, rt, GPR(g)); }
#define R3(op, d, n, m) E(e, (op) | (uint32_t)(m) << 16 | (uint32_t)(n) << 5 | (uint32_t)(d))
enum { ADD = 0x0B000000u, SUB = 0x4B000000u, AND = 0x0A000000u, ORR = 0x2A000000u, EOR = 0x4A000000u,
       BIC = 0x0A200000u, ORN = 0x2A200000u, EON = 0x4A200000u, ADDX = 0x8B000000u,
       SDIV = 0x1AC00C00u, UDIV = 0x1AC00800u, LSLVX = 0x9AC02000u, LSRVX = 0x9AC02400u, RORV = 0x1AC02C00u,
       MUL = 0x1B007C00u, SMULL = 0x9B207C00u, UMULL = 0x9BA07C00u };
enum { C_EQ = 0, C_NE = 1, C_HS = 2, C_LO = 3, C_HI = 8, C_LS = 9, C_GE = 10, C_LT = 11, C_GT = 12, C_LE = 13 };
#define WZR 31u
static void cmpw(em_t *e, unsigned n, unsigned m) { E(e, 0x6B00001Fu | m << 16 | n << 5); }
static void cmpwi(em_t *e, unsigned n, unsigned imm) { E(e, 0x7100001Fu | (imm & 0xFFFu) << 10 | n << 5); }
static void cset(em_t *e, unsigned rd, unsigned cond) { E(e, 0x1A9F07E0u | (cond ^ 1u) << 12 | rd); }
static void lsrw(em_t *e, unsigned rd, unsigned rn, unsigned s) { E(e, 0x53000000u | s << 16 | 31u << 10 | rn << 5 | rd); }
static void lslw(em_t *e, unsigned rd, unsigned rn, unsigned s)
{
    if (!s)
        R3(ORR, rd, WZR, rn);
    else
        E(e, 0x53000000u | ((32u - s) & 31u) << 16 | (31u - s) << 10 | rn << 5 | rd);
}
static void asrw(em_t *e, unsigned rd, unsigned rn, unsigned s) { E(e, 0x13000000u | s << 16 | 31u << 10 | rn << 5 | rd); }
static void lsrx32(em_t *e, unsigned rd, unsigned rn) { E(e, 0xD360FC00u | rn << 5 | rd); }   /* lsr xd,xn,#32 */
static void rorw(em_t *e, unsigned rd, unsigned rn, unsigned r) { E(e, 0x13800000u | rn << 16 | (r & 31u) << 10 | rn << 5 | rd); }
static void revw(em_t *e, unsigned rd, unsigned rn) { E(e, 0x5AC00800u | rn << 5 | rd); }
static void rev16w(em_t *e, unsigned rd, unsigned rn) { E(e, 0x5AC00400u | rn << 5 | rd); }
static void sxthw(em_t *e, unsigned rd, unsigned rn) { E(e, 0x13003C00u | rn << 5 | rd); }
static void sxtbw(em_t *e, unsigned rd, unsigned rn) { E(e, 0x13001C00u | rn << 5 | rd); }
static void clzw(em_t *e, unsigned rd, unsigned rn) { E(e, 0x5AC01000u | rn << 5 | rd); }
static void ubfxw(em_t *e, unsigned rd, unsigned rn, unsigned lsb, unsigned width)
{
    E(e, 0x53000000u | lsb << 16 | (lsb + width - 1u) << 10 | rn << 5 | rd);
}
static void bfiw(em_t *e, unsigned rd, unsigned rn, unsigned lsb, unsigned width)
{
    E(e, 0x33000000u | ((32u - lsb) & 31u) << 16 | (width - 1u) << 10 | rn << 5 | rd);
}
static void orr_lsl(em_t *e, unsigned rd, unsigned rn, unsigned rm, unsigned s)
{
    E(e, ORR | rm << 16 | (s & 63u) << 10 | rn << 5 | rd);
}
static void addwi(em_t *e, unsigned rd, unsigned rn, uint32_t imm)  /* imm < 4096 */
{
    E(e, 0x11000000u | (imm & 0xFFFu) << 10 | rn << 5 | rd);
}
static void addxi(em_t *e, unsigned rd, unsigned rn, uint32_t imm) { E(e, 0x91000000u | (imm & 0xFFFu) << 10 | rn << 5 | rd); }
static void cmpx(em_t *e, unsigned n, unsigned m) { E(e, 0xEB00001Fu | m << 16 | n << 5); }
static void csel(em_t *e, unsigned rd, unsigned rn, unsigned rm, unsigned cond)
{
    E(e, 0x1A800000u | rm << 16 | cond << 12 | rn << 5 | rd);
}

/* leave the block before instruction k (at pc) when cond holds: the stub comes after the block */
static void exit_if(em_t *e, unsigned cond, uint32_t k, uint32_t pc)
{
    if (e->nexits >= sizeof(e->exits) / sizeof(e->exits[0])) {
        e->fail = 1;
        return;
    }
    e->exits[e->nexits].at = e->n;
    e->exits[e->nexits].k = k;
    e->exits[e->nexits].pc = pc;
    e->nexits++;
    E(e, 0x54000000u | cond);                                 /* b.cond, patched */
}

/* the end: p->cpu.pc = pc (in W9 or a constant), return k */
static void finish_reg(em_t *e, unsigned rpc, uint32_t k)
{
    strw(e, rpc, OFF_PC);
    mov32(e, 0, k);
    E(e, 0xD65F03C0u);                                        /* ret */
}
static void finish(em_t *e, uint32_t pc, uint32_t k)
{
    mov32(e, 9, pc);
    finish_reg(e, 9, k);
}

/* CR field f = nibble in W13 (SO already in it) */
static void set_crf(em_t *e, unsigned f)
{
    ldrw(e, 14, OFF_CR);
    bfiw(e, 14, 13, 28u - 4u * f, 4);
    strw(e, 14, OFF_CR);
}
/* W13 = SO of XER (bit 0 of the nibble) */
static void so_bit(em_t *e)
{
    ldrw(e, 13, OFF_XER);
    lsrw(e, 13, 13, 31);
}
/* the nibble after a compare (flags set): lt gt eq so */
static void cmp_nibble(em_t *e, int is_signed)
{
    so_bit(e);
    cset(e, 15, is_signed ? C_LT : C_LO);
    orr_lsl(e, 13, 13, 15, 3);
    cset(e, 15, is_signed ? C_GT : C_HI);
    orr_lsl(e, 13, 13, 15, 2);
    cset(e, 15, C_EQ);
    orr_lsl(e, 13, 13, 15, 1);
}
/* CR0 from the result in register r */
static void cr0(em_t *e, unsigned r)
{
    cmpwi(e, r, 0);
    cmp_nibble(e, 1);
    set_crf(e, 0);
}
/* XER[CA] = bit 0 of W reg c */
static void set_ca(em_t *e, unsigned c)
{
    ldrw(e, 14, OFF_XER);
    bfiw(e, 14, c, 29, 1);
    strw(e, 14, OFF_XER);
}

static uint32_t mask_mb_me(unsigned mb, unsigned me)
{
    uint32_t m = 0;
    unsigned b;
    for (b = 0; b < 32; b++)
        if (mb <= me ? (b >= mb && b <= me) : (b >= mb || b <= me))
            m |= 1u << (31 - b);
    return m;
}

/* W10 = effective address: (ra|0) + d or (ra|0) + rb; then the bounds check (size bytes) */
static void ea_check(em_t *e, unsigned ra, int disp, int indexed, unsigned rb, unsigned size, uint32_t k,
                     uint32_t pc)
{
    if (indexed) {
        ldgpr(e, 11, rb);
        if (ra) {
            ldgpr(e, 10, ra);
            R3(ADD, 10, 10, 11);
        } else {
            R3(ORR, 10, WZR, 11);
        }
    } else {
        mov32(e, 11, (uint32_t)disp);
        if (ra) {
            ldgpr(e, 10, ra);
            R3(ADD, 10, 10, 11);
        } else {
            R3(ORR, 10, WZR, 11);
        }
    }
    cmpw(e, 10, 3);
    exit_if(e, C_LO, k, pc);                                  /* below the floor */
    addxi(e, 11, 10, size);                                   /* x10 is zero-extended */
    cmpx(e, 11, 2);
    exit_if(e, C_HI, k, pc);                                  /* past the end */
}

/* ------------------------------------------------------------------ compiler */

/* one instruction; 1 translated (and the block goes on), 0 not translatable, 2 a branch that
 * ended the block (its code returns) */
static int translate(em_t *e, uint32_t insn, uint32_t pc, uint32_t k, int mem_ok)
{
    unsigned op = insn >> 26, rt = (insn >> 21) & 31u, ra = (insn >> 16) & 31u, rb = (insn >> 11) & 31u;
    unsigned rc = insn & 1u;
    int32_t simm = (int16_t)(insn & 0xFFFFu);
    uint32_t uimm = insn & 0xFFFFu;

    switch (op) {
    case 14: case 15:                                         /* addi addis */
        mov32(e, 11, op == 14 ? (uint32_t)simm : uimm << 16);
        if (ra) {
            ldgpr(e, 10, ra);
            R3(ADD, 11, 10, 11);
        }
        stgpr(e, 11, rt);
        return 1;
    case 12: case 13:                                         /* addic(.) */
        ldgpr(e, 10, ra);
        mov32(e, 11, (uint32_t)simm);
        E(e, 0x2B000000u | 11u << 16 | 10u << 5 | 12u);       /* adds w12,w10,w11 */
        cset(e, 15, C_HS);
        stgpr(e, 12, rt);
        set_ca(e, 15);
        if (op == 13)
            cr0(e, 12);
        return 1;
    case 8:                                                   /* subfic: simm - ra */
        ldgpr(e, 10, ra);
        mov32(e, 11, (uint32_t)simm);
        E(e, 0x6B000000u | 10u << 16 | 11u << 5 | 12u);       /* subs w12,w11,w10 */
        cset(e, 15, C_HS);
        stgpr(e, 12, rt);
        set_ca(e, 15);
        return 1;
    case 7:                                                   /* mulli */
        ldgpr(e, 10, ra);
        mov32(e, 11, (uint32_t)simm);
        R3(MUL, 12, 10, 11);
        stgpr(e, 12, rt);
        return 1;
    case 24: case 25: case 26: case 27: case 28: case 29: {   /* ori oris xori xoris andi. andis. */
        uint32_t v = (op & 1) ? uimm << 16 : uimm;
        ldgpr(e, 10, rt);
        mov32(e, 11, v);
        if (op <= 25) R3(ORR, 12, 10, 11);
        else if (op <= 27) R3(EOR, 12, 10, 11);
        else R3(AND, 12, 10, 11);
        stgpr(e, 12, ra);
        if (op >= 28)
            cr0(e, 12);
        return 1;
    }
    case 10: case 11:                                         /* cmpli cmpi */
        if (insn & (1u << 21))
            return 0;                                         /* L=1: the interpreter */
        ldgpr(e, 10, ra);
        mov32(e, 11, op == 11 ? (uint32_t)simm : uimm);
        cmpw(e, 10, 11);
        cmp_nibble(e, op == 11);
        set_crf(e, rt >> 2);
        return 1;
    case 20: case 21: case 23: {                              /* rlwimi rlwinm rlwnm */
        unsigned sh = rb, mb = (insn >> 6) & 31u, me = (insn >> 1) & 31u;
        uint32_t m = mask_mb_me(mb, me);
        ldgpr(e, 10, rt);                                     /* rS */
        if (op == 23) {
            ldgpr(e, 11, rb);
            R3(SUB, 11, WZR, 11);                             /* rotl n = rotr (32 - n) */
            R3(RORV, 12, 10, 11);
        } else {
            rorw(e, 12, 10, (32u - sh) & 31u);
        }
        mov32(e, 11, m);
        R3(AND, 12, 12, 11);
        if (op == 20) {
            ldgpr(e, 10, ra);
            R3(BIC, 10, 10, 11);
            R3(ORR, 12, 12, 10);
        }
        stgpr(e, 12, ra);
        if (rc)
            cr0(e, 12);
        return 1;
    }
    case 18: {                                                /* b ba bl bla */
        int32_t d = (int32_t)(insn & 0x03FFFFFCu);
        uint32_t t;
        if (d & 0x02000000)
            d |= (int32_t)0xFC000000u;
        t = (insn & 2u) ? (uint32_t)d : pc + (uint32_t)d;
        if (insn & 1u) {
            mov32(e, 9, pc + 4u);
            strw(e, 9, OFF_LR);
        }
        finish(e, t, k + 1u);
        return 2;
    }
    case 16: case 19: {                                       /* bc, bclr, bcctr */
        unsigned bo = rt, bi = ra, xo = (insn >> 1) & 0x3FFu;
        if (op == 19) {
            if (xo == 150) return 1;                          /* isync */
            if (xo != 16 && xo != 528)
                return 0;
            ldrw(e, 12, xo == 16 ? OFF_LR : OFF_CTR);         /* the target, before LK changes LR */
        } else {
            int32_t d = (int32_t)(insn & 0xFFFCu);
            if (d & 0x8000)
                d |= (int32_t)0xFFFF0000u;
            mov32(e, 12, (insn & 2u) ? (uint32_t)d : pc + (uint32_t)d);
        }
        if (insn & 1u) {
            mov32(e, 9, pc + 4u);
            strw(e, 9, OFF_LR);
        }
        if ((bo & 0x14u) == 0x14u) {
            finish_reg(e, 12, k + 1u);
            return 2;
        }
        mov32(e, 16, 1);                                      /* w16: taken */
        if (!(bo & 4u)) {
            ldrw(e, 15, OFF_CTR);
            E(e, 0x51000400u | 15u << 5 | 15u);               /* sub w15,w15,#1 */
            strw(e, 15, OFF_CTR);
            cmpwi(e, 15, 0);
            cset(e, 15, (bo & 2u) ? C_EQ : C_NE);
            R3(AND, 16, 16, 15);
        }
        if (!(bo & 0x10u)) {
            ldrw(e, 15, OFF_CR);
            ubfxw(e, 15, 15, 31u - bi, 1);
            if (!(bo & 8u))
                E(e, 0x52000000u | 15u << 5 | 15u);           /* eor w15,w15,#1 */
            R3(AND, 16, 16, 15);
        }
        mov32(e, 13, pc + 4u);
        cmpwi(e, 16, 0);
        csel(e, 9, 12, 13, C_NE);
        finish_reg(e, 9, k + 1u);
        return 2;
    }
    case 32: case 33: case 34: case 35: case 40: case 41: case 42: case 43:     /* loads */
    case 36: case 37: case 38: case 39: case 44: case 45: {                     /* stores */
        unsigned base = op & ~1u, upd = op & 1u, size;
        int store = (base == 36 || base == 38 || base == 44);
        if (!mem_ok || (upd && (ra == 0 || (!store && ra == rt))))
            return 0;
        size = (base == 32 || base == 36) ? 4u : (base == 34 || base == 38) ? 1u : 2u;
        ea_check(e, ra, simm, 0, 0, size, k, pc);
        goto access;
    access:
        if (store) {
            ldgpr(e, 12, rt);
            if (size == 4) { revw(e, 12, 12); E(e, 0xB8206800u | 10u << 16 | 1u << 5 | 12u); }       /* str w12,[x1,x10] */
            else if (size == 2) { rev16w(e, 12, 12); E(e, 0x78206800u | 10u << 16 | 1u << 5 | 12u); }
            else E(e, 0x38206800u | 10u << 16 | 1u << 5 | 12u);
        } else {
            if (size == 4) { E(e, 0xB8606800u | 10u << 16 | 1u << 5 | 12u); revw(e, 12, 12); }
            else if (size == 2) {
                E(e, 0x78606800u | 10u << 16 | 1u << 5 | 12u);
                rev16w(e, 12, 12);
                if (base == 42) sxthw(e, 12, 12);              /* lha */
            } else E(e, 0x38606800u | 10u << 16 | 1u << 5 | 12u);
            stgpr(e, 12, rt);
        }
        if (upd)
            stgpr(e, 10, ra);
        return 1;
    }
    case 31: {
        unsigned xo = (insn >> 1) & 0x3FFu;
        switch (xo) {
        /* indexed loads/stores (+update) */
        case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375:
        case 151: case 183: case 215: case 247: case 407: case 439: {
            unsigned upd = (xo >> 5) & 1u, size;
            int store = xo == 151 || xo == 183 || xo == 215 || xo == 247 || xo == 407 || xo == 439;
            unsigned kind = xo & ~32u;                         /* 23 lwzx 87 lbzx 279 lhzx 343 lhax ... */
            if (!mem_ok || (upd && (ra == 0 || (!store && ra == rt))))
                return 0;
            size = (kind == 23 || kind == 151) ? 4u : (kind == 87 || kind == 215) ? 1u : 2u;
            ea_check(e, ra, 0, 1, rb, size, k, pc);
            if (store) {
                ldgpr(e, 12, rt);
                if (size == 4) { revw(e, 12, 12); E(e, 0xB8206800u | 10u << 16 | 1u << 5 | 12u); }
                else if (size == 2) { rev16w(e, 12, 12); E(e, 0x78206800u | 10u << 16 | 1u << 5 | 12u); }
                else E(e, 0x38206800u | 10u << 16 | 1u << 5 | 12u);
            } else {
                if (size == 4) { E(e, 0xB8606800u | 10u << 16 | 1u << 5 | 12u); revw(e, 12, 12); }
                else if (size == 2) {
                    E(e, 0x78606800u | 10u << 16 | 1u << 5 | 12u);
                    rev16w(e, 12, 12);
                    if (kind == 343) sxthw(e, 12, 12);
                } else E(e, 0x38606800u | 10u << 16 | 1u << 5 | 12u);
                stgpr(e, 12, rt);
            }
            if (upd)
                stgpr(e, 10, ra);
            return 1;
        }
        case 0: case 32:                                      /* cmp cmpl */
            if (insn & (1u << 21))
                return 0;
            ldgpr(e, 10, ra);
            ldgpr(e, 11, rb);
            cmpw(e, 10, 11);
            cmp_nibble(e, xo == 0);
            set_crf(e, rt >> 2);
            return 1;
        case 266: case 40: case 104: case 235: case 75: case 11: {   /* add subf neg mullw mulhw mulhwu */
            ldgpr(e, 10, ra);
            if (xo != 104) ldgpr(e, 11, rb);
            if (xo == 266) R3(ADD, 12, 10, 11);
            else if (xo == 40) R3(SUB, 12, 11, 10);
            else if (xo == 104) R3(SUB, 12, WZR, 10);
            else if (xo == 235) R3(MUL, 12, 10, 11);
            else { R3(xo == 75 ? SMULL : UMULL, 12, 10, 11); lsrx32(e, 12, 12); }
            stgpr(e, 12, rt);
            if (rc) cr0(e, 12);
            return 1;
        }
        case 491: case 459:                                   /* divw divwu: odd cases leave */
            ldgpr(e, 10, ra);
            ldgpr(e, 11, rb);
            cmpwi(e, 11, 0);
            exit_if(e, C_EQ, k, pc);
            if (xo == 491) {
                E(e, 0x3100057Fu);                            /* cmn w11,#1 */
                cset(e, 15, C_EQ);
                mov32(e, 13, 0x80000000u);
                cmpw(e, 10, 13);
                cset(e, 13, C_EQ);
                R3(AND, 15, 15, 13);
                cmpwi(e, 15, 0);
                exit_if(e, C_NE, k, pc);
            }
            R3(xo == 491 ? SDIV : UDIV, 12, 10, 11);
            stgpr(e, 12, rt);
            if (rc) cr0(e, 12);
            return 1;
        /* carry forms: x = op1 + op2 + cin in 64 bits, CA = bit 32 */
        case 10: case 138: case 202: case 234: case 8: case 136: case 200: case 232: {
            int neg = xo == 8 || xo == 136 || xo == 200 || xo == 232;
            unsigned two = (xo == 10 || xo == 138 || xo == 8 || xo == 136) ? 1u : (xo == 202 || xo == 200) ? 0u : 2u;
            unsigned cin = (xo == 10) ? 0u : (xo == 8) ? 1u : 2u;   /* 2: CA */
            ldgpr(e, 10, ra);
            if (neg) R3(ORN, 10, WZR, 10);
            if (two == 1) ldgpr(e, 11, rb);
            else if (two == 0) R3(ORR, 11, WZR, WZR);
            else mov32(e, 11, 0xFFFFFFFFu);
            R3(ADDX, 12, 10, 11);
            if (cin == 1) addxi(e, 12, 12, 1);
            else if (cin == 2) {
                ldrw(e, 13, OFF_XER);
                ubfxw(e, 13, 13, 29, 1);
                R3(ADDX, 12, 12, 13);
            }
            lsrx32(e, 15, 12);
            stgpr(e, 12, rt);
            set_ca(e, 15);
            if (rc) cr0(e, 12);
            return 1;
        }
        case 28: case 60: case 444: case 412: case 316: case 124: case 476: case 284: {   /* and andc or orc xor nor nand eqv */
            ldgpr(e, 10, rt);
            ldgpr(e, 11, rb);
            switch (xo) {
            case 28: R3(AND, 12, 10, 11); break;
            case 60: R3(BIC, 12, 10, 11); break;
            case 444: R3(ORR, 12, 10, 11); break;
            case 412: R3(ORN, 12, 10, 11); break;
            case 316: R3(EOR, 12, 10, 11); break;
            case 124: R3(ORR, 12, 10, 11); R3(ORN, 12, WZR, 12); break;
            case 476: R3(AND, 12, 10, 11); R3(ORN, 12, WZR, 12); break;
            default: R3(EON, 12, 10, 11); break;
            }
            stgpr(e, 12, ra);
            if (rc) cr0(e, 12);
            return 1;
        }
        case 954: case 922: case 26:                          /* extsb extsh cntlzw */
            ldgpr(e, 10, rt);
            if (xo == 954) sxtbw(e, 12, 10);
            else if (xo == 922) sxthw(e, 12, 10);
            else clzw(e, 12, 10);
            stgpr(e, 12, ra);
            if (rc) cr0(e, 12);
            return 1;
        case 24: case 536:                                    /* slw srw: 6-bit amounts, 64-bit shifts */
            ldgpr(e, 10, rt);
            ldgpr(e, 11, rb);
            E(e, 0x12001400u | 11u << 5 | 11u);               /* and w11,w11,#63 */
            R3(xo == 24 ? LSLVX : LSRVX, 12, 10, 11);
            R3(ORR, 12, WZR, 12);                             /* (the low word) */
            stgpr(e, 12, ra);
            if (rc) cr0(e, 12);
            return 1;
        case 824: {                                           /* srawi */
            unsigned sh = rb;
            ldgpr(e, 10, rt);
            asrw(e, 12, 10, sh);
            if (sh) {
                mov32(e, 11, (1u << sh) - 1u);
                R3(AND, 11, 10, 11);
                cmpwi(e, 11, 0);
                cset(e, 15, C_NE);
                lsrw(e, 11, 10, 31);
                R3(AND, 15, 15, 11);
            } else {
                R3(ORR, 15, WZR, WZR);
            }
            stgpr(e, 12, ra);
            set_ca(e, 15);
            if (rc) cr0(e, 12);
            return 1;
        }
        case 19:                                              /* mfcr */
            ldrw(e, 12, OFF_CR);
            stgpr(e, 12, rt);
            return 1;
        case 144: {                                           /* mtcrf */
            unsigned fxm = (insn >> 12) & 0xFFu, f;
            uint32_t m = 0;
            for (f = 0; f < 8; f++)
                if (fxm & (0x80u >> f))
                    m |= 0xFu << (28 - 4 * f);
            ldgpr(e, 10, rt);
            ldrw(e, 12, OFF_CR);
            mov32(e, 11, m);
            R3(BIC, 12, 12, 11);
            R3(AND, 10, 10, 11);
            R3(ORR, 12, 12, 10);
            strw(e, 12, OFF_CR);
            return 1;
        }
        case 339: case 467: {                                 /* mfspr mtspr: XER LR CTR */
            unsigned spr = ra | rb << 5;
            uint32_t off = spr == 1 ? OFF_XER : spr == 8 ? OFF_LR : spr == 9 ? OFF_CTR : 0;
            if (!off)
                return 0;
            if (xo == 339) { ldrw(e, 12, off); stgpr(e, 12, rt); }
            else { ldgpr(e, 12, rt); strw(e, 12, off); }
            return 1;
        }
        case 598: case 854: case 278: case 246: case 86: case 54:   /* sync eieio dcbt dcbtst dcbf dcbst */
            return 1;
        default:
            return 0;
        }
    }
    default:
        return 0;
    }
}

static void icache_flush(void *a, size_t n)
{
#ifdef __APPLE__
    sys_icache_invalidate(a, n);
#else
    __builtin___clear_cache((char *)a, (char *)a + n);
#endif
}

static void write_enable(int on)
{
#ifdef __APPLE__
    pthread_jit_write_protect_np(on ? 0 : 1);
#else
    (void)on;
#endif
}

qrx_a64_t *qrx_a64_new(void)
{
    qrx_a64_t *j = (qrx_a64_t *)calloc(1, sizeof(*j));
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    if (!j)
        return NULL;
#ifdef __APPLE__
    flags |= MAP_JIT;
#endif
    j->code = (uint8_t *)mmap(NULL, ARENA, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
    if (j->code == MAP_FAILED) {
        free(j);
        return NULL;
    }
    qrx_a64_flush(j);
    j->st.flushes = 0;
    return j;
}

void qrx_a64_flush(qrx_a64_t *j)
{
    unsigned i;
    if (!j)
        return;
    for (i = 0; i < (1u << HASH_BITS); i++)
        j->hash[i].pc = NO_PC;
    j->used = 0;
    j->st.flushes++;
}

void qrx_a64_stats(const qrx_a64_t *j, qrx_a64_stats_t *s)
{
    if (j) *s = j->st; else memset(s, 0, sizeof(*s));
}

static entry_t *slot(qrx_a64_t *j, uint32_t pc)
{
    return &j->hash[(pc >> 2) & ((1u << HASH_BITS) - 1u)];
}

static uint32_t rd_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

void qrx_a64_invalidate(qrx_a64_t *j, uint32_t addr, uint32_t len)
{
    uint32_t a, end;
    if (!j || !len)
        return;
    if (len > (256u << 10)) {
        qrx_a64_flush(j);
        return;
    }
    /* a block starts at most MAX_BLOCK - 1 instructions before the first word it covers */
    end = (addr + len + 3u) & ~3u;
    for (a = (addr & ~3u) - 4u * (MAX_BLOCK - 1u); a != end; a += 4u) {
        entry_t *e = slot(j, a);
        if (e->pc == a && e->n && a + 4u * e->n > addr)
            e->pc = NO_PC;
    }
}

/* translate the block at pc into the arena; its entry, n = 0 when not even the first
 * instruction can be translated */
static entry_t *compile(qrx_a64_t *j, qrx_ppc_t *p, uint32_t pc, int mem_ok)
{
    static uint32_t buf[MAX_BLOCK * 64];
    em_t e;
    entry_t *s = slot(j, pc);
    uint32_t k = 0, a = pc, i;
    int ended = 0;
    memset(&e, 0, sizeof(e));
    e.buf = buf;
    e.cap = sizeof(buf) / sizeof(buf[0]) - 64;
    while (k < MAX_BLOCK && a >= j->floor && a + 4u <= p->mem.size && !e.fail) {
        uint32_t mark = e.n, nx = e.nexits;
        int r = translate(&e, rd_be32(p->mem.data + a), a, k, mem_ok);
        if (r == 0) {
            e.n = mark;
            e.nexits = nx;
            break;
        }
        k++;
        a += 4u;
        if (r == 2) {
            ended = 1;
            break;
        }
    }
    s->pc = pc;
    s->n = 0;
    if (!k || e.fail)
        return s;
    if (!ended)
        finish(&e, a, k);
    for (i = 0; i < e.nexits; i++) {               /* the stubs of the early exits */
        uint32_t at = e.exits[i].at, to = e.n;
        finish(&e, e.exits[i].pc, e.exits[i].k);
        e.buf[at] |= ((to - at) & 0x7FFFFu) << 5;
    }
    if (e.fail || j->used + e.n * 4u > ARENA) {
        qrx_a64_flush(j);                          /* full: start again (the next call translates) */
        s = slot(j, pc);
        s->pc = pc;
        s->n = 0;
        return s;
    }
    write_enable(1);
    memcpy(j->code + j->used, e.buf, e.n * 4u);
    write_enable(0);
    icache_flush(j->code + j->used, e.n * 4u);
    s->off = j->used;
    s->n = k;
    j->used += (e.n * 4u + 15u) & ~15u;
    j->st.blocks++;
    j->st.translated += k;
    return s;
}

qrx_ppc_status_t qrx_ppc_run_a64(qrx_ppc_t *p, qrx_a64_t *j, uint32_t max_insns)
{
    uint32_t floor = p->access ? p->access_floor : 0;
    int mem_ok = !p->access || p->access_floor;
    uint32_t done = 0;
    qrx_ppc_status_t st = QRX_PPC_OK;
    if (!j)
        return qrx_ppc_run(p, max_insns);
    if (j->mem != p->mem.data || j->size != p->mem.size || j->floor != floor) {
        qrx_a64_flush(j);
        j->mem = p->mem.data;
        j->size = p->mem.size;
        j->floor = floor;
    }
    p->status = QRX_PPC_OK;
    while (done < max_insns) {
        uint32_t pc = p->cpu.pc;
        entry_t *s;
        if (pc == 0) {
            st = QRX_PPC_HALT;
            p->status = st;
            break;
        }
        s = slot(j, pc);
        if (s->pc != pc)
            s = compile(j, p, pc, mem_ok);
        if (s->n && done + s->n <= max_insns) {
            uint32_t n = ((block_fn)(void *)(j->code + s->off))(p, p->mem.data, p->mem.size, floor);
            done += n;
            j->st.runs++;
            j->st.jit_insns += n;
            if (n)
                continue;
        }
        {   /* one instruction in the interpreter */
            uint32_t insn = (pc >= floor && pc + 4u <= p->mem.size) ? rd_be32(p->mem.data + pc) : 0;
            qrx_ppc_status_t r;
            uint32_t tb = (uint32_t)p->tb;
            r = qrx_ppc_run(p, 1);
            p->tb = (p->tb & ~0xFFFFFFFFull) | tb;   /* (run counts the time base itself) */
            done += p->insns;
            j->st.interp_insns += p->insns;
            if ((insn >> 26) == 31 && ((insn >> 1) & 0x3FFu) == 982)
                qrx_a64_flush(j);                   /* icbi: code changed */
            if (r != QRX_PPC_OK) {
                st = r;
                break;
            }
        }
    }
    p->insns = done;
    p->tb += done;
    return st;
}

#elif defined(__x86_64__) && !defined(QRX_PPC_NO_X64_JIT)

#include "qrx_ppc_x64.h"   /* the same interface, x86-64 code */

#else   /* neither: the interpreter */

qrx_a64_t *qrx_a64_new(void) { return NULL; }
void qrx_a64_flush(qrx_a64_t *j) { (void)j; }
void qrx_a64_stats(const qrx_a64_t *j, qrx_a64_stats_t *s) { (void)j; memset(s, 0, sizeof(*s)); }
void qrx_a64_invalidate(qrx_a64_t *j, uint32_t addr, uint32_t len) { (void)j; (void)addr; (void)len; }
qrx_ppc_status_t qrx_ppc_run_a64(qrx_ppc_t *p, qrx_a64_t *j, uint32_t max_insns)
{
    (void)j;
    return qrx_ppc_run(p, max_insns);
}

#endif
