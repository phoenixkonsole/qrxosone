/* Boots AROS's core.elf (kernel.resource, exec.library, task.resource) on the 68100EC64 reference
 * machine. Loads the relocatable ELF below 4 GB (the core starts in 32-bit mode), applies its
 * relocations, lays out the boot tags and starts `start` with A0 pointing at them, as a boot loader
 * would. The console is the machine's MOVEC $8F0 register.
 * Usage: qrxboot <core.elf> [seconds] [cores] [RAM in MB] [module.elf...]
 * The kernel command line is $QRXBOOT_CMDLINE, "selftest" by default. When the system ends the run
 * with a reboot (0x101 cold, 0x102 warm, see SC_REBOOT in the kernel), the loader loads it again and
 * starts it with " rebooted" added to the command line, as a reset would; 0x100 is power off.
 * $QRXBOOT_INPUT is the console input, with \n for a new line.
 * $QRXBOOT_DISK=<image> puts a disk image at the top of RAM, outside exec's memory, and adds
 * qrxdisk=<address>,<size> to the command line for qrxdisk.device. Its contents stay over a reboot;
 * with $QRXBOOT_DISK_WRITE set they are written back to the file at the end. */
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ec64_hostfs.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define LOAD UINT64_C(0x00100000)       /* the kernel's first section */
#define STUB UINT64_C(0x00008000)       /* sets A0 and jumps to start */
#define STUB_SP UINT64_C(0x00007000)
#define MEM_LOWER UINT64_C(0x00010000)  /* below it: nothing, so that NULL faults stay visible */
#define R_68K_32 1
#define R_68K_PC32 4
#define R_68K64_64 240
#define SHT_SYMTAB 2
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHF_ALLOC 2
#define TAG_USER UINT64_C(0x80000000)
#define KRN_Dummy (TAG_USER + 0x03d00000)
#define KRN_KernelBase (KRN_Dummy + 1)
#define KRN_KernelLowest (KRN_Dummy + 2)
#define KRN_KernelHighest (KRN_Dummy + 3)
#define KRN_KernelBss (KRN_Dummy + 4)
#define KRN_CmdLine (KRN_Dummy + 12)
#define KRN_ProtAreaStart (KRN_Dummy + 13)
#define KRN_ProtAreaEnd (KRN_Dummy + 14)
#define KRN_MEMLower (KRN_Dummy + 17)
#define KRN_MEMUpper (KRN_Dummy + 18)
#define KRN_BootLoader (KRN_Dummy + 22)

