/* self-modifying code: a generated function is rewritten again and again while indirect calls and
 * returns run through translated code (the JIT's code arena starts over each time) */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>
typedef uint64_t (*fn)(uint64_t);
static uint64_t mix(uint64_t a, uint64_t b) { return (a ^ (b + 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull; }
static uint64_t f1(uint64_t x) { return x * 3 + 1; }
static uint64_t f2(uint64_t x) { return x ^ (x >> 7); }
static uint64_t f3(uint64_t x) { return x + (x << 3); }
static fn tab[3] = { f1, f2, f3 };
int main(void)
{
    uint8_t *m = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint64_t h = 1;
    if (m == MAP_FAILED) return 1;
    for (int r = 0; r < 300; r++) {
        /* mov rax, rdi; add rax, imm32; imul rax, rax, imm8; ret */
        uint8_t code[] = { 0x48, 0x89, 0xF8, 0x48, 0x05, 0, 0, 0, 0, 0x48, 0x6B, 0xC0, 0, 0xC3 };
        uint32_t k = (uint32_t)(r * 2654435761u) & 0x7FFFFFFF;
        memcpy(code + 5, &k, 4); code[12] = (uint8_t)(3 + r % 5);
        memcpy(m + (r & 1) * 64, code, sizeof code);
        for (int i = 0; i < 200; i++) {
            h = mix(h, ((fn)(m + (r & 1) * 64))(h + i));
            h = mix(h, tab[(h >> 5) % 3](i));
        }
    }
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
