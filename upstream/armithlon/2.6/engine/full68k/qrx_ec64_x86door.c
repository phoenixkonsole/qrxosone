/* QRX OS One 64: x86 code of Windows programs runs on the host (board service 17).
 *
 * qrx-win32 on the 68100EC64 interprets x86 in m68k64 code, which the EC64 itself interprets or
 * translates: two layers. The 32-bit QRX OS One hands its x86 code to the Mac through the ARMithlon
 * door (qrx86_door.c); this is the same for the EC64 board. The guest (qrx86core.c, __m68k64__)
 * sends its x86 registers in a request block, the host runs the program directly in guest RAM
 * until it reaches something only the guest can do (an API thunk, INT n, a fault, the budget),
 * then the guest takes that one step itself. On AArch64 hosts (the Mac, the Raspberry Pi) the x86
 * code is translated by the door's JIT (qrx86_hostjit.c); elsewhere the host's own interpreter
 * runs it, which is the same C code as the guest's, but native.
 *
 * Differences to the 32-bit door:
 *  - guest pointers are 64-bit: the page directory address comes in two words, the guest's
 *    x86page is 16 bytes (pointer, flags); the guest says the sizes in the request;
 *  - code written by the guest (m68k64 stores into x86 code pages) is found through the EC64's own
 *    code map: pages with translated x86 code are marked there like the EC64 JIT's own, and the
 *    granules written since the last request are read from code_gen's ring before each run;
 *  - the host's graphics APIs (Direct3D 2-9, OpenGL, Glide: qrx_hostapi*.c) bind to thunks as in the
 *    32-bit door (operation 3) and then run here, drawn by the host GPU (qrx_hostgpu: Metal, on
 *    Linux and the Raspberry Pi EGL/Mesa); sound, network and MIDI stay with qrx-win32 itself.
 *
 * Request block (big-endian words, QRX_X86_* offsets in qrx_ec64_x86door.h); [0] service 17,
 * [3] operation: 1 run, 2 a new program (forget what is known about its page directory),
 * 3 look up or bind a host API function.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   /* dladdr on Linux (the JIT's profiler) */
#endif
/* Before any header: x86cpu has the JIT's fields only in the host build of the interpreter. */
#define QRX86_HOST_JIT 1
#include "qrx68100ec64.h"
#include "qrx_ec64_board.h"
#include "qrx_ec64_x86door.h"
#include "qrx_gl68k.h"
#include "qrx_hostgpu.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qrx_hostapi.h"       /* the graphics APIs; it brings the 32-bit machine's header */
/* What qrx86_hostjit.c needs of the 32-bit machine (QRXFullCPU there), here the EC64's RAM. wpage
 * is the 32-bit 68k JIT's write gate; the EC64 has its code map instead (xj_gate_extra). */
#undef QRX_WPAGE_SHIFT
#define QRX_WPAGE_SHIFT 12u
#define QRXFullCPU QRXEc64View
#define qrx_x86code_notify ec64_x86code_notify
#define qrx_x86code_regate ec64_x86code_regate
typedef struct QRXEc64View {
    uint8_t *ram_owned;
    struct { struct { uint64_t size; } ram; } vm;
    uint8_t *wpage, *rpage;
} QRXEc64View;
static void (*qrx_x86code_notify)(QRXFullCPU *, uint32_t addr, uint32_t len);
static void (*qrx_x86code_regate)(QRXFullCPU *);

#include "qrx86core.c"
static x86cpu host;
static uint32_t shadow_serial;
static uint64_t shadow_dir;
static bool shadow_valid;
#include "qrx86_hostjit.c"
#ifndef QRX86_HOST_JIT_ACTIVE
static void x86_host_code_write(x86cpu *c, uint32_t a) { (void)c; (void)a; }
#endif

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void wr32(uint8_t *p, uint32_t x) { uint32_t v = __builtin_bswap32(x); memcpy(p, &v, 4); }
static inline uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }
static inline double rd_double(const uint8_t *p) { uint64_t v = rd64(p); double d; memcpy(&d, &v, 8); return d; }
static inline void wr_double(uint8_t *p, double d) { uint64_t v; memcpy(&v, &d, 8); v = __builtin_bswap64(v); memcpy(p, &v, 8); }

