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
#include "../core/qrx_bigstack.h"
#include "../win32/qrxwin.h"
#include "../core/qrx64core.h"

#define W64_STUB_BASE   0x7D000000u           /* import stubs, 16 bytes each */
#define W64_STUB_MAX    8192u
#define W64_CALLRET     (W64_STUB_BASE + W64_STUB_MAX * 16u)   /* return address of host->guest calls */
#define W64_TEB_BASE    0x7FF00000u           /* TEB per thread, 0x2000 apart */
#define W64_PEB         0x7FFC0000u
#define W64_IMAGE_BASE  0x00400000u           /* where a program goes that cannot use its own base */
#define W64_MAXTHR      64
#define W64_SLICE       200000u

static qwin g_w;

/* ------------------------------------------------------------------ threads */
typedef struct t64 {
    x64cpu c;
    uint32_t tid, handle, teb, stack;
    int used, done, started;
    uint32_t exit_code, last_error;
    uint64_t wake_ms;                         /* Sleep / timed wait: 0 = none */
    int waiting;
} t64;
static t64 g_thr[W64_MAXTHR];
static t64 *g_cur;
static int g_exit, g_exit_code;
static int g_depth;                           /* host -> guest calls in progress (cannot switch thread) */
static uint32_t g_tls_used[2];                /* TlsAlloc bitmap, 64 slots */

static uint64_t now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000); }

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
static int rdstr(uint64_t a, char *o, int max) { return qw_rd_str(&g_w, (uint32_t)a, o, max); }

/* ------------------------------------------------------------------ stubs */
typedef struct w64api w64api;
typedef uint64_t (*w64fn)(qwin *w, x64cpu *c, uint64_t *a);
struct w64api { const char *dll, *name; w64fn fn; };
typedef struct { const qhle *hle; uint32_t hle_idx; const w64api *ov; char name[48]; } w64stub;
static w64stub g_stub[W64_STUB_MAX];
static uint32_t g_nstub;
static const w64api *find_x64_api(const char *dll, const char *name);

static uint64_t stub_for(qwin *w, const char *dll, const char *name)
{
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

/* call guest code at fn with Microsoft x64 arguments, on the current thread */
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
        break;
    } while (1);
    g_depth--;
    r = c->r[X64_RAX];
    if (f || g_exit) {
        if (f && !g_exit) { char d[400]; x64_describe_fault(c, d, sizeof d); qw_log(w, "callback %llx stopped: %s", (unsigned long long)fn, d); }
        return r;
    }
    memcpy(c->r, save_r, sizeof save_r);
    c->eip = save_ip; x64_set_flags(c, save_fl);
    return r;
}
static uint32_t call_hook(qwin *w, uint32_t fn, int n, const uint32_t *args)
{
    uint64_t a[8];
    int i;
    for (i = 0; i < n && i < 8; i++) a[i] = args[i];
    if (fn - W64_STUB_BASE < W64_STUB_MAX * 16u) {               /* a stub: the HLE function itself */
        const w64stub *s = &g_stub[(fn - W64_STUB_BASE) / 16u];
        uint32_t a32[16] = { 0 };
        for (i = 0; i < n && i < 16; i++) a32[i] = args[i];
        if (s->hle) return s->hle->fn(w, a32);
    }
    if (n == 4 && (args[1] == 0x0001 || args[1] == 0x0081) && args[3]) {   /* WM_CREATE, WM_NCCREATE: CREATESTRUCT */
        uint32_t s = args[3], t = qw_alloc(w, 80), r;
        after_hle(&g_cur->c);
        wr64(t, rd32(s)); wr64(t + 8, rd32(s + 4)); wr64(t + 16, rd32(s + 8)); wr64(t + 24, rd32(s + 12));
        wr32(t + 32, rd32(s + 16)); wr32(t + 36, rd32(s + 20)); wr32(t + 40, rd32(s + 24)); wr32(t + 44, rd32(s + 28));
        wr32(t + 48, rd32(s + 32)); wr32(t + 52, 0); wr64(t + 56, rd32(s + 36)); wr64(t + 64, rd32(s + 40)); wr32(t + 72, rd32(s + 44)); wr32(t + 76, 0);
        a[3] = t;
        r = (uint32_t)call64(w, fn, n, a);
        qw_free(w, t); after_hle(&g_cur->c);
        return r;
    }
    return (uint32_t)call64(w, fn, n, a);
}

