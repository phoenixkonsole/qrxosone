/* File access the way sqlite does it on MorphOS (libnix pread/pwrite over
 * the 64-bit dos calls): seeks past the end, writes into the middle,
 * SetFileSize64, then everything read back.  Prints PASS/FAIL lines. */
#include "mos.h"

typedef long long (*seek64_t)(APTR, BPTR, long long, LONG);
static int failures;

static void check(const char *what, int ok)
{
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
    if (!ok)
        failures++;
}

static long long call64(LONG lvo, BPTR fh, long long pos, LONG mode)
{
    seek64_t f = *(seek64_t *)((char *)DOSBase - lvo + 2);
    return f(DOSBase, fh, pos, mode);
}
#define Seek64(fh, p, m) call64(1068, fh, p, m)
#define SetFileSize64(fh, p, m) call64(1074, fh, p, m)

int main(char *args, ULONG len)
{
    static UBYTE buf[200];
    const char *name = args && *args > ' ' ? "T:files64.db" : "T:files64.db";
    BPTR fh;
    int i, ok;
    (void)len;
    fh = Open((STRPTR)name, 1006);           /* MODE_NEWFILE */
    check("open new", fh != 0);
    if (!fh)
        return 20;
    for (i = 0; i < 100; i++)
        buf[i] = 'A';
    check("write 100 at 0", Write(fh, buf, 100) == 100);
    check("seek64 past the end (4096)", Seek64(fh, 4096, -1) == 100);
    for (i = 0; i < 16; i++)
        buf[i] = 'B';
    check("write 16 at 4096", Write(fh, buf, 16) == 16);
    check("seek64 to 24", Seek64(fh, 24, -1) == 4112);
    check("write 4 at 24", Write(fh, "CCCC", 4) == 4);
    check("setfilesize64 8192", SetFileSize64(fh, 8192, -1) == 8192);
    check("size by seek64 to the end", Seek64(fh, 0, 1) >= 0 && Seek64(fh, 0, 0) == 8192);
    Close(fh);
    fh = Open((STRPTR)name, 1005);           /* MODE_OLDFILE */
    check("reopen", fh != 0);
    if (!fh)
        return 20;
    check("read 100 at 0", Read(fh, buf, 100) == 100);
    ok = 1;
    for (i = 0; i < 100; i++)
        if (buf[i] != ((i >= 24 && i < 28) ? 'C' : 'A'))
            ok = 0;
    check("bytes 0..99 (A, CCCC at 24)", ok);
    check("seek64 to 100", Seek64(fh, 100, -1) == 100);
    check("read the gap", Read(fh, buf, 16) == 16);
    ok = 1;
    for (i = 0; i < 16; i++)
        if (buf[i])
            ok = 0;
    check("the gap is zeros", ok);
    Seek64(fh, 4096, -1);
    check("read 16 at 4096", Read(fh, buf, 16) == 16 && buf[0] == 'B' && buf[15] == 'B');
    Seek64(fh, 8190, -1);
    check("read at the end: 2 bytes", Read(fh, buf, 16) == 2);
    Close(fh);
    /* sqlite opening an empty database reads its change counter at 24: the file stays empty
     * (AROS' C library extended it on the seek, sqlite then called it corrupt) */
    fh = Open((STRPTR)name, 1006);
    check("empty: seek64 to 24", fh != 0 && Seek64(fh, 24, -1) == 0);
    check("empty: read past the end", Read(fh, buf, 16) == 0);
    check("empty: the position stays 24", Seek64(fh, 0, 0) == 24);
    Close(fh);
    fh = Open((STRPTR)name, 1005);
    check("empty: still 0 bytes", fh != 0 && Seek64(fh, 0, 1) == 0 && Seek64(fh, 0, 0) == 0);
    Close(fh);
    DeleteFile((STRPTR)name);
    /* a volume that is not there fails at once (no requester to wait on) */
    check("open on a missing volume fails", Open((STRPTR)"QRXNOSUCHVOL:x", 1005) == 0);
    Printf("files64: %ld failure(s)\n", failures);
    return failures ? 10 : 0;
}