static pthread_mutex_t door_lock = PTHREAD_MUTEX_INITIALIZER;
static QRXFullCPU view;                 /* the EC64's RAM as the JIT sees it */
static uint8_t *code_map;               /* the EC64 JIT's, NULL without it */
static uint32_t *code_gen;
static uint64_t gen_ticket, gen_ringgens;
static uint32_t gen_seen;
static uint64_t door_calls, door_x86, jit_runs;

/* ---- the guest's page tables: 1024 pointers, each to 1024 entries of pg_size bytes */
static void shadow_rebuild(uint64_t dir, unsigned pg_size, unsigned pg_flags)
{
    const uint8_t *ram = view.ram_owned;
    uint64_t size = view.vm.ram.size;
    for (unsigned i = 0; i < 1024; i++) {
        uint64_t gt = rd64(ram + dir + i * 8u);
        x86page *t = host.dir[i];
        if (!gt || gt >= size || size - gt < 1024u * (uint64_t)pg_size) {
            if (t) {
#ifdef QRX86_HOST_JIT_ACTIVE
                for (unsigned j = 0; j < 1024; j++) {
                    if (t[j].flags & X86_PG_CODE) xj_kill_page((i << 10) | j);
                    t[j].mem = NULL; t[j].flags = 0;
                    xj_table_page((i << 10) | j, &t[j]);
                }
#endif
                free(t); host.dir[i] = NULL;
            }
            continue;
        }
        if (!t) { t = calloc(1024, sizeof(x86page)); host.dir[i] = t; if (!t) continue; }
        for (unsigned j = 0; j < 1024; j++) {
            const uint8_t *e = ram + gt + (uint64_t)j * pg_size;
            uint64_t mem = rd64(e);
            uint32_t flags = rd32(e + pg_flags);
            uint8_t *host_mem = (mem && mem < size && size - mem >= X86_PAGE_SIZE) ? (uint8_t *)ram + mem : NULL;
#ifdef QRX86_HOST_JIT_ACTIVE
            if ((t[j].flags & X86_PG_CODE) && t[j].mem != host_mem) xj_kill_page((i << 10) | j);
            flags |= t[j].flags & X86_PG_CODE;
#endif
            t[j].flags = flags;
            t[j].mem = host_mem;
#ifdef QRX86_HOST_JIT_ACTIVE
            xj_table_page((i << 10) | j, &t[j]);
#endif
        }
    }
    tlb_flush(&host);
    shadow_dir = dir;
    shadow_valid = true;
}

/* ---- one slot per program (page directory), as in qrx86_door.c: two Windows programs at the
 * same addresses keep their own page shadows and translations */
#define SLOTS 8u
#define THUNKS 4096u
/* host API functions bound to a program's thunk numbers (operation 3) */
static const QRXHostApi *slot_api[SLOTS][THUNKS];
static x86page *slot_dir[SLOTS][1024];
static uint64_t slot_owner[SLOTS], slot_shadow_dir[SLOTS];
static uint32_t slot_serial[SLOTS];
static bool slot_valid[SLOTS];
static unsigned cur_slot;
static void slot_switch(unsigned k)
{
    if (k == cur_slot) return;
    memcpy(slot_dir[cur_slot], host.dir, sizeof host.dir);
    slot_serial[cur_slot] = shadow_serial; slot_shadow_dir[cur_slot] = shadow_dir; slot_valid[cur_slot] = shadow_valid;
    memcpy(host.dir, slot_dir[k], sizeof host.dir);
    shadow_serial = slot_serial[k]; shadow_dir = slot_shadow_dir[k]; shadow_valid = slot_valid[k];
#ifdef QRX86_HOST_JIT_ACTIVE
    xjp = &xj_ctx[k];
#endif
    cur_slot = k;
    tlb_flush(&host);
}
static void slot_clear(void)
{
#ifdef QRX86_HOST_JIT_ACTIVE
    if (xj.on) xj_flush_all();
#endif
    for (unsigned i = 0; i < 1024; i++) {
        x86page *t = host.dir[i];
        if (!t) continue;
#ifdef QRX86_HOST_JIT_ACTIVE
        for (unsigned j = 0; j < 1024; j++) { t[j].mem = NULL; t[j].flags = 0; xj_table_page((i << 10) | j, &t[j]); }
#endif
        free(t); host.dir[i] = NULL;
    }
    shadow_valid = false;
    tlb_flush(&host);
}
static void slot_select(uint64_t dir, bool fresh)
{
    static unsigned victim;
    int free_k = -1;
    for (unsigned k = 0; k < SLOTS; k++) {
        if (slot_owner[k] == dir) {
            slot_switch(k);
            if (fresh) { slot_clear(); memset(slot_api[k], 0, sizeof slot_api[k]); }
            return;
        }
        if (!slot_owner[k] && free_k < 0) free_k = (int)k;
    }
    if (free_k < 0) { do { free_k = (int)victim; victim = (victim + 1u) % SLOTS; } while ((unsigned)free_k == cur_slot && SLOTS > 1); }
    slot_switch((unsigned)free_k);
    slot_clear();
    memset(slot_api[free_k], 0, sizeof slot_api[free_k]);
    slot_owner[free_k] = dir;
}
static const QRXHostApi *bound(uint32_t index)
{
    const QRXHostApi *f = index < THUNKS ? slot_api[cur_slot][index] : NULL;
    if (!f && index < THUNKS) f = qrx_d3d_thunks[index];
    return f;
}

