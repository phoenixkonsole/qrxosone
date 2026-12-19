/* Board service 21 (full68k/qrx_ec64_x64door.c): x86-64 code from guest RAM laid out as qrx64core on
 * the 68100EC64 lays it out (an x64mem with l1[2048] of big-endian pointers to tables of 4096 pointers
 * to 4096 16-byte x86page entries), run on the host's core (its x86-64 JIT on AArch64). Checks results
 * against C, memory written by the x86-64 code, SYSCALL handed back on its instruction, x87 and SSE state
 * coming back, an unmapped page handed back, PAUSE, and that code the guest rewrites (its BLK_TOUCH:
 * the page flag the host set, and the block generation in the request) is decoded again.
 * The code is code.S below, assembled with as --64 (intel syntax):
 *   t1 +0x000: a loop with LEA, ADD, IMUL, XOR, DEC/JNZ        t2 +0x040: fill and sum an array
 *   t3 +0x080: ADD RAX, imm32 x 1000 (imm32 at +0x089)          t4 +0x0C0: MOV EAX, 60; SYSCALL
 *   t5 +0x100: FSQRT of 2, PSHUFD/PADDD, stores                t6 +0x140: MOV RAX, [RDI]
 *   t7 +0x180: PAUSE; JMP t7 */
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ec64_x64door.h"
#include "qrx64door.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t x64_code[] = {
    0xb9, 0xe0, 0x93, 0x04, 0x00, 0x31, 0xc0, 0x31, 0xd2, 0x48, 0x8d, 0x14, 0x4a, 0x48, 0x01, 0xc8,
    0x48, 0x6b, 0xd9, 0x07, 0x48, 0x31, 0xd8, 0x48, 0xff, 0xc9, 0x75, 0xed, 0x48, 0x01, 0xd0, 0xc3,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x89, 0xf9, 0x48, 0x89, 0x4c, 0xce, 0xf8, 0x48, 0xff, 0xc9, 0x75, 0xf6, 0x48, 0x89, 0xf9,
    0x31, 0xc0, 0x48, 0x03, 0x44, 0xce, 0xf8, 0x48, 0xc1, 0xc0, 0x03, 0x48, 0xff, 0xc9, 0x75, 0xf2,
    0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xb9, 0xe8, 0x03, 0x00, 0x00, 0x31, 0xc0, 0x48, 0x05, 0x11, 0x11, 0x11, 0x11, 0xff, 0xc9, 0x75,
    0xf6, 0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xb8, 0x3c, 0x00, 0x00, 0x00, 0x0f, 0x05, 0x48, 0x83, 0xc0, 0x01, 0xc3, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xd9, 0xe8, 0xd8, 0xc0, 0xd9, 0xfa, 0xdd, 0x1e, 0x66, 0x48, 0x0f, 0x6e, 0xc7, 0x66, 0x0f, 0x70,
    0xc0, 0x00, 0x66, 0x0f, 0xfe, 0xc0, 0xf3, 0x0f, 0x7f, 0x46, 0x08, 0x8b, 0x46, 0x14, 0xc3, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8b, 0x07, 0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xf3, 0x90, 0xeb, 0xfc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

#define RAM_SIZE (64u << 20)
#define REQ 0x10000u
#define MEM 0x100000u            /* the guest's x64mem: l1 at 0, serial at SERIAL_OFF */
#define SERIAL_OFF 0x4000u
#define TABLES 0x200000u
#define BACK 0x1000000u          /* RAM behind the x86-64 pages */
#define CODE 0x7f0000400000ull
#define DATA 0x7f0000600000ull
#define STACK_TOP 0x7f0000710000ull
#define STOP 0xFFFFFFFFFFFF0000ull
static qec64_cpu cpu;
static uint8_t *ram;
static unsigned fails;
static uint64_t next_table = TABLES, next_back = BACK;
static uint32_t blkgen = 1;

static void be32(uint64_t a, uint32_t v) { ram[a] = (uint8_t)(v >> 24); ram[a + 1] = (uint8_t)(v >> 16); ram[a + 2] = (uint8_t)(v >> 8); ram[a + 3] = (uint8_t)v; }
static uint32_t rbe32(uint64_t a) { return (uint32_t)ram[a] << 24 | (uint32_t)ram[a + 1] << 16 | (uint32_t)ram[a + 2] << 8 | ram[a + 3]; }
static void be64(uint64_t a, uint64_t v) { be32(a, (uint32_t)(v >> 32)); be32(a + 4, (uint32_t)v); }
static uint64_t rbe64(uint64_t a) { return (uint64_t)rbe32(a) << 32 | rbe32(a + 4); }
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

