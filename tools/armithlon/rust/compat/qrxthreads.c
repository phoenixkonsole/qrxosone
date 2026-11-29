/*
 * qrx_pthread_end_all: ends the threads that still run when a program ends.
 *
 * AROS's pthread library waits at the end of a program (its EXIT set, __pthread_Exit_Func) for
 * every thread: it joins the joinable ones and waits for the detached ones. On Unix exit() ends
 * all threads; worker threads that never return (GLib's worker, GEGL's pool, idle GThreadPool
 * threads) would keep an AROS program from ever ending, with all its memory. Run before that
 * (atexit runs before the EXIT set), this asks each thread to stop the way pthread_cancel does
 * (canceled, CTRL-C: a thread in a condition wait leaves through pthread_exit), waits up to
 * 200 ms, and takes the threads that are left off the system with RemTask, marking their slots
 * as ended so that the pthread library does not wait for them. Their code is unloaded right
 * after, so none of them may run on.
 *
 * GLib registers it with atexit when it starts its first thread (gthread-posix.c).
 * This file is its own archive member: only programs that call it link the pthread library.
 *
 * ThreadInfo mirrors compiler/pthread/pthread_intern.h of AROS 5b5fd4c (the AROS 64 build).
 */
#include <proto/exec.h>
#include <proto/dos.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <pthread.h>
#include <setjmp.h>

typedef struct
{
    void *(*start)(void *);
    void *arg;
    struct Task *parent;
    struct Task *waiter;
    int finished;
    struct Task *task;
    void *ret;
    jmp_buf jmp;
    pthread_attr_t attr;
    void *tlsvalues[PTHREAD_KEYS_MAX];
    struct MinList cleanup;
    int cancelstate;
    int canceltype;
    int canceled;
    int detached;
} QrxThreadInfo;

extern QrxThreadInfo threads[PTHREAD_THREADS_MAX];

static int running(QrxThreadInfo *t, struct Task *me)
{
    return t->task && t->task != me && !t->finished;
}

void qrx_pthread_end_all(void)
{
    struct Task *me = FindTask(NULL);
    int i, left = 0, tick;

    for (i = 1; i < PTHREAD_THREADS_MAX; i++) {
        QrxThreadInfo *t = &threads[i];
        if (!running(t, me)) continue;
        t->canceled = 1;
        t->cancelstate = PTHREAD_CANCEL_ENABLE;
        Signal(t->task, SIGBREAKF_CTRL_C);
        left++;
    }
    for (tick = 0; left && tick < 10; tick++) {
        Delay(1);
        left = 0;
        for (i = 1; i < PTHREAD_THREADS_MAX; i++)
            if (running(&threads[i], me)) left++;
    }
    if (!left) return;
    Forbid();
    for (i = 1; i < PTHREAD_THREADS_MAX; i++) {
        QrxThreadInfo *t = &threads[i];
        if (!running(t, me)) continue;
        RemTask(t->task);
        t->task = NULL;
        t->finished = 1;
        t->parent = NULL;           /* pthread_join: ESRCH, nothing to wait for */
        t->detached = 0;
    }
    Permit();
}
