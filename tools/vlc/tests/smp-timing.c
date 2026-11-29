/* smp-timing.c: the waiting primitives VLC rests on, in the QRX OS One 64 guest.
 *   - timed condition waits of 5 ms that nobody signals (how long they really take),
 *   - a ping-pong over a condition variable between two threads (lost wake-ups across cores),
 *   - nanosleep(2 ms) x 100.
 * Build: m68k64-aros-clang -O2 smp-timing.c -o smp-timing -lpthread (tools/vlc/env.sh), run with
 * tests/run-guest.sh smp-timing DIR "SYS:VLC/qrxvlc" 120 2, with and without QRX_EC64_SMP_SPREAD=1.
 * Measured 2026-11-29 (x86-64 JIT engine): AROS 64 of prebuilt-toolchains fb37e6d, 5 ms waits take
 * 19.9 ms, 2 ms sleeps 20 ms (timer.device on the 50 Hz VBlank); with the 1 ms timer.device
 * (tools/armithlon/aros-qrx/README.md) 6.0 ms and 3 ms. Ping-pong 2000 rounds without loss, also
 * spread over the cores. */
#include <stdio.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#define NOW() (*(volatile uint64_t *)0xFFFFFFFF00000300UL)
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static volatile int counter, stop;
/* 1: timed waits of 5 ms nobody signals: how long do they really take? */
static void *sleeper(void *a) {
    long id = (long)a; uint64_t worst = 0, sum = 0; int n = 200, early = 0;
    for (int i = 0; i < n; i++) {
        struct timespec ts = { 0, 5000000 };
        uint64_t t0 = NOW();
        pthread_mutex_lock(&m);
        int r = pthread_cond_timedwait_relative_np(&c, &m, &ts);
        pthread_mutex_unlock(&m);
        uint64_t d = NOW() - t0; sum += d; if (d > worst) worst = d; if (r != ETIMEDOUT) early++;
    }
    printf("sleeper %ld: avg %llu us worst %llu us (want ~5000), woken early %d\n", id, (unsigned long long)(sum / n), (unsigned long long)worst, early);
    return NULL;
}
/* 2: ping-pong over a condvar between two threads */
static pthread_cond_t c2 = PTHREAD_COND_INITIALIZER; static volatile int turn;
static void *pong(void *a) {
    for (int i = 0; i < 2000; i++) { pthread_mutex_lock(&m); while (turn != 1) pthread_cond_wait(&c2, &m); turn = 0; counter++; pthread_cond_broadcast(&c2); pthread_mutex_unlock(&m); }
    return a;
}
int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 3; i++) pthread_create(&t[i], NULL, sleeper, (void *)i);
    for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    uint64_t t0 = NOW();
    pthread_create(&t[3], NULL, pong, NULL);
    for (int i = 0; i < 2000; i++) { pthread_mutex_lock(&m); while (turn != 0) pthread_cond_wait(&c2, &m); turn = 1; pthread_cond_broadcast(&c2); pthread_mutex_unlock(&m); }
    pthread_join(t[3], NULL);
    printf("ping-pong: %d round trips in %llu us\n", counter, (unsigned long long)(NOW() - t0));
    t0 = NOW(); struct timespec ts = { 0, 2000000 }; for (int i = 0; i < 100; i++) nanosleep(&ts, NULL);
    printf("nanosleep 2 ms x100: %llu us\n", (unsigned long long)(NOW() - t0));
    return 0;
}