static uint8_t *ram;
static uint64_t ram_size;
static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t g64(const uint8_t *p) { return (uint64_t)g32(p) << 32 | g32(p + 4); }
static void p64(uint64_t a, uint64_t v) { for (int i = 0; i < 8; i++) ram[a + i] = (uint8_t)(v >> (56 - i * 8)); }
static void p32(uint64_t a, uint32_t v) { for (int i = 0; i < 4; i++) ram[a + i] = (uint8_t)(v >> (24 - i * 8)); }
static void p16(uint64_t a, uint16_t v) { ram[a] = (uint8_t)(v >> 8); ram[a + 1] = (uint8_t)v; }
static uint64_t align(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

static uint64_t tagp;
/* Tag is an IPTR on big-endian 64-bit AROS, see utility/tagitem.h */
static void tag(uint64_t t, uint64_t v) { p64(tagp, t); p64(tagp + 8, v); tagp += 16; }

static FILE *map;
static uint8_t *disk;
static uint64_t disk_size;
static char *input;
static uint64_t bss_list[64][2];
static unsigned nbss;

/* Loads one relocatable ELF at next and returns the end; *start gets `start` if it has one */
static uint64_t load_elf(const char *path, uint64_t next, uint64_t *start)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *b = malloc((size_t)n);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    if (memcmp(b, "\177ELF\2\2", 6) || g16(b + 16) != 1) { puts("not a big-endian ELF64 relocatable file"); exit(2); }
    uint64_t shoff = g64(b + 40);
    unsigned shnum = g16(b + 60);
#define SH(i) (b + shoff + (uint64_t)(i) * 64)
    uint64_t *addr = calloc(shnum, sizeof *addr);
    /* Sections in file order, each at its alignment */
    for (unsigned i = 0; i < shnum; i++) {
        const uint8_t *s = SH(i);
        if (!(g64(s + 8) & SHF_ALLOC) || !g64(s + 32)) continue;
        uint64_t al = g64(s + 48) ? g64(s + 48) : 1, size = g64(s + 32);
        next = align(next, al < 16 ? 16 : al);
        addr[i] = next;
        if (g32(s + 4) == SHT_NOBITS) { memset(ram + next, 0, size); if (nbss < 63) { bss_list[nbss][0] = next; bss_list[nbss][1] = size; nbss++; } }
        else memcpy(ram + next, b + g64(s + 24), size);
        next += size;
    }
    uint64_t kernel_end = next;
    /* Symbols */
    const uint8_t *symsh = NULL;
    for (unsigned i = 0; i < shnum; i++) if (g32(SH(i) + 4) == SHT_SYMTAB) symsh = SH(i);
    if (!symsh) { puts("no symbol table"); exit(2); }
    const uint8_t *syms = b + g64(symsh + 24);
    unsigned nsyms = (unsigned)(g64(symsh + 32) / 24);
    const char *str = (const char *)b + g64(SH(g32(symsh + 40)) + 24);
    uint64_t *symv = calloc(nsyms, sizeof *symv);
    unsigned undefined = 0;
    for (unsigned k = 0; k < nsyms; k++) {
        const uint8_t *y = syms + k * 24;
        unsigned shndx = g16(y + 6);
        uint64_t v = g64(y + 8);
        if (shndx == 0) { if (k && (y[4] >> 4) != 2) { printf("undefined: %s\n", str + g32(y)); undefined++; } continue; }
        symv[k] = shndx == 0xFFF1 ? v : shndx < shnum ? addr[shndx] + v : v;
        if (start && !strcmp(str + g32(y), "start")) *start = symv[k];
        /* $QRXBOOT_MAP: a file of "address name" for resolving addresses in the console output */
        if (map && (y[4] & 0xf) == 2 && shndx && shndx < shnum) fprintf(map, "%016" PRIx64 " %s\n", symv[k], str + g32(y));
    }
    if (undefined) { printf("%s: %u undefined symbols\n", path, undefined); exit(2); }
    /* Relocations */
    unsigned nrel = 0;
    for (unsigned i = 0; i < shnum; i++) {
        const uint8_t *s = SH(i);
        if (g32(s + 4) != SHT_RELA) continue;
        unsigned target = g32(s + 44);
        if (!addr[target]) continue;
        for (uint64_t o = 0; o < g64(s + 32); o += 24, nrel++) {
            const uint8_t *r = b + g64(s + 24) + o;
            uint64_t where = addr[target] + g64(r), info = g64(r + 8);
            int64_t add = (int64_t)g64(r + 16);
            uint64_t S = symv[info >> 32];
            switch ((unsigned)(info & 0xFFFFFFFF)) {
            case R_68K64_64: p64(where, S + (uint64_t)add); break;
            case R_68K_32: p32(where, (uint32_t)(S + (uint64_t)add)); break;
            case R_68K_PC32: p32(where, (uint32_t)(S + (uint64_t)add - where)); break;
            default: printf("relocation type %u not handled\n", (unsigned)(info & 0xFFFFFFFF)); exit(2);
            }
        }
    }
    return kernel_end;
}

/* QRXBOOT_LIVE=<file>: a thread copies the console to <file> as it grows (once a second), so a run
   that is cut off from outside still shows how far the guest got */
