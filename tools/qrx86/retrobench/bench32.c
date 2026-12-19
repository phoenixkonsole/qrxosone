/* 32-bit benchmark for the x86 -> AArch64 host JIT of qrx-win32: bench32 TEST [ROUNDS]
 * 1 paeth (libpng row filter, bpp 4)  2 n-body (x87 double)  3 mandelbrot (x87)  4 integer mix
 * 5 float mixer (x87 float + fistp)   6 memcpy/strlen/rep */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static unsigned char row[65536 + 4], prev[65536 + 4];
static void paeth(unsigned char *row, const unsigned char *prev, unsigned n, unsigned bpp)
{
    unsigned char *rp_end = row + bpp;
    unsigned char *end = row + n;
    while (row < rp_end) { int a = *row + *prev++; *row++ = (unsigned char)a; }
    while (row < end) {
        int a, b, c, pa, pb, pc, p;
        c = *(prev - bpp); a = *(row - bpp); b = *prev++;
        p = b - c; pc = a - c;
        pa = p < 0 ? -p : p; pb = pc < 0 ? -pc : pc; pc = (p + pc) < 0 ? -(p + pc) : p + pc;
        if (pb < pa) { pa = pb; a = b; }
        if (pc < pa) a = c;
        a += *row; *row++ = (unsigned char)a;
    }
}
static unsigned rnd_s = 12345;
static unsigned rnd(void) { rnd_s = rnd_s * 1103515245u + 12345u; return rnd_s >> 8; }
static int t_paeth(int rounds)
{
    unsigned i, sum = 0; int r;
    for (i = 0; i < sizeof row; i++) { row[i] = (unsigned char)rnd(); prev[i] = (unsigned char)rnd(); }
    for (r = 0; r < rounds; r++) { paeth(row, prev, 65536, 4); sum = sum * 31 + row[(r * 977) & 65535]; }
    for (i = 0; i < 65536; i++) sum += row[i];
    printf("paeth %u\n", sum); return 0;
}
typedef struct { double x, y, z, vx, vy, vz, m; } body;
static int t_nbody(int rounds)
{
    body b[5] = { {0,0,0,0,0,0,39.47}, {4.84,-1.16,-0.10,0.606,2.81,-0.02,0.037}, {8.34,4.12,-0.4,-1.01,1.82,0.008,0.011},
                  {12.89,-15.11,-0.22,1.08,0.868,-0.01,0.0017}, {15.37,-25.9,0.179,0.979,0.594,-0.034,0.002} };
    int s, i, j; double e = 0;
    for (s = 0; s < rounds; s++) {
        for (i = 0; i < 5; i++) for (j = i + 1; j < 5; j++) {
            double dx = b[i].x - b[j].x, dy = b[i].y - b[j].y, dz = b[i].z - b[j].z;
            double d2 = dx * dx + dy * dy + dz * dz, mag = 0.01 / (d2 * sqrt(d2));
            b[i].vx -= dx * b[j].m * mag; b[i].vy -= dy * b[j].m * mag; b[i].vz -= dz * b[j].m * mag;
            b[j].vx += dx * b[i].m * mag; b[j].vy += dy * b[i].m * mag; b[j].vz += dz * b[i].m * mag;
        }
        for (i = 0; i < 5; i++) { b[i].x += 0.01 * b[i].vx; b[i].y += 0.01 * b[i].vy; b[i].z += 0.01 * b[i].vz; }
    }
    for (i = 0; i < 5; i++) e += 0.5 * b[i].m * (b[i].vx * b[i].vx + b[i].vy * b[i].vy + b[i].vz * b[i].vz);
    printf("nbody %.9f\n", e); return 0;
}
static int t_mandel(int rounds)
{
    int x, y, r; unsigned total = 0;
    for (r = 0; r < rounds; r++) for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        double cr = -2.0 + x * (3.0 / 64), ci = -1.5 + y * (3.0 / 64), zr = 0, zi = 0; int n = 0;
        while (n < 200 && zr * zr + zi * zi < 4.0) { double t = zr * zr - zi * zi + cr; zi = 2 * zr * zi + ci; zr = t; n++; }
        total += n;
    }
    printf("mandel %u\n", total); return 0;
}
static unsigned tab[4096];
static int t_int(int rounds)
{
    unsigned i, h = 2166136261u; int r;
    for (i = 0; i < 4096; i++) tab[i] = rnd();
    for (r = 0; r < rounds; r++) {
        for (i = 0; i < 4096; i++) { unsigned v = tab[i]; h = (h ^ (v & 255)) * 16777619u; h = (h << 5) | (h >> 27); tab[(i * 7 + 1) & 4095] += h ^ (v >> 3); if (v & 1) h += i; else h -= v / 3; }
        for (i = 1; i < 4096; i++) { unsigned a = tab[i - 1], b = tab[i]; if (a > b) { tab[i - 1] = b; tab[i] = a; } }
    }
    printf("int %u %u\n", h, tab[100]); return 0;
}
static float fa[4096], fb[4096]; static short out[4096];
static int t_mix(int rounds)
{
    int i, r; long sum = 0;
    for (i = 0; i < 4096; i++) { fa[i] = (float)sin(i * 0.01) * 12000.0f; fb[i] = (float)cos(i * 0.017) * 9000.0f; }
    for (r = 0; r < rounds; r++) {
        float g = 0.5f + (r & 15) * 0.02f;
        for (i = 0; i < 4096; i++) { float v = fa[i] * g + fb[i] * (1.0f - g); if (v > 32767.0f) v = 32767.0f; if (v < -32768.0f) v = -32768.0f; out[i] = (short)v; }
        sum += out[(r * 31) & 4095];
    }
    printf("mix %ld\n", sum); return 0;
}
static char big[1 << 16], big2[1 << 16];
static int t_mem(int rounds)
{
    int r; unsigned s = 0, i;
    for (i = 0; i < sizeof big - 1; i++) big[i] = (char)(1 + rnd() % 200);
    for (r = 0; r < rounds; r++) { memcpy(big2, big, sizeof big); big2[(r * 13) & 65535] ^= 1; s += strlen(big2 + (r & 1023)); s += memcmp(big, big2, sizeof big) & 3; memset(big2, r, 4096); }
    printf("mem %u\n", s); return 0;
}
int main(int argc, char **argv)
{
    int t = argc > 1 ? atoi(argv[1]) : 0, n = argc > 2 ? atoi(argv[2]) : 0;
    switch (t) {
    case 1: return t_paeth(n ? n : 300);
    case 2: return t_nbody(n ? n : 200000);
    case 3: return t_mandel(n ? n : 20);
    case 4: return t_int(n ? n : 500);
    case 5: return t_mix(n ? n : 1000);
    case 6: return t_mem(n ? n : 1000);
    }
    return 1;
}
