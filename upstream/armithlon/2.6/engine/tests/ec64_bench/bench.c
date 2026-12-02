/* 68100EC64 JIT benchmark: freestanding m68k64 kernels, each a kind of code that browsers and system
 * programs spend their time in. Built with the m68k64 clang (see build.sh); the harness
 * (ec64_bench_host.c) loads the image at 0x10000, starts at _start and stops at ILLEGAL. Each kernel's
 * checksum lands in `results`, so the harness can compare interpreter and JIT. */
typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned char u8;

volatile u64 results[16];
volatile long which = -1;                 /* -1: all kernels; else one (the harness sets it) */
static u8 buf[65536];
static u32 crctab[256];
static i64 arr[8192];

/* 0. a bytecode interpreter: switch dispatch, an operand stack (JS, Lua, Python) */
enum { OP_PUSH, OP_ADD, OP_SUB, OP_MUL, OP_DUP, OP_SWAP, OP_JNZ, OP_DEC, OP_LOAD, OP_STORE, OP_XOR, OP_SHR, OP_HALT };
static u64 interp(const u8 *code, i64 *vars, long steps)
{
    i64 st[64]; int sp = 0, pc = 0; u64 acc = 0;
    while (steps-- > 0) {
        u8 op = code[pc++];
        switch (op) {
        case OP_PUSH: st[sp++] = code[pc++]; break;
        case OP_ADD: sp--; st[sp - 1] += st[sp]; break;
        case OP_SUB: sp--; st[sp - 1] -= st[sp]; break;
        case OP_MUL: sp--; st[sp - 1] *= st[sp]; break;
        case OP_DUP: st[sp] = st[sp - 1]; sp++; break;
        case OP_SWAP: { i64 t = st[sp - 1]; st[sp - 1] = st[sp - 2]; st[sp - 2] = t; break; }
        case OP_JNZ: { u8 t = code[pc++]; if (st[--sp]) pc = t; break; }
        case OP_DEC: st[sp - 1]--; break;
        case OP_LOAD: st[sp++] = vars[code[pc++]]; break;
        case OP_STORE: vars[code[pc++]] = st[--sp]; break;
        case OP_XOR: sp--; st[sp - 1] ^= st[sp]; break;
        case OP_SHR: st[sp - 1] = (i64)((u64)st[sp - 1] >> 3); break;
        default: pc = 0; sp = 0; acc += (u64)vars[1]; vars[0] = 1000; break;
        }
    }
    return acc + (u64)vars[1] + (u64)sp;
}
static u64 k_interp(void)
{
    /* vars[0] = counter; loop: v1 = (v1 * 3 + v0) ^ (v1 >> 3); v0--; while v0 */
    static const u8 prog[] = {
        OP_LOAD, 1, OP_PUSH, 3, OP_MUL, OP_LOAD, 0, OP_ADD, OP_LOAD, 1, OP_SHR, OP_XOR, OP_STORE, 1,
        OP_LOAD, 0, OP_DEC, OP_DUP, OP_STORE, 0, OP_JNZ, 0, OP_HALT };
    i64 vars[4] = { 1000, 7, 0, 0 };
    return interp(prog, vars, 2400000);
}

/* 1. a hash table with open addressing: 64-bit multiply, masks, compares, loads (property lookups) */
static u64 hkeys[4096], hvals[4096];
static u64 k_hash(void)
{
    u64 sum = 0, x = 88172645463325252ul;
    int used = 0;
    for (int i = 0; i < 4096; i++) hkeys[i] = 0;
    for (int round = 0; round < 240; round++) {
        for (int i = 0; i < 2000; i++) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            u64 k = (x & 0xFFFF) | 1, h = (k * 0x9E3779B97F4A7C15ul) >> 52;
            while (hkeys[h] && hkeys[h] != k) h = (h + 1) & 4095;
            if (hkeys[h] == k) sum += hvals[h]; else if (used < 3000) { hkeys[h] = k; hvals[h] = x; used++; }   /* at most 3/4 full */
        }
        if ((round & 7) == 7) { for (int i = 0; i < 4096; i++) hkeys[i] = 0; used = 0; }
    }
    return sum;
}

