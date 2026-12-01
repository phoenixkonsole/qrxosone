/*
 * Differential test of the AArch64 PPC JIT (qrx_ppc_a64.c) against QRXPPC's interpreter:
 * random blocks of the translated instructions (and some that are not), the same start state,
 * registers and memory compared afterwards. Runs on AArch64 (or under qemu-aarch64):
 *   test_a64.sh [sequences]
 */
#include "qrx_ppc_a64.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMSIZE 0x100000u
#define CODE 0x4000u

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

int main(int argc, char **argv)
{
    unsigned seqs = argc > 1 ? (unsigned)atoi(argv[1]) : 20000, s, fails = 0, translated = 0;
    static uint8_t m1[MEMSIZE], m2[MEMSIZE];
    qrx_a64_t *j = qrx_a64_new();
    qrx_a64_stats_t stt;
    if (!j) {
        fprintf(stderr, "test_a64: no JIT here (not AArch64?)\n");
        return 2;
    }
    for (s = 0; s < seqs; s++) {
        qrx_ppc_t a, b;
        unsigned n = 1 + rnd() % 24, i, steps;
        qrx_ppc_status_t sa, sb;
        memset(&a, 0, sizeof(a));
        for (i = 0; i < MEMSIZE; i += 4)
            put32(m1, i, (i * 2654435761u) ^ s);
        for (i = 0; i < 32; i++)
            a.cpu.gpr[i] = val();
        a.cpu.gpr[30] = 0x8000u + (rnd() % 64) * 4;
        a.cpu.gpr[31] = rnd() % 256;
        a.cpu.cr = rnd();
        a.cpu.xer = rnd() & 0xE000007Fu;
        a.cpu.lr = CODE + (rnd() % 32) * 4;
        a.cpu.ctr = rnd() % 4 ? rnd() % 3 : val();
        a.cpu.pc = CODE;
        for (i = 0; i < n; i++)
            put32(m1, CODE + 4 * i, rand_insn());
        put32(m1, CODE + 4 * n, rand_branch());
        a.mem.data = m1;
        a.mem.size = MEMSIZE;
        a.real_hw = 1;
        if (s & 1) {                               /* QRXMorphOS-like policy: a floor */
            a.access = floor_access;
            a.access_floor = 0x1000u;
        }
        memcpy(m2, m1, MEMSIZE);
        b = a;
        b.mem.data = m2;
        steps = n + 1;
        qrx_a64_flush(j);
        sa = qrx_ppc_run(&a, steps);
        sb = qrx_ppc_run_a64(&b, j, steps);
        if (sa != sb || memcmp(&a.cpu, &b.cpu, sizeof(a.cpu)) || memcmp(m1, m2, MEMSIZE) || a.insns != b.insns) {
            fails++;
            if (fails <= 10) {
                fprintf(stderr, "sequence %u (%u insns): status %d/%d insns %u/%u\n", s, n, sa, sb, a.insns, b.insns);
                for (i = 0; i <= n; i++)
                    fprintf(stderr, "  %08x: %08x\n", CODE + 4 * i,
                            (uint32_t)m1[CODE + 4 * i] << 24 | (uint32_t)m1[CODE + 4 * i + 1] << 16 |
                            (uint32_t)m1[CODE + 4 * i + 2] << 8 | m1[CODE + 4 * i + 3]);
                for (i = 0; i < 32; i++)
                    if (a.cpu.gpr[i] != b.cpu.gpr[i])
                        fprintf(stderr, "  r%u %08x / %08x\n", i, a.cpu.gpr[i], b.cpu.gpr[i]);
                if (a.cpu.pc != b.cpu.pc) fprintf(stderr, "  pc %08x / %08x\n", a.cpu.pc, b.cpu.pc);
                if (a.cpu.cr != b.cpu.cr) fprintf(stderr, "  cr %08x / %08x\n", a.cpu.cr, b.cpu.cr);
                if (a.cpu.xer != b.cpu.xer) fprintf(stderr, "  xer %08x / %08x\n", a.cpu.xer, b.cpu.xer);
                if (a.cpu.lr != b.cpu.lr) fprintf(stderr, "  lr %08x / %08x\n", a.cpu.lr, b.cpu.lr);
                if (a.cpu.ctr != b.cpu.ctr) fprintf(stderr, "  ctr %08x / %08x\n", a.cpu.ctr, b.cpu.ctr);
                if (memcmp(m1, m2, MEMSIZE)) fprintf(stderr, "  memory differs\n");
            }
        }
    }
    qrx_a64_stats(j, &stt);
    translated = (unsigned)stt.jit_insns;
    printf("test_a64: %u sequences, %u differences; %llu blocks, %u instructions ran translated, %llu interpreted\n",
           seqs, fails, (unsigned long long)stt.blocks, translated, (unsigned long long)stt.interp_insns);
    return fails ? 1 : 0;
}
