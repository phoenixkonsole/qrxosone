/*
 * QRXAROS86: exec.library (and utility.library) for AROS x86 programs.
 *
 * One task runs (the program); Wait() on signals nobody can send ends with the signals already
 * received, so a program that waits for a message that never comes does not hang the emulation.
 * Memory pools are plain allocations remembered per pool. Semaphores are no-ops (one task).
 */
#include "qrx_aros86.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qa_arg(q, (i))
#define L (q->L)

/* ---------------------------------------------------------------- libraries */
static uint64_t e_openlibrary(qa_ctx *q)
{
    char name[128];
    qa_str(q, A(0), name, sizeof(name));
    return qa_open_library(q, name, (uint32_t)A(1));
}
static uint64_t e_oldopenlibrary(qa_ctx *q)
{
    char name[128];
    qa_str(q, A(0), name, sizeof(name));
    return qa_open_library(q, name, 0);
}
static uint64_t e_zero(qa_ctx *q) { (void)q; return 0; }

/* ------------------------------------------------------------------- memory */
static uint64_t e_allocmem(qa_ctx *q) { return A(0) ? qa_alloc(q, A(0), (A(1) & 0x10000) != 0) : 0; }
static uint64_t e_freemem(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }
static uint64_t e_allocvec(qa_ctx *q) { return A(0) ? qa_alloc(q, A(0), (A(1) & 0x10000) != 0) : 0; }
static uint64_t e_freevec(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }
static uint64_t e_availmem(qa_ctx *q)
{
    uint64_t free_ = q->heap_hi - q->heap_top;
    (void)L;
    return (A(0) & (1u << 19)) ? q->heap_hi - q->heap_lo : free_;        /* MEMF_TOTAL */
}
static uint64_t e_typeofmem(qa_ctx *q) { return A(0) ? 1 | 4 : 0; }      /* MEMF_PUBLIC|MEMF_FAST */
static uint64_t e_copymem(qa_ctx *q)
{
    uint64_t src = A(0), dst = A(1), n = A(2), o;
    uint8_t b[4096];
    for (o = 0; o < n; o += sizeof(b)) {
        uint64_t k = n - o < sizeof(b) ? n - o : sizeof(b);
        qa_read(q, src + o, b, k);
        qa_write(q, dst + o, b, k);
    }
    return 0;
}

/* pools: CreatePool(flags, puddle, thresh) -> a block holding the flags; AllocPooled takes from
 * the heap and remembers the block in a host list of the pool */
typedef struct pool { uint64_t id; uint32_t flags; uint64_t *blk; uint32_t n, cap; struct pool *next; } pool_t;
static pool_t *pools;
static pool_t *pool_of(uint64_t id) { pool_t *p; for (p = pools; p; p = p->next) if (p->id == id) return p; return NULL; }
uint64_t qa_exec_newpool(qa_ctx *q, uint32_t flags)
{
    pool_t *p = (pool_t *)calloc(1, sizeof(*p));
    if (!p) return 0;
    p->id = qa_alloc(q, 16, 1);
    p->flags = flags;
    p->next = pools;
    pools = p;
    return p->id;
}
static uint64_t e_createpool(qa_ctx *q) { return qa_exec_newpool(q, (uint32_t)A(0)); }
static uint64_t e_deletepool(qa_ctx *q)
{
    pool_t **pp = &pools, *p;
    uint32_t i;
    while ((p = *pp) && p->id != A(0)) pp = &p->next;
    if (!p) return 0;
    for (i = 0; i < p->n; i++) qa_free(q, p->blk[i]);
    qa_free(q, p->id);
    *pp = p->next;
    free(p->blk);
    free(p);
    return 0;
}
static uint64_t e_allocpooled(qa_ctx *q)
{
    pool_t *p = pool_of(A(0));
    uint64_t a;
    if (!p || !A(1)) return 0;
    a = qa_alloc(q, A(1), (p->flags & 0x10000) != 0);
    if (a && p->n == p->cap) {
        uint64_t *nb = (uint64_t *)realloc(p->blk, (p->cap ? p->cap * 2 : 64) * sizeof(uint64_t));
        if (!nb) return a;
        p->blk = nb;
        p->cap = p->cap ? p->cap * 2 : 64;
    }
    if (a) p->blk[p->n++] = a;
    return a;
}
static uint64_t e_freepooled(qa_ctx *q)
{
    pool_t *p = pool_of(A(0));
    uint32_t i;
    if (p)
        for (i = 0; i < p->n; i++)
            if (p->blk[i] == A(1)) { p->blk[i] = p->blk[--p->n]; break; }
    qa_free(q, A(1));
    return 0;
}

