/* cxcmd NAME DISABLE|ENABLE|APPEAR|DISAPPEAR|KILL: sends the commodity NAME the command Exchange's
 * buttons send (BrokerCommand), to check them from a script. A native QRX OS One 64 program. */
#include <proto/exec.h>
#include <proto/commodities.h>
#include <libraries/commodities.h>
#include <stdio.h>
#include <string.h>

struct Library *CxBase;

int main(int argc, char **argv)
{
    static const struct { const char *n; ULONG c; } cmds[] = {
        { "DISABLE", CXCMD_DISABLE }, { "ENABLE", CXCMD_ENABLE }, { "APPEAR", CXCMD_APPEAR },
        { "DISAPPEAR", CXCMD_DISAPPEAR }, { "KILL", CXCMD_KILL } };
    unsigned i;
    LONG r;
    if (argc != 3) { printf("usage: cxcmd NAME DISABLE|ENABLE|APPEAR|DISAPPEAR|KILL\n"); return 10; }
    for (i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) if (!strcasecmp(argv[2], cmds[i].n)) break;
    if (i == sizeof(cmds) / sizeof(cmds[0])) { printf("cxcmd: unknown command %s\n", argv[2]); return 10; }
    if (!(CxBase = OpenLibrary((CONST_STRPTR)"commodities.library", 37))) return 20;
    r = BrokerCommand((STRPTR)argv[1], cmds[i].c);
    printf("cxcmd %s %s: %s\n", argv[1], cmds[i].n, r == 0 ? "sent" : r == -1 ? "no such commodity" : r == -2 ? "it has no port" : "failed");
    CloseLibrary(CxBase);
    return r ? 5 : 0;
}
