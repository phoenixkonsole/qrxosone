/*
 * QRXAROS86: more than one task (CreateNewProc), cooperatively.
 *
 * All tasks of a program run on the one interpreter CPU, one at a time; each has its own registers,
 * stack, Process and signals. A task gives the CPU away only where AROS would block it: Wait,
 * WaitPort, Delay, a semaphore another task holds, the end of its code. There the call's handler
 * saves the task's registers and stops the CPU; qa_task_run, which runs the program, then resumes
 * the next task that can go on (or waits for input or time when none can).
 *
 * A task blocked in a guest call nested in a library call (a hook, a MUI dispatcher) does not give
 * the CPU away: the host's C stack holds that call, so the old one-task behaviour applies there.
 */
#include "qrx_aros86.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define A(i) qa_arg(q, (i))
#define L (q->L)
#define MAXTASK 32
#define SENTINEL64 ((uint64_t)QA_STUBS)

enum { T_FREE = 0, T_RUN, T_READY, T_WAIT, T_DELAY, T_PORT, T_SEM, T_DEAD };

typedef struct {
    int state;
    uint64_t proc;
    uint8_t *regs;
    uint32_t sig_recvd, sig_alloc;
    uint32_t mask;            /* T_WAIT */
    int64_t until;            /* T_DELAY: microseconds (monotonic) */
    uint64_t obj;             /* T_PORT: the port; T_SEM: the semaphore */
    int redo;                 /* resumes by running the library call again */
    uint64_t stack;
} task_t;

typedef struct { uint64_t addr, owner; int nest; } sem_t_;

typedef struct {
    task_t t[MAXTASK];
    int n, cur, req;
    uint64_t exit_stub;
    sem_t_ sem[64];
    int nsem;
} sched_t;

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static sched_t *S(qa_ctx *q) { return (sched_t *)q->sched; }

/* -------------------------------------------------------- registers */
static size_t regs_size(qa_ctx *q)
{
    if (q->arm) return offsetof(a64cpu, l1);
    if (q->arm32) return offsetof(armcpu, l1);
    if (q->is64) return offsetof(x64cpu, simd_live);
    return offsetof(x86cpu, dir) + (offsetof(x86cpu, simd_live) - offsetof(x86cpu, xmm));
}
static void regs_save(qa_ctx *q, uint8_t *b)
{
    if (q->arm) memcpy(b, &q->ca, offsetof(a64cpu, l1));
    else if (q->arm32) memcpy(b, &q->cr, offsetof(armcpu, l1));
    else if (q->is64) memcpy(b, &q->c64, offsetof(x64cpu, simd_live));
    else {
        memcpy(b, &q->c32, offsetof(x86cpu, dir));
        memcpy(b + offsetof(x86cpu, dir), q->c32.xmm, offsetof(x86cpu, simd_live) - offsetof(x86cpu, xmm));
    }
}
static void regs_load(qa_ctx *q, const uint8_t *b)
{
    if (q->arm) memcpy(&q->ca, b, offsetof(a64cpu, l1));
    else if (q->arm32) memcpy(&q->cr, b, offsetof(armcpu, l1));
    else if (q->is64) {
        memcpy(&q->c64, b, offsetof(x64cpu, simd_live));
        q->c64.cur_eip = q->c64.eip;
        q->c64.f_lim = 0;
    } else {
        memcpy(&q->c32, b, offsetof(x86cpu, dir));
        memcpy(q->c32.xmm, b + offsetof(x86cpu, dir), offsetof(x86cpu, simd_live) - offsetof(x86cpu, xmm));
        q->c32.cur_eip = q->c32.eip;
        q->c32.f_lim = 0;
    }
}
/* the program counter and the return register inside a saved register set */
static uint64_t *pc_of(qa_ctx *q, uint8_t *b, uint32_t **pc32)
{
    *pc32 = NULL;
    if (q->arm) return (uint64_t *)(b + offsetof(a64cpu, pc));
    if (q->arm32) { *pc32 = (uint32_t *)(b + offsetof(armcpu, r)) + 15; return NULL; }
    if (q->is64) return (uint64_t *)(b + offsetof(x64cpu, eip));
    *pc32 = (uint32_t *)(b + offsetof(x86cpu, eip));
    return NULL;
}
static void set_ret(qa_ctx *q, uint8_t *b, uint64_t v)
{
    if (q->arm) ((uint64_t *)(b + offsetof(a64cpu, x)))[0] = v;
    else if (q->arm32) ((uint32_t *)(b + offsetof(armcpu, r)))[0] = (uint32_t)v;
    else if (q->is64) ((uint64_t *)(b + offsetof(x64cpu, r)))[X64_RAX] = v;
    else ((uint32_t *)(b + offsetof(x86cpu, r)))[X86_EAX] = (uint32_t)v;
}
static int cpu_depth(qa_ctx *q) { return q->arm ? q->ca.depth : q->arm32 ? q->cr.depth : q->is64 ? q->c64.depth : q->c32.depth; }
static void cpu_stop(qa_ctx *q, int v) { if (q->arm) q->ca.stop = v; else if (q->arm32) q->cr.stop = v; else if (q->is64) q->c64.stop = v; else q->c32.stop = v; }