/* -------------------------------------------------------------------- tasks */
static uint64_t e_findtask(qa_ctx *q)
{
    char n[128];
    if (!A(0)) return q->process;
    qa_str(q, A(0), n, sizeof(n));
    return qa_task_find(q, n);
}
static uint64_t e_settaskpri(qa_ctx *q) { (void)q; return 0; }
static uint64_t e_setsignal(qa_ctx *q)
{
    uint32_t old = q->sig_recvd;
    q->sig_recvd = (q->sig_recvd & ~(uint32_t)A(1)) | ((uint32_t)A(0) & (uint32_t)A(1));
    return old;
}
static uint64_t e_wait(qa_ctx *q)
{
    uint32_t mask = (uint32_t)A(0), got = q->sig_recvd & mask;
    if (!got && qa_task_many(q) && qa_task_wait(q, mask)) return 0;   /* another task goes on */
    /* one task: only GUI input (qrx_aros86_gui.c) can still bring signals */
    while (!got && !q->exited && qa_gui_wait(q)) got = q->sig_recvd & mask;
    q->sig_recvd &= ~got;
    return got;
}
static uint64_t e_signal(qa_ctx *q) { qa_signal_task(q, A(0), (uint32_t)A(1)); return 0; }
static uint64_t e_allocsignal(qa_ctx *q)
{
    int s = (int)(int32_t)A(0), i;
    if (s >= 0 && s < 32) { if (q->sig_alloc & (1u << s)) return (uint64_t)-1; q->sig_alloc |= 1u << s; return (uint64_t)s; }
    for (i = 31; i >= 16; i--) if (!(q->sig_alloc & (1u << i))) { q->sig_alloc |= 1u << i; return (uint64_t)i; }
    return q->is64 ? (uint64_t)-1 : 0xFFFFFFFFu;
}
static uint64_t e_freesignal(qa_ctx *q) { int s = (int)(int32_t)A(0); if (s >= 0 && s < 32) q->sig_alloc &= ~(1u << s); return 0; }

/* -------------------------------------------------------------------- lists */
static uint64_t e_addhead(qa_ctx *q)
{
    uint64_t l = A(0), n = A(1), first = qa_rdptr(q, l + L->List_lh_Head);
    qa_wrptr(q, n + L->Node_ln_Succ, first);
    qa_wrptr(q, n + L->Node_ln_Pred, l + L->List_lh_Head);
    qa_wrptr(q, first + L->Node_ln_Pred, n);
    qa_wrptr(q, l + L->List_lh_Head, n);
    return 0;
}
static uint64_t e_addtail(qa_ctx *q) { qa_addtail(q, A(0), A(1)); return 0; }
static uint64_t e_remove(qa_ctx *q) { qa_remove(q, A(0)); return 0; }
static uint64_t e_remhead(qa_ctx *q) { return qa_remhead(q, A(0)); }
static uint64_t e_remtail(qa_ctx *q)
{
    uint64_t l = A(0), n = qa_rdptr(q, l + L->List_lh_TailPred);
    if (!qa_rdptr(q, n + L->Node_ln_Pred)) return 0;
    qa_remove(q, n);
    return n;
}
static uint64_t e_enqueue(qa_ctx *q)
{
    uint64_t l = A(0), n = A(1), c;
    int8_t pri = (int8_t)qa_rd8(q, n + L->Node_ln_Pri);
    for (c = qa_rdptr(q, l + L->List_lh_Head); qa_rdptr(q, c + L->Node_ln_Succ); c = qa_rdptr(q, c + L->Node_ln_Succ))
        if ((int8_t)qa_rd8(q, c + L->Node_ln_Pri) < pri) break;
    {   /* insert before c */
        uint64_t p = qa_rdptr(q, c + L->Node_ln_Pred);
        qa_wrptr(q, n + L->Node_ln_Succ, c);
        qa_wrptr(q, n + L->Node_ln_Pred, p);
        qa_wrptr(q, p + L->Node_ln_Succ, n);
        qa_wrptr(q, c + L->Node_ln_Pred, n);
    }
    return 0;
}
static uint64_t e_findname(qa_ctx *q)
{
    uint64_t c;
    char want[128], have[128];
    qa_str(q, A(1), want, sizeof(want));
    for (c = qa_rdptr(q, A(0) + L->List_lh_Head); c && qa_rdptr(q, c + L->Node_ln_Succ); c = qa_rdptr(q, c + L->Node_ln_Succ)) {
        qa_str(q, qa_rdptr(q, c + L->Node_ln_Name), have, sizeof(have));
        if (!strcmp(want, have)) return c;
    }
    return 0;
}