static struct { qec64_machine *m; const char *buf; FILE *f; unsigned cores; volatile int stop; } live;
static void *live_thread(void *arg)
{
    (void)arg;
    size_t done = 0;
    unsigned ticks = 0;
    for (;;) {
        int last = live.stop;
        size_t used = qec64_machine_console_used(live.m);
        if (used > done) {
            fwrite(live.buf + done, 1, used - done, live.f);
            /* an AROS alert: its register dump has "SP=<hex>"; the words on that stack that point into
             * code (above the kernel), read now while the task's memory is as it was */
            const char *at = live.buf + done;
            for (const char *q = at; (q = strstr(q, "SP=")) != NULL && q < live.buf + used; q += 3) {
                uint64_t sp = strtoull(q + 3, NULL, 16);
                qec64_cpu *c0 = qec64_machine_core(live.m, 0);
                /* the raw memory at SP and at A0-A6 of the dump (the line above SP=): packets, handles */
                {
                    const char *ln = q;
                    while (ln > at && ln[-1] != '\n') ln--;
                    const char *pl = ln > at ? ln - 1 : ln;
                    while (pl > at && pl[-1] != '\n') pl--;
                    char regs[] = "A0=A1=A2=A3=A4=A5=A6=SP=";
                    for (int r = 0; r < 8; r++) {
                        char key[4] = { regs[r * 3], regs[r * 3 + 1], '=', 0 };
                        const char *k = strstr(pl, key);
                        if (!k || k > q + 3) continue;
                        uint64_t v = strtoull(k + 3, NULL, 16);
                        if (v < 0x1000 || v + 128 > c0->ram_size) continue;
                        for (uint64_t o = 0; o < 128; o += 16) {
                            fprintf(live.f, "[qrxboot] mem %s+%02" PRIx64 " %016" PRIx64 ":", key, o, v + o);
                            for (int b = 0; b < 16; b++) fprintf(live.f, " %02x", c0->ram[v + o + b]);
                            fprintf(live.f, "\n");
                        }
                        /* one level further: what the first eight words there point to (a packet's
                         * arguments, a lock's key) */
                        for (uint64_t o = 0; o < 64; o += 8) {
                            uint64_t w = 0;
                            for (int b = 0; b < 8; b++) w = w << 8 | c0->ram[v + o + b];
                            if (w < 0x1000 || w + 64 > c0->ram_size || (w & 1)) continue;
                            fprintf(live.f, "[qrxboot] mem %s+%02" PRIx64 "-> %016" PRIx64 ":", key, o, w);
                            for (int b = 0; b < 64; b++) fprintf(live.f, " %02x", c0->ram[w + b]);
                            fprintf(live.f, "\n");
                        }
                    }
                }
                if (sp < 0x100000 || sp + 8 > c0->ram_size) continue;
                fprintf(live.f, "[qrxboot] alert stack at %016" PRIx64 "\n", sp);
                unsigned shown = 0;
                for (uint64_t a = sp; a + 8 <= c0->ram_size && a < sp + 262144 && shown < 600; a += 2) {
                    uint64_t v = 0;
                    for (int b = 0; b < 8; b++) v = v << 8 | c0->ram[a + b];
                    if (v >= 0x100000 && v < c0->ram_size && !(v & 1) && a % 8 == (sp % 8)) {
                        fprintf(live.f, "[qrxboot]   alert stack +%05" PRIx64 " %016" PRIx64 "\n", a - sp, v);
                        shown++;
                    }
                }
            }
            fflush(live.f);
            done = used;
        }
        if (last) return NULL;
        /* once a minute where the cores are (read while they run: a sample, not exact) */
        if (++ticks % 60 == 0) {
            for (unsigned k = 0; k < live.cores; k++) {
                qec64_cpu *c = qec64_machine_core(live.m, k);
                fprintf(live.f, "[qrxboot %us] core %u pc %016" PRIx64 " %s, %" PRIu64 " instructions, sp %016" PRIx64 "\n", ticks, k,
                        c->pc, c->supervisor ? "super" : "user", c->instructions, c->a[7]);
                /* the code there, to find the module it belongs to (a library loaded from disk has no
                 * fixed place): 24 bytes from pc */
                /* QRXBOOT_PCDUMP=<file>: the 64 KB around core 0's pc at each sample (the last one
                 * stays), for placing code loaded from disk by comparing it with the files */
                const char *pd = getenv("QRXBOOT_PCDUMP");
                if (pd && k == 0 && c->pc >= 0x8000 && c->pc + 0x8000 <= c->ram_size) {
                    FILE *df = fopen(pd, "wb");
                    if (df) {
                        uint64_t from = c->pc - 0x8000;
                        fprintf(df, "QRXPCDUMP %016" PRIx64 " %016" PRIx64 "\n", from, c->pc);
                        fwrite(c->ram + from, 1, 0x10000, df);
                        fclose(df);
                    }
                }
                if (c->pc + 24 <= c->ram_size) {
                    fprintf(live.f, "[qrxboot %us] core %u code", ticks, k);
                    for (int b = 0; b < 24; b++) fprintf(live.f, " %02x", c->ram[c->pc + b]);
                    fprintf(live.f, "\n");
                }
                /* QRXBOOT_LIVE_STACK=1: the words on the stack that point into the kernel or far above it
                 * (programs), big-endian as the guest stores them */
                static int stack = -1;
                if (stack < 0) stack = getenv("QRXBOOT_LIVE_STACK") != NULL;
                if (stack) {
                    fprintf(live.f, "[qrxboot %us] core %u regs", ticks, k);
                    for (int r = 0; r < 8; r++) fprintf(live.f, " d%d=%" PRIx64, r, c->d[r]);
                    for (int r = 0; r < 8; r++) fprintf(live.f, " a%d=%" PRIx64, r, c->a[r]);
                    fprintf(live.f, "\n");
                }
                if (stack && c->a[7] + 8 <= c->ram_size) {
                    unsigned shown = 0;
                    for (uint64_t at = c->a[7]; at + 8 <= c->ram_size && at < c->a[7] + 65536 && shown < 400; at += 8) {
                        uint64_t v = 0;
                        for (int b = 0; b < 8; b++) v = v << 8 | c->ram[at + b];
                        if (v >= 0x100000 && v < c->ram_size && !(v & 1)) {
                            fprintf(live.f, "[qrxboot %us]   core %u stack +%04" PRIx64 " %016" PRIx64 "\n", ticks, k, at - c->a[7], v);
                            shown++;
                        }
                    }
                }
            }
            /* QRXBOOT_TASKS=<SysBase, hex, as the kernel prints it>: exec's ready and waiting tasks,
             * each with its name, state, signals and the words on its saved stack that point into
             * code; also IntExecBase's TaskRunning ($F70: on a core) and TaskSpinning ($FA0: waiting
             * for a spin lock). Offsets of AROS 64's ExecBase, Node and Task: TaskReady $330, TaskWait $350,
             * ln_Name $18, tc_State $21, tc_SigWait $28, tc_SigRecvd $2C, tc_SPReg $60, tc_SPUpper $70) */
            static const char *tasks_env = (const char *)1;
            if (tasks_env == (const char *)1) tasks_env = getenv("QRXBOOT_TASKS");
            if (tasks_env) {
                qec64_cpu *c0 = qec64_machine_core(live.m, 0);
                const uint8_t *ram = c0->ram;
                uint64_t rs = c0->ram_size, sb = strtoull(tasks_env, NULL, 16);
#define RD64(a) ((a) + 8 <= rs ? ((uint64_t)ram[a] << 56 | (uint64_t)ram[(a) + 1] << 48 | (uint64_t)ram[(a) + 2] << 40 | (uint64_t)ram[(a) + 3] << 32 | \
                 (uint64_t)ram[(a) + 4] << 24 | (uint64_t)ram[(a) + 5] << 16 | (uint64_t)ram[(a) + 6] << 8 | (uint64_t)ram[(a) + 7]) : 0)
#define RD32(a) ((a) + 4 <= rs ? ((uint32_t)ram[a] << 24 | (uint32_t)ram[(a) + 1] << 16 | (uint32_t)ram[(a) + 2] << 8 | (uint32_t)ram[(a) + 3]) : 0)
                /* exec's memory: each MemHeader of ExecBase->MemList ($270) with mh_Lower ($30),
                 * mh_Upper ($38) and mh_Free ($40) */
                for (uint64_t mh = RD64(sb + 0x270), n = 0; mh && RD64(mh) && n < 16; mh = RD64(mh), n++)
                    fprintf(live.f, "[qrxboot %us] memory %016" PRIx64 "-%016" PRIx64 " free %" PRIu64 " MB\n", ticks,
                            RD64(mh + 0x30), RD64(mh + 0x38), RD64(mh + 0x40) >> 20);
                static const uint64_t lists[4] = { 0x330, 0x350, 0xf70, 0xfa0 };
                static const char *lname[4] = { "ready", "waiting", "running", "spinning" };
                for (int l = 0; l < 4; l++) {
                    uint64_t t = RD64(sb + lists[l]);
                    for (int n = 0; n < 200 && t && RD64(t); n++, t = RD64(t)) {
                        uint64_t name = RD64(t + 0x18), sp = RD64(t + 0x60), up = RD64(t + 0x70);
                        char nm[64] = "?";
                        if (name && name < rs) { int i = 0; for (; i < 63 && name + i < rs && ram[name + i]; i++) nm[i] = (char)ram[name + i]; nm[i] = 0; }
                        fprintf(live.f, "[qrxboot %us] task %s %016" PRIx64 " \"%s\" state %u wait %08x recvd %08x sp %016" PRIx64 " upper %016" PRIx64 "\n",
                                ticks, lname[l], t, nm, ram[t + 0x21], RD32(t + 0x28), RD32(t + 0x2c), sp, up);
                        unsigned shown = 0;
                        for (uint64_t at = sp; sp && at + 8 <= rs && at < up && at < sp + 262144 && shown < 300; at += 2) {
                            uint64_t v = RD64(at);
                            if (v >= 0x100000 && v < rs && !(v & 1)) {
                                fprintf(live.f, "[qrxboot %us]   task %016" PRIx64 " stack +%05" PRIx64 " %016" PRIx64 "\n", ticks, t, at - sp, v);
                                shown++;
                            }
                        }
                    }
                }
#undef RD64
#undef RD32
            }
            fflush(live.f);
        }
        sleep(1);
    }
}


