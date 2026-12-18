/* exec/dos/utility conformance checks; returns the number of failures. */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static char fmtbuf[128];

static ULONG hook_func(void)
{
    /* PPC hook body: arguments arrive in the EmulHandle like on MorphOS */
    struct Hook *h = (struct Hook *)REG_A0;
    ULONG obj = REG_A2, msg = REG_A1;
    return (ULONG)h->h_Data + obj * 10 + msg;
}

static const struct EmulLibEntry hook_gate = {
    TRAP_LIB, 0, (void (*)(void))hook_func
};

static void test_memory(void)
{
    ULONG *a = AllocMem(1000, MEMF_CLEAR), *b, i, zero = 1;
    APTR pool;
    char *p[50];
    for (i = 0; i < 250; i++)
        if (a[i]) zero = 0;
    check("AllocMem MEMF_CLEAR", a && zero && ((ULONG)a & 15) == 0);
    b = AllocVec(64, 0);
    check("AllocVec", b && b != a);
    check("AllocVec(0) and AllocMem(0) give NULL", !AllocVec(0, 0x10000) && !AllocMem(0, 0));
    a[0] = 0x12345678;
    FreeMem(a, 1000);
    FreeVec(b);
    a = AllocMem(1000, 0);
    check("FreeMem then reuse", a != 0);
    FreeMem(a, 1000);
    pool = CreatePool(MEMF_CLEAR, 4096, 1024);
    for (i = 0; i < 50; i++) {
        p[i] = AllocPooled(pool, 100 + i);
        if (p[i]) memset(p[i], (int)i, 100 + i);
    }
    check("AllocPooled", p[0] && p[49] && p[10][99] == 10);
    for (i = 0; i < 50; i += 2)
        FreePooled(pool, p[i], 100 + i);
    DeletePool(pool);
    check("DeletePool", 1);
}

static void test_lists(void)
{
    struct List l;
    struct Node n[4];
    static char *names[4] = { "low", "high", "mid", "first" };
    int i;
    l.lh_Head = (struct Node *)&l.lh_Tail;
    l.lh_Tail = 0;
    l.lh_TailPred = (struct Node *)&l.lh_Head;
    for (i = 0; i < 4; i++) {
        n[i].ln_Name = names[i];
        n[i].ln_Pri = (signed char)(i == 1 ? 10 : i == 2 ? 5 : 0);
    }
    Enqueue(&l, &n[0]);
    Enqueue(&l, &n[1]);
    Enqueue(&l, &n[2]);
    AddHead(&l, &n[3]);
    check("Enqueue/AddHead order", l.lh_Head == &n[3] && n[3].ln_Succ == &n[1] &&
          n[1].ln_Succ == &n[2] && n[2].ln_Succ == &n[0]);
    check("FindName", FindName(&l, "mid") == &n[2] && FindName(&l, "none") == 0);
    check("RemHead", RemHead(&l) == &n[3] && l.lh_Head == &n[1]);
}

static void test_signals_ports(void)
{
    APTR me = FindTask(0);
    LONG sig = AllocSignal(-1);
    APTR port;
    struct { struct Node n; APTR reply; UWORD len; ULONG data; } msg;
    check("AllocSignal", sig >= 16 && sig < 32);
    SetSignal(0, 1UL << sig);
    Signal(me, 1UL << sig);
    check("Signal/Wait", Wait(1UL << sig) == (1UL << sig));
    FreeSignal(sig);
    port = CreateMsgPort();
    check("CreateMsgPort", port != 0);
    memset(&msg, 0, sizeof(msg));
    msg.data = 77;
    msg.reply = port;
    PutMsg(port, &msg);
    check("PutMsg/GetMsg", GetMsg(port) == &msg && GetMsg(port) == 0);
    DeleteMsgPort(port);
}