/* 2. sorting: compares, swaps, recursion (quicksort with insertion sort below 16) */
static void isort(i64 *a, long n) { for (long i = 1; i < n; i++) { i64 v = a[i]; long j = i - 1; while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; } a[j + 1] = v; } }
static void qsort_(i64 *a, long n)
{
    while (n > 16) {
        i64 p = a[n / 2]; long i = 0, j = n - 1;
        for (;;) { while (a[i] < p) i++; while (a[j] > p) j--; if (i >= j) break; i64 t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
        if (j + 1 < n - j - 1) { qsort_(a, j + 1); a += j + 1; n -= j + 1; } else { qsort_(a + j + 1, n - j - 1); n = j + 1; }
    }
    isort(a, n);
}
static u64 k_sort(void)
{
    u64 x = 12345, s = 0;
    for (int r = 0; r < 24; r++) {
        for (int i = 0; i < 8192; i++) { x = x * 6364136223846793005ul + 1442695040888963407ul; arr[i] = (i64)(x >> 20); }
        qsort_(arr, 8192);
        for (int i = 0; i < 8192; i += 97) s += (u64)arr[i] * (u64)(i + 1);
    }
    return s;
}

/* 3. bytes: CRC-32 from a table, memcpy, strlen (parsers, compression, networking) */
static u64 k_bytes(void)
{
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crctab[i] = c; }
    for (int i = 0; i < 65536; i++) buf[i] = (u8)(i * 7 + (i >> 5));
    u64 s = 0;
    for (int r = 0; r < 48; r++) {
        u32 crc = 0xFFFFFFFFu;
        for (int i = 0; i < 65536; i++) crc = crctab[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
        s += crc;
        for (int i = 0; i < 32768; i++) buf[32768 + i] = buf[i] ^ (u8)r;   /* a byte copy loop */
        long n = 0; for (int i = r * 100; i < 65536 && buf[i]; i++) n++;   /* strlen */
        s += (u64)n;
    }
    return s;
}

/* 4. calls: small functions, recursion, structs through pointers (C++ and engines) */
struct node { struct node *next; long val; long weight; };
static struct node nodes[4096];
static long __attribute__((noinline)) leaf(long a, long b) { return (a ^ b) + (a >> 1); }
static long __attribute__((noinline)) fib(long n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static u64 k_calls(void)
{
    u64 s = (u64)fib(27);
    for (int i = 0; i < 4096; i++) { nodes[i].next = &nodes[(i * 1031 + 7) & 4095]; nodes[i].val = i; nodes[i].weight = i * 3; }
    for (int r = 0; r < 120; r++) {
        struct node *p = &nodes[r];
        for (int i = 0; i < 4096; i++) { s += (u64)leaf(p->val, p->weight + r); p->weight += p->val & 3; p = p->next; }
    }
    return s;
}

/* 5. floating point: a small n-body step and a dot product (layout, physics, audio) */
static double px[64], py[64], vx[64], vy[64];
static u64 k_float(void)
{
    for (int i = 0; i < 64; i++) { px[i] = i * 1.5; py[i] = (i * 37 % 64) * 0.75; vx[i] = vy[i] = 0; }
    for (int step = 0; step < 480; step++)
        for (int i = 0; i < 64; i++) {
            double ax = 0, ay = 0;
            for (int j = 0; j < 64; j++) {
                double dx = px[j] - px[i], dy = py[j] - py[i], d2 = dx * dx + dy * dy + 0.01;
                ax += dx / d2; ay += dy / d2;
            }
            vx[i] += ax * 0.001; vy[i] += ay * 0.001;
        }
    double s = 0;
    for (int i = 0; i < 64; i++) { px[i] += vx[i]; s += px[i] * py[i]; }
    return (u64)(i64)(s * 1000.0);
}

typedef u64 (*kernel)(void);
static const kernel kernels[] = { k_interp, k_hash, k_sort, k_bytes, k_calls, k_float };
#define NK (sizeof kernels / sizeof kernels[0])

void __attribute__((noreturn)) start(void)
{
    for (unsigned long k = 0; k < NK; k++)
        if (which < 0 || (unsigned long)which == k) results[k] = kernels[k]();
    for (;;) __asm__ volatile("illegal");
}
