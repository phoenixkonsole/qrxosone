/*
 * QRXPPC JIT for the 68100EC64: PPC32 basic blocks -> 68100EC64 long-mode code.
 *
 * A block is a C function  uint32_t block(qrx_ppc_t *p)  that runs PPC
 * instructions from p->cpu.pc, stores the next pc in p->cpu.pc and returns
 * how many it ran.  Registers in the generated code:
 *
 *   A0  p (the guest context; PPC registers live in it, at their offsets)
 *   A1  p->mem.data (guest address 0)
 *   D0, D1, D8, D9, D10  scratch
 *
 * D0/D1 and A0/A1 are the C ABI's scratch registers; D8-D15 are not used by
 * compiled code and AROS saves all 32 registers on a task switch, so the
 * block needs no prologue but the two loads.  32-bit PPC values are .L
 * operations, whose writes clear bits 63-32 (68100EC64 long mode); 64-bit
 * arithmetic on them (.Q) gives carries and high products.
 *
 * Guest memory: an access at ea is (0,A1,Dn.L) after checking
 * floor <= ea && ea + size <= mem.size; otherwise the block ends before that
 * instruction, which the interpreter then runs (and faults, or asks the
 * access policy).  Big-endian PPC data on big-endian m68k: no swapping.
 *
 * What is translated (everything else ends the block before it):
 *   addi addis addic addic. subfic mulli, andi. andis. ori oris xori xoris
 *   add addc adde addze addme subf subfc subfe subfze subfme neg (OE=0),
 *   and andc or orc xor nor nand eqv, extsb extsh cntlzw, mullw mulhw
 *   mulhwu divw divwu (a zero divisor or INT_MIN/-1 goes to the
 *   interpreter), slw srw srawi, rlwinm rlwimi rlwnm (all with Rc),
 *   cmp cmpi cmpl cmpli, the CR logic ops, mcrf, mfcr mtcrf,
 *   mfspr/mtspr of LR CTR XER, lbz lhz lha lwz stb sth stw and their
 *   indexed and update forms, lmw stmw, b bl bc bclr bcctr (+l),
 *   sync isync eieio dcbt dcbtst dcbf dcbst (no-ops here).
 */
#include "qrx_ppc_jit64.h"
#include "../armithlon/spidermonkey/jit-m68k64/Encoding-m68k64.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef JIT64_DEBUG
#include <stdio.h>
#endif

#if defined(__AROS__) && defined(__m68k64__)
#define JIT64_NATIVE 1
#include <proto/exec.h>
#include <exec/execbase.h>
#endif

using namespace js::jit::m68k64enc;

namespace {

const unsigned kMaxBlockInsns = 96;
const unsigned kHashBits = 16;
const uint32_t kNoBlock = 0xFFFFFFFFu;

struct Entry {
    uint32_t pc;        /* guest pc, kNoBlock: empty */
    uint32_t off;       /* code offset in the arena */
    uint32_t ninsns;    /* 0: run the interpreter for this pc */
    uint32_t count;     /* ninsns 0: runs so far (cold code), kDead: not translatable */
};
/* Translation costs about as much as ~100 interpreted runs of the code (the
 * translator itself runs emulated), so a block start is translated only
 * once it has run this often: code that runs once stays interpreted. */
const uint32_t kHot = 50;
const uint32_t kDead = 0xFFFFFFFFu;

const Reg rCtx = A(0), rMem = A(1);
const Reg t0 = D(0), t1 = D(1), t2 = D(8), t3 = D(9), t4 = D(10);
const Reg rCount = D(11);   /* instructions run since the C entry */

struct Out {
    uint8_t *buf;
    uint32_t cap, len;
    bool bad;
    void put(const Insn &i) {
#ifdef JIT64_DEBUG
        if (!i.ok) fprintf(stderr, "jit64: refused encoding %04x %04x\n", i.n ? i.w[0] : 0, i.n > 1 ? i.w[1] : 0);
#endif
        if (!i.ok) { bad = true; return; }
        for (unsigned k = 0; k < i.n; k++) w16(i.w[k]);
    }
    void w16(uint16_t v) {
        if (len + 2 > cap) { bad = true; return; }
        buf[len++] = uint8_t(v >> 8);
        buf[len++] = uint8_t(v);
    }
    /* a forward branch: returns where to patch */
    uint32_t bcc(Cond c) {
        uint32_t at = len + 2;            /* the displacement counts from the extension word */
        put(branch32(c, 0));
        return at;
    }
    void bind(uint32_t at) {
        if (bad || at + 4 > cap) return;
        int32_t d = int32_t(len) - int32_t(at);
        buf[at] = uint8_t(uint32_t(d) >> 24);
        buf[at + 1] = uint8_t(uint32_t(d) >> 16);
        buf[at + 2] = uint8_t(uint32_t(d) >> 8);
        buf[at + 3] = uint8_t(d);
    }
};

}  // namespace

/* Every translation stays until a flush: a chained hash table of nodes (pc ->
 * code), with a direct-mapped table in front for the common case.  (A
 * direct-mapped table alone evicted hot blocks that shared a slot, and the
 * JIT spent half its time translating them again.) */
struct JNode {
    uint32_t pc, off, ninsns, next;     /* next: node index + 1, 0 ends */
};
const unsigned kChainBits = 18;

/* direct exits waiting for their target block (chaining) */
struct Pend {
    uint32_t target, stub, next;        /* stub: arena offset of the 6-byte slot; next: index + 1 */
};
const unsigned kPendBits = 14;

struct qrx_jit64 {
    uint8_t *arena;
    uint32_t size, used;
    uint32_t prologue;                  /* bytes from a block's C entry to its chain entry */
    Entry table[1u << kHashBits];
    uint32_t heads[1u << kChainBits];   /* node index + 1, 0: empty */
    JNode *nodes;
    uint32_t nnodes, cap;
    uint32_t pheads[1u << kPendBits];
    Pend *pend;
    uint32_t npend, pcap;
    uint32_t rheads[1u << kPendBits];   /* code page -> the blocks translated from it */
    Pend *refs;                         /* (target: page, stub: node index) */
    uint32_t nrefs, rcap;
    qrx_jit64_layout_t lay;
    qrx_jit64_stats_t st;
    uint32_t interp_ops[64 * 1024];     /* interpreted instructions: opcode * 1024 + xo */
};

namespace {

inline unsigned slot(uint32_t pc) { return (pc >> 2 ^ pc >> (2 + kHashBits)) & ((1u << kHashBits) - 1u); }

uint32_t rd32(const qrx_ppc_t *p, uint32_t a)
{
    const uint8_t *m = p->mem.data + a;
    return uint32_t(m[0]) << 24 | uint32_t(m[1]) << 16 | uint32_t(m[2]) << 8 | m[3];
}

/* ------------------------------------------------------------ the emitter */

/* a direct exit not yet chained: patched when its target is translated */
struct Link { uint32_t stub; uint32_t target; };
const unsigned kMaxLinks = 8;
const uint32_t kChainLimit = 1024;   /* instructions before chained code returns */

struct Tx {
    Out o;
    const qrx_jit64_layout_t *L;
    uint32_t floor, memsize;
    uint32_t pc0;       /* the block's first pc */
    unsigned n;         /* instructions translated so far */
    /* chaining: the block's place in the arena, the existing blocks */
    qrx_jit64 *J;
    uint32_t start;     /* the block's offset in the arena */
    uint32_t prologue;  /* bytes before the chain entry */
    Link links[kMaxLinks];
    unsigned nlinks;