static void test_format(void)
{
    ULONG args[4];
    args[0] = (ULONG)-42;
    args[1] = (ULONG)"str";
    args[2] = 0xBEEF;
    args[3] = 7;
    RawDoFmt("%ld|%-5s|%08lx|%3ld", args, 0, fmtbuf);
    check("RawDoFmt", strcmp(fmtbuf, "-42|str  |0000beef|  7") == 0);
    {
        UWORD w[2] = { 65535, 'Q' };
        RawDoFmt("%d %c", w, 0, fmtbuf);
        check("RawDoFmt WORD stream", strcmp(fmtbuf, "-1 Q") == 0);
    }
    {
        /* NewRawDoFmt (SysV varargs, 32-bit default): base in r3, the
         * function pointer in the 6-byte vector at -924 */
        typedef APTR (*nrdf_t)(APTR, const char *, APTR, APTR, ...);
        nrdf_t nrdf = *(nrdf_t *)((char *)SysBase - 924 + 2);
        char *end = nrdf(SysBase, "%s.t.%lu|%d|%5x|%lld|%c", 0, fmtbuf,
                         "cache", 12345UL, -7, 0xab, 0x100000002LL, 'Z');
        check("NewRawDoFmt", strcmp(fmtbuf, "cache.t.12345|-7|   ab|4294967298|Z") == 0);
        check("NewRawDoFmt result", end == fmtbuf + strlen(fmtbuf) + 1);
    }
}

static void test_utility(void)
{
    struct TagItem tags[] = {
        { TAG_USER + 1, 11 }, { TAG_USER + 2, 22 }, { TAG_DONE, 0 }
    };
    struct Hook h;
    check("GetTagData", GetTagData(TAG_USER + 2, 5, tags) == 22 &&
          GetTagData(TAG_USER + 9, 5, tags) == 5);
    check("FindTagItem", FindTagItem(TAG_USER + 1, tags) == &tags[0]);
    check("Stricmp", Stricmp("MorphOS", "morphos") == 0 && Stricmp("a", "b") < 0);
    check("UDivMod32", UDivMod32(1000, 7) == 142 && REG_D1 == 6);
    memset(&h, 0, sizeof(h));
    h.h_Entry = (APTR)&hook_gate;
    h.h_Data = (APTR)1000;
    check("CallHookPkt into PPC", CallHookPkt(&h, (APTR)3, (APTR)4) == 1034);
}

static void test_dos(void)
{
    static const char text[] = "line one\nline two\n";
    char buf[64], name[128];
    struct FileInfoBlock *fib = AllocMem(sizeof(*fib), MEMF_CLEAR);
    BPTR f, l, old;
    LONG n, found = 0;
    struct DateStamp ds;

    l = CreateDir("T:qrxmos-test");
    check("CreateDir", l != 0);
    old = CurrentDir(l);
    f = Open("file.txt", MODE_NEWFILE);
    check("Open new", f != 0);
    check("Write", Write(f, text, sizeof(text) - 1) == (LONG)sizeof(text) - 1);
    Close(f);
    f = Open("file.txt", MODE_OLDFILE);
    n = Read(f, buf, sizeof(buf));
    check("Read back", n == (LONG)sizeof(text) - 1 && buf[9] == 'l');
    check("Seek", Seek(f, 5, OFFSET_BEGINNING) == n && Read(f, buf, 3) == 3 &&
          buf[0] == 'o' && buf[2] == 'e');
    Close(f);
    check("Open missing", Open("missing.txt", MODE_OLDFILE) == 0 && IoErr() == 205);
    check("Examine dir", Examine(l, fib) && fib->fib_DirEntryType > 0);
    while (ExNext(l, fib))
        if (strcmp(fib->fib_FileName, "file.txt") == 0 && fib->fib_Size == n)
            found = 1;
    check("ExNext finds file", found && IoErr() == 232);
    check("NameFromLock", NameFromLock(l, name, sizeof(name)) &&
          strcmp(name, "T:qrxmos-test") == 0);
    check("DeleteFile", DeleteFile("file.txt") && !Lock("file.txt", SHARED_LOCK));
    /* deleted while open (Gecko's anonymous temporary files): the handle keeps
     * working, the file goes with the Close */
    f = Open("temp.bin", MODE_NEWFILE);
    n = DeleteFile("temp.bin");
    check("DeleteFile while open", f != 0 && n != 0);
    check("... and the handle still works", Write(f, text, 9) == 9 && Seek(f, 0, OFFSET_BEGINNING) == 9 &&
          Read(f, buf, 9) == 9 && buf[5] == 'o');
    Close(f);
    {
        BPTR t = Lock("temp.bin", SHARED_LOCK);
        check("... gone after Close", t == 0);
        if (t)
            UnLock(t);
    }
    /* sqlite: a journal's size right after its header is written (still in
     * the stdio buffer), its name, and record locks the way SFS has them */
    f = Open("journal", MODE_NEWFILE);
    check("ExamineFH size of unflushed data", f != 0 && Write(f, text, 9) == 9 &&
          ExamineFH(f, fib) && fib->fib_Size == 9 && strcmp(fib->fib_FileName, "journal") == 0);
    check("NameFromFH", NameFromFH(f, name, sizeof(name)) &&
          strcmp(name, "T:qrxmos-test/journal") == 0);
    check("LockRecord: action not known", !LockRecord(f, 0x40000000, 1, 1, 0) && IoErr() == 209);
    Close(f);
    DeleteFile("journal");
    CurrentDir(old);
    UnLock(l);
    check("DeleteFile dir", DeleteFile("T:qrxmos-test"));
    memcpy(name, "SYS:a", 6);
    check("AddPart", AddPart(name, "b/c", sizeof(name)) && strcmp(name, "SYS:a/b/c") == 0);
    check("FilePart", strcmp(FilePart("SYS:a/b/c.txt"), "c.txt") == 0);
    check("MatchPatternNoCase", MatchPatternNoCase("#?.TXT", "readme.txt") &&
          !MatchPatternNoCase("#?.txt", "readme.doc"));
    Fault(205, "open", buf, sizeof(buf));
    check("Fault", strcmp(buf, "open: object not found") == 0);
    DateStamp(&ds);
    check("DateStamp", ds.ds_Days > 17000);
    FreeMem(fib, sizeof(*fib));
}

