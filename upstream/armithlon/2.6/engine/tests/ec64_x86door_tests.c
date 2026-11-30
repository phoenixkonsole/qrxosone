/* Board service 17 (full68k/qrx_ec64_x86door.c): x86 code from guest RAM laid out as qrx-win32 on
 * the 68100EC64 lays it out (big-endian 64-bit page directory, 16-byte x86page entries), run on the
 * host with the door's JIT on AArch64 and its interpreter elsewhere. Checks results against C,
 * memory written by x86 code, a stop at an API thunk, x87 and SSE state coming back, and that code
 * the guest rewrites (an m68k64 store, seen through the EC64's code map) is translated again.
 * The x86 code is code.S below, assembled with as --32:
 *   t1 +0x00: a loop with LEA, ADD, IMUL, XOR, DEC/JNZ          t2 +0x40: fill and sum an array
 *   t3 +0x80: ADD EAX, imm32 x 1000 (imm32 at +0x88)            t4 +0xC0: CALL EDX (0x7F000010)
 *   t5 +0x100: FSQRT of 2, PSHUFD/PADDD, stores */
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ec64_x86door.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t x86_code[] = {
    0xb9, 0xe0, 0x93, 0x04, 0x00, 0x31, 0xc0, 0x31, 0xd2, 0x8d, 0x14, 0x4a, 0x01, 0xc8, 0x6b, 0xd9,
    0x07, 0x31, 0xd8, 0x49, 0x75, 0xf3, 0x01, 0xd0, 0xc3, 0xeb, 0x25, 0x2e, 0x8d, 0xb4, 0x26, 0x00,
    0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00,
    0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0x74, 0x26, 0x00,
    0x89, 0xf9, 0x31, 0xc0, 0x89, 0x4c, 0x8e, 0xfc, 0x49, 0x75, 0xf9, 0x89, 0xf9, 0x03, 0x44, 0x8e,
    0xfc, 0xc1, 0xc0, 0x03, 0x49, 0x75, 0xf6, 0xc3, 0xeb, 0x26, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x8d, 0xb6, 0x00, 0x00, 0x00, 0x00,
    0xb9, 0xe8, 0x03, 0x00, 0x00, 0x31, 0xc0, 0x05, 0x11, 0x11, 0x11, 0x11, 0x49, 0x75, 0xf8, 0xc3,
    0xeb, 0x2e, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x8d, 0xb6, 0x00, 0x00, 0x00, 0x00,
    0xb8, 0x05, 0x00, 0x00, 0x00, 0xba, 0x10, 0x00, 0x00, 0x7f, 0xff, 0xd2, 0x83, 0xc0, 0x01, 0xc3,
    0xeb, 0x2e, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00,
    0x00, 0x00, 0x2e, 0x8d, 0xb4, 0x26, 0x00, 0x00, 0x00, 0x00, 0x8d, 0xb6, 0x00, 0x00, 0x00, 0x00,
    0xd9, 0xe8, 0xd8, 0xc0, 0xd9, 0xfa, 0xdd, 0x1e, 0x66, 0x0f, 0x6e, 0xc7, 0x66, 0x0f, 0x70, 0xc0,
    0x00, 0x66, 0x0f, 0xfe, 0xc0, 0xf3, 0x0f, 0x7f, 0x46, 0x08, 0x8b, 0x46, 0x14, 0xc3,
};

#define RAM_SIZE (64u << 20)
#define REQ 0x10000u
#define DIR 0x100000u
#define TABLES 0x200000u
#define BACK 0x1000000u          /* RAM behind the x86 pages */
#define CODE 0x400000u
#define DATA 0x500000u
#define STACK_TOP 0x710000u
#define STOP 0xFFFFFFF0u
static qec64_cpu cpu;
static uint8_t *ram;
static unsigned fails;
static uint32_t next_table = TABLES, next_back = BACK;

