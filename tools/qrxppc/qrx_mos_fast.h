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

#include <math.h>
#include <stdint.h>
#include <string.h>

#define QRX_MOS_FAST_MAGIC 0x46415331u     /* "FAS1" in QRX_PPCD_HLE: the fields are valid */
#define QRX_MOS_FAST_MAGIC2 0x46415332u    /* "FAS2": and the newlib ones (QRX_PPCD_NLPC...) */
#define QRX_MOS_FAST_MAGIC3 0x46415333u    /* "FAS3": and QRX_PPCD_EXSLOT2 (mutexes, CopyMem), QRX_PPCD_UTPC */

/* QRXOS4's newlib.library functions the host answers (qrx_os4_newlib.c does the same):
 * pure memory, string and math functions, arguments from r3, the result in r3 or f1 */
enum {
    QRX_MOS_FAST_NL_MEMCPY, QRX_MOS_FAST_NL_MEMMOVE, QRX_MOS_FAST_NL_MEMSET, QRX_MOS_FAST_NL_MEMCMP,
    QRX_MOS_FAST_NL_STRLEN, QRX_MOS_FAST_NL_STRCMP, QRX_MOS_FAST_NL_STRNCMP, QRX_MOS_FAST_NL_STRCHR,
    QRX_MOS_FAST_NL_STRRCHR, QRX_MOS_FAST_NL_STRCPY, QRX_MOS_FAST_NL_SQRT, QRX_MOS_FAST_NL_SQRTF,
    QRX_MOS_FAST_NL_FLOOR, QRX_MOS_FAST_NL_FLOORF, QRX_MOS_FAST_NL_CEIL, QRX_MOS_FAST_NL_CEILF,
    QRX_MOS_FAST_NL                         /* 16 */
};
/* QRXOS4's exec interface: the calls the host answers (Self in r3, the arguments from r4) */
enum { QRX_MOS_FAST_EX_FINDTASK, QRX_MOS_FAST_EX_OBTAIN, QRX_MOS_FAST_EX_OBTAINSHARED, QRX_MOS_FAST_EX_RELEASE,
       QRX_MOS_FAST_EX_V1,                  /* (the first four: QRX_PPCD_EXSLOT; the rest: EXSLOT2, "FAS3") */
       QRX_MOS_FAST_EX_MUTEXOBTAIN = QRX_MOS_FAST_EX_V1, QRX_MOS_FAST_EX_MUTEXRELEASE, QRX_MOS_FAST_EX_MUTEXATTEMPT,
       QRX_MOS_FAST_EX_ATTEMPT, QRX_MOS_FAST_EX_COPYMEM, QRX_MOS_FAST_EX_COPYMEMQUICK, QRX_MOS_FAST_EX };
/* a mutex of QRXOS4 is a SignalSemaphore (AllocSysObject ASOT_MUTEX); C libraries such as clib4
 * take one around each stdio call (TeX Live: 230,000 MutexObtain/MutexRelease for one page) */
#define QRX_MOS_FAST_EX_NAMES { "FindTask", "ObtainSemaphore", "ObtainSemaphoreShared", "ReleaseSemaphore", \
                                "MutexObtain", "MutexRelease", "MutexAttempt", "AttemptSemaphore", \
                                "CopyMem", "CopyMemQuick" }
/* QRXOS4's utility interface: MoveMem and SetMem (TeX Live: 76,000 calls for one page) */
enum { QRX_MOS_FAST_UT_MOVEMEM, QRX_MOS_FAST_UT_SETMEM, QRX_MOS_FAST_UT };
#define QRX_MOS_FAST_UT_NAMES { "MoveMem", "SetMem" }
#define QRX_MOS_FAST_NL_NAMES { "memcpy", "memmove", "memset", "memcmp", "strlen", "strcmp", "strncmp", \
                                "strchr", "strrchr", "strcpy", "sqrt", "sqrtf", "floor", "floorf", "ceil", "ceilf" }
#define QRX_MOS_FAST_CALLDIRECTOS 0xFFF00010u   /* QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_CALLDIRECTOS */

