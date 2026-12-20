#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    unsigned n = 4u << 20, i, r, h = 0, rounds = argc > 1 ? atoi(argv[1]) : 20;
    unsigned char *a = VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char *b = malloc(n);
    DWORD old;
    for (i = 0; i < n; i++) { a[i] = (unsigned char)(i * 7 + (i >> 9)); b[i] = (unsigned char)(i ^ (i >> 5)); }
    for (r = 0; r < rounds; r++) for (i = 4; i < n; i++) { a[i] = (unsigned char)(a[i] + ((a[i - 4] + b[i]) >> 1)); h += a[i]; }
    printf("heap %u\n", h);
    /* protect: writes must fault into the handler-less path => we only read */
    VirtualProtect(a, 4096, PAGE_READONLY, &old);
    for (i = 0; i < 4096; i++) h += a[i];
    VirtualProtect(a, 4096, PAGE_READWRITE, &old);
    for (i = 0; i < 4096; i++) a[i] ^= 0x55, h += a[i];
    VirtualFree(a, 0, MEM_RELEASE);
    a = VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (i = 0; i < n; i++) h += a[i] + (a[i] = (unsigned char)i);
    printf("heap2 %u\n", h);
    return 0;
}
