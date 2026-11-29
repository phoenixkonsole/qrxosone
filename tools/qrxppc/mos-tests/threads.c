/* Multitasking: four processes share a counter under a semaphore, sleep,
 * and report to the main task through a message port. */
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
    Printf("threads: %ld failure(s)\n", fails);
    DeleteMsgPort(main_port);
    return fails ? 10 : 0;
}