    Ea gpr(unsigned r) const { return Ea::disp32(rCtx, int32_t(L->gpr + 4 * r)); }
    Ea fld(uint32_t off) const { return Ea::disp32(rCtx, int32_t(off)); }

    void ld(unsigned r, Reg d) { o.put(move(Size::L, gpr(r), Ea::reg(d))); }
    void st(Reg s, unsigned r) { o.put(move(Size::L, Ea::reg(s), gpr(r))); }
    void imm(uint32_t v, Reg d) { o.put(moveImm(v, d)); }
    /* rA, or 0 for rA = 0 (the D-form base) */
    void base(unsigned ra, Reg d) { if (ra) ld(ra, d); else o.put(moveq(0, d)); }

    /* D11 counts the instructions run since the C entry (chained blocks too) */
    void count(unsigned k) { if (k) o.put(aluImm(AluOp::Add, Size::L, k, Ea::reg(rCount))); }
    void ret() {
        o.put(move(Size::L, Ea::reg(rCount), Ea::reg(D(0))));
        o.put(rts());
    }
    /* leave for next (a known pc): straight into its block when it exists
     * and the chain budget allows, else back to the dispatcher */
    void exit_imm(uint32_t next, unsigned k) { exit_to(next, k, true); }
    void exit_to(uint32_t next, unsigned k, bool chainable) {
        count(k);
        if (chainable && J) {
            o.put(aluImm(AluOp::Cmp, Size::L, kChainLimit, Ea::reg(rCount)));
            uint32_t full = o.bcc(CC_CC);                       /* count >= limit: return */
            uint32_t at = o.len;                                /* 6 bytes: BRA.L or 3 NOPs */
            int32_t entry = chain_entry(next);
            if (entry >= 0) {
                o.put(branch32(CC_T, int32_t(entry) - int32_t(start + at + 2)));
            } else {
                o.put(nop()); o.put(nop()); o.put(nop());
                if (nlinks < kMaxLinks) { links[nlinks].stub = start + at; links[nlinks].target = next; nlinks++; }
            }
            o.bind(full);
        }
        o.put(move(Size::L, Ea::immediate(next), fld(L->pc)));
        ret();
    }
    /* leave with the next pc in a data register */
    void exit_reg(Reg next, unsigned k) {
        count(k);
        o.put(move(Size::L, Ea::reg(next), fld(L->pc)));
        ret();
    }
    /* the instruction at pc is left to the interpreter: n instructions ran */
    void side_exit_here(uint32_t pc) { exit_to(pc, n, false); }
    /* the chain entry (arena offset) of the block at pc, -1: none yet */
    int32_t chain_entry(uint32_t pc);

    /* rol.l #k,d (k 1..31) */
    void rol(unsigned k, Reg d, Reg tmp) {
        k &= 31;
        if (!k) return;
        if (k <= 8) o.put(shiftImm(ShiftOp::Ro, true, Size::L, k, d));
        else if (k >= 24) o.put(shiftImm(ShiftOp::Ro, false, Size::L, 32 - k, d));
        else { imm(k, tmp); o.put(shiftReg(ShiftOp::Ro, true, Size::L, tmp, d)); }
    }
    void shl(unsigned k, Reg d, Reg tmp, bool left, ShiftOp op = ShiftOp::Ls) {
        if (!k) return;
        if (k <= 8) o.put(shiftImm(op, left, Size::L, k, d));
        else { imm(k, tmp); o.put(shiftReg(op, left, Size::L, tmp, d)); }
    }

    /* CR field f = the 4 bits in v (a data register, 0..15); clobbers t4 */
    void set_crf(unsigned f, Reg v) {
        unsigned sh = 28 - 4 * f;
        shl(sh, v, t4, true);
        o.put(move(Size::L, fld(L->cr), Ea::reg(t4)));
        o.put(aluImm(AluOp::And, Size::L, ~(0xFu << sh), Ea::reg(t4)));
        o.put(alu(AluOp::Or, Size::L, Ea::reg(v), t4));
        o.put(move(Size::L, Ea::reg(t4), fld(L->cr)));
    }
    /* after a compare (flags of a - b, signed or unsigned): CR field f */
    void cr_from_flags(unsigned f, bool sign) {
        /* the branches read the compare's flags (MOVEQ would change them) */
        uint32_t eq = o.bcc(CC_EQ);
        uint32_t gt = o.bcc(sign ? CC_GT : CC_HI);
        o.put(moveq(8, t3));                                        /* LT */
        uint32_t d1 = o.bcc(CC_T);
        o.bind(eq);
        o.put(moveq(2, t3));                                        /* EQ */
        uint32_t d2 = o.bcc(CC_T);
        o.bind(gt);
        o.put(moveq(4, t3));                                        /* GT */
        o.bind(d1);
        o.bind(d2);
        /* SO from XER bit 31 */
        o.put(unary(UnOp::Tst, Size::L, fld(L->xer)));
        uint32_t noso = o.bcc(CC_PL);
        o.put(aluImm(AluOp::Or, Size::L, 1, Ea::reg(t3)));
        o.bind(noso);
        set_crf(f, t3);
    }
    /* Rc=1: CR0 from the 32-bit result in r (signed compare with 0) */
    void rc0(Reg r) {
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(r)));
        cr_from_flags(0, true);
    }
    /* XER[CA] = bit 32 of the 64-bit value in r (r is clobbered) */
    void set_ca_from_bit32(Reg r) {
        o.put(swapHalves(r));                                       /* bit 32 -> bit 0 */
        o.put(aluImm(AluOp::And, Size::L, 1, Ea::reg(r)));
        o.put(move(Size::L, fld(L->xer), Ea::reg(t4)));
        o.put(bitImm(BitOp::Clr, 29, Ea::reg(t4)));
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(r)));
        uint32_t no = o.bcc(CC_EQ);
        o.put(bitImm(BitOp::Set, 29, Ea::reg(t4)));
        o.bind(no);
        o.put(move(Size::L, Ea::reg(t4), fld(L->xer)));
    }
    /* r = XER[CA] (0 or 1) */
    void get_ca(Reg r) {
        o.put(move(Size::L, fld(L->xer), Ea::reg(r)));
        o.put(shiftImm(ShiftOp::Ls, false, Size::L, 8, r));        /* bit 29 -> bit 0: >> 29 */
        imm(21, t4);
        o.put(shiftReg(ShiftOp::Ls, false, Size::L, t4, r));
        o.put(aluImm(AluOp::And, Size::L, 1, Ea::reg(r)));
    }
    /* XER[CA] = condition c of the current flags */
    void set_ca_if(Cond c) {
        o.put(move(Size::L, fld(L->xer), Ea::reg(t4)));
        o.put(bitImm(BitOp::Clr, 29, Ea::reg(t4)));
        uint32_t no = o.bcc(invert(c));
        o.put(bitImm(BitOp::Set, 29, Ea::reg(t4)));
        o.bind(no);
        o.put(move(Size::L, Ea::reg(t4), fld(L->xer)));
    }

    /* d = the effective address; returns false if it is not translatable */
    void ea_d(unsigned ra, int32_t d, Reg r) {
        if (!ra) { imm(uint32_t(d), r); return; }
        ld(ra, r);
        if (d) o.put(aluImm(AluOp::Add, Size::L, uint32_t(d), Ea::reg(r)));
    }
    void ea_x(unsigned ra, unsigned rb, Reg r) {
        if (!ra) { ld(rb, r); return; }
        ld(ra, r);
        o.put(alu(AluOp::Add, Size::L, gpr(rb), r));
    }
    /* the block ends before this instruction unless floor <= ea <= memsize - bytes */
    void check(Reg ea, uint32_t bytes, uint32_t pc) {
        o.put(aluImm(AluOp::Cmp, Size::L, floor, Ea::reg(ea)));
        uint32_t low = o.bcc(CC_CS);
        o.put(aluImm(AluOp::Cmp, Size::L, memsize - bytes, Ea::reg(ea)));
        uint32_t ok = o.bcc(CC_LS);
        o.bind(low);
        side_exit_here(pc);
        o.bind(ok);
    }
    Ea mem(Reg ea) const { return Ea::indexed(rMem, ea, 0, 0); }

    void load(unsigned bytes, bool sign, Reg ea, Reg d) {
        if (bytes == 4) { o.put(move(Size::L, mem(ea), Ea::reg(d))); return; }
        o.put(moveq(0, d));
        o.put(move(bytes == 2 ? Size::W : Size::B, mem(ea), Ea::reg(d)));
        if (sign) o.put(ext(Size::L, d));                           /* lha: word -> long */
    }
    void store(unsigned bytes, Reg v, Reg ea) {
        o.put(move(bytes == 4 ? Size::L : bytes == 2 ? Size::W : Size::B, Ea::reg(v), mem(ea)));
    }

    bool insn(uint32_t pc, uint32_t w, bool *ends);
    bool branch(uint32_t pc, uint32_t w);
};

