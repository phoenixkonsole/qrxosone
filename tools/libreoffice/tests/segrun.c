/* Loads a program with LoadSeg, prints the address and size of each of its segments (the ELF
 * sections in the order LoadSeg allocates them: .text first), then runs it with RunCommand. Maps a
 * PC from an AROS crash report ("Software Failure") to an offset in the program's .text:
 * offset = PC - first segment. Build: m68k64-aros-cc -O1 segrun.c -o SegRun
 *   SegRun PROGRAM [arguments]     (stack: the shell's Stack setting). GetProgramDir() of the
 * program is that of SegRun: copy SegRun into the program's directory (run-headless.sh SEGRUN=1). */
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: SegRun PROGRAM [arguments]\n"); return 20; }
    BPTR seg = LoadSeg((CONST_STRPTR)argv[1]);
    if (!seg) { printf("LoadSeg %s failed: %ld\n", argv[1], (long)IoErr()); return 20; }
    int n = 0;
    for (BPTR s = seg; s; s = *(BPTR*)BADDR(s), n++) {
        IPTR* p = (IPTR*)BADDR(s);
        printf("segment %d: data 0x%lx size 0x%lx\n", n, (unsigned long)(p + 1), (unsigned long)p[-1]);
    }
    static char args[4096]; args[0] = 0;
    for (int i = 2; i < argc; i++) { strcat(args, argv[i]); strcat(args, " "); }
    strcat(args, "\n");
    struct CommandLineInterface* cli = Cli();
    ULONG stack = cli ? cli->cli_DefaultStack * sizeof(IPTR) : 65536;   /* in IPTR units on AROS */
    printf("RunCommand stack %lu: %s", (unsigned long)stack, args); fflush(stdout);
    LONG rc = RunCommand(seg, stack, (STRPTR)args, strlen(args));
    printf("return %ld\n", (long)rc);
    UnLoadSeg(seg);
    return 0;
}
