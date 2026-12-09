/*
 * QRXPPC JIT for x86-64 hosts: PPC32 basic blocks -> x86-64 code, behind the same interface as
 * the AArch64 JIT (qrx_ppc_a64.h, qrx_a64_*); qrx_ppc_a64.c includes this file on x86-64, so the
 * PowerPC door of the EC64 engine and the host builds use it with no change of their own.
 *
 * A block is  uint32_t block(qrx_ppc_t *p, uint8_t *mem, uint32_t size, uint32_t floor)
 * (SysV: rdi, rsi, edx, ecx) and returns how many PPC instructions it ran; it leaves the next pc
 * in p->cpu.pc. Registers: rdi p, rsi guest memory, rdx its size, r11 the floor (both
 * zero-extended in the prologue); eax, ecx, r8d, r9d, r10d scratch. PPC registers stay in
 * qrx_ppc_t; each instruction loads what it reads and stores what it writes. Only caller-saved
 * registers are used (divw pushes rdx around the divide), so a block needs no frame.
 *
 * Guest memory: an access at ea runs when floor <= ea and ea + size <= mem.size; otherwise the
 * block ends before that instruction and the interpreter runs it (and faults, or asks the access
 * policy). Big-endian PPC data on a little-endian host: bswap / rol 8.
 *
 * Translated: what the AArch64 JIT translates (see qrx_ppc_a64.c), the same instruction set, so
 * test_a64.c checks both against the interpreter.
 */
#include <sys/mman.h>
#include <stdio.h>

#ifndef ARENA
#define ARENA (128u << 20)   /* (test_chain.c builds with a small one: flushes when full) */
#endif
#define HASH_BITS 20
#define MAX_BLOCK 64
#define NO_PC 0xFFFFFFFFu

#define GPR(n) ((uint32_t)(offsetof(qrx_ppc_t, cpu.gpr) + 4u * (n)))
#define OFF_PC ((uint32_t)offsetof(qrx_ppc_t, cpu.pc))
#define OFF_LR ((uint32_t)offsetof(qrx_ppc_t, cpu.lr))
#define OFF_CTR ((uint32_t)offsetof(qrx_ppc_t, cpu.ctr))
#define OFF_CR ((uint32_t)offsetof(qrx_ppc_t, cpu.cr))
#define OFF_XER ((uint32_t)offsetof(qrx_ppc_t, cpu.xer))
#define OFF_LEFT ((uint32_t)offsetof(qrx_ppc_t, jit_left))
#define PROLOGUE 5u          /* mov edx,edx; mov r11d,ecx: chained jumps enter after it */
#define LINK_BITS 16
#define MAX_LINKS (1u << 20)

typedef uint32_t (*block_fn)(qrx_ppc_t *, uint8_t *, uint32_t, uint32_t);

typedef struct {
    uint32_t pc;
    uint32_t n;          /* 0: not translated, the interpreter runs it */
    uint32_t off;
} entry_t;

/* a chained exit waiting for its target to be translated: the rel32 of its jmp */
typedef struct {
    uint32_t pc;         /* the target */
    uint32_t site;       /* arena offset of the rel32 */
    uint32_t next;       /* the next waiting link of the same hash bucket, 0: none (1-based) */
} link_t;

static int no_chain;     /* QRX_PPC_NOCHAIN: every block back to the dispatcher (for comparisons) */

struct qrx_a64 {
    uint8_t *code;
    uint32_t used;
    link_t *links;
    uint32_t nlinks;
    uint32_t link_head[1u << LINK_BITS];
    uint8_t *mem;        /* the guest memory the translations are for */
    uint32_t size, floor;
    entry_t hash[1u << HASH_BITS];
    qrx_a64_stats_t st;
};

/* ------------------------------------------------------------------ emitter */

enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11 };
/* the roles: A first operand / effective address, B second operand, R result, T and C temps */
enum { RA_ = R10, RB_ = R8, RR = R9, RT = RAX, RC_ = RCX };
/* x86 condition codes */
enum { CC_B = 2, CC_AE = 3, CC_E = 4, CC_NE = 5, CC_BE = 6, CC_A = 7, CC_L = 12, CC_GE = 13, CC_LE = 14, CC_G = 15 };

typedef struct {
    uint8_t *buf;
    uint32_t n, cap;
    int fail;
    struct { uint32_t at; uint32_t k; uint32_t pc; } exits[MAX_BLOCK * 3];
    unsigned nexits;
    struct { uint32_t at; uint32_t pc; } chains[8];   /* chained exits: rel32 at, target */
    unsigned nchains;
    const void *hash;    /* the block table and the arena, for the exits to a computed pc */
    const void *code;
} em_t;

static void B(em_t *e, unsigned v)
{
    if (e->n >= e->cap) {
        e->fail = 1;
        return;
    }
    e->buf[e->n++] = (uint8_t)v;
}
static void B32(em_t *e, uint32_t v) { B(e, v); B(e, v >> 8); B(e, v >> 16); B(e, v >> 24); }

