/* 68100EC64 reference interpreter. Long mode follows docs/armithlon/68100ec64.md; with long
 * mode off it matches Musashi's 68040 integer instructions (tests/ec64_diff_tests.c).
 * Anything not listed there stops with QEC64_UNIMPLEMENTED rather than guessing. */
#include "qrx68100ec64.h"
#include "qrx_ec64_hostfp.h"
#include "qrx_amiga_chips.h"
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Guest memory is big endian. The engine runs on little endian hosts (x86-64, AArch64); QRXOS3
 * also builds this interpreter for the big endian 68100EC64 itself (tools/qrxppc/qrx_os3.c). */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define QEC64_BE16(x) ((uint16_t)(x))
#define QEC64_BE32(x) ((uint32_t)(x))
#define QEC64_BE64(x) ((uint64_t)(x))
#else
#define QEC64_BE16(x) __builtin_bswap16(x)
#define QEC64_BE32(x) __builtin_bswap32(x)
#define QEC64_BE64(x) __builtin_bswap64(x)
#endif

#define XF 0x10
#define NF 0x08
#define ZF 0x04
#define VF 0x02
#define CF 0x01
#define PFX_W 8
#define PFX_R 4
#define PFX_X 2
#define PFX_B 1
#define PFX_N 0x10   /* MOVE leaves the flags alone */
#define CR_USP 0x800
#define CR_VBR 0x801
#define CR_M64 0x80F
#define CR_COREID 0x80E
#define CR_IPI 0x80D
#define CR_TIMER 0x80C
#define CR_NCORES 0x80B
#define CR_START_SP 0x80A
#define CR_CONSOLE 0x8F0
#define CR_HALT 0x8F1

typedef struct {
    qec64_cpu *c;
    jmp_buf out;
    uint16_t op;
    unsigned pfx;
    uint64_t start_pc;
} ctx;

static inline bool vectored(const qec64_cpu *c) { return c->m64 && c->vbr_set; }

/* Where an effective address leads. */
enum { LOC_D, LOC_A, LOC_MEM, LOC_IMM };
typedef struct { int kind; unsigned reg; uint64_t addr; uint64_t imm; } loc;

static inline uint64_t amask(const ctx *x) { return x->c->m64 ? UINT64_MAX : 0xFFFFFFFFu; }
static inline uint64_t size_mask(unsigned s) { return s == 8 ? UINT64_MAX : (UINT64_C(1) << (s * 8)) - 1; }
static inline uint64_t sign_bit(unsigned s) { return UINT64_C(1) << (s * 8 - 1); }
static inline int64_t sext(uint64_t v, unsigned s)
{
    return s == 8 ? (int64_t)v : (int64_t)((v & size_mask(s)) ^ sign_bit(s)) - (int64_t)sign_bit(s);
}
static _Noreturn void stop_with(ctx *x, enum qec64_status s) { x->c->status = s; x->c->fault_pc = x->start_pc; _longjmp(x->out, 1); }
static _Noreturn void unimpl(ctx *x) { stop_with(x, QEC64_UNIMPLEMENTED); }

