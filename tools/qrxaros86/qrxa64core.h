/*
 * qrxa64core: an AArch64 (A64, little endian, EL0) interpreter for QRXAROS86's AROS AArch64 programs
 * (Raspberry Pi AROS). The integer instruction set, the scalar floating point unit and the Advanced
 * SIMD instructions compilers emit (OpenSSL's NEON code included); SVC #imm goes to a hook, the
 * way qrx64core hands INT n to its caller. Runs on little- and big-endian hosts (the 68100EC64).
 *
 * Guest memory: 4 KB pages below 4 GB in a two-level table, mapped zero-filled on demand by the
 * caller (a64_map), as qrx64core's.
 */
#ifndef QRXA64CORE_H
#define QRXA64CORE_H

#include <stdint.h>
#include <stddef.h>

#define A64_OK       0
#define A64_FAULT    1      /* memory: fault_addr */
#define A64_UNDEF    2      /* an instruction not implemented / undefined: fault_insn */
#define A64_BRK      3      /* BRK #imm */
#define A64_STOPPED  4      /* c->stop was set (a hook asked) */

#define A64_PAGE_BITS 12
#define A64_L1 1024u        /* 4 MB per first level entry */
#define A64_L2 1024u

typedef struct a64cpu a64cpu;
typedef int (*a64_svc_fn)(a64cpu *c, uint32_t imm);   /* return 0 to fault */

typedef union { uint64_t d[2]; } a64vreg;            /* d[0]: bits 63..0, d[1]: bits 127..64 */

struct a64cpu {
    uint64_t x[31];
    uint64_t sp, pc;
    uint32_t n, z, cv_c, v;  /* NZCV, one flag each (0/1) */
    a64vreg vr[32];
    uint32_t fpcr, fpsr;
    uint64_t tpidr;
    uint64_t excl_addr;      /* the exclusive monitor (one address, -1: open) */
    uint8_t **l1[A64_L1];    /* page table: l1[a >> 22][(a >> 12) & 1023] */
    int stop;
    int fault;
    uint64_t fault_addr, fault_pc;
    uint32_t fault_insn;
    uint64_t icount;
    int depth;
    void *jb;                /* the running a64_run's jmp_buf (memory faults) */
    a64_svc_fn svc_hook;
    void *user;
};

void     a64_init(a64cpu *c);
void     a64_free(a64cpu *c);
int      a64_map(a64cpu *c, uint64_t addr, uint64_t size);          /* zero-filled; 0 when out of memory */
uint8_t *a64_host_ptr(a64cpu *c, uint64_t addr);                   /* NULL if unmapped */
int      a64_read_mem(a64cpu *c, uint64_t addr, void *dst, uint64_t n);
int      a64_write_mem(a64cpu *c, uint64_t addr, const void *src, uint64_t n);
/* run from c->pc until it reaches stop_pc (a return to there ends the run), a fault or c->stop */
int      a64_run(a64cpu *c, uint64_t stop_pc);
void     a64_describe_fault(a64cpu *c, char *buf, size_t n);

#endif
