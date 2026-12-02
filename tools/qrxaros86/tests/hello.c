/* QRXAROS86 test: an AROS x86 program in miniature. Startup as AROS' (argstr, argsize, SysBase),
 * exec and dos calls through the library vectors, RawDoFmt/VPrintf data streams with UWORD %d,
 * ULONG %ld and pointer-wide %s, a file written and read back, ReadArgs. */
#include "aros.h"

APTR SysBase, DOSBase;
static int fails;

static void say(const char *s) { PutStr(s); }
static void check(const char *what, int ok)
{
    IPTR a[1];
    a[0] = (IPTR)what;
    VPrintf(ok ? "PASS %s\n" : "FAIL %s\n", a);
    if (!ok) fails++;
}

static int streq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

int __startup_entry(char *argstr, ULONG argsize, APTR sysbase)
{
    char buf[64];
    UBYTE data[16];
    IPTR args[3] = { 0, 0, 0 };
    APTR rda, mem;
    BPTR f;
    SysBase = sysbase;
    DOSBase = OpenLibrary("dos.library", 36);
    if (!DOSBase) return 20;
    say("Hello from AROS x86 code on QRX OS One!\n");
    {   /* the data stream: UWORD for %d, ULONG for %ld, a pointer for %s */
        UBYTE *p = data;
        *(UWORD *)p = 42; p += 2;
        *(ULONG *)p = 100000; p += 4;
        *(char **)p = "text";
        RawDoFmt("%d %ld %s", data, 0, buf);
        check("RawDoFmt UWORD, ULONG and a pointer", streq(buf, "42 100000 text"));
    }
    mem = AllocVec(1000, 0x10000);
    check("AllocVec (cleared)", mem && ((UBYTE *)mem)[999] == 0);
    FreeVec(mem);
    check("FindTask(NULL)", FindTask(0) != 0);
    f = Open("T:qrxaros86-test", MODE_NEWFILE);
    check("Open a new file", f != 0);
    check("Write", Write(f, "abcdef", 6) == 6);
    Close(f);
    f = Open("T:qrxaros86-test", MODE_OLDFILE);
    check("Read it back", f && Read(f, buf, 64) == 6 && buf[0] == 'a' && buf[5] == 'f');
    Close(f);
    DeleteFile("T:qrxaros86-test");
    rda = ReadArgs("NAME/A,COUNT/N,VERBOSE/S", args, 0);
    if (rda) {
        /* the stream as RawDoFmt reads it: a pointer for %s, 4 bytes for %ld */
        struct { char *name; ULONG count; char *verbose; } __attribute__((packed)) a;
        a.name = (char *)args[0];
        a.count = args[1] ? *(LONG *)args[1] : (ULONG)-1;
        a.verbose = args[2] ? "yes" : "no";
        VPrintf("args: NAME=%s COUNT=%ld VERBOSE=%s\n", &a);
        FreeArgs(rda);
    } else {
        ULONG a[1];
        a[0] = IoErr();
        VPrintf("args: error %ld\n", a);
    }
    {
        ULONG a[1];
        a[0] = fails;
        VPrintf("hello: %ld failure(s)\n", a);
    }
    CloseLibrary(DOSBase);
    return fails ? 10 : 0;
}
