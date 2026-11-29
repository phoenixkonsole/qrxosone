/*
 * QRXMorphOS: exec.library and timer.device.
 *
 * One guest task per QRXMorphOS instance: Forbid/Disable are no-ops,
 * semaphores only count, and Wait() returns pending signals or reports a
 * dead lock.  Devices are completed synchronously.
 */
#include "qrx_mos.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#define MEMF_CLEAR (1u << 16)
#define MEMF_LARGEST (1u << 17)
#define MEMF_TOTAL (1u << 19)
#define POOL_MAGIC 0x504F4F4Cu
#define SIGBREAKF_CTRL_C 0x1000u

#define LN_SUCC 0
#define LN_PRED 4
#define LN_TYPE 8
#define LN_PRI 9
#define LN_NAME 10
#define LH_HEAD 0
#define LH_TAIL 4
#define LH_TAILPRED 8

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

/* ---------------------------------------------------------------- lists */

static void list_init(qrx_mos_t *m, uint32_t l)
{
    WR32(l + LH_HEAD, l + LH_TAIL);
    WR32(l + LH_TAIL, 0);
    WR32(l + LH_TAILPRED, l);
}

static void node_insert(qrx_mos_t *m, uint32_t list, uint32_t node, uint32_t pred)
{
    if (pred == 0) {
        uint32_t head = RD32(list + LH_HEAD);
        WR32(node + LN_SUCC, head);
        WR32(node + LN_PRED, list);
        WR32(head + LN_PRED, node);
        WR32(list + LH_HEAD, node);
        return;
    }
    {
        uint32_t succ = RD32(pred + LN_SUCC);
        if (succ == 0) { /* pred is the tail sentinel: add before it */
            succ = pred;
            pred = RD32(succ + LN_PRED);
        }
        WR32(node + LN_SUCC, succ);
        WR32(node + LN_PRED, pred);
        WR32(succ + LN_PRED, node);
        WR32(pred + LN_SUCC, node);
    }
}

static void node_add_tail(qrx_mos_t *m, uint32_t list, uint32_t node)
{
    uint32_t pred = RD32(list + LH_TAILPRED);
    WR32(node + LN_SUCC, list + LH_TAIL);
    WR32(node + LN_PRED, pred);
    WR32(pred + LN_SUCC, node);
    WR32(list + LH_TAILPRED, node);
}

static void node_remove(qrx_mos_t *m, uint32_t node)
{
    uint32_t succ = RD32(node + LN_SUCC), pred = RD32(node + LN_PRED);
    if (!succ || !pred)
        return;
    WR32(pred + LN_SUCC, succ);
    WR32(succ + LN_PRED, pred);
}

static uint32_t list_rem_head(qrx_mos_t *m, uint32_t list)
{
    uint32_t head = RD32(list + LH_HEAD);
    if (!head || RD32(head + LN_SUCC) == 0)
        return 0;
    node_remove(m, head);
    return head;
}

static uint32_t list_rem_tail(qrx_mos_t *m, uint32_t list)
{
    uint32_t tail = RD32(list + LH_TAILPRED);
    if (tail == list || !tail)
        return 0;
    node_remove(m, tail);
    return tail;
}

static uint32_t list_find_name(qrx_mos_t *m, uint32_t start, const char *name)
{
    /* start is a list or a node; search begins at its successor */
    uint32_t n = RD32(start + LN_SUCC);
    char buf[256];
    while (n && RD32(n + LN_SUCC)) {
        qrx_mos_str(m, RD32(n + LN_NAME), buf, sizeof(buf));
        if (strcmp(buf, name) == 0)
            return n;
        n = RD32(n + LN_SUCC);
    }
    return 0;
}

static uint32_t f_insert(qrx_mos_t *m)
{
    node_insert(m, QRX_A(0), QRX_A(1), QRX_A(2));
    return 0;
}

static uint32_t f_addhead(qrx_mos_t *m)
{
    node_insert(m, QRX_A(0), QRX_A(1), 0);
    return 0;
}

static uint32_t f_addtail(qrx_mos_t *m)
{
    node_add_tail(m, QRX_A(0), QRX_A(1));
    return 0;
}

static uint32_t f_remove(qrx_mos_t *m)
{
    node_remove(m, QRX_A(1));
    return 0;
}

static uint32_t f_remhead(qrx_mos_t *m)
{
    return list_rem_head(m, QRX_A(0));
}

static uint32_t f_remtail(qrx_mos_t *m)
{
    return list_rem_tail(m, QRX_A(0));
}

static uint32_t f_enqueue(qrx_mos_t *m)
{
    uint32_t list = QRX_A(0), node = QRX_A(1);
    int8_t pri = (int8_t)qrx_mos_rd8(m, node + LN_PRI);
    uint32_t n = RD32(list + LH_HEAD);
    while (RD32(n + LN_SUCC)) {
        if ((int8_t)qrx_mos_rd8(m, n + LN_PRI) < pri)
            break;
        n = RD32(n + LN_SUCC);
    }
    /* insert before n */
    node_insert(m, list, node, RD32(n + LN_PRED) == list ? 0 : RD32(n + LN_PRED));
    return 0;
}

