/* Startup and freestanding helpers for the QRXMorphOS test programs. */
#include "mos.h"

APTR SysBase, DOSBase, UtilityBase;
APTR IntuitionBase, GfxBase, CyberGfxBase, GadToolsBase, MUIMasterBase, DiskfontBase;

/* Entry point: MorphOS calls the start of the program with the argument
 * line in r3, its length in r4 and r2 = EmulHandle. */
int __startup(char *args, ULONG len)
{
    int rc;
    SysBase = *(APTR *)4;
    DOSBase = OpenLibrary("dos.library", 36);
    if (!DOSBase)
        return 20;
    UtilityBase = OpenLibrary("utility.library", 36);
    rc = main(args, len);
    if (UtilityBase)
        CloseLibrary(UtilityBase);
    CloseLibrary(DOSBase);
    return rc;
}

void *memset(void *d, int c, unsigned long n)
{
    unsigned char *p = d;
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, unsigned long n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}

void *memmove(void *d, const void *s, unsigned long n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    if (p < q) {
        while (n--)
            *p++ = *q++;
    } else {
        while (n--)
            p[n] = q[n];
    }
    return d;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

unsigned long strlen(const char *s)
{
    unsigned long n = 0;
    while (s[n])
        n++;
    return n;
}

/* G3/G4 have no fsqrt instruction, so the compiler calls sqrt(). */
double sqrt(double x)
{
    double r = x > 1.0 ? x / 2.0 : 1.0;
    int i;
    if (x <= 0.0)
        return x == 0.0 ? x : (x - x) / (x - x);
    for (i = 0; i < 64; i++) {
        double n = 0.5 * (r + x / r);
        if (n == r)
            break;
        r = n;
    }
    return r;
}

/* C99 fma()/fmaf() are single instructions on PowerPC. */
double fma(double a, double b, double c)
{
    double r;
    __asm__("fmadd %0,%1,%2,%3" : "=f"(r) : "f"(a), "f"(b), "f"(c));
    return r;
}

float fmaf(float a, float b, float c)
{
    float r;
    __asm__("fmadds %0,%1,%2,%3" : "=f"(r) : "f"(a), "f"(b), "f"(c));
    return r;
}
