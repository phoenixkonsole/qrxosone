/*****************************************************************************
 * aros/thread.c: threads of LibVLC on QRX OS One 64 (AROS on the 68100EC64)
 *****************************************************************************
 * Copyright (C) 1999-2016 VLC authors and VideoLAN
 * Copyright (C) 2026 QRX OS One
 *
 * Based on src/android/thread.c (Jean-Marc Dressler, Samuel Hocevar,
 * Gildas Bazin, Clément Sténac, Rémi Denis-Courmont).
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * AROS's pthreads cancel a thread by sending its task SIGBREAKF_CTRL_C and
 * leave it with a longjmp from whatever wait sees the signal; the signal also
 * reaches tasks that have already ended. So, as on Android (no
 * pthread_cancel there), cancellation is VLC's own here: vlc_cancel() sets a
 * flag and wakes the thread from the address it waits on, the thread leaves
 * at the next cancellation point (vlc_testcancel(), condition waits, sleeps).
 * Condition variables, semaphores, read/write locks and sleeps are the
 * generic ones of src/misc/threads.c, built on the vlc_addr_*() waits below
 * (a futex on Linux; here hashed AROS pthread mutexes and conditions).
 *
 * Time is the board's monotonic microsecond clock: one load, no system
 * call (AROS's own time follows the 50 Hz VBlank).
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include <vlc_atomic.h>

#include "libvlc.h"
#include <errno.h>
#include <time.h>
#include <assert.h>
#include <stdlib.h>

#include <sys/types.h>
#include <unistd.h>
#include <pthread.h>

#define QRX_BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000UL + (off)))
#define QRX_BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000UL + (off)))

/* the stack of a LibVLC thread; AROS allocates it in full (no paging) */
#define VLC_STACKSIZE (128 * sizeof (void *) * 1024)

/* mutexes */
void vlc_mutex_init( vlc_mutex_t *p_mutex )
{
    pthread_mutexattr_t attr;

    pthread_mutexattr_init (&attr);
    pthread_mutexattr_settype (&attr, PTHREAD_MUTEX_NORMAL);
    pthread_mutex_init (p_mutex, &attr);
    pthread_mutexattr_destroy( &attr );
}

