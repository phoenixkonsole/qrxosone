/* QRX OS One - qrx-win32: Windows threads, as coroutines on one AmigaOS task.
 *
 * Every guest thread has its own x86 registers, stack and TEB, plus a C stack of its own,
 * because it can be switched out from inside any HLE call or nested guest callback.
 * Switches happen at API calls and when a door quantum ends, at least every few ms. */
#ifndef __mc68000__
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE 1
#endif
#include "qrxwin.h"
#include <stdlib.h>
#include <string.h>
#ifdef __AROS__
#include <proto/exec.h>
#include <exec/tasks.h>
#endif

#define C (&w->cpu)
#define QT_MAX 64   /* DX Library starts 32 loader threads besides the main one */
#define QT_CSTACK (256u * 1024u)
#define QT_GUEST_STACK (1024u * 1024u)
#define QT_SLICE_MS 4u
#define QT_HANDLE_BASE 0x7E200000u

typedef struct qctx { void *sp; } qctx;
typedef struct qthread {
    int used, done, suspended, waiting;
    uint32_t id, start, param, teb, exit_code;
    void (*cfn)(qwin *w);
    void *cstack;
    qctx ctx;
    /* x86 state while switched out */
    uint32_t r[8], eip, eflags, lf_res, lf_a, lf_b, lf_cf, cur_eip, sbase_fs;
    int lf_op, lf_sz, top, depth;
    uint16_t sreg_fs, fsw, fcw, ftw;
    double st[8];
    uint32_t xmm[8][4], mmx[8][2], mxcsr; int simd_live;
    jmp_buf *jb;
    /* The last errors while switched out; the running thread's are in qwin. */
    uint32_t last_error, net_error;
    /* the handle is closed: once the thread has ended its slot can be used again */
    int closed;
    uint32_t gstack, gstack_bytes;
} qthread;

static qthread g_t[QT_MAX];
static int g_cur, g_live = 1, g_init;
static qwin *g_w;
static uint64_t g_slice_start;

/* ------------------------------------------------------------------ C stack switch */
#if defined(__mc68000__)
void qw_co_switch(qctx *from, qctx *to);
__asm__(
    ".text\n"
    ".globl qw_co_switch\n"
    "qw_co_switch:\n"
    "    move.l 4(%sp),%a0\n"
    "    move.l 8(%sp),%a1\n"
    "    movem.l %d2-%d7/%a2-%a6,-(%sp)\n"
    "    fmovem.x %fp2-%fp7,-(%sp)\n"
    "    move.l %sp,(%a0)\n"
    "    move.l (%a1),%sp\n"
    "    fmovem.x (%sp)+,%fp2-%fp7\n"
    "    movem.l (%sp)+,%d2-%d7/%a2-%a6\n"
    "    rts\n");
static void co_prepare(qctx *c, void *stack, size_t size, void (*entry)(void))
{
    uint32_t *sp = (uint32_t *)(((uintptr_t)stack + size - 16u) & ~(uintptr_t)3u);
    *--sp = 0;                        /* return address of entry: never used */
    *--sp = (uint32_t)(uintptr_t)entry;
    sp -= 11;                         /* d2-d7/a2-a6 */
    memset(sp, 0, 11 * 4);
    sp -= 18;                         /* fp2-fp7, 12 bytes each */
    memset(sp, 0, 18 * 4);
    c->sp = sp;
}
#elif defined(__m68k64__)
/* 68100EC64 long mode (m68k64 clang): arguments in 8-byte stack slots, D2-D7/A2-A6
 * callee-saved, soft float, so no FPU registers to keep. */
void qw_co_switch(qctx *from, qctx *to);
__asm__(
    ".text\n"
    ".globl qw_co_switch\n"
    "qw_co_switch:\n"
    "    move.q (8,%sp),%a0\n"
    "    move.q (16,%sp),%a1\n"
    "    lea (-88,%sp),%sp\n"
    "    movem.q %d2-%d7/%a2-%a6,(0,%sp)\n"
    "    move.q %sp,(0,%a0)\n"
    "    move.q (0,%a1),%sp\n"
    "    movem.q (0,%sp),%d2-%d7/%a2-%a6\n"
    "    lea (88,%sp),%sp\n"
    "    rts\n");
