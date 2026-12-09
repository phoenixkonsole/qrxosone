/* QRXAROS86 test: commodities.library. A broker with the hotkey "ctrl alt q" (filter, sender with
 * ID 7, translate) waits at its port: every hotkey prints "hotkey 7", and a hotkey also sends the
 * broker itself CXCMD_DISABLE through BrokerCommand, which comes back as CXM_COMMAND 15; then it ends.
 * Needs QRX OS One 64 (the native commodities.library) and a key press there. */
#include "aros.h"

APTR SysBase, DOSBase, CxBase;

#define CreateMsgPort() LC0(APTR, SysBase, 666)
#define DeleteMsgPort(p) LC1(void, SysBase, 672, APTR, p)
#define GetMsg(p) LC1(APTR, SysBase, 372, APTR, p)
#define ReplyMsg(m) LC1(void, SysBase, 378, APTR, m)
#define WaitPort(p) LC1(APTR, SysBase, 384, APTR, p)
#define CreateCxObj(t, a, b) LC3(APTR, CxBase, 30, ULONG, t, IPTR, a, IPTR, b)
#define CxBroker(nb, e) LC2(APTR, CxBase, 36, APTR, nb, LONG *, e)
#define ActivateCxObj(o, a) LC2(LONG, CxBase, 42, APTR, o, LONG, a)
#define DeleteCxObjAll(o) LC1(void, CxBase, 54, APTR, o)
#define CxObjError(o) LC1(LONG, CxBase, 66, APTR, o)
#define AttachCxObj(h, o) LC2(void, CxBase, 84, APTR, h, APTR, o)
#define ParseIX(s, ix) LC2(LONG, CxBase, 126, const char *, s, APTR, ix)
#define CxMsgType(m) LC1(ULONG, CxBase, 132, APTR, m)
#define CxMsgID(m) LC1(LONG, CxBase, 144, APTR, m)
#define BrokerCommand(n, c) LC2(LONG, CxBase, 192, const char *, n, ULONG, c)

struct NewBroker {
    char nb_Version; char *nb_Name, *nb_Title, *nb_Descr;
    short nb_Unique, nb_Flags; char nb_Pri; APTR nb_Port; short nb_ReservedChannel;
};

static void say(const char *f, long v) { IPTR a[1]; a[0] = (IPTR)v; VPrintf(f, a); }

int __startup_entry(char *argstr, ULONG argsize, APTR sysbase)
{
    struct NewBroker nb;
    APTR port, broker, filter, m;
    unsigned char ix[12];
    LONG err = -1;
    int done = 0, hot = 0;
    (void)argstr; (void)argsize;
    SysBase = sysbase;
    DOSBase = OpenLibrary("dos.library", 36);
    CxBase = OpenLibrary("commodities.library", 37);
    if (!DOSBase || !CxBase) return 20;
    say("cx: ParseIX \"ctrl alt q\" = %ld\n", ParseIX("ctrl alt q", ix));
    say("cx: ix class %ld\n", ix[1]);
    port = CreateMsgPort();
    nb.nb_Version = 5; nb.nb_Name = "QRXCxTest"; nb.nb_Title = "QRXAROS86 commodity test";
    nb.nb_Descr = "ctrl alt q"; nb.nb_Unique = 3; nb.nb_Flags = 0; nb.nb_Pri = 0; nb.nb_Port = port; nb.nb_ReservedChannel = 0;
    broker = CxBroker(&nb, &err);
    say("cx: CxBroker error %ld\n", err);
    if (!broker) return 10;
    filter = CreateCxObj(1, (IPTR)"ctrl alt q", 0);                /* CxFilter */
    AttachCxObj(filter, CreateCxObj(3, (IPTR)port, 7));               /* CxSender */
    AttachCxObj(filter, CreateCxObj(5, 0, 0));                        /* CxTranslate(NULL) */
    AttachCxObj(broker, filter);
    say("cx: CxObjError %ld\n", CxObjError(filter));
    ActivateCxObj(broker, 1);
    PutStr("cx: waiting for ctrl alt q\n");
    while (!done) {
        WaitPort(port);
        while ((m = GetMsg(port))) {
            ULONG t = CxMsgType(m);
            LONG id = CxMsgID(m);
            ReplyMsg(m);
            if (t == 0x20) { say("hotkey %ld\n", id); if (!hot++) BrokerCommand("QRXCxTest", 15); }
            else if (t == 0x40) { say("command %ld\n", id); done = 1; }
        }
    }
    DeleteCxObjAll(broker);
    DeleteMsgPort(port);
    PutStr("cx: done\n");
    CloseLibrary(CxBase);
    CloseLibrary(DOSBase);
    return 0;
}
