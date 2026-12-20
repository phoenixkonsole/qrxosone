/* QRX OS One - qrx64core: portable x86-64 user-mode interpreter.  See qrx64core.h.
 * Integer ISA of long mode (REX, RIP-relative addressing, 64-bit operands, SYSCALL),
 * x87 (qrx86x87.h) and MMX/SSE/SSE2/SSE3/SSSE3 with XMM0-15 (qrx86simd.h). */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "../qmath/qmath.h"
#include "qrx64core.h"

#define x86cpu x64cpu            /* the shared x87 and SIMD units name the CPU type so */

#if defined(__GNUC__)
#define X86_INLINE static inline __attribute__((always_inline))
#define X86_NORETURN __attribute__((noreturn))
#else
#define X86_INLINE static
#define X86_NORETURN
#endif
#define FAULT(cc, code, addr, msg) x64_raise((cc), (code), (addr), (msg))

static void x64_raise(x64cpu *c, int code, uint64_t addr, const char *msg) X86_NORETURN;
static void x64_raise(x64cpu *c, int code, uint64_t addr, const char *msg)
{
    c->fault = code;
    c->fault_eip = c->cur_eip;
    c->fault_addr = addr;
    strncpy(c->fault_msg, msg ? msg : "", sizeof(c->fault_msg) - 1);
    c->fault_msg[sizeof(c->fault_msg) - 1] = 0;
    if (c->jb) longjmp(*c->jb, 1);
    abort();
}

/* ======================================================================= memory */
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
X86_INLINE uint16_t ld16(const uint8_t *q) { uint16_t v; memcpy(&v, q, 2); return __builtin_bswap16(v); }
X86_INLINE uint32_t ld32(const uint8_t *q) { uint32_t v; memcpy(&v, q, 4); return __builtin_bswap32(v); }
X86_INLINE void st16(uint8_t *q, uint16_t v) { v = __builtin_bswap16(v); memcpy(q, &v, 2); }
X86_INLINE void st32(uint8_t *q, uint32_t v) { v = __builtin_bswap32(v); memcpy(q, &v, 4); }
#else
X86_INLINE uint16_t ld16(const uint8_t *q) { uint16_t v; memcpy(&v, q, 2); return v; }
X86_INLINE uint32_t ld32(const uint8_t *q) { uint32_t v; memcpy(&v, q, 4); return v; }
X86_INLINE void st16(uint8_t *q, uint16_t v) { memcpy(q, &v, 2); }
X86_INLINE void st32(uint8_t *q, uint32_t v) { memcpy(q, &v, 4); }
#endif
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
X86_INLINE uint64_t ld64(const uint8_t *q) { uint64_t v; memcpy(&v, q, 8); return __builtin_bswap64(v); }   /* little endian, any host */
#else
X86_INLINE uint64_t ld64(const uint8_t *q) { uint64_t v; memcpy(&v, q, 8); return v; }
#endif

static uint32_t g_blk_gen = 1;
static uint64_t g_mem_id_next = 1;                           /* the block cache's generation: bumped when a page with a block is written (self-modifying code) or the memory map changes (mmap, munmap, execve) */
void x64_tlb_flush(x64cpu *c)
{
    memset(c->tlb_rtag, 0, sizeof(c->tlb_rtag));
    memset(c->tlb_wtag, 0, sizeof(c->tlb_wtag));
    c->f_lim = 0;
    c->mem_seen = c->mem->serial;
}
/* a mapping change: this thread's TLB now, the others when they run next */
static void tlb_flush(x64cpu *c)
{
    c->map_serial++;
    c->mem->serial++;
    x64_tlb_flush(c);
}
/* The block cache's generation moves only when the code under a decoded block can have changed: a page
 * that carries blocks (X86_PG_BLK) is written, unmapped or replaced. A TLB flush alone no longer moves it:
 * that also runs when each thread catches up (x64_sync_mem), after every Windows API call and for every
 * page Linux maps on demand, and it threw all decoded blocks away ~360 000 times in a Spotify start.
 * Mapping a new page or changing protections leaves the bytes as they are. */
#ifdef QRX_JIT_PROF
static uint64_t g_touch_line[4096], g_prof_build;
#define BLK_TOUCH(p) do { if ((p)->flags & X86_PG_BLK) { (p)->flags &= ~X86_PG_BLK; g_blk_gen++; g_touch_line[__LINE__ & 4095]++; } } while (0)
#else
#define BLK_TOUCH(p) do { if ((p)->flags & X86_PG_BLK) { (p)->flags &= ~X86_PG_BLK; g_blk_gen++; } } while (0)
#endif

void x64_init(x64cpu *c)
{
    memset(c, 0, sizeof(*c));
    c->eflags = 0x202u;
    c->fcw = 0x037F;
    c->ftw = 0xFFFF;
    c->mxcsr = 0x1F80u;
    c->sreg[X86_CS] = 0x33; c->sreg[X86_SS] = 0x2B;
    c->mem = (x64mem *)calloc(1, sizeof(x64mem));
    if (c->mem) { c->mem->refs = 1; c->mem->id = g_mem_id_next++; }
}
void x64_share_mem(x64cpu *c, x64cpu *of)
{
    if (c->mem && !--c->mem->refs) free(c->mem);
    c->mem = of->mem;
    c->mem->refs++;
    x64_tlb_flush(c);
}

static x86page *pg_slot(x64cpu *c, uint64_t a, int create)
{
    x86page **l2, *l3;
    unsigned i1, i2;
    if (a >> X64_VA_BITS) return NULL;
    i1 = (unsigned)(a >> 36); i2 = (unsigned)(a >> 24) & (X64_L2 - 1u);
    l2 = c->mem->l1[i1];
    if (!l2) {
        if (!create) return NULL;
        l2 = (x86page **)calloc(X64_L2, sizeof(*l2));
        if (!l2) return NULL;
        c->mem->l1[i1] = l2;
    }
    l3 = l2[i2];
    if (!l3) {
        if (!create) return NULL;
        l3 = (x86page *)calloc(X64_L3, sizeof(*l3));
        if (!l3) return NULL;
        l2[i2] = l3;
    }
    return l3 + ((a >> 12) & (X64_L3 - 1u));
}
/* A host that runs this core on someone else's page tables (the 68100EC64 board's x86-64 door, service 21)
 * looks pages up itself (X64_PG_LOOKUP), and hears of the page flags the core changes while it runs: a page
 * whose blocks went stale (X64_PG_FLAGS_CHANGED) and a page newly carrying blocks (X64_PG_NEWBLK). */
#ifdef X64_PG_LOOKUP
static x86page *pg(x64cpu *c, uint64_t a) { return X64_PG_LOOKUP(c, a); }
#else
static x86page *pg(x64cpu *c, uint64_t a) { x86page *p = pg_slot(c, a, 0); return p && p->mem ? p : NULL; }
#endif
#ifndef X64_PG_FLAGS_CHANGED
#define X64_PG_FLAGS_CHANGED(c, p) ((void)0)
#endif
#ifndef X64_PG_NEWBLK
#define X64_PG_NEWBLK(c) ((void)0)
#endif

void x64_mem_release(x64mem *m)
{
    unsigned i, j, k;
    if (!m || --m->refs) return;                 /* other threads still use it */
    for (i = 0; i < X64_L1; i++) {
        if (!m->l1[i]) continue;
        for (j = 0; j < X64_L2; j++) {
            x86page *t = m->l1[i][j];
            if (!t) continue;
            for (k = 0; k < X64_L3; k++) if (!(t[k].flags & X86_PG_EXT)) free(t[k].mem);
            free(t);
        }
        free(m->l1[i]);
    }
    free(m);
}
void x64_free(x64cpu *c)
{
    x64mem *m = c->mem;
    c->mem = NULL;
    x64_mem_release(m);
}
x64mem *x64_mem_clone(const x64mem *m)
{
    unsigned i, j, k;
    x64mem *n = (x64mem *)calloc(1, sizeof(*n));
    if (!n) return NULL;
    n->refs = 1; n->id = g_mem_id_next++;
    for (i = 0; i < X64_L1; i++) {
        if (!m->l1[i]) continue;
        if (!(n->l1[i] = (x86page **)calloc(X64_L2, sizeof(x86page *)))) goto oom;
        for (j = 0; j < X64_L2; j++) {
            const x86page *t = m->l1[i][j];
            x86page *u;
            if (!t) continue;
            if (!(u = n->l1[i][j] = (x86page *)calloc(X64_L3, sizeof(x86page)))) goto oom;
            for (k = 0; k < X64_L3; k++) {
                if (!t[k].mem) continue;
                u[k].flags = t[k].flags;
                if (t[k].flags & X86_PG_EXT) { u[k].mem = t[k].mem; continue; }
                if (!(u[k].mem = (uint8_t *)malloc(X86_PAGE_SIZE))) goto oom;
                memcpy(u[k].mem, t[k].mem, X86_PAGE_SIZE);
            }
        }
    }
    return n;
oom:
    x64_mem_release(n);
    return NULL;
}

int x64_map(x64cpu *c, uint64_t addr, uint64_t size, int writable)
{
    uint64_t a = addr & ~(uint64_t)X86_PAGE_MASK, end = addr + size;
    tlb_flush(c);
    for (; a < end; a += X86_PAGE_SIZE) {
        x86page *t = pg_slot(c, a, 1);
        if (!t) return 0;
        if (!t->mem) { t->mem = (uint8_t *)calloc(1, X86_PAGE_SIZE); if (!t->mem) return 0; }
        t->flags = (t->flags & X86_PG_EXT) | (writable ? X86_PG_W : 0);
    }
    return 1;
}
int x64_map_ext(x64cpu *c, uint64_t addr, uint64_t size, uint8_t *host, int writable)
{
    uint64_t off;
    if ((addr | size) & X86_PAGE_MASK) return 0;
    tlb_flush(c);
    for (off = 0; off < size; off += X86_PAGE_SIZE) {
        x86page *t = pg_slot(c, addr + off, 1);
        if (!t) return 0;
        if (t->mem) BLK_TOUCH(t);
        if (t->mem && !(t->flags & X86_PG_EXT)) free(t->mem);
        t->mem = host + off;
        t->flags = X86_PG_EXT | (writable ? X86_PG_W : 0);
    }
    return 1;
}
int x64_protect(x64cpu *c, uint64_t addr, uint64_t size, int writable)
{
    uint64_t a = addr & ~(uint64_t)X86_PAGE_MASK, end = addr + size;
    int ok = 1;
    tlb_flush(c);
    for (; a < end; a += X86_PAGE_SIZE) {
        x86page *t = pg(c, a);
        if (!t) { ok = 0; continue; }
        t->flags = (t->flags & ~X86_PG_W) | (writable ? X86_PG_W : 0);
    }
    return ok;
}
void x64_unmap(x64cpu *c, uint64_t addr, uint64_t size)
{
    uint64_t a = addr & ~(uint64_t)X86_PAGE_MASK, end = addr + size;
    tlb_flush(c);
    for (; a < end; a += X86_PAGE_SIZE) {
        x86page *t = pg_slot(c, a, 0);
        if (!t || !t->mem) continue;
        BLK_TOUCH(t);
        if (!(t->flags & X86_PG_EXT)) free(t->mem);
        t->mem = NULL; t->flags = 0;
    }
}
int x64_is_mapped(x64cpu *c, uint64_t addr) { return pg(c, addr) != NULL; }
/* Is any page in [a, end) mapped?  Same result as a per-page x64_is_mapped loop, but a NULL
 * level-1 slot skips 64 GB and a NULL level-2 slot skips 16 MB at once, so probing a large,
 * untouched range (a fresh mmap of a V8/glibc reservation) is a handful of pointer tests
 * instead of hundreds of thousands of page-table walks. */
int x64_range_has_mapped(x64cpu *c, uint64_t a, uint64_t end)
{
    while (a < end) {
        x86page **l2, *l3;
        unsigned i3;
        if (a >> X64_VA_BITS) return 0;                                 /* above the usable VA space */
        l2 = c->mem->l1[(unsigned)(a >> 36)];
        if (!l2) { a = (a & ~((1ull << 36) - 1u)) + (1ull << 36); continue; }
        l3 = l2[(unsigned)(a >> 24) & (X64_L2 - 1u)];
        if (!l3) { a = (a & ~((1ull << 24) - 1u)) + (1ull << 24); continue; }
        for (i3 = (unsigned)(a >> 12) & (X64_L3 - 1u); i3 < X64_L3 && a < end; i3++, a += X86_PAGE_SIZE)
            if (l3[i3].mem) return 1;
    }
    return 0;
}
x86page *x64_page(x64cpu *c, uint64_t addr) { return pg(c, addr); }
void x64_blk_touch(x64cpu *c, uint64_t addr) { x86page *p = pg(c, addr); if (p) BLK_TOUCH(p); }
void x64_zero_private(x64cpu *c, uint64_t addr, uint64_t size)
{
    uint64_t a = addr & ~(uint64_t)X86_PAGE_MASK, end = addr + size;
    for (; a < end; a += X86_PAGE_SIZE) {
        x86page *t = pg(c, a);
        if (t && !(t->flags & X86_PG_EXT)) { BLK_TOUCH(t); memset(t->mem, 0, X86_PAGE_SIZE); }
    }
}
uint8_t *x64_host_ptr(x64cpu *c, uint64_t a) { x86page *p = pg(c, a); if (!p) return NULL; BLK_TOUCH(p); return p->mem + (a & X86_PAGE_MASK); }
static int write_mem(x64cpu *c, uint64_t addr, const void *src, uint64_t n, int force)
{
    const uint8_t *s = (const uint8_t *)src;
    uint64_t a = addr, left = n;
    /* check every page first: a guest's kernel call either writes everything or nothing */
    while (left) {
        x86page *p = pg(c, a);
        uint64_t k = X86_PAGE_SIZE - (a & X86_PAGE_MASK);
        if (!p || (!force && !(p->flags & X86_PG_W))) return 0;
        if (k > left) k = left;
        a += k; left -= k;
    }
    while (n) {
        x86page *p = pg(c, addr);
        uint64_t off = addr & X86_PAGE_MASK, k = X86_PAGE_SIZE - off;
        if (k > n) k = n;
        BLK_TOUCH(p);
        memcpy(p->mem + off, s, (size_t)k);
        s += k; addr += k; n -= k;
    }
    return 1;
}
int x64_write_mem(x64cpu *c, uint64_t addr, const void *src, uint64_t n) { return write_mem(c, addr, src, n, 0); }
int x64_write_mem_force(x64cpu *c, uint64_t addr, const void *src, uint64_t n) { return write_mem(c, addr, src, n, 1); }
int x64_read_mem(x64cpu *c, uint64_t addr, void *dst, uint64_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n) {
        x86page *p = pg(c, addr);
        uint64_t off = addr & X86_PAGE_MASK, k = X86_PAGE_SIZE - off;
        if (!p) return 0;
        if (k > n) k = n;
        memcpy(d, p->mem + off, (size_t)k);
        d += k; addr += k; n -= k;
    }
    return 1;
}
uint32_t x64_rd32(x64cpu *c, uint64_t a) { uint8_t b[4] = { 0, 0, 0, 0 }; x64_read_mem(c, a, b, 4); return ld32(b); }
uint64_t x64_rd64(x64cpu *c, uint64_t a) { return (uint64_t)x64_rd32(c, a) | ((uint64_t)x64_rd32(c, a + 4) << 32); }
int x64_wr32(x64cpu *c, uint64_t a, uint32_t v) { uint8_t b[4]; st32(b, v); return x64_write_mem(c, a, b, 4); }
int x64_wr64(x64cpu *c, uint64_t a, uint64_t v) { return x64_wr32(c, a, (uint32_t)v) && x64_wr32(c, a + 4, (uint32_t)(v >> 32)); }

/* faulting accessors of the interpreter */
#define TLBI(a) ((unsigned)((a) >> 12) & (X64_TLB - 1u))
#define TAG(a) (((a) & ~(uint64_t)X86_PAGE_MASK) | 1u)
static uint8_t *rptr_slow(x64cpu *c, uint64_t a)
{
    x86page *p = pg(c, a);
    if (!p) FAULT(c, X86_FAULT_PAGE, a, "read from unmapped memory");
    c->tlb_rtag[TLBI(a)] = TAG(a);
    c->tlb_rptr[TLBI(a)] = p->mem;
    return p->mem + (a & X86_PAGE_MASK);
}
static uint8_t *wptr_slow(x64cpu *c, uint64_t a)
{
    x86page *p = pg(c, a);
    if (!p || !(p->flags & X86_PG_W)) FAULT(c, X86_FAULT_PAGE, a, p ? "write to read-only memory" : "write to unmapped memory");
    if (p->flags & X86_PG_BLK) { BLK_TOUCH(p); X64_PG_FLAGS_CHANGED(c, p); }   /* blocks on this page are now stale; let it cache again */
    c->tlb_wtag[TLBI(a)] = TAG(a);
    c->tlb_wptr[TLBI(a)] = p->mem;
    return p->mem + (a & X86_PAGE_MASK);
}
X86_INLINE uint8_t *rptr(x64cpu *c, uint64_t a)
{
    unsigned i = TLBI(a);
    if (c->tlb_rtag[i] == TAG(a)) return c->tlb_rptr[i] + (a & X86_PAGE_MASK);
    return rptr_slow(c, a);
}
X86_INLINE uint8_t *wptr(x64cpu *c, uint64_t a)
{
    unsigned i = TLBI(a);
    if (c->tlb_wtag[i] == TAG(a)) return c->tlb_wptr[i] + (a & X86_PAGE_MASK);
    return wptr_slow(c, a);
}
X86_INLINE uint8_t m_r8(x64cpu *c, uint64_t a) { return *rptr(c, a); }
X86_INLINE void m_w8(x64cpu *c, uint64_t a, uint8_t v) { *wptr(c, a) = v; }
static uint16_t m_r16(x64cpu *c, uint64_t a)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 2) return ld16(rptr(c, a));
    return (uint16_t)(m_r8(c, a) | (m_r8(c, a + 1) << 8));
}
static uint32_t m_r32(x64cpu *c, uint64_t a)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 4) return ld32(rptr(c, a));
    return (uint32_t)m_r16(c, a) | ((uint32_t)m_r16(c, a + 2) << 16);
}
static void m_w16(x64cpu *c, uint64_t a, uint16_t v)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 2) { st16(wptr(c, a), v); return; }
    (void)wptr(c, a + 1);
    m_w8(c, a, (uint8_t)v); m_w8(c, a + 1, (uint8_t)(v >> 8));
}
static void m_w32(x64cpu *c, uint64_t a, uint32_t v)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 4) { st32(wptr(c, a), v); return; }
    (void)wptr(c, a + 3);
    m_w16(c, a, (uint16_t)v); m_w16(c, a + 2, (uint16_t)(v >> 16));
}
static uint64_t m_r64q(x64cpu *c, uint64_t a)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 8) { const uint8_t *q = rptr(c, a); return (uint64_t)ld32(q) | ((uint64_t)ld32(q + 4) << 32); }
    return (uint64_t)m_r32(c, a) | ((uint64_t)m_r32(c, a + 4) << 32);
}
static void m_w64q(x64cpu *c, uint64_t a, uint64_t v)
{
    if ((a & X86_PAGE_MASK) <= X86_PAGE_SIZE - 8) { uint8_t *q = wptr(c, a); st32(q, (uint32_t)v); st32(q + 4, (uint32_t)(v >> 32)); return; }
    (void)wptr(c, a + 7);
    m_w32(c, a, (uint32_t)v); m_w32(c, a + 4, (uint32_t)(v >> 32));
}

