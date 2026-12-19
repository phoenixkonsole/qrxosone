/*
 * QRXMorphOS core: guest memory, heap, ELF loader, run loop and the
 * EmulHandle/library dispatch.  See qrx_mos.h for the overall design.
 */
#include "qrx_mos.h"
#include "qrx_mos_fast.h"
#if defined(__AROS__) && defined(__m68k64__)
#define QRX_MOS_JIT 1           /* PPC blocks as 68100EC64 code (qrx_ppc_jit64.cpp) */
#include "qrx_ppc_jit64.h"
#define JIT_ARENA (64u << 20)
#endif
#include "qrx_mos_names.h"
#include "qrx_ppc_door.h"
qrx_ppc_status_t qrx_ppc_run_door(qrx_ppc_t *p, uint32_t max_insns);
int qrx_ppc_door_active(void);
void qrx_ppc_door_flush(void);
void qrx_ppc_door_invalidate(uint32_t addr, uint32_t len);
void qrx_ppc_door_fast(qrx_mos_fast_t *f);
#include "qrx_ppc_a64.h"
static qrx_a64_t *host_a64;               /* the host's PPC JIT (exec_loop), when there is one */
static uint32_t a64_flush_gen;          /* qrx_mos_jit_flush: the AArch64 JIT's translations are stale */

#ifdef __AROS__
#include <proto/exec.h>
#include <exec/execbase.h>
#include <aros/libcall.h>
#endif
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#define LOW_PAGE 0x1000u
#define PERM_SIZE (1024u * 1024u)
#define STACK68K_SIZE (16u * 1024u)
#define HDR 16u
#define MAGIC_USED 0x51524D41u /* 'QRMA' */
#define MAGIC_ALIGNED 0x414C4E44u   /* "ALND" */
#define MAGIC_FREE 0x51524D46u /* 'QRMF' */
#define MEMF_CLEAR (1u << 16)
#define RUN_SLICE (1u << 20)
/* instructions per time slice with several tasks: 20000 where QRXPPC interprets them here; behind
 * the PowerPC door (the host's JIT, 100+ million a second) 20000 were a tenth of a millisecond, and
 * every slice end ran the scheduler, the timers and the window pump: 200000 there (exec_loop) */
static uint32_t task_slice = 20000u;
#define TASK_SLICE task_slice
#define BLOCK_END 100       /* m->block: end the current task */

/* ------------------------------------------------------------------ memory */

int qrx_mos_valid(qrx_mos_t *m, uint32_t a, uint32_t len)
{
    return a >= 4u && a <= m->mem_size &&
           len <= m->mem_size - a;
}

int qrx_mos_env_on(const char *name)
{
    /* the same literal is the same pointer: those first, without a strcmp (this runs in the
     * loop of every library call); another file's copy of a name gets its own entry */
    static struct { const char *name; int on; } seen[64];
    static unsigned n;
    unsigned i;
    int on = -1;
    for (i = 0; i < n; i++)
        if (seen[i].name == name)
            return seen[i].on;
    for (i = 0; i < n; i++)
        if (strcmp(seen[i].name, name) == 0) {
            on = seen[i].on;
            break;
        }
    if (on < 0)
        on = getenv(name) != NULL;
    if (n < 64) {
        seen[n].name = name;
        seen[n++].on = on;
    }
    return on;
}

uint32_t qrx_mos_rd32(qrx_mos_t *m, uint32_t a)
{
    const uint8_t *p;
    if (!qrx_mos_valid(m, a, 4))
        return 0;
    p = m->mem + a;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

uint16_t qrx_mos_rd16(qrx_mos_t *m, uint32_t a)
{
    if (!qrx_mos_valid(m, a, 2))
        return 0;
    return (uint16_t)((m->mem[a] << 8) | m->mem[a + 1]);
}

uint8_t qrx_mos_rd8(qrx_mos_t *m, uint32_t a)
{
    if (!qrx_mos_valid(m, a, 1))
        return 0;
    return m->mem[a];
}

void qrx_mos_wr32(qrx_mos_t *m, uint32_t a, uint32_t v)
{
    uint8_t *p;
    if (!qrx_mos_valid(m, a, 4))
        return;
    p = m->mem + a;
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

void qrx_mos_wr16(qrx_mos_t *m, uint32_t a, uint16_t v)
{
    if (!qrx_mos_valid(m, a, 2))
        return;
    m->mem[a] = (uint8_t)(v >> 8);
    m->mem[a + 1] = (uint8_t)v;
}

void qrx_mos_wr8(qrx_mos_t *m, uint32_t a, uint8_t v)
{
    if (qrx_mos_valid(m, a, 1))
        m->mem[a] = v;
}

int qrx_mos_str(qrx_mos_t *m, uint32_t a, char *out, uint32_t size)
{
    uint32_t i = 0;
    if (size == 0)
        return 0;
    if (a == 0) {
        out[0] = 0;
        return 0;
    }
    while (i + 1 < size && a + i < m->mem_size && m->mem[a + i]) {
        out[i] = (char)m->mem[a + i];
        i++;
    }
    out[i] = 0;
    return (int)i;
}

uint32_t qrx_mos_strlen(qrx_mos_t *m, uint32_t a)
{
    uint32_t i = 0;
    if (a == 0)
        return 0;
    while (a + i < m->mem_size && m->mem[a + i])
        i++;
    return i;
}

/* memmove in line: in QRX OS One 64 memcpy/memmove are calls into AROS' stdlib.library, which
 * copied byte by byte behind a call (CopyMem and the door's registers made it a tenth of the time).
 * 8 bytes at a time where both sides allow it; the empty asm keeps the compiler from turning the
 * loops back into a memmove call. */
void qrx_mos_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || !n)
        return;
    if (d < s || d >= s + n) {                          /* forward */
        if ((((uintptr_t)d ^ (uintptr_t)s) & 7u) == 0) {
            while (n && ((uintptr_t)d & 7u)) { *d++ = *s++; n--; }
            while (n >= 32) {
                uint64_t a = ((const uint64_t *)s)[0], b = ((const uint64_t *)s)[1];
                uint64_t c = ((const uint64_t *)s)[2], e = ((const uint64_t *)s)[3];
                ((uint64_t *)d)[0] = a; ((uint64_t *)d)[1] = b; ((uint64_t *)d)[2] = c; ((uint64_t *)d)[3] = e;
                d += 32; s += 32; n -= 32;
                __asm__ volatile("" ::: "memory");
            }
            while (n >= 8) {
                *(uint64_t *)d = *(const uint64_t *)s;
                d += 8; s += 8; n -= 8;
                __asm__ volatile("" ::: "memory");
            }
        }
        while (n) {
            *d++ = *s++; n--;
            __asm__ volatile("" ::: "memory");
        }
    } else {                                            /* overlapping, backward */
        d += n; s += n;
        while (n) {
            *--d = *--s; n--;
            __asm__ volatile("" ::: "memory");
        }
    }
}

void qrx_mos_put(qrx_mos_t *m, uint32_t a, const void *src, uint32_t len)
{
    if (len && qrx_mos_valid(m, a, len))
        qrx_mos_copy(m->mem + a, src, len);
}

void qrx_mos_get(qrx_mos_t *m, uint32_t a, void *dst, uint32_t len)
{
    if (len && qrx_mos_valid(m, a, len))
        qrx_mos_copy(dst, m->mem + a, len);
    else if (len)
        memset(dst, 0, len);
}

uint32_t qrx_mos_reg(qrx_mos_t *m, unsigned off)
{
    return qrx_mos_rd32(m, m->emul + off);
}

void qrx_mos_setreg(qrx_mos_t *m, unsigned off, uint32_t v)
{
    qrx_mos_wr32(m, m->emul + off, v);
}