static uint32_t f_findname(qrx_mos_t *m)
{
    char name[256];
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    return list_find_name(m, QRX_A(0), name);
}

/* --------------------------------------------------------------- memory */

static uint32_t f_allocmem(qrx_mos_t *m)
{
    uint32_t r = qrx_mos_alloc(m, QRX_D(0), QRX_D(1));
    if (!r && m->trace)
        qrx_mos_log(m, "AllocMem(%u) failed", QRX_D(0));
    return r;
}

static uint32_t f_freemem(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

static uint32_t f_allocvec(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, QRX_D(0), QRX_D(1));
}

static uint32_t f_freevec(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

static uint32_t f_availmem(qrx_mos_t *m)
{
    uint32_t flags = QRX_D(1), cur = m->free_head, total = 0, largest = 0;
    if (flags & MEMF_TOTAL)
        return m->heap_hi - m->heap_lo;
    while (cur) {
        uint32_t s = RD32(cur);
        total += s;
        if (s > largest)
            largest = s;
        cur = RD32(cur + 12);
    }
    if (flags & MEMF_LARGEST)
        return largest > 16 ? largest - 16 : 0;
    return total;
}

static uint32_t f_typeofmem(qrx_mos_t *m)
{
    uint32_t a = QRX_A(1);
    return (a >= 0x1000u && a < m->mem_size) ? 5u : 0u; /* PUBLIC|FAST */
}

static uint32_t f_copymem(qrx_mos_t *m)
{
    uint32_t src = QRX_A(0), dst = QRX_A(1), n = QRX_D(0);
    if (n && qrx_mos_valid(m, src, n) && qrx_mos_valid(m, dst, n))
        memmove(m->mem + dst, m->mem + src, n);
    return 0;
}

/* Pools: [0] magic [4] first block [8] flags [12] puddle size. */
static uint32_t f_createpool(qrx_mos_t *m)
{
    uint32_t p = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (!p)
        return 0;
    WR32(p, POOL_MAGIC);
    WR32(p + 8, QRX_D(0));
    WR32(p + 12, QRX_D(1));
    return p;
}

static uint32_t pool_alloc(qrx_mos_t *m, uint32_t pool, uint32_t size)
{
    uint32_t b;
    if (RD32(pool) != POOL_MAGIC)
        return 0;
    b = qrx_mos_alloc(m, size, RD32(pool + 8));
    if (!b)
        return 0;
    WR32(b - 8, pool);
    WR32(b - 4, RD32(pool + 4));
    WR32(pool + 4, b);
    return b;
}

static void pool_free(qrx_mos_t *m, uint32_t pool, uint32_t block)
{
    uint32_t prev = 0, cur;
    if (!block || RD32(pool) != POOL_MAGIC || RD32(block - 8) != pool)
        return;
    cur = RD32(pool + 4);
    while (cur && cur != block) {
        prev = cur;
        cur = RD32(cur - 4);
    }
    if (!cur)
        return;
    if (prev)
        WR32(prev - 4, RD32(block - 4));
    else
        WR32(pool + 4, RD32(block - 4));
    qrx_mos_dealloc(m, block);
}

static uint32_t f_deletepool(qrx_mos_t *m)
{
    uint32_t pool = QRX_A(0), cur;
    if (!pool || RD32(pool) != POOL_MAGIC)
        return 0;
    cur = RD32(pool + 4);
    while (cur) {
        uint32_t next = RD32(cur - 4);
        qrx_mos_dealloc(m, cur);
        cur = next;
    }
    WR32(pool, 0);
    qrx_mos_dealloc(m, pool);
    return 0;
}

static uint32_t f_allocpooled(qrx_mos_t *m)
{
    return pool_alloc(m, QRX_A(0), QRX_D(0));
}

static uint32_t f_freepooled(qrx_mos_t *m)
{
    pool_free(m, QRX_A(0), QRX_A(1));
    return 0;
}

/* -------------------------------------------------------- tasks, signals */

static void sync_signals(qrx_mos_t *m)
{
    WR32(m->process + 18, m->sig_alloc);
    WR32(m->process + 26, m->sig_recvd);
}

static uint32_t f_findtask(qrx_mos_t *m)
{
    char name[128], other[128];
    uint32_t i;
    if (QRX_A(1) == 0)
        return m->process;
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    for (i = 0; i < QRX_MOS_MAX_TASKS; i++) {
        uint32_t t = m->tasks[i].process;
        if (m->tasks[i].state == QRX_MOS_TASK_FREE)
            continue;
        qrx_mos_str(m, RD32(t + LN_NAME), other, sizeof(other));
        if (strcmp(name, other) == 0)
            return t;
    }
    return 0;
}

static uint32_t f_addtask(qrx_mos_t *m)
{
    char name[64];
    uint32_t task = QRX_A(1);
    qrx_mos_str(m, RD32(task + LN_NAME), name, sizeof(name));
    return qrx_mos_spawn(m, QRX_A(2), task, name, 0, RD32(task + 54));
}

static uint32_t f_remtask(qrx_mos_t *m)
{
    uint32_t task = QRX_A(1);
    int i = task ? qrx_mos_task_index(m, task) : m->cur;
    if (i == 0) {
        m->exit_code = 0;
        m->exited = 1;
    } else if (i > 0) {
        qrx_mos_end_task(m, i);
    }
    return 0;
}

static uint32_t f_forbid(qrx_mos_t *m)
{
    m->forbid++;
    return 0;
}

static uint32_t f_permit(qrx_mos_t *m)
{
    if (m->forbid)
        m->forbid--;
    return 0;
}

static uint32_t f_settaskpri(qrx_mos_t *m)
{
    int8_t old = (int8_t)qrx_mos_rd8(m, QRX_A(1) + LN_PRI);
    qrx_mos_wr8(m, QRX_A(1) + LN_PRI, (uint8_t)QRX_D(0));
    return (uint32_t)(int32_t)old;
}

static uint32_t f_setsignal(qrx_mos_t *m)
{
    uint32_t old = m->sig_recvd, mask = QRX_D(1);
    m->sig_recvd = (m->sig_recvd & ~mask) | (QRX_D(0) & mask);
    sync_signals(m);
    return old;
}

static uint32_t f_setexcept(qrx_mos_t *m)
{
    uint32_t old = RD32(m->process + 30), mask = QRX_D(1);
    WR32(m->process + 30, (old & ~mask) | (QRX_D(0) & mask));
    return old;
}

static uint32_t f_wait(qrx_mos_t *m)
{
    uint32_t mask = QRX_D(0), got = m->sig_recvd & mask;
    if (got) {
        m->sig_recvd &= ~got;
        sync_signals(m);
        return got;
    }
    if (qrx_mos_can_block(m)) {
        m->block = QRX_MOS_BLOCK_SIGNALS;
        m->block_arg = mask;
        return 0;
    }
    /* The only task: its windows (and CTRL-C) can still wake it. */
    while (m->depth == 0 && qrx_mos_gui_active(m) && !m->exited) {
        qrx_mos_gui_wait(m);
        got = m->sig_recvd & mask;
        if (got) {
            m->sig_recvd &= ~got;
            sync_signals(m);
            return got;
        }
    }
    /* Nothing else can send a signal to the only task. */
    qrx_mos_log(m, "Wait(0x%08x) would block forever (pending 0x%08x); returning CTRL-C",
                mask, m->sig_recvd);
    return mask & SIGBREAKF_CTRL_C;
}

static uint32_t f_signal(qrx_mos_t *m)
{
    qrx_mos_signal(m, QRX_A(1), QRX_D(0));
    return 0;
}

static uint32_t f_allocsignal(qrx_mos_t *m)
{
    int32_t want = (int32_t)QRX_D(0);
    int i;
    if (want >= 0) {
        if (want > 31 || (m->sig_alloc & (1u << want)))
            return (uint32_t)-1;
        m->sig_alloc |= 1u << want;
        m->sig_recvd &= ~(1u << want);
        sync_signals(m);
        return (uint32_t)want;
    }
    for (i = 31; i >= 16; i--) {
        if (!(m->sig_alloc & (1u << i))) {
            m->sig_alloc |= 1u << i;
            m->sig_recvd &= ~(1u << i);
            sync_signals(m);
            return (uint32_t)i;
        }
    }
    return (uint32_t)-1;
}

static uint32_t f_freesignal(qrx_mos_t *m)
{
    int32_t s = (int32_t)QRX_D(0);
    if (s >= 16 && s <= 31) {
        m->sig_alloc &= ~(1u << s);
        sync_signals(m);
    }
    return 0;
}

/* --------------------------------------------------------- message ports */

/* MsgPort: Node(14) mp_Flags 14, mp_SigBit 15, mp_SigTask 16, mp_MsgList 20 */
static void put_msg(qrx_mos_t *m, uint32_t port, uint32_t msg)
{
    qrx_mos_wr8(m, msg + LN_TYPE, 5); /* NT_MESSAGE */
    node_add_tail(m, port + 20, msg);
    if ((qrx_mos_rd8(m, port + 14) & 3u) == 0 && RD32(port + 16))
        qrx_mos_signal(m, RD32(port + 16), 1u << (qrx_mos_rd8(m, port + 15) & 31u));
}

static uint32_t f_putmsg(qrx_mos_t *m)
{
    put_msg(m, QRX_A(0), QRX_A(1));
    return 0;
}

static uint32_t f_getmsg(qrx_mos_t *m)
{
    if (m->gui)
        qrx_mos_gui_pump(m);
    return list_rem_head(m, QRX_A(0) + 20);
}

static uint32_t f_replymsg(qrx_mos_t *m)
{
    uint32_t msg = QRX_A(1), port = RD32(msg + 14);
    if (m->gui && qrx_mos_gui_reply(m, msg))
        return 0;
    if (port) {
        put_msg(m, port, msg);
        qrx_mos_wr8(m, msg + LN_TYPE, 7); /* NT_REPLYMSG */
    } else {
        qrx_mos_wr8(m, msg + LN_TYPE, 6); /* NT_FREEMSG */
    }
    return 0;
}

static uint32_t f_waitport(qrx_mos_t *m)
{
    uint32_t port = QRX_A(0), head;
    if (m->gui)
        qrx_mos_gui_pump(m);
    head = RD32(port + 20);
    if (head && RD32(head + LN_SUCC))
        return head;
    if (qrx_mos_can_block(m)) {
        /* like exec's WaitPort, which Wait()s: consume the stale signal */
        uint32_t bit = 1u << (qrx_mos_rd8(m, port + 15) & 31u);
        m->sig_recvd &= ~bit;
        sync_signals(m);
        m->block = QRX_MOS_BLOCK_SIGNALS;
        m->block_arg = bit;
        return 0;
    }
    while (m->depth == 0 && qrx_mos_gui_active(m) && !m->exited) {
        qrx_mos_gui_wait(m);
        head = RD32(port + 20);
        if (head && RD32(head + LN_SUCC))
            return head;
    }
    qrx_mos_log(m, "WaitPort(0x%08x) on an empty port would block forever", port);
    return 0;
}

static uint32_t f_createmsgport(qrx_mos_t *m)
{
    uint32_t port, sig;
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), (uint32_t)-1);
    sig = f_allocsignal(m);
    if (sig == (uint32_t)-1)
        return 0;
    port = qrx_mos_alloc(m, 34, MEMF_CLEAR);
    if (!port)
        return 0;
    qrx_mos_wr8(m, port + LN_TYPE, 4);
    qrx_mos_wr8(m, port + 15, (uint8_t)sig);
    WR32(port + 16, m->process);
    list_init(m, port + 20);
    qrx_mos_wr8(m, port + 20 + 12, 5);
    return port;
}

