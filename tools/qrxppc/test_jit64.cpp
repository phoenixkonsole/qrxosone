/*
 * Differential test of the 68100EC64 PPC JIT (qrx_ppc_jit64.cpp) on a host:
 * the generated m68k64 code runs on the engine's reference 68100EC64
 * interpreter (libqrx_ec64), the same PPC instructions on QRXPPC's
 * interpreter, and the PPC state and memory must agree.
 *
 *   test_jit64 [random sequences]
 *
 * Build: see test_jit64.sh.
 */
extern "C" {
#include "qrx68100ec64.h"
#include "qrx_ppc.h"
#include "qrx_ppc_jit64.h"
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static const uint64_t RAM = uint64_t(64) << 20;
static const uint64_t RET = 0x8000, CODE = 0x10000, CTX = 0x100000, GMEM = 0x200000, STACK = 0x1F0000;
static const uint32_t GSIZE = 0x100000;          /* the PPC guest's memory: 1 MB */
static const uint32_t PPC_CODE = 0x4000;         /* where the PPC instructions sit */

/* the context layout the generated code uses in this test */
static const qrx_jit64_layout_t LAY = { 0, 128, 132, 136, 140, 144, 152 };

static uint8_t *ram;
static qec64_cpu cpu;
static unsigned checks, failures, sequences;
static uint32_t seed = 12345;

static uint32_t rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 1 ^ seed << 17; }

static void put(uint64_t a, unsigned n, uint64_t v) { for (unsigned i = 0; i < n; i++) ram[a + i] = uint8_t(v >> (8 * (n - 1 - i))); }
static uint64_t get(uint64_t a, unsigned n) { uint64_t v = 0; for (unsigned i = 0; i < n; i++) v = v << 8 | ram[a + i]; return v; }

struct State {
    qrx_ppc_t p;
    std::vector<uint8_t> mem;
};

static void init_state(State &s)
{
    s.mem.assign(GSIZE, 0);
    qrx_ppc_init(&s.p, s.mem.data(), GSIZE);
    s.p.real_hw = 1;
    s.p.access_floor = 0x1000;
    for (unsigned i = 0; i < GSIZE; i += 4) {      /* data the loads find */
        uint32_t v = rnd();
        s.mem[i] = uint8_t(v >> 24); s.mem[i + 1] = uint8_t(v >> 16); s.mem[i + 2] = uint8_t(v >> 8); s.mem[i + 3] = uint8_t(v);
    }
}

