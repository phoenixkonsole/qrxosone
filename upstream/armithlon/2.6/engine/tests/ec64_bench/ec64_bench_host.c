/* 68100EC64 JIT benchmark harness: runs the kernels of bench.c (an m68k64 ELF image) in the reference
 * interpreter and with the JIT, checks that both give the same results and prints guest MIPS.
 *
 *   ec64_bench_host BENCH.ELF [-k kernel] [-n repeats] [-j | -i]
 *     -j  JIT only, -i interpreter only (default: both, the interpreter's results as the reference)
 *
 * The image is loaded at its ELF addresses (big-endian ELF64, PT_LOAD), the stack is at the top of
 * 64 MB of RAM. The symbols `which` and `results` are found in the ELF's symbol table. */
#include "qrx68100ec64.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RAM_SIZE (64u << 20)
#define NK 6
static const char *names[NK] = { "interp", "hash", "sort", "bytes", "calls", "float" };

static uint64_t be(const uint8_t *p, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | p[i]; return v; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static uint8_t *elf; static size_t elf_n;
static uint64_t entry, sym_which, sym_results;
static int bench_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); elf_n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    elf = malloc(elf_n);
    if (fread(elf, 1, elf_n, f) != elf_n) { fclose(f); return 0; }
    fclose(f);
    if (memcmp(elf, "\177ELF\2\2", 6)) return 0;
    entry = be(elf + 24, 8);
    uint64_t shoff = be(elf + 40, 8); unsigned shentsize = (unsigned)be(elf + 58, 2), shnum = (unsigned)be(elf + 60, 2);
    for (unsigned i = 0; i < shnum; i++) {
        const uint8_t *sh = elf + shoff + (uint64_t)i * shentsize;
        if (be(sh + 4, 4) != 2) continue;                              /* SHT_SYMTAB */
        const uint8_t *strsh = elf + shoff + be(sh + 40, 4) * shentsize;
        const char *str = (const char *)elf + be(strsh + 24, 8);
        uint64_t off = be(sh + 24, 8), size = be(sh + 32, 8);
        for (uint64_t s = 0; s < size; s += 24) {
            const char *nm = str + be(elf + off + s, 4);
            if (!strcmp(nm, "which")) sym_which = be(elf + off + s + 8, 8);
            if (!strcmp(nm, "results")) sym_results = be(elf + off + s + 8, 8);
        }
    }
    return sym_which && sym_results;
}
static void bench_place(uint8_t *ram)
{
    uint64_t phoff = be(elf + 32, 8); unsigned phentsize = (unsigned)be(elf + 54, 2), phnum = (unsigned)be(elf + 56, 2);
    memset(ram, 0, RAM_SIZE);
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = elf + phoff + (uint64_t)i * phentsize;
        if (be(ph, 4) != 1) continue;                                  /* PT_LOAD */
        uint64_t off = be(ph + 8, 8), va = be(ph + 16, 8), filesz = be(ph + 32, 8);
        memcpy(ram + va, elf + off, filesz);
    }
}
static void put64(uint8_t *ram, uint64_t a, uint64_t v) { for (int i = 7; i >= 0; i--) { ram[a + (unsigned)i] = (uint8_t)v; v >>= 8; } }

/* one kernel; returns its checksum, the seconds and the instructions */
static uint64_t bench_run(int jit, int k, double *secs, uint64_t *insns)
{
    static uint8_t *ram, *map; static uint32_t *gen; static void *keep_jit;
    if (!ram) { ram = calloc(RAM_SIZE, 1); if (!qec64_jit_map_new(RAM_SIZE, &map, &gen)) exit(1); }
    bench_place(ram);
    put64(ram, sym_which, (uint64_t)k);
    qec64_cpu c;
    qec64_init(&c, ram, RAM_SIZE, 0);
    c.m64 = true;
    c.a[7] = RAM_SIZE - 4096;
    c.pc = entry;
    if (jit) {
        memset(map, 0, (RAM_SIZE >> QEC64_CODE_SHIFT) + 2);
        c.code_map = map; c.code_gen = gen; c.jit = keep_jit; (*gen)++;
    }
    double t0 = now();
    enum qec64_status st;
    do st = jit ? qec64_jit_run(&c, 1u << 30) : qec64_run(&c, 1u << 30); while (st == QEC64_RUNNING);
    *secs = now() - t0;
    if (jit) keep_jit = c.jit;
    *insns = c.instructions;
    if (st != QEC64_STOPPED) { fprintf(stderr, "kernel %s: status %d at pc %" PRIx64 " (fault pc %" PRIx64 ", addr %" PRIx64 ")\n", names[k], st, c.pc, c.fault_pc, c.fault_addr); exit(2); }
    return be(ram + sym_results + (uint64_t)k * 8, 8);
}

int main(int argc, char **argv)
{
    int only = -1, reps = 1, mode = 3;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-k") && i + 1 < argc) { const char *v = argv[++i]; only = atoi(v); for (int k = 0; k < NK; k++) if (!strcmp(v, names[k])) only = k; }
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-j")) mode = 2;
        else if (!strcmp(argv[i], "-i")) mode = 1;
        else path = argv[i];
    }
    if (!path || !bench_load(path)) { fprintf(stderr, "usage: ec64_bench_host BENCH.ELF [-k kernel] [-n repeats] [-j|-i]\n"); return 1; }
    int bad = 0;
    double tj_all = 0, ti_all = 0; uint64_t nj_all = 0, ni_all = 0;
    printf("%-8s %12s %10s %10s %8s\n", "kernel", "instructions", "interp MIPS", "JIT MIPS", "JIT s");
    for (int k = 0; k < NK; k++) {
        if (only >= 0 && k != only) continue;
        double ti = 0, tj = 1e30, s; uint64_t ni = 0, nj = 0, ri = 0, rj = 0;
        if (mode & 1) ri = bench_run(0, k, &ti, &ni);
        if (mode & 2) for (int r = 0; r < reps; r++) { rj = bench_run(1, k, &s, &nj); if (s < tj) tj = s; }   /* the best of the repeats */
        if (mode == 3 && (ri != rj || ni != nj)) { printf("%s: JIT %016" PRIx64 " (%" PRIu64 " instructions), interpreter %016" PRIx64 " (%" PRIu64 ")\n", names[k], rj, nj, ri, ni); bad++; }
        printf("%-8s %12" PRIu64 " %10.1f %10.1f %8.3f\n", names[k], mode & 2 ? nj : ni, ti > 0 ? ni / ti / 1e6 : 0.0, mode & 2 ? nj / tj / 1e6 : 0.0, mode & 2 ? tj : 0.0);
        if (mode & 2) { tj_all += tj; nj_all += nj; }
        if (mode & 1) { ti_all += ti; ni_all += ni; }
    }
    printf("%-8s %12" PRIu64 " %10.1f %10.1f %8.3f\n", "all", mode & 2 ? nj_all : ni_all, ti_all > 0 ? ni_all / ti_all / 1e6 : 0.0, tj_all > 0 ? nj_all / tj_all / 1e6 : 0.0, tj_all);
    if (bad) { printf("%d kernels differ\n", bad); return 1; }
    return 0;
}
