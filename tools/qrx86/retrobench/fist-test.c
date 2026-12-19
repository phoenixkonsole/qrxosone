#include <stdio.h>
#include <string.h>
static double vals[] = { 0, 0.5, 1.5, 2.5, -0.5, -1.5, 32767.4, 32767.5, -32768.5, -32769, 40000, 1e9, 2147483647.5, -2147483649.0, 4e18, 9.3e18, -9.3e18, 1e30, 123456789012.75, -7.49 };
int main(void)
{
    unsigned i, m; unsigned h = 0; volatile short w; volatile long long q; volatile int d; volatile short sw; volatile double r;
    static const unsigned short cws[4] = { 0x037F, 0x077F, 0x0B7F, 0x0F7F };
    double z = 0; vals[19] = vals[19]; 
    for (m = 0; m < 4; m++) for (i = 0; i < sizeof vals / sizeof *vals + 2; i++) {
        double v = i < sizeof vals / sizeof *vals ? vals[i] : i & 1 ? z / z : 1 / z;
        unsigned short cw = cws[m];
        int k;
        for (k = 0; k < 300; k++) {
            __asm__ volatile("fldcw %0" : : "m"(cw));
            __asm__ volatile("fldl %1\n fistps %0" : "=m"(w) : "m"(v));
            __asm__ volatile("fldl %1\n fistpll %0" : "=m"(q) : "m"(v));
            __asm__ volatile("fldl %1\n fistpl %0" : "=m"(d) : "m"(v));
            __asm__ volatile("fldl %1\n fists %0\n fstp %%st(0)" : "=m"(sw) : "m"(v));
            { short in = (short)(i * 7919 - 20000 + k); __asm__ volatile("filds %1\n fstpl %0" : "=m"(r) : "m"(in)); }
            __asm__ volatile("fninit");
        }
        h = h * 31 + (unsigned short)w; h = h * 31 + (unsigned)q; h = h * 31 + (unsigned)(q >> 32); h = h * 31 + (unsigned)d; h = h * 31 + (unsigned short)sw; h = h * 31 + (unsigned)(int)r;
        printf("%u %u: %d %lld %d %d %g\n", m, i, w, (long long)q, d, sw, r);
    }
    printf("hash %08x\n", h);
    return 0;
}