void vlc_mutex_init_recursive( vlc_mutex_t *p_mutex )
{
    pthread_mutexattr_t attr;

    pthread_mutexattr_init (&attr);
    pthread_mutexattr_settype (&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init (p_mutex, &attr);
    pthread_mutexattr_destroy( &attr );
}

void vlc_mutex_destroy (vlc_mutex_t *p_mutex)
{
    pthread_mutex_destroy( p_mutex );
}

#ifndef NDEBUG
void vlc_assert_locked (vlc_mutex_t *p_mutex)
{
    (void) p_mutex;
}
#endif

void vlc_mutex_lock (vlc_mutex_t *p_mutex)
{
    pthread_mutex_lock( p_mutex );
}

int vlc_mutex_trylock (vlc_mutex_t *p_mutex)
{
    return pthread_mutex_trylock( p_mutex );
}

void vlc_mutex_unlock (vlc_mutex_t *p_mutex)
{
    pthread_mutex_unlock( p_mutex );
}

/* waiting on addresses: 64 buckets of a mutex and a condition each. A waiter
 * checks the value under the bucket's lock; a waker changes the value first,
 * then takes the lock: no wake-up is lost. A bucket is shared by addresses
 * that hash alike, so wakers always broadcast; vlc_addr_*() callers allow
 * spurious wake-ups. */
#define ADDR_BUCKETS 64
static struct
{
    pthread_mutex_t lock;
    pthread_cond_t wait;
} addr_bucket[ADDR_BUCKETS];
static pthread_once_t addr_once = PTHREAD_ONCE_INIT;

static void addr_init (void)
{
    for (unsigned i = 0; i < ADDR_BUCKETS; i++)
    {
        pthread_mutex_init (&addr_bucket[i].lock, NULL);
        pthread_cond_init (&addr_bucket[i].wait, NULL);
    }
}

static unsigned addr_hash (const void *addr)
{
    uintptr_t a = (uintptr_t) addr;
    return ((a >> 3) ^ (a >> 9) ^ (a >> 15)) % ADDR_BUCKETS;
}

void vlc_addr_wait (void *addr, unsigned val)
{
    pthread_once (&addr_once, addr_init);
    unsigned h = addr_hash (addr);
    pthread_mutex_lock (&addr_bucket[h].lock);
    if (atomic_load_explicit ((atomic_uint *)addr, memory_order_relaxed) == val)
        pthread_cond_wait (&addr_bucket[h].wait, &addr_bucket[h].lock);
    pthread_mutex_unlock (&addr_bucket[h].lock);
}

bool vlc_addr_timedwait (void *addr, unsigned val, vlc_tick_t delay)
{
    if (delay <= 0)
        return false;
    pthread_once (&addr_once, addr_init);
    unsigned h = addr_hash (addr);
    bool woken = true;
    pthread_mutex_lock (&addr_bucket[h].lock);
    if (atomic_load_explicit ((atomic_uint *)addr, memory_order_relaxed) == val)
    {
        struct timespec ts = { .tv_sec = delay / CLOCK_FREQ,
                               .tv_nsec = (delay % CLOCK_FREQ) * 1000 };
        woken = pthread_cond_timedwait_relative_np (&addr_bucket[h].wait,
                                                    &addr_bucket[h].lock,
                                                    &ts) != ETIMEDOUT;
    }
    pthread_mutex_unlock (&addr_bucket[h].lock);
    return woken;
}

void vlc_addr_signal (void *addr)
{
    vlc_addr_broadcast (addr);
}

void vlc_addr_broadcast (void *addr)
{
    pthread_once (&addr_once, addr_init);
    unsigned h = addr_hash (addr);
    pthread_mutex_lock (&addr_bucket[h].lock);
    pthread_cond_broadcast (&addr_bucket[h].wait);
    pthread_mutex_unlock (&addr_bucket[h].lock);
}

/* threads */
struct vlc_thread
{
    pthread_t      thread;
    vlc_sem_t      finished;
    void          *ret;

    void *(*entry)(void*);
    void *data;

    struct
    {
        void *addr; /// Non-null while waiting on an address
        vlc_mutex_t lock; /// Protects the address
    } wait;

    atomic_bool killed;
    bool killable;
};

static thread_local struct vlc_thread *thread = NULL;

vlc_thread_t vlc_thread_self (void)
{
    return thread;
}

unsigned long vlc_thread_id (void)
{
    return (unsigned long) pthread_self ();   /* AROS: 0 for the main task */
}

void vlc_threads_setup (libvlc_int_t *p_libvlc)
{
    (void)p_libvlc;
}

static void clean_detached_thread(void *data)
{
    struct vlc_thread *th = data;

    vlc_mutex_destroy(&th->wait.lock);
    free(th);
}

static void *detached_thread(void *data)
{
    vlc_thread_t th = data;

    thread = th;

    vlc_cleanup_push(clean_detached_thread, th);
    th->entry(th->data);
    vlc_cleanup_pop();
    clean_detached_thread(th);
    return NULL;
}

static void finish_joinable_thread(void *data)
{
    vlc_thread_t th = data;

    vlc_sem_post(&th->finished);
}

static void *joinable_thread(void *data)
{
    vlc_thread_t th = data;
    void *ret;

    th->ret = NULL;     /* VLC_THREAD_CANCELED, if it leaves through vlc_testcancel() */
    vlc_cleanup_push(finish_joinable_thread, th);
    thread = th;
    ret = th->entry(th->data);
    vlc_cleanup_pop();
    th->ret = ret;
    vlc_sem_post(&th->finished);
    /* th may be gone from here on (vlc_join frees it) */
    return NULL;
}

static int vlc_clone_attr (vlc_thread_t *th, void *(*entry) (void *),
                           void *data, bool detach)
{
    vlc_thread_t thread = malloc (sizeof (*thread));
    if (unlikely(thread == NULL))
        return ENOMEM;

    int ret;

    if (!detach)
        vlc_sem_init(&thread->finished, 0);
    atomic_store(&thread->killed, false);
    thread->killable = true;
    thread->entry = entry;
    thread->data = data;
    thread->wait.addr = NULL;
    vlc_mutex_init(&thread->wait.lock);

    /* Every thread is detached for AROS, vlc_join() waits on the semaphore
     * "finished" instead: when a joinable AROS thread ends, it signals the
     * task that created it unless pthread_join() already runs, and VLC's
     * creators often end before their threads (an input thread and its
     * decoders), so the signal would reach a task that is gone. AROS's
     * pthread library waits for detached threads when the program ends, so
     * no thread code runs after the program has been unloaded. */
    pthread_attr_t attr;
    pthread_attr_init (&attr);
    pthread_attr_setdetachstate (&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize (&attr, VLC_STACKSIZE);

    ret = pthread_create (&thread->thread, &attr,
                          detach ? detached_thread : joinable_thread, thread);
    pthread_attr_destroy (&attr);
    if (ret != 0)
    {
        if (!detach)
            vlc_sem_destroy(&thread->finished);
        vlc_mutex_destroy(&thread->wait.lock);
        free(thread);
        return ret;
    }

    *th = thread;
    return 0;
}

int vlc_clone (vlc_thread_t *th, void *(*entry) (void *), void *data,
               int priority)
{
    (void) priority;
    return vlc_clone_attr (th, entry, data, false);
}

void vlc_join (vlc_thread_t handle, void **result)
{
    vlc_sem_wait (&handle->finished);
    vlc_sem_destroy (&handle->finished);

    if (result != NULL)
        *result = handle->ret;
    clean_detached_thread(handle);
}

int vlc_clone_detach (vlc_thread_t *th, void *(*entry) (void *), void *data,
                      int priority)
{
    vlc_thread_t dummy;
    if (th == NULL)
        th = &dummy;

    (void) priority;
    return vlc_clone_attr (th, entry, data, true);
}

int vlc_set_priority (vlc_thread_t th, int priority)
{
    (void) th; (void) priority;
    return VLC_SUCCESS;
}

void vlc_cancel (vlc_thread_t thread_id)
{
    atomic_uint *addr;

    atomic_store(&thread_id->killed, true);

    vlc_mutex_lock(&thread_id->wait.lock);
    addr = thread_id->wait.addr;
    if (addr != NULL)
    {
        atomic_fetch_or_explicit(addr, 1, memory_order_relaxed);
        vlc_addr_broadcast(addr);
    }
    vlc_mutex_unlock(&thread_id->wait.lock);
}

int vlc_savecancel (void)
{
    if (!thread) /* not created by VLC, can't be cancelled */
        return true;

    int oldstate = thread->killable;
    thread->killable = false;
    return oldstate;
}

void vlc_restorecancel (int state)
{
    if (!thread) /* not created by VLC, can't be cancelled */
        return;

    thread->killable = state;
}

void vlc_testcancel (void)
{
    if (!thread) /* not created by VLC, can't be cancelled */
        return;
    if (!thread->killable)
        return;
    if (!atomic_load(&thread->killed))
        return;

    /* runs the cleanup handlers (vlc_cleanup_push) and leaves the thread */
    pthread_exit(NULL);
}

void vlc_control_cancel(int cmd, ...)
{
    vlc_thread_t th = vlc_thread_self();
    va_list ap;

    if (th == NULL)
        return;

    va_start(ap, cmd);
    switch (cmd)
    {
        case VLC_CANCEL_ADDR_SET:
        {
            void *addr = va_arg(ap, void *);

            vlc_mutex_lock(&th->wait.lock);
            assert(th->wait.addr == NULL);
            th->wait.addr = addr;
            vlc_mutex_unlock(&th->wait.lock);
            break;
        }

        case VLC_CANCEL_ADDR_CLEAR:
        {
            void *addr = va_arg(ap, void *);

            vlc_mutex_lock(&th->wait.lock);
            assert(th->wait.addr == addr);
            th->wait.addr = NULL;
            (void) addr;
            vlc_mutex_unlock(&th->wait.lock);
            break;
        }

        default:
            vlc_assert_unreachable ();
    }
    va_end(ap);
}

/* threadvar */

int vlc_threadvar_create (vlc_threadvar_t *key, void (*destr) (void *))
{
    return pthread_key_create (key, destr);
}

void vlc_threadvar_delete (vlc_threadvar_t *p_tls)
{
    pthread_key_delete (*p_tls);
}

int vlc_threadvar_set (vlc_threadvar_t key, void *value)
{
    return pthread_setspecific (key, value);
}

void *vlc_threadvar_get (vlc_threadvar_t key)
{
    return pthread_getspecific (key);
}

/* time: the board's monotonic clock in microseconds ($300) */
vlc_tick_t mdate (void)
{
    return QRX_BOARD_Q (0x300);
}

/* cpu: the cores of the 68100EC64 ($31C) */
unsigned vlc_GetCPUCount(void)
{
    unsigned n = QRX_BOARD_L (0x31C);
    return n ? n : 1;
}