/* -------------------------------------------------------------------- ports */
static uint64_t e_createmsgport(qa_ctx *q)
{
    uint64_t p = qa_alloc(q, L->MsgPort_SIZE, 1);
    if (!p) return 0;
    qa_wr8(q, p + L->MsgPort_mp_Node + L->Node_ln_Type, 4);           /* NT_MSGPORT */
    {   /* a free signal bit */
        int i;
        for (i = 31; i >= 16; i--) if (!(q->sig_alloc & (1u << i))) break;
        q->sig_alloc |= 1u << i;
        qa_wr8(q, p + L->MsgPort_mp_SigBit, (uint8_t)i);
    }
    qa_wrptr(q, p + L->MsgPort_mp_SigTask, q->process);
    qa_newlist(q, p + L->MsgPort_mp_MsgList);
    return p;
}
static uint64_t e_deletemsgport(qa_ctx *q)
{
    if (A(0)) { q->sig_alloc &= ~(1u << (qa_rd8(q, A(0) + L->MsgPort_mp_SigBit) & 31)); qa_free(q, A(0)); }
    return 0;
}
static uint64_t e_putmsg(qa_ctx *q)
{
    uint64_t p = A(0), m = A(1);
    qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 5);           /* NT_MESSAGE */
    qa_addtail(q, p + L->MsgPort_mp_MsgList, m);
    qa_signal_port(q, p);
    return 0;
}
static uint64_t e_getmsg(qa_ctx *q)
{
    static unsigned empty;
    uint64_t m = qa_remhead(q, A(0) + L->MsgPort_mp_MsgList);
    if (!m && !(++empty & 63)) {               /* a program polling its window port */
        qa_gui_poll(q);
        m = qa_remhead(q, A(0) + L->MsgPort_mp_MsgList);
    }
    return m;
}
static uint64_t e_replymsg(qa_ctx *q)
{
    uint64_t m = A(0), rp = qa_rdptr(q, m + L->Message_mn_ReplyPort);
    if (rp && rp == qa_rexx_replyport()) { qa_rexx_replied(q, m); return 0; }   /* an ARexx command from outside */
    if (rp) { qa_addtail(q, rp + L->MsgPort_mp_MsgList, m); qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 7); qa_signal_port(q, rp); }
    else qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 6);
    return 0;
}
static uint64_t e_waitport(qa_ctx *q)
{
    uint64_t l = A(0) + L->MsgPort_mp_MsgList, first = qa_rdptr(q, l + L->List_lh_Head);
    if (first && qa_rdptr(q, first + L->Node_ln_Succ)) return first;
    if (qa_task_many(q) && qa_task_waitport(q, A(0))) return 0;      /* another task goes on */
    while (!q->exited && qa_gui_wait(q)) {
        first = qa_rdptr(q, l + L->List_lh_Head);
        if (first && qa_rdptr(q, first + L->Node_ln_Succ)) return first;
    }
    if (q->exited) return 0;
    qa_log(q, "WaitPort on an empty port: no other task could ever answer; the program stops");
    q->exited = 1;
    q->exit_code = 20;
    return 0;
}
static uint64_t e_findport(qa_ctx *q) { (void)q; return 0; }
/* public ports: the program's own, nobody else looks for them here (FindPort finds none) */
static uint64_t e_addport(qa_ctx *q)
{
    qa_newlist(q, A(0) + L->MsgPort_mp_MsgList);
    qa_rexx_addport(q, A(0));                  /* QRX OS One 64: a native twin of a named port (ARexx) */
    return 0;
}
static uint64_t e_remport(qa_ctx *q) { qa_rexx_remport(q, A(0)); return 0; }

