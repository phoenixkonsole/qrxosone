/*
 * qrxarmcore: a 32-bit ARM (A32, ARM state only, little endian, user mode) interpreter for QRXAROS86's
 * AROS ARM programs. The ARMv6/ARMv7-A integer instruction set (with the ARMv7VE SDIV/UDIV and the
 * v6 parallel add/subtract instructions) and the VFPv2/VFPv3-D32 scalar floating point unit; no
 * Advanced SIMD and no Thumb (a branch to Thumb state stops the run with ARM_UNDEF). SVC #imm24 goes
 * to a hook, the way qrxa64core hands SVC to its caller. Runs on little- and big-endian hosts.
 *
 * Guest memory: 4 KB pages below 4 GB in a two-level table, mapped zero-filled on demand by the
 * caller (arm_map), as qrxa64core's.
 */
#ifndef QRXARMCORE_H
#define QRXARMCORE_H

#include <stdint.h>
#include <stddef.h>

#define ARM_OK       0
#define ARM_FAULT    1      /* memory: fault_addr */
#define ARM_UNDEF    2      /* an instruction not implemented / undefined: fault_insn (fault_thumb: Thumb) */
#define ARM_BRK      3      /* BKPT #imm: brk_imm */
#define ARM_STOPPED  4      /* c->stop was set (a hook asked) */

#define ARM_PAGE_BITS 12
#define ARM_L1 1024u        /* 4 MB per first level entry */
#define ARM_L2 1024u

typedef struct armcpu armcpu;
typedef int (*arm_svc_fn)(armcpu *c, uint32_t imm24);   /* return 0 to fault */

struct armcpu {
    /* the per-task state: everything before l1 (a task switch copies offsetof(armcpu, l1) bytes) */
    uint32_t r[16];          /* r13 sp, r14 lr, r15 the address of the current instruction */
    uint32_t n, z, cv_c, v, q;  /* NZCV and the sticky Q flag, one flag each (0/1) */
    uint32_t ge;             /* GE[3:0] of the parallel add/subtract instructions, for SEL */
    uint64_t d[32];          /* VFP d0..d31; s(2n) = low 32 bits of d(n), s(2n+1) = high 32 bits */
    uint32_t fpscr;
    uint32_t tpidruro;       /* CP15 c13,c0,3: user read-only thread ID */
    uint32_t tpidrurw;       /* CP15 c13,c0,2: user read/write thread ID */
    uint64_t excl_addr;      /* the exclusive monitor (one address, -1: open) */
    uint8_t **l1[ARM_L1];    /* page table: l1[a >> 22][(a >> 12) & 1023] */
    int stop;
    int fault;
    int fault_thumb;         /* ARM_UNDEF because of a branch to Thumb state (fault_addr: the target) */
    uint32_t fault_addr, fault_pc;
    uint32_t fault_insn;
    uint32_t brk_imm;        /* ARM_BRK: the BKPT immediate */
    uint64_t icount;
    int depth;
    void *jb;                /* the running arm_run's jmp_buf (memory faults) */
    arm_svc_fn svc_hook;
    void *user;
};

void     arm_init(armcpu *c);
void     arm_free(armcpu *c);
int      arm_map(armcpu *c, uint32_t addr, uint64_t size);          /* zero-filled; 0 when out of memory */
uint8_t *arm_host_ptr(armcpu *c, uint32_t addr);                   /* NULL if unmapped */
int      arm_read_mem(armcpu *c, uint32_t addr, void *dst, uint32_t n);
int      arm_write_mem(armcpu *c, uint32_t addr, const void *src, uint32_t n);
/* run from c->r[15] until it reaches stop_pc (a return to there ends the run), a fault or c->stop */
int      arm_run(armcpu *c, uint32_t stop_pc);
void     arm_describe_fault(armcpu *c, char *buf, size_t n);

#endif