/* one block: translate at pc, run on the 68100EC64, the same count on the interpreter, compare */
static void run_block(State &s, const char *what)
{
    static uint8_t arena[1 << 20];
    static qrx_jit64_t *j;
    if (!j) { j = qrx_jit64_new(arena, sizeof(arena)); qrx_jit64_set_layout(j, &LAY); }
    qrx_jit64_flush(j);
    uint32_t n = 0, bytes = 0;
    const uint8_t *code = qrx_jit64_translate(j, &s.p, s.p.cpu.pc, &n, &bytes);
    if (!code) return;
    sequences++;

    /* the m68k side: code, context and guest memory into the 68100EC64's RAM */
    memset(ram, 0, RAM);
    memcpy(ram + CODE, code, bytes);
    put(RET, 2, 0x4AFC);                                     /* ILLEGAL: the core stops */
    for (unsigned r = 0; r < 32; r++) put(CTX + LAY.gpr + 4 * r, 4, s.p.cpu.gpr[r]);
    put(CTX + LAY.pc, 4, s.p.cpu.pc);
    put(CTX + LAY.lr, 4, s.p.cpu.lr);
    put(CTX + LAY.ctr, 4, s.p.cpu.ctr);
    put(CTX + LAY.cr, 4, s.p.cpu.cr);
    put(CTX + LAY.xer, 4, s.p.cpu.xer);
    put(CTX + LAY.mem_data, 8, GMEM);
    memcpy(ram + GMEM, s.mem.data(), GSIZE);
    qec64_init(&cpu, ram, RAM, 0);
    cpu.m64 = true;
    cpu.a[7] = STACK;
    put(STACK, 8, RET);                                      /* the return address */
    put(STACK + 8, 8, CTX);                                  /* the argument */
    for (unsigned k = 0; k < 16; k++) { cpu.d[k] = 0xDEADBEEF00000000ull | k; if (k != 7 && k != 8) cpu.a[k] = 0xBAD0000000000000ull | k; }
    cpu.pc = CODE;
    enum qec64_status st = qec64_run(&cpu, 10000000);
    uint32_t ran = uint32_t(cpu.d[0]);
    checks++;
    if (st != QEC64_STOPPED || (cpu.pc != RET && cpu.pc != RET + 2)) {
        printf("FAIL %s: m68k run status %d pc %llx ran %u of %u\n", what, int(st), (unsigned long long)cpu.pc, ran, n);
        failures++;
        return;
    }

    /* the interpreter: the same number of instructions */
    State ref = s;
    ref.p.mem.data = ref.mem.data();
    for (uint32_t k = 0; k < ran; k++) {
        if (qrx_ppc_step(&ref.p) != QRX_PPC_OK) {
            printf("FAIL %s: interpreter stopped at %08x (status %d, after %u of %u):", what, ref.p.cpu.pc, int(ref.p.status), k, ran);
            for (uint32_t q = 0; q < n && q < 16; q++) printf(" %08x", (uint32_t)(s.mem[s.p.cpu.pc + 4 * q] << 24 | s.mem[s.p.cpu.pc + 4 * q + 1] << 16 | s.mem[s.p.cpu.pc + 4 * q + 2] << 8 | s.mem[s.p.cpu.pc + 4 * q + 3]));
            printf("\n");
            failures++;
            return;
        }
    }
    bool ok = true;
    for (unsigned r = 0; r < 32; r++)
        if (get(CTX + LAY.gpr + 4 * r, 4) != ref.p.cpu.gpr[r]) {
            printf("FAIL %s: r%u %08llx, interpreter %08x\n", what, r, (unsigned long long)get(CTX + LAY.gpr + 4 * r, 4), ref.p.cpu.gpr[r]);
            ok = false;
        }
    struct { const char *n; uint32_t off, want; } f[] = {
        { "pc", LAY.pc, ref.p.cpu.pc }, { "lr", LAY.lr, ref.p.cpu.lr }, { "ctr", LAY.ctr, ref.p.cpu.ctr },
        { "cr", LAY.cr, ref.p.cpu.cr }, { "xer", LAY.xer, ref.p.cpu.xer },
    };
    for (auto &x : f)
        if (get(CTX + x.off, 4) != x.want) {
            printf("FAIL %s: %s %08llx, interpreter %08x\n", what, x.n, (unsigned long long)get(CTX + x.off, 4), x.want);
            ok = false;
        }
    if (memcmp(ram + GMEM, ref.mem.data(), GSIZE) != 0) {
        for (uint32_t a = 0; a < GSIZE; a++)
            if (ram[GMEM + a] != ref.mem[a]) { printf("FAIL %s: memory at %08x %02x, interpreter %02x\n", what, a, ram[GMEM + a], ref.mem[a]); break; }
        ok = false;
    }
    if (!ok) {
        failures++;
        printf("   block at %08x, %u of %u instructions ran:", s.p.cpu.pc, ran, n);
        for (uint32_t k = 0; k < n && k < 24; k++) printf(" %08x", (uint32_t)(s.mem[s.p.cpu.pc + 4 * k] << 24 | s.mem[s.p.cpu.pc + 4 * k + 1] << 16 | s.mem[s.p.cpu.pc + 4 * k + 2] << 8 | s.mem[s.p.cpu.pc + 4 * k + 3]));
        printf("\n");
    }
}

static void put_code(State &s, uint32_t at, const std::vector<uint32_t> &w)
{
    for (size_t i = 0; i < w.size(); i++) {
        s.mem[at + 4 * i] = uint8_t(w[i] >> 24); s.mem[at + 4 * i + 1] = uint8_t(w[i] >> 16);
        s.mem[at + 4 * i + 2] = uint8_t(w[i] >> 8); s.mem[at + 4 * i + 3] = uint8_t(w[i]);
    }
}

/* interesting register values */
static uint32_t val(void)
{
    static const uint32_t edge[] = { 0, 1, 2, 31, 32, 33, 63, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu,
                                     0x8000, 0xFFFF, 0x10000, 0x80, 0xFF, 0x12345678, 0xDEADBEEF };
    return rnd() % 3 ? rnd() : edge[rnd() % (sizeof(edge) / sizeof(edge[0]))];
}

