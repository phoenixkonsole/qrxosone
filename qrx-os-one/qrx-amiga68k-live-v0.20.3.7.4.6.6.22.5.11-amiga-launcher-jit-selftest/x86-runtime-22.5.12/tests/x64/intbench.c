/* x86-64 Linux test for the door: CRC32, a sieve, a string sort; prints a checksum. No libc. */
typedef unsigned long u64; typedef unsigned int u32; typedef unsigned char u8;
static long sys3(long n, long a, long b, long c) { long r; __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory"); return r; }
static u8 buf[1 << 16]; static u8 sieve[1 << 20]; static u32 arr[20000];
static void put(const char *s) { long n = 0; while (s[n]) n++; sys3(1, 1, (long)s, n); }
static void hex(u64 v) { char b[19]; b[0] = '0'; b[1] = 'x'; for (int i = 0; i < 16; i++) b[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15]; b[18] = 0; put(b); }
__attribute__((force_align_arg_pointer)) void _start(void)
{
    u32 tab[256]; u64 sum = 0;
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; tab[i] = c; }
    for (u32 i = 0; i < sizeof buf; i++) buf[i] = (u8)(i * 7 + (i >> 5));
    int rounds = ROUNDS;
    for (int r = 0; r < rounds; r++) {
        u32 c = ~0u;
        for (u32 i = 0; i < sizeof buf; i++) c = tab[(c ^ buf[i]) & 255] ^ (c >> 8);
        sum += ~c;
        for (u32 i = 2; i < sizeof sieve; i++) sieve[i] = 0;
        u32 primes = 0;
        for (u32 i = 2; i < sizeof sieve; i++) if (!sieve[i]) { primes++; for (u32 j = i * 2; j < sizeof sieve; j += i) sieve[j] = 1; }
        sum = sum * 31 + primes;
        u32 x = (u32)r * 2654435761u + 1;
        for (int i = 0; i < 20000; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; arr[i] = x; }
        for (int gap = 20000 / 2; gap > 0; gap /= 2)
            for (int i = gap; i < 20000; i++) { u32 t = arr[i]; int j = i; while (j >= gap && arr[j - gap] > t) { arr[j] = arr[j - gap]; j -= gap; } arr[j] = t; }
        sum = sum * 131 + arr[777];
    }
    put("bench "); hex(sum); put("\n");
    sys3(60, 0, 0, 0);
}
