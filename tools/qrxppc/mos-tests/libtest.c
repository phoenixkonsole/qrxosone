/* A program that opens a MorphOS PPC library from a file (qrxtest.library
 * from PROGDIR:, built from testlib.c) and calls it through its jump table:
 * 32-bit native vectors via EmulCallDirectOS and a SystemV entry directly. */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

int main(char *args, ULONG len)
{
    APTR base, base2;
    ULONG r;
    UWORD *lib;

    base = OpenLibrary("qrxtest.library", 1);
    check("OpenLibrary of a native PPC library", base != 0);
    if (!base)
        return 10;
    lib = (UWORD *)base;
    Printf("%s version %ld.%ld, open count %ld\n", *(ULONG *)((char *)base + 10), (ULONG)lib[10],
           (ULONG)lib[11], (ULONG)lib[16]);
    check("library node (name, version, revision, open count)",
          strcmp(*(char **)((char *)base + 10), "qrxtest.library") == 0 && lib[10] == 1 && lib[11] == 2 &&
          lib[16] == 1);
    check("init routine ran once", *(ULONG *)((char *)base + 38) == 1);
    REG_D0 = 40; REG_D1 = 2;
    r = call_os(base, -30);
    check("32-bit native vector (Add 40 + 2)", r == 42);
    REG_A0 = (ULONG)"libtest";
    r = call_os(base, -36);
    check("native vector calling dos.library", r == 7);
    {
        ULONG (*mul)(APTR, ULONG, ULONG) = *(ULONG (**)(APTR, ULONG, ULONG))((char *)base - 42 + 2);
        check("SystemV entry (CODE_ILLEGAL, function)", *(UWORD *)((char *)base - 42) == 0x4AFC &&
              mul(base, 6, 7) == 42);
    }
    base2 = OpenLibrary("qrxtest.library", 1);
    check("second OpenLibrary: same base, Open vector counts", base2 == base && lib[16] == 2);
    check("OpenLibrary refuses a newer version", OpenLibrary("qrxtest.library", 5) == 0);
    CloseLibrary(base2);
    CloseLibrary(base);
    check("CloseLibrary through the Close vector", lib[16] == 0 && *(ULONG *)((char *)base + 34) == 3);
    Printf("libtest: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