/* ======================================================================= flags */
enum { LF_NONE = 0, LF_ADD, LF_ADC, LF_SUB, LF_SBB, LF_LOGIC, LF_INC, LF_DEC, LF_NEG, LF_SHL, LF_SHR, LF_SAR };
static const uint8_t parity_tab[256] = {
#define P2(n) n, n ^ 1, n ^ 1, n
#define P4(n) P2(n), P2(n ^ 1), P2(n ^ 1), P2(n)
#define P6(n) P4(n), P4(n ^ 1), P4(n ^ 1), P4(n)
    P6(1), P6(0), P6(0), P6(1)
#undef P2
#undef P4
#undef P6
};
X86_INLINE uint64_t szmask(int sz) { return sz == 64 ? ~0ull : (1ull << sz) - 1u; }
X86_INLINE uint64_t szsign(int sz) { return 1ull << (sz - 1); }
X86_INLINE void lf_set(x64cpu *c, int op, int sz, uint64_t res, uint64_t a, uint64_t b)
{
    c->lf_op = op; c->lf_sz = sz; c->lf_res = res & szmask(sz); c->lf_a = a; c->lf_b = b;
}
static uint32_t flags_compute(x64cpu *c)
{
    uint32_t f = 0;
    uint64_t m, s, r, a, b;
    if (!c->lf_op) return c->eflags & X86_ARITH;
    m = szmask(c->lf_sz); s = szsign(c->lf_sz); r = c->lf_res; a = c->lf_a & m; b = c->lf_b & m;
    if (!r) f |= X86_ZF;
    if (r & s) f |= X86_SF;
    if (parity_tab[r & 0xFF]) f |= X86_PF;
    switch (c->lf_op) {
    case LF_ADD: if (r < a) f |= X86_CF; if ((a ^ r) & (b ^ r) & s) f |= X86_OF; f |= (uint32_t)((a ^ b ^ r) & X86_AF); break;
    case LF_ADC: if (c->lf_cf ? r <= a : r < a) f |= X86_CF; if ((a ^ r) & (b ^ r) & s) f |= X86_OF; f |= (uint32_t)((a ^ b ^ r) & X86_AF); break;
    case LF_SUB: if (a < b) f |= X86_CF; if ((a ^ b) & (a ^ r) & s) f |= X86_OF; f |= (uint32_t)((a ^ b ^ r) & X86_AF); break;
    case LF_SBB: if (c->lf_cf ? a <= b : a < b) f |= X86_CF; if ((a ^ b) & (a ^ r) & s) f |= X86_OF; f |= (uint32_t)((a ^ b ^ r) & X86_AF); break;
    case LF_LOGIC: break;
    case LF_INC: f |= (uint32_t)c->lf_cf; if (r == s) f |= X86_OF; if ((r & 0xF) == 0) f |= X86_AF; break;
    case LF_DEC: f |= (uint32_t)c->lf_cf; if (r == s - 1) f |= X86_OF; if ((r & 0xF) == 0xF) f |= X86_AF; break;
    case LF_NEG: if (r) f |= X86_CF; if (r == s) f |= X86_OF; f |= (uint32_t)((b ^ r) & X86_AF); break;
    case LF_SHL: { int n = (int)c->lf_b, w = c->lf_sz;
        if (n <= w && ((a >> (w - n)) & 1u)) f |= X86_CF;
        if (((r & s) ? 1u : 0u) ^ (f & X86_CF)) f |= X86_OF;
        break; }
    case LF_SHR: { int n = (int)c->lf_b;
        if (n <= c->lf_sz && ((a >> (n - 1)) & 1u)) f |= X86_CF;
        if (a & s) f |= X86_OF;
        break; }
    case LF_SAR: { int n = (int)c->lf_b, w = c->lf_sz;
        int64_t sa = (int64_t)(a << (64 - w)) >> (64 - w);
        if (n >= w) { if (sa < 0) f |= X86_CF; }
        else if ((sa >> (n - 1)) & 1) f |= X86_CF;
        break; }
    }
    return f;
}
uint32_t x64_get_flags(x64cpu *c)
{
    if (c->lf_op) { c->eflags = (c->eflags & ~X86_ARITH) | flags_compute(c); c->lf_op = LF_NONE; }
    return c->eflags | 0x2u;
}
void x64_set_flags(x64cpu *c, uint32_t f) { c->lf_op = LF_NONE; c->eflags = (f & 0x00254FD5u) | 0x2u; }
#define x86_get_flags x64_get_flags
static int get_cf(x64cpu *c)
{
    uint64_t m;
    switch (c->lf_op) {
    case LF_NONE: return (c->eflags & X86_CF) != 0;
    case LF_SUB: m = szmask(c->lf_sz); return (c->lf_a & m) < (c->lf_b & m);
    case LF_ADD: return c->lf_res < (c->lf_a & szmask(c->lf_sz));
    case LF_LOGIC: return 0;
    case LF_INC: case LF_DEC: return c->lf_cf != 0;
    default: return (flags_compute(c) & X86_CF) != 0;
    }
}
static int cond_slow(x64cpu *c, int cc);
/* the condition codes: compares (cmp, sub) and logical results (test, and...) here, the rest in cond_slow;
 * most branches follow a cmp and ask equal, not equal or above/below */
X86_INLINE int cond(x64cpu *c, int cc)
{
    if (c->lf_op == LF_SUB) {
        uint64_t m;
        switch (cc >> 1) {
        case 2: return (c->lf_res == 0) ^ (cc & 1);                          /* lf_res is masked to the size */
        case 1: m = szmask(c->lf_sz); return ((c->lf_a & m) < (c->lf_b & m)) ^ (cc & 1);
        case 3: m = szmask(c->lf_sz); return ((c->lf_a & m) <= (c->lf_b & m)) ^ (cc & 1);
        default: break;
        }
    } else if (c->lf_op == LF_LOGIC && (cc >> 1) == 2) return (c->lf_res == 0) ^ (cc & 1);
    return cond_slow(c, cc);
}
static int cond_slow(x64cpu *c, int cc)
{
    int r;
    uint32_t f;
    if (c->lf_op == LF_SUB) {
        uint64_t m = szmask(c->lf_sz), a = c->lf_a & m, b = c->lf_b & m;
        int w = c->lf_sz;
        int64_t sa = (int64_t)(a << (64 - w)) >> (64 - w), sb = (int64_t)(b << (64 - w)) >> (64 - w);
        switch (cc >> 1) {
        case 1: r = a < b; return (cc & 1) ? !r : r;
        case 2: r = a == b; return (cc & 1) ? !r : r;
        case 3: r = a <= b; return (cc & 1) ? !r : r;
        case 6: r = sa < sb; return (cc & 1) ? !r : r;
        case 7: r = sa <= sb; return (cc & 1) ? !r : r;
        default: break;
        }
    } else if (c->lf_op == LF_LOGIC) {
        uint64_t s = szsign(c->lf_sz), v = c->lf_res;
        switch (cc >> 1) {
        case 0: case 1: r = 0; return (cc & 1) ? !r : r;
        case 2: case 3: r = v == 0; return (cc & 1) ? !r : r;
        case 4: case 6: r = (v & s) != 0; return (cc & 1) ? !r : r;
        case 7: r = v == 0 || (v & s); return (cc & 1) ? !r : r;
        default: break;
        }
    }
    f = x64_get_flags(c);
    switch (cc >> 1) {
    case 0: r = (f & X86_OF) != 0; break;
    case 1: r = (f & X86_CF) != 0; break;
    case 2: r = (f & X86_ZF) != 0; break;
    case 3: r = (f & (X86_CF | X86_ZF)) != 0; break;
    case 4: r = (f & X86_SF) != 0; break;
    case 5: r = (f & X86_PF) != 0; break;
    case 6: r = !(f & X86_SF) != !(f & X86_OF); break;
    default: r = (f & X86_ZF) || (!(f & X86_SF) != !(f & X86_OF)); break;
    }
    return (cc & 1) ? !r : r;
}
static void set_arith(x64cpu *c, uint32_t mask, uint32_t val)
{
    uint32_t f = x64_get_flags(c);
    c->eflags = (f & ~mask) | (val & mask);
}

/* ======================================================================= decode */
typedef struct {
    uint8_t osz;     /* 16, 32 or 64 */
    uint8_t asz;     /* 32 or 64 */
    uint8_t rep;     /* 0, 0xF2, 0xF3 */
    int8_t seg;      /* -1, X86_FS or X86_GS (the others are flat) */
    uint8_t rex;     /* 0 or 0x40..0x4F */
    uint8_t p66;
    uint8_t imm_after;   /* immediate bytes after mod/rm: RIP-relative is relative to the end */
} prefix_t;
typedef struct { int mod, reg, rm, isreg; uint64_t addr; } modrm_t;

static void fetch_refill(x64cpu *c)
{
    uint8_t *q = rptr(c, c->eip);
    c->f_lo = c->eip & ~(uint64_t)X86_PAGE_MASK;
    c->f_base = q - (c->eip & X86_PAGE_MASK);
    c->f_lim = X86_PAGE_SIZE;
}
X86_INLINE uint8_t fetch8(x64cpu *c)
{
    uint64_t o = c->eip - c->f_lo;
    if (o >= c->f_lim) { fetch_refill(c); o = c->eip - c->f_lo; }
    c->eip++;
    return c->f_base[o];
}
X86_INLINE uint16_t fetch16(x64cpu *c)
{
    uint64_t o = c->eip - c->f_lo;
    uint16_t v;
    if (o + 2 <= c->f_lim) { c->eip += 2; return ld16(c->f_base + o); }
    v = fetch8(c);
    return (uint16_t)(v | (fetch8(c) << 8));
}
X86_INLINE uint32_t fetch32(x64cpu *c)
{
    uint64_t o = c->eip - c->f_lo;
    uint32_t v;
    if (o + 4 <= c->f_lim) { c->eip += 4; return ld32(c->f_base + o); }
    v = fetch16(c);
    return v | ((uint32_t)fetch16(c) << 16);
}
static uint64_t fetch64(x64cpu *c) { uint64_t lo = fetch32(c); return lo | ((uint64_t)fetch32(c) << 32); }
/* immediate of an operand size: 64-bit operands take a sign-extended imm32 */
static uint64_t fetchimm(x64cpu *c, int sz)
{
    switch (sz) {
    case 8: return fetch8(c);
    case 16: return fetch16(c);
    case 32: return fetch32(c);
    default: return (uint64_t)(int64_t)(int32_t)fetch32(c);
    }
}
static int immbytes(int sz) { return sz == 8 ? 1 : sz == 16 ? 2 : 4; }

X86_INLINE uint64_t seg_base(x64cpu *c, const prefix_t *p) { return p->seg == X86_FS ? c->fs_base : p->seg == X86_GS ? c->gs_base : 0; }

X86_INLINE void decode_modrm_x(x64cpu *c, const prefix_t *p, modrm_t *m, int lea)
{
    uint8_t b = fetch8(c);
    uint64_t a = 0;
    int rex = p->rex;
    m->mod = b >> 6; m->reg = ((b >> 3) & 7) | ((rex & 4) << 1); m->rm = (b & 7) | ((rex & 1) << 3);
    m->isreg = (m->mod == 3);
    if (m->isreg) { m->addr = 0; return; }
    if ((b & 7) == 4) {
        uint8_t sib = fetch8(c);
        int sc = sib >> 6, ix = ((sib >> 3) & 7) | ((rex & 2) << 2), bs = (sib & 7) | ((rex & 1) << 3);
        if ((sib & 7) == 5 && m->mod == 0) a = (uint64_t)(int64_t)(int32_t)fetch32(c);
        else a = c->r[bs];
        if (ix != 4) a += c->r[ix] << sc;
    } else if ((b & 7) == 5 && m->mod == 0) {
        int32_t d = (int32_t)fetch32(c);
        a = c->eip + p->imm_after + (uint64_t)(int64_t)d;               /* RIP-relative */
    } else a = c->r[m->rm];
    if (m->mod == 1) a += (uint64_t)(int64_t)(int8_t)fetch8(c);
    else if (m->mod == 2) a += (uint64_t)(int64_t)(int32_t)fetch32(c);
    if (p->asz == 32) a &= 0xFFFFFFFFu;
    if (!lea) a += seg_base(c, p);
    m->addr = a;
}
#define decode_modrm(c, p, m) decode_modrm_x((c), (p), (m), 0)

/* registers: 8-bit with REX are the low bytes of all 16; without REX 4..7 are AH..BH */
X86_INLINE uint64_t reg_get(x64cpu *c, int r, int sz)
{
    switch (sz) {
    case 64: return c->r[r];
    case 32: return (uint32_t)c->r[r];
    case 16: return c->r[r] & 0xFFFF;
    default: return c->r[r] & 0xFF;
    }
}
X86_INLINE void reg_set(x64cpu *c, int r, int sz, uint64_t v)
{
    switch (sz) {
    case 64: c->r[r] = v; break;
    case 32: c->r[r] = (uint32_t)v; break;            /* 32-bit results zero the upper half */
    case 16: c->r[r] = (c->r[r] & ~0xFFFFull) | (v & 0xFFFF); break;
    default: c->r[r] = (c->r[r] & ~0xFFull) | (v & 0xFF); break;
    }
}
X86_INLINE uint64_t reg8_get(x64cpu *c, const prefix_t *p, int r)
{
    if (!p->rex && r >= 4 && r < 8) return (c->r[r - 4] >> 8) & 0xFF;
    return c->r[r] & 0xFF;
}
X86_INLINE void reg8_set(x64cpu *c, const prefix_t *p, int r, uint64_t v)
{
    if (!p->rex && r >= 4 && r < 8) c->r[r - 4] = (c->r[r - 4] & ~0xFF00ull) | ((v & 0xFF) << 8);
    else c->r[r] = (c->r[r] & ~0xFFull) | (v & 0xFF);
}
X86_INLINE uint64_t rg(x64cpu *c, const prefix_t *p, int r, int sz) { return sz == 8 ? reg8_get(c, p, r) : reg_get(c, r, sz); }
X86_INLINE void rs(x64cpu *c, const prefix_t *p, int r, int sz, uint64_t v) { if (sz == 8) reg8_set(c, p, r, v); else reg_set(c, r, sz, v); }
X86_INLINE uint64_t mem_get(x64cpu *c, uint64_t a, int sz)
{
    switch (sz) { case 64: return m_r64q(c, a); case 32: return m_r32(c, a); case 16: return m_r16(c, a); default: return m_r8(c, a); }
}
X86_INLINE void mem_set(x64cpu *c, uint64_t a, int sz, uint64_t v)
{
    switch (sz) { case 64: m_w64q(c, a, v); break; case 32: m_w32(c, a, (uint32_t)v); break; case 16: m_w16(c, a, (uint16_t)v); break; default: m_w8(c, a, (uint8_t)v); break; }
}
X86_INLINE uint64_t rm_get(x64cpu *c, const prefix_t *p, const modrm_t *m, int sz) { return m->isreg ? rg(c, p, m->rm, sz) : mem_get(c, m->addr, sz); }
X86_INLINE void rm_set(x64cpu *c, const prefix_t *p, const modrm_t *m, int sz, uint64_t v) { if (m->isreg) rs(c, p, m->rm, sz, v); else mem_set(c, m->addr, sz, v); }

/* push/pop: 64 bits, or 16 with 66 */
X86_INLINE void push(x64cpu *c, uint64_t v, int sz)
{
    if (sz == 16) { c->r[X64_RSP] -= 2; m_w16(c, c->r[X64_RSP], (uint16_t)v); }
    else { c->r[X64_RSP] -= 8; m_w64q(c, c->r[X64_RSP], v); }
}
X86_INLINE uint64_t pop(x64cpu *c, int sz)
{
    uint64_t v;
    if (sz == 16) { v = m_r16(c, c->r[X64_RSP]); c->r[X64_RSP] += 2; }
    else { v = m_r64q(c, c->r[X64_RSP]); c->r[X64_RSP] += 8; }
    return v;
}

/* the x87 unit wants reg_set(c, X86_EAX, 16, v) and 32-bit helpers by these names */
#define X87_ADDR uint64_t
#include "qrx86x87.h"

/* ======================================================================= ALU */
X86_INLINE uint64_t alu_i(x64cpu *c, int op, uint64_t a, uint64_t b, int sz)   /* alu, inlined (the fast path) */
{
    uint64_t m = szmask(sz), r, cf;
    a &= m; b &= m;
    switch (op) {
    case 0: r = a + b; lf_set(c, LF_ADD, sz, r, a, b); break;
    case 1: r = a | b; lf_set(c, LF_LOGIC, sz, r, a, b); break;
    case 2: cf = (uint64_t)get_cf(c); r = a + b + cf; lf_set(c, LF_ADC, sz, r, a, b); c->lf_cf = cf; break;
    case 3: cf = (uint64_t)get_cf(c); r = a - b - cf; lf_set(c, LF_SBB, sz, r, a, b); c->lf_cf = cf; break;
    case 4: r = a & b; lf_set(c, LF_LOGIC, sz, r, a, b); break;
    case 5: case 7: r = a - b; lf_set(c, LF_SUB, sz, r, a, b); break;
    default: r = a ^ b; lf_set(c, LF_LOGIC, sz, r, a, b); break;
    }
    return r & m;
}
static uint64_t alu(x64cpu *c, int op, uint64_t a, uint64_t b, int sz) { return alu_i(c, op, a, b, sz); }
static uint64_t incdec(x64cpu *c, uint64_t a, int sz, int dec)
{
    uint64_t cf = get_cf(c) ? X86_CF : 0, r = dec ? a - 1 : a + 1;
    lf_set(c, dec ? LF_DEC : LF_INC, sz, r, a, 1);
    c->lf_cf = cf;
    return r & szmask(sz);
}
static uint64_t shift(x64cpu *c, int op, uint64_t a, unsigned n, int sz)
{
    uint64_t m = szmask(sz), s = szsign(sz), r;
    n &= sz == 64 ? 63u : 31u;
    a &= m;
    if (!n) return a;
    switch (op) {
    case 0: case 1: {
        unsigned k = n % (unsigned)sz;
        uint64_t cfv, of;
        r = k ? (op == 0 ? ((a << k) | (a >> (sz - k))) : ((a >> k) | (a << (sz - k)))) & m : a;
        if (op == 0) { cfv = r & 1u; of = ((r & s) ? 1u : 0u) ^ cfv; }
        else { cfv = (r & s) ? 1u : 0u; of = ((r & s) ? 1u : 0u) ^ ((r & (s >> 1)) ? 1u : 0u); }
        set_arith(c, X86_CF | X86_OF, (cfv ? X86_CF : 0) | (of ? X86_OF : 0));
        return r; }
    case 2: case 3: {
        unsigned k = n % (unsigned)(sz + 1), i;
        uint64_t cf = (uint64_t)get_cf(c), of;
        r = a;
        for (i = 0; i < k; i++) {
            if (op == 2) { uint64_t nc = (r & s) ? 1u : 0u; r = ((r << 1) | cf) & m; cf = nc; }
            else { uint64_t nc = r & 1u; r = (r >> 1) | (cf ? s : 0); cf = nc; }
        }
        if (op == 2) of = ((r & s) ? 1u : 0u) ^ cf;
        else of = ((r & s) ? 1u : 0u) ^ ((r & (s >> 1)) ? 1u : 0u);
        if (k) set_arith(c, X86_CF | X86_OF, (cf ? X86_CF : 0) | (of ? X86_OF : 0));
        return r; }
    case 4: case 6:
        r = n < 64 ? (a << n) & m : 0;
        if (n > (unsigned)sz) r = 0;
        lf_set(c, LF_SHL, sz, r, a, n);
        return r;
    case 5:
        r = n < 64 ? a >> n : 0;
        lf_set(c, LF_SHR, sz, r, a, n);
        return r & m;
    default: {
        int64_t sa = (int64_t)(a << (64 - sz)) >> (64 - sz);
        r = (uint64_t)(sa >> (n >= (unsigned)sz ? sz - 1 : (int)n)) & m;
        lf_set(c, LF_SAR, sz, r, a, n);
        return r; }
    }
}
static uint64_t shld(x64cpu *c, uint64_t dst, uint64_t src, unsigned n, int sz, int right)
{
    uint64_t m = szmask(sz), s = szsign(sz), r;
    uint32_t f, cf, of;
    n &= sz == 64 ? 63u : 31u;
    if (!n) return dst & m;
    dst &= m; src &= m;
    if (sz == 16 && n > 16) { n &= 15; if (!n) return dst; }
    if (!right) {
        if (sz == 64) r = (dst << n) | (src >> (64 - n));
        else r = ((((dst << sz) | src) << n) >> sz) & m;
        lf_set(c, LF_SHL, sz, r, dst, n);
        f = x64_get_flags(c);
        cf = (uint32_t)((dst >> (sz - n)) & 1u);
    } else {
        if (sz == 64) r = (dst >> n) | (src << (64 - n));
        else r = ((((src << sz) | dst) >> n)) & m;
        lf_set(c, LF_SHR, sz, r, dst, n);
        f = x64_get_flags(c);
        cf = (uint32_t)((dst >> (n - 1)) & 1u);
    }
    of = ((r ^ dst) & s) ? X86_OF : 0;
    c->eflags = (f & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0) | of;
    return r;
}
/* 64 x 64 -> 128 and 128 / 64 without __int128 (m68k has none) */
static uint64_t mul64(uint64_t a, uint64_t b, uint64_t *hi)
{
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    *hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
    return (mid << 32) | (uint32_t)ll;
}
static int div128(uint64_t hi, uint64_t lo, uint64_t d, uint64_t *q, uint64_t *r)
{
    int i;
    uint64_t qq = 0;
    if (hi >= d) return 0;                 /* quotient does not fit */
    if (!hi) { *q = lo / d; *r = lo % d; return 1; }
    for (i = 0; i < 64; i++) {
        int top = (int)(hi >> 63);
        hi = (hi << 1) | (lo >> 63); lo <<= 1; qq <<= 1;
        if (top || hi >= d) { hi -= d; qq |= 1; }
    }
    *q = qq; *r = hi;
    return 1;
}

