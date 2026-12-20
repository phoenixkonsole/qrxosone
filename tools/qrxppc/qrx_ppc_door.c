/*
 * The guest side of the PowerPC door (qrx_ppc_door.h): on the 68100EC64 of QRX OS One 64 the
 * host runs the PowerPC code natively, elsewhere qrx_ppc_run interprets it here.
 * QRX_PPC_NODOOR (environment variable) keeps it here, for comparisons.
 */
#include "qrx_ppc_door.h"
#include "qrx_ppc.h"
#include "qrx_mos_fast.h"

#include <stdlib.h>
#include <string.h>

#if defined(__AROS__) && defined(__m68k64__)
#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_MAGIC 0x5152584543363442ULL      /* "QRXEC64B" at the board's offset 0 */
#define HOST_CALL 0x0400u
#define HOST_FEATURES 0x0408u

static int door_state;                          /* 0 not asked, 1 there, -1 not there */
static uint32_t flush_gen;                      /* translations on the host are stale when it changes */
static uint32_t inval[QRX_PPCD_MAXINVAL][2];    /* ranges of changed code, for the next call */
static unsigned ninval;
static uint8_t req[QRX_PPCD_SIZE] __attribute__((aligned(8)));
static qrx_mos_fast_t *fast;                    /* the next call's fast-call fields, or NULL */

/* 128 bytes of registers, as 16 64-bit moves in line: memcpy was a call into AROS' stdlib.library,
 * twice per door call, and (with the JIT behind the door) a tenth of QRXMorphOS's time */
#define COPY128(dst, src) do { \
        uint64_t *d_ = (uint64_t *)(void *)(dst); const uint64_t *s_ = (const uint64_t *)(const void *)(src); \
        d_[0] = s_[0]; d_[1] = s_[1]; d_[2] = s_[2]; d_[3] = s_[3]; d_[4] = s_[4]; d_[5] = s_[5]; \
        d_[6] = s_[6]; d_[7] = s_[7]; d_[8] = s_[8]; d_[9] = s_[9]; d_[10] = s_[10]; d_[11] = s_[11]; \
        d_[12] = s_[12]; d_[13] = s_[13]; d_[14] = s_[14]; d_[15] = s_[15]; } while (0)

/* The guest is big-endian: the block's words are plain stores. */
#define W(off) (*(uint32_t *)(req + (off)))

static int door_there(void)
{
    if (!door_state)
        door_state = !getenv("QRX_PPC_NODOOR") && BOARD_Q(0) == BOARD_MAGIC &&
                     (BOARD_L(HOST_FEATURES) & QRX_PPC_DOOR_FEATURE) ? 1 : -1;
    return door_state > 0;
}

