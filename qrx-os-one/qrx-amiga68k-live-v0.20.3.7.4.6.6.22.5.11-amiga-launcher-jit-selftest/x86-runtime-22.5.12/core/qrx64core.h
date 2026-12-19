/* QRX OS One - qrx64core: portable x86-64 (long mode) user-mode interpreter.
 *
 * The 64-bit sibling of qrx86core, a separate translation unit so the IA-32 core
 * keeps its 32-bit fast paths on the 68k.  Shares the x87 unit (qrx86x87.h) and
 * the SIMD unit (qrx86simd.h, here with XMM0-15).  Guest memory is little-endian
 * bytes behind a three-level page table covering the 47-bit user address space.
 * Personalities plug in through hooks: syscall_hook (the SYSCALL instruction,
 * Linux x86-64 ABI) and int_hook (INT n). */
#ifndef QRX64CORE_H
#define QRX64CORE_H

#include "qrx86core.h"      /* flags, fault codes, x86page, page size */

enum { X64_RAX, X64_RCX, X64_RDX, X64_RBX, X64_RSP, X64_RBP, X64_RSI, X64_RDI,
       X64_R8, X64_R9, X64_R10, X64_R11, X64_R12, X64_R13, X64_R14, X64_R15 };

#define X64_VA_BITS 47
#define X64_L1 2048u        /* bits 46..36 */
#define X64_L2 4096u        /* bits 35..24 */
#define X64_L3 4096u        /* bits 23..12 */
#define X64_TLB 256u

typedef struct x64cpu x64cpu;
/* guest address space: shared by the threads of a process */
typedef struct x64mem {
    x86page **l1[X64_L1];       /* l1[a >> 36][(a >> 24) & 4095] -> 4096 pages */
    uint32_t serial;            /* bumped on every unmap/protect: other threads flush their TLBs */
    int refs;
    uint64_t id;                /* a unique number: the block cache tells address spaces apart by it */
} x64mem;
typedef int (*x64_hook_fn)(x64cpu *c);               /* SYSCALL: return 0 to fault */
typedef int (*x64_int_fn)(x64cpu *c, int vector);    /* INT n: return 0 to fault */

struct x64cpu {
    uint64_t r[16];
    uint64_t eip;               /* RIP (named as in qrx86core: the shared units use it) */
    uint32_t eflags;            /* authoritative except for X86_ARITH while lf_op != 0 */
    int lf_op, lf_sz;
    uint64_t lf_res, lf_a, lf_b, lf_cf;
    uint64_t fs_base, gs_base;
    uint16_t sreg[6];
    /* x87 (qrx86x87.h) */
    double st[8];
    int64_t st_int[8];
    double st_was[8];
    uint8_t st_exact[8];
    int top;
    uint16_t fsw, fcw, ftw;
    /* SIMD (qrx86simd.h) */
#if defined(__GNUC__)
    uint32_t xmm[16][4] __attribute__((aligned(16)));
#else
    uint32_t xmm[16][4];
#endif
    uint32_t mmx[8][2];
    uint32_t mxcsr;
    int simd_live, cpu_level;
    int yield_on_pause;         /* PAUSE ends the run (c->stop): a spin-wait lets other guest threads go first */
    uint64_t pauses;
    x64mem *mem;
    uint32_t mem_seen;
    uint64_t tlb_rtag[X64_TLB], tlb_wtag[X64_TLB];
    uint8_t *tlb_rptr[X64_TLB], *tlb_wptr[X64_TLB];
    uint64_t f_lo;              /* instruction fetch window, as in qrx86core */
    uint32_t f_lim;
    uint8_t *f_base;
    uint32_t left, lbase;
    uint64_t icount, budget;
    x64_hook_fn syscall_hook;
    x64_int_fn int_hook;
    uint64_t (*tsc_hook)(x64cpu *c);   /* RDTSC: NULL = instructions x 4 (per thread); qrx-win64: one clock for all threads */
    void *user;
    uint32_t map_serial;
    int stop, fault;
    uint64_t fault_eip, fault_addr;
    char fault_msg[96];
    int depth;
    uint64_t cur_eip;
    jmp_buf *jb;
    const void *blk_run;        /* the decoded block running now: a fault or hook in it gives back its unrun instructions */
    /* the AArch64 JIT (qrx64jit_a64.h): chaining allowed (0) or not; instructions to give back when the
     * helper it calls faults; the jump of the block exit just taken that may be linked */
    int jit_break;
    uint32_t jit_rcbad;         /* MXCSR does not round to nearest: translations with SSE arithmetic are not entered */
    int jit_nochain;
    uint32_t jit_refund;
    void *jit_link;
    void *jit_ibt;              /* its table of translations by rip, for returns and indirect jumps */
#if defined(__GNUC__)
    uint64_t jit_vq[2] __attribute__((aligned(16)));   /* a 16-byte operand on its way through the memory miss path */
#else
    uint64_t jit_vq[2];
#endif
};