/* ---- memory: big endian. Aligned accesses keep the 68040's order between cores. */
static uint8_t *mem_at(ctx *x, uint64_t a, unsigned n)
{
    qec64_cpu *c = x->c;
    if (a >= c->ram_size || n > c->ram_size - a) { c->fault_addr = a; stop_with(x, QEC64_BUS_FAULT); }
    return c->ram + a;
}
/* The device window: the machine's devices, see QEC64_MMIO_BASE */
static bool mmio(ctx *x, uint64_t a, unsigned n, bool write, uint64_t *v)
{
    qec64_cpu *c = x->c;
    if (qec64_undo_log) qec64_side_effects++;
    if (!c->on_mmio || !c->on_mmio(c, a, n, write, v)) { c->fault_addr = a; stop_with(x, QEC64_BUS_FAULT); }
    return true;
}
static uint64_t rd_any(ctx *x, uint64_t a, unsigned n);
/* a data read; open_bus: one past the RAM (below 4 GB) reads 0, as unmapped addresses on an Amiga */
static uint64_t rd(ctx *x, uint64_t a, unsigned n)
{
    if (__builtin_expect(x->c->open_bus, 0) && a < QEC64_MMIO_BASE && a <= 0xFFFFFFFFu &&
        (a >= x->c->ram_size || n > x->c->ram_size - a)) {
        if (!x->c->open_bus_reads++) x->c->open_bus_first = a;
        return 0;
    }
    return rd_any(x, a, n);
}
static uint64_t rd_any(ctx *x, uint64_t a, unsigned n)
{
    if (__builtin_expect(a >= QEC64_MMIO_BASE, 0)) { uint64_t v = 0; mmio(x, a, n, false, &v); return v & size_mask(n); }
    if (__builtin_expect(x->c->amiga_chips, 0) && a >= 0xDFF004u && a + n <= 0xDFF008u && x->c->amiga_clock) {
        uint8_t b[4];                               /* VPOSR, VHPOSR: the beam now */
        uint64_t v = 0;
        qrx_amiga_beam(x->c->amiga_clock(x->c), b);
        for (unsigned i = 0; i < n; i++) v = v << 8 | b[a - 0xDFF004u + i];
        return v;
    }
    if (__builtin_expect(x->c->amiga_chips, 0) && n == 1 && (a == 0xBFED01u || a == 0xBFDD00u) && a < x->c->ram_size) {
        /* a CIA's ICR: reading it clears it, as on the 8520 (a key's SP is seen once) */
        uint8_t v = __atomic_exchange_n(x->c->ram + a, (uint8_t)0, __ATOMIC_ACQ_REL);
        return v;
    }
    uint8_t *p = mem_at(x, a, n);
    switch (n) {
    case 1: return __atomic_load_n(p, __ATOMIC_ACQUIRE);
    case 2: if (!(a & 1)) return QEC64_BE16(__atomic_load_n((uint16_t *)p, __ATOMIC_ACQUIRE)); break;
    case 4: if (!(a & 3)) return QEC64_BE32(__atomic_load_n((uint32_t *)p, __ATOMIC_ACQUIRE)); break;
    default: if (!(a & 7)) return QEC64_BE64(__atomic_load_n((uint64_t *)p, __ATOMIC_ACQUIRE)); break;
    }
    uint64_t v = 0;
    for (unsigned i = 0; i < n; i++) v = v << 8 | p[i];
    return v;
}
__thread qec64_undo *qec64_undo_log;
__thread unsigned qec64_undo_n, qec64_undo_cap, qec64_side_effects;
static void undo_note(qec64_cpu *c, uint64_t a, unsigned n)
{
    if (qec64_undo_n >= qec64_undo_cap || n > 8) { qec64_side_effects++; return; }
    qec64_undo *u = &qec64_undo_log[qec64_undo_n++];
    u->addr = a; u->n = (uint8_t)n;
    memcpy(u->old, c->ram + a, n);
}
/* A write into RAM the JIT translated: those translations are stale now. */
static void code_written(qec64_cpu *c, uint64_t a, unsigned n)
{
    for (uint64_t g = a >> QEC64_CODE_SHIFT; g <= (a + n - 1) >> QEC64_CODE_SHIFT; g++) {
        __atomic_store_n(&c->code_map[g], 0, __ATOMIC_RELAXED);
        /* the granule into the ring (QEC64_GEN_RING): the JIT drops only the blocks there */
        uint64_t *head = (uint64_t *)(void *)(c->code_gen + QEC64_GEN_HEAD);
        uint64_t *ring = (uint64_t *)(void *)(c->code_gen + QEC64_GEN_RING);
        uint64_t t = __atomic_fetch_add(head, 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&ring[t & (QEC64_GEN_RING_N - 1)], (uint64_t)(uint32_t)(t + 1) << 32 | (uint32_t)g, __ATOMIC_RELEASE);
    }
    __atomic_fetch_add((uint64_t *)(void *)(c->code_gen + QEC64_GEN_RINGGENS), 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(c->code_gen, 1, __ATOMIC_SEQ_CST);
}
/* The host wrote guest RAM itself (a file read by hostfs, a disk or network transfer): translations
 * of code that was there are stale, as after a write by a core. Only granules that hold translated
 * code are touched, so ordinary data transfers stay cheap. */
void qec64_host_wrote(qec64_cpu *c, uint64_t a, uint64_t n)
{
    static int off = -1;
    if (off < 0) off = getenv("QRX_EC64_NO_HOSTWROTE") != NULL;
    if (off || !c || !c->code_map || !n || a >= c->ram_size) return;
    if (n > c->ram_size - a) n = c->ram_size - a;
    int any = 0;
    for (uint64_t g = a >> QEC64_CODE_SHIFT; g <= (a + n - 1) >> QEC64_CODE_SHIFT; g++) {
        if (!__atomic_load_n(&c->code_map[g], __ATOMIC_RELAXED)) continue;
        __atomic_store_n(&c->code_map[g], 0, __ATOMIC_RELAXED);
        uint64_t *head = (uint64_t *)(void *)(c->code_gen + QEC64_GEN_HEAD);
        uint64_t *ring = (uint64_t *)(void *)(c->code_gen + QEC64_GEN_RING);
        uint64_t t = __atomic_fetch_add(head, 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&ring[t & (QEC64_GEN_RING_N - 1)], (uint64_t)(uint32_t)(t + 1) << 32 | (uint32_t)g, __ATOMIC_RELEASE);
        any = 1;
    }
    if (!any) return;
    __atomic_fetch_add((uint64_t *)(void *)(c->code_gen + QEC64_GEN_RINGGENS), 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(c->code_gen, 1, __ATOMIC_SEQ_CST);
}

/* QRX_EC64_WATCH=<hex address>: every write that touches the 8 bytes there is logged (pc, size,
 * value); QRX_EC64_WATCHPC=<hex pc>: every write by that instruction. For the interpreter: run
 * with QRX_EC64_JIT=0. */
/* QRX_EC64_WATCHVAL=<hex, 8 digits>: every write of 4 or 8 bytes that holds this 32-bit value (in
 * either half of an 8-byte write), to find who writes a known bad value somewhere unknown. */
/* QRX_EC64_WATCHWORD=<hex, 16 digits>: after every write, whether the aligned 8 bytes it touched now
 * hold this value; catches a value put together byte by byte (strcpy and the like). */
static uint64_t watch_addr = 1, watch_pc = 1, watch_val = 1, watch_word = 1;
static void watch_after(ctx *x, uint64_t a, unsigned n)
{
    if (watch_word == 1) { const char *e = getenv("QRX_EC64_WATCHWORD"); watch_word = e ? strtoull(e, NULL, 16) : 0; }
    if (!watch_word || a >= x->c->ram_size) return;
    for (uint64_t w = a & ~UINT64_C(7); w < a + n && w + 8 <= x->c->ram_size; w += 8) {
        uint64_t v = 0;
        for (int b = 0; b < 8; b++) v = v << 8 | x->c->ram[w + b];
        if (v == watch_word)
            fprintf(stderr, "[EC64] watchword: %016llx now holds it after a %u-byte write at %016llx, pc %016llx\n",
                    (unsigned long long)w, n, (unsigned long long)a, (unsigned long long)x->start_pc);
    }
}
static void watch_check(ctx *x, uint64_t a, unsigned n, uint64_t v)
{
    if (watch_addr == 1) {
        const char *w = getenv("QRX_EC64_WATCH"), *p = getenv("QRX_EC64_WATCHPC");   /* WATCHPC: writes by that pc */
        const char *wv = getenv("QRX_EC64_WATCHVAL");
        watch_addr = w ? strtoull(w, NULL, 16) : 0;
        watch_pc = p ? strtoull(p, NULL, 16) : 0;
        watch_val = wv ? strtoull(wv, NULL, 16) : 0;
    }
    if (watch_val && n >= 4 && ((uint32_t)v == (uint32_t)watch_val || (n == 8 && (uint32_t)(v >> 32) == (uint32_t)watch_val)))
        fprintf(stderr, "[EC64] watchval: write %u bytes at %016llx = %llx, pc %016llx\n", n, (unsigned long long)a,
                (unsigned long long)v, (unsigned long long)x->start_pc);
    if ((watch_addr && a < watch_addr + 8 && a + n > watch_addr) || (watch_pc && x->start_pc == watch_pc))
        fprintf(stderr, "[EC64] watch: write %u bytes at %016llx = %llx, pc %016llx\n", n, (unsigned long long)a,
                (unsigned long long)v, (unsigned long long)x->start_pc);
}
static void wr(ctx *x, uint64_t a, unsigned n, uint64_t v)
{
    watch_check(x, a, n, v);
    if (__builtin_expect(a >= QEC64_MMIO_BASE, 0)) { v &= size_mask(n); mmio(x, a, n, true, &v); return; }
    uint8_t *p = mem_at(x, a, n);
    if (__builtin_expect(qec64_undo_log != NULL, 0)) undo_note(x->c, a, n);
    if (__builtin_expect(x->c->code_map != NULL, 0) &&
        (x->c->code_map[a >> QEC64_CODE_SHIFT] | x->c->code_map[(a + n - 1) >> QEC64_CODE_SHIFT]))
        code_written(x->c, a, n);
    switch (n) {
    case 1: __atomic_store_n(p, (uint8_t)v, __ATOMIC_RELEASE); break;
    case 2: if (!(a & 1)) { __atomic_store_n((uint16_t *)p, QEC64_BE16((uint16_t)v), __ATOMIC_RELEASE); break; }
            for (unsigned i = 0; i < n; i++) p[i] = (uint8_t)(v >> ((n - 1 - i) * 8));
            break;
    case 4: if (!(a & 3)) { __atomic_store_n((uint32_t *)p, QEC64_BE32((uint32_t)v), __ATOMIC_RELEASE); break; }
            for (unsigned i = 0; i < n; i++) p[i] = (uint8_t)(v >> ((n - 1 - i) * 8));
            break;
    default: if (!(a & 7)) { __atomic_store_n((uint64_t *)p, QEC64_BE64(v), __ATOMIC_RELEASE); break; }
            for (unsigned i = 0; i < n; i++) p[i] = (uint8_t)(v >> ((n - 1 - i) * 8));
            break;
    }
    if (__builtin_expect(x->c->amiga_chips, 0) && ((a + n > 0xDFF058u && a < 0xDFF1C0u) || (a + n > 0xBFE001u && a <= 0xBFE201u)))
        qrx_amiga_chips_written(x->c->ram, x->c->ram_size, a, n);   /* blitter, palette */
    if (__builtin_expect(watch_word != 0, 0)) watch_after(x, a, n);
}
static uint16_t fetch16(ctx *x) { uint16_t v = (uint16_t)rd_any(x, x->c->pc, 2); x->c->pc = (x->c->pc + 2) & amask(x); return v; }
static uint32_t fetch32(ctx *x) { uint32_t h = fetch16(x); return h << 16 | fetch16(x); }
static uint64_t fetch64(ctx *x) { uint64_t h = fetch32(x); return h << 32 | fetch32(x); }

/* ---- registers */
static inline void dset(ctx *x, unsigned r, unsigned s, uint64_t v)
{
    uint64_t *d = &x->c->d[r];
    if (s == 1) *d = (*d & ~UINT64_C(0xFF)) | (v & 0xFF);
    else if (s == 2) *d = (*d & ~UINT64_C(0xFFFF)) | (v & 0xFFFF);
    else if (s == 4) *d = (uint32_t)v;
    else *d = v;
}
static inline void aset(ctx *x, unsigned r, uint64_t v) { x->c->a[r] = v & amask(x); }
static inline unsigned regR(const ctx *x, unsigned r) { return r | ((x->pfx & PFX_R) ? 8 : 0); }
static inline unsigned regB(const ctx *x, unsigned r) { return r | ((x->pfx & PFX_B) ? 8 : 0); }
static inline unsigned ptr_size(const ctx *x) { return x->c->m64 ? 8 : 4; }
/* .L becomes .Q under the W prefix. */
static inline unsigned wide(const ctx *x, unsigned s) { return s == 4 && (x->pfx & PFX_W) ? 8 : s; }
static inline unsigned size_field(const ctx *x, unsigned f)
{
    if (f == 3) unimpl((ctx *)x);
    return wide(x, 1u << f);
}
static void push(ctx *x, uint64_t v) { unsigned n = ptr_size(x); aset(x, 7, x->c->a[7] - n); wr(x, x->c->a[7], n, v); }
static uint64_t pop(ctx *x) { unsigned n = ptr_size(x); uint64_t v = rd(x, x->c->a[7], n); aset(x, 7, x->c->a[7] + n); return v; }

/* ---- effective addresses */
static uint64_t index_ext(ctx *x, uint64_t base, uint16_t ext)
{
    unsigned r = (ext >> 12) & 7;
    if (x->pfx & PFX_X) r |= 8;
    uint64_t idx = (ext & 0x8000) ? x->c->a[r] : x->c->d[r];
    int64_t v = (ext & 0x800) ? (x->c->m64 ? (int64_t)idx : (int32_t)idx) : (int16_t)idx;
    v *= 1 << ((ext >> 9) & 3);
    if (!(ext & 0x100)) return base + (uint64_t)v + (uint64_t)(int64_t)(int8_t)ext;
    /* 68020 full format; the memory indirect forms in 32-bit mode only (QRXOS3: AmigaOS programs) */
    unsigned iis = ext & 7;
    if (ext & 0x8) unimpl(x);
    if (iis && (x->c->m64 || iis == 4 || ((ext & 0x40) && iis > 3))) unimpl(x);
    if (ext & 0x40) v = 0;
    if (ext & 0x80) base = 0;
    int64_t bd = 0;
    switch ((ext >> 4) & 3) {
    case 0: unimpl(x);
    case 2: bd = (int16_t)fetch16(x); break;
    case 3: bd = (int32_t)fetch32(x); break;
    default: break;
    }
    if (!iis) return base + (uint64_t)v + (uint64_t)bd;
    int64_t od = 0;
    switch (iis & 3) {
    case 2: od = (int16_t)fetch16(x); break;
    case 3: od = (int32_t)fetch32(x); break;
    default: break;
    }
    if (iis < 4)                       /* preindexed: ([bd,An,Xn],od) */
        return (uint32_t)(rd(x, (uint32_t)(base + (uint64_t)v + (uint64_t)bd), 4) + (uint64_t)od);
    /* postindexed: ([bd,An],Xn,od) */
    return (uint32_t)(rd(x, (uint32_t)(base + (uint64_t)bd), 4) + (uint64_t)v + (uint64_t)od);
}
static loc ea(ctx *x, unsigned mode, unsigned reg, unsigned s)
{
    qec64_cpu *c = x->c;
    loc l = { LOC_MEM, 0, 0, 0 };
    unsigned r = regB(x, reg);
    unsigned step = (s == 1 && reg == 7 && !(x->pfx & PFX_B)) ? 2 : s;
    switch (mode) {
    case 0: l.kind = LOC_D; l.reg = r; return l;
    case 1: l.kind = LOC_A; l.reg = r; return l;
    case 2: l.addr = c->a[r]; return l;
    case 3: l.addr = c->a[r]; aset(x, r, c->a[r] + step); return l;
    case 4: aset(x, r, c->a[r] - step); l.addr = c->a[r]; return l;
    case 5: l.addr = c->a[r] + (uint64_t)(int64_t)(int16_t)fetch16(x); break;
    case 6: { uint16_t e = fetch16(x); l.addr = index_ext(x, c->a[r], e); break; }
    default:
        switch (reg) {
        case 0: l.addr = (uint64_t)(int64_t)(int16_t)fetch16(x); break;
        case 1: l.addr = (uint64_t)(int64_t)(int32_t)fetch32(x); break;
        case 2: { uint64_t b = c->pc; l.addr = b + (uint64_t)(int64_t)(int16_t)fetch16(x); break; }
        case 3: { uint64_t b = c->pc; uint16_t e = fetch16(x); l.addr = index_ext(x, b, e); break; }
        case 4:
            l.kind = LOC_IMM;
            if (s == 1) l.imm = fetch16(x) & 0xFF;
            else if (s == 2) l.imm = fetch16(x);
            else if (s == 4) l.imm = fetch32(x);
            else l.imm = fetch64(x);
            return l;
        default: unimpl(x);
        }
    }
    l.addr &= amask(x);
    return l;
}
static uint64_t ld(ctx *x, const loc *l, unsigned s)
{
    switch (l->kind) {
    case LOC_D: return x->c->d[l->reg] & size_mask(s);
    case LOC_A: return x->c->a[l->reg] & size_mask(s);
    case LOC_IMM: return l->imm;
    default: return rd(x, l->addr, s);
    }
}
static void st(ctx *x, const loc *l, unsigned s, uint64_t v)
{
    if (l->kind == LOC_D) dset(x, l->reg, s, v);
    else if (l->kind == LOC_MEM) wr(x, l->addr, s, v);
    else if (l->kind == LOC_A) aset(x, l->reg, v);
    else unimpl(x);
}
/* PC relative destinations exist in long mode only. */
static inline unsigned last_alterable(const ctx *x) { return x->c->m64 ? 3 : 1; }
static void need_alterable_mem(ctx *x, unsigned mode, unsigned reg)
{
    if (mode < 2 || (mode == 7 && reg > last_alterable(x))) unimpl(x);
}
static void need_data_alterable(ctx *x, unsigned mode, unsigned reg)
{
    if (mode == 1 || (mode == 7 && reg > last_alterable(x))) unimpl(x);
}

/* ---- flags */
static inline void set_nz(qec64_cpu *c, uint64_t v, unsigned s)
{
    v &= size_mask(s);
    c->ccr = (uint8_t)((c->ccr & (XF | VF | CF)) | (v == 0 ? ZF : 0) | ((v & sign_bit(s)) ? NF : 0));
}
static inline void logic_flags(qec64_cpu *c, uint64_t v, unsigned s)
{
    c->ccr &= XF;
    set_nz(c, v, s);
}
static uint64_t do_add(qec64_cpu *c, uint64_t a, uint64_t b, unsigned s, unsigned carry, bool keep_z)
{
    uint64_t m = size_mask(s), r = (a + b + carry) & m, sb = sign_bit(s);
    bool cy = (((a & b) | ((a | b) & ~r)) & sb) != 0;
    bool ov = ((a ^ r) & (b ^ r) & sb) != 0;
    uint8_t z = keep_z ? (r ? 0 : (c->ccr & ZF)) : (r ? 0 : ZF);
    c->ccr = (uint8_t)((cy ? XF | CF : 0) | (ov ? VF : 0) | z | ((r & sb) ? NF : 0));
    return r;
}
/* a - b. keepx is for CMP, which leaves X alone. */
static uint64_t do_sub(qec64_cpu *c, uint64_t a, uint64_t b, unsigned s, unsigned borrow, bool keep_z, bool keepx)
{
    uint64_t m = size_mask(s), r = (a - b - borrow) & m, sb = sign_bit(s);
    bool cy = (((~a & b) | ((~a | b) & r)) & sb) != 0;
    bool ov = ((a ^ b) & (a ^ r) & sb) != 0;
    uint8_t z = keep_z ? (r ? 0 : (c->ccr & ZF)) : (r ? 0 : ZF);
    uint8_t xf = keepx ? (c->ccr & XF) : (cy ? XF : 0);
    c->ccr = (uint8_t)(xf | (cy ? CF : 0) | (ov ? VF : 0) | z | ((r & sb) ? NF : 0));
    return r;
}
static bool cond(const qec64_cpu *c, unsigned cc)
{
    bool n = c->ccr & NF, z = c->ccr & ZF, v = c->ccr & VF, cy = c->ccr & CF;
    switch (cc) {
    case 0: return true;
    case 1: return false;
    case 2: return !cy && !z;
    case 3: return cy || z;
    case 4: return !cy;
    case 5: return cy;
    case 6: return !z;
    case 7: return z;
    case 8: return !v;
    case 9: return v;
    case 10: return !n;
    case 11: return n;
    case 12: return n == v;
    case 13: return n != v;
    case 14: return !z && n == v;
    default: return z || n != v;
    }
}

/* ---- status register */
static uint16_t get_sr(const qec64_cpu *c)
{
    return (uint16_t)((c->supervisor ? 0x2000u : 0) | (uint16_t)(c->ipl << 8) | c->ccr);
}
static void set_sr(ctx *x, uint16_t v)
{
    qec64_cpu *c = x->c;
    bool sup = (v & 0x2000) != 0;
    if (sup != c->supervisor) {
        uint64_t t = c->a[7];
        c->a[7] = c->other_sp;
        c->other_sp = t;
        c->supervisor = sup;
    }
    c->ipl = (v >> 8) & 7;
    c->ccr = v & 0x1F;
}

/* ---- instruction groups */
static void op_movep(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, d = regR(x, (op >> 9) & 7), an = regB(x, op & 7), n = (op & 0x40) ? 4 : 2;
    uint64_t a = (c->a[an] + (uint64_t)(int64_t)(int16_t)fetch16(x)) & amask(x);
    if (op & 0x80) {
        for (unsigned i = 0; i < n; i++) wr(x, (a + i * 2) & amask(x), 1, (c->d[d] >> ((n - 1 - i) * 8)) & 0xFF);
    } else {
        uint64_t v = 0;
        for (unsigned i = 0; i < n; i++) v = v << 8 | rd(x, (a + i * 2) & amask(x), 1);
        dset(x, d, n, v);
    }
}
static void op_cmp2(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, f = (op >> 9) & 3, mode = (op >> 3) & 7, reg = op & 7;
    if (f == 3 || mode < 2 || mode == 3 || mode == 4 || (mode == 7 && reg == 4)) unimpl(x);
    unsigned s = wide(x, 1u << f);
    uint16_t e = fetch16(x);
    unsigned r = (e >> 12) & 7;
    if (x->pfx & PFX_R) r |= 8;
    bool is_a = e & 0x8000, trap = e & 0x800;
    loc l = ea(x, mode, reg, s);
    /* The signed compare and the register rules are Musashi's: an address register is only
     * masked to the size, a data register is sign extended. */
    int64_t lo = sext(rd(x, l.addr, s), s), hi = sext(rd(x, (l.addr + s) & amask(x), s), s);
    int64_t v = is_a ? (s == 8 ? (int64_t)c->a[r] : (int64_t)(c->a[r] & size_mask(s))) : sext(c->d[r], s);
    if (s == 4) v = (int32_t)v;
    bool eq = v == lo || v == hi;
    bool out = v < lo || v > hi;
    c->ccr = (uint8_t)((c->ccr & ~(ZF | CF)) | (eq ? ZF : 0) | (out ? CF : 0));
    if (out && trap) stop_with(x, QEC64_CHK);
}
static void op_cas2(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned s = wide(x, (x->op & 0x200) ? 4 : 2);
    uint16_t e1 = fetch16(x), e2 = fetch16(x);
    unsigned dc1 = e1 & 7, du1 = (e1 >> 6) & 7, dc2 = e2 & 7, du2 = (e2 >> 6) & 7;
    uint64_t a1 = (e1 & 0x8000) ? c->a[(e1 >> 12) & 7] : c->d[(e1 >> 12) & 7];
    uint64_t a2 = (e2 & 0x8000) ? c->a[(e2 >> 12) & 7] : c->d[(e2 >> 12) & 7];
    if (!c->m64) { a1 = (uint32_t)a1; a2 = (uint32_t)a2; }
    /* Not atomic, see the specification. */
    uint64_t v1 = rd(x, a1, s), v2 = rd(x, a2, s);
    do_sub(c, v1, c->d[dc1] & size_mask(s), s, 0, false, true);
    if (c->ccr & ZF) {
        do_sub(c, v2, c->d[dc2] & size_mask(s), s, 0, false, true);
        if (c->ccr & ZF) {
            wr(x, a1, s, c->d[du1]);
            wr(x, a2, s, c->d[du2]);
            return;
        }
    }
    /* Both registers take the memory values: the second first, as Musashi orders them. */
    dset(x, dc1, s, v1);
    dset(x, dc2, s, v2);
}
static uint64_t bcd_add(qec64_cpu *c, uint64_t dst, uint64_t src)
{
    unsigned xb = (c->ccr & XF) ? 1 : 0;
    unsigned res = (unsigned)((src & 0xF) + (dst & 0xF) + xb), v = ~res;
    if (res > 9) res += 6;
    res += (unsigned)((src & 0xF0) + (dst & 0xF0));
    bool cy = res > 0x99;
    if (cy) res -= 0xA0;
    v &= res;
    res &= 0xFF;
    c->ccr = (uint8_t)((cy ? XF | CF : 0) | ((v & 0x80) ? VF : 0) | ((res & 0x80) ? NF : 0) | (res ? 0 : (c->ccr & ZF)));
    return res;
}
static uint64_t bcd_sub(qec64_cpu *c, uint64_t dst, uint64_t src)
{
    unsigned xb = (c->ccr & XF) ? 1 : 0;
    unsigned res = (unsigned)((dst & 0xF) - (src & 0xF) - xb), v = ~res;
    if (res > 9) res -= 6;
    res += (unsigned)((dst & 0xF0) - (src & 0xF0));
    bool cy = res > 0x99;
    if (cy) res += 0xA0;
    res &= 0xFF;
    v &= res;
    c->ccr = (uint8_t)((cy ? XF | CF : 0) | ((v & 0x80) ? VF : 0) | ((res & 0x80) ? NF : 0) | (res ? 0 : (c->ccr & ZF)));
    return res;
}
/* ABCD (line C), SBCD, PACK, UNPK (line 8), register or -(An) forms */
static void op_bcd(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, line = op >> 12, kind = (op >> 4) & 0x1F, ry = op & 7, rx = (op >> 9) & 7;
    bool mem = op & 8;
    if (kind == 0x10) {   /* ABCD, SBCD */
        if (!mem) { dset(x, rx, 1, line == 12 ? bcd_add(c, c->d[rx] & 0xFF, c->d[ry] & 0xFF) : bcd_sub(c, c->d[rx] & 0xFF, c->d[ry] & 0xFF)); return; }
        loc a = ea(x, 4, ry, 1), b = ea(x, 4, rx, 1);
        uint64_t sv = rd(x, a.addr, 1), dv = rd(x, b.addr, 1);
        wr(x, b.addr, 1, line == 12 ? bcd_add(c, dv, sv) : bcd_sub(c, dv, sv));
        return;
    }
    if (line != 8) unimpl(x);
    uint16_t adj = fetch16(x);
    if (kind == 0x14) {   /* PACK */
        unsigned v;
        if (!mem) { v = ((uint16_t)c->d[ry] + adj) & 0xFFFF; dset(x, rx, 1, ((v >> 4) & 0xF0) | (v & 0x0F)); return; }
        loc a = ea(x, 4, ry, 1); unsigned hi = (unsigned)rd(x, a.addr, 1);
        loc a2 = ea(x, 4, ry, 1); unsigned lo = (unsigned)rd(x, a2.addr, 1);
        v = (((hi << 8) | lo) + adj) & 0xFFFF;
        loc b = ea(x, 4, rx, 1);
        wr(x, b.addr, 1, ((v >> 4) & 0xF0) | (v & 0x0F));
        return;
    }
    if (kind == 0x18) {   /* UNPK */
        unsigned v;
        if (!mem) { v = (unsigned)c->d[ry] & 0xFF; dset(x, rx, 2, (((v << 4) & 0x0F00) | (v & 0x0F)) + adj); return; }
        loc a = ea(x, 4, ry, 1); v = (unsigned)rd(x, a.addr, 1);
        v = (((v << 4) & 0x0F00) | (v & 0x0F)) + adj;
        loc b = ea(x, 4, rx, 1); wr(x, b.addr, 1, (v >> 8) & 0xFF);
        loc b2 = ea(x, 4, rx, 1); wr(x, b2.addr, 1, v & 0xFF);
        return;
    }
    unimpl(x);
}
/* Bit fields, up to 32 bits wide also in long mode. */
static void op_bitfield(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, kind = (op >> 8) & 7, mode = (op >> 3) & 7, reg = op & 7;
    uint16_t e = fetch16(x);
    int64_t off = (e & 0x800) ? (int64_t)(int32_t)c->d[(e >> 6) & 7] : (int64_t)((e >> 6) & 31);
    unsigned w = ((e & 0x20) ? (unsigned)c->d[e & 7] & 31 : e & 31);
    if (!w) w = 32;
    unsigned dr = (e >> 12) & 7;
    bool reads_only = kind == 0 || kind == 1 || kind == 3 || kind == 5;
    if (mode == 1 || mode == 3 || mode == 4) unimpl(x);
    if (reads_only ? (mode == 7 && reg == 4) : (mode == 7 && reg > last_alterable(x))) unimpl(x);
    uint64_t field;
    uint32_t reg_val = 0;
    unsigned r0 = 0;
    uint64_t addr = 0;
    unsigned bytes = 0, shift_low = 0;
    uint64_t mem_val = 0;
    if (mode == 0) {
        r0 = regB(x, reg);
        reg_val = (uint32_t)c->d[r0];
        unsigned o = (unsigned)off & 31;
        /* rotate so the field sits at the top */
        uint32_t rot = o ? (reg_val << o) | (reg_val >> (32 - o)) : reg_val;
        field = w == 32 ? rot : rot >> (32 - w);
        off = o;
    } else {
        loc l = ea(x, mode, reg, 1);
        addr = (l.addr + (uint64_t)(off >> 3)) & amask(x);
        unsigned o = (unsigned)(off & 7);
        bytes = (o + w + 7) / 8;
        for (unsigned i = 0; i < bytes; i++) mem_val = mem_val << 8 | rd(x, (addr + i) & amask(x), 1);
        shift_low = bytes * 8 - o - w;
        field = (mem_val >> shift_low) & size_mask(1) * 0 + ((mem_val >> shift_low) & ((w == 32) ? UINT64_C(0xFFFFFFFF) : ((UINT64_C(1) << w) - 1)));
    }
    uint64_t mask = w == 32 ? UINT64_C(0xFFFFFFFF) : (UINT64_C(1) << w) - 1;
    field &= mask;
    bool top = (field >> (w - 1)) & 1;
    uint64_t out = field;
    bool write = false;
    if (kind == 7) {   /* BFINS takes its flags from the inserted value */
        out = c->d[dr] & mask;
        top = (out >> (w - 1)) & 1;
        c->ccr = (uint8_t)((c->ccr & XF) | (top ? NF : 0) | (out ? 0 : ZF));
        write = true;
    } else {
        c->ccr = (uint8_t)((c->ccr & XF) | (top ? NF : 0) | (field ? 0 : ZF));
    }
    switch (kind) {
    case 0: break;   /* BFTST */
    case 1: dset(x, dr, 4, field); break;   /* BFEXTU */
    case 2: out = ~field & mask; write = true; break;   /* BFCHG */
    case 3: dset(x, dr, 4, top ? (field | ~mask) : field); break;   /* BFEXTS */
    case 4: out = 0; write = true; break;   /* BFCLR */
    case 5: {   /* BFFFO */
        unsigned n = 0;
        while (n < w && !((field >> (w - 1 - n)) & 1)) n++;
        dset(x, dr, 4, (uint32_t)((e & 0x800 ? (uint32_t)c->d[(e >> 6) & 7] : (uint32_t)((e >> 6) & 31)) + n));
        break;
    }
    case 6: out = mask; write = true; break;   /* BFSET */
    default: break;
    }
    if (!write) return;
    if (mode == 0) {
        unsigned o = (unsigned)off;
        uint32_t m32 = (uint32_t)(mask << (32 - w)), v32 = (uint32_t)(out << (32 - w));
        if (o) { m32 = m32 >> o | m32 << (32 - o); v32 = v32 >> o | v32 << (32 - o); }
        dset(x, r0, 4, (reg_val & ~m32) | v32);
    } else {
        mem_val = (mem_val & ~(mask << shift_low)) | (out << shift_low);
        for (unsigned i = 0; i < bytes; i++) wr(x, (addr + i) & amask(x), 1, (mem_val >> ((bytes - 1 - i) * 8)) & 0xFF);
    }
}
static void op_immediate(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, kind = (op >> 9) & 7, f = (op >> 6) & 3, mode = (op >> 3) & 7, reg = op & 7;
    /* ORI, ANDI, EORI to CCR and SR */
    if (mode == 7 && reg == 4 && f < 2 && !(op & 0x100) && (kind == 0 || kind == 1 || kind == 5)) {
        uint16_t imm = fetch16(x);
        unsigned old = f == 0 ? c->ccr : get_sr(c), v = kind == 0 ? old | imm : kind == 1 ? old & imm : old ^ imm;
        if (f == 0) { c->ccr = (uint8_t)(v & 0x1F); return; }
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        set_sr(x, (uint16_t)v);
        return;
    }
    if ((op & 0x138) == 0x108) { op_movep(x); return; }
    /* bit operations with a static number, and CAS, share this line */
    if (kind == 4 || (op & 0x100)) {
        unsigned how = (op >> 6) & 3, bit;
        if (op & 0x100) { if (mode == 1) unimpl(x); bit = (unsigned)c->d[regR(x, (op >> 9) & 7)]; }
        else { bit = fetch16(x) & 0xFF; }
        unsigned s = mode == 0 ? wide(x, 4) : 1;
        loc l = ea(x, mode, reg, 1);
        if (how && l.kind != LOC_D && l.kind != LOC_MEM) unimpl(x);
        if (l.kind == LOC_A) unimpl(x);
        bit &= s * 8 - 1;
        uint64_t v = l.kind == LOC_IMM ? l.imm : ld(x, &l, s), m = UINT64_C(1) << bit;
        c->ccr = (uint8_t)((c->ccr & ~ZF) | ((v & m) ? 0 : ZF));
        if (how == 1) st(x, &l, s, v ^ m);
        else if (how == 2) st(x, &l, s, v & ~m);
        else if (how == 3) st(x, &l, s, v | m);
        return;
    }
    if (f == 3) {
        if (!(op & 0x800)) { op_cmp2(x); return; }
        if ((op & 0xFDFF) == 0x0CFC) { op_cas2(x); return; }
        /* CAS Dc,Du,<ea>: $0AC0 .B, $0CC0 .W, $0EC0 .L (.Q under W) */
        unsigned sz = (op >> 9) & 3;
        if (sz == 0) unimpl(x);
        unsigned s = wide(x, 1u << (sz - 1));
        uint16_t e = fetch16(x);
        loc l = ea(x, mode, reg, s);
        need_alterable_mem(x, mode, reg);
        unsigned dc = e & 7, du = (e >> 6) & 7;
        uint8_t *p = mem_at(x, l.addr, s);
        if (qec64_undo_log) qec64_side_effects++;
        if (s > 1 && (l.addr & (s - 1))) {
            /* Unaligned: not atomic, as CAS across a bus boundary was not on the 68040. */
            uint64_t old = rd(x, l.addr, s);
            do_sub(c, old, c->d[dc] & size_mask(s), s, 0, false, true);
            if (c->ccr & ZF) wr(x, l.addr, s, c->d[du]); else dset(x, dc, s, old);
            return;
        }
        uint64_t want = c->d[dc] & size_mask(s), put = c->d[du] & size_mask(s), old;
        bool ok;
        switch (s) {
        case 1: { uint8_t w = (uint8_t)want; ok = __atomic_compare_exchange_n(p, &w, (uint8_t)put, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); old = w; break; }
        case 2: { uint16_t w = QEC64_BE16((uint16_t)want); ok = __atomic_compare_exchange_n((uint16_t *)p, &w, QEC64_BE16((uint16_t)put), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); old = QEC64_BE16(w); break; }
        case 4: { uint32_t w = QEC64_BE32((uint32_t)want); ok = __atomic_compare_exchange_n((uint32_t *)p, &w, QEC64_BE32((uint32_t)put), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); old = QEC64_BE32(w); break; }
        default: { uint64_t w = QEC64_BE64(want); ok = __atomic_compare_exchange_n((uint64_t *)p, &w, QEC64_BE64(put), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); old = QEC64_BE64(w); break; }
        }
        do_sub(c, old, want, s, 0, false, true);
        if (!ok) dset(x, dc, s, old);
        return;
    }
    if (kind == 7) unimpl(x);
    /* xxI #imm,CCR and SR */
    if (mode == 7 && reg == 4) unimpl(x);
    unsigned s = size_field(x, f);
    uint64_t imm = s == 1 ? (fetch16(x) & 0xFF) : s == 2 ? fetch16(x) : s == 4 ? fetch32(x) : fetch64(x);
    if (mode == 1) unimpl(x);
    if (kind != 6) need_data_alterable(x, mode, reg);
    else if (mode == 7 && reg > 3) unimpl(x);
    loc l = ea(x, mode, reg, s);
    uint64_t v = ld(x, &l, s), r;
    switch (kind) {
    case 0: r = v | imm; logic_flags(c, r, s); break;
    case 1: r = v & imm; logic_flags(c, r, s); break;
    case 2: r = do_sub(c, v, imm, s, 0, false, false); break;
    case 3: r = do_add(c, v, imm, s, 0, false); break;
    case 5: r = v ^ imm; logic_flags(c, r, s); break;
    default: do_sub(c, v, imm, s, 0, false, true); return;
    }
    st(x, &l, s, r);
}
static void op_move(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, line = op >> 12, s = line == 1 ? 1 : line == 3 ? 2 : wide(x, 4);
    unsigned smode = (op >> 3) & 7, sreg = op & 7, dmode = (op >> 6) & 7, dreg = (op >> 9) & 7;
    if (s == 1 && smode == 1) unimpl(x);
    if (dmode == 1 && s == 1) unimpl(x);
    if (dmode == 7 && dreg > last_alterable(x)) unimpl(x);
    loc from = ea(x, smode, sreg, s);
    uint64_t v = ld(x, &from, s);
    unsigned sv = x->pfx;
    if (dmode == 1) {   /* MOVEA: the address register's width, sign extended */
        unsigned r = regR(x, dreg);
        aset(x, r, s == 8 ? v : (uint64_t)sext(v, s));
        return;
    }
    /* The destination's register field is the R one here. */
    x->pfx = (sv & ~PFX_B) | ((sv & PFX_R) ? PFX_B : 0);
    loc to = ea(x, dmode, dreg, s);
    x->pfx = sv;
    if (!(x->pfx & PFX_N)) logic_flags(c, v, s);
    st(x, &to, s, v);
}
static void op_movem(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7, s = (op & 0x40) ? wide(x, 4) : 2;
    bool to_regs = op & 0x400;
    uint16_t mask = fetch16(x);
    if (mode < 2 || (to_regs && mode == 4) || (!to_regs && mode == 3)) unimpl(x);
    unsigned r = regB(x, reg);
    if (mode == 4) {
        uint64_t a = c->a[r];
        /* Mask order is reversed: bit 0 is A7. Musashi stores the register's old value. */
        for (int i = 0; i < 16; i++) if (mask & (1u << i)) {
            a = (a - s) & amask(x);
            wr(x, a, s, i < 8 ? c->a[7 - i] : c->d[15 - i]);
        }
        aset(x, r, a);
        return;
    }
    uint64_t a;
    if (mode == 3) a = c->a[r];
    else {
        loc l = ea(x, mode, reg, s);
        if (l.kind != LOC_MEM) unimpl(x);
        a = l.addr;
    }
    for (int i = 0; i < 16; i++) if (mask & (1u << i)) {
        if (to_regs) {
            uint64_t v = s == 8 ? rd(x, a, s) : (uint64_t)sext(rd(x, a, s), s);
            if (i < 8) { if (x->c->m64) c->d[i] = v; else c->d[i] = (uint32_t)v; }
            else aset(x, i - 8, v);
        } else {
            wr(x, a, s, i < 8 ? c->d[i] : c->a[i - 8]);
        }
        a = (a + s) & amask(x);
    }
    if (mode == 3) aset(x, r, a);
}
static void op_muldiv_long(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7;
    uint16_t e = fetch16(x);
    bool is_signed = e & 0x800, dual = e & 0x400;
    unsigned s = wide(x, 4), dl = (e >> 12) & 7, dh = e & 7;
    if (mode == 1) unimpl(x);
    loc l = ea(x, mode, reg, s);
    uint64_t src = ld(x, &l, s);
    if (!(op & 0x40)) {   /* MUL */
        unsigned __int128 r;
        if (s == 8) {
            r = is_signed ? (unsigned __int128)((__int128)(int64_t)src * (int64_t)c->d[dl])
                          : (unsigned __int128)src * c->d[dl];
        } else {
            uint64_t a = c->d[dl] & 0xFFFFFFFFu;
            r = is_signed ? (uint64_t)((int64_t)(int32_t)src * (int64_t)(int32_t)a) : src * a;
        }
        uint64_t lo = s == 8 ? (uint64_t)r : (uint32_t)r, hi = s == 8 ? (uint64_t)(r >> 64) : (uint32_t)((uint64_t)r >> 32);
        c->ccr &= XF;
        if (dual) {
            dset(x, dh, s, hi); dset(x, dl, s, lo);
            if (hi == 0 && lo == 0) c->ccr |= ZF;
            if (hi & sign_bit(s)) c->ccr |= NF;
        } else {
            dset(x, dl, s, lo);
            set_nz(c, lo, s);
            bool over = is_signed ? (hi != ((lo & sign_bit(s)) ? size_mask(s) : 0)) : hi != 0;
            if (over) c->ccr |= VF;
        }
        return;
    }
    /* DIV: dual 32/32 and 64/32 are the 68040's; under W only the single dividend form */
    if (src == 0) stop_with(x, QEC64_DIVIDE_ZERO);
    if (s == 8) {
        if (dual) unimpl(x);
        uint64_t n = c->d[dl];
        c->ccr &= XF;
        if (is_signed) {
            if ((int64_t)n == INT64_MIN && (int64_t)src == -1) { c->ccr |= VF; return; }
            int64_t q = (int64_t)n / (int64_t)src, rem = (int64_t)n % (int64_t)src;
            if (dh != dl) c->d[dh] = (uint64_t)rem;
            c->d[dl] = (uint64_t)q;
            set_nz(c, (uint64_t)q, 8);
        } else {
            uint64_t q = n / src, rem = n % src;
            if (dh != dl) c->d[dh] = rem;
            c->d[dl] = q;
            set_nz(c, q, 8);
        }
        return;
    }
    if (dual) {
        uint64_t n = (c->d[dh] & 0xFFFFFFFFu) << 32 | (c->d[dl] & 0xFFFFFFFFu);
        if (is_signed) {
            if ((int64_t)n == INT64_MIN && (int32_t)src == -1) { c->ccr |= VF; return; }
            int64_t q = (int64_t)n / (int32_t)src, rem = (int64_t)n % (int32_t)src;
            if (q > INT32_MAX || q < INT32_MIN) { c->ccr |= VF; return; }
            dset(x, dh, 4, (uint64_t)rem); dset(x, dl, 4, (uint64_t)q);
            c->ccr &= XF;
            set_nz(c, (uint64_t)q, 4);
        } else {
            uint64_t d = (uint32_t)src, q = n / d, rem = n % d;
            if (q > UINT32_MAX) { c->ccr |= VF; return; }
            dset(x, dh, 4, rem); dset(x, dl, 4, q);
            c->ccr &= XF;
            set_nz(c, q, 4);
        }
        return;
    }
    uint32_t n = (uint32_t)c->d[dl], d = (uint32_t)src;
    if (is_signed) {
        if ((int32_t)n == INT32_MIN && (int32_t)d == -1) { c->ccr |= VF; return; }
        int32_t q = (int32_t)n / (int32_t)d, rem = (int32_t)n % (int32_t)d;
        if (dh != dl) dset(x, dh, 4, (uint32_t)rem);
        dset(x, dl, 4, (uint32_t)q);
        c->ccr &= XF;
        set_nz(c, (uint32_t)q, 4);
    } else {
        uint32_t q = n / d, rem = n % d;
        if (dh != dl) dset(x, dh, 4, rem);
        dset(x, dl, 4, q);
        c->ccr &= XF;
        set_nz(c, q, 4);
    }
}
static void op_line4(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7;
    switch (op) {
    case 0x4E71: return;                 /* NOP */
    case 0x4E75: c->pc = pop(x) & amask(x); return;   /* RTS */
    case 0x4AFC: stop_with(x, vectored(c) ? QEC64_UNIMPLEMENTED : QEC64_STOPPED);
    case 0x4E70: if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE); return;   /* RESET: no devices to reset */
    case 0x4E72: {                       /* STOP */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        uint16_t v = fetch16(x);
        if (!vectored(c)) stop_with(x, QEC64_STOPPED);
        set_sr(x, v);
        c->waiting = true;
        return;
    }
    case 0x4E73: {                       /* RTE, see the frame in the specification */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        if (!vectored(c)) unimpl(x);
        uint64_t sp = c->a[7];
        uint16_t sr = (uint16_t)rd(x, sp, 2), fv = (uint16_t)rd(x, sp + 2, 2);
        uint64_t pc = rd(x, sp + 8, 8);
        aset(x, 7, sp + ((fv >> 12) == 1 ? 24 : 16));
        set_sr(x, sr);
        c->pc = pc;
        return;
    }
    case 0x4E74: {                       /* RTD */
        int64_t d = (int16_t)fetch16(x);
        c->pc = pop(x) & amask(x);
        aset(x, 7, c->a[7] + (uint64_t)d);
        return;
    }
    case 0x4E76: if (c->ccr & VF) stop_with(x, QEC64_TRAPV); return;
    case 0x4E77: {                       /* RTR */
        c->ccr = (uint8_t)(rd(x, c->a[7], 2) & 0x1F);
        aset(x, 7, c->a[7] + 2);
        c->pc = pop(x) & amask(x);
        return;
    }
    default: break;
    }
    if ((op & 0xFFF0) == 0x4E40) { c->trap_number = op & 15; stop_with(x, QEC64_TRAP); }
    if ((op & 0xFFF0) == 0x4E60) {       /* MOVE USP */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        unsigned r = regB(x, reg);
        if (op & 8) aset(x, r, c->other_sp); else c->other_sp = c->a[r] & amask(x);
        return;
    }
    if ((op & 0xFFC0) == 0x40C0) {       /* MOVE from SR */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        need_data_alterable(x, mode, reg);
        loc l = ea(x, mode, reg, 2);
        st(x, &l, 2, get_sr(c));
        return;
    }
    if ((op & 0xFFC0) == 0x46C0) {       /* MOVE to SR */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        if (mode == 1) unimpl(x);
        loc l = ea(x, mode, reg, 2);
        set_sr(x, (uint16_t)ld(x, &l, 2));
        return;
    }
    if ((op & 0xFFC0) == 0x4800 && mode != 1) {   /* NBCD */
        need_data_alterable(x, mode, reg);
        loc l = ea(x, mode, reg, 1);
        unsigned dst = (unsigned)ld(x, &l, 1), xb = (c->ccr & XF) ? 1 : 0;
        unsigned res = (0x9A - dst - xb) & 0xFF;
        if (res != 0x9A) {
            unsigned v = ~res;
            if ((res & 0x0F) == 0x0A) res = (res & 0xF0) + 0x10;
            res &= 0xFF;
            v &= res;
            st(x, &l, 1, res);
            c->ccr = (uint8_t)(XF | CF | ((v & 0x80) ? VF : 0) | ((res & 0x80) ? NF : 0) | (res ? 0 : (c->ccr & ZF)));
        } else {
            c->ccr = (uint8_t)(((res & 0x80) ? NF : 0) | (c->ccr & ZF));
        }
        return;
    }
    if ((op & 0xF140) == 0x4100) {       /* CHK.W, CHK.L */
        if (mode == 1) unimpl(x);
        unsigned s = (op & 0x80) ? 2 : wide(x, 4);
        if (!(op & 0x80) && (op & 0x100) && (op & 0x40)) unimpl(x);
        loc l = ea(x, mode, reg, s);
        int64_t bound = sext(ld(x, &l, s), s), v = sext(c->d[regR(x, (op >> 9) & 7)], s);
        c->ccr = (uint8_t)((c->ccr & (XF | NF)) | ((v & (int64_t)size_mask(s)) ? 0 : ZF));
        if (v >= 0 && v <= bound) return;
        c->ccr = (uint8_t)((c->ccr & ~NF) | (v < 0 ? NF : 0));
        stop_with(x, QEC64_CHK);
    }
    if ((op & 0xFFFE) == 0x4E7A) {
        /* MOVEC: the registers this core adds, see the specification */
        if (!c->supervisor) stop_with(x, QEC64_PRIVILEGE);
        uint16_t e = fetch16(x);
        unsigned rn = (e >> 12) & 15, cr = e & 0xFFF;
        uint64_t *rp = rn < 8 ? &c->d[rn] : &c->a[rn - 8];
        if (op & 1) {
            switch (cr) {
            case CR_M64: c->m64 = *rp & 1; return;
            case CR_VBR: c->vbr = *rp; c->vbr_set = true; return;
            case CR_USP: c->other_sp = *rp; return;
            case CR_TIMER: c->timer_us = *rp; if (c->on_timer) c->on_timer(c); return;
            case CR_START_SP: c->start_sp = *rp; return;
            case CR_IPI: if (c->on_ipi) c->on_ipi(c, *rp); return;
            case CR_CONSOLE: if (c->on_console) c->on_console(c, (unsigned)*rp & 0xFF); return;
            case CR_HALT: c->exit_code = *rp; stop_with(x, QEC64_HALTED);
            default: unimpl(x);
            }
        }
        switch (cr) {
        case CR_M64: *rp = c->m64; return;
        case CR_COREID: *rp = c->core_id; return;
        case CR_VBR: *rp = c->vbr; return;
        case CR_USP: *rp = c->other_sp; return;
        case CR_TIMER: *rp = c->timer_us; return;
        case CR_NCORES: *rp = c->num_cores ? c->num_cores : 1; return;
        case CR_CONSOLE: *rp = c->on_console_in ? (uint64_t)(int64_t)c->on_console_in(c) : ~UINT64_C(0); return;
        default: unimpl(x);
        }
    }
    if ((op & 0xFFF8) == 0x4E50 || (op & 0xFFF8) == 0x4808) {   /* LINK.W, LINK.L */
        unsigned r = regB(x, reg);
        int64_t disp = (op & 0x4000 && (op & 0xFFF8) == 0x4E50) ? (int16_t)fetch16(x) : (int32_t)fetch32(x);
        /* LINK A7 pushes the already decremented stack pointer. */
        push(x, r == 7 ? c->a[7] - ptr_size(x) : c->a[r]);
        aset(x, r, c->a[7]);
        aset(x, 7, c->a[7] + (uint64_t)disp);
        return;
    }
    if ((op & 0xFFF8) == 0x4E58) {       /* UNLK */
        unsigned r = regB(x, reg);
        aset(x, 7, c->a[r]);
        aset(x, r, pop(x));
        return;
    }
    if ((op & 0xFF80) == 0x4E80) {       /* JSR, JMP */
        if (mode < 2 || mode == 3 || mode == 4 || (mode == 7 && reg == 4)) unimpl(x);
        loc l = ea(x, mode, reg, 2);
        if (!(op & 0x40)) push(x, c->pc);
        c->pc = l.addr;
        return;
    }
    if ((op & 0xFFF8) == 0x49C0) {       /* EXTB.L: before LEA, whose pattern it fits (LEA Dn does not exist) */
        unsigned r = regB(x, reg), s = wide(x, 4);
        uint64_t v = (uint64_t)(int64_t)(int8_t)c->d[r];
        dset(x, r, s, v); logic_flags(c, v, s);
        return;
    }
    if ((op & 0xF1C0) == 0x41C0) {       /* LEA */
        if (mode < 2 || mode == 3 || mode == 4 || (mode == 7 && reg == 4)) unimpl(x);
        loc l = ea(x, mode, reg, 4);
        aset(x, regR(x, (op >> 9) & 7), l.addr);
        return;
    }
    if ((op & 0xFFC0) == 0x4840) {       /* SWAP, PEA */
        if (mode == 0) {
            unsigned r = regB(x, reg), s = wide(x, 4);
            uint64_t v = c->d[r], res = s == 8 ? (v << 32 | v >> 32) : (uint32_t)(v << 16 | (v & 0xFFFFFFFFu) >> 16);
            dset(x, r, s, res);
            logic_flags(c, res, s);
            return;
        }
        if (mode == 1 || mode == 3 || mode == 4 || (mode == 7 && reg == 4)) unimpl(x);
        loc l = ea(x, mode, reg, 4);
        push(x, l.addr);
        return;
    }
    if ((op & 0xFFB8) == 0x4880) {       /* EXT.W, EXT.L (from .L to .Q under W) */
        unsigned r = regB(x, reg);
        if (op & 0x40) {
            if (x->pfx & PFX_W) { uint64_t v = (uint64_t)(int64_t)(int32_t)c->d[r]; c->d[r] = v; logic_flags(c, v, 8); }
            else { uint64_t v = (uint64_t)(int64_t)(int16_t)c->d[r]; dset(x, r, 4, v); logic_flags(c, v, 4); }
        } else {
            uint64_t v = (uint64_t)(int64_t)(int8_t)c->d[r];
            dset(x, r, 2, v); logic_flags(c, v, 2);
        }
        return;
    }
    if ((op & 0xFB80) == 0x4880) { op_movem(x); return; }
    if ((op & 0xFF80) == 0x4C00) { op_muldiv_long(x); return; }
    if ((op & 0xFFC0) == 0x4AC0) {       /* TAS */
        need_data_alterable(x, mode, reg);
        loc l = ea(x, mode, reg, 1);
        if (l.kind == LOC_D) { uint64_t v = ld(x, &l, 1); logic_flags(c, v, 1); st(x, &l, 1, v | 0x80); return; }
        if (qec64_undo_log) qec64_side_effects++;
        uint8_t old = __atomic_fetch_or(mem_at(x, l.addr, 1), 0x80, __ATOMIC_SEQ_CST);
        logic_flags(c, old, 1);
        return;
    }
    if ((op & 0xFFC0) == 0x44C0) {       /* MOVE to CCR */
        if (mode == 1) unimpl(x);
        loc l = ea(x, mode, reg, 2);
        c->ccr = (uint8_t)(ld(x, &l, 2) & 0x1F);
        return;
    }
    if ((op & 0xFFC0) == 0x42C0) {       /* MOVE from CCR */
        need_data_alterable(x, mode, reg);
        loc l = ea(x, mode, reg, 2);
        st(x, &l, 2, c->ccr);
        return;
    }
    unsigned f = (op >> 6) & 3;
    if (f == 3) unimpl(x);               /* MOVE from and to SR, CHK and others */
    unsigned s = size_field(x, f);
    unsigned k = (op >> 8) & 15;
    if (k == 10) {                       /* TST */
        if (mode == 1 && s == 1) unimpl(x);
        loc l = ea(x, mode, reg, s);
        logic_flags(c, ld(x, &l, s), s);
        return;
    }
    if (k != 0 && k != 2 && k != 4 && k != 6) unimpl(x);
    need_data_alterable(x, mode, reg);
    loc l = ea(x, mode, reg, s);
    if (k == 2) { c->ccr = (uint8_t)((c->ccr & XF) | ZF); st(x, &l, s, 0); return; }  /* CLR, no read on a real part either way */
    uint64_t v = ld(x, &l, s), r;
    if (k == 0) r = do_sub(c, 0, v, s, (c->ccr & XF) ? 1 : 0, true, false);   /* NEGX */
    else if (k == 4) r = do_sub(c, 0, v, s, 0, false, false);                 /* NEG */
    else { r = ~v & size_mask(s); logic_flags(c, r, s); }                     /* NOT */
    st(x, &l, s, r);
}
static void op_line5(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7, f = (op >> 6) & 3;
    if (f == 3) {
        unsigned cc = (op >> 8) & 15;
        if (mode == 1) {                 /* DBcc */
            uint64_t base = c->pc;
            int64_t disp = (int16_t)fetch16(x);
            if (!cond(c, cc)) {
                unsigned r = regB(x, reg);
                uint16_t n = (uint16_t)c->d[r] - 1;
                dset(x, r, 2, n);
                if (n != 0xFFFF) c->pc = (base + (uint64_t)disp) & amask(x);
            }
            return;
        }
        if (mode == 7 && reg >= 2 && reg <= 4) {   /* TRAPcc */
            if (reg == 2) fetch16(x);
            else if (reg == 3) fetch32(x);
            if (cond(c, cc)) stop_with(x, QEC64_TRAPV);
            return;
        }
        if (mode == 7 && reg > last_alterable(x)) unimpl(x);
        loc l = ea(x, mode, reg, 1);
        st(x, &l, 1, cond(c, cc) ? 0xFF : 0);
        return;
    }
    uint64_t n = (op >> 9) & 7;
    if (!n) n = 8;
    unsigned s = size_field(x, f);
    if (mode == 1) {
        if (s == 1) unimpl(x);
        unsigned r = regB(x, reg);
        aset(x, r, (op & 0x100) ? c->a[r] - n : c->a[r] + n);
        return;
    }
    if (mode == 7 && reg > last_alterable(x)) unimpl(x);
    loc l = ea(x, mode, reg, s);
    uint64_t v = ld(x, &l, s);
    st(x, &l, s, (op & 0x100) ? do_sub(c, v, n, s, 0, false, false) : do_add(c, v, n, s, 0, false));
}
static void op_branch(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, cc = (op >> 8) & 15;
    uint64_t base = c->pc;
    int64_t d = (int8_t)op;
    if (d == 0) d = (int16_t)fetch16(x);
    else if ((op & 0xFF) == 0xFF) d = (int32_t)fetch32(x);
    if (cc == 1) { push(x, c->pc); c->pc = (base + (uint64_t)d) & amask(x); return; }  /* BSR */
    if (cond(c, cc)) c->pc = (base + (uint64_t)d) & amask(x);
}
static void op_div_word(ctx *x, bool is_signed)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7;
    unsigned r = regR(x, (op >> 9) & 7);
    if (mode == 1) unimpl(x);
    loc l = ea(x, mode, op & 7, 2);
    uint16_t d = (uint16_t)ld(x, &l, 2);
    if (!d) stop_with(x, QEC64_DIVIDE_ZERO);
    uint32_t n = (uint32_t)c->d[r];
    /* On overflow only V changes, as in Musashi; N and Z are undefined on the real part. */
    if (is_signed) {
        if (n == 0x80000000u && (int16_t)d == -1) { dset(x, r, 4, 0); c->ccr = (c->ccr & XF) | ZF; return; }
        int32_t q = (int32_t)n / (int16_t)d, rem = (int32_t)n % (int16_t)d;
        if (q != (int16_t)q) { c->ccr |= VF; return; }
        dset(x, r, 4, ((uint32_t)rem << 16) | (uint16_t)q);
        c->ccr &= XF;
        set_nz(c, (uint16_t)q, 2);
    } else {
        uint32_t q = n / d, rem = n % d;
        if (q > 0xFFFF) { c->ccr |= VF; return; }
        dset(x, r, 4, rem << 16 | q);
        c->ccr &= XF;
        set_nz(c, q, 2);
    }
}
static void op_alu(ctx *x)
{
    /* OR $8, SUB $9, EOR and CMP $B, AND $C, ADD $D */
    qec64_cpu *c = x->c;
    unsigned op = x->op, line = op >> 12, mode = (op >> 3) & 7, reg = op & 7, om = (op >> 6) & 7;
    unsigned r = regR(x, (op >> 9) & 7);
    if (line == 8 && (om == 3 || om == 7)) { op_div_word(x, om == 7); return; }
    if (line == 12 && (om == 3 || om == 7)) {   /* MULU.W, MULS.W */
        if (mode == 1) unimpl(x);
        loc l = ea(x, mode, reg, 2);
        uint32_t a = (uint32_t)ld(x, &l, 2), b = (uint16_t)c->d[r], v;
        v = om == 7 ? (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b) : a * b;
        dset(x, r, 4, v);
        logic_flags(c, v, 4);
        return;
    }
    if (om == 3 || om == 7) {                   /* ADDA, SUBA, CMPA */
        if (line == 8 || line == 12) unimpl(x);
        unsigned s = om == 3 ? 2 : wide(x, 4);
        loc l = ea(x, mode, reg, s);
        uint64_t v = ld(x, &l, s);
        v = s == 8 ? v : (uint64_t)sext(v, s);
        if (line == 0xD) aset(x, r, c->a[r] + v);
        else if (line == 9) aset(x, r, c->a[r] - v);
        else do_sub(c, c->a[r], v & amask(x), x->c->m64 ? 8 : 4, 0, false, true);
        return;
    }
    unsigned s = size_field(x, om & 3);
    bool to_ea = om & 4;
    if (to_ea && mode <= 1) {
        unsigned rb = regB(x, reg);
        if (line == 0xB && mode == 1) {         /* CMPM */
            loc a = ea(x, 3, reg, s);
            uint64_t sv = ld(x, &a, s);
            unsigned p = x->pfx;
            x->pfx = (p & ~PFX_B) | ((p & PFX_R) ? PFX_B : 0);
            loc b = ea(x, 3, (op >> 9) & 7, s);
            x->pfx = p;
            do_sub(c, ld(x, &b, s), sv, s, 0, false, true);
            return;
        }
        if (line == 9 || line == 0xD) {         /* SUBX, ADDX */
            unsigned xb = (c->ccr & XF) ? 1 : 0;
            if (mode == 0) {
                uint64_t a = c->d[r] & size_mask(s), b = c->d[rb] & size_mask(s);
                dset(x, r, s, line == 9 ? do_sub(c, a, b, s, xb, true, false) : do_add(c, a, b, s, xb, true));
            } else {
                loc sa = ea(x, 4, reg, s);
                uint64_t b = ld(x, &sa, s);
                unsigned p = x->pfx;
                x->pfx = (p & ~PFX_B) | ((p & PFX_R) ? PFX_B : 0);
                loc da = ea(x, 4, (op >> 9) & 7, s);
                x->pfx = p;
                uint64_t a = ld(x, &da, s);
                st(x, &da, s, line == 9 ? do_sub(c, a, b, s, xb, true, false) : do_add(c, a, b, s, xb, true));
            }
            return;
        }
        if (line == 12 && om == 4) { op_bcd(x); return; }   /* ABCD */
        if (line == 12) {                       /* EXG */
            uint64_t t;
            if (om == 5 && mode == 0) { t = c->d[r]; c->d[r] = c->d[rb]; c->d[rb] = t; return; }
            if (om == 5 && mode == 1) { t = c->a[r]; c->a[r] = c->a[rb]; c->a[rb] = t; return; }
            if (om == 6 && mode == 1) { t = c->d[r]; c->d[r] = c->a[rb]; c->a[rb] = t; if (!c->m64) c->d[r] &= 0xFFFFFFFFu; return; }
            unimpl(x);
        }
        if (line == 8) { op_bcd(x); return; }   /* SBCD, PACK, UNPK */
        if (line != 0xB || mode == 1) unimpl(x);
    }
    if (line == 0xB && !to_ea) {                /* CMP */
        if (s == 1 && mode == 1) unimpl(x);
        loc l = ea(x, mode, reg, s);
        do_sub(c, c->d[r] & size_mask(s), ld(x, &l, s), s, 0, false, true);
        return;
    }
    if (!to_ea && s == 1 && mode == 1) unimpl(x);
    if (!to_ea && mode == 1 && (line == 8 || line == 12)) unimpl(x);
    if (to_ea && mode == 7 && reg > last_alterable(x)) unimpl(x);
    loc l = ea(x, mode, reg, s);
    uint64_t e = ld(x, &l, s), d = c->d[r] & size_mask(s), res;
    uint64_t a = to_ea ? e : d, b = to_ea ? d : e;
    switch (line) {
    case 8: res = a | b; logic_flags(c, res, s); break;
    case 12: res = a & b; logic_flags(c, res, s); break;
    case 0xB: res = a ^ b; logic_flags(c, res, s); break;
    case 9: res = do_sub(c, a, b, s, 0, false, false); break;
    default: res = do_add(c, a, b, s, 0, false); break;
    }
    if (to_ea) st(x, &l, s, res); else dset(x, r, s, res);
}
/* One shift or rotate, with 68000 flag rules. kind: 0 AS, 1 LS, 2 ROX, 3 RO. */
static uint64_t shift(qec64_cpu *c, uint64_t v, unsigned s, unsigned kind, bool left, unsigned n)
{
    unsigned bits = s * 8;
    uint64_t m = size_mask(s), sb = sign_bit(s);
    bool cy = false, ov = false, xb = c->ccr & XF;
    v &= m;
    if (kind == 2) {
        for (unsigned i = 0; i < n; i++) {
            bool out = left ? (v & sb) != 0 : (v & 1) != 0;
            v = left ? ((v << 1) & m) | xb : (v >> 1) | (xb ? sb : 0);
            xb = out;
        }
        cy = xb;
    } else if (kind == 3) {
        if (n) {
            unsigned k = n % bits;
            if (k) v = left ? ((v << k) | (v >> (bits - k))) & m : ((v >> k) | (v << (bits - k))) & m;
            cy = left ? (v & 1) != 0 : (v & sb) != 0;
        }
    } else {
        for (unsigned i = 0; i < n; i++) {
            uint64_t before = v;
            if (left) { cy = (v & sb) != 0; v = (v << 1) & m; if (kind == 0 && ((before ^ v) & sb)) ov = true; }
            else { cy = v & 1; v = kind == 0 ? (v >> 1) | (v & sb) : v >> 1; }
        }
        if (n) xb = cy;
    }
    uint8_t f = 0;
    if (kind < 2 ? n != 0 : true) f |= (kind == 3) ? (c->ccr & XF) : (xb ? XF : 0);
    else f |= c->ccr & XF;
    if (cy) f |= CF;
    if (ov) f |= VF;
    if (!v) f |= ZF;
    if (v & sb) f |= NF;
    c->ccr = f;
    return v;
}
static void op_shift(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, f = (op >> 6) & 3;
    bool left = op & 0x100;
    if (f == 3) {
        unsigned mode = (op >> 3) & 7, reg = op & 7, kind = (op >> 9) & 3;
        if (op & 0x800) { op_bitfield(x); return; }
        need_alterable_mem(x, mode, reg);
        loc l = ea(x, mode, reg, 2);
        st(x, &l, 2, shift(c, ld(x, &l, 2), 2, kind, left, 1));
        return;
    }
    unsigned s = size_field(x, f), r = regB(x, op & 7), kind = (op >> 3) & 3, cnt = (op >> 9) & 7, n;
    if (op & 0x20) n = (unsigned)(c->d[regR(x, cnt)] & 63);
    else n = cnt ? cnt : 8;
    dset(x, r, s, shift(c, c->d[r], s, kind, left, n));
}
/* ---- the FPU (long mode): the 68881/68040 encoding with coprocessor ID 1, double precision only,
 * as ColdFire's. docs/armithlon/68100ec64.md "FPU" is the reference. */