static void bad(x64cpu *c, const char *msg) X86_NORETURN;
static void bad(x64cpu *c, const char *msg) { FAULT(c, X86_FAULT_UD, c->cur_eip, msg); }

/* ======================================================================= strings */
static uint64_t acnt(x64cpu *c, const prefix_t *p) { return p->asz == 32 ? (uint32_t)c->r[X64_RCX] : c->r[X64_RCX]; }
static uint64_t areg(x64cpu *c, const prefix_t *p, int r) { return p->asz == 32 ? (uint32_t)c->r[r] : c->r[r]; }
static void aadv(x64cpu *c, const prefix_t *p, int r, int n)
{
    uint64_t d = (c->eflags & X86_DF) ? (uint64_t)(int64_t)-n : (uint64_t)n;
    if (p->asz == 32) c->r[r] = (uint32_t)(c->r[r] + d); else c->r[r] += d;
}
static void string_op(x64cpu *c, const prefix_t *p, uint8_t op, uint64_t start)
{
    int sz = (op & 1) ? p->osz : 8, n = sz / 8, rep = p->rep, iter = 0;
    uint64_t sb = seg_base(c, p);
    for (;;) {
        if (rep && !acnt(c, p)) return;
        /* rep movs / rep stos going up: whole runs inside the source's and the destination's page at once
         * (the bytes of guest memory are little endian on every host). Same faults, same order and the same
         * instruction count as one element at a time; an overlap the copy would run into keeps its
         * replicating effect because a run never reaches into what it has just written. */
        if (rep && p->asz == 64 && !(c->eflags & X86_DF) && (op == 0xA4 || op == 0xA5 || op == 0xAA || op == 0xAB)) {
            uint64_t cnt = c->r[X64_RCX], dst = c->r[X64_RDI], k = (X86_PAGE_SIZE - (dst & X86_PAGE_MASK)) / (unsigned)n;
            if (k > cnt) k = cnt;
            if (k > (uint64_t)(4096 - iter)) k = (uint64_t)(4096 - iter);
            if (op <= 0xA5) {
                uint64_t src = sb + c->r[X64_RSI], ks = (X86_PAGE_SIZE - (src & X86_PAGE_MASK)) / (unsigned)n;
                if (k > ks) k = ks;
                if (dst > src && (dst - src) / (unsigned)n < k) k = (dst - src) / (unsigned)n;
                if (k > 1) {
                    const uint8_t *sp = rptr(c, src);
                    uint8_t *dp = wptr(c, dst);
                    memmove(dp, sp, (size_t)(k * (unsigned)n));
                    c->r[X64_RSI] += k * (unsigned)n;
                }
            } else if (k > 1) {
                uint8_t *dp = wptr(c, dst), pat[8];
                uint64_t v = c->r[X64_RAX], i;
                int same = 1, b;
                for (b = 0; b < n; b++) { pat[b] = (uint8_t)(v >> (8 * b)); if (pat[b] != pat[0]) same = 0; }
                if (same) memset(dp, pat[0], (size_t)(k * (unsigned)n));
                else for (i = 0; i < k; i++) memcpy(dp + i * (unsigned)n, pat, (size_t)n);
            }
            if (k > 1) {
                c->r[X64_RDI] += k * (unsigned)n; c->r[X64_RCX] -= k;
                iter += (int)k;
                if (iter >= 4096) {
                    if (c->r[X64_RCX]) c->eip = start;
                    if (c->left >= (uint32_t)iter) c->left -= (uint32_t)iter;
                    else { c->icount += (uint32_t)iter - c->left; c->left = 0; }
                    return;
                }
                continue;
            }
        }
        switch (op) {
        case 0xA4: case 0xA5: mem_set(c, areg(c, p, X64_RDI), sz, mem_get(c, sb + areg(c, p, X64_RSI), sz)); aadv(c, p, X64_RSI, n); aadv(c, p, X64_RDI, n); break;
        case 0xAA: case 0xAB: mem_set(c, areg(c, p, X64_RDI), sz, reg_get(c, X64_RAX, sz)); aadv(c, p, X64_RDI, n); break;
        case 0xAC: case 0xAD: reg_set(c, X64_RAX, sz, mem_get(c, sb + areg(c, p, X64_RSI), sz)); aadv(c, p, X64_RSI, n); break;
        case 0xA6: case 0xA7: { uint64_t a = mem_get(c, sb + areg(c, p, X64_RSI), sz), b = mem_get(c, areg(c, p, X64_RDI), sz);
            alu(c, 7, a, b, sz); aadv(c, p, X64_RSI, n); aadv(c, p, X64_RDI, n); break; }
        default: { uint64_t b = mem_get(c, areg(c, p, X64_RDI), sz);
            alu(c, 7, reg_get(c, X64_RAX, sz), b, sz); aadv(c, p, X64_RDI, n); break; }
        }
        if (!rep) return;
        if (p->asz == 32) c->r[X64_RCX] = (uint32_t)(c->r[X64_RCX] - 1); else c->r[X64_RCX]--;
        if (op == 0xA6 || op == 0xA7 || op == 0xAE || op == 0xAF) {
            int zf = cond(c, 4);
            if (rep == 0xF3 && !zf) return;
            if (rep == 0xF2 && zf) return;
        }
        if (++iter >= 4096) {
            if (acnt(c, p)) c->eip = start;
            if (c->left >= (uint32_t)iter) c->left -= (uint32_t)iter;
            else { c->icount += (uint32_t)iter - c->left; c->left = 0; }
            return;
        }
    }
}

/* ======================================================================= SIMD */
#define SIMD_ADDR uint64_t
#define SIMD_HAS66(p) ((p)->p66)
#define SIMD_NXMM 16
#define SIMD_MASKMOV_ADDR(c, p) (seg_base((c), (p)) + areg((c), (p), X64_RDI))
#include "qrx86simd.h"

/* int64 -> float (mbits 24) or double (53) with rounding mode rc, by integer arithmetic */
static uint64_t i64_to_fp(int64_t v, int mbits, unsigned rc)
{
    int neg = v < 0, msb = 63, up = 0;
    uint64_t u = neg ? 0u - (uint64_t)v : (uint64_t)v, mant;
    if (!u) return 0;
    while (!((u >> msb) & 1u)) msb--;
    if (msb < mbits) mant = u << (mbits - 1 - msb);
    else {
        int sh = msb - (mbits - 1);
        uint64_t rem = sh ? u & ((1ull << sh) - 1u) : 0, half = sh ? 1ull << (sh - 1) : 0;
        mant = u >> sh;
        switch (rc) {
        case 0: up = rem > half || (rem == half && rem && (mant & 1u)); break;
        case 1: up = neg && rem; break;
        case 2: up = !neg && rem; break;
        default: up = 0; break;
        }
        if (up && ++mant == (1ull << mbits)) { mant >>= 1; msb++; }
    }
    if (mbits == 24) return ((uint64_t)neg << 31) | ((uint64_t)(msb + 127) << 23) | (mant & 0x7FFFFFu);
    return ((uint64_t)neg << 63) | ((uint64_t)(msb + 1023) << 52) | (mant & 0xFFFFFFFFFFFFFull);
}

/* the REX.W forms the shared unit does not know */
static int simd64_exec(x64cpu *c, prefix_t *p, uint8_t op, uint64_t start)
{
    modrm_t m;
    int pf = p->rep == 0xF3 ? PF_F3 : p->rep == 0xF2 ? PF_F2 : p->p66 ? PF_66 : PF_NONE;
    if (!(p->rex & 8)) return 0;
    switch (op) {
    case 0x6E: decode_modrm(c, p, &m); {                     /* movq xmm/mm, r/m64 */
        uint64_t v = m.isreg ? c->r[m.rm] : m_r64q(c, m.addr);
        c->simd_live = 1;
        if (pf == PF_66) { uint32_t *d = c->xmm[m.reg]; d[0] = (uint32_t)v; d[1] = (uint32_t)(v >> 32); d[2] = d[3] = 0; }
        else { c->mmx[m.reg & 7][0] = (uint32_t)v; c->mmx[m.reg & 7][1] = (uint32_t)(v >> 32); }
        return 1; }
    case 0x7E: if (pf == PF_F3) return 0;
        decode_modrm(c, p, &m); {                            /* movq r/m64, xmm/mm */
        const uint32_t *s = pf == PF_66 ? c->xmm[m.reg] : c->mmx[m.reg & 7];
        uint64_t v = (uint64_t)s[0] | ((uint64_t)s[1] << 32);
        c->simd_live = 1;
        if (m.isreg) c->r[m.rm] = v; else m_w64q(c, m.addr, v);
        return 1; }
    case 0x2A: if (pf != PF_F3 && pf != PF_F2) return 0;
        decode_modrm(c, p, &m); {                            /* cvtsi2ss/sd xmm, r/m64: exact integer rounding */
        int64_t v = (int64_t)(m.isreg ? c->r[m.rm] : m_r64q(c, m.addr));
        uint32_t *d = c->xmm[m.reg];
        c->simd_live = 1;
        if (pf == PF_F2) simd_setq(d, 0, i64_to_fp(v, 53, (c->mxcsr >> 13) & 3u));
        else d[0] = (uint32_t)i64_to_fp(v, 24, (c->mxcsr >> 13) & 3u);
        return 1; }
    case 0x2C: case 0x2D: if (pf != PF_F3 && pf != PF_F2) return 0;
        decode_modrm(c, p, &m); {                            /* cvt(t)ss2si / cvt(t)sd2si r64 */
        uint32_t s[4] = { 0, 0, 0, 0 };
        double v; int bad_in;
        simd_src(c, &m, 1, pf == PF_F3 ? 4 : 8, s);
        if (pf == PF_F3) { bad_in = SIMD_F_NAN(s[0]); v = simd_u2f(s[0]); }
        else { uint64_t u = simd_q(s, 0); bad_in = SIMD_D_NAN(u); v = simd_u2d(u); }
        c->simd_live = 1;
        if (bad_in) { c->r[m.reg] = 0x8000000000000000ull; return 1; }
        v = simd_rint(v, op == 0x2C ? 3u : (c->mxcsr >> 13) & 3u);
        if (v >= 9223372036854775808.0 || v < -9223372036854775808.0) c->r[m.reg] = 0x8000000000000000ull;
        else c->r[m.reg] = (uint64_t)x86_d2i64(v);
        return 1; }
    case 0xC3: decode_modrm(c, p, &m);                      /* movnti m64 */
        if (m.isreg) bad(c, "movnti to register");
        m_w64q(c, m.addr, c->r[m.reg]);
        return 1;
    case 0x50: case 0xC5: case 0xD7:                         /* results are 32 bits: zero extended anyway */
        return 0;
    }
    (void)start;
    return 0;
}

int x64_save_fpu(x64cpu *c, uint64_t addr)
{
    jmp_buf jb, *old = c->jb;
    int ok = 0, fault = c->fault;
    uint64_t fe = c->fault_eip, fa = c->fault_addr;
    c->jb = &jb;
    if (!setjmp(jb)) { simd_fxsave(c, addr); ok = 1; }
    c->jb = old; c->fault = fault; c->fault_eip = fe; c->fault_addr = fa;
    return ok;
}
int x64_load_fpu(x64cpu *c, uint64_t addr)
{
    jmp_buf jb, *old = c->jb;
    int ok = 0, fault = c->fault;
    uint64_t fe = c->fault_eip, fa = c->fault_addr;
    c->jb = &jb;
    if (!setjmp(jb)) { simd_fxrstor(c, addr); ok = 1; }
    c->jb = old; c->fault = fault; c->fault_eip = fe; c->fault_addr = fa;
    return ok;
}

/* ======================================================================= execute */
static const uint8_t prefix_tab[256] = {
    [0x26] = 1, [0x2E] = 1, [0x36] = 1, [0x3E] = 1, [0x64] = 1, [0x65] = 1,
    [0x66] = 1, [0x67] = 1, [0xF0] = 1, [0xF2] = 1, [0xF3] = 1
};

static void cpuid(x64cpu *c)
{
    static const char brand[48] = "QRX86-64 Virtual CPU (SSE3/SSSE3)";
    uint32_t leaf = (uint32_t)c->r[X64_RAX], a = 0, b = 0, cc = 0, d = 0;
    if (leaf == 0) { a = 1; b = 0x756E6547u; d = 0x49656E69u; cc = 0x6C65746Eu; }
    else if (leaf == 1) { a = 0x000006F6u; b = 0x00010800u; cc = 0x00000201u | (1u << 13); d = 0x07888111u; }  /* + CX16 */
    else if (leaf == 0x80000000u) a = 0x80000008u;
    else if (leaf == 0x80000001u) { cc = 1u; d = (1u << 11) | (1u << 20) | (1u << 29); }   /* LAHF; SYSCALL NX LM */
    else if (leaf >= 0x80000002u && leaf <= 0x80000004u) {
        const char *s = brand + (leaf - 0x80000002u) * 16;
        uint32_t w[4]; int k;
        for (k = 0; k < 4; k++) w[k] = (uint32_t)(uint8_t)s[4 * k] | (uint32_t)(uint8_t)s[4 * k + 1] << 8 | (uint32_t)(uint8_t)s[4 * k + 2] << 16 | (uint32_t)(uint8_t)s[4 * k + 3] << 24;
        a = w[0]; b = w[1]; cc = w[2]; d = w[3];
    }
    else if (leaf == 0x80000008u) a = 0x00003027u;          /* 39 physical, 48 virtual address bits */
    c->r[X64_RAX] = a; c->r[X64_RBX] = b; c->r[X64_RCX] = cc; c->r[X64_RDX] = d;
}

static void exec_0f(x64cpu *c, prefix_t *p, uint64_t start);