/* the PPC rlw* mask */
uint32_t rlw_mask(unsigned mb, unsigned me)
{
    uint32_t a = 0xFFFFFFFFu >> mb, b = 0xFFFFFFFFu << (31 - me);
    return mb <= me ? (a & b) : (a | b);
}

/* one instruction; false: not translated (the block ends before it).
 * *ends: it was a branch, the block is complete. */
bool Tx::insn(uint32_t pc, uint32_t w, bool *ends)
{
    unsigned op = w >> 26, rd = (w >> 21) & 31, ra = (w >> 16) & 31, rb = (w >> 11) & 31;
    unsigned rc = w & 1;
    int32_t simm = int16_t(w & 0xFFFF);
    uint32_t uimm = w & 0xFFFF;
    *ends = false;

    switch (op) {
    case 7:   /* mulli */
        ld(ra, t0);
        o.put(mulLong(true, Size::L, Ea::immediate(uint32_t(simm)), t0));
        st(t0, rd);
        return true;
    case 8:   /* subfic: rD = SIMM - rA, CA */
        ld(ra, t0);
        o.put(unary(UnOp::Not, Size::L, Ea::reg(t0)));              /* ~a, zero-extended */
        imm(uint32_t(simm), t1);                                    /* the immediate, 32 bits */
        o.put(alu(AluOp::Add, Size::Q, Ea::reg(t1), t0));
        o.put(addq(false, Size::Q, 1, Ea::reg(t0)));
        st(t0, rd);
        set_ca_from_bit32(t0);
        return true;
    case 10: case 11: { /* cmpli, cmpi */
        if (w & 0x00200000u) return false;                          /* L = 1: 64-bit */
        ld(ra, t0);
        o.put(aluImm(AluOp::Cmp, Size::L, op == 11 ? uint32_t(simm) : uimm, Ea::reg(t0)));
        cr_from_flags(rd >> 2, op == 11);
        return true;
    }
    case 12: case 13: /* addic, addic. */
        ld(ra, t0);
        imm(uint32_t(simm), t1);
        o.put(alu(AluOp::Add, Size::Q, Ea::reg(t1), t0));
        st(t0, rd);
        if (op == 13) { o.put(move(Size::L, Ea::reg(t0), Ea::reg(t2))); rc0(t2); }
        set_ca_from_bit32(t0);
        return true;
    case 14: case 15: { /* addi, addis */
        uint32_t v = op == 14 ? uint32_t(simm) : uimm << 16;
        if (!ra) { imm(v, t0); st(t0, rd); return true; }
        ld(ra, t0);
        if (v) o.put(aluImm(AluOp::Add, Size::L, v, Ea::reg(t0)));
        st(t0, rd);
        return true;
    }
    case 16: case 18: case 19:
        if (!branch(pc, w)) {
            if (op == 19 && ((w >> 1) & 0x3FF) != 16 && ((w >> 1) & 0x3FF) != 528) break;
            return false;
        }
        *ends = true;
        return true;
    case 20: case 21: { /* rlwimi, rlwinm */
        unsigned sh = rb, mb = (w >> 6) & 31, me = (w >> 1) & 31;
        uint32_t m = rlw_mask(mb, me);
        ld(rd, t0);                                                 /* rS */
        rol(sh, t0, t1);
        o.put(aluImm(AluOp::And, Size::L, m, Ea::reg(t0)));
        if (op == 20) {
            ld(ra, t1);
            o.put(aluImm(AluOp::And, Size::L, ~m, Ea::reg(t1)));
            o.put(alu(AluOp::Or, Size::L, Ea::reg(t1), t0));
        }
        st(t0, ra);
        if (rc) rc0(t0);
        return true;
    }
    case 23: { /* rlwnm */
        unsigned mb = (w >> 6) & 31, me = (w >> 1) & 31;
        ld(rd, t0);
        ld(rb, t1);
        o.put(aluImm(AluOp::And, Size::L, 31, Ea::reg(t1)));
        o.put(shiftReg(ShiftOp::Ro, true, Size::L, t1, t0));
        o.put(aluImm(AluOp::And, Size::L, rlw_mask(mb, me), Ea::reg(t0)));
        st(t0, ra);
        if (rc) rc0(t0);
        return true;
    }
    case 24: case 25: case 26: case 27: case 28: case 29: { /* ori oris xori xoris andi. andis. */
        if (op == 24 && !rd && !ra && !uimm) return true;            /* nop */
        uint32_t v = (op & 1) ? uimm << 16 : uimm;
        AluOp a = op <= 25 ? AluOp::Or : op <= 27 ? AluOp::Eor : AluOp::And;
        ld(rd, t0);
        if (v || a == AluOp::And) o.put(aluImm(a, Size::L, v, Ea::reg(t0)));
        st(t0, ra);
        if (op >= 28) rc0(t0);
        return true;
    }
    case 31:
        break;
    case 32: case 33: case 34: case 35: case 40: case 41: case 42: case 43:
    case 36: case 37: case 38: case 39: case 44: case 45: { /* loads and stores, D form */
        static const uint8_t size[] = { 4, 4, 1, 1, 4, 4, 1, 1, 2, 2, 2, 2, 2, 2 };
        unsigned k = op - 32, bytes = size[k];
        bool store_ = (op >= 36 && op <= 39) || op == 44 || op == 45;
        bool update = op & 1;
        bool sign = op == 42 || op == 43;
        if (update && (!ra || (!store_ && ra == rd))) return false;
        ea_d(ra, simm, t0);
        check(t0, bytes, pc);
        if (store_) { ld(rd, t1); store(bytes, t1, t0); }
        else { load(bytes, sign, t0, t1); }
        if (update) st(t0, ra);
        if (!store_) st(t1, rd);
        return true;
    }
    case 46: case 47: { /* lmw, stmw */
        if (op == 46 && ra >= rd && ra) return false;
        ea_d(ra, simm, t0);
        check(t0, 4 * (32 - rd), pc);
        for (unsigned r = rd; r < 32; r++) {
            Ea m = Ea::indexed(rMem, t0, 0, int32_t(4 * (r - rd)));
            if (op == 46) { o.put(move(Size::L, m, Ea::reg(t1))); st(t1, r); }
            else { ld(r, t1); o.put(move(Size::L, Ea::reg(t1), m)); }
        }
        return true;
    }
    default:
        return false;
    }

    if (op == 19) { /* CR logic, mcrf, isync */
        unsigned xo = (w >> 1) & 0x3FF;
        if (xo == 150) return true;                                 /* isync */
        if (xo == 0) {                                              /* mcrf */
            unsigned bf = rd >> 2, bfa = ra >> 2;
            o.put(move(Size::L, fld(L->cr), Ea::reg(t3)));
            shl(28 - 4 * bfa, t3, t4, false);
            o.put(aluImm(AluOp::And, Size::L, 0xF, Ea::reg(t3)));
            set_crf(bf, t3);
            return true;
        }
        int kind;
        switch (xo) {
        case 257: kind = 0; break;   /* crand */
        case 449: kind = 1; break;   /* cror */
        case 193: kind = 2; break;   /* crxor */
        case 225: kind = 3; break;   /* crnand */
        case 33: kind = 4; break;    /* crnor */
        case 289: kind = 5; break;   /* creqv */
        case 129: kind = 6; break;   /* crandc */
        case 417: kind = 7; break;   /* crorc */
        default: return false;
        }
        /* t0 = bit A, t1 = bit B (0 or 1) */
        o.put(move(Size::L, fld(L->cr), Ea::reg(t2)));
        o.put(moveq(0, t0));
        o.put(bitImm(BitOp::Tst, 31 - ra, Ea::reg(t2)));
        uint32_t a0 = o.bcc(CC_EQ);
        o.put(moveq(1, t0));
        o.bind(a0);
        o.put(moveq(0, t1));
        o.put(bitImm(BitOp::Tst, 31 - rb, Ea::reg(t2)));
        uint32_t b0 = o.bcc(CC_EQ);
        o.put(moveq(1, t1));
        o.bind(b0);
        switch (kind) {
        case 0: case 3: o.put(alu(AluOp::And, Size::L, Ea::reg(t1), t0)); break;
        case 1: case 4: o.put(alu(AluOp::Or, Size::L, Ea::reg(t1), t0)); break;
        case 2: case 5: o.put(aluToEa(AluOp::Eor, Size::L, t1, Ea::reg(t0))); break;
        case 6: o.put(aluImm(AluOp::Eor, Size::L, 1, Ea::reg(t1))); o.put(alu(AluOp::And, Size::L, Ea::reg(t1), t0)); break;
        case 7: o.put(aluImm(AluOp::Eor, Size::L, 1, Ea::reg(t1))); o.put(alu(AluOp::Or, Size::L, Ea::reg(t1), t0)); break;
        }
        if (kind == 3 || kind == 4 || kind == 5) o.put(aluImm(AluOp::Eor, Size::L, 1, Ea::reg(t0)));
        o.put(bitImm(BitOp::Clr, 31 - rd, Ea::reg(t2)));
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t0)));
        uint32_t z = o.bcc(CC_EQ);
        o.put(bitImm(BitOp::Set, 31 - rd, Ea::reg(t2)));
        o.bind(z);
        o.put(move(Size::L, Ea::reg(t2), fld(L->cr)));
        return true;
    }

    /* opcode 31 */
    unsigned xo = (w >> 1) & 0x3FF;
    bool oe = (w >> 10) & 1;
    switch (xo) {
    case 0: case 32: { /* cmp, cmpl */
        if (w & 0x00200000u) return false;
        ld(ra, t0);
        o.put(alu(AluOp::Cmp, Size::L, gpr(rb), t0));
        cr_from_flags(rd >> 2, xo == 0);
        return true;
    }
    case 19:   /* mfcr */
        o.put(move(Size::L, fld(L->cr), Ea::reg(t0)));
        st(t0, rd);
        return true;
    case 144: { /* mtcrf */
        unsigned fxm = (w >> 12) & 0xFF;
        uint32_t m = 0;
        for (unsigned f = 0; f < 8; f++)
            if (fxm & (0x80u >> f)) m |= 0xFu << (28 - 4 * f);
        ld(rd, t0);
        if (m != 0xFFFFFFFFu) {
            o.put(aluImm(AluOp::And, Size::L, m, Ea::reg(t0)));
            o.put(move(Size::L, fld(L->cr), Ea::reg(t1)));
            o.put(aluImm(AluOp::And, Size::L, ~m, Ea::reg(t1)));
            o.put(alu(AluOp::Or, Size::L, Ea::reg(t1), t0));
        }
        o.put(move(Size::L, Ea::reg(t0), fld(L->cr)));
        return true;
    }
    case 339: case 467: { /* mfspr, mtspr */
        unsigned spr = (rb << 5) | ra;
        uint32_t off = spr == 8 ? L->lr : spr == 9 ? L->ctr : spr == 1 ? L->xer : 0xFFFFFFFFu;
        if (off == 0xFFFFFFFFu) return false;
        if (xo == 339) { o.put(move(Size::L, fld(off), Ea::reg(t0))); st(t0, rd); }
        else { ld(rd, t0); o.put(move(Size::L, Ea::reg(t0), fld(off))); }
        return true;
    }
    case 598: case 854: case 278: case 246: case 86: case 54:
        return true;   /* sync eieio dcbt dcbtst dcbf dcbst */
    }
    /* XO-form arithmetic (a 9-bit opcode; bit 10 is OE): the overflow forms
     * go to the interpreter.  In X forms that bit is part of the opcode. */
    switch (xo & 0x1FF) {
    case 266: case 40: case 104: case 10: case 138: case 202: case 234: case 8:
    case 136: case 200: case 232: case 235: case 491: case 459:
        if (oe) return false;
        break;
    case 75: case 11:                                               /* mulhw(u): bit 10 reserved */
        if (oe) return false;                                       /* (an invalid form: the interpreter) */
        break;
    default:
        goto xform;
    }
    switch (xo & 0x1FF) {
    case 266: case 40: /* add, subf (rB - rA) */
        ld(xo == 266 ? ra : rb, t0);
        o.put(alu(xo == 266 ? AluOp::Add : AluOp::Sub, Size::L, gpr(xo == 266 ? rb : ra), t0));
        st(t0, rd);
        if (rc) rc0(t0);
        return true;
    case 104: /* neg */
        ld(ra, t0);
        o.put(unary(UnOp::Neg, Size::L, Ea::reg(t0)));
        st(t0, rd);
        if (rc) rc0(t0);
        return true;
    case 10: case 138: case 202: case 234: /* addc, adde, addze, addme: 64-bit sum, CA = bit 32 */
    case 8: case 136: case 200: case 232: { /* subfc, subfe, subfze, subfme: ~rA + ... */
        bool sub = xo == 8 || xo == 136 || xo == 200 || xo == 232;
        ld(ra, t0);
        if (sub) o.put(unary(UnOp::Not, Size::L, Ea::reg(t0)));
        if (xo == 10 || xo == 138 || xo == 8 || xo == 136) {
            ld(rb, t1);
            o.put(alu(AluOp::Add, Size::Q, Ea::reg(t1), t0));
        }
        if (xo == 234 || xo == 232) {                               /* + 0xFFFFFFFF */
            imm(0xFFFFFFFFu, t1);
            o.put(alu(AluOp::Add, Size::Q, Ea::reg(t1), t0));
        }
        if (xo == 8) o.put(addq(false, Size::Q, 1, Ea::reg(t0)));   /* subfc: + 1 */
        else if (xo != 10) {                                        /* the others: + CA */
            get_ca(t1);
            o.put(alu(AluOp::Add, Size::Q, Ea::reg(t1), t0));
        }
        st(t0, rd);
        if (rc) { o.put(move(Size::L, Ea::reg(t0), Ea::reg(t2))); rc0(t2); }
        set_ca_from_bit32(t0);
        return true;
    }
    case 235: /* mullw */
        ld(ra, t0);
        o.put(mulLong(true, Size::L, gpr(rb), t0));
        st(t0, rd);
        if (rc) rc0(t0);
        return true;
    case 75: case 11: /* mulhw, mulhwu: 64-bit product, the high half */
        ld(ra, t0);
        ld(rb, t1);
        if (xo == 75) { o.put(ext(Size::Q, t0)); o.put(ext(Size::Q, t1)); }
        o.put(mulLong(xo == 75, Size::Q, Ea::reg(t1), t0));
        o.put(swapHalves(t0));
        o.put(move(Size::L, Ea::reg(t0), Ea::reg(t0)));             /* the low half: clear 63-32 */
        st(t0, rd);
        if (rc) rc0(t0);
        return true;
    case 491: case 459: { /* divw, divwu: zero (and INT_MIN / -1) to the interpreter */
        ld(rb, t1);
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t1)));
        uint32_t nz = o.bcc(CC_NE);
        side_exit_here(pc);
        o.bind(nz);
        ld(ra, t0);
        if (xo == 491) {
            o.put(aluImm(AluOp::Cmp, Size::L, 0xFFFFFFFFu, Ea::reg(t1)));
            uint32_t ok1 = o.bcc(CC_NE);
            o.put(aluImm(AluOp::Cmp, Size::L, 0x80000000u, Ea::reg(t0)));
            uint32_t ok2 = o.bcc(CC_NE);
            side_exit_here(pc);
            o.bind(ok1);
            o.bind(ok2);
        }
        o.put(divLong(xo == 491, Size::L, Ea::reg(t1), t0));
        st(t0, rd);
        if (rc) rc0(t0);
        return true;
    }
    }