void qrx_mos_log(qrx_mos_t *m, const char *fmt, ...)
{
    va_list ap;
    if (m && m->trace && m->ntasks > 1)
        fprintf(stderr, "[mos %d] ", m->cur);   /* with --trace: which task */
    else
        fputs("[mos] ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    if (qrx_mos_env_on("QRX_MOS_LOGFLUSH"))
        fflush(stderr);      /* every line out before a crash can take the buffer with it */
}

/* Interpreter access policy: the low page cannot be written; it reads as zeros, except
 * AbsExecBase at address 4. MorphOS only logs such reads ("low memory hit") and goes on:
 * MorphUAE's display class reads _rp(obj) through a NULL _ri(obj) before its window opens. */
static int mos_access(void *ctx, uint32_t addr, uint32_t size, unsigned access)
{
#ifdef QRX_PPC_DEBUG   /* QRX_DBG_WATCH=hex: who writes there */
    static uint32_t watch = 1;
    if (watch == 1) { const char *e = getenv("QRX_DBG_WATCH"); watch = e ? (uint32_t)strtoul(e, 0, 16) : 0; }
    if (watch && access != QRX_PPC_ACCESS_READ && addr <= watch && addr + size > watch) {
        qrx_ppc_t *p = &((qrx_mos_t *)ctx)->ppc;
        fprintf(stderr, "WATCH write %08x size %u pc %08x lr %08x r1 %08x\n", addr, size, p ? p->cpu.pc : 0, p ? p->cpu.lr : 0, p ? p->cpu.gpr[1] : 0);
    }
#endif
    (void)ctx;
    if (addr >= LOW_PAGE)
        return 1;
    if (access == QRX_PPC_ACCESS_READ)
        return 1;
    return 0;
}

/* -------------------------------------------------------------------- heap */

uint32_t qrx_mos_perm(qrx_mos_t *m, uint32_t size, uint32_t align)
{
    uint32_t a;
    if (align < 4)
        align = 4;
    a = (m->brk + align - 1u) & ~(align - 1u);
    if (a + size > LOW_PAGE + PERM_SIZE || a + size < a)
        return 0;
    m->brk = a + size;
    memset(m->mem + a, 0, size);
    return a;
}

uint32_t qrx_mos_perm_str(qrx_mos_t *m, const char *s)
{
    uint32_t len = (uint32_t)strlen(s) + 1u;
    uint32_t a = qrx_mos_perm(m, len, 4);
    if (a)
        memcpy(m->mem + a, s, len);
    return a;
}

/* Blocks: 16-byte header [size incl. header | PREV_FREE][magic][pool][link].
 *
 * Free blocks are in size-class bins (doubly linked through words 8 and 12)
 * and repeat their size in their last word, so freeing merges with both
 * neighbours at once (boundary tags, as dlmalloc): bit 0 of a block's size
 * word says that the block before it is free.  (The single address-sorted
 * free list this replaces made every AllocVec/FreeVec walk the heap; with
 * BlueFox's 600 MB of fragments its garbage collector all but stopped.) */
/* --sample N (qrx-os4): the running task's pc/lr every N million instructions */
unsigned long qrx_mos_sample_every;

#define PREV_FREE 1u
#define BSIZE(w) ((w) & ~15u)

static unsigned bin_of(uint32_t size)
{
    unsigned k = 0;
    if (size < 2048u)
        return size >> 4;                       /* 2..127: exactly that size */
    size >>= 11;
    while (size > 1u) {
        size >>= 1;
        k++;
    }
    k += 128u;
    return k < QRX_MOS_HEAP_BINS ? k : QRX_MOS_HEAP_BINS - 1u;
}

static void free_unlink(qrx_mos_t *m, uint32_t b)
{
    uint32_t prev = qrx_mos_rd32(m, b + 8), next = qrx_mos_rd32(m, b + 12);
    if (prev)
        qrx_mos_wr32(m, prev + 12, next);
    else
        m->bins[bin_of(BSIZE(qrx_mos_rd32(m, b)))] = next;
    if (next)
        qrx_mos_wr32(m, next + 8, prev);
}

/* b..b+size is free now (its neighbours are not) */
static void free_link(qrx_mos_t *m, uint32_t b, uint32_t size)
{
    unsigned k = bin_of(size);
    uint32_t head = m->bins[k], next = b + size;
    qrx_mos_wr32(m, b, size);                   /* (the block before a free one is in use) */
    qrx_mos_wr32(m, b + 4, MAGIC_FREE);
    qrx_mos_wr32(m, b + 8, 0);
    qrx_mos_wr32(m, b + 12, head);
    if (head)
        qrx_mos_wr32(m, head + 8, b);
    m->bins[k] = b;
    qrx_mos_wr32(m, b + size - 4u, size);       /* the boundary tag */
    if (next < m->heap_hi)
        qrx_mos_wr32(m, next, qrx_mos_rd32(m, next) | PREV_FREE);
}

/* b is in use now: the block after it learns that */
static void mark_used_next(qrx_mos_t *m, uint32_t b, uint32_t size)
{
    uint32_t next = b + size;
    if (next < m->heap_hi)
        qrx_mos_wr32(m, next, qrx_mos_rd32(m, next) & ~PREV_FREE);
}

static void heap_init(qrx_mos_t *m)
{
    memset(m->bins, 0, sizeof(m->bins));
    m->free_head = 0;
    free_link(m, m->heap_lo, m->heap_hi - m->heap_lo);
}

/* free memory in total and the largest free block (AvailMem) */
uint32_t qrx_mos_heap_avail(qrx_mos_t *m, uint32_t *largest)
{
    uint32_t total = 0, big = 0;
    unsigned k;
    for (k = 0; k < QRX_MOS_HEAP_BINS; k++) {
        uint32_t cur = m->bins[k], guard = 0;
        while (cur && guard++ < 1000000u) {
            uint32_t sz = BSIZE(qrx_mos_rd32(m, cur));
            total += sz;
            if (sz > big)
                big = sz;
            cur = qrx_mos_rd32(m, cur + 12);
        }
    }
    if (largest)
        *largest = big;
    return total;
}


uint32_t qrx_mos_alloc(qrx_mos_t *m, uint32_t size, uint32_t flags)
{
    uint32_t need;
    unsigned k;

    if (size > m->heap_hi - m->heap_lo) {
        fprintf(stderr, "[mos] out of memory: %u bytes wanted (heap %u)\n", size, m->heap_hi - m->heap_lo);
        return 0;
    }
    need = (size + HDR + 15u) & ~15u;
    if (need < 32u)
        need = 32u;
    for (k = bin_of(need); k < QRX_MOS_HEAP_BINS; k++) {
        uint32_t cur = m->bins[k];
        /* exact bins: any block fits; the others: the first that does */
        while (cur && BSIZE(qrx_mos_rd32(m, cur)) < need)
            cur = qrx_mos_rd32(m, cur + 12);
        if (cur) {
            uint32_t bsize = BSIZE(qrx_mos_rd32(m, cur));
            free_unlink(m, cur);
            if (bsize - need >= 32u) {
                free_link(m, cur + need, bsize - need);
                bsize = need;
            } else {
                mark_used_next(m, cur, bsize);
            }
            qrx_mos_wr32(m, cur, bsize);        /* (the block before a free one was in use) */
            qrx_mos_wr32(m, cur + 4, MAGIC_USED);
            qrx_mos_wr32(m, cur + 8, 0);
            qrx_mos_wr32(m, cur + 12, 0);
            m->heap_used += bsize;
            if (m->heap_used > m->heap_peak)
                m->heap_peak = m->heap_used;
            if (flags & MEMF_CLEAR)
                memset(m->mem + cur + HDR, 0, bsize - HDR);
            return cur + HDR;
        }
    }
    {
        static unsigned reported;
        if (reported++ < 8)
            fprintf(stderr, "[mos] out of memory: %u bytes wanted, %u of %u in use\n", size,
                    m->heap_used, m->heap_hi - m->heap_lo);
    }
    return 0;
}

uint32_t qrx_mos_alloc_size(qrx_mos_t *m, uint32_t addr)
{
    uint32_t b = addr - HDR;
    if (addr >= m->heap_lo + HDR && addr < m->heap_hi &&
        qrx_mos_rd32(m, b + 4) == MAGIC_ALIGNED)
        return qrx_mos_rd32(m, b);
    if (addr < m->heap_lo + HDR || addr >= m->heap_hi ||
        qrx_mos_rd32(m, b + 4) != MAGIC_USED)
        return 0;
    return BSIZE(qrx_mos_rd32(m, b)) - HDR;
}

/* An aligned block: a header of its own in front of the aligned address
 * (MAGIC_ALIGNED and the address of the real block, which frees it). */
uint32_t qrx_mos_alloc_aligned(qrx_mos_t *m, uint32_t size, uint32_t flags, uint32_t align)
{
    uint32_t raw, a;
    if (align <= 16u)
        return qrx_mos_alloc(m, size, flags);
    if (align & (align - 1u))
        return 0;
    raw = qrx_mos_alloc(m, size + align + HDR + 4u, flags);
    if (!raw)
        return 0;
    /* the real block's address sits in front of the header: header bytes
     * 8..15 stay free for the pool fields (AllocPooledAligned) */
    a = (raw + HDR + 4u + align - 1u) & ~(align - 1u);
    qrx_mos_wr32(m, a - HDR - 4, raw);
    qrx_mos_wr32(m, a - HDR, size);
    qrx_mos_wr32(m, a - HDR + 4, MAGIC_ALIGNED);
    qrx_mos_wr32(m, a - HDR + 8, 0);
    qrx_mos_wr32(m, a - HDR + 12, 0);
    return a;
}

/* AllocAbs: the block at addr (size bytes) out of the free block that holds it, cleared (for
 * programs linked to a fixed address too: AmigaOS 4's dynamically linked executables). The used block
 * starts at the 16-byte boundary at or before addr - HDR (or at the free block's start when the
 * piece before it would be too small to stand alone); when its data does not start at addr itself,
 * words 8 and 12 of its header mark it (MAGIC_ABS, addr), so that FreeMem(addr) finds it again.
 * Programs align their buffers this way: Forbid, AllocMem, FreeMem, AllocAbs at the aligned
 * address (CopyMemAIO's benchmarks). */
#define MAGIC_ABS 0x41425342u   /* "ABSB" */
uint32_t qrx_mos_alloc_abs(qrx_mos_t *m, uint32_t addr, uint32_t size)
{
    uint32_t f = m->heap_lo, bsize = 0, u, e;
    if (!size || addr < m->heap_lo + HDR || addr >= m->heap_hi || size > m->heap_hi - addr)
        return 0;
    while (f < m->heap_hi) {
        bsize = BSIZE(qrx_mos_rd32(m, f));
        if (bsize < 32u)
            return 0;                     /* a broken heap: no guesses */
        if (addr < f + bsize)
            break;
        f += bsize;
    }
    if (f >= m->heap_hi || qrx_mos_rd32(m, f + 4) != MAGIC_FREE)
        return 0;
    u = (addr - HDR) & ~15u;
    if (u < f || addr - HDR < f)
        return 0;
    if (u - f < 32u)
        u = f;
    e = (addr + size + 15u) & ~15u;
    if (e < addr || e > f + bsize)
        return 0;
    if (f + bsize - e < 32u)
        e = f + bsize;
    free_unlink(m, f);
    if (u > f)
        free_link(m, f, u - f);
    qrx_mos_wr32(m, u, (e - u) | (u > f ? PREV_FREE : 0u));
    qrx_mos_wr32(m, u + 4, MAGIC_USED);
    qrx_mos_wr32(m, u + 8, u + HDR != addr ? MAGIC_ABS : 0u);
    qrx_mos_wr32(m, u + 12, u + HDR != addr ? addr : 0u);
    if (e < f + bsize)
        free_link(m, e, f + bsize - e);
    else
        mark_used_next(m, u, e - u);
    m->heap_used += e - u;
    if (m->heap_used > m->heap_peak)
        m->heap_peak = m->heap_used;
    memset(m->mem + addr, 0, size);
    return addr;
}

/* the used block of an AllocAbs whose data does not start at addr, or 0 */
static uint32_t abs_block(qrx_mos_t *m, uint32_t addr)
{
    uint32_t b = m->heap_lo;
    while (b < m->heap_hi) {
        uint32_t bsize = BSIZE(qrx_mos_rd32(m, b));
        if (bsize < 32u)
            return 0;
        if (addr < b + bsize)
            return qrx_mos_rd32(m, b + 4) == MAGIC_USED && qrx_mos_rd32(m, b + 8) == MAGIC_ABS &&
                   qrx_mos_rd32(m, b + 12) == addr ? b : 0;
        b += bsize;
    }
    return 0;
}

void qrx_mos_dealloc(qrx_mos_t *m, uint32_t addr)
{
    uint32_t b, size;

    if (addr == 0)
        return;
    b = addr - HDR;
    if (addr >= m->heap_lo + HDR && addr < m->heap_hi &&
        qrx_mos_rd32(m, b + 4) == MAGIC_ALIGNED) {
        uint32_t raw = qrx_mos_rd32(m, b - 4);
        qrx_mos_wr32(m, b + 4, 0);
        qrx_mos_dealloc(m, raw);
        return;
    }
    if (addr < m->heap_lo + HDR || addr >= m->heap_hi ||
        qrx_mos_rd32(m, b + 4) != MAGIC_USED) {
        uint32_t ab = addr >= m->heap_lo && addr < m->heap_hi ? abs_block(m, addr) : 0;
        if (ab) {
            qrx_mos_wr32(m, ab + 8, 0);
            qrx_mos_wr32(m, ab + 12, 0);
            qrx_mos_dealloc(m, ab + HDR);
            return;
        }
        if (m->trace)
            qrx_mos_log(m, "free of a non-heap block 0x%08x ignored", addr);
        return;
    }
    {
        uint32_t w = qrx_mos_rd32(m, b), next;
        size = BSIZE(w);
        m->heap_used -= size;
        qrx_mos_wr32(m, b + 4, 0);
        next = b + size;
        if (next < m->heap_hi && qrx_mos_rd32(m, next + 4) == MAGIC_FREE) {    /* merge the next one */
            free_unlink(m, next);
            size += BSIZE(qrx_mos_rd32(m, next));
        }
        if (w & PREV_FREE) {                                                     /* and the one before */
            uint32_t psize = qrx_mos_rd32(m, b - 4u), p = b - psize;
            if (psize && p >= m->heap_lo && qrx_mos_rd32(m, p + 4) == MAGIC_FREE &&
                BSIZE(qrx_mos_rd32(m, p)) == psize) {
                free_unlink(m, p);
                b = p;
                size += psize;
            }
        }
        free_link(m, b, size);
    }
}

/* -------------------------------------------------------------- libraries */

static uint32_t make_library(qrx_mos_t *m, const qrx_mos_libdef_t *def,
                             uint32_t index)
{
    uint32_t max_lvo = 30u, i, neg, base, name;

    for (i = 0; i < def->nfuncs; i++) {
        uint32_t lvo = (uint32_t)(-(int32_t)def->funcs[i].lvo);
        if (lvo > max_lvo)
            max_lvo = lvo;
    }
    /* Room for vectors beyond the known ones: they still land in the
     * magic window and are reported as unknown instead of crashing. */
    max_lvo += 6u * 64u;
    neg = (max_lvo + 6u + 3u) & ~3u;
    base = qrx_mos_perm(m, neg + def->pos_size + 64u, 16);
    if (!base)
        return 0;
    base += neg;
    for (i = 6; i <= max_lvo; i += 6) {
        qrx_mos_wr16(m, base - i, 0x4EF9);
        qrx_mos_wr32(m, base - i + 2, QRX_MOS_MAGIC_LIB(index, i));
    }
    name = qrx_mos_perm_str(m, def->name);
    qrx_mos_wr8(m, base + 8, 9);          /* NT_LIBRARY */
    qrx_mos_wr32(m, base + 10, name);
    qrx_mos_wr8(m, base + 14, 0x06);      /* LIBF_SUMUSED | LIBF_CHANGED */
    qrx_mos_wr16(m, base + 16, (uint16_t)neg);
    qrx_mos_wr16(m, base + 18, (uint16_t)(def->pos_size < 34u ? 34u : def->pos_size));
    qrx_mos_wr16(m, base + 20, def->version);
    qrx_mos_wr16(m, base + 22, def->revision);
    qrx_mos_wr32(m, base + 24, name);
    if (strcmp(def->name, "ixemul.library") == 0)       /* the function table at base+36 */
        qrx_mos_ixemul_init(m, base, index);
    if (strcmp(def->name, "xadmaster.library") == 0)    /* the built-in clients */
        qrx_mos_xad_init(m);
    if (strcmp(def->name, "expansion.library") == 0) {   /* ExpansionBase->BoardList: empty */
        qrx_mos_wr32(m, base + 60, base + 64);
        qrx_mos_wr32(m, base + 64, 0);
        qrx_mos_wr32(m, base + 68, base + 60);
    }
    return base;
}

static void init_list(qrx_mos_t *m, uint32_t l, uint8_t type)
{
    qrx_mos_wr32(m, l, l + 4);
    qrx_mos_wr32(m, l + 4, 0);
    qrx_mos_wr32(m, l + 8, l);
    qrx_mos_wr8(m, l + 12, type);
}

static void add_tail(qrx_mos_t *m, uint32_t list, uint32_t node)
{
    uint32_t pred = qrx_mos_rd32(m, list + 8);
    qrx_mos_wr32(m, node, list + 4);
    qrx_mos_wr32(m, node + 4, pred);
    qrx_mos_wr32(m, pred, node);
    qrx_mos_wr32(m, list + 8, node);
}

/* MorphOS' struct ETask behind tc_ETask (34): Parent 20, UniqueID 24,
 * Children 28, MsgPort 52, PPCSPLower 90, PPCSPUpper 94 */
static void make_etask(qrx_mos_t *m, uint32_t task, uint32_t parent, uint32_t id)
{
    uint32_t e = qrx_mos_alloc(m, 192, 1u << 16);
    if (!e)
        return;
    qrx_mos_wr32(m, e + 20, parent);
    qrx_mos_wr32(m, e + 24, id);
    init_list(m, e + 28, 0);
    qrx_mos_wr8(m, e + 52 + 8, 4);           /* the ETask's MsgPort: NT_MSGPORT */
    qrx_mos_wr8(m, e + 52 + 14, 2);          /* PA_IGNORE */
    qrx_mos_wr32(m, e + 52 + 16, task);
    init_list(m, e + 52 + 20, 5);
    qrx_mos_wr32(m, e + 90, qrx_mos_rd32(m, task + 58));
    qrx_mos_wr32(m, e + 94, qrx_mos_rd32(m, task + 62));
    qrx_mos_wr32(m, task + 34, e);
}

uint32_t qrx_mos_find_lib(qrx_mos_t *m, const char *name, uint32_t version)
{
    uint32_t i;
    const char *slash = strrchr(name, '/');
    const char *colon = strrchr(name, ':');
    const char *base = name;

    if (slash)
        base = slash + 1;
    else if (colon)
        base = colon + 1;
    /* from the end: a library QRXOS3 adds (its datatypes.library for pictures) comes before
     * QRXMorphOS' own of the same name */
    for (i = m->nlibs; i-- > 0;) {
        if (strcmp(m->libs[i].def->name, base) == 0) {
            if (version > m->libs[i].def->version)
                return 0;
            return m->libs[i].base;
        }
    }
    return 0;
}

/* a library of the HLE's that is only a placeholder (qrx_mos_stubs.c: one unnamed vector, no
 * function): QRXOS3 opens a real 68k library of that name instead, when the system has one */
int qrx_mos_lib_is_stub(qrx_mos_t *m, const char *name)
{
    uint32_t i;
    const char *slash = strrchr(name, '/'), *colon = strrchr(name, ':');
    const char *base = slash ? slash + 1 : colon ? colon + 1 : name;
    for (i = 0; i < m->nlibs; i++)
        if (strcmp(m->libs[i].def->name, base) == 0)
            return m->libs[i].def->nfuncs == 1 && !m->libs[i].def->funcs[0].fn;
    return 0;
}

/* --------------------------------------------------------------- lifetime */

static uint64_t qrx_mos_stack_bytes;      /* stacks of the program's tasks (--heartbeat) */

qrx_mos_status_t qrx_mos_init(qrx_mos_t *m, uint32_t mem_size)
{
    uint32_t i;

    memset(m, 0, sizeof(*m));
    if (mem_size < 8u * 1024u * 1024u)
        mem_size = 8u * 1024u * 1024u;
    /* The guest's memory is reserved, not filled: only what the program touches becomes real
     * memory (QRX OS One 64's RAM comes from the host page by page), so the reservation can be
     * large.  The low area and the stacks are cleared here; heap blocks are cleared when a
     * program asks for that (MEMF_CLEAR), as on MorphOS. */
    m->mem = (uint8_t *)malloc(mem_size);
    if (!m->mem)
        return QRX_MOS_ERR_MEMORY;
    m->mem_size = mem_size;
    qrx_ppc_init(&m->ppc, m->mem, mem_size);
    m->ppc.real_hw = 1;
    m->ppc.access = mos_access;
    m->ppc.access_ctx = m;
#ifndef QRX_PPC_DEBUG                   /* (QRX_DBG_WATCH needs every write) */
    m->ppc.access_floor = LOW_PAGE;     /* mos_access allows everything above */
#endif

    m->brk = LOW_PAGE;
    m->stack_hi = mem_size;
    m->stack_lo = mem_size - QRX_MOS_STACK_SIZE;
    m->stack68k = m->stack_lo;                 /* 68k stack grows below */
    m->heap_lo = LOW_PAGE + PERM_SIZE;
    m->heap_hi = m->stack_lo - STACK68K_SIZE;
    memset(m->mem, 0, m->heap_lo + 64u);
    memset(m->mem + m->heap_hi, 0, mem_size - m->heap_hi);
    heap_init(m);

    /* Libraries; exec.library is first so its base is SysBase. */
    for (i = 0; i < qrx_mos_nlibraries + qrx_mos_nextra && i < QRX_MOS_MAX_LIBS; i++) {
        const qrx_mos_libdef_t *def = i < qrx_mos_nlibraries ? qrx_mos_libraries[i]
                                                             : qrx_mos_extra_libraries[i - qrx_mos_nlibraries];
        m->libs[i].def = def;
        m->libs[i].base = make_library(m, def, i);
        if (!m->libs[i].base)
            return QRX_MOS_ERR_MEMORY;
        m->nlibs++;
    }
    m->sysbase = m->libs[0].base;
    m->mem[4] = (uint8_t)(m->sysbase >> 24);
    m->mem[5] = (uint8_t)(m->sysbase >> 16);
    m->mem[6] = (uint8_t)(m->sysbase >> 8);
    m->mem[7] = (uint8_t)m->sysbase;
    {
        static const uint16_t lists[] = { 322, 336, 350, 364, 378, 392, 406, 420, 532 };
        static const uint8_t types[] = { 10, 8, 3, 2, 9, 4, 1, 1, 15 };
        uint32_t s = m->sysbase;
        for (i = 0; i < sizeof(lists) / sizeof(lists[0]); i++)
            init_list(m, s + lists[i], types[i]);
        init_list(m, s + 616, 0);
        qrx_mos_wr16(m, s + 296, 0x807F);  /* AttnFlags: 68010..68060, FPU */
        qrx_mos_wr8(m, s + 530, 50);       /* VBlankFrequency */
        qrx_mos_wr8(m, s + 531, 50);
        qrx_mos_wr32(m, s + 568, 709379);  /* EClockFrequency */
        qrx_mos_wr32(m, s + 62, m->heap_hi);   /* MaxLocMem */
        for (i = 0; i < m->nlibs; i++) {
            /* devices in DeviceList: AmigaOS 4 programs find timer.device's base there for ITimer */
            const char *n = m->libs[i].def->name;
            size_t nl = strlen(n);
            int dev = nl > 7 && !strcmp(n + nl - 7, ".device");
            if (dev)
                qrx_mos_wr8(m, m->libs[i].base + 8, 3);   /* NT_DEVICE */
            add_tail(m, s + (dev ? 350 : 378), m->libs[i].base);
        }
    }

    /* EmulHandle. */
    m->emul = qrx_mos_perm(m, QRX_MOS_EH_SIZE, 16);
    qrx_mos_wr32(m, m->emul + QRX_MOS_EH_A(7), m->stack68k - 16u);
    for (i = 0; i < 8; i++)
        qrx_mos_wr32(m, m->emul + 84u + i * 4u, QRX_MOS_MAGIC_SVC + i * 4u);
    {
        /* EmulHandle.SuperHandle (72): libnix finds SysBase 4096 bytes into it */
        uint32_t sh = qrx_mos_perm(m, 4096u + 64u, 16);
        qrx_mos_wr32(m, sh + 4096u, m->sysbase);
        qrx_mos_wr32(m, m->emul + 72u, sh);
    }

    /* Process and CLI. */
    m->process = qrx_mos_perm(m, 512, 16);
    m->cli = qrx_mos_perm(m, 128, 4);
    {
        uint32_t p = m->process;
        qrx_mos_wr8(m, p + 8, 13);              /* NT_PROCESS */
        qrx_mos_wr8(m, p + 15, 2);              /* TS_RUN */
        qrx_mos_wr32(m, p + 18, 0x0000FFFFu);   /* tc_SigAlloc */
        qrx_mos_wr32(m, p + 58, m->stack_lo);
        qrx_mos_wr32(m, p + 62, m->stack_hi);
        init_list(m, p + 74, 10);
        /* pr_MsgPort */
        qrx_mos_wr8(m, p + 92 + 8, 4);          /* NT_MSGPORT */
        qrx_mos_wr8(m, p + 92 + 15, 8);         /* SIGB_DOS */
        qrx_mos_wr32(m, p + 92 + 16, p);
        init_list(m, p + 92 + 20, 5);
        qrx_mos_wr32(m, p + 132, QRX_MOS_STACK_SIZE);
        qrx_mos_wr32(m, p + 144, m->stack_hi >> 2);
        qrx_mos_wr32(m, p + 172, m->cli >> 2);
        init_list(m, p + 208, 0);
        qrx_mos_wr32(m, m->sysbase + 276, p);   /* ThisTask */
        make_etask(m, p, 0, 1);
    }
    m->sig_alloc = 0x0000FFFFu;
    m->tasks[0].state = QRX_MOS_TASK_READY;
    m->tasks[0].emul = m->emul;
    m->tasks[0].process = m->process;
    m->tasks[0].sig_alloc = m->sig_alloc;
    m->cur = 0;
    m->ntasks = 1;
    qrx_mos_dos_init(m);
    return QRX_MOS_OK;
}

void qrx_mos_jit_flush(qrx_mos_t *m)
{
    qrx_ppc_door_flush();               /* the host's translations behind the PowerPC door too */
    a64_flush_gen++;
#ifdef QRX_MOS_JIT
    if (m->jit)
        qrx_jit64_flush((qrx_jit64_t *)m->jit);
#else
    (void)m;
#endif
}

void qrx_mos_jit_invalidate(qrx_mos_t *m, uint32_t addr, uint32_t len)
{
    qrx_ppc_door_invalidate(addr, len);  /* the host's translations behind the PowerPC door */
    if (host_a64)
        qrx_a64_invalidate(host_a64, addr, len);
#ifdef QRX_MOS_JIT
    if (m->jit)
        qrx_jit64_invalidate((qrx_jit64_t *)m->jit, addr, len);
#else
    (void)m; (void)addr; (void)len;
#endif
}

/* the JIT, the first time the program runs (after --nojit is known) */
static void jit_start(qrx_mos_t *m)
{
    static int tb_synced;
    if (!tb_synced) {
        tb_synced = 1;
        qrx_mos_sync_tb();
    }
#ifdef QRX_MOS_JIT
    void *arena;
    if (m->jit || m->no_jit || qrx_ppc_door_active())   /* the host runs the code: no arena */
        return;
    arena = malloc(JIT_ARENA);          /* AROS: no memory protection, executable */
    if (!arena)
        return;
    m->jit = qrx_jit64_new(arena, JIT_ARENA);
    if (!m->jit)
        free(arena);
#else
    (void)m;
#endif
}

void qrx_mos_jit_report(qrx_mos_t *m)
{
#ifdef QRX_MOS_JIT
    if (m->jit) {
        qrx_jit64_stats_t st;
        qrx_jit64_get_stats((qrx_jit64_t *)m->jit, &st);
        fprintf(stderr, "QRXMorphOS JIT: %u blocks (%u instructions), %u flushes, %u invalidated; ran %llu "
                        "instructions in %llu blocks, %llu in the interpreter; %u translations tried, %u table misses\n",
                st.blocks, st.translated_insns, st.flushes, st.invalidated, (unsigned long long)st.jit_insns,
                (unsigned long long)st.block_runs, (unsigned long long)st.interp_insns, st.tries, st.lookups_missed);
        {
            uint32_t ops[12], counts[12];
            unsigned k, n = qrx_jit64_top_interp((qrx_jit64_t *)m->jit, ops, counts, 12);
            fprintf(stderr, "  interpreted most:");
            for (k = 0; k < n; k++)
                fprintf(stderr, " %u/%u:%u", ops[k] >> 10, ops[k] & 1023u, counts[k]);
            fputc('\n', stderr);
        }
    }
#else
    (void)m;
#endif
}

void qrx_mos_jit_bench(qrx_mos_t *m)
{
#ifdef QRX_MOS_JIT
    static const uint32_t code[] = { 0x80830000u, 0x7C632214u, 0x2C030000u, 0x38A50001u, 0x90A30004u,
                                     0x5463103Au, 0x7C841A14u, 0x41820010u };
    uint32_t k, n = 0, bytes = 0, at = 0x200000u;
    struct timeval t0, t1;
    jit_start(m);
    if (!m->jit)
        return;
    for (k = 0; k < sizeof(code) / sizeof(code[0]); k++)
        qrx_mos_wr32(m, at + 4 * k, code[k]);
    gettimeofday(&t0, NULL);
    for (k = 0; k < 10000; k++) {
        if (k % 1000 == 0)
            qrx_jit64_flush((qrx_jit64_t *)m->jit);
        qrx_jit64_translate((qrx_jit64_t *)m->jit, &m->ppc, at, &n, &bytes);
    }
    gettimeofday(&t1, NULL);
    fprintf(stderr, "jitbench: 10000 translations of %u instructions (%u bytes) in %ld ms\n", n, bytes,
            (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_usec - t0.tv_usec) / 1000));
#else
    (void)m;
    fprintf(stderr, "jitbench: no JIT in this build\n");
#endif
}

