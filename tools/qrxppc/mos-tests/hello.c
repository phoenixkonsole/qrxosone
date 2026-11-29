/* The smallest useful MorphOS program: print through dos.library. */
#include "mos.h"

int main(char *args, ULONG len)
{
    char name[64];
    GetProgramName(name, sizeof(name));
    PutStr("Hello from MorphOS PPC code on QRX!\n");
    Printf("program %s, %ld byte argument line: %s", (ULONG)FilePart(name),
           len, (ULONG)args);
    return 0;
}