static void co_prepare(qctx *c, void *stack, size_t size, void (*entry)(void))
{
    uint64_t *sp = (uint64_t *)(((uintptr_t)stack + size - 32u) & ~(uintptr_t)15u);
    *--sp = 0;                        /* return address of entry: never used */
    *--sp = (uint64_t)(uintptr_t)entry;
    sp -= 11;                         /* d2-d7/a2-a6 */
    memset(sp, 0, 11 * 8);
    c->sp = sp;
}
#else
#include <ucontext.h>
typedef struct { ucontext_t u; } qhostctx;
static void qw_co_switch(qctx *from, qctx *to)
{
    if (!from->sp) from->sp = calloc(1, sizeof(qhostctx));
    swapcontext(&((qhostctx *)from->sp)->u, &((qhostctx *)to->sp)->u);
}
static void co_prepare(qctx *c, void *stack, size_t size, void (*entry)(void))
{
    qhostctx *h = (qhostctx *)calloc(1, sizeof(qhostctx));
    getcontext(&h->u);
    h->u.uc_stack.ss_sp = stack;
    h->u.uc_stack.ss_size = size;
    h->u.uc_link = NULL;
    makecontext(&h->u, entry, 0);
    c->sp = h;
}
#endif

/* ------------------------------------------------------------------ switching */
static void save_cpu(qwin *w, qthread *t)
{
    x86cpu *c = C;
    memcpy(t->r, c->r, sizeof(t->r));
    t->eip = c->eip; t->eflags = c->eflags; t->cur_eip = c->cur_eip;
    t->lf_op = c->lf_op; t->lf_sz = c->lf_sz; t->lf_res = c->lf_res; t->lf_a = c->lf_a; t->lf_b = c->lf_b; t->lf_cf = c->lf_cf;
    t->sreg_fs = c->sreg[X86_FS]; t->sbase_fs = c->sbase[X86_FS];
    memcpy(t->st, c->st, sizeof(t->st));
    t->top = c->top; t->fsw = c->fsw; t->fcw = c->fcw; t->ftw = c->ftw;
    t->depth = c->depth; t->jb = c->jb;
    memcpy(t->xmm, c->xmm, sizeof(t->xmm)); memcpy(t->mmx, c->mmx, sizeof(t->mmx)); t->mxcsr = c->mxcsr; t->simd_live = c->simd_live;
}
static void load_cpu(qwin *w, qthread *t)
{
    x86cpu *c = C;
    memcpy(c->r, t->r, sizeof(t->r));
    c->eip = t->eip; c->eflags = t->eflags; c->cur_eip = t->cur_eip;
    c->lf_op = t->lf_op; c->lf_sz = t->lf_sz; c->lf_res = t->lf_res; c->lf_a = t->lf_a; c->lf_b = t->lf_b; c->lf_cf = t->lf_cf;
    c->sreg[X86_FS] = t->sreg_fs; c->sbase[X86_FS] = t->sbase_fs;
    memcpy(c->st, t->st, sizeof(t->st));
    c->top = t->top; c->fsw = t->fsw; c->fcw = t->fcw; c->ftw = t->ftw;
    c->depth = t->depth; c->jb = t->jb;
    memcpy(c->xmm, t->xmm, sizeof(t->xmm)); memcpy(c->mmx, t->mmx, sizeof(t->mmx)); c->mxcsr = t->mxcsr; c->simd_live = t->simd_live | c->simd_live;
}
static unsigned g_st_tick, g_st_block;
static void switch_to(qwin *w, int n)
{
    qthread *from = &g_t[g_cur], *to = &g_t[n];
    if (n == g_cur) return;
    save_cpu(w, from);
    load_cpu(w, to);
    from->last_error = w->last_error; from->net_error = w->net_error;
    w->last_error = to->last_error; w->net_error = to->net_error;
    static int sstat = -1;
    if (sstat < 0) sstat = getenv("QRX_SCHED_STAT") != NULL;
    if (sstat) {                                  /* per-thread time between switches, once a second */
        static uint64_t t0, acc[QT_MAX], last; static unsigned cnt[QT_MAX];
        uint64_t now = w->be->now(w);
        if (!last) last = t0 = now;
        acc[g_cur] += now - last; cnt[g_cur]++; last = now;
        if (now - t0 >= 1000) {
            fprintf(stderr, "sched: t0 %ums/%u t1 %ums/%u t2 %ums/%u ticks %u blocks %u\n", (unsigned)acc[0], cnt[0], (unsigned)acc[1], cnt[1], (unsigned)acc[2], cnt[2], g_st_tick, g_st_block);
            g_st_tick = g_st_block = 0;
            memset(acc, 0, sizeof acc); memset(cnt, 0, sizeof cnt); t0 = now;
        }
    }
    g_cur = n;
    g_slice_start = w->be->now(w);
    qw_co_switch(&from->ctx, &to->ctx);
    /* Back on this thread. Another one may have ended the process or faulted. */
    {
        x86cpu *c = C;
        if ((w->exiting || c->fault) && c->jb) {
            if (w->exiting) c->stop = 1;
            longjmp(*c->jb, 1);
        }
    }
}
static int next_runnable(int from)
{
    int i;
    for (i = 1; i <= QT_MAX; i++) {
        int k = (from + i) % QT_MAX;
        if (g_t[k].used && !g_t[k].done && !g_t[k].suspended) return k;
    }
    return -1;
}
void qw_thread_yield(qwin *w)
{
    int n;
    if (g_live <= 1) return;
    n = next_runnable(g_cur);
    if (n >= 0) switch_to(w, n);
}
/* From the API path and the door loop: a thread that never blocks must share the CPU too. */
/* QRX_THREAD_DUMP=1: every 5 s, where each thread is (waits that never end) */
static void thread_dump(qwin *w)
{
    static int dump = -1;
    static uint64_t last;
    int i;
    if (dump < 0) dump = getenv("QRX_THREAD_DUMP") != NULL;
    if (!dump || w->be->now(w) - last < 5000) return;
    last = w->be->now(w);
    for (i = 0; i < QT_MAX; i++) {
        const qthread *t = &g_t[i];
        uint32_t eip = i == g_cur ? C->eip : t->eip, esp = i == g_cur ? C->r[X86_ESP] : t->r[X86_ESP];
        if (!t->used || t->done) continue;
        qw_log(w, "thread %d (id %u)%s%s eip %08x [esp] %08x %08x %08x", i, t->id, t->waiting ? " waiting" : "", t->suspended ? " suspended" : "",
               eip, x86_is_mapped(C, esp) ? x86_rd32(C, esp) : 0, x86_is_mapped(C, esp + 4) ? x86_rd32(C, esp + 4) : 0, x86_is_mapped(C, esp + 8) ? x86_rd32(C, esp + 8) : 0);
    }
}
void qw_thread_tick(qwin *w)
{
    if (g_live <= 1) return;
    g_st_tick++;
    thread_dump(w);
    static uint32_t slice;
    if (!slice) { const char *e = getenv("QRX_THREAD_SLICE_MS"); slice = e && atoi(e) > 0 ? (uint32_t)atoi(e) : QT_SLICE_MS; }
    if (w->be->now(w) - g_slice_start >= slice) {
        static int samp = -1;
        if (samp < 0) samp = getenv("QRX_EIP_SAMPLE") != NULL;
        if (samp) {
            uint32_t bp = C->r[X86_EBP], rs[6] = { 0 };
            int k;
            for (k = 0; k < 6 && x86_is_mapped(C, bp) && x86_is_mapped(C, bp + 4); k++) { rs[k] = x86_rd32(C, bp + 4); bp = x86_rd32(C, bp); }
            qw_log(w, "sample thread %d eip %08x esp %08x ebp %08x ret %08x %08x %08x %08x %08x %08x", g_cur, C->eip, C->r[X86_ESP], C->r[X86_EBP], rs[0], rs[1], rs[2], rs[3], rs[4], rs[5]);
            if (getenv("QRX_EIP_REGS")) qw_log(w, "  regs eax %08x ecx %08x edx %08x ebx %08x esi %08x edi %08x", C->r[X86_EAX], C->r[X86_ECX], C->r[X86_EDX], C->r[X86_EBX], C->r[X86_ESI], C->r[X86_EDI]);
        }
        qw_thread_yield(w);
    }
}
static void yield_hook(x86cpu *c) { qw_thread_tick((qwin *)c->user); }