static void test_pool_aligned(void)
{
    typedef APTR (*apa_t)(APTR, APTR, ULONG, ULONG, ULONG);
    apa_t apa = *(apa_t *)((char *)SysBase - 984 + 2);
    APTR pool, a, b;
    REG_D0 = 0; REG_D1 = 4096; REG_D2 = 1024;
    pool = (APTR)call_os(SysBase, -696);                  /* CreatePool */
    a = apa(SysBase, pool, 12, 64, 0);
    b = apa(SysBase, pool, 4000, 4096, 0);
    check("AllocPooledAligned 64", a && !((ULONG)a & 63));
    check("AllocPooledAligned 4096", b && !((ULONG)b & 4095));
    memset(a, 0x55, 12);
    memset(b, 0xAA, 4000);
    REG_A0 = (ULONG)pool; REG_A1 = (ULONG)a; REG_D0 = 12;
    call_os(SysBase, -714);                               /* FreePooled */
    REG_A0 = (ULONG)pool;
    call_os(SysBase, -702);                               /* DeletePool frees b */
    check("aligned pool blocks freed", 1);
}

/* code written at run time (as a JIT does): after icbi or CacheClearE the
 * new instructions run, not an old translation */
static void test_smc(void)
{
    static ULONG code[8];
    typedef ULONG (*fn_t)(void);
    fn_t f = (fn_t)(void *)code;
    ULONG r1, r2, r3, k;
    code[0] = 0x38600001; code[1] = 0x4E800020;            /* li r3,1; blr */
    REG_A0 = (ULONG)code; REG_D0 = 8; REG_D1 = 0x808;
    call_os(SysBase, -642);                                /* CacheClearE */
    for (k = 0, r1 = 0; k < 3; k++) r1 += f();
    code[0] = 0x38600002;                                  /* li r3,2 */
    __asm__ volatile("dcbst 0,%0; sync; icbi 0,%0; isync" : : "r"(code) : "memory");
    for (k = 0, r2 = 0; k < 3; k++) r2 += f();
    code[0] = 0x38600003;                                  /* li r3,3 */
    REG_A0 = (ULONG)code; REG_D0 = 8; REG_D1 = 0x808;
    call_os(SysBase, -642);
    for (k = 0, r3 = 0; k < 3; k++) r3 += f();
    check("code changed at run time (icbi, CacheClearE)", r1 == 3 && r2 == 6 && r3 == 9);
}

