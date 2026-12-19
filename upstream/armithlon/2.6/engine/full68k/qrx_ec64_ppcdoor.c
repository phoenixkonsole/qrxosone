/* QRX OS One 64: PowerPC code of QRXOS4 and QRXMorphOS runs on the host (board service 18).
 *
 * The guest's QRXPPC hands its registers over in a request block (tools/qrxppc/qrx_ppc_door.h);
 * the host runs tools/qrxppc/qrx_ppc.c, the same interpreter, natively on the PowerPC memory in
 * the EC64's RAM, and gives the registers back when the program needs the guest. Each call has its
 * own qrx_ppc_t, so the cores of the EC64 can use the door at the same time.
 * QRX_EC64_PPCDOOR=0 turns it off (the guest then interprets as before). */
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ppc.h"
#include "qrx_ppc_door.h"
#include "qrx_ppc_a64.h"
#include "qrx_mos_fast.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void wr32(uint8_t *p, uint32_t x) { uint32_t v = __builtin_bswap32(x); memcpy(p, &v, 4); }

static _Atomic uint64_t door_calls, door_insns, jit_calls, fast_calls;
/* the AArch64 JIT (qrx_ppc_a64.c): one translation cache, used by one core at a time (the others
 * interpret meanwhile); QRX_EC64_PPCJIT=0 turns it off */
static pthread_mutex_t jit_lock = PTHREAD_MUTEX_INITIALIZER;
static qrx_a64_t *jit;
static int jit_state;                      /* 0 not tried, 1 on, -1 off */
static uint32_t jit_gen;
static _Atomic uint64_t cleared_base;      /* the region whose old m68k translations were dropped */

bool qrx_ec64_ppcdoor_available(void)
{
    const char *e = getenv("QRX_EC64_PPCDOOR");
    return !(e && !strcmp(e, "0"));
}

/* QRXMorphOS' policy (mos_access in qrx_mos.c): its low page faults, but for ExecBase at 4 */
static int door_access(void *ctx, uint32_t addr, uint32_t size, unsigned access)
{
    uint32_t floor = (uint32_t)(uintptr_t)ctx;
    if (addr >= floor)
        return 1;
    return addr >= 4u && addr + size <= 8u && access == QRX_PPC_ACCESS_READ;
}

