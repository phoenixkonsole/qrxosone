/* ReadArgs: parse "FILE/A,COUNT/K/N,VERBOSE/S,REST/M" and echo it. */
#include "mos.h"

int main(char *args, ULONG len)
{
    LONG a[4] = { 0, 0, 0, 0 };
    APTR rda = ReadArgs("FILE/A,COUNT/K/N,VERBOSE/S,REST/M", a, 0);
    char err[80];
    if (!rda) {
        Fault(IoErr(), "args", err, sizeof(err));
        Printf("%s\n", (ULONG)err);
        return 10;
    }
    Printf("FILE=%s\n", (ULONG)a[0]);
    if (a[1])
        Printf("COUNT=%ld\n", *(LONG *)a[1]);
    Printf("VERBOSE=%s\n", (ULONG)(a[2] ? "yes" : "no"));
    if (a[3]) {
        char **r = (char **)a[3];
        while (*r)
            Printf("REST=%s\n", (ULONG)*r++);
    }
    FreeArgs(rda);
    return 0;
}