static void test_timer(void)
{
    APTR port = CreateMsgPort();
    struct { UBYTE msg[20]; APTR dev; APTR unit; UWORD cmd; UBYTE flags, err;
             struct timeval_amiga tv; } *io;
    io = CreateIORequest(port, sizeof(*io));
    check("OpenDevice timer", OpenDevice("timer.device", 0, io, 0) == 0);
    io->cmd = 10; /* TR_GETSYSTIME */
    DoIO(io);
    check("TR_GETSYSTIME", io->tv.tv_secs > 1400000000UL);
    io->cmd = 9; /* TR_ADDREQUEST */
    io->tv.tv_secs = 0;
    io->tv.tv_micro = 1000;
    check("TR_ADDREQUEST", DoIO(io) == 0);
    {
        /* asynchronous, already due when Wait runs (the only task): the
         * reply's signal must wake Wait, not "block forever" */
        ULONG sig = 1UL << ((UBYTE *)port)[15], got;
        io->cmd = 9;
        io->tv.tv_secs = 0;
        io->tv.tv_micro = 0;
        SendIO(io);
        got = Wait(sig | (1UL << 12));
        check("SendIO timer, Wait for the reply", got == sig);
    }
    {
        /* UNIT_WAITUNTIL (3): an absolute system time 0.2 s ahead; UNIT_ECLOCK
         * (2): 0.1 s in E-clock ticks.  Both are done after a 0.5 s wait. */
        APTR port2 = CreateMsgPort(), port3 = CreateMsgPort();
        typeof(io) io2 = CreateIORequest(port2, sizeof(*io));
        typeof(io) io3 = CreateIORequest(port3, sizeof(*io));
        int ok = OpenDevice("timer.device", 3, io2, 0) == 0 && OpenDevice("timer.device", 2, io3, 0) == 0;
        io->cmd = 10;
        DoIO(io);
        io2->cmd = 9;
        io2->tv.tv_secs = io->tv.tv_secs + (io->tv.tv_micro >= 800000 ? 1 : 0);
        io2->tv.tv_micro = (io->tv.tv_micro + 200000) % 1000000;
        SendIO(io2);
        io3->cmd = 9;
        io3->tv.tv_secs = 0;                  /* (EClockVal: ev_hi, ev_lo) */
        io3->tv.tv_micro = 709379 / 10;
        SendIO(io3);
        io->cmd = 9;
        io->tv.tv_secs = 0;
        io->tv.tv_micro = 500000;
        DoIO(io);
        check("timer UNIT_WAITUNTIL is an absolute time", ok && CheckIO(io2) != 0);
        check("timer UNIT_ECLOCK counts E-clock ticks", ok && CheckIO(io3) != 0);
        if (!CheckIO(io2)) AbortIO(io2);
        if (!CheckIO(io3)) AbortIO(io3);
        WaitIO(io2);
        WaitIO(io3);
        CloseDevice(io2);
        CloseDevice(io3);
        DeleteIORequest(io2);
        DeleteIORequest(io3);
        DeleteMsgPort(port2);
        DeleteMsgPort(port3);
    }
    CloseDevice(io);
    DeleteIORequest(io);
    DeleteMsgPort(port);
}

/* locale.library: a Locale and its character classes (libnix builds its ctype
 * table from IsSpace, IsDigit ... once there is a Locale) */