static void jit_stop(qrx_mos_t *m)
{
#ifdef QRX_MOS_JIT
    if (m->jit) {
        /* (the arena stays allocated: it goes with the process) */
        qrx_jit64_free((qrx_jit64_t *)m->jit);
        m->jit = NULL;
    }
#else
    (void)m;
#endif
}

void qrx_mos_free(qrx_mos_t *m)
{
    jit_stop(m);
    qrx_mos_mui_cleanup(m);   /* MUI applications a stopped program left */
    qrx_mos_gui_cleanup(m);   /* closes windows a crashed program left open */
    qrx_mos_bridge_close(m);  /* native ARexx ports of this process */
    qrx_mos_socket_cleanup(m);
    qrx_mos_dos_cleanup(m);
    qrx_mos_reggae_cleanup(m);
    qrx_mos_native_free(m);
    free(m->mem);
    m->mem = NULL;
}

const char *qrx_mos_status_string(qrx_mos_status_t s)
{
    switch (s) {
    case QRX_MOS_OK: return "ok";
    case QRX_MOS_ERR_IO: return "cannot read the executable";
    case QRX_MOS_ERR_FORMAT: return "not a MorphOS PowerPC ELF executable";
    case QRX_MOS_ERR_ENCRYPTED:
        return "encrypted MorphOS executable container (needs MorphOS' own objdata.library)";
    case QRX_MOS_ERR_RELOC: return "unsupported or invalid relocation";
    case QRX_MOS_ERR_UNDEFINED: return "undefined symbol";
    case QRX_MOS_ERR_MEMORY: return "out of guest memory";
    }
    return "?";
}

int qrx_mos_assign(qrx_mos_t *m, const char *name, const char *host_path)
{
    uint32_t i;
    for (i = 0; i < m->nassigns; i++) {
        if (strcmp(m->assigns[i].name, name) == 0)
            break;
    }
    if (i == m->nassigns) {
        if (m->nassigns >= QRX_MOS_MAX_ASSIGNS)
            return 0;
        m->nassigns++;
    }
    snprintf(m->assigns[i].name, sizeof(m->assigns[i].name), "%s", name);
    snprintf(m->assigns[i].path, sizeof(m->assigns[i].path), "%s", host_path);
    return 1;
}

/* ------------------------------------------------------------- ELF loader */

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

int qrx_mos_is_encrypted(const uint8_t *data, uint32_t size)
{
    uint32_t shoff, shnum, end;
    if (size < 52 || memcmp(data, "\177ELF", 4) != 0)
        return size >= 4 && memcmp(data, "\177MOS", 4) == 0;
    shoff = be32(data + 32);
    shnum = be16(data + 48);
    end = shoff + shnum * 40u;
    /* The section table normally ends the object; a "\x7fMOS" block right
     * after it is the encrypted payload of a protected executable. */
    while (end + 4 <= size && end < shoff + shnum * 40u + 16u) {
        if (memcmp(data + end, "\177MOS", 4) == 0)
            return 1;
        end++;
    }
    return 0;
}

#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHF_ALLOC 2
#define SHF_EXECINSTR 4
#define SHN_UNDEF 0
#define SHN_ABS 0xFFF1
#define SHN_COMMON 0xFFF2

static int set_error(qrx_mos_t *m, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof(m->error), fmt, ap);
    va_end(ap);
    return 0;
}

qrx_mos_status_t qrx_mos_load(qrx_mos_t *m, const uint8_t *d, uint32_t size)
{
    uint32_t shoff, shnum, shentsize, shstrndx, i;
    uint32_t symtab = 0, symcount = 0, strtab_off = 0, strtab_size = 0;
    uint32_t *symval = NULL;
    uint8_t *undef = NULL;   /* undefined symbols: an error only where a relocation uses one */
    const uint8_t *sh, *shstr;
    uint32_t shstr_size;
    uint32_t first_exec = 0xFFFFFFFFu;
    uint32_t sdata = 0, prev_seg = 0;
    qrx_mos_status_t status = QRX_MOS_OK;

    if (size < 52 || memcmp(d, "\177ELF", 4) != 0 || d[4] != 1 || d[5] != 2) {
        if (qrx_mos_is_encrypted(d, size))
            return QRX_MOS_ERR_ENCRYPTED;
        set_error(m, "not an ELF32 big-endian object");
        return QRX_MOS_ERR_FORMAT;
    }
    if (be16(d + 16) != 1 || be16(d + 18) != 20) {
        set_error(m, "ELF type %u machine %u (need ET_REL, EM_PPC)",
                  be16(d + 16), be16(d + 18));
        return QRX_MOS_ERR_FORMAT;
    }
    shoff = be32(d + 32);
    shentsize = be16(d + 46);
    shnum = be16(d + 48);
    shstrndx = be16(d + 50);
    if (shentsize != 40 || shnum == 0 || shnum > QRX_MOS_MAX_SECTIONS ||
        shoff > size || shnum * 40u > size - shoff || shstrndx >= shnum) {
        set_error(m, "bad section header table");
        return QRX_MOS_ERR_FORMAT;
    }
    sh = d + shoff;
    if (be32(sh + shstrndx * 40 + 16) > size ||
        be32(sh + shstrndx * 40 + 20) > size - be32(sh + shstrndx * 40 + 16)) {
        set_error(m, "bad section name table");
        return QRX_MOS_ERR_FORMAT;
    }
    shstr = d + be32(sh + shstrndx * 40 + 16);
    shstr_size = be32(sh + shstrndx * 40 + 20);

    /* Load SHF_ALLOC sections. */
    m->nsec = shnum;
    for (i = 0; i < shnum; i++) {
        const uint8_t *s = sh + i * 40;
        uint32_t name = be32(s), type = be32(s + 4), flags = be32(s + 8);
        uint32_t off = be32(s + 16), ssize = be32(s + 20);
        uint32_t align = be32(s + 32);
        qrx_mos_section_t *sec = &m->sec[i];

        sec->type = type;
        sec->flags = flags;
        sec->size = ssize;
        if (name < shstr_size)
            snprintf(sec->name, sizeof(sec->name), "%.*s",
                     (int)strnlen((const char *)shstr + name, shstr_size - name),
                     (const char *)shstr + name);
        if (type == SHT_SYMTAB) {
            uint32_t link = be32(s + 24);
            if (off > size || ssize > size - off || link >= shnum)
                return QRX_MOS_ERR_FORMAT;
            symtab = off;
            symcount = ssize / 16u;
            strtab_off = be32(sh + link * 40 + 16);
            strtab_size = be32(sh + link * 40 + 20);
            if (strtab_off > size || strtab_size > size - strtab_off)
                return QRX_MOS_ERR_FORMAT;
        }
        if (!(flags & SHF_ALLOC) || ssize == 0)
            continue;
        if (type != SHT_NOBITS && (off > size || ssize > size - off)) {
            set_error(m, "section %s outside the file", sec->name);
            return QRX_MOS_ERR_FORMAT;
        }
        if (align < 16)
            align = 16;
        {
            /* Like a segment of a seglist, every section has 8 bytes in front
             * of it: its size including those 8, and the BPTR to the next
             * segment.  MorphOS' libnix finds the end of .ctdt that way. */
            uint32_t raw = qrx_mos_alloc(m, ssize + 8u + align, MEMF_CLEAR);
            sec->base = raw ? (raw + 8u + align - 1u) & ~(align - 1u) : 0;
            if (sec->base) {
                qrx_mos_wr32(m, sec->base - 8u, ssize + 8u);
                if (prev_seg)
                    qrx_mos_wr32(m, prev_seg - 4u, (sec->base - 4u) >> 2);
                prev_seg = sec->base;
            }
        }
        if (!sec->base) {
            set_error(m, "no guest memory for %s (%u bytes)", sec->name, ssize);
            return QRX_MOS_ERR_MEMORY;
        }
        if (type != SHT_NOBITS)
            memcpy(m->mem + sec->base, d + off, ssize);
        if (getenv("QRX_MOS_SECTIONS") && i == 1)   /* (where the host code is: for crash addresses) */
            fprintf(stderr, "[sections] host qrx_mos_find_lib at %p\n", (void *)qrx_mos_find_lib);
        if (getenv("QRX_MOS_SECTIONS"))
            fprintf(stderr, "[sections] %u %s at %08x size %08x file %08x\n",
                    i, sec->name, sec->base, ssize, off);
        if ((flags & SHF_EXECINSTR) && first_exec == 0xFFFFFFFFu)
            first_exec = i;
        if (!sdata && (strcmp(sec->name, ".sdata") == 0 ||
                       strcmp(sec->name, ".sbss") == 0))
            sdata = sec->base;
    }
    if (first_exec == 0xFFFFFFFFu) {
        set_error(m, "no executable section");
        return QRX_MOS_ERR_FORMAT;
    }
    m->entry = m->sec[first_exec].base;
    m->sda_base = sdata ? sdata + 0x8000u : 0;

    /* Symbols. */
    if (symcount) {
        symval = (uint32_t *)calloc(symcount, sizeof(uint32_t));
        undef = (uint8_t *)calloc(symcount, 1);
        if (!symval || !undef) {
            free(symval);
    free(undef);
            free(undef);
            return QRX_MOS_ERR_MEMORY;
        }
    }
    for (i = 1; i < symcount; i++) {
        const uint8_t *s = d + symtab + i * 16u;
        uint32_t name = be32(s), value = be32(s + 4), ssize = be32(s + 8);
        uint8_t info = s[12];
        uint16_t shndx = be16(s + 14);
        const char *nm = name < strtab_size ? (const char *)d + strtab_off + name : "";

        if (strcmp(nm, "__abox__") == 0)
            m->has_abox = 1;
        if (shndx == SHN_ABS) {
            symval[i] = value;
        } else if (shndx == SHN_COMMON) {
            uint32_t a = qrx_mos_alloc(m, ssize ? ssize : 4, MEMF_CLEAR);
            if (!a) {
                status = QRX_MOS_ERR_MEMORY;
                goto out;
            }
            symval[i] = a;
        } else if (shndx == SHN_UNDEF) {
            if (strcmp(nm, "_SDA_BASE_") == 0) {
                symval[i] = m->sda_base;
            } else if ((info >> 4) == 2) { /* STB_WEAK */
                symval[i] = 0;
            } else {
                /* dopus5.library lists __start without referring to it */
                symval[i] = 0;
                undef[i] = 1;
            }
        } else if (shndx < shnum) {
            symval[i] = m->sec[shndx].base + value;
            if (strcmp(nm, "_SDA_BASE_") == 0)
                m->sda_base = symval[i];
        }
        if ((info & 0xF) == 2 && (info >> 4) == 1 &&
            (strcmp(nm, "__startup") == 0 || strcmp(nm, "_start") == 0) &&
            shndx < shnum && m->sec[shndx].base)
            m->entry = symval[i];
    }

    /* Relocations. */
    for (i = 0; i < shnum; i++) {
        const uint8_t *s = sh + i * 40;
        uint32_t off = be32(s + 16), ssize = be32(s + 20);
        uint32_t target = be32(s + 28), j, n;
        uint32_t tbase;

        if (be32(s + 4) != SHT_RELA)
            continue;
        if (target >= shnum || !m->sec[target].base)
            continue;
        if (off > size || ssize > size - off) {
            status = QRX_MOS_ERR_FORMAT;
            goto out;
        }
        tbase = m->sec[target].base;
        n = ssize / 12u;
        for (j = 0; j < n; j++) {
            const uint8_t *r = d + off + j * 12u;
            uint32_t roff = be32(r), info = be32(r + 4);
            int32_t addend = (int32_t)be32(r + 8);
            uint32_t sym = info >> 8, type = info & 0xFF;
            uint32_t P = tbase + roff, S, V, insn;
            int32_t delta;

            if (roff > m->sec[target].size - 1u || sym >= symcount) {
                set_error(m, "relocation %u of %s out of range", j,
                          m->sec[target].name);
                status = QRX_MOS_ERR_RELOC;
                goto out;
            }
            if (undef[sym] && type != 0) {
                const uint8_t *s = d + symtab + sym * 16u;
                uint32_t name = be32(s);
                set_error(m, "undefined symbol %s",
                          name < strtab_size ? (const char *)d + strtab_off + name : "");
                status = QRX_MOS_ERR_UNDEFINED;
                goto out;
            }
            S = symval[sym];
            V = S + (uint32_t)addend;
            delta = (int32_t)(V - P);
            switch (type) {
            case 0: /* R_PPC_NONE */
                break;
            case 1:  /* R_PPC_ADDR32 */
            case 24: /* R_PPC_UADDR32 */
                qrx_mos_wr32(m, P, V);
                break;
            case 2: /* R_PPC_ADDR24 */
                insn = qrx_mos_rd32(m, P);
                qrx_mos_wr32(m, P, (insn & ~0x03FFFFFCu) | (V & 0x03FFFFFCu));
                break;
            case 3:  /* R_PPC_ADDR16 */
            case 25: /* R_PPC_UADDR16 */
            case 4:  /* R_PPC_ADDR16_LO */
                qrx_mos_wr16(m, P, (uint16_t)V);
                break;
            case 5: /* R_PPC_ADDR16_HI */
                qrx_mos_wr16(m, P, (uint16_t)(V >> 16));
                break;
            case 6: /* R_PPC_ADDR16_HA */
                qrx_mos_wr16(m, P, (uint16_t)((V + 0x8000u) >> 16));
                break;
            case 7: case 8: case 9: /* R_PPC_ADDR14* */
                insn = qrx_mos_rd32(m, P);
                qrx_mos_wr32(m, P, (insn & ~0xFFFCu) | (V & 0xFFFCu));
                break;
            case 10: /* R_PPC_REL24 */
            case 18: /* R_PPC_PLTREL24 */
            case 23: /* R_PPC_LOCAL24PC */
                if (delta < -0x2000000 || delta >= 0x2000000) {
                    set_error(m, "branch out of range at 0x%08x", P);
                    status = QRX_MOS_ERR_RELOC;
                    goto out;
                }
                insn = qrx_mos_rd32(m, P);
                qrx_mos_wr32(m, P, (insn & ~0x03FFFFFCu) |
                                       ((uint32_t)delta & 0x03FFFFFCu));
                break;
            case 11: case 12: case 13: /* R_PPC_REL14* */
                if (delta < -0x8000 || delta >= 0x8000) {
                    set_error(m, "conditional branch out of range at 0x%08x", P);
                    status = QRX_MOS_ERR_RELOC;
                    goto out;
                }
                insn = qrx_mos_rd32(m, P);
                qrx_mos_wr32(m, P, (insn & ~0xFFFCu) | ((uint32_t)delta & 0xFFFCu));
                break;
            case 26: /* R_PPC_REL32 */
                qrx_mos_wr32(m, P, (uint32_t)delta);
                break;
            case 32: /* R_PPC_SDAREL16 */
                qrx_mos_wr16(m, P, (uint16_t)(V - m->sda_base));
                break;
            case 109: /* R_PPC_EMB_SDA21 */
                insn = qrx_mos_rd32(m, P);
                qrx_mos_wr32(m, P, (insn & 0xFFE00000u) | (13u << 16) |
                                       ((V - m->sda_base) & 0xFFFFu));
                break;
            case 250: /* R_PPC_REL16_LO */
                qrx_mos_wr16(m, P, (uint16_t)delta);
                break;
            case 251: /* R_PPC_REL16_HI */
                qrx_mos_wr16(m, P, (uint16_t)((uint32_t)delta >> 16));
                break;
            case 252: /* R_PPC_REL16_HA */
                qrx_mos_wr16(m, P, (uint16_t)(((uint32_t)delta + 0x8000u) >> 16));
                break;
            default:
                set_error(m, "relocation type %u in %s", type, m->sec[target].name);
                status = QRX_MOS_ERR_RELOC;
                goto out;
            }
            m->relocs++;
        }
    }
out:
    free(symval);
    return status;
}