static uint32_t f_deletemsgport(qrx_mos_t *m)
{
    uint32_t port = QRX_A(0);
    if (!port)
        return 0;
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), qrx_mos_rd8(m, port + 15));
    f_freesignal(m);
    qrx_mos_dealloc(m, port);
    return 0;
}

static uint32_t f_addport(qrx_mos_t *m)
{
    uint32_t port = QRX_A(1);
    list_init(m, port + 20);
    node_add_tail(m, m->sysbase + 392, port);
    return 0;
}

static uint32_t f_remport(qrx_mos_t *m)
{
    node_remove(m, QRX_A(1));
    return 0;
}

static uint32_t f_findport(qrx_mos_t *m)
{
    char name[256];
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    return list_find_name(m, m->sysbase + 392, name);
}

/* ------------------------------------------------------------ libraries */

static uint32_t open_lib(qrx_mos_t *m, uint32_t name_ptr, uint32_t version)
{
    char name[128];
    uint32_t base;
    qrx_mos_str(m, name_ptr, name, sizeof(name));
    base = qrx_mos_find_lib(m, name, version);
    if (base) {
        qrx_mos_wr16(m, base + 32, (uint16_t)(qrx_mos_rd16(m, base + 32) + 1));
    } else if ((base = qrx_mos_native_open(m, name, version)) == 0) {
        qrx_mos_log(m, "OpenLibrary(\"%s\", %u): not available in QRXMorphOS",
                    name, version);
    }
    return base;
}

