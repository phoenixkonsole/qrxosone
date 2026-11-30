#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#define NT 8
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static pthread_barrier_t bar;
static long shared, turn;
static atomic_long at;
static __thread long tls = 7;
static void *work(void *arg) {
  long id = (long)arg, i, local = 0;
  tls += id;
  pthread_barrier_wait(&bar);
  for (i = 0; i < 20000; i++) { pthread_mutex_lock(&mu); shared += i % 7; pthread_mutex_unlock(&mu); atomic_fetch_add(&at, 1); local += i; }
  pthread_mutex_lock(&mu);                      /* hand the turn on in order */
  while (turn != id) pthread_cond_wait(&cv, &mu);
  printf("thread %ld tls=%ld local=%ld\n", id, tls, local);
  turn++; pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&mu);
  return (void *)(id * 3);
}
int main(void) {
  pthread_t t[NT]; long i, sum = 0; void *r;
  pthread_barrier_init(&bar, NULL, NT);
  for (i = 0; i < NT; i++) pthread_create(&t[i], NULL, work, (void *)i);
  for (i = 0; i < NT; i++) { pthread_join(t[i], &r); sum += (long)r; }
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 20000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
  pthread_mutex_lock(&mu); int e = pthread_cond_timedwait(&cv, &mu, &ts); pthread_mutex_unlock(&mu);
  printf("shared=%ld atomic=%ld joinsum=%ld main tls=%ld timedwait=%s\n", shared, (long)at, sum, tls, e == ETIMEDOUT ? "ETIMEDOUT" : "?");
  return 0;
}