/* ---------------------------------------------------------------- RawDoFmt */
static uint64_t e_rawdofmt(qa_ctx *q)
{
    char fmt[1024], out[8192];
    uint64_t end = 0, proc = A(2), data = A(3);
    size_t n, i;
    qa_str(q, A(0), fmt, sizeof(fmt));
    n = qa_rawdofmt(q, fmt, A(1), out, sizeof(out), &end);
    if (n >= sizeof(out)) n = sizeof(out) - 1;
    if (proc == 0) qa_write(q, data, out, n + 1);                       /* RAWFMTFUNC_STRING */
    else if (proc == 1) fwrite(out, 1, n, stderr);                       /* RAWFMTFUNC_SERIAL */
    else if (proc == 2) qa_wr32(q, data, qa_rd32(q, data) + (uint32_t)n + 1);   /* RAWFMTFUNC_COUNT */
    else
        for (i = 0; i <= n; i++) {                                       /* PutChProc(ch, data) */
            uint64_t a[2];
            a[0] = (uint8_t)out[i]; a[1] = data;
            qa_call_guest(q, proc, 2, a, NULL);
        }
    return end;
}

/* --------------------------------------------------------------- semaphores */
/* InitSemaphore: the guest's struct SignalSemaphore as exec leaves it (who holds it is kept by
 * the scheduler). AROS' pthread of older SDKs takes a semaphore whose ln_Type is not
 * NT_SIGNALSEM, or whose wait queue's mlh_Tail is not NULL, for a static initializer and
 * initializes it (and a condition's waiter list) again at each lock: CFish's threads then
 * lost their wake-ups and all waited. */
static uint64_t e_initsemaphore(qa_ctx *q)
{
    uint64_t s = A(0), wq;
    unsigned ps = q->is64 ? 8u : 4u;
    if (!s) return 0;
    wq = s + L->Node_SIZE + ps;                            /* ss_NestCount (WORD), then aligned */
    qa_wr8(q, s + L->Node_ln_Type, 15);                    /* NT_SIGNALSEM */
    qa_wr16(q, s + L->Node_SIZE, 0);                       /* ss_NestCount */
    qa_wrptr(q, wq, wq + ps);                              /* mlh_Head = &mlh_Tail */
    qa_wrptr(q, wq + ps, 0);                               /* mlh_Tail */
    qa_wrptr(q, wq + 2 * ps, wq);                          /* mlh_TailPred = &mlh_Head */
    qa_wrptr(q, wq + 3 * ps + 2 * ps + ps, 0);             /* ss_Owner, after ss_MultipleLink */
    qa_wr16(q, wq + 3 * ps + 2 * ps + 2 * ps, 0xFFFF);     /* ss_QueueCount */
    return 0;
}
static uint64_t e_attemptsemaphore(qa_ctx *q) { return qa_task_obtain(q, A(0), 1); }
static uint64_t e_obtainsemaphore(qa_ctx *q) { qa_task_obtain(q, A(0), 0); return 0; }
static uint64_t e_releasesemaphore(qa_ctx *q) { qa_task_release(q, A(0)); return 0; }

static uint64_t e_cacheclear(qa_ctx *q)
{
    if (q->is64 && !q->arm) x64_tlb_flush(&q->c64);
    return 0;
}