/* -------------------------------------------------------------- run loop */

/* A library's vector -> its function: a table indexed by -lvo / 6, built once per library
 * (the linear search through exec's 150 entries ran on every call) */
static const qrx_mos_func_t *find_func(const qrx_mos_libdef_t *def, int32_t lvo)
{
    static struct { const qrx_mos_libdef_t *def; const qrx_mos_func_t **lut; uint32_t n; } cache[128];
    uint32_t i, h = (uint32_t)(((uintptr_t)def >> 4) % 128u), k;
    for (k = 0; k < 128; k++, h = (h + 1u) % 128u) {
        if (cache[h].def == def)
            break;
        if (!cache[h].def) {                       /* the first call into this library */
            uint32_t n = 0;
            for (i = 0; i < def->nfuncs; i++)
                if (def->funcs[i].lvo < 0 && def->funcs[i].lvo % 6 == 0 && (uint32_t)(-def->funcs[i].lvo / 6) + 1u > n)
                    n = (uint32_t)(-def->funcs[i].lvo / 6) + 1u;
            cache[h].lut = (const qrx_mos_func_t **)calloc(n ? n : 1u, sizeof(*cache[h].lut));
            if (!cache[h].lut)
                break;
            for (i = def->nfuncs; i-- > 0;)        /* (the first entry of a vector wins, as before) */
                if (def->funcs[i].lvo < 0 && def->funcs[i].lvo % 6 == 0)
                    cache[h].lut[-def->funcs[i].lvo / 6] = &def->funcs[i];
            cache[h].n = n;
            cache[h].def = def;
            break;
        }
    }
    if (k < 128 && cache[h].def == def) {
        if (lvo < 0 && lvo % 6 == 0 && (uint32_t)(-lvo / 6) < cache[h].n)
            return cache[h].lut[-lvo / 6];
        if (lvo < 0 && lvo % 6 == 0)
            return NULL;
    }
    for (i = 0; i < def->nfuncs; i++) {            /* odd vectors, or the cache is full */
        if (def->funcs[i].lvo == lvo)
            return &def->funcs[i];
    }
    return NULL;
}

/* QRX_MOS_CALLSTATS: calls and host time per function, the most frequent and the slowest at
 * exit, and every 20 s while the program runs (a guest run often ends without an exit) */
static struct { const qrx_mos_libdef_t *def; int32_t lvo; uint32_t n; uint64_t us; } callstat[4096];
static int callstat_on = -1;

static uint64_t callstat_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000u + (uint64_t)tv.tv_usec;
}

static void callstat_report(void)
{
    static uint8_t done[4096];
    unsigned i, k;
    memset(done, 0, sizeof(done));
    for (k = 0; k < 30; k++) {
        unsigned best = 4096;
        for (i = 0; i < 4096; i++)
            if (callstat[i].n && !done[i] && (best == 4096 || callstat[i].n > callstat[best].n))
                best = i;
        if (best == 4096)
            break;
        done[best] = 1;
        fprintf(stderr, "[calls] %10u %10llu us %s/%s\n", callstat[best].n, (unsigned long long)callstat[best].us,
                callstat[best].def->name, qrx_mos_lvo_name(callstat[best].def->name, callstat[best].lvo));
    }
    memset(done, 0, sizeof(done));
    for (k = 0; k < 30; k++) {
        unsigned best = 4096;
        for (i = 0; i < 4096; i++)
            if (callstat[i].n && !done[i] && (best == 4096 || callstat[i].us > callstat[best].us))
                best = i;
        if (best == 4096 || !callstat[best].us)
            break;
        done[best] = 1;
        fprintf(stderr, "[time]  %10llu us %10u %s/%s\n", (unsigned long long)callstat[best].us, callstat[best].n,
                callstat[best].def->name, qrx_mos_lvo_name(callstat[best].def->name, callstat[best].lvo));
    }
    fflush(stderr);
}

static int callstat_add(const qrx_mos_libdef_t *def, int32_t lvo)
{
    unsigned h = ((unsigned)(uintptr_t)def * 31u + (unsigned)lvo * 2654435761u) >> 20 & 4095u, n;
    for (n = 0; n < 4096; n++, h = (h + 1) & 4095u) {
        if (callstat[h].def == def && callstat[h].lvo == lvo) {
            callstat[h].n++;
            return (int)h;
        }
        if (!callstat[h].def) {
            callstat[h].def = def;
            callstat[h].lvo = lvo;
            callstat[h].n = 1;
            return (int)h;
        }
    }
    return -1;
}

static uint32_t lib_call_do(qrx_mos_t *m, uint32_t libi, int32_t lvo);

static uint32_t lib_call(qrx_mos_t *m, uint32_t libi, int32_t lvo)
{
    static uint64_t next_report;
    uint64_t t0;
    uint32_t r;
    int h;
    if (callstat_on < 0) {
        callstat_on = getenv("QRX_MOS_CALLSTATS") != NULL;
        if (callstat_on)
            atexit(callstat_report);
    }
    if (!callstat_on)
        return lib_call_do(m, libi, lvo);
    h = callstat_add(m->libs[libi].def, lvo);
    t0 = callstat_us();
    r = lib_call_do(m, libi, lvo);
    if (h >= 0)
        callstat[h].us += callstat_us() - t0;    /* (nested calls count in their caller too) */
    if (t0 > next_report) {
        if (next_report)
            callstat_report();
        next_report = t0 + 20000000u;
    }
    return r;
}

static uint32_t lib_call_do(qrx_mos_t *m, uint32_t libi, int32_t lvo)
{
    qrx_mos_lib_t *lib = &m->libs[libi];
    const qrx_mos_func_t *f = find_func(lib->def, lvo);
    uint32_t r;

    lib->calls++;
    m->lib_calls++;
    if (m->lib_override && m->lib_override(m, libi, lvo, &r))
        return r;
    if (!f || !f->fn) {
        lib->unknown++;
        if (f && f->sysv)
            qrx_mos_log(m, "%s LVO %d (%s) not implemented (r3=%08x r4=%08x r5=%08x r6=%08x) from 0x%08x",
                        lib->def->name, (int)lvo, f->name, m->ppc.cpu.gpr[3], m->ppc.cpu.gpr[4],
                        m->ppc.cpu.gpr[5], m->ppc.cpu.gpr[6], m->ppc.cpu.lr);
        else
            qrx_mos_log(m, "%s LVO %d (%s) not implemented (D0=%08x D1=%08x A0=%08x A1=%08x) from 0x%08x",
                        lib->def->name, (int)lvo, f && f->name[0] ? f->name : qrx_mos_lvo_name(lib->def->name, lvo),
                        QRX_D(0), QRX_D(1), QRX_A(0), QRX_A(1), m->ppc.cpu.lr);
        return 0;
    }
    {
        /* --tracelib: only these libraries' calls (a comma separated list) */
        int was = m->trace;
        if (!was && m->tracelib[0] && strstr(m->tracelib, lib->def->name))
            m->trace = 1;
        if (!was && qrx_mos_tracefn(f->name))
            m->trace = 1;
        if (!was && m->trace_left > 0 && m->cur == m->trace_task) {
            m->trace = 1;
            m->trace_left--;
        }
        if (m->trace && f->sysv)
            qrx_mos_log(m, "%s/%s (SysV) r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x",
                        lib->def->name, f->name, QRX_R(4), QRX_R(5), QRX_R(6), QRX_R(7), QRX_R(8));
        else if (m->trace)
            qrx_mos_log(m, "%s/%s D0=%08x D1=%08x D2=%08x A0=%08x A1=%08x A2=%08x D3=%08x D4=%08x lr=%08x lr2=%08x",
                        lib->def->name, f->name, QRX_D(0), QRX_D(1), QRX_D(2),
                        QRX_A(0), QRX_A(1), QRX_A(2), QRX_D(3), QRX_D(4), m->ppc.cpu.lr,
                        qrx_mos_rd32(m, qrx_mos_rd32(m, m->ppc.cpu.gpr[1]) + 4));
        r = f->fn(m);
        if (m->trace)
            qrx_mos_log(m, "  -> %08x%s", r, f->sysv ? " (SysV)" : "");
        m->trace = was;
        return r;
    }
    if (m->trace)
        qrx_mos_log(m, "  -> %08x%s", r, f->sysv ? " (SysV)" : "");
    return r;
}

/* the MorphOS name of a vector (qrx_mos_names.h), for messages */
const char *qrx_mos_lvo_name(const char *lib, int32_t lvo)
{
    size_t i;
    for (i = 0; i < sizeof(qrx_mos_names) / sizeof(qrx_mos_names[0]); i++)
        if (qrx_mos_names[i].lvo == lvo && strcmp(qrx_mos_names[i].lib, lib) == 0)
            return qrx_mos_names[i].name;
    return "?";
}

static int find_lib_by_base(qrx_mos_t *m, uint32_t base)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++) {
        if (m->libs[i].base == base)
            return (int)i;
    }
    return -1;
}

static void stop(qrx_mos_t *m, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof(m->error), fmt, ap);
    va_end(ap);
    m->exited = 2;
}

static uint32_t service(qrx_mos_t *m, uint32_t svc)
{
    switch (svc) {
    case QRX_MOS_SVC_SPARE0:            /* a Process.mui task starts (qrx_mos_mui.c) */
        return qrx_mos_mui_process_entry(m);
    case QRX_MOS_SVC_CALLDIRECTOS: {
        uint32_t base = QRX_A(6);
        int32_t lvo = (int32_t)m->ppc.cpu.gpr[3];
        int li = find_lib_by_base(m, base);
        uint32_t r;
        if (li < 0 && lvo < 0 && base > (uint32_t)-lvo && qrx_mos_valid(m, base + (uint32_t)lvo, 6) &&
            qrx_mos_rd16(m, base + (uint32_t)lvo) == 0x4EF9) {
            /* a base with a vector taken from an HLE library (input.device's PeekQualifier
             * from qrx-input.hle): that library answers */
            uint32_t t = qrx_mos_rd32(m, base + (uint32_t)lvo + 2);
            if (t >= QRX_MOS_MAGIC_BASE && t < QRX_MOS_MAGIC_SVC && (t & 0xFFFFu) == (uint32_t)-lvo &&
                ((t >> 16) & 0x0FFFu) < m->nlibs)
                li = (int)((t >> 16) & 0x0FFFu);
        }
        if (li < 0) {
            if (qrx_mos_native_call(m, base, lvo, &r)) {   /* a library loaded from a file */
                if (!m->exited)
                    qrx_mos_setreg(m, QRX_MOS_EH_D(0), r);
                return r;
            }
            stop(m, "EmulCallDirectOS(%d) on unknown library base 0x%08x (lr 0x%08x)",
                 (int)lvo, base, m->ppc.cpu.lr);
            return 0;
        }
        r = lib_call(m, (uint32_t)li, lvo);
        if (!m->block && !m->jumped) /* a blocked call is re-run: keep its registers */
            qrx_mos_setreg(m, QRX_MOS_EH_D(0), r);
        return r;
    }
    case QRX_MOS_SVC_STACKRET: {
        /* the function NewPPCStackSwap ran returned: back to the old stack
         * (the frame below the new stack's pointer holds what it replaced) */
        uint32_t f = m->ppc.cpu.gpr[1], task = m->tasks[m->cur].process;
        m->ppc.cpu.lr = qrx_mos_rd32(m, f + 8);
        qrx_mos_wr32(m, task + 58, qrx_mos_rd32(m, f + 16));
        qrx_mos_wr32(m, task + 62, qrx_mos_rd32(m, f + 20));
        m->ppc.cpu.gpr[1] = qrx_mos_rd32(m, f + 12);
        qrx_mos_setreg(m, QRX_MOS_EH_D(0), m->ppc.cpu.gpr[3]);
        return m->ppc.cpu.gpr[3];
    }
    case QRX_MOS_SVC_CALLDIRECT68K: {
        uint32_t regs[15], i;
        for (i = 0; i < 15; i++)
            regs[i] = qrx_mos_reg(m, i * 4u);
        return qrx_mos_call_68k(m, m->ppc.cpu.gpr[3], regs);
    }
    default:
        stop(m, "EmulHandle service 0x%02x not supported (lr 0x%08x)", svc,
             m->ppc.cpu.lr);
        return 0;
    }
}


void qrx_mos_stop(qrx_mos_t *m, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof(m->error), fmt, ap);
    va_end(ap);
    m->exited = 2;
}

uint32_t qrx_mos_lib_call(qrx_mos_t *m, uint32_t libi, int32_t lvo)
{
    if (libi >= m->nlibs)
        return 0;
    return lib_call(m, libi, lvo);
}

/* ------------------------------------------------------------------ tasks */

/* QRXOS3: the return address a 68k program or task starts with. On AmigaOS it points into
 * dos.library's code, and some programs read it (ATcad's startup parses 8(sp) as the command
 * line): a JMP to the exit service in guest memory instead of the service address itself. */
static uint32_t exit68(qrx_mos_t *m)
{
    if (!m->exit68) {
        m->exit68 = qrx_mos_perm(m, 8, 4);
        if (!m->exit68)
            return QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
        qrx_mos_wr16(m, m->exit68, 0x4EF9u);
        qrx_mos_wr32(m, m->exit68 + 2u, QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT);
        qrx_mos_wr16(m, m->exit68 + 6u, 0x4E71u);
    }
    return m->exit68;
}

