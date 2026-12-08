/* Multitasking: four processes share a counter under a semaphore, sleep,
 * and report to the main task through a message port.  Then a Wait and a
 * WaitPort inside a hook (a call from the system into the program), for
 * another process's answer: the other tasks have to run meanwhile. */
#include "mos.h"

#define WORKERS 4
#define ROUNDS 200

struct SignalSemaphore { UBYTE data[46]; } __attribute__((aligned(4)));
struct result_msg {
    struct Node node;
    APTR reply;
    UWORD length;
    ULONG worker, sum, seen_other;
} __attribute__((aligned(4)));

static struct SignalSemaphore sem;
static volatile ULONG counter, active, max_active;
static APTR main_port;
static volatile ULONG started;
static struct result_msg msgs[WORKERS];

static void worker(void)
{
    struct Node *me = FindTask(0);
    ULONG id = (ULONG)(me->ln_Name[6] - '0'), i, sum = 0, j;
    ULONG seen = 0;
    Forbid();
    started++;
    Permit();
    for (i = 0; i < ROUNDS; i++) {
        ObtainSemaphore(&sem);
        active++;
        if (active > max_active)
            max_active = active;
        {   /* a read-modify-write that spans several time slices */
            ULONG c = counter;
            for (j = 0; j < 150; j++)
                sum += (c ^ j) * (id + 1);
            counter = c + 1;
        }
        active--;
        ReleaseSemaphore(&sem);
        if (started > 1)
            seen = 1;
        if (i == ROUNDS / 2)
            Delay(1);
    }
    msgs[id].worker = id;
    msgs[id].sum = sum;
    msgs[id].seen_other = seen;
    PutMsg(main_port, &msgs[id]);
}

static const struct EmulLibEntry worker_gate = {
    TRAP_LIBNR, 0, worker
};

/* the nested wait: the hook wakes the helper and waits for its signal, then its message */
#define SIGF_E (1UL << 14)
#define SIGF_F (1UL << 15)
#define SIGF_C (1UL << 12)
static APTR main_task, helper_task;
static struct result_msg helper_msg;

static void helper(void)
{
    helper_task = FindTask(0);
    Wait(SIGF_F);
    Signal(main_task, SIGF_E);
    Delay(2);
    helper_msg.worker = 99;
    PutMsg(main_port, &helper_msg);
}
static const struct EmulLibEntry helper_gate = { TRAP_LIBNR, 0, helper };

static ULONG hook_func(void)
{
    ULONG got;
    struct result_msg *r;
    Signal(helper_task, SIGF_F);
    got = Wait(SIGF_E | SIGF_C);
    WaitPort(main_port);
    r = GetMsg(main_port);
    return (got & SIGF_E) && r == &helper_msg && r->worker == 99;
}
static const struct EmulLibEntry hook_gate = { TRAP_LIB, 0, (void (*)(void))hook_func };

/* a semaphore another process holds, taken inside a hook */
static struct SignalSemaphore sem2;
static APTR holder_task;
static volatile ULONG holder_released;

static void holder(void)
{
    holder_task = FindTask(0);
    Wait(SIGF_F);
    ObtainSemaphore(&sem2);
    Signal(main_task, SIGF_E);
    Delay(3);
    holder_released = 1;
    ReleaseSemaphore(&sem2);
}
static const struct EmulLibEntry holder_gate = { TRAP_LIBNR, 0, holder };

static ULONG hook2_func(void)
{
    ULONG ok;
    Signal(holder_task, SIGF_F);
    Wait(SIGF_E);
    ObtainSemaphore(&sem2);
    ok = holder_released;
    ReleaseSemaphore(&sem2);
    return ok;
}
static const struct EmulLibEntry hook2_gate = { TRAP_LIB, 0, (void (*)(void))hook2_func };

int main(char *args, ULONG len)
{
    static char names[WORKERS][10];
    ULONG i, got = 0, fails = 0, seen = 0;
    main_port = CreateMsgPort();
    InitSemaphore(&sem);
    for (i = 0; i < WORKERS; i++) {
        struct TagItem tags[] = {
            { NP_Entry, (ULONG)&worker_gate },
            { NP_Name, (ULONG)names[i] },
            { NP_StackSize, 32768 },
            { TAG_DONE, 0 }
        };
        memcpy(names[i], "worker0", 8);
        names[i][6] = (char)('0' + i);
        if (!CreateNewProc(tags)) {
            Printf("FAIL CreateNewProc %ld\n", i);
            fails++;
        }
    }
    while (got < WORKERS - fails) {
        struct result_msg *r;
        WaitPort(main_port);
        while ((r = GetMsg(main_port)) != 0) {
            got++;
            seen += r->seen_other;
            Printf("worker %ld done\n", r->worker);
        }
    }
    Printf("counter %ld (expected %ld), most holders at once %ld, overlap %s\n",
           counter, (ULONG)(WORKERS * ROUNDS), max_active,
           (ULONG)(seen ? "yes" : "no"));
    if (counter != WORKERS * ROUNDS || max_active != 1 || !seen)
        fails++;
    {
        struct TagItem tags[] = {
            { NP_Entry, (ULONG)&helper_gate }, { NP_Name, (ULONG)"helper" },
            { NP_StackSize, 32768 }, { TAG_DONE, 0 }
        };
        struct Hook h;
        ULONG ok;
        memset(&h, 0, sizeof(h));
        h.h_Entry = (APTR)&hook_gate;
        main_task = FindTask(0);
        if (!CreateNewProc(tags)) {
            fails++;
        } else {
            while (!helper_task)
                Delay(1);
            ok = CallHookPkt(&h, 0, 0);
            Printf("nested wait in a hook: %s\n", (ULONG)(ok ? "signal and message arrived" : "FAILED"));
            if (!ok)
                fails++;
        }
    }
    {
        struct TagItem tags[] = {
            { NP_Entry, (ULONG)&holder_gate }, { NP_Name, (ULONG)"holder" },
            { NP_StackSize, 32768 }, { TAG_DONE, 0 }
        };
        struct Hook h;
        ULONG ok;
        memset(&h, 0, sizeof(h));
        h.h_Entry = (APTR)&hook2_gate;
        InitSemaphore(&sem2);
        if (!CreateNewProc(tags)) {
            fails++;
        } else {
            while (!holder_task)
                Delay(1);
            ok = CallHookPkt(&h, 0, 0);
            Printf("semaphore in a hook: %s\n", (ULONG)(ok ? "waited for its holder" : "FAILED"));
            if (!ok)
                fails++;
        }
    }
    Printf("threads: %ld failure(s)\n", fails);
    DeleteMsgPort(main_port);
    return fails ? 10 : 0;
}
