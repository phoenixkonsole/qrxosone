#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
static uint8_t buf[1 << 16];
static uint64_t h;
static void mix(void) { for (unsigned i = 0; i < sizeof buf; i += 8) { uint64_t v; memcpy(&v, buf + i, 8); h = (h ^ v) * 0x100000001b3ull; h = (h << 7) | (h >> 57); } }
#define REP(ins, d, s, n, a) do { void *D = (d); const void *S_ = (s); size_t N = (n); uint64_t A = (a); \
    __asm__ volatile("cld; rep " ins : "+D"(D), "+S"(S_), "+c"(N), "+a"(A) : : "memory", "cc"); \
    h = h * 31 + (uint64_t)((uint8_t *)D - buf) + 7 * (uint64_t)((const uint8_t *)S_ - buf) + 13 * N; } while (0)
int main(void)
{
    uint32_t x = 12345;
    for (unsigned i = 0; i < sizeof buf; i++) { x = x * 1103515245u + 12345u; buf[i] = (uint8_t)(x >> 16); }
    for (int t = 0; t < 4000; t++) {
        x = x * 1103515245u + 12345u; unsigned d = (x >> 8) % 40000u;
        x = x * 1103515245u + 12345u; unsigned s = (x >> 8) % 40000u;
        x = x * 1103515245u + 12345u; unsigned n = (x >> 8) % ((t & 7) ? 300u : 20000u);
        x = x * 1103515245u + 12345u; unsigned k = (x >> 12) % 10u;
        if (t % 5 == 0) s = d + ((x >> 20) % 17u) - 8u, s %= 40000u;      /* close overlaps, both directions */
        switch (k) {
        case 0: case 1: REP("movsb", buf + d, buf + s, n, 0); break;
        case 2: REP("movsw", buf + d, buf + s, n / 2, 0); break;
        case 3: REP("movsl", buf + d, buf + s, n / 4, 0); break;
        case 4: REP("movsq", buf + d, buf + s, n / 8, 0); break;
        case 5: REP("stosb", buf + d, buf, n, x); break;
        case 6: REP("stosw", buf + d, buf, n / 2, x); break;
        case 7: REP("stosl", buf + d, buf, n / 4, x * 77u); break;
        case 8: REP("stosq", buf + d, buf, n / 8, (t & 1) ? 0 : (uint64_t)x * 0x9e3779b97f4a7c15ull); break;
        default: { void *D = buf + d + n; const void *S_ = buf + s + n; size_t N = n; uint64_t A = 0;   /* backwards */
            __asm__ volatile("std; rep movsb; cld" : "+D"(D), "+S"(S_), "+c"(N), "+a"(A) : : "memory", "cc"); } break;
        }
        if (t % 50 == 0) mix();
    }
    mix();
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