#define FPCC_N   0x08000000u
#define FPCC_Z   0x04000000u
#define FPCC_I   0x02000000u
#define FPCC_NAN 0x01000000u
static void fp_setcc(qec64_cpu *c, double v)
{
    uint32_t cc = 0;
    if (v != v) cc = FPCC_NAN;
    else {
        if (__builtin_signbit(v)) cc |= FPCC_N;
        if (v == 0) cc |= FPCC_Z;
        if (__builtin_isinf(v)) cc |= FPCC_I;
    }
    c->fpsr = (c->fpsr & 0x00FFFFFFu) | cc;
}
static bool fp_cond(const qec64_cpu *c, unsigned cc)
{
    bool n = c->fpsr & FPCC_N, z = c->fpsr & FPCC_Z, nan = c->fpsr & FPCC_NAN;
    switch (cc & 15) {   /* 16-31 are the same tests (the 68881's signalling forms; no traps here) */
    case 0: return false;                       /* F */
    case 1: return z;                           /* EQ */
    case 2: return !(nan || z || n);            /* OGT */
    case 3: return z || !(nan || n);            /* OGE */
    case 4: return n && !(nan || z);            /* OLT */
    case 5: return z || (n && !nan);            /* OLE */
    case 6: return !(nan || z);                 /* OGL */
    case 7: return !nan;                        /* OR */
    case 8: return nan;                         /* UN */
    case 9: return nan || z;                    /* UEQ */
    case 10: return nan || !(n || z);           /* UGT */
    case 11: return nan || z || !n;             /* UGE */
    case 12: return nan || (n && !z);           /* ULT */
    case 13: return nan || z || n;              /* ULE */
    case 14: return !z;                         /* NE */
    default: return true;                       /* T */
    }
}
static double u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
/* FPCR's rounding mode (bits 5-4: nearest, zero, minus, plus) for FINT and conversions to integers;
 * arithmetic rounds to nearest */