#ifdef QRX86_HOST_JIT_ACTIVE
_Static_assert(SLOTS <= XJ_CTX, "one JIT per slot");
/* A guest write reached RAM with translated x86 code: every slot's JIT that has code there. */
static void xj_notify_all(QRXFullCPU *c, uint32_t addr, uint32_t len) { (void)c; (void)addr; (void)len; }
static void xj_regate_all(QRXFullCPU *c) { (void)c; }
static bool door_thunk_bound(uint32_t index) { return bound(index) != NULL; }
static void ram_written_all(uint64_t addr, uint64_t len)
{
    unsigned home = cur_slot;
    for (unsigned k = 0; k < SLOTS; k++) {
        if (!xj_ctx[k].on) continue;
        slot_switch(k);
        for (uint64_t a = addr; a < addr + len; a = (a | 0xFFFu) + 1u) {
            uint64_t rp = a >> 12;
            if ((rp << 12) >= view.vm.ram.size) break;
            if (xj.ram_virt[rp]) xj_kill_page(xj.ram_virt[rp] - 1u);
        }
    }
    slot_switch(home);
}
static void flush_all_slots(void)
{
    unsigned home = cur_slot;
    for (unsigned k = 0; k < SLOTS; k++) if (xj_ctx[k].on) { slot_switch(k); xj_flush_all(); }
    slot_switch(home);
}
/* A RAM page now holds translated x86 code: guest writes to it go into the EC64's ring. */
static void gate_code_page(uint32_t rampage)
{
    if (!code_map) return;
    uint64_t g0 = (uint64_t)rampage << (12 - QEC64_CODE_SHIFT);
    for (uint64_t g = g0; g < g0 + (1u << (12 - QEC64_CODE_SHIFT)); g++) __atomic_store_n(&code_map[g], 1, __ATOMIC_RELAXED);
}
/* The granules the guest wrote since the last run (as jit_catch_up in qrx68100ec64_jit.c) */
static void catch_up(void)
{
    uint32_t g = __atomic_load_n(code_gen, __ATOMIC_ACQUIRE);
    if (g == gen_seen) return;
    uint64_t rg = __atomic_load_n((uint64_t *)(void *)(code_gen + QEC64_GEN_RINGGENS), __ATOMIC_ACQUIRE);
    uint64_t head = __atomic_load_n((uint64_t *)(void *)(code_gen + QEC64_GEN_HEAD), __ATOMIC_ACQUIRE);
    const uint64_t *ring = (const uint64_t *)(const void *)(code_gen + QEC64_GEN_RING);
    bool all = (uint32_t)(g - gen_seen) > rg - gen_ringgens || head - gen_ticket > QEC64_GEN_RING_N;
    for (uint64_t t = gen_ticket; !all && t < head; t++) {
        uint64_t e = __atomic_load_n(&ring[t & (QEC64_GEN_RING_N - 1)], __ATOMIC_ACQUIRE);
        if ((uint32_t)(e >> 32) != (uint32_t)(t + 1)) { all = true; break; }
        ram_written_all((uint64_t)(uint32_t)e << QEC64_CODE_SHIFT, 1u << QEC64_CODE_SHIFT);
    }
    gen_ticket = head; gen_ringgens = rg; gen_seen = g;
    if (all) flush_all_slots();
}
#endif