uint64_t qrx_mos_now_ms(void)
{
    struct timeval tv;
#if defined(__AROS__) && defined(__m68k64__)
    /* the 68100EC64 board's monotonic microsecond clock: one read, where gettimeofday went
     * through timer.device (semaphores, Disable) a few times per library call. Only times
     * between two calls are taken from here; dates come from gettimeofday. */
    static int board = -1;
    if (board < 0)
        board = *(volatile uint64_t *)0xFFFFFFFF00000000UL == 0x5152584543363442ULL;   /* "QRXEC64B" */
    if (board)
        return *(volatile uint64_t *)(0xFFFFFFFF00000000UL + 0x0300u) / 1000u;   /* QEC64_CLOCK_US */
#endif
    /* (timer.device's GetSysTime instead measured slower inside QRX OS One 64) */
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
}

int qrx_mos_task_index(qrx_mos_t *m, uint32_t task)
{
    uint32_t i;
    for (i = 0; i < QRX_MOS_MAX_TASKS; i++) {
        if (m->tasks[i].state != QRX_MOS_TASK_FREE && m->tasks[i].process == task)
            return (int)i;
    }
    return -1;
}

static void save_task(qrx_mos_t *m)
{
    qrx_mos_task_t *t = &m->tasks[m->cur];
    t->cpu = m->ppc.cpu;
    t->emul = m->emul;
    t->process = m->process;
    t->sig_alloc = m->sig_alloc;
    t->sig_recvd = m->sig_recvd;
    t->forbid = m->forbid;
    if (m->tdnest_at)
        t->tdnest = (uint8_t)(qrx_mos_rd8(m, m->tdnest_at) + 1u);
    t->io_err = m->io_err;
    t->cur_dir = m->cur_dir;
}

static void load_task(qrx_mos_t *m, int i)
{
    qrx_mos_task_t *t = &m->tasks[i];
    m->cur = i;
    m->ppc.cpu = t->cpu;
    m->ppc.resv_valid = 0;
    m->emul = t->emul;
    m->process = t->process;
    m->sig_alloc = t->sig_alloc;
    m->sig_recvd = t->sig_recvd;
    m->forbid = t->forbid;
    if (m->tdnest_at)
        qrx_mos_wr8(m, m->tdnest_at, (uint8_t)(t->tdnest - 1u));
    m->io_err = t->io_err;
    m->cur_dir = t->cur_dir;
    qrx_mos_wr32(m, m->sysbase + 276, m->process); /* ThisTask */
    qrx_mos_wr8(m, m->process + 15, 2);           /* TS_RUN */
}

static void wake_if_signalled(qrx_mos_t *m, int i)
{
    qrx_mos_task_t *t = &m->tasks[i];
    if (t->state == QRX_MOS_TASK_WAIT && (t->sig_recvd & t->sig_wait)) {
        t->state = QRX_MOS_TASK_READY;
        t->wake_ms = 0;
    }
}

void qrx_mos_signal(qrx_mos_t *m, uint32_t task, uint32_t sigs)
{
    int i = qrx_mos_task_index(m, task);
    if (i < 0)
        return;
    if (i == m->cur) {
        m->sig_recvd |= sigs;
        qrx_mos_wr32(m, task + 26, m->sig_recvd);
        /* the current task may be the one that blocked while the scheduler looks for the next
         * (its state was saved): there the signal must wake it too */
        m->tasks[i].sig_recvd |= sigs;
        wake_if_signalled(m, i);
        return;
    }
    m->tasks[i].sig_recvd |= sigs;
    qrx_mos_wr32(m, task + 26, m->tasks[i].sig_recvd);
    wake_if_signalled(m, i);
}

void qrx_mos_sem_released(qrx_mos_t *m, uint32_t sem)
{
    uint32_t i;
    for (i = 0; i < QRX_MOS_MAX_TASKS; i++) {
        if (m->tasks[i].state == QRX_MOS_TASK_SEM && m->tasks[i].wait_obj == sem)
            m->tasks[i].state = QRX_MOS_TASK_READY;
    }
}

int qrx_mos_can_block(qrx_mos_t *m)
{
    /* QRXOS3: a blocked 68k call simply runs again, even with one task (the scheduler waits) */
    if (m->cpu68_run)
        return m->depth == 0;
    /* AmigaOS 4 programs (QRXOS4, ext_magic) run their own code at depth 1 */
    return (m->depth == 0 || (m->ext_magic && m->depth == 1)) && m->ntasks > 1;
}

static void free_task(qrx_mos_t *m, int i)
{
    qrx_mos_task_t *t = &m->tasks[i];
    if (t->stack)
        qrx_mos_dealloc(m, t->stack);
    qrx_mos_wr8(m, t->process + 15, 6); /* TS_REMOVED */
    memset(t, 0, sizeof(*t));
    m->ntasks--;
}

void qrx_mos_end_task(qrx_mos_t *m, int index)
{
    if (index == m->cur)
        m->block = BLOCK_END;
    else if (index > 0)
        free_task(m, index);
}

uint32_t qrx_mos_spawn(qrx_mos_t *m, uint32_t code, uint32_t task,
                       const char *name, uint32_t stack_size, uint32_t sp)
{
    uint32_t i, emul, stack = 0, func = code;
    qrx_mos_task_t *t;

    for (i = 1; i < QRX_MOS_MAX_TASKS; i++)
        if (m->tasks[i].state == QRX_MOS_TASK_FREE)
            break;
    if (i == QRX_MOS_MAX_TASKS) {
        qrx_mos_log(m, "new task \"%s\": all %u task slots in use", name ? name : "", QRX_MOS_MAX_TASKS);
        return 0;
    }
    if (!code)
        return 0;
    if ((qrx_mos_rd16(m, code) & 0xFFF0u) == 0xFF00u)
        func = qrx_mos_rd32(m, code + 4);   /* EmulLibEntry */
    emul = qrx_mos_alloc(m, QRX_MOS_EH_SIZE, 1u << 16);
    if (!emul)
        return 0;
    memcpy(m->mem + emul + 84, m->mem + m->tasks[0].emul + 84, 32); /* services */
    qrx_mos_wr32(m, emul + 72, qrx_mos_rd32(m, m->tasks[0].emul + 72));  /* SuperHandle */
    if (!task) {
        task = qrx_mos_alloc(m, 512, 1u << 16);
        if (!task) {
            qrx_mos_dealloc(m, emul);
            return 0;
        }
        qrx_mos_wr8(m, task + 8, 13);                  /* NT_PROCESS */
        qrx_mos_wr32(m, task + 10, qrx_mos_alloc(m, (uint32_t)strlen(name) + 1u, 1u << 16));
        qrx_mos_put(m, qrx_mos_rd32(m, task + 10), name, (uint32_t)strlen(name));
        qrx_mos_wr8(m, task + 92 + 8, 4);              /* pr_MsgPort */
        qrx_mos_wr8(m, task + 92 + 15, 8);
        qrx_mos_wr32(m, task + 92 + 16, task);
        init_list(m, task + 92 + 20, 5);
        init_list(m, task + 208, 0);
        qrx_mos_wr32(m, task + 132, stack_size);
        /* inherit the standard streams and the directory */
        qrx_mos_wr32(m, task + 156, qrx_mos_rd32(m, m->process + 156));
        qrx_mos_wr32(m, task + 160, qrx_mos_rd32(m, m->process + 160));
        qrx_mos_wr32(m, task + 224, qrx_mos_rd32(m, m->process + 224));
        qrx_mos_wr32(m, task + 152, m->cur_dir);
        if (m->ext_magic)   /* AmigaOS 4: pr_UID, clib4's C context (Process.mui's tasks need it too) */
            qrx_mos_wr32(m, task + 320, qrx_mos_rd32(m, m->process + 320));
    }
    init_list(m, task + 74, 10);
    qrx_mos_wr32(m, task + 18, 0x0000FFFFu);
    qrx_mos_wr32(m, task + 26, 0);
    qrx_mos_wr8(m, task + 15, 3);                      /* TS_READY */
    if (!sp) {
        if (stack_size < 64u * 1024u)
            stack_size = 64u * 1024u;
        stack = qrx_mos_alloc(m, stack_size, 0);
        if (!stack) {
            qrx_mos_dealloc(m, emul);
            return 0;
        }
        qrx_mos_stack_bytes += stack_size;
        if (m->heartbeat_ms)
            fprintf(stderr, "[task] \"%s\": %u KiB stack (%llu KiB in all)\n", name ? name : "?",
                    stack_size >> 10, (unsigned long long)(qrx_mos_stack_bytes >> 10));
        qrx_mos_wr32(m, task + 58, stack);
        qrx_mos_wr32(m, task + 62, stack + stack_size);
        sp = stack + stack_size;
    }
    sp = (sp - 64u) & ~15u;
    qrx_mos_wr32(m, sp, 0);
    qrx_mos_wr32(m, emul + QRX_MOS_EH_A(6), m->sysbase);
    qrx_mos_wr32(m, emul + QRX_MOS_EH_A(7), m->stack68k - 16u);

    make_etask(m, task, m->tasks[m->cur].process, i + 1u);
    t = &m->tasks[i];
    memset(t, 0, sizeof(*t));
    t->state = QRX_MOS_TASK_READY;
    t->emul = emul;
    t->process = task;
    t->stack = stack;
    t->sig_alloc = 0x0000FFFFu;
    t->cur_dir = m->cur_dir;
    t->cpu.gpr[1] = sp;
    t->cpu.gpr[2] = emul;
    t->cpu.gpr[3] = 0;
    t->cpu.gpr[13] = m->sda_base;
    t->cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
    t->cpu.pc = func;
    t->cpu.msr = 0x2000u;
    if (m->cpu68_run) {
        /* QRXOS3: a 68k task starts at code with the stack below sp; its RTS ends it */
        sp -= 4u;
        qrx_mos_wr32(m, sp, exit68(m));
        memset(t->cpu.gpr, 0, sizeof(t->cpu.gpr));
        t->cpu.gpr[QRX_M68_A(7)] = sp;
        t->cpu.gpr[QRX_M68_A(6)] = m->sysbase;
        t->cpu.pc = code;
        t->cpu.lr = 0;
    }
    m->ntasks++;
    if (m->trace)
        qrx_mos_log(m, "task %u \"%s\" started at 0x%08x", i, name, func);
    return task;
}

/* every task with its state, signals and the PPC pc/lr/back chain */
void qrx_mos_dump_tasks(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < (int)QRX_MOS_MAX_TASKS; i++) {
        qrx_mos_task_t *t = &m->tasks[i];
        const qrx_ppc_state_t *c = i == m->cur ? &m->ppc.cpu : &t->cpu;
        char name[48] = "?";
        uint32_t sp, k;
        if (t->state == QRX_MOS_TASK_FREE)
            continue;
        if (t->process)
            qrx_mos_str(m, qrx_mos_rd32(m, t->process + 10), name, sizeof(name));
        fprintf(stderr, "[task %d%s] %-24s proc=%08x st=%d wait=%08x recvd=%08x alloc=%08x obj=%08x wake=%llu pc=%08x lr=%08x bt:",
                i, i == m->cur ? "*" : "", name, t->process, t->state, t->sig_wait, t->sig_recvd, t->sig_alloc,
                t->wait_obj, (unsigned long long)t->wake_ms, c->pc, c->lr);
        sp = c->gpr[1];
        for (k = 0; k < 12 && sp && qrx_mos_valid(m, sp, 8); k++) {
            uint32_t next = qrx_mos_rd32(m, sp);
            if (!next || next <= sp || !qrx_mos_valid(m, next + 4, 4))
                break;
            fprintf(stderr, " %08x", qrx_mos_rd32(m, next + 4));
            sp = next;
        }
        fputc('\n', stderr);
    }
}

/* --mostrace: a MorphOS program's own trace buffer ("MOSTRACE:" then
 * entries ending in '|', as BlueFox's MorphOSTrace writes them), what was
 * added since the last beat */
static void mostrace(qrx_mos_t *m)
{
    uint32_t k, end;
    if (!m->mostrace)
        return;
    if (!m->mostrace_at) {
        for (k = 0; k < m->nsec && !m->mostrace_at; k++) {
            uint32_t a = m->sec[k].base, e = a + m->sec[k].size;
            if (!a || e > m->mem_size)
                continue;
            for (; a + 10 <= e; a++)           /* (a char array: any alignment; the
                                                  * buffer, not the string constant) */
                if (m->mem[a] == 'M' && memcmp(m->mem + a, "MOSTRACE:", 9) == 0 && m->mem[a + 9] == '[') {
                    m->mostrace_at = a;
                    m->mostrace_done = 9;
                    break;
                }
        }
        if (!m->mostrace_at) {           /* not in a section: anywhere in guest memory */
            uint32_t a;
            for (a = LOW_PAGE; a + 9 <= m->mem_size; a++)
                if (m->mem[a] == 'M' && memcmp(m->mem + a, "MOSTRACE:", 9) == 0 && m->mem[a + 9] == '[') {
                    m->mostrace_at = a;
                    m->mostrace_done = 9;
                    break;
                }
        }
        if (!m->mostrace_at)
            return;
        fprintf(stderr, "[mostrace] buffer at 0x%08x\n", m->mostrace_at);
    }
    end = m->mostrace_done;
    while (end < 262144u && m->mostrace_at + end < m->mem_size && m->mem[m->mostrace_at + end])
        end++;
    while (end > m->mostrace_done && m->mem[m->mostrace_at + end - 1] != '|')
        end--;                          /* whole entries only */
    if (end > m->mostrace_done) {
        uint32_t a;
        fputs("[mostrace] ", stderr);
        for (a = m->mostrace_done; a < end; a++) {
            char c = (char)m->mem[m->mostrace_at + a];
            fputc(c == '|' ? '\n' : c, stderr);
            if (c == '|' && a + 1 < end)
                fputs("[mostrace] ", stderr);
        }
        m->mostrace_done = end;
    }
    /* The buffer is append-only (an atomic offset, entries past 256 KiB are
     * dropped) and BlueFox's JIT start alone nearly fills it.  Find the
     * offset word - a 32-bit value in the program's sections that keeps
     * equalling the end of the entries - and rewind it after each read. */
    if (!m->mostrace_off && end > 64 && m->mostrace_done == end) {
        uint32_t i, n = 0;
        if (!m->mostrace_ncand) {
            for (k = 0; k < m->nsec && n < 32; k++) {
                uint32_t a = (m->sec[k].base + 3u) & ~3u, e = m->sec[k].base + m->sec[k].size;
                if (!m->sec[k].base || e > m->mem_size)
                    continue;
                for (; a + 4 <= e && n < 32; a += 4)
                    if (qrx_mos_rd32(m, a) == end)
                        m->mostrace_cand[n++] = a;
            }
            m->mostrace_ncand = n ? n : 0xFFFFFFFFu;   /* none: stop looking */
        } else if (m->mostrace_ncand != 0xFFFFFFFFu) {
            for (i = 0; i < m->mostrace_ncand; i++)
                if (qrx_mos_rd32(m, m->mostrace_cand[i]) == end)
                    m->mostrace_cand[n++] = m->mostrace_cand[i];
            m->mostrace_ncand = n ? n : 0xFFFFFFFFu;
            if (n == 1 && end != m->mostrace_cand_end) {
                m->mostrace_off = m->mostrace_cand[0];
                fprintf(stderr, "[mostrace] offset word at 0x%08x\n", m->mostrace_off);
            }
        }
        m->mostrace_cand_end = end;     /* (the end the candidates were checked at) */
    }
    if (m->mostrace_off && qrx_mos_rd32(m, m->mostrace_off) == end && end > 9) {
        memset(m->mem + m->mostrace_at + 9, 0, end - 9);
        qrx_mos_wr32(m, m->mostrace_off, 9);
        m->mostrace_done = 9;
    }
}

/* How far the PPC door's time base (the host's clock) is ahead of ours (the
 * guest's clock): two mftb run through the door, against the middle of the
 * call; the fastest of a few tries. */
static int64_t door_tb_skew(void)
{
    static uint32_t code[0x404] __attribute__((aligned(16)));   /* (pc 0x1000: past the null page) */
    int64_t best = 0;
    uint64_t best_call = ~0ull;
    int k;
    code[0x400] = 0x7C6D42E6u;          /* mftbu r3 */
    code[0x401] = 0x7C8C42E6u;          /* mftb r4 */
    for (k = 0; k < 5; k++) {
        qrx_ppc_t q;
        uint64_t before, after, door;
        memset(&q, 0, sizeof q);
        q.mem.data = (uint8_t *)code;
        q.mem.size = sizeof code;
        q.cpu.pc = 0x1000;
        q.real_hw = 1;
        before = qrx_ppc_host_tb();
        if (qrx_ppc_run_door(&q, 2) != QRX_PPC_OK || q.insns != 2)
            return 0;
        after = qrx_ppc_host_tb();
        door = (uint64_t)q.cpu.gpr[3] << 32 | q.cpu.gpr[4];
        if (after - before < best_call) {
            best_call = after - before;
            best = (int64_t)(door - (before + (after - before) / 2u));
        }
    }
    return best;
}

