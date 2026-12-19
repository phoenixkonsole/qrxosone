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
#ifdef __AROS__
#include <proto/exec.h>
#include <proto/input.h>
#include <devices/input.h>
#endif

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
    if (m->trace)
        qrx_mos_log(m, "FindName(%08x, \"%s\")", QRX_A(0), name);
    return list_find_name(m, QRX_A(0), name);
}

/* --------------------------------------------------------------- memory */

/* AllocMem(0) and AllocVec(0) give NULL, as exec does on MorphOS and AmigaOS 3.x: programs grow
 * arrays from a capacity of 0 and take NULL as "start with a real size" (LumiGram_MOS cleared
 * 280 bytes into a 0-byte block and so into the objects after it). AmigaOS 4 programs (QRXOS4,
 * m->ext_magic) count on a valid pointer instead (LumiGram_OS4), so they keep getting one. */
#define ZERO_IS_NULL(m) (QRX_D(0) == 0 && !(m)->ext_magic)
static uint32_t f_allocmem(qrx_mos_t *m)
{
    uint32_t r = ZERO_IS_NULL(m) ? 0 : qrx_mos_alloc(m, QRX_D(0), QRX_D(1));
    if (!r && m->trace)
        qrx_mos_log(m, "AllocMem(%u) failed", QRX_D(0));
    return r;
}

/* AllocAbs(D0 size, A1 location) */
static uint32_t f_allocabs(qrx_mos_t *m)
{
    return qrx_mos_alloc_abs(m, QRX_A(1), QRX_D(0));
}