const qa_func exec_funcs[] = {
    { -120, "Disable", e_zero }, { -126, "Enable", e_zero }, { -132, "Forbid", e_zero }, { -138, "Permit", e_zero },
    { -198, "AllocMem", e_allocmem }, { -210, "FreeMem", e_freemem }, { -216, "AvailMem", e_availmem },
    { -240, "AddHead", e_addhead }, { -246, "AddTail", e_addtail }, { -252, "Remove", e_remove },
    { -258, "RemHead", e_remhead }, { -264, "RemTail", e_remtail }, { -270, "Enqueue", e_enqueue },
    { -276, "FindName", e_findname }, { -294, "FindTask", e_findtask }, { -300, "SetTaskPri", e_settaskpri },
    { -306, "SetSignal", e_setsignal }, { -318, "Wait", e_wait }, { -324, "Signal", e_signal },
    { -330, "AllocSignal", e_allocsignal }, { -336, "FreeSignal", e_freesignal },
    { -366, "PutMsg", e_putmsg }, { -372, "GetMsg", e_getmsg }, { -378, "ReplyMsg", e_replymsg },
    { -384, "WaitPort", e_waitport }, { -390, "FindPort", e_findport },
    { -354, "AddPort", e_addport }, { -360, "RemPort", e_remport },
    { -408, "OldOpenLibrary", e_oldopenlibrary }, { -414, "CloseLibrary", e_zero },
    { -498, "OpenResource", e_zero },      /* no resources (task.resource: the startup goes on without) */
    { -522, "RawDoFmt", e_rawdofmt }, { -534, "TypeOfMem", e_typeofmem },
    { -552, "OpenLibrary", e_openlibrary }, { -558, "InitSemaphore", e_initsemaphore },
    { -564, "ObtainSemaphore", e_obtainsemaphore }, { -570, "ReleaseSemaphore", e_releasesemaphore },
    { -576, "AttemptSemaphore", e_attemptsemaphore },
    { -444, "OpenDevice", qa_d_opendevice }, { -450, "CloseDevice", qa_d_closedevice }, { -456, "DoIO", qa_d_doio },
    { -462, "SendIO", qa_d_sendio }, { -468, "CheckIO", qa_d_checkio }, { -474, "WaitIO", qa_d_waitio },
    { -480, "AbortIO", qa_d_abortio }, { -654, "CreateIORequest", qa_d_createiorequest },
    { -660, "DeleteIORequest", qa_d_deleteiorequest },
    { -624, "CopyMem", e_copymem }, { -630, "CopyMemQuick", e_copymem },
    { -636, "CacheClearU", e_cacheclear }, { -642, "CacheClearE", e_cacheclear },
    { -666, "CreateMsgPort", e_createmsgport }, { -672, "DeleteMsgPort", e_deletemsgport },
    { -678, "ObtainSemaphoreShared", e_obtainsemaphore },
    { -684, "AllocVec", e_allocvec }, { -690, "FreeVec", e_freevec },
    { -696, "CreatePool", e_createpool }, { -702, "DeletePool", e_deletepool },
    { -708, "AllocPooled", e_allocpooled }, { -714, "FreePooled", e_freepooled },
};
const qa_libdef qa_exec_lib = { "exec.library", 51, exec_funcs, sizeof(exec_funcs) / sizeof(exec_funcs[0]), 1400 };   /* all of struct ExecBase */