static double fp_round(const qec64_cpu *c, double v)
{
    switch ((c->fpcr >> 4) & 3) {
    case 1: return __builtin_trunc(v);
    case 2: return __builtin_floor(v);
    case 3: return __builtin_ceil(v);
    default: return __builtin_nearbyint(v);    /* the host rounds to nearest even */
    }
}
/* a double to an integer of n bytes: rounded by FPCR, saturated; NaN gives 0 */
static uint64_t fp_to_int(const qec64_cpu *c, double v, unsigned n)
{
    if (v != v) return 0;
    v = fp_round(c, v);
    int64_t lo = n == 8 ? INT64_MIN : -(INT64_C(1) << (n * 8 - 1)), hi = n == 8 ? INT64_MAX : (INT64_C(1) << (n * 8 - 1)) - 1;
    if (v <= (double)lo) return (uint64_t)lo & size_mask(n);
    if (v >= (double)hi) return (uint64_t)hi & size_mask(n);   /* (double)INT64_MAX is 2^63: saturates */
    return (uint64_t)(int64_t)v & size_mask(n);
}
/* A source operand of format fmt (n bytes, as loaded) as a double; shared with the JIT. */
double qec64_fp_from(unsigned fmt, unsigned n, uint64_t v)
{
    switch (fmt) {
    case 0: return n == 8 ? (double)(int64_t)v : (double)(int32_t)(uint32_t)v;
    case 1: return (double)u2f((uint32_t)v);
    case 4: return (double)(int16_t)(uint16_t)v;
    case 5: return u2d(v);
    default: return (double)(int8_t)(uint8_t)v;
    }
}
/* A double in format fmt (n bytes) for a store: integers rounded by FPCR and saturated */
uint64_t qec64_fp_to(const qec64_cpu *c, unsigned fmt, unsigned n, double v)
{
    switch (fmt) {
    case 1: return f2u((float)v);
    case 5: return d2u(v);
    default: return fp_to_int(c, v, n);
    }
}
bool qec64_fp_cond(const qec64_cpu *c, unsigned cc) { return fp_cond(c, cc); }
bool qec64_fp_opmode_ok(unsigned opmode)
{
    switch (opmode) {
    case 0x00: case 0x40: case 0x44: case 0x01: case 0x03: case 0x04: case 0x41: case 0x45:
    case 0x18: case 0x58: case 0x5C: case 0x1A: case 0x5A: case 0x5E: case 0x20: case 0x60: case 0x64:
    case 0x22: case 0x62: case 0x66: case 0x23: case 0x63: case 0x67: case 0x28: case 0x68: case 0x6C:
    case 0x38: case 0x3A:
        return true;
    default:
        return false;
    }
}
/* The operations of opmode on FP[dst] with source s, FPSR's condition codes after; false for an
 * opmode the FPU lacks (it is an unimplemented instruction then) */