static uint32_t f_openlibrary(qrx_mos_t *m)
{
    return open_lib(m, QRX_A(1), QRX_D(0));
}

static uint32_t f_oldopenlibrary(qrx_mos_t *m)
{
    return open_lib(m, QRX_A(1), 0);
}

static uint32_t f_closelibrary(qrx_mos_t *m)
{
    uint32_t base = QRX_A(1);
    if (base && qrx_mos_native_is(m, base)) {
        qrx_mos_native_close(m, base);
    } else if (base) {
        uint16_t c = qrx_mos_rd16(m, base + 32);
        if (c)
            qrx_mos_wr16(m, base + 32, (uint16_t)(c - 1));
    }
    return 0;
}

static uint32_t f_setfunction(qrx_mos_t *m)
{
    uint32_t base = QRX_A(1);
    int32_t off = (int32_t)(int16_t)QRX_A(0);
    uint32_t old = RD32(base + (uint32_t)off + 2u);
    qrx_mos_log(m, "SetFunction(0x%08x, %d) recorded; HLE calls are not redirected",
                base, (int)off);
    WR32(base + (uint32_t)off + 2u, QRX_D(0));
    return old;
}

static uint32_t f_openresource(qrx_mos_t *m)
{
    char name[64];
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    if (m->trace)
        qrx_mos_log(m, "OpenResource(\"%s\"): none", name);
    return 0;
}

/* ----------------------------------------------------------- semaphores */

/* SignalSemaphore: Node 0..13, ss_NestCount 14 (WORD), ss_WaitQueue 16,
 * ss_MultipleLink 28, ss_Owner 40, ss_QueueCount 44 (WORD). */
static uint32_t f_initsemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0);
    uint32_t i;
    for (i = 14; i < 46; i++)
        qrx_mos_wr8(m, s + i, 0);
    qrx_mos_wr8(m, s + LN_TYPE, 15); /* NT_SIGNALSEM */
    list_init(m, s + 16);
    qrx_mos_wr16(m, s + 44, 0xFFFF);
    return 0;
}

