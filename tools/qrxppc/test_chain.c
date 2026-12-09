/*
 * Chaining stress test of the PPC JIT (x86-64 and AArch64) against QRXPPC's interpreter:
 * a program of many small blocks with branches between them (loops), run in many calls on the
 * same translations with random budgets and without a flush between them, its code now and then
 * rewritten (with qrx_a64_invalidate, as icbi/CacheClearE do).  After each call the interpreter
 * runs as many instructions as the JIT did (chained blocks may run past the budget) on its own
 * copy, and registers and memory must agree.
 *   test_chain [programs] [far]
 * far: the program is three parts 4 MB apart (the same slots of the block table, so each
 * translation pushes out another), each ending in a branch to the next, and the translations
 * stay from one program to the next: a new program is announced with qrx_a64_invalidate over
 * its code only, as a program loading code would (BlueFox's JavaScript JIT does that all day).
 */
#include "qrx_ppc_a64.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMSIZE 0x1000000u
#define CODE 0x80000u   /* out of reach of the random stores (r30 + d) */
#define NPART 3u
#define PART 0x400000u  /* far: the parts at CODE + k * PART (4 MB: the same block table slots) */

static uint32_t seed = 12345;
static uint32_t rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 1 ^ seed << 17; }

static uint32_t val(void)
{
    static const uint32_t edge[] = { 0, 1, 2, 31, 32, 33, 63, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu,
                                     0x8000, 0xFFFF, 0x10000, 0x80, 0xFF, 0x12345678, 0xDEADBEEF };
    return rnd() % 3 ? rnd() : edge[rnd() % (sizeof(edge) / sizeof(edge[0]))];
}

/* as test_jit64.cpp: base registers r30/r31 point into memory */
static uint32_t rand_insn(void)
{
    unsigned d = 3 + rnd() % 27, a = 3 + rnd() % 27, b = 3 + rnd() % 27, rc = rnd() & 1;
    uint32_t simm = rnd() & 0xFFFF;
    switch (rnd() % 46) {
    case 0: return 14u << 26 | d << 21 | a << 16 | simm;
    case 1: return 15u << 26 | d << 21 | a << 16 | simm;
    case 2: return (12u + rc) << 26 | d << 21 | a << 16 | simm;
    case 3: return 8u << 26 | d << 21 | a << 16 | simm;
    case 4: return 7u << 26 | d << 21 | a << 16 | simm;
    case 5: return (24u + rnd() % 6) << 26 | d << 21 | a << 16 | simm;
    case 6: return 11u << 26 | (rnd() % 8) << 23 | a << 16 | simm;
    case 7: return 10u << 26 | (rnd() % 8) << 23 | a << 16 | simm;
    case 8: return 31u << 26 | (rnd() % 8) << 23 | a << 16 | b << 11 | 0 << 1;
    case 9: return 31u << 26 | (rnd() % 8) << 23 | a << 16 | b << 11 | 32 << 1;
    case 10: case 11: case 12: {
        static const unsigned xo[] = { 266, 40, 104, 10, 138, 202, 234, 8, 136, 200, 232, 235, 75, 11, 491, 459 };
        return 31u << 26 | d << 21 | a << 16 | b << 11 | xo[rnd() % 16] << 1 | rc;
    }
    case 13: case 14: {
        static const unsigned xo[] = { 28, 60, 444, 412, 316, 124, 476, 284, 954, 922, 26, 24, 536, 824 };
        return 31u << 26 | d << 21 | a << 16 | b << 11 | xo[rnd() % 14] << 1 | rc;
    }
    case 15: case 16: return (20u + rnd() % 2) << 26 | d << 21 | a << 16 | b << 11 | (rnd() % 32) << 6 | (rnd() % 32) << 1 | rc;
    case 17: return 23u << 26 | d << 21 | a << 16 | b << 11 | (rnd() % 32) << 6 | (rnd() % 32) << 1 | rc;
    case 18: {
        static const unsigned xo[] = { 257, 449, 193, 225, 33, 289, 129, 417 };
        return 19u << 26 | (rnd() % 32) << 21 | (rnd() % 32) << 16 | (rnd() % 32) << 11 | xo[rnd() % 8] << 1;
    }
    case 19: return 19u << 26 | (rnd() % 8) << 23 | (rnd() % 8) << 18;
    case 20: return 31u << 26 | d << 21 | 19 << 1;
    case 21: return 31u << 26 | d << 21 | (rnd() & 0xFF) << 12 | 144 << 1;
    case 22: { unsigned spr = (rnd() % 3 == 0) ? 1 : 8 + rnd() % 2;
               return 31u << 26 | d << 21 | (spr & 31) << 16 | (spr >> 5) << 11 | (rnd() & 1 ? 339 : 467) << 1; }
    case 23: case 24: case 25: case 26: case 27: case 28: {
        static const unsigned ops[] = { 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45 };
        unsigned o = ops[rnd() % 14];
        unsigned rt = 3 + rnd() % 26;
        if ((o & 1) && !(o >= 36 && o <= 39) && o != 44 && o != 45 && rt == 30) rt = 5;
        return o << 26 | rt << 21 | 30u << 16 | (rnd() % 2000 - 1000 + 0x10000) % 0x10000;
    }
    case 29: case 30: {
        static const unsigned xo[] = { 23, 55, 87, 119, 279, 311, 343, 375, 151, 183, 215, 247, 407, 439 };
        unsigned x = xo[rnd() % 14], rt = 3 + rnd() % 26;
        if (rt == 30) rt = 6;
        return 31u << 26 | rt << 21 | 30u << 16 | 31u << 11 | x << 1;
    }
    case 31: return 47u << 26 | (24 + rnd() % 6) << 21 | 30u << 16 | (rnd() % 64) * 4;
    case 32: return 46u << 26 | (24 + rnd() % 5) << 21 | 30u << 16 | (rnd() % 64) * 4;
    case 33: return 31u << 26 | 598 << 1;
    case 34: return 19u << 26 | 150 << 1;
    default: {
        static const unsigned xo[] = { 266, 40, 28, 444, 316, 24, 536 };
        return 31u << 26 | d << 21 | a << 16 | b << 11 | xo[rnd() % 7] << 1 | rc;
    }
    }
}