bool qec64_fp_op(qec64_cpu *c, unsigned opmode, unsigned dst, double s)
{
    double d = c->fp[dst], r;
    bool single = (opmode & 0x44) == 0x40;               /* FSxxx rounds to single precision */
    switch (opmode) {
    case 0x00: case 0x40: case 0x44: r = s; break;                              /* FMOVE */
    case 0x01: r = fp_round(c, s); break;                                         /* FINT */
    case 0x03: r = __builtin_trunc(s); break;                                     /* FINTRZ */
    case 0x04: case 0x41: case 0x45: r = __builtin_sqrt(s); break;               /* FSQRT */
    case 0x18: case 0x58: case 0x5C: r = __builtin_fabs(s); break;               /* FABS */
    case 0x1A: case 0x5A: case 0x5E: r = -s; break;                               /* FNEG */
    case 0x20: case 0x60: case 0x64: r = d / s; break;                            /* FDIV */
    case 0x22: case 0x62: case 0x66: r = d + s; break;                            /* FADD */
    case 0x23: case 0x63: case 0x67: r = d * s; break;                            /* FMUL */
    case 0x28: case 0x68: case 0x6C: r = d - s; break;                            /* FSUB */
    case 0x38:                                                                    /* FCMP */
        /* the 68881's: NaN unordered; equal gives Z (with N when both are negative, -0 and -0 or
         * -inf and -inf, and I as well for two infinities); else N when the destination is less */
        if (d != d || s != s) c->fpsr = (c->fpsr & 0x00FFFFFFu) | FPCC_NAN;
        else if (d == s) {
            c->fpsr = (c->fpsr & 0x00FFFFFFu) | FPCC_Z;
            if (__builtin_signbit(d) && __builtin_signbit(s)) c->fpsr |= FPCC_N;
            if (__builtin_isinf(d)) c->fpsr |= FPCC_I;
        } else c->fpsr = (c->fpsr & 0x00FFFFFFu) | (d < s ? FPCC_N : 0);
        return true;
    case 0x3A: fp_setcc(c, s); return true;                                       /* FTST */
    default: return false;
    }
    if (single) r = (double)(float)r;
    c->fp[dst] = r;
    fp_setcc(c, r);
    return true;
}
/* source formats: 0 L, 1 S, 4 W, 5 D, 6 B; the W prefix makes L a 64-bit integer (Q). X and P do not exist. */
static unsigned fp_fmt_size(ctx *x, unsigned fmt)
{
    switch (fmt) {
    case 0: return (x->pfx & PFX_W) ? 8 : 4;
    case 1: return 4;
    case 4: return 2;
    case 5: return 8;
    case 6: return 1;
    default: unimpl(x); return 0;
    }
}
static double fp_load(ctx *x, unsigned mode, unsigned reg, unsigned fmt)
{
    unsigned n = fp_fmt_size(x, fmt);
    /* a data register holds L, S, W, B, under W a 64-bit integer, and D as its raw 64 bits */
    if (mode == 1) unimpl(x);
    loc l = ea(x, mode, reg, n);
    return qec64_fp_from(fmt, n, ld(x, &l, n));
}
static void fp_store(ctx *x, unsigned mode, unsigned reg, unsigned fmt, double v)
{
    unsigned n = fp_fmt_size(x, fmt);
    if (mode == 1) unimpl(x);
    need_data_alterable(x, mode, reg);
    loc l = ea(x, mode, reg, n);
    st(x, &l, n, qec64_fp_to(x->c, fmt, n, v));
}
/* ---- the 68881/68882 of the 32-bit mode (c->fpu68881, QRXOS3)
 * The registers hold doubles; .X (96-bit extended) and .P (packed decimal) convert on the way in
 * and out. Formats: 0 L, 1 S, 2 X, 3 P, 4 W, 5 D, 6 B, 7 P with a dynamic k-factor (stores). */