/* a random instruction of the translated set; base registers r30/r31 point into memory */
static uint32_t rand_insn(void)
{
    unsigned d = 3 + rnd() % 27, a = 3 + rnd() % 27, b = 3 + rnd() % 27, rc = rnd() & 1;
    uint32_t simm = rnd() & 0xFFFF;
    switch (rnd() % 46) {
    case 0: return 14u << 26 | d << 21 | a << 16 | simm;                       /* addi */
    case 1: return 15u << 26 | d << 21 | a << 16 | simm;                       /* addis */
    case 2: return (12u + rc) << 26 | d << 21 | a << 16 | simm;                /* addic(.) */
    case 3: return 8u << 26 | d << 21 | a << 16 | simm;                        /* subfic */
    case 4: return 7u << 26 | d << 21 | a << 16 | simm;                        /* mulli */
    case 5: return (24u + rnd() % 6) << 26 | d << 21 | a << 16 | simm;         /* ori .. andis. */
    case 6: return 11u << 26 | (rnd() % 8) << 23 | a << 16 | simm;             /* cmpi */
    case 7: return 10u << 26 | (rnd() % 8) << 23 | a << 16 | simm;             /* cmpli */
    case 8: return 31u << 26 | (rnd() % 8) << 23 | a << 16 | b << 11 | 0 << 1; /* cmp */
    case 9: return 31u << 26 | (rnd() % 8) << 23 | a << 16 | b << 11 | 32 << 1;/* cmpl */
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
    case 18: {                                                          /* CR logic */
        static const unsigned xo[] = { 257, 449, 193, 225, 33, 289, 129, 417 };
        return 19u << 26 | (rnd() % 32) << 21 | (rnd() % 32) << 16 | (rnd() % 32) << 11 | xo[rnd() % 8] << 1;
    }
    case 19: return 19u << 26 | (rnd() % 8) << 23 | (rnd() % 8) << 18;     /* mcrf */
    case 20: return 31u << 26 | d << 21 | 19 << 1;                            /* mfcr */
    case 21: return 31u << 26 | d << 21 | (rnd() & 0xFF) << 12 | 144 << 1;    /* mtcrf */
    case 22: { unsigned spr = (rnd() % 3 == 0) ? 1 : 8 + rnd() % 2;
               return 31u << 26 | d << 21 | (spr & 31) << 16 | (spr >> 5) << 11 | (rnd() & 1 ? 339 : 467) << 1; }
    /* memory: D form off r30 (points at 0x8000), indexed r30 + r31 (small) */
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
    case 31: return 47u << 26 | (24 + rnd() % 6) << 21 | 30u << 16 | (rnd() % 64) * 4;   /* stmw */
    case 32: return 46u << 26 | (24 + rnd() % 5) << 21 | 30u << 16 | (rnd() % 64) * 4;   /* lmw r24..: r30 inside: only rD > 30 */
    case 33: return 31u << 26 | 598 << 1;                                     /* sync */
    case 34: return 19u << 26 | 150 << 1;                                     /* isync */
    default: { /* a register-register op again (the most common kind) */
        static const unsigned xo[] = { 266, 40, 28, 444, 316, 24, 536 };
        return 31u << 26 | d << 21 | a << 16 | b << 11 | xo[rnd() % 7] << 1 | rc;
    }
    }
}

static uint32_t rand_branch(uint32_t at)
{
    unsigned bo, bi = rnd() % 32, lk = rnd() & 1;
    static const unsigned bos[] = { 20, 12, 4, 16, 18, 8, 0, 10, 2 };
    bo = bos[rnd() % 9];
    switch (rnd() % 4) {
    case 0: return 18u << 26 | ((rnd() % 64) * 4 - 128) & 0x03FFFFFCu | lk;   /* b */
    case 1: return 16u << 26 | bo << 21 | bi << 16 | ((rnd() % 64) * 4 - 128) & 0xFFFC | lk;
    case 2: return 19u << 26 | bo << 21 | bi << 16 | 16 << 1 | lk;              /* bclr */
    default: return 19u << 26 | (bo | 4) << 21 | bi << 16 | 528 << 1 | lk;      /* bcctr */
    }
    (void)at;
}