/* REX (only when needed, or forced for byte registers sil/dil...) */
static void rex(em_t *e, int w, unsigned r, unsigned x, unsigned b, int force)
{
    unsigned v = 0x40u | (w ? 8u : 0u) | ((r >> 3) & 1u) << 2 | ((x >> 3) & 1u) << 1 | ((b >> 3) & 1u);
    if (v != 0x40u || force)
        B(e, v);
}
/* opcode (1 or 2 bytes, 0x0Fxx), reg, r/m register */
static void op_rr(em_t *e, int w, unsigned opc, unsigned reg, unsigned rm, int force)
{
    rex(e, w, reg, 0, rm, force);
    if (opc > 0xFFu) B(e, opc >> 8);
    B(e, opc & 0xFFu);
    B(e, 0xC0u | (reg & 7u) << 3 | (rm & 7u));
}
/* opcode, reg, [rdi + disp32] */
static void op_rp(em_t *e, int w, unsigned opc, unsigned reg, uint32_t disp)
{
    rex(e, w, reg, 0, RDI, 0);
    if (opc > 0xFFu) B(e, opc >> 8);
    B(e, opc & 0xFFu);
    B(e, 0x80u | (reg & 7u) << 3 | (RDI & 7u));
    B32(e, disp);
}
/* opcode, reg, [rsi + r10] (the guest access) */
static void op_rm_mem(em_t *e, int w, unsigned opc, unsigned reg, int force, int p66)
{
    if (p66) B(e, 0x66);
    rex(e, w, reg, RA_, RSI, force);
    if (opc > 0xFFu) B(e, opc >> 8);
    B(e, opc & 0xFFu);
    B(e, 0x04u | (reg & 7u) << 3);                 /* mod 00, rm 100: SIB */
    B(e, ((RA_ & 7u) << 3) | (RSI & 7u));          /* scale 1, index r10, base rsi */
}

static void ld(em_t *e, unsigned r, uint32_t off) { op_rp(e, 0, 0x8B, r, off); }        /* mov r32, [rdi+off] */
static void st(em_t *e, unsigned r, uint32_t off) { op_rp(e, 0, 0x89, r, off); }        /* mov [rdi+off], r32 */
static void ldgpr(em_t *e, unsigned r, unsigned g) { ld(e, r, GPR(g)); }
static void stgpr(em_t *e, unsigned r, unsigned g) { st(e, r, GPR(g)); }
static void movi(em_t *e, unsigned r, uint32_t v)                                         /* mov r32, imm32 */
{
    if (!v) { op_rr(e, 0, 0x31, r, r, 0); return; }                                      /* xor r,r */
    rex(e, 0, 0, 0, r, 0);
    B(e, 0xB8u | (r & 7u));
    B32(e, v);
}
static void sti(em_t *e, uint32_t off, uint32_t v)                                        /* mov dword [rdi+off], imm32 */
{
    op_rp(e, 0, 0xC7, 0, off);
    B32(e, v);
}
enum { ADD = 0x01, OR = 0x09, AND = 0x21, SUB = 0x29, XOR = 0x31, CMP = 0x39, TEST = 0x85, MOV = 0x89 };
static void alu(em_t *e, unsigned op, unsigned dst, unsigned src) { op_rr(e, 0, op, src, dst, 0); }
static void alu64(em_t *e, unsigned op, unsigned dst, unsigned src) { op_rr(e, 1, op, src, dst, 0); }
static void alui(em_t *e, unsigned n, unsigned dst, uint32_t imm)                          /* 81 /n imm32 */
{
    op_rr(e, 0, 0x81, n, dst, 0);
    B32(e, imm);
}
enum { I_ADD = 0, I_OR = 1, I_AND = 4, I_SUB = 5, I_XOR = 6, I_CMP = 7 };
static void shi(em_t *e, unsigned n, unsigned r, unsigned s, int w)                        /* C1 /n ib */
{
    op_rr(e, w, 0xC1, n, r, 0);
    B(e, s);
}
enum { S_ROL = 0, S_SHL = 4, S_SHR = 5, S_SAR = 7 };
static void shcl(em_t *e, unsigned n, unsigned r, int w) { op_rr(e, w, 0xD3, n, r, 0); }   /* D3 /n: by cl */
static void notr(em_t *e, unsigned r) { op_rr(e, 0, 0xF7, 2, r, 0); }
static void negr(em_t *e, unsigned r) { op_rr(e, 0, 0xF7, 3, r, 0); }
static void setcc(em_t *e, unsigned cc, unsigned r)                                        /* setcc r8; movzx r32,r8 */
{
    op_rr(e, 0, 0x0F90u | cc, 0, r, r >= 4u);
    op_rr(e, 0, 0x0FB6u, r, r, r >= 4u);
}
static void cmov(em_t *e, unsigned cc, unsigned dst, unsigned src) { op_rr(e, 0, 0x0F40u | cc, dst, src, 0); }
static void jcc_exit(em_t *e, unsigned cc, uint32_t k, uint32_t pc)
{
    if (e->nexits >= sizeof(e->exits) / sizeof(e->exits[0])) {
        e->fail = 1;
        return;
    }
    B(e, 0x0F);
    B(e, 0x80u | cc);
    e->exits[e->nexits].at = e->n;
    e->exits[e->nexits].k = k;
    e->exits[e->nexits].pc = pc;
    e->nexits++;
    B32(e, 0);                                       /* rel32, patched */
}

/* k instructions done: off the budget (sub dword [rdi+left], imm32) */
static void take(em_t *e, uint32_t k)
{
    op_rp(e, 0, 0x81, I_SUB, OFF_LEFT);
    B32(e, k);
}
static void B64(em_t *e, uint64_t v) { B32(e, (uint32_t)v); B32(e, (uint32_t)(v >> 32)); }