/* input handled while blocked: a waiting message pump must look at its queue again */
static unsigned g_input_seq;
/* One step of a blocking wait: run the others, and rest when everybody is waiting. */
void qw_thread_block(qwin *w, uint32_t max_rest_ms)
{
    int i, all = 1;
    qevent ev;
    g_t[g_cur].waiting = 1;
    g_st_block++;
    qw_pipe_poll(w);
    thread_dump(w);
    for (i = 0; i < QT_MAX; i++) {
        if (g_t[i].used && !g_t[i].done && !g_t[i].suspended && !g_t[i].waiting) { all = 0; break; }
    }
    if (all && max_rest_ms) {
        int r;
        extern void (*qw_com_idle)(qwin *w);
        if (qw_com_idle) qw_com_idle(w);             /* COM calls from another process */
        r = w->be->wait(w, max_rest_ms > 2u ? 2u : max_rest_ms, &ev);
        if (r > 0) { user_input_event(w, &ev); g_input_seq++; }
    }
    qw_thread_yield(w);
    g_t[g_cur].waiting = 0;
}
void qw_thread_sleep(qwin *w, uint32_t ms)
{
    uint64_t end = w->be->now(w) + ms;
    if (!ms) { qw_thread_yield(w); return; }
    for (;;) {
        uint64_t now = w->be->now(w);
        if (now >= end || w->exiting) return;
        qw_thread_block(w, (uint32_t)(end - now));
    }
}
/* Waiting for window system events must not stop the other threads. */
int qw_be_wait(qwin *w, uint32_t timeout, qevent *ev)
{
    uint64_t end;
    extern void (*qw_com_idle)(qwin *w);
    if (qw_com_idle) qw_com_idle(w);                 /* COM calls from another process */
    thread_dump(w);
    qw_sent_dispatch(w);                             /* SendMessage from other threads */
    if (g_live <= 1) return w->be->wait(w, timeout, ev);
    unsigned seq = g_input_seq;
    int qt = w->qt;
    end = w->be->now(w) + timeout;
    for (;;) {
        int r = w->be->wait(w, 0, ev);
        uint64_t now;
        if (r > 0) return r;
        if (r < 0) {                                 /* the script has ended: the others still run */
            if (timeout) qw_thread_block(w, timeout < 10 ? timeout : 10);
            return r;
        }
        now = w->be->now(w);
        if (now >= end || w->exiting) return 0;
        if (seq != g_input_seq) return 0;            /* a click or key went in meanwhile */
        if (qt != w->qt) return 0;                   /* another thread (a timer callback) posted */
        qw_thread_block(w, (uint32_t)(end - now));
        if (qw_sent_dispatch(w)) return 0;           /* a SendMessage came in meanwhile */
    }
}