/* ------------------------------------------------------------ utility.library */
static uint64_t u_findtagitem(qa_ctx *q)
{
    uint64_t tag = A(0) & 0xFFFFFFFFu, t = A(1);
    int guard = 0;
    while (t && guard++ < 4096) {
        uint64_t tg = qa_rdptr(q, t + L->TagItem_ti_Tag) & 0xFFFFFFFFu, d = qa_rdptr(q, t + L->TagItem_ti_Data);
        if (tg == 0) return 0;                                  /* TAG_DONE */
        if (tg == 1) { t += L->TagItem_SIZE; continue; }        /* TAG_IGNORE */
        if (tg == 2) { t = d; continue; }                       /* TAG_MORE */
        if (tg == 3) { t += L->TagItem_SIZE * (d + 1); continue; }   /* TAG_SKIP */
        if (tg == tag) return t;
        t += L->TagItem_SIZE;
    }
    return 0;
}
static uint64_t u_gettagdata(qa_ctx *q)
{
    uint64_t t;
    {
        uint64_t tag = A(0) & 0xFFFFFFFFu, dflt = A(1), list = A(2);
        int guard = 0;
        t = list;
        while (t && guard++ < 4096) {
            uint64_t tg = qa_rdptr(q, t + L->TagItem_ti_Tag) & 0xFFFFFFFFu, d = qa_rdptr(q, t + L->TagItem_ti_Data);
            if (tg == 0) break;
            if (tg == 1) { t += L->TagItem_SIZE; continue; }
            if (tg == 2) { t = d; continue; }
            if (tg == 3) { t += L->TagItem_SIZE * (d + 1); continue; }
            if (tg == tag) return d;
            t += L->TagItem_SIZE;
        }
        return dflt;
    }
}
/* NextTagItem(TagItem **): the next real tag, following TAG_MORE/IGNORE/SKIP */
static uint64_t u_nexttagitem(qa_ctx *q)
{
    uint64_t pp = A(0), t = qa_rdptr(q, pp);
    int guard = 0;
    while (t && guard++ < 4096) {
        uint64_t tg = qa_rdptr(q, t + L->TagItem_ti_Tag) & 0xFFFFFFFFu, d = qa_rdptr(q, t + L->TagItem_ti_Data);
        if (tg == 0) { qa_wrptr(q, pp, 0); return 0; }
        if (tg == 1) { t += L->TagItem_SIZE; continue; }
        if (tg == 2) { t = d; continue; }
        if (tg == 3) { t += L->TagItem_SIZE * (d + 1); continue; }
        qa_wrptr(q, pp, t + L->TagItem_SIZE);
        return t;
    }
    qa_wrptr(q, pp, 0);
    return 0;
}
static uint64_t u_stricmp(qa_ctx *q)
{
    char a[1024], b[1024];
    int i;
    qa_str(q, A(0), a, sizeof(a));
    qa_str(q, A(1), b, sizeof(b));
    for (i = 0; a[i] && tolower((unsigned char)a[i]) == tolower((unsigned char)b[i]); i++) ;
    return (uint64_t)(int64_t)(tolower((unsigned char)a[i]) - tolower((unsigned char)b[i]));
}
static uint64_t u_strnicmp(qa_ctx *q)
{
    char a[1024], b[1024];
    int64_t n = (int64_t)(int32_t)A(2), i;
    qa_str(q, A(0), a, sizeof(a));
    qa_str(q, A(1), b, sizeof(b));
    for (i = 0; i < n && i < 1023; i++) {
        int d = tolower((unsigned char)a[i]) - tolower((unsigned char)b[i]);
        if (d || !a[i]) return (uint64_t)(int64_t)d;
    }
    return 0;
}
static uint64_t u_toupper(qa_ctx *q) { return (uint64_t)toupper((int)(A(0) & 0xFF)); }
static uint64_t u_tolower(qa_ctx *q) { return (uint64_t)tolower((int)(A(0) & 0xFF)); }
/* CallHookPkt(hook, object, message): h_Entry is guest code taking (hook, object, message) */
static uint64_t u_callhookpkt(qa_ctx *q)
{
    uint64_t h = A(0), a[3];
    a[0] = h; a[1] = A(1); a[2] = A(2);
    return h ? qa_call_guest(q, qa_rdptr(q, h + 2 * q->psize), 3, a, NULL) : 0;
}

/* Amiga2Date(seconds, clockdata) / Date2Amiga(clockdata) / CheckDate(clockdata): seconds since
 * 1.1.1978; ClockData is sec, min, hour, mday, month (1-12), year, wday as UWORDs. The civil
 * date arithmetic is done here (no timegm on every libc QRXAROS86 is built with). */