/* Gecko's TimeStamp reads the time base (mftb), mostly behind the door; the
 * code that runs here must see the same clock. */
void qrx_mos_sync_tb(void)
{
    if (qrx_ppc_door_active())
        qrx_ppc_tb_offset += door_tb_skew();
}

/* --heartbeat, once: the AROS libraries with where their code is (a profile of QRX OS One 64
 * names only ROM modules; this places the ones loaded from LIBS:) */
static void dump_libraries(void)
{
#ifdef __AROS__
    struct Node *n;
    Forbid();
    for (n = SysBase->LibList.lh_Head; n->ln_Succ; n = n->ln_Succ) {
        struct Library *l = (struct Library *)n;
        fprintf(stderr, "[libmap] %-24s base %p vec1 %p vec5 %p vec20 %p\n", n->ln_Name ? n->ln_Name : "?",
                (void *)l, (void *)__AROS_GETVECADDR(l, 1), (void *)__AROS_GETVECADDR(l, 5),
                l->lib_NegSize >= 20 * LIB_VECTSIZE ? (void *)__AROS_GETVECADDR(l, 20) : NULL);
    }
    Permit();
#endif
}

/* --heartbeat: progress and the tasks every heartbeat_ms */
static void heartbeat(qrx_mos_t *m)
{
    uint64_t now;
    if (m->deadline_ms && !m->exited && qrx_mos_now_ms() >= m->deadline_ms) {
        m->deadline_ms = 0;
        qrx_mos_stop(m, "time limit (--seconds)");
    }
    if (!m->heartbeat_ms)
        return;
    now = qrx_mos_now_ms();
    if (!m->next_beat) {
        m->next_beat = now + m->heartbeat_ms;
        dump_libraries();
    } else if (now >= m->next_beat) {
        m->next_beat = now + m->heartbeat_ms;
        fprintf(stderr, "[beat] %llu instructions, %u library calls, %u task switches, heap %u KiB\n",
                (unsigned long long)m->insns, m->lib_calls, m->switches, m->heap_used >> 10);
        {
            extern unsigned long qrx_mos_timer_units[8], qrx_mos_timer_long;
            fprintf(stderr, "[beat] ahi.device: %lu frames at 48 kHz%s\n", qrx_mos_ahi_frames,
                    qrx_mos_ahi_board() ? " (the board's audio ring)" : "");
            fprintf(stderr, "[beat] timer requests by unit: %lu %lu %lu %lu %lu %lu %lu %lu, %lu due in more than 10 s\n",
                    qrx_mos_timer_units[0], qrx_mos_timer_units[1], qrx_mos_timer_units[2],
                    qrx_mos_timer_units[3], qrx_mos_timer_units[4], qrx_mos_timer_units[5],
                    qrx_mos_timer_units[6], qrx_mos_timer_units[7], qrx_mos_timer_long);
            {
                extern unsigned long qrx_mos_timer_task[32];
                int k;
                fprintf(stderr, "[beat] timer requests by task:");
                for (k = 0; k < 32; k++)
                    if (qrx_mos_timer_task[k])
                        fprintf(stderr, " %d:%lu", k, qrx_mos_timer_task[k]);
                fputc('\n', stderr);
            }
        }
        if (qrx_ppc_door_active())
            fprintf(stderr, "[beat] time base: door - here = %lld us\n",
                    (long long)(door_tb_skew() / (int64_t)(QRX_PPC_TB_HZ / 1000000u)));
        qrx_mos_jit_report(m);
        qrx_mos_dump_timers(m);
        qrx_mos_dump_tasks(m);
        mostrace(m);
    }
}

/* Next task to run after cur, or -1.  Sleepers are woken when due; with
 * nothing runnable but sleepers, the host sleeps until the first is due. */
static unsigned long pick_calls, pick_loops;   /* (QRX_MOS_SCHEDDEBUG) */

static int pick_next(qrx_mos_t *m, int include_cur)
{
    pick_calls++;
    for (;;) {
        pick_loops++;
        uint64_t first = qrx_mos_timers(m), now = qrx_mos_now_ms();
        uint32_t k;
        int best = -1, best_pri = -129;
        if (m->idle_pump)
            m->idle_pump(m);
        if (m->exited)
            return -1;                  /* ended meanwhile (QRXOS3's --seconds): no one runs */
        if (m->nest_wait) {             /* the task in qrx_mos_nested_wait got its signal: back to it */
            qrx_mos_task_t *w = &m->tasks[m->nest_wait - 1];
            if ((w->sig_recvd & w->sig_wait) || (m->nest_fn && m->nest_fn(m, m->nest_arg)) ||
                (m->nest_until && now >= m->nest_until))
                return -2;
            if (m->nest_until && (!first || m->nest_until < first))
                first = m->nest_until;
        }
        for (k = 1; k <= QRX_MOS_MAX_TASKS; k++) {
            int i = (int)((m->cur + k) % QRX_MOS_MAX_TASKS);
            qrx_mos_task_t *t = &m->tasks[i];
            if (i == m->cur && !include_cur)
                continue;
            if (t->state == QRX_MOS_TASK_SLEEP ||
                (t->state == QRX_MOS_TASK_WAIT && t->wake_ms)) {
                /* sleepers, and waits with a time-out (WaitSelect): due now? */
                if (t->wake_ms <= now) {
                    t->state = QRX_MOS_TASK_READY;
                    t->wake_ms = 0;
                } else if (!first || t->wake_ms < first) {
                    first = t->wake_ms;
                }
            }
            wake_if_signalled(m, i);
            /* Exec's rule: the ready task of the highest priority (ln_Pri) runs, round robin
             * among equals (SDL's audio thread has 15 and has to come before a program that
             * draws without pause) */
            if (t->state == QRX_MOS_TASK_READY &&
                (best < 0 || (int8_t)qrx_mos_rd8(m, t->process + 9) > best_pri)) {
                best = i;
                best_pri = (int8_t)qrx_mos_rd8(m, t->process + 9);
            }
        }
        if (best >= 0)
            return best;
        /* nobody can run: windows' IDCMP messages may wake someone (the
         * pump otherwise runs only at the end of a time slice, which tasks
         * that mostly wait never complete: BlueFox never saw an IDCMP) */
        {
            int windows = (m->gui && qrx_mos_gui_active(m)) || m->idle_pump;
            struct timespec ts;
            uint64_t d;
            if (m->idle_pump && m->idle_pump(m) > 0)
                continue;
            if (m->exited)
                return -1;
            if (m->gui && qrx_mos_gui_active(m) && qrx_mos_gui_pump(m) > 0)
                continue;
            if (qrx_mos_mui_poll(m) > 0)
                continue;
            if (!first && !windows)
                return -1;
            d = first ? first - now : 20u;
            if (windows && d > 20u)
                d = 20u;                /* look at the windows again soon */
            ts.tv_sec = (time_t)(d / 1000u);
            ts.tv_nsec = (long)(d % 1000u) * 1000000L;
            fflush(stdout);
            heartbeat(m);
            if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG")) {
                /* who waits for what, every 10 s of idling */
                static unsigned idle;
                if (++idle % 500u == 0) {
                    uint32_t q;
                    for (q = 0; q < QRX_MOS_MAX_TASKS; q++)
                        if (m->tasks[q].process)
                            qrx_mos_log(m, "sched: task %u state %d sig_wait %08x sig_recvd %08x wake %lld (now %llu) cur %d depth %d pc %08x lr %08x obj %08x",
                                        q, m->tasks[q].state, m->tasks[q].sig_wait, m->tasks[q].sig_recvd,
                                        m->tasks[q].wake_ms ? (long long)(m->tasks[q].wake_ms - now) : -1LL,
                                        (unsigned long long)now, m->cur, (int)m->depth,
                                        q == (uint32_t)m->cur ? m->ppc.cpu.pc : m->tasks[q].cpu.pc,
                                        q == (uint32_t)m->cur ? m->ppc.cpu.lr : m->tasks[q].cpu.lr,
                                        m->tasks[q].wait_obj);
                }
            }
            nanosleep(&ts, NULL);
        }
    }
}

static void switch_to(qrx_mos_t *m, int i)
{
    if (i == m->cur)
        return;
    save_task(m);
    load_task(m, i);
    m->switches++;
    m->slice_used = 0;
    m->slice_ms = 0;
}

/* The current task blocked (m->block) or ended: run another one.
 * Returns 0 when nothing can run any more (m->exited is then set). */
static int reschedule(qrx_mos_t *m)
{
    qrx_mos_task_t *t = &m->tasks[m->cur];
    int next;

    switch (m->block) {
    case QRX_MOS_BLOCK_SIGNALS:
        t->state = QRX_MOS_TASK_WAIT;
        t->sig_wait = m->block_arg;
        t->wake_ms = m->block_until;   /* 0: no time-out */
        m->block_until = 0;
        break;
    case QRX_MOS_BLOCK_SEM:
        t->state = QRX_MOS_TASK_SEM;
        t->wait_obj = m->block_arg;
        break;
    case QRX_MOS_BLOCK_SLEEP:
        t->state = QRX_MOS_TASK_SLEEP;
        t->wake_ms = m->block_until;
        break;
    default:
        break;
    }
    m->block = 0;
    save_task(m);
    next = pick_next(m, 1);
    while (next == -1 && !m->exited && qrx_mos_gui_active(m)) {
        /* everyone waits: wait for the windows (or CTRL-C) */
        qrx_mos_gui_wait(m);
        next = pick_next(m, 1);
    }
    if (next < 0 && m->exited)
        return 0;                       /* the program was ended: m->error says why */
    if (next == -2 || (next < 0 && m->nest_wait))
        return 2;                       /* back to the task in qrx_mos_nested_wait */
    if (next < 0) {
        /* Dead lock: wake the main task with CTRL-C if it waits for it,
         * as a shell user would. */
        qrx_mos_task_t *main_task = &m->tasks[0];
        if (main_task->state == QRX_MOS_TASK_WAIT &&
            (main_task->sig_wait & 0x1000u)) {
            qrx_mos_log(m, "all tasks wait: sending CTRL-C to the main task");
            main_task->sig_recvd |= 0x1000u;
            main_task->state = QRX_MOS_TASK_READY;
            next = 0;
        } else {
            stop(m, "all %u tasks wait for each other (dead lock)", m->ntasks);
            return 0;
        }
    }
    load_task(m, next);
    m->switches++;
    m->slice_used = 0;
    m->slice_ms = 0;
    return 1;
}

/* Run until the current host-to-guest call returns (1), the program ends
 * (exited != 0) or a fault stops it. */