/* INT 2Eh from a stub: the API call */
static int api_hook(x64cpu *c, int vec)
{
    qwin *w = &g_w;
    uint32_t k = (uint32_t)c->r[X64_RAX] & 0xFFFFu;
    uint64_t a[16], r;
    int i;
    if (vec != 0x2E || k >= g_nstub) return 0;
    a[0] = c->r[X64_RCX]; a[1] = c->r[X64_RDX]; a[2] = c->r[X64_R8]; a[3] = c->r[X64_R9];
    for (i = 4; i < 16; i++) a[i] = x64_rd64(c, c->r[X64_RSP] + 0x28u + (uint64_t)(i - 4) * 8u);
    w->api_calls++;
    if (g_stub[k].ov) {
        if (w->trace) qw_log(w, "-> %s(%llx, %llx, %llx, %llx)", g_stub[k].name, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3]);
        r = g_stub[k].ov->fn(w, c, a);
    } else if (g_stub[k].hle) {
        uint32_t a32[16], r32;
        for (i = 0; i < 16; i++) a32[i] = (uint32_t)a[i];
        if (w->trace) qw_log(w, "-> %s(%08x, %08x, %08x, %08x)", g_stub[k].name, a32[0], a32[1], a32[2], a32[3]);
        r32 = g_stub[k].hle->fn(w, a32);
        r = r32 == 0xFFFFFFFFu ? ~0ull : r32;
        after_hle(c);
    } else {
        qw_log(w, "unimplemented API called: %s", g_stub[k].name);
        c->fault = X86_FAULT_HOST; c->fault_eip = c->cur_eip;
        snprintf(c->fault_msg, sizeof c->fault_msg, "unimplemented API %s", g_stub[k].name);
        return 0;
    }
    if (w->trace) qw_log(w, "<- %s = %llx", g_stub[k].name, (unsigned long long)r);
    if (w->exiting && !g_exit) { g_exit = 1; g_exit_code = (int)w->exit_code; }
    if (g_exit) c->stop = 1;
    c->r[X64_RAX] = r;
    return 1;
}
/* a blocking call that cannot finish yet: run the stub again when the thread is picked again */
static uint64_t block_again(x64cpu *c) { c->eip -= 7; c->stop = 1; return c->r[X64_RAX]; }