static int64_t days_from_civil(int64_t y, int m, int d)
{
    int64_t era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;                  /* days since 1.1.1970 */
}
#define QA_AMIGA_DAYS 2922                                /* 1.1.1970 to 1.1.1978 */
static uint64_t u_amiga2date(qa_ctx *q)
{
    uint32_t secs = (uint32_t)A(0);
    int64_t z = secs / 86400 + QA_AMIGA_DAYS + 719468, era, doe, yoe, doy, mp, d, m, y;
    uint64_t c = A(1);
    era = z / 146097; doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400; doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153; d = doy - (153 * mp + 2) / 5 + 1; m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
    qa_wr16(q, c, (uint16_t)(secs % 60)); qa_wr16(q, c + 2, (uint16_t)(secs / 60 % 60)); qa_wr16(q, c + 4, (uint16_t)(secs / 3600 % 24));
    qa_wr16(q, c + 6, (uint16_t)d); qa_wr16(q, c + 8, (uint16_t)m); qa_wr16(q, c + 10, (uint16_t)y);
    qa_wr16(q, c + 12, (uint16_t)((secs / 86400 + 0) % 7));   /* 1.1.1978 was a Sunday (0) */
    return 0;
}
static int64_t clock_secs(qa_ctx *q, uint64_t c, int check)
{
    int sec = qa_rd16(q, c), min = qa_rd16(q, c + 2), hour = qa_rd16(q, c + 4), mday = qa_rd16(q, c + 6);
    int mon = qa_rd16(q, c + 8), year = qa_rd16(q, c + 10);
    static const int ml[12] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int64_t t;
    if (check) {
        int leap = (year % 4 == 0 && year % 100) || year % 400 == 0;
        if (sec > 59 || min > 59 || hour > 23 || mon < 1 || mon > 12 || year < 1978 || mday < 1 ||
            mday > ml[mon - 1] || (mon == 2 && mday == 29 && !leap)) return -1;
    }
    if (mon < 1 || mon > 12) return -1;
    t = (days_from_civil(year, mon, mday) - QA_AMIGA_DAYS) * 86400 + hour * 3600 + min * 60 + sec;
    return t < 0 ? -1 : t;
}
static uint64_t u_date2amiga(qa_ctx *q) { int64_t t = clock_secs(q, A(0), 0); return t < 0 ? 0 : (uint32_t)t; }
static uint64_t u_checkdate(qa_ctx *q) { int64_t t = clock_secs(q, A(0), 1); return t < 0 ? 0 : (uint32_t)t; }

static const qa_func utility_funcs[] = {
    { -120, "Amiga2Date", u_amiga2date }, { -126, "Date2Amiga", u_date2amiga }, { -132, "CheckDate", u_checkdate },
    { -30, "FindTagItem", u_findtagitem }, { -36, "GetTagData", u_gettagdata },
    { -48, "NextTagItem", u_nexttagitem }, { -102, "CallHookPkt", u_callhookpkt },
    { -162, "Stricmp", u_stricmp }, { -168, "Strnicmp", u_strnicmp },
    { -174, "ToUpper", u_toupper }, { -180, "ToLower", u_tolower },
};
const qa_libdef qa_utility_lib = { "utility.library", 51, utility_funcs, sizeof(utility_funcs) / sizeof(utility_funcs[0]), 0 };

/* ------------------------------------------------------------- locale.library */
/* no catalogs: programs fall back to their built-in strings; one default locale */
static uint64_t l_openlocale(qa_ctx *q)
{
    static uint64_t loc;
    if (!loc) loc = qa_alloc(q, 512, 1);              /* struct Locale: names empty, English defaults */
    return loc;
}
static uint64_t l_getcatalogstr(qa_ctx *q) { return A(2); }
static uint64_t l_convtolower(qa_ctx *q) { return (uint64_t)tolower((int)(A(1) & 0xFF)); }
static uint64_t l_convtoupper(qa_ctx *q) { return (uint64_t)toupper((int)(A(1) & 0xFF)); }
static uint64_t l_strncmp(qa_ctx *q)
{
    char a[1024], b[1024];
    int64_t n = (int32_t)A(3), i;
    qa_str(q, A(1), a, sizeof(a));
    qa_str(q, A(2), b, sizeof(b));
    if (n < 0) n = 1023;
    for (i = 0; i < n && i < 1023; i++) {
        int d = tolower((unsigned char)a[i]) - tolower((unsigned char)b[i]);
        if (d || !a[i]) return (uint64_t)(int64_t)d;
    }
    return 0;
}
static const qa_func locale_funcs[] = {
    { -36, "CloseCatalog", e_zero }, { -42, "CloseLocale", e_zero }, { -48, "ConvToLower", l_convtolower },
    { -54, "ConvToUpper", l_convtoupper }, { -72, "GetCatalogStr", l_getcatalogstr },
    { -150, "OpenCatalogA", e_zero }, { -156, "OpenLocale", l_openlocale }, { -180, "StrnCmp", l_strncmp },
};
const qa_libdef qa_locale_lib = { "locale.library", 51, locale_funcs, sizeof(locale_funcs) / sizeof(locale_funcs[0]), 0, 0, NULL, 0 };