X86_INLINE void exec_one(x64cpu *c)
{
    prefix_t p;
    uint8_t op;
    uint64_t start = c->eip;
    modrm_t m;
    int sz;

    c->cur_eip = start;
    p.osz = 32; p.asz = 64; p.rep = 0; p.seg = -1; p.rex = 0; p.p66 = 0; p.imm_after = 0;
    op = fetch8(c);
    for (;;) {
        if (prefix_tab[op]) {
            switch (op) {
            case 0x66: p.p66 = 1; break;
            case 0x67: p.asz = 32; break;
            case 0xF2: case 0xF3: p.rep = op; break;
            case 0x64: p.seg = X86_FS; break;
            case 0x65: p.seg = X86_GS; break;
            default: break;                      /* ES CS SS DS: flat in long mode; LOCK */
            }
            p.rex = 0;                           /* a REX before a legacy prefix is ignored */
            op = fetch8(c);
            continue;
        }
        if ((op & 0xF0) == 0x40) { p.rex = op; op = fetch8(c); if ((op & 0xF0) == 0x40 || prefix_tab[op]) continue; }
        break;
    }
    p.osz = (p.rex & 8) ? 64 : p.p66 ? 16 : 32;
    sz = p.osz;

    switch (op) {
    case 0x00 ... 0x05: case 0x08 ... 0x0D: case 0x10 ... 0x15: case 0x18 ... 0x1D:
    case 0x20 ... 0x25: case 0x28 ... 0x2D: case 0x30 ... 0x35: case 0x38 ... 0x3D: {
        int aop = op >> 3, form = op & 7, s;
        uint64_t r;
        switch (form) {
        case 0: case 1: s = form ? sz : 8; decode_modrm(c, &p, &m);
            r = alu(c, aop, rm_get(c, &p, &m, s), rg(c, &p, m.reg, s), s); if (aop != 7) rm_set(c, &p, &m, s, r); return;
        case 2: case 3: s = form == 3 ? sz : 8; decode_modrm(c, &p, &m);
            r = alu(c, aop, rg(c, &p, m.reg, s), rm_get(c, &p, &m, s), s); if (aop != 7) rs(c, &p, m.reg, s, r); return;
        case 4: r = alu(c, aop, reg_get(c, X64_RAX, 8), fetch8(c), 8); if (aop != 7) reg_set(c, X64_RAX, 8, r); return;
        default: r = alu(c, aop, reg_get(c, X64_RAX, sz), fetchimm(c, sz), sz); if (aop != 7) reg_set(c, X64_RAX, sz, r); return;
        }
    }
    case 0x50 ... 0x57: { int r = (op & 7) | ((p.rex & 1) << 3); push(c, sz == 16 ? c->r[r] & 0xFFFF : c->r[r], sz == 16 ? 16 : 64); return; }
    case 0x58 ... 0x5F: { int r = (op & 7) | ((p.rex & 1) << 3); uint64_t v = pop(c, sz == 16 ? 16 : 64); if (sz == 16) reg_set(c, r, 16, v); else c->r[r] = v; return; }
    case 0x63: { int64_t v; decode_modrm(c, &p, &m);                      /* movsxd */
        v = (int32_t)(m.isreg ? (uint32_t)c->r[m.rm] : m_r32(c, m.addr));
        reg_set(c, m.reg, sz, (uint64_t)v); return; }
    case 0x68: push(c, fetchimm(c, sz == 16 ? 16 : 64), sz == 16 ? 16 : 64); return;
    case 0x6A: push(c, (uint64_t)(int64_t)(int8_t)fetch8(c), sz == 16 ? 16 : 64); return;
    case 0x69: case 0x6B: {
        int64_t a, b, lo; uint64_t hi; int ovf;
        p.imm_after = (uint8_t)(op == 0x6B ? 1 : immbytes(sz));
        decode_modrm(c, &p, &m);
        if (sz == 64) {
            uint64_t ua = rm_get(c, &p, &m, 64), ub = op == 0x6B ? (uint64_t)(int64_t)(int8_t)fetch8(c) : fetchimm(c, 64), uh, ul;
            ul = mul64(ua, ub, &uh);
            if ((int64_t)ua < 0) uh -= ub;
            if ((int64_t)ub < 0) uh -= ua;
            ovf = uh != (uint64_t)((int64_t)ul >> 63);
            reg_set(c, m.reg, 64, ul);
            lf_set(c, LF_LOGIC, 64, ul, 0, 0); x64_get_flags(c);
            set_arith(c, X86_CF | X86_OF, ovf ? (X86_CF | X86_OF) : 0);
            return;
        }
        a = sz == 16 ? (int16_t)rm_get(c, &p, &m, 16) : (int32_t)rm_get(c, &p, &m, 32);
        b = op == 0x6B ? (int8_t)fetch8(c) : (sz == 16 ? (int16_t)fetch16(c) : (int32_t)fetch32(c));
        lo = a * b; (void)hi;
        ovf = sz == 16 ? lo != (int16_t)lo : lo != (int32_t)lo;
        reg_set(c, m.reg, sz, (uint64_t)lo);
        lf_set(c, LF_LOGIC, sz, (uint64_t)lo, 0, 0); x64_get_flags(c);
        set_arith(c, X86_CF | X86_OF, ovf ? (X86_CF | X86_OF) : 0);
        return; }
    case 0x70 ... 0x7F: { int8_t d = (int8_t)fetch8(c); if (cond(c, op & 15)) c->eip += (uint64_t)(int64_t)d; return; }
    case 0x80: case 0x81: case 0x83: {
        int s = op == 0x80 ? 8 : sz;
        uint64_t imm, r;
        p.imm_after = (uint8_t)(op == 0x81 ? immbytes(s) : 1);
        decode_modrm(c, &p, &m);
        imm = op == 0x81 ? fetchimm(c, s) : op == 0x83 ? (uint64_t)(int64_t)(int8_t)fetch8(c) : fetch8(c);
        r = alu(c, m.reg, rm_get(c, &p, &m, s), imm, s);
        if (m.reg != 7) rm_set(c, &p, &m, s, r);
        return; }
    case 0x84: case 0x85: { int s = op & 1 ? sz : 8; decode_modrm(c, &p, &m); alu(c, 4, rm_get(c, &p, &m, s), rg(c, &p, m.reg, s), s); return; }
    case 0x86: case 0x87: { int s = op & 1 ? sz : 8; uint64_t t; decode_modrm(c, &p, &m);
        t = rm_get(c, &p, &m, s); rm_set(c, &p, &m, s, rg(c, &p, m.reg, s)); rs(c, &p, m.reg, s, t); return; }
    case 0x88: case 0x89: { int s = op & 1 ? sz : 8; decode_modrm(c, &p, &m); rm_set(c, &p, &m, s, rg(c, &p, m.reg, s)); return; }
    case 0x8A: case 0x8B: { int s = op & 1 ? sz : 8; decode_modrm(c, &p, &m); rs(c, &p, m.reg, s, rm_get(c, &p, &m, s)); return; }
    case 0x8C: decode_modrm(c, &p, &m); if (m.reg > 5) bad(c, "bad sreg"); rm_set(c, &p, &m, m.isreg ? sz : 16, c->sreg[m.reg]); return;
    case 0x8D: decode_modrm_x(c, &p, &m, 1); if (m.isreg) bad(c, "LEA reg"); reg_set(c, m.reg, sz, m.addr); return;
    case 0x8E: decode_modrm(c, &p, &m); if (m.reg > 5 || m.reg == X86_CS) bad(c, "bad sreg load"); c->sreg[m.reg] = (uint16_t)rm_get(c, &p, &m, 16); return;
    case 0x8F: { uint64_t v = pop(c, sz == 16 ? 16 : 64); decode_modrm(c, &p, &m); rm_set(c, &p, &m, sz == 16 ? 16 : 64, v); return; }
    case 0x90:
        if (p.rep == 0xF3 && !(p.rex & 1)) {                 /* PAUSE: a spin-wait */
            c->pauses++;
            if (c->yield_on_pause) { c->stop = 1; longjmp(*c->jb, 1); }
            return;
        }
        if (p.rex & 1) { uint64_t t = reg_get(c, X64_RAX, sz); reg_set(c, X64_RAX, sz, reg_get(c, 8, sz)); reg_set(c, 8, sz, t); } return;
    case 0x91 ... 0x97: { int r = (op & 7) | ((p.rex & 1) << 3); uint64_t t = reg_get(c, X64_RAX, sz); reg_set(c, X64_RAX, sz, reg_get(c, r, sz)); reg_set(c, r, sz, t); return; }
    case 0x98: if (sz == 64) c->r[X64_RAX] = (uint64_t)(int64_t)(int32_t)c->r[X64_RAX];
        else if (sz == 32) c->r[X64_RAX] = (uint32_t)(int32_t)(int16_t)c->r[X64_RAX];
        else reg_set(c, X64_RAX, 16, (uint64_t)(int64_t)(int8_t)c->r[X64_RAX]); return;
    case 0x99: if (sz == 64) c->r[X64_RDX] = (c->r[X64_RAX] >> 63) ? ~0ull : 0;
        else if (sz == 32) c->r[X64_RDX] = (c->r[X64_RAX] & 0x80000000u) ? 0xFFFFFFFFu : 0;
        else reg_set(c, X64_RDX, 16, (c->r[X64_RAX] & 0x8000) ? 0xFFFF : 0); return;
    case 0x9B: return;
    case 0x9C: push(c, x64_get_flags(c) & 0x00FCFFFFu, sz == 16 ? 16 : 64); return;
    case 0x9D: { uint64_t f = pop(c, sz == 16 ? 16 : 64); if (sz == 16) f = (x64_get_flags(c) & 0xFFFF0000u) | f;
        x64_set_flags(c, ((uint32_t)f & 0x00244DD5u) | (c->eflags & X86_IF)); return; }
    case 0x9E: { uint32_t f = x64_get_flags(c); c->eflags = (f & ~0xD5u) | (uint32_t)((c->r[X64_RAX] >> 8) & 0xD5u); return; }
    case 0x9F: c->r[X64_RAX] = (c->r[X64_RAX] & ~0xFF00ull) | ((uint64_t)((x64_get_flags(c) & 0xD7u) | 2u) << 8); return;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
        int s = op & 1 ? sz : 8;
        uint64_t a = (p.asz == 32 ? fetch32(c) : fetch64(c)) + seg_base(c, &p);
        if (op < 0xA2) reg_set(c, X64_RAX, s, mem_get(c, a, s)); else mem_set(c, a, s, reg_get(c, X64_RAX, s));
        return; }
    case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
        string_op(c, &p, op, start); return;
    case 0xA8: alu(c, 4, reg_get(c, X64_RAX, 8), fetch8(c), 8); return;
    case 0xA9: alu(c, 4, reg_get(c, X64_RAX, sz), fetchimm(c, sz), sz); return;
    case 0xB0 ... 0xB7: reg8_set(c, &p, (op & 7) | ((p.rex & 1) << 3), fetch8(c)); return;
    case 0xB8 ... 0xBF: { int r = (op & 7) | ((p.rex & 1) << 3);
        if (sz == 64) c->r[r] = fetch64(c); else reg_set(c, r, sz, sz == 16 ? fetch16(c) : fetch32(c)); return; }
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        int s = op & 1 ? sz : 8; unsigned n; uint64_t v;
        p.imm_after = op <= 0xC1 ? 1 : 0;
        decode_modrm(c, &p, &m);
        v = rm_get(c, &p, &m, s);
        n = op <= 0xC1 ? fetch8(c) : op <= 0xD1 ? 1u : (unsigned)(c->r[X64_RCX] & 0xFF);
        rm_set(c, &p, &m, s, shift(c, m.reg, v, n, s));
        return; }
    case 0xC2: { uint16_t n = fetch16(c); c->eip = pop(c, sz == 16 ? 16 : 64); c->r[X64_RSP] += n; return; }
    case 0xC3: c->eip = pop(c, sz == 16 ? 16 : 64); return;
    case 0xCB: case 0xCA: {                                       /* RETF (same privilege): RIP, CS */
        uint16_t n = op == 0xCA ? fetch16(c) : 0; int w = sz == 64 ? 64 : sz == 16 ? 16 : 32;
        uint64_t ip = pop(c, w); c->sreg[X86_CS] = (uint16_t)pop(c, w); c->eip = ip; c->r[X64_RSP] += n; return; }
    case 0xCF: {                                                  /* IRETQ/IRETD: RIP, CS, RFLAGS, RSP, SS (Wine's return to user code) */
        int w = sz == 64 ? 64 : sz == 16 ? 16 : 32;
        uint64_t ip = pop(c, w), cs = pop(c, w), fl = pop(c, w), sp = pop(c, w), ss = pop(c, w);
        c->eip = ip; c->sreg[X86_CS] = (uint16_t)cs; c->sreg[X86_SS] = (uint16_t)ss;
        x64_set_flags(c, (uint32_t)fl);
        c->r[X64_RSP] = w == 64 ? sp : (uint32_t)sp;
        return; }
    case 0xC6: case 0xC7: { int s = op & 1 ? sz : 8; p.imm_after = (uint8_t)immbytes(s); decode_modrm(c, &p, &m);
        if (m.reg) bad(c, "C6/C7 /r"); rm_set(c, &p, &m, s, fetchimm(c, s)); return; }
    case 0xC8: { uint16_t frame = fetch16(c); uint8_t lvl = (uint8_t)(fetch8(c) & 31); uint64_t fp; int w = sz == 16 ? 16 : 64;
        push(c, c->r[X64_RBP], w); fp = c->r[X64_RSP];
        if (lvl) { int i; for (i = 1; i < lvl; i++) { c->r[X64_RBP] -= (uint64_t)(w / 8); push(c, mem_get(c, c->r[X64_RBP], w), w); } push(c, fp, w); }
        if (w == 16) reg_set(c, X64_RBP, 16, fp); else c->r[X64_RBP] = fp;
        c->r[X64_RSP] -= frame; return; }
    case 0xC9: c->r[X64_RSP] = c->r[X64_RBP]; if (sz == 16) reg_set(c, X64_RBP, 16, pop(c, 16)); else c->r[X64_RBP] = pop(c, 64); return;
    case 0xCC: FAULT(c, X86_FAULT_INT3, start, "INT3");
    case 0xCD: { uint8_t v = fetch8(c);
        if (!c->int_hook || !c->int_hook(c, v)) { if (!c->fault) FAULT(c, X86_FAULT_GP, start, "unhandled software interrupt"); }
        if (c->fault || c->stop) longjmp(*c->jb, 1);
        return; }
    case 0xD8 ... 0xDF: fpu_exec(c, &p, op); return;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: {
        int8_t d = (int8_t)fetch8(c); int take;
        if (op == 0xE3) take = !acnt(c, &p);
        else {
            if (p.asz == 32) c->r[X64_RCX] = (uint32_t)(c->r[X64_RCX] - 1); else c->r[X64_RCX]--;
            take = acnt(c, &p) != 0;
            if (op == 0xE0) take = take && !cond(c, 4);
            if (op == 0xE1) take = take && cond(c, 4);
        }
        if (take) c->eip += (uint64_t)(int64_t)d;
        return; }
    case 0xE8: { int64_t d = (int32_t)fetch32(c); push(c, c->eip, 64); c->eip += (uint64_t)d; return; }
    case 0xE9: { int64_t d = (int32_t)fetch32(c); c->eip += (uint64_t)d; return; }
    case 0xEB: { int8_t d = (int8_t)fetch8(c); c->eip += (uint64_t)(int64_t)d; return; }
    case 0xF4: FAULT(c, X86_FAULT_GP, start, "HLT in user mode");
    case 0xF5: { uint32_t f = x64_get_flags(c); c->eflags = f ^ X86_CF; return; }
    case 0xF6: case 0xF7: {
        int s = op & 1 ? sz : 8;
        modrm_t mm;
        uint8_t peek;
        /* TEST r/m, imm has an immediate after the mod/rm: look at the reg field first */
        { uint64_t o = c->eip - c->f_lo; if (o >= c->f_lim) { fetch_refill(c); o = c->eip - c->f_lo; } peek = c->f_base[o]; }
        if (((peek >> 3) & 7) < 2) p.imm_after = (uint8_t)immbytes(s);
        decode_modrm(c, &p, &mm); m = mm;
        switch (m.reg) {
        case 0: case 1: alu(c, 4, rm_get(c, &p, &m, s), fetchimm(c, s), s); return;
        case 2: rm_set(c, &p, &m, s, ~rm_get(c, &p, &m, s)); return;
        case 3: { uint64_t v = rm_get(c, &p, &m, s), r = (0u - v) & szmask(s); rm_set(c, &p, &m, s, r); lf_set(c, LF_NEG, s, r, 0, v); return; }
        case 4: case 5: {
            uint64_t v = rm_get(c, &p, &m, s), lo, hi = 0; int ovf;
            if (s == 8) {
                uint32_t al = (uint32_t)c->r[X64_RAX] & 0xFF; int32_t r16;
                if (m.reg == 4) { r16 = (int32_t)(al * (uint32_t)v); ovf = (r16 & 0xFF00) != 0; }
                else { r16 = (int8_t)al * (int8_t)v; ovf = r16 != (int8_t)r16; }
                reg_set(c, X64_RAX, 16, (uint32_t)r16 & 0xFFFF); lo = (uint32_t)r16 & 0xFF;
            } else if (s == 16) {
                uint32_t ax = (uint32_t)c->r[X64_RAX] & 0xFFFF; int32_t r32;
                if (m.reg == 4) { uint32_t u = ax * (uint32_t)v; r32 = (int32_t)u; ovf = (u >> 16) != 0; }
                else { r32 = (int16_t)ax * (int16_t)v; ovf = r32 != (int16_t)r32; }
                reg_set(c, X64_RAX, 16, (uint32_t)r32 & 0xFFFF); reg_set(c, X64_RDX, 16, ((uint32_t)r32 >> 16) & 0xFFFF); lo = (uint32_t)r32 & 0xFFFF;
            } else if (s == 32) {
                if (m.reg == 4) { uint64_t u = (uint64_t)(uint32_t)c->r[X64_RAX] * (uint32_t)v; lo = (uint32_t)u; hi = u >> 32; ovf = hi != 0; }
                else { int64_t r = (int64_t)(int32_t)c->r[X64_RAX] * (int32_t)v; lo = (uint32_t)r; hi = (uint32_t)((uint64_t)r >> 32); ovf = r != (int32_t)r; }
                c->r[X64_RAX] = lo; c->r[X64_RDX] = hi;
            } else {
                uint64_t a = c->r[X64_RAX];
                lo = mul64(a, v, &hi);
                if (m.reg == 5) { if ((int64_t)a < 0) hi -= v; if ((int64_t)v < 0) hi -= a; ovf = hi != (uint64_t)((int64_t)lo >> 63); }
                else ovf = hi != 0;
                c->r[X64_RAX] = lo; c->r[X64_RDX] = hi;
            }
            lf_set(c, LF_LOGIC, s, lo, 0, 0); x64_get_flags(c);
            set_arith(c, X86_CF | X86_OF, ovf ? (X86_CF | X86_OF) : 0);
            return; }
        default: {
            uint64_t v = rm_get(c, &p, &m, s);
            if (!v) FAULT(c, X86_FAULT_DE, start, "divide by zero");
            if (s == 8) {
                uint32_t ax = (uint32_t)c->r[X64_RAX] & 0xFFFF;
                if (m.reg == 6) { uint32_t q = ax / (uint32_t)v; if (q > 0xFF) FAULT(c, X86_FAULT_DE, start, "divide overflow"); reg_set(c, X64_RAX, 16, ((ax % (uint32_t)v) << 8) | q); }
                else { int32_t n = (int16_t)ax, d = (int8_t)v, q = n / d; if (q > 127 || q < -128) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    reg_set(c, X64_RAX, 16, (((uint32_t)(n % d) & 0xFF) << 8) | ((uint32_t)q & 0xFF)); }
            } else if (s == 16) {
                uint32_t n = (((uint32_t)c->r[X64_RDX] & 0xFFFF) << 16) | ((uint32_t)c->r[X64_RAX] & 0xFFFF);
                if (m.reg == 6) { uint32_t q = n / (uint32_t)v; if (q > 0xFFFF) FAULT(c, X86_FAULT_DE, start, "divide overflow"); reg_set(c, X64_RAX, 16, q); reg_set(c, X64_RDX, 16, n % (uint32_t)v); }
                else { int32_t sn = (int32_t)n, d = (int16_t)v, q; if (sn == INT32_MIN && d == -1) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    q = sn / d; if (q > 32767 || q < -32768) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    reg_set(c, X64_RAX, 16, (uint32_t)q); reg_set(c, X64_RDX, 16, (uint32_t)(sn % d)); }
            } else if (s == 32) {
                uint64_t n = ((uint64_t)(uint32_t)c->r[X64_RDX] << 32) | (uint32_t)c->r[X64_RAX];
                if (m.reg == 6) { uint64_t q = n / (uint32_t)v; if (q > 0xFFFFFFFFull) FAULT(c, X86_FAULT_DE, start, "divide overflow"); c->r[X64_RAX] = (uint32_t)q; c->r[X64_RDX] = (uint32_t)(n % (uint32_t)v); }
                else { int64_t sn = (int64_t)n, d = (int32_t)v, q; if (sn == INT64_MIN && d == -1) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    q = sn / d; if (q > INT32_MAX || q < INT32_MIN) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    c->r[X64_RAX] = (uint32_t)q; c->r[X64_RDX] = (uint32_t)(sn % d); }
            } else {
                uint64_t hi = c->r[X64_RDX], lo = c->r[X64_RAX], q, r;
                if (m.reg == 6) {
                    if (!div128(hi, lo, v, &q, &r)) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                } else {
                    int nneg = (int64_t)hi < 0, dneg = (int64_t)v < 0;
                    uint64_t ah = hi, al = lo, d = dneg ? 0u - v : v;
                    if (nneg) { al = 0u - lo; ah = ~hi + (lo == 0); }
                    if (!div128(ah, al, d, &q, &r)) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    if (nneg != dneg) { if (q > 0x8000000000000000ull) FAULT(c, X86_FAULT_DE, start, "divide overflow"); q = 0u - q; }
                    else if (q > 0x7FFFFFFFFFFFFFFFull) FAULT(c, X86_FAULT_DE, start, "divide overflow");
                    if (nneg) r = 0u - r;
                }
                c->r[X64_RAX] = q; c->r[X64_RDX] = r;
            }
            return; }
        }
    }
    case 0xF8: x64_get_flags(c); c->eflags &= ~X86_CF; return;
    case 0xF9: x64_get_flags(c); c->eflags |= X86_CF; return;
    case 0xFA: case 0xFB: return;
    case 0xFC: c->eflags &= ~X86_DF; return;
    case 0xFD: c->eflags |= X86_DF; return;
    case 0xFE: decode_modrm(c, &p, &m);
        if (m.reg > 1) bad(c, "FE /r");
        rm_set(c, &p, &m, 8, incdec(c, rm_get(c, &p, &m, 8), 8, m.reg == 1)); return;
    case 0xFF: decode_modrm(c, &p, &m);
        switch (m.reg) {
        case 0: case 1: rm_set(c, &p, &m, sz, incdec(c, rm_get(c, &p, &m, sz), sz, m.reg == 1)); return;
        case 2: { uint64_t t = rm_get(c, &p, &m, 64); push(c, c->eip, 64); c->eip = t; return; }
        case 4: c->eip = rm_get(c, &p, &m, 64); return;
        case 6: push(c, rm_get(c, &p, &m, sz == 16 ? 16 : 64), sz == 16 ? 16 : 64); return;
        default: bad(c, "far call/jmp");
        }
    case 0x0F: exec_0f(c, &p, start); return;
    default: bad(c, "unsupported one-byte opcode (long mode)");
    }
}