#define END_POWEROFF 0x100
#define MAX_BOOTS 4

/* One boot: loads everything into fresh RAM and runs it. Returns the halt value, or -1 */
static long long boot(int argc, char **argv, double seconds, unsigned cores, const char *cmdline)
{
    nbss = 0;
    ram = mmap(NULL, ram_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (ram == MAP_FAILED) exit(2);
    /* core.elf first, then further modules (argv after the options, separated by commas) */
    uint64_t start = 0, kernel_end = load_elf(argv[1], LOAD, &start);
    if (!start) { puts("no start symbol in the kernel"); exit(2); }
    for (int i = 5; i < argc; i++) {
        uint64_t from = align(kernel_end, 4096);
        kernel_end = load_elf(argv[i], from, NULL);
        printf("module %s at %016" PRIx64 "-%016" PRIx64 "\n", argv[i], from, kernel_end);
    }
    /* Boot data after the kernel: the BSS list, the command line, the tags */
    uint64_t data = align(kernel_end, 4096), bssl = data;
    for (unsigned k = 0; k < nbss; k++) { p64(bssl + k * 16, bss_list[k][0]); p64(bssl + k * 16 + 8, bss_list[k][1]); }
    p64(bssl + nbss * 16, 0); p64(bssl + nbss * 16 + 8, 0);
    uint64_t cmd = bssl + (nbss + 1) * 16, name = cmd + 256;
    uint64_t mem_upper = ram_size;
    if (disk) {
        uint64_t at = (ram_size - disk_size) & ~UINT64_C(4095);
        memcpy(ram + at, disk, disk_size);
        mem_upper = at;
        snprintf((char *)ram + cmd, 256, "%s qrxdisk=0x%" PRIx64 ",0x%" PRIx64, cmdline, at, disk_size);
    } else
        snprintf((char *)ram + cmd, 256, "%s", cmdline);
    strcpy((char *)ram + name, "qrxboot");
    uint64_t tags = align(name + 64, 16);
    tagp = tags;
    uint64_t prot_end = align(tags + 16 * 16, 4096);
    tag(KRN_KernelBase, LOAD);
    tag(KRN_KernelLowest, LOAD);
    tag(KRN_KernelHighest, kernel_end);
    tag(KRN_KernelBss, bssl);
    tag(KRN_CmdLine, cmd);
    tag(KRN_BootLoader, name);
    tag(KRN_ProtAreaStart, LOAD);
    tag(KRN_ProtAreaEnd, prot_end);
    tag(KRN_MEMLower, MEM_LOWER);
    tag(KRN_MEMUpper, mem_upper);
    tag(0, 0);
    /* In 32-bit mode: movea.l #tags,a0 ($207C) and jmp start ($4EF9) */
    p16(STUB, 0x207C); p32(STUB + 2, (uint32_t)tags);
    p16(STUB + 6, 0x4EF9); p32(STUB + 8, (uint32_t)start);
    printf("kernel %016" PRIx64 "-%016" PRIx64 ", start %016" PRIx64 ", tags %016" PRIx64 ", RAM %" PRIu64 " MB, %u cores\n",
           LOAD, kernel_end, start, tags, ram_size >> 20, cores);
    fflush(stdout);
    qec64_machine *m = qec64_machine_new(ram, ram_size, cores);
    static qec64_board board;           /* the emulator's devices: the clock for battclock.resource */
    qec64_board_init(&board, ram, ram_size);
    /* $QRXBOOT_HOSTFS=<dir>: that host directory for the guest's qrxhostfs-handler (host service 12,
     * qrx_ec64_hostfs.h); $QRXBOOT_HOSTFS_RO: read-only */
    if (getenv("QRXBOOT_HOSTFS") && !qrx_ec64_hostfs_mounted() &&
        !qrx_ec64_hostfs_mount(getenv("QRXBOOT_HOSTFS"), getenv("QRXBOOT_HOSTFS_RO") != NULL)) {
        perror(getenv("QRXBOOT_HOSTFS"));
        exit(2);
    }
    board.cores = cores;
    qec64_machine_set_mmio(m, qec64_board_mmio, &board);
    static char out[1 << 24];   /* 16 MB: a browser screenshot comes back as a hex dump */
    unsigned who = 0;
    qec64_machine_console(m, out, sizeof out - 1);
    if (input) qec64_machine_console_input(m, input, strlen(input));
    pthread_t lt;
    int have_live = 0;
    static int live_boots;          /* a warm reboot boots again: the file then grows on */
    if (getenv("QRXBOOT_LIVE") && (live.f = fopen(getenv("QRXBOOT_LIVE"), live_boots++ ? "a" : "w"))) {
        live.m = m; live.buf = out; live.cores = cores;
        have_live = pthread_create(&lt, NULL, live_thread, NULL) == 0;
    }
    enum qec64_status st = qec64_machine_run(m, STUB, STUB_SP, seconds, &who);
    if (have_live) { live.stop = 1; pthread_join(lt, NULL); fclose(live.f); }
    size_t used = qec64_machine_console_used(m);
    out[used] = 0;
    qec64_cpu *ender = qec64_machine_core(m, who);
    long long code = st == QEC64_HALTED ? (long long)ender->exit_code : -1;
    printf("--- console\n%s\n--- end: status %d on core %u, value %#llx\n", out, st, who, code);
    for (unsigned k = 0; k < cores; k++) {
        qec64_cpu *c = qec64_machine_core(m, k);
        printf("core %u: pc %016" PRIx64 " sp %016" PRIx64 " %s ipl %u, %" PRIu64 " instructions, fault %016" PRIx64 "\n", k, c->pc,
               c->a[7], c->supervisor ? "super" : "user", c->ipl, c->instructions, c->fault_addr);
        printf("        a8 (TLS) %016" PRIx64 ", d0 %016" PRIx64 ", vbr %016" PRIx64 "\n", c->a[8], c->d[0], c->vbr);
    }
    qec64_machine_free(m);
    if (disk) memcpy(disk, ram + mem_upper, disk_size);     /* the disk keeps what the system wrote */
    munmap(ram, ram_size);
    return code;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <core.elf> [seconds] [cores] [RAM MB] [module.elf...]\n", argv[0]); return 2; }
    double seconds = argc > 2 ? atof(argv[2]) : 20.0;
    unsigned cores = argc > 3 ? (unsigned)atoi(argv[3]) : 1;
    ram_size = (argc > 4 ? strtoull(argv[4], NULL, 0) : 512) << 20;
    const char *env = getenv("QRXBOOT_CMDLINE");
    if (getenv("QRXBOOT_MAP")) map = fopen(getenv("QRXBOOT_MAP"), "w");
    if (getenv("QRXBOOT_INPUT")) {
        const char *e = getenv("QRXBOOT_INPUT");
        char *o = input = malloc(strlen(e) + 1);
        for (; *e; e++) {
            if (e[0] == '\\' && e[1] == 'n') { *o++ = '\n'; e++; }
            else *o++ = *e;
        }
        *o = 0;
    }
    if (getenv("QRXBOOT_DISK") && *getenv("QRXBOOT_DISK")) {
        FILE *f = fopen(getenv("QRXBOOT_DISK"), "rb");
        if (!f) { perror(getenv("QRXBOOT_DISK")); return 2; }
        fseek(f, 0, SEEK_END);
        disk_size = (uint64_t)ftell(f) & ~UINT64_C(511);
        rewind(f);
        disk = malloc(disk_size);
        if (!disk || fread(disk, 1, disk_size, f) != disk_size) return 2;
        fclose(f);
    }
    char cmdline[256];
    snprintf(cmdline, sizeof cmdline, "%s", env ? env : "selftest");
    for (int n = 0; n < MAX_BOOTS; n++) {
        long long code = boot(argc, argv, seconds, cores, cmdline);
        if (map) { fclose(map); map = NULL; }
        if (code == END_POWEROFF + 1 || code == END_POWEROFF + 2) {
            printf("=== %s reboot, starting again\n", code == END_POWEROFF + 1 ? "cold" : "warm");
            if (!strstr(cmdline, "rebooted"))
                strncat(cmdline, " rebooted", sizeof cmdline - strlen(cmdline) - 1);
            continue;
        }
        if (code == END_POWEROFF) puts("=== power off");
        if (disk && getenv("QRXBOOT_DISK_WRITE")) {
            FILE *f = fopen(getenv("QRXBOOT_DISK"), "r+b");
            if (f) { fwrite(disk, 1, disk_size, f); fclose(f); }
        }
        return code == 0 || code == END_POWEROFF ? 0 : 1;
    }
    puts("=== too many reboots");
    return 1;
}