/* autoinit.library v2 (AROS i386 ABI v0 programs, Amigram-AROS, InstallerLG): the start code linked
 * into the program calls it for the steps that ABI v1 links statically (compiler/autoinit/autoinit.conf
 * of the alt-abiv0 branch). Arguments come in the order of the function list. */
static uint64_t ai_fromwbinit(qa_ctx *q)            /* 10: (WBenchMsgp, curdirp, argvp, argcp) */
{
    if (!qa_rdptr(q, q->process + L->Process_pr_CLI)) {
        uint64_t msg = qa_remhead(q, q->process + L->Process_pr_MsgPort + L->MsgPort_mp_MsgList);
        if (A(0)) qa_wrptr(q, A(0), msg);
        if (A(2)) qa_wrptr(q, A(2), msg);
        if (A(3)) qa_wr32(q, A(3), 0);
    }
    return 1;
}
static uint64_t ai_fromwbinit2(qa_ctx *q)           /* 12: (WBenchMsg, curdirp, argvp, argcp) */
{
    if (A(0)) {
        if (A(2)) qa_wrptr(q, A(2), A(0));
        if (A(3)) qa_wr32(q, A(3), 0);
    }
    return 1;
}
static uint64_t ai_true(qa_ctx *q) { (void)q; return 1; }
static uint64_t ai_programnameinit(qa_ctx *q)       /* 7: (_ProgramName *) */
{
    if (A(0)) qa_wrptr(q, A(0), qa_strdup(q, q->progname));
    return 1;
}
/* 8: CommandLineInit(argstr, argsize, argsp, argmaxp, argvp, argcp, WBenchMsg, nocommandline):
 * argv[0] is the program name, the rest is split at blanks, "..." quoted */
static uint64_t ai_commandlineinit(qa_ctx *q)
{
    char buf[4096], tok[4352], *v[256];
    uint64_t n = A(1), args, argv;
    int argc = 0, i;
    char *p, *o = tok;
    if (A(6) || A(7)) return 1;
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    memset(buf, 0, sizeof(buf));
    if (n) qa_read(q, A(0), buf, n);
    v[argc++] = q->progname;
    for (p = buf; *p && argc < 255; ) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        if (!*p) break;
        v[argc++] = o;
        if (*p == '"') { for (p++; *p && *p != '"'; ) *o++ = *p++; if (*p) p++; }
        else while (*p && *p != ' ' && *p != '\t' && *p != '\n') *o++ = *p++;
        *o++ = 0;
    }
    args = qa_alloc(q, n + 1, 1);
    argv = qa_alloc(q, (uint64_t)(argc + 1) * q->psize, 1);
    if (!args || !argv) return 0;
    for (i = 0; i < argc; i++) qa_wrptr(q, argv + (uint64_t)i * q->psize, qa_strdup(q, v[i]));
    if (A(2)) qa_wrptr(q, A(2), args);
    if (A(3)) qa_wr32(q, A(3), (uint32_t)argc);
    if (A(4)) qa_wrptr(q, A(4), argv);
    if (A(5)) qa_wr32(q, A(5), (uint32_t)argc);
    return 1;
}
static const qa_func autoinit_funcs[] = {
    { -30, "StdIOWinInit", ai_true }, { -36, "StdIOWinExit", e_zero },
    { -42, "ProgramNameInit", ai_programnameinit }, { -48, "CommandLineInit", ai_commandlineinit },
    { -54, "CommandLineExit", e_zero }, { -60, "FromWBInit", ai_fromwbinit },
    { -66, "FromWBExit", e_zero }, { -72, "FromWBInit2", ai_fromwbinit2 },
};
const qa_libdef qa_autoinit_lib = { "autoinit.library", 2, autoinit_funcs, sizeof(autoinit_funcs) / sizeof(autoinit_funcs[0]), 0, 0, NULL, 0 };