/* ---------------------------------------------------------- signals */
static int task_of(sched_t *s, uint64_t proc)
{
    int i;
    if (!s || !proc) return -1;
    for (i = 0; i < s->n; i++) if (s->t[i].state != T_FREE && s->t[i].proc == proc) return i;
    return -1;
}
void qa_signal_task(qa_ctx *q, uint64_t task, uint32_t mask)
{
    sched_t *s = S(q);
    int i = task_of(s, task);
    if (!s || i < 0 || i == s->cur) q->sig_recvd |= mask;
    else s->t[i].sig_recvd |= mask;
}
/* the signal of a message port, sent to its task */
void qa_signal_port(qa_ctx *q, uint64_t port)
{
    if (!port || (qa_rd8(q, port + L->MsgPort_mp_Flags) & 3) != 0) return;       /* PA_SIGNAL only */
    qa_signal_task(q, qa_rdptr(q, port + L->MsgPort_mp_SigTask), 1u << (qa_rd8(q, port + L->MsgPort_mp_SigBit) & 31));
}

/* -------------------------------------------------------- blocking */
static int can_switch(qa_ctx *q) { return S(q) && S(q)->n > 1 && cpu_depth(q) == 1; }

/* the current task stops here (kind: T_WAIT/T_DELAY/T_PORT/T_SEM); redo: the library call runs
 * again when it goes on (its result is not known now). 1: the handler returns at once. */
static int block(qa_ctx *q, int kind, uint32_t mask, int64_t until, uint64_t obj, int redo)
{
    sched_t *s = S(q);
    task_t *t;
    if (!can_switch(q)) return 0;
    t = &s->t[s->cur];
    regs_save(q, t->regs);
    if (redo) {
        uint32_t *pc32;
        uint64_t *pc = pc_of(q, t->regs, &pc32);
        if (pc) *pc -= q->arm ? 4 : 2; else *pc32 -= q->arm32 ? 4 : 2;          /* svc #0xA0 / int 0xA0 */
    }
    t->state = kind; t->mask = mask; t->until = until; t->obj = obj; t->redo = redo;
    s->req = 1;
    cpu_stop(q, 1);
    return 1;
}

static uint64_t sem_owner(sched_t *s, uint64_t addr, int *slot)
{
    int i;
    for (i = 0; i < s->nsem; i++) if (s->sem[i].addr == addr) { if (slot) *slot = i; return s->sem[i].owner; }
    if (slot) *slot = -1;
    return 0;
}

static int runnable(qa_ctx *q, task_t *t, int64_t now)
{
    sched_t *s = S(q);
    uint64_t first, l;
    switch (t->state) {
    case T_READY: return 1;
    case T_WAIT: return (t->sig_recvd & t->mask) != 0;
    case T_DELAY: return now >= t->until;
    case T_PORT:
        l = t->obj + L->MsgPort_mp_MsgList;
        first = qa_rdptr(q, l + L->List_lh_Head);
        return first && qa_rdptr(q, first + L->Node_ln_Succ);
    case T_SEM: { uint64_t o = sem_owner(s, t->obj, NULL); return !o || o == t->proc; }
    default: return 0;
    }
}

/* SysBase->TaskReady and TaskWait: the tasks not running now (programs walk them to see whether
 * a task still exists) */