xform:
    switch (xo) {
    case 28: case 60: case 444: case 412: case 316: case 124: case 476: case 284: { /* and andc or orc xor nor nand eqv */
        ld(rd, t0);                                                 /* rS */
        ld(rb, t1);
        if (xo == 60 || xo == 412) o.put(unary(UnOp::Not, Size::L, Ea::reg(t1)));
        if (xo == 28 || xo == 60 || xo == 476) o.put(alu(AluOp::And, Size::L, Ea::reg(t1), t0));
        else if (xo == 444 || xo == 412 || xo == 124) o.put(alu(AluOp::Or, Size::L, Ea::reg(t1), t0));
        else o.put(aluToEa(AluOp::Eor, Size::L, t1, Ea::reg(t0)));
        if (xo == 124 || xo == 476 || xo == 284) o.put(unary(UnOp::Not, Size::L, Ea::reg(t0)));
        st(t0, ra);
        if (rc) rc0(t0);
        return true;
    }
    case 954: case 922: /* extsb, extsh */
        ld(rd, t0);
        o.put(ext(Size::L, t0, xo == 954));
        st(t0, ra);
        if (rc) rc0(t0);
        return true;
    case 26: { /* cntlzw: binary search */
        ld(rd, t0);
        o.put(moveq(32, t1));
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t0)));
        uint32_t zero = o.bcc(CC_EQ);
        o.put(moveq(0, t1));
        static const uint32_t lim[] = { 0xFFFFu, 0xFFFFFFu, 0xFFFFFFFu, 0x3FFFFFFFu, 0x7FFFFFFFu };
        static const unsigned add[] = { 16, 8, 4, 2, 1 };
        for (unsigned i = 0; i < 5; i++) {
            o.put(aluImm(AluOp::Cmp, Size::L, lim[i], Ea::reg(t0)));
            uint32_t skip = o.bcc(CC_HI);
            o.put(aluImm(AluOp::Add, Size::L, add[i], Ea::reg(t1)));
            shl(add[i], t0, t2, true);
            o.bind(skip);
        }
        o.bind(zero);
        st(t1, ra);
        if (rc) rc0(t1);
        return true;
    }
    case 24: case 536: { /* slw, srw: count rB & 63, 32..63 give 0 */
        ld(rd, t0);
        ld(rb, t1);
        o.put(aluImm(AluOp::And, Size::L, 63, Ea::reg(t1)));
        o.put(aluImm(AluOp::Cmp, Size::L, 31, Ea::reg(t1)));
        uint32_t small = o.bcc(CC_LS);
        o.put(moveq(0, t0));
        uint32_t done = o.bcc(CC_T);
        o.bind(small);
        o.put(shiftReg(ShiftOp::Ls, xo == 24, Size::L, t1, t0));
        o.bind(done);
        st(t0, ra);
        if (rc) rc0(t0);
        return true;
    }
    case 824: { /* srawi: CA = negative and 1-bits shifted out */
        unsigned sh = rb;
        ld(rd, t0);
        if (!sh) {
            st(t0, ra);
            o.put(move(Size::L, fld(L->xer), Ea::reg(t4)));
            o.put(bitImm(BitOp::Clr, 29, Ea::reg(t4)));
            o.put(move(Size::L, Ea::reg(t4), fld(L->xer)));
            if (rc) rc0(t0);
            return true;
        }
        o.put(move(Size::L, Ea::reg(t0), Ea::reg(t1)));
        o.put(aluImm(AluOp::And, Size::L, (1u << sh) - 1u, Ea::reg(t1)));
        o.put(moveq(0, t2));
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t0)));
        uint32_t pos = o.bcc(CC_PL);
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t1)));
        uint32_t none = o.bcc(CC_EQ);
        o.put(moveq(1, t2));
        o.bind(pos);
        o.bind(none);
        shl(sh, t0, t1, false, ShiftOp::As);
        st(t0, ra);
        o.put(move(Size::L, fld(L->xer), Ea::reg(t4)));
        o.put(bitImm(BitOp::Clr, 29, Ea::reg(t4)));
        o.put(unary(UnOp::Tst, Size::L, Ea::reg(t2)));
        uint32_t noca = o.bcc(CC_EQ);
        o.put(bitImm(BitOp::Set, 29, Ea::reg(t4)));
        o.bind(noca);
        o.put(move(Size::L, Ea::reg(t4), fld(L->xer)));
        if (rc) rc0(t0);
        return true;
    }
    /* indexed loads and stores */
    case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375:
    case 151: case 183: case 215: case 247: case 407: case 439: {
        unsigned bytes; bool store_, update = false, sign = false;
        switch (xo) {
        case 23: bytes = 4; store_ = false; break;              /* lwzx */
        case 55: bytes = 4; store_ = false; update = true; break;
        case 87: bytes = 1; store_ = false; break;              /* lbzx */
        case 119: bytes = 1; store_ = false; update = true; break;
        case 279: bytes = 2; store_ = false; break;             /* lhzx */
        case 311: bytes = 2; store_ = false; update = true; break;
        case 343: bytes = 2; store_ = false; sign = true; break; /* lhax */
        case 375: bytes = 2; store_ = false; sign = true; update = true; break;
        case 151: bytes = 4; store_ = true; break;               /* stwx */
        case 183: bytes = 4; store_ = true; update = true; break;
        case 215: bytes = 1; store_ = true; break;               /* stbx */
        case 247: bytes = 1; store_ = true; update = true; break;
        case 407: bytes = 2; store_ = true; break;               /* sthx */
        default: bytes = 2; store_ = true; update = true; break;
        }
        if (update && (!ra || (!store_ && ra == rd))) return false;
        ea_x(ra, rb, t0);
        check(t0, bytes, pc);
        if (store_) { ld(rd, t1); store(bytes, t1, t0); }
        else load(bytes, sign, t0, t1);
        if (update) st(t0, ra);
        if (!store_) st(t1, rd);
        return true;
    }
    }
    return false;
}