static uint32_t rand_branch(void)
{
    unsigned bo, bi = rnd() % 32, lk = rnd() & 1;
    static const unsigned bos[] = { 20, 12, 4, 16, 18, 8, 0, 10, 2 };
    bo = bos[rnd() % 9];
    switch (rnd() % 4) {
    case 0: return 18u << 26 | (((rnd() % 64) * 4 - 128) & 0x03FFFFFCu) | lk;
    case 1: return 16u << 26 | bo << 21 | bi << 16 | (((rnd() % 64) * 4 - 128) & 0xFFFC) | lk;
    case 2: return 19u << 26 | bo << 21 | bi << 16 | 16 << 1 | lk;
    default: return 19u << 26 | (bo | 4) << 21 | bi << 16 | 528 << 1 | lk;
    }
}

static void put32(uint8_t *m, uint32_t a, uint32_t v)
{
    m[a] = (uint8_t)(v >> 24); m[a + 1] = (uint8_t)(v >> 16); m[a + 2] = (uint8_t)(v >> 8); m[a + 3] = (uint8_t)v;
}

static int floor_access(void *ctx, uint32_t addr, uint32_t size, unsigned access)
{
    (void)ctx; (void)size; (void)access;
    return addr >= 0x1000u;
}


#define PROG 96u

static unsigned nparts = 1;

static void rnd_prog(uint8_t *m)
{
    unsigned i, k;
    for (k = 0; k < nparts; k++) {
        for (i = 0; i < PROG; i++)
            put32(m, CODE + k * PART + 4 * i, rnd() % 6 ? rand_insn() : rand_branch());
        if (nparts == 1)    /* b back to the start */
            put32(m, CODE + 4 * PROG, 18u << 26 | ((0u - 4u * PROG) & 0x03FFFFFCu));
        else                /* ba to the next part */
            put32(m, CODE + k * PART + 4 * PROG, 18u << 26 | ((CODE + (k + 1) % nparts * PART) & 0x03FFFFFCu) | 2u);
    }
}

/* the address of the code word i of the program (the parts one after the other) */
static uint32_t code_at(unsigned i)
{
    return CODE + i / (PROG + 1) * PART + 4 * (i % (PROG + 1));
}

static int in_code(uint32_t pc)
{
    unsigned k;
    for (k = 0; k < nparts; k++)
        if (pc >= CODE + k * PART && pc <= CODE + k * PART + 4 * PROG)
            return 1;
    return 0;
}