static void be32(uint64_t a, uint32_t v) { ram[a] = (uint8_t)(v >> 24); ram[a + 1] = (uint8_t)(v >> 16); ram[a + 2] = (uint8_t)(v >> 8); ram[a + 3] = (uint8_t)v; }
static uint32_t rbe32(uint64_t a) { return (uint32_t)ram[a] << 24 | (uint32_t)ram[a + 1] << 16 | (uint32_t)ram[a + 2] << 8 | ram[a + 3]; }
static void be64(uint64_t a, uint64_t v) { be32(a, (uint32_t)(v >> 32)); be32(a + 4, (uint32_t)v); }
static uint64_t rbe64(uint64_t a) { return (uint64_t)rbe32(a) << 32 | rbe32(a + 4); }
static uint32_t le32(uint64_t a) { uint32_t v; memcpy(&v, ram + a, 4); return v; }
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

/* the guest's tables: dir[1024] of pointers, each table 1024 x { uint8_t *mem; uint32_t flags; } */
static uint64_t phys(uint32_t v)
{
    uint64_t t = rbe64(DIR + (v >> 22) * 8u);
    return t ? rbe64(t + ((v >> 12) & 1023u) * 16u) + (v & 4095u) : 0;
}
static void map(uint32_t v, uint32_t pages)
{
    for (uint32_t p = 0; p < pages; p++, v += 4096u) {
        uint64_t t = rbe64(DIR + (v >> 22) * 8u);
        if (!t) { t = next_table; next_table += 1024u * 16u; be64(DIR + (v >> 22) * 8u, t); }
        be64(t + ((v >> 12) & 1023u) * 16u, next_back);
        be32(t + ((v >> 12) & 1023u) * 16u + 8u, 1u);      /* X86_PG_W */
        next_back += 4096u;
    }
}
static void put(uint32_t v, const void *src, size_t n) { for (size_t i = 0; i < n; i++) ram[phys(v + (uint32_t)i)] = ((const uint8_t *)src)[i]; }

/* One run from eip with a return address of STOP on the stack; returns the status. */
static uint32_t run(uint32_t eip, uint32_t esi, uint32_t edi, uint32_t serial)
{
    uint8_t *q = ram + REQ;
    memset(q, 0, QRX_X86_SIZE);
    be32(REQ, QEC64_HOST_X86);
    be32(REQ + QRX_X86_OP, QRX_X86_OP_RUN);
    uint32_t esp = STACK_TOP - 64u, ret = STOP;
    put(esp, &ret, 4);
    be32(REQ + QRX_X86_R + 4u * 4u, esp);
    be32(REQ + QRX_X86_R + 6u * 4u, esi);
    be32(REQ + QRX_X86_R + 7u * 4u, edi);
    be32(REQ + QRX_X86_EIP, eip);
    be32(REQ + QRX_X86_EFLAGS, 0x202u);
    be32(REQ + QRX_X86_FCW, 0x27Fu);
    be32(REQ + QRX_X86_TOP, 0);
    be32(REQ + QRX_X86_FTW, 0xFFFFu);
    be64(REQ + QRX_X86_DIR, DIR);
    be32(REQ + QRX_X86_SERIAL, serial);
    be32(REQ + QRX_X86_HLE_BASE, 0x7F000000u);
    be32(REQ + QRX_X86_HLE_COUNT, 4096u);
    be32(REQ + QRX_X86_STOP, STOP);
    be32(REQ + QRX_X86_LIMIT, 50000000u);
    be32(REQ + QRX_X86_PGSIZE, 16u);
    be32(REQ + QRX_X86_PGFLAGS, 8u);
    qrx_ec64_x86door_call(&cpu, q);
    return rbe32(REQ + QRX_X86_STATUS);
}
static uint32_t reg(unsigned i) { return rbe32(REQ + QRX_X86_R + i * 4u); }

