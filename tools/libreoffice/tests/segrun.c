/* Loads a program with LoadSeg, prints the address and size of each of its segments (the ELF
 * sections in the order LoadSeg allocates them: .text first), then runs it with RunCommand. Maps a
 * PC from an AROS crash report ("Software Failure") to an offset in the program's .text:
 * offset = PC - first segment. Build: m68k64-aros-cc -O1 segrun.c -o SegRun
 * A fault in the program (bus error, division by zero, ...) goes to SegRun's tc_TrapCode, which
 * prints the PC, the registers and every value on the stack that lies in the first segment (return
 * addresses, a stack-scan backtrace; offsets for llvm-nm of the unstripped program), then ends.
 *   SegRun PROGRAM [arguments]     (stack: the shell's Stack setting). GetProgramDir() of the
 * program is that of SegRun: copy SegRun into the program's directory (run-headless.sh SEGRUN=1). */
#include <exec/tasks.h>
#include <aros/m68k64/cpucontext.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#include <stdio.h>
#include <string.h>
static IPTR text_lo, text_hi;
static struct ExceptionContext crash;
static ULONG crash_vector;

static void out(const char* s) { Write(Output(), (APTR)s, strlen(s)); }

/* runs in user state on the program's stack, below the SP of the fault */
static void report(void)
{
    char b[160];
    snprintf(b, sizeof b, "\n=== SegRun: fault %lu at pc 0x%lx = text+0x%lx\n", (unsigned long)crash_vector,
             (unsigned long)crash.pc, (unsigned long)(crash.pc - text_lo));
    out(b);
    for (int i = 0; i < 8; i++) {
        snprintf(b, sizeof b, "d%d %016lx  a%d %016lx\n", i, (unsigned long)crash.d[i], i, (unsigned long)crash.a[i]);
        out(b);
    }
    struct Task* me = FindTask(NULL);
    IPTR* sp = (IPTR*)crash.a[7];
    IPTR* top = (IPTR*)me->tc_SPUpper;
    int n = 0;
    for (IPTR* p = sp; p < top && n < 200; p++) {
        if (*p >= text_lo && *p < text_hi) {
            snprintf(b, sizeof b, "stack+0x%lx: text+0x%lx\n", (unsigned long)((IPTR)p - (IPTR)sp),
                     (unsigned long)(*p - text_lo));
            out(b); n++;
        }
    }
    out("=== SegRun: end of report\n");
    Exit(30);
}

static void trap(ULONG vector, struct ExceptionContext* ctx)
{
    crash = *ctx; crash_vector = vector;
    ctx->pc = (IPTR)report;
}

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
    text_lo = (IPTR)BADDR(seg) + sizeof(BPTR);
    text_hi = *(BPTR*)BADDR(seg) ? (IPTR)BADDR(*(BPTR*)BADDR(seg)) : text_lo + 0x10000000;
    FindTask(NULL)->tc_TrapCode = (APTR)trap;
    static char args[4096]; args[0] = 0;
    for (int i = 2; i < argc; i++) { strcat(args, argv[i]); strcat(args, " "); }
    strcat(args, "\n");
    struct CommandLineInterface* cli = Cli();
    ULONG stack = cli ? cli->cli_DefaultStack * sizeof(IPTR) : 65536;   /* in IPTR units on AROS */
    printf("RunCommand stack %lu: %s", (unsigned long)stack, args); fflush(stdout);
    /* the program's own name for GetProgramName() (LibreOffice finds its ini files by it) */
    static char oldname[512];
    GetProgramName((STRPTR)oldname, sizeof oldname);
    SetProgramName((CONST_STRPTR)argv[1]);
    LONG rc = RunCommand(seg, stack, (STRPTR)args, strlen(args));
    SetProgramName((CONST_STRPTR)oldname);
    printf("return %ld\n", (long)rc);
    UnLoadSeg(seg);
    return 0;
}