static void exec_0f(x64cpu *c, prefix_t *pp, uint64_t start)
{
    prefix_t p = *pp;
    modrm_t m;
    int sz = p.osz;
    uint8_t op = fetch8(c);
    if (op >= 0x80 && op <= 0x8F) { int64_t d = (int32_t)fetch32(c); if (cond(c, op & 15)) c->eip += (uint64_t)d; return; }
    if (op >= 0x90 && op <= 0x9F) { decode_modrm(c, &p, &m); rm_set(c, &p, &m, 8, (uint64_t)cond(c, op & 15)); return; }
    if (op >= 0x40 && op <= 0x4F) { uint64_t v; decode_modrm(c, &p, &m); v = rm_get(c, &p, &m, sz); if (cond(c, op & 15)) reg_set(c, m.reg, sz, v); else if (sz == 32) reg_set(c, m.reg, 32, c->r[m.reg]); return; }
    if (op >= 0xC8 && op <= 0xCF) { int r = (op & 7) | ((p.rex & 1) << 3);
        if (sz == 64) { uint64_t v = c->r[r], o = 0; int i; for (i = 0; i < 8; i++) { o = (o << 8) | (v & 0xFF); v >>= 8; } c->r[r] = o; }
        else { uint32_t v = (uint32_t)c->r[r]; c->r[r] = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }
        return; }
    switch (op) {
    case 0x05: {                                                     /* SYSCALL */
        uint64_t next = c->eip;
        c->r[X64_RCX] = next; c->r[X64_R11] = x64_get_flags(c);
        if (!c->syscall_hook || !c->syscall_hook(c)) { if (!c->fault) FAULT(c, X86_FAULT_GP, start, "unhandled SYSCALL"); }
        if (c->fault || c->stop) longjmp(*c->jb, 1);
        return; }
    case 0x0B: FAULT(c, X86_FAULT_UD, start, "UD2");
    case 0x0D: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: decode_modrm(c, &p, &m); return;  /* hints, ENDBR64 */
    case 0x31: { uint64_t t = c->tsc_hook ? c->tsc_hook(c) : x64_icount(c) * 4; c->r[X64_RAX] = (uint32_t)t; c->r[X64_RDX] = (uint32_t)(t >> 32); return; }
    case 0xA2: cpuid(c); return;
    case 0xA0: push(c, c->sreg[X86_FS], 64); return;
    case 0xA1: c->sreg[X86_FS] = (uint16_t)pop(c, 64); return;
    case 0xA8: push(c, c->sreg[X86_GS], 64); return;
    case 0xA9: c->sreg[X86_GS] = (uint16_t)pop(c, 64); return;
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: case 0xBA: {
        int kind; uint64_t bit, v, a = 0;
        if (op == 0xBA) p.imm_after = 1;
        decode_modrm(c, &p, &m);
        if (op == 0xBA) { kind = m.reg - 4; if (kind < 0) bad(c, "0F BA /r"); bit = fetch8(c) & (uint64_t)(sz - 1); a = m.addr; }
        else {
            int64_t off = (int64_t)reg_get(c, m.reg, sz);
            if (sz == 16) off = (int16_t)off; else if (sz == 32) off = (int32_t)off;
            kind = op == 0xA3 ? 0 : op == 0xAB ? 1 : op == 0xB3 ? 2 : 3;
            bit = (uint64_t)off & (uint64_t)(sz - 1);
            if (!m.isreg) a = m.addr + (uint64_t)((off >> (sz == 16 ? 4 : sz == 32 ? 5 : 6)) * (sz / 8));
        }
        v = m.isreg ? reg_get(c, m.rm, sz) : mem_get(c, a, sz);
        set_arith(c, X86_CF, ((v >> bit) & 1u) ? X86_CF : 0);
        if (kind) {
            if (kind == 1) v |= 1ull << bit; else if (kind == 2) v &= ~(1ull << bit); else v ^= 1ull << bit;
            if (m.isreg) reg_set(c, m.rm, sz, v); else mem_set(c, a, sz, v);
        }
        return; }
    case 0xA4: case 0xA5: case 0xAC: case 0xAD: {
        unsigned n; uint64_t dst, src;
        if (op == 0xA4 || op == 0xAC) p.imm_after = 1;
        decode_modrm(c, &p, &m);
        dst = rm_get(c, &p, &m, sz); src = reg_get(c, m.reg, sz);
        n = (op == 0xA4 || op == 0xAC) ? fetch8(c) : (unsigned)(c->r[X64_RCX] & 0xFF);
        rm_set(c, &p, &m, sz, shld(c, dst, src, n, sz, op >= 0xAC));
        return; }
    case 0xAF: {
        int ovf; uint64_t r;
        decode_modrm(c, &p, &m);
        if (sz == 64) {
            uint64_t a = c->r[m.reg], b = rm_get(c, &p, &m, 64), hi;
            r = mul64(a, b, &hi);
            if ((int64_t)a < 0) hi -= b;
            if ((int64_t)b < 0) hi -= a;
            ovf = hi != (uint64_t)((int64_t)r >> 63);
        } else {
            int64_t a = sz == 16 ? (int16_t)reg_get(c, m.reg, 16) : (int32_t)reg_get(c, m.reg, 32);
            int64_t b = sz == 16 ? (int16_t)rm_get(c, &p, &m, 16) : (int32_t)rm_get(c, &p, &m, 32), t = a * b;
            ovf = sz == 16 ? t != (int16_t)t : t != (int32_t)t;
            r = (uint64_t)t;
        }
        reg_set(c, m.reg, sz, r);
        lf_set(c, LF_LOGIC, sz, r, 0, 0); x64_get_flags(c);
        set_arith(c, X86_CF | X86_OF, ovf ? (X86_CF | X86_OF) : 0);
        return; }
    case 0xB0: case 0xB1: {
        int s = op & 1 ? sz : 8; uint64_t v, acc;
        decode_modrm(c, &p, &m);
        v = rm_get(c, &p, &m, s); acc = reg_get(c, X64_RAX, s);
        alu(c, 7, acc, v, s);
        if (acc == v) rm_set(c, &p, &m, s, rg(c, &p, m.reg, s));
        else { reg_set(c, X64_RAX, s, v); if (!m.isreg) rm_set(c, &p, &m, s, v); }
        return; }
    case 0xB6: case 0xB7: { int s = op & 1 ? 16 : 8; decode_modrm(c, &p, &m); reg_set(c, m.reg, sz, rm_get(c, &p, &m, s)); return; }
    case 0xBE: case 0xBF: { int s = op & 1 ? 16 : 8; uint64_t v; decode_modrm(c, &p, &m); v = rm_get(c, &p, &m, s);
        v = s == 8 ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)(int64_t)(int16_t)v; reg_set(c, m.reg, sz, v); return; }
    case 0xBC: case 0xBD: {
        uint64_t v; int i;
        decode_modrm(c, &p, &m); v = rm_get(c, &p, &m, sz);
        if (!v) { set_arith(c, X86_ZF, X86_ZF); return; }
        if (op == 0xBC) { for (i = 0; !((v >> i) & 1u); i++) ; }
        else { for (i = sz - 1; !((v >> i) & 1u); i--) ; }
        reg_set(c, m.reg, sz, (uint64_t)i);
        set_arith(c, X86_ZF, 0);
        return; }
    case 0xC0: case 0xC1: {
        int s = op & 1 ? sz : 8; uint64_t d, sv, r;
        decode_modrm(c, &p, &m);
        d = rm_get(c, &p, &m, s); sv = rg(c, &p, m.reg, s);
        r = alu(c, 0, d, sv, s);
        rs(c, &p, m.reg, s, d);
        rm_set(c, &p, &m, s, r);
        return; }
    case 0xC7: {
        decode_modrm(c, &p, &m);
        if (m.reg != 1 || m.isreg) bad(c, "0F C7");
        if (sz == 64) {                                                  /* CMPXCHG16B */
            uint64_t lo = m_r64q(c, m.addr), hi = m_r64q(c, m.addr + 8);
            (void)wptr(c, m.addr); (void)wptr(c, m.addr + 15);
            if (lo == c->r[X64_RAX] && hi == c->r[X64_RDX]) { m_w64q(c, m.addr, c->r[X64_RBX]); m_w64q(c, m.addr + 8, c->r[X64_RCX]); set_arith(c, X86_ZF, X86_ZF); }
            else { c->r[X64_RAX] = lo; c->r[X64_RDX] = hi; set_arith(c, X86_ZF, 0); }
        } else {
            uint32_t lo = m_r32(c, m.addr), hi = m_r32(c, m.addr + 4);
            if (lo == (uint32_t)c->r[X64_RAX] && hi == (uint32_t)c->r[X64_RDX]) { m_w32(c, m.addr, (uint32_t)c->r[X64_RBX]); m_w32(c, m.addr + 4, (uint32_t)c->r[X64_RCX]); set_arith(c, X86_ZF, X86_ZF); }
            else { c->r[X64_RAX] = lo; c->r[X64_RDX] = hi; set_arith(c, X86_ZF, 0); }
        }
        return; }
    }
    /* MMX / SSE*: immediates after mod/rm for the RIP-relative forms */
    if (op == 0x70 || op == 0x71 || op == 0x72 || op == 0x73 || op == 0xC2 || op == 0xC4 || op == 0xC5 || op == 0xC6) p.imm_after = 1;
    else if (op == 0x3A) p.imm_after = 1;
    if (!c->cpu_level) {
        if (simd64_exec(c, &p, op, start)) return;
        if (simd_exec(c, &p, op, start)) return;
    }
    bad(c, "unsupported 0F opcode (long mode)");
}

/* ======================================================================= run */
static uint32_t budget_refill(x64cpu *c)
{
    uint64_t n;
    c->icount = x64_icount(c);
    if (!c->budget) n = 0xFFFFFFFFu;
    else if (c->icount >= c->budget) n = 0;
    else { n = c->budget - c->icount; if (n > 0xFFFFFFFFu) n = 0xFFFFFFFFu; }
    c->left = c->lbase = (uint32_t)n;
    return c->left;
}
#ifdef QRX_X64_SHADOW
/* QRX_X64_SHADOW (build option, x86-64 hosts, a debugging aid): every SSE instruction with register
 * operands only (ModRM mod 3, no MMX, no memory, no branches) also runs natively on the host with the
 * same registers, flags and MXCSR, and the results are compared with the core's. The first
 * differences of each instruction form are logged (stderr): the bytes, the inputs and both results.
 * The state block: r[16] at 0, rflags at 128, mxcsr at 136, the host's mxcsr at 140, xmm at 144. */