/* branches: b, bc, bclr, bcctr.  false: not translated */
bool Tx::branch(uint32_t pc, uint32_t w)
{
    unsigned op = w >> 26, lk = w & 1;
    unsigned count = n + 1;
    if (op == 18) {
        int32_t li = int32_t(w & 0x03FFFFFCu);
        if (li & 0x02000000) li |= int32_t(0xFC000000u);
        uint32_t target = (w & 2) ? uint32_t(li) : pc + uint32_t(li);
        if (lk) { imm(pc + 4, t0); o.put(move(Size::L, Ea::reg(t0), fld(L->lr))); }
        exit_imm(target, count);
        return true;
    }
    unsigned bo = (w >> 21) & 31, bi = (w >> 16) & 31;
    unsigned xo = (w >> 1) & 0x3FF;
    if (op == 19 && xo != 16 && xo != 528) return false;
    if (op == 19 && xo == 528 && !(bo & 4)) return false;           /* bcctr with CTR decrement: invalid */
    /* the target: t2 for bclr/bcctr (read before LR changes) */
    uint32_t target = 0;
    if (op == 16) {
        int32_t bd = int32_t(w & 0xFFFCu);
        if (bd & 0x8000) bd |= int32_t(0xFFFF0000u);
        target = (w & 2) ? uint32_t(bd) : pc + uint32_t(bd);
    } else {
        /* unchanged, as the interpreter: QRXMorphOS' HLE addresses use the low bits */
        o.put(move(Size::L, fld(xo == 16 ? L->lr : L->ctr), Ea::reg(t2)));
    }
    if (lk) { imm(pc + 4, t0); o.put(move(Size::L, Ea::reg(t0), fld(L->lr))); }
    uint32_t nottaken[2];
    unsigned nn = 0;
    if (!(bo & 4)) {                                                /* CTR -= 1, test it */
        o.put(move(Size::L, fld(L->ctr), Ea::reg(t0)));
        o.put(addq(true, Size::L, 1, Ea::reg(t0)));
        o.put(move(Size::L, Ea::reg(t0), fld(L->ctr)));
        nottaken[nn++] = o.bcc((bo & 2) ? CC_NE : CC_EQ);           /* bit 2 set: branch if CTR == 0 */
    }
    if (!(bo & 16)) {                                               /* the CR bit */
        o.put(move(Size::L, fld(L->cr), Ea::reg(t1)));
        o.put(bitImm(BitOp::Tst, 31 - bi, Ea::reg(t1)));
        nottaken[nn++] = o.bcc((bo & 8) ? CC_EQ : CC_NE);           /* want 1: not taken if 0 */
    }
    if (op == 16) exit_imm(target, count);
    else exit_reg(t2, count);
    for (unsigned k = 0; k < nn; k++) o.bind(nottaken[k]);
    if (nn) exit_imm(pc + 4, count);
    return true;
}

}  // namespace