/* ------------------------------------------------------------------ PE32+ */
#define W64_MAXMOD 64
typedef struct { char name[64]; uint32_t base, size, entry, exp_rva, exp_size; int is_dll, inited; } m64;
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
    lower(m->name, name, sizeof m->name);
    m->base = base; m->size = size; m->entry = le32(opt + 16); m->is_dll = is_dll;
    m->exp_rva = le32(opt + 112); m->exp_size = le32(opt + 116);
    if (!is_dll) { w->image_base = base; w->image_size = size; w->entry = m->entry; w->res_rva = le32(opt + 112 + 16); w->res_size = le32(opt + 112 + 20); }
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
    if (imp && imp_sz) {                                           /* imports */
        uint32_t d;
        for (d = base + imp; ; d += 20) {
            uint32_t oft = x64_rd32(c, d), nm = x64_rd32(c, d + 12), ft = x64_rd32(c, d + 16), k;
            char dll[128];
            m64 *dm = NULL;
            if (!nm && !ft) break;
            rdstr(base + nm, dll, sizeof dll);
            if (!qw_is_hle_dll(dll) && !find_x64_api(dll, NULL)) {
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
static t64 *new_thread(qwin *w, uint64_t start, uint64_t param, uint32_t stack_size, int main_thread)
{
    int i;
    t64 *t = NULL;
    uint32_t teb;
    for (i = 0; i < W64_MAXTHR; i++) if (!g_thr[i].used) { t = &g_thr[i]; break; }
    if (!t) return NULL;
    if (!main_thread) { x64_init(&t->c); x64_share_mem(&t->c, &g_thr[0].c); }
    t->used = 1; t->done = 0; t->tid = 0x100 + (uint32_t)i * 4u; t->handle = 0x6400 + (uint32_t)i; t->last_error = 0; t->wake_ms = 0;
    t->c.user = w; t->c.int_hook = api_hook; t->c.cpu_level = g_thr[0].c.cpu_level;
    teb = t->teb = W64_TEB_BASE + (uint32_t)i * 0x2000u;
    x86_map(&w->cpu, teb, 0x2000, 1);
    if (!stack_size) stack_size = 0x100000u;
    stack_size = (stack_size + 0xFFFFu) & ~0xFFFFu;
    if (main_thread) t->stack = QW_STACK_TOP;
    else { uint32_t lo = qw_alloc(w, stack_size + 0x10000u); if (!lo) return NULL; t->stack = (lo + stack_size + 0xFFF0u) & ~0xFFFu; }
    after_hle(&t->c);
    wr64(teb + 0x08, t->stack); wr64(teb + 0x10, t->stack - stack_size);
    wr64(teb + 0x30, teb); wr64(teb + 0x40, 0x10); wr64(teb + 0x48, t->tid);
    wr64(teb + 0x58, teb + 0x1800);                                /* ThreadLocalStoragePointer (static TLS array) */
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
static int all_done(int n, uint64_t hs, int all, int *which)
{
    int i, any = -1, every = 1;
    for (i = 0; i < n; i++) {
        uint64_t h = rd64(hs + (uint64_t)i * 8u);
        t64 *t = thread_by_handle(h);
        int done = !t || t->done;
        if (done && any < 0) any = i;
        if (!done) every = 0;
    }
    *which = all ? 0 : any;
    return all ? every : any >= 0;
}
static uint64_t wait_handles(qwin *w, x64cpu *c, int n, uint64_t hs, int all, uint32_t ms)
{
    int which = 0, i, mine = 1;
    for (i = 0; i < n; i++) if (!thread_by_handle(rd64(hs + (uint64_t)i * 8u))) mine = 0;
    if (!mine) {                                                   /* events, mutexes, ...: the HLE */
        uint32_t a32[16] = { 0 }, tmp = qw_alloc(w, (uint32_t)n * 4u + 4u), r;
        const qhle *e = qw_find_hle("kernel32.dll", "WaitForMultipleObjects");
        for (i = 0; i < n; i++) x86_wr32(&w->cpu, tmp + (uint32_t)i * 4u, (uint32_t)rd64(hs + (uint64_t)i * 8u));
        a32[0] = (uint32_t)n; a32[1] = tmp; a32[2] = (uint32_t)all; a32[3] = ms;
        r = e ? e->fn(w, a32) : 0xFFFFFFFFu;
        qw_free(w, tmp);
        after_hle(c);
        return r;
    }
    if (all_done(n, hs, all, &which)) { g_cur->wake_ms = 0; return (uint64_t)which; }
    if (!ms || g_depth) { g_cur->wake_ms = 0; return 0x102; }      /* WAIT_TIMEOUT */
    if (!g_cur->wake_ms) g_cur->wake_ms = ms == 0xFFFFFFFFu ? ~0ull : now_ms() + ms;
    else if (g_cur->wake_ms != ~0ull && now_ms() >= g_cur->wake_ms) { g_cur->wake_ms = 0; return 0x102; }
    return block_again(c);
}
static uint64_t k_WaitForSingleObject(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t cell = qw_alloc(w, 8);
    uint64_t r;
    after_hle(c);
    wr64(cell, A(0));
    r = wait_handles(w, c, 1, cell, 1, (uint32_t)A(1));
    if (!c->stop) qw_free(w, (uint32_t)cell);
    return r;
}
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
static uint64_t k_CloseHandle(qwin *w, x64cpu *c, uint64_t *a)
{
    t64 *t = thread_by_handle(A(0));
    const qhle *e;
    uint32_t a32[16] = { (uint32_t)A(0) };
    if (t) return 1;
    e = qw_find_hle("kernel32.dll", "CloseHandle");
    return e ? e->fn(w, a32) : 1;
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
    {   /* an HLE DLL: GetModuleHandle gave its pseudo handle */
        extern const char *qw_hle_module_name(qwin *w, uint32_t h);
        const char *dll = q ? q->name : qw_hle_module_name(w, (uint32_t)A(0));
        uint64_t r;
        if (!dll) { w->last_error = 127; return 0; }
        if (!qw_find_hle(dll, name) && !find_x64_api(dll, name)) { w->last_error = 127; return 0; }
        r = stub_for(w, dll, name);
        return r;
    }
}
static uint64_t k_LoadLibraryA(qwin *w, x64cpu *c, uint64_t *a);
static uint64_t k_GetModuleHandleA(qwin *w, x64cpu *c, uint64_t *a)
{
    char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { (uint32_t)A(0) };
    if (!A(0)) return w->image_base;
    rdstr(A(0), name, sizeof name);
    {   const char *bs = strrchr(name, '\\'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if ((m = module_named(name))) return m->base;
    e = qw_find_hle("kernel32.dll", "GetModuleHandleA");
    return e ? e->fn(w, a32) : 0;
}
static uint64_t k_GetModuleHandleW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wn[300]; char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { (uint32_t)A(0) };
    if (!A(0)) return w->image_base;
    qw_rd_wstr(w, (uint32_t)A(0), wn, 300); w2a(name, wn, 300);
    {   const char *bs = strrchr(name, '\\'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if ((m = module_named(name))) return m->base;
    e = qw_find_hle("kernel32.dll", "GetModuleHandleW");
    return e ? e->fn(w, a32) : 0;
}
static void run_dllmains(qwin *w);
static uint64_t k_LoadLibraryA(qwin *w, x64cpu *c, uint64_t *a)
{
    char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { (uint32_t)A(0) };
    rdstr(A(0), name, sizeof name);
    {   const char *bs = strrchr(name, '\\'); if (!bs) bs = strrchr(name, '/'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if (!qw_is_hle_dll(name) && (m = load_dll(w, name))) { run_dllmains(w); return m->base; }
    e = qw_find_hle("kernel32.dll", "LoadLibraryA");
    return e ? e->fn(w, a32) : 0;
}
static uint64_t k_LoadLibraryW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 wn[300]; char name[300];
    m64 *m;
    const qhle *e;
    uint32_t a32[16] = { (uint32_t)A(0) };
    qw_rd_wstr(w, (uint32_t)A(0), wn, 300); w2a(name, wn, 300);
    {   const char *bs = strrchr(name, '\\'); if (!bs) bs = strrchr(name, '/'); if (bs) memmove(name, bs + 1, strlen(bs)); }
    if (!qw_is_hle_dll(name) && (m = load_dll(w, name))) { run_dllmains(w); return m->base; }
    e = qw_find_hle("kernel32.dll", "LoadLibraryW");
    return e ? e->fn(w, a32) : 0;
}
static uint64_t k_LoadLibraryExA(qwin *w, x64cpu *c, uint64_t *a) { return k_LoadLibraryA(w, c, a); }
static uint64_t k_LoadLibraryExW(qwin *w, x64cpu *c, uint64_t *a) { return k_LoadLibraryW(w, c, a); }
static uint64_t k_SetUnhandledExceptionFilter(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t k_RtlAddFunctionTable(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t k_RtlCaptureContext(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t k_RtlLookupFunctionEntry(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t k_RtlVirtualUnwind(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t k_QueryPerformanceCounter(qwin *w, x64cpu *c, uint64_t *a) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); wr64(A(0), (uint64_t)ts.tv_sec * 10000000u + (uint64_t)ts.tv_nsec / 100u); return 1; }
static uint64_t k_QueryPerformanceFrequency(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(0), 10000000u); return 1; }
static uint64_t k_GetTickCount64(qwin *w, x64cpu *c, uint64_t *a) { return now_ms(); }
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
        unsigned ch = wide ? (unsigned)x86_rd16(&w->cpu, (uint32_t)p) : (unsigned)x86_rd8(&w->cpu, (uint32_t)p);
        int k = 0, len64 = 0, lng = 0, star;
        p += wide ? 2 : 1;
        if (!ch) break;
        if (ch != '%') { if (o + 1 < max) out[o++] = (char)ch; continue; }
        spec[k++] = '%';
        for (;;) {
            ch = wide ? (unsigned)x86_rd16(&w->cpu, (uint32_t)p) : (unsigned)x86_rd8(&w->cpu, (uint32_t)p);
            star = ch == '*';
            if (strchr("-+ #0123456789.", (int)ch) && ch) { if (k < 20) spec[k++] = (char)ch; p += wide ? 2 : 1; continue; }
            if (star) { k += snprintf(spec + k, sizeof spec - (size_t)k, "%d", (int)next_arg(as)); p += wide ? 2 : 1; continue; }
            if (ch == 'l') { lng++; p += wide ? 2 : 1; if (lng >= 2) len64 = 1; continue; }
            if (ch == 'h' || ch == 'j' || ch == 't') { p += wide ? 2 : 1; continue; }
            if (ch == 'z' || ch == 'L') { len64 = 1; p += wide ? 2 : 1; continue; }
            if (ch == 'I') {
                unsigned c2 = x86_rd8(&w->cpu, (uint32_t)(p + (wide ? 2 : 1)));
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
            else if (ws) { wchar16 wb[400]; qw_rd_wstr(w, (uint32_t)sp, wb, 400); w2a(sv, wb, 400); }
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
static uint64_t u_GetMessage(qwin *w, x64cpu *c, uint64_t *a, const char *name)
{
    uint32_t t = qw_alloc(w, 32), r;
    after_hle(c);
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
    qw_wr_wstr(w, (uint32_t)A(0), wb, 1025);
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
    qw_wr_wstr(w, (uint32_t)A(0), wb, 1025);
    return (uint64_t)n;
}

static const w64api x64_api[] = {
    { "kernel32", "ExitProcess", k_ExitProcess }, { "kernel32", "ExitThread", k_ExitThread },
    { "kernel32", "GetLastError", k_GetLastError }, { "kernel32", "SetLastError", k_SetLastError },
    { "kernel32", "GetCurrentThreadId", k_GetCurrentThreadId }, { "kernel32", "GetCurrentThread", k_GetCurrentThread },
    { "kernel32", "GetCurrentProcess", k_GetCurrentProcess },
    { "kernel32", "CreateThread", k_CreateThread }, { "kernel32", "ResumeThread", k_ResumeThread }, { "kernel32", "GetExitCodeThread", k_GetExitCodeThread },
    { "kernel32", "WaitForSingleObject", k_WaitForSingleObject }, { "kernel32", "WaitForSingleObjectEx", k_WaitForSingleObjectEx },
    { "kernel32", "WaitForMultipleObjects", k_WaitForMultipleObjects }, { "kernel32", "Sleep", k_Sleep }, { "kernel32", "SleepEx", k_SleepEx },
    { "kernel32", "SwitchToThread", k_SwitchToThread }, { "kernel32", "CloseHandle", k_CloseHandle },
    { "kernel32", "InitializeCriticalSection", k_InitializeCriticalSection }, { "kernel32", "InitializeCriticalSectionAndSpinCount", k_InitializeCriticalSection },
    { "kernel32", "InitializeCriticalSectionEx", k_InitializeCriticalSectionEx }, { "kernel32", "DeleteCriticalSection", k_DeleteCriticalSection },
    { "kernel32", "EnterCriticalSection", k_EnterCriticalSection }, { "kernel32", "TryEnterCriticalSection", k_TryEnterCriticalSection },
    { "kernel32", "LeaveCriticalSection", k_LeaveCriticalSection },
    { "kernel32", "TlsAlloc", k_TlsAlloc }, { "kernel32", "TlsFree", k_TlsFree }, { "kernel32", "TlsGetValue", k_TlsGetValue }, { "kernel32", "TlsSetValue", k_TlsSetValue },
    { "kernel32", "GetNativeSystemInfo", k_GetNativeSystemInfo }, { "kernel32", "GetSystemInfo", k_GetSystemInfo },
    { "kernel32", "VirtualProtect", k_VirtualProtect }, { "kernel32", "VirtualQuery", k_VirtualQuery },
    { "kernel32", "GetProcAddress", k_GetProcAddress }, { "kernel32", "GetModuleHandleA", k_GetModuleHandleA }, { "kernel32", "GetModuleHandleW", k_GetModuleHandleW },
    { "kernel32", "LoadLibraryA", k_LoadLibraryA }, { "kernel32", "LoadLibraryW", k_LoadLibraryW },
    { "kernel32", "LoadLibraryExA", k_LoadLibraryExA }, { "kernel32", "LoadLibraryExW", k_LoadLibraryExW },
    { "kernel32", "SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter },
    { "kernel32", "RtlAddFunctionTable", k_RtlAddFunctionTable }, { "kernel32", "RtlCaptureContext", k_RtlCaptureContext },
    { "kernel32", "RtlLookupFunctionEntry", k_RtlLookupFunctionEntry }, { "kernel32", "RtlVirtualUnwind", k_RtlVirtualUnwind },
    { "kernel32", "QueryPerformanceCounter", k_QueryPerformanceCounter }, { "kernel32", "QueryPerformanceFrequency", k_QueryPerformanceFrequency },
    { "kernel32", "GetTickCount64", k_GetTickCount64 }, { "kernel32", "GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime },
    { "kernel32", "GetStartupInfoA", k_GetStartupInfo }, { "kernel32", "GetStartupInfoW", k_GetStartupInfo },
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
    { "msvcrt", "___lc_codepage_func", m_nop }, { "msvcrt", "___mb_cur_max_func", m_mb_cur_max }, { "msvcrt", "__C_specific_handler", m_one },
    { "msvcrt", "_errno", m_errno }, { "msvcrt", "localeconv", m_localeconv }, { "msvcrt", "signal", m_signal },
    { "msvcrt", "vfprintf", m_vfprintf }, { "msvcrt", "fprintf", m_fprintf }, { "msvcrt", "printf", m_printf }, { "msvcrt", "vprintf", m_vprintf },
    { "msvcrt", "sprintf", m_sprintf }, { "msvcrt", "_snprintf", m_snprintf }, { "msvcrt", "snprintf", m_snprintf },
    { "msvcrt", "_vsnprintf", m_vsnprintf }, { "msvcrt", "vsnprintf", m_vsnprintf }, { "msvcrt", "vsprintf", m_vsprintf },
    { "msvcrt", "fwrite", m_fwrite }, { "msvcrt", "fputc", m_fputc }, { "msvcrt", "putc", m_fputc }, { "msvcrt", "fputs", m_fputs },
    { "msvcrt", "puts", m_puts }, { "msvcrt", "putchar", m_putchar }, { "msvcrt", "fflush", m_fflush }, { "msvcrt", "setvbuf", m_setvbuf },
    { NULL, NULL, NULL }
};
static const w64api *find_x64_api(const char *dll, const char *name)
{
    char d[64], *dot;
    int i;
    if (!dll) return NULL;
    lower(d, dll, sizeof d);
    if ((dot = strchr(d, '.'))) *dot = 0;
    if (!strncmp(d, "api-ms-win-crt-", 15) || !strcmp(d, "ucrtbase") || !strncmp(d, "msvcr", 5)) strcpy(d, "msvcrt");
    if (!strncmp(d, "api-ms-win-core-", 16) || !strcmp(d, "kernelbase")) strcpy(d, "kernel32");
    for (i = 0; x64_api[i].dll; i++)
        if (!strcmp(x64_api[i].dll, d) && (!name || !strcmp(x64_api[i].name, name))) return &x64_api[i];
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
    w->heap_top = w->heap_mapped = QW_HEAP_BASE;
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
    wr32(W64_PEB + 0x118, 10); wr32(W64_PEB + 0x11C, 0);
    x64_write_mem(c, W64_PEB + 0x120, "\x61\x4a", 2);              /* build 19041 */
    wr32(W64_PEB + 0x124, 2);
    g_thr[0].used = 0;
    if (!new_thread(w, (uint64_t)w->image_base + w->entry, W64_PEB, QW_STACK_SIZE, 1)) return 0;
    g_thr[0].c.r[X64_RCX] = W64_PEB;
    /* the entry point returns into ExitProcess */
    wr64(g_thr[0].c.r[X64_RSP], stub_for(w, "kernel32.dll", "ExitProcess"));
    w->call_hook = call_hook;
    w->started = 1;
    run_dllmains(w);
    return 1;
}

static int schedule(qwin *w)
{
    int i, idle;
    unsigned rr = 0;
    while (!g_exit) {
        t64 *t = NULL;
        int alive = 0;
        for (i = 0; i < W64_MAXTHR; i++) if (g_thr[i].used && !g_thr[i].done) alive++;
        if (!alive || g_thr[0].done) break;
        idle = 1;
        for (i = 0; i < W64_MAXTHR && !t; i++) {
            t64 *x = &g_thr[(rr + (unsigned)i) % W64_MAXTHR];
            if (!x->used || x->done || x->waiting == 2) continue;
            if (x->wake_ms && x->wake_ms != ~0ull && now_ms() < x->wake_ms && !x->c.fault) {
                /* a sleeping thread: skip it unless nothing else can run */
                continue;
            }
            t = x;
        }
        if (!t) {                                                    /* everyone waits: let one retry (timeouts, other threads' exits) */
            for (i = 0; i < W64_MAXTHR && !t; i++) { t64 *x = &g_thr[(rr + (unsigned)i) % W64_MAXTHR]; if (x->used && !x->done && x->waiting != 2) t = x; }
            if (!t) break;
            {   struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL); }
        }
        (void)idle;
        rr = (unsigned)(t - g_thr) + 1u;
        g_cur = t;
        w->last_error = t->last_error;
        t->c.stop = 0; t->c.fault = X86_OK;
        x64_sync_mem(&t->c);
        t->c.budget = x64_icount(&t->c) + W64_SLICE;
        {
            int f = x64_run(&t->c, W64_CALLRET);
            t->last_error = w->last_error;
            if (t->c.eip == W64_CALLRET && !f) { t->done = 1; t->exit_code = (uint32_t)t->c.r[X64_RAX]; if (t == &g_thr[0]) { g_exit = 1; g_exit_code = (int)t->exit_code; } continue; }
            if (f == X86_FAULT_BUDGET || (!f && t->c.stop)) continue;
            if (f) {
                char d[400];
                x64_describe_fault(&t->c, d, sizeof d);
                qw_log(w, "program stopped (thread %u): %s", t->tid, d);
                return 3;
            }
        }
    }
    return g_exit_code;
}

static int run_main(int argc, char **argv)
{
    qwin *w = &g_w;
    const char *script = NULL;
    int i = 1, rc;
    memset(w, 0, sizeof *w);
    w->windowed = 1; w->lang = 0x0407; w->log = stderr;
    snprintf(w->outdir, sizeof w->outdir, ".");
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) snprintf(w->outdir, sizeof w->outdir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) { FILE *lf = fopen(argv[++i], "w"); if (lf) { w->log = lf; snprintf(w->log_path, sizeof w->log_path, "%s", argv[i]); } }
        else if (!strcmp(argv[i], "-v")) w->verbose = 1;
        else if (!strcmp(argv[i], "-T")) w->trace = 1;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) { char kv[300], *eq; snprintf(kv, sizeof kv, "%s", argv[++i]); eq = strchr(kv, '='); if (eq) { *eq = 0; qw_env_set(kv, eq + 1); } }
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
    rc = g_exit ? g_exit_code : schedule(w);
    fflush(stdout);
    if (w->be->shutdown) w->be->shutdown(w);
    if (w->expect_ok || w->expect_fail) printf("QRXWIN-RESULT expect_ok=%d expect_fail=%d exit=%d\n", w->expect_ok, w->expect_fail, rc);
    return rc;
}

QRX_BIGSTACK_MAIN(run_main)