#include <stdio.h>
#include <sys/mman.h>
typedef struct { uint64_t r[16]; uint64_t fl; uint32_t mx, hmx; uint32_t x[16][4]; } shadow_st;
__asm__(".text\n.globl qrx_shadow_tpl\nqrx_shadow_tpl:\n"
"    push %rbx\n push %rbp\n push %r12\n push %r13\n push %r14\n push %r15\n push %rdi\n"
"    stmxcsr 140(%rdi)\n ldmxcsr 136(%rdi)\n"
"    movdqu 144(%rdi), %xmm0\n"
"    movdqu 160(%rdi), %xmm1\n"
"    movdqu 176(%rdi), %xmm2\n"
"    movdqu 192(%rdi), %xmm3\n"
"    movdqu 208(%rdi), %xmm4\n"
"    movdqu 224(%rdi), %xmm5\n"
"    movdqu 240(%rdi), %xmm6\n"
"    movdqu 256(%rdi), %xmm7\n"
"    movdqu 272(%rdi), %xmm8\n"
"    movdqu 288(%rdi), %xmm9\n"
"    movdqu 304(%rdi), %xmm10\n"
"    movdqu 320(%rdi), %xmm11\n"
"    movdqu 336(%rdi), %xmm12\n"
"    movdqu 352(%rdi), %xmm13\n"
"    movdqu 368(%rdi), %xmm14\n"
"    movdqu 384(%rdi), %xmm15\n"
"    pushq 128(%rdi)\n popfq\n"
"    movq 8(%rdi), %rcx\n"
"    movq 16(%rdi), %rdx\n"
"    movq 24(%rdi), %rbx\n"
"    movq 40(%rdi), %rbp\n"
"    movq 48(%rdi), %rsi\n"
"    movq 64(%rdi), %r8\n"
"    movq 72(%rdi), %r9\n"
"    movq 80(%rdi), %r10\n"
"    movq 88(%rdi), %r11\n"
"    movq 96(%rdi), %r12\n"
"    movq 104(%rdi), %r13\n"
"    movq 112(%rdi), %r14\n"
"    movq 120(%rdi), %r15\n"
"    movq 0(%rdi), %rax\n"
"    movq 56(%rdi), %rdi\n"
".globl qrx_shadow_tpl_insn\nqrx_shadow_tpl_insn:\n"
"    .fill 16, 1, 0x90\n"
"    push %rax\n movq 8(%rsp), %rax\n"
"    movq %rcx, 8(%rax)\n"
"    movq %rdx, 16(%rax)\n"
"    movq %rbx, 24(%rax)\n"
"    movq %rbp, 40(%rax)\n"
"    movq %rsi, 48(%rax)\n"
"    movq %rdi, 56(%rax)\n"
"    movq %r8, 64(%rax)\n"
"    movq %r9, 72(%rax)\n"
"    movq %r10, 80(%rax)\n"
"    movq %r11, 88(%rax)\n"
"    movq %r12, 96(%rax)\n"
"    movq %r13, 104(%rax)\n"
"    movq %r14, 112(%rax)\n"
"    movq %r15, 120(%rax)\n"
"    popq 0(%rax)\n pushfq\n popq 128(%rax)\n"
"    movdqu %xmm0, 144(%rax)\n"
"    movdqu %xmm1, 160(%rax)\n"
"    movdqu %xmm2, 176(%rax)\n"
"    movdqu %xmm3, 192(%rax)\n"
"    movdqu %xmm4, 208(%rax)\n"
"    movdqu %xmm5, 224(%rax)\n"
"    movdqu %xmm6, 240(%rax)\n"
"    movdqu %xmm7, 256(%rax)\n"
"    movdqu %xmm8, 272(%rax)\n"
"    movdqu %xmm9, 288(%rax)\n"
"    movdqu %xmm10, 304(%rax)\n"
"    movdqu %xmm11, 320(%rax)\n"
"    movdqu %xmm12, 336(%rax)\n"
"    movdqu %xmm13, 352(%rax)\n"
"    movdqu %xmm14, 368(%rax)\n"
"    movdqu %xmm15, 384(%rax)\n"
"    stmxcsr 136(%rax)\n ldmxcsr 140(%rax)\n cld\n"
"    pop %rdi\n pop %r15\n pop %r14\n pop %r13\n pop %r12\n pop %rbp\n pop %rbx\n ret\n"
".globl qrx_shadow_tpl_end\nqrx_shadow_tpl_end:\n");
extern const uint8_t qrx_shadow_tpl[], qrx_shadow_tpl_insn[], qrx_shadow_tpl_end[];
static uint8_t *g_shadow_code;
static size_t g_shadow_at;
typedef struct { uint32_t key, n, bad; } shadow_form;
static shadow_form g_shadow_forms[8192];
/* the form of the instruction at eip if shadowing it is safe; 0 if not */
static uint32_t shadow_key(const uint8_t *b, int *mmx)
{
    unsigned i = 0, pf = 0, w = 0, op, map = 1, modrm, rex = 0;
    for (; i < 6; i++) { if (b[i] == 0x66) pf |= 1; else if (b[i] == 0xF2) pf |= 2; else if (b[i] == 0xF3) pf |= 4; else break; }
    if (b[i] == 0xF0 || b[i] == 0x2E || b[i] == 0x3E || b[i] == 0x26 || b[i] == 0x36 || b[i] == 0x64 || b[i] == 0x65 || b[i] == 0x67) return 0;
    if ((b[i] & 0xF0) == 0x40) { rex = b[i]; w = b[i] >> 3 & 1; i++; }
    if (b[i++] != 0x0F) return 0;
    op = b[i++];
    if (op == 0x38 || op == 0x3A) { map = op == 0x38 ? 2 : 3; op = b[i++]; }
    modrm = b[i];
    if ((modrm >> 6) != 3) return 0;
    if (map == 1) {
        int sse = (op >= 0x10 && op <= 0x17) || (op >= 0x28 && op <= 0x2F) || (op >= 0x50 && op <= 0x7F) || op == 0xC2 || (op >= 0xC4 && op <= 0xC6) || (op >= 0xD0 && op <= 0xFE);
        if (!sse || op == 0x77 || op == 0xF7) return 0;                 /* emms, maskmov (memory) */
        *mmx = !pf && ((op >= 0x60 && op <= 0x7F) || op >= 0xD0 || op == 0xC4 || op == 0xC5 || op == 0x2A || op == 0x2C || op == 0x2D);
        if (op == 0x2A || op == 0x2C || op == 0x2D) *mmx = pf <= 1;        /* cvtpi2ps/pd, cvt(t)ps2pi/pd2pi use MMX */
        if (op == 0x52 || op == 0x53) return 0;                            /* rcp/rsqrt: approximations, CPUs differ */
        if (pf && (op == 0xD6) && pf == 4) *mmx = 1;                      /* movq2dq */
        if (pf == 2 && op == 0xD6) *mmx = 1;                               /* movdq2q */
    } else *mmx = !pf;
    if (*mmx) return 0;
    if (map == 1) {                                                        /* a general register operand must not be rsp (the host's here) */
        unsigned g = 99;
        if (op == 0x50 || op == 0x2C || op == 0x2D || op == 0xC5 || op == 0xD7) g = ((modrm >> 3) & 7) | (rex & 4 ? 8 : 0);
        if (op == 0x2A || op == 0x6E || (op == 0x7E && pf != 4) || op == 0xC4) g = (modrm & 7) | (rex & 1 ? 8 : 0);
        if (g == 4) return 0;
    }                                                                      /* 0F 38 / 0F 3A (SSSE3): no general registers */
    return (uint32_t)pf << 24 | (uint32_t)w << 23 | (uint32_t)map << 20 | op << 8 | ((modrm >> 3) & 7) << 1 | 1;
}
static void shadow_check(x64cpu *c, const uint8_t *b, unsigned len, uint32_t key, const shadow_st *in)
{
    shadow_st nat = *in, emu;
    unsigned h = (key * 2654435761u) >> 19, k, i;
    shadow_form *f;
    while (g_shadow_forms[h].n && g_shadow_forms[h].key != key) h = (h + 1) & 8191;
    f = &g_shadow_forms[h]; f->key = key; f->n++;
    if (f->n > 2000 && (f->n & 255)) return;                              /* sample later on */
    if (!g_shadow_code) {
        size_t tl = (size_t)(qrx_shadow_tpl_end - qrx_shadow_tpl);
        g_shadow_code = mmap(NULL, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (g_shadow_code == MAP_FAILED) { g_shadow_code = NULL; return; }
        memcpy(g_shadow_code, qrx_shadow_tpl, tl);
        g_shadow_at = (size_t)(qrx_shadow_tpl_insn - qrx_shadow_tpl);
    }
    /* the instruction must not name rsp (ModRM reg or rm 4 without REX.R/B): it is the host's here */
    memset(g_shadow_code + g_shadow_at, 0x90, 16);
    memcpy(g_shadow_code + g_shadow_at, b, len);
    __builtin___clear_cache((char *)g_shadow_code, (char *)g_shadow_code + 4096);
    ((void (*)(shadow_st *))g_shadow_code)(&nat);
    memset(&emu, 0, sizeof emu);
    memcpy(emu.r, c->r, sizeof emu.r); emu.fl = x64_get_flags(c); emu.mx = c->mxcsr; memcpy(emu.x, c->xmm, sizeof emu.x);
    {   int bad = 0;
        for (k = 0; k < 16; k++) if (k != 4 && nat.r[k] != emu.r[k]) bad = 1;
        if ((nat.fl ^ emu.fl) & 0x8D5) bad = 1;
        for (k = 0; k < 16; k++) if (memcmp(nat.x[k], emu.x[k], 16)) bad = 1;
        if ((nat.mx ^ emu.mx) & ~0x3Fu) bad = 1;
        if (!bad || f->bad >= 3) return;
        f->bad++;
        fprintf(stderr, "[qrx-x64 shadow] form %08x differs:", key);
        for (i = 0; i < len; i++) fprintf(stderr, " %02x", b[i]);
        fprintf(stderr, "  (mxcsr in %08x)\n", in->mx);
        for (k = 0; k < 16; k++) {
            if (k != 4 && nat.r[k] != emu.r[k]) fprintf(stderr, "   r%u in %016llx native %016llx core %016llx\n", k, (unsigned long long)in->r[k], (unsigned long long)nat.r[k], (unsigned long long)emu.r[k]);
            if (memcmp(nat.x[k], emu.x[k], 16)) fprintf(stderr, "   xmm%u in %08x%08x%08x%08x native %08x%08x%08x%08x core %08x%08x%08x%08x\n", k,
                in->x[k][3], in->x[k][2], in->x[k][1], in->x[k][0], nat.x[k][3], nat.x[k][2], nat.x[k][1], nat.x[k][0], emu.x[k][3], emu.x[k][2], emu.x[k][1], emu.x[k][0]);
        }
        if ((nat.fl ^ emu.fl) & 0x8D5) fprintf(stderr, "   flags in %llx native %llx core %llx\n", (unsigned long long)in->fl, (unsigned long long)nat.fl, (unsigned long long)emu.fl);
        if ((nat.mx ^ emu.mx) & ~0x3Fu) fprintf(stderr, "   mxcsr native %x core %x\n", nat.mx, emu.mx);
    }
}
#define SHADOW_PRE(c) uint8_t sh_b[16]; uint32_t sh_key = 0; uint64_t sh_eip = c->eip; shadow_st sh_in; int sh_mmx = 0; \
    if (x64_read_mem(c, c->eip, sh_b, 16) && (sh_key = shadow_key(sh_b, &sh_mmx)) != 0) { \
        memcpy(sh_in.r, c->r, sizeof sh_in.r); sh_in.fl = (x64_get_flags(c) & 0x8D5) | 2; sh_in.mx = c->mxcsr; memcpy(sh_in.x, c->xmm, sizeof sh_in.x); }
#define SHADOW_POST(c) if (sh_key && !c->fault && c->eip > sh_eip && c->eip - sh_eip <= 15) shadow_check(c, sh_b, (unsigned)(c->eip - sh_eip), sh_key, &sh_in)
#else
#define SHADOW_PRE(c) ((void)0)
#define SHADOW_POST(c) ((void)0)
#endif
#ifdef QRX_X64_OPSTAT
/* QRX_X64_OPSTAT (build option, a debugging aid): which instruction forms ran, counted by prefixes
 * (66 F2 F3, REX.W), opcode (0F, 0F 38, 0F 3A maps), ModRM register field and register/memory
 * operand. Written at exit to $QRX_X64_OPSTAT_FILE, one line per form with an example's bytes. */
#include <stdio.h>
#include <signal.h>
#include <unistd.h>
typedef struct { uint32_t key; uint64_t n; uint8_t ex[16]; } opstat_t;
static opstat_t g_opstat[65536];
static void opstat_dump(void)
{
    const char *f = getenv("QRX_X64_OPSTAT_FILE");
    FILE *o = f ? fopen(f, "w") : NULL;
    unsigned i, k;
    if (!o) return;
    for (i = 0; i < 65536; i++) if (g_opstat[i].n) {
        fprintf(o, "%08x %llu", g_opstat[i].key, (unsigned long long)g_opstat[i].n);
        for (k = 0; k < 15; k++) fprintf(o, " %02x", g_opstat[i].ex[k]);
        fputc('\n', o);
    }
    fclose(o);
}
static void opstat_sig(int sig) { (void)sig; opstat_dump(); _exit(130); }
static void opstat_note(x64cpu *c)
{
    static int init;
    uint8_t b[16];
    unsigned i = 0, pf = 0, w = 0, map = 0, op, modrm = 0, h;
    uint32_t key;
    if (!init) { init = 1; atexit(opstat_dump); signal(SIGINT, opstat_sig); signal(SIGTERM, opstat_sig); }
    if (!x64_read_mem(c, c->eip, b, 16)) return;
    for (; i < 14; i++) {
        if (b[i] == 0x66) pf |= 1; else if (b[i] == 0xF2) pf |= 2; else if (b[i] == 0xF3) pf |= 4;
        else if (b[i] == 0xF0 || b[i] == 0x2E || b[i] == 0x3E || b[i] == 0x26 || b[i] == 0x36 || b[i] == 0x64 || b[i] == 0x65 || b[i] == 0x67) ;
        else break;
    }
    if ((b[i] & 0xF0) == 0x40) { w = (b[i] >> 3) & 1; i++; }
    op = b[i++];
    if (op == 0x0F) { op = b[i++]; map = 1; if (op == 0x38 || op == 0x3A) { map = op == 0x38 ? 2 : 3; op = b[i++]; } }
    if (!map) return;                                          /* only the 0F maps (SIMD and system) */
    modrm = b[i];
    key = (uint32_t)pf << 24 | (uint32_t)w << 23 | (uint32_t)map << 20 | op << 8 | ((modrm >> 3) & 7) << 1 | ((modrm >> 6) == 3);
    h = (key * 2654435761u) >> 16;
    while (g_opstat[h].n && g_opstat[h].key != key) h = (h + 1) & 65535;
    if (!g_opstat[h].n) { g_opstat[h].key = key; memcpy(g_opstat[h].ex, b, 16); }
    g_opstat[h].n++;
}
#define OPSTAT(c) opstat_note(c)
#else
#define OPSTAT(c) ((void)0)
#endif
/* ===================================================================== fast path and block cache
 * The commonest instruction forms (mov, the ALU group, cmp/test, lea, movzx/movsxd, push/pop, jumps,
 * call/ret) are classified once from their bytes into a compact blkop and run by the same helpers as
 * exec_one. The block cache decodes a straight run of them starting at an
 * address into one array and runs the array at a time; it is looked up only at the run's start, so the
 * decoded ops lie together in memory, so it does not re-read the code bytes every instruction the way a
 * per-instruction cache would. A page with a block start carries X86_PG_BLK; a write to it, a change of the
 * memory map, and the memory's own id all show in checks every block makes on entry, so code written again
 * (JITs: V8), a forked or exec'd address space, and self-modifying code are all decoded afresh.
 * On by default on every host; QRX_X64_BLK=0 turns it off. Measured by host instruction count (callgrind),
 * the metric that governs the slow targets (m68k64, AArch64): gzip -44 %, the Chromium/SwiftShader
 * screenshot -11 %. It used to be off on x86-64 hosts, where it cost wall time; since 2026-12-19 (see
 * QRX_WIN64.md, "Block-Cache") it remembers where no block can start, invalidates only when a page that
 * carries blocks really changes, covers shifts/mov imm/test imm/inc/dec/indirect call/jmp, moves the
 * fetch window across pages itself and dispatches its hottest ops direct-threaded: Spotify (Linux) to its
 * login page -8 % wall time on x86-64, -18 % host instructions against the old block cache, and only
 * 2.4 % of the guest instructions still go through exec_one (was 14 %). The emulator runs all guest
 * threads on one host thread (cooperative), so the cache's static state needs no lock. */
enum { FC_NONE = 0, FC_UNSUP, FC_ALU_RM_R, FC_ALU_R_RM, FC_ALU_ACC, FC_GRP1, FC_TEST, FC_MOV_RM_R, FC_MOV_R_RM, FC_LEA,
       FC_MOVSXD, FC_MOVZX, FC_MOV_R_IMM, FC_JCC, FC_JMP, FC_CALL, FC_RET, FC_PUSH, FC_POP,
       /* a 0F (SIMD/x87/misc) instruction that has no specialised kind: it only carries its byte length,
        * so the block runs on past it; exec_one re-decodes and runs the one instruction (see fc_exec). */
       FC_REPLAY,
       /* a 0F op run straight through simd64_exec/simd_exec from a rebuilt prefix (skips the prefix loop and
        * the exec_0f dispatch chain); non-SIMD 0F ops fall back to exec_one. See simd_fill / fc_exec. */
       FC_SIMD,
       /* register and plain load/store forms of 32 and 64 bits, made from the ones above: reg = destination, rm = source */
       FC_MOV_RR, FC_MOV_LD, FC_MOV_ST, FC_ALU_RR, FC_ALU_RI, FC_TEST_RR,
       /* the next most frequent forms in Chromium/SwiftShader code (Spotify start: ~600 M times a block
        * could not start, 160 M of them a shift by imm8): shifts and rotates (aop = /r, cc = 1: count in CL),
        * mov r/m,imm, test r/m,imm, test acc,imm, inc/dec r/m, push r/m, call/jmp r/m and nop */
       FC_SHIFT, FC_MOV_RM_IMM, FC_TEST_I, FC_TEST_ACC, FC_INCDEC, FC_PUSH_RM, FC_CALL_IND, FC_JMP_IND, FC_NOP,
       /* not/neg r/m (aop 2/3), cbw/cwde/cdqe (aop 0) and cwd/cdq/cqo (aop 1), leave, imul r,r/m (cc 0) and
        * imul r,r/m,imm (cc 1), movsx r,r/m8/16 */
       FC_NOTNEG, FC_CONV, FC_LEAVE, FC_IMUL, FC_MOVSX,
       /* mul/imul/div/idiv r/m (aop = /r; the interpreter replays it, the JIT has its own), setcc r/m8, cmovcc */
       FC_MULDIV, FC_SETCC, FC_CMOV,
       /* xchg r/m, r (86/87) and xchg rax, r (91..97, REX.B 90): reg and rm as the modrm byte has them */
       FC_XCHG, FC_COUNT };
typedef char fc_threaded_table_lists_every_kind[FC_XCHG + 1 == FC_COUNT ? 1 : -1];   /* see blk_step */
#define FC_NOREG 0xFF
typedef struct {                                   /* 32 bytes: one decoded operation */
    int64_t imm;
    int32_t disp;
    uint8_t len, kind, sz, s, rex, aop, isreg, reg, rm, base, index, scale, ripr, cc;
    uint8_t seg;                                   /* 0, or X86_FS/X86_GS + 1: the segment base fc_addr adds */
} blkop;
typedef char blkop_is_32_bytes[sizeof(blkop) == 32 ? 1 : -1];
/* byte length of a two-byte (0F) instruction, counted from B[0]; i0 is the index of the opcode byte that
 * follows the 0F (so any legacy prefixes, REX and the 0F are already before it). 0 when it would run past
 * the lim bytes op_fill sees. Mirrors the modrm/SIB/disp walk of decode_modrm_x and the imm8 set of exec_0f;
 * an exact length lets the block continue, a wrong one only ends the block early (exec_one is authoritative
 * on where the next instruction starts, so FC_REPLAY stays correct either way). */
static uint8_t simd0f_len(const uint8_t *B, uint8_t i0, uint8_t lim)
{
    uint8_t i = i0, op2, mb, mod, imm = 0;
    if (i >= lim) return 0;
    op2 = B[i++];
    switch (op2) {                                                    /* no modrm */
    case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0B: case 0x30: case 0x31: case 0x32:
    case 0x33: case 0x34: case 0x35: case 0x37: case 0x77: case 0xA0: case 0xA1: case 0xA2: case 0xA8:
    case 0xA9: case 0xAA: case 0xC8 ... 0xCF: return i;
    case 0x80 ... 0x8F: return i + 4 > lim ? 0 : (uint8_t)(i + 4);
    default: break;
    }
    if (op2 == 0x38) { if (i >= lim) return 0; i++; }                /* 0F 38 xx: three-byte, no imm8 */
    else if (op2 == 0x3A) { if (i >= lim) return 0; i++; imm = 1; }  /* 0F 3A xx: three-byte, imm8 */
    else if (op2 == 0x70 || op2 == 0x71 || op2 == 0x72 || op2 == 0x73 || op2 == 0xA4 || op2 == 0xAC || op2 == 0xBA ||
             op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6) imm = 1;
    if (i >= lim) return 0;
    mb = B[i++]; mod = (uint8_t)(mb >> 6);
    if (mod != 3) {
        if ((mb & 7) == 4) { uint8_t sib; if (i >= lim) return 0; sib = B[i++];   /* SIB */
            if ((sib & 7) == 5 && mod == 0) i += 4; }                             /* disp32 (no base) */
        else if ((mb & 7) == 5 && mod == 0) i += 4;                              /* RIP-relative disp32 */
        if (mod == 1) i += 1; else if (mod == 2) i += 4;                          /* disp8 / disp32 */
    }
    i += imm;
    return i > lim ? 0 : i;
}
/* byte length of any instruction exec_one runs without leaving the straight line (prefixes, REX, one-byte
 * and 0F opcodes); 0 when it is not known, runs past lim, or may transfer control in a way the block loop
 * should not see mid-block (int/iret/far/loop/hlt/in/out). Feeds FC_REPLAY: a wrong length only ends the
 * block (the loop compares where exec_one left eip with where the op said the next one starts). */
static uint8_t x86_len(const uint8_t *B, uint8_t lim)
{
    uint8_t i = 0, op, rex = 0, p66 = 0, a67 = 0, mb, mod, imm = 0, z;
    while (i < lim && i < 4 && prefix_tab[B[i]]) { if (B[i] == 0x66) p66 = 1; else if (B[i] == 0x67) a67 = 1; i++; }
    if (i < lim && (B[i] & 0xF0) == 0x40) rex = B[i++];
    if (i >= lim) return 0;
    op = B[i++];
    if (op == 0x0F) return simd0f_len(B, i, lim);
    z = (uint8_t)((rex & 8) ? 4 : p66 ? 2 : 4);                      /* imm16/32 */
    switch (op) {
    case 0x00 ... 0x3F:
        if ((op & 7) >= 6) return 0;                                  /* push/pop seg, daa..., and the prefixes */
        if ((op & 7) == 4) { imm = 1; goto noModrm; }
        if ((op & 7) == 5) { imm = z; goto noModrm; }
        break;
    case 0x50 ... 0x5F: case 0x90 ... 0x99: case 0x9B ... 0x9F: case 0xA4 ... 0xA7: case 0xAA ... 0xAF:
    case 0xC9: case 0xD7: case 0xF5: case 0xF8 ... 0xFD: goto noModrm;
    case 0x63: case 0x84 ... 0x8F: case 0xD0 ... 0xD3: case 0xD8 ... 0xDF: case 0xFE: break;
    case 0x69: case 0x81: case 0xC7: imm = z; break;
    case 0x6B: case 0x80: case 0x83: case 0xC0: case 0xC1: case 0xC6: imm = 1; break;
    case 0x68: imm = z; goto noModrm;
    case 0x6A: case 0x70 ... 0x7F: case 0xA8: case 0xB0 ... 0xB7: case 0xEB: imm = 1; goto noModrm;
    case 0xA9: imm = z; goto noModrm;
    case 0xB8 ... 0xBF: imm = (rex & 8) ? 8 : z; goto noModrm;
    case 0xA0 ... 0xA3: imm = a67 ? 4 : 8; goto noModrm;              /* moffs */
    case 0xC3: goto noModrm;
    case 0xC8: imm = 3; goto noModrm;                                  /* enter imm16, imm8 */
    case 0xE8: case 0xE9: imm = 4; goto noModrm;
    case 0xF6: case 0xF7: case 0xFF:
        if (i >= lim) return 0;
        if (op == 0xFF) { uint8_t r = (B[i] >> 3) & 7; if (r == 3 || r == 5 || r == 7) return 0; }
        else if (((B[i] >> 3) & 7) <= 1) imm = op == 0xF6 ? 1 : z;
        break;
    default: return 0;
    }
    if (i >= lim) return 0;
    mb = B[i++]; mod = (uint8_t)(mb >> 6);
    if (mod != 3) {
        if ((mb & 7) == 4) { uint8_t sib; if (i >= lim) return 0; sib = B[i++];
            if ((sib & 7) == 5 && mod == 0) i += 4; }
        else if ((mb & 7) == 5 && mod == 0) i += 4;
        if (mod == 1) i += 1; else if (mod == 2) i += 4;
    }
noModrm:
    i = (uint8_t)(i + imm);
    return i > lim ? 0 : i;
}
/* fill e so fc_exec runs a 0F op straight through the SIMD engine. i2 = index in B of the opcode byte after
 * 0F; pf = mandatory-prefix flags (1=66, 2=F2, 4=F3); rex = REX byte (0 if none); len = total byte length.
 * Carries op2, the rebuilt prefix (osz exactly as exec_one, imm_after exactly as exec_0f) and the offset to
 * the byte after op2 (op3 of a 0F38/0F3A, else the modrm). The direct path is used only for a single
 * mandatory prefix; fc_exec falls back to exec_one for non-SIMD 0F ops, so misuse cannot mis-execute. */
static void simd_fill(blkop *e, const uint8_t *B, uint8_t i2, uint8_t pf, uint8_t rex, uint8_t len)
{
    uint8_t op2 = B[i2];
    e->cc = op2;
    e->rex = rex;
    e->sz = (uint8_t)((rex & 8) ? 64 : (pf & 1) ? 16 : 32);     /* osz, as exec_one computes it */
    e->s = (uint8_t)(i2 + 1);                                   /* byte after op2: op3 (0F38/0F3A) or modrm */
    e->aop = (uint8_t)((pf & 7) |                               /* bit0=66 bit1=F2 bit2=F3, bit3=imm_after */
             ((op2 == 0x70 || op2 == 0x71 || op2 == 0x72 || op2 == 0x73 ||
               op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6 || op2 == 0x3A) ? 8 : 0));
    e->len = len;
    e->kind = op2 >= 0x18 && op2 <= 0x1F ? FC_NOP : FC_SIMD; /* prefetch, hint nops (endbr64 = F3 0F 1E FA), nop r/m */
    {   /* the operands, for the AArch64 JIT's own SSE forms (the interpreter decodes them itself):
         * imm = op3 of a 0F38/0F3A | the trailing imm8 << 8 */
        uint8_t i = (uint8_t)(i2 + 1), mb, mod;
        e->base = e->index = FC_NOREG;
        if (op2 == 0x38 || op2 == 0x3A) { if (i >= len) return; e->imm = B[i++]; }
        if (i >= len) return;
        mb = B[i++]; mod = (uint8_t)(mb >> 6);
        e->isreg = mod == 3; e->reg = (uint8_t)(((mb >> 3) & 7) | ((rex & 4) << 1)); e->rm = (uint8_t)((mb & 7) | ((rex & 1) << 3));
        if (!e->isreg) {
            if ((mb & 7) == 4) { uint8_t sib, ix; if (i >= len) return; sib = B[i++]; e->scale = (uint8_t)(sib >> 6);
                ix = (uint8_t)(((sib >> 3) & 7) | ((rex & 2) << 2));
                e->index = (uint8_t)(ix == 4 ? FC_NOREG : ix);
                if ((sib & 7) == 5 && mod == 0) { if (i + 4 > len) return; e->disp = (int32_t)ld32(B + i); i += 4; }
                else e->base = (uint8_t)((sib & 7) | ((rex & 1) << 3)); }
            else if ((mb & 7) == 5 && mod == 0) { if (i + 4 > len) return; e->ripr = 1; e->disp = (int32_t)ld32(B + i); i += 4; }
            else e->base = e->rm;
            if (mod == 1) { if (i >= len) return; e->disp = (int8_t)B[i++]; }
            else if (mod == 2) { if (i + 4 > len) return; e->disp = (int32_t)ld32(B + i); i += 4; }
        }
        if ((e->aop & 8) || op2 == 0xBA) e->imm |= (int64_t)B[len - 1] << 8;   /* 0F BA: bt/bts/btr/btc r/m, imm8 */
    }
}
/* the instruction without legacy prefixes (B starts at REX or the opcode); p66: an operand-size prefix
 * came before (16-bit forms). e->kind FC_UNSUP when it is not one for the fast path. */
static void op_fill1(blkop *e, const uint8_t *B, uint8_t lim, int p66)
{
    uint8_t rex = 0, op, i = 0;
    if (lim && (B[0] & 0xF0) == 0x40) { rex = B[0]; i = 1; }
    if (i >= lim) return;
    op = B[i++];
    if (prefix_tab[op] || (op & 0xF0) == 0x40) return;
    e->rex = rex; e->sz = (rex & 8) ? 64 : p66 ? 16 : 32; e->base = e->index = FC_NOREG;
#define NEED(n) do { if (i + (n) > lim) return; } while (0)
#define IMMZ() do { if (e->s == 16) { NEED(2); e->imm = ld16(B + i); i += 2; } \
        else { NEED(4); e->imm = e->s == 64 ? (int64_t)(int32_t)ld32(B + i) : (int64_t)ld32(B + i); i += 4; } } while (0)
#define MODRM() do { uint8_t mb; NEED(1); mb = B[i++]; \
        e->isreg = (mb >> 6) == 3; e->reg = (uint8_t)(((mb >> 3) & 7) | ((rex & 4) << 1)); e->rm = (uint8_t)((mb & 7) | ((rex & 1) << 3)); \
        if (!e->isreg) { int mod = mb >> 6; \
            if ((mb & 7) == 4) { uint8_t sib; int ix, bs; NEED(1); sib = B[i++]; e->scale = (uint8_t)(sib >> 6); \
                ix = ((sib >> 3) & 7) | ((rex & 2) << 2); bs = (sib & 7) | ((rex & 1) << 3); \
                e->index = (uint8_t)(ix == 4 ? FC_NOREG : ix); \
                if ((sib & 7) == 5 && mod == 0) { NEED(4); e->disp = (int32_t)ld32(B + i); i += 4; } else e->base = (uint8_t)bs; } \
            else if ((mb & 7) == 5 && mod == 0) { NEED(4); e->ripr = 1; e->disp = (int32_t)ld32(B + i); i += 4; } \
            else e->base = e->rm; \
            if (mod == 1) { NEED(1); e->disp = (int8_t)B[i++]; } else if (mod == 2) { NEED(4); e->disp = (int32_t)ld32(B + i); i += 4; } } } while (0)
    switch (op) {
    case 0x00 ... 0x03: case 0x08 ... 0x0B: case 0x10 ... 0x13: case 0x18 ... 0x1B:
    case 0x20 ... 0x23: case 0x28 ... 0x2B: case 0x30 ... 0x33: case 0x38 ... 0x3B:
        e->aop = op >> 3; e->s = (op & 1) ? e->sz : 8; MODRM(); e->kind = (op & 2) ? FC_ALU_R_RM : FC_ALU_RM_R; break;
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C:
        NEED(1); e->aop = op >> 3; e->s = 8; e->imm = B[i++]; e->kind = FC_ALU_ACC; break;
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D:
        e->aop = op >> 3; e->s = e->sz; IMMZ(); e->kind = FC_ALU_ACC; break;
    case 0x80: case 0x81: case 0x83:
        e->s = op == 0x80 ? 8 : e->sz; MODRM(); e->aop = e->reg & 7;
        if (op == 0x81) IMMZ();
        else { NEED(1); e->imm = op == 0x83 ? (int64_t)(int8_t)B[i] : (int64_t)B[i]; i++; }
        e->kind = FC_GRP1; break;
    case 0x84: case 0x85: e->s = (op & 1) ? e->sz : 8; MODRM(); e->kind = FC_TEST; break;
    case 0x88: case 0x89: e->s = (op & 1) ? e->sz : 8; MODRM(); e->kind = FC_MOV_RM_R; break;
    case 0x8A: case 0x8B: e->s = (op & 1) ? e->sz : 8; MODRM(); e->kind = FC_MOV_R_RM; break;
    case 0x8D: MODRM(); if (e->isreg) return; e->kind = FC_LEA; break;
    case 0x63: MODRM(); e->kind = FC_MOVSXD; break;
    case 0x69: e->s = e->sz; MODRM(); IMMZ(); e->cc = 1; e->kind = FC_IMUL; break;
    case 0x6B: e->s = e->sz; MODRM(); NEED(1); e->imm = (int8_t)B[i++]; e->cc = 1; e->kind = FC_IMUL; break;
    case 0x98: case 0x99: e->s = e->sz; e->aop = op & 1; e->kind = FC_CONV; break;
    case 0xC9: e->kind = FC_LEAVE; break;
    case 0x50 ... 0x57: e->reg = (uint8_t)((op & 7) | ((rex & 1) << 3)); e->kind = FC_PUSH; break;
    case 0x58 ... 0x5F: e->reg = (uint8_t)((op & 7) | ((rex & 1) << 3)); e->kind = FC_POP; break;
    case 0xB8 ... 0xBF: e->reg = (uint8_t)((op & 7) | ((rex & 1) << 3));
        if (rex & 8) { NEED(8); e->s = 64; e->imm = (int64_t)ld64(B + i); i += 8; }   /* mov r64, imm64 */
        else { NEED(4); e->s = 32; e->imm = ld32(B + i); i += 4; }
        e->kind = FC_MOV_R_IMM; break;
    case 0x70 ... 0x7F: NEED(1); e->cc = op & 15; e->imm = (int8_t)B[i++]; e->kind = FC_JCC; break;
    case 0xEB: NEED(1); e->imm = (int8_t)B[i++]; e->kind = FC_JMP; break;
    case 0xE9: NEED(4); e->imm = (int32_t)ld32(B + i); i += 4; e->kind = FC_JMP; break;
    case 0xE8: NEED(4); e->imm = (int32_t)ld32(B + i); i += 4; e->kind = FC_CALL; break;
    case 0xC3: e->kind = FC_RET; break;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        e->s = (op & 1) ? e->sz : 8; MODRM(); e->aop = e->reg & 7;
        if (op <= 0xC1) { NEED(1); e->imm = B[i++]; } else if (op <= 0xD1) e->imm = 1; else e->cc = 1;
        e->kind = FC_SHIFT; break;
    case 0xC6: case 0xC7:
        e->s = (op & 1) ? e->sz : 8; MODRM(); if (e->reg & 7) return;
        if (op == 0xC6) { NEED(1); e->imm = B[i++]; } else IMMZ();
        e->kind = FC_MOV_RM_IMM; break;
    case 0xF6: case 0xF7:
        e->s = (op & 1) ? e->sz : 8; MODRM();
        if ((e->reg & 7) == 2 || (e->reg & 7) == 3) { e->aop = e->reg & 7; e->kind = FC_NOTNEG; break; }
        if ((e->reg & 7) > 1) { e->aop = e->reg & 7; e->kind = FC_MULDIV; break; }
        if (op == 0xF6) { NEED(1); e->imm = B[i++]; } else IMMZ();
        e->kind = FC_TEST_I; break;
    case 0xA8: NEED(1); e->s = 8; e->imm = B[i++]; e->kind = FC_TEST_ACC; break;
    case 0xA9: e->s = e->sz; IMMZ(); e->kind = FC_TEST_ACC; break;
    case 0xFE: e->s = 8; MODRM(); if ((e->reg & 7) > 1) return; e->aop = e->reg & 7; e->kind = FC_INCDEC; break;
    case 0xFF: e->s = e->sz; MODRM();
        switch (e->reg & 7) {
        case 0: case 1: e->aop = e->reg & 7; e->kind = FC_INCDEC; break;
        case 2: e->kind = FC_CALL_IND; break;
        case 4: e->kind = FC_JMP_IND; break;
        case 6: e->kind = FC_PUSH_RM; break;
        default: return;                                                      /* far call/jmp */
        }
        break;
    case 0x90: if (!(rex & 1)) { e->kind = FC_NOP; break; }                      /* REX.B 90 is xchg r8, rax */
        /* fall through */
    case 0x91 ... 0x97: e->s = e->sz; e->isreg = 1; e->reg = X64_RAX; e->rm = (uint8_t)((op & 7) | ((rex & 1) << 3)); e->kind = FC_XCHG; break;
    case 0x86: case 0x87: e->s = (op & 1) ? e->sz : 8; MODRM(); e->kind = FC_XCHG; break;
    case 0x0F: { uint8_t o2; NEED(1); o2 = B[i++];
        if (o2 >= 0x80 && o2 <= 0x8F) { NEED(4); e->cc = o2 & 15; e->imm = (int32_t)ld32(B + i); i += 4; e->kind = FC_JCC; break; }
        if (o2 == 0xB6 || o2 == 0xB7) { e->s = o2 == 0xB7 ? 16 : 8; MODRM(); e->kind = FC_MOVZX; break; }
        if (o2 == 0xBE || o2 == 0xBF) { e->s = o2 == 0xBF ? 16 : 8; MODRM(); e->kind = FC_MOVSX; break; }
        if (o2 == 0xAF) { e->s = e->sz; MODRM(); e->kind = FC_IMUL; break; }
        if (o2 >= 0x90 && o2 <= 0x9F) { e->cc = o2 & 15; e->s = 8; MODRM(); e->kind = FC_SETCC; break; }
        if (o2 >= 0x40 && o2 <= 0x4F) { e->cc = o2 & 15; e->s = e->sz; MODRM(); e->kind = FC_CMOV; break; }
        { uint8_t L = simd0f_len(B, (uint8_t)(i - 1), lim); if (L) simd_fill(e, B, (uint8_t)(i - 1), 0, rex, L); return; } }
    default: return;
    }