/* ------------------------------------------------------------------ creation */
static void thread_exit_current(qwin *w)
{
    qthread *t = &g_t[g_cur];
    int n;
    if (!t->cfn && !w->exiting) pe_thread_dlls(w, 3);   /* DLL_THREAD_DETACH */
    t->done = 1;
    g_live--;
    { extern void qw_thread_report_exit(int idx, uint32_t code); qw_thread_report_exit(g_cur, t->exit_code); }
    if (getenv("QRX_THREAD_DUMP")) qw_log(w, "thread %d (id %u, start %08x param %08x) ends, code %u", g_cur, t->id, t->start, t->param, t->exit_code);
    n = next_runnable(g_cur);
    if (n < 0) n = 0;
    switch_to(w, n);
}
static void thread_entry(void)
{
    qwin *w = g_w;
    qthread *t = &g_t[g_cur];
    if (t->cfn) t->cfn(w);
    else {
        int ok = 0;
        uint32_t arg = t->param;
        pe_thread_dlls(w, 2);                       /* DLL_THREAD_ATTACH */
        t->exit_code = x86_call(C, t->start, 1, &arg, &ok);
    }
    thread_exit_current(w);
}
static void ensure_init(qwin *w)
{
    if (g_init) return;
    g_init = 1;
    g_w = w;
    g_t[0].used = 1;
    g_t[0].id = 0x104;
    g_t[0].teb = QW_TEB;
    g_t[0].exit_code = 259;                 /* STILL_ACTIVE: Mono's GC drops threads that report an exit code */
    g_slice_start = w->be->now(w);
    C->yield_hook = yield_hook;
#ifdef __AROS__
    {   /* The stacks below are ours; keep Exec's stack check out of it. */
        struct Task *me = FindTask(NULL);
        me->tc_SPLower = (APTR)0;
        me->tc_SPUpper = (APTR)~(uintptr_t)0;
    }
#endif
}
static int thread_new(qwin *w, uint32_t start, uint32_t param, void (*cfn)(qwin *), int suspended, uint32_t stack_bytes)
{
    int i;
    qthread *t;
    uint32_t stack, teb, top;
    ensure_init(w);
    if (!stack_bytes || stack_bytes < 64u * 1024u) stack_bytes = QT_GUEST_STACK;
    for (i = 1; i < QT_MAX; i++) if (!g_t[i].used) break;
    if (i >= QT_MAX) {      /* all used: take one that has ended and whose handle is closed (thread pools) */
        for (i = 1; i < QT_MAX; i++) if (g_t[i].used && g_t[i].done && g_t[i].closed && i != g_cur && g_t[i].gstack_bytes >= stack_bytes) break;
        if (i >= QT_MAX) return -1;
        t = &g_t[i];
        free(t->cstack);
        stack = t->gstack; stack_bytes = t->gstack_bytes; teb = t->teb;
    } else {
        t = &g_t[i];
        stack = qw_alloc(w, stack_bytes);
        teb = qw_alloc(w, 0x2000);
    }
    t->cstack = malloc(QT_CSTACK);
    if (!stack || !teb || !t->cstack) { free(t->cstack); t->cstack = NULL; t->used = 0; return -1; }
    t->gstack = stack; t->gstack_bytes = stack_bytes; t->closed = 0;
    top = (stack + stack_bytes - 64u) & ~15u;
    memset(x86_host_ptr(C, teb), 0, 0x1000);
    x86_wr32(C, teb + 0x00, 0xFFFFFFFFu);
    x86_wr32(C, teb + 0x04, top);
    x86_wr32(C, teb + 0x08, stack);
    x86_wr32(C, teb + 0x18, teb);
    x86_wr32(C, teb + 0x20, 0x100);
    x86_wr32(C, teb + 0x24, 0x200u + (uint32_t)i * 4u);
    x86_wr32(C, teb + 0x2C, teb + 0x1100);                       /* static TLS array, apart from TlsAlloc slots */
    { extern void qw_tls_new_thread(qwin *w, uint32_t teb); qw_tls_new_thread(w, teb); }
    x86_wr32(C, teb + 0x30, QW_PEB);
    t->used = 1; t->done = 0; t->waiting = 0; t->suspended = suspended;
    t->id = 0x200u + (uint32_t)i * 4u;
    t->start = start; t->param = param; t->cfn = cfn; t->teb = teb; t->exit_code = 259;  /* STILL_ACTIVE */
    /* Starts from a copy of the creator's FPU modes, on a clean register set. */
    save_cpu(w, t);
    memset(t->r, 0, sizeof(t->r));
    t->r[X86_ESP] = top;
    t->sbase_fs = teb;
    t->depth = 0; t->jb = NULL;
    t->top = 0; t->fsw = 0; t->ftw = 0xFFFF;
    memset(t->xmm, 0, sizeof(t->xmm)); t->mxcsr = 0x1F80;
    t->last_error = 0; t->net_error = 0;
    t->ctx.sp = NULL;
    co_prepare(&t->ctx, t->cstack, QT_CSTACK, thread_entry);
    g_live++;
    return i;
}
void qw_thread_spawn_service(qwin *w, void (*fn)(qwin *))
{
    thread_new(w, 0, 0, fn, 0, 256u * 1024u);
}

