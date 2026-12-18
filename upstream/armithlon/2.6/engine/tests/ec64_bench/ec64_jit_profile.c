/* 68100EC64 JIT code profile (AArch64 hosts, or AArch64 code under qemu-aarch64): runs bench.c's
 * kernels with the JIT built with QRX_EC64_JIT_PROFILE, then walks the hot path of every block (from
 * its body, past the branches to its stubs, to its first exit) and counts the AArch64 instructions
 * there by kind, each block weighted by how often it was entered. Says where the translated code
 * spends its instructions, not how long they take.
 *
 *   ec64_jit_profile BENCH.ELF [-k kernel] [-d]      (-d: also print the hottest blocks)
 *
 * Build: aarch64-linux-gnu-gcc -O2 -DQRX_EC64_JIT_PROFILE -Iinclude -Ifull68k -static \
 *        tests/ec64_bench/ec64_jit_profile.c full68k/qrx68100ec64.c -lm -lpthread */
#ifndef QRX_EC64_JIT_PROFILE
#define QRX_EC64_JIT_PROFILE 1
#endif
#include "qrx68100ec64_jit.c"
#define main bench_main
#include "ec64_bench_host.c"
#undef main

enum { K_GREG, K_PCST, K_CCR, K_MEM, K_REV, K_CHECK, K_MAP, K_NZCV, K_IMM, K_BRANCH, K_BUDGET, K_CALL, K_ALU, K_N };
static const char *kname[K_N] = { "guest register ld/st", "pc store", "CCR byte ld/st", "guest memory", "rev (endian)", "bounds check",
    "code map check", "mrs/msr nzcv", "mov immediate", "branch", "budget count", "helper call", "other ALU" };

static int classify(uint32_t w, uint32_t prev)
{
    unsigned rn = (w >> 5) & 31, rd = w & 31;
    if ((w & 0xFFC00000u) == 0xF9400000u || (w & 0xFFC00000u) == 0xF9000000u) {          /* ldr/str x, [rn, #imm] */
        unsigned off = ((w >> 10) & 0xFFF) * 8;
        if (rn == RCPU && off >= OFF_D(0) && off < OFF_A(16)) return K_GREG;
        if (rn == RCPU && off == OFF_PC) return K_PCST;
        return K_ALU;
    }
    if ((w & 0xFFC00000u) == 0x39400000u || (w & 0xFFC00000u) == 0x39000000u) return rn == RCPU ? K_CCR : K_ALU;   /* ldrb/strb imm */
    if ((w & 0x3FE0FC00u) == 0x38606800u || (w & 0x3FE0FC00u) == 0x38206800u) return rn == RMAP ? K_MAP : K_MEM;    /* ld/st reg offset */
    if ((w & 0x3F7FFC00u) == 0x085FFC00u || (w & 0x3F7FFC00u) == 0x089FFC00u || (w & 0x3FFFFC00u) == 0x08DFFC00u) return K_MEM;   /* ldar/stlr */
    if ((w & 0x7FFFFC00u) == 0x5AC00800u || (w & 0xFFFFFC00u) == 0xDAC00C00u || (w & 0x7FFFFC00u) == 0x5AC00400u) return K_REV;
    if ((w & 0xFFFFFC1Fu) == 0xD53B4200u || (w & 0xFFFFFFE0u) == 0xD51B4200u) return K_NZCV;
    if ((w & 0x7F800000u) == 0x52800000u || (w & 0x7F800000u) == 0x72800000u || (w & 0x7F800000u) == 0x12800000u) return K_IMM;   /* movz/movk/movn */
    if ((w & 0xFF20001Fu) == 0xEB00001Fu && ((w >> 16) & 31) == RSIZE) return K_CHECK;     /* cmp xN, x21 */
    if ((w & 0xFF20001Fu) == 0xEB00001Fu && ((w >> 16) & 31) == RLIMIT) return K_BUDGET;
    if ((w & 0xFF000000u) == 0x91000000u && rd == RDONE) return K_BUDGET;
    if ((w & 0xFF000010u) == 0x54000000u || (w & 0x7E000000u) == 0x34000000u || (w & 0x7E000000u) == 0x36000000u) {
        if ((prev & 0xFF20001Fu) == 0xEB00001Fu && ((prev >> 16) & 31) == RSIZE) return K_CHECK;
        if ((w & 0x7E000000u) == 0x34000000u && (prev & 0x3FE0FC00u) == 0x38606800u && ((prev >> 5) & 31) == RMAP) return K_MAP;
        return K_BRANCH;
    }
    if ((w & 0xFC000000u) == 0x14000000u) return K_BRANCH;
    if ((w & 0xFFFFFC1Fu) == 0xD63F0000u) return K_CALL;
    if ((w & 0xFFFFFC00u) == 0xD3482C00u + 0 && 0) return K_MAP;
    return K_ALU;
}