#undef MODRM
#undef IMMZ
#undef NEED
    e->len = i;
    if (e->s >= 32) {                                            /* 32 and 64 bits: the specialised forms */
        int plain = e->aop != 2 && e->aop != 3;                  /* adc and sbb stay with alu */
        uint8_t reg = e->reg, rm = e->rm;
        switch (e->kind) {
        case FC_MOV_RM_R: if (e->isreg) { e->kind = FC_MOV_RR; e->reg = rm; e->rm = reg; } else e->kind = FC_MOV_ST; break;
        case FC_MOV_R_RM: e->kind = e->isreg ? FC_MOV_RR : FC_MOV_LD; break;
        case FC_ALU_RM_R: if (e->isreg && plain) { e->kind = FC_ALU_RR; e->reg = rm; e->rm = reg; } break;
        case FC_ALU_R_RM: if (e->isreg && plain) e->kind = FC_ALU_RR; break;
        case FC_GRP1: if (e->isreg && plain) { e->kind = FC_ALU_RI; e->reg = rm; } break;
        case FC_TEST: if (e->isreg) { e->kind = FC_TEST_RR; e->reg = rm; e->rm = reg; } break;
        default: break;
        }
    }
}
/* classify the instruction from its first bytes (B, lim of them, at most 16); e->kind FC_UNSUP: not one for
 * the fast path and its length unknown. The legacy prefixes: one or more of 66/F2/F3 before 0F is SIMD; a
 * lone 66 (16-bit forms) and FS/GS (64/65; ES/CS/SS/DS are no-ops in 64-bit mode) go to op_fill1 for the
 * forms whose handlers take them; anything else with a known length becomes FC_REPLAY. */
static void op_fill(blkop *e, const uint8_t *B, uint8_t lim)
{
    uint8_t j = 0, pf = 0, seg = 0, other = 0, lock = 0, L;
    memset(e, 0, sizeof *e);
    e->kind = FC_UNSUP;
    while (j < lim && j < 4 && prefix_tab[B[j]]) {
        switch (B[j]) {
        case 0x66: pf |= 1; break;
        case 0xF2: pf |= 2; break;
        case 0xF3: pf |= 4; break;
        case 0x64: seg = X86_FS + 1; break;
        case 0x65: seg = X86_GS + 1; break;
        case 0x26: case 0x2E: case 0x36: case 0x3E: break;
        case 0xF0: lock = 1; break;                                 /* one host thread runs the guest's: nothing to lock */
        default: other = 1; break;                                  /* 67 */
        }
        j++;
    }
    if (!j) { op_fill1(e, B, lim, 0); if (e->kind != FC_UNSUP) return; }
    else {
        uint8_t k = j, r = 0;
        if (k < lim && (B[k] & 0xF0) == 0x40) { r = B[k]; k++; }   /* optional REX after the legacy prefix(es) */
        if (k + 1 < lim && B[k] == 0x0F && (B[k + 1] == 0x1F || B[k + 1] == 0x18) && (L = simd0f_len(B, (uint8_t)(k + 1), lim)))
            { e->len = L; e->kind = FC_NOP; return; }               /* 66 2E 0F 1F ...: the long nops */
        if (k < lim && B[k] == 0x0F && (pf || lock) && !seg && !other && (L = simd0f_len(B, (uint8_t)(k + 1), lim))) {
            if ((pf & 6) == 6 || j > 1) { e->len = L; e->kind = FC_REPLAY; }   /* F2+F3, or 66 F3 ...: exec_one resolves */
            else simd_fill(e, B, (uint8_t)(k + 1), pf, r, L);
            return;
        }
        if (!other && !(pf & 6)) {                                  /* only 66 and/or a segment */
            op_fill1(e, B + j, (uint8_t)(lim - j), pf & 1);
            switch (e->kind) {
            case FC_UNSUP: break;
            case FC_ALU_RM_R: case FC_ALU_R_RM: case FC_ALU_ACC: case FC_GRP1: case FC_TEST: case FC_MOV_RM_R:
            case FC_MOV_R_RM: case FC_MOV_RM_IMM: case FC_TEST_I: case FC_TEST_ACC: case FC_INCDEC: case FC_SHIFT:
            case FC_MOV_RR: case FC_MOV_LD: case FC_MOV_ST: case FC_ALU_RR: case FC_ALU_RI: case FC_TEST_RR: case FC_NOP:
            case FC_NOTNEG: case FC_CONV: case FC_IMUL: case FC_MULDIV: case FC_SETCC: case FC_CMOV: case FC_XCHG:
                e->len = (uint8_t)(e->len + j); e->seg = seg; return;
            case FC_MOVZX: case FC_MOVSXD: case FC_MOVSX:
                if (!(pf & 1)) { e->len = (uint8_t)(e->len + j); e->seg = seg; return; }
                break;
            default: break;                                         /* lea, stack, branches, 0F: exec_one */
            }
            memset(e, 0, sizeof *e);
            e->kind = FC_UNSUP;
        }
    }
    if ((L = x86_len(B, lim)) != 0) { e->len = L; e->kind = FC_REPLAY; }
}
/* reg = a * b (signed, sz bits) with the flags of imul, as exec_one's 0F AF / 69 / 6B */
static void imul_set(x64cpu *c, int reg, uint64_t a, uint64_t b, int sz)
{
    uint64_t r; int ovf;
    if (sz == 64) {
        uint64_t hi;
        r = mul64(a, b, &hi);
        if ((int64_t)a < 0) hi -= b;
        if ((int64_t)b < 0) hi -= a;
        ovf = hi != (uint64_t)((int64_t)r >> 63);
    } else {
        int64_t sa = sz == 16 ? (int16_t)a : (int32_t)a, sb = sz == 16 ? (int16_t)b : (int32_t)b, t = sa * sb;
        ovf = sz == 16 ? t != (int16_t)t : t != (int32_t)t;
        r = (uint64_t)t;
    }
    reg_set(c, reg, sz, r);
    lf_set(c, LF_LOGIC, sz, r, 0, 0); x64_get_flags(c);
    set_arith(c, X86_CF | X86_OF, ovf ? (X86_CF | X86_OF) : 0);
}
X86_INLINE uint64_t fc_addr(x64cpu *c, const blkop *e)
{
    uint64_t a = (uint64_t)(int64_t)e->disp;
    if (e->ripr) a += c->eip;                                         /* c->eip: the next instruction */
    else if (e->base != FC_NOREG) a += c->r[e->base];
    if (e->index != FC_NOREG) a += c->r[e->index] << e->scale;
    if (__builtin_expect(e->seg != 0, 0)) a += e->seg == X86_FS + 1 ? c->fs_base : c->gs_base;
    return a;
}
/* run the op; c->eip is already past the instruction. 0: FC_UNSUP, exec_one has to do it. kind is e->kind;
 * the threaded block loop passes it as a constant, so each of its handlers inlines just its own case */
X86_INLINE int fc_exec_k(x64cpu *c, const blkop *e, int kind)
{
    prefix_t p;
    modrm_t m;
    uint64_t r;
    switch (kind) {                                  /* 32 and 64 bits, registers and plain memory */
    case FC_UNSUP: return 0;
    case FC_REPLAY: case FC_MULDIV: c->eip = c->cur_eip; exec_one(c); return 1;   /* 0F op with no specialised kind: re-decode the one instruction */
    case FC_SIMD: {                                               /* 0F op straight through the SIMD engine, else exec_one */
        prefix_t pp;
        uint8_t op2 = e->cc;
        pp.p66 = (uint8_t)(e->aop & 1); pp.rep = (uint8_t)((e->aop & 2) ? 0xF2 : (e->aop & 4) ? 0xF3 : 0);
        pp.rex = e->rex; pp.osz = e->sz; pp.asz = 64; pp.seg = -1; pp.imm_after = (uint8_t)((e->aop >> 3) & 1);
        c->eip = c->cur_eip + e->s;                               /* at op3 (0F38/0F3A) or the modrm byte */
        if (c->cpu_level || (!simd64_exec(c, &pp, op2, c->cur_eip) && !simd_exec(c, &pp, op2, c->cur_eip)))
            { c->eip = c->cur_eip; exec_one(c); }                 /* non-SIMD 0F op (cpuid, rdtsc, cmpxchg, ...) */
        return 1; }
    case FC_MOV_RR: c->r[e->reg] = e->s == 64 ? c->r[e->rm] : (uint32_t)c->r[e->rm]; return 1;
    case FC_MOV_LD: c->r[e->reg] = e->s == 64 ? m_r64q(c, fc_addr(c, e)) : m_r32(c, fc_addr(c, e)); return 1;
    case FC_MOV_ST: if (e->s == 64) m_w64q(c, fc_addr(c, e), c->r[e->reg]); else m_w32(c, fc_addr(c, e), (uint32_t)c->r[e->reg]); return 1;
    case FC_ALU_RR: r = alu_i(c, e->aop, c->r[e->reg], c->r[e->rm], e->s); if (e->aop != 7) c->r[e->reg] = r; return 1;   /* 32-bit results are already zero-extended */
    case FC_ALU_RI: r = alu_i(c, e->aop, c->r[e->reg], (uint64_t)e->imm, e->s); if (e->aop != 7) c->r[e->reg] = r; return 1;
    case FC_TEST_RR: alu_i(c, 4, c->r[e->reg], c->r[e->rm], e->s); return 1;
    case FC_JCC: if (cond(c, e->cc)) c->eip += (uint64_t)e->imm; return 1;
    default: break;
    }
    p.osz = e->sz; p.asz = 64; p.rep = 0; p.seg = -1; p.rex = e->rex; p.p66 = 0; p.imm_after = 0;
    m.isreg = e->isreg; m.reg = e->reg; m.rm = e->rm; m.mod = 0; m.addr = e->isreg ? 0 : fc_addr(c, e);
    switch (kind) {
    case FC_ALU_RM_R: r = alu(c, e->aop, rm_get(c, &p, &m, e->s), rg(c, &p, m.reg, e->s), e->s); if (e->aop != 7) rm_set(c, &p, &m, e->s, r); return 1;
    case FC_ALU_R_RM: r = alu(c, e->aop, rg(c, &p, m.reg, e->s), rm_get(c, &p, &m, e->s), e->s); if (e->aop != 7) rs(c, &p, m.reg, e->s, r); return 1;
    case FC_ALU_ACC: r = alu(c, e->aop, reg_get(c, X64_RAX, e->s), (uint64_t)e->imm, e->s);
        if (e->aop != 7) reg_set(c, X64_RAX, e->s, r); return 1;
    case FC_GRP1: r = alu(c, e->aop, rm_get(c, &p, &m, e->s), (uint64_t)e->imm, e->s);
        if (e->aop != 7) rm_set(c, &p, &m, e->s, r); return 1;
    case FC_TEST: alu(c, 4, rm_get(c, &p, &m, e->s), rg(c, &p, m.reg, e->s), e->s); return 1;
    case FC_MOV_RM_R: rm_set(c, &p, &m, e->s, rg(c, &p, m.reg, e->s)); return 1;
    case FC_MOV_R_RM: rs(c, &p, m.reg, e->s, rm_get(c, &p, &m, e->s)); return 1;
    case FC_LEA: reg_set(c, m.reg, e->sz, m.addr); return 1;
    case FC_MOVSXD: reg_set(c, m.reg, e->sz, (uint64_t)(int64_t)(int32_t)(m.isreg ? (uint32_t)c->r[m.rm] : m_r32(c, m.addr))); return 1;
    case FC_MOVZX: reg_set(c, m.reg, e->sz, rm_get(c, &p, &m, e->s)); return 1;
    case FC_MOV_R_IMM: reg_set(c, e->reg, e->s == 64 ? 64 : 32, (uint64_t)e->imm); return 1;
    case FC_JMP: c->eip += (uint64_t)e->imm; return 1;
    case FC_CALL: push(c, c->eip, 64); c->eip += (uint64_t)e->imm; return 1;
    case FC_RET: c->eip = pop(c, 64); return 1;
    case FC_PUSH: push(c, c->r[e->reg], 64); return 1;
    case FC_POP: c->r[e->reg] = pop(c, 64); return 1;
    case FC_SHIFT: { uint64_t v = rm_get(c, &p, &m, e->s);
        unsigned n = e->cc ? (unsigned)(c->r[X64_RCX] & 0xFF) : (unsigned)e->imm;
        rm_set(c, &p, &m, e->s, shift(c, e->aop, v, n, e->s)); return 1; }
    case FC_MOV_RM_IMM: rm_set(c, &p, &m, e->s, (uint64_t)e->imm); return 1;
    case FC_TEST_I: alu(c, 4, rm_get(c, &p, &m, e->s), (uint64_t)e->imm, e->s); return 1;
    case FC_TEST_ACC: alu(c, 4, reg_get(c, X64_RAX, e->s), (uint64_t)e->imm, e->s); return 1;
    case FC_INCDEC: rm_set(c, &p, &m, e->s, incdec(c, rm_get(c, &p, &m, e->s), e->s, e->aop == 1)); return 1;
    case FC_PUSH_RM: push(c, rm_get(c, &p, &m, 64), 64); return 1;
    case FC_CALL_IND: { uint64_t t = rm_get(c, &p, &m, 64); push(c, c->eip, 64); c->eip = t; return 1; }
    case FC_JMP_IND: c->eip = rm_get(c, &p, &m, 64); return 1;
    case FC_NOP: return 1;
    case FC_NOTNEG: { uint64_t v = rm_get(c, &p, &m, e->s);
        if (e->aop == 2) rm_set(c, &p, &m, e->s, ~v);
        else { r = (0u - v) & szmask(e->s); rm_set(c, &p, &m, e->s, r); lf_set(c, LF_NEG, e->s, r, 0, v); }
        return 1; }
    case FC_CONV: { uint64_t a = c->r[X64_RAX];
        if (e->aop == 0) reg_set(c, X64_RAX, e->s, e->s == 64 ? (uint64_t)(int64_t)(int32_t)a : e->s == 32 ? (uint64_t)(int64_t)(int16_t)a : (uint64_t)(int64_t)(int8_t)a);
        else reg_set(c, X64_RDX, e->s, ((a >> (e->s - 1)) & 1) ? ~0ull : 0);
        return 1; }
    case FC_LEAVE: c->r[X64_RSP] = c->r[X64_RBP]; c->r[X64_RBP] = pop(c, 64); return 1;
    case FC_IMUL: if (e->cc) imul_set(c, e->reg, rm_get(c, &p, &m, e->s), (uint64_t)e->imm, e->s);
        else imul_set(c, e->reg, reg_get(c, e->reg, e->s), rm_get(c, &p, &m, e->s), e->s);
        return 1;
    case FC_SETCC: rm_set(c, &p, &m, 8, (uint64_t)cond(c, e->cc)); return 1;
    case FC_XCHG: r = rm_get(c, &p, &m, e->s); rm_set(c, &p, &m, e->s, rg(c, &p, m.reg, e->s)); rs(c, &p, m.reg, e->s, r); return 1;
    case FC_CMOV: { uint64_t v = rm_get(c, &p, &m, e->s);
        if (cond(c, e->cc)) reg_set(c, m.reg, e->s, v); else if (e->s == 32) reg_set(c, m.reg, 32, c->r[m.reg]);
        return 1; }
    case FC_MOVSX: { uint64_t v = rm_get(c, &p, &m, e->s);
        reg_set(c, m.reg, e->sz, e->s == 8 ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)(int64_t)(int16_t)v); return 1; }
    default: return 1;
    }
}
X86_INLINE int fc_exec(x64cpu *c, const blkop *e) { return fc_exec_k(c, e, e->kind); }
static int fc_terminator(int kind) { return kind == FC_JCC || kind == FC_JMP || kind == FC_CALL || kind == FC_RET || kind == FC_CALL_IND || kind == FC_JMP_IND; }

/* --------------------------------------------------------------- the block cache */
/* hash slots: 2^16, or QRX_X64_BLK_BITS=n (14..22). A slot holds one block, so code with more hot blocks than
 * slots decodes them again and again, and a block that loses its slot loses its translation with it
 * (a Spotify start rebuilt 4.9 million blocks in two minutes with 2^16). 48 bytes a slot. */