typedef struct {
    uint32_t execbase;    /* the library base the calls go to (A6) */
    uint32_t emul;        /* EmulHandle: D0..D7 at 0, A0..A6 at 32 */
    uint32_t process;     /* FindTask(NULL), the owner of semaphores obtained */
    uint32_t forbid;      /* Forbid() nesting, in and out */
    uint32_t semwait;     /* tasks wait on a semaphore: releases go to the guest */
    uint32_t calls;       /* out: calls answered here */
    uint32_t nl_pc;       /* QRXOS4's newlib.library: its call window (pc & 0xFFFF0000), 0: none */
    uint16_t nl_slot[QRX_MOS_FAST_NL];   /* the slot of each QRX_MOS_FAST_NL_ function, 0xFFFF none */
    uint32_t ex_pc;       /* QRXOS4's exec interface: its call window, 0: none */
    uint16_t ex_slot[QRX_MOS_FAST_EX];
    uint32_t ut_pc;       /* QRXOS4's utility interface: its call window, 0: none */
    uint16_t ut_slot[QRX_MOS_FAST_UT];
    uint32_t gl_pc;       /* QRXOS4's mesa.library: its call window, 0: none */
    uint32_t gl_n;        /* slots of the table */
    uint64_t gl_tab, gl_cur, gl_lim;     /* guest addresses: table, qgl_cur, qgl_lim */
    uint8_t *ram;         /* (the host: the guest's RAM, for those) */
    uint64_t ram_size;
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

/* the length of the string at a, or -1 when it runs out of the memory */
static inline int64_t qrx_mos_fast_strlen(const qrx_ppc_t *p, uint32_t a)
{
    const uint8_t *z;
    if (a < 4u || a >= p->mem.size)
        return -1;
    z = (const uint8_t *)memchr(p->mem.data + a, 0, p->mem.size - a);
    return z ? (int64_t)(z - (p->mem.data + a)) : -1;
}

static inline double qrx_mos_fast_fpr(const qrx_ppc_t *p, unsigned n)
{
    double d;
    memcpy(&d, &p->cpu.fpr[n], 8);
    return d;
}

/* A call into QRXOS4's newlib.library: 1 when answered here (as qrx_os4_newlib.c would: r3, or
 * f1 and r3 = 0, the PowerPC goes on at LR), 0 when the guest has to do it (another function,
 * a pointer outside the memory). */
static inline int qrx_mos_fast_newlib(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t slot = (p->cpu.pc & 0xFFFFu) / 4u, r = 0, a = p->cpu.gpr[3], b = p->cpu.gpr[4], n = p->cpu.gpr[5];
    unsigned k;
    double d = 0;
    int fp = 0;
    for (k = 0; k < QRX_MOS_FAST_NL; k++)
        if (f->nl_slot[k] == slot)
            break;
    switch (k) {
    case QRX_MOS_FAST_NL_MEMCPY:
    case QRX_MOS_FAST_NL_MEMMOVE:
        if (n && qrx_mos_fast_ok(p, a, n) && qrx_mos_fast_ok(p, b, n))
            memmove(p->mem.data + a, p->mem.data + b, n);
        else if (n)
            return 0;
        r = a;
        break;
    case QRX_MOS_FAST_NL_MEMSET:
        if (n && qrx_mos_fast_ok(p, a, n))
            memset(p->mem.data + a, (int)b, n);
        else if (n)
            return 0;
        r = a;
        break;
    case QRX_MOS_FAST_NL_MEMCMP:
        if (!n)
            break;
        if (!qrx_mos_fast_ok(p, a, n) || !qrx_mos_fast_ok(p, b, n))
            return 0;
        r = (uint32_t)memcmp(p->mem.data + a, p->mem.data + b, n);
        break;
    case QRX_MOS_FAST_NL_STRLEN: {
        int64_t l = qrx_mos_fast_strlen(p, a);
        if (l < 0)
            return 0;
        r = (uint32_t)l;
        break;
    }
    case QRX_MOS_FAST_NL_STRCMP:
    case QRX_MOS_FAST_NL_STRNCMP:
        if (qrx_mos_fast_strlen(p, a) < 0 || qrx_mos_fast_strlen(p, b) < 0)
            return 0;
        r = (uint32_t)(k == QRX_MOS_FAST_NL_STRCMP ? strcmp((char *)p->mem.data + a, (char *)p->mem.data + b)
                                                    : strncmp((char *)p->mem.data + a, (char *)p->mem.data + b, n));
        break;
    case QRX_MOS_FAST_NL_STRCHR:
    case QRX_MOS_FAST_NL_STRRCHR: {
        char *z;
        if (qrx_mos_fast_strlen(p, a) < 0)
            return 0;
        z = k == QRX_MOS_FAST_NL_STRCHR ? strchr((char *)p->mem.data + a, (int)(b & 0xFF))
                                        : strrchr((char *)p->mem.data + a, (int)(b & 0xFF));
        r = z ? (uint32_t)((uint8_t *)z - p->mem.data) : 0;
        break;
    }
    case QRX_MOS_FAST_NL_STRCPY: {
        int64_t l = qrx_mos_fast_strlen(p, b);
        if (l < 0 || !qrx_mos_fast_ok(p, a, (uint32_t)l + 1u))
            return 0;
        memmove(p->mem.data + a, p->mem.data + b, (size_t)l + 1u);
        r = a;
        break;
    }
    case QRX_MOS_FAST_NL_SQRT:   d = sqrt(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    case QRX_MOS_FAST_NL_SQRTF:  d = (double)(float)sqrt(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    case QRX_MOS_FAST_NL_FLOOR:  d = floor(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    case QRX_MOS_FAST_NL_FLOORF: d = (double)(float)floor(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    case QRX_MOS_FAST_NL_CEIL:   d = ceil(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    case QRX_MOS_FAST_NL_CEILF:  d = (double)(float)ceil(qrx_mos_fast_fpr(p, 1)); fp = 1; break;
    default:
        return 0;
    }
    if (fp)
        memcpy(&p->cpu.fpr[1], &d, 8);
    p->cpu.gpr[3] = r;
    p->cpu.pc = p->cpu.lr;
    f->calls++;
    return 1;
}

static inline uint32_t qrx_mos_fast_be32(const uint8_t *b)
{
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static inline void qrx_mos_fast_put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v;
}

/* A GL call into QRXOS4's mesa.library that only puts its arguments into the GL stream (the table
 * of gen_os4_mesa.py says which): the host writes the words qgl_gl...() would write, big-endian at
 * qgl_cur in the guest's RAM, and moves qgl_cur on. 0 when the guest has to (another call, no room
 * left in the stream: the guest sends it then). */
static inline int qrx_mos_fast_gl(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t slot = (p->cpu.pc & 0xFFFFu) / 4u, w0, kinds, nw, na, k, gi = 4, fi = 1;
    uint64_t cur, lim, t;
    uint8_t *o;
    if (slot >= f->gl_n || !f->ram)
        return 0;
    t = f->gl_tab + 8u * slot;
    if (t + 8u > f->ram_size || f->gl_cur + 8u > f->ram_size || f->gl_lim + 8u > f->ram_size)
        return 0;
    w0 = qrx_mos_fast_be32(f->ram + t);
    kinds = qrx_mos_fast_be32(f->ram + t + 4);
    if (!w0)
        return 0;
    nw = (w0 >> 8) & 0xFFFu;
    na = w0 & 0xFFu;
    cur = (uint64_t)qrx_mos_fast_be32(f->ram + f->gl_cur) << 32 | qrx_mos_fast_be32(f->ram + f->gl_cur + 4);
    lim = (uint64_t)qrx_mos_fast_be32(f->ram + f->gl_lim) << 32 | qrx_mos_fast_be32(f->ram + f->gl_lim + 4);
    if (!cur || cur > lim || (lim - cur) / 4u < nw + 1u || cur + 4u * (nw + 1u) > f->ram_size)
        return 0;
    o = f->ram + cur;
    qrx_mos_fast_put32(o, (w0 & 0xFFF00000u) | nw);
    o += 4;
    for (k = 0; k < na; k++) {
        uint32_t kind = (kinds >> (3 * k)) & 7u, v;
        if (kind == 6 || kind == 7) {
            double d;
            memcpy(&d, &p->cpu.fpr[fi++], 8);
            if (kind == 6) {
                float x = (float)d;
                memcpy(&v, &x, 4);
                qrx_mos_fast_put32(o, v);
                o += 4;
            } else {
                uint64_t bits;
                memcpy(&bits, &d, 8);
                qrx_mos_fast_put32(o, (uint32_t)(bits >> 32));
                qrx_mos_fast_put32(o + 4, (uint32_t)bits);
                o += 8;
            }
            continue;
        }
        v = p->cpu.gpr[gi++];
        if (kind == 2) v &= 0xFFu;
        else if (kind == 3) v = (uint32_t)(int32_t)(int8_t)v;
        else if (kind == 4) v &= 0xFFFFu;
        else if (kind == 5) v = (uint32_t)(int32_t)(int16_t)v;
        qrx_mos_fast_put32(o, v);
        o += 4;
    }
    cur += 4u * (nw + 1u);
    qrx_mos_fast_put32(f->ram + f->gl_cur, (uint32_t)(cur >> 32));
    qrx_mos_fast_put32(f->ram + f->gl_cur + 4, (uint32_t)cur);
    p->cpu.gpr[3] = 0;
    p->cpu.pc = p->cpu.lr;
    f->calls++;
    return 1;
}

/* ObtainSemaphore(Shared) (release 0) and ReleaseSemaphore (release 1) on the semaphore at s, as
 * qrx_mos_exec.c does them: 1 when done here, 0 when the guest has to (held by another task, waiters) */
static inline int qrx_mos_fast_sem(qrx_ppc_t *p, qrx_mos_fast_t *f, uint32_t s, int release)
{
    uint16_t n;
    if (!qrx_mos_fast_ok(p, s, 46))
        return 0;
    n = qrx_mos_fast_rd16(p, s + 14);
    if (release != 1) {                         /* 0 exclusive, 2 shared: ss_Owner NULL */
        uint32_t owner = qrx_mos_fast_rd32(p, s + 40);
        if (n && owner != f->process && !(release == 2 && !owner))
            return 0;                           /* another task has it: the guest waits */
        if (release == 2 && (!n || !owner))
            owner = 0;
        else
            owner = f->process;
        qrx_mos_fast_wr16(p, s + 14, (uint16_t)(n + 1));
        qrx_mos_fast_wr16(p, s + 44, (uint16_t)(qrx_mos_fast_rd16(p, s + 44) + 1));
        qrx_mos_fast_wr32(p, s + 40, owner);
        return 1;
    }
    if (n == 1 && f->semwait)
        return 0;                               /* free now, and someone may be waiting */
    if (n) {
        qrx_mos_fast_wr16(p, s + 14, (uint16_t)(n - 1));
        qrx_mos_fast_wr16(p, s + 44, (uint16_t)(qrx_mos_fast_rd16(p, s + 44) - 1));
        if (n == 1)
            qrx_mos_fast_wr32(p, s + 40, 0);
    }
    return 1;
}

/* A call into QRXOS4's exec interface (Wesnoth makes millions of FindTask(NULL) and semaphore
 * calls): FindTask(NULL) and the uncontended semaphores here, the rest in the guest */
static inline int qrx_mos_fast_os4exec(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t slot = (p->cpu.pc & 0xFFFFu) / 4u, a = p->cpu.gpr[4], r = 0;
    unsigned k;
    for (k = 0; k < QRX_MOS_FAST_EX; k++)
        if (f->ex_slot[k] == slot)
            break;
    switch (k) {
    case QRX_MOS_FAST_EX_FINDTASK:
        if (a)
            return 0;
        r = f->process;
        break;
    case QRX_MOS_FAST_EX_OBTAIN:
    case QRX_MOS_FAST_EX_OBTAINSHARED:
    case QRX_MOS_FAST_EX_MUTEXOBTAIN:
        if (!qrx_mos_fast_sem(p, f, a, k == QRX_MOS_FAST_EX_OBTAINSHARED ? 2 : 0))
            return 0;
        break;
    case QRX_MOS_FAST_EX_RELEASE:
    case QRX_MOS_FAST_EX_MUTEXRELEASE:
        if (!qrx_mos_fast_sem(p, f, a, 1))
            return 0;
        break;
    case QRX_MOS_FAST_EX_MUTEXATTEMPT:
    case QRX_MOS_FAST_EX_ATTEMPT:
        /* TRUE when it could be had at once; FALSE (no waiting) when another task holds it */
        if (!qrx_mos_fast_ok(p, a, 46))
            return 0;
        if (qrx_mos_fast_rd16(p, a + 14) && qrx_mos_fast_rd32(p, a + 40) != f->process)
            r = 0;
        else if (!qrx_mos_fast_sem(p, f, a, 0))
            return 0;
        else
            r = 1;
        break;
    case QRX_MOS_FAST_EX_COPYMEM:
    case QRX_MOS_FAST_EX_COPYMEMQUICK: {
        /* CopyMem(source, dest, size): TeX Live 40,000 times for one page */
        uint32_t d = p->cpu.gpr[5], n = p->cpu.gpr[6];
        if (n && (!qrx_mos_fast_ok(p, a, n) || !qrx_mos_fast_ok(p, d, n)))
            return 0;
        if (n)
            memmove(p->mem.data + d, p->mem.data + a, n);
        r = p->cpu.gpr[3];
        break;
    }
    default:
        return 0;
    }
    p->cpu.gpr[3] = r;
    p->cpu.pc = p->cpu.lr;
    f->calls++;
    return 1;
}

/* A call into QRXOS4's utility interface: MoveMem(source, dest, size), SetMem(dest, c, size) */
static inline int qrx_mos_fast_os4util(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t slot = (p->cpu.pc & 0xFFFFu) / 4u, a = p->cpu.gpr[4], b = p->cpu.gpr[5], n = p->cpu.gpr[6];
    if (slot == f->ut_slot[QRX_MOS_FAST_UT_MOVEMEM]) {
        if (n && (!qrx_mos_fast_ok(p, a, n) || !qrx_mos_fast_ok(p, b, n)))
            return 0;
        if (n)
            memmove(p->mem.data + b, p->mem.data + a, n);
        p->cpu.gpr[3] = 0;
    }
    else if (slot == f->ut_slot[QRX_MOS_FAST_UT_SETMEM]) {
        if (n && !qrx_mos_fast_ok(p, a, n))
            return 0;
        if (n)
            memset(p->mem.data + a, (int)(b & 0xFFu), n);
        p->cpu.gpr[3] = a;              /* APTR SetMem(): the destination (clib4's memset returns it) */
    }
    else
        return 0;
    p->cpu.pc = p->cpu.lr;
    f->calls++;
    return 1;
}

/* After a run that stopped with a fault at the EmulCallDirectOS entry: 1 when the call was
 * answered (r3 and the EmulHandle's D0 hold the result, the PowerPC goes on at LR), 0 when the
 * guest has to do it. */
static inline int qrx_mos_fast_call(qrx_ppc_t *p, qrx_mos_fast_t *f)
{
    uint32_t a6, r = 0;
    int32_t lvo;
    if (f->nl_pc && (p->cpu.pc & 0xFFFF0000u) == f->nl_pc && p->fault_addr == p->cpu.pc)
        return qrx_mos_fast_newlib(p, f);
    if (f->gl_pc && (p->cpu.pc & 0xFFFF0000u) == f->gl_pc && p->fault_addr == p->cpu.pc)
        return qrx_mos_fast_gl(p, f);
    if (f->ex_pc && (p->cpu.pc & 0xFFFF0000u) == f->ex_pc && p->fault_addr == p->cpu.pc)
        return qrx_mos_fast_os4exec(p, f);
    if (f->ut_pc && (p->cpu.pc & 0xFFFF0000u) == f->ut_pc && p->fault_addr == p->cpu.pc)
        return qrx_mos_fast_os4util(p, f);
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
    case -678:                                  /* ObtainSemaphoreShared */
        if (!qrx_mos_fast_sem(p, f, FAST_A(0), lvo == -678 ? 2 : 0))
            return 0;
        break;
    case -570:                                  /* ReleaseSemaphore(sem A0) */
        if (!qrx_mos_fast_sem(p, f, FAST_A(0), 1))
            return 0;
        break;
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