static uint32_t f_obtainsemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0), owner = RD32(s + 40);
    if (qrx_mos_rd16(m, s + 14) && owner && owner != m->process) {
        if (qrx_mos_can_block(m)) {
            m->block = QRX_MOS_BLOCK_SEM;
            m->block_arg = s;
            return 0;
        }
        qrx_mos_log(m, "ObtainSemaphore(0x%08x): held by another task, cannot wait here", s);
    }
    qrx_mos_wr16(m, s + 14, (uint16_t)(qrx_mos_rd16(m, s + 14) + 1));
    qrx_mos_wr16(m, s + 44, (uint16_t)(qrx_mos_rd16(m, s + 44) + 1));
    WR32(s + 40, m->process);
    return 0;
}

static uint32_t f_releasesemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0);
    uint16_t n = qrx_mos_rd16(m, s + 14);
    if (n) {
        qrx_mos_wr16(m, s + 14, (uint16_t)(n - 1));
        qrx_mos_wr16(m, s + 44, (uint16_t)(qrx_mos_rd16(m, s + 44) - 1));
        if (n == 1) {
            WR32(s + 40, 0);
            qrx_mos_sem_released(m, s);
        }
    }
    return 0;
}

static uint32_t f_attemptsemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0), owner = RD32(s + 40);
    if (qrx_mos_rd16(m, s + 14) && owner && owner != m->process)
        return 0;
    f_obtainsemaphore(m);
    return 1;
}

static uint32_t f_addsemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(1);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), s);
    f_initsemaphore(m);
    node_add_tail(m, m->sysbase + 532, s);
    return 0;
}

static uint32_t f_remsemaphore(qrx_mos_t *m)
{
    node_remove(m, QRX_A(1));
    return 0;
}

static uint32_t f_findsemaphore(qrx_mos_t *m)
{
    char name[256];
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    return list_find_name(m, m->sysbase + 532, name);
}

/* ---------------------------------------------------------- formatting */

struct fmt_buf {
    qrx_mos_t *m;
    uint32_t mode;     /* 0 string, 1 serial, 2 count, 3 guest PutChProc */
    uint32_t data;     /* PutChData */
    uint32_t proc;
};

static void fmt_putc(void *ctx, char c)
{
    struct fmt_buf *b = (struct fmt_buf *)ctx;
    qrx_mos_t *m = b->m;
    switch (b->mode) {
    case 0:
        qrx_mos_wr8(m, b->data, (uint8_t)c);
        b->data++;
        break;
    case 1:
        fputc(c, stderr);
        break;
    case 2:
        WR32(b->data, RD32(b->data) + 1u);
        break;
    default: {
        uint32_t regs[15] = { 0 };
        regs[0] = (uint8_t)c;
        regs[8 + 3] = b->data;
        regs[8 + 6] = m->sysbase;
        qrx_mos_call_68k(m, b->proc, regs);
        /* A 68k PutChProc conventionally advances A3 itself. */
        break;
    }
    }
}

static void emit_num(void (*putc)(void *, char), void *ctx, const char *digits,
                     int left, char pad, int width)
{
    int len = (int)strlen(digits);
    int i;
    if (!left) {
        if (pad == '0' && digits[0] == '-') {
            putc(ctx, '-');
            digits++;
            len--;
            width--;
        }
        for (i = len; i < width; i++)
            putc(ctx, pad);
    }
    for (i = 0; digits[i]; i++)
        putc(ctx, digits[i]);
    if (left)
        for (i = len; i < width; i++)
            putc(ctx, ' ');
}

uint32_t qrx_mos_rawfmt(qrx_mos_t *m, uint32_t fmt, uint32_t data,
                        void (*putc)(void *ctx, char c), void *ctx)
{
    uint32_t p = fmt;
    char c;

    if (!fmt)
        return data;
    while ((c = (char)qrx_mos_rd8(m, p++)) != 0) {
        int left = 0, width = 0, limit = -1, lng = 0;
        char pad = ' ', buf[48];
        if (c != '%') {
            putc(ctx, c);
            continue;
        }
        c = (char)qrx_mos_rd8(m, p++);
        if (c == '-') {
            left = 1;
            c = (char)qrx_mos_rd8(m, p++);
        }
        if (c == '0') {
            pad = '0';
            c = (char)qrx_mos_rd8(m, p++);
        }
        while (c >= '0' && c <= '9') {
            width = width * 10 + (c - '0');
            c = (char)qrx_mos_rd8(m, p++);
        }
        if (c == '.') {
            limit = 0;
            c = (char)qrx_mos_rd8(m, p++);
            while (c >= '0' && c <= '9') {
                limit = limit * 10 + (c - '0');
                c = (char)qrx_mos_rd8(m, p++);
            }
        }
        if (c == 'l' || c == 'L') {
            lng = 1;
            c = (char)qrx_mos_rd8(m, p++);
        }
        switch (c) {
        case 'd': case 'D': case 'u': case 'U':
        case 'x': case 'X': case 'c': case 'C': {
            uint32_t v;
            if (lng) {
                v = RD32(data);
                data += 4;
            } else {
                v = qrx_mos_rd16(m, data);
                data += 2;
                if (c == 'd' || c == 'D')
                    v = (uint32_t)(int32_t)(int16_t)v;
            }
            if (c == 'c' || c == 'C') {
                buf[0] = (char)v;
                buf[1] = 0;
            } else if (c == 'd' || c == 'D') {
                snprintf(buf, sizeof(buf), "%ld", (long)(int32_t)v);
            } else if (c == 'u' || c == 'U') {
                snprintf(buf, sizeof(buf), "%lu", (unsigned long)v);
            } else {
                snprintf(buf, sizeof(buf), c == 'x' ? "%lx" : "%lX",
                         (unsigned long)v);
            }
            emit_num(putc, ctx, buf, left, pad, width);
            break;
        }
        case 's': case 'b': {
            uint32_t s = RD32(data), len, i;
            int bstr = c == 'b';
            data += 4;
            if (bstr) {
                s <<= 2;
                len = s ? qrx_mos_rd8(m, s) : 0;
                s++;
            } else {
                len = qrx_mos_strlen(m, s);
            }
            if (limit >= 0 && (uint32_t)limit < len)
                len = (uint32_t)limit;
            if (!left)
                for (i = len; (int)i < width; i++)
                    putc(ctx, ' ');
            for (i = 0; i < len; i++)
                putc(ctx, (char)qrx_mos_rd8(m, s + i));
            if (left)
                for (i = len; (int)i < width; i++)
                    putc(ctx, ' ');
            break;
        }
        case 0:
            return data;
        default:
            putc(ctx, c);
            break;
        }
    }
    return data;
}