static void relist(qa_ctx *q)
{
    sched_t *s = S(q);
    uint64_t rd = q->sysbase + L->ExecBase_TaskReady, wt = q->sysbase + L->ExecBase_TaskWait;
    int i;
    qa_newlist(q, rd);
    qa_newlist(q, wt);
    for (i = 0; i < s->n; i++) {
        task_t *t = &s->t[i];
        if (i == s->cur || t->state == T_FREE || t->state == T_DEAD || t->state == T_RUN) continue;
        qa_addtail(q, t->state == T_READY ? rd : wt, t->proc + L->Process_pr_Task + L->Task_tc_Node);
    }
}

/* make task i the current one: its registers, signals, Process */
static void resume(qa_ctx *q, int i)
{
    sched_t *s = S(q);
    task_t *t = &s->t[i];
    if (t->state == T_WAIT && !t->redo) {
        uint32_t got = t->sig_recvd & t->mask;
        t->sig_recvd &= ~got;
        set_ret(q, t->regs, got);
    } else if (t->state == T_DELAY) set_ret(q, t->regs, 0);
    regs_load(q, t->regs);
    q->sig_recvd = t->sig_recvd;
    q->sig_alloc = t->sig_alloc;
    q->process = t->proc;
    t->state = T_RUN;
    s->cur = i;
    relist(q);
}
static void park(qa_ctx *q)                     /* the current task's signals back into its slot */
{
    sched_t *s = S(q);
    s->t[s->cur].sig_recvd = q->sig_recvd;
    s->t[s->cur].sig_alloc = q->sig_alloc;
}

/* nothing can go on: wait for input, a timer or a task's delay (main's signals are the live ones) */
static int idle(qa_ctx *q)
{
    sched_t *s = S(q);
    int64_t now = now_us(), soon = -1;
    int i, r;
    for (i = 0; i < s->n; i++)
        if (s->t[i].state == T_DELAY && (soon < 0 || s->t[i].until < soon)) soon = s->t[i].until;
    park(q);
    s->cur = 0;
    q->sig_recvd = s->t[0].sig_recvd;
    q->sig_alloc = s->t[0].sig_alloc;
    q->process = s->t[0].proc;
    if (soon >= 0) {
        int64_t d = soon - now;
        if (d > 20000) d = 20000;
        if (d > 0) usleep((useconds_t)d);
        qa_gui_poll(q);
        r = 1;
    } else r = qa_gui_wait(q);
    park(q);
    return r && !q->exited;
}

/* ---------------------------------------------------------------- the run */
static int cpu_run(qa_ctx *q)
{
    if (q->arm) return a64_run(&q->ca, SENTINEL64);
    if (q->arm32) return arm_run(&q->cr, (uint32_t)SENTINEL64);
    if (q->is64) return x64_run(&q->c64, SENTINEL64);
    return x86_run(&q->c32, X86_CALL_SENTINEL);
}

static void frame(qa_ctx *q, uint64_t fn, int nargs, const uint64_t *args, uint64_t sp, uint64_t ret)
{
    int i;
    if (q->arm) {
        a64cpu *c = &q->ca;
        c->sp = sp & ~(uint64_t)15;
        for (i = 0; i < nargs && i < 8; i++) c->x[i] = args[i];
        c->x[30] = ret;
        c->pc = fn;
    } else if (q->arm32) {
        armcpu *c = &q->cr;
        uint32_t s32 = (uint32_t)sp & ~7u;
        for (i = 0; i < nargs && i < 4; i++) c->r[i] = (uint32_t)args[i];
        c->r[13] = s32;
        c->r[14] = (uint32_t)ret;
        c->r[15] = (uint32_t)fn;
    } else if (q->is64) {
        static const int regs[6] = { X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9 };
        x64cpu *c = &q->c64;
        c->r[X64_RSP] = sp & ~(uint64_t)15;
        for (i = 0; i < nargs && i < 6; i++) c->r[regs[i]] = args[i];
        c->r[X64_RSP] -= 8;
        qa_wr64(q, c->r[X64_RSP], ret);
        c->eip = c->cur_eip = fn;
        c->f_lim = 0;
    } else {
        x86cpu *c = &q->c32;
        c->r[X86_ESP] = (uint32_t)(sp & ~(uint64_t)15);
        for (i = nargs - 1; i >= 0; i--) x86_push(c, (uint32_t)args[i]);
        x86_push(c, (uint32_t)ret);
        c->eip = c->cur_eip = (uint32_t)fn;
        c->f_lim = 0;
    }
}