/* the end at a pc in r9d (blr, bctr): p->cpu.pc = it, k instructions done; while budget is
 * left and the block there is translated (a look into the block table), straight into it */
static void finish_r9(em_t *e, uint32_t k)
{
    uint32_t to_ret[3], i;
    st(e, RR, OFF_PC);
    take(e, k);
    if (!e->hash || no_chain) {
        B(e, 0xC3);
        return;
    }
    B(e, 0x7E); to_ret[0] = e->n; B(e, 0);                        /* jle ret: budget used up */
    op_rr(e, 0, MOV, RR, RCX, 0);                                  /* mov ecx, r9d */
    shi(e, S_SHR, RCX, 2, 0);                                      /* shr ecx, 2 */
    alui(e, I_AND, RCX, (1u << HASH_BITS) - 1u);                   /* and ecx, mask */
    B(e, 0x8D); B(e, 0x0C); B(e, 0x49);                            /* lea ecx, [rcx+rcx*2]: 12-byte entries */
    B(e, 0x49); B(e, 0xB8); B64(e, (uint64_t)(uintptr_t)e->hash);  /* mov r8, the table */
    B(e, 0x45); B(e, 0x39); B(e, 0x0C); B(e, 0x88);                /* cmp [r8+rcx*4], r9d: its pc */
    B(e, 0x75); to_ret[1] = e->n; B(e, 0);                         /* jne ret */
    B(e, 0x41); B(e, 0x83); B(e, 0x7C); B(e, 0x88); B(e, 0x04); B(e, 0x00);   /* cmp dword [r8+rcx*4+4], 0: n */
    B(e, 0x74); to_ret[2] = e->n; B(e, 0);                         /* je ret: not translated */
    B(e, 0x41); B(e, 0x8B); B(e, 0x44); B(e, 0x88); B(e, 0x08);    /* mov eax, [r8+rcx*4+8]: off */
    B(e, 0x49); B(e, 0xB8); B64(e, (uint64_t)(uintptr_t)e->code + PROLOGUE);   /* mov r8, chain entries */
    B(e, 0x4C); B(e, 0x01); B(e, 0xC0);                            /* add rax, r8 */
    B(e, 0xFF); B(e, 0xE0);                                        /* jmp rax */
    for (i = 0; i < 3; i++)
        if (!e->fail)
            e->buf[to_ret[i]] = (uint8_t)(e->n - (to_ret[i] + 1u));
    B(e, 0xC3);                                                    /* ret */
}

static void finish(em_t *e, uint32_t pc, uint32_t k)
{
    sti(e, OFF_PC, pc);
    take(e, k);
    B(e, 0xC3);
}
/* the end at a known pc: while budget is left, jump straight into that block (patched once it
 * is translated; until then the jmp goes to the ret after it) */
static void chain(em_t *e, uint32_t pc, uint32_t k)
{
    if (no_chain) {
        finish(e, pc, k);
        return;
    }
    sti(e, OFF_PC, pc);
    take(e, k);
    B(e, 0x7E); B(e, 5);                             /* jle +5: the budget is used up */
    B(e, 0xE9);                                      /* jmp rel32 */
    if (e->nchains < sizeof(e->chains) / sizeof(e->chains[0])) {
        e->chains[e->nchains].at = e->n;
        e->chains[e->nchains].pc = pc;
        e->nchains++;
    }
    B32(e, 0);                                       /* (to the ret that follows) */
    B(e, 0xC3);
}

