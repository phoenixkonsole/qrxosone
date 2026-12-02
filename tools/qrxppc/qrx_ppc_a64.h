/*
 * QRXPPC JIT for AArch64 hosts (Raspberry Pi 4, Apple silicon): PPC32 basic blocks -> AArch64.
 *
 * It runs behind the PowerPC door of the 68100EC64 (board service 18), on the host: the
 * guest's PowerPC memory is part of the EC64's RAM. qrx_ppc_run_a64 has the semantics of
 * qrx_ppc_run (the same registers, memory and status at the end); what it does not translate
 * the interpreter (qrx_ppc_step) runs, which also stays the reference for every fault.
 * Translations are dropped when the program runs icbi, when the caller says so (code was
 * loaded) or when the arena is full.
 */
#ifndef QRX_PPC_A64_H
#define QRX_PPC_A64_H

#include "qrx_ppc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qrx_a64 qrx_a64_t;

typedef struct {
    uint64_t blocks, translated, runs, jit_insns, interp_insns, flushes, links;
} qrx_a64_stats_t;

/* NULL where there is no AArch64 or no executable memory */
qrx_a64_t *qrx_a64_new(void);
void qrx_a64_flush(qrx_a64_t *j);
qrx_ppc_status_t qrx_ppc_run_a64(qrx_ppc_t *p, qrx_a64_t *j, uint32_t max_insns);
void qrx_a64_stats(const qrx_a64_t *j, qrx_a64_stats_t *s);
/* forget the translations of the code in [addr, addr + len) (icbi, CacheClearE) */
void qrx_a64_invalidate(qrx_a64_t *j, uint32_t addr, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* QRX_PPC_A64_H */