int main(int argc, char **argv)
{
    unsigned progs = argc > 1 ? (unsigned)atoi(argv[1]) : 2000, s, fails = 0, calls = 0, skipped = 0, left = 0;
    static uint8_t code[NPART * (4 * PROG + 4)];
    int far = argc > 2 && !strcmp(argv[2], "far");
    static uint8_t m1[MEMSIZE], m2[MEMSIZE];
    qrx_a64_t *j = qrx_a64_new();
    qrx_a64_stats_t stt;
    if (!j) {
        fprintf(stderr, "test_chain: no JIT here\n");
        return 2;
    }
    if (far)
        nparts = NPART;
    for (s = 0; s < progs && fails < 5; s++) {
        qrx_ppc_t a, b;
        unsigned i, c, cmp;
        memset(&a, 0, sizeof(a));
        if (!far || !s)
            for (i = 0; i < MEMSIZE; i += 4)
                put32(m1, i, (i * 2654435761u) ^ s);
        rnd_prog(m1);
        for (i = 0; i < 32; i++)
            a.cpu.gpr[i] = val();
        a.cpu.gpr[30] = 0x8000u + (rnd() % 64) * 4;
        a.cpu.gpr[31] = rnd() % 256;
        a.cpu.cr = rnd();
        a.cpu.xer = rnd() & 0xE000007Fu;
        a.cpu.lr = CODE + (rnd() % PROG) * 4;
        a.cpu.ctr = rnd() % 4 ? rnd() % 3 : val();
        a.cpu.pc = CODE;
        a.mem.data = m1;
        a.mem.size = MEMSIZE;
        a.real_hw = 1;
        if ((s & 1) || far) {               /* (far: the same floor, or the JIT starts over) */
            a.access = floor_access;
            a.access_floor = 0x1000u;
        }
        memcpy(m2, m1, MEMSIZE);
        for (i = 0; i < nparts * (PROG + 1); i++)
            memcpy(code + 4 * i, m1 + code_at(i), 4);
        b = a;
        b.mem.data = m2;
        if (far) {                          /* the new code: its translations go */
            for (i = 0; i < nparts; i++)
                qrx_a64_invalidate(j, CODE + i * PART, 4 * PROG + 4);
        } else if (s % 50 == 0)
            qrx_a64_flush(j);
        for (c = 0; c < 40; c++) {
            unsigned budget = 1 + rnd() % 400, ran;
            qrx_ppc_status_t sa, sb;
            uint64_t tb;
            /* the program steps out of its code (a branch to LR/CTR elsewhere): back to the start */
            if (!in_code(b.cpu.pc)) {
                a.cpu.pc = b.cpu.pc = CODE;
            }
            if (!getenv("TC_NOSMC") && rnd() % 8 == 0) {   /* self-modifying code */
                unsigned w = rnd() % nparts * (PROG + 1) + rnd() % PROG;
                uint32_t at = code_at(w), v = rnd() % 6 ? rand_insn() : rand_branch();
                put32(m1, at, v);
                put32(m2, at, v);
                put32(code, 4 * w, v);
                qrx_a64_invalidate(j, at & ~31u, 32u);
            }
            tb = b.tb;
            sb = qrx_ppc_run_a64(&b, j, budget);
            ran = b.insns;
            a.tb = tb;
            if (!far) {
                sa = ran ? qrx_ppc_run(&a, ran) : QRX_PPC_OK;
            } else {
                /* far: only runs that stay in the program's code count; outside it (a branch to
                 * CTR or LR into the data) the program runs data that earlier programs changed
                 * without an invalidation, and the JIT may run what it translated there before */
                unsigned q;
                sa = QRX_PPC_OK;
                for (q = 0; q < ran && sa == QRX_PPC_OK && in_code(a.cpu.pc); q++)
                    sa = qrx_ppc_run(&a, 1);
                if (q < ran && sa == QRX_PPC_OK) {
                    left++;
                    break;
                }
            }
            calls++;
            for (i = 0; i < nparts * (PROG + 1); i++)
                if (memcmp(code + 4 * i, m1 + code_at(i), 4))
                    break;
            if (i < nparts * (PROG + 1)) {
                /* the program stored into its own code without an invalidation: the JIT may
                 * run what it translated before, as a real CPU may (not compared) */
                skipped++;
                break;
            }
            /* (the program's stores reach r30/r31 + d, below CODE; far compares only that and its code) */
            cmp = far ? CODE : MEMSIZE;
            for (i = 0; far && i < nparts * (PROG + 1); i++)
                if (memcmp(m1 + code_at(i), m2 + code_at(i), 4))
                    cmp = MEMSIZE;
            if (sa != sb || memcmp(&a.cpu, &b.cpu, sizeof(a.cpu)) || memcmp(m1, m2, cmp)) {
                fails++;
                fprintf(stderr, "program %u call %u (budget %u, ran %u): status %d/%d pc %08x/%08x\n", s, c,
                        budget, ran, sa, sb, a.cpu.pc, b.cpu.pc);
                for (i = 0; i < 32; i++)
                    if (a.cpu.gpr[i] != b.cpu.gpr[i])
                        fprintf(stderr, "  r%u %08x / %08x\n", i, a.cpu.gpr[i], b.cpu.gpr[i]);
                if (memcmp(m1, m2, cmp)) {
                    for (i = 0; i < MEMSIZE; i++)
                        if (m1[i] != m2[i]) {
                            fprintf(stderr, "  memory differs first at %08x\n", i);
                            break;
                        }
                }
                break;
            }
            if (sa != QRX_PPC_OK) {                 /* a fault (or sc): next program */
                break;
            }
        }
    }
    qrx_a64_stats(j, &stt);
    printf("test_chain: %u programs (%u left out: stores into their code; %u ran out of their code), %u calls, "
           "%u differences; %llu blocks, %llu links, %llu instructions translated\n", s, skipped, left, calls, fails, (unsigned long long)stt.blocks, (unsigned long long)stt.links,
           (unsigned long long)stt.jit_insns);
    return fails ? 1 : 0;
}
