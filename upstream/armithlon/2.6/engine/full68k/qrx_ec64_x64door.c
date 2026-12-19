/* QRX OS One 64: x86-64 code of Linux and Windows programs runs on the host (board service 21).
 *
 * qrx-x64 and qrx-win64 on the 68100EC64 interpret x86-64 in m68k64 code (qrx64core), which the EC64
 * itself interprets or translates: two layers. As service 17 does for qrx-win32's 32-bit code, this
 * door runs the x86-64 code with the same core built natively, directly in guest RAM, on AArch64 hosts
 * (the Raspberry Pi, the Mac) with the core's x86-64 JIT. The guest (qrx64core.c, __m68k64__) sends its
 * registers and where its page tables are (request block: the runtime's core/qrx64door.h); the host runs
 * until it reaches what only the guest can do (SYSCALL, INT n, RDTSC with a clock hook, a fault, the
 * budget) and hands back with rip on that instruction.
 *
 * The guest's page tables are read where they are, on every TLB miss of the host's core: x64mem.l1 is
 * 2048 big-endian pointers to tables of 4096 pointers to 4096 page entries of the guest's x86page
 * ({ uint8_t *mem; uint32_t flags; }, 16 bytes on m68k64). Nothing is copied, so a page the guest maps
 * between two calls is simply there; x64mem.serial moving (unmap, protect) flushes the host's TLB.
 *
 * Decoded code: the host's block cache marks the pages it decoded with X86_PG_BLK in the guest's own
 * entries (and moves x64mem.serial so the guest's threads drop their write TLB entries for them), so the
 * guest's writes to such a page reach its BLK_TOUCH and move its block generation; the request carries
 * that generation and the host drops its decoded blocks when it moved. Blocks are keyed by x64mem.id,
 * which is never reused: an address space that goes away needs no message.
 */
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ec64_x64door.h"
#include <pthread.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qrx64core.h"
#include "qrx64door.h"

static uint8_t *g_ram;
static uint64_t g_ram_size;
static unsigned g_pgsize, g_pgflags;
static uint64_t g_l1;                   /* guest address of the current x64mem.l1 */
static uint64_t g_serial_at;            /* guest address of x64mem.serial */

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void wr32(uint8_t *p, uint32_t x) { uint32_t v = __builtin_bswap32(x); memcpy(p, &v, 4); }
static inline uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }
static inline void wr64(uint8_t *p, uint64_t x) { uint64_t v = __builtin_bswap64(x); memcpy(p, &v, 8); }
static inline bool in_ram(uint64_t a, uint64_t n) { return a < g_ram_size && g_ram_size - a >= n; }

/* A page entry as the core sees it, and where it lives in the guest. A few of them in turn: the core
 * holds one only until it has read or changed its flags. */
typedef struct { x86page p; uint64_t ge; } hpage;
static hpage hp_ring[8];
static unsigned hp_next;
static x86page *guest_pg(x64cpu *c, uint64_t a)
{
    (void)c;
    if (a >> X64_VA_BITS) return NULL;
    uint64_t e1 = g_l1 + (a >> 36) * 8u;
    uint64_t l2 = rd64(g_ram + e1);
    if (!l2 || !in_ram(l2, X64_L2 * 8u)) return NULL;
    uint64_t l3 = rd64(g_ram + l2 + ((a >> 24) & (X64_L2 - 1u)) * 8u);
    if (!l3 || !in_ram(l3, (uint64_t)X64_L3 * g_pgsize)) return NULL;
    uint64_t ge = l3 + ((a >> 12) & (X64_L3 - 1u)) * g_pgsize;
    uint64_t mem = rd64(g_ram + ge);
    if (!mem || !in_ram(mem, X86_PAGE_SIZE)) return NULL;   /* not mapped, or not in RAM: the guest does it */
    hpage *h = &hp_ring[hp_next++ & 7u];
    h->p.mem = g_ram + mem;
    h->p.flags = rd32(g_ram + ge + g_pgflags);
    h->ge = ge;
    return &h->p;
}
/* X86_PG_BLK is bit 3: in the big-endian flags word's last byte, which the guest's threads may change
   at the same time (protect): one byte, atomically. */