/* ------------------------------------------------------------------ C API */

extern "C" {

qrx_jit64_t *qrx_jit64_new(void *arena, uint32_t arena_size)
{
    qrx_jit64_t *j = (qrx_jit64_t *)calloc(1, sizeof(qrx_jit64_t));
    if (!j)
        return NULL;
    j->arena = (uint8_t *)arena;
    j->size = arena_size;
    j->lay.gpr = (uint32_t)offsetof(qrx_ppc_t, cpu.gpr);
    j->lay.pc = (uint32_t)offsetof(qrx_ppc_t, cpu.pc);
    j->lay.lr = (uint32_t)offsetof(qrx_ppc_t, cpu.lr);
    j->lay.ctr = (uint32_t)offsetof(qrx_ppc_t, cpu.ctr);
    j->lay.cr = (uint32_t)offsetof(qrx_ppc_t, cpu.cr);
    j->lay.xer = (uint32_t)offsetof(qrx_ppc_t, cpu.xer);
    j->lay.mem_data = (uint32_t)offsetof(qrx_ppc_t, mem.data);
    qrx_jit64_flush(j);
    j->st.flushes = 0;
    return j;
}

void qrx_jit64_set_layout(qrx_jit64_t *j, const qrx_jit64_layout_t *l)
{
    j->lay = *l;
    qrx_jit64_flush(j);
}

void qrx_jit64_free(qrx_jit64_t *j)
{
    if (j) {
        free(j->nodes);
        free(j->pend);
        free(j->refs);
    }
    free(j);
}

static unsigned chain_slot(uint32_t pc) { return (pc >> 2 ^ pc >> 20) & ((1u << kChainBits) - 1u); }

/* the node of pc, or NULL */
static JNode *chain_find(qrx_jit64_t *j, uint32_t pc)
{
    uint32_t k = j->heads[chain_slot(pc)];
    while (k) {
        JNode *nd = &j->nodes[k - 1];
        if (nd->pc == pc)
            return nd;
        k = nd->next;
    }
    return NULL;
}

/* a new node for pc (false: no memory) */
static bool chain_add(qrx_jit64_t *j, uint32_t pc, uint32_t off, uint32_t ninsns)
{
    unsigned h = chain_slot(pc);
    if (j->nnodes == j->cap) {
        uint32_t cap = j->cap ? j->cap * 2u : 65536u;
        JNode *n = (JNode *)realloc(j->nodes, (size_t)cap * sizeof(JNode));
        if (!n)
            return false;
        j->nodes = n;
        j->cap = cap;
    }
    JNode *nd = &j->nodes[j->nnodes++];
    nd->pc = pc;
    nd->off = off;
    nd->ninsns = ninsns;
    nd->next = j->heads[h];
    j->heads[h] = j->nnodes;
    return true;
}

void qrx_jit64_flush(qrx_jit64_t *j)
{
    for (unsigned i = 0; i < (1u << kHashBits); i++)
        j->table[i].pc = kNoBlock;
    memset(j->heads, 0, sizeof(j->heads));
    j->nnodes = 0;
    memset(j->pheads, 0, sizeof(j->pheads));
    j->npend = 0;
    memset(j->rheads, 0, sizeof(j->rheads));
    j->nrefs = 0;
    j->used = 0;
    j->st.flushes++;
}

static void pend_add(qrx_jit64_t *j, uint32_t target, uint32_t stub)
{
    unsigned h = (target >> 2) & ((1u << kPendBits) - 1u);
    if (j->npend == j->pcap) {
        uint32_t cap = j->pcap ? j->pcap * 2u : 16384u;
        Pend *n = (Pend *)realloc(j->pend, (size_t)cap * sizeof(Pend));
        if (!n)
            return;                     /* that exit just stays unchained */
        j->pend = n;
        j->pcap = cap;
    }
    Pend *pd = &j->pend[j->npend++];
    pd->target = target;
    pd->stub = stub;
    pd->next = j->pheads[h];
    j->pheads[h] = j->npend;
}

/* the blocks of each 4 KB code page, for invalidating a range */
static void ref_add(qrx_jit64_t *j, uint32_t page, uint32_t node)
{
    unsigned h = page & ((1u << kPendBits) - 1u);
    if (j->nrefs == j->rcap) {
        uint32_t cap = j->rcap ? j->rcap * 2u : 65536u;
        Pend *n = (Pend *)realloc(j->refs, (size_t)cap * sizeof(Pend));
        if (!n)
            return;
        j->refs = n;
        j->rcap = cap;
    }
    Pend *r = &j->refs[j->nrefs++];
    r->target = page;
    r->stub = node;
    r->next = j->rheads[h];
    j->rheads[h] = j->nrefs;
}

/* BRA.L at stub (arena offset) to the arena offset entry */
static void patch_branch(qrx_jit64_t *j, uint32_t stub, uint32_t entry)
{
    uint8_t *b = j->arena + stub;
    int32_t d = int32_t(entry) - int32_t(stub + 2);
    b[0] = 0x60; b[1] = 0xFF;
    b[2] = uint8_t(uint32_t(d) >> 24); b[3] = uint8_t(uint32_t(d) >> 16);
    b[4] = uint8_t(uint32_t(d) >> 8); b[5] = uint8_t(d);
}

/* the block at pc exists now: the exits waiting for it jump there.
 * Returns the lowest and highest patched offsets (for the cache flush). */
static void pend_resolve(qrx_jit64_t *j, uint32_t pc, uint32_t entry, uint32_t *lo, uint32_t *hi)
{
    uint32_t k = j->pheads[(pc >> 2) & ((1u << kPendBits) - 1u)];
    *lo = 0xFFFFFFFFu;
    *hi = 0;
    while (k) {
        Pend *pd = &j->pend[k - 1];
        if (pd->target == pc) {
            patch_branch(j, pd->stub, entry);
            pd->target = kNoBlock;
            if (pd->stub < *lo) *lo = pd->stub;
            if (pd->stub + 6u > *hi) *hi = pd->stub + 6u;
        }
        k = pd->next;
    }
}

/* the block at node k is out of date: its chain entry becomes "back to
 * the dispatcher at its pc" (blocks already chained to it get there), and
 * the tables forget it so the next run translates the new code */
static void kill_node(qrx_jit64_t *j, uint32_t k)
{
    JNode *nd = &j->nodes[k];
    uint32_t pc = nd->pc;
    Out o;
    o.buf = j->arena + nd->off + j->prologue;
    o.cap = 32;
    o.len = 0;
    o.bad = false;
    o.put(move(Size::L, Ea::immediate(pc), Ea::disp32(rCtx, int32_t(j->lay.pc))));
    o.put(move(Size::L, Ea::reg(rCount), Ea::reg(D(0))));
    o.put(rts());
#ifdef JIT64_NATIVE
    CacheClearE((APTR)o.buf, o.len, CACRF_ClearI | CACRF_ClearD);
#endif
    if (j->table[slot(pc)].pc == pc)
        j->table[slot(pc)].pc = kNoBlock;
    uint32_t *link = &j->heads[chain_slot(pc)];
    while (*link) {
        if (*link - 1u == k) {
            *link = nd->next;
            break;
        }
        link = &j->nodes[*link - 1u].next;
    }
    nd->pc = kNoBlock;
    j->st.invalidated++;
}

int32_t Tx::chain_entry(uint32_t pc)
{
    if (pc == pc0)
        return int32_t(start + prologue);           /* a loop to itself */
    JNode *nd = chain_find(J, pc);
    if (!nd || !nd->ninsns)
        return -1;
    return int32_t(nd->off + J->prologue);
}

void qrx_jit64_invalidate(qrx_jit64_t *j, uint32_t addr, uint32_t len)
{
    uint32_t lo = addr, hi = addr + len < addr ? 0xFFFFFFFFu : addr + len;
    if (!len)
        return;
    if (len >= (16u << 20)) {           /* most of the program: start over */
        qrx_jit64_flush(j);
        return;
    }
    for (uint32_t page = lo >> 12; page <= (hi - 1u) >> 12; page++) {
        uint32_t r = j->rheads[page & ((1u << kPendBits) - 1u)];
        while (r) {
            Pend *ref = &j->refs[r - 1];
            if (ref->target == page) {
                JNode *nd = &j->nodes[ref->stub];
                if (nd->pc != kNoBlock && nd->ninsns && nd->pc < hi && nd->pc + 4u * nd->ninsns > lo)
                    kill_node(j, ref->stub);
            }
            r = ref->next;
        }
        if (page == 0xFFFFFu)
            break;
    }
}

const uint8_t *qrx_jit64_translate(qrx_jit64_t *j, const qrx_ppc_t *p, uint32_t pc,
                                   uint32_t *ninsns, uint32_t *nbytes)
{
    Tx t;
    uint32_t start, cur = pc;
    bool ends = false;
    j->st.tries++;
    *ninsns = 0;
    *nbytes = 0;
    if (j->size - j->used < 8192u)
        qrx_jit64_flush(j);
    /* each block in 256-byte granules of its own: the EC64 engine tracks the
     * code it translated in 256-byte granules (QEC64_CODE_SHIFT), and every
     * store into one drops what it translated there.  Writing a new block next
     * to a running one cost that one's translation every time. */
    start = (j->used + 255u) & ~255u;
    if (start >= j->size || j->size - start < 8192u) {
        qrx_jit64_flush(j);
        start = 0;
    }
    t.o.buf = j->arena + start;
    t.o.cap = j->size - start;
    t.o.len = 0;
    t.o.bad = false;
    t.L = &j->lay;
    t.floor = p->access_floor ? p->access_floor : 0x1000u;
    t.memsize = p->mem.size;
    t.pc0 = pc;
    t.n = 0;
    t.J = j;
    t.start = start;
    t.nlinks = 0;
    /* prologue: A0 = p (the argument), A1 = p->mem.data, D11 = 0; chained
     * blocks enter after it */
    t.o.put(move(Size::Q, Ea::disp32(A(7), 8), Ea::reg(rCtx)));
    t.o.put(move(Size::Q, Ea::disp32(rCtx, int32_t(j->lay.mem_data)), Ea::reg(rMem)));
    t.o.put(moveq(0, rCount));
    t.prologue = j->prologue = t.o.len;
    while (t.n < kMaxBlockInsns && !ends) {
        uint32_t mark = t.o.len;
        if (cur < t.floor || cur > p->mem.size - 4u || (cur & 3u))
            break;
        if (!t.insn(cur, rd32(p, cur), &ends) || t.o.bad) {
            t.o.len = mark;
            t.o.bad = false;
            ends = false;
            break;
        }
        t.n++;
        cur += 4;
        if (t.o.cap - t.o.len < 4096u)
            break;
    }
    if (!t.n)
        return NULL;
    if (!ends)
        t.exit_imm(cur, t.n);
    if (t.o.bad)
        return NULL;
    j->used = start + t.o.len;
    for (unsigned k = 0; k < t.nlinks; k++)
        pend_add(j, t.links[k].target, t.links[k].stub);
    j->st.blocks++;
    j->st.translated_insns += t.n;
    *ninsns = t.n;
    *nbytes = t.o.len;
    return j->arena + start;
}

void qrx_jit64_get_stats(const qrx_jit64_t *j, qrx_jit64_stats_t *s)
{
    *s = j->st;
}

unsigned qrx_jit64_top_interp(const qrx_jit64_t *j, uint32_t *ops, uint32_t *counts, unsigned max)
{
    unsigned n = 0;
    for (uint32_t i = 0; i < 64u * 1024u; i++) {
        uint32_t c = j->interp_ops[i];
        unsigned k;
        if (!c)
            continue;
        for (k = n; k > 0 && counts[k - 1] < c; k--) {
            if (k < max) { ops[k] = ops[k - 1]; counts[k] = counts[k - 1]; }
        }
        if (k < max) {
            ops[k] = i;
            counts[k] = c;
            if (n < max) n++;
        }
    }
    return n;
}

qrx_ppc_status_t qrx_ppc_run_jit64(qrx_ppc_t *p, qrx_jit64_t *j, uint32_t max_insns)
{
#ifdef JIT64_NATIVE
    typedef uint32_t (*block_fn)(qrx_ppc_t *);
    uint32_t done = 0;
    p->insns = 0;
    while (done < max_insns) {
        uint32_t pc = p->cpu.pc;
        Entry *e = &j->table[slot(pc)];
        if (e->pc != pc) {                  /* not in the front table: the chains */
            JNode *nd = chain_find(j, pc);
            j->st.lookups_missed++;
            e->pc = pc;
            e->ninsns = nd ? nd->ninsns : 0;
            e->off = nd ? nd->off : 0;
            e->count = nd ? (nd->ninsns ? 0 : kDead) : 0;
        }
        if (!e->ninsns && e->count != kDead && ++e->count >= kHot) {   /* hot: translate */
            uint32_t n = 0, bytes;
            const uint8_t *code = NULL;
            JNode *nd;
            if (pc >= (p->access_floor ? p->access_floor : 0x1000u) && pc <= p->mem.size - 4u && !(pc & 3u)) {
                /* (no timing here: two gettimeofday calls per translation slowed
                 * BlueFox by a quarter; --jitbench measures the translator) */
                code = qrx_jit64_translate(j, p, pc, &n, &bytes);   /* (may flush everything) */
                if (code)
                    CacheClearE((APTR)code, bytes, CACRF_ClearI | CACRF_ClearD);
            }
            if (!chain_add(j, pc, code ? (uint32_t)(code - j->arena) : 0, code ? n : 0))
                qrx_jit64_flush(j);
            else if (code) {                /* chain the exits that wait for it */
                uint32_t lo, hi, pg;
                for (pg = pc >> 12; pg <= (pc + 4u * n - 1u) >> 12; pg++)
                    ref_add(j, pg, j->nnodes - 1u);
                pend_resolve(j, pc, (uint32_t)(code - j->arena) + j->prologue, &lo, &hi);
                if (lo < hi)
                    CacheClearE((APTR)(j->arena + lo), hi - lo, CACRF_ClearI | CACRF_ClearD);
            }
            nd = chain_find(j, pc);
            e = &j->table[slot(pc)];
            e->pc = pc;
            e->ninsns = nd ? nd->ninsns : 0;
            e->off = nd ? nd->off : 0;
            e->count = e->ninsns ? 0 : kDead;
        }
        if (e->ninsns) {
            uint32_t ran = ((block_fn)(void *)(j->arena + e->off))(p);
            done += ran;
            j->st.block_runs++;
            j->st.jit_insns += ran;
            if (ran)
                continue;
        }
        /* the interpreter: cold code to the end of its basic block (its next
         * block start is counted then), an untranslatable instruction alone */
        {
            bool cold = e->count != kDead;
            for (;;) {
                uint32_t ipc = p->cpu.pc;
                uint32_t w = (ipc >= 0x1000u && ipc <= p->mem.size - 4u)
                                 ? (uint32_t)p->mem.data[ipc] << 24 | (uint32_t)p->mem.data[ipc + 1] << 16 |
                                   (uint32_t)p->mem.data[ipc + 2] << 8 | p->mem.data[ipc + 3]
                                 : 0;
                qrx_ppc_status_t s = qrx_ppc_step(p);
                unsigned op = w >> 26;
                done++;
                j->st.interp_insns++;
                j->interp_ops[op * 1024u + ((op == 31 || op == 19 || op == 63 || op == 59) ? (w >> 1) & 0x3FFu : 0)]++;
                if (op == 31 && ((w >> 1) & 0x3FF) == 982) {         /* icbi: that line changed */
                    uint32_t ra = (w >> 16) & 31, rb = (w >> 11) & 31;
                    uint32_t ea = (ra ? p->cpu.gpr[ra] : 0) + p->cpu.gpr[rb];
                    qrx_jit64_invalidate(j, ea & ~31u, 32);
                }
                if (s != QRX_PPC_OK) {
                    p->insns = done;
                    p->tb += done;
                    return s;
                }
                if (!cold || op == 16 || op == 17 || op == 18 || op == 19 || done >= max_insns)
                    break;
            }
        }
    }
    p->insns = done;
    p->tb += done;
    p->status = QRX_PPC_OK;
    return QRX_PPC_OK;
#else
    (void)j;
    return qrx_ppc_run(p, max_insns);
#endif
}

}  /* extern "C" */
