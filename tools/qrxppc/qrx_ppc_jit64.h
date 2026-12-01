/*
 * QRXPPC JIT for the 68100EC64 (m68k64, QRX OS One 64): PPC32 basic blocks
 * become 68100EC64 long-mode code, which the EC64 engine's own JIT turns into
 * host code.  See qrx_ppc_jit64.cpp for the code it generates.
 *
 * The interpreter (qrx_ppc.c) stays the reference: every instruction the
 * translator does not handle ends a block and runs there, and so does every
 * load or store outside [access_floor, mem.size).
 *
 * The translator itself is portable C++ (no C++ runtime needed) so that a
 * host test can run its output on the engine's reference 68100EC64
 * interpreter; only qrx_ppc_run_jit64() needs to run on an m68k64 machine.
 */
#ifndef QRX_PPC_JIT64_H
#define QRX_PPC_JIT64_H

#ifdef __cplusplus
extern "C" {
#endif

#include "qrx_ppc.h"

typedef struct qrx_jit64 qrx_jit64_t;

/* The layout of qrx_ppc_t the generated code addresses (offsets in bytes).
 * qrx_jit64_new() fills it with this build's offsetof(); a host test may
 * describe the target's layout instead. */
typedef struct {
    uint32_t gpr, pc, lr, ctr, cr, xer;   /* gpr: gpr[0] */
    uint32_t mem_data;                    /* the uint8_t * of mem.data (8 bytes) */
} qrx_jit64_layout_t;

/* arena: memory for the generated code (executable; AROS has no protection) */
qrx_jit64_t *qrx_jit64_new(void *arena, uint32_t arena_size);
void qrx_jit64_set_layout(qrx_jit64_t *j, const qrx_jit64_layout_t *l);
void qrx_jit64_free(qrx_jit64_t *j);

/* Forget every translation (CacheClearU, code loaded over old code). */
void qrx_jit64_flush(qrx_jit64_t *j);
/* Forget the translations of the PPC code in [addr, addr + len) (icbi,
 * CacheClearE): only those blocks are translated again. */
void qrx_jit64_invalidate(qrx_jit64_t *j, uint32_t addr, uint32_t len);

/* Translate the block at pc.  Returns its code (inside the arena) and the
 * number of PPC instructions in it (0: the first instruction is not
 * translated; the interpreter runs it).  floor/size: the guest addresses
 * loads and stores may use without asking the interpreter. */
const uint8_t *qrx_jit64_translate(qrx_jit64_t *j, const qrx_ppc_t *p, uint32_t pc,
                                   uint32_t *ninsns, uint32_t *nbytes);

/* Run up to about max_insns instructions like qrx_ppc_run(): blocks of
 * generated code, the interpreter for everything else.  Only on m68k64
 * (elsewhere it is qrx_ppc_run). */
qrx_ppc_status_t qrx_ppc_run_jit64(qrx_ppc_t *p, qrx_jit64_t *j, uint32_t max_insns);

/* counters for --stats */
typedef struct {
    uint32_t blocks, translated_insns, flushes, lookups_missed, invalidated, tries;
    uint64_t block_runs, jit_insns, interp_insns;
} qrx_jit64_stats_t;
void qrx_jit64_get_stats(const qrx_jit64_t *j, qrx_jit64_stats_t *s);
/* the most interpreted instructions: opcode * 1024 + extended opcode */
unsigned qrx_jit64_top_interp(const qrx_jit64_t *j, uint32_t *ops, uint32_t *counts, unsigned max);

#ifdef __cplusplus
}
#endif

#endif