static void guest_pg_flags(x86page *p)
{
    hpage *h = (hpage *)(void *)p;
    uint8_t *b = g_ram + h->ge + g_pgflags + 3u;
    if (p->flags & X86_PG_BLK) __atomic_fetch_or(b, (uint8_t)X86_PG_BLK, __ATOMIC_RELAXED);
    else __atomic_fetch_and(b, (uint8_t)~X86_PG_BLK, __ATOMIC_RELAXED);
}
static uint32_t serial_seen;
/* a page newly carries blocks: the guest's threads drop their write TLB entries (x64mem.serial) */
static void guest_serial_bump(void)
{
    uint32_t *w = (uint32_t *)(void *)(g_ram + g_serial_at), o = __atomic_load_n(w, __ATOMIC_RELAXED), n;
    do n = __builtin_bswap32(__builtin_bswap32(o) + 1u);
    while (!__atomic_compare_exchange_n(w, &o, n, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    if (__builtin_bswap32(o) == serial_seen) serial_seen = __builtin_bswap32(n);   /* the host's TLB is still right */
}
#define X64_PG_LOOKUP(c, a) guest_pg((c), (a))
#define X64_PG_FLAGS_CHANGED(c, p) guest_pg_flags(p)
#define X64_PG_NEWBLK(c) guest_serial_bump()
#include "qrx64core.c"

static pthread_mutex_t door_lock = PTHREAD_MUTEX_INITIALIZER;
static x64cpu host;
static x64mem host_mem;                 /* only id and serial: the pages are the guest's */
static uint64_t cur_mem;
static uint32_t blkgen_seen;
static bool host_ready;
static uint64_t door_calls, door_x64, door_steps;

/* the hooks: everything they stand for is the guest's, so the run ends on that instruction */
static void hand_back(x64cpu *h) { h->eip = h->cur_eip; h->stop = 1; longjmp(*h->jb, 1); }
static int door_syscall(x64cpu *h) { hand_back(h); return 1; }
static int door_int(x64cpu *h, int v) { (void)v; hand_back(h); return 1; }
static uint64_t door_tsc(x64cpu *h) { hand_back(h); return 0; }

bool qrx_ec64_x64door_available(void)
{
    const char *e = getenv("QRX_EC64_X64DOOR");
    return !(e && !strcmp(e, "0"));
}

static void d64(uint8_t *q, unsigned w, uint64_t v) { wr64(q + w * 4u, v); }
static uint64_t g64(const uint8_t *q, unsigned w) { return rd64(q + w * 4u); }
static void d32(uint8_t *q, unsigned w, uint32_t v) { wr32(q + w * 4u, v); }
static uint32_t g32(const uint8_t *q, unsigned w) { return rd32(q + w * 4u); }

void qrx_ec64_x64door_call(qec64_cpu *c, uint8_t *q)
{
    pthread_mutex_lock(&door_lock);
    d32(q, X64D_STATUS, 0xFFFFFFFFu);
    uint64_t mem = g64(q, X64D_MEM);
    unsigned pgsize = g32(q, X64D_PGSIZE), pgflags = g32(q, X64D_PGFLAGS);
    unsigned off_l1 = g32(q, X64D_OFF_L1), off_serial = g32(q, X64D_OFF_SERIAL);
    if (g32(q, X64D_OP) != X64D_OP_RUN || pgsize < 8 || pgsize > 64 || pgflags + 4 > pgsize || off_l1 > 4096 || off_serial > 65536
        || mem >= c->ram_size || c->ram_size - mem < off_l1 + (uint64_t)X64_L1 * 8u || c->ram_size - mem < off_serial + 4u) {
        pthread_mutex_unlock(&door_lock);
        return;
    }
    if (!host_ready) { x64_init(&host); host.mem = &host_mem; host_ready = true; }
    g_ram = c->ram; g_ram_size = c->ram_size;
    g_pgsize = pgsize; g_pgflags = pgflags;
    g_l1 = mem + off_l1; g_serial_at = mem + off_serial;
    /* another address space, or the guest changed the map: the host's TLB starts over */
    uint32_t serial = rd32(g_ram + g_serial_at);
    uint64_t id = g64(q, X64D_MEM_ID);
    if (mem != cur_mem || host_mem.id != id || serial != serial_seen) {
        cur_mem = mem; host_mem.id = id; serial_seen = serial;
        x64_tlb_flush(&host);
    }
    uint32_t bg = g32(q, X64D_BLKGEN);
    if (bg != blkgen_seen) { blkgen_seen = bg; g_blk_gen++; }   /* the guest wrote code the host decoded */

    for (unsigned i = 0; i < 16; i++) host.r[i] = g64(q, X64D_R + 2 * i);
    host.eip = g64(q, X64D_RIP);
    x64_set_flags(&host, g32(q, X64D_EFLAGS));
    host.fs_base = g64(q, X64D_FS); host.gs_base = g64(q, X64D_GS);
    uint32_t hooks = g32(q, X64D_HOOKS);
    host.cpu_level = (int)g32(q, X64D_CPU_LEVEL);
    host.simd_live = (int)g32(q, X64D_SIMD_LIVE); host.mxcsr = g32(q, X64D_MXCSR);
    for (unsigned i = 0; i < 64; i++) host.xmm[i >> 2][i & 3] = g32(q, X64D_XMM + i);
    for (unsigned i = 0; i < 16; i++) host.mmx[i >> 1][i & 1] = g32(q, X64D_MMX + i);
    for (unsigned i = 0; i < 8; i++) {
        uint64_t v = g64(q, X64D_ST + 2 * i); memcpy(&host.st[i], &v, 8);
        host.st_int[i] = (int64_t)g64(q, X64D_ST_INT + 2 * i);
        v = g64(q, X64D_ST_WAS + 2 * i); memcpy(&host.st_was[i], &v, 8);
        host.st_exact[i] = q[X64D_ST_EXACT * 4u + i];
    }
    host.top = (int)g32(q, X64D_TOP); host.fsw = (uint16_t)g32(q, X64D_FSW);
    host.fcw = (uint16_t)g32(q, X64D_FCW); host.ftw = (uint16_t)g32(q, X64D_FTW);
    for (unsigned i = 0; i < 6; i++) host.sreg[i] = (uint16_t)g32(q, X64D_SREG + i);
    host.syscall_hook = door_syscall; host.int_hook = door_int;
    host.tsc_hook = (hooks & X64D_H_TSC) ? door_tsc : NULL;
    host.yield_on_pause = (hooks & X64D_H_PAUSE) != 0;
    host.pauses = 0;

    uint32_t limit = g32(q, X64D_LIMIT);
    uint64_t stop = g64(q, X64D_STOP);
    host.fault = X86_OK; host.stop = 0;
    host.icount = 0; host.budget = limit;
    host.left = host.lbase = 0;
    (void)x64_run(&host, stop);
    uint64_t done = x64_icount(&host);
    uint32_t reason = X64D_DONE, executed = done > limit ? limit : (uint32_t)done;
    if (host.fault == X86_FAULT_BUDGET) host.fault = X86_OK;   /* the slice is over, rip is the next instruction */
    else if (host.fault) {                    /* the guest runs the faulting instruction itself, and sees the fault */
        if (executed) executed--;
        host.eip = host.fault_eip; reason = X64D_STEP;
    } else if (host.stop) {
        if (executed) executed--;             /* the instruction handed back did not run here */
        reason = (host.yield_on_pause && host.eip != host.cur_eip) ? X64D_PAUSE : X64D_STEP;
        if (reason == X64D_PAUSE) executed++; /* PAUSE ran: the guest yields as its own PAUSE would */
    }

    for (unsigned i = 0; i < 16; i++) d64(q, X64D_R + 2 * i, host.r[i]);
    d64(q, X64D_RIP, host.eip);
    d32(q, X64D_EFLAGS, x64_get_flags(&host));
    d64(q, X64D_FS, host.fs_base); d64(q, X64D_GS, host.gs_base);
    d32(q, X64D_SIMD_LIVE, (uint32_t)host.simd_live); d32(q, X64D_MXCSR, host.mxcsr);
    for (unsigned i = 0; i < 64; i++) d32(q, X64D_XMM + i, host.xmm[i >> 2][i & 3]);
    for (unsigned i = 0; i < 16; i++) d32(q, X64D_MMX + i, host.mmx[i >> 1][i & 1]);
    for (unsigned i = 0; i < 8; i++) {
        uint64_t v; memcpy(&v, &host.st[i], 8); d64(q, X64D_ST + 2 * i, v);
        d64(q, X64D_ST_INT + 2 * i, (uint64_t)host.st_int[i]);
        memcpy(&v, &host.st_was[i], 8); d64(q, X64D_ST_WAS + 2 * i, v);
        q[X64D_ST_EXACT * 4u + i] = host.st_exact[i];
    }
    d32(q, X64D_TOP, (uint32_t)host.top); d32(q, X64D_FSW, host.fsw); d32(q, X64D_FCW, host.fcw); d32(q, X64D_FTW, host.ftw);
    for (unsigned i = 0; i < 6; i++) d32(q, X64D_SREG + i, host.sreg[i]);
    d64(q, X64D_FAULT_ADDR, host.fault_addr);
    d32(q, X64D_PAUSES, (uint32_t)host.pauses);
    d32(q, X64D_EXECUTED, executed);
    d32(q, X64D_REASON, reason);
    d32(q, X64D_STATUS, (uint32_t)host.fault);
    door_calls++; door_x64 += executed; door_steps += reason == X64D_STEP;
    pthread_mutex_unlock(&door_lock);
}

void qrx_ec64_x64door_report(void)
{
    if (!door_calls) return;
    fprintf(stderr, "[EC64-X64] runs=%llu x86-64=%llu, handed back=%llu\n", (unsigned long long)door_calls,
            (unsigned long long)door_x64, (unsigned long long)door_steps);
}
