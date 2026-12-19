/* inc/dec keeping CF, LOOP, LODS/STOS/MOVS (both directions), RCL/RCR/ROL/ROR with flags read */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char src[4096 + 64], dst[4096 + 64];
static unsigned rs = 99;
static unsigned rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 4; }
__attribute__((noinline)) static unsigned bits(const unsigned char *p, unsigned n)
{   /* a bit decoder: lodsb, shifts through carry, loop */
    unsigned out;
    __asm__ volatile(
        "xorl %%edx,%%edx\n xorl %%ebx,%%ebx\n"
        "1: lodsb\n rclb $1,%%al\n rcll $1,%%edx\n rorl $1,%%edx\n adcl $0,%%ebx\n roll $3,%%edx\n"
        "shrb $1,%%al\n rcrl $1,%%edx\n rolb $1,%%al\n setc %%ah\n addb %%ah,%%bl\n rorw $5,%%dx\n seto %%ah\n addb %%ah,%%bh\n"
        "rcrw $3,%%dx\n rclb %%cl,%%dl\n loop 1b\n addl %%ebx,%%edx\n"
        : "=d"(out), "+S"(p), "+c"(n) : : "eax", "ebx", "cc", "memory");
    return out;
}
__attribute__((noinline)) static unsigned carry(unsigned a, unsigned b, unsigned n)
{   /* multi-word style: inc/dec between adc/sbb keep CF */
    unsigned out;
    __asm__ volatile(
        "xorl %%edi,%%edi\n"
        "1: addl %%ebx,%%eax\n incl %%edi\n adcl $0,%%eax\n decl %%edx\n incb %%bl\n sbbl %%edi,%%eax\n stc\n decw %%bx\n incl %%ebx\n adcl %%ebx,%%edi\n"
        "cmpl %%eax,%%ebx\n incl %%eax\n jb 2f\n addl $7,%%edi\n 2: clc\n decl %%ecx\n jnz 1b\n addl %%edi,%%eax\n"
        : "=a"(out), "+b"(b), "+c"(n) : "0"(a), "d"(n) : "edi", "cc");
    return out;
}
__attribute__((noinline)) static unsigned strs(unsigned n, int back)
{
    unsigned out; unsigned char *s = back ? src + 4095 : src, *d = back ? dst + 4095 : dst;
    if (back) __asm__ volatile("std");
    __asm__ volatile(
        "xorl %%edx,%%edx\n"
        "1: lodsb\n addl %%eax,%%edx\n stosb\n movsb\n roll $1,%%edx\n decl %%ecx\n jnz 1b\n"
        : "=d"(out), "+S"(s), "+D"(d), "+c"(n) : : "eax", "cc", "memory");
    __asm__ volatile("cld");
    {   unsigned *s4 = (unsigned *)(back ? src + 2048 : src), *d4 = (unsigned *)(back ? dst + 2048 : dst), o2, m = 200;
        if (back) __asm__ volatile("std");
        __asm__ volatile("xorl %%edx,%%edx\n 1: lodsl\n xorl %%eax,%%edx\n stosl\n movsl\n loop 1b\n"
            : "=d"(o2), "+S"(s4), "+D"(d4), "+c"(m) : : "eax", "cc", "memory");
        __asm__ volatile("cld");
        out += o2;
    }
    return out;
}
int main(void)
{
    unsigned i, h = 0, r;
    for (i = 0; i < sizeof src; i++) src[i] = (unsigned char)rnd();
    for (r = 0; r < 300; r++) {
        h = h * 31 + bits(src + (r & 63), 1000 + r);
        h = h * 31 + carry(rnd(), rnd(), 500 + (r & 15));
        h = h * 31 + strs(900, r & 1);
        for (i = 0; i < 4096; i += 97) h += dst[i];
        if (r < 4 || r % 100 == 0) printf("%u %08x\n", r, h);
    }
    printf("ops %08x\n", h);
    return 0;
}