static int exec_loop(qrx_mos_t *m)
{
    for (;;) {
        qrx_ppc_status_t st;
        uint32_t pc;
        int rs;

        if (m->exited)
            return 0;
        if (m->cpu68_run) {             /* QRXOS3: classic 68k code (qrx_os3.c) */
            /* (QRXOS3: a call into the program from the host, an interrupt handler mostly, runs in short
             * slices: handlers that wait for the beam see the chips' counters move between them) */
            st = m->cpu68_run(m, m->depth ? 4000u : m->ntasks > 1 ? TASK_SLICE - m->slice_used % TASK_SLICE : RUN_SLICE);
            goto ran68;
        }
#if !defined(__AROS__) && (defined(__aarch64__) || defined(__arm64__) || defined(__x86_64__))
        /* an AArch64 host (Raspberry Pi, Mac) or an x86-64 one: its JIT (qrx_ppc_a64.c, qrx_ppc_x64.h) */
        if (!m->no_jit) {
            static qrx_a64_t *a64;
            static int tried;
            if (!tried) {
                tried = 1;
                a64 = getenv("QRX_PPC_NOJIT") ? NULL : qrx_a64_new();
                host_a64 = a64;
            }
            if (a64) {
                static uint32_t seen;
                if (seen != a64_flush_gen) {     /* code was loaded */
                    qrx_a64_flush(a64);
                    seen = a64_flush_gen;
                }
                st = qrx_ppc_run_a64(&m->ppc, a64, m->ntasks > 1 ? TASK_SLICE - m->slice_used % TASK_SLICE
                                                                 : RUN_SLICE);
                goto ran;
            }
        }
#endif
        /* QRX OS One 64 with board service 18: the host runs the PowerPC code (qrx_ppc_door.c) */
        if (!m->no_jit && qrx_ppc_door_active()) {
            task_slice = 200000u;
            /* the simple exec calls the host answers itself (qrx_mos_fast.h), when nothing
             * here has to see each call (tracing, call statistics) */
            static int fast_off = -1;
            qrx_mos_fast_t fc;
            if (fast_off < 0)
                fast_off = getenv("QRX_MOS_NOFAST") != NULL || getenv("QRX_MOS_SEMDEBUG") != NULL;
            if (!fast_off && !m->trace && !m->tracelib[0] && callstat_on <= 0 && m->sysbase) {
                uint32_t k;
                fc.execbase = m->sysbase;
                fc.emul = m->emul;
                fc.process = m->process;
                fc.forbid = m->forbid;
                fc.semwait = 0;
                fc.calls = 0;
                fc.nl_pc = m->fast_nl_pc;
                memcpy(fc.nl_slot, m->fast_nl_slot, sizeof(fc.nl_slot));
                fc.ex_pc = m->fast_ex_pc;
                memcpy(fc.ex_slot, m->fast_ex_slot, sizeof(fc.ex_slot));
                fc.ut_pc = m->fast_ut_pc;
                memcpy(fc.ut_slot, m->fast_ut_slot, sizeof(fc.ut_slot));
                fc.gl_pc = m->fast_gl_pc;
                fc.gl_n = m->fast_gl_n;
                fc.gl_tab = m->fast_gl_tab;
                fc.gl_cur = m->fast_gl_cur;
                fc.gl_lim = m->fast_gl_lim;
                fc.ram = NULL;
                fc.ram_size = 0;
                if (m->ntasks > 1)
                    for (k = 0; k < QRX_MOS_MAX_TASKS; k++)
                        fc.semwait += m->tasks[k].state == QRX_MOS_TASK_SEM;
                qrx_ppc_door_fast(&fc);
            } else
                fc.execbase = 0;
            st = qrx_ppc_run_door(&m->ppc, m->ntasks > 1 ? TASK_SLICE - m->slice_used % TASK_SLICE
                                                          : RUN_SLICE);
            if (fc.execbase) {
                m->forbid = fc.forbid;
                m->lib_calls += fc.calls;
                m->libs[0].calls += fc.calls;
            }
        } else
#ifdef QRX_MOS_JIT
        if (m->jit)
            st = qrx_ppc_run_jit64(&m->ppc, (qrx_jit64_t *)m->jit,
                                   m->ntasks > 1 ? TASK_SLICE - m->slice_used % TASK_SLICE : RUN_SLICE);
        else
#endif
        st = qrx_ppc_run(&m->ppc, m->ntasks > 1 ? TASK_SLICE - m->slice_used % TASK_SLICE
                                                : RUN_SLICE);
#if !defined(__AROS__) && (defined(__aarch64__) || defined(__arm64__) || defined(__x86_64__))
    ran:
#endif
    ran68:
        m->insns += m->ppc.insns;
        static int sched_debug = -1;
        if (sched_debug < 0)
            sched_debug = qrx_mos_env_on("QRX_MOS_SCHEDDEBUG");
        if (sched_debug) {
            /* the tasks' states every 500000 runs: a busy loop of short runs that never idles */
            static unsigned long runs;
            if (++runs % 500000u == 0) {
                uint32_t q;
                qrx_mos_log(m, "sched: %lu runs, %llu instructions, cur %d pc %08x lr %08x, pick_next %lu (%lu rounds), switches %lu",
                            runs, (unsigned long long)m->insns, m->cur, m->ppc.cpu.pc, m->ppc.cpu.lr,
                            pick_calls, pick_loops, (unsigned long)m->switches);
                for (q = 0; q < QRX_MOS_MAX_TASKS; q++)
                    if (m->tasks[q].process && q != (uint32_t)m->cur)
                        qrx_mos_log(m, "sched:   task %u state %d sig_wait %08x sig_recvd %08x obj %08x pc %08x lr %08x",
                                    q, m->tasks[q].state, m->tasks[q].sig_wait, m->tasks[q].sig_recvd,
                                    m->tasks[q].wait_obj, m->tasks[q].cpu.pc, m->tasks[q].cpu.lr);
            }
        }
        {
            /* --sample N (qrx-os4): where the program is, every N million instructions */
            extern unsigned long qrx_mos_sample_every;
            static uint64_t next;
            if (qrx_mos_sample_every && m->insns >= next) {
                if (next) {
                    /* and the callers: the saved LRs along the r1 back chain */
                    uint32_t sp = m->ppc.cpu.gpr[1], n;
                    fprintf(stderr, "[sample] %llu M insns: task %d pc %08x lr %08x depth %d callers",
                            (unsigned long long)(m->insns / 1000000u), m->cur,
                            m->ppc.cpu.pc, m->ppc.cpu.lr, (int)m->depth);
                    for (n = 0; n < 10 && sp && qrx_mos_valid(m, sp, 8); n++) {
                        sp = qrx_mos_rd32(m, sp);
                        if (!sp || !qrx_mos_valid(m, sp, 8))
                            break;
                        fprintf(stderr, " %08x", qrx_mos_rd32(m, sp + 4));
                    }
                    fputc('\n', stderr);
                    {   /* QRX_MOS_SAMPLEDUMP="A[/o...]:N,...": the registers and guest memory at each
                         * sample (hex); A is an address or rN, a register; each /o follows a pointer:
                         * a = rd32(a) + o */
                        const char *e = getenv("QRX_MOS_SAMPLEDUMP");
                        if (e) {
                            unsigned g;
                            fprintf(stderr, "[sample]   regs");
                            for (g = 0; g < 32; g++)
                                fprintf(stderr, " %08x", m->ppc.cpu.gpr[g]);
                            fputc('\n', stderr);
                        }
                        while (e && *e) {
                            char *end;
                            uint32_t a, len = 16, i;
                            if (*e == 'r') {    /* rN: a register's value */
                                unsigned rn = (unsigned)strtoul(e + 1, &end, 10) & 31u;
                                a = m->ppc.cpu.gpr[rn];
                            } else
                                a = (uint32_t)strtoul(e, &end, 16);
                            int ok = 1;
                            while (*end == '/') {
                                uint32_t o = (uint32_t)strtoul(end + 1, &end, 16);
                                if (!qrx_mos_valid(m, a, 4)) { ok = 0; break; }
                                a = qrx_mos_rd32(m, a) + o;
                            }
                            if (*end == ':')
                                len = (uint32_t)strtoul(end + 1, &end, 16);
                            fprintf(stderr, "[sample]   %08x:", a);
                            for (i = 0; ok && i < len && i < 256; i += 4)
                                fprintf(stderr, qrx_mos_valid(m, a + i, 4) ? " %08x" : " ????????",
                                        qrx_mos_valid(m, a + i, 4) ? qrx_mos_rd32(m, a + i) : 0);
                            fputc('\n', stderr);
                            e = *end == ',' ? end + 1 : NULL;
                        }
                    }
                }
                next = m->insns + (uint64_t)qrx_mos_sample_every * 1000000u;
            }
        }
        m->slice_used += m->ppc.insns;
        /* a slice also ends after 10 ms: a task that spends its time in library calls (drawing
         * through AROS in QRX OS One 64) uses few PowerPC instructions and kept the others,
         * SDL's audio thread among them, waiting for a quarter of a second */
        if (st != QRX_PPC_OK && m->ntasks > 1 && (++m->slice_calls & 7u) == 0) {
            uint64_t now = qrx_mos_now_ms();
            if (!m->slice_ms)
                m->slice_ms = now;
            else if (now - m->slice_ms >= 10u && m->slice_used < TASK_SLICE)
                m->slice_used = TASK_SLICE;
        }
        /* time slice over (counted across library calls): round robin at
         * the top level */
        /* (the top level: 0, AmigaOS 4 programs run their own code at depth 1) */
        if (m->slice_used >= TASK_SLICE && m->heartbeat_ms && m->depth > 1)
            heartbeat(m);       /* --heartbeat in a nested call too (its tasks run on there) */
        if (m->slice_used >= TASK_SLICE && (m->depth == 0 || (m->ext_magic && !m->cpu68_run && m->depth == 1))) {
            heartbeat(m);
            qrx_mos_timers(m);
            if (m->gui)
                qrx_mos_gui_pump(m);
        }
        if (m->slice_used >= TASK_SLICE && m->ntasks > 1 &&
            (m->depth == 0 || (m->ext_magic && !m->cpu68_run && m->depth == 1)) &&
            m->forbid == 0 && !(m->tdnest_at && (int8_t)qrx_mos_rd8(m, m->tdnest_at) >= 0) &&
            st == QRX_PPC_OK) {
            /* the running task stays a candidate (last in the round
             * robin): without it, a slice end with only time-out waiters
             * elsewhere slept until their deadline instead of running on */
            int next = pick_next(m, 1);
            m->slice_used = 0;
            m->slice_ms = 0;
            if (next == -2) {           /* back to the task in qrx_mos_nested_wait */
                save_task(m);
                return 2;
            }
            if (next >= 0)
                switch_to(m, next);
            continue;
        }
        if (st == QRX_PPC_OK)
            continue;
        pc = m->ppc.cpu.pc;
        if (st == QRX_PPC_FAULT && pc >= QRX_MOS_MAGIC_BASE &&
            m->ppc.fault_addr == pc) {
            uint32_t r;
            if (pc >= QRX_MOS_MAGIC_SVC) {
                uint32_t svc = pc - QRX_MOS_MAGIC_SVC;
                if (svc == QRX_MOS_SVC_EXIT) {
                    if ((m->depth == 0 && (m->cur != 0 || (m->keep_tasks && m->ntasks > 1))) ||
                        (m->ext_magic && m->depth == 1 && m->cur != 0)) {
                        /* (QRXOS4: the program's main code runs at depth 1, its processes there too) */
                        /* a task returned; with keep_tasks the main program too, while
                         * processes it started run on (AmigaOS 4: a starter that exits) */
                        if (m->cur == 0) {
                            m->exit_code = m->ppc.cpu.gpr[3];
                            m->main_ended = 1;
                        }
                        if (m->trace)
                            qrx_mos_log(m, "task %d ended", m->cur);
                        if (m->tasks[m->cur].death_sigs)
                            qrx_mos_signal(m, m->tasks[m->cur].death_task, m->tasks[m->cur].death_sigs);
                        free_task(m, m->cur);
                        m->block = 0;
                        {
                            int next = pick_next(m, 1);
                            if (next == -2 || (next == -1 && m->nest_wait && !m->exited))
                                return 2;       /* back to the task in qrx_mos_nested_wait */
                            if (next < 0) {
                                if (m->main_ended) {
                                    m->exited = 1;
                                    return 0;
                                }
                                stop(m, "no task left to run");
                                return 0;
                            }
                            load_task(m, next);
                        }
                        continue;
                    }
                    m->exit_code = m->ppc.cpu.gpr[3];
                    m->exited = 1;
                    return 0;
                }
                if (svc == QRX_MOS_SVC_RETURN)
                    return 1;
                r = service(m, svc);
            } else {
                uint32_t li = (pc >> 16) & 0x0FFFu;
                uint32_t lvo = pc & 0xFFFFu;
                if (li == QRX_MOS_BOOPSI_LIB && m->cpu68_run) {
                    /* QRXOS3: a 68k hook call of a Zune class proxy (A0 class, A2 object, A1 message) */
                    r = qrx_mos_boopsi_dispatch(m, QRX_A(0), QRX_A(2), QRX_A(1));
                    goto dispatched;
                }
                if (li == QRX_MOS_BOOPSI_LIB) {
                    /* h_SubEntry called directly as PPC code */
                    r = qrx_mos_boopsi_dispatch(m, m->ppc.cpu.gpr[3], m->ppc.cpu.gpr[4],
                                                m->ppc.cpu.gpr[5]);
                    goto dispatched;
                }
                if (li >= QRX_MOS_EXT_LIB_FIRST && m->cpu68_run && m->ext68) {
                    r = m->ext68(m, pc);
                    goto dispatched;
                }
                if (li >= QRX_MOS_EXT_LIB_FIRST && m->ext_magic) {
                    r = m->ext_magic(m, pc);
                    goto dispatched;
                }
                if (li >= m->nlibs) {
                    stop(m, "jump into reserved address 0x%08x (lr 0x%08x)", pc,
                         m->ppc.cpu.lr);
                    return 0;
                }
                if (m->cpu68_run) {      /* QRXOS3: a 68k JSR through the vector */
                    r = lib_call(m, li, -(int32_t)lvo);
                    goto dispatched;
                }
                /* A direct jump through the library vector: SysV
                 * functions take r3..r10; anything else is logged with
                 * its PPC arguments, since the EmulHandle registers are
                 * not meaningful for such a call. */
                const qrx_mos_func_t *f =
                    find_func(m->libs[li].def, -(int32_t)lvo);
                if (f && f->sysv) {
                    r = lib_call(m, li, -(int32_t)lvo);
                } else if ((f = qrx_mos_direct_func(m->libs[li].def->name, -(int32_t)lvo)) != NULL) {
                    m->libs[li].calls++;
                    r = f->fn(m);
                } else {
                    m->libs[li].unknown++;
                    qrx_mos_log(m, "%s LVO -%u (%s) called directly (SysV r3=%08x r4=%08x r5=%08x r6=%08x) from 0x%08x: not implemented",
                                m->libs[li].def->name, lvo,
                                qrx_mos_lvo_name(m->libs[li].def->name, -(int32_t)lvo), m->ppc.cpu.gpr[3],
                                m->ppc.cpu.gpr[4], m->ppc.cpu.gpr[5],
                                m->ppc.cpu.gpr[6], m->ppc.cpu.lr);
                    r = 0;
                }
            }
dispatched:
            if (m->exited)
                return 0;
            if (m->block == BLOCK_END) {
                m->block = 0;
                m->ppc.cpu.pc = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
                continue;
            }
            if (m->block == QRX_MOS_BLOCK_SLEEP) {
                m->ppc.cpu.gpr[3] = 0;           /* resumes after the call */
                m->ppc.cpu.pc = m->ppc.cpu.lr;
                if ((rs = reschedule(m)) != 1)
                    return rs;
                continue;
            }
            if (m->block) {                      /* re-run the call on wake-up */
                if ((rs = reschedule(m)) != 1)
                    return rs;
                continue;
            }
            if (m->jumped) {   /* the call set up the guest itself */
                m->jumped = 0;
                continue;
            }
            m->ppc.cpu.gpr[3] = r;
            m->ppc.cpu.pc = m->ppc.cpu.lr;
            continue;
        }
        switch (st) {
        case QRX_PPC_HALT:
            stop(m, "jump to address 0 (lr 0x%08x)", m->ppc.cpu.lr);
            break;
        case QRX_PPC_FAULT: {
            /* the callers, from the stack's back chain (SysV: LR at 4) */
            char bt[200] = "";
            uint32_t sp = m->ppc.cpu.gpr[1], k;
            size_t n = 0;
            for (k = 0; k < 10 && sp && qrx_mos_valid(m, sp, 8); k++) {
                uint32_t next = qrx_mos_rd32(m, sp);
                if (!next || next <= sp || !qrx_mos_valid(m, next + 4, 4))
                    break;
                n += (size_t)snprintf(bt + n, sizeof(bt) - n, " %08x", qrx_mos_rd32(m, next + 4));
                if (n >= sizeof(bt))
                    break;
                sp = next;
            }
#ifdef QRX_PPC_DEBUG
            {
                extern void qrx_ppc_dump_ring(unsigned n);
                const char *e = getenv("QRX_DBG_RING");
                if (e)
                    qrx_ppc_dump_ring((unsigned)atoi(e));
            }
#endif
            if (qrx_mos_env_on("QRX_MOS_FAULTDUMP")) {   /* the registers and the code around pc */
                unsigned i;
                for (i = 0; i < 32; i += 8)
                    qrx_mos_log(m, "r%-2u %08x %08x %08x %08x %08x %08x %08x %08x", i,
                                m->ppc.cpu.gpr[i], m->ppc.cpu.gpr[i + 1], m->ppc.cpu.gpr[i + 2],
                                m->ppc.cpu.gpr[i + 3], m->ppc.cpu.gpr[i + 4], m->ppc.cpu.gpr[i + 5],
                                m->ppc.cpu.gpr[i + 6], m->ppc.cpu.gpr[i + 7]);
                for (i = 0; i < 24; i++) {
                    uint32_t a = pc - 64 + 4 * i;
                    if (qrx_mos_valid(m, a, 4))
                        qrx_mos_log(m, "%08x: %08x%s", a, qrx_mos_rd32(m, a), a == pc ? " <" : "");
                }
            }
            stop(m, "memory fault at 0x%08x, pc 0x%08x, lr 0x%08x, callers%s",
                 m->ppc.fault_addr, pc, m->ppc.cpu.lr, bt);
            break;
        }
        case QRX_PPC_ILLEGAL:
            stop(m, "illegal instruction %08x at 0x%08x",
                 qrx_mos_rd32(m, pc), pc);
            break;
        case QRX_PPC_TRAP: {
            /* (an assertion's abort in C++ programs: the callers say which) */
            char bt[200] = "";
            uint32_t sp = m->ppc.cpu.gpr[1], k;
            size_t n = 0;
            for (k = 0; k < 12 && sp && qrx_mos_valid(m, sp, 8); k++) {
                uint32_t next = qrx_mos_rd32(m, sp);
                if (!next || next <= sp || !qrx_mos_valid(m, next + 4, 4))
                    break;
                n += (size_t)snprintf(bt + n, sizeof(bt) - n, " %08x", qrx_mos_rd32(m, next + 4));
                if (n >= sizeof(bt))
                    break;
                sp = next;
            }
            stop(m, "trap at 0x%08x (instruction %08x), lr 0x%08x, callers%s", m->ppc.cpu.srr0,
                 qrx_mos_rd32(m, m->ppc.cpu.srr0), m->ppc.cpu.lr, bt);
            break;
        }
        default:
            stop(m, "interpreter status %d at 0x%08x", (int)st, pc);
            break;
        }
        return 0;
    }
}

static uint32_t call_m68(qrx_mos_t *m, uint32_t code, const uint32_t regs[15]);

uint32_t qrx_mos_call_ppc(qrx_mos_t *m, uint32_t func, const uint32_t *args,
                          unsigned nargs)
{
    if (!m->cpu68_run && !m->ext_magic && nargs == 3 && func && qrx_mos_valid(m, func, 8) &&
        (qrx_mos_rd16(m, func) & 0xFFF0u) == 0xFF00u) {
        /* QRXMorphOS with ReAction (QRXOS4's classes): a MorphOS program's class dispatcher or hook
         * is an EmulLibEntry and takes (hook or class, object, message) in A0, A2 and A1 */
        uint32_t regs[15] = { 0 };
        regs[8 + 0] = args[0];
        regs[8 + 2] = args[1];
        regs[8 + 1] = args[2];
        return qrx_mos_call_68k(m, func, regs);
    }
    if (m->cpu68_run) {
        /* QRXOS3: the callers want h_Entry(hook or class, object, message): a 68k hook takes them
         * in A0, A2 and A1 */
        uint32_t regs[15] = { 0 };
        if (nargs > 0) regs[8 + 0] = args[0];
        if (nargs > 1) regs[8 + 2] = args[1];
        if (nargs > 2) regs[8 + 1] = args[2];
        regs[8 + 6] = m->sysbase;
        return call_m68(m, func, regs);
    }
    qrx_ppc_state_t saved = m->ppc.cpu;
    /* (the stop that brought the caller here: a call from a scheduler pump between the end of a
     * run at a service address and its dispatch must not leave the inner run's return address
     * there, or the service looks like a memory fault - ReggaeTracker's Reggae source) */
    uint32_t saved_fault = m->ppc.fault_addr;
    uint8_t regs[64];
    uint32_t sp, r = 0;
    unsigned i;

    if (m->exited)
        return 0;
    if (m->depth > 64) {
        stop(m, "host-to-guest calls nested too deeply");
        return 0;
    }
    qrx_mos_copy(regs, m->mem + m->emul, sizeof(regs));
    sp = (m->ppc.cpu.gpr[1] - 128u) & ~15u;
    qrx_mos_wr32(m, sp, m->ppc.cpu.gpr[1]);
    m->ppc.cpu.gpr[1] = sp;
    for (i = 0; i < nargs && i < 8; i++)
        m->ppc.cpu.gpr[3 + i] = args[i];
    m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_RETURN;
    m->ppc.cpu.pc = func;
    m->depth++;
    if (exec_loop(m))
        r = m->ppc.cpu.gpr[3];
    m->depth--;
    if (m->exited)
        return 0;
    m->ppc.cpu = saved;
    m->ppc.fault_addr = saved_fault;
    qrx_mos_copy(m->mem + m->emul, regs, sizeof(regs));
    return r;
}

/* Wait for signals inside a host-to-guest call (a MUI dispatcher, a hook): the task cannot block
 * there (the host's stack holds the call), so the other tasks run here, at the top level, until
 * one of the signals arrives (1) or nobody else can run (0). Waits nest: an inner one has to end
 * before an outer task can go on. Odyssey under QRXOS4 waits in a dispatcher for its threads. */
