/*
 * QRXOS4: pthreads.library 53 (AmigaOS 4.1), whose interfaces "main" (the pthread_ functions)
 * and "ptsched" (sched_) the SDK's static libpthread.a calls. The interface offsets are those
 * of libpthread.a's stubs; they turn the result 0..9 into errno with the table
 * { 0, EDEADLK, EINVAL, EPERM, ESRCH, EAGAIN, ENOMEM, ENOSYS, EBUSY, ETIMEDOUT }.
 *
 * Threads are QRXMorphOS tasks (one host thread, they take turns); a thread's start function
 * returns into this library (slot TRAMP), which keeps its result for pthread_join. Mutexes and
 * read/write locks are exec SignalSemaphores in guest memory, kept by the address of the
 * program's pthread_mutex_t (so the static initializers work too); condition variables wait
 * for a signal of their own. Blocking calls run again when the task wakes up.
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define ARG(n) qrx_os4_arg(m, (n))
#define MEMF_CLEAR (1u << 16)

enum { P_OK, P_DEADLK, P_INVAL, P_PERM, P_SRCH, P_AGAIN, P_NOMEM, P_NOSYS, P_BUSY, P_TIMEDOUT };

#define PT_TRAMP 100u          /* the slot a thread's start function returns to */
#define PT_SLOTS 104u
#define SIG_PT 0x2000u         /* the signal pthread_join and the condition variables wait for */

#define MAX_THR 64
static struct { uint32_t task, ret; int used, ended, detached; } thr[MAX_THR];
#define MAX_SYNC 1024
static struct { uint32_t addr, sem; } sync_[MAX_SYNC];
#define MAX_KEYS 64
static struct { int used; uint32_t dtor; uint32_t val[MAX_THR + 1]; } keys[MAX_KEYS];
#define MAX_WAIT 256
static struct { uint32_t cond, task; int state; uint64_t until; } waits[MAX_WAIT];   /* state 1 waiting, 2 signalled,
                                                                                    3/4 taking the mutex again */
static uint32_t tramp_addr;

static int self_index(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < MAX_THR; i++)
        if (thr[i].used && thr[i].task == m->process)
            return i;
    return -1;
}

/* the main program is thread 1, the others 2.. */
static uint32_t self_id(qrx_mos_t *m)
{
    int i = self_index(m);
    return i >= 0 ? (uint32_t)i + 2u : 1u;
}

static uint32_t sem_of(qrx_mos_t *m, uint32_t addr, int create)
{
    unsigned i, freei = MAX_SYNC;
    uint32_t a[6] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu }, s;
    if (!addr)
        return 0;
    for (i = 0; i < MAX_SYNC; i++) {
        if (sync_[i].addr == addr)
            return sync_[i].sem;
        if (!sync_[i].addr && freei == MAX_SYNC)
            freei = i;
    }
    if (!create || freei == MAX_SYNC)
        return 0;
    s = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (!s)
        return 0;
    a[0] = s;
    qrx_os4_mos_call(m, "exec.library", -558, NULL, a);           /* InitSemaphore */
    sync_[freei].addr = addr;
    sync_[freei].sem = s;
    return s;
}

static void sem_drop(qrx_mos_t *m, uint32_t addr)
{
    unsigned i;
    for (i = 0; i < MAX_SYNC; i++)
        if (sync_[i].addr == addr) {
            qrx_mos_dealloc(m, sync_[i].sem);
            sync_[i].addr = sync_[i].sem = 0;
        }
}