qrx_ppc_status_t qrx_ppc_run_door(qrx_ppc_t *p, uint32_t max_insns)
{
    unsigned i;
    uint64_t mem = (uint64_t)(uintptr_t)p->mem.data;
    qrx_mos_fast_t *ff = fast;
    fast = NULL;
    if (!door_there())
        return qrx_ppc_run(p, max_insns);
    W(QRX_PPCD_SERVICE) = QRX_PPC_DOOR_SERVICE;
    W(QRX_PPCD_OP) = QRX_PPC_DOOR_OP_RUN;
    W(QRX_PPCD_MEM) = (uint32_t)(mem >> 32);
    W(QRX_PPCD_MEM + 4) = (uint32_t)mem;
    W(QRX_PPCD_MEMSIZE) = p->mem.size;
    /* the only access policy in use here is QRXMorphOS': everything at or above its floor */
    W(QRX_PPCD_FLOOR) = p->access ? p->access_floor : 0;
    W(QRX_PPCD_MAX) = max_insns;
    W(QRX_PPCD_FLUSH) = flush_gen;
    W(QRX_PPCD_NINVAL) = ninval;
    for (i = 0; i < ninval; i++) {
        W(QRX_PPCD_INVAL + 8 * i) = inval[i][0];
        W(QRX_PPCD_INVAL + 8 * i + 4) = inval[i][1];
    }
    if (ff) {
        W(QRX_PPCD_HLE) = ff->nl_pc || ff->gl_pc || ff->ex_pc || ff->ut_pc ? QRX_MOS_FAST_MAGIC3 : QRX_MOS_FAST_MAGIC;
        if (ff->nl_pc || ff->gl_pc || ff->ex_pc || ff->ut_pc) {   /* QRXOS4's newlib.library: two slots a word */
            W(QRX_PPCD_EXPC) = ff->ex_pc;       /* its exec interface */
            for (i = 0; i < QRX_MOS_FAST_EX_V1; i += 2)
                W(QRX_PPCD_EXSLOT + 2 * i) = (uint32_t)ff->ex_slot[i] << 16 | ff->ex_slot[i + 1];
            for (i = QRX_MOS_FAST_EX_V1; i < QRX_MOS_FAST_EX; i += 2)
                W(QRX_PPCD_EXSLOT2 + 2 * (i - QRX_MOS_FAST_EX_V1)) = (uint32_t)ff->ex_slot[i] << 16 | ff->ex_slot[i + 1];
            W(QRX_PPCD_UTPC) = ff->ut_pc;       /* its utility interface */
            W(QRX_PPCD_UTSLOT) = (uint32_t)ff->ut_slot[0] << 16 | ff->ut_slot[1];
            W(QRX_PPCD_NLPC) = ff->nl_pc;
            for (i = 0; i < QRX_MOS_FAST_NL; i += 2)
                W(QRX_PPCD_NLSLOT + 2 * i) = (uint32_t)ff->nl_slot[i] << 16 | ff->nl_slot[i + 1];
            W(QRX_PPCD_GLPC) = ff->gl_pc;       /* and its mesa.library */
            W(QRX_PPCD_GLN) = ff->gl_n;
            W(QRX_PPCD_GLTAB) = (uint32_t)(ff->gl_tab >> 32);
            W(QRX_PPCD_GLTAB + 4) = (uint32_t)ff->gl_tab;
            W(QRX_PPCD_GLCUR) = (uint32_t)(ff->gl_cur >> 32);
            W(QRX_PPCD_GLCUR + 4) = (uint32_t)ff->gl_cur;
            W(QRX_PPCD_GLLIM) = (uint32_t)(ff->gl_lim >> 32);
            W(QRX_PPCD_GLLIM + 4) = (uint32_t)ff->gl_lim;
        }
        W(QRX_PPCD_EXECBASE) = ff->execbase;
        W(QRX_PPCD_EMUL) = ff->emul;
        W(QRX_PPCD_PROCESS) = ff->process;
        W(QRX_PPCD_FORBID) = ff->forbid;
        W(QRX_PPCD_SEMWAIT) = ff->semwait;
        W(QRX_PPCD_FASTN) = 0;
    } else
        W(QRX_PPCD_HLE) = 0;
    W(QRX_PPCD_REALHW) = (uint32_t)p->real_hw;
    W(QRX_PPCD_TB) = (uint32_t)(p->tb >> 32);
    W(QRX_PPCD_TB + 4) = (uint32_t)p->tb;
    W(QRX_PPCD_RESV) = p->resv_addr;
    W(QRX_PPCD_RESV + 4) = (uint32_t)p->resv_valid;
    COPY128(req + QRX_PPCD_GPR, p->cpu.gpr);
    W(QRX_PPCD_PC) = p->cpu.pc;
    W(QRX_PPCD_LR) = p->cpu.lr;
    W(QRX_PPCD_CTR) = p->cpu.ctr;
    W(QRX_PPCD_CR) = p->cpu.cr;
    W(QRX_PPCD_XER) = p->cpu.xer;
    W(QRX_PPCD_MSR) = p->cpu.msr;
    W(QRX_PPCD_SRR0) = p->cpu.srr0;
    W(QRX_PPCD_SRR1) = p->cpu.srr1;
    W(QRX_PPCD_FPSCR) = p->cpu.fpscr;
    for (i = 0; i < 32; i++) {
        W(QRX_PPCD_FPR + 8 * i) = (uint32_t)(p->cpu.fpr[i] >> 32);
        W(QRX_PPCD_FPR + 8 * i + 4) = (uint32_t)p->cpu.fpr[i];
    }
    __asm__ volatile("" ::: "memory");
    BOARD_Q(HOST_CALL) = (uint64_t)(uintptr_t)req;
    __asm__ volatile("" ::: "memory");
    if (W(QRX_PPCD_STATUS) == 0xFFFFFFFFu) {    /* refused (memory outside RAM...): here then */
        door_state = -1;
        return qrx_ppc_run(p, max_insns);
    }
    ninval = 0;                                 /* (the host has applied them) */
    COPY128(p->cpu.gpr, req + QRX_PPCD_GPR);
    p->cpu.pc = W(QRX_PPCD_PC);
    p->cpu.lr = W(QRX_PPCD_LR);
    p->cpu.ctr = W(QRX_PPCD_CTR);
    p->cpu.cr = W(QRX_PPCD_CR);
    p->cpu.xer = W(QRX_PPCD_XER);
    p->cpu.msr = W(QRX_PPCD_MSR);
    p->cpu.srr0 = W(QRX_PPCD_SRR0);
    p->cpu.srr1 = W(QRX_PPCD_SRR1);
    p->cpu.fpscr = W(QRX_PPCD_FPSCR);
    for (i = 0; i < 32; i++)
        p->cpu.fpr[i] = (uint64_t)W(QRX_PPCD_FPR + 8 * i) << 32 | W(QRX_PPCD_FPR + 8 * i + 4);
    p->tb = (uint64_t)W(QRX_PPCD_TB) << 32 | W(QRX_PPCD_TB + 4);
    p->resv_addr = W(QRX_PPCD_RESV);
    p->resv_valid = (int)W(QRX_PPCD_RESV + 4);
    p->fault_addr = W(QRX_PPCD_FAULT);
    p->insns = W(QRX_PPCD_EXECUTED);
    p->status = (qrx_ppc_status_t)W(QRX_PPCD_STATUS);
    if (ff) {
        ff->forbid = W(QRX_PPCD_FORBID);
        ff->calls = W(QRX_PPCD_FASTN);
    }
    /* below the floor the host only knows "fault"; the access policy may allow it (QRXMorphOS
     * reads page zero as MorphOS does): that one instruction here, then on */
    if (p->status == QRX_PPC_FAULT && p->access && p->access_floor && p->fault_addr < p->access_floor) {
        uint32_t n = p->insns;
        if (qrx_ppc_run(p, 1) == QRX_PPC_OK) {
            p->insns = n + 1u;
            p->status = QRX_PPC_OK;
        }
    }
    return p->status;
}

void qrx_ppc_door_fast(qrx_mos_fast_t *f)
{
    fast = f;
}

int qrx_ppc_door_active(void)
{
    return door_there();
}

void qrx_ppc_door_flush(void)
{
    flush_gen++;
    ninval = 0;
}

void qrx_ppc_door_invalidate(uint32_t addr, uint32_t len)
{
    if (ninval == QRX_PPCD_MAXINVAL) {          /* too many: everything */
        qrx_ppc_door_flush();
        return;
    }
    inval[ninval][0] = addr;
    inval[ninval][1] = len;
    ninval++;
}
#else
qrx_ppc_status_t qrx_ppc_run_door(qrx_ppc_t *p, uint32_t max_insns)
{
    return qrx_ppc_run(p, max_insns);
}

void qrx_ppc_door_fast(qrx_mos_fast_t *f)
{
    (void)f;
}

int qrx_ppc_door_active(void)
{
    return 0;
}

void qrx_ppc_door_flush(void)
{
}

void qrx_ppc_door_invalidate(uint32_t addr, uint32_t len)
{
    (void)addr; (void)len;
}
#endif
