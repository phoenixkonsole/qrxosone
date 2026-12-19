/* QRX OS One - the x86-64 door's request block (68100EC64 board service 21).
 *
 * qrx64core on the 68100EC64 (qrx-x64, qrx-win64 built for m68k64) hands its x86-64 code to the host:
 * the guest (qrx64core.c, __m68k64__) sends its registers and where its page tables are, the host
 * (ARMithlon's full68k/qrx_ec64_x64door.c, this same core built natively, on AArch64 with the
 * x86-64 JIT) runs the program directly in guest RAM until it reaches what only the guest can do:
 * SYSCALL, INT n, RDTSC with a clock hook, a fault (memory mapped on demand, a signal), the budget.
 * The guest then runs that one instruction itself.
 *
 * Translations are keyed by x64mem.id (never reused), so an address space that goes away needs no
 * message; code the guest writes moves its block generation (X64D_BLKGEN), and pages the host decoded
 * carry X86_PG_BLK in the guest's own page table, so the guest's writes to them see it.
 *
 * Word indices into the block; every word big-endian (the guest's own order), 64-bit values as two
 * words high first, the x87's doubles as their bit patterns. */
#ifndef QRX64DOOR_H
#define QRX64DOOR_H

#define X64D_SERVICE 21u
#define X64D_FEATURE 8192u      /* QEC64_HOST_FEATURES */
#define X64D_OP_RUN 1u

enum {
    X64D_SVC = 0,
    X64D_STATUS = 2,            /* out: the fault that stopped the host (X86_*), ~0 refused */
    X64D_OP = 3,
    X64D_R = 4,                 /* 16 x 2 words: RAX .. R15 */
    X64D_RIP = 36,
    X64D_EFLAGS = 38,
    X64D_REASON = 39,           /* out: X64D_DONE, X64D_STEP, X64D_PAUSE */
    X64D_FS = 40, X64D_GS = 42,
    X64D_MEM = 44,              /* the guest's x64mem */
    X64D_MEM_ID = 46,           /* x64mem.id */
    X64D_PGSIZE = 48,           /* sizeof(x86page) in the guest (16 on m68k64) */
    X64D_PGFLAGS = 49,          /* offsetof(x86page, flags) */
    X64D_OFF_L1 = 50,           /* offsetof(x64mem, l1) */
    X64D_OFF_SERIAL = 51,       /* offsetof(x64mem, serial) */
    X64D_BLKGEN = 52,           /* the guest's block generation: it moved, the guest wrote code the host had decoded */
    X64D_STOP = 53,             /* the run ends at this rip */
    X64D_LIMIT = 55,            /* at most this many instructions */
    X64D_EXECUTED = 56,         /* out */
    X64D_HOOKS = 57,            /* X64D_H_* */
    X64D_CPU_LEVEL = 58,
    X64D_SIMD_LIVE = 59,
    X64D_MXCSR = 60,
    X64D_XMM = 61,              /* 64 words */
    X64D_MMX = 125,             /* 16 words */
    X64D_ST = 141,              /* 8 doubles */
    X64D_ST_INT = 157,          /* 8 x int64 */
    X64D_ST_WAS = 173,          /* 8 doubles */
    X64D_ST_EXACT = 189,        /* 8 bytes */
    X64D_TOP = 191, X64D_FSW, X64D_FCW, X64D_FTW,
    X64D_SREG = 195,            /* 6 words */
    X64D_FAULT_ADDR = 201,      /* out */
    X64D_PAUSES = 203,          /* out: PAUSE instructions the host ran */
    X64D_WORDS = 204
};
#define X64D_SIZE (X64D_WORDS * 4u)
enum { X64D_DONE = 0, X64D_STEP = 1, X64D_PAUSE = 2 };
#define X64D_H_TSC 1u           /* the guest has a clock hook: RDTSC comes back */
#define X64D_H_PAUSE 2u         /* yield_on_pause */

#endif