static uint64_t entry(uint64_t v, int create)
{
    uint64_t e1 = MEM + (v >> 36) * 8u, l2 = rbe64(e1);
    if (!l2) { if (!create) return 0; l2 = next_table; next_table += 4096u * 8u; be64(e1, l2); }
    uint64_t e2 = l2 + ((v >> 24) & 4095u) * 8u, l3 = rbe64(e2);
    if (!l3) { if (!create) return 0; l3 = next_table; next_table += 4096u * 16u; be64(e2, l3); }
    return l3 + ((v >> 12) & 4095u) * 16u;
}
static uint64_t phys(uint64_t v) { uint64_t e = entry(v, 0); return e && rbe64(e) ? rbe64(e) + (v & 4095u) : 0; }
static void map(uint64_t v, unsigned pages)
{
    for (unsigned p = 0; p < pages; p++, v += 4096u) {
        uint64_t e = entry(v, 1);
        be64(e, next_back);
        be32(e + 8u, 1u);                                 /* X86_PG_W */
        next_back += 4096u;
    }
}
static void put(uint64_t v, const void *src, size_t n) { for (size_t i = 0; i < n; i++) ram[phys(v + i)] = ((const uint8_t *)src)[i]; }
static uint64_t get64(uint64_t v) { uint64_t x = 0; for (int i = 7; i >= 0; i--) x = x << 8 | ram[phys(v + (uint64_t)i)]; return x; }
static void put64(uint64_t v, uint64_t x) { uint8_t b[8]; for (int i = 0; i < 8; i++) b[i] = (uint8_t)(x >> (8 * i)); put(v, b, 8); }

static uint64_t q64(unsigned w) { return rbe64(REQ + w * 4u); }
static uint32_t q32(unsigned w) { return rbe32(REQ + w * 4u); }
/* One run from rip with STOP as the return address; the registers come back in the request. */
static uint32_t run(uint64_t rip, uint64_t rsi, uint64_t rdi, uint32_t hooks, uint32_t limit)
{
    memset(ram + REQ, 0, X64D_SIZE);
    be32(REQ, X64D_SERVICE);
    be32(REQ + X64D_OP * 4u, X64D_OP_RUN);
    be64(REQ + (X64D_R + 2 * 4) * 4u, STACK_TOP - 8);
    put64(STACK_TOP - 8, STOP);
    be64(REQ + (X64D_R + 2 * 6) * 4u, rsi);
    be64(REQ + (X64D_R + 2 * 7) * 4u, rdi);
    be64(REQ + X64D_RIP * 4u, rip);
    be32(REQ + X64D_EFLAGS * 4u, 0x202u);
    be64(REQ + X64D_MEM * 4u, MEM);
    be64(REQ + X64D_MEM_ID * 4u, 7);
    be32(REQ + X64D_PGSIZE * 4u, 16); be32(REQ + X64D_PGFLAGS * 4u, 8);
    be32(REQ + X64D_OFF_L1 * 4u, 0); be32(REQ + X64D_OFF_SERIAL * 4u, SERIAL_OFF);
    be32(REQ + X64D_BLKGEN * 4u, blkgen);
    be64(REQ + X64D_STOP * 4u, STOP);
    be32(REQ + X64D_LIMIT * 4u, limit);
    be32(REQ + X64D_HOOKS * 4u, hooks);
    be32(REQ + X64D_MXCSR * 4u, 0x1F80u);
    be32(REQ + X64D_FCW * 4u, 0x037Fu); be32(REQ + X64D_FTW * 4u, 0xFFFFu);
    qrx_ec64_x64door_call(&cpu, ram + REQ);
    return q32(X64D_STATUS);
}
#define RAX q64(X64D_R + 0)
static void show(const char *t) { printf("  %s: status=%u reason=%u rip=%llx executed=%u rax=%llx\n", t, q32(X64D_STATUS), q32(X64D_REASON), (unsigned long long)q64(X64D_RIP), q32(X64D_EXECUTED), (unsigned long long)RAX); }

