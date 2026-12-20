/* QRX OS One - the IA-32 core with the ARMithlon host JIT (x86 -> AArch64), for qrx-win32 as a
 * host program (build-host.sh). The JIT was written for the door of the 68k guest
 * (full68k/qrx86_door.c); this file gives it what the door gives it:
 *
 *   host            the CPU it runs (here the program's x86cpu, set on entry)
 *   QRXFullCPU      the 68k machine whose RAM writes it watches; here there is none (no RAM,
 *                   empty write gates), guest memory is reached through the core's page tables
 *   door_thunk_bound  API thunks the door serves natively; here every thunk runs through the
 *                   interpreter, as qrx-win32's HLE hook
 *
 * and it runs xj_run in slices of X86_YIELD_INTERVAL instructions, so that the other guest
 * threads (timer callbacks, CreateThread) get the CPU as with the interpreter. On other hosts
 * this is the plain core. QRX86_NOJIT=1 turns the JIT off. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1                /* dladdr in the JIT profiler */
#endif
#if (defined(__aarch64__) || defined(__arm64__)) && defined(QRX86_HOST_JIT)
#define QRX86_HOST_MAP_HOOK 1        /* x86_map/_map_ext/_protect/_unmap report to x86_host_map_changed below */
#endif
#include "qrx86core.c"

#if (defined(__aarch64__) || defined(__arm64__)) && defined(QRX86_HOST_JIT)   /* build-host.sh sets it for every file: it changes x86cpu */
#include <stdbool.h>
typedef struct QRXFullCPU {
    uint8_t *wpage, *rpage;          /* the 68k JIT's write and read gates: unused */
    uint8_t *ram_owned;
    struct { struct { uint64_t size; } ram; } vm;
} QRXFullCPU;
#define QRX_WPAGE_SHIFT 10
void (*qrx_x86code_notify)(QRXFullCPU *, uint32_t addr, uint32_t len);
void (*qrx_x86code_regate)(QRXFullCPU *);
static x86cpu *sa_cpu;
#define host (*sa_cpu)
static bool door_thunk_bound(uint32_t index) { (void)index; return false; }
#include "qrx86_hostjit.c"

#ifdef QRX86_HOST_JIT_ACTIVE
static void xj_notify_all(QRXFullCPU *c, uint32_t addr, uint32_t len) { xj_ram_written(c, addr, len); }
static void xj_regate_all(QRXFullCPU *c) { xj_regate(c); }

/* The JIT's flat page tables are filled when it starts. Behind the door the shadow page table keeps
 * them current; here the core reports every mapping change. Without this, memory mapped later
 * (VirtualAlloc, heap growth, frame buffers) never reached the tables and every access to it ran in
 * the interpreter, and an unmapped page kept its stale entry. Pages with translated code keep their
 * mark (x86_map and x86_protect reset the flags); unmapped ones lose their blocks. */
static void x86_host_map_changed(x86cpu *c, uint32_t addr, uint64_t end)
{
    if (!sa_cpu || !xj.on) return;
    c = sa_cpu;                      /* the JIT's CPU; thread clones share its page tables */
    for (uint64_t a = addr & ~X86_PAGE_MASK; a < end && a <= 0xFFFFF000u; a += X86_PAGE_SIZE) {
        uint32_t vpage = (uint32_t)(a >> 12);
        x86page *t = c->dir[vpage >> 10], *p = t ? &t[vpage & 1023u] : NULL;
        if (xj.page_blocks[vpage]) {
            if (p && p->mem) p->flags |= X86_PG_CODE;
            else { xj_kill_page(vpage); continue; }
        }
        xj_table_page(vpage, p);
    }
}

static uint8_t sa_gate[16];
static QRXFullCPU sa_machine = { sa_gate, sa_gate, NULL, { { 0 } } };

/* Folds the instructions run so far into icount and loads a slice of at most
 * X86_YIELD_INTERVAL until the budget: left and lbase always change together, so that
 * x86_icount (the virtual clock) never jumps, also around nested runs (x86_call from an API). */
static uint32_t sa_slice(x86cpu *c)
{
    uint64_t n;
    c->icount = x86_icount(c);
    if (!c->budget) n = X86_YIELD_INTERVAL;
    else if (c->icount >= c->budget) n = 0;
    else { n = c->budget - c->icount; if (n > X86_YIELD_INTERVAL) n = X86_YIELD_INTERVAL; }  /* xj_run reads left as signed */
    c->left = c->lbase = (uint32_t)n;
    return (uint32_t)n;
}
static int sa_run(x86cpu *c, uint32_t stop_eip)
{
    uint32_t *site = c->xj_site;
    int abort_flag = c->xj_abort, f = X86_OK;
    /* Translated code wants flat data segments and a stop address outside it (x86_call's) */
    if (stop_eip < 0xFFFFFF00u || c->sbase[X86_DS] || c->sbase[X86_ES] || c->sbase[X86_SS]) return run_loop(c, stop_eip, 0);
    if (sa_cpu && sa_cpu != c) return run_loop(c, stop_eip, 0);    /* one CPU per process */
    sa_cpu = c;
    if (!xj_init(&sa_machine)) return run_loop(c, stop_eip, 0);
    if (c->fault || c->stop) return c->fault;
    while (c->eip != stop_eip) {
        if (!sa_slice(c)) { c->fault = X86_FAULT_BUDGET; c->fault_eip = c->eip; f = c->fault; break; }
        f = xj_run(c, stop_eip);
        if (f == X86_FAULT_BUDGET && !c->left) {      /* the slice is used up: let the other threads run */
            c->fault = X86_OK;
            f = X86_OK;
            if (c->yield_hook) c->yield_hook(c);
            if (c->fault || c->stop) { f = c->fault; break; }
            continue;
        }
        break;
    }
    sa_slice(c);
    c->xj_site = site;                /* a nested run (x86_call from an API) must not link the outer block */
    c->xj_abort = abort_flag;
    return f ? f : c->fault;
}
__attribute__((constructor)) static void sa_install(void)
{
    const char *e = getenv("QRX86_NOJIT");
    if (!e || !*e || *e == '0') { x86_host_runner = sa_run; if (getenv("QRX86_JIT_STATS")) atexit(xj_report); }
}
#endif
#endif