/* CR field f = the nibble in eax */
static void set_crf(em_t *e, unsigned f)
{
    unsigned sh = 28u - 4u * f;
    ld(e, RB_, OFF_CR);
    alui(e, I_AND, RB_, ~(0xFu << sh));
    if (sh)
        shi(e, S_SHL, RAX, sh, 0);
    alu(e, OR, RB_, RAX);
    st(e, RB_, OFF_CR);
}
/* after a compare (flags set): eax = lt gt eq so */
static void cmp_nibble(em_t *e, int is_signed)
{
    op_rr(e, 0, 0x0F90u | (is_signed ? CC_L : CC_B), 0, RAX, 0);    /* setl/setb al */
    op_rr(e, 0, 0x0F90u | (is_signed ? CC_G : CC_A), 0, RCX, 0);    /* setg/seta cl */
    op_rr(e, 0, 0x0F90u | CC_E, 0, RB_, 1);                         /* sete r8b */
    op_rr(e, 0, 0x0FB6u, RAX, RAX, 0);
    op_rr(e, 0, 0x0FB6u, RCX, RCX, 0);
    op_rr(e, 0, 0x0FB6u, RB_, RB_, 1);
    shi(e, S_SHL, RAX, 3, 0);
    shi(e, S_SHL, RCX, 2, 0);
    shi(e, S_SHL, RB_, 1, 0);
    alu(e, OR, RAX, RCX);
    alu(e, OR, RAX, RB_);
    ld(e, RCX, OFF_XER);
    shi(e, S_SHR, RCX, 31, 0);                       /* SO */
    alu(e, OR, RAX, RCX);
}
/* CR0 from the result in register r */
static void cr0(em_t *e, unsigned r)
{
    alu(e, TEST, r, r);
    cmp_nibble(e, 1);
    set_crf(e, 0);
}
/* XER[CA] = bit 0 of eax */
static void set_ca(em_t *e)
{
    ld(e, RB_, OFF_XER);
    alui(e, I_AND, RB_, ~(1u << 29));
    shi(e, S_SHL, RAX, 29, 0);
    alu(e, OR, RB_, RAX);
    st(e, RB_, OFF_XER);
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

/* r10 = effective address: (ra|0) + d or (ra|0) + rb (zero-extended); then the bounds check */
static void ea_check(em_t *e, unsigned ra, int disp, int indexed, unsigned rb, unsigned size, uint32_t k,
                     uint32_t pc)
{
    if (indexed) {
        ldgpr(e, RA_, rb);
        if (ra) {
            ldgpr(e, RB_, ra);
            alu(e, ADD, RA_, RB_);
        }
    } else if (ra) {
        ldgpr(e, RA_, ra);
        if (disp)
            alui(e, I_ADD, RA_, (uint32_t)disp);
    } else {
        movi(e, RA_, (uint32_t)disp);
    }
    alu(e, CMP, RA_, R11);
    jcc_exit(e, CC_B, k, pc);                        /* below the floor */
    op_rr(e, 0, MOV, RA_, RAX, 0);                   /* mov eax, r10d (zero-extends) */
    rex(e, 1, 0, 0, RAX, 0); B(e, 0x05); B32(e, size);   /* add rax, size */
    alu64(e, CMP, RAX, RDX);
    jcc_exit(e, CC_A, k, pc);                        /* past the end */
}

static void bswap(em_t *e, unsigned r) { rex(e, 0, 0, 0, r, 0); B(e, 0x0F); B(e, 0xC8u | (r & 7u)); }
static void rol16_8(em_t *e, unsigned r) { B(e, 0x66); op_rr(e, 0, 0xC1, S_ROL, r, 0); B(e, 8); }   /* rol r16, 8 */

/* the access at [rsi + r10]: a load into r9d (stored to rt), or a store of rt */
static void access(em_t *e, int store, unsigned size, int sign16, unsigned rt)
{
    if (store) {
        ldgpr(e, RR, rt);
        if (size == 4) { bswap(e, RR); op_rm_mem(e, 0, 0x89, RR, 0, 0); }        /* mov [rsi+r10], r9d */
        else if (size == 2) { rol16_8(e, RR); op_rm_mem(e, 0, 0x89, RR, 0, 1); } /* mov [rsi+r10], r9w */
        else op_rm_mem(e, 0, 0x88, RR, 1, 0);                                     /* mov [rsi+r10], r9b */
    } else {
        if (size == 4) { op_rm_mem(e, 0, 0x8B, RR, 0, 0); bswap(e, RR); }        /* mov r9d, [rsi+r10] */
        else if (size == 2) {
            op_rm_mem(e, 0, 0x0FB7u, RR, 0, 0);                                   /* movzx r9d, word */
            rol16_8(e, RR);
            if (sign16)
                op_rr(e, 0, 0x0FBFu, RR, RR, 0);                                  /* movsx r9d, r9w */
        } else op_rm_mem(e, 0, 0x0FB6u, RR, 0, 0);                                /* movzx r9d, byte */
        stgpr(e, RR, rt);
    }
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
        if (ra) {
            ldgpr(e, RR, ra);
            alui(e, I_ADD, RR, op == 14 ? (uint32_t)simm : uimm << 16);
        } else {
            movi(e, RR, op == 14 ? (uint32_t)simm : uimm << 16);
        }
        stgpr(e, RR, rt);
        return 1;
    case 12: case 13:                                         /* addic(.) */
        ldgpr(e, RR, ra);
        alui(e, I_ADD, RR, (uint32_t)simm);
        setcc(e, CC_B, RAX);                                  /* carry out */
        stgpr(e, RR, rt);
        set_ca(e);
        if (op == 13)
            cr0(e, RR);
        return 1;
    case 8:                                                   /* subfic: simm - ra */
        ldgpr(e, RA_, ra);
        movi(e, RR, (uint32_t)simm);
        alu(e, SUB, RR, RA_);
        setcc(e, CC_AE, RAX);                                 /* CA: no borrow */
        stgpr(e, RR, rt);
        set_ca(e);
        return 1;
    case 7:                                                   /* mulli */
        ldgpr(e, RA_, ra);
        op_rr(e, 0, 0x69, RR, RA_, 0);                        /* imul r9d, r10d, imm32 */
        B32(e, (uint32_t)simm);
        stgpr(e, RR, rt);
        return 1;
    case 24: case 25: case 26: case 27: case 28: case 29: {   /* ori oris xori xoris andi. andis. */
        uint32_t v = (op & 1) ? uimm << 16 : uimm;
        ldgpr(e, RR, rt);
        alui(e, op <= 25 ? I_OR : op <= 27 ? I_XOR : I_AND, RR, v);
        stgpr(e, RR, ra);
        if (op >= 28)
            cr0(e, RR);
        return 1;
    }
    case 10: case 11:                                         /* cmpli cmpi */
        if (insn & (1u << 21))
            return 0;                                         /* L=1: the interpreter */
        ldgpr(e, RA_, ra);
        alui(e, I_CMP, RA_, op == 11 ? (uint32_t)simm : uimm);
        cmp_nibble(e, op == 11);
        set_crf(e, rt >> 2);
        return 1;
    case 20: case 21: case 23: {                              /* rlwimi rlwinm rlwnm */
        unsigned sh = rb, mb = (insn >> 6) & 31u, me = (insn >> 1) & 31u;
        uint32_t m = mask_mb_me(mb, me);
        ldgpr(e, RR, rt);                                     /* rS */
        if (op == 23) {
            ldgpr(e, RCX, rb);
            shcl(e, S_ROL, RR, 0);                            /* rol r9d, cl (count mod 32) */
        } else if (sh) {
            shi(e, S_ROL, RR, sh, 0);
        }
        alui(e, I_AND, RR, m);
        if (op == 20) {
            ldgpr(e, RA_, ra);
            alui(e, I_AND, RA_, ~m);
            alu(e, OR, RR, RA_);
        }
        stgpr(e, RR, ra);
        if (rc)
            cr0(e, RR);
        return 1;
    }
    case 18: {                                                /* b ba bl bla */
        int32_t d = (int32_t)(insn & 0x03FFFFFCu);
        uint32_t t;
        if (d & 0x02000000)
            d |= (int32_t)0xFC000000u;
        t = (insn & 2u) ? (uint32_t)d : pc + (uint32_t)d;
        if (insn & 1u)
            sti(e, OFF_LR, pc + 4u);
        chain(e, t, k + 1u);
        return 2;
    }
    case 16: case 19: {                                       /* bc, bclr, bcctr */
        unsigned bo = rt, bi = ra, xo = (insn >> 1) & 0x3FFu;
        if (op == 19) {
            if (xo == 150) return 1;                          /* isync */
            if (xo != 16 && xo != 528)
                return 0;
            ld(e, RR, xo == 16 ? OFF_LR : OFF_CTR);           /* the target, before LK changes LR */
        } else {
            int32_t d = (int32_t)(insn & 0xFFFCu);
            if (d & 0x8000)
                d |= (int32_t)0xFFFF0000u;
            movi(e, RR, (insn & 2u) ? (uint32_t)d : pc + (uint32_t)d);
        }
        if (insn & 1u)
            sti(e, OFF_LR, pc + 4u);
        if ((bo & 0x14u) == 0x14u) {
            finish_r9(e, k + 1u);
            return 2;
        }
        movi(e, RT, 1);                                       /* eax: taken */
        if (!(bo & 4u)) {
            ld(e, RCX, OFF_CTR);
            alui(e, I_SUB, RCX, 1);
            st(e, RCX, OFF_CTR);
            alu(e, TEST, RCX, RCX);
            setcc(e, (bo & 2u) ? CC_E : CC_NE, RB_);
            alu(e, AND, RT, RB_);
        }
        if (!(bo & 0x10u)) {
            ld(e, RCX, OFF_CR);
            if (31u - bi)
                shi(e, S_SHR, RCX, 31u - bi, 0);
            alui(e, I_AND, RCX, 1);
            if (!(bo & 8u))
                alui(e, I_XOR, RCX, 1);
            alu(e, AND, RT, RCX);
        }
        if (op == 16) {                                       /* both ends known: two chained exits */
            int32_t d = (int32_t)(insn & 0xFFFCu);
            uint32_t at;
            if (d & 0x8000)
                d |= (int32_t)0xFFFF0000u;
            alu(e, TEST, RT, RT);
            B(e, 0x0F); B(e, 0x84);                           /* jz rel32: not taken */
            at = e->n;
            B32(e, 0);
            chain(e, (insn & 2u) ? (uint32_t)d : pc + (uint32_t)d, k + 1u);
            if (!e->fail) {
                uint32_t rel = e->n - (at + 4u);
                e->buf[at] = (uint8_t)rel; e->buf[at + 1] = (uint8_t)(rel >> 8);
                e->buf[at + 2] = (uint8_t)(rel >> 16); e->buf[at + 3] = (uint8_t)(rel >> 24);
            }
            chain(e, pc + 4u, k + 1u);
            return 2;
        }
        movi(e, RCX, pc + 4u);
        alu(e, TEST, RT, RT);
        cmov(e, CC_E, RR, RCX);                               /* not taken: pc + 4 */
        finish_r9(e, k + 1u);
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
        access(e, store, size, base == 42, rt);
        if (upd)
            stgpr(e, RA_, ra);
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
            access(e, store, size, kind == 343, rt);
            if (upd)
                stgpr(e, RA_, ra);
            return 1;
        }
        case 0: case 32:                                      /* cmp cmpl */
            if (insn & (1u << 21))
                return 0;
            ldgpr(e, RA_, ra);
            ldgpr(e, RB_, rb);
            alu(e, CMP, RA_, RB_);
            cmp_nibble(e, xo == 0);
            set_crf(e, rt >> 2);
            return 1;
        case 266: case 40: case 104: case 235: case 75: case 11: {   /* add subf neg mullw mulhw mulhwu */
            if (xo == 75) {
                op_rp(e, 1, 0x63, RR, GPR(ra));               /* movsxd r9, [ra] */
                op_rp(e, 1, 0x63, RB_, GPR(rb));
                op_rr(e, 1, 0x0FAFu, RR, RB_, 0);             /* imul r9, r8 */
                shi(e, S_SHR, RR, 32, 1);
            } else if (xo == 11) {
                ldgpr(e, RR, ra);                             /* zero-extended */
                ldgpr(e, RB_, rb);
                op_rr(e, 1, 0x0FAFu, RR, RB_, 0);
                shi(e, S_SHR, RR, 32, 1);
            } else if (xo == 104) {
                ldgpr(e, RR, ra);
                negr(e, RR);
            } else {
                ldgpr(e, RR, xo == 40 ? rb : ra);
                ldgpr(e, RB_, xo == 40 ? ra : rb);
                if (xo == 266) alu(e, ADD, RR, RB_);
                else if (xo == 40) alu(e, SUB, RR, RB_);
                else op_rr(e, 0, 0x0FAFu, RR, RB_, 0);        /* imul r9d, r8d */
            }
            stgpr(e, RR, rt);
            if (rc) cr0(e, RR);
            return 1;
        }
        case 491: case 459:                                   /* divw divwu: odd cases leave */
            ldgpr(e, RAX, ra);
            ldgpr(e, RB_, rb);
            alu(e, TEST, RB_, RB_);
            jcc_exit(e, CC_E, k, pc);
            if (xo == 491) {
                alui(e, I_CMP, RB_, 0xFFFFFFFFu);
                setcc(e, CC_E, RCX);
                alui(e, I_CMP, RAX, 0x80000000u);
                setcc(e, CC_E, RA_);
                alu(e, AND, RCX, RA_);
                jcc_exit(e, CC_NE, k, pc);                    /* (and sets ZF from the result) */
            }
            B(e, 0x52);                                       /* push rdx */
            if (xo == 491) {
                B(e, 0x99);                                   /* cdq */
                op_rr(e, 0, 0xF7, 7, RB_, 0);                 /* idiv r8d */
            } else {
                alu(e, XOR, RDX, RDX);
                op_rr(e, 0, 0xF7, 6, RB_, 0);                 /* div r8d */
            }
            B(e, 0x5A);                                       /* pop rdx */
            stgpr(e, RAX, rt);
            if (rc) cr0(e, RAX);
            return 1;
        /* carry forms: x = op1 + op2 + cin in 64 bits, CA = bit 32 */
        case 10: case 138: case 202: case 234: case 8: case 136: case 200: case 232: {
            int neg = xo == 8 || xo == 136 || xo == 200 || xo == 232;
            unsigned two = (xo == 10 || xo == 138 || xo == 8 || xo == 136) ? 1u : (xo == 202 || xo == 200) ? 0u : 2u;
            unsigned cin = (xo == 10) ? 0u : (xo == 8) ? 1u : 2u;   /* 2: CA */
            ldgpr(e, RR, ra);                                 /* zero-extended */
            if (neg) notr(e, RR);                             /* 32-bit not: still zero-extended */
            if (two == 1) { ldgpr(e, RB_, rb); alu64(e, ADD, RR, RB_); }
            else if (two == 2) { movi(e, RB_, 0xFFFFFFFFu); alu64(e, ADD, RR, RB_); }
            if (cin == 1) { rex(e, 1, 0, 0, RR, 0); B(e, 0x83); B(e, 0xC0u | (RR & 7u)); B(e, 1); }   /* add r9, 1 */
            else if (cin == 2) {
                ld(e, RB_, OFF_XER);
                shi(e, S_SHR, RB_, 29, 0);
                alui(e, I_AND, RB_, 1);
                alu64(e, ADD, RR, RB_);
            }
            op_rr(e, 1, MOV, RR, RAX, 0);                     /* mov rax, r9 */
            shi(e, S_SHR, RAX, 32, 1);
            stgpr(e, RR, rt);
            set_ca(e);
            if (rc) { op_rr(e, 0, MOV, RR, RR, 0); cr0(e, RR); }   /* (the low word) */
            return 1;
        }
        case 28: case 60: case 444: case 412: case 316: case 124: case 476: case 284: {   /* and andc or orc xor nor nand eqv */
            ldgpr(e, RR, rt);
            ldgpr(e, RB_, rb);
            switch (xo) {
            case 28: alu(e, AND, RR, RB_); break;
            case 60: notr(e, RB_); alu(e, AND, RR, RB_); break;
            case 444: alu(e, OR, RR, RB_); break;
            case 412: notr(e, RB_); alu(e, OR, RR, RB_); break;
            case 316: alu(e, XOR, RR, RB_); break;
            case 124: alu(e, OR, RR, RB_); notr(e, RR); break;
            case 476: alu(e, AND, RR, RB_); notr(e, RR); break;
            default: alu(e, XOR, RR, RB_); notr(e, RR); break;
            }
            stgpr(e, RR, ra);
            if (rc) cr0(e, RR);
            return 1;
        }
        case 954: case 922: case 26:                          /* extsb extsh cntlzw */
            ldgpr(e, RA_, rt);
            if (xo == 954) op_rr(e, 0, 0x0FBEu, RR, RA_, 1);   /* movsx r9d, r10b */
            else if (xo == 922) op_rr(e, 0, 0x0FBFu, RR, RA_, 0);
            else {
                movi(e, RR, 32);
                op_rr(e, 0, 0x0FBDu, RAX, RA_, 0);            /* bsr eax, r10d (ZF: zero) */
                B(e, 0x74); B(e, 9);                          /* jz past the next two */
                movi(e, RR, 31);                              /* 6 bytes: 41 B9 imm32 */
                alu(e, SUB, RR, RAX);                         /* 3 bytes: 41 29 C1 */
            }
            stgpr(e, RR, ra);
            if (rc) cr0(e, RR);
            return 1;
        case 24: case 536:                                    /* slw srw: 6-bit amounts, 64-bit shifts */
            ldgpr(e, RR, rt);                                 /* zero-extended */
            ldgpr(e, RCX, rb);
            alui(e, I_AND, RCX, 63);
            shcl(e, xo == 24 ? S_SHL : S_SHR, RR, 1);
            stgpr(e, RR, ra);                                 /* (the low word) */
            if (rc) { op_rr(e, 0, MOV, RR, RR, 0); cr0(e, RR); }
            return 1;
        case 824: {                                           /* srawi */
            unsigned sh = rb;
            ldgpr(e, RA_, rt);
            op_rr(e, 0, MOV, RA_, RR, 0);
            if (sh) {
                shi(e, S_SAR, RR, sh, 0);
                op_rr(e, 0, MOV, RA_, RAX, 0);
                alui(e, I_AND, RAX, (1u << sh) - 1u);
                setcc(e, CC_NE, RAX);                         /* bits shifted out */
                shi(e, S_SHR, RA_, 31, 0);                    /* negative */
                alu(e, AND, RAX, RA_);
            } else {
                movi(e, RAX, 0);
            }
            stgpr(e, RR, ra);
            set_ca(e);
            if (rc) cr0(e, RR);
            return 1;
        }
        case 19:                                              /* mfcr */
            ld(e, RR, OFF_CR);
            stgpr(e, RR, rt);
            return 1;
        case 144: {                                           /* mtcrf */
            unsigned fxm = (insn >> 12) & 0xFFu, f;
            uint32_t m = 0;
            for (f = 0; f < 8; f++)
                if (fxm & (0x80u >> f))
                    m |= 0xFu << (28 - 4 * f);
            ldgpr(e, RA_, rt);
            ld(e, RR, OFF_CR);
            alui(e, I_AND, RR, ~m);
            alui(e, I_AND, RA_, m);
            alu(e, OR, RR, RA_);
            st(e, RR, OFF_CR);
            return 1;
        }
        case 339: case 467: {                                 /* mfspr mtspr: XER LR CTR */
            unsigned spr = ra | rb << 5;
            uint32_t off = spr == 1 ? OFF_XER : spr == 8 ? OFF_LR : spr == 9 ? OFF_CTR : 0;
            if (!off)
                return 0;
            if (xo == 339) { ld(e, RR, off); stgpr(e, RR, rt); }
            else { ldgpr(e, RR, rt); st(e, RR, off); }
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

/* QRX_PPC_JITSTATS: at exit, the counts and the opcodes that went to the interpreter most */
static qrx_a64_t *stats_jit;
static uint32_t interp_ops[64 * 1024];
static void print_stats(void)
{
    qrx_a64_t *j = stats_jit;
    unsigned i, k;
    if (!j)
        return;
    fprintf(stderr, "[ppc-x64] %llu blocks, %llu runs, %llu insns translated (%.1f per run), %llu interpreted, %llu flushes, %llu links\n",
            (unsigned long long)j->st.blocks, (unsigned long long)j->st.runs, (unsigned long long)j->st.jit_insns,
            j->st.runs ? (double)j->st.jit_insns / (double)j->st.runs : 0.0, (unsigned long long)j->st.interp_insns,
            (unsigned long long)j->st.flushes, (unsigned long long)j->st.links);
    for (k = 0; k < 15; k++) {
        unsigned best = 0;
        for (i = 1; i < 64 * 1024; i++)
            if (interp_ops[i] > interp_ops[best])
                best = i;
        if (!interp_ops[best])
            break;
        fprintf(stderr, "[ppc-x64]   op %u xo %u: %u\n", best >> 10, best & 1023u, interp_ops[best]);
        interp_ops[best] = 0;
    }
}

qrx_a64_t *qrx_a64_new(void)
{
    qrx_a64_t *j;
    if (getenv("QRX_PPC_NOJIT"))
        return NULL;
    /* off unless QRX_PPC_CHAIN is set: with chaining, BlueFox in QRX OS One 64 crashed in 3 of 7
     * runs (AROS semaphores destroyed, once the engine itself inside translated code); without it
     * 4 of 4 ran through.  test_chain.c finds no difference, the cause is open. */
    no_chain = getenv("QRX_PPC_CHAIN") == NULL || getenv("QRX_PPC_NOCHAIN") != NULL;
    j = (qrx_a64_t *)calloc(1, sizeof(*j));
    if (!j)
        return NULL;
    j->code = (uint8_t *)mmap(NULL, ARENA, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (j->code == MAP_FAILED) {
        free(j);
        return NULL;
    }
    j->links = (link_t *)calloc(MAX_LINKS, sizeof(link_t));
    if (!j->links) {
        munmap(j->code, ARENA);
        free(j);
        return NULL;
    }
    qrx_a64_flush(j);
    j->st.flushes = 0;
    if (getenv("QRX_PPC_JITSTATS") && !stats_jit) {
        stats_jit = j;
        atexit(print_stats);
    }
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
    j->nlinks = 0;
    memset(j->link_head, 0, sizeof(j->link_head));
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

void qrx_a64_invalidate(qrx_a64_t *j, uint32_t addr, uint32_t len)
{
    uint32_t a, end;
    if (!j || !len)
        return;
    if (len > (256u << 10)) {                      /* a large range: everything */
        qrx_a64_flush(j);
        return;
    }
    /* a block starts at most MAX_BLOCK - 1 instructions before the first word it covers */
    end = (addr + len + 3u) & ~3u;
    for (a = (addr & ~3u) - 4u * (MAX_BLOCK - 1u); a != end; a += 4u) {
        entry_t *e = slot(j, a);
        if (e->pc == a && e->n && a + 4u * e->n > addr) {
            e->pc = NO_PC;
            /* blocks chained to it come back to the dispatcher (they stored the pc already) */
            j->code[e->off + PROLOGUE] = 0xC3;
        }
    }
    j->st.flushes++;
}

static uint32_t rd_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* point the jmp whose rel32 is at arena offset site at the chain entry of the block at off */
static void link_to(qrx_a64_t *j, uint32_t site, uint32_t off)
{
    uint32_t rel = off + PROLOGUE - (site + 4u);
    j->code[site] = (uint8_t)rel; j->code[site + 1] = (uint8_t)(rel >> 8);
    j->code[site + 2] = (uint8_t)(rel >> 16); j->code[site + 3] = (uint8_t)(rel >> 24);
    j->st.links++;
}

/* translate the block at pc into the arena; its entry, n = 0 when not even the first
 * instruction can be translated */
static entry_t *compile(qrx_a64_t *j, qrx_ppc_t *p, uint32_t pc, int mem_ok)
{
    static uint8_t buf[MAX_BLOCK * 256];
    em_t e;
    entry_t *s = slot(j, pc);
    uint32_t k = 0, a = pc, i;
    int ended = 0;
    if (s->pc != NO_PC && s->n) {
        /* a block of another pc leaves the table: blocks chained to it come back to the
         * dispatcher from now on, or an icbi that can no longer find it would leave them
         * running its old code */
        j->code[s->off + PROLOGUE] = 0xC3;
    }
    s->pc = NO_PC;
    memset(&e, 0, sizeof(e));
    e.buf = buf;
    e.cap = sizeof(buf) - 256;
    e.hash = j->hash;
    e.code = j->code;
    /* prologue: rdx = size, r11 = floor, both zero-extended */
    B(&e, 0x89); B(&e, 0xD2);                                 /* mov edx, edx */
    B(&e, 0x41); B(&e, 0x89); B(&e, 0xCB);                    /* mov r11d, ecx */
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
        chain(&e, a, k);
    for (i = 0; i < e.nexits; i++) {               /* the stubs of the early exits */
        uint32_t at = e.exits[i].at, to = e.n, rel = to - (at + 4u);
        finish(&e, e.exits[i].pc, e.exits[i].k);
        buf[at] = (uint8_t)rel; buf[at + 1] = (uint8_t)(rel >> 8);
        buf[at + 2] = (uint8_t)(rel >> 16); buf[at + 3] = (uint8_t)(rel >> 24);
    }
    if (e.fail || j->used + e.n > ARENA) {
        qrx_a64_flush(j);                          /* full: start again (the next call translates) */
        s = slot(j, pc);
        s->pc = pc;
        s->n = 0;
        return s;
    }
    memcpy(j->code + j->used, buf, e.n);
    s->off = j->used;
    s->n = k;
    j->used += (e.n + 15u) & ~15u;
    j->st.blocks++;
    j->st.translated += k;
    {
        uint32_t h, *pp;
        /* this block's chained exits: to blocks there are now, or waiting for them */
        for (i = 0; i < e.nchains; i++) {
            uint32_t site = s->off + e.chains[i].at, t = e.chains[i].pc;
            entry_t *te = slot(j, t);
            if (te->pc == t && te->n) {
                link_to(j, site, te->off);
            } else if (j->nlinks < MAX_LINKS) {
                link_t *l = &j->links[j->nlinks++];
                h = (t >> 2) & ((1u << LINK_BITS) - 1u);
                l->pc = t;
                l->site = site;
                l->next = j->link_head[h];
                j->link_head[h] = j->nlinks;
            }
        }
        /* the exits that waited for this block */
        h = (pc >> 2) & ((1u << LINK_BITS) - 1u);
        for (pp = &j->link_head[h]; *pp;) {
            link_t *l = &j->links[*pp - 1u];
            if (l->pc == pc) {
                link_to(j, l->site, s->off);
                *pp = l->next;
            } else {
                pp = &l->next;
            }
        }
    }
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
            uint32_t n;
            p->jit_left = (int32_t)(max_insns - done);
            ((block_fn)(void *)(j->code + s->off))(p, p->mem.data, p->mem.size, floor);
            n = (uint32_t)((int32_t)(max_insns - done) - p->jit_left);   /* (chained blocks too) */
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
            if (stats_jit) {
                unsigned o = insn >> 26, x = (o == 31 || o == 19 || o == 59 || o == 63) ? (insn >> 1) & 1023u : 0;
                interp_ops[o << 10 | x]++;
            }
            if ((insn >> 26) == 31 && ((insn >> 1) & 0x3FFu) == 982) {
                /* icbi: only the blocks over that 32-byte line go (a block starts at most
                 * MAX_BLOCK - 1 instructions before it). JavaScript JITs issue thousands of
                 * these; flushing everything made BlueFox translate its code over and over. */
                unsigned ra = (insn >> 16) & 31u, rb = (insn >> 11) & 31u;
                qrx_a64_invalidate(j, ((ra ? p->cpu.gpr[ra] : 0u) + p->cpu.gpr[rb]) & ~31u, 32u);
            }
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
