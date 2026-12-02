/*
 * QRXMorphOS library calls that the host behind the PowerPC door answers itself.
 *
 * Behind the door (board service 18, qrx_ppc_door.h) every library call of the PowerPC code went
 * back to QRXMorphOS in the guest: the host stopped, the registers crossed the board twice, the
 * m68k64 code dispatched the call.  A third of BlueFox's calls are as simple as FindTask(NULL)
 * or an uncontended semaphore; these the host now does in the PowerPC memory itself, the same
 * way qrx_mos_exec.c does them, and runs on.  Everything else (a semaphore another task holds,
 * one released while tasks wait, other functions) still goes to the guest.
 *
 * The guest fills in the fast-call fields of the request block (QRX_PPCD_HLE...): ExecBase, the
 * EmulHandle, the running Process, its Forbid() nesting and whether tasks wait on semaphores.
 */
#ifndef QRX_MOS_FAST_H
#define QRX_MOS_FAST_H

#include "qrx_ppc.h"

#include <stdint.h>
#include <string.h>

#define QRX_MOS_FAST_MAGIC 0x46415331u     /* "FAS1" in QRX_PPCD_HLE: the fields are valid */
#define QRX_MOS_FAST_CALLDIRECTOS 0xFFF00010u   /* QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_CALLDIRECTOS */

typedef struct {
    uint32_t execbase;    /* the library base the calls go to (A6) */
    uint32_t emul;        /* EmulHandle: D0..D7 at 0, A0..A6 at 32 */
    uint32_t process;     /* FindTask(NULL), the owner of semaphores obtained */
    uint32_t forbid;      /* Forbid() nesting, in and out */
    uint32_t semwait;     /* tasks wait on a semaphore: releases go to the guest */
    uint32_t calls;       /* out: calls answered here */
} qrx_mos_fast_t;

static inline uint32_t qrx_mos_fast_rd32(const qrx_ppc_t *p, uint32_t a)
{
    const uint8_t *b = p->mem.data + a;
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static inline void qrx_mos_fast_wr32(qrx_ppc_t *p, uint32_t a, uint32_t v)
{
    uint8_t *b = p->mem.data + a;
    b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v;
}

static inline uint16_t qrx_mos_fast_rd16(const qrx_ppc_t *p, uint32_t a)
{
    return (uint16_t)(p->mem.data[a] << 8 | p->mem.data[a + 1]);
}

static inline void qrx_mos_fast_wr16(qrx_ppc_t *p, uint32_t a, uint16_t v)
{
    p->mem.data[a] = (uint8_t)(v >> 8);
    p->mem.data[a + 1] = (uint8_t)v;
}

/* qrx_mos_valid(): above the first longword, inside the memory */
static inline int qrx_mos_fast_ok(const qrx_ppc_t *p, uint32_t a, uint32_t len)
{
    return a >= 4u && a <= p->mem.size && len <= p->mem.size - a;
}

/* After a run that stopped with a fault at the EmulCallDirectOS entry: 1 when the call was
 * answered (r3 and the EmulHandle's D0 hold the result, the PowerPC goes on at LR), 0 when the
 * guest has to do it. */
static inline int qrx_mos_fast_call(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t a6, r = 0, s;
    int32_t lvo;
    if (p->cpu.pc != QRX_MOS_FAST_CALLDIRECTOS || p->fault_addr != p->cpu.pc ||
        !qrx_mos_fast_ok(p, f->emul, 64))
        return 0;
    a6 = qrx_mos_fast_rd32(p, f->emul + 32 + 6 * 4);
    if (a6 != f->execbase)
        return 0;
    lvo = (int32_t)p->cpu.gpr[3];
#define FAST_D(n) qrx_mos_fast_rd32(p, f->emul + (n) * 4u)
#define FAST_A(n) qrx_mos_fast_rd32(p, f->emul + 32u + (n) * 4u)
    switch (lvo) {
    case -294:                                  /* FindTask(name A1): only NULL, the caller */
        if (FAST_A(1))
            return 0;
        r = f->process;
        break;
    case -132:                                  /* Forbid */
        f->forbid++;
        break;
    case -138:                                  /* Permit */
        if (f->forbid)
            f->forbid--;
        break;
    case -624: {                                /* CopyMem(src A0, dst A1, size D0) */
        uint32_t src = FAST_A(0), dst = FAST_A(1), n = FAST_D(0);
        if (n && qrx_mos_fast_ok(p, src, n) && qrx_mos_fast_ok(p, dst, n))
            memmove(p->mem.data + dst, p->mem.data + src, n);
        break;
    }
    case -564:                                  /* ObtainSemaphore(sem A0) */
    case -678: {                                /* ObtainSemaphoreShared: the same here */
        uint32_t owner;
        uint16_t n;
        s = FAST_A(0);
        if (!qrx_mos_fast_ok(p, s, 46))
            return 0;
        owner = qrx_mos_fast_rd32(p, s + 40);
        n = qrx_mos_fast_rd16(p, s + 14);
        if (n && owner && owner != f->process)
            return 0;                           /* another task has it: the guest waits */
        qrx_mos_fast_wr16(p, s + 14, (uint16_t)(n + 1));
        qrx_mos_fast_wr16(p, s + 44, (uint16_t)(qrx_mos_fast_rd16(p, s + 44) + 1));
        qrx_mos_fast_wr32(p, s + 40, f->process);
        break;
    }
    case -570: {                                /* ReleaseSemaphore(sem A0) */
        uint16_t n;
        s = FAST_A(0);
        if (!qrx_mos_fast_ok(p, s, 46))
            return 0;
        n = qrx_mos_fast_rd16(p, s + 14);
        if (n == 1 && f->semwait)
            return 0;                           /* free now, and someone may be waiting */
        if (n) {
            qrx_mos_fast_wr16(p, s + 14, (uint16_t)(n - 1));
            qrx_mos_fast_wr16(p, s + 44, (uint16_t)(qrx_mos_fast_rd16(p, s + 44) - 1));
            if (n == 1)
                qrx_mos_fast_wr32(p, s + 40, 0);
        }
        break;
    }
    default:
        return 0;
    }
#undef FAST_D
#undef FAST_A
    qrx_mos_fast_wr32(p, f->emul, r);           /* D0 */
    p->cpu.gpr[3] = r;
    p->cpu.pc = p->cpu.lr;
    f->calls++;
    return 1;
}

#endif /* QRX_MOS_FAST_H */