static uint64_t ret_reg(qa_ctx *q) { return q->arm ? q->ca.x[0] : q->arm32 ? q->cr.r[0] : q->is64 ? q->c64.r[X64_RAX] : q->c32.r[X86_EAX]; }
static uint64_t sp_reg(qa_ctx *q) { return q->arm ? q->ca.sp : q->arm32 ? q->cr.r[13] : q->is64 ? q->c64.r[X64_RSP] : q->c32.r[X86_ESP]; }

/* runs the program (entry with its arguments) and any tasks it makes, until the program ends */
uint64_t qa_task_run(qa_ctx *q, uint64_t entry, int nargs, const uint64_t *args, int *ok)
{
    sched_t *s = S(q);
    int f;
    if (!s) return qa_call_guest(q, entry, nargs, args, ok);
    if (q->arm) q->ca.depth++; else if (q->arm32) q->cr.depth++; else if (q->is64) q->c64.depth++; else q->c32.depth++;
    frame(q, entry, nargs, args, sp_reg(q) - 256, q->is64 || q->arm || q->arm32 ? SENTINEL64 : X86_CALL_SENTINEL);
    for (;;) {
        f = cpu_run(q);
        if (q->exited) break;
        if (q->sample && !q->arm && !q->arm32 && !q->is64 && q->c32.fault == X86_FAULT_BUDGET) {
            /* --sample N: every N instructions the place and the frame chain, then on */
            x86cpu *c = &q->c32;
            uint32_t bp = c->r[X86_EBP];
            int k;
            char line[256];
            int o = snprintf(line, sizeof(line), "sample: eip %x esp %x calls", c->eip, c->r[X86_ESP]);
            for (k = 0; k < 8 && bp && o < (int)sizeof(line) - 12; k++) {
                o += snprintf(line + o, sizeof(line) - (size_t)o, " %x", qa_rd32(q, bp + 4));
                bp = qa_rd32(q, bp);
            }
            qa_log(q, "%s", line);
            c->fault = 0;
            c->budget = x86_icount(c) + q->sample;
            continue;
        }
        if (!s->req) {
            if (s->cur == 0) break;                                  /* the program returned, or faulted */
            {   /* another task faulted: it ends, the others go on */
                char buf[400];
                if (q->arm) a64_describe_fault(&q->ca, buf, sizeof(buf));
                else if (q->arm32) arm_describe_fault(&q->cr, buf, sizeof(buf));
                else if (q->is64) x64_describe_fault(&q->c64, buf, sizeof(buf)); else x86_describe_fault(&q->c32, buf, sizeof(buf));
                qa_log(q, "task %d stopped: %s", s->cur, buf);
                if (q->arm) q->ca.fault = 0; else if (q->arm32) q->cr.fault = 0; else if (q->is64) q->c64.fault = 0; else q->c32.fault = 0;
                s->t[s->cur].state = T_DEAD;
            }
        }
        s->req = 0;
        cpu_stop(q, 0);
        park(q);
        for (;;) {   /* the next task that can go on, round robin from the one after */
            int64_t now = now_us();
            int k, i = -1;
            for (k = 1; k <= s->n; k++) {
                int j = (s->cur + k) % s->n;
                if (runnable(q, &s->t[j], now)) { i = j; break; }
            }
            if (i >= 0) { resume(q, i); break; }
            if (!idle(q)) { q->exited = q->exited ? q->exited : 1; break; }
        }
        if (q->exited) break;
    }
    if (q->arm) q->ca.depth--; else if (q->arm32) q->cr.depth--; else if (q->is64) q->c64.depth--; else q->c32.depth--;
    if (s->cur != 0 && s->t[0].regs) {   /* the program ended from another task: main's state back */
        park(q);
        q->process = s->t[0].proc;
        q->sig_recvd = s->t[0].sig_recvd;
        q->sig_alloc = s->t[0].sig_alloc;
        s->cur = 0;
    }
    if (ok) *ok = (f == 0 && !(q->arm ? q->ca.stop : q->arm32 ? q->cr.stop : q->is64 ? q->c64.stop : q->c32.stop));
    return ret_reg(q);
}

