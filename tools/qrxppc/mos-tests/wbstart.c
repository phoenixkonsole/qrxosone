/* A Workbench start (QRXMorphOS --wb): no CLI, the WBStartup message waits on pr_MsgPort,
 * its one WBArg names the program and locks its drawer. */
#include "mos.h"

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
    Printf("wbstart: from the Workbench, %ld argument, %s in %s\n", msg[28 / 4], arg[1], (ULONG)dir);
    ReplyMsg(msg);
    return 0;
}