static double x80_to_d(uint32_t se, uint64_t man)
{
    int neg = (int)(se >> 31), e = (int)((se >> 16) & 0x7FFF);
    double v;
    if (e == 0x7FFF) v = (man << 1) ? __builtin_nan("") : __builtin_inf();
    else if (!man) v = 0.0;
    else v = ldexp((double)man, e - 16383 - 63);
    return neg ? -v : v;
}
static void d_to_x80(double v, uint32_t *se, uint64_t *man)
{
    uint32_t sign = __builtin_signbit(v) ? 0x80000000u : 0;
    int e;
    if (v != v) { *se = 0x7FFF0000u; *man = 0xC000000000000000ull; return; }
    if (__builtin_isinf(v)) { *se = sign | 0x7FFF0000u; *man = 0; return; }
    if (v == 0) { *se = sign; *man = 0; return; }
    double m = frexp(fabs(v), &e);                         /* 0.5 <= m < 1 */
    *man = (uint64_t)ldexp(m, 64);
    *se = sign | (uint32_t)(e - 1 + 16383) << 16;
}
/* packed decimal: SM SE . . exponent (3 BCD digits), integer digit, 16 fraction digits */
static double p96_to_d(uint32_t w0, uint32_t w1, uint32_t w2)
{
    char b[48];
    int k = 0, i, ex = (int)(((w0 >> 24) & 0xF) * 100 + ((w0 >> 20) & 0xF) * 10 + ((w0 >> 16) & 0xF));
    if ((w0 & 0x7FFF0000u) == 0x7FFF0000u) return (w1 | w2) ? __builtin_nan("") : ((w0 >> 31) ? -__builtin_inf() : __builtin_inf());
    if (w0 >> 31) b[k++] = '-';
    b[k++] = (char)('0' + (w0 & 0xF));
    b[k++] = '.';
    for (i = 7; i >= 0; i--) b[k++] = (char)('0' + ((w1 >> (4 * i)) & 0xF));
    for (i = 7; i >= 0; i--) b[k++] = (char)('0' + ((w2 >> (4 * i)) & 0xF));
    k += snprintf(b + k, sizeof(b) - (size_t)k, "e%s%d", (w0 & 0x40000000u) ? "-" : "", ex);
    return strtod(b, NULL);
}
static void d_to_p96(double v, int kf, uint32_t *w0, uint32_t *w1, uint32_t *w2)
{
    char b[64], *p;
    int digits = kf > 0 ? (kf > 17 ? 17 : kf) : 17, ex, i;
    *w0 = *w1 = *w2 = 0;
    if (v != v) { *w0 = 0x7FFF0000u; *w1 = 0xFFFFFFFFu; return; }
    if (__builtin_isinf(v)) { *w0 = (__builtin_signbit(v) ? 0x80000000u : 0) | 0x7FFF0000u; return; }
    snprintf(b, sizeof(b), "%.*e", digits - 1, fabs(v));      /* d.ddddde+XX */
    if (__builtin_signbit(v)) *w0 |= 0x80000000u;
    *w0 |= (uint32_t)(b[0] - '0');
    p = b + 2;
    for (i = 0; i < 16; i++) {
        uint32_t d = (*p >= '0' && *p <= '9') ? (uint32_t)(*p++ - '0') : 0;
        if (i < 8) *w1 |= d << (4 * (7 - i)); else *w2 |= d << (4 * (15 - i));
    }
    p = strchr(b, 'e');
    ex = p ? atoi(p + 1) : 0;
    if (ex < 0) { *w0 |= 0x40000000u; ex = -ex; }
    *w0 |= (uint32_t)((ex / 100) % 10) << 24 | (uint32_t)((ex / 10) % 10) << 20 | (uint32_t)(ex % 10) << 16;
}
static const double fmovecr_rom[64] = {
    [0x00] = 3.14159265358979323846, [0x0B] = 0.30102999566398119521, [0x0C] = 2.71828182845904523536,
    [0x0D] = 1.44269504088896340736, [0x0E] = 0.43429448190325182765, [0x0F] = 0.0,
    [0x30] = 0.69314718055994530942, [0x31] = 2.30258509299404568402, [0x32] = 1.0, [0x33] = 10.0,
    [0x34] = 100.0, [0x35] = 1e4, [0x36] = 1e8, [0x37] = 1e16, [0x38] = 1e32, [0x39] = 1e64,
    [0x3A] = 1e128, [0x3B] = 1e256, [0x3C] = __builtin_inf(), [0x3D] = __builtin_inf(), [0x3E] = __builtin_inf(),
    [0x3F] = __builtin_inf(),
};
static unsigned fp881_size(ctx *x, unsigned fmt)
{
    switch (fmt) {
    case 0: return 4;
    case 1: return 4;
    case 2: case 3: case 7: return 12;
    case 4: return 2;
    case 5: return 8;
    case 6: return 1;
    default: unimpl(x); return 0;
    }
}
static double fp881_load(ctx *x, unsigned mode, unsigned reg, unsigned fmt)
{
    unsigned n = fp881_size(x, fmt);
    if (n == 12) {
        uint32_t w0, w1, w2;
        if (mode < 2) unimpl(x);
        if (mode == 7 && reg == 4) { w0 = fetch32(x); w1 = fetch32(x); w2 = fetch32(x); }
        else {
            loc l = ea(x, mode, reg, 12);
            if (l.kind != LOC_MEM) unimpl(x);
            w0 = (uint32_t)rd(x, l.addr, 4); w1 = (uint32_t)rd(x, l.addr + 4, 4); w2 = (uint32_t)rd(x, l.addr + 8, 4);
        }
        return fmt == 2 ? x80_to_d(w0, (uint64_t)w1 << 32 | w2) : p96_to_d(w0, w1, w2);
    }
    if (mode == 1) unimpl(x);
    if ((fmt == 1 || fmt == 5) && mode == 0 && n > 4) unimpl(x);
    loc l = ea(x, mode, reg, n);
    return qec64_fp_from(fmt, n, ld(x, &l, n));
}
static void fp881_store(ctx *x, unsigned mode, unsigned reg, unsigned fmt, unsigned kf, double v)
{
    qec64_cpu *c = x->c;
    unsigned n = fp881_size(x, fmt);
    if (n == 12) {
        uint32_t w0, w1, w2;
        need_alterable_mem(x, mode, reg);
        loc l = ea(x, mode, reg, 12);
        if (fmt == 2) { uint64_t man; d_to_x80(v, &w0, &man); w1 = (uint32_t)(man >> 32); w2 = (uint32_t)man; }
        else {
            int k = fmt == 7 ? (int)(int8_t)(uint8_t)c->d[(kf >> 4) & 7] : (int)(int8_t)(uint8_t)(kf << 1) >> 1;
            d_to_p96(v, k, &w0, &w1, &w2);
        }
        wr(x, l.addr, 4, w0); wr(x, l.addr + 4, 4, w1); wr(x, l.addr + 8, 4, w2);
        return;
    }
    if (mode == 1) unimpl(x);
    need_data_alterable(x, mode, reg);
    loc l = ea(x, mode, reg, n);
    st(x, &l, n, qec64_fp_to(c, fmt, n, v));
}
/* the 68881's operations; the plain ones go through qec64_fp_op (shared with long mode) */
static bool fp881_op(qec64_cpu *c, unsigned opmode, unsigned dst, double s)
{
    double d = c->fp[dst], r;
    switch (opmode) {
    case 0x02: r = sinh(s); break;
    case 0x06: r = log1p(s); break;
    case 0x08: r = expm1(s); break;
    case 0x09: r = tanh(s); break;
    case 0x0A: r = atan(s); break;
    case 0x0C: r = asin(s); break;
    case 0x0D: r = atanh(s); break;
    case 0x0E: r = sin(s); break;
    case 0x0F: r = tan(s); break;
    case 0x10: r = exp(s); break;
    case 0x11: r = exp2(s); break;
    case 0x12: r = pow(10.0, s); break;
    case 0x14: r = log(s); break;
    case 0x15: r = log10(s); break;
    case 0x16: r = log2(s); break;
    case 0x19: r = cosh(s); break;
    case 0x1C: r = acos(s); break;
    case 0x1D: r = cos(s); break;
    case 0x1E: { int e; if (s == 0 || __builtin_isinf(s) || s != s) r = s == 0 ? s : __builtin_nan(""); else { frexp(s, &e); r = e - 1; } break; }   /* FGETEXP */
    case 0x1F: { int e; if (s == 0 || __builtin_isinf(s) || s != s) r = s == 0 ? s : __builtin_nan(""); else r = frexp(s, &e) * 2.0; break; }    /* FGETMAN */
    case 0x21: case 0x25: {                                     /* FMOD, FREM: quotient byte in FPSR */
        double qt = opmode == 0x21 ? __builtin_trunc(d / s) : __builtin_nearbyint(d / s);
        r = opmode == 0x21 ? fmod(d, s) : remainder(d, s);
        c->fpsr = (c->fpsr & 0xFF00FFFFu) | ((qt < 0 ? 0x80u : 0) | ((uint32_t)fabs(qt) & 0x7F)) << 16;
        break;
    }
    case 0x24: r = (double)(float)(d / s); break;                /* FSGLDIV */
    case 0x26: r = ldexp(d, (int)__builtin_trunc(s)); break;     /* FSCALE */
    case 0x27: r = (double)(float)(d * s); break;                /* FSGLMUL */
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
        c->fp[opmode & 7] = cos(s);                              /* FSINCOS: cosine to FPc */
        r = sin(s);
        break;
    default:
        return qec64_fp_op(c, opmode, dst, s);
    }
    c->fp[dst] = r;
    fp_setcc(c, r);
    return true;
}
static void fp881_regs(ctx *x, unsigned to_mem, unsigned lmode, unsigned list, unsigned mode, unsigned reg)
{
    qec64_cpu *c = x->c;
    unsigned r = regB(x, reg);
    uint64_t a;
    if (lmode & 1) list = (unsigned)c->d[(list >> 4) & 7] & 0xFF;   /* dynamic list in Dn */
    if (!(lmode & 2)) {                                  /* predecrement: bit 0 is FP0 ... bit 7 FP7 */
        if (!to_mem || mode != 4) unimpl(x);
        a = c->a[r];
        for (int i = 7; i >= 0; i--) if (list & (1u << i)) {
            uint32_t se; uint64_t man;
            d_to_x80(c->fp[i], &se, &man);
            a -= 12;
            wr(x, a, 4, se); wr(x, a + 4, 4, man >> 32); wr(x, a + 8, 4, (uint32_t)man);
        }
        aset(x, r, a);
        return;
    }
    if (mode == 0 || mode == 1 || mode == 4 || (mode == 3 && to_mem) || (mode == 7 && reg == 4)) unimpl(x);
    if (to_mem) need_alterable_mem(x, mode, reg);
    if (mode == 3) a = c->a[r];
    else { loc l = ea(x, mode, reg, 12); a = l.addr; }
    for (unsigned i = 0; i < 8; i++) if (list & (0x80u >> i)) {
        if (to_mem) {
            uint32_t se; uint64_t man;
            d_to_x80(c->fp[i], &se, &man);
            wr(x, a, 4, se); wr(x, a + 4, 4, man >> 32); wr(x, a + 8, 4, (uint32_t)man);
        } else c->fp[i] = x80_to_d((uint32_t)rd(x, a, 4), rd(x, a + 4, 4) << 32 | rd(x, a + 8, 4));
        a += 12;
    }
    if (mode == 3) aset(x, r, a);
}
static void op_fpu881(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7, type = (op >> 6) & 7;
    if (type == 2 || type == 3) {                       /* FBcc.W, FBcc.L (FNOP is FBF.W 0) */
        uint64_t base = c->pc;
        int64_t disp = type == 2 ? (int16_t)fetch16(x) : (int32_t)fetch32(x);
        if (fp_cond(c, op & 0x1F)) c->pc = (base + (uint64_t)disp) & amask(x);
        return;
    }
    if (type == 1) {
        unsigned cc = fetch16(x) & 0x3F;
        if (mode == 1) {                                 /* FDBcc Dn,<label> */
            uint64_t base = c->pc;
            int16_t disp = (int16_t)fetch16(x);
            if (!fp_cond(c, cc & 0x1F)) {
                uint16_t cnt = (uint16_t)(c->d[reg] - 1);
                c->d[reg] = (c->d[reg] & ~0xFFFFull) | cnt;
                if (cnt != 0xFFFF) c->pc = (base + (uint64_t)(int64_t)disp) & amask(x);
            }
            return;
        }
        if (mode == 7 && reg >= 2) {                     /* FTRAPcc: no trap unless the condition holds */
            if (reg == 2) fetch16(x); else if (reg == 3) fetch32(x);
            if (fp_cond(c, cc & 0x1F)) unimpl(x);
            return;
        }
        need_data_alterable(x, mode, reg);               /* FScc */
        loc l = ea(x, mode, reg, 1);
        st(x, &l, 1, fp_cond(c, cc & 0x1F) ? 0xFF : 0);
        return;
    }
    if (type == 4 || type == 5) {                        /* FSAVE, FRESTORE: a null (idle) frame */
        if (type == 4) {
            if (mode == 4) { unsigned r = regB(x, reg); aset(x, r, c->a[r] - 4); wr(x, c->a[r], 4, 0); }
            else { need_alterable_mem(x, mode, reg); loc l = ea(x, mode, reg, 4); wr(x, l.addr, 4, 0); }
        } else {
            uint32_t f;
            if (mode == 3) { unsigned r = regB(x, reg); f = (uint32_t)rd(x, c->a[r], 4); aset(x, r, c->a[r] + 4 + ((f >> 16) & 0xFF)); }
            else { loc l = ea(x, mode, reg, 4); f = (uint32_t)ld(x, &l, 4); }
            if (!(f >> 24)) { for (unsigned i = 0; i < 8; i++) c->fp[i] = __builtin_nan(""); c->fpcr = c->fpsr = c->fpiar = 0; }
        }
        return;
    }
    if (type != 0) unimpl(x);
    unsigned w2 = fetch16(x), kind = w2 >> 13;
    if (kind == 4 || kind == 5) {                        /* FMOVE(M) of the control registers: as in long mode */
        unsigned list = (w2 >> 10) & 7, to_mem = kind == 5, count;
        uint32_t *regs[3] = { &c->fpcr, &c->fpsr, &c->fpiar };
        if (!list || (w2 & 0x3FF)) unimpl(x);
        count = (unsigned)__builtin_popcount(list);
        if (mode == 4) {
            unsigned r = regB(x, reg);
            aset(x, r, c->a[r] - 4 * count);
            uint64_t a = c->a[r];
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) { if (to_mem) wr(x, a, 4, *regs[i]); else *regs[i] = (uint32_t)rd(x, a, 4); a += 4; }
        } else if (count == 1 || (mode == 7 && reg == 4)) {
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) {
                loc l = ea(x, mode, reg, 4);
                if (to_mem) st(x, &l, 4, *regs[i]); else *regs[i] = (uint32_t)ld(x, &l, 4);
            }
        } else {
            unsigned r = regB(x, reg);
            uint64_t a;
            if (mode == 3) a = c->a[r]; else { loc l = ea(x, mode, reg, 4); a = l.addr; }
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) { if (to_mem) wr(x, a, 4, *regs[i]); else *regs[i] = (uint32_t)rd(x, a, 4); a += 4; }
            if (mode == 3) aset(x, r, a);
        }
        c->fpcr &= 0xFFFFu;
        return;
    }
    if (kind == 6 || kind == 7) {                        /* FMOVEM.X FPn */
        fp881_regs(x, kind == 7, (w2 >> 11) & 3, w2 & 0xFF, mode, reg);
        return;
    }
    c->fpiar = (uint32_t)x->start_pc;
    if (kind == 3) {                                     /* FMOVE FPn,<ea> */
        fp881_store(x, mode, reg, (w2 >> 10) & 7, w2 & 0x7F, c->fp[(w2 >> 7) & 7]);
        return;
    }
    if (kind == 2 && ((w2 >> 10) & 7) == 7) {            /* FMOVECR #ccc,FPn */
        unsigned dst = (w2 >> 7) & 7;
        c->fp[dst] = fmovecr_rom[w2 & 0x3F];
        fp_setcc(c, c->fp[dst]);
        return;
    }
    if (kind != 0 && kind != 2) unimpl(x);
    unsigned dst = (w2 >> 7) & 7, opmode = w2 & 0x7F;
    if (kind == 0 && (mode | reg)) unimpl(x);
    double sv = kind == 0 ? c->fp[(w2 >> 10) & 7] : fp881_load(x, mode, reg, (w2 >> 10) & 7);
    if (!fp881_op(c, opmode, dst, sv)) unimpl(x);
}
/* ---- the Apollo 68080's AMMX (c->ac68080, 32-bit mode; docs/QRXOS3.md "The 68080")
 * Line $FE00: word 1 = 1111111 A B D mode reg, word 2 = b(4) d(4) opcode(8). Vector register n:
 * 0-7 = D0-D7 (64 bits, the upper half in dhi[]), 8-31 = E0-E23. Bytes are numbered from the most
 * significant one (byte 0 is bits 63-56), as the 68080 stores them. */
