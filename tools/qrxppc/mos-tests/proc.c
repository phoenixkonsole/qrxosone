/* Process.mui: MUIM_Process_Process runs on a task of its own, in the program's PPC code.
 * A worker object (a custom class of Notify.mui) as MUIA_Process_SourceObject of a Process
 * object, and a custom class of Process.mui itself; Launch, Signal, MUIA_Process_Task, Kill.
 * QRXMorphOS runs these processes as emulated tasks (Zune would run them on an AROS task of
 * its own, where PPC code cannot run). */
#include "mos.h"

#define MUIM_Process_Kill 0x804264CFUL
#define MUIM_Process_Launch 0x80425DF7UL
#define MUIM_Process_Process 0x804230AAUL
#define MUIM_Process_Signal 0x8042E791UL
#define MUIA_Process_AutoLaunch 0x80428855UL
#define MUIA_Process_Name 0x8042732BUL
#define MUIA_Process_SourceObject 0x804212A2UL
#define MUIA_Process_Task 0x8042B123UL
#define SIGF_C (1UL << 12)                    /* SIGBREAKF_CTRL_C */
#define SIGF_F (1UL << 15)                    /* SIGBREAKF_CTRL_F */

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

/* what a process loop saw */
struct Run {
    ULONG started, ended, fsigs, loops;
    APTR task, proc;
};

/* the loop of a MUIM_Process_Process: wait for CTRL-F (counted) or CTRL-C, until *kill */
static ULONG process_loop(struct Run *r, ULONG *msg)
{
    ULONG *kill = (ULONG *)msg[1];
    r->started++;
    r->task = FindTask(0);
    r->proc = (APTR)msg[2];
    while (!*kill) {
        ULONG s = Wait(SIGF_C | SIGF_F);
        r->loops++;
        if (s & SIGF_F)
            r->fsigs++;
    }
    r->ended++;
    return 0;
}

static struct Run worker_run, sub_run;

static ULONG w_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1;
    if (msg[0] == MUIM_Process_Process)
        return process_loop(&worker_run, msg);
    return DoSuperMethodA(cl, obj, msg);
}
static const struct EmulLibEntry w_gate = { TRAP_LIB, 0, (void (*)(void))w_dispatch };

static ULONG p_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1;
    if (msg[0] == MUIM_Process_Process)
        return process_loop(&sub_run, msg);
    return DoSuperMethodA(cl, obj, msg);
}
static const struct EmulLibEntry p_gate = { TRAP_LIB, 0, (void (*)(void))p_dispatch };

int main(char *args, ULONG len)
{
    APTR mcc_w, mcc_p, worker, proc, sub, me;
    ULONG task = 0, r;
    (void)args; (void)len;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    MUIMasterBase = OpenLibrary("muimaster.library", 19);
    if (!MUIMasterBase) {
        Printf("proc: no muimaster.library\n");
        return 5;
    }
    me = FindTask(0);
    mcc_w = MUI_CreateCustomClass(0, "Notify.mui", 0, 4, (APTR)&w_gate);
    mcc_p = MUI_CreateCustomClass(0, "Process.mui", 0, 4, (APTR)&p_gate);
    check("MUI_CreateCustomClass (a worker, and a sub class of Process.mui)", mcc_w && mcc_p);
    if (!mcc_w || !mcc_p)
        return 10;

    /* a Process object with the worker as its source: AutoLaunch */
    worker = NewObjectA(MCC_CLASS(mcc_w), 0, 0);
    {
        struct TagItem t[] = { { MUIA_Process_SourceObject, (ULONG)worker },
                               { MUIA_Process_Name, (ULONG)"qrx test process" }, { TAG_DONE, 0 } };
        proc = worker ? MUI_NewObjectA("Process.mui", t) : 0;
    }
    check("MUI_NewObject(Process.mui) with a source object", worker && proc);
    if (!proc)
        return 10;
    Delay(5);
    GetAttr(MUIA_Process_Task, proc, &task);
    check("AutoLaunch: MUIM_Process_Process runs on a task of its own",
          worker_run.started == 1 && task && (APTR)task != me && worker_run.task == (APTR)task);
    check("... with the Process object in its message", worker_run.proc == proc);
    DoMethod(proc, MUIM_Process_Signal, SIGF_F);
    Delay(5);
    check("MUIM_Process_Signal reaches it", worker_run.fsigs == 1);
    r = DoMethod(proc, MUIM_Process_Kill, 0);
    task = 1;
    GetAttr(MUIA_Process_Task, proc, &task);
    check("MUIM_Process_Kill: the loop ended, no task left", r && worker_run.ended == 1 && task == 0);

    /* a sub class of Process.mui, launched by hand; the method is its own */
    {
        struct TagItem t[] = { { MUIA_Process_AutoLaunch, 0 }, { TAG_DONE, 0 } };
        sub = NewObjectA(MCC_CLASS(mcc_p), 0, t);
    }
    check("NewObject of the Process.mui sub class (AutoLaunch off)", sub && sub_run.started == 0);
    if (!sub)
        return 10;
    DoMethod(sub, MUIM_Process_Launch);
    Delay(5);
    task = 0;
    GetAttr(MUIA_Process_Task, sub, &task);
    check("MUIM_Process_Launch: its own MUIM_Process_Process runs", sub_run.started == 1 && task &&
          sub_run.task == (APTR)task && sub_run.proc == sub);
    DoMethod(sub, MUIM_Process_Signal, SIGF_F);
    DoMethod(sub, MUIM_Process_Signal, SIGF_F);
    Delay(5);
    check("MUIM_Process_Signal on the sub class", sub_run.fsigs >= 1);
    /* (through the sub class's DoSuperMethod Kill cannot wait: the loop ends when this task
     * gives way, here in the Delay) */
    r = DoMethod(sub, MUIM_Process_Kill, 0);
    Delay(5);
    check("MUIM_Process_Kill on the sub class", r && sub_run.ended == 1);

    /* disposing a running one ends its task first */
    DoMethod(proc, MUIM_Process_Launch);
    Delay(5);
    MUI_DisposeObject(proc);
    check("DisposeObject of a running Process object ends its loop", worker_run.started == 2 &&
          worker_run.ended == 2);
    DisposeObject(sub);
    DisposeObject(worker);
    check("MUI_DeleteCustomClass", MUI_DeleteCustomClass(mcc_p) && MUI_DeleteCustomClass(mcc_w));
    Printf("proc: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