static void init_once(qec64_cpu *c)
{
    static bool done;
    if (done) return;
    done = true;
    x86_init(&host);
    view.ram_owned = c->ram;
    view.vm.ram.size = c->ram_size;
#ifdef QRX86_HOST_JIT_ACTIVE
    code_map = c->code_map;
    code_gen = c->code_gen;
    if (code_map && code_gen) {
        /* the write gate the JIT wants to see; the real one is the code map (gate_code_page) */
        view.wpage = calloc((size_t)(c->ram_size >> 12) + 2u, 1);
        view.rpage = view.wpage;
        xj_gate_extra = gate_code_page;
        gen_seen = __atomic_load_n(code_gen, __ATOMIC_ACQUIRE);
        gen_ticket = __atomic_load_n((uint64_t *)(void *)(code_gen + QEC64_GEN_HEAD), __ATOMIC_ACQUIRE);
        gen_ringgens = __atomic_load_n((uint64_t *)(void *)(code_gen + QEC64_GEN_RINGGENS), __ATOMIC_ACQUIRE);
    }
#endif
}

/* A thunk: a bound host API function runs here (stdcall, or cdecl with nargs 0); anything else
 * stops the run with eip on the thunk, and the guest calls its own implementation. */
static int door_hle_hook(x86cpu *h, uint32_t index)
{
    const QRXHostApi *f = bound(index);
    if (!f) { h->stop = 1; return 1; }
    uint32_t sp = h->r[X86_ESP], a[16];
    uint32_t ret = x86_rd32(h, sp);
    for (unsigned i = 0; i < 16; i++) a[i] = x86_rd32(h, sp + 4u + i * 4u);
    uint32_t result = qrx_hostapi_call(f, h, a);
    {
        extern uint32_t qrx_d3d_unimpl(x86cpu *, const uint32_t *);
        static int log_on = -1;
        if (log_on < 0) log_on = getenv("QRX_D3D_LOG") != NULL;
        if (log_on && f->fn == qrx_d3d_unimpl) fprintf(stderr, "[D3D] %s is not implemented\n", f->name ? f->name : "?");
        else if (log_on && (result >> 28) == 8u) fprintf(stderr, "[D3D] %s failed: %08x\n", f->name ? f->name : "?", (unsigned)result);
    }
    {   /* QRX_API_TRACE=prefix: the host API calls whose names start with it, as in qrx-win32's host build */
        static const char *pre = (const char *)1;
        if (pre == (const char *)1) pre = getenv("QRX_API_TRACE");
        if (pre && f->name && !strncmp(f->name, pre, strlen(pre)))
            fprintf(stderr, "host %s(%08x, %08x, %08x, %08x, %08x, %08x) = %08x\n", f->name, a[0], a[1], a[2], a[3], a[4], a[5], (unsigned)result);
    }
    /* needs guest memory: eip stays on the thunk, the guest allocates and runs us again */
    if (qrx_hostapi_alloc_request) { h->stop = 1; return 1; }
    h->r[X86_EAX] = result;
    h->r[X86_ESP] = sp + 4u + (f->nargs > 0 ? (uint32_t)f->nargs * 4u : 0u);
    h->eip = ret;
    return 1;
}
static int door_int_hook(x86cpu *h, int vector) { (void)vector; h->eip = h->cur_eip; h->stop = 1; return 1; }

bool qrx_ec64_x86door_available(void)
{
    const char *e = getenv("QRX_EC64_X86DOOR");
    return !(e && !strcmp(e, "0"));
}
/* The graphics APIs: the door, and a host GPU (the GL door's check: CGL on the Mac, EGL on Linux) */
bool qrx_ec64_x86door_api_available(void)
{
    const char *e = getenv("QRX_EC64_HOSTAPI");
    if (!qrx_ec64_x86door_available() || (e && !strcmp(e, "0"))) return false;
    return qrx_gl68k_available() != 0;
}
/* operation 3: [API_OP] 0 asks whether the host has the function, 1 binds it to thunk [API_IDX] */
static void api_service(uint8_t *q)
{
    char name[64];
    memcpy(name, q + QRX_X86_API_NAME, 63); name[63] = 0;
    uint32_t op = rd32(q + QRX_X86_API_OP), idx = rd32(q + QRX_X86_API_IDX);
    const QRXHostApi *f = qrx_ec64_x86door_api_available() ? qrx_hostapi_find(name) : NULL;
    qrx_hostapi_context(NULL, &host, rd32(q + QRX_X86_API_SCRATCH));
    if (f && op == 1 && idx < THUNKS) slot_api[cur_slot][idx] = f;
    wr32(q + QRX_X86_API_RESULT, f ? 1u : 0u);
}

