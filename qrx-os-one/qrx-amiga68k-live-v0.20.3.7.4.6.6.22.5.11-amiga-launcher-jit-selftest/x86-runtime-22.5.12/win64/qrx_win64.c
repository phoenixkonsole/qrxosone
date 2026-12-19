/* QRX OS One - qrx-win64: 64-bit Windows programs (PE32+, x86-64) on the QRX Windows HLE.
 *   qrx-win64 [-s SCRIPT] [-o OUTDIR] [-L LOGFILE] [-v] [-T] PROGRAM.EXE [ARGS...]
 *
 * The program runs on qrx64core. Its Windows API calls go to the same HLE as qrx-win32
 * (kernel32, user32, gdi32, msvcrt, ... in ../win32), with a bridge in between:
 *
 * - One address space for both CPU cores: the 32-bit page directory the HLE reads and writes
 *   through (w->cpu) points into the x86-64 page table, so every page is the same page. The
 *   program and everything the HLE hands out stay below 2 GB, where a 32-bit HLE address and
 *   a 64-bit guest pointer are the same number.
 * - Calls: an import is a small stub "mov eax, n; int 2Eh; ret". The hook takes the Microsoft
 *   x64 arguments (RCX, RDX, R8, R9, then the stack above the 32-byte home area) and calls the
 *   HLE function with them as 32-bit values. 0xFFFFFFFF comes back sign-extended (HANDLE -1,
 *   INVALID_FILE_ATTRIBUTES compare as 64 or 32 bits), everything else zero-extended.
 * - Where the 64-bit ABI changes a structure (pointers and handles are 8 bytes) or a calling
 *   convention (varargs, function pointer tables), the bridge has its own version: x64_api[].
 * - Threads are x86-64 CPUs sharing the address space, scheduled cooperatively (slices, and
 *   blocking calls give way); GS points to each thread's 64-bit TEB.
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include "../core/qrx_bigstack.h"
#include "../win32/qrxwin.h"
#include "../core/qrx64core.h"
#include "authenticode.h"

#define W64_STUB_BASE   0x7D000000u           /* import stubs, 16 bytes each */
#define W64_STUB_MAX    8192u
#define W64_CALLRET     (W64_STUB_BASE + W64_STUB_MAX * 16u)   /* return address of host->guest calls */
#define W64_TEB_BASE    0x7CA00000u           /* TEB per thread, 0x2000 apart (256: up to 0x7CC00000) */
#define W64_PEB         0x7FFC0000u
#define W64_IMAGE_BASE  0x00400000u           /* where a program goes that cannot use its own base */
#define W64_HEAP_BASE   0x80000000u           /* the HLE heap for 64-bit programs: 2 GB .. */
#define W64_HEAP_LIMIT  0xFE000000u
#define W64_MAXTHR      256
#define W64_SLICE       200000u

static qwin g_w;

/* ------------------------------------------------------------------ threads */
typedef struct t64 {
    x64cpu c;
    uint32_t tid, handle, teb, stack, stack_lo;
    int used, done, started, closed;         /* closed: the program closed all its handles (with done: the slot is free again) */
    int hrefs;                                /* handles open to the thread (CreateThread, DuplicateHandle) */
    int blocked;                              /* its last API call could not finish yet (block_again) */
    uint64_t blk_gen, last_poll;              /* g_sig_gen when it blocked; real ms of its last try */
    unsigned gen;
    uint32_t exit_code, last_error;
    uint64_t wake_ms;                         /* Sleep / timed wait: 0 = none */
    int waiting;
    uint64_t fls[128];
    uint64_t cv;                              /* condition variable it sleeps on */
    int cv_state;                             /* 0 none, 1 waiting, 2 woken */
} t64;
static t64 g_thr[W64_MAXTHR];
static t64 *g_cur;
static int g_exit, g_exit_code;
static int g_depth;
static void log_stack(qwin *w, x64cpu *c);
static uint64_t g_sig_gen;                      /* API calls that finished (see block_again) */
static int g_failed_callbacks;                 /* callbacks that ended in an unhandled fault */                           /* host -> guest calls in progress (cannot switch thread) */
static uint32_t g_tls_used[2];                /* TlsAlloc bitmap, 64 slots */
static uint32_t g_fls_used[4];                /* FlsAlloc bitmap, 128 slots */

/* the program's clock (ms; QueryPerformanceCounter, GetTickCount, every timeout): the host's monotonic clock,
 * slowed down by QRX_W64_TIME_SCALE (e.g. 0.1: one program second per ten real ones) so that programs with
 * fixed timeouts (Chromium: 15 s for a child thread to connect) see the emulated machine as a fast one.
 * The wall clock (GetSystemTime...) stays the real one. */
static double g_tscale = -1;
static uint64_t now_ns(void)
{
    static uint64_t t0;
    struct timespec ts;
    uint64_t r;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    r = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if (g_tscale < 0) { const char *e = getenv("QRX_W64_TIME_SCALE"); g_tscale = e ? atof(e) : 1.0; if (g_tscale <= 0 || g_tscale > 1) g_tscale = 1.0; t0 = r; }
    return g_tscale == 1.0 ? r : t0 + (uint64_t)((double)(r - t0) * g_tscale);
}
static uint64_t now_ms(void) { return now_ns() / 1000000u; }
/* RDTSC: the program's clock at 3 GHz, the same for every thread (Perfetto checks that it never goes back) */
static uint64_t w64_tsc(x64cpu *c) { (void)c; return now_ns() * 3u; }

/* ------------------------------------------------------------------ memory */
/* the HLE's 32-bit page directory: the same x86page entries as the x86-64 table */
static int share_low_memory(qwin *w, x64cpu *c)
{
    unsigned i, k;
    x86page **l2 = c->mem->l1[0];
    if (!l2) { if (!(l2 = (x86page **)calloc(X64_L2, sizeof(*l2)))) return 0; c->mem->l1[0] = l2; }
    for (i = 0; i < 256; i++) {                               /* 256 x 16 MB = 4 GB */
        if (!l2[i] && !(l2[i] = (x86page *)calloc(X64_L3, sizeof(x86page)))) return 0;
        for (k = 0; k < 4; k++) {
            if (w->cpu.dir[i * 4 + k]) return 0;              /* must run before the HLE maps anything */
            w->cpu.dir[i * 4 + k] = l2[i] + k * 1024u;
        }
    }
    return 1;
}
static void after_hle(x64cpu *c) { c->mem->serial++; x64_tlb_flush(c); }   /* the HLE may have mapped or unmapped */

static uint64_t rd64(uint64_t a) { return x64_rd64(&g_cur->c, a); }
static uint32_t rd32(uint64_t a) { return x64_rd32(&g_cur->c, a); }
static void wr64(uint64_t a, uint64_t v) { x64_wr64(&g_cur->c, a, v); }
static void wr32(uint64_t a, uint32_t v) { x64_wr32(&g_cur->c, a, v); }
/* strings straight from the 64-bit address space (a pointer may be above 4 GB) */
static int rdstr(uint64_t a, char *o, int max)
{
    int i;
    if (!a) { if (max) o[0] = 0; return 0; }
    for (i = 0; i < max - 1; i++) { o[i] = (char)(x64_rd32(&g_cur->c, a + (uint64_t)i) & 0xFF); if (!o[i]) return i; }
    o[i] = 0;
    return i;
}
static void wrwstr(uint64_t a, const wchar16 *s, int max) { int i; for (i = 0; i < max - 1 && s[i]; i++) x64_write_mem(&g_cur->c, a + (uint64_t)i * 2u, (const uint8_t[2]){ (uint8_t)s[i], (uint8_t)(s[i] >> 8) }, 2); x64_write_mem(&g_cur->c, a + (uint64_t)i * 2u, "\0", 2); }
static int rdwstr(uint64_t a, wchar16 *o, int max)
{
    int i;
    if (!a) { if (max) o[0] = 0; return 0; }
    for (i = 0; i < max - 1; i++) { o[i] = (wchar16)(x64_rd32(&g_cur->c, a + (uint64_t)i * 2u) & 0xFFFF); if (!o[i]) return i; }
    o[i] = 0;
    return i;
}

/* ------------------------------------------------------------------ stubs */
typedef struct w64api w64api;
typedef uint64_t (*w64fn)(qwin *w, x64cpu *c, uint64_t *a);
struct w64api { const char *dll, *name; w64fn fn; };
typedef struct { const qhle *hle; uint32_t hle_idx; const w64api *ov; char name[48]; int warned; uint32_t calls; } w64stub;   /* calls: since the last QRX_W64_PROGRESS report */
static w64stub g_stub[W64_STUB_MAX];
static uint32_t g_nstub;
static const w64api *find_x64_api(const char *dll, const char *name);
static const char *x64_api_ordinal(const char *dll, const char *ord);
static const char *vmod_name(uint64_t h);
struct w64sec;
static struct w64sec *sec_of(uint64_t h);
static void sec_close(uint64_t h);
static uint64_t k_VirtualFree(qwin *w, x64cpu *c, uint64_t *a);
static uint64_t k_VirtualAlloc(qwin *w, x64cpu *c, uint64_t *a);
static uint32_t hle_call(qwin *w, const char *dll, const char *name, int n, ...);
static uint32_t tmp32(qwin *w, uint32_t n);
extern const char *qw_hle_module_name(qwin *w, uint32_t h);
#define qw_hle_module_name_x qw_hle_module_name
static uint64_t vmod_handle(const char *name);
static uint64_t vmod_force(const char *name);
static uint32_t lo32(qwin *w, uint64_t p);
static uint64_t hi64(uint64_t v);
static void win_release(qwin *w, uint32_t mark, int nmark);

static uint64_t stub_for(qwin *w, const char *dll, const char *name)
{
    /* api-ms-win-* / ext-ms-* API sets: the function wherever the HLE has it */
    if (dll && (!strncasecmp(dll, "api-ms-win-", 11) || !strncasecmp(dll, "ext-ms-", 7))) {
        const qhle *any = qw_find_hle(NULL, name);
        if (any && !find_x64_api(dll, name)) dll = any->dll;
    }
    /* kernel32's handle also stands for API sets LoadLibrary mapped onto it (api-ms-win-shcore-scaling: GetDpiForMonitor) */
    if (dll && (!strncasecmp(dll, "kernel32", 8) || !strncasecmp(dll, "kernelbase", 10)) && !qw_find_hle(dll, name) && !find_x64_api(dll, name)) {
        const qhle *any = qw_find_hle(NULL, name);
        if (any) dll = any->dll;
    }
    if (dll && name[0] == '#') { const char *nm = x64_api_ordinal(dll, name); if (nm) name = nm; }   /* by ordinal ("#4") */
    const w64api *ov = find_x64_api(dll, name);
    uint32_t i, t = 0;
    uint8_t code[16] = { 0xB8, 0, 0, 0, 0, 0xCD, 0x2E, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };
    if (!ov) {
        char alt[64];
        const char *lp = strstr(name, "LongPtr");
        if (lp && !qw_find_hle(dll, name) && (size_t)(lp - name) + 4 < sizeof alt) {   /* Get/SetWindowLongPtrW -> ...LongW */
            snprintf(alt, sizeof alt, "%.*sLong%s", (int)(lp - name), name, lp + 7);
            if (qw_find_hle(dll, alt)) name = alt;
        }
        t = qw_thunk(w, dll, name);
        if (!t) return 0;
        if (t - QW_THUNK_BASE >= QW_THUNK_MAX) {               /* a data export: its address */
            static const char *ptrvars[] = { "_acmdln", "_wcmdln", "__initenv", "__winitenv", "_environ", "_wenviron", NULL };
            int q;
            for (q = 0; ptrvars[q]; q++) if (!strcmp(ptrvars[q], name)) {   /* a pointer: 8 bytes in a 64-bit program */
                uint32_t cell = qw_data(w, 8);
                after_hle(&g_thr[0].c);
                x64_wr64(&g_thr[0].c, cell, x64_rd32(&g_thr[0].c, t));
                return cell;
            }
            return t;
        }
    }
    for (i = 0; i < g_nstub; i++)
        if (g_stub[i].ov == ov && (ov || g_stub[i].hle_idx == t - QW_THUNK_BASE) && !strcmp(g_stub[i].name, name)) return W64_STUB_BASE + i * 16u;
    if (g_nstub >= W64_STUB_MAX) return 0;
    i = g_nstub++;
    g_stub[i].ov = ov;
    if (!ov) { g_stub[i].hle_idx = t - QW_THUNK_BASE; g_stub[i].hle = w->thunk[g_stub[i].hle_idx]; }
    snprintf(g_stub[i].name, sizeof g_stub[i].name, "%s", name);
    code[1] = (uint8_t)i; code[2] = (uint8_t)(i >> 8);
    x64_write_mem_force(&g_thr[0].c, W64_STUB_BASE + i * 16u, code, 16);
    return W64_STUB_BASE + i * 16u;
}

/* a stub for a host function that has no name in x64_api (vtables of host COM objects) */
static w64api g_dynapi[2048];
static int g_ndynapi;
static uint64_t stub_fn(qwin *w, const char *name, w64fn fn)
{
    uint32_t i;
    uint8_t code[16] = { 0xB8, 0, 0, 0, 0, 0xCD, 0x2E, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };
    w64api *e;
    if (g_ndynapi >= 2048 || g_nstub >= W64_STUB_MAX) return 0;
    e = &g_dynapi[g_ndynapi++];
    e->dll = "hostcom"; e->name = strdup(name); e->fn = fn;
    i = g_nstub++;
    g_stub[i].ov = e; g_stub[i].hle = NULL;
    snprintf(g_stub[i].name, sizeof g_stub[i].name, "%s", name);
    code[1] = (uint8_t)i; code[2] = (uint8_t)(i >> 8);
    x64_write_mem_force(&g_thr[0].c, W64_STUB_BASE + i * 16u, code, 16);
    return W64_STUB_BASE + i * 16u;
}

/* call guest code at fn with Microsoft x64 arguments, on the current thread */
struct t64;
static int cpu_fault_to_exception(qwin *w, t64 *t, int f);
static uint64_t com_no_class(qwin *w, x64cpu *c, uint64_t *a);
static uint64_t call64(qwin *w, uint64_t fn, int n, const uint64_t *args)
{
    x64cpu *c = &g_cur->c;
    uint64_t save_r[16], save_ip = c->eip, sp, r;
    uint32_t save_fl = x64_get_flags(c);
    int i, f;
    if (!fn || g_exit) return 0;
    memcpy(save_r, c->r, sizeof save_r);
    sp = (c->r[X64_RSP] - 0x200) & ~15ull;
    sp -= (uint64_t)(n > 4 ? n : 4) * 8u;                      /* home area and stack arguments */
    if (sp & 8) sp -= 8;
    for (i = 4; i < n; i++) wr64(sp + (uint64_t)i * 8u, args[i]);
    sp -= 8; wr64(sp, W64_CALLRET);
    c->r[X64_RSP] = sp;
    c->r[X64_RCX] = n > 0 ? args[0] : 0; c->r[X64_RDX] = n > 1 ? args[1] : 0;
    c->r[X64_R8] = n > 2 ? args[2] : 0; c->r[X64_R9] = n > 3 ? args[3] : 0;
    c->eip = fn;
    g_depth++;
    c->stop = 0;
    do {
        c->budget = x64_icount(c) + 0x7FFFFFFFu;
        f = x64_run(c, W64_CALLRET);
        if (f == X86_FAULT_BUDGET) { c->fault = X86_OK; continue; }
        if (f && f != X86_FAULT_HOST && !g_exit) {                  /* a CPU fault: a Windows exception, maybe handled */
            char d[400];
            x64_describe_fault(c, d, sizeof d);
            if (cpu_fault_to_exception(w, g_cur, f)) { c->stop = 0; c->fault = X86_OK; continue; }
            qw_log(w, "callback %llx stopped: %s", (unsigned long long)fn, d);
            if (++g_failed_callbacks >= 100) { qw_log(w, "100 callbacks failed: the program is stopped"); g_exit = 1; g_exit_code = 3; }
        }
        break;
    } while (1);
    g_depth--;
    r = c->r[X64_RAX];
    if (f || g_exit) {
        if (f && f == X86_FAULT_HOST && !g_exit) { char d[400]; x64_describe_fault(c, d, sizeof d); qw_log(w, "callback %llx stopped: %s", (unsigned long long)fn, d); }
        c->fault = X86_OK; c->stop = 0;                              /* the caller goes on */
        memcpy(c->r, save_r, sizeof save_r);
        c->eip = save_ip; x64_set_flags(c, save_fl);
        return 0;
    }
    memcpy(c->r, save_r, sizeof save_r);
    c->eip = save_ip; x64_set_flags(c, save_fl);
    return r;
}
/* the thread that made a window (GetWindowThreadProcessId) */
static struct { uint32_t h, tid; } g_wtid[1024]; static int g_nwtid;
static void win_thread_set(uint32_t h, uint32_t tid)
{
    int k;
    for (k = 0; k < g_nwtid; k++) if (g_wtid[k].h == h) { g_wtid[k].tid = tid; return; }
    if (g_nwtid < 1024) { g_wtid[g_nwtid].h = h; g_wtid[g_nwtid].tid = tid; g_nwtid++; }
}
static uint32_t win_thread(uint32_t h) { int k; for (k = 0; k < g_nwtid; k++) if (g_wtid[k].h == h) return g_wtid[k].tid; return 0; }
static int hwnd_mine(uint32_t h) { uint32_t t = win_thread(h); return !t || !g_cur || t == g_cur->tid; }
static uint32_t call_hook(qwin *w, uint32_t fn, int n, const uint32_t *args)
{
    uint64_t a[8];
    int i;
    for (i = 0; i < n && i < 8; i++) a[i] = hi64(args[i]);        /* pointers of a window: the program's own */
    if (fn - W64_STUB_BASE < W64_STUB_MAX * 16u) {               /* a stub: the HLE function itself */
        const w64stub *s = &g_stub[(fn - W64_STUB_BASE) / 16u];
        uint32_t a32[16] = { 0 };
        for (i = 0; i < n && i < 16; i++) a32[i] = args[i];
        if (s->hle) return s->hle->fn(w, a32);
    }
    if (n == 4 && args[1] == 0x0081) win_thread_set(args[0], g_cur ? g_cur->tid : 0x100);   /* WM_NCCREATE: the window's thread */
    if (n == 4 && (args[1] == 0x0001 || args[1] == 0x0081) && args[3]) {   /* WM_CREATE, WM_NCCREATE: CREATESTRUCT */
        uint32_t s = args[3], t = qw_alloc(w, 80), r;
        after_hle(&g_cur->c);
        wr64(t, hi64(rd32(s))); wr64(t + 8, rd32(s + 4)); wr64(t + 16, rd32(s + 8)); wr64(t + 24, rd32(s + 12));
        wr32(t + 32, rd32(s + 16)); wr32(t + 36, rd32(s + 20)); wr32(t + 40, rd32(s + 24)); wr32(t + 44, rd32(s + 28));
        wr32(t + 48, rd32(s + 32)); wr32(t + 52, 0); wr64(t + 56, rd32(s + 36)); wr64(t + 64, rd32(s + 40)); wr32(t + 72, rd32(s + 44)); wr32(t + 76, 0);
        a[3] = t;
        r = (uint32_t)call64(w, fn, n, a);
        qw_free(w, t); after_hle(&g_cur->c);
        return r;
    }
    return (uint32_t)call64(w, fn, n, a);
}

/* ---- pointers above 4 GB in HLE calls: the pages shown in a window below 4 GB for the call
 * (the same host pages: what the HLE writes lands in the program's memory) */
#define W64_WIN_BASE  0x7E800000u
#define W64_WIN_PAGES 2048u
#define W64_WIN_SPAN  256u                    /* pages per argument: 1 MB from the pointer on */
static uint32_t g_win_next;                   /* pages of the window in use (stack-like across nested calls) */
static uint64_t g_win_from[8]; static uint32_t g_win_to[8]; static int g_nwin;
static uint32_t lo32(qwin *w, uint64_t p)
{
    x64cpu *c = &g_thr[0].c;
    uint64_t pg0 = p & ~0xFFFull;
    uint32_t at, k;
    if (p < 0x100000000ull) return (uint32_t)p;
    if (p >> 47 || !x64_page(c, pg0) || g_win_next + W64_WIN_SPAN > W64_WIN_PAGES || g_nwin >= 8) return (uint32_t)p;
    at = W64_WIN_BASE + g_win_next * 4096u;
    for (k = 0; k < W64_WIN_SPAN; k++) {
        x86page *e = x64_page(c, pg0 + (uint64_t)k * 4096u);
        if (!e) break;
        if (e->flags & X86_PG_W) x64_blk_touch(c, pg0 + (uint64_t)k * 4096u);   /* the 32-bit side writes it past the block cache */
        x86_map_ext(&w->cpu, at + k * 4096u, 4096u, e->mem, (e->flags & X86_PG_W) != 0);
    }
    g_win_from[g_nwin] = pg0; g_win_to[g_nwin] = at; g_nwin++;
    g_win_next += W64_WIN_SPAN;
    after_hle(c);
    return at + (uint32_t)(p - pg0);
}
static uint64_t hi64(uint64_t v)                /* a window address back to the program's own */
{
    int i;
    for (i = 0; i < g_nwin; i++) if (v >= g_win_to[i] && v < (uint64_t)g_win_to[i] + W64_WIN_SPAN * 4096u) return g_win_from[i] + (v - g_win_to[i]);
    return v;
}
static void win_release(qwin *w, uint32_t mark, int nmark)
{
    if (g_win_next > mark) x86_unmap(&w->cpu, W64_WIN_BASE + mark * 4096u, (g_win_next - mark) * 4096u);
    g_win_next = mark; g_nwin = nmark;
}

/* the last API calls (for the exception log) */
static struct { uint32_t k; uint64_t a0, a1, r; } g_ring[16];
static unsigned g_ringn;
static void ring_dump(qwin *w)
{
    unsigned i, n = g_ringn < 16 ? g_ringn : 16;
    for (i = g_ringn - n; i != g_ringn; i++) { unsigned j = i & 15u; qw_log(w, "    %s(%llx, %llx) = %llx", g_stub[g_ring[j].k].name, (unsigned long long)g_ring[j].a0, (unsigned long long)g_ring[j].a1, (unsigned long long)g_ring[j].r); }
}

/* INT 2Eh from a stub: the API call */
static int api_hook(x64cpu *c, int vec)
{
    qwin *w = &g_w;
    uint32_t k = (uint32_t)c->r[X64_RAX] & 0xFFFFu;
    uint64_t a[24], r;                                                 /* DirectWrite's GetGlyphPlacements has 22 arguments */
    int i, retry;
    if (vec != 0x2E || k >= g_nstub) return 0;
    a[0] = c->r[X64_RCX]; a[1] = c->r[X64_RDX]; a[2] = c->r[X64_R8]; a[3] = c->r[X64_R9];
    for (i = 4; i < 24; i++) a[i] = x64_rd64(c, c->r[X64_RSP] + 0x28u + (uint64_t)(i - 4) * 8u);
    w->api_calls++;
    qw_sync_cur_tid = g_cur ? g_cur->tid : 0;
    retry = g_cur && g_cur->blocked;                                   /* the same blocking call once more */
    {   static const char *at = (const char *)1; static int left = 5; { const char *e = getenv("QRX_W64_STACK_N"); if (e && left == 5 && at == (const char *)1) left = atoi(e); }   /* QRX_W64_STACK_AT=api: its first 5 calls with the call stack */
        if (at == (const char *)1) at = getenv("QRX_W64_STACK_AT");
        static int tidf = -1; if (tidf < 0) tidf = getenv("QRX_W64_STACK_TID") ? (int)strtol(getenv("QRX_W64_STACK_TID"), NULL, 16) : 0;
        static long skip = -1; if (skip < 0) skip = getenv("QRX_W64_STACK_SKIP") ? atol(getenv("QRX_W64_STACK_SKIP")) : 0;   /* ...after this many */
        if (at && left > 0 && !retry && !strcmp(at, g_stub[k].name) && (!tidf || (g_cur && (int)g_cur->tid == tidf)) && skip-- <= 0) { left--; qw_log(w, "%s(%llx, %llx, %llx, %llx), thread %x:", at, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3], g_cur ? g_cur->tid : 0); log_stack(w, c); }
    }
    if (g_cur) g_cur->blocked = 0;
    if (g_stub[k].ov) {
        if (w->trace && !retry) qw_log(w, "-> [%x] %s(%llx, %llx, %llx, %llx) from %llx", g_cur ? g_cur->tid : 0, g_stub[k].name, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3], (unsigned long long)x64_rd64(c, c->r[X64_RSP]));
        {   uint32_t mark = g_win_next; int nmark = g_nwin;       /* windows an override opened with lo32: closed again */
            r = g_stub[k].ov->fn(w, c, a);
            if (g_win_next != mark || g_nwin != nmark) { r = hi64(r); win_release(w, mark, nmark); after_hle(c); } }
    } else if (g_stub[k].hle) {
        uint32_t a32[16], r32, mark = g_win_next;
        int nmark = g_nwin;
        for (i = 0; i < 16; i++) a32[i] = lo32(w, a[i]);
        if (w->trace && !retry) qw_log(w, "-> [%x] %s(%08x, %08x, %08x, %08x) from %llx", g_cur ? g_cur->tid : 0, g_stub[k].name, a32[0], a32[1], a32[2], a32[3], (unsigned long long)x64_rd64(c, c->r[X64_RSP]));
        r32 = g_stub[k].hle->fn(w, a32);
        r = r32 == 0xFFFFFFFFu ? ~0ull : hi64(r32);
        win_release(w, mark, nmark);
        after_hle(c);
    } else {
        static int strict = -1;
        if (strict < 0) strict = getenv("QRX_W64_STRICT") != NULL;
        if (strict) {
            qw_log(w, "unimplemented API called: %s", g_stub[k].name);
            c->fault = X86_FAULT_HOST; c->fault_eip = c->cur_eip;
            snprintf(c->fault_msg, sizeof c->fault_msg, "unimplemented API %s", g_stub[k].name);
            return 0;
        }
        /* not there: fail softly, as an optional Windows feature that is missing would */
        if (!g_stub[k].warned) { g_stub[k].warned = 1; qw_log(w, "not implemented (returns 0): %s", g_stub[k].name); }
        w->last_error = 120;                                           /* ERROR_CALL_NOT_IMPLEMENTED */
        r = 0;
        if (!strcmp(g_stub[k].name, "DllGetActivationFactory") || !strcmp(g_stub[k].name, "DllGetClassObject")) r = com_no_class(w, c, a);
        else if (!strncmp(g_stub[k].name, "Nt", 2) || !strncmp(g_stub[k].name, "Zw", 2)) r = 0xC0000002ull;   /* STATUS_NOT_IMPLEMENTED, not STATUS_SUCCESS */
        else if (!strncmp(g_stub[k].name, "Co", 2) || !strncmp(g_stub[k].name, "Ro", 2) || strstr(g_stub[k].name, "Create")) r = 0x80004001ull;   /* E_NOTIMPL / FALSE-ish */
    }
    if (g_cur && g_cur->blocked) { c->r[X64_RAX] = r; return 1; }    /* blocked: no log, no ring entry, no signal */
    g_sig_gen++;
    g_stub[k].calls++;
    if (w->trace) qw_log(w, "<- %s = %llx", g_stub[k].name, (unsigned long long)r);
    {   unsigned j = g_ringn++ & 15u; g_ring[j].k = k; g_ring[j].a0 = a[0]; g_ring[j].a1 = a[1]; g_ring[j].r = r; }
    if (w->exiting && !g_exit) { g_exit = 1; g_exit_code = (int)w->exit_code; }
    if (g_exit) c->stop = 1;
    c->r[X64_RAX] = r;
    return 1;
}
/* a blocking call that cannot finish yet: run the stub again when the thread is picked again */
/* every API call that finished counts as a possible signal (an event set, a message posted, a lock freed):
   a blocked thread is tried again only after one, or 10 ms later, or when its timeout is up */
static uint64_t real_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000); }
static uint64_t block_again(x64cpu *c) { c->eip -= 7; c->stop = 1; if (g_cur) { g_cur->blocked = 1; g_cur->blk_gen = g_sig_gen; g_cur->last_poll = real_ms(); } return c->r[X64_RAX]; }

/* ------------------------------------------------------------------ PE32+ */
#define W64_MAXMOD 64
typedef struct { char name[64]; uint32_t base, size, entry, exp_rva, exp_size; int is_dll, inited;
    uint64_t tls_start, tls_end, tls_cb; uint32_t tls_zero; int tls_index; uint32_t pdata, pdata_size; char file[128]; } m64;   /* static TLS: index -1 = none */
static m64 g_mod[W64_MAXMOD];
static int g_nmod;
static uint32_t g_dll_next = QW_DLL_BASE;
static char g_dir[1024];

static uint16_t le16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static uint64_t le64(const uint8_t *b) { return (uint64_t)le32(b) | ((uint64_t)le32(b + 4) << 32); }
static void lower(char *d, const char *s, size_t n) { size_t k; for (k = 0; s[k] && k + 1 < n; k++) d[k] = (char)tolower((unsigned char)s[k]); d[k] = 0; }
static int range_free(uint32_t a, uint32_t size)
{
    uint32_t p;
    if (a < 0x00400000u || (uint64_t)a + size > QW_DLL_LIMIT) return 0;
    if (a < QW_HEAP_LIMIT && (uint64_t)a + size > QW_HEAP_BASE) return 0;
    for (p = 0; p < size; p += X86_PAGE_SIZE) if (x86_is_mapped(&g_w.cpu, a + p)) return 0;
    return 1;
}
static m64 *load_image(qwin *w, const char *path, const char *name, int is_dll);
static void tls_block(qwin *w, uint32_t teb, m64 *m);
static void tls_attach_all(qwin *w, m64 *m);
static uint32_t export_of(m64 *m, const char *name, uint32_t ord);

static m64 *module_named(const char *name)
{
    char n[64];
    int i;
    lower(n, name, sizeof n);
    if (!strchr(n, '.') && strlen(n) + 4 < sizeof n) strcat(n, ".dll");
    for (i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, n)) return &g_mod[i];
    return NULL;
}
/* a DLL that comes with the program: case-insensitive next to it */
static m64 *load_dll(qwin *w, const char *dll)
{
    char want[64], path[1400];
    m64 *m = module_named(dll);
    FILE *f;
    if (m) return m;
    lower(want, dll, sizeof want);
    snprintf(path, sizeof path, "%s/%s", g_dir, dll);
    if (!(f = fopen(path, "rb"))) {
        DIR *d = opendir(g_dir[0] ? g_dir : ".");
        struct dirent *e;
        path[0] = 0;
        if (d) { while ((e = readdir(d))) { char ln[256]; lower(ln, e->d_name, sizeof ln); if (!strcmp(ln, want)) { snprintf(path, sizeof path, "%s/%s", g_dir, e->d_name); break; } } closedir(d); }
        if (!path[0]) return NULL;
    } else fclose(f);
    return load_image(w, path, want, 1);
}

static m64 *load_image(qwin *w, const char *path, const char *name, int is_dll)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b, *opt;
    long n;
    uint32_t pe, nsec, optsz, base, size, hdrs, i, imp, imp_sz, rel, rel_sz;
    uint64_t pref;
    uint32_t tls_rva_pending = 0;
    x64cpu *c = &g_thr[0].c;
    m64 *m;
    if (!f || g_nmod >= W64_MAXMOD) { if (f) fclose(f); return NULL; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f);
    if (n < 0x100 || b[0] != 'M' || b[1] != 'Z' || (pe = le32(b + 60)) + 24 > (uint32_t)n || memcmp(b + pe, "PE\0\0", 4)) { qw_log(w, "%s: not a PE file", path); free(b); return NULL; }
    if (le16(b + pe + 4) != 0x8664) { qw_log(w, "%s: not an x86-64 program (machine %04x)", path, le16(b + pe + 4)); free(b); return NULL; }
    nsec = le16(b + pe + 6); optsz = le16(b + pe + 20); opt = b + pe + 24;
    if (le16(opt) != 0x20B) { qw_log(w, "%s: not PE32+", path); free(b); return NULL; }
    pref = le64(opt + 24); size = le32(opt + 56); hdrs = le32(opt + 60);
    imp = le32(opt + 112 + 8); imp_sz = le32(opt + 112 + 12);
    rel = le32(opt + 112 + 40); rel_sz = le32(opt + 112 + 44);
    size = (size + 0xFFFFu) & ~0xFFFFu;
    if (pref < 0x7C000000u && range_free((uint32_t)pref, size)) base = (uint32_t)pref;
    else if (!is_dll && range_free(W64_IMAGE_BASE, size)) base = W64_IMAGE_BASE;
    else {
        base = (g_dll_next + 0xFFFFu) & ~0xFFFFu;
        while (base + size <= QW_DLL_LIMIT && !range_free(base, size)) base += 0x10000u;
        if (base + size > QW_DLL_LIMIT) { qw_log(w, "%s: no room below 2 GB", path); free(b); return NULL; }
        g_dll_next = base + size;
    }
    if (base != pref && !rel_sz) { qw_log(w, "%s: cannot move from %llx (no relocations)", path, (unsigned long long)pref); free(b); return NULL; }
    x86_map(&w->cpu, base, size, 1);
    x64_write_mem_force(c, base, b, hdrs < (uint32_t)n ? hdrs : (uint32_t)n);
    for (i = 0; i < nsec; i++) {
        const uint8_t *s = opt + optsz + i * 40u;
        uint32_t va = le32(s + 12), raw = le32(s + 16), off = le32(s + 20);
        if (raw && off < (uint32_t)n) x64_write_mem_force(c, base + va, b + off, off + raw <= (uint32_t)n ? raw : (uint32_t)n - off);
    }
    m = &g_mod[g_nmod++];
    memset(m, 0, sizeof *m);
    if (w->verbose) qw_log(w, "load %s at %08x (preferred %llx, %u KB)", name, base, (unsigned long long)pref, size >> 10);
    lower(m->name, name, sizeof m->name);
    {   const char *f = strrchr(path, '/'); snprintf(m->file, sizeof m->file, "%s", f ? f + 1 : path); }   /* the file's own spelling */
    m->base = base; m->size = size; m->entry = le32(opt + 16); m->is_dll = is_dll;
    m->exp_rva = le32(opt + 112); m->exp_size = le32(opt + 116);
    m->pdata = le32(opt + 112 + 24); m->pdata_size = le32(opt + 112 + 28);
    if (!is_dll) { w->image_base = base; w->image_size = size; w->entry = m->entry; w->res_rva = le32(opt + 112 + 16); w->res_size = le32(opt + 112 + 20); }
    m->tls_index = -1;
    if (le32(opt + 112 + 72) && le32(opt + 112 + 76) >= 40) tls_rva_pending = le32(opt + 112 + 72);   /* after relocation */
    {   /* the HLE's module list: GetModuleHandle, resources */
        qmod *q = w->nmod < QW_MAXMOD ? &w->mod[w->nmod++] : NULL;
        if (q) { memset(q, 0, sizeof *q); snprintf(q->name, sizeof q->name, "%s", m->name); q->base = base; q->size = size; q->entry = m->entry;
                 q->res_rva = le32(opt + 112 + 16); q->exp_rva = m->exp_rva; q->exp_size = m->exp_size; q->is_dll = is_dll; q->inited = !is_dll; q->refs = 1; q->pinned = 1; }
    }
    if (base != pref) {                                            /* relocations */
        uint64_t delta = (uint64_t)base - pref;
        uint32_t off = 0;
        while (off + 8 <= rel_sz) {
            uint32_t page = rd32(base + rel + off), bs = rd32(base + rel + off + 4), k;
            if (bs < 8) break;
            for (k = 8; k + 2 <= bs; k += 2) {
                uint16_t e = (uint16_t)(x64_rd32(c, base + rel + off + k) & 0xFFFF);
                uint64_t at = (uint64_t)base + page + (e & 0xFFF);
                if ((e >> 12) == 10) { uint64_t v = x64_rd64(c, at) + delta; uint8_t vb[8]; int q; for (q = 0; q < 8; q++) vb[q] = (uint8_t)(v >> (8 * q)); x64_write_mem_force(c, at, vb, 8); }
                else if ((e >> 12) == 3) { uint32_t v = x64_rd32(c, at) + (uint32_t)delta; uint8_t vb[4]; int q; for (q = 0; q < 4; q++) vb[q] = (uint8_t)(v >> (8 * q)); x64_write_mem_force(c, at, vb, 4); }
            }
            off += bs;
        }
    }
    free(b);
    if (tls_rva_pending) {                                         /* static TLS: StartAddressOfRawData, End, AddressOfIndex, AddressOfCallBacks, SizeOfZeroFill */
        static int next_index;
        uint64_t d = (uint64_t)base + tls_rva_pending;
        m->tls_start = x64_rd64(c, d); m->tls_end = x64_rd64(c, d + 8); m->tls_cb = x64_rd64(c, d + 24); m->tls_zero = x64_rd32(c, d + 32);
        m->tls_index = next_index++;
        {   uint8_t vb[4] = { (uint8_t)m->tls_index, 0, 0, 0 }; x64_write_mem_force(c, x64_rd64(c, d + 16), vb, 4); }
        tls_attach_all(w, m);
    }
    if (imp && imp_sz) {                                           /* imports */
        uint32_t d;
        for (d = base + imp; ; d += 20) {
            uint32_t oft = x64_rd32(c, d), nm = x64_rd32(c, d + 12), ft = x64_rd32(c, d + 16), k;
            char dll[128];
            m64 *dm = NULL;
            if (!nm && !ft) break;
            rdstr(base + nm, dll, sizeof dll);
            if (!qw_is_hle_dll(dll) && !find_x64_api(dll, NULL) && strncasecmp(dll, "api-ms-win-", 11) && strncasecmp(dll, "ext-ms-", 7)) {
                dm = load_dll(w, dll);
                if (!dm) qw_log(w, "%s imports %s: not found next to the program and not in the HLE", m->name, dll);
            }
            for (k = 0; ; k++) {
                uint64_t ent = x64_rd64(c, base + (oft ? oft : ft) + k * 8u), addr = 0;
                char fn[128];
                uint8_t vb[8];
                int q;
                if (!ent) break;
                if (ent >> 63) { snprintf(fn, sizeof fn, "#%u", (unsigned)(ent & 0xFFFF)); if (dm) addr = export_of(dm, NULL, (uint32_t)(ent & 0xFFFF)); }
                else { rdstr(base + (uint32_t)ent + 2, fn, sizeof fn); if (dm) addr = export_of(dm, fn, 0); }
                if (!dm) addr = stub_for(w, dll, fn);
                if (!addr) { if (w->verbose) qw_log(w, "%s!%s: not found", dll, fn); addr = stub_for(w, "missing", fn); }
                for (q = 0; q < 8; q++) vb[q] = (uint8_t)(addr >> (8 * q));
                x64_write_mem_force(c, base + ft + k * 8u, vb, 8);
            }
        }
    }
    return m;
}

static uint32_t export_of(m64 *m, const char *name, uint32_t ord)
{
    x64cpu *c = &g_thr[0].c;
    uint32_t e = m->base + m->exp_rva, nf, nn, fa, na, oa, i, rva = 0;
    if (!m->exp_rva) return 0;
    nf = x64_rd32(c, e + 20); nn = x64_rd32(c, e + 24); fa = m->base + x64_rd32(c, e + 28); na = m->base + x64_rd32(c, e + 32); oa = m->base + x64_rd32(c, e + 36);
    if (name) {
        for (i = 0; i < nn; i++) {
            char s[256];
            rdstr(m->base + x64_rd32(c, na + i * 4u), s, sizeof s);
            if (!strcmp(s, name)) { uint32_t o = x64_rd32(c, oa + i * 2u) & 0xFFFF; if (o < nf) rva = x64_rd32(c, fa + o * 4u); break; }
        }
    } else {
        uint32_t o = ord - x64_rd32(c, e + 16);
        if (o < nf) rva = x64_rd32(c, fa + o * 4u);
    }
    if (!rva) return 0;
    if (rva >= m->exp_rva && rva < m->exp_rva + m->exp_size) {      /* forwarder "dll.name" */
        char fw[256], *dot;
        m64 *t;
        rdstr(m->base + rva, fw, sizeof fw);
        if (!(dot = strchr(fw, '.'))) return 0;
        *dot = 0;
        if (qw_is_hle_dll(fw)) return (uint32_t)stub_for(&g_w, fw, dot + 1);
        if (!(t = load_dll(&g_w, fw))) return 0;
        return dot[1] == '#' ? export_of(t, NULL, (uint32_t)atoi(dot + 2)) : export_of(t, dot + 1, 0);
    }
    return m->base + rva;
}

/* ------------------------------------------------------------------ TEB / threads */
static void tls_block(qwin *w, uint32_t teb, m64 *m)
{
    uint32_t n = (uint32_t)(m->tls_end - m->tls_start), blk;
    uint8_t *tmp;
    if (m->tls_index < 0 || m->tls_index >= 256) return;
    blk = qw_alloc(w, n + m->tls_zero + 16);
    after_hle(&g_thr[0].c);
    if (n && (tmp = (uint8_t *)malloc(n))) { x64_read_mem(&g_thr[0].c, m->tls_start, tmp, n); x64_write_mem(&g_thr[0].c, blk, tmp, n); free(tmp); }
    if (m->tls_zero) { uint8_t *z = (uint8_t *)calloc(1, m->tls_zero); if (z) { x64_write_mem(&g_thr[0].c, blk + n, z, m->tls_zero); free(z); } }
    x64_wr64(&g_thr[0].c, teb + 0x1800 + (uint32_t)m->tls_index * 8u, blk);
}
static void tls_attach_all(qwin *w, m64 *m)
{
    int i;
    for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && g_thr[i].teb) tls_block(w, g_thr[i].teb, m);
}
/* TLS callbacks of every module (reason 1 process attach, 2 thread attach), on the current thread */
static void tls_callbacks(qwin *w, int reason)
{
    int i;
    for (i = 0; i < g_nmod; i++) {
        uint64_t p, args[3];
        if (g_mod[i].tls_index < 0 || !g_mod[i].tls_cb) continue;
        for (p = g_mod[i].tls_cb; ; p += 8) {
            uint64_t fn = rd64(p);
            if (!fn || g_exit) break;
            args[0] = g_mod[i].base; args[1] = (uint64_t)reason; args[2] = 0;
            call64(w, fn, 3, args);
        }
    }
}
static t64 *new_thread(qwin *w, uint64_t start, uint64_t param, uint32_t stack_size, int main_thread)
{
    int i;
    t64 *t = NULL;
    uint32_t teb;
    for (i = 0; i < W64_MAXTHR; i++) if (!g_thr[i].used || (g_thr[i].done && g_thr[i].closed && i)) { t = &g_thr[i]; break; }
    if (!t) return NULL;
    if (t->used) {                                                 /* a finished thread's slot: its stack and TEB go */
        unsigned gen = t->gen + 1;
        uint32_t k;
        if (t->stack_lo) qw_free(w, t->stack_lo);
        memset(t, 0, sizeof *t);
        t->gen = gen;
        for (k = 0; k < 0x2000u; k += 8) wr64(W64_TEB_BASE + (uint32_t)i * 0x2000u + k, 0);
    }
    if (!main_thread) { x64_init(&t->c); x64_share_mem(&t->c, &g_thr[0].c); }
    t->used = 1; t->done = 0; t->closed = 0; t->hrefs = 1; t->tid = 0x100 + (uint32_t)i * 4u + ((t->gen & 0xFFFu) << 12);
    t->handle = 0x6E000000u + (uint32_t)i * 4u + ((t->gen & 0xFFFu) << 12); t->last_error = 0; t->wake_ms = 0;
    t->c.user = w; t->c.int_hook = api_hook; t->c.tsc_hook = w64_tsc; t->c.cpu_level = g_thr[0].c.cpu_level;
    teb = t->teb = W64_TEB_BASE + (uint32_t)i * 0x2000u;
    x86_map(&w->cpu, teb, 0x2000, 1);
    if (!stack_size) stack_size = 0x100000u;
    stack_size = (stack_size + 0xFFFFu) & ~0xFFFFu;
    if (main_thread) t->stack = QW_STACK_TOP;
    else { uint32_t lo = qw_alloc(w, stack_size + 0x10000u); if (!lo) { t->used = 0; return NULL; } t->stack_lo = lo; t->stack = (lo + stack_size + 0xFFF0u) & ~0xFFFu; }
    after_hle(&t->c);
    wr64(teb + 0x08, t->stack); wr64(teb + 0x10, t->stack - stack_size);
    wr64(teb + 0x30, teb); wr64(teb + 0x40, 0x10); wr64(teb + 0x48, t->tid);
    wr64(teb + 0x58, teb + 0x1800);                                /* ThreadLocalStoragePointer (static TLS array) */
    {   int k; for (k = 0; k < g_nmod; k++) tls_block(w, teb, &g_mod[k]); }
    wr64(teb + 0x60, W64_PEB);
    t->c.gs_base = teb;
    t->c.r[X64_RSP] = (uint64_t)t->stack - 0x100 - 8;              /* as after a call */
    wr64(t->c.r[X64_RSP], W64_CALLRET);
    t->c.r[X64_RCX] = param;
    t->c.eip = start;
    t->started = 0;
    return t;
}
static t64 *thread_by_handle(uint64_t h) { int i; for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && g_thr[i].handle == (uint32_t)h) return &g_thr[i]; return NULL; }

/* ------------------------------------------------------------------ x64 versions of APIs */
#define A(n) (a[n])
static uint64_t k_ExitProcess(qwin *w, x64cpu *c, uint64_t *a) { g_exit = 1; g_exit_code = (int)(uint32_t)A(0); w->exit_code = (uint32_t)A(0); c->stop = 1; return 0; }
static uint64_t k_FreeLibraryAndExitThread(qwin *w, x64cpu *c, uint64_t *a) { g_cur->done = 1; g_cur->exit_code = (uint32_t)A(1); c->stop = 1; return 0; }   /* DLLs stay loaded */
/* TerminateProcess: the bridge's own process ends like ExitProcess (with where it came from in the log) */
static void log_stack(qwin *w, x64cpu *c);
/* SetThreadDescription(thread, name): logged with -v (which thread is which) */
static uint64_t k_SetThreadDescription(qwin *w, x64cpu *c, uint64_t *a)
{
    t64 *t = (uint32_t)A(0) == 0xFFFFFFFEu ? g_cur : thread_by_handle(A(0));
    if (w->verbose && t) { wchar16 n[64]; char s[64]; rdwstr(A(1), n, 64); w2a(s, n, 64); qw_log(w, "thread %x is \"%s\"", t->tid, s); }
    return 0;
}
/* DPI awareness contexts are pointer-sized: DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = -4 */
static uint64_t u_GetDpiAwarenessContext(qwin *w, x64cpu *c, uint64_t *a) { return (uint64_t)-4; }
/* ---- the process heap for 64-bit programs: blocks from 64 KB on live above 4 GB (VirtualAlloc), so that
 * big buffers (SwiftShader, V8) do not use up the HLE heap's 2 GB below 4 GB; smaller ones go to the HLE heap */
#define W64_BIGHEAP 65536u
typedef struct { uint64_t a, n; } bigblk;
static bigblk *g_big; static int g_nbig, g_capbig;
static int big_find(uint64_t p) { int i; for (i = g_nbig - 1; i >= 0; i--) if (g_big[i].a == p) return i; return -1; }
static uint64_t big_alloc(qwin *w, x64cpu *c, uint64_t n)
{
    uint64_t b[4] = { 0, (n + 0xFFFF) & ~0xFFFFull, 0x3000, 0x04 }, p = k_VirtualAlloc(w, c, b);
    if (!p) return 0;
    if (g_nbig == g_capbig) { g_capbig = g_capbig ? g_capbig * 2 : 256; g_big = realloc(g_big, sizeof *g_big * (size_t)g_capbig); }
    g_big[g_nbig].a = p; g_big[g_nbig].n = n; g_nbig++;
    return p;
}
static void big_free(qwin *w, x64cpu *c, int i)
{
    uint64_t b[3] = { g_big[i].a, 0, 0x8000 };
    k_VirtualFree(w, c, b);
    g_big[i] = g_big[--g_nbig];
}
/* HeapAlloc(heap, flags, size) */
static uint64_t h_HeapAlloc(qwin *w, x64cpu *c, uint64_t *a)
{
    {   static uint64_t cnt; static int left = 4;                       /* -v: where 80-byte blocks come from (leak hunt) */
        if (w->verbose && A(2) > 64 && A(2) <= 80 && ++cnt % 2000000 == 0 && left-- > 0) { qw_log(w, "HeapAlloc(%llu) #%llu, thread %x:", (unsigned long long)A(2), (unsigned long long)cnt, g_cur->tid); log_stack(w, c); }
    }
    if (A(2) >= W64_BIGHEAP) { uint64_t p = big_alloc(w, c, A(2)); if (!p) w->last_error = 8; return p; }
    return hle_call(w, "kernel32", "HeapAlloc", 3, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2));
}
static uint64_t h_HeapFree(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = A(2) >> 32 ? big_find(A(2)) : -1;
    if (i >= 0) { big_free(w, c, i); return 1; }
    if (A(2) >> 32) return 1;                                         /* not ours: let it be */
    return hle_call(w, "kernel32", "HeapFree", 3, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2));
}
static uint64_t h_HeapSize(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = A(2) >> 32 ? big_find(A(2)) : -1;
    if (i >= 0) return g_big[i].n;
    if (A(2) >> 32) return ~0ull;
    return hle_call(w, "kernel32", "HeapSize", 3, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2));
}
/* HeapReAlloc(heap, flags, p, size): moves between the two kinds as the size needs */
static uint64_t h_HeapReAlloc(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p = A(2), n = A(3), old, q;
    int i = p >> 32 ? big_find(p) : -1;
    if (i < 0 && n < W64_BIGHEAP && !(p >> 32)) return hle_call(w, "kernel32", "HeapReAlloc", 4, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)p, (uint32_t)n);
    if (i >= 0 && n <= ((g_big[i].n + 0xFFFF) & ~0xFFFFull) && n >= W64_BIGHEAP) { g_big[i].n = n; return p; }   /* still fits its pages */
    if (A(1) & 0x10) { w->last_error = 8; return 0; }                /* HEAP_REALLOC_IN_PLACE_ONLY */
    old = i >= 0 ? g_big[i].n : hle_call(w, "kernel32", "HeapSize", 3, (uint32_t)A(0), 0, (uint32_t)p);
    q = n >= W64_BIGHEAP ? big_alloc(w, c, n) : hle_call(w, "kernel32", "HeapAlloc", 3, (uint32_t)A(0), 0, (uint32_t)n);
    if (!q) { w->last_error = 8; return 0; }
    {   uint8_t buf[65536]; uint64_t k, m = old < n ? old : n;
        for (k = 0; k < m; k += sizeof buf) { uint64_t t = m - k < sizeof buf ? m - k : sizeof buf; x64_read_mem(c, p + k, buf, (size_t)t); x64_write_mem(c, q + k, buf, (size_t)t); } }
    if (i >= 0) big_free(w, c, big_find(p)); else hle_call(w, "kernel32", "HeapFree", 3, (uint32_t)A(0), 0, (uint32_t)p);
    return q;
}
/* ---- fibers: a fiber is a CPU context of its own (registers, flags, x87/SSE state, stack) in the thread that
 * runs it. The fiber object in guest memory starts with its parameter (GetFiberData reads it through
 * TEB+0x20, GetCurrentFiber is TEB+0x20 itself); the rest lives here. SwitchToFiber keeps the running context
 * (as if its call had returned) and loads the other one. */
typedef struct { uint64_t obj, r[16], rip, fpu, stack_lo, stack_hi, stack_mem; uint32_t flags; int used, fresh; } fiber64;
static fiber64 *g_fib; static int g_nfib;
static fiber64 *fib_of(uint64_t o) { int i; for (i = 0; i < g_nfib; i++) if (g_fib[i].used && g_fib[i].obj == o) return &g_fib[i]; return NULL; }
static fiber64 *fib_new(qwin *w, uint64_t param)
{
    int i;
    for (i = 0; i < g_nfib && g_fib[i].used; i++) ;
    if (i == g_nfib) { g_fib = realloc(g_fib, sizeof *g_fib * (size_t)(g_nfib + 1)); g_nfib++; }
    memset(&g_fib[i], 0, sizeof g_fib[i]);
    g_fib[i].used = 1;
    g_fib[i].obj = tmp32(w, 0x40);
    g_fib[i].fpu = tmp32(w, 512 + 16);
    g_fib[i].fpu = (g_fib[i].fpu + 15u) & ~15ull;
    wr64(g_fib[i].obj, param);
    return &g_fib[i];
}
static uint64_t f_ConvertThreadToFiber(qwin *w, x64cpu *c, uint64_t *a)
{
    fiber64 *f;
    if (rd64(g_cur->teb + 0x20) && fib_of(rd64(g_cur->teb + 0x20))) { w->last_error = 1280; return 0; }   /* ERROR_ALREADY_FIBER */
    f = fib_new(w, A(0));
    f->stack_hi = rd64(g_cur->teb + 0x08); f->stack_lo = rd64(g_cur->teb + 0x10);
    wr64(g_cur->teb + 0x20, f->obj);
    return f->obj;
}
/* CreateFiber(stack, start, param); CreateFiberEx(commit, reserve, flags, start, param) */
static uint64_t fiber_create(qwin *w, x64cpu *c, uint64_t size, uint64_t start, uint64_t param)
{
    fiber64 *f = fib_new(w, param);
    uint64_t n = size ? (size + 0xFFFF) & ~0xFFFFull : 0x100000, b[4] = { 0, n, 0x3000, 0x04 }, mem = k_VirtualAlloc(w, c, b), sp;
    if (!mem) { f->used = 0; w->last_error = 8; return 0; }
    f->stack_mem = mem; f->stack_lo = mem; f->stack_hi = mem + n;
    sp = (mem + n - 0x40) & ~15ull;
    sp -= 8; wr64(sp, stub_for(w, "kernel32.dll", "ExitThread"));       /* a start routine that returns ends the thread */
    f->r[X64_RSP] = sp; f->r[X64_RCX] = param; f->rip = start; f->flags = 0x202; f->fresh = 1;
    return f->obj;
}
static uint64_t f_CreateFiber(qwin *w, x64cpu *c, uint64_t *a) { return fiber_create(w, c, A(0), A(1), A(2)); }
static uint64_t f_CreateFiberEx(qwin *w, x64cpu *c, uint64_t *a) { return fiber_create(w, c, A(1) ? A(1) : A(0), A(3), A(4)); }
static uint64_t f_SwitchToFiber(qwin *w, x64cpu *c, uint64_t *a)
{
    fiber64 *to = fib_of(A(0)), *from = fib_of(rd64(g_cur->teb + 0x20));
    int i;
    if (!to || !from || to == from) return 0;
    for (i = 0; i < 16; i++) from->r[i] = c->r[i];                     /* the running one, as after its call returned */
    from->rip = rd64(c->r[X64_RSP]); from->r[X64_RSP] = c->r[X64_RSP] + 8;
    from->flags = x64_get_flags(c);
    x64_save_fpu(c, from->fpu);
    from->stack_hi = rd64(g_cur->teb + 0x08); from->stack_lo = rd64(g_cur->teb + 0x10);
    for (i = 0; i < 16; i++) c->r[i] = to->r[i];
    c->eip = to->rip;
    x64_set_flags(c, to->flags);
    if (to->fresh) to->fresh = 0; else x64_load_fpu(c, to->fpu);
    wr64(g_cur->teb + 0x08, to->stack_hi); wr64(g_cur->teb + 0x10, to->stack_lo);
    wr64(g_cur->teb + 0x20, to->obj);
    return c->r[X64_RAX];                                              /* api_hook puts this into RAX: the fiber's own */
}
static uint64_t f_DeleteFiber(qwin *w, x64cpu *c, uint64_t *a)
{
    fiber64 *f = fib_of(A(0));
    if (!f) return 0;
    if (rd64(g_cur->teb + 0x20) == A(0)) { g_cur->done = 1; g_cur->exit_code = 0; c->stop = 1; return 0; }   /* itself: the thread ends */
    if (f->stack_mem) { uint64_t b[3] = { f->stack_mem, 0, 0x8000 }; k_VirtualFree(w, c, b); }
    f->used = 0;
    return 0;
}
static uint64_t f_ConvertFiberToThread(qwin *w, x64cpu *c, uint64_t *a)
{
    fiber64 *f = fib_of(rd64(g_cur->teb + 0x20));
    if (!f) { w->last_error = 1281; return 0; }                       /* ERROR_ALREADY_THREAD */
    f->used = 0;
    wr64(g_cur->teb + 0x20, 0);
    return 1;
}
static uint64_t f_IsThreadAFiber(qwin *w, x64cpu *c, uint64_t *a) { return fib_of(rd64(g_cur->teb + 0x20)) != NULL; }
static uint64_t k_TerminateProcess(qwin *w, x64cpu *c, uint64_t *a)
{
    if (A(0) == ~0ull || (uint32_t)A(0) == 0xFFFFFFFFu) {
        qw_log(w, "TerminateProcess(self, %u) from %llx (thread %x)", (unsigned)A(1), (unsigned long long)rd64(c->r[X64_RSP]), g_cur->tid);
        if (w->verbose) log_stack(w, c);
        g_exit = 1; g_exit_code = (int)(uint32_t)A(1); w->exit_code = (uint32_t)A(1); c->stop = 1;
        return 1;
    }
    {   const qhle *e = qw_find_hle("kernel32", "TerminateProcess"); uint32_t a32[16] = { (uint32_t)A(0), (uint32_t)A(1) }, r = e ? e->fn(w, a32) : 0; after_hle(c); return r; }
}
static uint64_t k_ExitThread(qwin *w, x64cpu *c, uint64_t *a) { g_cur->done = 1; g_cur->exit_code = (uint32_t)A(0); c->stop = 1; return 0; }
static uint64_t k_GetLastError(qwin *w, x64cpu *c, uint64_t *a) { return w->last_error; }
static uint64_t k_SetLastError(qwin *w, x64cpu *c, uint64_t *a) { w->last_error = (uint32_t)A(0); return 0; }
static uint64_t k_GetCurrentThreadId(qwin *w, x64cpu *c, uint64_t *a) { return g_cur->tid; }
static uint64_t k_GetCurrentThread(qwin *w, x64cpu *c, uint64_t *a) { return ~1ull; }
static uint64_t k_GetCurrentProcess(qwin *w, x64cpu *c, uint64_t *a) { return ~0ull; }
static uint64_t k_CreateThread(qwin *w, x64cpu *c, uint64_t *a)
{
    t64 *t = new_thread(w, A(2), A(3), (uint32_t)A(1), 0);
    if (!t) { w->last_error = 8; return 0; }
    if (A(5)) wr32(A(5), t->tid);
    if (A(4) & 4) t->waiting = 2;                                  /* CREATE_SUSPENDED */
    return t->handle;
}
static uint64_t k_ResumeThread(qwin *w, x64cpu *c, uint64_t *a) { t64 *t = thread_by_handle(A(0)); if (t && t->waiting == 2) { t->waiting = 0; return 1; } return 0; }
static uint64_t k_GetExitCodeThread(qwin *w, x64cpu *c, uint64_t *a) { t64 *t = thread_by_handle(A(0)); if (!t) return 0; if (A(1)) wr32(A(1), t->done ? t->exit_code : 259); return 1; }
/* is a handle signalled? threads: done; events, mutexes, semaphores, timers: the HLE's state (taken
   when consume); everything else (processes, files, ...): signalled */
static int handle_ready(qwin *w, uint64_t h, int consume)
{
    t64 *t = thread_by_handle(h);
    int r;
    if (t) return t->done;
    r = qw_sync_poll(w, (uint32_t)h, g_cur->tid, consume);
    return r < 0 ? 1 : r;
}
/* a message for this thread's windows waiting (MsgWaitForMultipleObjects) */
static int msg_waiting(qwin *w)
{
    const qhle *e = qw_find_hle("user32", "PeekMessageW");
    uint32_t m = qw_alloc(w, 32), a32[16] = { m, 0, 0, 0, 0 }, r;
    r = e ? e->fn(w, a32) : 0;                                         /* PM_NOREMOVE */
    qw_free(w, m);
    after_hle(&g_cur->c);
    return r != 0;
}
/* WaitFor(Multiple|Single)Object(s)(Ex) and MsgWaitForMultipleObjects(Ex): n handles of 8 bytes at hs;
   it blocks (the call runs again when the thread is picked again) until done or ms passed */
static uint64_t wait_core(qwin *w, x64cpu *c, int n, uint64_t hs, int all, uint32_t ms, int msgs)
{
    int i;
    if (n < 0 || n > 64) { w->last_error = 87; return 0xFFFFFFFFull; }
    if (all) {
        for (i = 0; i < n && handle_ready(w, rd64(hs + (uint64_t)i * 8u), 0); i++) ;
        if (i == n) { for (i = 0; i < n; i++) handle_ready(w, rd64(hs + (uint64_t)i * 8u), 1); g_cur->wake_ms = 0; return 0; }
    } else
        for (i = 0; i < n; i++) if (handle_ready(w, rd64(hs + (uint64_t)i * 8u), 1)) { g_cur->wake_ms = 0; return (uint64_t)i; }
    if (msgs) {                                                        /* the backend's clock on by the real time passed */
        static uint64_t last;
        uint64_t now = now_ms(), el = last ? now - last : 0;
        static int ended;
        last = now;
        if (el && !ended && qw_user_pump(w, (uint32_t)(el > 1000 ? 1000 : el)) < 0) ended = 1;
        after_hle(c);
        if (msg_waiting(w)) { g_cur->wake_ms = 0; return (uint64_t)n; }
    }
    if (!ms || g_depth) { g_cur->wake_ms = 0; return 0x102; }          /* WAIT_TIMEOUT */
    if (!g_cur->wake_ms) g_cur->wake_ms = ms == 0xFFFFFFFFu ? ~0ull : now_ms() + ms;
    else if (g_cur->wake_ms != ~0ull && now_ms() >= g_cur->wake_ms) { g_cur->wake_ms = 0; return 0x102; }
    return block_again(c);
}
static uint64_t wait_handles(qwin *w, x64cpu *c, int n, uint64_t hs, int all, uint32_t ms) { return wait_core(w, c, n, hs, all, ms, 0); }
static uint64_t k_WaitForSingleObject(qwin *w, x64cpu *c, uint64_t *a)
{
    if (handle_ready(w, A(0), 1)) { g_cur->wake_ms = 0; return 0; }
    if (!(uint32_t)A(1) || g_depth) { g_cur->wake_ms = 0; return 0x102; }
    if (!g_cur->wake_ms) g_cur->wake_ms = (uint32_t)A(1) == 0xFFFFFFFFu ? ~0ull : now_ms() + (uint32_t)A(1);
    else if (g_cur->wake_ms != ~0ull && now_ms() >= g_cur->wake_ms) {
        g_cur->wake_ms = 0;
        if ((uint32_t)A(1) >= 10000 && w->verbose) qw_log(w, "WaitForSingleObject(%llx, %u ms) timed out, from %llx (thread %x)", (unsigned long long)A(0), (unsigned)A(1), (unsigned long long)rd64(c->r[X64_RSP]), g_cur->tid);
        return 0x102;
    }
    return block_again(c);
}
static uint64_t k_WaitForMultipleObjectsEx(qwin *w, x64cpu *c, uint64_t *a) { return wait_core(w, c, (int)(uint32_t)A(0), A(1), (int)(uint32_t)A(2), (uint32_t)A(3), 0); }
/* Winsock events are manual-reset events; WSAWaitForMultipleEvents(n, events, waitall, ms, alertable) waits
   like WaitForMultipleObjects (WSA_WAIT_TIMEOUT is WAIT_TIMEOUT). The sockets are in net64.inc. */
static uint32_t hle_call(qwin *w, const char *dll, const char *name, int n, ...);
static uint64_t ws_WSACreateEvent(qwin *w, x64cpu *c, uint64_t *a) { return hle_call(w, "kernel32", "CreateEventW", 4, 0, 1, 0, 0); }
static uint64_t ws_WSACloseEvent(qwin *w, x64cpu *c, uint64_t *a) { return hle_call(w, "kernel32", "CloseHandle", 1, (uint32_t)A(0)); }
static uint64_t ws_WSASetEvent(qwin *w, x64cpu *c, uint64_t *a) { return hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)A(0)); }
static uint64_t ws_WSAResetEvent(qwin *w, x64cpu *c, uint64_t *a) { return hle_call(w, "kernel32", "ResetEvent", 1, (uint32_t)A(0)); }
static uint64_t ws_WSAWaitForMultipleEvents(qwin *w, x64cpu *c, uint64_t *a) { return wait_core(w, c, (int)(uint32_t)A(0), A(1), (int)(uint32_t)A(2), (uint32_t)A(3), 0); }
/* MsgWaitForMultipleObjects(n, handles, waitall, ms, mask); ...Ex(n, handles, ms, mask, flags: MWMO_WAITALL 1) */
static uint64_t u_MsgWaitForMultipleObjects(qwin *w, x64cpu *c, uint64_t *a) { return wait_core(w, c, (int)(uint32_t)A(0), A(1), (int)(uint32_t)A(2), (uint32_t)A(3), 1); }
static uint64_t u_MsgWaitForMultipleObjectsEx(qwin *w, x64cpu *c, uint64_t *a) { return wait_core(w, c, (int)(uint32_t)A(0), A(1), (int)((uint32_t)A(4) & 1), (uint32_t)A(2), 1); }
static uint64_t k_WaitForSingleObjectEx(qwin *w, x64cpu *c, uint64_t *a) { return k_WaitForSingleObject(w, c, a); }
static uint64_t k_WaitForMultipleObjects(qwin *w, x64cpu *c, uint64_t *a) { return wait_handles(w, c, (int)A(0), A(1), (int)A(2), (uint32_t)A(3)); }
static uint64_t k_Sleep(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t ms = (uint32_t)A(0);
    if (g_depth) return 0;
    if (!g_cur->wake_ms) { g_cur->wake_ms = now_ms() + ms; if (!ms) g_cur->wake_ms = now_ms(); return block_again(c); }
    if (now_ms() < g_cur->wake_ms) return block_again(c);
    g_cur->wake_ms = 0;
    return 0;
}
static uint64_t k_SleepEx(qwin *w, x64cpu *c, uint64_t *a) { return k_Sleep(w, c, a); }
static uint64_t k_SwitchToThread(qwin *w, x64cpu *c, uint64_t *a) { if (!g_depth) c->stop = 1; return 1; }
/* ------------------------------------------------------------------ thread pool (Vista+)
 * CreateThreadpoolWork/SubmitThreadpoolWork, TrySubmitThreadpoolCallback and the thread-pool timers
 * each run their callback on a normal cooperative pool thread (new_thread), so the scheduler runs it
 * like any CreateThread thread and it can block and wait. A dummy PTP_CALLBACK_INSTANCE is passed; the
 * ...WhenCallbackReturns helpers act at once (enough for a single callback run). CEF/Chromium (so
 * Spotify) needs these to get past its task-scheduler start-up. */
#define W64_TP_INST   0x7C0DED00u
#define W64_TP_WORK   0x7A000000u
#define W64_TP_TIMER  0x7B000000u
typedef struct { int used, closed; uint64_t cb, ctx; uint32_t last_thr; } tpwork;
typedef struct { int used, armed; uint64_t cb, ctx, next_ms; uint32_t period; } tptimer;
static tpwork  g_tpwork[128];
static tptimer g_tptimer[128];
static t64 *tp_spawn(qwin *w, uint64_t cb, uint64_t ctx, uint32_t work_handle)
{
    t64 *t = new_thread(w, cb, ctx, 0, 0);                            /* new_thread already puts ctx in RCX */
    if (!t) return NULL;
    t->c.r[X64_RCX] = W64_TP_INST;                                    /* PTP_CALLBACK_INSTANCE */
    t->c.r[X64_RDX] = ctx;                                            /* Context */
    t->c.r[X64_R8]  = work_handle;                                    /* PTP_WORK / PTP_TIMER (0 for TrySubmit) */
    return t;
}
static int tp_thread_done(uint32_t h) { if (!h) return 1; { t64 *t = thread_by_handle(h); return !t || t->done; } }
static tpwork *tpwork_of(uint64_t h)
{
    uint32_t x = (uint32_t)h - W64_TP_WORK;
    return ((uint32_t)h >= W64_TP_WORK && x < 128u * 4u && (x & 3) == 0 && g_tpwork[x / 4u].used) ? &g_tpwork[x / 4u] : NULL;
}
static tptimer *tptimer_of(uint64_t h)
{
    uint32_t x = (uint32_t)h - W64_TP_TIMER;
    return ((uint32_t)h >= W64_TP_TIMER && x < 128u * 4u && (x & 3) == 0 && g_tptimer[x / 4u].used) ? &g_tptimer[x / 4u] : NULL;
}
/* CreateThreadpoolWork(pfnwk, pv, pcbe) */
static uint64_t k_CreateThreadpoolWork(qwin *w, x64cpu *c, uint64_t *a)
{
    int i; for (i = 0; i < 128; i++) if (!g_tpwork[i].used) break;
    if (i == 128) { w->last_error = 8; return 0; }
    g_tpwork[i].used = 1; g_tpwork[i].closed = 0; g_tpwork[i].cb = A(0); g_tpwork[i].ctx = A(1); g_tpwork[i].last_thr = 0;
    return W64_TP_WORK + (uint32_t)i * 4u;
}
/* SubmitThreadpoolWork(work): run the work callback on a pool thread */
static uint64_t k_SubmitThreadpoolWork(qwin *w, x64cpu *c, uint64_t *a)
{
    tpwork *k = tpwork_of(A(0)); t64 *t;
    if (!k) return 0;
    t = tp_spawn(w, k->cb, k->ctx, (uint32_t)A(0));
    if (t) k->last_thr = t->handle;
    return 0;
}
/* WaitForThreadpoolWorkCallbacks(work, fCancelPendingCallbacks) */
static uint64_t k_WaitForThreadpoolWorkCallbacks(qwin *w, x64cpu *c, uint64_t *a)
{
    tpwork *k = tpwork_of(A(0));
    if (!k || g_depth || tp_thread_done(k->last_thr)) { if (k) k->last_thr = 0; return 0; }
    return block_again(c);
}
/* CloseThreadpoolWork(work) */
static uint64_t k_CloseThreadpoolWork(qwin *w, x64cpu *c, uint64_t *a)
{
    tpwork *k = tpwork_of(A(0));
    if (k) { k->used = 0; k->closed = 1; }
    return 0;
}
/* TrySubmitThreadpoolCallback(pfns, pv, pcbe): a one-shot SimpleCallback(instance, context) */
static uint64_t k_TrySubmitThreadpoolCallback(qwin *w, x64cpu *c, uint64_t *a)
{
    return tp_spawn(w, A(0), A(1), 0) ? 1 : 0;
}
/* CreateThreadpoolTimer(pfnti, pv, pcbe) */
static uint64_t k_CreateThreadpoolTimer(qwin *w, x64cpu *c, uint64_t *a)
{
    int i; for (i = 0; i < 128; i++) if (!g_tptimer[i].used) break;
    if (i == 128) { w->last_error = 8; return 0; }
    memset(&g_tptimer[i], 0, sizeof g_tptimer[i]);
    g_tptimer[i].used = 1; g_tptimer[i].cb = A(0); g_tptimer[i].ctx = A(1);
    return W64_TP_TIMER + (uint32_t)i * 4u;
}
/* SetThreadpoolTimer(timer, pftDueTime, msPeriod, msWindowLength): pftDueTime is a FILETIME*, a
 * negative value is relative 100 ns units; NULL cancels the timer. ...Ex is the same with a BOOL back. */
static void tp_set_timer(qwin *w, uint64_t *a)
{
    tptimer *k = tptimer_of(A(0));
    if (!k) return;
    if (!A(1)) { k->armed = 0; return; }
    {   int64_t ft = (int64_t)rd64(A(1));
        uint64_t rel = ft < 0 ? (uint64_t)(-ft) / 10000u : 0;        /* relative -> ms from now; absolute -> fire at once */
        k->next_ms = now_ms() + rel; k->period = (uint32_t)A(2); k->armed = 1;
    }
}
static uint64_t k_SetThreadpoolTimer(qwin *w, x64cpu *c, uint64_t *a) { (void)c; tp_set_timer(w, a); return 0; }
static uint64_t k_SetThreadpoolTimerEx(qwin *w, x64cpu *c, uint64_t *a) { tptimer *k = tptimer_of(A(0)); int was = k && k->armed; (void)c; tp_set_timer(w, a); return (uint64_t)(was ? 1 : 0); }
static uint64_t k_IsThreadpoolTimerSet(qwin *w, x64cpu *c, uint64_t *a) { tptimer *k = tptimer_of(A(0)); (void)w; (void)c; return (uint64_t)(k && k->armed ? 1 : 0); }
/* CloseThreadpoolTimer(timer) */
static uint64_t k_CloseThreadpoolTimer(qwin *w, x64cpu *c, uint64_t *a) { tptimer *k = tptimer_of(A(0)); (void)w; (void)c; if (k) { k->used = 0; k->armed = 0; } return 0; }
/* WaitForThreadpoolTimerCallbacks(timer, fCancel): the callbacks run on pool threads, nothing to join */
static uint64_t k_WaitForThreadpoolTimerCallbacks(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
/* run any due timers: called from the scheduler (g_cur is a valid thread, so new_thread can write memory) */
static void tp_poll(qwin *w)
{
    int i;
    for (i = 0; i < 128; i++) {
        tptimer *k = &g_tptimer[i];
        if (!k->used || !k->armed || now_ms() < k->next_ms) continue;
        tp_spawn(w, k->cb, k->ctx, W64_TP_TIMER + (uint32_t)i * 4u);
        if (k->period) k->next_ms = now_ms() + k->period; else k->armed = 0;
    }
}
/* ---- helpers a pool callback may call on its PTP_CALLBACK_INSTANCE (second arg is the object) */
static uint64_t k_CallbackMayRunLong(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 1; }
static uint64_t k_DisassociateCurrentThreadFromCallback(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
static uint64_t k_FreeLibraryWhenCallbackReturns(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }   /* DLLs stay loaded */
static uint64_t k_LeaveCriticalSectionWhenCallbackReturns(qwin *w, x64cpu *c, uint64_t *a) { (void)c; hle_call(w, "kernel32", "LeaveCriticalSection", 1, (uint32_t)A(1)); return 0; }
static uint64_t k_ReleaseMutexWhenCallbackReturns(qwin *w, x64cpu *c, uint64_t *a) { (void)c; hle_call(w, "kernel32", "ReleaseMutex", 1, (uint32_t)A(1)); return 0; }
static uint64_t k_ReleaseSemaphoreWhenCallbackReturns(qwin *w, x64cpu *c, uint64_t *a) { (void)c; hle_call(w, "kernel32", "ReleaseSemaphore", 3, (uint32_t)A(1), 1, 0); return 0; }
static uint64_t k_SetEventWhenCallbackReturns(qwin *w, x64cpu *c, uint64_t *a) { (void)c; hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)A(1)); return 0; }
/* ---- an explicit pool / cleanup group: we have one global pool, so these are just handles we hand back */
static uint64_t k_CreateThreadpool(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0x7D000001u; }
static uint64_t k_SetThreadpoolThreadMaximum(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
static uint64_t k_SetThreadpoolThreadMinimum(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 1; }
static uint64_t k_CloseThreadpool(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
static uint64_t k_CreateThreadpoolCleanupGroup(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0x7E000001u; }
static uint64_t k_CloseThreadpoolCleanupGroupMembers(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
static uint64_t k_CloseThreadpoolCleanupGroup(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
/* ---- I/O completion ports: handles 0x76000000 + 4i, a queue of packets each; GetQueuedCompletionStatus
 * waits like WaitForSingleObject (the cooperative scheduler runs the other threads meanwhile) */
static uint32_t nt_to_win32(uint32_t st);
static void iocp_unbind(uint64_t file);
static int g_iotrace = -1;
#define W64_IOCP_BASE 0x76000000u
#define W64_IOCP_MAX 64
#define W64_IOCP_Q 4096
typedef struct { uint64_t key, ov; uint32_t bytes, status; } iopkt;
static struct { int used; iopkt q[W64_IOCP_Q]; unsigned head, tail; } *g_iocp;
static struct { uint64_t file, port, key; } g_ioassoc[256]; static int g_nioassoc;
static int iocp_idx(uint64_t h) { uint64_t i = (h - W64_IOCP_BASE) / 4u; return g_iocp && h >= W64_IOCP_BASE && !(h & 3) && i < W64_IOCP_MAX && g_iocp[i].used ? (int)i : -1; }
static int iocp_post_st(uint64_t port, uint32_t bytes, uint64_t key, uint64_t ov, uint32_t status)
{
    int i = iocp_idx(port);
    if (i < 0 || g_iocp[i].tail - g_iocp[i].head >= W64_IOCP_Q) return 0;
    g_iocp[i].q[g_iocp[i].tail % W64_IOCP_Q] = (iopkt){ key, ov, bytes, status };
    if (g_iotrace > 0) qw_log(&g_w, "io: post port %llx key %llx ov %llx bytes %u status %x (thread %x)", (unsigned long long)port, (unsigned long long)key, (unsigned long long)ov, bytes, status, g_cur ? g_cur->tid : 0);
    g_iocp[i].tail++;
    return 1;
}
static int iocp_post(uint64_t port, uint32_t bytes, uint64_t key, uint64_t ov) { return iocp_post_st(port, bytes, key, ov, 0); }
/* the port and key a file handle is bound to (overlapped I/O on it completes there) */
static int iocp_of_file(uint64_t file, uint64_t *port, uint64_t *key)
{
    int k;
    for (k = 0; k < g_nioassoc; k++) if (g_ioassoc[k].file == file) { *port = g_ioassoc[k].port; *key = g_ioassoc[k].key; return 1; }
    return 0;
}
static uint64_t k_CreateIoCompletionPort(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t port = A(1);
    int i;
    if (g_iotrace < 0) g_iotrace = getenv("QRX_W64_IOTRACE") != NULL;
    if (g_iotrace) qw_log(w, "io: bind %llx to port %llx key %llx", (unsigned long long)A(0), (unsigned long long)A(1), (unsigned long long)A(2));
    if (!g_iocp) g_iocp = calloc(W64_IOCP_MAX, sizeof *g_iocp);
    if (!port) {
        for (i = 0; i < W64_IOCP_MAX && g_iocp[i].used; i++) ;
        if (i == W64_IOCP_MAX) { w->last_error = 4; return 0; }
        g_iocp[i].used = 1; g_iocp[i].head = g_iocp[i].tail = 0;
        port = W64_IOCP_BASE + (uint32_t)i * 4u;
    } else if (iocp_idx(port) < 0) { w->last_error = 6; return 0; }
    if (A(0) != ~0ull && A(0)) iocp_unbind(A(0));
    if (A(0) != ~0ull && A(0) && g_nioassoc < 256) { g_ioassoc[g_nioassoc].file = A(0); g_ioassoc[g_nioassoc].port = port; g_ioassoc[g_nioassoc].key = A(2); g_nioassoc++; }
    return port;
}
static uint64_t k_PostQueuedCompletionStatus(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!iocp_post(A(0), (uint32_t)A(1), A(2), A(3))) { w->last_error = 6; return 0; }
    return 1;
}
/* 1: a packet; 0: none yet and blocked (the call comes again); -1: timed out */
static int iocp_wait(qwin *w, x64cpu *c, int i, uint32_t ms)
{
    if (g_iocp[i].head != g_iocp[i].tail) { g_cur->wake_ms = 0; return 1; }
    if (!ms || g_depth) { g_cur->wake_ms = 0; return -1; }
    if (!g_cur->wake_ms) g_cur->wake_ms = ms == 0xFFFFFFFFu ? ~0ull : now_ms() + ms;
    else if (g_cur->wake_ms != ~0ull && now_ms() >= g_cur->wake_ms) { g_cur->wake_ms = 0; return -1; }
    return 0;
}
static uint64_t k_GetQueuedCompletionStatus(qwin *w, x64cpu *c, uint64_t *a)
{   /* (port, bytes*, key*, overlapped**, ms) */
    int i = iocp_idx(A(0)), r;
    iopkt p;
    if (i < 0) { w->last_error = 6; if (A(3)) wr64(A(3), 0); return 0; }
    r = iocp_wait(w, c, i, (uint32_t)A(4));
    if (!r) return block_again(c);
    if (r < 0) { if (A(3)) wr64(A(3), 0); w->last_error = 258; return 0; }   /* WAIT_TIMEOUT */
    p = g_iocp[i].q[g_iocp[i].head++ % W64_IOCP_Q];
    if (g_iotrace > 0) qw_log(w, "io: get port %llx key %llx ov %llx bytes %u status %x (thread %x)", (unsigned long long)A(0), (unsigned long long)p.key, (unsigned long long)p.ov, p.bytes, p.status, g_cur->tid);
    if (A(1)) wr32(A(1), p.bytes);
    if (A(2)) wr64(A(2), p.key);
    if (A(3)) wr64(A(3), p.ov);
    if (p.status) { w->last_error = nt_to_win32(p.status); return 0; }   /* a failed operation: FALSE with its packet */
    return 1;
}
static uint64_t k_GetQueuedCompletionStatusEx(qwin *w, x64cpu *c, uint64_t *a)
{   /* (port, OVERLAPPED_ENTRY[], count, removed*, ms, alertable); an entry: key, overlapped, internal, bytes */
    int i = iocp_idx(A(0)), r;
    uint32_t n = 0;
    if (i < 0) { w->last_error = 6; return 0; }
    r = iocp_wait(w, c, i, (uint32_t)A(4));
    if (!r) return block_again(c);
    if (r < 0) { if (A(3)) wr32(A(3), 0); w->last_error = 258; return 0; }
    while (n < (uint32_t)A(2) && g_iocp[i].head != g_iocp[i].tail) {
        iopkt p = g_iocp[i].q[g_iocp[i].head++ % W64_IOCP_Q];
        uint64_t e = A(1) + (uint64_t)n * 32u;
        wr64(e, p.key); wr64(e + 8, p.ov); wr64(e + 16, p.status); wr32(e + 24, p.bytes); wr32(e + 28, 0);
        n++;
    }
    if (A(3)) wr32(A(3), n);
    return 1;
}
static void iocp_unbind(uint64_t file)
{
    int k;
    for (k = 0; k < g_nioassoc; ) if (g_ioassoc[k].file == file) g_ioassoc[k] = g_ioassoc[--g_nioassoc]; else k++;
}
static void iocp_close(uint64_t h)
{
    int i = iocp_idx(h), k;
    if (i < 0) return;
    g_iocp[i].used = 0;
    for (k = 0; k < g_nioassoc; ) if (g_ioassoc[k].port == h) g_ioassoc[k] = g_ioassoc[--g_nioassoc]; else k++;
}
static uint32_t hle_call(qwin *w, const char *dll, const char *name, int n, ...);
static uint32_t tmp32(qwin *w, uint32_t n);
static void tfree(qwin *w, uint32_t p);
#include "pipes.inc"
#include "net64.inc"
/* GetHandleInformation(handle, flags*): no handle here is inheritable or protected; NULL and
 * INVALID_HANDLE_VALUE are not handles. Mojo asks it of the handles that come with a message
 * and drops the channel when the call fails. */
static uint64_t k_GetHandleInformation(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!A(0) || A(0) == ~0ull || !A(1)) { w->last_error = 6; return 0; }
    wr32(A(1), 0);
    return 1;
}
static uint64_t k_CloseHandle(qwin *w, x64cpu *c, uint64_t *a)
{
    t64 *t = thread_by_handle(A(0));
    const qhle *e;
    uint32_t a32[16] = { lo32(w, A(0)) };
    if (t) { if (--t->hrefs <= 0) t->closed = 1; return 1; }
    if (iocp_idx(A(0)) >= 0) { iocp_close(A(0)); return 1; }
    if (pipe_idx(A(0)) >= 0) { pipe_close(w, pipe_idx(A(0))); iocp_unbind(A(0)); return 1; }
    iocp_unbind(A(0));                                               /* the number may come back for another file */
    if ((A(0) & 0xFF000000u) == 0x7A000000u || (A(0) & 0xFF000000u) == 0x7B000000u || A(0) == 0x6F00) return 1;   /* the bridge's keys, tokens, snapshots */
    if (sec_of(A(0))) { sec_close(A(0)); return 1; }                  /* the handle goes; the memory stays (views may outlive it) */
    e = qw_find_hle("kernel32.dll", "CloseHandle");
    if (e && e->fn(w, a32)) return 1;
    if (!A(0) || A(0) == ~0ull) { w->last_error = 6; return 0; }
    return 1;                                                        /* an object the HLE does not track (soft stubs): closed */
}
/* CRITICAL_SECTION, 64-bit layout: DebugInfo, LockCount(+8), RecursionCount(+12), OwningThread(+16), LockSemaphore, SpinCount */
static uint64_t k_InitializeCriticalSection(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < 40; i += 8) wr64(A(0) + (uint64_t)i, 0); wr32(A(0) + 8, 0xFFFFFFFFu); return 1; }
static uint64_t k_InitializeCriticalSectionEx(qwin *w, x64cpu *c, uint64_t *a) { return k_InitializeCriticalSection(w, c, a); }
static uint64_t k_DeleteCriticalSection(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t k_EnterCriticalSection(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t owner = rd64(A(0) + 16);
    if (owner && owner != g_cur->tid && !g_depth) return block_again(c);
    wr64(A(0) + 16, g_cur->tid);
    wr32(A(0) + 12, rd32(A(0) + 12) + 1);
    wr32(A(0) + 8, rd32(A(0) + 8) + 1);
    return 0;
}
static uint64_t k_TryEnterCriticalSection(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t owner = rd64(A(0) + 16);
    if (owner && owner != g_cur->tid) return 0;
    k_EnterCriticalSection(w, c, a);
    return 1;
}
static uint64_t k_LeaveCriticalSection(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t n = rd32(A(0) + 12);
    if (n) n--;
    wr32(A(0) + 12, n);
    wr32(A(0) + 8, rd32(A(0) + 8) - 1);
    if (!n) wr64(A(0) + 16, 0);
    return 0;
}
static uint64_t k_TlsAlloc(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < 64; i++) if (!(g_tls_used[i >> 5] & (1u << (i & 31)))) { g_tls_used[i >> 5] |= 1u << (i & 31); return (uint64_t)i; } return 0xFFFFFFFFull; }
static uint64_t k_TlsFree(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); if (i < 64) g_tls_used[i >> 5] &= ~(1u << (i & 31)); return 1; }
static uint64_t k_TlsGetValue(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); w->last_error = 0; return i < 64 ? rd64(g_cur->teb + 0x1480 + i * 8u) : 0; }
static uint64_t k_TlsSetValue(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); if (i >= 64) return 0; wr64(g_cur->teb + 0x1480 + i * 8u, A(1)); return 1; }
static uint64_t k_GetNativeSystemInfo(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t s = A(0);
    int i;
    for (i = 0; i < 48; i += 8) wr64(s + (uint64_t)i, 0);
    x64_write_mem(c, s, "\x09\x00", 2);                            /* PROCESSOR_ARCHITECTURE_AMD64 */
    wr32(s + 4, 4096); wr64(s + 8, 0x10000); wr64(s + 16, 0x7FFEFFFF); wr64(s + 24, 1); wr32(s + 32, 1); wr32(s + 36, 8664); wr32(s + 40, 0x10000);
    x64_write_mem(c, s + 44, "\x06\x00\x0f\x06", 4);
    return 0;
}
static uint64_t k_GetSystemInfo(qwin *w, x64cpu *c, uint64_t *a) { return k_GetNativeSystemInfo(w, c, a); }
static uint64_t k_VirtualProtect(qwin *w, x64cpu *c, uint64_t *a) { if (A(3)) wr32(A(3), 0x40); return 1; }
static uint64_t k_VirtualQuery(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p = A(0) & ~0xFFFull, e = p, m = A(1);
    int mapped = x64_is_mapped(c, p);
    while (e - p < 0x10000000u && x64_is_mapped(c, e) == mapped) e += 4096;
    if (A(2) < 48) return 0;
    wr64(m, p); wr64(m + 8, mapped ? p : 0); wr32(m + 16, mapped ? 0x40 : 0); wr32(m + 20, 0);
    wr64(m + 24, e - p); wr32(m + 32, mapped ? 0x1000 : 0x10000); wr32(m + 36, mapped ? 0x40 : 1); wr32(m + 40, mapped ? 0x20000 : 0); wr32(m + 44, 0);
    return 48;
}
static uint64_t k_GetProcAddress(qwin *w, x64cpu *c, uint64_t *a)
{
    char name[128];
    int i;
    qmod *q = pe_find_module(w, (uint32_t)A(0));
    if (A(1) >> 16) rdstr(A(1), name, sizeof name); else snprintf(name, sizeof name, "#%u", (unsigned)A(1));
    for (i = 0; i < g_nmod; i++) if (g_mod[i].base == (uint32_t)A(0)) return export_of(&g_mod[i], A(1) >> 16 ? name : NULL, (uint32_t)A(1));
    if (vmod_name(A(0))) return stub_for(w, vmod_name(A(0)), name);
    {   /* an HLE DLL: GetModuleHandle gave its pseudo handle */
        extern const char *qw_hle_module_name(qwin *w, uint32_t h);
        const char *dll = q ? q->name : qw_hle_module_name(w, (uint32_t)A(0));
        uint64_t r;
        if (!dll) { w->last_error = 127; return 0; }
        if (!qw_find_hle(dll, name) && !find_x64_api(dll, name)) {
            if (getenv("QRX_W64_STRICT")) { qw_log(w, "GetProcAddress(%s, %s): not in the HLE", dll, name); w->last_error = 127; return 0; }
            if (w->verbose) qw_log(w, "GetProcAddress(%s, %s): not implemented, a stub that returns 0", dll, name);
        }
        r = stub_for(w, dll, name);
        return r;
    }
}
static uint64_t k_LoadLibraryA(qwin *w, x64cpu *c, uint64_t *a);
/* DLLs that exist only as x64 functions of the bridge (bcryptprimitives, ...): pseudo module handles */
#define W64_VMOD_BASE 0x7C100000u
static char g_vmod[128][32];                    /* pseudo modules at 0x7C100000 + 64 KB each, below the stubs (0x7D000000) */
static int g_nvmod;
static uint64_t vmod_handle(const char *name)
{
    char n[64], *dot;
    int i;
    lower(n, name, sizeof n);
    if ((dot = strchr(n, '.'))) *dot = 0;
    if (!find_x64_api(n, NULL)) {
        /* a Windows DLL nobody here implements: a module whose functions fail softly
           (QRX_W64_STRICT: not there at all) */
        static int strict = -1;
        if (strict < 0) strict = getenv("QRX_W64_STRICT") != NULL;
        if (strict || !*n) return 0;
        if (!strncasecmp(name, "windows.", 8)) { qw_log(&g_w, "LoadLibrary(%s): a WinRT component, not there", name); return 0; }   /* C++/WinRT then reports the class missing */
        qw_log(&g_w, "LoadLibrary(%s): not implemented, its functions return 0", name);
    }
    for (i = 0; i < g_nvmod; i++) if (!strcmp(g_vmod[i], n)) return W64_VMOD_BASE + (uint32_t)i * 0x10000u;
    if (g_nvmod >= 128) return 0;
    snprintf(g_vmod[g_nvmod], sizeof g_vmod[0], "%s", n);
    return W64_VMOD_BASE + (uint32_t)(g_nvmod++) * 0x10000u;
}
static uint64_t vmod_force(const char *name)
{
    char n[64], *dot; int i;
    lower(n, name, sizeof n);
    if ((dot = strchr(n, '.'))) *dot = 0;
    for (i = 0; i < g_nvmod; i++) if (!strcmp(g_vmod[i], n)) return W64_VMOD_BASE + (uint32_t)i * 0x10000u;
    if (g_nvmod >= 128) return 0;
    snprintf(g_vmod[g_nvmod], sizeof g_vmod[0], "%s", n);
    return W64_VMOD_BASE + (uint32_t)(g_nvmod++) * 0x10000u;
}
static const char *vmod_name(uint64_t h) { uint64_t i = (h - W64_VMOD_BASE) / 0x10000u; return h >= W64_VMOD_BASE && i < (uint64_t)g_nvmod && !((h - W64_VMOD_BASE) & 0xFFFF) ? g_vmod[i] : NULL; }
static uint32_t hle_call(qwin *w, const char *dll, const char *name, int n, ...);
static uint64_t guest_strdup(qwin *w, const char *s);
static uint64_t k_GetModuleHandleA(qwin *w, x64cpu *c, uint64_t *a)
{
    char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { lo32(w, A(0)) };
    if (!A(0)) return w->image_base;
    rdstr(A(0), name, sizeof name);
    {   const char *bs = strrchr(name, '\\'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if ((m = module_named(name))) return m->base;
    {   uint64_t vh = vmod_handle(name); char ln[64], *dot; lower(ln, name, sizeof ln); if ((dot = strchr(ln, '.'))) *dot = 0;
        if (vh && !qw_is_hle_dll(name)) { int k; for (k = 0; k < g_nvmod; k++) if (!strcmp(g_vmod[k], ln)) return vh; } }
    e = qw_find_hle("kernel32.dll", "GetModuleHandleA");
    {   uint32_t r = e ? e->fn(w, a32) : 0; win_release(w, 0, 0); after_hle(c); return r; }
}
static uint64_t k_GetModuleHandleW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wn[300]; char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { lo32(w, A(0)) };
    if (!A(0)) return w->image_base;
    rdwstr(A(0), wn, 300); w2a(name, wn, 300);
    {   const char *bs = strrchr(name, '\\'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if ((m = module_named(name))) return m->base;
    {   uint64_t vh = vmod_handle(name); char ln[64], *dot; lower(ln, name, sizeof ln); if ((dot = strchr(ln, '.'))) *dot = 0;
        if (vh && !qw_is_hle_dll(name)) { int k; for (k = 0; k < g_nvmod; k++) if (!strcmp(g_vmod[k], ln)) return vh; } }
    e = qw_find_hle("kernel32.dll", "GetModuleHandleW");
    {   uint32_t r = e ? e->fn(w, a32) : 0; win_release(w, 0, 0); after_hle(c); return r; }
}
static void run_dllmains(qwin *w);
static uint64_t k_LoadLibraryA(qwin *w, x64cpu *c, uint64_t *a)
{
    char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { lo32(w, A(0)) };
    rdstr(A(0), name, sizeof name);
    {   const char *bs = strrchr(name, '\\'); if (!bs) bs = strrchr(name, '/'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if (!strncasecmp(name, "api-ms-win-", 11) || !strncasecmp(name, "kernelbase", 10)) return hle_call(w, "kernel32", "GetModuleHandleA", 1, (uint32_t)guest_strdup(w, "kernel32.dll"));
    if (!qw_is_hle_dll(name) && (m = load_dll(w, name))) { run_dllmains(w); return m->base; }
    if (!qw_is_hle_dll(name)) { uint64_t vh = vmod_handle(name); if (vh) return vh; }
    e = qw_find_hle("kernel32.dll", "LoadLibraryA");
    {   uint32_t r = e ? e->fn(w, a32) : 0;
        win_release(w, 0, 0); after_hle(c);
        if (!r && qw_is_hle_dll(name)) r = (uint32_t)vmod_force(name);   /* the HLE has its functions but no module handle */
        return r; }
}
static uint64_t k_LoadLibraryW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wn[300]; char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { lo32(w, A(0)) };
    rdwstr(A(0), wn, 300); w2a(name, wn, 300);
    {   const char *bs = strrchr(name, '\\'); if (!bs) bs = strrchr(name, '/'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if (!strncasecmp(name, "api-ms-win-", 11) || !strncasecmp(name, "kernelbase", 10)) return hle_call(w, "kernel32", "GetModuleHandleA", 1, (uint32_t)guest_strdup(w, "kernel32.dll"));
    if (!qw_is_hle_dll(name) && (m = load_dll(w, name))) { run_dllmains(w); return m->base; }
    if (!qw_is_hle_dll(name)) { uint64_t vh = vmod_handle(name); if (vh) return vh; }
    e = qw_find_hle("kernel32.dll", "LoadLibraryW");
    {   uint32_t r = e ? e->fn(w, a32) : 0;
        win_release(w, 0, 0); after_hle(c);
        if (!r && qw_is_hle_dll(name)) r = (uint32_t)vmod_force(name);   /* the HLE has its functions but no module handle */
        return r; }
}
static uint64_t k_LoadLibraryExA(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t r = k_LoadLibraryA(w, c, a);
    if (w->trace) { char t[300]; rdstr(A(0), t, sizeof t); qw_log(w, "LoadLibrary(%s) = %llx", t, (unsigned long long)r); }
    return r;
}
static uint64_t k_LoadLibraryExW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t r = k_LoadLibraryW(w, c, a);
    if (w->trace) { wchar16 t[300]; char n[300]; rdwstr(A(0), t, 300); w2a(n, t, 300); qw_log(w, "LoadLibrary(%s) = %llx", n, (unsigned long long)r); }
    return r;
}
static uint64_t k_QueryPerformanceCounter(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), now_ns() / 100u); return 1; }
static uint64_t k_QueryPerformanceFrequency(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 10000000u); return 1; }
static uint64_t k_GetTickCount64(qwin *w, x64cpu *c, uint64_t *a) { return now_ms(); }
/* GetIfTable2(&table): an empty interface table (NumEntries 0) from the process heap; FreeMibTable frees it.
 * (A stub that returned 0 without a table made Chromium read through a null pointer.) */
static uint64_t ip_GetIfTable2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t t;
    if (!A(0)) return 87;                                    /* ERROR_INVALID_PARAMETER */
    if (!(t = hle_call(w, "kernel32", "HeapAlloc", 3, 0x00150000u, 8u, 16u))) return 8;   /* ERROR_NOT_ENOUGH_MEMORY */
    wr64(A(0), t);
    return 0;
}
static uint64_t ip_FreeMibTable(qwin *w, x64cpu *c, uint64_t *a)
{
    if (A(0)) hle_call(w, "kernel32", "HeapFree", 3, 0x00150000u, 0u, (uint32_t)A(0));
    return 0;
}
/* wlanapi: no WLAN service here (ERROR_SERVICE_NOT_ACTIVE), so callers skip it; a stub returning 0 meant
 * success and Chromium read the interface list through a null pointer */
static uint64_t wl_NoService(qwin *w, x64cpu *c, uint64_t *a) { return 1062; }
static uint64_t wl_ok(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
/* KUSER_SHARED_DATA: the read-only page every Windows process has at 0x7FFE0000. Programs read the clocks
 * there directly (GetTickCount and QueryInterruptTime are inlined from it), and the OS version, system root and
 * processor features. The clocks are the program's clock (QRX_W64_TIME_SCALE), the system time the real one;
 * kuser_update writes them again whenever the scheduler picks a thread. */
#define W64_KUSER 0x7FFE0000u
static uint8_t *g_kuser;
static void ksystime(uint8_t *p, uint64_t v)       /* KSYSTEM_TIME: LowPart, High1Time, High2Time */
{
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    p[8] = (uint8_t)hi; p[9] = (uint8_t)(hi >> 8); p[10] = (uint8_t)(hi >> 16); p[11] = (uint8_t)(hi >> 24);   /* High2 first: readers retry while High1 != High2 */
    p[0] = (uint8_t)lo; p[1] = (uint8_t)(lo >> 8); p[2] = (uint8_t)(lo >> 16); p[3] = (uint8_t)(lo >> 24);
    p[4] = (uint8_t)hi; p[5] = (uint8_t)(hi >> 8); p[6] = (uint8_t)(hi >> 16); p[7] = (uint8_t)(hi >> 24);
}
static void kuser_update(void)
{
    struct timespec ts;
    uint64_t ns, ms;
    if (!g_kuser) return;
    ns = now_ns(); ms = ns / 1000000u;
    clock_gettime(CLOCK_REALTIME, &ts);
    g_kuser[0] = (uint8_t)ms; g_kuser[1] = (uint8_t)(ms >> 8); g_kuser[2] = (uint8_t)(ms >> 16); g_kuser[3] = (uint8_t)(ms >> 24);   /* TickCountLow */
    ksystime(g_kuser + 0x008, ns / 100u);                                                      /* InterruptTime (100 ns) */
    ksystime(g_kuser + 0x014, (uint64_t)ts.tv_sec * 10000000u + (uint64_t)ts.tv_nsec / 100u + 116444736000000000ull);   /* SystemTime */
    ksystime(g_kuser + 0x320, ms);                                                             /* TickCount (multiplier 1 << 24: ms) */
}
static void kuser_init(x64cpu *c)
{
    static const char root[] = "C:\\Windows";
    x86page *e;
    uint8_t *p;
    unsigned i;
    int simd = 1;
    if (!x64_map(c, W64_KUSER, 4096, 0) || !(e = x64_page(c, W64_KUSER))) return;
    p = g_kuser = e->mem;
    memset(p, 0, 4096);
#define K32(o, v) do { uint32_t v_ = (uint32_t)(v); p[o] = (uint8_t)v_; p[(o) + 1] = (uint8_t)(v_ >> 8); p[(o) + 2] = (uint8_t)(v_ >> 16); p[(o) + 3] = (uint8_t)(v_ >> 24); } while (0)
    K32(0x004, 1u << 24);                                                    /* TickCountMultiplier */
    K32(0x02C, 0x86648664u);                                                 /* ImageNumberLow/High: AMD64 */
    for (i = 0; root[i]; i++) p[0x030 + i * 2] = (uint8_t)root[i];          /* NtSystemRoot */
    K32(0x260, 19045);                                                       /* NtBuildNumber */
    K32(0x264, 1); p[0x268] = 1;                                             /* NtProductType WinNt, valid */
    p[0x26A] = 9;                                                            /* NativeProcessorArchitecture AMD64 */
    K32(0x26C, 10); K32(0x270, 0);                                           /* NtMajorVersion, NtMinorVersion */
    p[0x274 + 2] = p[0x274 + 3] = p[0x274 + 6] = p[0x274 + 8] = p[0x274 + 10] = p[0x274 + 13] = (uint8_t)simd;   /* ProcessorFeatures: CX8, MMX, SSE, RDTSC, SSE2, SSE3 */
    K32(0x2E8, 2u << 20);                                                    /* NumberOfPhysicalPages: 8 GB */
    K32(0x300, 10000000u);                                                   /* QpcFrequency (as QueryPerformanceFrequency) */
    K32(0x3C0, 4);                                                           /* ActiveProcessorCount */
#undef K32
    kuser_update();
}
static uint64_t k_GetSystemTimeAsFileTime(qwin *w, x64cpu *c, uint64_t *a)
{
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    wr64(A(0), (uint64_t)ts.tv_sec * 10000000u + (uint64_t)ts.tv_nsec / 100u + 116444736000000000ull);
    return 0;
}

/* ---- msvcrt for x64: pointers in tables are 8 bytes, varargs are 8-byte slots */
static uint64_t g_argv, g_envp, g_iob, g_errno_cell, g_lconv;
static int g_argc;
static uint64_t g_onexit[64];
static int g_nonexit;
static int g_argc_main; static char **g_argv_main;
static uint64_t guest_strdup(qwin *w, const char *s) { uint32_t n = (uint32_t)strlen(s) + 1, p = qw_alloc(w, n); x64_write_mem(&g_cur->c, p, s, n); return p; }
static uint64_t m_getmainargs(qwin *w, x64cpu *c, uint64_t *a)
{
    int i;
    if (!g_argv) {
        g_argc = g_argc_main;
        g_argv = qw_alloc(w, (uint32_t)(g_argc + 1) * 8u);
        g_envp = qw_alloc(w, 8);
        after_hle(c);
        for (i = 0; i < g_argc; i++) wr64(g_argv + (uint64_t)i * 8u, guest_strdup(w, g_argv_main[i]));
        wr64(g_argv + (uint64_t)g_argc * 8u, 0); wr64(g_envp, 0);
    }
    wr32(A(0), (uint32_t)g_argc); wr64(A(1), g_argv); wr64(A(2), g_envp);
    return 0;
}
static uint64_t m_wgetmainargs(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint64_t wargv, wenvp;
    int i, k;
    if (!wargv) {
        wargv = qw_alloc(w, (uint32_t)(g_argc_main + 1) * 8u); wenvp = qw_alloc(w, 8);
        after_hle(c);
        for (i = 0; i < g_argc_main; i++) {
            uint32_t n = (uint32_t)strlen(g_argv_main[i]) + 1, p = qw_alloc(w, n * 2u);
            after_hle(c);
            for (k = 0; k < (int)n; k++) x64_write_mem(c, p + (uint32_t)k * 2u, (const uint8_t[2]){ (uint8_t)g_argv_main[i][k], 0 }, 2);
            wr64(wargv + (uint64_t)i * 8u, p);
        }
        wr64(wargv + (uint64_t)g_argc_main * 8u, 0); wr64(wenvp, 0);
    }
    wr32(A(0), (uint32_t)g_argc_main); wr64(A(1), wargv); wr64(A(2), wenvp);
    return 0;
}
static uint64_t m_iob_func(qwin *w, x64cpu *c, uint64_t *a) { if (!g_iob) { g_iob = qw_alloc(w, 3 * 48); after_hle(c); } return g_iob; }
static uint64_t m_acrt_iob_func(qwin *w, x64cpu *c, uint64_t *a) { return m_iob_func(w, c, a) + A(0) * 48u; }
static FILE *host_file(uint64_t f)
{
    if (g_iob && f == g_iob + 48) return stdout;
    if (g_iob && f == g_iob + 96) return stderr;
    if (g_iob && f == g_iob) return stdin;
    return NULL;
}
static uint64_t m_initterm(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p;
    for (p = A(0); p < A(1); p += 8) { uint64_t fn = rd64(p); if (fn) call64(w, fn, 0, NULL); if (g_exit) break; }
    return 0;
}
static uint64_t m_initterm_e(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p;
    for (p = A(0); p < A(1); p += 8) { uint64_t fn = rd64(p), r; if (fn && (r = (uint32_t)call64(w, fn, 0, NULL)) != 0) return r; if (g_exit) break; }
    return 0;
}
static uint64_t m_onexit(qwin *w, x64cpu *c, uint64_t *a) { if (g_nonexit < 64) g_onexit[g_nonexit++] = A(0); return A(0); }
static uint64_t m_atexit(qwin *w, x64cpu *c, uint64_t *a) { if (g_nonexit < 64) g_onexit[g_nonexit++] = A(0); return 0; }
static void run_onexit(qwin *w) { while (g_nonexit > 0) { uint64_t f = g_onexit[--g_nonexit]; int ex = g_exit; g_exit = 0; call64(w, f, 0, NULL); g_exit = ex; } }
static uint64_t m_exit(qwin *w, x64cpu *c, uint64_t *a) { run_onexit(w); fflush(stdout); return k_ExitProcess(w, c, a); }
static uint64_t m_cexit(qwin *w, x64cpu *c, uint64_t *a) { run_onexit(w); fflush(stdout); return 0; }
static uint64_t m_abort(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[1] = { 3 }; qw_log(w, "abort()"); return k_ExitProcess(w, c, b); }
static uint64_t m_amsg_exit(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[1] = { 255 }; qw_log(w, "_amsg_exit(%u)", (unsigned)A(0)); return k_ExitProcess(w, c, b); }
static uint64_t m_nop(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t m_one(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t m_errno(qwin *w, x64cpu *c, uint64_t *a) { if (!g_errno_cell) { g_errno_cell = qw_alloc(w, 8); after_hle(c); } return g_errno_cell; }
static uint64_t m_localeconv(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!g_lconv) {
        uint64_t dot, empty;
        int i;
        g_lconv = qw_alloc(w, 160); after_hle(c);
        dot = guest_strdup(w, "."); empty = guest_strdup(w, "");
        for (i = 0; i < 10; i++) wr64(g_lconv + (uint64_t)i * 8u, i == 0 ? dot : empty);
        for (i = 80; i < 160; i += 8) wr64(g_lconv + (uint64_t)i, 0x7F7F7F7F7F7F7F7Full);
    }
    return g_lconv;
}
static uint64_t m_signal(qwin *w, x64cpu *c, uint64_t *a) { return 0; }

/* printf family: a host formatter over 8-byte argument slots */
typedef struct { uint64_t regs[4]; int nreg, ri; uint64_t mem; } argsrc;
static uint64_t next_arg(argsrc *s) { if (s->ri < s->nreg) return s->regs[s->ri++]; { uint64_t v = rd64(s->mem); s->mem += 8; return v; } }
static int format(qwin *w, char *out, size_t max, uint64_t fmt, argsrc *as, int wide)
{
    size_t o = 0;
    uint64_t p = fmt;
    char spec[32], tmp[512];
    for (;;) {
        unsigned ch = wide ? (unsigned)(x64_rd32(&g_cur->c, p) & 0xFFFF) : (unsigned)(x64_rd32(&g_cur->c, p) & 0xFF);
        int k = 0, len64 = 0, lng = 0, star;
        p += wide ? 2 : 1;
        if (!ch) break;
        if (ch != '%') { if (o + 1 < max) out[o++] = (char)ch; continue; }
        spec[k++] = '%';
        for (;;) {
            ch = wide ? (unsigned)(x64_rd32(&g_cur->c, p) & 0xFFFF) : (unsigned)(x64_rd32(&g_cur->c, p) & 0xFF);
            star = ch == '*';
            if (strchr("-+ #0123456789.", (int)ch) && ch) { if (k < 20) spec[k++] = (char)ch; p += wide ? 2 : 1; continue; }
            if (star) { k += snprintf(spec + k, sizeof spec - (size_t)k, "%d", (int)next_arg(as)); p += wide ? 2 : 1; continue; }
            if (ch == 'l') { lng++; p += wide ? 2 : 1; if (lng >= 2) len64 = 1; continue; }
            if (ch == 'h' || ch == 'j' || ch == 't') { p += wide ? 2 : 1; continue; }
            if (ch == 'z' || ch == 'L') { len64 = 1; p += wide ? 2 : 1; continue; }
            if (ch == 'I') {
                unsigned c2 = (x64_rd32(&g_cur->c, p + (wide ? 2 : 1)) & 0xFF);
                if (c2 == '6') { len64 = 1; p += wide ? 6 : 3; }
                else if (c2 == '3') p += wide ? 6 : 3;
                else { len64 = 1; p += wide ? 2 : 1; }
                continue;
            }
            break;
        }
        p += wide ? 2 : 1;
        spec[k] = 0;
        tmp[0] = 0;
        switch (ch) {
        case 'd': case 'i': { long long v = len64 ? (long long)next_arg(as) : (long long)(int32_t)next_arg(as); strcat(spec, "lld"); snprintf(tmp, sizeof tmp, spec, v); break; }
        case 'u': case 'x': case 'X': case 'o': { unsigned long long v = len64 ? next_arg(as) : (uint32_t)next_arg(as); char cc[4] = { 'l', 'l', (char)ch, 0 }; strcat(spec, cc); snprintf(tmp, sizeof tmp, spec, v); break; }
        case 'p': snprintf(tmp, sizeof tmp, "%016llX", (unsigned long long)next_arg(as)); break;
        case 'c': case 'C': { int v = (int)next_arg(as); spec[k] = 'c'; spec[k + 1] = 0; snprintf(tmp, sizeof tmp, spec, v); break; }
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': {
            uint64_t bits = next_arg(as); double d; memcpy(&d, &bits, 8); spec[k] = (char)ch; spec[k + 1] = 0; snprintf(tmp, sizeof tmp, spec, d); break; }
        case 's': case 'S': {
            uint64_t sp = next_arg(as);
            char sv[400];
            int ws = (ch == 's') == !!wide; if (lng) ws = 1;
            if (!sp) snprintf(sv, sizeof sv, "(null)");
            else if (ws) { wchar16 wb[400]; rdwstr(sp, wb, 400); w2a(sv, wb, 400); }
            else rdstr(sp, sv, sizeof sv);
            spec[k] = 's'; spec[k + 1] = 0; snprintf(tmp, sizeof tmp, spec, sv); break; }
        case 'n': next_arg(as); break;
        case '%': snprintf(tmp, sizeof tmp, "%%"); break;
        default: snprintf(tmp, sizeof tmp, "%%%c", (char)ch); break;
        }
        {   size_t L = strlen(tmp); if (o + L >= max) L = max - o - 1; memcpy(out + o, tmp, L); o += L; }
    }
    out[o] = 0;
    return (int)o;
}
static uint64_t put_file(qwin *w, uint64_t f, const char *s, size_t n)
{
    FILE *h = host_file(f);
    if (h) { fwrite(s, 1, n, h); if (h == stderr) fflush(h); return n; }
    {   const qhle *e = qw_find_hle("msvcrt.dll", "fwrite");       /* a real FILE of the HLE (fopen) */
        uint32_t buf = qw_alloc(w, (uint32_t)n + 1), a32[16] = { buf, 1, (uint32_t)n, (uint32_t)f }, r;
        x86_write_mem(&w->cpu, buf, s, (uint32_t)n);
        r = e ? e->fn(w, a32) : 0;
        qw_free(w, buf);
        return r;
    }
}
static uint64_t m_vfprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { 0 }, 0, 0, A(2) }; int n = format(w, b, sizeof b, A(1), &s, 0); put_file(w, A(0), b, (size_t)n); return (uint64_t)n; }
static uint64_t m_fprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { A(2), A(3) }, 2, 0, c->r[X64_RSP] + 0x28 }; int n = format(w, b, sizeof b, A(1), &s, 0); put_file(w, A(0), b, (size_t)n); return (uint64_t)n; }
static uint64_t m_printf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { A(1), A(2), A(3) }, 3, 0, c->r[X64_RSP] + 0x28 }; int n = format(w, b, sizeof b, A(0), &s, 0); m_iob_func(w, c, a); put_file(w, g_iob + 48, b, (size_t)n); return (uint64_t)n; }
static uint64_t m_vprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { 0 }, 0, 0, A(1) }; int n = format(w, b, sizeof b, A(0), &s, 0); m_iob_func(w, c, a); put_file(w, g_iob + 48, b, (size_t)n); return (uint64_t)n; }
static uint64_t m_sprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { A(2), A(3) }, 2, 0, c->r[X64_RSP] + 0x28 }; int n = format(w, b, sizeof b, A(1), &s, 0); x64_write_mem(c, A(0), b, (uint64_t)n + 1); return (uint64_t)n; }
static uint64_t m_snprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { A(3) }, 1, 0, c->r[X64_RSP] + 0x28 }; int n = format(w, b, sizeof b, A(2), &s, 0); if (A(1)) { uint64_t m = (uint64_t)n < A(1) ? (uint64_t)n : A(1) - 1; x64_write_mem(c, A(0), b, m); wr32(A(0) + m, rd32(A(0) + m) & 0xFFFFFF00u); } return (uint64_t)n; }
static uint64_t m_vsnprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { 0 }, 0, 0, A(3) }; int n = format(w, b, sizeof b, A(2), &s, 0); if (A(1)) { uint64_t m = (uint64_t)n < A(1) ? (uint64_t)n : A(1) - 1; x64_write_mem(c, A(0), b, m); wr32(A(0) + m, rd32(A(0) + m) & 0xFFFFFF00u); } return (uint64_t)n; }
static uint64_t m_vsprintf(qwin *w, x64cpu *c, uint64_t *a) { static char b[16384]; argsrc s = { { 0 }, 0, 0, A(2) }; int n = format(w, b, sizeof b, A(1), &s, 0); x64_write_mem(c, A(0), b, (uint64_t)n + 1); return (uint64_t)n; }
static uint64_t m_fwrite(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t n = A(1) * A(2);
    char *b;
    if (!host_file(A(3))) { const qhle *e = qw_find_hle("msvcrt.dll", "fwrite"); uint32_t a32[16] = { (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3) }; return e ? e->fn(w, a32) : 0; }
    if (!(b = (char *)malloc(n + 1))) return 0;
    x64_read_mem(c, A(0), b, n);
    put_file(w, A(3), b, n);
    free(b);
    return A(1) ? A(2) : 0;
}
static uint64_t m_fputc(qwin *w, x64cpu *c, uint64_t *a) { char ch = (char)A(0); put_file(w, A(1), &ch, 1); return A(0) & 0xFF; }
static uint64_t m_fputs(qwin *w, x64cpu *c, uint64_t *a) { char s[4096]; rdstr(A(0), s, sizeof s); put_file(w, A(1), s, strlen(s)); return 0; }
static uint64_t m_puts(qwin *w, x64cpu *c, uint64_t *a) { char s[4096]; rdstr(A(0), s, sizeof s); fputs(s, stdout); fputc('\n', stdout); return 0; }
static uint64_t m_putchar(qwin *w, x64cpu *c, uint64_t *a) { fputc((int)A(0), stdout); return A(0) & 0xFF; }
static uint64_t m_fflush(qwin *w, x64cpu *c, uint64_t *a) { FILE *h = host_file(A(0)); if (h || !A(0)) fflush(h ? h : stdout); return 0; }
static uint64_t m_setvbuf(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t m_mb_cur_max(qwin *w, x64cpu *c, uint64_t *a) { return 1; }

/* ---- structures with pointers and handles: 64-bit layout <-> the HLE's 32-bit layout */
static uint32_t hle_call(qwin *w, const char *dll, const char *name, int n, ...)
{
    const qhle *e = qw_find_hle(dll, name);
    uint32_t a32[16] = { 0 }, r;
    va_list ap;
    int i;
    va_start(ap, n);
    for (i = 0; i < n && i < 16; i++) a32[i] = va_arg(ap, uint32_t);
    va_end(ap);
    if (!e) { qw_log(w, "HLE has no %s!%s", dll, name); return 0; }
    r = e->fn(w, a32);
    after_hle(&g_cur->c);
    return r;
}
static uint32_t tmp32(qwin *w, uint32_t n) { uint32_t p = qw_alloc(w, n); after_hle(&g_cur->c); return p; }
static void tfree(qwin *w, uint32_t p) { qw_free(w, p); after_hle(&g_cur->c); }
#define R64(a) rd64(a)
#define R32(a) rd32(a)
#define W32(a, v) wr32((a), (uint32_t)(v))
#define W64(a, v) wr64((a), (uint64_t)(v))
/* WNDCLASS: style, proc, clsextra, wndextra, inst, icon, cursor, brush, menu, class */
static void wndclass_to32(uint64_t s, uint32_t d, int ex)
{
    uint64_t o = ex ? 8 : 0;                                        /* WNDCLASSEX: cbSize(4) style(4) first */
    uint32_t q = ex ? 8 : 4;
    if (ex) { W32(d, 48); W32(d + 4, R32(s + 4)); } else W32(d, R32(s));
    W32(d + q, R64(s + 8 + (ex ? 0 : 0)));                          /* lpfnWndProc at +8 in both 64-bit forms */
    W32(d + q + 4, R32(s + 16)); W32(d + q + 8, R32(s + 20));
    W32(d + q + 12, R64(s + 24)); W32(d + q + 16, R64(s + 32)); W32(d + q + 20, R64(s + 40));
    W32(d + q + 24, R64(s + 48)); W32(d + q + 28, R64(s + 56)); W32(d + q + 32, R64(s + 64));
    if (ex) W32(d + 44, R64(s + 72));
    (void)o;
}
static uint64_t u_RegisterClassW(qwin *w, x64cpu *c, uint64_t *a) { uint32_t t = tmp32(w, 48), r; wndclass_to32(A(0), t, 0); r = hle_call(w, "user32", "RegisterClassW", 1, t); tfree(w, t); return r; }
static uint64_t u_RegisterClassA(qwin *w, x64cpu *c, uint64_t *a) { uint32_t t = tmp32(w, 48), r; wndclass_to32(A(0), t, 0); r = hle_call(w, "user32", "RegisterClassA", 1, t); tfree(w, t); return r; }
static uint64_t u_RegisterClassExW(qwin *w, x64cpu *c, uint64_t *a) { uint32_t t = tmp32(w, 48), r; wndclass_to32(A(0), t, 1); r = hle_call(w, "user32", "RegisterClassExW", 1, t); tfree(w, t); return r; }
static uint64_t u_RegisterClassExA(qwin *w, x64cpu *c, uint64_t *a) { uint32_t t = tmp32(w, 48), r; wndclass_to32(A(0), t, 1); r = hle_call(w, "user32", "RegisterClassExA", 1, t); tfree(w, t); return r; }
/* MSG: hwnd(8) message(4) wParam(8, at 16) lParam(8, at 24) time(4, at 32) pt(8, at 36) | 32-bit: 7 dwords */
static void msg_to64(uint32_t s, uint64_t d)
{
    W64(d, R32(s)); W32(d + 8, R32(s + 4)); W32(d + 12, 0); W64(d + 16, R32(s + 8)); W64(d + 24, (uint64_t)(int64_t)(int32_t)R32(s + 12));
    W32(d + 32, R32(s + 16)); W32(d + 36, R32(s + 20)); W32(d + 40, R32(s + 24)); W32(d + 44, 0);
}
static void msg_to32(uint64_t s, uint32_t d)
{
    W32(d, R64(s)); W32(d + 4, R32(s + 8)); W32(d + 8, R64(s + 16)); W32(d + 12, R64(s + 24)); W32(d + 16, R32(s + 32)); W32(d + 20, R32(s + 36)); W32(d + 24, R32(s + 40));
}
static int others_alive(void) { int i; for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && !g_thr[i].done && &g_thr[i] != g_cur && g_thr[i].waiting != 2) return 1; return 0; }
static uint64_t u_GetMessage(qwin *w, x64cpu *c, uint64_t *a, const char *name)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c);
    if (!g_depth && others_alive()) {                                /* other threads work: look, and give way when empty */
        r = hle_call(w, "user32", name[10] == 'W' ? "PeekMessageW" : "PeekMessageA", 5, t, (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3), 1);
        if (!r) { tfree(w, t); return block_again(c); }
        msg_to64(t, A(0));
        tfree(w, t);
        return rd32(A(0) + 8) == 0x12 ? 0 : 1;                       /* WM_QUIT */
    }
    r = hle_call(w, "user32", name, 4, t, (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3));
    if (!g_exit && !c->stop) msg_to64(t, A(0));
    tfree(w, t);
    return r == 0xFFFFFFFFu ? ~0ull : r;
}
static uint64_t u_GetMessageW(qwin *w, x64cpu *c, uint64_t *a) { return u_GetMessage(w, c, a, "GetMessageW"); }
static uint64_t u_GetMessageA(qwin *w, x64cpu *c, uint64_t *a) { return u_GetMessage(w, c, a, "GetMessageA"); }
static uint64_t u_PeekMessage(qwin *w, x64cpu *c, uint64_t *a, const char *name)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c);
    r = hle_call(w, "user32", name, 5, t, (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3), (uint32_t)A(4));
    if (r) msg_to64(t, A(0));
    tfree(w, t);
    return r;
}
static uint64_t u_PeekMessageW(qwin *w, x64cpu *c, uint64_t *a) { return u_PeekMessage(w, c, a, "PeekMessageW"); }
static uint64_t u_PeekMessageA(qwin *w, x64cpu *c, uint64_t *a) { return u_PeekMessage(w, c, a, "PeekMessageA"); }
static uint64_t u_msgcall(qwin *w, x64cpu *c, uint64_t *a, const char *name)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c);
    msg_to32(A(0), t);
    r = hle_call(w, "user32", name, 1, t);
    tfree(w, t);
    return r;
}
static uint64_t u_TranslateMessage(qwin *w, x64cpu *c, uint64_t *a) { return u_msgcall(w, c, a, "TranslateMessage"); }
static uint64_t u_DispatchMessageW(qwin *w, x64cpu *c, uint64_t *a) { return u_msgcall(w, c, a, "DispatchMessageW"); }
static uint64_t u_DispatchMessageA(qwin *w, x64cpu *c, uint64_t *a) { return u_msgcall(w, c, a, "DispatchMessageA"); }
static uint64_t u_IsDialogMessageW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c); msg_to32(A(1), t);
    r = hle_call(w, "user32", "IsDialogMessageW", 2, (uint32_t)A(0), t);
    tfree(w, t);
    return r;
}
static uint64_t u_TranslateAcceleratorW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c); msg_to32(A(2), t);
    r = hle_call(w, "user32", "TranslateAcceleratorW", 3, (uint32_t)A(0), (uint32_t)A(1), t);
    tfree(w, t);
    return r;
}
/* PAINTSTRUCT: hdc(8) fErase(4) rcPaint(16) fRestore fIncUpdate rgbReserved[32] | 32-bit: hdc(4) ... */
static uint64_t u_BeginPaint(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t t = tmp32(w, 64), r, i;
    r = hle_call(w, "user32", "BeginPaint", 2, (uint32_t)A(0), t);
    W64(A(1), R32(t));
    for (i = 4; i < 64; i += 4) W32(A(1) + 4 + i, R32(t + i));
    tfree(w, t);
    return r;
}
static uint64_t u_EndPaint(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t t = tmp32(w, 64), r, i;
    W32(t, R64(A(1)));
    for (i = 4; i < 64; i += 4) W32(t + i, R32(A(1) + 4 + i));
    r = hle_call(w, "user32", "EndPaint", 2, (uint32_t)A(0), t);
    tfree(w, t);
    return r;
}
/* STARTUPINFO: 104 bytes, pointers at 8, 16, 24 and handles at 80, 88, 96 */
static uint64_t k_GetStartupInfo(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t s = A(0);
    int i;
    for (i = 0; i < 104; i += 8) W64(s + (uint64_t)i, 0);
    W32(s, 104);
    W64(s + 80, ~(uint64_t)9); W64(s + 88, ~(uint64_t)10); W64(s + 96, ~(uint64_t)11);   /* STD_INPUT/OUTPUT/ERROR handles */
    return 0;
}
/* wsprintf: cdecl varargs */
static uint64_t u_wsprintfW(qwin *w, x64cpu *c, uint64_t *a)
{
    static char b[4096];
    wchar16 wb[1025];
    argsrc s = { { A(2), A(3) }, 2, 0, c->r[X64_RSP] + 0x28 };
    int n = format(w, b, 1025, A(1), &s, 1);
    a2w(wb, b, 1025);
    wrwstr(A(0), wb, 1025);
    return (uint64_t)n;
}
static uint64_t u_wsprintfA(qwin *w, x64cpu *c, uint64_t *a)
{
    static char b[4096];
    argsrc s = { { A(2), A(3) }, 2, 0, c->r[X64_RSP] + 0x28 };
    int n = format(w, b, 1025, A(1), &s, 0);
    x64_write_mem(c, A(0), b, (uint64_t)n + 1);
    return (uint64_t)n;
}
static uint64_t u_wvsprintfW(qwin *w, x64cpu *c, uint64_t *a)
{
    static char b[4096];
    wchar16 wb[1025];
    argsrc s = { { 0 }, 0, 0, A(2) };
    int n = format(w, b, 1025, A(1), &s, 1);
    a2w(wb, b, 1025);
    wrwstr(A(0), wb, 1025);
    return (uint64_t)n;
}

/* ---- more kernel32 for the MSVC runtime and installers */
static uint64_t k_FlsAlloc(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < 128; i++) if (!(g_fls_used[i >> 5] & (1u << (i & 31)))) { g_fls_used[i >> 5] |= 1u << (i & 31); return (uint64_t)i; } return 0xFFFFFFFFull; }
static uint64_t k_FlsFree(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); if (i < 128) g_fls_used[i >> 5] &= ~(1u << (i & 31)); return 1; }
static uint64_t k_FlsGetValue(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); return i < 128 ? g_cur->fls[i] : 0; }
static uint64_t k_FlsSetValue(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); if (i >= 128) return 0; g_cur->fls[i] = A(1); return 1; }
static uint64_t k_RtlPcToFileHeader(qwin *w, x64cpu *c, uint64_t *a)
{
    int i;
    for (i = 0; i < g_nmod; i++) if (A(0) >= g_mod[i].base && A(0) < (uint64_t)g_mod[i].base + g_mod[i].size) { wr64(A(1), g_mod[i].base); return g_mod[i].base; }
    wr64(A(1), 0);
    return 0;
}
static uint64_t k_VerSetConditionMask(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t m = A(0);
    uint32_t type = (uint32_t)A(1), op = (uint32_t)A(2) & 7;
    int bit;
    for (bit = 0; bit < 8; bit++) if (type & (1u << bit)) m |= (uint64_t)op << (bit * 3);
    return m;
}
static uint64_t k_FormatMessageW(qwin *w, x64cpu *c, uint64_t *a)
{
    /* flags, source, id, lang, buffer, size, args: system messages as "Error N" */
    char t[64];
    wchar16 wt[64];
    uint32_t n, buf;
    snprintf(t, sizeof t, "Error %u\r\n", (unsigned)A(2));
    a2w(wt, t, 64);
    n = (uint32_t)wlen16(wt);
    if (A(0) & 0x100) {                                            /* FORMAT_MESSAGE_ALLOCATE_BUFFER: pointer into *lpBuffer */
        buf = tmp32(w, (n + 1) * 2u);
        qw_wr_wstr(w, buf, wt, 64);
        wr64(A(4), buf);
        return n;
    }
    if (A(5) <= n) { w->last_error = 122; return 0; }
    wrwstr(A(4), wt, (int)A(5));
    return n;
}
static uint64_t k_FormatMessageA(qwin *w, x64cpu *c, uint64_t *a)
{
    char t[64];
    uint32_t n, buf;
    snprintf(t, sizeof t, "Error %u\r\n", (unsigned)A(2));
    n = (uint32_t)strlen(t);
    if (A(0) & 0x100) { buf = tmp32(w, n + 1); x64_write_mem(c, buf, t, n + 1); wr64(A(4), buf); return n; }
    if (A(5) <= n) { w->last_error = 122; return 0; }
    x64_write_mem(c, A(4), t, n + 1);
    return n;
}
static uint64_t k_OpenProcess(qwin *w, x64cpu *c, uint64_t *a) { if ((uint32_t)A(2) == 0x10) return ~0ull; w->last_error = 87; return 0; }
static uint64_t k_GetCurrentProcessId(qwin *w, x64cpu *c, uint64_t *a) { return 0x10; }
static uint64_t g_snap_pos;
static uint64_t k_CreateToolhelp32Snapshot(qwin *w, x64cpu *c, uint64_t *a) { g_snap_pos = 0; return 0x6F00; }
/* PROCESSENTRY32W: size, usage, pid, (pad), heap id (8), module id, threads, parent, priority, flags, exe[260] */
static uint64_t k_Process32FirstW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t e = A(1);
    const char *b = strrchr(w->exe_path, '/');
    wchar16 n[260];
    int i;
    b = b ? b + 1 : w->exe_path;
    for (i = 4; i < 44; i += 4) wr32(e + (uint64_t)i, 0);
    wr32(e + 8, 0x10); wr32(e + 28, 1); wr32(e + 32, 4); wr32(e + 36, 8);
    a2w(n, b, 260);
    wrwstr(e + 44, n, 260);
    g_snap_pos = 1;
    return 1;
}
static uint64_t k_Process32NextW(qwin *w, x64cpu *c, uint64_t *a) { w->last_error = 18; return 0; }
static uint64_t k_InitOnceBeginInitialize(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t v = rd64(A(0));
    if ((v & 3) == 2) { if (A(2)) wr32(A(2), 0); if (A(3)) wr64(A(3), v & ~3ull); return 1; }
    if ((v & 3) == 1 && !g_depth) return block_again(c);           /* another thread initialises */
    if (A(1) & 2) { if (A(2)) wr32(A(2), 1); return 1; }           /* INIT_ONCE_CHECK_ONLY */
    wr64(A(0), 1);
    if (A(2)) wr32(A(2), 1);
    return 1;
}
static uint64_t k_InitOnceComplete(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), (A(1) & 4) ? 0 : (A(2) & ~3ull) | 2); return 1; }   /* INIT_ONCE_INIT_FAILED: back to 0 */
static uint64_t k_InitOnceExecuteOnce(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t v = rd64(A(0)), args[3], ctx = 0, r;
    if ((v & 3) == 2) { if (A(3)) wr64(A(3), v & ~3ull); return 1; }
    wr64(A(0), 1);
    {   uint32_t cell = tmp32(w, 8); wr64(cell, 0); args[0] = A(0); args[1] = A(2); args[2] = cell; r = call64(w, A(1), 3, args); ctx = rd64(cell); tfree(w, cell); }
    wr64(A(0), (uint32_t)r ? (ctx & ~3ull) | 2 : 0);
    if (A(3)) wr64(A(3), ctx);
    return (uint32_t)r ? 1 : 0;
}
/* SRW lock: 0 free, tid<<1|1 exclusive, n<<1 n shared owners */
static uint64_t k_AcquireSRWLockExclusive(qwin *w, x64cpu *c, uint64_t *a) { if (rd64(A(0)) && !g_depth) return block_again(c); wr64(A(0), ((uint64_t)g_cur->tid << 1) | 1); return 0; }
static uint64_t k_TryAcquireSRWLockExclusive(qwin *w, x64cpu *c, uint64_t *a) { if (rd64(A(0))) return 0; wr64(A(0), ((uint64_t)g_cur->tid << 1) | 1); return 1; }
static uint64_t k_ReleaseSRWLockExclusive(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 0); return 0; }
static uint64_t k_AcquireSRWLockShared(qwin *w, x64cpu *c, uint64_t *a) { uint64_t v = rd64(A(0)); if ((v & 1) && !g_depth) return block_again(c); wr64(A(0), (v & 1) ? 2 : v + 2); return 0; }
static uint64_t k_TryAcquireSRWLockShared(qwin *w, x64cpu *c, uint64_t *a) { uint64_t v = rd64(A(0)); if (v & 1) return 0; wr64(A(0), v + 2); return 1; }
static uint64_t k_ReleaseSRWLockShared(qwin *w, x64cpu *c, uint64_t *a) { uint64_t v = rd64(A(0)); wr64(A(0), v >= 2 && !(v & 1) ? v - 2 : 0); return 0; }
static uint64_t k_InitializeSRWLock(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 0); return 0; }
/* condition variables: the waiter gives up the lock, waits for a wake (or the timeout), takes the lock again */
static uint64_t cv_sleep(qwin *w, x64cpu *c, uint64_t *a, int srw)
{
    t64 *t = g_cur;
    uint64_t lock = A(1);
    uint32_t ms = (uint32_t)A(2);
    if (g_depth) return 1;
    if (t->cv_state == 0) {                                          /* first time: release and wait */
        if (srw) { if (A(3) & 1) k_ReleaseSRWLockShared(w, c, &a[1]); else k_ReleaseSRWLockExclusive(w, c, &a[1]); }
        else { uint64_t b[1] = { lock }; uint32_t n = rd32(lock + 12); while (n--) k_LeaveCriticalSection(w, c, b); wr32(lock + 8, 0xFFFFFFFFu); }
        t->cv = A(0); t->cv_state = 1;
        t->wake_ms = ms == 0xFFFFFFFFu ? ~0ull : now_ms() + ms;
        return block_again(c);
    }
    if (t->cv_state == 1 && (t->wake_ms == ~0ull || now_ms() < t->wake_ms)) return block_again(c);
    /* woken or timed out: take the lock again */
    if (srw) {
        uint64_t v = rd64(lock);
        if ((A(3) & 1) ? (v & 1) != 0 : v != 0) return block_again(c);
        wr64(lock, (A(3) & 1) ? v + 2 : (((uint64_t)t->tid << 1) | 1));
    } else {
        uint64_t owner = rd64(lock + 16), b[1] = { lock };
        if (owner && owner != t->tid) return block_again(c);
        k_EnterCriticalSection(w, c, b);
    }
    {   int woken = t->cv_state == 2;
        t->cv_state = 0; t->cv = 0; t->wake_ms = 0;
        if (!woken) { w->last_error = 1460; return 0; }                /* ERROR_TIMEOUT */
    }
    return 1;
}
static uint64_t k_SleepConditionVariableSRW(qwin *w, x64cpu *c, uint64_t *a) { return cv_sleep(w, c, a, 1); }
static uint64_t k_SleepConditionVariableCS(qwin *w, x64cpu *c, uint64_t *a) { return cv_sleep(w, c, a, 0); }
static uint64_t cv_wake(uint64_t cv, int all)
{
    int i;
    for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && g_thr[i].cv_state == 1 && g_thr[i].cv == cv) { g_thr[i].cv_state = 2; if (!all) break; }
    return 0;
}
static uint64_t k_WakeConditionVariable(qwin *w, x64cpu *c, uint64_t *a) { return cv_wake(A(0), 0); }
static uint64_t k_WakeAllConditionVariable(qwin *w, x64cpu *c, uint64_t *a) { return cv_wake(A(0), 1); }
static uint64_t k_InitializeConditionVariable(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 0); return 0; }
/* WaitOnAddress(Address, CompareAddress, AddressSize, ms): blocks while *Address == *CompareAddress (AddressSize
 * bytes), until a WakeByAddress* or the timeout. Threads here share one address space and re-poll the live value
 * on every re-schedule, so the wake is implicit (as for SRW locks) and WakeByAddress* need do nothing. */
static uint64_t woa_read(uint64_t addr, uint64_t sz)
{
    switch (sz) { case 1: return rd32(addr) & 0xFFull; case 2: return rd32(addr) & 0xFFFFull; case 4: return (uint32_t)rd32(addr); default: return rd64(addr); }
}
static uint64_t k_WaitOnAddress(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t sz = A(2);
    if (sz != 1 && sz != 2 && sz != 4 && sz != 8) { w->last_error = 87; g_cur->wake_ms = 0; return 0; }   /* ERROR_INVALID_PARAMETER */
    if (woa_read(A(0), sz) != woa_read(A(1), sz)) { g_cur->wake_ms = 0; return 1; }   /* value already differs: return at once */
    if (!(uint32_t)A(3) || g_depth) { g_cur->wake_ms = 0; w->last_error = 1460; return 0; }   /* 0 ms or inside a callback: time out */
    if (!g_cur->wake_ms) g_cur->wake_ms = (uint32_t)A(3) == 0xFFFFFFFFu ? ~0ull : now_ms() + (uint32_t)A(3);
    else if (g_cur->wake_ms != ~0ull && now_ms() >= g_cur->wake_ms) { g_cur->wake_ms = 0; w->last_error = 1460; return 0; }   /* ERROR_TIMEOUT */
    return block_again(c);
}
static uint64_t k_WakeByAddressSingle(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
static uint64_t k_WakeByAddressAll(qwin *w, x64cpu *c, uint64_t *a) { (void)w; (void)c; (void)a; return 0; }
/* CreateFile2(name, access, share, disposition, CREATEFILE2_EXTENDED_PARAMETERS*) */
static uint64_t k_CreateFile2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t attrs = A(4) ? rd32(A(4) + 4) | rd32(A(4) + 8) : 0x80, r;
    r = hle_call(w, "kernel32", "CreateFileW", 7, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), 0, (uint32_t)A(3), attrs, 0);
    return r == 0xFFFFFFFFu ? ~0ull : r;
}
static uint64_t k_CopyFile2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t fail = A(2) ? (rd32(A(2) + 4) & 1) : 0;                /* COPY_FILE_FAIL_IF_EXISTS */
    return hle_call(w, "kernel32", "CopyFileW", 3, (uint32_t)A(0), (uint32_t)A(1), fail) ? 0 : (0x80070000u | (w->last_error & 0xFFFF));
}
/* GetFileInformationByHandleEx: FileBasicInfo (0), FileStandardInfo (1) from BY_HANDLE_FILE_INFORMATION */
static uint64_t k_GetFileInformationByHandleEx(qwin *w, x64cpu *c, uint64_t *a)
{
    if (A(1) == 18 || A(1) == 2) {                                   /* FileIdInfo, FileNameInfo: from the host file */
        const char *h = qw_file_host((uint32_t)A(0));
        struct stat st;
        if (!h || stat(h, &st)) { w->last_error = 6; return 0; }
        if (A(1) == 18) {
            if (A(3) < 24) { w->last_error = 122; return 0; }
            wr64(A(2), (uint64_t)st.st_dev); wr64(A(2) + 8, (uint64_t)st.st_ino); wr64(A(2) + 16, 0);
            return 1;
        } else {                                                     /* the name without the drive: \dir\file */
            char win[600]; wchar16 t[600]; uint32_t n, i;
            const char *base = strrchr(h, '/');
            snprintf(win, sizeof win, "\\%s", base ? base + 1 : h);
            a2w(t, win, 600); n = (uint32_t)wlen16(t);
            if (A(3) < 4 + n * 2u) { w->last_error = 234; wr32(A(2), n * 2u); return 0; }
            wr32(A(2), n * 2u);
            for (i = 0; i < n; i++) x64_write_mem(c, A(2) + 4 + i * 2u, (const uint8_t[2]){ (uint8_t)t[i], (uint8_t)(t[i] >> 8) }, 2);
            return 1;
        }
    }
    uint32_t t = tmp32(w, 64), ok = hle_call(w, "kernel32", "GetFileInformationByHandle", 2, (uint32_t)A(0), t);
    uint64_t o = A(2);
    if (ok && A(1) == 0 && A(3) >= 40) {
        wr64(o, rd64(t + 4)); wr64(o + 8, rd64(t + 12)); wr64(o + 16, rd64(t + 20)); wr64(o + 24, rd64(t + 20)); wr32(o + 32, rd32(t)); wr32(o + 36, 0);
    } else if (ok && A(1) == 1 && A(3) >= 24) {
        uint64_t size = ((uint64_t)rd32(t + 32) << 32) | rd32(t + 36);
        wr64(o, (size + 4095) & ~4095ull); wr64(o + 8, size); wr32(o + 16, rd32(t + 40) ? rd32(t + 40) : 1);
        x64_write_mem(c, o + 20, (const uint8_t[4]){ 0, (uint8_t)((rd32(t) & 0x10) ? 1 : 0), 0, 0 }, 4);
    } else if (ok) { w->last_error = 87; ok = 0; }
    tfree(w, t);
    return ok;
}
/* SetFileInformationByHandle: rename (FileRenameInfo 3 / Ex 22), delete (FileDispositionInfo 4 / Ex 21), end of file (6) */
static uint64_t k_SetFileInformationByHandle(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t cls = (uint32_t)A(1);
    uint64_t in = A(2);
    if (cls == 3 || cls == 22) {
        wchar16 wn[600]; char win[600], host[1200];
        uint32_t n = rd32(in + 16) / 2u, i, e;
        int replace = cls == 22 ? (rd32(in) & 1) : (rd32(in) & 0xFF) != 0;
        if (n > 599) n = 599;
        for (i = 0; i < n; i++) wn[i] = (wchar16)(rd32(in + 20 + i * 2u) & 0xFFFF);
        wn[n] = 0;
        w2a(win, wn, 600);
        qw_fs_map(w, win, host, sizeof host);
        if ((e = (uint32_t)qw_file_rename((uint32_t)A(0), host, replace)) != 0) { w->last_error = e; return 0; }
        return 1;
    }
    if (cls == 4) return qw_file_delete_on_close((uint32_t)A(0), (rd32(in) & 0xFF) != 0);
    if (cls == 21) {
        const char *h = qw_file_host((uint32_t)A(0));
        if ((rd32(in) & 3) == 3 && h) { remove(h); return 1; }       /* DELETE | POSIX_SEMANTICS: gone now */
        return qw_file_delete_on_close((uint32_t)A(0), rd32(in) & 1);
    }
    if (cls == 6) {
        uint64_t size = rd64(in);
        uint32_t hi = tmp32(w, 4), r;
        wr32(hi, (uint32_t)(size >> 32));
        hle_call(w, "kernel32", "SetFilePointer", 4, (uint32_t)A(0), (uint32_t)size, hi, 0);
        r = hle_call(w, "kernel32", "SetEndOfFile", 1, (uint32_t)A(0));
        tfree(w, hi);
        return r;
    }
    return 1;
}
static uint64_t k_GetSystemTimePrecise(qwin *w, x64cpu *c, uint64_t *a) { return k_GetSystemTimeAsFileTime(w, c, a); }
static uint64_t u_SendMessageTimeout(qwin *w, x64cpu *c, uint64_t *a, const char *name)
{
    uint32_t r = hle_call(w, "user32", name, 4, (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3));
    if (A(6)) wr64(A(6), r);
    return 1;
}
static uint64_t u_SendMessageTimeoutA(qwin *w, x64cpu *c, uint64_t *a) { return u_SendMessageTimeout(w, c, a, "SendMessageA"); }
static uint64_t u_SendMessageTimeoutW(qwin *w, x64cpu *c, uint64_t *a) { return u_SendMessageTimeout(w, c, a, "SendMessageW"); }
static uint64_t a_ConvertStringSidToSidW(qwin *w, x64cpu *c, uint64_t *a) { uint32_t sid = tmp32(w, 32); int i; for (i = 0; i < 32; i += 8) wr64(sid + (uint32_t)i, 0); wr32(sid, 0x0101); wr64(A(1), sid); return 1; }
static uint64_t a_LocalFree(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) tfree(w, (uint32_t)A(0)); return 0; }
static uint64_t o_GetErrorInfo(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 0); else if (A(0) > 0xFFFF) wr64(A(0), 0); return 1; }   /* S_FALSE: no error object */
static uint64_t o_SetErrorInfo(qwin *w, x64cpu *c, uint64_t *a) { return 0; }

/* VerQueryValueW(block, subblock, LPVOID *value, UINT *len): the walk of VerQueryValueA with UTF-16 answers */
static uint64_t v_VerQueryValueW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wq[200];
    char q[200], *part, *next;
    uint64_t blk = A(0);
    rdwstr(A(1), wq, 200); w2a(q, wq, 200);
    if (A(2)) wr64(A(2), 0);
    if (A(3)) wr32(A(3), 0);
    for (part = q; *part; part = next) {
        uint64_t len, cc, child;
        int found = 0;
        while (*part == '\\') part++;
        if (!*part) break;
        for (next = part; *next && *next != '\\'; next++) ;
        if (*next) *next++ = 0;
        len = rd32(blk) & 0xFFFF; cc = blk + 6;
        while (rd32(cc) & 0xFFFF) cc += 2;
        child = ((cc + 2 + 3) & ~3ull) + ((((rd32(blk + 2) & 0xFFFF) * ((rd32(blk + 4) & 0xFFFF) == 1 ? 2u : 1u)) + 3) & ~3ull);
        while (child + 6 < blk + len) {
            uint32_t cl = rd32(child) & 0xFFFF, k = 0;
            char name[100];
            if (cl < 6) break;
            for (cc = child + 6; k + 1 < sizeof name && (rd32(cc) & 0xFFFF); cc += 2) name[k++] = (char)(rd32(cc) & 0xFFFF);
            name[k] = 0;
            if (!strcasecmp(name, part)) { blk = child; found = 1; break; }
            child = (child + cl + 3) & ~3ull;
        }
        if (!found) return 0;
    }
    {   uint64_t cc = blk + 6, val; uint32_t vlen = rd32(blk + 2) & 0xFFFF;
        while (rd32(cc) & 0xFFFF) cc += 2;
        val = (cc + 2 + 3) & ~3ull;
        if (!vlen) return 0;
        if (A(2)) wr64(A(2), val);
        if (A(3)) wr32(A(3), vlen);
    }
    return 1;
}
static uint64_t k_FlsGetValue2(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i = (uint32_t)A(0); return i < 128 ? g_cur->fls[i] : 0; }

/* WinRT entry points (combase): no activation factories; strings as plain UTF-16 copies */
/* HSTRING as Windows lays it out: flags(4) length(4) padding(8) const wchar_t *buffer(8), then our copy */
static void hstr_name(qwin *w, uint64_t h, char *out, int max)
{
    wchar16 n[200];
    out[0] = 0;
    if (!h) return;
    rdwstr(rd64(h + 16), n, 200); w2a(out, n, max);
}
static uint64_t r_WindowsCreateString(qwin *w, x64cpu *c, uint64_t *a);
static uint64_t r_WindowsDuplicateString(qwin *w, x64cpu *c, uint64_t *a);
/* ---- COM objects the bridge provides itself: 8-byte vtables of stubs into host functions ("hostcom" table) */
static uint64_t host_vtbl(qwin *w, const char *const *names, int n)
{
    uint32_t v = tmp32(w, (uint32_t)n * 8u);
    int i;
    for (i = 0; i < n; i++) wr64(v + (uint64_t)i * 8u, stub_for(w, "hostcom", names[i]));
    return v;
}
static uint64_t host_object(qwin *w, uint64_t vtbl, uint64_t data) { uint32_t o = tmp32(w, 24); wr64(o, vtbl); wr64(o + 8, data); wr64(o + 16, 1); return o; }
static uint64_t hc_QueryInterface(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), A(0)); return 0; }
static uint64_t hc_AddRef(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0) + 16, rd64(A(0) + 16) + 1); return rd64(A(0) + 16); }
static uint64_t hc_Release(qwin *w, x64cpu *c, uint64_t *a) { uint64_t n = rd64(A(0) + 16); if (n) n--; wr64(A(0) + 16, n); return n; }
static uint64_t hc_GetIids(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr32(A(1), 0); if (A(2)) wr64(A(2), 0); return 0; }
static uint64_t hc_GetRuntimeClassName(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 0); return 0; }
static uint64_t hc_GetTrustLevel(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr32(A(1), 0); return 0; }
#include "winrt_json.inc"
static uint64_t new_hstring(qwin *w, x64cpu *c, const char *s)
{
    uint32_t n = (uint32_t)strlen(s), buf = tmp32(w, n * 2u + 2u), i;
    uint64_t cell = tmp32(w, 8), b[3];
    for (i = 0; i <= n; i++) x64_write_mem(c, buf + i * 2u, (const uint8_t[2]){ (uint8_t)s[i], 0 }, 2);
    b[0] = buf; b[1] = n; b[2] = cell;
    r_WindowsCreateString(w, c, b);
    return rd64(cell);
}
/* IVectorView<HSTRING> of a single string: data = the HSTRING */
static uint64_t vv_GetAt(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[2] = { rd64(A(0) + 8), A(2) }; if (A(1)) { wr64(A(2), 0); return 0x8000000Bull; } return r_WindowsDuplicateString(w, c, b); }
static uint64_t vv_get_Size(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 1); return 0; }
static uint64_t vv_IndexOf(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(2), 0); x64_write_mem(c, A(3), "\0", 1); return 0; }
static uint64_t vv_GetMany(qwin *w, x64cpu *c, uint64_t *a) { if (A(1) == 0 && A(2) >= 1) { uint64_t b[2] = { rd64(A(0) + 8), A(3) }; r_WindowsDuplicateString(w, c, b); wr32(A(4), 1); } else wr32(A(4), 0); return 0; }
static uint64_t vector_of(qwin *w, x64cpu *c, const char *s)
{
    static uint64_t vt;
    static const char *const n[] = { "QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "VectorView::GetAt", "VectorView::get_Size", "VectorView::IndexOf", "VectorView::GetMany" };
    if (!vt) vt = host_vtbl(w, n, 10);
    return host_object(w, vt, new_hstring(w, c, s));
}
/* Windows.System.UserProfile.GlobalizationPreferences statics: an English, metric, Monday-first user */
static uint64_t gp_Calendars(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), vector_of(w, c, "GregorianCalendar")); return 0; }
static uint64_t gp_Clocks(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), vector_of(w, c, "24HourClock")); return 0; }
static uint64_t gp_Currencies(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), vector_of(w, c, "EUR")); return 0; }
static uint64_t gp_Languages(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), vector_of(w, c, "en-US")); return 0; }
static uint64_t gp_Region(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), new_hstring(w, c, "DE")); return 0; }
static uint64_t gp_WeekStartsOn(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 1); return 0; }
/* COM contexts: one apartment (the main STA); IContextCallback::ContextCallback calls straight through */
static uint64_t cx_ContextCallback(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[1] = { A(2) }; return A(1) ? (uint32_t)call64(w, A(1), 1, b) : 0x80004003ull; }
static uint64_t o_CoGetObjectContext(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint64_t vt, obj;
    static const char *const n[] = { "QueryInterface", "AddRef", "Release", "ContextCallback::ContextCallback" };
    if (!vt) vt = host_vtbl(w, n, 4);
    if (!obj) obj = host_object(w, vt, 0);
    hc_AddRef(w, c, &obj);
    wr64(A(1), obj);
    return 0;
}
/* COM apartments: TEB+0x1758 (ReservedForOle) points at the thread's OLE TLS block, whose flags at +0x14
 * say STA (OLETLS_APARTMENTTHREADED 0x80) or MTA (OLETLS_MULTITHREADED|DISABLE_OLE1DDE 0x140); Chromium's
 * base::win::GetComApartmentTypeForThread reads them directly and CHECKs them (BITS downloader, ...).
 * The block lives in the unused tail of our 0x2000-byte TEB; +0x18 holds the CoInitialize count. */
#define W64_OLETLS 0x1F00u
static uint64_t ole_init(x64cpu *c, uint32_t flags)
{
    uint32_t teb = (uint32_t)c->gs_base, blk = teb + W64_OLETLS, cur;
    if (!rd64(teb + 0x1758)) { wr64(teb + 0x1758, blk); wr32(blk + 0x14, 0); wr32(blk + 0x18, 0); }
    cur = rd32(blk + 0x14) & 0x1C0u;
    if (cur && cur != flags) return 0x80010106u;                     /* RPC_E_CHANGED_MODE */
    wr32(blk + 0x14, (rd32(blk + 0x14) & ~0x1C0u) | flags);
    wr32(blk + 0x18, rd32(blk + 0x18) + 1);
    return cur ? 1 : 0;                                              /* S_FALSE when already initialised */
}
static uint64_t o_CoInitializeEx(qwin *w, x64cpu *c, uint64_t *a) { return ole_init(c, (A(1) & 2) ? 0x80u : 0x140u); }
static uint64_t o_CoInitialize(qwin *w, x64cpu *c, uint64_t *a) { return ole_init(c, 0x80u); }
static uint64_t o_CoUninitialize(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t teb = (uint32_t)c->gs_base, blk = (uint32_t)rd64(teb + 0x1758), n;
    if (!blk || !(n = rd32(blk + 0x18))) return 0;
    wr32(blk + 0x18, --n);
    if (!n) wr32(blk + 0x14, rd32(blk + 0x14) & ~0x1C0u);
    return 0;
}
static uint64_t o_CoGetApartmentType(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t teb = (uint32_t)c->gs_base, blk = (uint32_t)rd64(teb + 0x1758), f = blk ? rd32(blk + 0x14) : 0;
    if (f & 0x80u) { wr32(A(0), g_cur == &g_thr[0] ? 3 : 0); wr32(A(1), 0); return 0; }   /* MAINSTA / STA */
    if ((f & 0x140u) == 0x140u) { wr32(A(0), 1); wr32(A(1), 0); return 0; }               /* MTA */
    wr32(A(0), g_cur == &g_thr[0] ? 3 : 1); wr32(A(1), 0);           /* never initialised: as before */
    return 0;
}
/* WinRT async operations that are done at once with a null result (BluetoothAdapter.GetDefaultAsync on
 * a PC without Bluetooth): IAsyncOperation<T> { IInspectable, put_Completed, get_Completed, GetResults }
 * and its IAsyncInfo tear-off { IInspectable, get_Id, get_Status, get_ErrorCode, Cancel, Close } */
static uint64_t ao_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], k[16];
    x64_read_mem(c, A(1), g, 16);
    guid_bytes("00000036-0000-0000-c000-000000000046", k);               /* IAsyncInfo: the tear-off */
    if (!memcmp(g, k, 16)) { uint64_t o = rd64(A(0) + 8); hc_AddRef(w, c, &o); wr64(A(2), o); return 0; }
    hc_AddRef(w, c, a); wr64(A(2), A(0));
    return 0;
}
static uint64_t ai_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], k[16];
    x64_read_mem(c, A(1), g, 16);
    guid_bytes("00000036-0000-0000-c000-000000000046", k);
    if (!memcmp(g, k, 16)) { hc_AddRef(w, c, a); wr64(A(2), A(0)); return 0; }
    {   uint64_t q[3] = { rd64(A(0) + 8), A(1), A(2) }; return ao_QueryInterface(w, c, q); }
}
static uint64_t ao_put_Completed(qwin *w, x64cpu *c, uint64_t *a)
{   /* the handler at once: Invoke(handler, operation, AsyncStatus.Completed) */
    uint64_t h = A(1), b[3] = { h, A(0), 1 };
    if (h) call64(w, rd64(rd64(h) + 3 * 8u), 3, b);
    return 0;
}
static uint64_t ao_get_Completed(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0; }
static uint64_t ao_GetResults(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0; }
static uint64_t ai_get_Id(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 1); return 0; }
static uint64_t ai_get_Status(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 1); return 0; }   /* Completed */
static uint64_t ai_get_ErrorCode(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 0); return 0; }
static uint64_t null_async(qwin *w)
{
    static uint64_t vo, vi;
    static const char *const no[] = { "AsyncOp::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "AsyncOp::put_Completed", "AsyncOp::get_Completed", "AsyncOp::GetResults" };
    static const char *const ni[] = { "AsyncInfo::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "AsyncInfo::get_Id", "AsyncInfo::get_Status", "AsyncInfo::get_ErrorCode", "AsyncInfo::Cancel", "AsyncInfo::Close" };
    uint64_t op, info;
    if (!vo) { vo = host_vtbl(w, no, 9); vi = host_vtbl(w, ni, 11); }
    op = host_object(w, vo, 0); info = host_object(w, vi, op);
    wr64(op + 8, info);
    return op;
}
/* BluetoothAdapter statics: GetDeviceSelector, FromIdAsync, GetDefaultAsync */
static uint64_t bt_GetDeviceSelector(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), new_hstring(w, c, "System.Devices.InterfaceClassGuid:=\"{92383B0E-F90E-4AC9-8D44-8C2D0D0EBDA2}\" AND System.Devices.InterfaceEnabled:=System.StructuredQueryType.Boolean#True")); return 0; }
static uint64_t bt_FromIdAsync(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), null_async(w)); return 0; }
static uint64_t bt_GetDefaultAsync(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), null_async(w)); return 0; }
/* QRX_W64_WINRT_TRACE: a class the bridge lacks answers with a tracing object, which logs every
 * QueryInterface (IID) and method slot called on it and fails the method with E_NOTIMPL.
 * Object: { vtbl, class name (host string), refs, last IID asked (two words) } */
static char g_trname[64][96]; static int g_ntrname;
static uint64_t trace_object(qwin *w, const char *cls);
static uint64_t tr_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16];
    x64_read_mem(c, A(1), g, 16);
    qw_log(w, "WinRT trace %s: QueryInterface %02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g_trname[rd64(A(0) + 8) % 64],
        g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    x64_write_mem(c, A(0) + 24, g, 16);
    hc_AddRef(w, c, a); wr64(A(2), A(0));
    return 0;
}
static uint64_t tr_slot(qwin *w, x64cpu *c, uint64_t *a, int k)
{
    qw_log(w, "WinRT trace %s: slot %d (%llx, %llx, %llx, %llx) from %llx", g_trname[rd64(A(0) + 8) % 64], k,
        (unsigned long long)A(1), (unsigned long long)A(2), (unsigned long long)A(3), (unsigned long long)A(4), (unsigned long long)rd64(c->r[X64_RSP]));
    if (!strcmp(g_trname[rd64(A(0) + 8) % 64], "Windows.Foundation.Uri") && (k == 6 || k == 7)) {
        char s1[300], s2[300];
        hstr_name(w, A(1), s1, sizeof s1); s2[0] = 0; if (k == 7) hstr_name(w, A(2), s2, sizeof s2);
        qw_log(w, "  Uri(%s, %s)", s1, s2);
        wr64(k == 6 ? A(2) : A(3), trace_object(w, "Uri(instance)"));
        return 0;
    }
    if (!strcmp(g_trname[rd64(A(0) + 8) % 64], "Windows.Web.Http.HttpStringContent") && k >= 6 && k <= 8) { wr64(A(k - 5), trace_object(w, "HttpStringContent(instance)")); return 0; }
    if (!strcmp(g_trname[rd64(A(0) + 8) % 64], "HttpClient(instance)") && k >= 6 && k <= 15) {
        char u[64]; snprintf(u, sizeof u, "HttpClient async op (slot %d)", k);
        wr64(k == 12 || k == 13 || k == 15 || k == 8 ? A(3) : A(2), trace_object(w, u));
        return 0;
    }
    if (!strcmp(g_trname[rd64(A(0) + 8) % 64], "Windows.Web.Http.HttpClient") && k == 6) {   /* IHttpClientFactory::Create(filter, client*) */
        uint64_t f = A(1), vt = f ? rd64(f) : 0;
        qw_log(w, "  filter %llx vtbl %llx slots %llx %llx %llx %llx %llx %llx %llx", (unsigned long long)f, (unsigned long long)vt,
            (unsigned long long)rd64(vt), (unsigned long long)rd64(vt + 8), (unsigned long long)rd64(vt + 16), (unsigned long long)rd64(vt + 24), (unsigned long long)rd64(vt + 32), (unsigned long long)rd64(vt + 40), (unsigned long long)rd64(vt + 48));
        wr64(A(1), trace_object(w, "HttpClient(instance)"));
        return 0;
    }
    return 0x80004001ull;
}
#define TRS(k) static uint64_t tr_s##k(qwin *w, x64cpu *c, uint64_t *a) { return tr_slot(w, c, a, k); }
TRS(3) TRS(4) TRS(5) TRS(6) TRS(7) TRS(8) TRS(9) TRS(10) TRS(11) TRS(12) TRS(13) TRS(14) TRS(15) TRS(16) TRS(17) TRS(18) TRS(19) TRS(20) TRS(21) TRS(22) TRS(23) TRS(24) TRS(25)
static uint64_t trace_object(qwin *w, const char *cls)
{
    static uint64_t vt;
    static const w64fn f[] = { tr_QueryInterface, hc_AddRef, hc_Release, tr_s3, tr_s4, tr_s5, tr_s6, tr_s7, tr_s8, tr_s9, tr_s10, tr_s11, tr_s12, tr_s13, tr_s14,
        tr_s15, tr_s16, tr_s17, tr_s18, tr_s19, tr_s20, tr_s21, tr_s22, tr_s23, tr_s24, tr_s25 };
    uint32_t o = tmp32(w, 40), k;
    if (!vt) { char n[32]; vt = tmp32(w, (uint32_t)(sizeof f / sizeof f[0]) * 8u); for (k = 0; k < sizeof f / sizeof f[0]; k++) { snprintf(n, sizeof n, "trace.%u", k); wr64(vt + k * 8u, stub_fn(w, n, f[k])); } }
    for (k = 0; k < (uint32_t)g_ntrname; k++) if (!strcmp(g_trname[k], cls)) break;
    if (k == (uint32_t)g_ntrname && g_ntrname < 64) snprintf(g_trname[g_ntrname++], 96, "%s", cls);
    wr64(o, vt); wr64(o + 8, k); wr64(o + 16, 1); wr64(o + 24, 0); wr64(o + 32, 0);
    return o;
}
#include "winrt_http.inc"
#include "winrt_accept.inc"
#include "nlm.inc"
#include "dwm.inc"
#include "shellopen.inc"
static uint64_t r_RoGetActivationFactory(qwin *w, x64cpu *c, uint64_t *a)
{
    char cn[200];
    hstr_name(w, A(0), cn, sizeof cn);
    {   uint64_t f = json_factory(w, cn);
        if (f) { uint64_t q[3] = { f, A(1), A(2) }; return j_QueryInterface(w, c, q); }
    }
    if (!strcmp(cn, "Windows.System.UserProfile.GlobalizationPreferences")) {
        static uint64_t vt;
        static const char *const n[] = { "QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
            "GlobalizationPreferences::get_Calendars", "GlobalizationPreferences::get_Clocks", "GlobalizationPreferences::get_Currencies",
            "GlobalizationPreferences::get_Languages", "GlobalizationPreferences::get_HomeGeographicRegion", "GlobalizationPreferences::get_WeekStartsOn" };
        if (!vt) vt = host_vtbl(w, n, 12);
        wr64(A(2), host_object(w, vt, 0));
        return 0;
    }
    if (!strcmp(cn, "Windows.Devices.Bluetooth.BluetoothAdapter")) {
        static uint64_t vt;
        static const char *const n[] = { "QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
            "BluetoothAdapter::GetDeviceSelector", "BluetoothAdapter::FromIdAsync", "BluetoothAdapter::GetDefaultAsync" };
        if (!vt) vt = host_vtbl(w, n, 9);
        wr64(A(2), host_object(w, vt, 0));
        return 0;
    }
    {   uint64_t f = winrt_http_factory(w, c, cn, A(1)); if (f) { wr64(A(2), f); return 0; } }
    {   uint64_t f = accept_factory(w, c, cn, A(1)); if (f) { if (w->verbose) qw_log(w, "RoGetActivationFactory(%s): accepting object", cn); wr64(A(2), f); return 0; } }
    if (getenv("QRX_W64_WINRT_TRACE") && strstr(getenv("QRX_W64_WINRT_TRACE"), cn)) { qw_log(w, "RoGetActivationFactory(%s): tracing object", cn); wr64(A(2), trace_object(w, cn)); return 0; }
    qw_log(w, "RoGetActivationFactory(%s): no WinRT class", cn);
    if (A(2)) wr64(A(2), 0);
    return 0x80040154ull;                                           /* REGDB_E_CLASSNOTREG */
}
static uint64_t r_RoInitialize(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t r_RoInitializeApt(qwin *w, x64cpu *c, uint64_t *a) { return ole_init(c, A(0) ? 0x140u : 0x80u); }   /* RO_INIT_MULTITHREADED = 1 */
static uint64_t r_WindowsCreateString(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t n = (uint32_t)A(1), h, i;
    if (!n) { wr64(A(2), 0); return 0; }
    h = tmp32(w, 24 + n * 2u + 2u);
    wr32(h, 0); wr32(h + 4, n); wr64(h + 8, 0); wr64(h + 16, h + 24);
    for (i = 0; i < n; i++) { uint32_t ch = rd32(A(0) + i * 2u) & 0xFFFF; x64_write_mem(c, h + 24 + i * 2u, (const uint8_t[2]){ (uint8_t)ch, (uint8_t)(ch >> 8) }, 2); }
    x64_write_mem(c, h + 24 + n * 2u, "\0", 2);
    wr64(A(2), h);
    return 0;
}
static uint64_t r_WindowsCreateStringReference(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t h = A(2);                                               /* the caller's HSTRING_HEADER, flag "reference" */
    if (!A(1)) { wr64(A(3), 0); return 0; }
    wr32(h, 1); wr32(h + 4, (uint32_t)A(1)); wr64(h + 8, 0); wr64(h + 16, A(0));
    wr64(A(3), h);
    return 0;
}
static uint64_t r_WindowsDeleteString(qwin *w, x64cpu *c, uint64_t *a) { if (A(0) && !(rd32(A(0)) & 1)) tfree(w, (uint32_t)A(0)); return 0; }
static uint64_t r_WindowsGetStringRawBuffer(qwin *w, x64cpu *c, uint64_t *a) { static uint32_t empty; if (A(1)) wr32(A(1), A(0) ? rd32(A(0) + 4) : 0); if (!A(0)) { if (!empty) { empty = tmp32(w, 4); wr32(empty, 0); } return empty; } return rd64(A(0) + 16); }
static uint64_t r_WindowsGetStringLen(qwin *w, x64cpu *c, uint64_t *a) { return A(0) ? rd32(A(0) + 4) : 0; }
static uint64_t r_WindowsDuplicateString(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[3] = { A(0) ? rd64(A(0) + 16) : 0, A(0) ? rd32(A(0) + 4) : 0, A(1) }; return r_WindowsCreateString(w, c, b); }
static uint64_t r_WindowsIsStringEmpty(qwin *w, x64cpu *c, uint64_t *a) { return !A(0) || !rd32(A(0) + 4); }

/* ------------------------------------------------------------------ x64 exceptions (SEH)
 * As on Windows: functions are described by RUNTIME_FUNCTION entries (.pdata) and UNWIND_INFO;
 * RaiseException and CPU faults walk the frames, call the language handlers (C++, __try) in the
 * search phase, and RtlUnwindEx unwinds to the catching frame (termination handlers on the way)
 * and continues there. CONTEXT, EXCEPTION_RECORD and DISPATCHER_CONTEXT have their 64-bit layouts
 * and live on the guest stack. */
typedef struct { uint64_t r[16], rip; } uctx;
#define CTX_SIZE 0x4D0
#define CTX_R(i) (0x78u + (uint32_t)(i) * 8u)
#define CTX_RIP 0xF8u
#define CTX_EFL 0x44u
static uint64_t g_unh_filter;
static uint64_t g_veh[16]; static int g_nveh;
static struct { uint64_t base, size, table; uint32_t count; } g_dyn[64]; static int g_ndyn;
static jmp_buf *g_seh_jb;                    /* the innermost dispatch: RtlUnwindEx returns there */
static uctx g_seh_resume;
static uint64_t g_seh_ctx;                   /* its exception CONTEXT: unwinding crosses host calls through it */
static void ctx_write(x64cpu *c, uint64_t ctx, const uctx *u, uint32_t efl)
{
    int i;
    wr32(ctx + 0x30, 0x10001F);                                     /* CONTEXT_ALL (AMD64) */
    wr32(ctx + 0x34, c->mxcsr);
    x64_write_mem(c, ctx + 0x38, "\x33\x00\x2b\x00\x2b\x00\x53\x00\x2b\x00\x2b\x00", 12);
    wr32(ctx + CTX_EFL, efl);
    for (i = 0; i < 16; i++) wr64(ctx + CTX_R(i), u->r[i]);
    wr64(ctx + CTX_RIP, u->rip);
    x64_save_fpu(c, ctx + 0x100);
}
static void ctx_read(x64cpu *c, uint64_t ctx, uctx *u) { int i; for (i = 0; i < 16; i++) u->r[i] = rd64(ctx + CTX_R(i)); u->rip = rd64(ctx + CTX_RIP); }
static void cpu_resume(x64cpu *c, const uctx *u) { int i; for (i = 0; i < 16; i++) c->r[i] = u->r[i]; c->eip = u->rip; }
/* the caller of an API stub: return address on the stack */
static void caller_ctx(x64cpu *c, uctx *u) { int i; for (i = 0; i < 16; i++) u->r[i] = c->r[i]; u->rip = rd64(c->r[X64_RSP]); u->r[X64_RSP] = c->r[X64_RSP] + 8; }

static uint64_t lookup_entry(uint64_t pc, uint64_t *ib)
{
    int i;
    for (i = 0; i < g_nmod; i++) {
        m64 *m = &g_mod[i];
        if (pc >= m->base && pc < (uint64_t)m->base + m->size && m->pdata) {
            uint32_t rva = (uint32_t)(pc - m->base), lo = 0, hi = m->pdata_size / 12u;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2;
                uint64_t e = (uint64_t)m->base + m->pdata + mid * 12u;
                if (rva < rd32(e)) hi = mid; else if (rva >= rd32(e + 4)) lo = mid + 1; else { *ib = m->base; return e; }
            }
            *ib = m->base;
            return 0;
        }
    }
    for (i = 0; i < g_ndyn; i++) if (pc >= g_dyn[i].base && pc < g_dyn[i].base + g_dyn[i].size) {
        uint32_t k, rva = (uint32_t)(pc - g_dyn[i].base);
        for (k = 0; k < g_dyn[i].count; k++) { uint64_t e = g_dyn[i].table + k * 12u; if (rva >= rd32(e) && rva < rd32(e + 4)) { *ib = g_dyn[i].base; return e; } }
    }
    *ib = 0;
    return 0;
}
/* RtlVirtualUnwind: the caller's registers; returns the handler of the asked type (1 E, 2 U) */
static uint64_t virtual_unwind(int type, uint64_t ib, uint64_t pc, uint64_t fe, uctx *u, uint64_t *hdata, uint64_t *frame)
{
    uint64_t func = ib + rd32(fe), info = ib + rd32(fe + 8), handler = 0;
    int mach = 0, depth;
    if (hdata) *hdata = 0;
    if (info & 1) info = ib + rd32(info - 1 + 8);                    /* an entry that points to another entry */
    for (depth = 0; depth < 32; depth++) {
        uint32_t h = rd32(info), flags = (h >> 3) & 0x1F, prolog = (h >> 8) & 0xFF, n = (h >> 16) & 0xFF, freg = (h >> 24) & 0xF, foff = (h >> 28) & 0xF, i;
        uint64_t off = pc - func, fr = u->r[X64_RSP];
        if (freg) fr = u->r[freg] - foff * 16u;
        if (depth == 0 && frame) *frame = fr;
        for (i = 0; i < n; ) {
            uint32_t code = rd32(info + 4 + i * 2) & 0xFFFF, coff = code & 0xFF, op = (code >> 8) & 0xF, inf = code >> 12, slots = 1;
            uint32_t next = rd32(info + 4 + (i + 1) * 2) & 0xFFFF, next2 = rd32(info + 4 + (i + 2) * 2) & 0xFFFF;
            switch (op) { case 1: slots = inf ? 3 : 2; break; case 4: case 8: slots = 2; break; case 5: case 9: slots = 3; break; default: slots = 1; }
            if (depth > 0 || coff <= off || prolog < coff) {            /* executed part of the prolog (chained infos: all of it) */
                if (!(depth == 0 && coff > off)) switch (op) {
                case 0: u->r[inf] = rd64(u->r[X64_RSP]); u->r[X64_RSP] += 8; break;                       /* PUSH_NONVOL */
                case 1: u->r[X64_RSP] += inf ? (next | ((uint64_t)next2 << 16)) : next * 8u; break;     /* ALLOC_LARGE */
                case 2: u->r[X64_RSP] += inf * 8u + 8u; break;                                            /* ALLOC_SMALL */
                case 3: u->r[X64_RSP] = u->r[freg] - foff * 16u; break;                                   /* SET_FPREG */
                case 4: u->r[inf] = rd64(fr + next * 8u); break;                                          /* SAVE_NONVOL */
                case 5: u->r[inf] = rd64(fr + (next | ((uint64_t)next2 << 16))); break;                  /* SAVE_NONVOL_FAR */
                case 8: case 9: break;                                                                    /* SAVE_XMM128(_FAR): not tracked */
                case 10: {                                                                                /* PUSH_MACHFRAME */
                    uint64_t sp = u->r[X64_RSP] + (inf ? 8u : 0u);
                    u->rip = rd64(sp); u->r[X64_RSP] = rd64(sp + 24); mach = 1; break; }
                default: break;
                }
            }
            i += slots;
        }
        if (depth == 0 && (flags & type & 3)) {                     /* the handler: after the (even) code array */
            uint64_t hp = info + 4 + ((n + 1u) & ~1u) * 2u;
            handler = ib + rd32(hp);
            if (hdata) *hdata = hp + 4;
        }
        if (!(flags & 4)) break;                                     /* UNW_FLAG_CHAININFO: the parent's codes too */
        {   uint64_t ch = info + 4 + ((n + 1u) & ~1u) * 2u;
            func = ib + rd32(ch); info = ib + rd32(ch + 8); }
    }
    if (!mach) { u->rip = rd64(u->r[X64_RSP]); u->r[X64_RSP] += 8; }
    return handler;
}
static uint64_t seh_alloc(x64cpu *c, uint64_t *sp, uint32_t n) { *sp = (*sp - n) & ~15ull; return *sp; }

/* the search phase: 1 = handled (the CPU continues where the handlers said), 0 = no handler */
static int dispatch(qwin *w, x64cpu *c, uint64_t rec, uint64_t ctx)
{
    uctx u, nu;
    uint64_t sp = (ctx - 0x100) & ~15ull, dc, fctx, ptrs, save_rsp = c->r[X64_RSP];
    jmp_buf jb, *old_jb = g_seh_jb, *old_cjb = c->jb;
    uint64_t old_ctx = g_seh_ctx;
    int i, frames, old_depth = g_depth;
    dc = seh_alloc(c, &sp, 0x50); fctx = seh_alloc(c, &sp, CTX_SIZE); ptrs = seh_alloc(c, &sp, 16);
    c->r[X64_RSP] = sp - 0x80;                                       /* handlers run below all of this */
    g_seh_ctx = ctx;
    g_seh_jb = &jb;
    if (setjmp(jb)) {                                                /* RtlUnwindEx: continue at the target */
        g_seh_jb = old_jb; g_seh_ctx = old_ctx; c->jb = old_cjb; g_depth = old_depth;
        c->stop = 0; c->fault = X86_OK;
        cpu_resume(c, &g_seh_resume);
        return 1;
    }
    wr64(ptrs, rec); wr64(ptrs + 8, ctx);
    for (i = 0; i < g_nveh; i++) {                                    /* vectored handlers first */
        uint64_t a1[1] = { ptrs };
        if ((uint32_t)call64(w, g_veh[i], 1, a1) == 0xFFFFFFFFu) { ctx_read(c, ctx, &u); cpu_resume(c, &u); goto done; }
    }
    ctx_read(c, ctx, &u);
    for (frames = 0; frames < 4096 && !g_exit; frames++) {
        uint64_t ib, fe, handler, hdata = 0, frame = 0;
        if (!u.rip || u.rip == W64_CALLRET) break;
        fe = lookup_entry(u.rip, &ib);
        if (!fe) { u.rip = rd64(u.r[X64_RSP]); u.r[X64_RSP] += 8; continue; }   /* a leaf function */
        nu = u;
        handler = virtual_unwind(1, ib, u.rip, fe, &nu, &hdata, &frame);
        if (handler) {
            uint64_t args[4];
            uint32_t r;
            ctx_write(c, fctx, &u, x64_get_flags(c));
            wr64(dc, u.rip); wr64(dc + 8, ib); wr64(dc + 16, fe); wr64(dc + 24, frame); wr64(dc + 32, 0);
            wr64(dc + 40, fctx); wr64(dc + 48, handler); wr64(dc + 56, hdata); wr64(dc + 64, 0); wr32(dc + 72, 0); wr32(dc + 76, 0);
            args[0] = rec; args[1] = frame; args[2] = ctx; args[3] = dc;
            r = (uint32_t)call64(w, handler, 4, args);
            if (r == 0) { ctx_read(c, ctx, &u); cpu_resume(c, &u); goto done; }   /* ExceptionContinueExecution */
        }
        u = nu;
    }
    g_seh_jb = old_jb; g_seh_ctx = old_ctx;
    c->r[X64_RSP] = save_rsp;
    return 0;
done:
    g_seh_jb = old_jb; g_seh_ctx = old_ctx;
    return 1;
}
/* an exception at u with code and parameters: dispatch, else the unhandled filter, else 0 */
static int raise_at(qwin *w, x64cpu *c, const uctx *u, uint32_t code, uint32_t flags, int np, const uint64_t *params, uint64_t addr)
{
    uint64_t sp = (u->r[X64_RSP] - 0x200) & ~15ull, ctx, rec;
    int i;
    ctx = seh_alloc(c, &sp, CTX_SIZE);
    rec = seh_alloc(c, &sp, 0xA0);
    ctx_write(c, ctx, u, x64_get_flags(c));
    wr32(rec, code); wr32(rec + 4, flags); wr64(rec + 8, 0); wr64(rec + 16, addr); wr32(rec + 24, (uint32_t)np); wr32(rec + 28, 0);
    for (i = 0; i < 15; i++) wr64(rec + 32 + (uint64_t)i * 8u, i < np ? params[i] : 0);
    c->r[X64_RSP] = sp;
    if (w->verbose || code == 0xE06D7363u) {
        char tn[128] = "", what[160] = "";
        if (code == 0xE06D7363u && np >= 4) {                        /* MSVC C++: type name and std::exception::what() */
            uint64_t ib = params[3], ti = params[2], arr, ct, td;
            if (ti && (arr = ib + rd32(ti + 12)) && rd32(arr) && (ct = ib + rd32(arr + 4)) && (td = ib + rd32(ct + 4))) rdstr(td + 16, tn, sizeof tn);
            if (params[1] && rd64(params[1] + 8)) rdstr(rd64(params[1] + 8), what, sizeof what);
        }
        qw_log(w, "exception %08x at %llx %s %s", code, (unsigned long long)addr, tn, what);
        if (w->verbose) {                                            /* the call stack, through the unwind tables */
            uctx v = *u;
            char line[600];
            int k, L = 0;
            for (k = 0; k < 24 && v.rip && v.rip != W64_CALLRET; k++) {
                uint64_t ib, fe = lookup_entry(v.rip, &ib);
                L += snprintf(line + L, sizeof line - (size_t)L, " %llx", (unsigned long long)v.rip);
                if (fe) virtual_unwind(0, ib, v.rip, fe, &v, NULL, NULL); else { v.rip = rd64(v.r[X64_RSP]); v.r[X64_RSP] += 8; }
                if (L > (int)sizeof line - 24) break;
            }
            qw_log(w, "  stack:%s", line);
            qw_log(w, "  last calls:");
            ring_dump(w);
        }
    }
    if (dispatch(w, c, rec, ctx)) return 1;
    if (g_unh_filter && !g_exit) {
        uint64_t ptrs = seh_alloc(c, &sp, 16), a1[1];
        uint32_t r;
        wr64(ptrs, rec); wr64(ptrs + 8, ctx);
        c->r[X64_RSP] = sp - 0x40;
        a1[0] = ptrs;
        r = (uint32_t)call64(w, g_unh_filter, 1, a1);
        if (r == 0xFFFFFFFFu) { uctx v; ctx_read(c, ctx, &v); cpu_resume(c, &v); return 1; }
    }
    qw_log(w, "unhandled exception %08x at %llx", code, (unsigned long long)addr);
    return 0;
}
/* the caller's stack through the unwind tables (for the log) */
static void log_stack(qwin *w, x64cpu *c)
{
    uctx v;
    char line[600];
    int k, L = 0;
    caller_ctx(c, &v);
    line[0] = 0;
    for (k = 0; k < 24 && v.rip && v.rip != W64_CALLRET; k++) {
        uint64_t ib, fe = lookup_entry(v.rip, &ib);
        L += snprintf(line + L, sizeof line - (size_t)L, " %llx", (unsigned long long)v.rip);
        if (fe) virtual_unwind(0, ib, v.rip, fe, &v, NULL, NULL); else { v.rip = rd64(v.r[X64_RSP]); v.r[X64_RSP] += 8; }
        if (L > (int)sizeof line - 24) break;
    }
    qw_log(w, "  stack:%s", line);
}
static uint64_t k_RaiseException(qwin *w, x64cpu *c, uint64_t *a)
{
    uctx u;
    uint64_t p[15];
    int i, n = (int)(uint32_t)A(2);
    if (n > 15) n = 15;
    for (i = 0; i < n; i++) p[i] = rd64(A(3) + (uint64_t)i * 8u);
    caller_ctx(c, &u);
    if (raise_at(w, c, &u, (uint32_t)A(0), (uint32_t)A(1) & 1, n, p, u.rip)) return c->r[X64_RAX];
    g_exit = 1; g_exit_code = (int)(uint32_t)A(0); c->stop = 1;
    return 0;
}
/* RtlUnwindEx(target frame, target ip, record, return value, context, history) */
static uint64_t k_RtlUnwindEx(qwin *w, x64cpu *c, uint64_t *a)
{
    uctx u, nu;
    uint64_t sp = (c->r[X64_RSP] - 0x400) & ~15ull, rec = A(2), dc, fctx;
    int frames;
    caller_ctx(c, &u);
    dc = seh_alloc(c, &sp, 0x50); fctx = seh_alloc(c, &sp, CTX_SIZE);
    if (!rec) { rec = seh_alloc(c, &sp, 0xA0); wr32(rec, 0xC0000027u); wr32(rec + 4, 0); wr64(rec + 8, 0); wr64(rec + 16, u.rip); wr32(rec + 24, 0); }
    wr32(rec + 4, rd32(rec + 4) | 2);                                /* EXCEPTION_UNWINDING */
    c->r[X64_RSP] = sp - 0x80;
    for (frames = 0; frames < 4096 && !g_exit; frames++) {
        uint64_t ib, fe, handler, hdata = 0, frame = 0;
        if (u.rip == W64_CALLRET) { if (!g_seh_ctx) break; ctx_read(c, g_seh_ctx, &u); continue; }   /* through the dispatch to the raising frame */
        if (!u.rip) break;
        fe = lookup_entry(u.rip, &ib);
        if (!fe) { u.rip = rd64(u.r[X64_RSP]); u.r[X64_RSP] += 8; continue; }
        nu = u;
        handler = virtual_unwind(2, ib, u.rip, fe, &nu, &hdata, &frame);
        if (frame == A(0)) wr32(rec + 4, rd32(rec + 4) | 0x20);     /* EXCEPTION_TARGET_UNWIND */
        if (handler) {
            uint64_t args[4];
            ctx_write(c, fctx, &u, x64_get_flags(c));
            wr64(dc, u.rip); wr64(dc + 8, ib); wr64(dc + 16, fe); wr64(dc + 24, frame); wr64(dc + 32, A(1));
            wr64(dc + 40, fctx); wr64(dc + 48, handler); wr64(dc + 56, hdata); wr64(dc + 64, A(5)); wr32(dc + 72, 0); wr32(dc + 76, 0);
            args[0] = rec; args[1] = frame; args[2] = A(4) ? A(4) : fctx; args[3] = dc;
            call64(w, handler, 4, args);
        }
        if (frame == A(0)) break;
        u = nu;
    }
    u.rip = A(1); u.r[X64_RAX] = A(3);
    if (g_seh_jb) { g_seh_resume = u; longjmp(*g_seh_jb, 1); }
    cpu_resume(c, &u);
    return A(3);
}
static uint64_t k_RtlUnwind(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[6] = { A(0), A(1), A(2), A(3), 0, 0 }; return k_RtlUnwindEx(w, c, b); }
/* __C_specific_handler: the language handler for C __try. The MSVC CRT, mingw and ntdll route every
 * __try/__except and __try/__finally through it (programs that statically link the CRT carry their own
 * copy, which runs as guest code on the same machinery; programs that import it reach this one). It reads
 * the function's scope table (the handler data behind the UNWIND_INFO) and, in the search phase, evaluates
 * the matching __except filter -- EXCEPTION_EXECUTE_HANDLER unwinds to the handler block,
 * EXCEPTION_CONTINUE_EXECUTION resumes at the fault -- while in the unwind phase it runs the __finally
 * blocks the unwind passes through. DISPATCHER_CONTEXT: +0 ControlPc, +8 ImageBase, +0x28 ContextRecord,
 * +0x38 HandlerData, +0x40 HistoryTable, +0x48 ScopeIndex. */
static uint64_t k___C_specific_handler(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t rec = A(0), frame = A(1), ctx = A(2), dc = A(3);
    uint64_t base = rd64(dc + 8), cpc = rd64(dc + 0), table = rd64(dc + 56);
    uint64_t ctxrec = rd64(dc + 40), htab = rd64(dc + 64);
    uint32_t flags = rd32(rec + 4), count, i, scope0 = rd32(dc + 72);
    int unwinding = (flags & 2u) != 0;                                /* EXCEPTION_UNWINDING */
    if (!table) return 1;
    count = rd32(table);
    if (count > 100000u) return 1;
    for (i = scope0; i < count; i++) {
        uint64_t e = table + 4 + (uint64_t)i * 16u;
        uint64_t b = base + rd32(e), en = base + rd32(e + 4);
        uint32_t hnd = rd32(e + 8), jmp = rd32(e + 12);
        if (!(cpc >= b && cpc < en)) continue;
        if (!jmp) {                                                  /* __finally: run only while unwinding */
            if (unwinding) { uint64_t fa[2] = { 1, frame }; call64(w, base + hnd, 2, fa); }
            continue;
        }
        if (unwinding) continue;                                     /* an __except body runs after the unwind */
        {
            int disp = 1;                                            /* EXCEPTION_EXECUTE_HANDLER (constant filter) */
            if (hnd != 1) {                                          /* a real filter funclet: filter(EXCEPTION_POINTERS*, frame) */
                uint64_t ep = (c->r[X64_RSP] - 0x20) & ~15ull, fa[2];
                wr64(ep, rec); wr64(ep + 8, ctx);
                fa[0] = ep; fa[1] = frame;
                disp = (int)(int32_t)(uint32_t)call64(w, base + hnd, 2, fa);
            }
            if (disp < 0) return 0;                                  /* EXCEPTION_CONTINUE_EXECUTION */
            if (disp == 0) continue;                                 /* EXCEPTION_CONTINUE_SEARCH */
            {   uint64_t b6[6] = { frame, base + jmp, rec, rd32(rec), ctxrec ? ctxrec : ctx, htab };
                wr32(dc + 72, i);                                    /* ScopeIndex: resume past this scope on a collided unwind */
                k_RtlUnwindEx(w, c, b6);                             /* unwinds to the handler; does not return */
            }
        }
    }
    return 1;                                                        /* ExceptionContinueSearch */
}
static uint64_t k_RtlCaptureContext(qwin *w, x64cpu *c, uint64_t *a) { uctx u; caller_ctx(c, &u); ctx_write(c, A(0), &u, x64_get_flags(c)); return 0; }
static uint64_t k_RtlRestoreContext(qwin *w, x64cpu *c, uint64_t *a) { uctx u; ctx_read(c, A(0), &u); x64_load_fpu(c, A(0) + 0x100); cpu_resume(c, &u); return u.r[X64_RAX]; }
static uint64_t k_RtlLookupFunctionEntry(qwin *w, x64cpu *c, uint64_t *a) { uint64_t ib = 0, fe = lookup_entry(A(0), &ib); if (A(1)) wr64(A(1), ib); return fe; }
static uint64_t k_RtlVirtualUnwind(qwin *w, x64cpu *c, uint64_t *a)
{
    uctx u;
    uint64_t hdata = 0, frame = 0, h;
    ctx_read(c, A(4), &u);
    h = virtual_unwind((int)A(0) ? (int)A(0) : 3, A(1), A(2), A(3), &u, &hdata, &frame);
    {   int i; for (i = 0; i < 16; i++) wr64(A(4) + CTX_R(i), u.r[i]); wr64(A(4) + CTX_RIP, u.rip); }
    if (A(5)) wr64(A(5), hdata);
    if (A(6)) wr64(A(6), frame);
    return A(0) ? h : 0;
}
static uint64_t k_RtlAddFunctionTable(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t k, n = (uint32_t)A(1);
    uint64_t lo = ~0ull, hi = 0;
    if (g_ndyn >= 64) return 0;
    for (k = 0; k < n; k++) { uint64_t e = A(0) + k * 12u; if (rd32(e) < lo) lo = rd32(e); if (rd32(e + 4) > hi) hi = rd32(e + 4); }
    g_dyn[g_ndyn].base = A(2); g_dyn[g_ndyn].size = hi; g_dyn[g_ndyn].table = A(0); g_dyn[g_ndyn].count = n; g_ndyn++;
    return 1;
}
static uint64_t k_RtlDeleteFunctionTable(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < g_ndyn; i++) if (g_dyn[i].table == A(0)) { g_dyn[i] = g_dyn[--g_ndyn]; return 1; } return 0; }
static uint64_t k_SetUnhandledExceptionFilter(qwin *w, x64cpu *c, uint64_t *a) { uint64_t o = g_unh_filter; g_unh_filter = A(0); return o; }
static uint64_t k_UnhandledExceptionFilter(qwin *w, x64cpu *c, uint64_t *a) { return 1; }   /* EXCEPTION_EXECUTE_HANDLER */
static uint64_t k_AddVectoredExceptionHandler(qwin *w, x64cpu *c, uint64_t *a)
{
    int i;
    if (g_nveh >= 16) return 0;
    if (A(0)) { for (i = g_nveh; i > 0; i--) g_veh[i] = g_veh[i - 1]; g_veh[0] = A(1); } else g_veh[g_nveh] = A(1);
    g_nveh++;
    return A(1);
}
static uint64_t k_RemoveVectoredExceptionHandler(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < g_nveh; i++) if (g_veh[i] == A(0)) { g_veh[i] = g_veh[--g_nveh]; return 1; } return 0; }
/* a CPU fault of the running thread as a Windows exception; 1 = a handler took it */
static int cpu_fault_to_exception(qwin *w, t64 *t, int f)
{
    x64cpu *c = &t->c;
    uctx u;
    uint64_t p[2] = { 0, 0 };
    uint32_t code;
    int np = 0, i;
    switch (f) {
    case X86_FAULT_PAGE: code = 0xC0000005u; p[0] = strstr(c->fault_msg, "write") ? 1 : 0; p[1] = c->fault_addr; np = 2; break;
    case X86_FAULT_DE: code = 0xC0000094u; break;
    case X86_FAULT_INT3: code = 0x80000003u; break;
    case X86_FAULT_UD: code = 0xC000001Du; break;
    case X86_FAULT_GP: code = 0xC0000096u; break;
    default: return 0;
    }
    for (i = 0; i < 16; i++) u.r[i] = c->r[i];
    u.rip = c->fault_eip;
    c->fault = X86_OK; c->stop = 0;
    return raise_at(w, c, &u, code, 0, np, p, u.rip);
}

/* SetFilePointerEx(h, LARGE_INTEGER distance (one register), LARGE_INTEGER *newpos, method) */
static uint64_t k_SetFilePointerEx(qwin *w, x64cpu *c, uint64_t *a)
{
    int64_t d = (int64_t)A(1);
    uint32_t hi = tmp32(w, 4), r;
    wr32(hi, (uint32_t)((uint64_t)d >> 32));
    w->last_error = 0;
    r = hle_call(w, "kernel32", "SetFilePointer", 4, (uint32_t)A(0), (uint32_t)d, hi, (uint32_t)A(3));
    if (r == 0xFFFFFFFFu && w->last_error) { tfree(w, hi); return 0; }
    if (A(2)) wr64(A(2), ((uint64_t)rd32(hi) << 32) | r);
    tfree(w, hi);
    return 1;
}

/* random numbers from the host */
static void host_random(x64cpu *c, uint64_t buf, uint64_t n)
{
    uint8_t b[256];
    FILE *f = fopen("/dev/urandom", "rb");
    while (n) {
        size_t k = n < sizeof b ? (size_t)n : sizeof b, i;
        if (!f || fread(b, 1, k, f) != k) for (i = 0; i < k; i++) b[i] = (uint8_t)rand();
        x64_write_mem(c, buf, b, k);
        buf += k; n -= k;
    }
    if (f) fclose(f);
}
static uint64_t b_ProcessPrng(qwin *w, x64cpu *c, uint64_t *a) { host_random(c, A(0), A(1)); return 1; }
static uint64_t b_BCryptGenRandom(qwin *w, x64cpu *c, uint64_t *a) { host_random(c, A(1), (uint32_t)A(2)); return 0; }
static uint64_t b_RtlGenRandom(qwin *w, x64cpu *c, uint64_t *a) { host_random(c, A(0), (uint32_t)A(1)); return 1; }

/* ---- virtual memory in the 64-bit address space (VirtualAlloc & co.)
 * Reservations are remembered; committed pages are mapped (zero-filled) when committed. Without
 * an address, a reservation goes above 4 GB (Chromium's PartitionAlloc reserves 16 GB pools). */
typedef struct { uint64_t base, size; uint32_t prot; } vres;
static vres g_vres[16384];
static int g_nvres;
static uint64_t g_vnext = 0x100000000ull;
static int vres_find(uint64_t a) { int i; for (i = 0; i < g_nvres; i++) if (a >= g_vres[i].base && a < g_vres[i].base + g_vres[i].size) return i; return -1; }
static int vres_free_range(uint64_t a, uint64_t n)
{
    int i;
    if (!n || (a + n) >> 47) return 0;
    for (i = 0; i < g_nvres; i++) if (a < g_vres[i].base + g_vres[i].size && g_vres[i].base < a + n) return 0;
    if (a < 0x100000000ull) { uint64_t p; for (p = a; p < a + n; p += 0x10000) if (x64_is_mapped(&g_thr[0].c, p)) return 0; }
    return 1;
}
static int prot_writable(uint32_t p) { return (p & (0x04 | 0x08 | 0x40 | 0x80)) != 0; }
static void commit(x64cpu *c, uint64_t a, uint64_t n, uint32_t prot)
{
    uint64_t p;
    for (p = a & ~0xFFFull; p < a + n; p += 4096) {
        if (!x64_is_mapped(c, p)) x64_map(c, p, 4096, prot_writable(prot));
        else x64_protect(c, p, 4096, prot_writable(prot));
    }
    c->mem->serial++;
}
static uint64_t k_VirtualAlloc(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t addr = A(0), n = (A(1) + 0xFFF) & ~0xFFFull;
    uint32_t type = (uint32_t)A(2), prot = (uint32_t)A(3);
    int r;
    if (!n) { w->last_error = 87; return 0; }
    if (type & 0x2000) {                                               /* MEM_RESERVE */
        if (addr) { addr &= ~0xFFFFull; if (!vres_free_range(addr, n)) { w->last_error = 487; return 0; } }
        else {
            n = (n + 0xFFFF) & ~0xFFFFull;
            for (addr = g_vnext; !vres_free_range(addr, n); addr += 0x10000) ;
            g_vnext = addr + n;
        }
        if (g_nvres >= 16384) { w->last_error = 8; return 0; }
        g_vres[g_nvres].base = addr; g_vres[g_nvres].size = n; g_vres[g_nvres].prot = prot; g_nvres++;
        if ((type & 0x1000) && prot != 1) commit(c, addr, n, prot);
        return addr;
    }
    if (type & 0x1000) {                                               /* MEM_COMMIT inside a reservation */
        if (!addr) { uint64_t b[4] = { 0, n, 0x3000, prot }; return k_VirtualAlloc(w, c, b); }
        if ((r = vres_find(addr)) < 0) {
            /* not ours: memory of the HLE (images, its heap) below 4 GB is already committed */
            if (addr < 0x100000000ull && x64_is_mapped(c, addr)) return addr & ~0xFFFull;
            { uint64_t b[4] = { addr, n, 0x3000, prot }; return k_VirtualAlloc(w, c, b); }
        }
        if (prot != 1) commit(c, addr, n + (addr & 0xFFF), prot);
        return addr & ~0xFFFull;
    }
    if (type & 0x80000) return addr;                                   /* MEM_RESET: keep */
    w->last_error = 87;
    return 0;
}
/* VirtualAlloc2(process, base, size, type, prot, params, count): VirtualAlloc with an alignment
   (MEM_ADDRESS_REQUIREMENTS) and placeholders (reserved like any reservation; replacing one commits it) */
static uint64_t k_VirtualAlloc2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t base = A(1), n = (A(2) + 0xFFFF) & ~0xFFFFull, align = 0, lo = 0, hi = 0;
    uint32_t type = (uint32_t)A(3), prot = (uint32_t)A(4), i;
    if (A(0) != ~0ull && (uint32_t)A(0) != 0xFFFFFFFFu && A(0)) { w->last_error = 87; return 0; }   /* another process */
    for (i = 0; A(5) && i < (uint32_t)A(6); i++) {
        uint64_t t = rd64(A(5) + i * 16u) & 0xFF, ptr = rd64(A(5) + i * 16u + 8);
        if (t == 1 && ptr) { lo = rd64(ptr); hi = rd64(ptr + 8); align = rd64(ptr + 16); }   /* MemExtendedParameterAddressRequirements */
    }
    if ((type & 0x4000) && base && vres_find(base) >= 0) {             /* MEM_REPLACE_PLACEHOLDER: the placeholder becomes the allocation */
        if ((type & 0x1000) && prot != 1) commit(c, base, A(2), prot);
        return base;
    }
    type &= ~(0x40000u | 0x4000u);                                      /* MEM_RESERVE_PLACEHOLDER: a reservation here */
    if (!base && (align > 0x10000 || lo)) {
        uint64_t at = lo > g_vnext ? lo : g_vnext;
        if (!align) align = 0x10000;
        at = (at + align - 1) & ~(align - 1);
        while (!vres_free_range(at, n)) { at += align; if ((hi && at + n > hi + 1) || at >> 47) { w->last_error = 8; return 0; } }
        base = at;
    }
    {   uint64_t b[4] = { base, A(2), type, prot }; return k_VirtualAlloc(w, c, b); }
}
static uint64_t k_VirtualFree(qwin *w, x64cpu *c, uint64_t *a)
{
    int r = vres_find(A(0));
    uint32_t type = (uint32_t)A(2);
    if (r < 0) {                                                       /* the HLE's (32-bit VirtualAlloc of old) */
        const qhle *e = qw_find_hle("kernel32", "VirtualFree");
        uint32_t a32[16] = { (uint32_t)A(0), (uint32_t)A(1), type };
        uint32_t v = e ? e->fn(w, a32) : 1;
        after_hle(c);
        return v;
    }
    if (type & 0x8000) {                                               /* MEM_RELEASE: all of it */
        x64_unmap(c, g_vres[r].base, g_vres[r].size);
        g_vres[r] = g_vres[--g_nvres];
    } else if (type & 0x4000) x64_unmap(c, A(0) & ~0xFFFull, (A(1) + (A(0) & 0xFFF) + 0xFFF) & ~0xFFFull);   /* MEM_DECOMMIT */
    c->mem->serial++;
    x64_tlb_flush(c);
    return 1;
}
static uint64_t k_VirtualProtect2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p;
    if (A(3)) wr32(A(3), 0x04);
    for (p = A(0) & ~0xFFFull; p < A(0) + A(1); p += 4096) if (x64_is_mapped(c, p)) x64_protect(c, p, 4096, prot_writable((uint32_t)A(2)) || (uint32_t)A(2) == 1);
    c->mem->serial++;
    x64_tlb_flush(c);
    return 1;
}
static uint64_t k_VirtualQuery2(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p = A(0) & ~0xFFFull, m = A(1), base, end, e;
    int r = vres_find(p), mapped = x64_is_mapped(c, p), k;
    if (A(2) < 48) return 0;
    for (k = 0; r < 0 && k < W64_MAXTHR; k++) {                        /* a thread's stack: one reservation, limit to base */
        uint64_t lo, hi;
        if (!g_thr[k].used || g_thr[k].done) continue;
        lo = rd64(g_thr[k].teb + 0x10); hi = rd64(g_thr[k].teb + 0x08);
        if (p >= lo && p < hi && mapped) {
            for (e = p; e < hi && x64_is_mapped(c, e); e += 4096) ;
            wr64(m, p); wr64(m + 8, lo); wr32(m + 16, 0x04); wr32(m + 20, 0); wr64(m + 24, e - p);
            wr32(m + 32, 0x1000); wr32(m + 36, 0x04); wr32(m + 40, 0x20000); wr32(m + 44, 0);
            return 48;
        }
    }
    for (k = 0; r < 0 && mapped && k < g_nmod; k++) {                 /* a module: MEM_IMAGE, the section's protection */
        uint64_t mb = g_mod[k].base, pe, sec;
        uint32_t ns, j, rva = (uint32_t)(p - mb), prot = 0x02, s0 = 0, s1 = 0x1000;
        if (p < mb || p >= mb + g_mod[k].size) continue;
        pe = mb + rd32(mb + 0x3C); ns = rd32(pe + 4) >> 16; sec = pe + 24 + (rd32(pe + 20) & 0xFFFF);
        for (j = 0; j < ns && j < 96; j++) {
            uint32_t va = rd32(sec + j * 40u + 12), vs = rd32(sec + j * 40u + 8), ch = rd32(sec + j * 40u + 36);
            vs = (vs + 0xFFFu) & ~0xFFFu;
            if (rva >= va && rva < va + vs) {
                s0 = va; s1 = va + vs;
                prot = (ch & 0x20000000u) ? ((ch & 0x80000000u) ? 0x40 : 0x20) : ((ch & 0x80000000u) ? 0x04 : 0x02);
                break;
            }
        }
        if (j == ns) { s0 = 0; s1 = 0x1000; }                           /* the headers */
        (void)s0;
        wr64(m, p); wr64(m + 8, mb); wr32(m + 16, 0x80); wr32(m + 20, 0); wr64(m + 24, mb + s1 - p);
        wr32(m + 32, 0x1000); wr32(m + 36, prot); wr32(m + 40, 0x1000000); wr32(m + 44, 0);
        return 48;
    }
    if (r >= 0) { base = g_vres[r].base; end = base + g_vres[r].size; }
    else { base = p; end = p + 0x10000000ull; }
    for (e = p; e < end && x64_is_mapped(c, e) == mapped; e += 4096) ;
    if (r < 0 && !mapped) {                                            /* free: up to the next reservation or mapping */
        int i;
        for (i = 0; i < g_nvres; i++) if (g_vres[i].base > p && g_vres[i].base < e) e = g_vres[i].base;
    }
    wr64(m, p); wr64(m + 8, r >= 0 ? base : (mapped ? p : 0)); wr32(m + 16, r >= 0 ? g_vres[r].prot : (mapped ? 0x40 : 0)); wr32(m + 20, 0);
    wr64(m + 24, e - p);
    wr32(m + 32, mapped ? 0x1000 : r >= 0 ? 0x2000 : 0x10000);         /* COMMIT, RESERVE, FREE */
    wr32(m + 36, mapped ? (x64_page(c, p)->flags & X86_PG_W ? 0x04 : 0x02) : 0);
    wr32(m + 40, mapped ? (r >= 0 ? 0x20000 : 0x1000000) : 0); wr32(m + 44, 0);   /* PRIVATE / IMAGE */
    return 48;
}

/* ntdll: the current user's registry key, and freeing what Rtl* allocated */
static uint64_t n_RtlFormatCurrentUserKeyPath(qwin *w, x64cpu *c, uint64_t *a)
{
    static const char k[] = "\\REGISTRY\\USER\\S-1-5-21-1000-1000-1000-1001";
    uint32_t n = (uint32_t)strlen(k), buf = tmp32(w, n * 2u + 2u), i;
    for (i = 0; i <= n; i++) x64_write_mem(c, buf + i * 2u, (const uint8_t[2]){ (uint8_t)k[i], 0 }, 2);
    x64_write_mem(c, A(0), (const uint8_t[4]){ (uint8_t)(n * 2), (uint8_t)((n * 2) >> 8), (uint8_t)(n * 2 + 2), (uint8_t)((n * 2 + 2) >> 8) }, 4);
    wr32(A(0) + 4, 0); wr64(A(0) + 8, buf);
    return 0;
}
static uint64_t n_RtlFreeUnicodeString(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b = rd64(A(0) + 8); if (b && b < 0x100000000ull) tfree(w, (uint32_t)b); wr64(A(0) + 8, 0); wr32(A(0), 0); return 0; }

/* ---- ntdll: strings, the registry (no keys: chrome_elf reads optional settings), process queries */
static uint64_t n_RtlInitUnicodeString(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t n = 0;
    if (A(1)) while (rd32(A(1) + n * 2) & 0xFFFF) n++;
    x64_write_mem(c, A(0), (const uint8_t[4]){ (uint8_t)(n * 2), (uint8_t)((n * 2) >> 8), (uint8_t)(A(1) ? n * 2 + 2 : 0), (uint8_t)((A(1) ? n * 2 + 2 : 0) >> 8) }, 4);
    wr32(A(0) + 4, 0); wr64(A(0) + 8, A(1));
    return 0;
}
static uint64_t n_RtlInitAnsiString(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t n = 0;
    if (A(1)) while (rd32(A(1) + n) & 0xFF) n++;
    x64_write_mem(c, A(0), (const uint8_t[4]){ (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(A(1) ? n + 1 : 0), (uint8_t)((A(1) ? n + 1 : 0) >> 8) }, 4);
    wr32(A(0) + 4, 0); wr64(A(0) + 8, A(1));
    return 0;
}
static uint32_t g_nkeys;
static uint64_t n_NtOpenKeyEx(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) wr64(A(0), 0); return 0xC0000034ull; }   /* OBJECT_NAME_NOT_FOUND */
static uint64_t n_NtCreateKey(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 0x7A000000u + (++g_nkeys) * 4u); if (A(6)) wr32(A(6), 1); return 0; }   /* REG_CREATED_NEW_KEY */
static uint64_t n_ok(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t n_not_found(qwin *w, x64cpu *c, uint64_t *a) { return 0xC0000034ull; }
static uint64_t n_bad_class(qwin *w, x64cpu *c, uint64_t *a) { return 0xC0000003ull; }   /* STATUS_INVALID_INFO_CLASS */
static uint64_t n_NtClose(qwin *w, x64cpu *c, uint64_t *a)
{
    if ((A(0) & 0xFF000000u) == 0x7A000000u) return 0;
    {   uint64_t b[1] = { A(0) }; k_CloseHandle(w, c, b); }
    return 0;
}
static uint64_t n_NtQueryInformationProcess(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t cls = (uint32_t)A(1), len = (uint32_t)A(3);
    uint64_t o = A(2);
    switch (cls) {
    case 0:                                                           /* ProcessBasicInformation */
        if (len < 48) return 0xC0000004ull;
        wr64(o, 259); wr64(o + 8, W64_PEB); wr64(o + 16, 1); wr64(o + 24, 8); wr64(o + 32, 0x10); wr64(o + 40, 4);
        if (A(4)) wr32(A(4), 48);
        return 0;
    case 7: case 0x1F: case 0x1A:                                     /* DebugPort, DebugFlags (1 = not debugged), Wow64Information */
        if (len < 4) return 0xC0000004ull;
        if (len >= 8) wr64(o, cls == 0x1F ? 1 : 0); else wr32(o, cls == 0x1F ? 1 : 0);
        if (A(4)) wr32(A(4), len >= 8 ? 8 : 4);
        return 0;
    case 0x1E: return 0xC0000353ull;                                  /* DebugObjectHandle: STATUS_PORT_NOT_SET */
    default: return 0xC0000003ull;
    }
}
static uint64_t n_NtWriteFile(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t done = tmp32(w, 4), r;
    r = hle_call(w, "kernel32", "WriteFile", 5, (uint32_t)A(0), lo32(w, A(5)), (uint32_t)A(6), done, 0);
    if (A(4)) { wr64(A(4), r ? 0 : 0xC0000001ull); wr64(A(4) + 8, rd32(done)); }
    tfree(w, done);
    return r ? 0 : 0xC0000001ull;
}
static uint64_t n_RtlNtStatusToDosError(qwin *w, x64cpu *c, uint64_t *a)
{
    switch ((uint32_t)A(0)) {
    case 0: return 0;
    case 0xC0000034: return 2; case 0xC000003A: return 3; case 0xC0000022: return 5; case 0xC0000008: return 6;
    case 0xC0000017: return 8; case 0xC000000D: return 87; case 0xC0000023: case 0xC0000004: return 24;
    case 0x80000005: return 234; case 0xC0000003: return 87;
    default: return 317;
    }
}
static uint64_t k_IsWow64Process(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr32(A(1), 0); return 1; }
static uint64_t k_IsWow64Process2(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) x64_write_mem(c, A(1), "\0\0", 2); if (A(2)) x64_write_mem(c, A(2), "\x64\x86", 2); return 1; }

/* ---- the version a 64-bit program sees: Windows 10 22H2 (19045), Professional */
static uint64_t ver_fill(qwin *w, x64cpu *c, uint64_t o, int wide)
{
    uint32_t size = rd32(o), i;
    wr32(o + 4, 10); wr32(o + 8, 0); wr32(o + 12, 19045); wr32(o + 16, 2);
    for (i = 0; i < (wide ? 256u : 128u); i += 4) wr32(o + 20 + i, 0);
    if (size >= (wide ? 284u : 156u)) {                               /* OSVERSIONINFOEX: no service pack, a workstation */
        uint64_t x = o + 20 + (wide ? 256 : 128);
        wr32(x, 0); x64_write_mem(c, x + 4, (const uint8_t[4]){ 0x00, 0x01, 1, 0 }, 4);   /* suite SINGLEUSERTS, VER_NT_WORKSTATION */
    }
    return 1;
}
static uint64_t k_GetVersionExW(qwin *w, x64cpu *c, uint64_t *a) { return ver_fill(w, c, A(0), 1); }
static uint64_t k_GetVersionExA(qwin *w, x64cpu *c, uint64_t *a) { return ver_fill(w, c, A(0), 0); }
static uint64_t n_RtlGetVersion(qwin *w, x64cpu *c, uint64_t *a) { ver_fill(w, c, A(0), 1); return 0; }
static uint64_t k_GetVersion(qwin *w, x64cpu *c, uint64_t *a) { return (19045u << 16) | 10u; }
static uint64_t k_GetProductInfo(qwin *w, x64cpu *c, uint64_t *a) { if (A(4)) wr32(A(4), 0x30); return 1; }   /* PRODUCT_PROFESSIONAL */
static uint64_t n_RtlGetNtVersionNumbers(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) wr32(A(0), 10); if (A(1)) wr32(A(1), 0); if (A(2)) wr32(A(2), 0xF0000000u | 19045u); return 0; }

/* ---- security: one user (S-1-5-21-1000-1000-1000-1001), permissive descriptors. Enough for
 * programs that build ACLs for their pipes and files; nothing is enforced. */
static uint64_t make_sid(qwin *w, x64cpu *c, int auth, int nsub, const uint32_t *sub)
{
    uint32_t sid = tmp32(w, 8 + 4u * (uint32_t)nsub), i;
    x64_write_mem(c, sid, (const uint8_t[8]){ 1, (uint8_t)nsub, 0, 0, 0, 0, 0, (uint8_t)auth }, 8);
    for (i = 0; i < (uint32_t)nsub; i++) wr32(sid + 8 + i * 4u, sub[i]);
    return sid;
}
static uint64_t user_sid(qwin *w, x64cpu *c) { static uint64_t s; static const uint32_t sub[5] = { 21, 1000, 1000, 1000, 1001 }; if (!s) s = make_sid(w, c, 5, 5, sub); return s; }
static uint32_t sid_len(uint64_t sid) { return 8 + 4u * (rd32(sid) >> 8 & 0xFF); }
static uint64_t s_ConvertStringSDToSD(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t sd = tmp32(w, 20), i;
    for (i = 0; i < 20; i += 4) wr32(sd + i, 0);
    x64_write_mem(c, sd, (const uint8_t[4]){ 1, 0, 0x04, 0x80 }, 4);  /* revision 1, SE_DACL_PRESENT | SE_SELF_RELATIVE, DACL NULL = everyone */
    if (A(2)) wr64(A(2), sd);
    if (A(3)) wr32(A(3), 20);
    return 1;
}
static uint64_t s_ConvertSidToStringSidW(qwin *w, x64cpu *c, uint64_t *a)
{
    char t[200]; wchar16 wt[200]; uint32_t n, i, buf;
    uint64_t sid = A(0);
    int L = snprintf(t, sizeof t, "S-1-%u", (unsigned)(rd32(sid + 4) >> 24));
    n = rd32(sid) >> 8 & 0xFF;
    for (i = 0; i < n && L < 180; i++) L += snprintf(t + L, sizeof t - (size_t)L, "-%u", rd32(sid + 8 + i * 4u));
    a2w(wt, t, 200);
    buf = tmp32(w, (uint32_t)(L + 1) * 2u);
    qw_wr_wstr(w, buf, wt, 200);
    wr64(A(1), buf);
    return 1;
}
static uint64_t s_ConvertStringSidToSidW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wt[200]; char t[200], *p; uint32_t sub[15]; int n = 0, auth;
    rdwstr(A(0), wt, 200); w2a(t, wt, 200);
    {   /* SDDL's two-letter names */
        static const char *const al[][2] = { { "WD", "S-1-1-0" }, { "SY", "S-1-5-18" }, { "BA", "S-1-5-32-544" }, { "BU", "S-1-5-32-545" },
            { "AU", "S-1-5-11" }, { "LS", "S-1-5-19" }, { "NS", "S-1-5-20" }, { "AN", "S-1-5-7" }, { "IU", "S-1-5-4" }, { "CO", "S-1-3-0" },
            { "CG", "S-1-3-1" }, { "OW", "S-1-3-4" }, { "RC", "S-1-5-12" }, { "AC", "S-1-15-2-1" }, { "LW", "S-1-16-4096" }, { "ME", "S-1-16-8192" },
            { "HI", "S-1-16-12288" }, { "SI", "S-1-16-16384" }, { "WR", "S-1-5-33" }, { "BG", "S-1-5-32-546" }, { "PS", "S-1-5-10" } };
        unsigned k;
        for (k = 0; k < sizeof al / sizeof al[0]; k++) if (!strcmp(t, al[k][0])) { snprintf(t, sizeof t, "%s", al[k][1]); break; }
    }
    if (strncmp(t, "S-1-", 4)) { if (w->verbose) qw_log(w, "ConvertStringSidToSid(%s): not a SID", t); w->last_error = 1337; return 0; }
    auth = atoi(t + 4);
    for (p = strchr(t + 4, '-'); p && n < 15; p = strchr(p + 1, '-')) sub[n++] = (uint32_t)strtoul(p + 1, NULL, 10);
    wr64(A(1), make_sid(w, c, auth, n, sub));
    return 1;
}
static uint64_t s_GetTokenInformation(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t cls = (uint32_t)A(1), len = (uint32_t)A(3), need;
    uint64_t o = A(2);
    switch (cls) {
    case 1: case 4: case 5:                                           /* TokenUser / TokenOwner / TokenPrimaryGroup: SID_AND_ATTRIBUTES or a pointer + SID */
        need = 16 + sid_len(user_sid(w, c));
        if (A(4)) wr32(A(4), need);
        if (len < need) { w->last_error = 122; return 0; }
        { uint8_t b[64]; x64_read_mem(c, user_sid(w, c), b, sid_len(user_sid(w, c))); x64_write_mem(c, o + 16, b, sid_len(user_sid(w, c))); }
        wr64(o, o + 16); wr64(o + 8, 0);
        return 1;
    case 20: case 18: case 25:                                        /* TokenElevation (0), TokenElevationType (1 default), TokenIntegrityLevel */
        if (cls == 25) {
            static const uint32_t sub[1] = { 0x2000 };                /* medium */
            uint64_t sid = make_sid(w, c, 16, 1, sub);
            need = 16 + 12;
            if (A(4)) wr32(A(4), need);
            if (len < need) { w->last_error = 122; return 0; }
            { uint8_t b[12]; x64_read_mem(c, sid, b, 12); x64_write_mem(c, o + 16, b, 12); }
            wr64(o, o + 16); wr32(o + 8, 0x20); wr32(o + 12, 0);
            return 1;
        }
        if (A(4)) wr32(A(4), 4);
        if (len < 4) { w->last_error = 122; return 0; }
        wr32(o, cls == 18 ? 1 : 0);
        return 1;
    case 12:                                                          /* TokenSessionId */
        if (A(4)) wr32(A(4), 4);
        wr32(o, 1);
        return 1;
    case 29: if (A(4)) wr32(A(4), 4); wr32(o, 0); return 1;           /* TokenIsAppContainer */
    default:
        w->last_error = 87;
        return 0;
    }
}
static uint64_t s_OpenProcessToken(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), 0x7B000004u); return 1; }
static uint64_t s_OpenThreadToken(qwin *w, x64cpu *c, uint64_t *a) { w->last_error = 1008; return 0; }   /* ERROR_NO_TOKEN: the process token applies */
static uint64_t s_GetLengthSid(qwin *w, x64cpu *c, uint64_t *a) { return sid_len(A(0)); }
static uint64_t s_IsValidSid(qwin *w, x64cpu *c, uint64_t *a) { return A(0) && (rd32(A(0)) & 0xFF) == 1; }
static uint64_t s_CopySid(qwin *w, x64cpu *c, uint64_t *a) { uint8_t b[72]; uint32_t n = sid_len(A(2)); if (n > A(0) || n > sizeof b) { w->last_error = 122; return 0; } x64_read_mem(c, A(2), b, n); x64_write_mem(c, A(1), b, n); return 1; }
static uint64_t s_EqualSid(qwin *w, x64cpu *c, uint64_t *a) { uint8_t x[72], y[72]; uint32_t n = sid_len(A(0)); if (n != sid_len(A(1)) || n > 72) return 0; x64_read_mem(c, A(0), x, n); x64_read_mem(c, A(1), y, n); return !memcmp(x, y, n); }
static uint64_t s_AllocateAndInitializeSid(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t sub[8], i, n = (uint32_t)A(1) & 0xFF;
    for (i = 0; i < n && i < 8; i++) sub[i] = (uint32_t)A(2 + i);
    wr64(A(10), make_sid(w, c, (int)(rd32(A(0) + 4) >> 8 & 0xFF), (int)n, sub));
    return 1;
}
static uint64_t s_CreateWellKnownSid(qwin *w, x64cpu *c, uint64_t *a)
{
    static const struct { uint32_t type; int auth, n; uint32_t sub[2]; } k[] = {
        { 1, 1, 1, { 0 } }, { 22, 5, 1, { 18 } }, { 26, 5, 2, { 32, 544 } }, { 27, 5, 2, { 32, 545 } }, { 66, 16, 1, { 0x1000 } }, { 67, 16, 1, { 0x2000 } },
        { 68, 16, 1, { 0x3000 } }, { 65, 16, 1, { 0 } }, { 84, 15, 2, { 2, 1 } }, { 83, 15, 2, { 2, 1 } } };
    unsigned i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) if (k[i].type == (uint32_t)A(0)) {
        uint64_t sid = make_sid(w, c, k[i].auth, k[i].n, k[i].sub);
        uint32_t n = sid_len(sid);
        uint8_t b[64];
        if (A(3)) { if (rd32(A(3)) < n) { wr32(A(3), n); w->last_error = 122; return 0; } wr32(A(3), n); }
        x64_read_mem(c, sid, b, n); x64_write_mem(c, A(2), b, n);
        return 1;
    }
    w->last_error = 87;
    return 0;
}
static uint64_t s_one(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t s_InitializeSecurityDescriptor(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < 40; i += 8) wr64(A(0) + (uint64_t)i, 0); x64_write_mem(c, A(0), "\x01", 1); return 1; }
static uint64_t s_SetEntriesInAclW(qwin *w, x64cpu *c, uint64_t *a) { uint32_t acl = tmp32(w, 8); wr64(acl, 0); x64_write_mem(c, acl, (const uint8_t[4]){ 2, 0, 8, 0 }, 4); if (A(3)) wr64(A(3), acl); return 0; }
static uint64_t s_GetSecurityInfo(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 3; i < 8; i++) if (A(i)) wr64(A(i), 0); if (A(7)) { uint64_t b[4] = { 0, 1, 0, 0 }; uint32_t cell = tmp32(w, 8); b[2] = cell; s_ConvertStringSDToSD(w, c, b); wr64(A(7), rd64(cell)); } return 0; }

/* EXPLICIT_ACCESS_W (48 bytes): permissions, mode, inheritance, TRUSTEE_W { multiple trustee, op, form, type, name } */
static uint64_t s_BuildExplicitAccessWithNameW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t e = A(0); int i;
    for (i = 0; i < 48; i += 8) wr64(e + (uint64_t)i, 0);
    wr32(e, (uint32_t)A(2)); wr32(e + 4, (uint32_t)A(3)); wr32(e + 8, (uint32_t)A(4));
    wr32(e + 24, 1); wr32(e + 28, 0); wr64(e + 32, 0); wr64(e + 40, A(1));   /* TRUSTEE_IS_NAME */
    return 0;
}
static uint64_t s_BuildTrusteeWithSidW(qwin *w, x64cpu *c, uint64_t *a) { uint64_t t = A(0); wr64(t, 0); wr32(t + 8, 0); wr32(t + 12, 0); wr32(t + 16, 0); wr32(t + 20, 0); wr64(t + 24, A(1)); return 0; }

/* CommandLineToArgvW(cmdline, int *argc): one block with the pointer array and the strings */
static uint64_t sh_CommandLineToArgvW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 in[2048];
    int n = 0, i = 0, k, starts[128], lens[128];
    static wchar16 out[2048];
    int o = 0;
    uint32_t blk, strs;
    rdwstr(A(0), in, 2048);
    while (in[i] && n < 127) {
        int q = 0, bs;
        while (in[i] == ' ' || in[i] == '\t') i++;
        if (!in[i]) break;
        starts[n] = o;
        while (in[i] && (q || (in[i] != ' ' && in[i] != '\t'))) {
            for (bs = 0; in[i] == '\\'; i++) bs++;
            if (in[i] == '"') {
                for (k = 0; k < bs / 2; k++) out[o++] = '\\';
                if (bs & 1) out[o++] = '"'; else q = !q;
                i++;
            } else { for (k = 0; k < bs; k++) out[o++] = '\\'; if (in[i] && (q || (in[i] != ' ' && in[i] != '\t'))) out[o++] = in[i++]; }
            if (o > 2000) break;
        }
        out[o++] = 0;
        lens[n] = o - starts[n];
        n++;
    }
    blk = tmp32(w, (uint32_t)(n + 1) * 8u + (uint32_t)o * 2u + 2u);
    strs = blk + (uint32_t)(n + 1) * 8u;
    for (k = 0; k < n; k++) wr64(blk + (uint32_t)k * 8u, strs + (uint32_t)starts[k] * 2u);
    wr64(blk + (uint32_t)n * 8u, 0);
    for (k = 0; k < o; k++) x64_write_mem(c, strs + (uint32_t)k * 2u, (const uint8_t[2]){ (uint8_t)out[k], (uint8_t)(out[k] >> 8) }, 2);
    (void)lens;
    if (A(1)) wr32(A(1), (uint32_t)n);
    return blk;
}

/* ---- Authenticode (wintrust/crypt32): the signer's real certificate, trusted without checking.
 * State block: provider data (0x100) -> signer (0x100, one certificate in its chain) ->
 * CRYPT_PROVIDER_CERT (0x60) -> CERT_CONTEXT (0x28) -> CERT_INFO (0x100) and the DER bytes. */
static uint64_t wt_WinVerifyTrust(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t wd = A(2), fi, path;
    uint32_t action, blk, i;
    wchar16 wp[600]; char win[600], host[1200];
    uint8_t *der; size_t n = 0;
    if (!wd) return 0x80070057ull;
    action = rd32(wd + 48);
    if (action == 2) { uint64_t st = rd64(wd + 56); if (st) tfree(w, (uint32_t)st); wr64(wd + 56, 0); return 0; }   /* WTD_STATEACTION_CLOSE */
    if (rd32(wd + 32) != 1 || !(fi = rd64(wd + 40)) || !(path = rd64(fi + 8))) return 0x800B0100ull;   /* only files: TRUST_E_NOSIGNATURE */
    rdwstr(path, wp, 600); w2a(win, wp, 600);
    qw_fs_map(w, win, host, sizeof host);
    if (!(der = ac_signer_cert(host, &n))) { if (w->verbose) qw_log(w, "WinVerifyTrust(%s): not signed", win); return 0x800B0100ull; }
    blk = tmp32(w, 0x100 + 0x100 + 0x60 + 0x28 + 0x100 + (uint32_t)n + 16);
    for (i = 0; i < 0x388; i += 8) wr64(blk + i, 0);
    {   uint32_t prov = blk, sgnr = blk + 0x100, pcert = sgnr + 0x100, ctx = pcert + 0x60, info = ctx + 0x28, data = info + 0x100;
        x64_write_mem(c, data, der, n);
        wr32(prov, 0x100); wr32(prov + 0x88, 1); wr64(prov + 0x90, sgnr);   /* csSigners, pasSigners (layout of our own: read back by WTHelper*) */
        wr32(sgnr, 0x100); wr32(sgnr + 0x18, 1); wr64(sgnr + 0x20, pcert); /* csCertChain, pasCertChain */
        wr32(pcert, 0x60); wr64(pcert + 8, ctx); wr32(pcert + 0x10, 1);     /* pCert, fCommercial */
        wr32(ctx, 0x10001); wr64(ctx + 8, data); wr32(ctx + 16, (uint32_t)n); wr64(ctx + 24, info);   /* X509_ASN_ENCODING | PKCS_7_ASN_ENCODING */
        wr32(info, 2);
    }
    free(der);
    if (action == 1) wr64(wd + 56, blk); else tfree(w, blk);       /* WTD_STATEACTION_VERIFY keeps the state */
    if (w->verbose) qw_log(w, "WinVerifyTrust(%s): signed, %u-byte certificate", win, (unsigned)n);
    return 0;
}
static uint64_t wt_ProvDataFromStateData(qwin *w, x64cpu *c, uint64_t *a) { return A(0); }
static uint64_t wt_GetProvSignerFromChain(qwin *w, x64cpu *c, uint64_t *a) { if (!A(0) || A(1) >= rd32(A(0) + 0x88) || A(2)) return 0; return rd64(A(0) + 0x90); }
static uint64_t wt_GetProvCertFromChain(qwin *w, x64cpu *c, uint64_t *a) { if (!A(0) || A(1) >= rd32(A(0) + 0x18)) return 0; return rd64(A(0) + 0x20); }
static uint64_t wt_fail(qwin *w, x64cpu *c, uint64_t *a) { w->last_error = 0x80092004u; return 0; }   /* catalogs: none */
static uint64_t cr_CertGetCertificateContextProperty(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t prop = (uint32_t)A(1), n = rd32(A(0) + 16), hl;
    uint8_t *der, h[32];
    if (prop != 3 && prop != 107 && prop != 15 && prop != 24) { w->last_error = 0x80092004u; return 0; }   /* SHA1, SHA256, SIGNATURE_HASH, ISSUER_SERIAL_NUMBER_MD5? */
    hl = prop == 107 ? 32 : 20;
    if (!A(2)) { wr32(A(3), hl); return 1; }
    if (rd32(A(3)) < hl) { wr32(A(3), hl); w->last_error = 234; return 0; }
    if (!(der = (uint8_t *)malloc(n))) return 0;
    x64_read_mem(c, rd64(A(0) + 8), der, n);
    if (hl == 32) ac_sha256(der, n, h); else ac_sha1(der, n, h);
    free(der);
    x64_write_mem(c, A(2), h, hl);
    wr32(A(3), hl);
    return 1;
}

static uint64_t com_no_class(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 0); if (A(2) > 0xFFFF) wr64(A(2), 0); return 0x80040111ull; }   /* CLASS_E_CLASSNOTAVAILABLE */
static uint64_t s_GetSecurityDescriptorControl(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) x64_write_mem(c, A(1), (const uint8_t[2]){ 0x04, 0x80 }, 2); if (A(2)) wr32(A(2), 1); return 1; }
static uint64_t n_RtlCaptureStackBackTrace(qwin *w, x64cpu *c, uint64_t *a) { if (A(3)) wr32(A(3), 0); return 0; }

static uint64_t s_GetSecurityDescriptorOwner(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), user_sid(w, c)); if (A(2)) wr32(A(2), 0); return 1; }

/* not a packaged (Store) app */
static uint64_t k_no_package(qwin *w, x64cpu *c, uint64_t *a) { if (A(0) && A(0) < 0x10000000000ull && x64_is_mapped(c, A(0))) wr32(A(0), 0); return 15700; }   /* APPMODEL_ERROR_NO_PACKAGE */
static uint64_t k_GetProcessTimes(qwin *w, x64cpu *c, uint64_t *a)
{
    struct timespec ts; uint64_t now, cpu;
    clock_gettime(CLOCK_REALTIME, &ts); now = (uint64_t)ts.tv_sec * 10000000u + (uint64_t)ts.tv_nsec / 100u + 116444736000000000ull;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts); cpu = (uint64_t)ts.tv_sec * 10000000u + (uint64_t)ts.tv_nsec / 100u;
    if (A(1)) wr64(A(1), now - cpu); if (A(2)) wr64(A(2), 0); if (A(3)) wr64(A(3), cpu / 10); if (A(4)) wr64(A(4), cpu - cpu / 10);
    return 1;
}
static uint64_t o_CoIncrementMTAUsage(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) wr64(A(0), 0x7C0000F0u); return 0; }

/* GetModuleFileName: the program's path, or a DLL's next to it */
static int module_path(qwin *w, uint64_t h, char *out, size_t n)
{
    const char *b = strrchr(w->exe_path, '/');
    char exe[600];
    int i;
    if (w->exe_win[0]) snprintf(exe, sizeof exe, "%s", w->exe_win); else snprintf(exe, sizeof exe, "C:\\%s", b ? b + 1 : w->exe_path);
    if (!h || h == w->image_base) { snprintf(out, n, "%s", exe); return 1; }
    for (i = 0; i < g_nmod; i++) if (g_mod[i].base == h) {
        char *bs = strrchr(exe, '\\');
        if (bs) bs[1] = 0;
        snprintf(out, n, "%s%s", exe, g_mod[i].file);
        return 1;
    }
    {   const char *hn = qw_hle_module_name_x(w, (uint32_t)h);
        if (hn) { snprintf(out, n, "C:\\windows\\system32\\%s.dll", hn); return 1; } }
    return 0;
}
static uint64_t k_GetModuleFileNameW(qwin *w, x64cpu *c, uint64_t *a)
{
    char p[600]; wchar16 t[600]; uint32_t n;
    if (!module_path(w, A(0), p, sizeof p)) { w->last_error = 126; return 0; }
    a2w(t, p, 600);
    n = (uint32_t)wlen16(t);
    if (A(2) <= n) { if (A(2)) { t[A(2) - 1] = 0; wrwstr(A(1), t, (int)A(2)); } w->last_error = 122; return A(2); }
    wrwstr(A(1), t, (int)A(2));
    return n;
}
static uint64_t k_GetModuleFileNameA(qwin *w, x64cpu *c, uint64_t *a)
{
    char p[600]; uint32_t n;
    if (!module_path(w, A(0), p, sizeof p)) { w->last_error = 126; return 0; }
    n = (uint32_t)strlen(p);
    if (A(2) <= n) { if (A(2)) { p[A(2) - 1] = 0; x64_write_mem(c, A(1), p, A(2)); } w->last_error = 122; return A(2); }
    x64_write_mem(c, A(1), p, n + 1);
    return n;
}

/* CompareStringOrdinal(s1, n1, s2, n2, ignore case): CSTR_LESS_THAN 1, EQUAL 2, GREATER 3 */
static uint64_t k_CompareStringOrdinal(qwin *w, x64cpu *c, uint64_t *a)
{
    int32_t n1 = (int32_t)A(1), n2 = (int32_t)A(3);
    uint64_t i;
    if (n1 < 0) { n1 = 0; while (rd32(A(0) + (uint64_t)n1 * 2) & 0xFFFF) n1++; }
    if (n2 < 0) { n2 = 0; while (rd32(A(2) + (uint64_t)n2 * 2) & 0xFFFF) n2++; }
    for (i = 0; i < (uint64_t)n1 && i < (uint64_t)n2; i++) {
        uint32_t x = rd32(A(0) + i * 2) & 0xFFFF, y = rd32(A(2) + i * 2) & 0xFFFF;
        if (A(4)) { if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x >= 0xE0 && x <= 0xFE && x != 0xF7) x -= 32; if (y >= 0xE0 && y <= 0xFE && y != 0xF7) y -= 32; }
        if (x != y) return x < y ? 1 : 3;
    }
    return n1 == n2 ? 2 : n1 < n2 ? 1 : 3;
}

static uint64_t k_GetCurrentThreadStackLimits(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), rd64(g_cur->teb + 0x10)); wr64(A(1), rd64(g_cur->teb + 8)); return 0; }

/* ---- sections (CreateFileMapping) in the 64-bit address space: one block per section, every view
 * of it is that block (one process: views alias as on Windows); a file's contents are read in. */
#define W64_SEC_BASE 0x79000000u
struct w64sec { int used; uint64_t mem, size; char name[128]; int refs, ro; };   /* one per handle: ro = no write access through it */
typedef struct w64sec w64sec;
#define W64_NSEC 4096
static w64sec g_sec[W64_NSEC];
static w64sec *sec_of(uint64_t h) { uint64_t i = (h - W64_SEC_BASE) / 4u; return h >= W64_SEC_BASE && i < W64_NSEC && g_sec[i].used ? &g_sec[i] : NULL; }
/* NtQuerySection(h, SectionBasicInformation 0, info, len, retlen): { base, attributes (SEC_COMMIT), size } */
static uint64_t n_NtQuerySection(qwin *w, x64cpu *c, uint64_t *a)
{
    w64sec *s = sec_of(A(0));
    if (!s) return 0xC0000008ull;                                       /* STATUS_INVALID_HANDLE */
    if ((uint32_t)A(1) != 0) return 0xC0000003ull;                     /* STATUS_INVALID_INFO_CLASS */
    if ((uint32_t)A(3) < 24) return 0xC0000004ull;                     /* STATUS_INFO_LENGTH_MISMATCH */
    wr64(A(2), s->mem); wr32(A(2) + 8, 0x08000000u); wr32(A(2) + 12, 0); wr64(A(2) + 16, s->size);
    if (A(4)) wr32(A(4), 24);
    return 0;
}
/* a section's memory: freed when no handle and no view is left */
typedef struct { uint64_t mem, size; int refs, base_used; } secmem;   /* base_used: a view sits on the block itself */
typedef struct { uint64_t va, n, mem; int alias; } secview;         /* alias: own addresses on the block's pages */
static secview g_view[W64_NSEC]; static int g_nview;
static secmem g_secmem[W64_NSEC]; static int g_nsecmem;
static void secmem_ref(qwin *w, uint64_t mem, uint64_t size, int d)
{
    int i;
    for (i = 0; i < g_nsecmem; i++) if (g_secmem[i].mem == mem) break;
    if (i == g_nsecmem) { if (d < 0 || g_nsecmem == W64_NSEC) return; g_secmem[i].mem = mem; g_secmem[i].size = size; g_secmem[i].refs = 0; g_secmem[i].base_used = 0; g_nsecmem++; }
    g_secmem[i].refs += d;
    if (g_secmem[i].refs <= 0) {
        uint64_t b[3] = { mem, 0, 0x8000 };                            /* MEM_RELEASE */
        k_VirtualFree(w, &g_cur->c, b);
        g_secmem[i] = g_secmem[--g_nsecmem];
    }
}
static void sec_close(uint64_t h)
{
    w64sec *s = sec_of(h);
    if (!s || --s->refs > 0) return;
    s->used = 0;
    secmem_ref(&g_w, s->mem, s->size, -1);
}
static uint64_t k_CreateFileMapping(qwin *w, x64cpu *c, uint64_t *a, int wide)
{
    uint64_t size = (A(3) << 32) | (uint32_t)A(4), hf = A(0);
    char name[128] = "";
    int i;
    if (A(5)) { if (wide) { wchar16 t[128]; rdwstr(A(5), t, 128); w2a(name, t, 128); } else rdstr(A(5), name, sizeof name); }
    if (name[0]) for (i = 0; i < W64_NSEC; i++) if (g_sec[i].used && !strcmp(g_sec[i].name, name)) { g_sec[i].refs++; w->last_error = 183; return W64_SEC_BASE + (uint32_t)i * 4u; }
    if (hf != ~0ull && hf != 0xFFFFFFFFull && !size) {               /* a file, all of it */
        const char *h = qw_file_host((uint32_t)hf); struct stat st;
        if (h && !stat(h, &st)) size = (uint64_t)st.st_size;
    }
    if (!size) { w->last_error = 1006; return 0; }                   /* ERROR_FILE_INVALID */
    for (i = 0; i < W64_NSEC && g_sec[i].used; i++) ;
    if (i == W64_NSEC) { w->last_error = 8; return 0; }
    {   uint64_t b[4] = { 0, (size + 0xFFFF) & ~0xFFFFull, 0x3000, 0x04 };
        uint64_t mem = k_VirtualAlloc(w, c, b);
        if (!mem) return 0;
        if (hf != ~0ull && hf != 0xFFFFFFFFull) {                    /* file contents */
            const char *h = qw_file_host((uint32_t)hf);
            FILE *f = h ? fopen(h, "rb") : NULL;
            if (f) { uint8_t buf[65536]; size_t got; uint64_t at = 0; while ((got = fread(buf, 1, sizeof buf, f)) > 0 && at < size) { x64_write_mem(c, mem + at, buf, got); at += got; } fclose(f); }
        }
        g_sec[i].used = 1; g_sec[i].mem = mem; g_sec[i].size = size; g_sec[i].refs = 1;
        secmem_ref(w, mem, size, 1);
        g_sec[i].ro = ((uint32_t)A(2) & 0xFF) == 0x02 || ((uint32_t)A(2) & 0xFF) == 0x20;   /* PAGE_READONLY, PAGE_EXECUTE_READ */
        snprintf(g_sec[i].name, sizeof g_sec[i].name, "%s", name);
    }
    w->last_error = 0;
    return W64_SEC_BASE + (uint32_t)i * 4u;
}
static uint64_t k_CreateFileMappingW(qwin *w, x64cpu *c, uint64_t *a) { return k_CreateFileMapping(w, c, a, 1); }
static uint64_t k_CreateFileMappingA(qwin *w, x64cpu *c, uint64_t *a) { return k_CreateFileMapping(w, c, a, 0); }
static uint64_t k_OpenFileMappingW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[128]; char name[128]; int i;
    rdwstr(A(2), t, 128); w2a(name, t, 128);
    for (i = 0; i < W64_NSEC; i++) if (g_sec[i].used && name[0] && !strcmp(g_sec[i].name, name)) { g_sec[i].refs++; return W64_SEC_BASE + (uint32_t)i * 4u; }
    w->last_error = 2;
    return 0;
}
static uint64_t k_MapViewOfFile(qwin *w, x64cpu *c, uint64_t *a)
{
    w64sec *s = sec_of(A(0));
    uint64_t off = (A(2) << 32) | (uint32_t)A(3);
    if (!s) {                                                          /* the HLE's older mappings */
        const qhle *e = qw_find_hle("kernel32", "MapViewOfFile");
        uint32_t a32[16] = { (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3), (uint32_t)A(4) }, r;
        r = e ? e->fn(w, a32) : 0;
        after_hle(c);
        return r;
    }
    if (off > s->size) { w->last_error = 87; return 0; }
    if (s->ro && ((uint32_t)A(1) & 2)) { if (w->verbose) qw_log(w, "MapViewOfFile(%llx, access %x): read-only handle", (unsigned long long)A(0), (unsigned)A(1)); w->last_error = 5; return 0; }   /* FILE_MAP_WRITE through a read-only handle */
    {   /* every view its own addresses, as on Windows (Chromium keys its bookkeeping on them): the first one on
           the block itself, the others in a reservation whose pages are the block's pages */
        uint64_t len = A(4) ? A(4) : s->size - off, page0 = s->mem + (off & ~0xFFFull), n = (len + (off & 0xFFF) + 0xFFF) & ~0xFFFull, va, k;
        int m, wr = !s->ro && ((uint32_t)A(1) & 2);
        for (m = 0; m < g_nsecmem && g_secmem[m].mem != s->mem; m++) ;
        if (g_nview == W64_NSEC) { w->last_error = 8; return 0; }
        if (m < g_nsecmem && !g_secmem[m].base_used) {
            g_secmem[m].base_used = 1;
            va = page0;
            g_view[g_nview].alias = 0;
        } else {
            uint64_t b[4] = { 0, n, 0x2000, 0x04 };
            if (!(va = k_VirtualAlloc(w, c, b))) return 0;
            for (k = 0; k < n; k += 4096) { x86page *e = x64_page(c, page0 + k); if (e) x64_map_ext(c, va + k, 4096, e->mem, wr || ((uint32_t)A(1) & 2)); }
            c->mem->serial++;
            g_view[g_nview].alias = 1;
        }
        g_view[g_nview].va = va; g_view[g_nview].n = n; g_view[g_nview].mem = s->mem; g_nview++;
        secmem_ref(w, s->mem, s->size, 1);                             /* the view keeps the memory */
        return va + (off & 0xFFF);
    }
}
static uint64_t k_MapViewOfFileEx(qwin *w, x64cpu *c, uint64_t *a) { return k_MapViewOfFile(w, c, a); }
static uint64_t k_UnmapViewOfFile(qwin *w, x64cpu *c, uint64_t *a)
{
    int i, m;
    for (i = 0; i < g_nview; i++) if (A(0) >= g_view[i].va && A(0) < g_view[i].va + g_view[i].n) break;
    if (i == g_nview) return 1;
    {   secview v = g_view[i];
        g_view[i] = g_view[--g_nview];
        if (v.alias) { uint64_t b[3] = { v.va, 0, 0x8000 }; k_VirtualFree(w, c, b); }   /* the alias pages go, not the block's */
        else for (m = 0; m < g_nsecmem; m++) if (g_secmem[m].mem == v.mem) g_secmem[m].base_used = 0;
        for (m = 0; m < g_nsecmem; m++) if (g_secmem[m].mem == v.mem) { secmem_ref(w, v.mem, g_secmem[m].size, -1); break; }
    }
    return 1;
}
static uint64_t k_DuplicateHandle(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t h = A(1);
    w64sec *s = sec_of(h);
    if (h == ~1ull || (uint32_t)h == 0xFFFFFFFEu || thread_by_handle(h)) {   /* a thread (GetCurrentThread too): its real handle */
        t64 *t = (uint32_t)h == 0xFFFFFFFEu ? g_cur : thread_by_handle(h);
        t->hrefs++;
        if ((uint32_t)A(6) & 1) t->hrefs--;                            /* DUPLICATE_CLOSE_SOURCE */
        if (A(3)) wr64(A(3), t->handle);
        return 1;
    }
    if (h == ~0ull || (uint32_t)h == 0xFFFFFFFFu) { if (A(3)) wr64(A(3), ~0ull); return 1; }   /* the process itself */
    if (s) {                                                           /* a section: a new handle with the access asked for */
        int ro = ((uint32_t)A(6) & 2) ? s->ro : !((uint32_t)A(4) & 2), i;   /* DUPLICATE_SAME_ACCESS, else FILE_MAP_WRITE asked? */
        if (w->verbose) qw_log(w, "DuplicateHandle(section %llx, access %x, options %x): %s", (unsigned long long)h, (unsigned)A(4), (unsigned)A(6), s->ro && !ro ? "denied (read-only)" : ro ? "read-only" : "writable");
        if (s->ro && !ro) { w->last_error = 5; return 0; }              /* no write access from a read-only handle (Windows bounds dup access to the source handle; Chromium's read-only regions depend on this) */
        for (i = 0; i < W64_NSEC && g_sec[i].used; i++) ;
        if (i == W64_NSEC) { w->last_error = 4; return 0; }
        g_sec[i] = *s; g_sec[i].ro = ro; g_sec[i].name[0] = 0; g_sec[i].refs = 1;
        secmem_ref(w, s->mem, s->size, 1);
        if ((uint32_t)A(6) & 1) sec_close(h);                          /* DUPLICATE_CLOSE_SOURCE */
        if (A(3)) wr64(A(3), W64_SEC_BASE + (uint32_t)i * 4u);
        return 1;
    }
    if (pipe_idx(h) >= 0) { g_pipe[pipe_idx(h)].refs++; if (A(3)) wr64(A(3), h); return 1; }
    if (!s && !thread_by_handle(h) && (h & 0xFF000000u) != 0x7A000000u && (h & 0xFF000000u) != 0x7B000000u) {
        const qhle *e = qw_find_hle("kernel32", "DuplicateHandle");
        uint32_t cell = tmp32(w, 4), a32[16] = { (uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), cell, (uint32_t)A(4), (uint32_t)A(5), (uint32_t)A(6) }, r;
        r = e ? e->fn(w, a32) : 0;
        after_hle(c);
        if (r && A(3)) wr64(A(3), rd32(cell) == 0xFFFFFFFFu ? ~0ull : rd32(cell));
        tfree(w, cell);
        if (r) return r;
    }
    if (A(3)) wr64(A(3), h == ~0ull ? ~0ull : h == ~1ull ? g_cur->handle : h);   /* the same object */
    return 1;
}

/* UI languages: "en-US" as a double-zero-terminated list (MUI_LANGUAGE_NAME) */
static uint64_t k_GetPreferredUILanguages(qwin *w, x64cpu *c, uint64_t *a)
{
    static const char l[] = "en-US";
    uint32_t need = 7, i;                                            /* chars incl. both NULs */
    if (A(1)) wr32(A(1), 1);
    if (!A(2)) { wr32(A(3), need); return 1; }
    if (rd32(A(3)) < need) { wr32(A(3), need); w->last_error = 122; return 0; }
    for (i = 0; i < 6; i++) x64_write_mem(c, A(2) + i * 2u, (const uint8_t[2]){ (uint8_t)l[i], 0 }, 2);
    x64_write_mem(c, A(2) + 12, "\0", 2);
    wr32(A(3), need);
    return 1;
}
static uint64_t k_GetLongPathNameW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[1024]; uint32_t n = (uint32_t)rdwstr(A(0), t, 1024);
    if (A(2) <= n) return n + 1;
    wrwstr(A(1), t, (int)A(2));
    return n;
}
static uint64_t k_ReplaceFileW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t r = hle_call(w, "kernel32", "MoveFileExW", 3, lo32(w, A(1)), lo32(w, A(0)), 1);   /* the replacement takes the name */
    win_release(w, 0, 0);
    if (!r) w->last_error = 1176;                                   /* ERROR_UNABLE_TO_MOVE_REPLACEMENT */
    return r;
}

static uint64_t k_GetSystemDirectoryW(qwin *w, x64cpu *c, uint64_t *a) { static const char d[] = "C:\\windows\\system32"; wchar16 t[32]; a2w(t, d, 32); if (A(1) <= sizeof d - 1) return sizeof d; wrwstr(A(0), t, (int)A(1)); return sizeof d - 1; }
static uint64_t k_GetWindowsDirectoryW(qwin *w, x64cpu *c, uint64_t *a) { static const char d[] = "C:\\windows"; wchar16 t[32]; a2w(t, d, 32); if (A(1) <= sizeof d - 1) return sizeof d; wrwstr(A(0), t, (int)A(1)); return sizeof d - 1; }
static uint64_t k_GetThreadDescription(qwin *w, x64cpu *c, uint64_t *a) { uint32_t b = tmp32(w, 4); wr32(b, 0); wr64(A(1), b); return 0; }
static uint64_t u_FindWindowExW(qwin *w, x64cpu *c, uint64_t *a) { return hle_call(w, "user32", "FindWindowW", 2, lo32(w, A(2)), lo32(w, A(3))) | (win_release(w, 0, 0), 0); }

/* GetModuleHandleEx(flags, name or address, HMODULE *): GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 4 */
static uint64_t k_GetModuleHandleEx(qwin *w, x64cpu *c, uint64_t *a, int wide)
{
    uint64_t h = 0;
    if (A(0) & 4) {
        int i;
        for (i = 0; i < g_nmod; i++) if (A(1) >= g_mod[i].base && A(1) < (uint64_t)g_mod[i].base + g_mod[i].size) { h = g_mod[i].base; break; }
        if (!h && A(1) >= W64_STUB_BASE && A(1) < W64_STUB_BASE + W64_STUB_MAX * 16u) h = hle_call(w, "kernel32", "GetModuleHandleA", 1, 0) ? 0x7E020000u : 0;   /* an API stub: kernel32 */
    } else {
        uint64_t b[1] = { A(1) };
        h = wide ? k_GetModuleHandleW(w, c, b) : k_GetModuleHandleA(w, c, b);
    }
    if (A(2)) wr64(A(2), h);
    if (!h) { w->last_error = 126; return 0; }
    return 1;
}
static uint64_t k_GetModuleHandleExA(qwin *w, x64cpu *c, uint64_t *a) { return k_GetModuleHandleEx(w, c, a, 0); }
static uint64_t k_GetModuleHandleExW(qwin *w, x64cpu *c, uint64_t *a) { return k_GetModuleHandleEx(w, c, a, 1); }

/* memory and power: the host's memory, mains power */
static uint64_t k_GlobalMemoryStatusEx(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t total = 4ull << 30, avail = 2ull << 30, m = A(0);
#ifdef __linux__
    {   FILE *f = fopen("/proc/meminfo", "r"); char line[128]; unsigned long long v;
        if (f) { while (fgets(line, sizeof line, f)) { if (sscanf(line, "MemTotal: %llu", &v) == 1) total = v * 1024ull; else if (sscanf(line, "MemAvailable: %llu", &v) == 1) avail = v * 1024ull; } fclose(f); } }
#endif
    wr32(m + 4, (uint32_t)(total ? 100 - avail * 100 / total : 0));
    wr64(m + 8, total); wr64(m + 16, avail); wr64(m + 24, total * 2); wr64(m + 32, avail * 2);
    wr64(m + 40, 1ull << 47); wr64(m + 48, (1ull << 47) - g_vnext); wr64(m + 56, 0);
    return 1;
}
static uint64_t k_GetSystemPowerStatus(qwin *w, x64cpu *c, uint64_t *a) { x64_write_mem(c, A(0), (const uint8_t[4]){ 1, 128, 255, 0 }, 4); wr32(A(0) + 4, 0xFFFFFFFFu); wr32(A(0) + 8, 0xFFFFFFFFu); return 1; }
/* GetLogicalProcessorInformationEx(relation, buffer, length*): one package, one core, one processor (the emulated CPU) */
static uint64_t k_GetLogicalProcessorInformationEx(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t need = 48 + 48, i;                                       /* RelationProcessorCore + RelationProcessorPackage */
    uint64_t o = A(1);
    if (!o || rd32(A(2)) < need) { wr32(A(2), need); w->last_error = 122; return 0; }
    for (i = 0; i < need; i += 8) wr64(o + i, 0);
    wr32(o, 0); wr32(o + 4, 48); wr32(o + 30, 1); wr64(o + 32, 1);     /* core: GroupCount 1, mask 1 */
    wr32(o + 48, 3); wr32(o + 52, 48); wr32(o + 78, 1); wr64(o + 80, 1);   /* package */
    wr32(A(2), need);
    return 1;
}
static uint64_t k_GetLogicalProcessorInformation(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t need = 32, i;                                            /* SYSTEM_LOGICAL_PROCESSOR_INFORMATION: mask, relation, 16-byte union */
    if (!A(0) || rd32(A(1)) < need) { wr32(A(1), need); w->last_error = 122; return 0; }
    for (i = 0; i < need; i += 8) wr64(A(0) + i, 0);
    wr64(A(0), 1); wr32(A(0) + 8, 0);
    wr32(A(1), need);
    return 1;
}
static uint64_t k_GetActiveProcessorCount(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t k_GetMaximumProcessorCount(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t k_GetProcessAffinityMask(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 1); if (A(2)) wr64(A(2), 1); return 1; }
static uint64_t k_GetPhysicallyInstalledSystemMemory(qwin *w, x64cpu *c, uint64_t *a) { uint32_t m = tmp32(w, 64); uint64_t b[1] = { m }; wr32(m, 64); k_GlobalMemoryStatusEx(w, c, b); wr64(A(0), rd64(m + 8) / 1024); tfree(w, m); return 1; }

static uint64_t k_SetProcessDpiAwareness(qwin *w, x64cpu *c, uint64_t *a) { return 0; }

/* Get/SetWindowLongPtr, Get/SetClassLongPtr: the HLE keeps 32 bits, the upper half of a pointer here */
static struct { uint32_t h; int32_t i; uint32_t hi; } *g_wlhi; static int g_nwlhi;
static uint32_t *wl_hi(uint32_t h, int32_t i, int make)
{
    int k;
    for (k = 0; k < g_nwlhi; k++) if (g_wlhi[k].h == h && g_wlhi[k].i == i) return &g_wlhi[k].hi;
    if (!make) return NULL;
    g_wlhi = realloc(g_wlhi, sizeof *g_wlhi * (size_t)(g_nwlhi + 1));
    g_wlhi[g_nwlhi].h = h; g_wlhi[g_nwlhi].i = i; g_wlhi[g_nwlhi].hi = 0;
    return &g_wlhi[g_nwlhi++].hi;
}
static uint64_t wl_set(qwin *w, uint64_t *a, const char *fn, int cls)
{
    uint32_t h = (uint32_t)A(0), *hi;
    int32_t i = (int32_t)A(1);
    uint64_t v = A(2), old;
    old = hle_call(w, "user32", fn, 3, h, (uint32_t)i, (uint32_t)v);
    hi = wl_hi(h | (cls ? 0x80000000u : 0), i, v >> 32 != 0);
    if (hi) { old |= (uint64_t)*hi << 32; *hi = (uint32_t)(v >> 32); }
    return old;
}
static uint64_t wl_get(qwin *w, uint64_t *a, const char *fn, int cls)
{
    uint32_t h = (uint32_t)A(0), *hi = wl_hi(h | (cls ? 0x80000000u : 0), (int32_t)A(1), 0);
    uint64_t v = hle_call(w, "user32", fn, 2, h, (uint32_t)A(1));
    return hi ? v | (uint64_t)*hi << 32 : v;
}
static uint64_t u_SetWindowLongPtrW(qwin *w, x64cpu *c, uint64_t *a) { return wl_set(w, a, "SetWindowLongW", 0); }
static uint64_t u_SetWindowLongPtrA(qwin *w, x64cpu *c, uint64_t *a) { return wl_set(w, a, "SetWindowLongA", 0); }
static uint64_t u_GetWindowLongPtrW(qwin *w, x64cpu *c, uint64_t *a) { return wl_get(w, a, "GetWindowLongW", 0); }
static uint64_t u_GetWindowLongPtrA(qwin *w, x64cpu *c, uint64_t *a) { return wl_get(w, a, "GetWindowLongA", 0); }
static uint64_t u_SetClassLongPtrW(qwin *w, x64cpu *c, uint64_t *a) { return wl_set(w, a, "SetClassLongW", 1); }
static uint64_t u_GetClassLongPtrW(qwin *w, x64cpu *c, uint64_t *a) { return wl_get(w, a, "GetClassLongW", 1); }
static uint64_t u_GetWindowThreadProcessId(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t t = win_thread((uint32_t)A(0));
    if (!hle_call(w, "user32", "IsWindow", 1, (uint32_t)A(0))) return 0;
    if (A(1)) wr32(A(1), 0x10);                                         /* GetCurrentProcessId */
    return t ? t : 0x100;
}
/* SHGetKnownFolderPath: the HLE's path, the pointer as 8 bytes */
static uint64_t s_SHGetKnownFolderPath(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t cell = tmp32(w, 4), g = lo32(w, A(0)), r;
    r = hle_call(w, "shell32", "SHGetKnownFolderPath", 4, g, (uint32_t)A(1), 0, cell);
    if (A(3)) wr64(A(3), rd32(cell));
    tfree(w, cell);
    return r;
}
/* EnumDisplayMonitors(hdc, clip, proc, data): the one monitor */
static uint64_t u_EnumDisplayMonitors(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t rc = tmp32(w, 16), mon = hle_call(w, "user32", "MonitorFromWindow", 2, 0, 1), mi = tmp32(w, 40);
    uint64_t args[4];
    wr32(mi, 40); hle_call(w, "user32", "GetMonitorInfoW", 2, mon, mi);
    wr32(rc, rd32(mi + 4)); wr32(rc + 4, rd32(mi + 8)); wr32(rc + 8, rd32(mi + 12)); wr32(rc + 12, rd32(mi + 16));
    args[0] = mon; args[1] = A(0); args[2] = rc; args[3] = A(3);
    if (A(2)) call64(w, A(2), 4, args);
    tfree(w, rc); tfree(w, mi);
    return 1;
}
static uint64_t k_GetProcessId(qwin *w, x64cpu *c, uint64_t *a) { return A(0) == ~0ull || (uint32_t)A(0) == 0xFFFFFFFFu ? 0x10 : 0x11; }
static uint64_t u_RegisterDeviceNotification(qwin *w, x64cpu *c, uint64_t *a) { return 0x7C0D0000; }
/* ACLs: { revision, 0, size16, count16, 0 } and ACEs { type, flags, size16, mask32, SID } after it */
static uint64_t s_InitializeAcl(qwin *w, x64cpu *c, uint64_t *a)
{
    if ((uint32_t)A(1) < 8) { w->last_error = 122; return 0; }
    wr32(A(0), ((uint32_t)A(2) & 0xFF) | ((uint32_t)A(1) & 0xFFFF) << 16); wr32(A(0) + 4, 0);
    return 1;
}
static uint64_t acl_add(qwin *w, uint64_t acl, uint32_t type, uint32_t flags, uint32_t mask, uint64_t sid)
{
    uint32_t h = rd32(acl), size = h >> 16, cnt = rd32(acl + 4) & 0xFFFF, end = 8, i, n = 8u + sid_len(sid);
    uint8_t buf[76];
    for (i = 0; i < cnt; i++) end += rd32(acl + end) >> 16;
    if (end + n > size || sid_len(sid) > 68) { w->last_error = 1344; return 0; }   /* ERROR_ALLOTTED_SPACE_EXCEEDED */
    wr32(acl + end, (type & 0xFF) | (flags & 0xFF) << 8 | n << 16); wr32(acl + end + 4, mask);
    x64_read_mem(&g_cur->c, sid, buf, sid_len(sid)); x64_write_mem(&g_cur->c, acl + end + 8, buf, sid_len(sid));
    wr32(acl + 4, (rd32(acl + 4) & 0xFFFF0000u) | (cnt + 1));
    return 1;
}
static uint64_t s_AddAccessAllowedAce(qwin *w, x64cpu *c, uint64_t *a) { return acl_add(w, A(0), 0, 0, (uint32_t)A(2), A(3)); }
static uint64_t s_AddAccessAllowedAceEx(qwin *w, x64cpu *c, uint64_t *a) { return acl_add(w, A(0), 0, (uint32_t)A(2), (uint32_t)A(3), A(4)); }
static uint64_t s_AddAccessDeniedAce(qwin *w, x64cpu *c, uint64_t *a) { return acl_add(w, A(0), 1, 0, (uint32_t)A(2), A(3)); }
static uint64_t s_AddAccessDeniedAceEx(qwin *w, x64cpu *c, uint64_t *a) { return acl_add(w, A(0), 1, (uint32_t)A(2), (uint32_t)A(3), A(4)); }
static uint64_t s_AddMandatoryAce(qwin *w, x64cpu *c, uint64_t *a) { return acl_add(w, A(0), 0x11, (uint32_t)A(2), (uint32_t)A(3), A(4)); }
static uint64_t s_GetAce(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t cnt = rd32(A(0) + 4) & 0xFFFF, off = 8, i;
    if ((uint32_t)A(1) >= cnt) { w->last_error = 87; return 0; }
    for (i = 0; i < (uint32_t)A(1); i++) off += rd32(A(0) + off) >> 16;
    wr64(A(2), A(0) + off);
    return 1;
}
static uint64_t s_GetAclInformation(qwin *w, x64cpu *c, uint64_t *a)
{   /* AclSizeInformation (2): { count, bytes in use, bytes free }; AclRevisionInformation (1) */
    uint32_t size = rd32(A(0)) >> 16, cnt = rd32(A(0) + 4) & 0xFFFF, end = 8, i;
    for (i = 0; i < cnt; i++) end += rd32(A(0) + end) >> 16;
    if ((uint32_t)A(3) == 2) { wr32(A(1), cnt); wr32(A(1) + 4, end); wr32(A(1) + 8, size - end); }
    else wr32(A(1), rd32(A(0)) & 0xFF);
    return 1;
}
static uint64_t s_GetSidSubAuthority(qwin *w, x64cpu *c, uint64_t *a) { return A(0) + 8u + 4u * (uint32_t)A(1); }
static uint64_t s_GetSidSubAuthorityCount(qwin *w, x64cpu *c, uint64_t *a) { return A(0) + 1u; }
static uint64_t s_GetSidIdentifierAuthority(qwin *w, x64cpu *c, uint64_t *a) { return A(0) + 2u; }
static uint64_t s_MapGenericMask(qwin *w, x64cpu *c, uint64_t *a)
{   /* GENERIC_READ/WRITE/EXECUTE/ALL -> the mapping's rights */
    uint32_t m = rd32(A(0)), r = m & 0x0FFFFFFFu;
    if (m & 0x80000000u) r |= rd32(A(1)); if (m & 0x40000000u) r |= rd32(A(1) + 4); if (m & 0x20000000u) r |= rd32(A(1) + 8); if (m & 0x10000000u) r |= rd32(A(1) + 12);
    wr32(A(0), r);
    return 0;
}
static uint64_t s_AllocateLocallyUniqueId(qwin *w, x64cpu *c, uint64_t *a) { static uint32_t n = 0x1000; wr32(A(0), n++); wr32(A(0) + 4, 0); return 1; }
#include <math.h>
#include "dwrite.inc"
#include "certstore.inc"
static const w64api x64_api[] = {
    { "dwrite", "DWriteCreateFactory", dw_DWriteCreateFactory },
    { "user32", "GetWindowThreadProcessId", u_GetWindowThreadProcessId },
    { "kernel32", "ReadDirectoryChangesW", p_ReadDirectoryChangesW }, { "kernel32", "ReadDirectoryChangesExW", p_ReadDirectoryChangesW },
    { "kernel32", "CreateNamedPipeW", p_CreateNamedPipeW }, { "kernel32", "ConnectNamedPipe", p_ConnectNamedPipe }, { "kernel32", "DisconnectNamedPipe", p_DisconnectNamedPipe },
    { "kernel32", "WaitNamedPipeW", p_WaitNamedPipeW }, { "kernel32", "CancelIo", p_CancelIo }, { "kernel32", "CancelIoEx", p_CancelIoEx }, { "kernel32", "PeekNamedPipe", p_PeekNamedPipe },
    { "kernel32", "SetFileCompletionNotificationModes", p_SetFileCompletionNotificationModes }, { "kernel32", "GetNamedPipeInfo", p_GetNamedPipeInfo },
    { "kernel32", "GetOverlappedResult", p_GetOverlappedResult }, { "kernel32", "GetOverlappedResultEx", p_GetOverlappedResultEx },
    { "kernel32", "ReadFile", p_ReadFile }, { "kernel32", "WriteFile", p_WriteFile }, { "kernel32", "CreateFileW", p_CreateFileW },
    { "kernel32", "GetFileType", p_GetFileType }, { "kernel32", "FlushFileBuffers", p_FlushFileBuffers }, { "kernel32", "SetNamedPipeHandleState", s_one },
    { "kernel32", "CreateIoCompletionPort", k_CreateIoCompletionPort }, { "kernel32", "PostQueuedCompletionStatus", k_PostQueuedCompletionStatus }, { "kernel32", "GetHandleInformation", k_GetHandleInformation },
    { "kernel32", "GetQueuedCompletionStatus", k_GetQueuedCompletionStatus }, { "kernel32", "GetQueuedCompletionStatusEx", k_GetQueuedCompletionStatusEx },
    { "advapi32", "InitializeAcl", s_InitializeAcl }, { "advapi32", "AddAccessAllowedAce", s_AddAccessAllowedAce }, { "advapi32", "AddAccessAllowedAceEx", s_AddAccessAllowedAceEx },
    { "advapi32", "AddAccessDeniedAce", s_AddAccessDeniedAce }, { "advapi32", "AddAccessDeniedAceEx", s_AddAccessDeniedAceEx }, { "advapi32", "AddMandatoryAce", s_AddMandatoryAce },
    { "advapi32", "GetAclInformation", s_GetAclInformation }, { "advapi32", "GetSidSubAuthority", s_GetSidSubAuthority }, { "advapi32", "GetSidSubAuthorityCount", s_GetSidSubAuthorityCount },
    { "advapi32", "GetSidIdentifierAuthority", s_GetSidIdentifierAuthority }, { "advapi32", "MapGenericMask", s_MapGenericMask }, { "advapi32", "AllocateLocallyUniqueId", s_AllocateLocallyUniqueId },
    { "shell32", "SHGetKnownFolderPath", s_SHGetKnownFolderPath }, { "user32", "EnumDisplayMonitors", u_EnumDisplayMonitors },
    { "kernel32", "GetProcessId", k_GetProcessId }, { "user32", "RegisterDeviceNotificationW", u_RegisterDeviceNotification },
    { "user32", "UnregisterDeviceNotification", u_RegisterDeviceNotification },
    { "user32", "SetWindowLongPtrW", u_SetWindowLongPtrW }, { "user32", "SetWindowLongPtrA", u_SetWindowLongPtrA },
    { "user32", "GetWindowLongPtrW", u_GetWindowLongPtrW }, { "user32", "GetWindowLongPtrA", u_GetWindowLongPtrA },
    { "user32", "SetClassLongPtrW", u_SetClassLongPtrW }, { "user32", "GetClassLongPtrW", u_GetClassLongPtrW },
    { "kernel32", "ExitProcess", k_ExitProcess }, { "kernel32", "ExitThread", k_ExitThread },
    { "kernel32", "FreeLibraryAndExitThread", k_FreeLibraryAndExitThread },
    { "kernel32", "ConvertThreadToFiber", f_ConvertThreadToFiber }, { "kernel32", "ConvertThreadToFiberEx", f_ConvertThreadToFiber },
    { "kernel32", "CreateFiber", f_CreateFiber }, { "kernel32", "CreateFiberEx", f_CreateFiberEx }, { "kernel32", "SwitchToFiber", f_SwitchToFiber },
    { "kernel32", "DeleteFiber", f_DeleteFiber }, { "kernel32", "ConvertFiberToThread", f_ConvertFiberToThread }, { "kernel32", "IsThreadAFiber", f_IsThreadAFiber },
    { "kernel32", "HeapAlloc", h_HeapAlloc }, { "kernel32", "HeapFree", h_HeapFree }, { "kernel32", "HeapSize", h_HeapSize }, { "kernel32", "HeapReAlloc", h_HeapReAlloc },
    { "kernel32", "RtlAllocateHeap", h_HeapAlloc }, { "kernel32", "RtlFreeHeap", h_HeapFree }, { "kernel32", "RtlSizeHeap", h_HeapSize }, { "kernel32", "RtlReAllocateHeap", h_HeapReAlloc },
    { "user32", "GetWindowDpiAwarenessContext", u_GetDpiAwarenessContext }, { "user32", "GetThreadDpiAwarenessContext", u_GetDpiAwarenessContext }, { "kernel32", "SetThreadDescription", k_SetThreadDescription }, { "kernel32", "TerminateProcess", k_TerminateProcess },
    { "kernel32", "GetLastError", k_GetLastError }, { "kernel32", "SetLastError", k_SetLastError },
    { "kernel32", "GetCurrentThreadId", k_GetCurrentThreadId }, { "kernel32", "GetCurrentThread", k_GetCurrentThread },
    { "kernel32", "GetCurrentProcess", k_GetCurrentProcess },
    { "kernel32", "CreateThread", k_CreateThread }, { "kernel32", "ResumeThread", k_ResumeThread }, { "kernel32", "GetExitCodeThread", k_GetExitCodeThread },
    { "kernel32", "CreateThreadpoolWork", k_CreateThreadpoolWork }, { "kernel32", "SubmitThreadpoolWork", k_SubmitThreadpoolWork },
    { "kernel32", "WaitForThreadpoolWorkCallbacks", k_WaitForThreadpoolWorkCallbacks }, { "kernel32", "CloseThreadpoolWork", k_CloseThreadpoolWork },
    { "kernel32", "TrySubmitThreadpoolCallback", k_TrySubmitThreadpoolCallback },
    { "kernel32", "CreateThreadpoolTimer", k_CreateThreadpoolTimer }, { "kernel32", "SetThreadpoolTimer", k_SetThreadpoolTimer },
    { "kernel32", "SetThreadpoolTimerEx", k_SetThreadpoolTimerEx }, { "kernel32", "IsThreadpoolTimerSet", k_IsThreadpoolTimerSet },
    { "kernel32", "CloseThreadpoolTimer", k_CloseThreadpoolTimer }, { "kernel32", "WaitForThreadpoolTimerCallbacks", k_WaitForThreadpoolTimerCallbacks },
    { "kernel32", "CallbackMayRunLong", k_CallbackMayRunLong }, { "kernel32", "DisassociateCurrentThreadFromCallback", k_DisassociateCurrentThreadFromCallback },
    { "kernel32", "FreeLibraryWhenCallbackReturns", k_FreeLibraryWhenCallbackReturns }, { "kernel32", "LeaveCriticalSectionWhenCallbackReturns", k_LeaveCriticalSectionWhenCallbackReturns },
    { "kernel32", "ReleaseMutexWhenCallbackReturns", k_ReleaseMutexWhenCallbackReturns }, { "kernel32", "ReleaseSemaphoreWhenCallbackReturns", k_ReleaseSemaphoreWhenCallbackReturns },
    { "kernel32", "SetEventWhenCallbackReturns", k_SetEventWhenCallbackReturns },
    { "kernel32", "CreateThreadpool", k_CreateThreadpool }, { "kernel32", "CloseThreadpool", k_CloseThreadpool },
    { "kernel32", "SetThreadpoolThreadMaximum", k_SetThreadpoolThreadMaximum }, { "kernel32", "SetThreadpoolThreadMinimum", k_SetThreadpoolThreadMinimum },
    { "kernel32", "CreateThreadpoolCleanupGroup", k_CreateThreadpoolCleanupGroup }, { "kernel32", "CloseThreadpoolCleanupGroupMembers", k_CloseThreadpoolCleanupGroupMembers },
    { "kernel32", "CloseThreadpoolCleanupGroup", k_CloseThreadpoolCleanupGroup },
    { "kernel32", "WaitForSingleObject", k_WaitForSingleObject }, { "kernel32", "WaitForSingleObjectEx", k_WaitForSingleObjectEx },
    { "kernel32", "WaitForMultipleObjects", k_WaitForMultipleObjects }, { "kernel32", "WaitForMultipleObjectsEx", k_WaitForMultipleObjectsEx },
    { "user32", "MsgWaitForMultipleObjects", u_MsgWaitForMultipleObjects },
    { "ws2_32", "WSACreateEvent", ws_WSACreateEvent }, { "ws2_32", "WSACloseEvent", ws_WSACloseEvent }, { "ws2_32", "WSASetEvent", ws_WSASetEvent },
    { "ws2_32", "WSAResetEvent", ws_WSAResetEvent }, { "ws2_32", "WSAWaitForMultipleEvents", ws_WSAWaitForMultipleEvents },
#ifdef QRX_NET64
    { "ws2_32", "WSAEventSelect", ws_WSAEventSelect }, { "ws2_32", "WSAEnumNetworkEvents", ws_WSAEnumNetworkEvents },
    { "ws2_32", "socket", ws_socket }, { "ws2_32", "WSASocketW", ws_WSASocketW }, { "ws2_32", "WSASocketA", ws_WSASocketW }, { "ws2_32", "closesocket", ws_closesocket },
    { "ws2_32", "connect", ws_connect }, { "ws2_32", "WSAConnect", ws_connect }, { "ws2_32", "bind", ws_bind }, { "ws2_32", "listen", ws_listen }, { "ws2_32", "accept", ws_accept },
    { "ws2_32", "send", ws_send }, { "ws2_32", "recv", ws_recv }, { "ws2_32", "sendto", ws_sendto }, { "ws2_32", "recvfrom", ws_recvfrom },
    { "ws2_32", "WSASend", ws_WSASend }, { "ws2_32", "WSARecv", ws_WSARecv }, { "ws2_32", "WSASendTo", ws_WSASendTo }, { "ws2_32", "WSARecvFrom", ws_WSARecvFrom },
    { "ws2_32", "WSAGetOverlappedResult", ws_WSAGetOverlappedResult }, { "ws2_32", "shutdown", ws_shutdown }, { "ws2_32", "ioctlsocket", ws_ioctlsocket },
    { "ws2_32", "setsockopt", ws_setsockopt }, { "ws2_32", "getsockopt", ws_getsockopt }, { "ws2_32", "getsockname", ws_getsockname }, { "ws2_32", "getpeername", ws_getpeername },
    { "ws2_32", "select", ws_select }, { "ws2_32", "__WSAFDIsSet", ws_WSAFDIsSet }, { "ws2_32", "WSAIoctl", ws_WSAIoctl },
    { "mswsock", "AcceptEx", ws_AcceptEx }, { "mswsock", "GetAcceptExSockaddrs", ws_GetAcceptExSockaddrs },
    { "ws2_32", "getaddrinfo", ws_getaddrinfo }, { "ws2_32", "GetAddrInfoW", ws_GetAddrInfoW }, { "ws2_32", "GetAddrInfoExW", ws_GetAddrInfoExW },
    { "ws2_32", "GetAddrInfoExOverlappedResult", ws_GetAddrInfoExOverlappedResult }, { "ws2_32", "freeaddrinfo", ws_freeaddrinfo }, { "ws2_32", "FreeAddrInfoW", ws_freeaddrinfo },
    { "ws2_32", "FreeAddrInfoExW", ws_FreeAddrInfoExW }, { "ws2_32", "gethostbyname", ws_gethostbyname }, { "ws2_32", "gethostname", ws_gethostname }, { "ws2_32", "GetHostNameW", ws_GetHostNameW },
    { "ws2_32", "inet_pton", ws_inet_pton }, { "ws2_32", "InetPtonW", ws_InetPtonW }, { "ws2_32", "inet_ntop", ws_inet_ntop }, { "ws2_32", "InetNtopW", ws_InetNtopW },
    { "ws2_32", "WSAAddressToStringW", ws_WSAAddressToStringW }, { "ws2_32", "WSAStringToAddressW", ws_WSAStringToAddressW },
    { "ws2_32", "WSAStartup", ws_WSAStartup }, { "ws2_32", "WSACleanup", ws_WSACleanup }, { "ws2_32", "WSAGetLastError", ws_WSAGetLastError }, { "ws2_32", "WSASetLastError", ws_WSASetLastError },
    { "ws2_32", "WSALookupServiceBeginW", ws_WSALookupServiceBeginW }, { "ws2_32", "WSALookupServiceNextW", ws_WSALookupServiceNextW }, { "ws2_32", "WSALookupServiceEnd", ws_WSALookupServiceEnd },
    { "ws2_32", "ntohs", ws_ntohs }, { "ws2_32", "htons", ws_ntohs }, { "ws2_32", "ntohl", ws_ntohl }, { "ws2_32", "htonl", ws_ntohl },
    { "iphlpapi", "GetAdaptersAddresses", ip_GetAdaptersAddresses }, { "ole32", "CoCreateInstance", o_CoCreateInstance }, { "iphlpapi", "NotifyAddrChange", ip_NotifyAddrChange },
    { "iphlpapi", "GetIfTable2", ip_GetIfTable2 }, { "iphlpapi", "FreeMibTable", ip_FreeMibTable },
    { "wlanapi", "WlanOpenHandle", wl_NoService }, { "wlanapi", "WlanEnumInterfaces", wl_NoService },
    { "wlanapi", "WlanQueryInterface", wl_NoService }, { "wlanapi", "WlanCloseHandle", wl_ok }, { "wlanapi", "WlanFreeMemory", wl_ok },
#endif
    { "dwmapi", "DwmGetWindowAttribute", dwm_GetWindowAttribute }, { "dwmapi", "DwmGetCompositionTimingInfo", dwm_GetCompositionTimingInfo },
    { "dwmapi", "DwmIsCompositionEnabled", dwm_IsCompositionEnabled }, { "dwmapi", "DwmFlush", dwm_ok }, { "dwmapi", "DwmSetWindowAttribute", dwm_ok },
    { "dwmapi", "DwmExtendFrameIntoClientArea", dwm_ok }, { "dwmapi", "DwmEnableBlurBehindWindow", dwm_ok }, { "dwmapi", "DwmDefWindowProc", dwm_ok },
    { "dwmapi", "DwmSetIconicThumbnail", dwm_notimpl }, { "dwmapi", "DwmSetIconicLivePreviewBitmap", dwm_notimpl }, { "dwmapi", "DwmInvalidateIconicBitmaps", dwm_ok },
    { "kernel32", "RegisterWaitForSingleObject", k_RegisterWaitForSingleObject }, { "kernel32", "UnregisterWaitEx", k_UnregisterWaitEx }, { "kernel32", "UnregisterWait", k_UnregisterWait },
    { "user32", "MsgWaitForMultipleObjectsEx", u_MsgWaitForMultipleObjectsEx }, { "kernel32", "Sleep", k_Sleep }, { "kernel32", "SleepEx", k_SleepEx },
    { "kernel32", "SwitchToThread", k_SwitchToThread }, { "kernel32", "CloseHandle", k_CloseHandle },
    { "kernel32", "InitializeCriticalSection", k_InitializeCriticalSection }, { "kernel32", "InitializeCriticalSectionAndSpinCount", k_InitializeCriticalSection },
    { "kernel32", "InitializeCriticalSectionEx", k_InitializeCriticalSectionEx }, { "kernel32", "DeleteCriticalSection", k_DeleteCriticalSection },
    { "kernel32", "EnterCriticalSection", k_EnterCriticalSection }, { "kernel32", "TryEnterCriticalSection", k_TryEnterCriticalSection },
    { "kernel32", "LeaveCriticalSection", k_LeaveCriticalSection },
    { "kernel32", "TlsAlloc", k_TlsAlloc }, { "kernel32", "TlsFree", k_TlsFree }, { "kernel32", "TlsGetValue", k_TlsGetValue }, { "kernel32", "TlsSetValue", k_TlsSetValue },
    { "kernel32", "GetNativeSystemInfo", k_GetNativeSystemInfo }, { "kernel32", "GetSystemInfo", k_GetSystemInfo },
    { "kernel32", "VirtualProtect", k_VirtualProtect2 }, { "kernel32", "VirtualQuery", k_VirtualQuery2 },
    { "kernel32", "VirtualAlloc", k_VirtualAlloc }, { "kernel32", "VirtualAlloc2", k_VirtualAlloc2 }, { "kernel32", "VirtualFree", k_VirtualFree },
    { "kernel32", "GetProcAddress", k_GetProcAddress }, { "kernel32", "GetModuleHandleA", k_GetModuleHandleA }, { "kernel32", "GetModuleHandleW", k_GetModuleHandleW },
    { "kernel32", "LoadLibraryA", k_LoadLibraryExA }, { "kernel32", "LoadLibraryW", k_LoadLibraryExW },
    { "kernel32", "LoadLibraryExA", k_LoadLibraryExA }, { "kernel32", "LoadLibraryExW", k_LoadLibraryExW },
    { "kernel32", "SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter },
    { "kernel32", "RtlAddFunctionTable", k_RtlAddFunctionTable }, { "kernel32", "RtlCaptureContext", k_RtlCaptureContext },
    { "kernel32", "RtlDeleteFunctionTable", k_RtlDeleteFunctionTable }, { "kernel32", "RtlRestoreContext", k_RtlRestoreContext },
    { "kernel32", "RaiseException", k_RaiseException }, { "kernel32", "RtlUnwindEx", k_RtlUnwindEx }, { "kernel32", "RtlUnwind", k_RtlUnwind },
    { "kernel32", "UnhandledExceptionFilter", k_UnhandledExceptionFilter },
    { "kernel32", "AddVectoredExceptionHandler", k_AddVectoredExceptionHandler }, { "kernel32", "RemoveVectoredExceptionHandler", k_RemoveVectoredExceptionHandler },
    { "kernel32", "RtlLookupFunctionEntry", k_RtlLookupFunctionEntry }, { "kernel32", "RtlVirtualUnwind", k_RtlVirtualUnwind },
    { "kernel32", "__C_specific_handler", k___C_specific_handler },   /* ntdll (-> kernel32 here) exports it too */
    { "kernel32", "QueryPerformanceCounter", k_QueryPerformanceCounter }, { "kernel32", "QueryPerformanceFrequency", k_QueryPerformanceFrequency },
    { "kernel32", "GetTickCount64", k_GetTickCount64 }, { "kernel32", "GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime },
    { "kernel32", "GetStartupInfoA", k_GetStartupInfo }, { "kernel32", "GetStartupInfoW", k_GetStartupInfo },
    { "version", "VerQueryValueW", v_VerQueryValueW }, { "kernel32", "FlsGetValue2", k_FlsGetValue2 },
    { "kernel32", "RoGetActivationFactory", r_RoGetActivationFactory }, { "kernel32", "RoInitialize", r_RoInitializeApt }, { "kernel32", "RoUninitialize", o_CoUninitialize },
    { "combase", "RoInitialize", r_RoInitializeApt }, { "combase", "RoUninitialize", o_CoUninitialize },
    { "kernel32", "WindowsCreateString", r_WindowsCreateString }, { "kernel32", "WindowsCreateStringReference", r_WindowsCreateStringReference },
    { "kernel32", "WindowsDeleteString", r_WindowsDeleteString }, { "kernel32", "WindowsGetStringRawBuffer", r_WindowsGetStringRawBuffer },
    { "kernel32", "WindowsGetStringLen", r_WindowsGetStringLen }, { "kernel32", "WindowsDuplicateString", r_WindowsDuplicateString }, { "kernel32", "WindowsIsStringEmpty", r_WindowsIsStringEmpty },
    { "kernel32", "RoOriginateLanguageException", m_one }, { "kernel32", "RoOriginateError", m_one }, { "kernel32", "RoOriginateErrorW", m_one },
    { "kernel32", "RoTransformError", m_one }, { "kernel32", "RoCaptureErrorContext", m_nop }, { "kernel32", "RoFailFastWithErrorContext", m_abort },
    { "kernel32", "GetRestrictedErrorInfo", o_GetErrorInfo }, { "kernel32", "SetRestrictedErrorInfo", o_SetErrorInfo },
    { "kernel32", "RoGetErrorReportingFlags", m_nop }, { "kernel32", "RoSetErrorReportingFlags", m_nop },
    WINRT_HTTP_API
    { "hostcom", "ContextCallback::ContextCallback", cx_ContextCallback },
    { "hostcom", "AsyncOp::QueryInterface", ao_QueryInterface }, { "hostcom", "AsyncOp::put_Completed", ao_put_Completed }, { "hostcom", "AsyncOp::get_Completed", ao_get_Completed },
    { "hostcom", "AsyncOp::GetResults", ao_GetResults }, { "hostcom", "AsyncInfo::QueryInterface", ai_QueryInterface }, { "hostcom", "AsyncInfo::get_Id", ai_get_Id },
    { "hostcom", "AsyncInfo::get_Status", ai_get_Status }, { "hostcom", "AsyncInfo::get_ErrorCode", ai_get_ErrorCode },
    { "hostcom", "AsyncInfo::Cancel", r_RoInitialize }, { "hostcom", "AsyncInfo::Close", r_RoInitialize },
    { "hostcom", "BluetoothAdapter::GetDeviceSelector", bt_GetDeviceSelector }, { "hostcom", "BluetoothAdapter::FromIdAsync", bt_FromIdAsync },
    { "hostcom", "BluetoothAdapter::GetDefaultAsync", bt_GetDefaultAsync },
    { "ole32", "CoGetObjectContext", o_CoGetObjectContext }, { "ole32", "CoGetApartmentType", o_CoGetApartmentType },
    { "combase", "CoGetObjectContext", o_CoGetObjectContext }, { "combase", "CoGetApartmentType", o_CoGetApartmentType },
    { "hostcom", "QueryInterface", hc_QueryInterface }, { "hostcom", "AddRef", hc_AddRef }, { "hostcom", "Release", hc_Release },
    { "hostcom", "GetIids", hc_GetIids }, { "hostcom", "GetRuntimeClassName", hc_GetRuntimeClassName }, { "hostcom", "GetTrustLevel", hc_GetTrustLevel },
    { "hostcom", "VectorView::GetAt", vv_GetAt }, { "hostcom", "VectorView::get_Size", vv_get_Size }, { "hostcom", "VectorView::IndexOf", vv_IndexOf }, { "hostcom", "VectorView::GetMany", vv_GetMany },
    { "hostcom", "GlobalizationPreferences::get_Calendars", gp_Calendars }, { "hostcom", "GlobalizationPreferences::get_Clocks", gp_Clocks },
    { "hostcom", "GlobalizationPreferences::get_Currencies", gp_Currencies }, { "hostcom", "GlobalizationPreferences::get_Languages", gp_Languages },
    { "hostcom", "GlobalizationPreferences::get_HomeGeographicRegion", gp_Region }, { "hostcom", "GlobalizationPreferences::get_WeekStartsOn", gp_WeekStartsOn },
    { "kernel32", "SetFilePointerEx", k_SetFilePointerEx },
    { "bcryptprimitives", "ProcessPrng", b_ProcessPrng }, { "bcrypt", "BCryptGenRandom", b_BCryptGenRandom },
    { "advapi32", "SystemFunction036", b_RtlGenRandom }, { "cryptbase", "SystemFunction036", b_RtlGenRandom },
    { "kernel32", "RtlFormatCurrentUserKeyPath", n_RtlFormatCurrentUserKeyPath }, { "kernel32", "RtlFreeUnicodeString", n_RtlFreeUnicodeString },
    { "kernel32", "RtlInitUnicodeString", n_RtlInitUnicodeString }, { "kernel32", "RtlInitAnsiString", n_RtlInitAnsiString },
    { "kernel32", "NtOpenKeyEx", n_NtOpenKeyEx }, { "kernel32", "NtOpenKey", n_NtOpenKeyEx }, { "kernel32", "NtCreateKey", n_NtCreateKey },
    { "kernel32", "NtSetValueKey", n_ok }, { "kernel32", "NtDeleteKey", n_ok }, { "kernel32", "NtDeleteValueKey", n_ok },
    { "kernel32", "NtQueryValueKey", n_not_found }, { "kernel32", "NtClose", n_NtClose },
    { "kernel32", "NtQueryInformationProcess", n_NtQueryInformationProcess }, { "kernel32", "NtQuerySystemInformation", n_bad_class },
    { "kernel32", "NtQueryObject", n_bad_class }, { "kernel32", "NtWriteFile", n_NtWriteFile },
    { "kernel32", "RtlGetLastNtStatus", n_ok }, { "kernel32", "RtlNtStatusToDosError", n_RtlNtStatusToDosError },
    { "kernel32", "IsWow64Process", k_IsWow64Process }, { "kernel32", "IsWow64Process2", k_IsWow64Process2 },
    { "kernel32", "GetVersionExW", k_GetVersionExW }, { "kernel32", "GetVersionExA", k_GetVersionExA }, { "kernel32", "GetVersion", k_GetVersion },
    { "kernel32", "RtlGetVersion", n_RtlGetVersion }, { "kernel32", "GetProductInfo", k_GetProductInfo }, { "kernel32", "RtlGetNtVersionNumbers", n_RtlGetNtVersionNumbers },
    { "advapi32", "ConvertStringSecurityDescriptorToSecurityDescriptorW", s_ConvertStringSDToSD }, { "advapi32", "ConvertStringSecurityDescriptorToSecurityDescriptorA", s_ConvertStringSDToSD },
    { "advapi32", "ConvertSidToStringSidW", s_ConvertSidToStringSidW }, { "advapi32", "ConvertStringSidToSidW", s_ConvertStringSidToSidW },
    { "advapi32", "GetTokenInformation", s_GetTokenInformation }, { "advapi32", "OpenProcessToken", s_OpenProcessToken }, { "advapi32", "OpenThreadToken", s_OpenThreadToken },
    { "advapi32", "GetLengthSid", s_GetLengthSid }, { "advapi32", "IsValidSid", s_IsValidSid }, { "advapi32", "CopySid", s_CopySid }, { "advapi32", "EqualSid", s_EqualSid },
    { "advapi32", "AllocateAndInitializeSid", s_AllocateAndInitializeSid }, { "advapi32", "FreeSid", m_nop }, { "advapi32", "CreateWellKnownSid", s_CreateWellKnownSid },
    { "advapi32", "InitializeSecurityDescriptor", s_InitializeSecurityDescriptor }, { "advapi32", "SetSecurityDescriptorDacl", s_one },
    { "advapi32", "SetSecurityDescriptorSacl", s_one }, { "advapi32", "SetSecurityDescriptorOwner", s_one }, { "advapi32", "SetSecurityDescriptorGroup", s_one },
    { "advapi32", "SetEntriesInAclW", s_SetEntriesInAclW }, { "advapi32", "GetSecurityInfo", s_GetSecurityInfo }, { "advapi32", "SetSecurityInfo", n_ok },
    { "advapi32", "GetNamedSecurityInfoW", s_GetSecurityInfo }, { "advapi32", "SetNamedSecurityInfoW", n_ok },
    { "advapi32", "CheckTokenMembership", s_one }, { "advapi32", "ImpersonateLoggedOnUser", s_one }, { "advapi32", "RevertToSelf", s_one },
    { "advapi32", "DuplicateToken", s_one }, { "advapi32", "DuplicateTokenEx", s_one }, { "advapi32", "SetTokenInformation", s_one },
    { "advapi32", "GetSecurityDescriptorSacl", s_one }, { "advapi32", "GetSecurityDescriptorDacl", s_one }, { "advapi32", "GetAce", s_GetAce },
    { "advapi32", "BuildExplicitAccessWithNameW", s_BuildExplicitAccessWithNameW }, { "advapi32", "BuildTrusteeWithSidW", s_BuildTrusteeWithSidW },
    { "advapi32", "BuildTrusteeWithNameW", s_BuildTrusteeWithSidW },
    { "shell32", "CommandLineToArgvW", sh_CommandLineToArgvW }, { "shell32", "ShellExecuteW", sh_ShellExecuteW }, { "shell32", "ShellExecuteExW", sh_ShellExecuteExW }, { "kernel32", "CommandLineToArgvW", sh_CommandLineToArgvW },
    { "wintrust", "WinVerifyTrust", wt_WinVerifyTrust }, { "wintrust", "WTHelperProvDataFromStateData", wt_ProvDataFromStateData },
    { "wintrust", "WTHelperGetProvSignerFromChain", wt_GetProvSignerFromChain }, { "wintrust", "WTHelperGetProvCertFromChain", wt_GetProvCertFromChain },
    { "wintrust", "CryptCATAdminAcquireContext", wt_fail }, { "wintrust", "CryptCATAdminAcquireContext2", wt_fail },
    { "wintrust", "CryptCATAdminCalcHashFromFileHandle", wt_fail }, { "wintrust", "CryptCATAdminCalcHashFromFileHandle2", wt_fail },
    { "wintrust", "CryptCATAdminReleaseContext", m_one }, { "wintrust", "CryptCATClose", m_one }, { "wintrust", "CryptCATOpen", wt_fail },
    { "wintrust", "CryptCATEnumerateMember", wt_fail }, { "wintrust", "CryptCATAdminEnumCatalogFromHash", wt_fail },
    { "crypt32", "CertGetCertificateContextProperty", cr_CertGetCertificateContextProperty }, { "crypt32", "CertFreeCertificateContext", m_one },
    { "crypt32", "CertOpenStore", cr_CertOpenStore }, { "crypt32", "CertOpenSystemStoreW", cr_CertOpenSystemStoreW }, { "crypt32", "CertOpenSystemStoreA", cr_CertOpenSystemStoreA },
    { "crypt32", "CertCloseStore", cr_CertCloseStore }, { "crypt32", "CertAddStoreToCollection", cr_CertAddStoreToCollection },
    { "crypt32", "CertEnumCertificatesInStore", cr_CertEnumCertificatesInStore }, { "crypt32", "CertFindCertificateInStore", cr_CertFindCertificateInStore },
    { "crypt32", "CertDuplicateCertificateContext", cr_CertDuplicateCertificateContext }, { "crypt32", "CertAddEncodedCertificateToStore", cr_CertAddEncodedCertificateToStore },
    { "crypt32", "CertAddCertificateContextToStore", cr_CertAddCertificateContextToStore }, { "crypt32", "CertCreateCertificateContext", cr_CertCreateCertificateContext },
    { "crypt32", "CertGetEnhancedKeyUsage", cr_CertGetEnhancedKeyUsage }, { "crypt32", "CertControlStore", cr_CertControlStore },
    { "advapi32", "IsValidSecurityDescriptor", s_one }, { "advapi32", "IsValidAcl", s_one },
    { "advapi32", "GetSecurityDescriptorControl", s_GetSecurityDescriptorControl }, { "kernel32", "RtlCaptureStackBackTrace", n_RtlCaptureStackBackTrace },
    { "advapi32", "GetSecurityDescriptorOwner", s_GetSecurityDescriptorOwner }, { "advapi32", "GetSecurityDescriptorGroup", s_GetSecurityDescriptorOwner },
    { "kernel32", "GetCurrentPackageFullName", k_no_package }, { "kernel32", "GetCurrentPackageId", k_no_package },
    { "kernel32", "GetCurrentPackageFamilyName", k_no_package }, { "kernel32", "GetCurrentPackagePath", k_no_package },
    { "kernel32", "GetCurrentApplicationUserModelId", k_no_package }, { "kernel32", "GetPackageFamilyName", k_no_package },
    { "kernel32", "GetProcessTimes", k_GetProcessTimes }, { "ole32", "CoIncrementMTAUsage", o_CoIncrementMTAUsage },
    { "ole32", "CoInitializeSecurity", n_ok }, { "ole32", "CoInitializeEx", o_CoInitializeEx }, { "combase", "CoInitializeEx", o_CoInitializeEx },
    { "ole32", "CoInitialize", o_CoInitialize }, { "ole32", "CoUninitialize", o_CoUninitialize }, { "combase", "CoUninitialize", o_CoUninitialize }, { "ole32", "CoDecrementMTAUsage", n_ok },
    { "kernel32", "AppPolicyGetProcessTerminationMethod", n_ok },
    { "kernel32", "GetModuleFileNameW", k_GetModuleFileNameW }, { "kernel32", "GetModuleFileNameA", k_GetModuleFileNameA },
    { "kernel32", "CompareStringOrdinal", k_CompareStringOrdinal },
    { "kernel32", "GetCurrentThreadStackLimits", k_GetCurrentThreadStackLimits }, { "kernel32", "SetThreadInformation", m_one },
    { "kernel32", "SetProcessInformation", m_one }, { "kernel32", "GetThreadInformation", m_one },
    { "kernel32", "CreateFileMappingW", k_CreateFileMappingW }, { "kernel32", "CreateFileMappingA", k_CreateFileMappingA },
    { "kernel32", "OpenFileMappingW", k_OpenFileMappingW }, { "kernel32", "MapViewOfFile", k_MapViewOfFile }, { "kernel32", "MapViewOfFileEx", k_MapViewOfFileEx },
    { "kernel32", "NtQuerySection", n_NtQuerySection },
    { "kernel32", "UnmapViewOfFile", k_UnmapViewOfFile }, { "kernel32", "UnmapViewOfFileEx", k_UnmapViewOfFile }, { "kernel32", "DuplicateHandle", k_DuplicateHandle },
    { "kernel32", "GetThreadPreferredUILanguages", k_GetPreferredUILanguages }, { "kernel32", "GetUserPreferredUILanguages", k_GetPreferredUILanguages },
    { "kernel32", "GetSystemPreferredUILanguages", k_GetPreferredUILanguages }, { "kernel32", "GetProcessPreferredUILanguages", k_GetPreferredUILanguages },
    { "kernel32", "GetLongPathNameW", k_GetLongPathNameW }, { "kernel32", "GetShortPathNameW", k_GetLongPathNameW }, { "kernel32", "ReplaceFileW", k_ReplaceFileW },
    { "advapi32", "RegisterTraceGuidsW", n_ok }, { "advapi32", "EventRegister", n_ok }, { "advapi32", "EventSetInformation", n_ok }, { "advapi32", "EventWrite", n_ok },
    { "kernel32", "GetSystemDirectoryW", k_GetSystemDirectoryW }, { "kernel32", "GetWindowsDirectoryW", k_GetWindowsDirectoryW },
    { "kernel32", "GetSystemWindowsDirectoryW", k_GetWindowsDirectoryW }, { "kernel32", "GetThreadDescription", k_GetThreadDescription },
    { "user32", "FindWindowExW", u_FindWindowExW },
    { "kernel32", "GetModuleHandleExA", k_GetModuleHandleExA }, { "kernel32", "GetModuleHandleExW", k_GetModuleHandleExW },
    { "kernel32", "GlobalMemoryStatusEx", k_GlobalMemoryStatusEx }, { "kernel32", "GetSystemPowerStatus", k_GetSystemPowerStatus },
    { "kernel32", "GetLogicalProcessorInformationEx", k_GetLogicalProcessorInformationEx }, { "kernel32", "GetLogicalProcessorInformation", k_GetLogicalProcessorInformation },
    { "kernel32", "GetActiveProcessorCount", k_GetActiveProcessorCount }, { "kernel32", "GetMaximumProcessorCount", k_GetMaximumProcessorCount },
    { "kernel32", "GetProcessAffinityMask", k_GetProcessAffinityMask }, { "kernel32", "GetPhysicallyInstalledSystemMemory", k_GetPhysicallyInstalledSystemMemory },
    { "user32", "RegisterSuspendResumeNotification", m_one }, { "user32", "RegisterPowerSettingNotification", m_one },
    { "kernel32", "SetProcessDpiAwareness", k_SetProcessDpiAwareness }, { "shcore", "SetProcessDpiAwareness", k_SetProcessDpiAwareness },
    { "user32", "SetProcessDPIAware", m_one }, { "user32", "SetProcessDpiAwarenessContext", m_one }, { "user32", "SetThreadDpiAwarenessContext", m_one },
    { "kernel32", "FlsAlloc", k_FlsAlloc }, { "kernel32", "FlsFree", k_FlsFree }, { "kernel32", "FlsGetValue", k_FlsGetValue }, { "kernel32", "FlsSetValue", k_FlsSetValue },
    { "kernel32", "RtlPcToFileHeader", k_RtlPcToFileHeader }, { "kernel32", "VerSetConditionMask", k_VerSetConditionMask },
    { "kernel32", "FormatMessageW", k_FormatMessageW }, { "kernel32", "FormatMessageA", k_FormatMessageA },
    { "kernel32", "OpenProcess", k_OpenProcess }, { "kernel32", "GetCurrentProcessId", k_GetCurrentProcessId },
    { "kernel32", "CreateToolhelp32Snapshot", k_CreateToolhelp32Snapshot }, { "kernel32", "Process32FirstW", k_Process32FirstW }, { "kernel32", "Process32NextW", k_Process32NextW },
    { "kernel32", "InitOnceBeginInitialize", k_InitOnceBeginInitialize }, { "kernel32", "InitOnceComplete", k_InitOnceComplete }, { "kernel32", "InitOnceExecuteOnce", k_InitOnceExecuteOnce },
    { "kernel32", "AcquireSRWLockExclusive", k_AcquireSRWLockExclusive }, { "kernel32", "TryAcquireSRWLockExclusive", k_TryAcquireSRWLockExclusive },
    { "kernel32", "ReleaseSRWLockExclusive", k_ReleaseSRWLockExclusive }, { "kernel32", "AcquireSRWLockShared", k_AcquireSRWLockShared },
    { "kernel32", "TryAcquireSRWLockShared", k_TryAcquireSRWLockShared }, { "kernel32", "ReleaseSRWLockShared", k_ReleaseSRWLockShared },
    { "kernel32", "InitializeSRWLock", k_InitializeSRWLock },
    { "kernel32", "SleepConditionVariableSRW", k_SleepConditionVariableSRW }, { "kernel32", "SleepConditionVariableCS", k_SleepConditionVariableCS },
    { "kernel32", "WakeConditionVariable", k_WakeConditionVariable }, { "kernel32", "WakeAllConditionVariable", k_WakeAllConditionVariable },
    { "kernel32", "WaitOnAddress", k_WaitOnAddress }, { "kernel32", "WakeByAddressSingle", k_WakeByAddressSingle }, { "kernel32", "WakeByAddressAll", k_WakeByAddressAll },
    { "kernel32", "InitializeConditionVariable", k_InitializeConditionVariable },
    { "kernel32", "CreateFile2", k_CreateFile2 }, { "kernel32", "CopyFile2", k_CopyFile2 },
    { "kernel32", "GetFileInformationByHandleEx", k_GetFileInformationByHandleEx }, { "kernel32", "SetFileInformationByHandle", k_SetFileInformationByHandle },
    { "kernel32", "GetSystemTimePreciseAsFileTime", k_GetSystemTimePrecise },
    { "user32", "SendMessageTimeoutA", u_SendMessageTimeoutA }, { "user32", "SendMessageTimeoutW", u_SendMessageTimeoutW },
    { "advapi32", "ConvertStringSidToSidW", a_ConvertStringSidToSidW }, { "kernel32", "LocalFree", a_LocalFree },
    { "oleaut32", "#200", o_GetErrorInfo }, { "oleaut32", "#201", o_SetErrorInfo }, { "oleaut32", "GetErrorInfo", o_GetErrorInfo }, { "oleaut32", "SetErrorInfo", o_SetErrorInfo },
    { "user32", "RegisterClassW", u_RegisterClassW }, { "user32", "RegisterClassA", u_RegisterClassA },
    { "user32", "RegisterClassExW", u_RegisterClassExW }, { "user32", "RegisterClassExA", u_RegisterClassExA },
    { "user32", "GetMessageW", u_GetMessageW }, { "user32", "GetMessageA", u_GetMessageA },
    { "user32", "PeekMessageW", u_PeekMessageW }, { "user32", "PeekMessageA", u_PeekMessageA },
    { "user32", "TranslateMessage", u_TranslateMessage }, { "user32", "DispatchMessageW", u_DispatchMessageW }, { "user32", "DispatchMessageA", u_DispatchMessageA },
    { "user32", "IsDialogMessageW", u_IsDialogMessageW }, { "user32", "TranslateAcceleratorW", u_TranslateAcceleratorW },
    { "user32", "BeginPaint", u_BeginPaint }, { "user32", "EndPaint", u_EndPaint },
    { "user32", "wsprintfW", u_wsprintfW }, { "user32", "wsprintfA", u_wsprintfA }, { "user32", "wvsprintfW", u_wvsprintfW },
    { "msvcrt", "__getmainargs", m_getmainargs }, { "msvcrt", "__wgetmainargs", m_wgetmainargs },
    { "msvcrt", "__iob_func", m_iob_func }, { "msvcrt", "__acrt_iob_func", m_acrt_iob_func },
    { "msvcrt", "_initterm", m_initterm }, { "msvcrt", "_initterm_e", m_initterm_e },
    { "msvcrt", "_onexit", m_onexit }, { "msvcrt", "atexit", m_atexit }, { "msvcrt", "exit", m_exit }, { "msvcrt", "_exit", k_ExitProcess },
    { "msvcrt", "_cexit", m_cexit }, { "msvcrt", "abort", m_abort }, { "msvcrt", "_amsg_exit", m_amsg_exit },
    { "msvcrt", "__set_app_type", m_nop }, { "msvcrt", "__setusermatherr", m_nop }, { "msvcrt", "_lock", m_nop }, { "msvcrt", "_unlock", m_nop },
    { "msvcrt", "___lc_codepage_func", m_nop }, { "msvcrt", "___mb_cur_max_func", m_mb_cur_max }, { "msvcrt", "__C_specific_handler", k___C_specific_handler },
    { "msvcrt", "_errno", m_errno }, { "msvcrt", "localeconv", m_localeconv }, { "msvcrt", "signal", m_signal },
    { "msvcrt", "vfprintf", m_vfprintf }, { "msvcrt", "fprintf", m_fprintf }, { "msvcrt", "printf", m_printf }, { "msvcrt", "vprintf", m_vprintf },
    { "msvcrt", "sprintf", m_sprintf }, { "msvcrt", "_snprintf", m_snprintf }, { "msvcrt", "snprintf", m_snprintf },
    { "msvcrt", "_vsnprintf", m_vsnprintf }, { "msvcrt", "vsnprintf", m_vsnprintf }, { "msvcrt", "vsprintf", m_vsprintf },
    { "msvcrt", "fwrite", m_fwrite }, { "msvcrt", "fputc", m_fputc }, { "msvcrt", "putc", m_fputc }, { "msvcrt", "fputs", m_fputs },
    { "msvcrt", "puts", m_puts }, { "msvcrt", "putchar", m_putchar }, { "msvcrt", "fflush", m_fflush }, { "msvcrt", "setvbuf", m_setvbuf },
    { NULL, NULL, NULL }
};
/* an import by ordinal: the name of the HLE function behind it, when the bridge has its own of that name */
static const char *x64_api_ordinal(const char *dll, const char *ord)
{
    const qhle *e = qw_find_hle(dll, ord), *q;
    int k;
    for (k = 0; e && x64_api[k].dll; k++)
        if (find_x64_api(dll, x64_api[k].name) == &x64_api[k] && (q = qw_find_hle(dll, x64_api[k].name)) && q->fn == e->fn) return x64_api[k].name;
    return NULL;
}
static const w64api *find_x64_api(const char *dll, const char *name)
{
    char d[64], *dot;
    int i;
    if (!dll) return NULL;
    lower(d, dll, sizeof d);
    if ((dot = strchr(d, '.'))) *dot = 0;
    if (!strncmp(d, "api-ms-win-crt-", 15) || !strcmp(d, "ucrtbase") || !strncmp(d, "msvcr", 5) || !strncmp(d, "vcruntime", 9)) strcpy(d, "msvcrt");
    {   /* an API set (also behind kernel32's handle, which LoadLibrary gives for one): any DLL's function of that name */
        int set = !strncmp(d, "api-ms-win-", 11) || !strncmp(d, "ext-ms-", 7) || !strcmp(d, "kernelbase") || !strcmp(d, "kernel32");
        if (set || !strcmp(d, "ntdll")) strcpy(d, "kernel32");
        for (i = 0; x64_api[i].dll; i++)
            if (!strcmp(x64_api[i].dll, d) && (!name || !strcmp(x64_api[i].name, name))) return &x64_api[i];
        if (set && name) for (i = 0; x64_api[i].dll; i++) if (!strcmp(x64_api[i].name, name) && strcmp(x64_api[i].dll, "msvcrt")) return &x64_api[i];
    }
    return NULL;
}

/* ------------------------------------------------------------------ start */
static void run_dllmains(qwin *w)
{
    int i;
    for (i = g_nmod - 1; i >= 0; i--) {                             /* imports were loaded after their importer */
        m64 *m = &g_mod[i];
        uint64_t args[3];
        if (!m->is_dll || m->inited) continue;
        m->inited = 1;
        if (!m->entry) continue;
        args[0] = m->base; args[1] = 1; args[2] = 0;                /* DLL_PROCESS_ATTACH */
        if (w->verbose) qw_log(w, "DllMain %s", m->name);
        call64(w, m->base + m->entry, 3, args);
    }
}

static int setup(qwin *w, const char *path, int argc, char **argv)
{
    x64cpu *c = &g_thr[0].c;
    x86cpu *xc = &w->cpu;
    char cl[1024], *slash;
    int i, L;
    x86_init(xc);
    xc->user = w;
    x64_init(c);
    c->user = w;
    if (!share_low_memory(w, c)) { qw_log(w, "cannot share the address space"); return 0; }
    xc->hle_base = QW_THUNK_BASE; xc->hle_count = QW_THUNK_MAX;
    x86_map(xc, QW_THUNK_BASE, QW_THUNK_MAX, 0);
    w->data_next = QW_DATA_BASE;
    x86_map(xc, QW_DATA_BASE, QW_DATA_SIZE, 1);
    w->heap_top = w->heap_mapped = W64_HEAP_BASE;                    /* 2-4 GB: zero-extended 64-bit pointers */
    w->heap_limit = W64_HEAP_LIMIT;
    w->rand_seed = 1;
    x86_map(xc, W64_STUB_BASE, W64_STUB_MAX * 16u + 4096u, 0);
    {   static const uint8_t hlt = 0xF4; x64_write_mem_force(c, W64_CALLRET, &hlt, 1); }
    snprintf(w->exe_path, sizeof w->exe_path, "%s", path);
    snprintf(g_dir, sizeof g_dir, "%s", path);
    if ((slash = strrchr(g_dir, '/'))) *slash = 0; else strcpy(g_dir, ".");
    {   const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
        L = snprintf(cl, sizeof cl, "\"%s\"", base);
        for (i = 1; i < argc && L < (int)sizeof cl - 2; i++) L += snprintf(cl + L, sizeof cl - (size_t)L, " %s", argv[i]);
        a2w(w->cmdline, cl, 512); }
    g_argc_main = argc; g_argv_main = argv;
    {   char r[1024], cw[600]; qw_fs_state(w, r, sizeof r, cw, sizeof cw); }
    qw_clock_ms_hook = now_ms;
    qw_hwnd_mine = hwnd_mine;   /* drive C: and the program's Windows path now */
    user_init(w);
    gdi_init(w);
    g_cur = &g_thr[0];
    /* PEB (64-bit): ImageBaseAddress, ProcessParameters, NtGlobalFlag, OS version 10.0 */
    x86_map(xc, W64_PEB, 0x2000, 1);
    x86_map(xc, QW_STACK_TOP - QW_STACK_SIZE, QW_STACK_SIZE, 1);
    x86_map(xc, QW_TEB, 0x2000, 1); x86_map(xc, QW_PEB, 0x1000, 1);  /* the 32-bit ones some HLE functions read */
    after_hle(c);
    {   const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
        if (!load_image(w, path, base, 0)) return 0; }
    wr64(W64_PEB + 0x10, w->image_base);
    wr64(W64_PEB + 0x20, W64_PEB + 0x1000);
    wr32(W64_PEB + 0x1000, 0x400); wr32(W64_PEB + 0x1004, 0x400); wr32(W64_PEB + 0x1008, 1);
    wr32(W64_PEB + 0xB8, 4);                                         /* NumberOfProcessors */
    wr64(W64_PEB + 0x30, 0x00150000u);                                /* ProcessHeap (the HLE's) */
    wr64(W64_PEB + 0x110, W64_PEB + 0x800);                           /* LoaderLock: a free critical section */
    wr32(W64_PEB + 0x808, 0xFFFFFFFFu);
    {   /* Ldr: PEB_LDR_DATA with empty module lists (each list head points to itself) */
        uint64_t l = W64_PEB + 0x900; int k;
        wr32(l, 0x58); wr32(l + 4, 1);
        for (k = 0; k < 3; k++) { wr64(l + 0x10 + k * 16u, l + 0x10 + k * 16u); wr64(l + 0x18 + k * 16u, l + 0x10 + k * 16u); }
        wr64(W64_PEB + 0x18, l);
    }
    wr32(W64_PEB + 0x118, 10); wr32(W64_PEB + 0x11C, 0);
    x64_write_mem(c, W64_PEB + 0x120, "\x61\x4a", 2);              /* build 19041 */
    wr32(W64_PEB + 0x124, 2);
    kuser_init(c);
    g_thr[0].used = 0;
    if (!new_thread(w, (uint64_t)w->image_base + w->entry, W64_PEB, QW_STACK_SIZE, 1)) return 0;
    g_thr[0].c.r[X64_RCX] = W64_PEB;
    /* the entry point returns into ExitProcess */
    wr64(g_thr[0].c.r[X64_RSP], stub_for(w, "kernel32.dll", "ExitProcess"));
    w->call_hook = call_hook;
    w->started = 1;
    run_dllmains(w);
    tls_callbacks(w, 1);
    return 1;
}

/* QRX_W64_PROF=1: where the threads are when their time slice runs out (rip by 256 bytes, with the thread),
   the top 25 with the progress lines */
static int g_prof = -1;
#define PROF_N 65536
static struct { uint64_t ip; uint32_t tid, n; } g_profh[PROF_N];
static void prof_hit(t64 *t)
{
    uint64_t ip = t->c.eip & ~0xFFull;
    uint32_t h = (uint32_t)((ip >> 8) * 2654435761u ^ t->tid) % PROF_N, k;
    for (k = 0; k < 64; k++) {
        uint32_t j = (h + k) % PROF_N;
        if (!g_profh[j].n) { g_profh[j].ip = ip; g_profh[j].tid = t->tid; g_profh[j].n = 1; return; }
        if (g_profh[j].ip == ip && g_profh[j].tid == t->tid) { g_profh[j].n++; return; }
    }
}
static void prof_dump(qwin *w)
{
    int i, k;
    uint32_t total = 0;
    for (i = 0; i < PROF_N; i++) total += g_profh[i].n;
    qw_log(w, "profile: %u slices", total);
    for (k = 0; k < 25; k++) {
        int best = -1;
        for (i = 0; i < PROF_N; i++) if (g_profh[i].n && (best < 0 || g_profh[i].n > g_profh[best].n)) best = i;
        if (best < 0) break;
        qw_log(w, "  %5u  %llx  thread %x", g_profh[best].n, (unsigned long long)g_profh[best].ip, g_profh[best].tid);
        g_profh[best].n = 0;                                           /* (the dump starts the count afresh) */
    }
    memset(g_profh, 0, sizeof g_profh);
}
static int schedule(qwin *w)
{
    int i, idle;
    unsigned rr = 0;
    while (!g_exit) {
        t64 *t = NULL;
        int alive = 0;
        kuser_update();
        tp_poll(w);                                                   /* fire any due thread-pool timers */
        for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && !g_thr[i].done) alive++;
        if (!alive || g_thr[0].done) break;
        idle = 1;
        for (i = 0; i < W64_MAXTHR && !t; i++) {
            t64 *x = &g_thr[(rr + (unsigned)i) % W64_MAXTHR];
            if (!x->used || x->done || x->waiting == 2) continue;
            if (x->blocked && !x->c.fault && x->blk_gen == g_sig_gen                     /* nothing happened since it blocked */
                && (!x->wake_ms || x->wake_ms == ~0ull || now_ms() < x->wake_ms)      /* its timeout is not up */
                && real_ms() - x->last_poll < 10)                                      /* and it was tried only just now */
                continue;
            t = x;
        }
        {   static uint64_t stop_at = 1;                              /* QRX_W64_EXIT_AFTER=s: end the program then (profiling) */
            if (stop_at == 1) { const char *e = getenv("QRX_W64_EXIT_AFTER"); stop_at = e ? real_ms() + (uint64_t)atoi(e) * 1000u : 0; }
            if (stop_at && real_ms() >= stop_at) { qw_log(w, "QRX_W64_EXIT_AFTER: time is up"); g_exit = 1; break; }
        }
        if (!t) {                                                    /* everyone waits: sleep a little */
            int any = 0;
            for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && !g_thr[i].done && g_thr[i].waiting != 2) any = 1;
            if (!any) break;
#ifdef QRX_NET64
            net_tick(w, 1);                                          /* sockets wake it up sooner */
#else
            {   struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL); }
#endif
            continue;
        }
        (void)idle;
#ifdef QRX_NET64
        net_tick(w, 0);                                              /* at most once per ms */
#endif
        rr = (unsigned)(t - g_thr) + 1u;
        {   static uint64_t last; static int on = -1;                  /* QRX_W64_PROGRESS: where the threads are, every 30 s (real time) */
            if (on < 0) on = getenv("QRX_W64_PROGRESS") ? atoi(getenv("QRX_W64_PROGRESS")) : 0;   /* 2: with each thread's call stack */
            if (g_prof < 0) g_prof = getenv("QRX_W64_PROF") != NULL;
            if (on && real_ms() - last > 30000) {           /* real time: the program's clock may run slower */
                int k; last = real_ms();
                if (g_prof) prof_dump(w);
                {   char line[4000]; int L = 0, q;                    /* the most called functions since the last report (QRX_W64_CALLS_TOP: how many, 12) */
                    static int top = -1; if (top < 0) top = getenv("QRX_W64_CALLS_TOP") ? atoi(getenv("QRX_W64_CALLS_TOP")) : 12;
                    for (q = 0; q < top; q++) {
                        uint32_t best = 0, bi = 0, j;
                        for (j = 0; j < g_nstub; j++) if (g_stub[j].calls > best) { best = g_stub[j].calls; bi = j; }
                        if (!best) break;
                        L += snprintf(line + L, sizeof line - (size_t)L, " %s %u", g_stub[bi].name, best);
                        g_stub[bi].calls = 0;
                        if (L > (int)sizeof line - 80) break;
                    }
                    for (uint32_t j = 0; j < g_nstub; j++) g_stub[j].calls = 0;
                    qw_log(w, "calls:%s", line); }
                {   extern uint64_t qw_heap_live, qw_heap_allocs, qw_heap_frees;
                    qw_log(w, "heap: top %08x, %llu MB live, %llu allocations, %llu frees; 64-bit blocks %d", w->heap_top, (unsigned long long)(qw_heap_live >> 20), (unsigned long long)qw_heap_allocs, (unsigned long long)qw_heap_frees, g_nbig); }
                for (k = 0; k < W64_MAXTHR; k++) if (g_thr[k].used && !g_thr[k].done)
                {   uint64_t ip = g_thr[k].c.eip, ret = rd64(g_thr[k].c.r[X64_RSP]);
                    const char *api = ip - W64_STUB_BASE < (uint64_t)g_nstub * 16u ? g_stub[(ip - W64_STUB_BASE) / 16u].name : "";
                    qw_log(w, "thread %u: rip %llx %s (from %llx), %llu instructions%s%s, args %llx %llx", g_thr[k].tid, (unsigned long long)ip, api, (unsigned long long)ret,
                           (unsigned long long)x64_icount(&g_thr[k].c), g_thr[k].wake_ms ? " (waits)" : "", g_thr[k].cv_state == 1 ? " (condition variable)" : "",
                           (unsigned long long)g_thr[k].c.r[X64_RCX], (unsigned long long)g_thr[k].c.r[X64_RDX]);
                    if (on >= 2 && *api) log_stack(w, &g_thr[k].c); }
            }
        }
        g_cur = t;
        w->last_error = t->last_error;
        t->c.stop = 0; t->c.fault = X86_OK;
        x64_sync_mem(&t->c);
        if (!t->started) { t->started = 1; if (t != &g_thr[0]) tls_callbacks(w, 2); if (g_exit) break; }
        t->c.budget = x64_icount(&t->c) + W64_SLICE;
        {
            static uint64_t bp = 1;                                  /* QRX_W64_BREAK=hex: dump the registers each time rip gets there */
            int f;
            if (bp == 1) { const char *e = getenv("QRX_W64_BREAK"); bp = e ? strtoull(e, NULL, 16) : 0; }
            if (bp) {
                f = x64_run(&t->c, bp);
                if (!f && t->c.eip == bp && !t->c.stop) {
                    char line[400]; int L = 0, k;
                    for (k = 0; k < 16; k++) L += snprintf(line + L, sizeof line - (size_t)L, " r%d=%llx", k, (unsigned long long)t->c.r[k]);
                    qw_log(w, "break %llx:%s", (unsigned long long)bp, line);
                    {   uint64_t cur = rd64(t->c.r[X64_RDI] + 16), end = rd64(t->c.r[X64_RDI] + 8); char dump[200]; int q;
                        L = 0; for (q = 0; q < 48 && cur + (uint64_t)q < end; q++) { int ch = (int)(rd32(cur + (uint64_t)q) & 0xFF); L += snprintf(dump + L, sizeof dump - (size_t)L, "%c", ch >= 32 && ch < 127 ? ch : '.'); }
                        qw_log(w, "  [rdi+16]=%llx [rdi+8]=%llx: %s", (unsigned long long)cur, (unsigned long long)end, dump); }
                    x64_step(&t->c);
                    t->c.budget = x64_icount(&t->c) + W64_SLICE;
                    f = x64_run(&t->c, bp);
                    if (!f && t->c.eip == bp) continue;
                }
            } else f = x64_run(&t->c, W64_CALLRET);
            t->last_error = w->last_error;
            if (t->c.eip == W64_CALLRET && !f) { t->done = 1; t->exit_code = (uint32_t)t->c.r[X64_RAX]; if (t == &g_thr[0]) { g_exit = 1; g_exit_code = (int)t->exit_code; } continue; }
            if (f == X86_FAULT_BUDGET && g_prof) prof_hit(t);
            if (f == X86_FAULT_BUDGET || (!f && t->c.stop)) continue;
            if (f && f != X86_FAULT_HOST && cpu_fault_to_exception(w, t, f)) continue;
            if (f) {
                char d[400];
                x64_describe_fault(&t->c, d, sizeof d);
                qw_log(w, "program stopped (thread %u): %s", t->tid, d);
                return 3;
            }
        }
    }
    if (w->verbose) { qw_log(w, "program ended (%s), code %d; last calls:", g_exit ? "exit" : "no thread left", g_exit_code); ring_dump(w); }
    return g_exit_code;
}

/* Started by another Windows program (compat.c): everything is in the file it wrote. */
static char g_status[80];
static char g_cmdline[1100];
static int read_child_file(qwin *w, const char *file, char **argv)
{
    static char host[1200];
    char root[1024], cwd[512], log[600], num[32];
    int report = 0;
    FILE *f = fopen(file, "r");
#define LINE(buf) do { if (!fgets(buf, sizeof(buf), f)) { fclose(f); return 0; } buf[strcspn(buf, "\r\n")] = 0; } while (0)
    if (!f) return 0;
    LINE(host); LINE(w->exe_win); LINE(root); LINE(cwd); LINE(g_cmdline); LINE(log);
    LINE(num); w->windowed = atoi(num);
    LINE(num); w->verbose = atoi(num);
    LINE(num); report = atoi(num);
#undef LINE
    fclose(f);
    if (log[0]) { FILE *lf = fopen(log, "w"); if (lf) { w->log = lf; snprintf(w->log_path, sizeof(w->log_path), "%s", log); } }
    qw_fs_inherit(root, cwd);
    if (report) snprintf(g_status, sizeof(g_status), "%s.x", file);
    remove(file);
    argv[0] = host;
    return 1;
}

static int run_main(int argc, char **argv)
{
    qwin *w = &g_w;
    const char *script = NULL;
    int i = 1, rc;
    memset(w, 0, sizeof *w);
    w->windowed = 1; qrx_syslocale_get(&qw_sysloc); w->lang = getenv("QRX_LANG") ? (uint16_t)strtoul(getenv("QRX_LANG"), NULL, 0) : qw_sysloc.lcid; w->log = stderr;
    snprintf(w->outdir, sizeof w->outdir, ".");
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) snprintf(w->outdir, sizeof w->outdir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) { FILE *lf = fopen(argv[++i], "w"); if (lf) { w->log = lf; snprintf(w->log_path, sizeof w->log_path, "%s", argv[i]); } }
        else if (!strcmp(argv[i], "-v")) w->verbose = 1;
        else if (!strcmp(argv[i], "-T")) w->trace = 1;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) { char kv[300], *eq; snprintf(kv, sizeof kv, "%s", argv[++i]); eq = strchr(kv, '='); if (eq) { *eq = 0; qw_env_set(kv, eq + 1); } }
        else if (!strcmp(argv[i], "-P") && i + 1 < argc) {
            static char *child_argv[2];
            if (!read_child_file(w, argv[i + 1], child_argv)) return 2;
            argv = child_argv; argc = 1; i = 0;
            break;
        }
        else { fprintf(stderr, "usage: qrx-win64 [-s SCRIPT] [-o OUTDIR] [-L LOGFILE] [-v] [-T] PROGRAM.EXE [ARGS...]\n"); return 2; }
        i++;
    }
    if (i >= argc) { fprintf(stderr, "usage: qrx-win64 [-s SCRIPT] [-o OUTDIR] [-L LOGFILE] [-v] [-T] PROGRAM.EXE [ARGS...]\n"); return 2; }
#if defined(__AROS__) && !defined(QRX_NO_AROS_BACKEND)
    w->be = script ? &qw_headless : &qw_aros;
#else
    w->be = &qw_headless;
#endif
    if (script && !headless_set_script(w, script)) { fprintf(stderr, "qrx-win64: cannot open script %s\n", script); return 2; }
    if (!w->be->init(w)) { fprintf(stderr, "qrx-win64: backend %s unavailable\n", w->be->name); return 20; }
    if (!setup(w, argv[i], argc - i, argv + i)) return 127;
    if (g_cmdline[0]) a2w(w->cmdline, g_cmdline, 512);
    rc = g_exit ? g_exit_code : schedule(w);
    fflush(stdout);
    if (w->be->shutdown) w->be->shutdown(w);
    if (w->expect_ok || w->expect_fail) printf("QRXWIN-RESULT expect_ok=%d expect_fail=%d exit=%d\n", w->expect_ok, w->expect_fail, rc);
    return rc;
}

static int real_main(int argc, char **argv)
{
    int rc = run_main(argc, argv);
    if (g_status[0]) { FILE *f = fopen(g_status, "w"); if (f) { fprintf(f, "%u\n", (unsigned)rc); fclose(f); } }
    return rc;
}

QRX_BIGSTACK_MAIN(real_main)