static int nested_run(qrx_mos_t *m, uint32_t mask, int (*done)(qrx_mos_t *m, void *arg), void *arg,
                      uint64_t until)
{
    uint32_t top = m->ext_magic ? 1u : 0u, depth = m->depth;
    int me = m->cur, outer = m->nest_wait, r = 0;
    int (*outer_fn)(qrx_mos_t *, void *) = m->nest_fn;
    void *outer_arg = m->nest_arg;
    uint64_t outer_until = m->nest_until;
    uint32_t used = m->slice_used;
    uint64_t ms = m->slice_ms;
    qrx_mos_task_t *t = &m->tasks[me];

    if (m->ntasks < 2 || depth <= top || m->exited || qrx_mos_env_on("QRX_MOS_NONESTWAIT"))
        return 0;
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "Wait(%08x%s) of task %d at depth %u: the other tasks run meanwhile", mask,
                    done ? ", a condition" : "", me, depth);
    save_task(m);
    t->state = QRX_MOS_TASK_NESTED;
    t->sig_wait = mask;
    m->nest_wait = me + 1;
    m->nest_fn = done;
    m->nest_arg = arg;
    m->nest_until = until;
    m->depth = top;
    while (!m->exited) {
        int next = pick_next(m, 0), rc;
        if (next < 0) {
            r = next == -2;
            break;
        }
        load_task(m, next);
        m->slice_used = 0;
        m->slice_ms = 0;
        rc = exec_loop(m);
        if (rc == 2)
            continue;                    /* (pick_next tells) */
        if (rc == 1 && !m->exited) {     /* a call returned at the top level: cannot be */
            qrx_mos_log(m, "nested Wait: task %d returned from a call that is not its own", m->cur);
            save_task(m);
        }
        break;
    }
    if (!r)
        r = (t->sig_recvd & mask) != 0;
    if (done)
        r = done(m, arg);              /* (a time-out or nobody left to run: 0) */
    m->nest_wait = outer;
    m->nest_fn = outer_fn;
    m->nest_arg = outer_arg;
    m->nest_until = outer_until;
    m->depth = depth;
    t->state = QRX_MOS_TASK_READY;
    load_task(m, me);
    m->slice_used = used;
    m->slice_ms = ms;
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "Wait(%08x) of task %d at depth %u: %s (signals %08x)", mask, me, depth,
                    r ? "signalled" : "nobody else can run", m->sig_recvd);
    return r;
}

int qrx_mos_nested_wait(qrx_mos_t *m, uint32_t mask)
{
    return nested_run(m, mask, NULL, NULL, 0);
}

/* the same for a condition (a semaphore that comes free, a task that ends): 1 when done() holds,
 * 0 at until_ms (0: no limit), when nobody else can run, or when this cannot wait here */
int qrx_mos_nested_until(qrx_mos_t *m, int (*done)(qrx_mos_t *m, void *arg), void *arg, uint64_t until_ms)
{
    if (done(m, arg))
        return 1;
    return nested_run(m, 0, done, arg, until_ms);
}

/* the messages of the hook and dispatcher calls into an AmigaOS 4 program now running, innermost
 * last (QRXOS4's IDoSuperMethod passes a dispatcher's own OM_NEW on as the one it was given) */
uint32_t qrx_os4_hook_msgs[32];
int qrx_os4_hook_depth;

/* QRXOS3: run 68k code (a hook, a PutChProc, a task's callback) to its RTS, on the current
 * task's stack below its stack pointer */
static uint32_t call_m68(qrx_mos_t *m, uint32_t code, const uint32_t regs[15])
{
    qrx_ppc_state_t saved = m->ppc.cpu;
    uint8_t ehs[64];
    uint32_t sp, r = 0, i;

    if (m->exited)
        return 0;
    if (m->depth > 64) {
        stop(m, "host-to-guest calls nested too deeply");
        return 0;
    }
    qrx_mos_copy(ehs, m->mem + m->emul, sizeof(ehs));
    if (code >= QRX_MOS_MAGIC_BASE && code < QRX_MOS_MAGIC_SVC) {
        /* the code is a vector of the magic window itself (a system class' h_Entry, which a hook
         * call reaches directly, no JSR having put a return address on the stack): answered here,
         * with the registers in the EmulHandle as the handlers read them */
        uint32_t li = (code >> 16) & 0x0FFFu;
        for (i = 0; i < 15; i++)
            qrx_mos_setreg(m, i * 4u, regs[i]);
        m->depth++;
        if (li == QRX_MOS_BOOPSI_LIB)
            r = qrx_mos_boopsi_dispatch(m, regs[8], regs[10], regs[9]);
        else if (li >= QRX_MOS_EXT_LIB_FIRST && m->ext68)
            r = m->ext68(m, code);
        else if (li < m->nlibs)
            r = lib_call(m, li, -(int32_t)(code & 0xFFFFu));
        else
            r = 0;
        m->depth--;
        m->call68_a3 = regs[8 + 3];
        if (!m->exited)
            qrx_mos_copy(m->mem + m->emul, ehs, sizeof(ehs));
        m->ppc.cpu = saved;
        return m->exited ? 0 : r;
    }
    for (i = 0; i < 15; i++)
        m->ppc.cpu.gpr[QRX_M68_D(0) + i] = regs[i];
    sp = (saved.gpr[QRX_M68_A(7)] - 64u) & ~3u;
    sp -= 4u;
    qrx_mos_wr32(m, sp, QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_RETURN);
    m->ppc.cpu.gpr[QRX_M68_A(7)] = sp;
    m->ppc.cpu.gpr[QRX_M68_PENDING] = 0;
    m->ppc.cpu.pc = code;
    m->depth++;
    if (exec_loop(m))
        r = m->ppc.cpu.gpr[3];
    m->depth--;
    if (m->exited)
        return 0;
    m->call68_a3 = m->ppc.cpu.gpr[QRX_M68_A(3)];
    m->ppc.cpu = saved;
    qrx_mos_copy(m->mem + m->emul, ehs, sizeof(ehs));
    return r;
}

uint32_t qrx_mos_call_68k(qrx_mos_t *m, uint32_t code, const uint32_t regs[15])
{
    uint16_t trap;
    uint8_t saved[64];
    uint32_t i, r;

    if (m->cpu68_run)
        return call_m68(m, code, regs);

    if (code >= QRX_MOS_MAGIC_BASE && code < QRX_MOS_MAGIC_SVC && m->ext68 &&
        ((code >> 16) & 0x0FFFu) >= QRX_MOS_EXT_LIB_FIRST) {
        /* a system class' h_Entry in the magic window (QRXMorphOS with ReAction): CallHookPkt or
         * DoMethod of a MorphOS program on a ReAction object */
        qrx_mos_copy(saved, m->mem + m->emul, sizeof(saved));
        for (i = 0; i < 15; i++)
            qrx_mos_setreg(m, i * 4u, regs[i]);
        m->depth++;
        r = m->ext68(m, code);
        m->depth--;
        if (!m->exited)
            qrx_mos_copy(m->mem + m->emul, saved, sizeof(saved));
        return r;
    }
    trap = qrx_mos_rd16(m, code);
    if ((trap & 0xFFF0u) != 0xFF00u) {
        if (m->ext_magic) {
            /* an AmigaOS 4 program (QRXOS4): hooks and class dispatchers are PowerPC
             * functions taking (hook or class, object, message) in r3, r4, r5 */
            uint32_t args[3] = { regs[8], regs[10], regs[9] }, r;
            if (qrx_os4_hook_depth < 32)
                qrx_os4_hook_msgs[qrx_os4_hook_depth] = regs[9];
            qrx_os4_hook_depth++;
            r = qrx_mos_call_ppc(m, code, args, 3);
            qrx_os4_hook_depth--;
            if (qrx_mos_env_on("QRX_OS4_MUIDEBUG"))
                qrx_mos_log(m, "hook %08x (%08x, %08x, msg %08x method %08x) -> %08x", code, regs[8], regs[10],
                            regs[9], regs[9] ? qrx_mos_rd32(m, regs[9]) : 0, r);
            return r;
        }
        qrx_mos_log(m, "68k code at 0x%08x (%04x) cannot run: no 68k guest CPU",
                    code, trap);
        return 0;
    }
    if (qrx_mos_rd32(m, code + 4) == QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0))
        /* a MUI proxy's class dispatcher: A0 class, A2 object, A1 message */
        return qrx_mos_boopsi_dispatch(m, regs[8], regs[10], regs[9]);
    qrx_mos_copy(saved, m->mem + m->emul, sizeof(saved));
    for (i = 0; i < 15; i++)
        qrx_mos_setreg(m, i * 4u, regs[i]);
    r = qrx_mos_call_ppc(m, qrx_mos_rd32(m, code + 4), NULL, 0);
    if (!m->exited)
        qrx_mos_copy(m->mem + m->emul, saved, sizeof(saved));
    return r;
}

uint32_t qrx_mos_call_hook(qrx_mos_t *m, uint32_t hook, uint32_t obj,
                           uint32_t msg)
{
    uint32_t regs[15] = { 0 };
    uint32_t entry = qrx_mos_rd32(m, hook + 8);
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))      /* debugging: every hook of the program called */
        qrx_mos_log(m, "hook 0x%08x (entry 0x%08x): object 0x%08x, message 0x%08x (%08x %08x %08x)", hook, entry,
                    obj, msg, msg ? qrx_mos_rd32(m, msg) : 0, msg ? qrx_mos_rd32(m, msg + 4) : 0,
                    msg ? qrx_mos_rd32(m, msg + 8) : 0);
    regs[8 + 0] = hook;
    regs[8 + 2] = obj;
    regs[8 + 1] = msg;
    regs[8 + 6] = qrx_mos_rd32(m, hook + 20); /* h_Data in A6? keep it visible */
    return qrx_mos_call_68k(m, entry, regs);
}

int qrx_mos_run(qrx_mos_t *m, const char *args)
{
    uint32_t len = (uint32_t)strlen(args ? args : "");
    uint32_t sp;

    jit_start(m);
    m->argstr = qrx_mos_alloc(m, len + 2u, MEMF_CLEAR);
    if (!m->argstr) {
        snprintf(m->error, sizeof(m->error), "no memory for the argument line");
        return -1;
    }
    if (len)
        memcpy(m->mem + m->argstr, args, len);
    m->mem[m->argstr + len] = '\n';
    m->arglen = len + 1u;
    /* RunCommand leaves the argument line in Input()'s buffer: FGetC/FGets/FRead see it first,
     * Flush and ReadArgs drop it (bebbossh reads a character and flushes, so that its prompts read
     * what the user types next) */
    m->in_args = m->cpu68_run ? m->arglen : 0;
    qrx_mos_wr32(m, m->process + 204, m->argstr);  /* pr_Arguments */
    if (m->wb_start) {
        /* started from the Workbench: no CLI, and the WBStartup message waits on pr_MsgPort, as
         * the Workbench sends it (libnix' startup WaitPort()s for it when pr_CLI is 0).
         * WBStartup: Message (20), sm_Process 20, sm_Segment 24, sm_NumArgs 28, sm_ToolWindow 32,
         * sm_ArgList 36; the first WBArg (wa_Lock, wa_Name) is the program: its drawer and its
         * name. Arguments after the program are project icons (a double click on a project, or
         * files dropped on the tool): each one more WBArg, its drawer's lock and its name */
        char proj[8][256];
        uint32_t nproj = 0, k;
        uint32_t wb = qrx_mos_alloc(m, 64, MEMF_CLEAR), arg = qrx_mos_alloc(m, 8u * 9u, MEMF_CLEAR);
        const char *base = strrchr(m->progname, '/');
        const char *colon = strrchr(m->progname, ':');
        uint32_t name;
        size_t nl;
        if (colon && (!base || colon > base))
            base = colon;
        base = base ? base + 1 : m->progname;
        nl = strlen(base);
        name = qrx_mos_alloc(m, (uint32_t)nl + 1u, MEMF_CLEAR);
        if (args) {
            const char *a = args;
            while (*a && nproj < 8) {
                size_t n = 0;
                char q = 0;
                while (*a == ' ' || *a == '\t' || *a == '\n')
                    a++;
                if (*a == '"')
                    q = *a++;
                while (*a && (q ? *a != q : (*a != ' ' && *a != '\t' && *a != '\n'))) {
                    if (n + 1 < sizeof(proj[0]))
                        proj[nproj][n++] = *a;
                    a++;
                }
                if (q && *a)
                    a++;
                proj[nproj][n] = 0;
                if (n)
                    nproj++;
            }
        }
        if (wb && arg && name) {
            memcpy(m->mem + name, base, nl);
            for (k = 0; k < nproj; k++) {
                char dir[256];
                const char *pb = strrchr(proj[k], '/'), *pc = strrchr(proj[k], ':');
                const char *pn;
                uint32_t pl, pname;
                if (pc && (!pb || pc > pb))
                    pb = pc;
                pn = pb ? pb + 1 : proj[k];
                snprintf(dir, sizeof(dir), "%.*s", pb ? (int)(pb - proj[k] + (pb == pc)) : 0, proj[k]);
                pl = (uint32_t)strlen(pn);
                pname = qrx_mos_alloc(m, pl + 1u, MEMF_CLEAR);
                if (!pname)
                    break;
                memcpy(m->mem + pname, pn, pl);
                qrx_mos_wr32(m, arg + 8u * (k + 1u), qrx_mos_dos_lock_path(m, dir[0] ? dir : ""));
                qrx_mos_wr32(m, arg + 8u * (k + 1u) + 4, pname);
            }
            qrx_mos_wr8(m, wb + 8, 5);                          /* NT_MESSAGE */
            qrx_mos_wr16(m, wb + 18, 40);                       /* mn_Length */
            qrx_mos_wr32(m, wb + 20, m->process + 92);          /* sm_Process: the program's port */
            qrx_mos_wr32(m, wb + 28, 1u + k);
            qrx_mos_wr32(m, wb + 36, arg);
            qrx_mos_wr32(m, arg, qrx_mos_dos_lock_path(m, "PROGDIR:"));
            qrx_mos_wr32(m, arg + 4, name);
            qrx_mos_wr32(m, m->process + 172, 0);               /* pr_CLI */
            add_tail(m, m->process + 92 + 20, wb);
            qrx_mos_signal(m, m->process, 1u << 8);             /* SIGF_DOS */
        }
    }

    sp = (m->stack_hi - 64u) & ~15u;
    qrx_mos_wr32(m, sp, 0);
    if (!m->cpu68_run) {
        /* pr_ReturnAddr: a longword with the stack size, as AmigaOS' CLI start leaves it
         * (AmiArcadiaMOS reads the stack size from there); in the 64 bytes above the first frame */
        qrx_mos_wr32(m, sp + 8u, m->stack_hi - m->stack_lo);
        qrx_mos_wr32(m, m->process + 176, sp + 8u);
    }
    memset(&m->ppc.cpu, 0, sizeof(m->ppc.cpu));
    if (m->cpu68_run) {
        /* QRXOS3: AmigaOS' start of a CLI program: A0 the argument line, D0 its length, the
         * return address on the stack and the stack size above it */
        qrx_mos_wr32(m, sp, m->stack_hi - m->stack_lo);
        qrx_mos_wr32(m, m->process + 176, sp);   /* pr_ReturnAddr: the stack size (AmiArcadia checks it) */
        sp -= 4u;
        qrx_mos_wr32(m, sp, exit68(m));
        m->ppc.cpu.gpr[QRX_M68_A(7)] = sp;
        m->ppc.cpu.gpr[QRX_M68_D(0)] = m->arglen;
        m->ppc.cpu.gpr[QRX_M68_A(0)] = m->argstr;
        m->ppc.cpu.gpr[QRX_M68_A(6)] = m->sysbase;
        m->ppc.cpu.pc = m->entry;
        exec_loop(m);
        if (m->exited == 1)
            return (int)m->exit_code;
        if (!m->error[0])
            snprintf(m->error, sizeof(m->error), "stopped");
        return -1;
    }
    m->ppc.cpu.gpr[1] = sp;
    m->ppc.cpu.gpr[2] = m->emul;
    m->ppc.cpu.gpr[3] = m->argstr;
    m->ppc.cpu.gpr[4] = m->arglen;
    m->ppc.cpu.gpr[5] = m->sysbase;
    m->ppc.cpu.gpr[13] = m->sda_base;
    m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
    m->ppc.cpu.pc = m->entry;
    m->ppc.cpu.msr = 0x2000u; /* FP available */
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), m->arglen);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), m->argstr);
    qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->sysbase);

    exec_loop(m);
    if (m->exited == 1)
        return (int)m->exit_code;
    if (!m->error[0])
        snprintf(m->error, sizeof(m->error), "stopped");
    return -1;
}

/* QRX_MOS_TRACEFN=Name1,Name2: whether calls of `name` are logged, whatever the library (the
 * dispatcher above, QRXOS3's bridged Picasso96 calls) */
int qrx_mos_tracefn(const char *name)
{
    static const char *fns;
    static int fns_read;
    const char *p;
    size_t nl;
    if (!fns_read) { fns = getenv("QRX_MOS_TRACEFN"); fns_read = 1; }
    if (!fns || !name || !name[0])
        return 0;
    nl = strlen(name);
    for (p = fns; (p = strstr(p, name)) != NULL; p += nl)
        if ((p == fns || p[-1] == ',') && (p[nl] == ',' || !p[nl]))
            return 1;
    return 0;
}