/* ------------------------------------------------------------------ API */
uint32_t qw_thread_current_handle(qwin *w) { ensure_init(w); return QT_HANDLE_BASE + (uint32_t)g_cur; }
uint32_t qw_thread_current_id(void) { return g_init ? g_t[g_cur].id : 0x104; }
uint32_t qw_thread_current_teb(void) { return g_init ? g_t[g_cur].teb : QW_TEB; }
int qw_thread_handle_index(uint32_t h)
{
    uint32_t i = h - QT_HANDLE_BASE;
    return i < QT_MAX && g_t[i].used ? (int)i : -1;
}
int qw_thread_finished(int idx) { return g_t[idx].done; }
void qw_thread_handle_closed(int idx) { if (idx > 0 && idx < QT_MAX) g_t[idx].closed = 1; }
uint32_t qw_thread_id_of(int idx) { return g_t[idx].id; }
int qw_thread_guest_alive(uint32_t id)
{
    int i;
    if (!g_init) return id == 0x104;
    for (i = 0; i < QT_MAX; i++) if (g_t[i].used && g_t[i].id == id) return !g_t[i].done && !g_t[i].cfn;
    return 0;
}
#define FN(name) uint32_t name(qwin *w, uint32_t *a)
FN(qw_api_CreateThread)
{
    int i = thread_new(w, a[2], a[3], NULL, (a[4] & 4u) != 0, a[1]);
    if (i < 0) { w->last_error = 8; return 0; }
    if (a[5]) x86_wr32(C, a[5], g_t[i].id);
    if (getenv("QRX_THREAD_DUMP")) qw_log(w, "CreateThread: thread %d (id %u) start %08x param %08x", i, g_t[i].id, a[2], a[3]);
    return QT_HANDLE_BASE + (uint32_t)i;
}
FN(qw_api_ExitThread)
{
    if (g_cur == 0) {          /* the main thread of a program whose other threads go on is rare */
        w->exit_code = (int)a[0];
        w->exiting = 1;
        C->stop = 1;
        return 0;
    }
    g_t[g_cur].exit_code = a[0];
    thread_exit_current(w);
    return 0;
}
FN(qw_api_ResumeThread)
{
    int i = qw_thread_handle_index(a[0]);
    uint32_t was;
    if (qw_proc_resume(w, a[0])) return 1;
    if (i < 0) return 0xFFFFFFFFu;
    was = (uint32_t)g_t[i].suspended;
    if (g_t[i].suspended) g_t[i].suspended--;
    return was;
}
FN(qw_api_SuspendThread)
{
    int i = a[0] == 0xFFFFFFFEu ? g_cur : qw_thread_handle_index(a[0]);
    uint32_t was;
    if (i < 0) return 0xFFFFFFFFu;
    was = (uint32_t)g_t[i].suspended;
    g_t[i].suspended++;
    if (i == g_cur) {
        while (g_t[i].suspended && !w->exiting) {
            if (next_runnable(g_cur) < 0) { g_t[i].suspended = 0; break; }   /* nobody could resume it */
            qw_thread_yield(w);
        }
    }
    return was;
}
/* OpenThread(access, inherit, id): the handle of a thread of this process by its id (Mono) */
FN(qw_api_OpenThread)
{
    int i;
    ensure_init(w);
    for (i = 0; i < QT_MAX; i++) if (g_t[i].used && g_t[i].id == a[2] && !g_t[i].done) return QT_HANDLE_BASE + (uint32_t)i;
    w->last_error = 87;
    return 0;
}
/* GetThreadContext / SetThreadContext (x86 CONTEXT): the integer registers, eip, eflags and esp of
   a thread, the running one from the CPU, a switched-out one from its saved state. Mono's garbage
   collector suspends each thread and scans its registers and stack this way. */