static uint32_t exec_sem(qrx_mos_t *m, int32_t lvo, uint32_t sem)
{
    uint32_t a[6] = { sem, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    return qrx_os4_mos_call(m, "exec.library", lvo, NULL, a);
}

static void wake(qrx_mos_t *m, uint32_t task)
{
    qrx_mos_signal(m, task, SIG_PT);
}

/* blocks the calling task until SIG_PT (or the time); the call then runs again */
static void wait_sig(qrx_mos_t *m, uint64_t until)
{
    if (m->sig_recvd & SIG_PT) {             /* used up: a call that runs again looks itself */
        m->sig_recvd &= ~SIG_PT;
    }
    m->block = QRX_MOS_BLOCK_SIGNALS;
    m->block_arg = SIG_PT;
    m->block_until = until;
}

static uint32_t main_call(qrx_mos_t *m, qrx_os4_t *o, const char *fn)
{
#define IS(x) (fn[0] == (x)[0] && fn[1] == (x)[1] && !strcmp(fn, x))   /* (two characters first: cheap) */
    (void)o;
    if (IS("pthread_create")) {
        /* (thread *, attr, start, arg) */
        uint32_t task, i;
        int ti, k;
        for (k = 0; k < MAX_THR && thr[k].used; k++)
            ;
        if (k == MAX_THR)
            return P_AGAIN;
        task = qrx_mos_spawn(m, ARG(3), 0, "pthread", 1024u * 1024u, 0);
        if (!task || (ti = qrx_mos_task_index(m, task)) < 0)
            return P_AGAIN;
        m->tasks[ti].cpu.gpr[3] = ARG(4);
        m->tasks[ti].cpu.lr = tramp_addr;
        for (i = 0; i < 32; i++)                                   /* r2 and r13 as the creator's */
            if (i == 2 || i == 13)
                m->tasks[ti].cpu.gpr[i] = m->ppc.cpu.gpr[i];
        /* the C context (clib4 keeps it in pr_UID) and the process ids as CreateNewProc */
        qrx_mos_wr32(m, task + 320, qrx_mos_rd32(m, m->process + 320));
        memset(&thr[k], 0, sizeof(thr[k]));
        thr[k].used = 1;
        thr[k].task = task;
        if (ARG(1))
            WR32(ARG(1), (uint32_t)k + 2u);
        return P_OK;
    }
    if (IS("pthread_self"))
        return self_id(m);
    if (IS("pthread_equal"))
        return ARG(1) == ARG(2);
    if (IS("pthread_join")) {
        /* (thread, &value) */
        int k = (int)ARG(1) - 2;
        if (k < 0 || k >= MAX_THR || !thr[k].used)
            return P_SRCH;
        if (!thr[k].ended) {
            int ti = qrx_mos_task_index(m, thr[k].task);
            if (ti >= 0) {
                m->tasks[ti].death_task = m->process;
                m->tasks[ti].death_sigs = SIG_PT;
            }
            if (!qrx_mos_can_block(m))
                return P_DEADLK;
            wait_sig(m, 0);
            return 0;
        }
        if (ARG(2))
            WR32(ARG(2), thr[k].ret);
        thr[k].used = 0;
        return P_OK;
    }
    if (IS("pthread_detach")) {
        int k = (int)ARG(1) - 2;
        if (k >= 0 && k < MAX_THR && thr[k].used) {
            if (thr[k].ended)
                thr[k].used = 0;
            else
                thr[k].detached = 1;
        }
        return P_OK;
    }
    if (IS("pthread_exit")) {
        int k = self_index(m);
        if (k >= 0) {
            thr[k].ret = ARG(1);
            thr[k].ended = 1;
            if (thr[k].detached)
                thr[k].used = 0;
        }
        m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;      /* the task ends */
        return 0;
    }
    if (IS("pthread_once")) {
        /* (once_control *, init): pthreads.library's pthread_once_t is { Initialized, Run } and
         * PTHREAD_ONCE_INIT {1, 0}; init runs while Run is 0. (The first word was taken for the flag:
         * it is 1 from the start, so no init ever ran: V-MPlayer's libavcodec had no VLC tables.) */
        if (ARG(1) && !RD32(ARG(1) + 4)) {
            WR32(ARG(1) + 4, 1);
            qrx_mos_call_ppc(m, ARG(2), NULL, 0);
        }
        return P_OK;
    }
    if (IS("pthread_key_create")) {
        int k;
        for (k = 0; k < MAX_KEYS && keys[k].used; k++)
            ;
        if (k == MAX_KEYS)
            return P_AGAIN;
        memset(&keys[k], 0, sizeof(keys[k]));
        keys[k].used = 1;
        keys[k].dtor = ARG(2);
        if (ARG(1))
            WR32(ARG(1), (uint32_t)k + 1u);
        return P_OK;
    }
    if (IS("pthread_key_delete")) {
        if (ARG(1) >= 1 && ARG(1) <= MAX_KEYS)
            keys[ARG(1) - 1].used = 0;
        return P_OK;
    }
    if (IS("pthread_setspecific") || IS("pthread_getspecific")) {
        uint32_t k = ARG(1);
        int t = self_index(m) + 1;
        if (k < 1 || k > MAX_KEYS || !keys[k - 1].used)
            return IS("pthread_setspecific") ? P_INVAL : 0;
        if (IS("pthread_getspecific"))
            return keys[k - 1].val[t];
        keys[k - 1].val[t] = ARG(2);
        return P_OK;
    }
    /* mutexes and read/write locks */
    if (IS("pthread_mutex_init") || IS("pthread_rwlock_init")) {
        sem_drop(m, ARG(1));
        return sem_of(m, ARG(1), 1) ? P_OK : P_NOMEM;
    }
    if (IS("pthread_mutex_destroy") || IS("pthread_rwlock_destroy")) {
        sem_drop(m, ARG(1));
        return P_OK;
    }
    if (IS("pthread_mutex_lock") || IS("pthread_rwlock_rdlock") || IS("pthread_rwlock_wrlock") ||
        IS("pthread_rwlock_timedrdlock") || IS("pthread_rwlock_timedwrlock")) {
        uint32_t s = sem_of(m, ARG(1), 1);
        if (!s)
            return P_INVAL;
        exec_sem(m, -564, s);                                      /* ObtainSemaphore: may block */
        return P_OK;
    }
    if (IS("pthread_mutex_trylock") || IS("pthread_rwlock_tryrdlock") || IS("pthread_rwlock_trywrlock")) {
        uint32_t s = sem_of(m, ARG(1), 1);
        if (!s)
            return P_INVAL;
        return exec_sem(m, -576, s) ? P_OK : P_BUSY;               /* AttemptSemaphore */
    }
    if (IS("pthread_mutex_unlock") || IS("pthread_rwlock_unlock")) {
        uint32_t s = sem_of(m, ARG(1), 0);
        if (s)
            exec_sem(m, -570, s);                                  /* ReleaseSemaphore */
        return P_OK;
    }
    /* condition variables */
    if (IS("pthread_cond_init") || IS("pthread_cond_destroy")) {
        unsigned i;
        for (i = 0; i < MAX_WAIT; i++)
            if (waits[i].cond == ARG(1))
                waits[i].cond = 0;
        return P_OK;
    }
    if (IS("pthread_cond_signal") || IS("pthread_cond_broadcast")) {
        unsigned i;
        for (i = 0; i < MAX_WAIT; i++)
            if (waits[i].cond == ARG(1) && waits[i].state == 1) {
                waits[i].state = 2;
                wake(m, waits[i].task);
                if (IS("pthread_cond_signal"))
                    break;
            }
        return P_OK;
    }
    if (IS("pthread_cond_wait") || IS("pthread_cond_timedwait")) {
        /* (cond, mutex[, abstime: struct timespec { sec, nsec }]) */
        unsigned i, freei = MAX_WAIT;
        uint32_t s = sem_of(m, ARG(2), 1);
        for (i = 0; i < MAX_WAIT; i++) {
            if (waits[i].cond == ARG(1) && waits[i].task == m->process && waits[i].state)
                break;
            if (!waits[i].state && freei == MAX_WAIT)
                freei = i;
        }
        if (i == MAX_WAIT) {                                       /* first: wait */
            uint64_t until = 0;
            if (freei == MAX_WAIT)
                return P_AGAIN;
            if (IS("pthread_cond_timedwait") && ARG(3)) {
                struct timeval tv;
                uint64_t want = (uint64_t)RD32(ARG(3)) * 1000u + RD32(ARG(3) + 4) / 1000000u, now;
                gettimeofday(&tv, NULL);
                now = (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
                until = qrx_mos_now_ms() + (want > now ? want - now : 0);
            }
            waits[freei].cond = ARG(1);
            waits[freei].task = m->process;
            waits[freei].state = 1;
            waits[freei].until = until;
            if (s)
                exec_sem(m, -570, s);                              /* the mutex goes */
            if (!qrx_mos_can_block(m)) {
                waits[freei].state = 0;
                if (s)
                    exec_sem(m, -564, s);
                return P_OK;                                       /* (a spurious wake-up) */
            }
            wait_sig(m, until ? until : 0);
            return 0;
        }
        if (waits[i].state == 1 && !(waits[i].until && qrx_mos_now_ms() >= waits[i].until)) {
            wait_sig(m, waits[i].until);                           /* not yet */
            return 0;
        }
        if (waits[i].state == 1 || waits[i].state == 2)            /* 3: taking the mutex again; */
            waits[i].state = waits[i].state == 1 ? 4 : 3;          /* 4: the same after a time-out */
        if (s) {
            m->block = 0;
            exec_sem(m, -564, s);                                  /* may block: then this runs again */
            if (m->block)
                return 0;
        }
        {
            int timed = waits[i].state == 4;
            waits[i].state = 0;
            waits[i].cond = 0;
            return timed ? P_TIMEDOUT : P_OK;
        }
    }
    /* attributes, cancelling, scheduling: nothing to keep */
    if (IS("pthread_getconcurrency"))
        return 1;
    if (IS("pthread_attr_getstacksize") || IS("pthread_attr_getdetachstate") || IS("pthread_mutexattr_gettype")) {
        if (ARG(2))
            WR32(ARG(2), IS("pthread_attr_getstacksize") ? 1024u * 1024u : 0u);
        return P_OK;
    }
    return P_OK;
#undef IS
}

static const struct { uint16_t off; const char *name; } pt_main[] = {
    { 0x54, "pthread_create" }, { 0x58, "pthread_exit" }, { 0x5c, "pthread_self" }, { 0x60, "pthread_equal" },
    { 0x64, "pthread_join" }, { 0x68, "pthread_detach" }, { 0x6c, "pthread_attr_init" },
    { 0x70, "pthread_attr_destroy" }, { 0x74, "pthread_attr_getdetachstate" }, { 0x78, "pthread_attr_getguardsize" },
    { 0x7c, "pthread_attr_getinheritsched" }, { 0x80, "pthread_attr_getschedparam" },
    { 0x84, "pthread_attr_getschedpolicy" }, { 0x88, "pthread_attr_getscope" }, { 0x8c, "pthread_attr_getstackaddr" },
    { 0x90, "pthread_attr_getstacksize" }, { 0x94, "pthread_attr_setdetachstate" }, { 0x98, "pthread_attr_setguardsize" },
    { 0x9c, "pthread_attr_setinheritsched" }, { 0xa0, "pthread_attr_setschedparam" },
    { 0xa4, "pthread_attr_setschedpolicy" }, { 0xa8, "pthread_attr_setscope" }, { 0xac, "pthread_attr_setstackaddr" },
    { 0xb0, "pthread_attr_setstacksize" }, { 0xb4, "pthread_cancel" }, { 0xb8, "pthread_cleanup_push" },
    { 0xbc, "pthread_cleanup_pop" }, { 0xc0, "pthread_setcancelstate" }, { 0xc4, "pthread_setcanceltype" },
    { 0xc8, "pthread_testcancel" }, { 0xd0, "pthread_once" }, { 0xd4, "pthread_getconcurrency" },
    { 0xd8, "pthread_setconcurrency" }, { 0xdc, "pthread_getschedparam" }, { 0xe0, "pthread_setschedparam" },
    { 0xe4, "pthread_key_create" }, { 0xe8, "pthread_key_delete" }, { 0xec, "pthread_setspecific" },
    { 0xf0, "pthread_getspecific" }, { 0xf8, "pthread_mutexattr_init" }, { 0xfc, "pthread_mutexattr_destroy" },
    { 0x118, "pthread_mutexattr_gettype" }, { 0x11c, "pthread_mutexattr_settype" }, { 0x120, "pthread_mutex_init" },
    { 0x124, "pthread_mutex_destroy" }, { 0x130, "pthread_mutex_lock" }, { 0x134, "pthread_mutex_trylock" },
    { 0x138, "pthread_mutex_unlock" }, { 0x13c, "pthread_condattr_init" }, { 0x140, "pthread_condattr_destroy" },
    { 0x14c, "pthread_cond_init" }, { 0x150, "pthread_cond_destroy" }, { 0x154, "pthread_cond_signal" },
    { 0x158, "pthread_cond_broadcast" }, { 0x15c, "pthread_cond_wait" }, { 0x160, "pthread_cond_timedwait" },
    { 0x164, "pthread_rwlock_destroy" }, { 0x168, "pthread_rwlock_init" }, { 0x16c, "pthread_rwlock_rdlock" },
    { 0x170, "pthread_rwlock_timedrdlock" }, { 0x174, "pthread_rwlock_timedwrlock" },
    { 0x178, "pthread_rwlock_tryrdlock" }, { 0x17c, "pthread_rwlock_trywrlock" }, { 0x180, "pthread_rwlock_unlock" },
    { 0x184, "pthread_rwlock_wrlock" },
};

/* a method of pthreads.library's "main" (sched 0) or "ptsched" (sched 1) interface */
uint32_t qrx_os4_pthreads_method(qrx_mos_t *m, qrx_os4_t *o, int sched, uint32_t slot, uint32_t tramp)
{
    uint32_t off = 60u + 4u * slot;
    unsigned k;
    tramp_addr = tramp;
    if (sched) {
        /* sched_get_priority_max 0x4c, _min 0x50, getparam 0x54, getscheduler 0x58,
         * rr_get_interval 0x5c, setparam 0x60, setscheduler 0x64, yield 0x68 */
        if (off == 0x4c) return 15;
        if (off == 0x50) return (uint32_t)-15;
        if (off == 0x58) return 0;
        if (off == 0x54 && ARG(2)) WR32(ARG(2), 0);
        return 0;
    }
    if (slot == PT_TRAMP) {
        /* a thread's start function returned (r3): its result, and the task ends */
        int i = self_index(m);
        if (i >= 0) {
            thr[i].ret = m->ppc.cpu.gpr[3];
            thr[i].ended = 1;
            if (thr[i].detached)
                thr[i].used = 0;
        }
        m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
        return 0;
    }
    for (k = 0; k < sizeof(pt_main) / sizeof(pt_main[0]); k++)
        if (pt_main[k].off == off) {
            uint32_t r = main_call(m, o, pt_main[k].name);
            if (m->trace)
                qrx_mos_log(m, "pthreads %s(%08x, %08x) -> %u", pt_main[k].name, ARG(1), ARG(2), r);
            return r;
        }
    return P_OK;
}

uint32_t qrx_os4_pthreads_slots(void)
{
    return PT_SLOTS;
}