/* the words of a block's hot path: from body to the first unconditional branch or return */
static unsigned hot_path(const uint32_t *body, uint64_t counts[K_N], uint64_t weight, int print)
{
    unsigned n = 0, start = 0;
    const uint32_t *p = body;
    for (unsigned i = 0; i < 12; i++) if (p[i] == 0xF9000211u) { start = i + 1; break; }   /* past the profile counter (str x17, [x16]) */
    uint32_t prev = 0;
    for (unsigned i = start; i < 4000; i++) {
        uint32_t w = p[i];
        int k = classify(w, prev);
        counts[k] += weight;
        if (print) printf("      %08x  %s\n", w, kname[k]);
        n++;
        prev = w;
        if ((w & 0xFC000000u) == 0x14000000u || w == 0xD65F03C0u) break;
    }
    return n;
}

int main(int argc, char **argv)
{
    int only = -1, detail = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-k") && i + 1 < argc) { const char *v = argv[++i]; only = atoi(v); for (int k = 0; k < NK; k++) if (!strcmp(v, names[k])) only = k; }
        else if (!strcmp(argv[i], "-d")) detail = 1;
        else path = argv[i];
    }
    if (!path || !bench_load(path)) { fprintf(stderr, "usage: ec64_jit_profile BENCH.ELF [-k kernel] [-d]\n"); return 1; }
    for (int k = 0; k < NK; k++) {
        if (only >= 0 && k != only) continue;
        double s; uint64_t n;
        static uint8_t *ram; static uint8_t *map; static uint32_t *gen;
        if (!ram) { ram = calloc(RAM_SIZE, 1); qec64_jit_map_new(RAM_SIZE, &map, &gen); }
        bench_place(ram); put64(ram, sym_which, (uint64_t)k);
        qec64_cpu c; qec64_init(&c, ram, RAM_SIZE, 0);
        c.m64 = true; c.a[7] = RAM_SIZE - 4096; c.pc = entry;
        memset(map, 0, (RAM_SIZE >> QEC64_CODE_SHIFT) + 2);
        c.code_map = map; c.code_gen = gen; (*gen)++;
        enum qec64_status st;
        do st = qec64_jit_run(&c, 1u << 30); while (st == QEC64_RUNNING);
        (void)s; n = c.instructions;
        Jit *j = jit_cur(&c);
        uint64_t counts[K_N] = { 0 }, guest = 0, words = 0;
        for (unsigned b = 0; b < j->nblocks; b++) {
            Block *bl = &j->blocks[b];
            if (!bl->code || !bl->hits) continue;
            uint64_t before = 0; for (int q = 0; q < K_N; q++) before += counts[q];
            hot_path(bl->body, counts, bl->hits, 0);
            uint64_t after = 0; for (int q = 0; q < K_N; q++) after += counts[q];
            words += after - before;
            guest += bl->hits * bl->count;
        }
        printf("%s: %llu guest instructions, %llu in blocks entered from their start (%.1f%%), %.2f AArch64 instructions each on the hot path\n",
               names[k], (unsigned long long)n, (unsigned long long)guest, 100.0 * guest / n, (double)words / guest);
        for (int q = 0; q < K_N; q++) if (counts[q]) printf("   %-22s %6.2f per guest instruction  %5.1f%%\n", kname[q], (double)counts[q] / guest, 100.0 * counts[q] / words);
        if (detail) {   /* the five hottest blocks */
            for (int r = 0; r < 5; r++) {
                Block *best = NULL; uint64_t bw = 0;
                for (unsigned b = 0; b < j->nblocks; b++) { Block *bl = &j->blocks[b]; if (bl->code && bl->hits * bl->count > bw && bl->count != 0xFFFFFFFFu) { bw = bl->hits * bl->count; best = bl; } }
                if (!best) break;
                uint64_t tmpc[K_N] = { 0 };
                printf("  block %llx: %u instructions, entered %llu times\n", (unsigned long long)best->pc, best->count, (unsigned long long)best->hits);
                hot_path(best->body, tmpc, 1, 1);
                best->count = 0xFFFFFFFFu;
            }
        }
        qec64_jit_free(&c);
    }
    return 0;
}