void qrx_ec64_x86door_call(qec64_cpu *c, uint8_t *q)
{
    pthread_mutex_lock(&door_lock);
    init_once(c);
    uint32_t op = rd32(q + QRX_X86_OP);
    uint64_t dir = (uint64_t)rd32(q + QRX_X86_DIR) << 32 | rd32(q + QRX_X86_DIR + 4);
    unsigned pg_size = rd32(q + QRX_X86_PGSIZE), pg_flags = rd32(q + QRX_X86_PGFLAGS);
    wr32(q + QRX_X86_STATUS, 0xFFFFFFFFu);
    if (dir >= c->ram_size || c->ram_size - dir < 1024u * 8u || pg_size < 8 || pg_size > 64 || pg_flags + 4 > pg_size) {
        pthread_mutex_unlock(&door_lock);
        return;
    }
    if (op == QRX_X86_OP_NEW) {
        slot_select(dir, true);
        qrx_d3d_new_process();               /* Direct3D 8/9 vtables are written again into this program */
        wr32(q + QRX_X86_STATUS, 0);
        pthread_mutex_unlock(&door_lock);
        return;
    }
    if (op == QRX_X86_OP_API) {
        slot_select(dir, false);
        api_service(q);
        wr32(q + QRX_X86_STATUS, 0);
        qrx_hg_release();
        pthread_mutex_unlock(&door_lock);
        return;
    }
    if (op != QRX_X86_OP_RUN) { pthread_mutex_unlock(&door_lock); return; }
    uint32_t serial = rd32(q + QRX_X86_SERIAL);
    slot_select(dir, false);
#ifdef QRX86_HOST_JIT_ACTIVE
    if (code_map) catch_up();
#endif
    if (!shadow_valid || dir != shadow_dir || serial != shadow_serial) {
        shadow_serial = serial;
        shadow_rebuild(dir, pg_size, pg_flags);
    }
    for (unsigned i = 0; i < 8; i++) { host.r[i] = rd32(q + QRX_X86_R + i * 4u); host.st[i] = rd_double(q + QRX_X86_ST + i * 8u); }
    host.eip = rd32(q + QRX_X86_EIP);
    x86_set_flags(&host, rd32(q + QRX_X86_EFLAGS));
    for (unsigned i = 0; i < 6; i++) { host.sreg[i] = (uint16_t)rd32(q + QRX_X86_SREG + i * 4u); host.sbase[i] = rd32(q + QRX_X86_SBASE + i * 4u); }
    for (unsigned i = 0; i < 3; i++) {
        host.tls[i].base = rd32(q + QRX_X86_TLS + i * 12u); host.tls[i].limit = rd32(q + QRX_X86_TLS + i * 12u + 4u);
        host.tls[i].used = (int)rd32(q + QRX_X86_TLS + i * 12u + 8u);
    }
    host.top = (int)rd32(q + QRX_X86_TOP); host.fsw = (uint16_t)rd32(q + QRX_X86_FSW);
    host.fcw = (uint16_t)rd32(q + QRX_X86_FCW); host.ftw = (uint16_t)rd32(q + QRX_X86_FTW);
    host.hle_base = rd32(q + QRX_X86_HLE_BASE); host.hle_count = rd32(q + QRX_X86_HLE_COUNT);
    if (rd32(q + QRX_X86_SIMD_LIVE)) {
        host.mxcsr = rd32(q + QRX_X86_MXCSR);
        for (unsigned i = 0; i < 32; i++) host.xmm[i >> 2][i & 3] = rd32(q + QRX_X86_XMM + i * 4u);
        for (unsigned i = 0; i < 16; i++) host.mmx[i >> 1][i & 1] = rd32(q + QRX_X86_MMX + i * 4u);
        host.simd_live = 1;
    } else if (host.simd_live) {
        memset(host.xmm, 0, sizeof host.xmm); memset(host.mmx, 0, sizeof host.mmx);
        host.mxcsr = 0x1F80u; host.simd_live = 0;
    }
    host.hle_hook = door_hle_hook; host.int_hook = door_int_hook;
    if (rd32(q + QRX_X86_ALLOC_DONE)) qrx_hostapi_alloc_result(rd32(q + QRX_X86_ALLOC_ADDR), rd32(q + QRX_X86_ALLOC_DONE));
    uint32_t limit = rd32(q + QRX_X86_LIMIT), stop_eip = rd32(q + QRX_X86_STOP);
    host.fault = X86_OK; host.stop = 0;
    host.icount = 0; host.left = limit; host.lbase = limit; host.budget = limit;
#ifdef QRX86_HOST_JIT_ACTIVE
    static int jit_off = -1;
    if (jit_off < 0) jit_off = getenv("QRX86_NOJIT") != NULL;
    if (!jit_off && code_map && stop_eip >= 0xFFFFFF00u && !host.sbase[X86_DS] && !host.sbase[X86_ES] && !host.sbase[X86_SS] && xj_init(&view)) {
        (void)xj_run(&host, stop_eip);
        jit_runs++;
    } else
#endif
    (void)x86_run(&host, stop_eip);
    uint32_t executed = limit - host.left;
    if (host.fault || host.stop) {
        if (executed) executed--;
        if (host.fault && host.fault != X86_FAULT_BUDGET) host.eip = host.fault_eip;
        else if (host.fault == X86_FAULT_BUDGET) executed = limit;
    }
    for (unsigned i = 0; i < 8; i++) { wr32(q + QRX_X86_R + i * 4u, host.r[i]); wr_double(q + QRX_X86_ST + i * 8u, host.st[i]); }
    wr32(q + QRX_X86_EIP, host.eip);
    wr32(q + QRX_X86_EFLAGS, x86_get_flags(&host));
    for (unsigned i = 0; i < 6; i++) { wr32(q + QRX_X86_SREG + i * 4u, host.sreg[i]); wr32(q + QRX_X86_SBASE + i * 4u, host.sbase[i]); }
    wr32(q + QRX_X86_TOP, (uint32_t)host.top); wr32(q + QRX_X86_FSW, host.fsw); wr32(q + QRX_X86_FCW, host.fcw); wr32(q + QRX_X86_FTW, host.ftw);
    wr32(q + QRX_X86_SIMD_LIVE, (uint32_t)host.simd_live);
    if (host.simd_live) {
        wr32(q + QRX_X86_MXCSR, host.mxcsr);
        for (unsigned i = 0; i < 32; i++) wr32(q + QRX_X86_XMM + i * 4u, host.xmm[i >> 2][i & 3]);
        for (unsigned i = 0; i < 16; i++) wr32(q + QRX_X86_MMX + i * 4u, host.mmx[i >> 1][i & 1]);
    }
    wr32(q + QRX_X86_EXECUTED, executed);
    wr32(q + QRX_X86_ALLOC, qrx_hostapi_alloc_request);
    qrx_hostapi_alloc_request = 0;
    wr32(q + QRX_X86_STATUS, (uint32_t)host.fault);
    door_calls++; door_x86 += executed;
    /* The guest's x86 thread moves between the board's cores, so the next call may come from
       another engine thread, and an EGL context is current in one thread at a time: without this,
       GL calls from the other thread went nowhere (GLQuake's world textures stayed white). */
    qrx_hg_release();
    pthread_mutex_unlock(&door_lock);
}

void qrx_ec64_x86door_report(void)
{
    if (!door_calls) return;
#ifdef QRX86_HOST_JIT_ACTIVE
    if (jit_runs) xj_report();
#endif
    fprintf(stderr, "[EC64-X86] runs=%llu x86=%llu, %llu of the runs translated (JIT)%s\n", (unsigned long long)door_calls,
            (unsigned long long)door_x86, (unsigned long long)jit_runs, jit_runs ? "" : ", host interpreter");
}
