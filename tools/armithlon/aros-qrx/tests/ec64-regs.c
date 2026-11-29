/* Do D8 and A15 survive task switches? Each thread keeps its own value in them while it computes.
 * Build: clang --sysroot=<AROS SDK> -O1 ec64-regs.c -o regs -lpthread; run it in QRX OS One 64.
 * Before the kernel saved D8-D15 and A9-A15 (intr.c) about 43 % of the rounds lost them. */
#include <stdio.h>
#include <stdint.h>
#include <pthread.h>
static uint64_t get_d8(void) { uint64_t v; __asm__ volatile(".short 0xA009, 0x2000\n\tmove.q %%d0, %0" : "=d"(v) : : "d0"); return v; }
static void set_d8(uint64_t v) { __asm__ volatile("move.q %0, %%d0\n\t.short 0xA00C, 0x2000" : : "d"(v) : "d0"); }
static uint64_t get_a15(void) { uint64_t v; __asm__ volatile(".short 0xA009, 0x200F\n\tmove.q %%d0, %0" : "=d"(v) : : "d0"); return v; }
static void set_a15(uint64_t v) { __asm__ volatile("move.q %0, %%d0\n\t.short 0xA00C, 0x2E40" : : "d"(v) : "d0"); }
static volatile unsigned long bad[3], rounds[3];
static void *work(void *arg) {
  unsigned id = (unsigned)(uintptr_t)arg;
  for (unsigned r = 0; r < 300; r++) {
    uint64_t want = 0x1111000000000000ull * (id + 1) + r;
    set_d8(want); set_a15(~want);
    volatile double x = 1.0; for (int i = 0; i < 20000; i++) x = x * 1.0000001 + 0.5;
    if (get_d8() != want || get_a15() != ~want) bad[id]++;
    rounds[id]++;
  }
  return NULL;
}
int main(void) {
  pthread_t t[2];
  for (unsigned i = 0; i < 2; i++) pthread_create(&t[i], NULL, work, (void *)(uintptr_t)i);
  work((void *)2);
  for (unsigned i = 0; i < 2; i++) pthread_join(t[i], NULL);
  printf("REGS rounds %lu %lu %lu, lost %lu %lu %lu\n", rounds[0], rounds[1], rounds[2], bad[0], bad[1], bad[2]);
  return 0;
}