int main(void)
{
    ram = calloc(1, RAM_SIZE);
    if (!ram) return 1;
    cpu.ram = ram; cpu.ram_size = RAM_SIZE;
    map(CODE, 1); map(DATA, 16); map(STACK_TOP - 0x10000u, 16);
    put(CODE, x64_code, sizeof x64_code);

    /* t1 */
    uint32_t serial0 = rbe32(MEM + SERIAL_OFF);
    uint64_t ax = 0, dx = 0;
    for (uint64_t cx = 300000; cx; cx--) { dx += cx * 2; ax += cx; ax ^= cx * 7; }
    uint32_t st = run(CODE, 0, 0, 0, 10000000);
    check("t1 runs to the stop address", st == 0 && q64(X64D_RIP) == STOP && q32(X64D_REASON) == X64D_DONE);
    check("t1 result", RAX == ax + dx);
    check("t1 instruction count", q32(X64D_EXECUTED) == 3 + 300000u * 6 + 2);

    /* t2: 4096 qwords = 8 pages of data */
    uint64_t sum = 0;
    for (uint64_t cx = 4096; cx; cx--) { sum += cx; sum = sum << 3 | sum >> 61; }
    run(CODE + 0x40, DATA, 4096, 0, 10000000);
    check("t2 result", RAX == sum);
    check("t2 memory written by x86-64 code", get64(DATA + 8 * 100) == 101 && get64(DATA + 8 * 4095) == 4096);

    /* t3, then the guest rewrites its immediate: as qrx64core's write path does, it finds the host's
       X86_PG_BLK in its page entry, clears it and moves its block generation */
    run(CODE + 0x80, 0, 0, 0, 10000000);
    check("t3 result", RAX == 1000ull * 0x11111111u);
    uint64_t ce = entry(CODE, 0);
    check("t3 page marked as decoded in the guest's entry", (rbe32(ce + 8) & 8u) != 0);
    check("t3 marking moved the guest's x64mem.serial", rbe32(MEM + SERIAL_OFF) != serial0);
    uint32_t imm = 0x01020304u;
    put(CODE + 0x89, &imm, 4);                            /* little-endian host: the x86 byte order */
    be32(ce + 8, rbe32(ce + 8) & ~8u); blkgen++;
    run(CODE + 0x80, 0, 0, 0, 10000000);
    check("t3 rewritten by the guest is decoded again", RAX == 1000ull * 0x01020304u);

    /* t4: SYSCALL comes back on its instruction, with the instructions before it counted */
    run(CODE + 0xC0, 0, 0, 0, 10000000);
    show("t4");
    check("t4 SYSCALL handed back", q32(X64D_REASON) == X64D_STEP && q64(X64D_RIP) == CODE + 0xC5 && q32(X64D_EXECUTED) == 1 && RAX == 60);

    /* t5 */
    run(CODE + 0x100, DATA, 0x40000001u, 0, 10000000);
    double d; uint64_t bits = get64(DATA); memcpy(&d, &bits, 8);
    check("t5 FSQRT stored", fabs(d - sqrt(2.0)) < 1e-15);
    check("t5 SSE result", (uint32_t)RAX == 0x80000002u);
    check("t5 XMM0 comes back", q32(X64D_XMM + 0) == 0x80000002u && q32(X64D_XMM + 3) == 0x80000002u && q32(X64D_SIMD_LIVE) == 1);
    check("t5 x87 state comes back", q32(X64D_TOP) == 0);

    /* t6: an unmapped page: the guest runs the instruction itself (and sees its fault) */
    uint32_t f = run(CODE + 0x140, 0, 0x7e0000000000ull, 0, 10000000);
    show("t6");
    check("t6 unmapped read handed back", f != 0 && q32(X64D_REASON) == X64D_STEP && q64(X64D_RIP) == CODE + 0x140 && q32(X64D_EXECUTED) == 0);
    check("t6 fault address", q64(X64D_FAULT_ADDR) == 0x7e0000000000ull);

    /* t7: PAUSE with yield_on_pause ends the run after it, as the guest's own PAUSE would */
    run(CODE + 0x180, 0, 0, X64D_H_PAUSE, 10000000);
    check("t7 PAUSE yields", q32(X64D_REASON) == X64D_PAUSE && q64(X64D_RIP) == CODE + 0x182 && q32(X64D_EXECUTED) == 1 && q32(X64D_PAUSES) == 1);
    /* and without it the budget ends the run, on an instruction boundary */
    run(CODE + 0x180, 0, 0, 0, 1001);
    show("t7");
    check("t7 budget", q32(X64D_STATUS) == 0 && q32(X64D_REASON) == X64D_DONE && q32(X64D_EXECUTED) == 1001 && q64(X64D_RIP) == CODE + 0x182);

    /* a request the host cannot use is refused */
    be32(REQ + X64D_PGSIZE * 4u, 4);
    qrx_ec64_x64door_call(&cpu, ram + REQ);
    check("bad request refused", q32(X64D_STATUS) == 0xFFFFFFFFu);

    qrx_ec64_x64door_report();
    printf("%s (%u failed)\n", fails ? "FAILED" : "all passed", fails);
    return fails ? 1 : 0;
}