static void test_locale(void)
{
    APTR lb = OpenLibrary("locale.library", 38), loc;
    int ok;
    check("OpenLibrary locale.library", lb != 0);
    if (!lb)
        return;
    REG_A0 = 0;
    loc = (APTR)call_os(lb, -156);                   /* OpenLocale(NULL) */
    check("OpenLocale", loc != 0);
#define LCALL(lvo, ch) (REG_A0 = (ULONG)loc, REG_D0 = (ch), call_os(lb, (lvo)))
    ok = LCALL(-132, ' ') && LCALL(-132, '\n') && !LCALL(-132, 'a') &&
         LCALL(-102, '7') && !LCALL(-102, 'x') && LCALL(-144, 'F') && !LCALL(-144, 'g') &&
         LCALL(-90, 0xE4) && LCALL(-114, 0xE4) && LCALL(-138, 'Q') && LCALL(-126, ',') &&
         LCALL(-96, 1) && !LCALL(-120, 1) && LCALL(-84, '0');
    check("locale IsSpace/IsDigit/IsXDigit/IsAlpha/IsLower/IsUpper/IsPunct/IsCntrl/IsPrint/IsAlNum", ok);
    check("locale ConvToUpper/ConvToLower", LCALL(-54, 'a') == 'A' && LCALL(-54, 0xE4) == 0xC4 &&
                                           LCALL(-48, 'Z') == 'z' && LCALL(-48, '1') == '1');
    REG_A0 = (ULONG)loc; REG_D0 = 2;                 /* DAY_2 */
    {
        char *d = (char *)call_os(lb, -78);
        check("locale GetLocaleStr", d && d[0] == 'M' && d[1] == 'o' && d[2] == 'n');
    }
    REG_A0 = (ULONG)loc; REG_A1 = (ULONG)"hello"; REG_A2 = (ULONG)"HELLO"; REG_D0 = 5; REG_D1 = 1;
    check("locale StrnCmp ignores case (SC_COLLATE1)", call_os(lb, -180) == 0);
#undef LCALL
    REG_A0 = (ULONG)loc;
    call_os(lb, -42);
    CloseLibrary(lb);
}

/* ahi.device: two 0.15 s requests of a 440 Hz tone (44.1 kHz, 16-bit stereo), the
 * second linked to the first; both take their time, CheckIO says so, and an
 * aborted third one comes back IOERR_ABORTED */
static short ahi_buf[3][6615 * 2];

static ULONG now_ms(APTR tio)
{
    struct { UBYTE msg[20]; APTR dev; APTR unit; UWORD cmd; UBYTE flags, err;
             struct timeval_amiga tv; } *t = tio;
    t->cmd = 10;
    DoIO(t);
    return t->tv.tv_secs * 1000UL + t->tv.tv_micro / 1000UL;
}

static void test_ahi(void)
{
    struct ahireq { UBYTE msg[20]; APTR dev; APTR unit; UWORD cmd; UBYTE flags, err;
                    ULONG actual, length; APTR data; ULONG offset;
                    UWORD version, pad; ULONG priv[2]; ULONG type, freq; LONG volume, position;
                    struct ahireq *link; } *r[3];
    APTR port = CreateMsgPort(), tport = CreateMsgPort(), tio;
    ULONG t0, t1, i, k;
    int ok = 1, quick;
    tio = CreateIORequest(tport, 48);
    OpenDevice("timer.device", 0, tio, 0);
    for (i = 0; i < 6615; i++) {        /* (a triangle wave, no libm here) */
        long ph = (long)((i * 440UL * 4UL * 8192UL / 44100UL) % 32768UL);
        short v = (short)(ph < 16384 ? ph - 8192 : 24576 - ph) * 2;
        for (k = 0; k < 3; k++) { ahi_buf[k][2 * i] = v; ahi_buf[k][2 * i + 1] = v; }
    }
    for (k = 0; k < 3; k++) {
        r[k] = CreateIORequest(port, sizeof(*r[k]));
        r[k]->version = 4;
    }
    check("OpenDevice ahi.device unit 0", OpenDevice("ahi.device", 0, r[0], 0) == 0);
    r[1]->dev = r[2]->dev = r[0]->dev;
    r[1]->unit = r[2]->unit = r[0]->unit;
    t0 = now_ms(tio);
    for (k = 0; k < 3; k++) {
        r[k]->cmd = 3;                  /* CMD_WRITE */
        r[k]->data = ahi_buf[k];
        r[k]->length = sizeof(ahi_buf[k]);
        r[k]->type = 3;                 /* AHIST_S16S */
        r[k]->freq = 44100;
        r[k]->volume = 0x10000;
        r[k]->position = 0x8000;
        r[k]->link = k ? r[k - 1] : 0;
        SendIO(r[k]);
    }
    quick = CheckIO(r[0]) == 0 && CheckIO(r[1]) == 0;
    AbortIO(r[2]);
    WaitIO(r[2]);
    ok = r[2]->err == (UBYTE)-2;
    WaitIO(r[0]);
    WaitIO(r[1]);
    t1 = now_ms(tio);
    check("ahi.device: CMD_WRITE is in progress until played", quick);
    check("ahi.device: two linked requests take their time (0.3 s, back 0.1 s early)", t1 - t0 >= 150 && t1 - t0 < 3000);
    check("ahi.device: both played in full", r[0]->err == 0 && r[0]->actual == sizeof(ahi_buf[0]) &&
                                             r[1]->err == 0 && r[1]->actual == sizeof(ahi_buf[1]));
    check("ahi.device: AbortIO", ok);
    CloseDevice(r[0]);
    for (k = 0; k < 3; k++)
        DeleteIORequest(r[k]);
    CloseDevice(tio);
    DeleteIORequest(tio);
    DeleteMsgPort(port);
    DeleteMsgPort(tport);
}