int main(void)
{
    ram = calloc(1, RAM_SIZE);
    if (!ram) return 2;
    cpu.ram = ram; cpu.ram_size = RAM_SIZE;
    if (!qec64_jit_map_new(RAM_SIZE, &cpu.code_map, &cpu.code_gen)) return 2;
    map(CODE, 1); map(DATA, 16); map(STACK_TOP - 0x10000u, 16);
    put(CODE, x86_code, sizeof x86_code);

    /* t1 */
    uint32_t eax = 0, edx = 0;
    for (uint32_t ecx = 300000; ecx; ecx--) { edx += ecx * 2u; eax += ecx; eax ^= ecx * 7u; }
    eax += edx;
    uint32_t st = run(CODE, 0, 0, 1);
    check("loop: status, eip at the stop", st == 0 && rbe32(REQ + QRX_X86_EIP) == STOP);
    check("loop: EAX as computed in C", reg(0) == eax);
    check("loop: instructions counted", rbe32(REQ + QRX_X86_EXECUTED) > 1800000u);
    /* t1 again: the second run uses what the first translated */
    run(CODE, 0, 0, 1);
    check("loop again: same EAX", reg(0) == eax);

    /* t2: 4096 words at DATA, over four pages */
    st = run(CODE + 0x40u, DATA, 4096, 1);
    uint32_t sum = 0;
    for (uint32_t i = 4096; i; i--) { sum += i; sum = sum << 3 | sum >> 29; }
    check("array: EAX", st == 0 && reg(0) == sum);
    check("array: memory written by x86 (little endian, first and last word, across pages)",
          le32(phys(DATA)) == 1 && le32(phys(DATA + 4095u * 4u)) == 4096 && le32(phys(DATA + 4096u)) == 1025);

    /* t3, then the guest rewrites the immediate: an m68k64 store into code the host translated */
    run(CODE + 0x80u, 0, 0, 1);
    check("immediate: 1000 x 0x11111111", reg(0) == 1000u * 0x11111111u);
    uint32_t imm = 0x22222222u;
    uint64_t at = phys(CODE + 0x88u);
    memcpy(ram + at, &imm, 4);
    qec64_host_wrote(&cpu, at, 4);           /* what the EC64 does for a guest store into marked RAM */
    run(CODE + 0x80u, 0, 0, 1);
    check("immediate rewritten by the guest: 1000 x 0x22222222", reg(0) == 1000u * 0x22222222u);

    /* t4: the run stops at the thunk, the call's return address on the stack */
    st = run(CODE + 0xC0u, 0, 0, 1);
    uint32_t esp = reg(4), ret;
    memcpy(&ret, ram + phys(esp), 4);
    check("thunk: stops at 0x7F000010 with EAX 5", st == 0 && rbe32(REQ + QRX_X86_EIP) == 0x7F000010u && reg(0) == 5);
    check("thunk: return address after the CALL", ret == CODE + 0xC0u + 12u);

    /* t5: x87 and SSE */
    st = run(CODE + 0x100u, DATA, 21, 1);
    double d;
    memcpy(&d, ram + phys(DATA), 8);
    check("x87: sqrt(2) stored", st == 0 && d == sqrt(2.0));
    check("SSE: PSHUFD/PADDD stored, SIMD state returned", reg(0) == 42 && le32(phys(DATA + 8)) == 42 && rbe32(REQ + QRX_X86_SIMD_LIVE) == 1);

    /* a page moved by the guest (new serial): the code there runs from its new place */
    uint64_t old = phys(CODE);
    uint64_t t = rbe64(DIR + (CODE >> 22) * 8u);
    be64(t + ((CODE >> 12) & 1023u) * 16u, next_back);
    memcpy(ram + next_back, ram + old, 4096);
    imm = 0x01010101u;
    memcpy(ram + next_back + 0x88u, &imm, 4);
    next_back += 4096u;
    run(CODE + 0x80u, 0, 0, 2);
    check("remapped page (serial 2): 1000 x 0x01010101", reg(0) == 1000u * 0x01010101u);

    /* a new program on the same directory */
    be32(REQ, QEC64_HOST_X86);
    be32(REQ + QRX_X86_OP, QRX_X86_OP_NEW);
    qrx_ec64_x86door_call(&cpu, ram + REQ);
    check("new program accepted", rbe32(REQ + QRX_X86_STATUS) == 0);
    run(CODE, 0, 0, 2);
    check("after a new program: loop again", reg(0) == eax);

    /* a bad directory is refused */
    be32(REQ + QRX_X86_OP, QRX_X86_OP_RUN);
    be64(REQ + QRX_X86_DIR, RAM_SIZE - 16u);
    qrx_ec64_x86door_call(&cpu, ram + REQ);
    check("directory outside RAM refused", rbe32(REQ + QRX_X86_STATUS) == 0xFFFFFFFFu);

    qrx_ec64_x86door_report();
    printf(fails ? "%u FAILED\n" : "all checks passed\n", fails);
    return fails != 0;
}