static uint64_t vr(const qec64_cpu *c, unsigned n)
{
    return n < 8 ? (uint64_t)c->dhi[n] << 32 | (uint32_t)c->d[n] : c->e[(n - 8) & 31];
}
static void vw(qec64_cpu *c, unsigned n, uint64_t v)
{
    if (n < 8) { c->d[n] = (uint32_t)v; c->dhi[n] = (uint32_t)(v >> 32); }
    else c->e[(n - 8) & 31] = v;
}
static inline unsigned vb(uint64_t v, unsigned i) { return (unsigned)(v >> (56 - 8 * i)) & 0xFF; }
static inline unsigned vwd(uint64_t v, unsigned i) { return (unsigned)(v >> (48 - 16 * i)) & 0xFFFF; }
/* where a <vea> leads: a vector register (kind LOC_D, reg = 0..31), memory, or an immediate */
static loc vea(ctx *x, unsigned A, unsigned mode, unsigned reg)
{
    qec64_cpu *c = x->c;
    loc l = { LOC_MEM, 0, 0, 0 };
    if (mode <= 1) { l.kind = LOC_D; l.reg = mode * 8 + reg + A * 16; return l; }
    if (mode == 7) {
        if (reg == 4) {
            l.kind = LOC_IMM;
            if (A) { uint64_t w = fetch16(x); l.imm = w * UINT64_C(0x0001000100010001); }
            else l.imm = fetch64(x);
            return l;
        }
        if (A) unimpl(x);
        return ea(x, mode, reg, 8);
    }
    if (!A) return ea(x, mode, reg, 8);
    uint32_t *bn = &c->b[reg];                       /* (Bn), (Bn)+, -(Bn), d16(Bn), d8(Bn,Xn) */
    switch (mode) {
    case 2: l.addr = *bn; break;
    case 3: l.addr = *bn; *bn += 8; break;
    case 4: *bn -= 8; l.addr = *bn; break;
    case 5: l.addr = *bn + (uint64_t)(int64_t)(int16_t)fetch16(x); break;
    default: { uint16_t e = fetch16(x); l.addr = index_ext(x, *bn, e); break; }
    }
    l.addr &= 0xFFFFFFFFu;
    return l;
}
static uint64_t vld(ctx *x, const loc *l)
{
    if (l->kind == LOC_D) return vr(x->c, l->reg);
    if (l->kind == LOC_IMM) return l->imm;
    return rd(x, l->addr, 8);
}
/* a store of the bytes whose bit is set in mask (bit 7 = byte 0) */
static void vst(ctx *x, const loc *l, uint64_t v, unsigned mask)
{
    if (l->kind == LOC_D) { vw(x->c, l->reg, v); return; }
    if (l->kind != LOC_MEM) unimpl(x);
    if (mask == 0xFF) { wr(x, l->addr, 8, v); return; }
    for (unsigned i = 0; i < 8; i++)
        if (mask & (0x80u >> i)) wr(x, (l->addr + i) & 0xFFFFFFFFu, 1, vb(v, i));
}
static uint64_t lanes8(uint64_t a, uint64_t b, unsigned op)
{
    uint64_t r = 0;
    for (unsigned i = 0; i < 8; i++) {
        int sa = (int8_t)vb(a, i), sb = (int8_t)vb(b, i);
        unsigned ua = vb(a, i), ub = vb(b, i), v;
        switch (op) {
        case 0x10: v = ub + ua; break;
        case 0x12: v = ub - ua; break;
        case 0x14: v = ub + ua > 255 ? 255 : ub + ua; break;
        case 0x16: v = ub > ua ? ub - ua : 0; break;
        case 0x0c: v = (ua + ub + 1) >> 1; break;
        case 0x20: v = ub == ua ? 0xFF : 0; break;
        case 0x22: v = ub > ua ? 0xFF : 0; break;
        case 0x2c: v = sb >= sa ? 0xFF : 0; break;
        case 0x2e: v = sb > sa ? 0xFF : 0; break;
        case 0x30: v = (unsigned)(sb < sa ? sb : sa); break;
        case 0x32: v = ub < ua ? ub : ua; break;
        case 0x34: v = (unsigned)(sb > sa ? sb : sa); break;
        default:   v = ub > ua ? ub : ua; break;      /* 0x36 pmaxub */
        }
        r |= (uint64_t)(v & 0xFF) << (56 - 8 * i);
    }
    return r;
}
static uint64_t lanes16(uint64_t a, uint64_t b, unsigned op)
{
    uint64_t r = 0;
    for (unsigned i = 0; i < 4; i++) {
        int sa = (int16_t)vwd(a, i), sb = (int16_t)vwd(b, i);
        unsigned ua = vwd(a, i), ub = vwd(b, i), v;
        switch (op) {
        case 0x11: v = ub + ua; break;
        case 0x13: v = ub - ua; break;
        case 0x15: v = ub + ua > 0xFFFF ? 0xFFFF : ub + ua; break;
        case 0x17: v = ub > ua ? ub - ua : 0; break;
        case 0x18: v = (unsigned)((sa * sb) >> 8); break;              /* pmul88: bits 23-8 */
        case 0x1a: v = (unsigned)((sa * sb) >> 16); break;             /* pmulh */
        case 0x1b: v = (unsigned)(sa * sb); break;                     /* pmull */
        case 0x21: v = ub == ua ? 0xFFFF : 0; break;
        case 0x23: v = ub > ua ? 0xFFFF : 0; break;
        case 0x2d: v = sb >= sa ? 0xFFFF : 0; break;
        case 0x2f: v = sb > sa ? 0xFFFF : 0; break;
        case 0x31: v = (unsigned)(sb < sa ? sb : sa); break;
        case 0x33: v = ub < ua ? ub : ua; break;
        case 0x35: v = (unsigned)(sb > sa ? sb : sa); break;
        default:   v = ub > ua ? ub : ua; break;      /* 0x37 pmaxuw */
        }
        r |= (uint64_t)(v & 0xFFFF) << (48 - 16 * i);
    }
    return r;
}
static uint64_t c2p64(uint64_t s)
{
    uint64_t r = 0;
    for (unsigned n = 0; n < 8; n++)
        for (unsigned k = 0; k < 8; k++)
            if (vb(s, k) & (0x80u >> n)) r |= (uint64_t)(0x80u >> k) << (56 - 8 * n);
    return r;
}
static unsigned rgb565(uint64_t v, unsigned px)        /* pixel 0/1 of 00RRGGBB pairs */
{
    uint32_t p = (uint32_t)(v >> (32 - 32 * px));
    return ((p >> 19) & 0x1F) << 11 | ((p >> 10) & 0x3F) << 5 | ((p >> 3) & 0x1F);
}
static uint32_t argb32(unsigned w)
{
    unsigned r = (w >> 11) & 0x1F, g = (w >> 5) & 0x3F, b = w & 0x1F;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}