static uint32_t f_rawdofmt(qrx_mos_t *m)
{
    struct fmt_buf b;
    uint32_t proc = QRX_A(2), r;
    b.m = m;
    b.data = QRX_A(3);
    b.proc = proc;
    b.mode = proc <= 2u ? proc : 3u;
    r = qrx_mos_rawfmt(m, QRX_A(0), QRX_A(1), fmt_putc, &b);
    if (b.mode == 0)
        qrx_mos_wr8(m, b.data, 0);
    else if (b.mode == 3)
        fmt_putc(&b, 0);
    return r;
}

/* --------------------------------------------------------------- devices */

/* IORequest: Message 0..19, io_Device 20, io_Unit 24, io_Command 28,
 * io_Flags 30, io_Error 31; timerequest tv at 32/36. */
static uint32_t timer_base(qrx_mos_t *m)
{
    return qrx_mos_find_lib(m, "timer.device", 0);
}

static void now_tv(uint32_t *secs, uint32_t *micro, int eclock)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    /* Amiga time starts 1978-01-01: 2922 days after the Unix epoch. */
    *secs = (uint32_t)(tv.tv_sec - (eclock ? 0 : 252460800L));
    *micro = (uint32_t)tv.tv_usec;
}

static void do_io(qrx_mos_t *m, uint32_t io)
{
    uint32_t dev = RD32(io + 20);
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    qrx_mos_wr8(m, io + 31, 0);
    if (dev && dev == timer_base(m)) {
        if (cmd == 9) { /* TR_ADDREQUEST */
            uint32_t s = RD32(io + 32), us = RD32(io + 36);
            uint32_t unit = RD32(io + 24);
            if (unit == 2 || unit == 4) { /* UNIT_WAITUNTIL/WAITECLOCK */
                s = 0;
                us = 0;
            }
            if (s > 3600u)
                s = 3600u;
            {
                struct timespec ts;
                ts.tv_sec = (time_t)s + us / 1000000u;
                ts.tv_nsec = (long)(us % 1000000u) * 1000L;
                nanosleep(&ts, NULL);
            }
            return;
        }
        if (cmd == 10) { /* TR_GETSYSTIME */
            uint32_t s, us;
            now_tv(&s, &us, 0);
            WR32(io + 32, s);
            WR32(io + 36, us);
            return;
        }
        if (cmd == 11) /* TR_SETSYSTIME */
            return;
    }
    qrx_mos_wr8(m, io + 31, (uint8_t)-3); /* IOERR_NOCMD */
}

/* A device base of its own name whose requests do nothing (null_device), one per name. */
static uint32_t null_device(qrx_mos_t *m, const char *name)
{
    static struct { const qrx_mos_t *m; char name[32]; uint32_t base; } devs[8];
    unsigned i;
    for (i = 0; i < 8 && devs[i].base; i++)
        if (devs[i].m == m && !strcmp(devs[i].name, name))
            return devs[i].base;
    if (i == 8)
        return 0;
    devs[i].m = m;
    snprintf(devs[i].name, sizeof(devs[i].name), "%s", name);
    devs[i].base = qrx_mos_perm(m, 64, 4);
    qrx_mos_wr8(m, devs[i].base + 8, 3);                          /* NT_DEVICE */
    WR32(devs[i].base + 10, qrx_mos_perm_str(m, name));
    qrx_mos_wr16(m, devs[i].base + 20, 50);                       /* lib_Version */
    return devs[i].base;
}

