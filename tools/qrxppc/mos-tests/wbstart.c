/* A Workbench start (QRXMorphOS --wb): no CLI, the WBStartup message waits on pr_MsgPort,
 * its one WBArg names the program and locks its drawer. */
#include "mos.h"

/* the result also in T:wbstart.log, written first: a program the Workbench started has no
 * console, its output goes to a CON: window that opens on the first write */
static void put(BPTR f, const char *t)
{
    LONG n = 0;
    while (t[n])
        n++;
    Write(f, t, n);
}

int main(char *args, ULONG len)
{
    UBYTE *me = FindTask(0);
    ULONG cli = *(ULONG *)(me + 172), *msg, *arg;
    char dir[256];
    (void)args; (void)len;
    if (cli) {
        PutStr("wbstart: started from a shell\n");
        return 5;
    }
    WaitPort(me + 92);
    msg = GetMsg(me + 92);
    if (!msg) {
        PutStr("wbstart: no WBStartup message\n");
        return 10;
    }
    arg = (ULONG *)msg[36 / 4];
    if (msg[28 / 4] != 1 || !arg || !arg[0] || !NameFromLock(arg[0], dir, sizeof(dir))) {
        PutStr("wbstart: bad WBStartup message\n");
        return 10;
    }
    {
        BPTR f = Open((STRPTR)"T:wbstart.log", 1006);   /* MODE_NEWFILE */
        if (f) {
            put(f, "wbstart: from the Workbench, ");
            put(f, (const char *)arg[1]);
            put(f, " in ");
            put(f, dir);
            put(f, "\n");
            Close(f);
        }
    }
    Printf("wbstart: from the Workbench, %ld argument, %s in %s\n", msg[28 / 4], arg[1], (ULONG)dir);
    {
        /* the console output came back (the Workbench's CON: window) */
        BPTR f = Open((STRPTR)"T:wbstart.done", 1006);
        if (f) {
            put(f, "wbstart: console output done\n");
            Close(f);
        }
    }
    ReplyMsg(msg);
    return 0;
}