#ifndef BLK_BITS
#define BLK_BITS 16
#endif
static uint32_t g_blk_mask = (1u << BLK_BITS) - 1u;
#define BLK_N (g_blk_mask + 1u)
#define BLK_SLOT(rip) (((rip) ^ ((rip) >> 13) ^ ((rip) >> 29)) & g_blk_mask)
#define BLK_MAX 64                              /* ops a block at most */
typedef struct { uint64_t rip, mem_id; uint32_t gen; uint16_t nop, cap; blkop *ops; void *code; uint32_t hits; } blk;   /* code, hits: the AArch64 JIT's */
static blk *g_blk;
static int g_blk_on = -1;
/* decode a straight run from rip (its code already in the fetch window) into e->ops; returns the op count */
static int blk_build(x64cpu *c, blk *e, uint64_t rip)
{
    static blkop tmp[BLK_MAX];
    uint64_t pc = rip;
    int n = 0;
#ifdef QRX_JIT_PROF
    g_prof_build++;
#endif
    while (n < BLK_MAX) {
        uint64_t o = pc - c->f_lo;
        uint8_t B[16], lim;
        if (o >= c->f_lim) break;                            /* keep the whole run inside this page's window */
        lim = (uint8_t)(c->f_lim - o < 16 ? c->f_lim - o : 16);
        memcpy(B, c->f_base + o, lim);
        if (lim < 16) memset(B + lim, 0, 16u - lim);
        op_fill(&tmp[n], B, lim);
        if (tmp[n].kind == FC_UNSUP) break;
        pc += tmp[n].len;
        n++;
        if (fc_terminator(tmp[n - 1].kind)) break;          /* a branch ends the block */
    }
    if (!n) {                                                /* remember "no block here" too, or every visit decodes again */
        e->rip = rip; e->nop = 0; e->gen = g_blk_gen; e->mem_id = c->mem->id;   /* no page mark: stale only costs speed */
        e->code = NULL; e->hits = 0;
        return 0;
    }
    if (!e->ops || e->cap < n) { free(e->ops); e->ops = (blkop *)malloc((size_t)n * sizeof(blkop)); e->cap = (uint16_t)n; if (!e->ops) { e->rip = 0; e->cap = 0; return 0; } }
    memcpy(e->ops, tmp, (size_t)n * sizeof(blkop));
    e->rip = rip; e->nop = (uint16_t)n; e->gen = g_blk_gen; e->mem_id = c->mem->id;
    e->code = NULL; e->hits = 0;
    {   x86page *p = x64_page(c, rip);                       /* mark the page, and make writes to it come the slow way */
        if (p) {
            if (!(p->flags & X86_PG_BLK)) {                  /* newly marked: the other threads drop their write TLB for it too */
                int synced = c->mem_seen == c->mem->serial;
                c->mem->serial++;
                if (synced) c->mem_seen = c->mem->serial;    /* this thread's own entry goes just below */
                p->flags |= X86_PG_BLK;
                X64_PG_NEWBLK(c);
                X64_PG_FLAGS_CHANGED(c, p);
            }
            if (c->tlb_wtag[TLBI(rip)] == TAG(rip)) c->tlb_wtag[TLBI(rip)] = 0;
        } }
    return n;
}
#if defined(__aarch64__) && !defined(QRX_X64_NO_JIT) && !defined(QRX_X64_SHADOW) && !defined(QRX_X64_OPSTAT)
#define QRX64_JIT 1
#include "qrx64jit_a64.h"             /* x86-64 -> AArch64: blocks that run often are translated */
#endif
/* run the block at rip (fetch window already covers rip); 0: nothing ran, exec_one must */
/* a jump taken mid-block: the ops after it were charged, give them back */
__attribute__((noinline, cold)) static int blk_mid(x64cpu *c, uint32_t rest) { c->left += rest; return 1; }
#if defined(__GNUC__) && !defined(QRX_X64_NO_THREADED)
__attribute__((noinline)) static int blk_step(x64cpu *c, uint64_t stop)   /* its label table cannot be inlined */
#else
X86_INLINE int blk_step(x64cpu *c, uint64_t stop)
#endif
{
    uint64_t rip = c->eip, o = rip - c->f_lo;
    blk *e;
    int i, n;
    if (o >= c->f_lim) {                                     /* a jump to another page: move the window there, */
        c->blk_run = NULL;                                   /* (no block runs while this can fault) */
        c->cur_eip = rip;                                    /* (a fault here is the one exec_one would take) */
        fetch_refill(c); o = rip - c->f_lo;                  /* or every page change ran one instruction the slow way */
    }
    if (o >= c->f_lim) return 0;                             /* the start must be in the window */
    e = &g_blk[BLK_SLOT(rip)];
    if (e->rip != rip || e->gen != g_blk_gen || e->mem_id != c->mem->id) { c->blk_run = NULL; if (!blk_build(c, e, rip)) return 0; }
    else if (!e->nop) return 0;                              /* known: the first instruction needs exec_one */
    n = e->nop;
    if (c->left < (uint32_t)n) return 0;                     /* not enough budget left in this slice: one at a time */
    c->left -= (uint32_t)n;
    c->blk_run = e;
#ifdef QRX64_JIT
    if ((e->code || ((g_jit_on > 0 || (g_jit_on < 0 && jit_init())) && ++e->hits == jit_hot && jit_compile(c, e))) && jit_run(c, e))
        return 1;
#ifdef QRX_JIT_PROF
    prof_iblk++; prof_iops += (uint64_t)n;
    if (!(prof_iblk & 0xFFFFFu) && getenv("QRX_X64_JIT_STATS")) { uint64_t t = prof_now(); if (t - prof_last > 30000000000ull) { prof_last = t; jit_report(); } }
#endif
#endif
#if defined(__GNUC__) && !defined(QRX_X64_NO_THREADED)
    {   /* direct threading: every handler dispatches the next op itself, so each has its own indirect jump and
         * the branch predictor learns the op sequences (one shared switch jump mispredicts nearly always) */
        static const void *const lab[FC_COUNT] = {   /* every kind once (no overriding initialisers: clang -Wall) */
            [FC_NONE] = &&L_GEN, [FC_UNSUP] = &&L_GEN, [FC_ALU_RM_R] = &&L_GEN, [FC_ALU_R_RM] = &&L_GEN,
            [FC_ALU_ACC] = &&L_GEN, [FC_GRP1] = &&L_GEN, [FC_TEST] = &&L_GEN, [FC_MOV_RM_R] = &&L_GEN,
            [FC_MOV_R_RM] = &&L_GEN, [FC_LEA] = &&L_LEA, [FC_MOVSXD] = &&L_GEN, [FC_MOVZX] = &&L_GEN,
            [FC_MOV_R_IMM] = &&L_GEN, [FC_JCC] = &&L_JCC, [FC_JMP] = &&L_GEN, [FC_CALL] = &&L_GEN, [FC_RET] = &&L_GEN,
            [FC_PUSH] = &&L_PUSH, [FC_POP] = &&L_POP, [FC_REPLAY] = &&L_GEN, [FC_SIMD] = &&L_GEN,
            [FC_MOV_RR] = &&L_MOV_RR, [FC_MOV_LD] = &&L_MOV_LD, [FC_MOV_ST] = &&L_MOV_ST, [FC_ALU_RR] = &&L_ALU_RR,
            [FC_ALU_RI] = &&L_ALU_RI, [FC_TEST_RR] = &&L_TEST_RR, [FC_SHIFT] = &&L_GEN, [FC_MOV_RM_IMM] = &&L_GEN,
            [FC_TEST_I] = &&L_GEN, [FC_TEST_ACC] = &&L_GEN, [FC_INCDEC] = &&L_GEN, [FC_PUSH_RM] = &&L_GEN,
            [FC_CALL_IND] = &&L_GEN, [FC_JMP_IND] = &&L_GEN, [FC_NOP] = &&L_GEN, [FC_NOTNEG] = &&L_GEN,
            [FC_CONV] = &&L_GEN, [FC_LEAVE] = &&L_GEN, [FC_IMUL] = &&L_GEN, [FC_MOVSX] = &&L_GEN,
            [FC_MULDIV] = &&L_GEN, [FC_SETCC] = &&L_GEN, [FC_CMOV] = &&L_GEN, [FC_XCHG] = &&L_GEN };
        const blkop *op = e->ops, *end = e->ops + n;
        uint64_t r;
#define BLK_NEXT() do { if (++op >= end) return 1; c->cur_eip = c->eip; c->eip += op->len; goto *lab[op->kind]; } while (0)
        c->cur_eip = c->eip; c->eip += op->len;
        goto *lab[op->kind];
    L_GEN:     fc_exec(c, op);
               if (op + 1 < end && c->eip != c->cur_eip + op->len) return blk_mid(c, (uint32_t)(end - op - 1));   /* a jump taken mid-block */
               BLK_NEXT();
    L_MOV_RR:  c->r[op->reg] = op->s == 64 ? c->r[op->rm] : (uint32_t)c->r[op->rm]; BLK_NEXT();
    L_MOV_LD:  c->r[op->reg] = op->s == 64 ? m_r64q(c, fc_addr(c, op)) : m_r32(c, fc_addr(c, op)); BLK_NEXT();
    L_MOV_ST:  if (op->s == 64) m_w64q(c, fc_addr(c, op), c->r[op->reg]); else m_w32(c, fc_addr(c, op), (uint32_t)c->r[op->reg]); BLK_NEXT();
    L_ALU_RR:  r = alu_i(c, op->aop, c->r[op->reg], c->r[op->rm], op->s); if (op->aop != 7) c->r[op->reg] = r; BLK_NEXT();
    L_ALU_RI:  r = alu_i(c, op->aop, c->r[op->reg], (uint64_t)op->imm, op->s); if (op->aop != 7) c->r[op->reg] = r; BLK_NEXT();
    L_TEST_RR: alu_i(c, 4, c->r[op->reg], c->r[op->rm], op->s); BLK_NEXT();
    L_JCC:     if (cond(c, op->cc)) { c->eip += (uint64_t)op->imm; return 1; } BLK_NEXT();   /* a jcc ends its block: nothing to give back */
    L_LEA:     reg_set(c, op->reg, op->sz, fc_addr(c, op)); BLK_NEXT();
    L_PUSH:    push(c, c->r[op->reg], 64); BLK_NEXT();
    L_POP:     c->r[op->reg] = pop(c, 64); BLK_NEXT();
#undef BLK_NEXT
    }
#else
    for (i = 0; i < n; i++) {
        const blkop *op = &e->ops[i];
        c->cur_eip = c->eip;
        c->eip += op->len;
        fc_exec(c, op);                                      /* every op here is a fast-path kind */
        if (i + 1 < n && c->eip != c->cur_eip + op->len) { c->left += (uint32_t)(n - i - 1); break; }   /* a jcc was taken mid-block: stop, look up the target */
    }
#endif
    (void)stop; (void)i;
    return 1;
}
#if defined(__m68k64__) && !defined(QRX_X64_NO_DOOR)
/* QRX OS One 64: the 68100EC64 board runs this x86-64 code on the host (service 21, ARMithlon's
 * full68k/qrx_ec64_x64door.c, the block in qrx64door.h): the same core built natively, with the x86-64 JIT
 * on AArch64 hosts (the Raspberry Pi), instead of this core interpreted or translated by the EC64 itself.
 * SYSCALL, INT n, RDTSC with a clock hook, faults and anything else the host leaves to us come back with
 * rip on that instruction, and the guest runs it here. */
#include <stddef.h>
#include "qrx64door.h"
#define EC64_REG64(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000ull + (off)))
#define EC64_REG32(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000ull + (off)))
#define EC64_MAGIC 0x5152584543363442ull
#define EC64_HOST_CALL 0x400u
#define EC64_FEATURES 0x408u
#define X64_DOOR_QUANTUM 1000000u
static uint32_t x64q[X64D_WORDS] __attribute__((aligned(8)));
static int g_door = -1;
static void dq64(unsigned w, uint64_t v) { x64q[w] = (uint32_t)(v >> 32); x64q[w + 1] = (uint32_t)v; }
static uint64_t dr64(unsigned w) { return (uint64_t)x64q[w] << 32 | x64q[w + 1]; }
static void door_call(uint32_t op)
{
    x64q[X64D_SVC] = X64D_SERVICE; x64q[X64D_OP] = op;
    __asm__ volatile("" ::: "memory");
    EC64_REG64(EC64_HOST_CALL) = (uint64_t)(uintptr_t)x64q;
    __asm__ volatile("" ::: "memory");
}
static int door_on(void)
{
    if (g_door < 0) {
        const char *e = getenv("QRX_X64_DOOR");
        g_door = !(e && !strcmp(e, "0")) && EC64_REG64(0) == EC64_MAGIC && (EC64_REG32(EC64_FEATURES) & X64D_FEATURE);
    }
    return g_door;
}
/* 1: the host ran (some of) the code, 0: the guest runs the next instruction itself */
static int door_quantum(x64cpu *c, uint64_t stop)
{
    uint32_t limit = c->left < X64_DOOR_QUANTUM ? c->left : X64_DOOR_QUANTUM, n;
    int i;
    for (i = 0; i < 16; i++) dq64(X64D_R + 2 * i, c->r[i]);
    dq64(X64D_RIP, c->eip);
    x64q[X64D_EFLAGS] = x64_get_flags(c);
    dq64(X64D_FS, c->fs_base); dq64(X64D_GS, c->gs_base);
    dq64(X64D_MEM, (uint64_t)(uintptr_t)c->mem); dq64(X64D_MEM_ID, c->mem->id);
    x64q[X64D_PGSIZE] = (uint32_t)sizeof(x86page); x64q[X64D_PGFLAGS] = (uint32_t)offsetof(x86page, flags);
    x64q[X64D_OFF_L1] = (uint32_t)offsetof(x64mem, l1); x64q[X64D_OFF_SERIAL] = (uint32_t)offsetof(x64mem, serial);
    x64q[X64D_BLKGEN] = g_blk_gen;
    dq64(X64D_STOP, stop);
    x64q[X64D_LIMIT] = limit; x64q[X64D_EXECUTED] = 0;
    x64q[X64D_HOOKS] = (c->tsc_hook ? X64D_H_TSC : 0) | (c->yield_on_pause ? X64D_H_PAUSE : 0);
    x64q[X64D_CPU_LEVEL] = (uint32_t)c->cpu_level;
    x64q[X64D_SIMD_LIVE] = (uint32_t)c->simd_live; x64q[X64D_MXCSR] = c->mxcsr;
    memcpy(&x64q[X64D_XMM], c->xmm, sizeof c->xmm); memcpy(&x64q[X64D_MMX], c->mmx, sizeof c->mmx);
    memcpy(&x64q[X64D_ST], c->st, sizeof c->st); memcpy(&x64q[X64D_ST_INT], c->st_int, sizeof c->st_int);
    memcpy(&x64q[X64D_ST_WAS], c->st_was, sizeof c->st_was); memcpy(&x64q[X64D_ST_EXACT], c->st_exact, 8);
    x64q[X64D_TOP] = (uint32_t)c->top; x64q[X64D_FSW] = c->fsw; x64q[X64D_FCW] = c->fcw; x64q[X64D_FTW] = c->ftw;
    for (i = 0; i < 6; i++) x64q[X64D_SREG + i] = c->sreg[i];
    door_call(X64D_OP_RUN);
    if (x64q[X64D_STATUS] == 0xFFFFFFFFu) { g_door = 0; return 0; }   /* refused: interpret from here on */
    for (i = 0; i < 16; i++) c->r[i] = dr64(X64D_R + 2 * i);
    c->eip = dr64(X64D_RIP);
    x64_set_flags(c, x64q[X64D_EFLAGS]);
    c->fs_base = dr64(X64D_FS); c->gs_base = dr64(X64D_GS);
    c->simd_live = (int)x64q[X64D_SIMD_LIVE]; c->mxcsr = x64q[X64D_MXCSR];
    memcpy(c->xmm, &x64q[X64D_XMM], sizeof c->xmm); memcpy(c->mmx, &x64q[X64D_MMX], sizeof c->mmx);
    memcpy(c->st, &x64q[X64D_ST], sizeof c->st); memcpy(c->st_int, &x64q[X64D_ST_INT], sizeof c->st_int);
    memcpy(c->st_was, &x64q[X64D_ST_WAS], sizeof c->st_was); memcpy(c->st_exact, &x64q[X64D_ST_EXACT], 8);
    c->top = (int)x64q[X64D_TOP]; c->fsw = (uint16_t)x64q[X64D_FSW]; c->fcw = (uint16_t)x64q[X64D_FCW]; c->ftw = (uint16_t)x64q[X64D_FTW];
    for (i = 0; i < 6; i++) c->sreg[i] = (uint16_t)x64q[X64D_SREG + i];
    n = x64q[X64D_EXECUTED];
    c->left -= n < c->left ? n : c->left;
    c->pauses += x64q[X64D_PAUSES];
    if (x64q[X64D_REASON] == X64D_PAUSE) { c->stop = 1; longjmp(*c->jb, 1); }   /* as exec_one's PAUSE */
    return x64q[X64D_REASON] == X64D_DONE;
}
#else
#define door_on() 0
#define door_quantum(c, stop) 0
#endif

/* A fault or a hook that ends the run in the middle of a decoded block: the block's instructions after the
 * one that stopped were charged to the budget but did not run. That one counts, as in exec_one's loop. */
static void blk_refund(x64cpu *c)
{
    const blk *e = (const blk *)c->blk_run;
    uint64_t a;
    int k;
    if (c->jit_refund) { c->left += c->jit_refund; c->jit_refund = 0; c->blk_run = NULL; return; }   /* a translated block's helper */
    if (!e) return;
    c->blk_run = NULL;
    for (a = e->rip, k = 0; k < e->nop && a != c->cur_eip; k++) a += e->ops[k].len;
    if (k < e->nop) c->left += (uint32_t)(e->nop - k - 1);
}
static int run_loop(x64cpu *c, uint64_t stop, int single)
{
    jmp_buf jb, *old = c->jb;
    if (c->fault || c->stop) return c->fault;
    int nochain = c->jit_nochain;
    c->jb = &jb;
    c->blk_run = NULL;
#ifdef QRX64_JIT
    c->jit_nochain = !single && x64_is_mapped(c, stop);   /* a stop address with code: no chaining past it */
#endif
    if (setjmp(jb)) { blk_refund(c); c->jit_nochain = nochain; c->jb = old; return c->fault; }
    if (single) {
        exec_one(c);
        c->icount++;
        if (c->left) { c->left--; c->lbase--; }
    } else {
        budget_refill(c);
        if (door_on()) {                                     /* the 68100EC64's host runs it (service 21) */
            while (c->eip != stop) {
                if (!c->left && !budget_refill(c)) FAULT(c, X86_FAULT_BUDGET, c->eip, "instruction budget exhausted");
                if (door_quantum(c, stop)) continue;
                if (c->eip == stop) break;
                if (!c->left) continue;
                c->left--;
                exec_one(c);
            }
            c->jb = old; c->jit_nochain = nochain;
            return c->fault;
        }
#if !defined(QRX_X64_SHADOW) && !defined(QRX_X64_OPSTAT)
        if (g_blk_on < 0) { const char *e = getenv("QRX_X64_BLK");
            g_blk_on = !(e && !strcmp(e, "0"));              /* on unless QRX_X64_BLK=0 (all hosts since the threaded dispatch) */
            {   const char *b = getenv("QRX_X64_BLK_BITS"); int n = b ? atoi(b) : 0;
                if (n >= 14 && n <= 22) g_blk_mask = (1u << n) - 1u; }
            if (g_blk_on && !(g_blk = (blk *)calloc(BLK_N, sizeof(blk)))) g_blk_on = 0; }
        if (g_blk_on) {
            while (c->eip != stop) {
                if (!c->left && !budget_refill(c)) FAULT(c, X86_FAULT_BUDGET, c->eip, "instruction budget exhausted");
                if (blk_step(c, stop)) continue;
                c->blk_run = NULL;
                c->left--;
                exec_one(c);
            }
            c->jb = old; c->jit_nochain = nochain;
            return c->fault;
        }
#endif
        while (c->eip != stop) {
            if (!c->left && !budget_refill(c)) FAULT(c, X86_FAULT_BUDGET, c->eip, "instruction budget exhausted");
            c->left--;
            OPSTAT(c);
            {   SHADOW_PRE(c);
                exec_one(c);
                SHADOW_POST(c); }
        }
    }
    c->jb = old; c->jit_nochain = nochain;
    return c->fault;
}
int x64_step(x64cpu *c) { c->fault = X86_OK; c->stop = 0; return run_loop(c, c->eip + 1u, 1); }
int x64_run(x64cpu *c, uint64_t stop) { return run_loop(c, stop, 0); }

static const char *x64_fault_name(int f)
{
    switch (f) {
    case X86_OK: return "ok";
    case X86_FAULT_PAGE: return "page fault";
    case X86_FAULT_UD: return "invalid/unsupported opcode";
    case X86_FAULT_DE: return "divide error";
    case X86_FAULT_GP: return "general protection";
    case X86_FAULT_BUDGET: return "instruction budget exhausted";
    case X86_FAULT_HOST: return "host hook error";
    case X86_FAULT_INT3: return "breakpoint";
    default: return "fault";
    }
}
void x64_describe_fault(x64cpu *c, char *buf, size_t n)
{
    uint8_t b[10];
    char hex[24];
    int i, k = 0;
    memset(b, 0, sizeof b);
    x64_read_mem(c, c->fault_eip, b, sizeof b);
    for (i = 0; i < 10; i++) k += snprintf(hex + k, sizeof(hex) - (size_t)k, "%02x", b[i]);
    snprintf(buf, n, "%s at rip=%016llx addr=%016llx bytes=%s (%s) rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx rbp=%llx rsp=%llx",
             x64_fault_name(c->fault), (unsigned long long)c->fault_eip, (unsigned long long)c->fault_addr, hex, c->fault_msg,
             (unsigned long long)c->r[0], (unsigned long long)c->r[3], (unsigned long long)c->r[1], (unsigned long long)c->r[2],
             (unsigned long long)c->r[6], (unsigned long long)c->r[7], (unsigned long long)c->r[5], (unsigned long long)c->r[4]);
}