static uint32_t f_opendevice(qrx_mos_t *m)
{
    char name[64];
    uint32_t io = QRX_A(1);
    qrx_mos_str(m, QRX_A(0), name, sizeof(name));
    if (strcmp(name, "timer.device") == 0) {
        WR32(io + 20, timer_base(m));
        WR32(io + 24, QRX_D(0));
        qrx_mos_wr8(m, io + 31, 0);
        return 0;
    }
    if (!strcmp(name, "input.device") || !strcmp(name, "keyboard.device") ||
        !strcmp(name, "gameport.device")) {
        /* input comes through IDCMP here: these open, and their requests complete at once */
        WR32(io + 20, null_device(m, name));
        WR32(io + 24, QRX_D(0));
        qrx_mos_wr8(m, io + 31, 0);
        return 0;
    }
    qrx_mos_log(m, "OpenDevice(\"%s\", %u): not available in QRXMorphOS", name,
                QRX_D(0));
    qrx_mos_wr8(m, io + 31, (uint8_t)-1);
    return (uint32_t)-1;
}

static uint32_t f_closedevice(qrx_mos_t *m)
{
    WR32(QRX_A(1) + 20, 0xFFFFFFFFu);
    return 0;
}

static uint32_t f_doio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    do_io(m, io);
    return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
}

static uint32_t f_sendio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1), port = RD32(io + 14);
    do_io(m, io);
    if (port)
        put_msg(m, port, io);
    qrx_mos_wr8(m, io + LN_TYPE, 7);
    return 0;
}

static uint32_t f_checkio(qrx_mos_t *m)
{
    return QRX_A(1);
}

static uint32_t f_waitio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    if (qrx_mos_rd8(m, io + LN_TYPE) == 7 && RD32(io + LN_SUCC) &&
        RD32(io + LN_PRED))
        node_remove(m, io);
    return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
}