int main(int argc, char **argv)
{
    unsigned count = argc > 1 ? (unsigned)atoi(argv[1]) : 20000;
    ram = (uint8_t *)calloc(1, RAM);

    /* directed: memory outside [floor, size) leaves the block before the access */
    {
        State s; init_state(s);
        put_code(s, PPC_CODE, { 0x38600005u, 0x80830000u, 0x38A00007u });   /* li r3,5; lwz r4,0(r3); li r5,7 */
        s.p.cpu.pc = PPC_CODE;
        run_block(s, "low address side exit");
    }
    /* coverage: one of each translated kind must really be translated (an
     * encoding the encoder refuses makes the instruction fall back silently) */
    {
        static const uint32_t each[] = {
            0x38630001u, 0x3C630001u, 0x30630001u, 0x34630001u, 0x20630001u, 0x1C630007u,   /* addi addis addic(.) subfic mulli */
            0x60630001u, 0x64630001u, 0x68630001u, 0x6C630001u, 0x70630001u, 0x74630001u, /* ori oris xori xoris andi. andis. */
            0x2C030000u, 0x2C830005u, 0x28030000u, 0x7C032000u, 0x7C032040u,              /* cmpwi cmpwi cr1 cmplwi cmpw cmplw */
            0x7C632214u, 0x7C632215u, 0x7C632050u, 0x7C6300D0u, 0x7C632014u, 0x7C632114u, /* add add. subf neg addc adde */
            0x7C630194u, 0x7C6301D4u, 0x7C632010u, 0x7C632110u, 0x7C630190u, 0x7C6301D0u, /* addze addme subfc subfe subfze subfme */
            0x7C6321D6u, 0x7C632096u, 0x7C632016u, 0x7C6323D6u, 0x7C632396u,              /* mullw mulhw mulhwu divw divwu */
            0x7C632038u, 0x7C632078u, 0x7C632378u, 0x7C632338u, 0x7C632278u, 0x7C6320F8u, /* and andc or orc xor nor */
            0x7C6323B8u, 0x7C632238u, 0x7C630774u, 0x7C630734u, 0x7C630034u,              /* nand eqv extsb extsh cntlzw */
            0x7C632030u, 0x7C632430u, 0x7C631670u, 0x7C631671u,                           /* slw srw srawi srawi. */
            0x5463103Au, 0x5063103Au, 0x5C63203Eu, 0x5463103Bu,                           /* rlwinm rlwimi rlwnm rlwinm. */
            0x4C221A02u, 0x4C221B82u, 0x4C221182u, 0x4C2219C2u, 0x4C221842u,              /* crand cror crxor crnand crnor */
            0x4C221A42u, 0x4C221902u, 0x4C221B42u, 0x4C840000u, 0x4C00012Cu,              /* creqv crandc crorc mcrf isync */
            0x7C600026u, 0x7C6FF120u, 0x7C6802A6u, 0x7C6803A6u, 0x7C6902A6u, 0x7C6103A6u, /* mfcr mtcrf mflr mtlr mfctr mtxer */
            0x80630000u, 0x84830004u, 0x88630000u, 0xA0630000u, 0xA8630000u,              /* lwz lwzu lbz lhz lha */
            0x90830000u, 0x94830004u, 0x98830000u, 0xB0830000u, 0xBF830000u, 0xBB830000u, /* stw stwu stb sth stmw lmw */
            0x7C83202Eu, 0x7C8320AEu, 0x7C83222Eu, 0x7C8322AEu, 0x7C83212Eu, 0x7C8321AEu, /* lwzx lbzx lhzx lhax stwx stbx */
            0x7C83232Eu, 0x7C00186Cu, 0x7C0004ACu, 0x7C001A2Cu,                           /* sthx dcbst sync dcbt */
        };
        for (unsigned k = 0; k < sizeof(each) / sizeof(each[0]); k++) {
            State s; init_state(s);
            static uint8_t arena2[1 << 16];
            static qrx_jit64_t *j2;
            if (!j2) { j2 = qrx_jit64_new(arena2, sizeof(arena2)); qrx_jit64_set_layout(j2, &LAY); }
            qrx_jit64_flush(j2);
            put_code(s, PPC_CODE, { each[k], 0x48000000u });                 /* the instruction, b . */
            uint32_t n = 0, b = 0;
            qrx_jit64_translate(j2, &s.p, PPC_CODE, &n, &b);
            checks++;
            if (n != 2) { printf("FAIL coverage: %08x not translated (%u)\n", each[k], n); failures++; }
        }
    }
    for (unsigned t = 0; t < count; t++) {
        State s; init_state(s);
        for (unsigned r = 0; r < 32; r++) s.p.cpu.gpr[r] = val();
        s.p.cpu.gpr[30] = 0x8000 + (rnd() % 64) * 4 + (rnd() % 4 == 0 ? rnd() % 4 : 0);
        s.p.cpu.gpr[31] = rnd() % 4096;
        s.p.cpu.cr = rnd();
        s.p.cpu.xer = rnd() & 0xE0000000u;
        s.p.cpu.lr = (rnd() % 4096) * 4;
        s.p.cpu.ctr = rnd() % 4 ? rnd() % 3 : rnd();
        std::vector<uint32_t> code;
        unsigned len = 1 + rnd() % 12;
        for (unsigned k = 0; k < len; k++) code.push_back(rand_insn());
        if (rnd() & 1) code.push_back(rand_branch(PPC_CODE + 4 * len));
        put_code(s, PPC_CODE, code);
        s.p.cpu.pc = PPC_CODE;
        char what[32];
        snprintf(what, sizeof(what), "sequence %u", t);
        run_block(s, what);
        if (failures > 20) break;
    }
    printf("test_jit64: %u blocks run, %u failure(s)\n", sequences, failures);
    return failures ? 1 : 0;
}