/* ------------------------------------------------------- task library */
static uint64_t t_exit(qa_ctx *q)               /* a task's code returned */
{
    sched_t *s = S(q);
    if (!s || s->cur == 0) return 0;
    s->t[s->cur].state = T_DEAD;
    s->req = 1;
    cpu_stop(q, 1);
    return 0;
}
static const qa_func task_funcs[] = { { -6, "TaskExit", t_exit } };
static const qa_libdef task_lib = { "qrxaros86-task", 1, task_funcs, 1, 0, 2, NULL, 0 };

void qa_task_init(qa_ctx *q);
static sched_t *sched_init(qa_ctx *q)
{
    sched_t *s = S(q);
    uint64_t base;
    if (s) return s;
    s = (sched_t *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    base = qa_make_lib(q, &task_lib);
    s->exit_stub = base ? qa_rdptr(q, base - q->psize) : 0;
    s->t[0].state = T_RUN;
    s->t[0].proc = q->process;
    s->t[0].regs = (uint8_t *)calloc(1, regs_size(q));
    s->n = 1;
    q->sched = s;
    return s;
}

void qa_task_init(qa_ctx *q) { sched_init(q); }

/* dos.library CreateNewProc(tags): NP_Entry, NP_Name, NP_StackSize, NP_Arguments, NP_UserData... */
uint64_t qa_d_createnewproc(qa_ctx *q)
{
    sched_t *s;
    uint64_t tags = A(0), entry = 0, name = 0, argp = 0, udata = 0, proc, stack, a[3], d;
    uint32_t ssize = 65536, tag;
    int i, guard = 0;
    task_t *t;
    while (tags && guard++ < 256) {
        tag = (uint32_t)qa_rdptr(q, tags);
        d = qa_rdptr(q, tags + q->psize);
        tags += 2 * q->psize;
        if (tag == 0) break;                                       /* TAG_DONE */
        if (tag == 1) continue;                                    /* TAG_IGNORE */
        if (tag == 2) { tags = d; continue; }                      /* TAG_MORE */
        if (tag == 3) { tags += d * 2 * q->psize; continue; }      /* TAG_SKIP */
        switch (tag - 0x800003E8u) {                               /* NP_Dummy */
        case 3: entry = d; break;
        case 11: ssize = (uint32_t)d; break;
        case 12: name = d; break;
        case 21: argp = d; break;
        case 26: udata = d; break;
        default: break;
        }
    }
    if (!entry) { qa_log(q, "CreateNewProc without NP_Entry (a seglist): not supported"); return 0; }
    s = sched_init(q);
    if (!s) return 0;
    for (i = 1; i < MAXTASK; i++) if (s->t[i].state == T_FREE || s->t[i].state == T_DEAD) break;
    if (i == MAXTASK) return 0;
    if (ssize < 262144) ssize = 262144;
    proc = qa_alloc(q, L->Process_SIZE, 1);
    stack = qa_alloc(q, ssize, 0);
    if (!proc || !stack) return 0;
    qa_wr8(q, proc + L->Process_pr_Task + L->Task_tc_Node + L->Node_ln_Type, 13);   /* NT_PROCESS */
    qa_wrptr(q, proc + L->Process_pr_Task + L->Task_tc_Node + L->Node_ln_Name, name ? name : qa_strdup(q, "task"));
    qa_wrptr(q, proc + L->Process_pr_Task + L->Task_tc_SPLower, stack);
    qa_wrptr(q, proc + L->Process_pr_Task + L->Task_tc_SPUpper, stack + ssize);
    qa_wrptr(q, proc + L->Process_pr_Task + L->Task_tc_UserData, udata);
    qa_wr8(q, proc + L->Process_pr_MsgPort + L->MsgPort_mp_Node + L->Node_ln_Type, 4);
    qa_wr8(q, proc + L->Process_pr_MsgPort + L->MsgPort_mp_SigBit, 8);
    qa_wrptr(q, proc + L->Process_pr_MsgPort + L->MsgPort_mp_SigTask, proc);
    qa_newlist(q, proc + L->Process_pr_MsgPort + L->MsgPort_mp_MsgList);
    qa_newlist(q, proc + L->Process_pr_Task + L->Task_tc_MemEntry);
    qa_wr32(q, proc + L->Process_pr_StackSize, ssize);
    qa_wrptr(q, proc + L->Process_pr_CIS, qa_rdptr(q, q->process + L->Process_pr_CIS));
    qa_wrptr(q, proc + L->Process_pr_COS, qa_rdptr(q, q->process + L->Process_pr_COS));
    qa_wrptr(q, proc + L->Process_pr_CES, qa_rdptr(q, q->process + L->Process_pr_CES));
    qa_wrptr(q, proc + L->Process_pr_CurrentDir, qa_rdptr(q, q->process + L->Process_pr_CurrentDir));
    qa_wrptr(q, proc + L->Process_pr_Arguments, argp);
    t = &s->t[i];
    free(t->regs);
    memset(t, 0, sizeof(*t));
    t->regs = (uint8_t *)calloc(1, regs_size(q));
    if (!t->regs) return 0;
    t->proc = proc;
    t->stack = stack;
    t->sig_alloc = 0xFFFFu;
    /* its registers: the current ones, with its own stack, entry and arguments */
    {
        uint8_t *mine = (uint8_t *)malloc(regs_size(q));
        if (!mine) return 0;
        regs_save(q, mine);
        a[0] = argp; a[1] = 0; a[2] = q->sysbase;
        if (argp) { char tmp[256]; qa_str(q, argp, tmp, sizeof(tmp)); a[1] = strlen(tmp); }
        frame(q, entry, 3, a, stack + ssize - 64, s->exit_stub);
        regs_save(q, t->regs);
        regs_load(q, mine);
        free(mine);
    }
    t->state = T_READY;
    if (i >= s->n) s->n = i + 1;
    relist(q);
    if (q->trace) qa_log(q, "task %d: CreateNewProc, entry %llx", i, (unsigned long long)entry);
    return proc;
}

/* ------------------------------------------------ blocking calls (exec, dos) */
int qa_task_wait(qa_ctx *q, uint32_t mask) { return block(q, T_WAIT, mask, 0, 0, 0); }
int qa_task_waitport(qa_ctx *q, uint64_t port) { return block(q, T_PORT, 0, 0, port, 1); }
int qa_task_delay(qa_ctx *q, uint32_t ticks) { return block(q, T_DELAY, 0, now_us() + (int64_t)ticks * 20000, 0, 0); }
int qa_task_many(qa_ctx *q) { return S(q) && S(q)->n > 1; }

uint64_t qa_task_find(qa_ctx *q, const char *name)
{
    sched_t *s = S(q);
    int i;
    char n[128];
    if (!s) return 0;
    for (i = 0; i < s->n; i++) {
        if (s->t[i].state == T_FREE || s->t[i].state == T_DEAD) continue;
        qa_str(q, qa_rdptr(q, s->t[i].proc + L->Process_pr_Task + L->Task_tc_Node + L->Node_ln_Name), n, sizeof(n));
        if (!strcmp(n, name)) return s->t[i].proc;
    }
    return 0;
}

/* semaphores: exclusive (shared locks too), nested per owner */
uint64_t qa_task_obtain(qa_ctx *q, uint64_t sem, int attempt)
{
    sched_t *s = S(q);
    uint64_t o;
    int k;
    if (!s) return 1;                                              /* one task: always free */
    o = sem_owner(s, sem, &k);
    if (!o || o == q->process) {
        if (k < 0) {
            if (s->nsem == 64) return 1;
            k = s->nsem++;
            s->sem[k].addr = sem;
            s->sem[k].nest = 0;
        }
        s->sem[k].owner = q->process;
        s->sem[k].nest++;
        return 1;
    }
    if (attempt) return 0;
    if (block(q, T_SEM, 0, 0, sem, 1)) return 0;
    qa_log(q, "ObtainSemaphore: held by another task that cannot go on; taken anyway");
    s->sem[k].owner = q->process;
    s->sem[k].nest = 1;
    return 1;
}
void qa_task_release(qa_ctx *q, uint64_t sem)
{
    sched_t *s = S(q);
    int k;
    if (!s) return;
    sem_owner(s, sem, &k);
    if (k < 0) return;
    if (--s->sem[k].nest <= 0) s->sem[k] = s->sem[--s->nsem];
}

void qa_task_free(qa_ctx *q)
{
    sched_t *s = S(q);
    int i;
    if (!s) return;
    for (i = 0; i < MAXTASK; i++) free(s->t[i].regs);
    free(s);
    q->sched = NULL;
}