/* bsdsocket: a TCP socket pair on 127.0.0.1, the way NSPR builds one (real
 * host sockets, or QRXMorphOS' in-process ones without a TCP stack) */
static APTR SocketBase;
static LONG sk(LONG lvo) { return (LONG)call_os(SocketBase, lvo); }

static void test_socketpair(void)
{
    UBYTE sa[16], peer[16], c = 0;
    LONG l, a, b, srv, n, len = 16;
    ULONG rd[2], tv[2];
    SocketBase = OpenLibrary("bsdsocket.library", 4);
    check("bsdsocket.library", SocketBase != 0);
    if (!SocketBase)
        return;
    REG_D0 = 2; REG_D1 = 1; REG_D2 = 0;
    l = sk(-30);                                    /* socket */
    memset(sa, 0, sizeof(sa));
    sa[0] = 16; sa[1] = 2; sa[4] = 127; sa[7] = 1;  /* 127.0.0.1:0 */
    REG_D0 = l; REG_A0 = (ULONG)sa; REG_D1 = 16;
    check("socket/bind", l >= 0 && sk(-36) == 0);
    REG_D0 = l; REG_D1 = 1;
    check("listen", sk(-42) == 0);
    REG_D0 = l; REG_A0 = (ULONG)sa; REG_A1 = (ULONG)&len;
    check("getsockname (a port)", sk(-102) == 0 && (sa[2] | sa[3]));
    REG_D0 = 2; REG_D1 = 1; REG_D2 = 0;
    a = sk(-30);
    REG_D0 = a; REG_A0 = (ULONG)sa; REG_D1 = 16;
    check("connect", a >= 0 && sk(-54) == 0);
    len = 16;
    REG_D0 = l; REG_A0 = (ULONG)peer; REG_A1 = (ULONG)&len;
    srv = sk(-48);                                  /* accept */
    check("accept", srv >= 0);
    REG_D0 = (ULONG)srv; REG_A0 = (ULONG)"Q"; REG_D1 = 1; REG_D2 = 0;
    check("send", sk(-66) == 1);
    rd[0] = rd[1] = 0;
    rd[a / 32] |= 1UL << (a % 32);
    tv[0] = 1; tv[1] = 0;
    REG_D0 = (ULONG)(a + 1); REG_A0 = (ULONG)rd; REG_A1 = 0; REG_A2 = 0;
    REG_A3 = (ULONG)tv; REG_D1 = 0;
    n = sk(-126);                                   /* WaitSelect */
    check("WaitSelect sees the byte", n == 1 && (rd[a / 32] & (1UL << (a % 32))));
    REG_D0 = (ULONG)a; REG_A0 = (ULONG)&c; REG_D1 = 1; REG_D2 = 0;
    check("recv", sk(-78) == 1 && c == 'Q');
    REG_D0 = (ULONG)srv; sk(-120);                  /* CloseSocket */
    REG_D0 = (ULONG)a; REG_A0 = (ULONG)&c; REG_D1 = 1; REG_D2 = 0;
    b = sk(-78);
    check("recv after the peer closed: 0", b == 0);
    REG_D0 = (ULONG)a; sk(-120);
    REG_D0 = (ULONG)l; sk(-120);
    CloseLibrary(SocketBase);
}

int main(char *args, ULONG len)
{
    test_memory();
    test_lists();
    test_signals_ports();
    test_format();
    test_utility();
    test_dos();
    test_timer();
    test_ahi();
    test_locale();
    test_smc();
    test_pool_aligned();
    test_socketpair();
    Printf("apitest: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