void qrx_ec64_ppcdoor_call(qec64_cpu *c, uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    qrx_ppc_t p;
    uint64_t base = (uint64_t)rd32(q + QRX_PPCD_MEM) << 32 | rd32(q + QRX_PPCD_MEM + 4);
    uint32_t size = rd32(q + QRX_PPCD_MEMSIZE), floor = rd32(q + QRX_PPCD_FLOOR), i;
    wr32(q + QRX_PPCD_STATUS, 0xFFFFFFFFu);
    if (rd32(q + QRX_PPCD_OP) != QRX_PPC_DOOR_OP_RUN || !size || base >= ram_size || ram_size - base < size)
        return;
    if (atomic_exchange(&cleared_base, base) != base)
        qec64_host_wrote(c, base, size);   /* m68k code once translated there is gone */
    memset(&p, 0, sizeof p);
    p.mem.data = ram + base;
    p.mem.size = size;
    if (floor) {
        p.access = door_access;
        p.access_ctx = (void *)(uintptr_t)floor;
        p.access_floor = floor;
    }
    p.real_hw = (int)rd32(q + QRX_PPCD_REALHW);
    p.tb = (uint64_t)rd32(q + QRX_PPCD_TB) << 32 | rd32(q + QRX_PPCD_TB + 4);
    p.resv_addr = rd32(q + QRX_PPCD_RESV);
    p.resv_valid = (int)rd32(q + QRX_PPCD_RESV + 4);
    for (i = 0; i < 32; i++) {
        p.cpu.gpr[i] = rd32(q + QRX_PPCD_GPR + 4 * i);
        p.cpu.fpr[i] = (uint64_t)rd32(q + QRX_PPCD_FPR + 8 * i) << 32 | rd32(q + QRX_PPCD_FPR + 8 * i + 4);
    }
    p.cpu.pc = rd32(q + QRX_PPCD_PC);
    p.cpu.lr = rd32(q + QRX_PPCD_LR);
    p.cpu.ctr = rd32(q + QRX_PPCD_CTR);
    p.cpu.cr = rd32(q + QRX_PPCD_CR);
    p.cpu.xer = rd32(q + QRX_PPCD_XER);
    p.cpu.msr = rd32(q + QRX_PPCD_MSR);
    p.cpu.srr0 = rd32(q + QRX_PPCD_SRR0);
    p.cpu.srr1 = rd32(q + QRX_PPCD_SRR1);
    p.cpu.fpscr = rd32(q + QRX_PPCD_FPSCR);

    qrx_ppc_status_t st;
    if (!jit_state) {
        const char *e = getenv("QRX_EC64_PPCJIT");
        pthread_mutex_lock(&jit_lock);
        if (!jit_state) {
            jit = (e && !strcmp(e, "0")) ? NULL : qrx_a64_new();
            jit_state = jit ? 1 : -1;
        }
        pthread_mutex_unlock(&jit_lock);
    }
    if (jit_state > 0) {   /* code the guest changed (CacheClearE): those translations go, whoever runs now */
        uint32_t n = rd32(q + QRX_PPCD_NINVAL);
        if (n && n <= QRX_PPCD_MAXINVAL) {
            pthread_mutex_lock(&jit_lock);
            for (i = 0; i < n; i++)
                qrx_a64_invalidate(jit, rd32(q + QRX_PPCD_INVAL + 8 * i), rd32(q + QRX_PPCD_INVAL + 8 * i + 4));
            pthread_mutex_unlock(&jit_lock);
        }
    }
    /* QRXMorphOS' simple exec calls are answered here and the code runs on (qrx_mos_fast.h) */
    qrx_mos_fast_t fc;
    uint32_t hle = rd32(q + QRX_PPCD_HLE);
    int fast = hle == QRX_MOS_FAST_MAGIC || hle == QRX_MOS_FAST_MAGIC2 || hle == QRX_MOS_FAST_MAGIC3;
    uint32_t max = rd32(q + QRX_PPCD_MAX), done = 0;
    if (fast) {
        fc.execbase = rd32(q + QRX_PPCD_EXECBASE);
        fc.emul = rd32(q + QRX_PPCD_EMUL);
        fc.process = rd32(q + QRX_PPCD_PROCESS);
        fc.forbid = rd32(q + QRX_PPCD_FORBID);
        fc.semwait = rd32(q + QRX_PPCD_SEMWAIT);
        fc.calls = 0;
        fc.nl_pc = 0;
        fc.gl_pc = 0;
        fc.ex_pc = 0;
        fc.ut_pc = 0;
        fc.ram = ram;
        fc.ram_size = ram_size;
        if (hle == QRX_MOS_FAST_MAGIC2 || hle == QRX_MOS_FAST_MAGIC3) {   /* and QRXOS4's newlib and mesa */
            fc.ex_pc = rd32(q + QRX_PPCD_EXPC) & 0xFFFF0000u;
            for (i = 0; i < QRX_MOS_FAST_EX_V1; i++)
                fc.ex_slot[i] = (uint16_t)(rd32(q + QRX_PPCD_EXSLOT + 4 * (i / 2)) >> (i & 1 ? 0 : 16));
            for (i = QRX_MOS_FAST_EX_V1; i < QRX_MOS_FAST_EX; i++)   /* the mutexes: only a "FAS3" block has them */
                fc.ex_slot[i] = hle != QRX_MOS_FAST_MAGIC3 ? 0xFFFFu :
                    (uint16_t)(rd32(q + QRX_PPCD_EXSLOT2 + 4 * ((i - QRX_MOS_FAST_EX_V1) / 2)) >> (i & 1 ? 0 : 16));
            if (hle == QRX_MOS_FAST_MAGIC3) {   /* and its utility interface */
                fc.ut_pc = rd32(q + QRX_PPCD_UTPC) & 0xFFFF0000u;
                fc.ut_slot[0] = (uint16_t)(rd32(q + QRX_PPCD_UTSLOT) >> 16);
                fc.ut_slot[1] = (uint16_t)rd32(q + QRX_PPCD_UTSLOT);
            }
            fc.gl_pc = rd32(q + QRX_PPCD_GLPC) & 0xFFFF0000u;
            fc.gl_n = rd32(q + QRX_PPCD_GLN);
            fc.gl_tab = (uint64_t)rd32(q + QRX_PPCD_GLTAB) << 32 | rd32(q + QRX_PPCD_GLTAB + 4);
            fc.gl_cur = (uint64_t)rd32(q + QRX_PPCD_GLCUR) << 32 | rd32(q + QRX_PPCD_GLCUR + 4);
            fc.gl_lim = (uint64_t)rd32(q + QRX_PPCD_GLLIM) << 32 | rd32(q + QRX_PPCD_GLLIM + 4);
            fc.nl_pc = rd32(q + QRX_PPCD_NLPC) & 0xFFFF0000u;
            for (i = 0; i < QRX_MOS_FAST_NL; i++)
                fc.nl_slot[i] = (uint16_t)(rd32(q + QRX_PPCD_NLSLOT + 4 * (i / 2)) >> (i & 1 ? 0 : 16));
        }
    }
    if (jit_state > 0 && pthread_mutex_trylock(&jit_lock) == 0) {
        uint32_t gen = rd32(q + QRX_PPCD_FLUSH);
        if (gen != jit_gen) {
            qrx_a64_flush(jit);             /* the guest loaded code */
            jit_gen = gen;
        }
        for (;;) {
            st = qrx_ppc_run_a64(&p, jit, max - done);
            done += p.insns;
            if (!fast || st != QRX_PPC_FAULT || done >= max || !qrx_mos_fast_call(&p, &fc))
                break;
        }
        pthread_mutex_unlock(&jit_lock);
        atomic_fetch_add(&jit_calls, 1);
    } else {
        for (;;) {
            st = qrx_ppc_run(&p, max - done);
            done += p.insns;
            if (!fast || st != QRX_PPC_FAULT || done >= max || !qrx_mos_fast_call(&p, &fc))
                break;
        }
    }
    p.insns = done;
    if (fast) {
        wr32(q + QRX_PPCD_FORBID, fc.forbid);
        wr32(q + QRX_PPCD_FASTN, fc.calls);
        atomic_fetch_add(&fast_calls, fc.calls);
    }

    for (i = 0; i < 32; i++) {
        wr32(q + QRX_PPCD_GPR + 4 * i, p.cpu.gpr[i]);
        wr32(q + QRX_PPCD_FPR + 8 * i, (uint32_t)(p.cpu.fpr[i] >> 32));
        wr32(q + QRX_PPCD_FPR + 8 * i + 4, (uint32_t)p.cpu.fpr[i]);
    }
    wr32(q + QRX_PPCD_PC, p.cpu.pc);
    wr32(q + QRX_PPCD_LR, p.cpu.lr);
    wr32(q + QRX_PPCD_CTR, p.cpu.ctr);
    wr32(q + QRX_PPCD_CR, p.cpu.cr);
    wr32(q + QRX_PPCD_XER, p.cpu.xer);
    wr32(q + QRX_PPCD_MSR, p.cpu.msr);
    wr32(q + QRX_PPCD_SRR0, p.cpu.srr0);
    wr32(q + QRX_PPCD_SRR1, p.cpu.srr1);
    wr32(q + QRX_PPCD_FPSCR, p.cpu.fpscr);
    wr32(q + QRX_PPCD_TB, (uint32_t)(p.tb >> 32));
    wr32(q + QRX_PPCD_TB + 4, (uint32_t)p.tb);
    wr32(q + QRX_PPCD_RESV, p.resv_addr);
    wr32(q + QRX_PPCD_RESV + 4, (uint32_t)p.resv_valid);
    wr32(q + QRX_PPCD_FAULT, p.fault_addr);
    wr32(q + QRX_PPCD_EXECUTED, p.insns);
    wr32(q + QRX_PPCD_STATUS, (uint32_t)st);
    atomic_fetch_add(&door_calls, 1);
    atomic_fetch_add(&door_insns, p.insns);
}

void qrx_ec64_ppcdoor_report(void)
{
    if (door_calls) {
        fprintf(stderr, "[EC64-PPC] runs=%llu ppc=%llu, %llu of the runs with the JIT%s; %llu library calls "
                        "answered on the host\n",
                (unsigned long long)door_calls, (unsigned long long)door_insns, (unsigned long long)jit_calls,
                jit_state > 0 ? "" : " (host interpreter)", (unsigned long long)fast_calls);
        if (jit) {
            qrx_a64_stats_t s;
            qrx_a64_stats(jit, &s);
            fprintf(stderr, "[EC64-PPC] JIT: %llu blocks (%llu instructions), %llu flushes; %llu instructions "
                            "translated, %llu interpreted\n", (unsigned long long)s.blocks,
                    (unsigned long long)s.translated, (unsigned long long)s.flushes,
                    (unsigned long long)s.jit_insns, (unsigned long long)s.interp_insns);
        }
    }
}