void     x64_init(x64cpu *c);
void     x64_free(x64cpu *c);
/* fork: a private copy of an address space (refs = 1); NULL when out of memory */
x64mem  *x64_mem_clone(const x64mem *m);
void     x64_mem_release(x64mem *m);
/* a thread: c shares the address space of 'of' (call after x64_init(c)) */
void     x64_share_mem(x64cpu *c, x64cpu *of);
/* before a thread runs again: drop translations another thread made stale */
static inline void x64_sync_mem(x64cpu *c);
int      x64_map(x64cpu *c, uint64_t addr, uint64_t size, int writable);   /* zero-filled */
int      x64_is_mapped(x64cpu *c, uint64_t addr);
int      x64_range_has_mapped(x64cpu *c, uint64_t a, uint64_t end);
x86page *x64_page(x64cpu *c, uint64_t addr);            /* the page entry (NULL if unmapped): flags X86_PG_W */
void x64_blk_touch(x64cpu *c, uint64_t addr);   /* the emulator may write this page behind the core's back: drop its blocks */
/* MADV_DONTNEED: the private (not shared/host) pages of [addr, addr+size) read back as zero */
void     x64_zero_private(x64cpu *c, uint64_t addr, uint64_t size);
/* map [addr, addr+size) (page aligned) onto host memory: shared memory, never freed here */
int      x64_map_ext(x64cpu *c, uint64_t addr, uint64_t size, uint8_t *host, int writable);
int      x64_protect(x64cpu *c, uint64_t addr, uint64_t size, int writable);
void     x64_unmap(x64cpu *c, uint64_t addr, uint64_t size);
uint8_t *x64_host_ptr(x64cpu *c, uint64_t addr);
int      x64_write_mem(x64cpu *c, uint64_t addr, const void *src, uint64_t n);   /* 0 if not mapped writable */
int      x64_write_mem_force(x64cpu *c, uint64_t addr, const void *src, uint64_t n);  /* loaders: read-only pages too */
int      x64_read_mem(x64cpu *c, uint64_t addr, void *dst, uint64_t n);
uint64_t x64_rd64(x64cpu *c, uint64_t a);              /* no fault: 0 if unmapped */
uint32_t x64_rd32(x64cpu *c, uint64_t a);
int      x64_wr64(x64cpu *c, uint64_t a, uint64_t v);
int      x64_wr32(x64cpu *c, uint64_t a, uint32_t v);
uint32_t x64_get_flags(x64cpu *c);
void     x64_set_flags(x64cpu *c, uint32_t f);
int      x64_run(x64cpu *c, uint64_t stop_rip);         /* returns c->fault */
int      x64_step(x64cpu *c);
void     x64_describe_fault(x64cpu *c, char *buf, size_t n);
void     x64_tlb_flush(x64cpu *c);
/* FXSAVE/FXRSTOR image (512 bytes, x87 + MXCSR + XMM0-15) at a guest address: signal frames.
 * Return 0 when the memory is not mapped (writable). */
int      x64_save_fpu(x64cpu *c, uint64_t addr);
int      x64_load_fpu(x64cpu *c, uint64_t addr);
static inline void x64_sync_mem(x64cpu *c) { if (c->mem_seen != c->mem->serial) x64_tlb_flush(c); }
static inline uint64_t x64_icount(const x64cpu *c) { return c->icount + (uint32_t)(c->lbase - c->left); }

#endif
