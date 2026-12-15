/*
 * The run-time helpers a -nostdlib ARM EABI build calls: division (ARMv6 has no divide instruction,
 * and 64-bit division is a call everywhere) and the memory routines. ARM build only.
 */
#include <stdint.h>
#include <stddef.h>

static uint64_t udivmod64(uint64_t n, uint64_t d, uint64_t *rem)
{
    uint64_t q = 0, r = 0;
    int i;
    if (!d) { *rem = n; return 0; }
    for (i = 63; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) { r -= d; q |= (uint64_t)1 << i; }
    }
    *rem = r;
    return q;
}

static uint32_t udivmod32(uint32_t n, uint32_t d, uint32_t *rem)
{
    uint32_t q = 0, r = 0;
    int i;
    if (!d) { *rem = n; return 0; }
    for (i = 31; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) { r -= d; q |= 1u << i; }
    }
    *rem = r;
    return q;
}

uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) { uint32_t r; return udivmod32(n, d, &r); }
int32_t __aeabi_idiv(int32_t n, int32_t d)
{
    uint32_t r, q = udivmod32(n < 0 ? -(uint32_t)n : (uint32_t)n, d < 0 ? -(uint32_t)d : (uint32_t)d, &r);
    return (n < 0) != (d < 0) ? -(int32_t)q : (int32_t)q;
}
/* quotient in r0, remainder in r1: a 64-bit return */
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { uint32_t r, q = udivmod32(n, d, &r); return (uint64_t)r << 32 | q; }
uint64_t __aeabi_idivmod(int32_t n, int32_t d)
{
    uint32_t r, q = udivmod32(n < 0 ? -(uint32_t)n : (uint32_t)n, d < 0 ? -(uint32_t)d : (uint32_t)d, &r);
    if ((n < 0) != (d < 0)) q = -q;
    if (n < 0) r = -r;
    return (uint64_t)r << 32 | q;
}

uint64_t rt_uldivmod(uint64_t n, uint64_t d, uint64_t *rem) { return udivmod64(n, d, rem); }
int64_t rt_ldivmod(int64_t n, int64_t d, int64_t *rem)
{
    uint64_t r, q = udivmod64(n < 0 ? -(uint64_t)n : (uint64_t)n, d < 0 ? -(uint64_t)d : (uint64_t)d, &r);
    if ((n < 0) != (d < 0)) q = -q;
    if (n < 0) r = -r;
    *rem = (int64_t)r;
    return (int64_t)q;
}

/* {quotient r0:r1, remainder r2:r3} */
__asm__(".text\n.arm\n"
        ".global __aeabi_uldivmod\n.type __aeabi_uldivmod,%function\n__aeabi_uldivmod:\n"
        "push {r11, lr}\n sub sp, sp, #16\n add r12, sp, #8\n str r12, [sp]\n bl rt_uldivmod\n"
        "ldr r2, [sp, #8]\n ldr r3, [sp, #12]\n add sp, sp, #16\n pop {r11, pc}\n"
        ".global __aeabi_ldivmod\n.type __aeabi_ldivmod,%function\n__aeabi_ldivmod:\n"
        "push {r11, lr}\n sub sp, sp, #16\n add r12, sp, #8\n str r12, [sp]\n bl rt_ldivmod\n"
        "ldr r2, [sp, #8]\n ldr r3, [sp, #12]\n add sp, sp, #16\n pop {r11, pc}\n");

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    while (n--) *dd++ = *ss++;
    return d;
}
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    if (dd < ss) while (n--) *dd++ = *ss++;
    else while (n--) dd[n] = ss[n];
    return d;
}
void *memset(void *d, int c, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    while (n--) *dd++ = (unsigned char)c;
    return d;
}
void __aeabi_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy4(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memmove(void *d, const void *s, size_t n) { memmove(d, s, n); }
void __aeabi_memmove4(void *d, const void *s, size_t n) { memmove(d, s, n); }
void __aeabi_memmove8(void *d, const void *s, size_t n) { memmove(d, s, n); }
void __aeabi_memset(void *d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memset4(void *d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memset8(void *d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memclr(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr8(void *d, size_t n) { memset(d, 0, n); }

/* 64-bit integer to double: both halves are exact, so the one addition rounds correctly. The run-time
 * helpers use the base (soft-float) procedure call standard: the result in r0:r1 */
__attribute__((pcs("aapcs"))) double __aeabi_l2d(int64_t v) { return (double)(int32_t)(v >> 32) * 4294967296.0 + (double)(uint32_t)v; }
__attribute__((pcs("aapcs"))) double __aeabi_ul2d(uint64_t v) { return (double)(uint32_t)(v >> 32) * 4294967296.0 + (double)(uint32_t)v; }