static uint32_t f_freemem(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

/* Allocate(A0 MemHeader, D0 size) and Deallocate(A0 MemHeader, A1 block, D0 size): exec's
 * first-fit allocator on a memory region the program manages itself (libnix' and the bebbo
 * gcc C library's malloc keep their pools this way). MemHeader: mh_First 16, mh_Lower 20,
 * mh_Upper 24, mh_Free 28; MemChunk: mc_Next 0, mc_Bytes 4; sizes in 8-byte units. */
#define MH_FIRST 16u
#define MH_FREE 28u
static uint32_t f_allocate(qrx_mos_t *m)
{
    uint32_t mh = QRX_A(0), size = (QRX_D(0) + 7u) & ~7u, prev, mc, guard = 0;
    if (!mh || !size || size > RD32(mh + MH_FREE))
        return 0;
    prev = mh + MH_FIRST;
    while ((mc = RD32(prev)) != 0 && guard++ < 1000000u) {
        uint32_t bytes = RD32(mc + 4);
        if (bytes >= size) {
            if (bytes == size) {
                WR32(prev, RD32(mc));
            } else {
                uint32_t rest = mc + size;
                WR32(rest, RD32(mc));
                WR32(rest + 4, bytes - size);
                WR32(prev, rest);
            }
            WR32(mh + MH_FREE, RD32(mh + MH_FREE) - size);
            return mc;
        }
        prev = mc;
    }
    return 0;
}

static uint32_t f_deallocate(qrx_mos_t *m)
{
    uint32_t mh = QRX_A(0), blk = QRX_A(1) & ~7u, size, prev, next, guard = 0;
    size = ((QRX_A(1) - blk) + QRX_D(0) + 7u) & ~7u;
    if (!mh || !QRX_A(1) || !size)
        return 0;
    prev = mh + MH_FIRST;           /* the chunk list is sorted by address */
    while ((next = RD32(prev)) != 0 && next < blk && guard++ < 1000000u)
        prev = next;
    /* merge with the following chunk */
    if (next && blk + size == next) {
        size += RD32(next + 4);
        next = RD32(next);
    }
    WR32(blk, next);
    WR32(blk + 4, size);
    /* and with the one before (prev is a chunk unless it is the header's mh_First) */
    if (prev != mh + MH_FIRST && prev + RD32(prev + 4) == blk) {
        WR32(prev, next);
        WR32(prev + 4, RD32(prev + 4) + size);
    } else {
        WR32(prev, blk);
    }
    WR32(mh + MH_FREE, RD32(mh + MH_FREE) + ((QRX_D(0) + 7u) & ~7u));
    return 0;
}

/* AllocEntry(A0 MemList): a new MemList with every ml_ME entry allocated (meu_Reqs -> meu_Addr);
 * on failure the failing requirements with bit 31 set. MemList: ml_NumEntries 14, ml_ME 16,
 * 8 bytes each (meu_Reqs/meu_Addr, me_Length). FreeEntry(A0) frees them. */
static uint32_t f_allocentry(qrx_mos_t *m)
{
    uint32_t ml = QRX_A(0), n = qrx_mos_rd16(m, ml + 14), i, nl;
    nl = qrx_mos_alloc(m, 16u + 8u * n, 1u << 16);
    if (!nl)
        return 0x80000000u;
    qrx_mos_wr16(m, nl + 14, (uint16_t)n);
    for (i = 0; i < n; i++) {
        uint32_t reqs = RD32(ml + 16 + 8 * i), len = RD32(ml + 20 + 8 * i), a = 0;
        if (len && !(a = qrx_mos_alloc(m, len, reqs))) {
            uint32_t k;
            for (k = 0; k < i; k++)
                if (RD32(nl + 16 + 8 * k))
                    qrx_mos_dealloc(m, RD32(nl + 16 + 8 * k));
            qrx_mos_dealloc(m, nl);
            return reqs | 0x80000000u;
        }
        WR32(nl + 16 + 8 * i, a);
        WR32(nl + 20 + 8 * i, len);
    }
    return nl;
}

static uint32_t f_freeentry(qrx_mos_t *m)
{
    uint32_t ml = QRX_A(0), n, i;
    if (!ml)
        return 0;
    n = qrx_mos_rd16(m, ml + 14);
    for (i = 0; i < n; i++)
        if (RD32(ml + 16 + 8 * i))
            qrx_mos_dealloc(m, RD32(ml + 16 + 8 * i));
    qrx_mos_dealloc(m, ml);
    return 0;
}

static uint32_t f_allocvec(qrx_mos_t *m)
{
    return ZERO_IS_NULL(m) ? 0 : qrx_mos_alloc(m, QRX_D(0), QRX_D(1));
}

/* AllocVecAligned(size r4, flags r5, align r6), AllocMemAligned likewise: SystemV */
static uint32_t f_allocvecaligned(qrx_mos_t *m)
{
    return qrx_mos_alloc_aligned(m, QRX_R(4), QRX_R(5), QRX_R(6));
}

static uint32_t f_freevec(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

/* MorphOS task-pooled memory (AllocTaskPooled/AllocVecTaskPooled d0 = size, the Free calls a1):
 * freed with the task on MorphOS; here plain allocations, the program's memory ends with it */
static uint32_t f_alloctaskpooled(qrx_mos_t *m)
{
    return QRX_D(0) ? qrx_mos_alloc(m, QRX_D(0), 0) : 0;
}

static uint32_t f_availmem(qrx_mos_t *m)
{
    uint32_t flags = QRX_D(1), total, largest = 0, v;
    if (flags & MEMF_TOTAL)
        v = m->heap_hi - m->heap_lo;
    else {
        total = qrx_mos_heap_avail(m, &largest);
        v = (flags & MEMF_LARGEST) ? (largest > 16 ? largest - 16 : 0) : total;
    }
    /* QRXOS3: an Amiga has at most 2 MB of chip memory, and its programs count on it (the
     * Scorpion Engine stops with "More than 16MB Chipram detected"); the memory itself is all
     * one, and AllocMem(MEMF_CHIP) still gets any size */
    if (m->cpu68 && (flags & 2u) && v > 0x200000u)
        v = (flags & MEMF_TOTAL) ? 0x200000u : 0x1F0000u;
    return v;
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
        qrx_mos_copy(m->mem + dst, m->mem + src, n);
    return 0;
}

/* Pools: as exec's struct Pool they start with two empty MinLists (puddles, large blocks), which
 * programs walk themselves (Tachyon looks for NT_MEMORY puddles); after them [24] magic, [28] first
 * block, [32] flags, [36] puddle size. */
#define POOL_M 24u
#define POOL_FIRST 28u
#define POOL_FLAGS 32u
#define POOL_PUDDLE 36u
/* a guest pool (CreatePool), also for the MUI bridge's hooks */
uint32_t qrx_mos_pool_new(qrx_mos_t *m, uint32_t flags, uint32_t puddle)
{
    uint32_t p = qrx_mos_alloc(m, 40, MEMF_CLEAR), l;
    if (!p)
        return 0;
    for (l = p; l <= p + 12u; l += 12u) {       /* NewList: head -> tail, tail 0, tailpred -> head */
        WR32(l, l + 4u);
        WR32(l + 4u, 0);
        WR32(l + 8u, l);
    }
    WR32(p + POOL_M, POOL_MAGIC);
    WR32(p + POOL_FLAGS, flags);
    WR32(p + POOL_PUDDLE, puddle);
    return p;
}

static uint32_t f_createpool(qrx_mos_t *m)
{
    return qrx_mos_pool_new(m, QRX_D(0), QRX_D(1));
}

/* A pooled block has its own 16 bytes in front: [-16] the heap block it lives
 * in, [-12] its pool, [-8] previous and [-4] next block of the pool.  The
 * doubly linked list makes FreePooled O(1) (Gecko frees hundreds of thousands
 * of pooled blocks; walking a singly linked list stalled BlueFox for minutes). */
static uint32_t pool_alloc(qrx_mos_t *m, uint32_t pool, uint32_t size, uint32_t align)
{
    uint32_t raw, b, head, pad = align > 16u ? align : 16u;
    if (RD32(pool + POOL_M) != POOL_MAGIC) {
        qrx_mos_log(m, "AllocPooled: 0x%08x is no pool (0x%08x)", pool, RD32(pool + POOL_M));
        return 0;
    }
    if (size > 0xF0000000u - pad)
        return 0;
    raw = pad > 16u ? qrx_mos_alloc_aligned(m, size + pad, RD32(pool + POOL_FLAGS), pad)
                    : qrx_mos_alloc(m, size + pad, RD32(pool + POOL_FLAGS));
    if (!raw) {
        qrx_mos_log(m, "AllocPooled(%u): out of guest memory", size);
        return 0;
    }
    b = raw + pad;
    head = RD32(pool + POOL_FIRST);
    WR32(b - 16, raw);
    WR32(b - 12, pool);
    WR32(b - 8, 0);
    WR32(b - 4, head);
    if (head)
        WR32(head - 8, b);
    WR32(pool + POOL_FIRST, b);
    return b;
}

static void pool_free(qrx_mos_t *m, uint32_t pool, uint32_t block)
{
    uint32_t prev, next;
    if (!block || block < 16u || RD32(pool + POOL_M) != POOL_MAGIC || RD32(block - 12) != pool)
        return;
    prev = RD32(block - 8);
    next = RD32(block - 4);
    if (prev)
        WR32(prev - 4, next);
    else
        WR32(pool + POOL_FIRST, next);
    if (next)
        WR32(next - 8, prev);
    WR32(block - 12, 0);                        /* (a second FreePooled finds no pool) */
    qrx_mos_dealloc(m, RD32(block - 16));
}

static uint32_t f_deletepool(qrx_mos_t *m)
{
    uint32_t pool = QRX_A(0), cur;
    if (!pool || RD32(pool + POOL_M) != POOL_MAGIC)
        return 0;
    cur = RD32(pool + POOL_FIRST);
    while (cur) {
        uint32_t next = RD32(cur - 4);
        qrx_mos_dealloc(m, RD32(cur - 16));
        cur = next;
    }
    WR32(pool + POOL_M, 0);
    qrx_mos_dealloc(m, pool);
    return 0;
}

static uint32_t f_allocpooled(qrx_mos_t *m)
{
    return pool_alloc(m, QRX_A(0), QRX_D(0), 0);
}

/* AllocPooledAligned(pool r4, size r5, align r6, offset r7): SysV; the
 * block start + offset is aligned (offset is 0 in practice) */
static uint32_t f_allocpooledaligned(qrx_mos_t *m)
{
    uint32_t align = QRX_R(6), off = QRX_R(7), b;
    if (align & (align - 1u))
        return 0;
    if (!off || align <= 16u)
        return pool_alloc(m, QRX_R(4), QRX_R(5), align);
    /* with an offset: align the block for size + align and step into it */
    b = pool_alloc(m, QRX_R(4), QRX_R(5) + align, align);
    qrx_mos_log(m, "AllocPooledAligned with offset %u: not freeable by FreePooled", off);
    return b ? b + ((align - (off % align)) % align) : 0;
}

static uint32_t f_freepooled(qrx_mos_t *m)
{
    pool_free(m, QRX_A(0), QRX_A(1));
    return 0;
}

/* AllocVecPooled(pool A0, size D0) and FreeVecPooled(pool A0, memory A1): a pooled block
 * already knows its pool and size (codesets.library 6.22 for MorphOS allocates with them) */
static uint32_t f_allocvecpooled(qrx_mos_t *m)
{
    return pool_alloc(m, QRX_A(0), QRX_D(0), 0);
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
    if (m->trace)
        qrx_mos_log(m, "FindTask(\"%s\"): no such task", name);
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

/* Nothing else can run: sleep until the next timer request is due (or a
 * window event), then reply it.  0 when there is nothing to wait for. */
static int sleep_for_timer(qrx_mos_t *m)
{
    uint64_t next = qrx_mos_timers(m), now;
    if (!next)
        return 0;
    now = qrx_mos_now_ms();
    if (next > now) {
        struct timespec ts;
        uint64_t d = next - now;
        if (d > 50u && m->depth == 0 && qrx_mos_gui_active(m))
            d = 50u;   /* keep the windows going */
        ts.tv_sec = (time_t)(d / 1000u);
        ts.tv_nsec = (long)(d % 1000u) * 1000000L;
        nanosleep(&ts, NULL);
        if (m->gui)
            qrx_mos_gui_pump(m);
    }
    if (m->idle_pump)
        m->idle_pump(m);
    qrx_mos_timers(m);
    return 1;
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
    /* inside a call into the program (a dispatcher): the other tasks run meanwhile */
    if (qrx_mos_nested_wait(m, mask)) {
        got = m->sig_recvd & mask;
        m->sig_recvd &= ~got;
        sync_signals(m);
        return got;
    }
    /* The only task: its timer requests, windows (and CTRL-C) can still wake it. */
    /* (a timer that is already due is replied inside sleep_for_timer even
     * when it then reports none left: look at the signals every time) */
    while (!m->exited) {
        int more = sleep_for_timer(m);
        got = m->sig_recvd & mask;
        if (got) {
            m->sig_recvd &= ~got;
            sync_signals(m);
            return got;
        }
        if (!more)
            break;
    }
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "Wait(%08x) of task %d: the windows' wait (depth %d, ntasks %d)", mask, m->cur,
                    (int)m->depth, (int)m->ntasks);
    /* (also inside a call into the program: a dispatcher that runs its own input loop, as
     * InstallerLG's window class does, else waits for nothing) */
    while (qrx_mos_gui_active(m) && !m->exited) {
        qrx_mos_gui_wait(m);
        got = m->sig_recvd & mask;
        if (got) {
            m->sig_recvd &= ~got;
            sync_signals(m);
            return got;
        }
    }
    while (m->idle_pump && !m->exited) {      /* a front end's input (QRXOS4 headless) */
        struct timespec ts = { 0, 20000000L };
        m->idle_pump(m);
        got = m->sig_recvd & mask;
        if (got) {
            m->sig_recvd &= ~got;
            sync_signals(m);
            return got;
        }
        nanosleep(&ts, NULL);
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
    int32_t want = (int8_t)QRX_D(0);    /* BYTE signalNum: 68k programs pass -1 as 0x000000FF */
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
    int32_t s = (int8_t)QRX_D(0);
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
    if (m->hb_put && m->hb_put(m, QRX_A(0), QRX_A(1)))
        return 0;
    /* a stand-in for a port of another QRXOS3/QRXMorphOS process: the bridge carries it */
    if (qrx_mos_dos_packet(m, QRX_A(0), QRX_A(1)))
        return 0;
    if (!qrx_mos_bridge_put(m, QRX_A(0), QRX_A(1)))
        put_msg(m, QRX_A(0), QRX_A(1));
    return 0;
}

void qrx_mos_put_msg(qrx_mos_t *m, uint32_t port, uint32_t msg)
{
    put_msg(m, port, msg);
}

uint32_t qrx_mos_get_msg(qrx_mos_t *m, uint32_t port)
{
    return list_rem_head(m, port + 20);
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

void qrx_mos_reply_msg(qrx_mos_t *m, uint32_t msg)
{
    uint32_t port = RD32(msg + 14);
    if (port) {
        put_msg(m, port, msg);
        qrx_mos_wr8(m, msg + LN_TYPE, 7); /* NT_REPLYMSG */
    } else {
        qrx_mos_wr8(m, msg + LN_TYPE, 6);
    }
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
    {
        /* inside a call into the program (a dispatcher): the other tasks run meanwhile */
        uint32_t bit = 1u << (qrx_mos_rd8(m, port + 15) & 31u);
        while (!m->exited && m->ntasks > 1) {
            m->sig_recvd &= ~bit;
            sync_signals(m);
            if (!qrx_mos_nested_wait(m, bit))
                break;
            head = RD32(port + 20);
            if (head && RD32(head + LN_SUCC))
                return head;
        }
        head = RD32(port + 20);
        if (head && RD32(head + LN_SUCC))
            return head;
    }
    while (!m->exited) {
        int more = sleep_for_timer(m);
        head = RD32(port + 20);
        if (head && RD32(head + LN_SUCC))
            return head;
        if (!more)
            break;
    }
    /* (also inside a call into the program: a dispatcher that runs its own input loop, as
     * InstallerLG's window class does, else waits for nothing) */
    while (qrx_mos_gui_active(m) && !m->exited) {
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
    qrx_mos_bridge_export(m, port);     /* (on AROS: for the other QRXOS3/QRXMorphOS programs too) */
    return 0;
}

static uint32_t f_remport(qrx_mos_t *m)
{
    qrx_mos_bridge_unexport(m, QRX_A(1));
    node_remove(m, QRX_A(1));
    return 0;
}

static uint32_t f_findport(qrx_mos_t *m)
{
    char name[256];
    uint32_t p;
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    p = list_find_name(m, m->sysbase + 392, name);
    return p ? p : qrx_mos_bridge_find(m, name);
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
    } else if ((base = qrx_mos_native_open(m, name, version)) == 0
#ifdef __AROS__
               && (base = qrx_mos_mui_mcc_open(m, name, version)) == 0
#endif
               ) {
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

/* TaggedOpenLibrary(D0 tag): exec's private opener of the ROM libraries by number (Kickstart 3.x;
 * CopyMemAIO's BenchCM and the system's own tools use it) */
static uint32_t f_taggedopenlibrary(qrx_mos_t *m)
{
    static const char *const names[] = { 0, "graphics.library", "layers.library", "intuition.library",
        "dos.library", "icon.library", "expansion.library", "utility.library", "keymap.library",
        "gadtools.library", "workbench.library" };
    uint32_t tag = QRX_D(0), g, r;
    size_t n;
    if (tag == 0 || tag >= sizeof(names) / sizeof(names[0]))
        return 0;
    n = strlen(names[tag]) + 1;
    g = qrx_mos_alloc(m, (uint32_t)n, 0);
    if (!g)
        return 0;
    memcpy(m->mem + g, names[tag], n);
    r = open_lib(m, g, 0);
    qrx_mos_dealloc(m, g);
    return r;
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
    uint32_t r;
    size_t n;
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    n = strlen(name);
    /* the resources the HLE has (ciaa/ciab.resource) are libraries of that name */
    r = n > 9 && !strcmp(name + n - 9, ".resource") ? qrx_mos_find_lib(m, name, 0) : 0;
    if (m->trace)
        qrx_mos_log(m, "OpenResource(\"%s\"): %s", name, r ? "found" : "none");
    return r;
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

/* QRX_MOS_SEMDEBUG=<hex address>: every Obtain/Release of that semaphore (fast calls are off then) */
static void sem_debug(qrx_mos_t *m, const char *what, uint32_t s)
{
    static int on = -1;
    static uint32_t addr;
    if (on < 0) {
        const char *e = getenv("QRX_MOS_SEMDEBUG");
        addr = e ? (uint32_t)strtoul(e, NULL, 16) : 0;
        on = addr != 0;
    }
    if (on && s == addr)
        qrx_mos_log(m, "%s(0x%08x) by task %d (0x%08x) at depth %u, lr %08x: nest %u, owner 0x%08x", what, s,
                    m->cur, m->process, (unsigned)m->depth, m->ppc.cpu.lr, qrx_mos_rd16(m, s + 14), RD32(s + 40));
}

/* As exec: an exclusive holder is ss_Owner with ss_NestCount its nesting; shared holders leave
 * ss_Owner NULL and ss_NestCount counts them, so two readers never wait for each other (DOpus 5's
 * lister and its main task each hold the list lock shared while they message one another) */
static int sem_taken(qrx_mos_t *m, uint32_t s, int shared)
{
    uint32_t owner = RD32(s + 40);
    if (!qrx_mos_rd16(m, s + 14) || owner == m->process)
        return 0;
    return !(shared && !owner);
}

static int sem_free(qrx_mos_t *m, void *arg)
{
    uint32_t s = (uint32_t)(uintptr_t)arg;
    return qrx_mos_rd16(m, s + 14) == 0;
}

static int sem_free_shared(qrx_mos_t *m, void *arg)
{
    uint32_t s = (uint32_t)(uintptr_t)arg;
    return qrx_mos_rd16(m, s + 14) == 0 || RD32(s + 40) == 0;
}

static uint32_t sem_obtain(qrx_mos_t *m, int shared)
{
    uint32_t s = QRX_A(0), owner = RD32(s + 40);
    sem_debug(m, shared ? "ObtainSemaphoreShared" : "ObtainSemaphore", s);
    if (sem_taken(m, s, shared)) {
        if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
            qrx_mos_log(m, "ObtainSemaphore%s(0x%08x): nest %u, owner 0x%08x, this task 0x%08x",
                        shared ? "Shared" : "", s, qrx_mos_rd16(m, s + 14), owner, m->process);
        if (qrx_mos_can_block(m)) {
            m->block = QRX_MOS_BLOCK_SEM;
            m->block_arg = s;
            return 0;
        }
        /* inside a call into the program (a dispatcher): the other tasks run until it is free */
        if (!qrx_mos_nested_until(m, shared ? sem_free_shared : sem_free, (void *)(uintptr_t)s, 0))
            qrx_mos_log(m, "ObtainSemaphore(0x%08x): held by another task, cannot wait here", s);
    }
    owner = RD32(s + 40);
    if (!shared || qrx_mos_rd16(m, s + 14) == 0 || owner)
        /* exclusive, or shared by the exclusive holder itself (nests in its hold) */
        owner = (shared && qrx_mos_rd16(m, s + 14) == 0) ? 0 : m->process;
    qrx_mos_wr16(m, s + 14, (uint16_t)(qrx_mos_rd16(m, s + 14) + 1));
    qrx_mos_wr16(m, s + 44, (uint16_t)(qrx_mos_rd16(m, s + 44) + 1));
    WR32(s + 40, owner);
    return 0;
}

static uint32_t f_obtainsemaphore(qrx_mos_t *m)
{
    return sem_obtain(m, 0);
}

static uint32_t f_obtainsemaphoreshared(qrx_mos_t *m)
{
    return sem_obtain(m, 1);
}

static uint32_t f_releasesemaphore(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0);
    uint16_t n = qrx_mos_rd16(m, s + 14);
    sem_debug(m, "ReleaseSemaphore", s);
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
    if (sem_taken(m, QRX_A(0), 0))
        return 0;
    sem_obtain(m, 0);
    return 1;
}

static uint32_t f_attemptsemaphoreshared(qrx_mos_t *m)
{
    if (sem_taken(m, QRX_A(0), 1))
        return 0;
    sem_obtain(m, 1);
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
        m->call68_a3 = b->data;
        qrx_mos_call_68k(m, b->proc, regs);
        /* A 68k PutChProc may advance A3 itself (move.b d0,(a3)+): the next call gets that A3,
         * as with AmigaOS' RawDoFmt */
        if (m->cpu68_run)
            b->data = m->call68_a3;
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

/* RawPutChar(D0): the debug output (kprintf) of MorphOS programs. Quiet unless QRX_MOS_KPRINTF
 * is set, then to stderr (Amigram writes its whole start log here). */
static uint32_t f_rawputchar(qrx_mos_t *m)
{
    static int on = -1;
    if (on < 0)
        on = getenv("QRX_MOS_KPRINTF") != NULL;
    if (on && (QRX_D(0) & 0xFFu))
        fputc((int)(QRX_D(0) & 0xFFu), stderr);
    return 0;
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

/* NewRawDoFmt / VNewRawDoFmt (SysV, V50): like RawDoFmt, but the arguments
 * are the PowerPC SysV varargs (32-bit integers by default, "ll" 64-bit)
 * and PutChProc is a SysV function: data = proc(data, char). */
struct sysv_args {
    qrx_mos_t *m;
    uint32_t gpr;       /* next of the 8 argument registers (r3 = 0) */
    uint32_t regs;      /* guest save area of r3..r10, or 0: live registers */
    uint32_t overflow;  /* the stack words after the registers */
};

static uint32_t va_word(struct sysv_args *a)
{
    uint32_t v;
    if (a->gpr < 8u) {
        v = a->regs ? qrx_mos_rd32(a->m, a->regs + a->gpr * 4u)
                    : a->m->ppc.cpu.gpr[3 + a->gpr];
        a->gpr++;
        return v;
    }
    v = qrx_mos_rd32(a->m, a->overflow);
    a->overflow += 4u;
    return v;
}

static uint64_t va_dword(struct sysv_args *a)
{
    uint32_t hi, lo;
    if (a->gpr < 8u) {
        a->gpr += a->gpr & 1u;         /* an odd/even register pair (r3:r4, r5:r6...) */
        if (a->gpr < 7u) {
            hi = va_word(a);
            lo = va_word(a);
            return ((uint64_t)hi << 32) | lo;
        }
        a->gpr = 8u;
    }
    a->overflow = (a->overflow + 7u) & ~7u;
    hi = va_word(a);
    lo = va_word(a);
    return ((uint64_t)hi << 32) | lo;
}

static void newfmt_putc(void *ctx, char c)
{
    struct fmt_buf *b = (struct fmt_buf *)ctx;
    if (b->mode == 3) {
        uint32_t args[2];
        args[0] = b->data;
        args[1] = (uint8_t)c;
        b->data = qrx_mos_call_ppc(b->m, b->proc, args, 2);
        return;
    }
    fmt_putc(ctx, c);
}

static void newrawdofmt(qrx_mos_t *m, uint32_t fmt, struct sysv_args *a, struct fmt_buf *b)
{
    uint32_t p = fmt;
    char c;
    while (fmt && (c = (char)qrx_mos_rd8(m, p++)) != 0) {
        int left = 0, width = 0, limit = -1, size = 0, plus = 0, alt = 0;
        char pad = ' ', buf[64];
        if (c != '%') {
            newfmt_putc(b, c);
            continue;
        }
        c = (char)qrx_mos_rd8(m, p++);
        for (;; c = (char)qrx_mos_rd8(m, p++)) {
            if (c == '-') left = 1;
            else if (c == '0') pad = '0';
            else if (c == '+') plus = 1;
            else if (c == '#') alt = 1;
            else if (c != ' ') break;
        }
        if (c == '*') {
            width = (int)va_word(a);
            c = (char)qrx_mos_rd8(m, p++);
        }
        while (c >= '0' && c <= '9') {
            width = width * 10 + (c - '0');
            c = (char)qrx_mos_rd8(m, p++);
        }
        if (c == '.') {
            limit = 0;
            c = (char)qrx_mos_rd8(m, p++);
            if (c == '*') {
                limit = (int)va_word(a);
                c = (char)qrx_mos_rd8(m, p++);
            }
            while (c >= '0' && c <= '9') {
                limit = limit * 10 + (c - '0');
                c = (char)qrx_mos_rd8(m, p++);
            }
        }
        while (c == 'l' || c == 'L' || c == 'h' || c == 'q' || c == 'z' || c == 't' || c == 'j') {
            if (c == 'h')
                size = -1;
            else if (c == 'q' || c == 'j' || (c == 'l' && size == 1) || c == 'L')
                size = 2;
            else if (c == 'l')
                size = 1;
            c = (char)qrx_mos_rd8(m, p++);
        }
        switch (c) {
        case 'd': case 'D': case 'i': case 'u': case 'U':
        case 'x': case 'X': case 'o': case 'p': case 'P': {
            uint64_t v = size == 2 ? va_dword(a) : va_word(a);
            int sgn = c == 'd' || c == 'D' || c == 'i';
            if (size == -1)
                v = sgn ? (uint64_t)(int64_t)(int16_t)v : (v & 0xFFFFu);
            else if (size != 2 && sgn)
                v = (uint64_t)(int64_t)(int32_t)v;
            if (sgn)
                snprintf(buf, sizeof(buf), plus ? "%+lld" : "%lld", (long long)v);
            else if (c == 'u' || c == 'U')
                snprintf(buf, sizeof(buf), "%llu", (unsigned long long)v);
            else if (c == 'o')
                snprintf(buf, sizeof(buf), "%llo", (unsigned long long)v);
            else if (c == 'p' || c == 'P')
                snprintf(buf, sizeof(buf), "%08llx", (unsigned long long)v);
            else
                snprintf(buf, sizeof(buf), c == 'x' ? (alt ? "0x%llx" : "%llx")
                                                    : (alt ? "0X%llX" : "%llX"),
                         (unsigned long long)v);
            emit_num(newfmt_putc, b, buf, left, pad, width);
            break;
        }
        case 'c': case 'C':
            buf[0] = (char)va_word(a);
            buf[1] = 0;
            emit_num(newfmt_putc, b, buf, left, ' ', width);
            break;
        case 's': case 'b': {
            uint32_t sp = va_word(a), len, i;
            if (c == 'b') {
                sp <<= 2;
                len = sp ? qrx_mos_rd8(m, sp) : 0;
                sp++;
            } else {
                len = sp ? qrx_mos_strlen(m, sp) : 0;
            }
            if (limit >= 0 && (uint32_t)limit < len)
                len = (uint32_t)limit;
            if (!left)
                for (i = len; (int)i < width; i++)
                    newfmt_putc(b, ' ');
            for (i = 0; i < len; i++)
                newfmt_putc(b, (char)qrx_mos_rd8(m, sp + i));
            if (left)
                for (i = len; (int)i < width; i++)
                    newfmt_putc(b, ' ');
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            /* floating point goes in the FPRs; formatted as 0 */
            emit_num(newfmt_putc, b, "0", left, pad, width);
            break;
        case 0:
            p--;
            break;
        default:
            newfmt_putc(b, c);
            break;
        }
    }
    newfmt_putc(b, 0);   /* PutChProc gets the NUL too; the string ends with it */
}

static uint32_t newrawdofmt_call(qrx_mos_t *m, struct sysv_args *a)
{
    struct fmt_buf b;
    uint32_t proc = QRX_R(5);
    b.m = m;
    b.data = QRX_R(6);
    b.proc = proc;
    b.mode = proc <= 2u ? proc : 3u;
    newrawdofmt(m, QRX_R(4), a, &b);
    return b.data;
}

/* NewRawDoFmt(base r3, fmt r4, proc r5, data r6, ...) */
static uint32_t f_newrawdofmt(qrx_mos_t *m)
{
    struct sysv_args a;
    a.m = m;
    a.gpr = 4;                         /* r7 */
    a.regs = 0;
    a.overflow = m->ppc.cpu.gpr[1] + 8u;
    return newrawdofmt_call(m, &a);
}

/* VNewRawDoFmt(base r3, fmt r4, proc r5, data r6, va_list r7): the SysV
 * va_list is { u8 gpr, u8 fpr, u16, overflow_arg_area, reg_save_area } */
static uint32_t f_vnewrawdofmt(qrx_mos_t *m)
{
    struct sysv_args a;
    uint32_t va = QRX_R(7);
    a.m = m;
    a.gpr = qrx_mos_rd8(m, va);
    a.overflow = qrx_mos_rd32(m, va + 4);
    a.regs = qrx_mos_rd32(m, va + 8);
    return newrawdofmt_call(m, &a);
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

/* Pending timer requests (SendIO of TR_ADDREQUEST): replied when due by
 * qrx_mos_timers(), which the scheduler calls. */
#define MAX_TIMERS 256
static struct { qrx_mos_t *m; uint32_t io; uint64_t due; } timers[MAX_TIMERS];
static int timers_top;           /* the slots in use lie below this (the scheduler asks often) */

#define ECLOCK_HZ 709379u

/* now on the E-clock (ReadEClock) */
static uint64_t eclock_now(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * ECLOCK_HZ + (uint64_t)tv.tv_usec * ECLOCK_HZ / 1000000u;
}

/* when a TR_ADDREQUEST is due, in host milliseconds.  Units (devices/timer.h):
 * 0 UNIT_MICROHZ, 1 UNIT_VBLANK: a timeval from now; 2 UNIT_ECLOCK: E-clock
 * ticks from now; 3 UNIT_WAITUNTIL: a system time; 4 UNIT_WAITECLOCK: an
 * E-clock value (both absolute). */
unsigned long qrx_mos_timer_units[8], qrx_mos_timer_long, qrx_mos_timer_task[32];   /* (--heartbeat) */

static uint64_t timer_due_(qrx_mos_t *m, uint32_t io);
static uint64_t timer_due(qrx_mos_t *m, uint32_t io)
{
    uint64_t due = timer_due_(m, io);
    qrx_mos_timer_units[RD32(io + 24) & 7u]++;
    qrx_mos_timer_task[m->cur & 31]++;
    if (due > qrx_mos_now_ms() + 10000u)
        qrx_mos_timer_long++;
    if (qrx_mos_env_on("QRX_MOS_TIMERLOG")) {   /* debugging: every timer request, by task */
        char name[48] = "";
        uint32_t t = m->tasks[m->cur].process;
        if (t && RD32(t + LN_NAME))
            qrx_mos_str(m, RD32(t + LN_NAME), name, sizeof(name));
        qrx_mos_log(m, "timer: task %u \"%s\" unit %u: %u s %u us, due in %lld ms", m->cur, name,
                    RD32(io + 24), RD32(io + 32), RD32(io + 36), (long long)(due - qrx_mos_now_ms()));
    }
    return due;
}

static uint64_t timer_due_(qrx_mos_t *m, uint32_t io)
{
    uint32_t s = RD32(io + 32), us = RD32(io + 36), unit = RD32(io + 24);
    uint64_t now = qrx_mos_now_ms(), d;
    if (unit == 3) {
        uint32_t ns, nus;
        int64_t diff;
        now_tv(&ns, &nus, 0);
        diff = ((int64_t)s - (int64_t)ns) * 1000 + ((int64_t)us - (int64_t)nus) / 1000;
        if (diff > 3600 * 1000 * 24)
            diff = 3600 * 1000 * 24;
        return diff > 0 ? now + (uint64_t)diff : now;
    }
    if (unit == 2 || unit == 4) {
        uint64_t ticks = ((uint64_t)s << 32) | us, cur;
        if (unit == 4) {
            cur = eclock_now();
            ticks = ticks > cur ? ticks - cur : 0;
        }
        d = ticks * 1000u / ECLOCK_HZ;
    } else if (unit == 5 || unit == 6) {
        /* MorphOS UNIT_CPUCLOCK / UNIT_WAITCPUCLOCK: ticks of the time base (NewGetSystemAttrs
         * TBCLOCKFREQUENCY and UPTIMETICKS); MorphUAE waits 33000000 ticks, a second */
        uint64_t ticks = ((uint64_t)s << 32) | us, cur;
        if (unit == 6) {
            cur = qrx_ppc_host_tb();
            ticks = ticks > cur ? ticks - cur : 0;
        }
        d = ticks * 1000u / QRX_PPC_TB_HZ;
    } else {
        d = (uint64_t)s * 1000u + us / 1000u;
    }
    if (d > 3600u * 1000u * 24u)
        d = 3600u * 1000u * 24u;
    return now + d;
}

void qrx_mos_reply_io(qrx_mos_t *m, uint32_t io)
{
    uint32_t port = RD32(io + 14);
    if (port)
        put_msg(m, port, io);
    qrx_mos_wr8(m, io + LN_TYPE, 7);   /* NT_REPLYMSG */
}

uint64_t qrx_mos_timers(qrx_mos_t *m)
{
    uint64_t now, next = qrx_mos_ahi_pump(m), br = qrx_mos_bridge_pump(m), rg = qrx_mos_reggae_pump(m);
    int i;
    if (br && (!next || br < next))
        next = br;
    if (rg && (!next || rg < next))
        next = rg;
    if (m->mui) {   /* a MUI timer input handler (Amplitude's play cursor): due wakes the program */
        int64_t ms = qrx_mos_mui_timer_ms(m);
        if (ms == 0)
            qrx_mos_mui_timer_wake(m);
        else if (ms > 0 && (!next || qrx_mos_now_ms() + (uint64_t)ms < next))
            next = qrx_mos_now_ms() + (uint64_t)ms;
    }
    while (timers_top > 0 && !timers[timers_top - 1].io)
        timers_top--;
    if (!timers_top)
        return next;                /* (no clock read: the scheduler calls this a lot) */
    now = qrx_mos_now_ms();
    for (i = 0; i < timers_top; i++) {
        if (timers[i].m != m || !timers[i].io)
            continue;
        if (timers[i].due <= now) {
            uint32_t io = timers[i].io;
            timers[i].io = 0;
            timers[i].m = NULL;
            qrx_mos_reply_io(m, io);
        } else if (!next || timers[i].due < next) {
            next = timers[i].due;
        }
    }
    return next;
}

/* --heartbeat: the timer requests in flight */
void qrx_mos_dump_timers(qrx_mos_t *m)
{
    uint64_t now = qrx_mos_now_ms();
    int i;
    for (i = 0; i < timers_top; i++)
        if (timers[i].m == m && timers[i].io) {
            uint32_t port = RD32(timers[i].io + 14);
            fprintf(stderr, "[timer] io 0x%08x port 0x%08x task 0x%08x sigbit %u due in %lld ms\n", timers[i].io, port,
                    port ? RD32(port + 16) : 0, port ? qrx_mos_rd8(m, port + 15) : 0,
                    (long long)(timers[i].due - now));
        }
}

static int timer_pending(qrx_mos_t *m, uint32_t io)
{
    int i;
    for (i = 0; i < timers_top; i++)
        if (timers[i].m == m && timers[i].io == io)
            return i;
    return -1;
}

/* requests replied later: timer.device's TR_ADDREQUEST (ahi.device: qrx_mos_ahi.c) */
static int is_timer_add(qrx_mos_t *m, uint32_t io)
{
    uint32_t dev = RD32(io + 20);
    return dev && dev == timer_base(m) && qrx_mos_rd16(m, io + 28) == 9;
}

static uint32_t null_device_find(qrx_mos_t *m, const char *name);

static void do_io(qrx_mos_t *m, uint32_t io)
{
    uint32_t dev = RD32(io + 20);
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    qrx_mos_wr8(m, io + 31, 0);
    if (dev && dev == timer_base(m)) {
        if (cmd == 9) { /* TR_ADDREQUEST, synchronous (DoIO with one task) */
            uint64_t due = timer_due(m, io), now = qrx_mos_now_ms();
            if (due > now) {
                struct timespec ts;
                uint64_t d = due - now;
                ts.tv_sec = (time_t)(d / 1000u);
                ts.tv_nsec = (long)(d % 1000u) * 1000000L;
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
        if (cmd == 12) { /* TR_READENTROPY (AmigaOS 4): io_Length random bytes to io_Data (PuTTY's seed) */
            static uint64_t x;
            uint32_t s, us, len = RD32(io + 36), dst = RD32(io + 40), i;
            now_tv(&s, &us, 0);
            x ^= ((uint64_t)s << 20) ^ us ^ ((uint64_t)io << 32) ^ 0x9E3779B97F4A7C15ull;
            for (i = 0; i < len && dst && qrx_mos_valid(m, dst + i, 1); i++) {
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                qrx_mos_wr8(m, dst + i, (uint8_t)(x >> 24));
            }
            WR32(io + 32, i);
            return;
        }
    }
    if (dev && dev == null_device_find(m, "input.device") && qrx_mos_inputdev_io(m, io))
        return;
    if (dev && dev == null_device_find(m, "clipboard.device") && qrx_mos_clipdev_io(m, io))
        return;
    if (dev && dev == null_device_find(m, "audio.device") && cmd >= 0x20 && cmd <= 0x23) {
        /* ADCMD_ALLOCATE: the first choice of ioa_Data's channel masks (Atari800-RTG takes all
         * four, then writes Paula itself); ADCMD_FREE, SETPREC, LOCK: done */
        if (cmd == 0x20) {
            uint32_t data = RD32(io + 34), len = RD32(io + 38);
            WR32(io + 24, data && len ? (qrx_mos_rd8(m, data) & 0x0Fu) : 0x0Fu);
            qrx_mos_wr16(m, io + 32, 1);         /* ioa_AllocKey */
        }
        return;
    }
    qrx_mos_wr8(m, io + 31, (uint8_t)-3); /* IOERR_NOCMD */
}

/* A device base of its own name whose requests do nothing (null_device), one per name. */
static struct { const qrx_mos_t *m; char name[32]; uint32_t base; } null_devs[16];

static uint32_t null_device_find(qrx_mos_t *m, const char *name)
{
    unsigned i;
    for (i = 0; i < 16 && null_devs[i].base; i++)
        if (null_devs[i].m == m && !strcmp(null_devs[i].name, name))
            return null_devs[i].base;
    return 0;
}

static uint32_t null_device(qrx_mos_t *m, const char *name)
{
#define devs null_devs
    unsigned i;
    for (i = 0; i < 16 && devs[i].base; i++)
        if (devs[i].m == m && !strcmp(devs[i].name, name))
            return devs[i].base;
    if (i == 16)
        return 0;
    devs[i].m = m;
    snprintf(devs[i].name, sizeof(devs[i].name), "%s", name);
    {
        /* eight vectors (Open .. AbortIO) that return 0, then the base; it is in DeviceList
         * (RedPillEditor walks that list for keyboard.device and does not stop at its end) */
        uint32_t blk = qrx_mos_perm(m, 48 + 64, 4), b = blk + 48, k, list, pred, ahi;
        if (!blk)
            return 0;
        for (k = 0; k < 8; k++) {
            WR32(blk + 6 * k, 0x70004E75u);                       /* moveq #0,d0; rts */
            qrx_mos_wr16(m, blk + 6 * k + 4, 0x4E71);
        }
        /* BeginIO and AbortIO, which 68k programs call through the base (GLQuake's audio.device
         * requests): ahi.device's vectors, i.e. SendIO's and AbortIO's */
        ahi = qrx_mos_find_lib(m, "ahi.device", 0);
        if (ahi)
            for (k = 30; k <= 36; k += 6) {
                qrx_mos_wr16(m, b - k, qrx_mos_rd16(m, ahi - k));
                WR32(b - k + 2, RD32(ahi - k + 2));
            }
        /* input.device's PeekQualifier (-42): the host's qualifiers (Resonance plays a key of
         * its piano only while the left mouse button is down) */
        if (!strcmp(name, "input.device")) {
            uint32_t in = qrx_mos_find_lib(m, "qrx-input.hle", 0);
            if (in) {
                qrx_mos_wr16(m, b - 42, qrx_mos_rd16(m, in - 42));
                WR32(b - 42 + 2, RD32(in - 42 + 2));
            }
        }
        devs[i].base = b;
        qrx_mos_wr8(m, b + 8, 3);                                 /* NT_DEVICE */
        WR32(b + 10, qrx_mos_perm_str(m, name));
        qrx_mos_wr16(m, b + 16, 48);                              /* lib_NegSize */
        qrx_mos_wr16(m, b + 18, 64);                              /* lib_PosSize */
        qrx_mos_wr16(m, b + 20, 50);                              /* lib_Version */
        list = m->sysbase + 350;                                  /* AddTail(DeviceList) */
        pred = RD32(list + 8);
        WR32(b, list + 4);
        WR32(b + 4, pred);
        WR32(pred, b);
        WR32(list + 8, b);
    }
    return devs[i].base;
#undef devs
}

/* the input devices are in DeviceList from the start (as on AmigaOS, where they are resident) */
void qrx_mos_input_devices(qrx_mos_t *m)
{
    null_device(m, "input.device");
    null_device(m, "keyboard.device");
    null_device(m, "gameport.device");
}

/* ahi.device's base: the library of that name, or (where the program's
 * library table has none, as in QRXOS4) a device base of its own name */
static uint32_t ahi_null;

static uint32_t ahi_base(qrx_mos_t *m)
{
    uint32_t b = qrx_mos_find_lib(m, "ahi.device", 0);
    if (!b) {
        if (!ahi_null)
            ahi_null = null_device(m, "ahi.device");
        b = ahi_null;
    }
    return b;
}

static int is_ahi(qrx_mos_t *m, uint32_t io)
{
    uint32_t dev = RD32(io + 20);
    return dev && (dev == qrx_mos_find_lib(m, "ahi.device", 0) || (ahi_null && dev == ahi_null));
}

static uint32_t f_opendevice(qrx_mos_t *m)
{
    char name[64];
    uint32_t io = QRX_A(1);
    qrx_mos_str(m, QRX_A(0), name, sizeof(name));
    if (!strcmp(name, "ahi.device") || !strcmp(name, "devs:ahi.device") || !strcmp(name, "DEVS:ahi.device")) {
        /* the device interface (units 0-3) plays; AHI_NO_UNIT (255, the library
         * interface) opens, but its functions have no sound */
        if ((QRX_D(0) > 3u && QRX_D(0) != 255u) || !ahi_base(m)) {
            qrx_mos_log(m, "OpenDevice(\"ahi.device\", %u): no such unit", QRX_D(0));
            qrx_mos_wr8(m, io + 31, (uint8_t)-1);
            return (uint32_t)-1;
        }
        WR32(io + 20, ahi_base(m));
        WR32(io + 24, QRX_D(0));
        qrx_mos_log(m, "OpenDevice(\"ahi.device\", %u)%s", QRX_D(0),
                    qrx_mos_ahi_board() ? ": the board's audio ring" : ": silent (no board)");
        qrx_mos_wr8(m, io + 31, 0);
        if (qrx_mos_env_on("QRX_AHI_DEBUG")) {   /* what the program does next with the device */
            m->trace_task = m->cur;
            m->trace_left = 400;
        }
        return 0;
    }
    if (strcmp(name, "timer.device") == 0) {
        WR32(io + 20, timer_base(m));
        WR32(io + 24, QRX_D(0));
        qrx_mos_wr8(m, io + 31, 0);
        return 0;
    }
    if (!strcmp(name, "input.device") || !strcmp(name, "keyboard.device") ||
        !strcmp(name, "gameport.device") || !strcmp(name, "serial.device") ||
        !strcmp(name, "parallel.device") || !strcmp(name, "audio.device") ||
        !strcmp(name, "clipboard.device") || !strcmp(name, "devs:clipboard.device")) {
        /* audio.device: the channels asked for are granted (ioa_Data's first choice in io_Unit);
         * players then write Paula's registers themselves (QRXOS3's chip area) */
        if (!strcmp(name, "audio.device")) {
            uint32_t data = RD32(io + 34), len = RD32(io + 38);
            WR32(io + 20, null_device(m, name));
            WR32(io + 24, data && len ? qrx_mos_rd8(m, data) : 0x0Fu);
            qrx_mos_wr16(m, io + 32, 1);                       /* ioa_AllocKey */
            qrx_mos_wr8(m, io + 31, 0);
            return 0;
        }
        /* input comes through IDCMP here: these open, and their requests complete at once (no
         * serial or parallel port either: Jake and Peppy only opens one for its debug output) */
        WR32(io + 20, null_device(m, strncmp(name, "devs:", 5) ? name : name + 5));
        WR32(io + 24, QRX_D(0));
        qrx_mos_wr8(m, io + 31, 0);
        return 0;
    }
    {
        /* a device that is a library of the HLE (QRXOS3's console.device for RawKeyConvert) */
        uint32_t base = qrx_mos_find_lib(m, name, 0);
        size_t nl = strlen(name);
        if (base && nl > 7 && !strcmp(name + nl - 7, ".device")) {
            WR32(io + 20, base);
            WR32(io + 24, QRX_D(0));
            qrx_mos_wr8(m, io + 31, 0);
            return 0;
        }
    }
    qrx_mos_log(m, "OpenDevice(\"%s\", %u): not available in QRXMorphOS", name,
                QRX_D(0));
    qrx_mos_wr8(m, io + 31, (uint8_t)-1);
    return (uint32_t)-1;
}

static uint32_t f_closedevice(qrx_mos_t *m)
{
    if (is_ahi(m, QRX_A(1)))
        qrx_mos_ahi_close(m, QRX_A(1));
    WR32(QRX_A(1) + 20, 0xFFFFFFFFu);
    return 0;
}

/* DoIO of a sound: the requests that wait in DoIO (it runs again when woken) */
static struct { qrx_mos_t *m; uint32_t io; } ahi_doio[16];

static uint32_t ahi_doio_call(qrx_mos_t *m, uint32_t io)
{
    unsigned i, free_i = 16;
    for (i = 0; i < 16; i++) {
        if (ahi_doio[i].m == m && ahi_doio[i].io == io)
            break;
        if (!ahi_doio[i].io && free_i == 16)
            free_i = i;
    }
    if (i == 16) {                              /* the first call */
        if (!qrx_mos_ahi_begin(m, io))
            return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
        if (!qrx_mos_can_block(m) || free_i == 16) {
            while (qrx_mos_ahi_pending(m, io)) {    /* (no other task: wait right here) */
                struct timespec ts = { 0, 5000000L };
                nanosleep(&ts, NULL);
                qrx_mos_ahi_pump(m);
            }
        } else {
            ahi_doio[free_i].m = m;
            ahi_doio[free_i].io = io;
            i = free_i;
        }
    }
    if (i < 16 && qrx_mos_ahi_pending(m, io)) {
        uint32_t port = RD32(io + 14);
        m->block = QRX_MOS_BLOCK_SIGNALS;
        m->block_arg = port ? 1u << (qrx_mos_rd8(m, port + 15) & 31u) : 0;
        if (m->sig_recvd & m->block_arg) {      /* (used up, as in WaitIO) */
            m->sig_recvd &= ~m->block_arg;
            sync_signals(m);
        }
        m->block_until = qrx_mos_now_ms() + 5u;
        return 0;
    }
    if (i < 16) {
        ahi_doio[i].m = NULL;
        ahi_doio[i].io = 0;
    }
    if (qrx_mos_rd8(m, io + LN_TYPE) == 7 && RD32(io + LN_SUCC) && RD32(io + LN_PRED))
        node_remove(m, io);                     /* (the reply, off the port) */
    return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
}

static uint32_t f_doio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    if (is_ahi(m, io))
        return ahi_doio_call(m, io);
    if (is_timer_add(m, io) && qrx_mos_can_block(m)) {
        /* the other tasks run meanwhile; the call returns 0 when woken */
        qrx_mos_wr8(m, io + 31, 0);
        m->block = QRX_MOS_BLOCK_SLEEP;
        m->block_until = timer_due(m, io);
        return 0;
    }
    do_io(m, io);
    return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
}

static int is_audio(qrx_mos_t *m, uint32_t io)
{
    uint32_t dev = RD32(io + 20);
    return dev && dev == null_device_find(m, "audio.device");
}

static uint32_t f_sendio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    if (is_ahi(m, io)) {
        qrx_mos_wr8(m, io + 30, qrx_mos_rd8(m, io + 30) & ~1u);     /* not IOF_QUICK */
        if (!qrx_mos_ahi_begin(m, io))
            qrx_mos_reply_io(m, io);
        return 0;
    }
    if (is_timer_add(m, io)) {
        int i;
        for (i = 0; i < MAX_TIMERS; i++)
            if (!timers[i].io)
                break;
        if (i < MAX_TIMERS) {
            qrx_mos_wr8(m, io + 31, 0);
            qrx_mos_wr8(m, io + LN_TYPE, 5);   /* NT_MESSAGE: in progress */
            timers[i].m = m;
            timers[i].io = io;
            if (i >= timers_top)
                timers_top = i + 1;
            timers[i].due = timer_due(m, io);
            if (m->trace)
                qrx_mos_log(m, "SendIO TR_ADDREQUEST unit %u: %u s %u us, due in %lld ms", RD32(io + 24),
                            RD32(io + 32), RD32(io + 36), (long long)(timers[i].due - qrx_mos_now_ms()));
            return 0;
        }
    }
    if (m->audio_io && is_audio(m, io)) {
        qrx_mos_wr8(m, io + 31, 0);
        if (m->audio_io(m, io, 0)) {
            qrx_mos_wr8(m, io + 30, qrx_mos_rd8(m, io + 30) & ~1u);     /* not IOF_QUICK */
            qrx_mos_wr8(m, io + LN_TYPE, 5);   /* NT_MESSAGE: in progress (a looping sample) */
            return 0;
        }
        qrx_mos_reply_io(m, io);
        return 0;
    }
    do_io(m, io);
    qrx_mos_reply_io(m, io);
    return 0;
}

static uint32_t f_checkio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    qrx_mos_timers(m);
    if (is_ahi(m, io))
        return qrx_mos_ahi_pending(m, io) ? 0 : io;
    if (m->audio_io && is_audio(m, io))     /* (a looping sample stays in progress) */
        return m->audio_io(m, io, 2) || qrx_mos_rd8(m, io + LN_TYPE) == 5 ? 0 : io;
    return timer_pending(m, io) >= 0 ? 0 : io;
}

static uint32_t f_waitio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    if (is_ahi(m, io) && qrx_mos_ahi_pending(m, io)) {
        if (qrx_mos_can_block(m)) {
            uint32_t port = RD32(io + 14);
            m->block = QRX_MOS_BLOCK_SIGNALS;
            m->block_arg = port ? 1u << (qrx_mos_rd8(m, port + 15) & 31u) : 0;
            /* the port's signal is used up, as with the timer below: one left over from an earlier
             * reply woke the task at once, again and again (Mupen64Plus' SDL audio thread and the
             * emulator took turns after every few hundred instructions) */
            if (m->sig_recvd & m->block_arg) {
                m->sig_recvd &= ~m->block_arg;
                sync_signals(m);
            }
            m->block_until = qrx_mos_now_ms() + 5u;
            return 0;
        }
        while (qrx_mos_ahi_pending(m, io)) {
            struct timespec ts = { 0, 5000000L };
            nanosleep(&ts, NULL);
            qrx_mos_ahi_pump(m);
        }
    }
    int i = timer_pending(m, io);
    if (m->audio_io && is_audio(m, io)) {
        if (m->audio_io(m, io, 2)) {
            /* a sample that plays for its time: the reply comes then (qrx_os3_audio.c's queue) */
            if (qrx_mos_can_block(m)) {
                uint32_t port = RD32(io + 14);
                m->block = QRX_MOS_BLOCK_SIGNALS;
                m->block_arg = port ? 1u << (qrx_mos_rd8(m, port + 15) & 31u) : 0;
                if (m->sig_recvd & m->block_arg) {
                    m->sig_recvd &= ~m->block_arg;
                    sync_signals(m);
                }
                m->block_until = qrx_mos_now_ms() + 2u;
                return 0;
            }
            while (m->audio_io(m, io, 2)) {
                struct timespec ts = { 0, 2000000L };
                nanosleep(&ts, NULL);
            }
        } else if (qrx_mos_rd8(m, io + LN_TYPE) == 5) {
            /* a looping sample never ends by itself: stopped (WaitIO would wait for ever) */
            m->audio_io(m, io, 1);
            qrx_mos_wr8(m, io + 31, (uint8_t)-2);   /* IOERR_ABORTED */
            qrx_mos_reply_io(m, io);
        }
        if (qrx_mos_rd8(m, io + LN_TYPE) == 7 && RD32(io + LN_SUCC) && RD32(io + LN_PRED))
            node_remove(m, io);                 /* (the reply, off the port) */
        return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
    }
    if (i >= 0) {
        if (qrx_mos_can_block(m)) {
            /* wait for the reply's signal (or the time it is due); the call
             * then runs again and takes the reply off the port */
            uint32_t port = RD32(io + 14);
            m->block = QRX_MOS_BLOCK_SIGNALS;
            m->block_arg = port ? 1u << (qrx_mos_rd8(m, port + 15) & 31u) : 0;
            /* like Wait(): the signal is used up, or a reply of another request on the same
             * port (still set) would wake the task over and over */
            if (m->sig_recvd & m->block_arg) {
                m->sig_recvd &= ~m->block_arg;
                sync_signals(m);
            }
            m->block_until = timers[i].due;
            return 0;
        }
        {
            uint64_t now = qrx_mos_now_ms();
            if (timers[i].due > now) {
                struct timespec ts;
                uint64_t d = timers[i].due - now;
                ts.tv_sec = (time_t)(d / 1000u);
                ts.tv_nsec = (long)(d % 1000u) * 1000000L;
                nanosleep(&ts, NULL);
            }
            qrx_mos_timers(m);
        }
    }
    if (qrx_mos_rd8(m, io + LN_TYPE) == 7 && RD32(io + LN_SUCC) &&
        RD32(io + LN_PRED))
        node_remove(m, io);
    return (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, io + 31);
}

static uint32_t f_abortio(qrx_mos_t *m)
{
    uint32_t io = QRX_A(1);
    if (is_ahi(m, io)) {
        qrx_mos_ahi_abort(m, io);
        return 0;
    }
    int i = timer_pending(m, io);
    if (m->audio_io && is_audio(m, io)) {
        m->audio_io(m, io, 1);
        if (qrx_mos_rd8(m, io + LN_TYPE) == 5) {
            qrx_mos_wr8(m, io + 31, (uint8_t)-2);   /* IOERR_ABORTED */
            qrx_mos_reply_io(m, io);
        }
        return 0;
    }
    if (i >= 0) {
        timers[i].io = 0;
        timers[i].m = NULL;
        qrx_mos_wr8(m, io + 31, (uint8_t)-2);   /* IOERR_ABORTED */
        qrx_mos_reply_io(m, io);
    }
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
    uint64_t ticks = eclock_now();
    WR32(QRX_A(0), (uint32_t)(ticks >> 32));
    WR32(QRX_A(0) + 4, (uint32_t)ticks);
    return ECLOCK_HZ;
}

static uint32_t t_getsystime(qrx_mos_t *m)
{
    uint32_t s, us;
    now_tv(&s, &us, 0);
    WR32(QRX_A(0), s);
    WR32(QRX_A(0) + 4, us);
    return 0;
}

/* GetUpTime(dest): the time since the machine started (MorphOS, AROS); A0 as the stubs set it,
 * r4 when a program jumps to the vector itself */
uint32_t qrx_mos_t_getuptime(qrx_mos_t *m)
{
    struct timespec ts;
    uint32_t d = QRX_A(0);
    if (!qrx_mos_valid(m, d, 8))
        d = m->ppc.cpu.gpr[4];
    if (!qrx_mos_valid(m, d, 8))
        return 0;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    WR32(d, (uint32_t)ts.tv_sec);
    WR32(d + 4, (uint32_t)(ts.tv_nsec / 1000));
    return 0;
}

/* ------------------------------------------------------------ misc */

static uint32_t f_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* a program that wrote PPC code (a loader, a JIT) clears the caches:
 * CacheClearU everything, CacheClearE(address A0, length D0, caches D1)
 * that range (length ~0: everything) */
/* StackSwap(A0 struct StackSwapStruct { stk_Lower, stk_Upper, stk_Pointer }): the PowerPC stack is
 * r1; the task's tc_SPLower/tc_SPUpper (58/62) and r1 change places with the structure's three, so
 * the next StackSwap with it goes back (Aveterna's startup runs on a stack of its own) */
static uint32_t f_stackswap(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0), task = m->process;
    uint32_t lo, hi, sp;
    if (!s || !qrx_mos_valid(m, s, 12))
        return 0;
    lo = qrx_mos_rd32(m, s);
    hi = qrx_mos_rd32(m, s + 4);
    sp = qrx_mos_rd32(m, s + 8);
    if (task && qrx_mos_valid(m, task + 58, 8)) {
        qrx_mos_wr32(m, s, qrx_mos_rd32(m, task + 58));
        qrx_mos_wr32(m, s + 4, qrx_mos_rd32(m, task + 62));
        qrx_mos_wr32(m, task + 58, lo);
        qrx_mos_wr32(m, task + 62, hi);
    }
    qrx_mos_wr32(m, s + 8, m->ppc.cpu.gpr[1]);
    m->ppc.cpu.gpr[1] = sp;
    return 0;
}

static uint32_t f_cacheclearu(qrx_mos_t *m)
{
    qrx_mos_jit_flush(m);
    return 0;
}

static uint32_t f_cacheclear(qrx_mos_t *m)
{
    if (QRX_D(0) == 0xFFFFFFFFu)
        qrx_mos_jit_flush(m);
    else
        qrx_mos_jit_invalidate(m, QRX_A(0), QRX_D(0));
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
    uint32_t data = QRX_A(0), size = QRX_D(0);
    uint64_t v;
    switch (QRX_D(1)) {
    case 0x0: {   /* SYSTEM: a string */
        static const char sys[] = "MorphOS (QRXMorphOS)";
        uint32_t n = (uint32_t)sizeof(sys);
        if (!data || !size)
            return 0;
        if (n > size)
            n = size;
        qrx_mos_put(m, data, sys, n);
        qrx_mos_wr8(m, data + n - 1, 0);
        return n;
    }
    case 0x1: v = 0; break;                     /* MACHINE: unknown */
    case 0x2: v = 0x000C; break;                /* CPUVERSION: 7400 (G4) */
    case 0x3: v = 0x0209; break;
    case 0x4: v = 1000000000u; break;           /* CPUCLOCK */
    case 0x5: v = 133000000u; break;            /* BUSCLOCK */
    case 0x10: case 0x13: v = 32768; break;     /* L1 sizes */
    case 0x11: case 0x14: v = 1024; break;
    case 0x12: case 0x15: case 0x22: case 0x25: v = 32; break;   /* line sizes */
    case 0x20: case 0x23: v = 1048576; break;   /* L2 */
    case 0x21: case 0x24: v = 32768; break;
    case 0x50: v = 1; break;                    /* FPU */
    case 0x51: case 0x52: case 0x53: case 0x63: v = 0; break;   /* no AltiVec etc. */
    case 0x60: v = 32; break;                   /* RESERVATIONSIZE */
    case 0x61: v = QRX_PPC_TB_HZ; break;
    case 0x100: v = 4096; break;                /* PAGESIZE */
    case 0x101: v = 1; break;                   /* CPUCOUNT */
    case 0x200: v = QRX_PPC_TB_HZ; break;       /* TBCLOCKFREQUENCY */
    case 0x201: v = qrx_ppc_host_tb(); break;   /* UPTIMETICKS */
    case 0x217: v = QRX_MOS_EH_SIZE; break;     /* EMULHANDLESIZE */
    default:
        if (m->trace)
            qrx_mos_log(m, "NewGetSystemAttrsA type 0x%x size %u: unknown", QRX_D(1), size);
        return 0;
    }
    if (!data)
        return 0;
    if (size >= 8) {
        WR32(data, (uint32_t)(v >> 32));
        WR32(data + 4, (uint32_t)v);
    } else if (size >= 4) {
        WR32(data, (uint32_t)v);
    } else if (size == 2) {
        qrx_mos_wr16(m, data, (uint16_t)v);
    } else if (size == 1) {
        qrx_mos_wr8(m, data, (uint8_t)v);
    }
    return 1;
}

/* MorphOS NewGetTaskAttrsA(Task A0, Data A1, DataSize D0, Type D1, Tags A2):
 * the attributes programs ask for (stack size and bounds, name, signals) */
static uint32_t f_newgettaskattrs(qrx_mos_t *m)
{
    uint32_t task = QRX_A(0) ? QRX_A(0) : m->tasks[m->cur].process, data = QRX_A(1), v;
    uint32_t lo = RD32(task + 58), hi = RD32(task + 62);
    if (!data)
        return 0;
    switch (QRX_D(1)) {
    case 0x1: v = RD32(task + 10); break;                 /* NAME */
    case 0x2: v = (uint32_t)(int32_t)(int8_t)qrx_mos_rd8(m, task + 9); break;   /* PRI */
    case 0x3: v = qrx_mos_rd8(m, task + 8); break;        /* TYPE */
    case 0x4: v = 2; break;                               /* STATE: running */
    case 0x6: v = m->sig_alloc; break;
    case 0x7: v = m->tasks[m->cur].sig_wait; break;
    case 0x8: v = m->sig_recvd; break;
    case 0xE: case 0xF: v = hi - lo; break;               /* STACKSIZE(_M68K) */
    case 0x10: case 0x11: v = hi - m->ppc.cpu.gpr[1]; break;   /* USEDSTACKSIZE */
    case 0x26: case 0x28: v = lo; break;                  /* SPLOWER */
    case 0x27: case 0x29: v = hi; break;                  /* SPUPPER */
    case 0x2B: v = RD32(task + 88); break;                /* USERDATA: tc_UserData */
    case 0x14: {                                          /* TASKMSGPORT: the task's own port */
        int k = qrx_mos_task_index(m, task);
        if (k < 0)
            return 0;
        if (!m->tasks[k].msgport) {
            if (k != m->cur)       /* its signal is allocated by the task itself */
                return 0;
            uint32_t d0 = QRX_D(0);
            m->tasks[k].msgport = f_createmsgport(m);
            qrx_mos_setreg(m, QRX_MOS_EH_D(0), d0);
        }
        v = m->tasks[k].msgport;
        if (!v)
            return 0;
        break;
    }
    case 0x2D: {                                          /* EMULHANDLE */
        int k = qrx_mos_task_index(m, task);
        v = k >= 0 ? m->tasks[k].emul : m->emul;
        break;
    }
    case 0x33: {                                          /* PID: task index + 1 */
        int k = qrx_mos_task_index(m, task);
        v = (uint32_t)(k >= 0 ? k : 0) + 1u;
        break;
    }
    default:
        if (m->trace)
            qrx_mos_log(m, "NewGetTaskAttrsA type 0x%x: unknown", QRX_D(1));
        return 0;
    }
    if (QRX_D(0) >= 4)
        WR32(data, v);
    else if (QRX_D(0) == 2)
        qrx_mos_wr16(m, data, (uint16_t)v);
    else if (QRX_D(0) == 1)
        qrx_mos_wr8(m, data, (uint8_t)v);
    return 1;
}

/* MorphOS NewPPCStackSwap(StackSwapStruct A0, function A1, PPCStackSwapArgs A2):
 * the function runs on the new stack with args[0..7] in r3..r10; when it
 * returns, QRX_MOS_SVC_STACKRET goes back.  Done in the guest itself, not as
 * a nested call, so the task can still be switched while it runs. */
static uint32_t f_newppcstackswap(qrx_mos_t *m)
{
    uint32_t sss = QRX_A(0), func = QRX_A(1), args = QRX_A(2), task = m->tasks[m->cur].process;
    uint32_t sp, f, i;
    if (!sss || !func)
        return 0;
    sp = RD32(sss + 8);
    if (!sp || sp <= RD32(sss) || sp > RD32(sss + 4))
        sp = RD32(sss + 4);      /* stk_Pointer unset: the top of the new stack */
    if (m->trace)
        qrx_mos_log(m, "NewPPCStackSwap: stack %08x..%08x sp %08x, function %08x",
                    RD32(sss), RD32(sss + 4), RD32(sss + 8), func);
    /* 256 bytes of room above the first frame: code may store into its
     * caller's frame (argument save area) */
    f = (sp - 256u) & ~15u;
    qrx_mos_wr32(m, f, 0);                         /* back chain */
    qrx_mos_wr32(m, f + 8, m->ppc.cpu.lr);         /* where the caller continues */
    qrx_mos_wr32(m, f + 12, m->ppc.cpu.gpr[1]);
    qrx_mos_wr32(m, f + 16, RD32(task + 58));
    qrx_mos_wr32(m, f + 20, RD32(task + 62));
    qrx_mos_wr32(m, task + 58, RD32(sss));
    qrx_mos_wr32(m, task + 62, RD32(sss + 4));
    for (i = 0; i < 8; i++)
        m->ppc.cpu.gpr[3 + i] = args ? RD32(args + i * 4) : 0;
    m->ppc.cpu.gpr[1] = f;
    m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_STACKRET;
    m->ppc.cpu.pc = func;
    m->jumped = 1;
    return 0;
}

/* ------------------------------------------------------------------ TLS
 * MorphOS 3 thread-local storage (TLSAllocA, TLSFree, TLSGetValue,
 * TLSSetValue, TLSCallDestructors): SystemV entries, r3 = SysBase.  The
 * slots are per QRXMorphOS task. */
#define TLS_SLOTS 256

typedef struct {
    uint8_t used[TLS_SLOTS];
    uint32_t destructor[TLS_SLOTS], userdata[TLS_SLOTS];
    uint32_t value[QRX_MOS_MAX_TASKS][TLS_SLOTS];
} tls_t;

static tls_t *tls(qrx_mos_t *m)
{
    static qrx_mos_t *owner;
    static tls_t *t;
    if (owner != m) {   /* one program per QRXMorphOS process */
        free(t);
        t = (tls_t *)calloc(1, sizeof(*t));
        owner = m;
    }
    return t;
}

static uint32_t f_tlsalloc(qrx_mos_t *m)
{
    tls_t *t = tls(m);
    uint32_t i, list = QRX_R(4), guard = 0;
    for (i = 1; t && i < TLS_SLOTS; i++)
        if (!t->used[i])
            break;
    if (!t || i == TLS_SLOTS)
        return 0xFFFFFFFFu;   /* TLS_INVALID_INDEX */
    t->used[i] = 1;
    t->destructor[i] = t->userdata[i] = 0;
    while (list && guard++ < 64 && RD32(list)) {   /* TLSTAG_DESTRUCTOR, TLSTAG_USERDATA */
        if (RD32(list) == 0x80120000u)
            t->destructor[i] = RD32(list + 4);
        else if (RD32(list) == 0x80120001u)
            t->userdata[i] = RD32(list + 4);
        list += 8;
    }
    {
        int k;
        for (k = 0; k < (int)QRX_MOS_MAX_TASKS; k++)
            t->value[k][i] = 0;
    }
    return i;
}

static uint32_t f_tlsfree(qrx_mos_t *m)
{
    tls_t *t = tls(m);
    uint32_t i = QRX_R(4);
    if (!t || i == 0 || i >= TLS_SLOTS || !t->used[i])
        return 0;
    t->used[i] = 0;
    return 1;   /* TRUE on success */
}

static uint32_t f_tlsgetvalue(qrx_mos_t *m)
{
    tls_t *t = tls(m);
    uint32_t i = QRX_R(4);
    return (t && i < TLS_SLOTS && t->used[i]) ? t->value[m->cur][i] : 0;
}

static uint32_t f_tlssetvalue(qrx_mos_t *m)
{
    tls_t *t = tls(m);
    uint32_t i = QRX_R(4);
    if (!t || i == 0 || i >= TLS_SLOTS || !t->used[i])
        return 0;
    t->value[m->cur][i] = QRX_R(5);
    return 1;   /* TRUE on success: libnix frees its block on 0 */
}

static uint32_t f_tlscalldestructors(qrx_mos_t *m)
{
    tls_t *t = tls(m);
    int k = QRX_R(4) ? qrx_mos_task_index(m, QRX_R(4)) : m->cur;
    uint32_t i;
    if (!t || k < 0)
        return 0;
    for (i = 1; i < TLS_SLOTS; i++) {
        uint32_t v = t->value[k][i];
        if (t->used[i] && v && t->destructor[i]) {
            uint32_t args[2];
            args[0] = v;
            args[1] = t->userdata[i];
            t->value[k][i] = 0;
            qrx_mos_call_ppc(m, t->destructor[i], args, 2);
        }
    }
    return 0;
}

/* NewSetTaskAttrsA(Task A0, Data A1, DataSize D0, Type D1, Tags A2) */
static uint32_t f_newsettaskattrs(qrx_mos_t *m)
{
    uint32_t task = QRX_A(0) ? QRX_A(0) : m->tasks[m->cur].process, data = QRX_A(1);
    uint32_t v = data ? (QRX_D(0) >= 4 ? RD32(data) : QRX_D(0) == 2 ? qrx_mos_rd16(m, data)
                                                                     : qrx_mos_rd8(m, data)) : 0;
    switch (QRX_D(1)) {
    case 0x1: WR32(task + 10, v); break;                  /* NAME */
    case 0x2: qrx_mos_wr8(m, task + 9, (uint8_t)v); break;   /* PRI */
    case 0x2B: WR32(task + 88, v); break;                 /* USERDATA */
    default:   /* trap ports and code, exception handlers: accepted, unused */
        if (m->trace)
            qrx_mos_log(m, "NewSetTaskAttrsA type 0x%x ignored", QRX_D(1));
        break;
    }
    return 1;
}

/* FindTaskByPID(pid r4), SystemV: our PIDs are task index + 1 */
static uint32_t f_findtaskbypid(qrx_mos_t *m)
{
    uint32_t pid = QRX_R(4);
    if (pid == 0 || pid > QRX_MOS_MAX_TASKS || m->tasks[pid - 1].state == QRX_MOS_TASK_FREE)
        return 0;
    return m->tasks[pid - 1].process;
}

static uint32_t f_findresident(qrx_mos_t *m)
{
    char name[64];
    uint32_t r, i;
    static const char id[] = "MorphOS 3.19 (QRX OS One)\r\n";
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    /* "MorphOS": programs read the system's version from its rt_Version
     * (MorphOS-CDPlayer); one is made each time, a few bytes */
    if (strcmp(name, "MorphOS") == 0 && (r = qrx_mos_alloc(m, 26 + 8 + sizeof(id), 0)) != 0) {
        qrx_mos_wr16(m, r + 0, 0x4AFC);
        WR32(r + 2, r);
        WR32(r + 6, r + 26);
        qrx_mos_wr8(m, r + 10, 0);            /* rt_Flags */
        qrx_mos_wr8(m, r + 11, 3);            /* rt_Version: MorphOS 3 */
        qrx_mos_wr8(m, r + 12, 0);            /* NT_UNKNOWN */
        qrx_mos_wr8(m, r + 13, 0);
        WR32(r + 14, r + 26);
        WR32(r + 18, r + 34);
        WR32(r + 22, 0);
        for (i = 0; i < 8; i++)
            qrx_mos_wr8(m, r + 26 + i, (uint8_t)"MorphOS"[i]);
        for (i = 0; i < sizeof(id); i++)
            qrx_mos_wr8(m, r + 34 + i, (uint8_t)id[i]);
        return r;
    }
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
    { -186, "Allocate", f_allocate, 0 },
    { -192, "Deallocate", f_deallocate, 0 },
    { -198, "AllocMem", f_allocmem, 0 },
    { -222, "AllocEntry", f_allocentry, 0 },
    { -228, "FreeEntry", f_freeentry, 0 },
    { -204, "AllocAbs", f_allocabs, 0 },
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
    { -516, "RawPutChar", f_rawputchar, 0 },
    { -522, "RawDoFmt", f_rawdofmt, 0 },
    { -810, "TaggedOpenLibrary", f_taggedopenlibrary, 0 },
    { -822, "VNewRawDoFmt", f_vnewrawdofmt, 1 },
    { -924, "NewRawDoFmt", f_newrawdofmt, 1 },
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
    { -636, "CacheClearU", f_cacheclearu, 0 },
    { -732, "StackSwap", f_stackswap, 0 },
    { -642, "CacheClearE", f_cacheclear, 0 },
    { -648, "CacheControl", f_cachecontrol, 0 },
    { -654, "CreateIORequest", f_createiorequest, 0 },
    { -660, "DeleteIORequest", f_deleteiorequest, 0 },
    { -666, "CreateMsgPort", f_createmsgport, 0 },
    { -672, "DeleteMsgPort", f_deletemsgport, 0 },
    { -678, "ObtainSemaphoreShared", f_obtainsemaphoreshared, 0 },
    { -684, "AllocVec", f_allocvec, 0 },
    { -690, "FreeVec", f_freevec, 0 },
    { -858, "AllocTaskPooled", f_alloctaskpooled, 0 },
    { -864, "FreeTaskPooled", f_freevec, 0 },
    { -870, "AllocVecTaskPooled", f_alloctaskpooled, 0 },
    { -876, "FreeVecTaskPooled", f_freevec, 0 },
    { -696, "CreatePool", f_createpool, 0 },
    { -702, "DeletePool", f_deletepool, 0 },
    { -708, "AllocPooled", f_allocpooled, 0 },
    { -714, "FreePooled", f_freepooled, 0 },
    { -894, "AllocVecPooled", f_allocvecpooled, 0 },
    { -900, "FreeVecPooled", f_freepooled, 0 },
    { -720, "AttemptSemaphoreShared", f_attemptsemaphoreshared, 0 },
    { -738, "NewGetTaskAttrsA", f_newgettaskattrs, 0 },
    { -744, "NewSetTaskAttrsA", f_newsettaskattrs, 0 },
    { -762, "CachePreDMA", f_nop, 0 },
    { -804, "NewPPCStackSwap", f_newppcstackswap, 0 },
    { -768, "CachePostDMA", f_nop, 0 },
    { -774, "AddMemHandler", f_nop, 0 },     /* no low-memory handlers: memory never runs short this way */
    { -780, "RemMemHandler", f_nop, 0 },
    { -906, "NewGetSystemAttrsA", f_newgetsystemattrs, 0 },
    /* SystemV entries: PPC callers read the function from the vector's address word */
    { -996, "FindTaskByPID", f_findtaskbypid, 1 },
    { -936, "AllocMemAligned", f_allocvecaligned, 1 },
    { -942, "AllocVecAligned", f_allocvecaligned, 1 },
    { -984, "AllocPooledAligned", f_allocpooledaligned, 1 },
    { -1086, "TLSAllocA", f_tlsalloc, 1 },
    { -1092, "TLSFree", f_tlsfree, 1 },
    { -1098, "TLSGetValue", f_tlsgetvalue, 1 },
    { -1104, "TLSSetValue", f_tlssetvalue, 1 },
    { -1110, "TLSCallDestructors", f_tlscalldestructors, 1 },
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
    { -72, "GetUpTime", qrx_mos_t_getuptime, 0 },
};

/* ahi.device's own vectors: BeginIO (as SendIO) and AbortIO */
/* AHI's library interface (an AHI_NO_UNIT open): one audio mode, 0x00020004, at 48 kHz stereo;
 * an AHIAudioCtrl (ahiac_UserData at 0) takes the program's settings and plays nothing; the audio
 * mode requester (struct AHIAudioModeRequester: ahiam_AudioID 0, ahiam_MixFreq 4, then the window
 * box 8..14) is answered at once with that mode, as a user who clicked OK would. */
#define AHI_MODE 0x00020004u
#define AHIT(n) (0x80000000u + (n))   /* AHI_TagBase = TAG_USER */

static uint32_t ahi_tag(qrx_mos_t *m, uint32_t tags, uint32_t tag, uint32_t def)
{
    unsigned g = 0;
    while (tags && g++ < 256) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) {                  /* TAG_MORE */
            tags = v;
            continue;
        }
        if (t == tag)
            return v;
        tags += t == 3 ? 8 + 8 * v : 8;   /* TAG_SKIP */
    }
    return def;
}

static uint32_t ahi_allocaudio(qrx_mos_t *m)
{
    uint32_t c = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (c)
        WR32(c, ahi_tag(m, QRX_A(1), AHIT(11), 0));   /* AHIA_UserData */
    return c;
}

static uint32_t ahi_freeaudio(qrx_mos_t *m)
{
    if (QRX_A(2) && qrx_mos_alloc_size(m, QRX_A(2)))
        qrx_mos_dealloc(m, QRX_A(2));
    return 0;
}

static uint32_t ahi_nextaudioid(qrx_mos_t *m)
{
    return QRX_D(0) == 0xFFFFFFFFu ? AHI_MODE : 0xFFFFFFFFu;
}

/* AHI_GetAudioAttrsA(id d0, ctrl a2, tags a1): the answers the one mode has (devices/ahi.h:
 * AHI_TagBase is TAG_USER, the string tags AHIDB_Driver/Name are AHI_TagBase|0x8000 + n) */
static uint32_t ahi_getaudioattrs(qrx_mos_t *m)
{
    uint32_t tags = QRX_A(1), bufsize = ahi_tag(m, tags, AHIT(122), 0);   /* AHIDB_BufferLen */
    unsigned g = 0;
    while (tags && g++ < 256) {
        uint32_t t = RD32(tags), p = RD32(tags + 4), v;
        const char *str = NULL;
        if (t == 0)
            break;
        if (t == 2) {
            tags = p;
            continue;
        }
        tags += 8;
        if (!p)
            continue;
        switch (t) {
        case AHIT(0x8000 + 109): str = "QRX: HiFi 16 bit stereo++"; break;   /* AHIDB_Name */
        case AHIT(0x8000 + 101): str = "qrx"; break;                        /* AHIDB_Driver */
        case AHIT(118): str = "QRX OS One"; break;                          /* AHIDB_Author */
        case AHIT(119): str = "QRX OS One"; break;                          /* AHIDB_Copyright */
        case AHIT(120): str = "qrx 1.0"; break;                             /* AHIDB_Version */
        case AHIT(121): str = ""; break;                                    /* AHIDB_Annotation */
        default: break;
        }
        if (str) {
            uint32_t k;
            for (k = 0; bufsize && k + 1 < bufsize && str[k]; k++)
                qrx_mos_wr8(m, p + k, (uint8_t)str[k]);
            if (bufsize)
                qrx_mos_wr8(m, p + k, 0);
            continue;
        }
        switch (t) {
        case AHIT(100): v = AHI_MODE; break;     /* AHIDB_AudioID */
        case AHIT(103): case AHIT(104): case AHIT(105): case AHIT(106): case AHIT(125):
            v = 1; break;                        /* Volume, Panning, Stereo, HiFi, Realtime */
        case AHIT(110): v = 16; break;           /* AHIDB_Bits */
        case AHIT(111): v = 32; break;           /* AHIDB_MaxChannels */
        case AHIT(112): v = 8000; break;         /* AHIDB_MinMixFreq */
        case AHIT(113): v = 48000; break;        /* AHIDB_MaxMixFreq */
        case AHIT(115): v = 1; break;            /* AHIDB_Frequencies */
        case AHIT(117): v = 48000; break;        /* AHIDB_Frequency */
        case AHIT(124): v = 0; break;            /* AHIDB_Index */
        case AHIT(126): v = 4096; break;         /* AHIDB_MaxPlaySamples */
        default:
            continue;                            /* the arguments (…Arg, BufferLen) and the rest */
        }
        WR32(p, v);
    }
    return 1;
}

static uint32_t ahi_bestaudioid(qrx_mos_t *m)
{
    (void)m;
    return AHI_MODE;
}

static uint32_t ahi_allocaudiorequest(qrx_mos_t *m)
{
    uint32_t r = qrx_mos_alloc(m, 32, MEMF_CLEAR);
    if (r) {
        WR32(r, ahi_tag(m, QRX_A(0), AHIT(244), AHI_MODE));   /* AHIR_InitialAudioID */
        WR32(r + 4, ahi_tag(m, QRX_A(0), AHIT(245), 48000));  /* AHIR_InitialMixFreq */
    }
    return r;
}

static uint32_t ahi_audiorequest(qrx_mos_t *m)
{
    uint32_t r = QRX_A(0);
    if (!r)
        return 0;
    if (!RD32(r) || RD32(r) == 0xFFFFFFFFu)
        WR32(r, AHI_MODE);
    if (!RD32(r + 4))
        WR32(r + 4, 48000);
    return 1;
}

static uint32_t ahi_freeaudiorequest(qrx_mos_t *m)
{
    if (QRX_A(0) && qrx_mos_alloc_size(m, QRX_A(0)))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t ahi_loadsound(qrx_mos_t *m)
{
    (void)m;
    return 0;                          /* AHIE_OK */
}

static uint32_t ahi_samplesize(qrx_mos_t *m)
{
    static const uint8_t frame[16] = { 1, 2, 2, 4, 0, 0, 0, 0, 4, 0, 8 };
    return QRX_D(0) < 16 ? frame[QRX_D(0)] : 0;
}

static const qrx_mos_func_t ahi_funcs[] = {
    { -30, "BeginIO", f_sendio, 0 },
    { -36, "AbortIO", f_abortio, 0 },
    { -42, "AHI_AllocAudioA", ahi_allocaudio, 0 },
    { -48, "AHI_FreeAudio", ahi_freeaudio, 0 },
    { -54, "AHI_KillAudio", ahi_loadsound, 0 },
    { -60, "AHI_ControlAudioA", ahi_loadsound, 0 },
    { -66, "AHI_SetVol", ahi_loadsound, 0 },
    { -72, "AHI_SetFreq", ahi_loadsound, 0 },
    { -78, "AHI_SetSound", ahi_loadsound, 0 },
    { -84, "AHI_SetEffect", ahi_loadsound, 0 },
    { -90, "AHI_LoadSound", ahi_loadsound, 0 },
    { -96, "AHI_UnloadSound", ahi_loadsound, 0 },
    { -102, "AHI_NextAudioID", ahi_nextaudioid, 0 },
    { -108, "AHI_GetAudioAttrsA", ahi_getaudioattrs, 0 },
    { -114, "AHI_BestAudioIDA", ahi_bestaudioid, 0 },
    { -120, "AHI_AllocAudioRequestA", ahi_allocaudiorequest, 0 },
    { -126, "AHI_AudioRequestA", ahi_audiorequest, 0 },
    { -132, "AHI_FreeAudioRequest", ahi_freeaudiorequest, 0 },
    { -138, "AHI_PlayA", ahi_loadsound, 0 },
    { -144, "AHI_SampleFrameSize", ahi_samplesize, 0 },
};

const qrx_mos_libdef_t qrx_mos_ahi_dev = {
    "ahi.device", 6, 0, 64, ahi_funcs, sizeof(ahi_funcs) / sizeof(ahi_funcs[0])
};

/* PeekQualifier() -> D0: the qualifiers of the last input event (IEQUALIFIER_*) */
static uint32_t in_peekqualifier(qrx_mos_t *m)
{
#ifdef __AROS__
    {
        static struct MsgPort *port;
        static struct IORequest *io;
        if (!io && (port = CreateMsgPort()) != NULL &&
            (io = CreateIORequest(port, sizeof(struct IOStdReq))) != NULL &&
            OpenDevice((CONST_STRPTR)"input.device", 0, io, 0) != 0) {
            DeleteIORequest(io);
            io = NULL;
        }
        if (io) {
            struct Library *InputBase = (struct Library *)io->io_Device;
            return (uint32_t)PeekQualifier() | m->mouse_qual;
        }
    }
#endif
    return m->mouse_qual;
}

static const qrx_mos_func_t input_funcs[] = {
    { -42, "PeekQualifier", in_peekqualifier, 0 },
};

/* not a device of its own: null_device("input.device") takes its vector */
const qrx_mos_libdef_t qrx_mos_input_hle = {
    "qrx-input.hle", 50, 0, 64, input_funcs, sizeof(input_funcs) / sizeof(input_funcs[0])
};

const qrx_mos_libdef_t qrx_mos_timer_dev = {
    "timer.device", 50, 1, 64, timer_funcs,
    sizeof(timer_funcs) / sizeof(timer_funcs[0])
};