static const struct { uint32_t off; int reg; } ctx_regs[] = {
    { 0x9C, X86_EDI }, { 0xA0, X86_ESI }, { 0xA4, X86_EBX }, { 0xA8, X86_EDX }, { 0xAC, X86_ECX },
    { 0xB0, X86_EAX }, { 0xB4, X86_EBP }, { 0xC4, X86_ESP } };
FN(qw_api_GetThreadContext)
{
    int i = a[0] == 0xFFFFFFFEu ? g_cur : qw_thread_handle_index(a[0]), k;
    uint32_t ctx = a[1], fl;
    if (i < 0 || !ctx) return 0;
    fl = x86_rd32(C, ctx);
    for (k = 0; k < 8; k++) x86_wr32(C, ctx + ctx_regs[k].off, i == g_cur ? C->r[ctx_regs[k].reg] : g_t[i].r[ctx_regs[k].reg]);
    x86_wr32(C, ctx + 0xB8, i == g_cur ? C->eip : g_t[i].eip);
    x86_wr32(C, ctx + 0xC0, i == g_cur ? C->eflags : g_t[i].eflags);
    x86_wr32(C, ctx + 0xBC, 0x1B); x86_wr32(C, ctx + 0xC8, 0x23);
    x86_wr32(C, ctx + 0x8C, 0); x86_wr32(C, ctx + 0x90, 0x3B); x86_wr32(C, ctx + 0x94, 0x23); x86_wr32(C, ctx + 0x98, 0x23);
    x86_wr32(C, ctx, fl);
    return 1;
}
FN(qw_api_SetThreadContext)
{
    int i = a[0] == 0xFFFFFFFEu ? g_cur : qw_thread_handle_index(a[0]), k;
    uint32_t ctx = a[1], fl;
    if (i < 0 || !ctx) return 0;
    fl = x86_rd32(C, ctx);
    if (i == g_cur) return 1;                 /* the caller itself: nothing sensible to change */
    if (fl & 2u) for (k = 0; k < 8; k++) if (ctx_regs[k].reg != X86_ESP && ctx_regs[k].reg != X86_EBP) g_t[i].r[ctx_regs[k].reg] = x86_rd32(C, ctx + ctx_regs[k].off);
    if (fl & 1u) {
        g_t[i].r[X86_EBP] = x86_rd32(C, ctx + 0xB4); g_t[i].r[X86_ESP] = x86_rd32(C, ctx + 0xC4);
        g_t[i].eip = x86_rd32(C, ctx + 0xB8); g_t[i].eflags = x86_rd32(C, ctx + 0xC0);
    }
    return 1;
}
FN(qw_api_TerminateThread)
{
    int i = qw_thread_handle_index(a[0]);
    if (i <= 0 || g_t[i].done) return 1;
    g_t[i].exit_code = a[1];
    if (i == g_cur) { thread_exit_current(w); return 1; }
    g_t[i].done = 1;
    g_live--;
    return 1;
}
FN(qw_api_GetExitCodeThread)
{
    int i;
    ensure_init(w);
    i = a[0] == 0xFFFFFFFEu ? g_cur : qw_thread_handle_index(a[0]);
    if (i < 0) {                                    /* a thread of a child process (DuplicateHandle) */
        extern int qw_rthread_exit_code(qwin *w, uint32_t h, uint32_t *code);
        uint32_t code;
        if (qw_rthread_exit_code(w, a[0], &code)) { if (a[1]) x86_wr32(C, a[1], code); return 1; }
    }
    if (a[1]) x86_wr32(C, a[1], i >= 0 ? (g_t[i].done ? g_t[i].exit_code : 259u) : 0u);   /* STILL_ACTIVE */
    return i >= 0;
}