static uint32_t f_abortio(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t f_createiorequest(qrx_mos_t *m)
{
    uint32_t size = QRX_D(0), io;
    if (!QRX_A(0) || size < 32)
        return 0;
    io = qrx_mos_alloc(m, size, MEMF_CLEAR);
    if (!io)
        return 0;
    qrx_mos_wr8(m, io + LN_TYPE, 7);
    WR32(io + 14, QRX_A(0));
    qrx_mos_wr16(m, io + 18, (uint16_t)size);
    return io;
}

static uint32_t f_deleteiorequest(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

/* timer.device library vectors */
static uint32_t t_addtime(qrx_mos_t *m)
{
    uint32_t d = QRX_A(0), s = QRX_A(1);
    uint32_t us = RD32(d + 4) + RD32(s + 4), sec = RD32(d) + RD32(s);
    if (us >= 1000000u) {
        us -= 1000000u;
        sec++;
    }
    WR32(d, sec);
    WR32(d + 4, us);
    return 0;
}

static uint32_t t_subtime(qrx_mos_t *m)
{
    uint32_t d = QRX_A(0), s = QRX_A(1);
    int32_t us = (int32_t)RD32(d + 4) - (int32_t)RD32(s + 4);
    uint32_t sec = RD32(d) - RD32(s);
    if (us < 0) {
        us += 1000000;
        sec--;
    }
    WR32(d, sec);
    WR32(d + 4, (uint32_t)us);
    return 0;
}

static uint32_t t_cmptime(qrx_mos_t *m)
{
    uint32_t a = QRX_A(0), b = QRX_A(1);
    uint32_t as = RD32(a), bs = RD32(b), au = RD32(a + 4), bu = RD32(b + 4);
    /* returns 1 if b > a?  RKM: -1 if dest > src, 1 if dest < src */
    if (as == bs && au == bu)
        return 0;
    if (as > bs || (as == bs && au > bu))
        return (uint32_t)-1;
    return 1;
}

static uint32_t t_readeclock(qrx_mos_t *m)
{
    struct timeval tv;
    uint64_t ticks;
    gettimeofday(&tv, NULL);
    ticks = (uint64_t)tv.tv_sec * 709379u + (uint64_t)tv.tv_usec * 709379u / 1000000u;
    WR32(QRX_A(0), (uint32_t)(ticks >> 32));
    WR32(QRX_A(0) + 4, (uint32_t)ticks);
    return 709379u;
}

static uint32_t t_getsystime(qrx_mos_t *m)
{
    uint32_t s, us;
    now_tv(&s, &us, 0);
    WR32(QRX_A(0), s);
    WR32(QRX_A(0) + 4, us);
    return 0;
}

/* ------------------------------------------------------------ misc */

static uint32_t f_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t f_cacheclear(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t f_cachecontrol(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t f_getcc(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* MorphOS NewGetSystemAttrsA(Data A0, DataSize D0, Type D1, Tags A1). */
static uint32_t f_newgetsystemattrs(qrx_mos_t *m)
{
    if (m->trace)
        qrx_mos_log(m, "NewGetSystemAttrsA type %u size %u: unknown", QRX_D(1),
                    QRX_D(0));
    return 0;
}

static uint32_t f_findresident(qrx_mos_t *m)
{
    char name[64];
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    if (m->trace)
        qrx_mos_log(m, "FindResident(\"%s\"): no ROM modules", name);
    return 0;
}

static const qrx_mos_func_t exec_funcs[] = {
    { -96, "FindResident", f_findresident, 0 },
    { -120, "Disable", f_nop, 0 },
    { -126, "Enable", f_nop, 0 },
    { -132, "Forbid", f_forbid, 0 },
    { -138, "Permit", f_permit, 0 },
    { -198, "AllocMem", f_allocmem, 0 },
    { -210, "FreeMem", f_freemem, 0 },
    { -216, "AvailMem", f_availmem, 0 },
    { -234, "Insert", f_insert, 0 },
    { -240, "AddHead", f_addhead, 0 },
    { -246, "AddTail", f_addtail, 0 },
    { -252, "Remove", f_remove, 0 },
    { -258, "RemHead", f_remhead, 0 },
    { -264, "RemTail", f_remtail, 0 },
    { -270, "Enqueue", f_enqueue, 0 },
    { -276, "FindName", f_findname, 0 },
    { -282, "AddTask", f_addtask, 0 },
    { -288, "RemTask", f_remtask, 0 },
    { -294, "FindTask", f_findtask, 0 },
    { -300, "SetTaskPri", f_settaskpri, 0 },
    { -306, "SetSignal", f_setsignal, 0 },
    { -312, "SetExcept", f_setexcept, 0 },
    { -318, "Wait", f_wait, 0 },
    { -324, "Signal", f_signal, 0 },
    { -330, "AllocSignal", f_allocsignal, 0 },
    { -336, "FreeSignal", f_freesignal, 0 },
    { -354, "AddPort", f_addport, 0 },
    { -360, "RemPort", f_remport, 0 },
    { -366, "PutMsg", f_putmsg, 0 },
    { -372, "GetMsg", f_getmsg, 0 },
    { -378, "ReplyMsg", f_replymsg, 0 },
    { -384, "WaitPort", f_waitport, 0 },
    { -390, "FindPort", f_findport, 0 },
    { -408, "OldOpenLibrary", f_oldopenlibrary, 0 },
    { -414, "CloseLibrary", f_closelibrary, 0 },
    { -420, "SetFunction", f_setfunction, 0 },
    { -444, "OpenDevice", f_opendevice, 0 },
    { -450, "CloseDevice", f_closedevice, 0 },
    { -456, "DoIO", f_doio, 0 },
    { -462, "SendIO", f_sendio, 0 },
    { -468, "CheckIO", f_checkio, 0 },
    { -474, "WaitIO", f_waitio, 0 },
    { -480, "AbortIO", f_abortio, 0 },
    { -498, "OpenResource", f_openresource, 0 },
    { -522, "RawDoFmt", f_rawdofmt, 0 },
    { -528, "GetCC", f_getcc, 0 },
    { -534, "TypeOfMem", f_typeofmem, 0 },
    { -552, "OpenLibrary", f_openlibrary, 0 },
    { -558, "InitSemaphore", f_initsemaphore, 0 },
    { -564, "ObtainSemaphore", f_obtainsemaphore, 0 },
    { -570, "ReleaseSemaphore", f_releasesemaphore, 0 },
    { -576, "AttemptSemaphore", f_attemptsemaphore, 0 },
    { -594, "FindSemaphore", f_findsemaphore, 0 },
    { -600, "AddSemaphore", f_addsemaphore, 0 },
    { -606, "RemSemaphore", f_remsemaphore, 0 },
    { -624, "CopyMem", f_copymem, 0 },
    { -630, "CopyMemQuick", f_copymem, 0 },
    { -636, "CacheClearU", f_cacheclear, 0 },
    { -642, "CacheClearE", f_cacheclear, 0 },
    { -648, "CacheControl", f_cachecontrol, 0 },
    { -654, "CreateIORequest", f_createiorequest, 0 },
    { -660, "DeleteIORequest", f_deleteiorequest, 0 },
    { -666, "CreateMsgPort", f_createmsgport, 0 },
    { -672, "DeleteMsgPort", f_deletemsgport, 0 },
    { -678, "ObtainSemaphoreShared", f_obtainsemaphore, 0 },
    { -684, "AllocVec", f_allocvec, 0 },
    { -690, "FreeVec", f_freevec, 0 },
    { -696, "CreatePool", f_createpool, 0 },
    { -702, "DeletePool", f_deletepool, 0 },
    { -708, "AllocPooled", f_allocpooled, 0 },
    { -714, "FreePooled", f_freepooled, 0 },
    { -720, "AttemptSemaphoreShared", f_attemptsemaphore, 0 },
    { -762, "CachePreDMA", f_nop, 0 },
    { -768, "CachePostDMA", f_nop, 0 },
    { -906, "NewGetSystemAttrsA", f_newgetsystemattrs, 0 },
};

const qrx_mos_libdef_t qrx_mos_exec_lib = {
    "exec.library", 51, 60, 1024, exec_funcs,
    sizeof(exec_funcs) / sizeof(exec_funcs[0])
};

static const qrx_mos_func_t timer_funcs[] = {
    { -42, "AddTime", t_addtime, 0 },
    { -48, "SubTime", t_subtime, 0 },
    { -54, "CmpTime", t_cmptime, 0 },
    { -60, "ReadEClock", t_readeclock, 0 },
    { -66, "GetSysTime", t_getsystime, 0 },
};

const qrx_mos_libdef_t qrx_mos_timer_dev = {
    "timer.device", 50, 1, 64, timer_funcs,
    sizeof(timer_funcs) / sizeof(timer_funcs[0])
};