static void op_ammx(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, A = (op >> 8) & 1, mode = (op >> 3) & 7, reg = op & 7;
    unsigned w2 = fetch16(x), id = w2 & 0xFF;
    unsigned b = ((w2 >> 12) & 0xF) | ((op >> 3) & 0x10), d = ((w2 >> 8) & 0xF) | ((op >> 2) & 0x10);
    if ((op & 0x3F) == 0x3F) {                        /* VPERM #n,a,b,d */
        if (w2 & 0xF0) unimpl(x);
        uint32_t pos = fetch32(x);
        uint64_t va = vr(c, (w2 & 0xF) | A << 4), vbv = vr(c, b), r = 0;
        for (unsigned i = 0; i < 8; i++) {
            unsigned p = (pos >> (28 - 4 * i)) & 0xF;
            r |= (uint64_t)(p < 8 ? vb(va, p) : vb(vbv, p - 8)) << (56 - 8 * i);
        }
        vw(c, d, r);
        return;
    }
    /* the forms with a register group or pair in place of <vea> or d */
    if (!(w2 & 0xF000) && (w2 & 0x1FE) == 0x002) {   /* TRANSHI / TRANSLO a0-a3,d:d2 */
        if (op & 0x33) unimpl(x);
        unsigned a0 = (((op >> 2) & 3) | A << 2) * 4, dp = (((w2 >> 9) & 7) | ((op >> 3) & 8)) * 2;
        unsigned col = (w2 & 1) ? 2 : 0;
        for (unsigned j = 0; j < 2; j++) {
            uint64_t r = 0;
            for (unsigned i = 0; i < 4; i++) r = r << 16 | vwd(vr(c, a0 + i), col + j);
            vw(c, dp + j, r);
        }
        return;
    }
    if (id == 0x2a && !(w2 & 0xF000)) {               /* MINTERM a0-a3,d */
        if (op & 0x33) unimpl(x);
        unsigned a0 = (((op >> 2) & 3) | A << 2) * 4;
        uint64_t ra = vr(c, a0), rb = vr(c, a0 + 1), rc = vr(c, a0 + 2), r = 0;
        unsigned mt = (unsigned)vr(c, a0 + 3) & 0xFF;
        for (unsigned i = 0; i < 8; i++)
            if (mt & (1u << i)) {
                uint64_t ma = (i & 4) ? ra : ~ra, mb = (i & 2) ? rb : ~rb, mc = (i & 1) ? rc : ~rc;
                r |= ma & mb & mc;
            }
        vw(c, d, r);
        return;
    }
    if ((w2 & 0x1FE) == 0x01C || (w2 & 0x1FF) == 0x01E) {   /* BFLYB/W, UNPACK1632: d:d2 */
        unsigned dp = (((w2 >> 9) & 7) | ((op >> 3) & 8)) * 2;
        loc l = vea(x, A, mode, reg);
        uint64_t a = vld(x, &l);
        if ((w2 & 0x1FF) == 0x01E) {
            vw(c, dp, (uint64_t)argb32(vwd(a, 0)) << 32 | argb32(vwd(a, 1)));
            vw(c, dp + 1, (uint64_t)argb32(vwd(a, 2)) << 32 | argb32(vwd(a, 3)));
        } else {
            uint64_t bv = vr(c, b);
            unsigned w = w2 & 1;
            vw(c, dp, w ? lanes16(a, bv, 0x11) : lanes8(a, bv, 0x10));
            vw(c, dp + 1, w ? lanes16(a, bv, 0x13) : lanes8(a, bv, 0x12));
        }
        return;
    }
    if (w2 & 0x80) unimpl(x);                         /* M: the memory forms of the future */
    switch (w2 & 0xF0FF) {
    case 0x0001: { loc l = vea(x, A, mode, reg); vw(c, d, vld(x, &l)); return; }       /* LOAD */
    case 0x1001: {                                    /* LOADI <vea>,(d) */
        loc l = vea(x, A, mode, reg);
        uint64_t v = vld(x, &l);
        unsigned t = (unsigned)c->d[d & 7] & 63;
        if (d >= 8) t = (unsigned)vr(c, d) & 63;
        if (t < 8) vw(c, t, v);
        else if (t < 16) c->a[t - 8] = (uint32_t)v;
        else if (t < 24) c->b[t - 16] = (uint32_t)v;
        else if (t >= 40) vw(c, t - 32, v);
        return;
    }
    default: break;
    }
    if ((w2 & 0x0FFF) == 0x0004 || (w2 & 0x0FFF) == 0x0104) {   /* STORE b,<vea>; STOREI */
        uint64_t v;
        if (w2 & 0x100) {
            unsigned t = (unsigned)vr(c, b) & 63;
            v = t < 8 ? vr(c, t) : t < 16 ? (uint32_t)c->a[t - 8] : t < 24 ? c->b[t - 16] : t >= 40 ? vr(c, t - 32) : 0;
        } else v = vr(c, b);
        loc l = vea(x, A, mode, reg);
        vst(x, &l, v, 0xFF);
        return;
    }
    uint64_t bv = vr(c, b), dv = vr(c, d);
    switch (id) {
    case 0x05: case 0x24: case 0x25: case 0x06: case 0x07: {   /* the stores with b and d */
        loc l = vea(x, A, mode, reg);
        unsigned mask = 0xFF;
        uint64_t v = bv;
        if (id == 0x05) mask = (unsigned)dv & 0xFF;
        else if (id == 0x25) { mask = 0; for (unsigned i = 0; i < 8; i++) if (!(vb(dv, i) & 1)) mask |= 0x80u >> i; }
        else if (id == 0x24) { int32_t n = (int32_t)dv; mask = n <= 0 ? 0 : n >= 8 ? 0xFF : (0xFF00u >> n) & 0xFF; }
        else if (id == 0x06) {
            v = 0;
            for (unsigned i = 0; i < 8; i++) {
                int w = (int16_t)vwd(i < 4 ? bv : dv, i & 3);
                v = v << 8 | (unsigned)(w < 0 ? 0 : w > 255 ? 255 : w);
            }
        } else
            v = (uint64_t)rgb565(bv, 0) << 48 | (uint64_t)rgb565(bv, 1) << 32 | rgb565(dv, 0) << 16 | rgb565(dv, 1);
        if (l.kind == LOC_IMM) unimpl(x);
        vst(x, &l, v, l.kind == LOC_D ? 0xFF : mask);
        return;
    }
    default: break;
    }
    loc l = vea(x, A, mode, reg);
    uint64_t a = vld(x, &l), r;
    switch (id) {
    case 0x08: r = a & bv; break;                     /* PAND */
    case 0x09: r = a | bv; break;                     /* POR */
    case 0x0a: r = a ^ bv; break;                     /* PEOR */
    case 0x0b: r = ~a & bv; break;                    /* PANDN */
    case 0x0c: case 0x10: case 0x12: case 0x14: case 0x16: case 0x20: case 0x22: case 0x2c: case 0x2e:
    case 0x30: case 0x32: case 0x34: case 0x36:
        r = lanes8(a, bv, id); break;
    case 0x11: case 0x13: case 0x15: case 0x17: case 0x18: case 0x1a: case 0x1b: case 0x21: case 0x23:
    case 0x2d: case 0x2f: case 0x31: case 0x33: case 0x35: case 0x37:
        r = lanes16(a, bv, id); break;
    case 0x19: {                                      /* PMULA: alpha-fade b, add a (2 ARGB pixels) */
        r = 0;
        for (unsigned px = 0; px < 2; px++) {
            unsigned al = vb(a, 4 * px), v[3];
            for (unsigned ch = 0; ch < 3; ch++) {
                unsigned ac = vb(a, 4 * px + 1 + ch), bc = vb(bv, 4 * px + 1 + ch);
                unsigned s = al == 255 ? bc : ((al * bc) >> 8) + ac;
                v[ch] = s > 255 ? 255 : s;
            }
            r |= (uint64_t)(v[0] << 16 | v[1] << 8 | v[2]) << (32 - 32 * px);
        }
        break;
    }
    case 0x28: r = c2p64(a); break;                   /* C2P */
    case 0x29: r = (a & bv) | (dv & ~bv); break;      /* BSEL */
    case 0x38: r = bv << (a & 63); break;             /* LSLQ */
    case 0x39: r = bv >> (a & 63); break;             /* LSRQ */
    default: unimpl(x);
    }
    vw(c, d, r);
}
static void op_fpu(ctx *x)
{
    qec64_cpu *c = x->c;
    unsigned op = x->op, mode = (op >> 3) & 7, reg = op & 7, type = (op >> 6) & 7;
    if (!c->m64 && c->ac68080 && (op & 0xFE00) == 0xFE00) { op_ammx(x); return; }
    if (!c->m64 && c->ac68080 && (op & 0xFF00) == 0xF400) return;   /* CINV, CPUSH: no caches to clear */
    if (!c->m64 && (op & 0xFFC0) == 0xF600) {          /* MOVE16 (68040, 68060, 68080), 32-bit mode */
        unsigned ry = op & 7, mode = (op >> 3) & 3;
        uint64_t from, to;
        if ((op & 0x38) == 0x20) {                          /* (Ax)+,(Ay)+ */
            uint16_t w2 = fetch16(x);
            if ((w2 & 0x8FFF) != 0x8000) unimpl(x);
            unsigned rx = (w2 >> 12) & 7;
            from = c->a[ry] & ~UINT64_C(15);
            to = c->a[rx] & ~UINT64_C(15);
            for (unsigned i = 0; i < 16; i += 4) wr(x, (to + i) & 0xFFFFFFFFu, 4, rd(x, (from + i) & 0xFFFFFFFFu, 4));
            aset(x, ry, c->a[ry] + 16);
            if (rx != ry) aset(x, rx, c->a[rx] + 16);
            return;
        }
        if (op & 0x20) unimpl(x);
        uint64_t abs = fetch32(x) & ~UINT64_C(15), an = c->a[ry] & ~UINT64_C(15);
        /* mode 0: (Ay)+,abs; 1: abs,(Ay)+; 2: (Ay),abs; 3: abs,(Ay) */
        from = (mode & 1) ? abs : an;
        to = (mode & 1) ? an : abs;
        for (unsigned i = 0; i < 16; i += 4) wr(x, (to + i) & 0xFFFFFFFFu, 4, rd(x, (from + i) & 0xFFFFFFFFu, 4));
        if (mode < 2) aset(x, ry, c->a[ry] + 16);
        return;
    }
    if ((!c->m64 && !c->fpu68881) || ((op >> 9) & 7) != 1) unimpl(x);
    if (!c->m64) { op_fpu881(x); return; }
    if (type == 2 || type == 3) {                       /* FBcc.W, FBcc.L */
        uint64_t base = c->pc;
        int64_t disp = type == 2 ? (int16_t)fetch16(x) : (int32_t)fetch32(x);
        if (op & 0x20) unimpl(x);
        if (fp_cond(c, op & 0x1F)) c->pc = (base + (uint64_t)disp) & amask(x);
        return;
    }
    if (type == 1) {                                     /* FScc */
        unsigned cc = fetch16(x);
        if (mode == 1 || cc & 0xFFE0) unimpl(x);
        need_data_alterable(x, mode, reg);
        loc l = ea(x, mode, reg, 1);
        st(x, &l, 1, fp_cond(c, cc & 0x1F) ? 0xFF : 0);
        return;
    }
    if (type != 0) unimpl(x);                            /* FSAVE, FRESTORE, FDBcc, FTRAPcc: none */
    unsigned w2 = fetch16(x), kind = w2 >> 13;
    if (kind == 4 || kind == 5) {                        /* FMOVE(M) of FPCR, FPSR, FPIAR: 10 dr reglist */
        unsigned list = (w2 >> 10) & 7, to_mem = kind == 5;
        if (!list || (w2 & 0x3FF)) unimpl(x);
        uint32_t *regs[3] = { &c->fpcr, &c->fpsr, &c->fpiar };   /* bits 12, 11, 10 */
        unsigned count = __builtin_popcount(list);
        if (count > 1 && mode < 2) unimpl(x);
        if (mode == 1 && !(list == 1)) unimpl(x);         /* only FPIAR to and from An */
        if (mode == 4) {                                  /* -(An): the whole block, lowest register first */
            unsigned r = regB(x, reg);
            aset(x, r, c->a[r] - 4 * count);
            uint64_t a = c->a[r];
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) {
                if (to_mem) wr(x, a, 4, *regs[i]); else *regs[i] = (uint32_t)rd(x, a, 4);
                a += 4;
            }
        } else if (count == 1 || mode == 7 && reg == 4) {    /* one register, or #imm for several */
            if (to_mem) { if (mode == 7 && reg == 4) unimpl(x); need_data_alterable(x, mode == 1 ? 0 : mode, reg); }
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) {
                loc l = ea(x, mode, reg, 4);
                if (to_mem) st(x, &l, 4, *regs[i]); else *regs[i] = (uint32_t)ld(x, &l, 4);
            }
        } else {                                          /* several: one address, the registers in a row */
            if (to_mem) need_alterable_mem(x, mode, reg);
            unsigned r = regB(x, reg);
            uint64_t a;
            if (mode == 3) a = c->a[r];
            else { loc l = ea(x, mode, reg, 4); a = l.addr; }
            for (unsigned i = 0; i < 3; i++) if (list & (4 >> i)) {
                if (to_mem) wr(x, a, 4, *regs[i]); else *regs[i] = (uint32_t)rd(x, a, 4);
                a += 4;
            }
            if (mode == 3) aset(x, r, a);
        }
        c->fpcr &= 0xFFFFu;
        return;
    }
    if (kind == 6 || kind == 7) {                        /* FMOVEM FPn: 11 dr mode(2) 000 reglist */
        unsigned to_mem = kind == 7, lmode = (w2 >> 11) & 3, list = w2 & 0xFF;
        if (lmode & 1) unimpl(x);                        /* dynamic lists: none */
        if (w2 & 0x0700) unimpl(x);
        if (lmode == 0) {                                /* predecrement: bit 0 is FP0 ... bit 7 FP7, stores only */
            if (!to_mem || mode != 4) unimpl(x);
            unsigned r = regB(x, reg);
            uint64_t a = c->a[r];
            for (int i = 7; i >= 0; i--) if (list & (1u << i)) { a -= 8; wr(x, a, 8, d2u(c->fp[i])); }
            aset(x, r, a);
            return;
        }
        /* postincrement and control modes: bit 7 is FP0 ... bit 0 FP7 */
        if (mode == 0 || mode == 1 || mode == 4 || (mode == 3 && to_mem) || (mode == 7 && reg == 4)) unimpl(x);
        if (to_mem) need_alterable_mem(x, mode, reg);
        uint64_t a;
        unsigned r = regB(x, reg);
        if (mode == 3) a = c->a[r];
        else { loc l = ea(x, mode, reg, 8); a = l.addr; }
        for (unsigned i = 0; i < 8; i++) if (list & (0x80u >> i)) {
            if (to_mem) wr(x, a, 8, d2u(c->fp[i])); else c->fp[i] = u2d(rd(x, a, 8));
            a += 8;
        }
        if (mode == 3) aset(x, r, a);
        return;
    }
    /* FPIAR: the address of the last arithmetic or FMOVE of data, as on the 68881 (not FMOVEM, not
     * the control registers, not FBcc and FScc) */
    c->fpiar = (uint32_t)x->start_pc;
    if (kind == 3) {                                     /* FMOVE FPn,<ea>: 011 format src 0000000 */
        unsigned fmt = (w2 >> 10) & 7, src = (w2 >> 7) & 7;
        if (w2 & 0x7F) unimpl(x);
        fp_store(x, mode, reg, fmt, c->fp[src]);
        return;
    }
    if (kind != 0 && kind != 2) unimpl(x);               /* 0 R/M=0: FPn source; 2: <ea> source */
    unsigned dst = (w2 >> 7) & 7, opmode = w2 & 0x7F;
    if (kind == 0 && (mode | reg)) unimpl(x);            /* register to register: the <ea> field is 0 */
    /* an unknown opmode faults before the operand is read */
    if (!qec64_fp_opmode_ok(opmode)) unimpl(x);
    double s = kind == 0 ? c->fp[(w2 >> 10) & 7] : fp_load(x, mode, reg, (w2 >> 10) & 7);
    (void)qec64_fp_op(c, opmode, dst, s);
}
static void execute(ctx *x)
{
    qec64_cpu *c = x->c;
    x->pfx = 0;
    x->start_pc = c->pc;
    x->op = fetch16(x);
    if (x->op == 0xAFF0 && c->m64) return;                  /* gate point: nothing here (the JIT's dispatcher looks) */
    if ((x->op & 0xFF00) == 0xAF00 && c->m64) {             /* host floating point, qrx_ec64_hostfp.h */
        if (!qec64_hostfp(&c->d[0], c->d[1], x->op & 0xFF)) unimpl(x);
        return;
    }
    if ((x->op >> 12) == 0xA) {
        if (!c->m64 || (x->op & 0xFE0)) unimpl(x);
        x->pfx = x->op & 0x1F;
        x->op = fetch16(x);
        if ((x->op >> 12) == 0xA) unimpl(x);
    }
    if ((x->pfx & PFX_N) && ((x->op >> 12) < 1 || (x->op >> 12) > 3)) unimpl(x);
    switch (x->op >> 12) {
    case 0: op_immediate(x); break;
    case 1: case 2: case 3: op_move(x); break;
    case 4: op_line4(x); break;
    case 5: op_line5(x); break;
    case 6: op_branch(x); break;
    case 7: {
        if (x->op & 0x100) unimpl(x);
        uint64_t v = (uint64_t)(int64_t)(int8_t)x->op;
        unsigned r = regR(x, (x->op >> 9) & 7);
        /* Sign extends to the register's width. */
        if (c->m64) c->d[r] = v; else dset(x, r, 4, v);
        logic_flags(c, v, 4);
        break;
    }
    case 8: case 9: case 11: case 12: case 13: op_alu(x); break;
    case 14: op_shift(x); break;
    case 15: op_fpu(x); break;
    default: unimpl(x);
    }
}
void qec64_init(qec64_cpu *c, uint8_t *ram, uint64_t ram_size, uint32_t core_id)
{
    memset(c, 0, sizeof *c);
    c->ram = ram; c->ram_size = ram_size; c->core_id = core_id;
    c->supervisor = true;
    c->ipl = 7;
}
/* Long mode frame, 16 bytes: SR, format and vector, 4 reserved, PC. Format 1 adds the fault address. */
static bool take_exception(ctx *x, unsigned vector, uint64_t frame_pc, bool has_addr, uint64_t addr)
{
    qec64_cpu *c = x->c;
    uint16_t sr = get_sr(c);
    if (!c->supervisor) set_sr(x, (uint16_t)(sr | 0x2000));
    uint64_t size = has_addr ? 24 : 16, sp = c->a[7] - size;
    uint64_t entry = c->vbr + vector * UINT64_C(8);
    if (sp >= c->ram_size || size > c->ram_size - sp || entry >= c->ram_size || c->ram_size - entry < 8 || (entry & 7)) {
        c->status = QEC64_DOUBLE_FAULT;
        c->fault_pc = frame_pc;
        c->fault_addr = sp;
        return false;
    }
    c->a[7] = sp;
    /* These cannot fault after the check above. */
    wr(x, sp, 2, sr);
    wr(x, sp + 2, 2, (uint64_t)((has_addr ? 0x1000u : 0) | (vector << 2)));
    wr(x, sp + 4, 4, 0);
    wr(x, sp + 8, 8, frame_pc);
    if (has_addr) wr(x, sp + 16, 8, addr);
    c->pc = rd(x, entry, 8);
    return true;
}
/* After a stop_with: turn it into an exception if the core has a vector table. */
static bool to_exception(ctx *x)
{
    qec64_cpu *c = x->c;
    if (!vectored(c)) return false;
    uint64_t pc_here = c->pc;
    enum qec64_status st = c->status;
    c->status = QEC64_RUNNING;
    switch (st) {
    case QEC64_BUS_FAULT:
        if (getenv("QRX_EC64_FAULTLOG")) {      /* the registers as the faulting instruction saw them */
            fprintf(stderr, "[EC64] bus fault at %016llx, pc %016llx, op %04x pfx %x\n",
                    (unsigned long long)c->fault_addr, (unsigned long long)x->start_pc, x->op, x->pfx);
            for (unsigned i = 0; i < 16; i++)
                fprintf(stderr, "  d%-2u %016llx  a%-2u %016llx\n", i, (unsigned long long)c->d[i], i, (unsigned long long)c->a[i]);
            for (unsigned i = 0; i < 8; i++) {      /* 32 bytes at each address register */
                uint64_t a = c->a[i];
                if (a + 32 > c->ram_size) continue;
                fprintf(stderr, "  (a%u)", i);
                for (unsigned k = 0; k < 4; k++) {
                    uint64_t v = 0;
                    for (unsigned b = 0; b < 8; b++) v = v << 8 | c->ram[a + 8 * k + b];
                    fprintf(stderr, " %016llx", (unsigned long long)v);
                }
                fputc('\n', stderr);
            }
            /* the code around the pc: 512 bytes before, 64 after (JIT code is gone at the end) */
            if (x->start_pc >= 512 && x->start_pc + 64 <= c->ram_size) {
                for (uint64_t a = x->start_pc - 512; a < x->start_pc + 64; a += 16) {
                    fprintf(stderr, "  code %016llx", (unsigned long long)a);
                    for (unsigned b = 0; b < 16; b += 2)
                        fprintf(stderr, " %02x%02x", c->ram[a + b], c->ram[a + b + 1]);
                    fputc('\n', stderr);
                }
            }
            /* the stack: return addresses among its words name the callers (qrxbt.py reads the
             * lines as "QRXBT stack" words) */
            for (unsigned k = 0; k < 96; k++) {
                uint64_t a = c->a[7] + 8 * k, v = 0;
                if (a + 8 > c->ram_size) break;
                for (unsigned b = 0; b < 8; b++) v = v << 8 | c->ram[a + b];
                fprintf(stderr, "QRXBT stack %016llx\n", (unsigned long long)v);
            }
        }
        return take_exception(x, 2, x->start_pc, true, c->fault_addr);
    case QEC64_UNIMPLEMENTED:
    case QEC64_PRIVILEGE:
    case QEC64_DIVIDE_ZERO:
    case QEC64_CHK:
        if (getenv("QRX_EC64_FAULTLOG") && !c->supervisor) {   /* a user program's illegal instruction */
            fprintf(stderr, "[EC64] exception %d at pc %016llx, op %04x pfx %x, code", (int)st,
                    (unsigned long long)x->start_pc, x->op, x->pfx);
            for (uint64_t a = x->start_pc; a < x->start_pc + 16 && a + 2 <= c->ram_size; a += 2)
                fprintf(stderr, " %02x%02x", c->ram[a], c->ram[a + 1]);
            fputc('\n', stderr);
            /* the registers and the top of the stack: a jump to a bad address shows its caller there */
            for (unsigned i = 0; i < 16; i++)
                fprintf(stderr, "  d%-2u %016llx  a%-2u %016llx\n", i, (unsigned long long)c->d[i], i, (unsigned long long)c->a[i]);
            fprintf(stderr, "  stack");
            for (uint64_t a = c->a[7], n = 0; n < 16 && a + 8 <= c->ram_size; a += 8, n++) {
                uint64_t v = 0;
                for (int j = 0; j < 8; j++) v = v << 8 | c->ram[a + j];
                fprintf(stderr, " %016llx", (unsigned long long)v);
            }
            fputc('\n', stderr);
        }
        break;
    default: break;
    }
    switch (st) {
    case QEC64_UNIMPLEMENTED:
        return take_exception(x, (x->op >> 12) == 0xA ? 10 : (x->op >> 12) == 0xF ? 11 : 4, x->start_pc, false, 0);
    case QEC64_DIVIDE_ZERO: return take_exception(x, 5, pc_here, false, 0);
    case QEC64_CHK: return take_exception(x, 6, pc_here, false, 0);
    case QEC64_TRAPV: return take_exception(x, 7, pc_here, false, 0);
    case QEC64_PRIVILEGE: return take_exception(x, 8, x->start_pc, false, 0);
    case QEC64_TRAP: return take_exception(x, 32 + c->trap_number, pc_here, false, 0);
    default: c->status = st; return false;
    }
}
void qec64_raise(qec64_cpu *c, unsigned level)
{
    __atomic_fetch_or(&c->pending, UINT32_C(1) << level, __ATOMIC_SEQ_CST);
}
enum qec64_status qec64_run(qec64_cpu *c, uint64_t max)
{
    ctx x;
    x.c = c;
    x.op = 0; x.pfx = 0; x.start_pc = c->pc;
    c->status = QEC64_RUNNING;
    c->budget = max;
    if (_setjmp(x.out)) {   /* not setjmp: on macOS it saves the signal mask with a system call */
        c->instructions++;
        if (!to_exception(&x)) return c->status;
    }
    while (c->budget) {
        uint32_t p = __atomic_load_n(&c->pending, __ATOMIC_RELAXED);
        if (p && vectored(c)) {
            unsigned level = 31u - (unsigned)__builtin_clz(p);
            if (level > c->ipl || level == 7) {
                if (c->quiet && c->on_wake) c->on_wake(c);   /* before it touches memory */
                __atomic_fetch_and(&c->pending, ~(UINT32_C(1) << level), __ATOMIC_SEQ_CST);
                c->waiting = false;
                uint64_t pc = c->pc;
                x.start_pc = pc;
                if (!take_exception(&x, 24 + level, pc, false, 0)) return c->status;
                c->ipl = level;
            }
        }
        if (c->waiting) return QEC64_WAITING;
        c->budget--;
        execute(&x);
        c->instructions++;
    }
    return QEC64_RUNNING;
}
