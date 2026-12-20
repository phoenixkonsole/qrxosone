/* QRX OS One 22.5.12 - qrx-win32: HLE infrastructure (thunks, guest heap,
 * strings, process start). */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "qrxwin.h"
const char *qw_cur_api;                         /* name of the HLE call in progress, for logs */
uint64_t (*qw_gpu_pixels)(void);                 /* see qrxwin.h */
uint64_t (*qw_gpu_frames)(void);                 /* see qrxwin.h */
/* QRX_FPS=1 (or -v): every 10 s of program time, the frames the host GPU presented, per second
   of program time (what the program itself measures) and per second of real time (what this
   machine does). */
static void fps_report(qwin *w)
{
    static int on = -1;
    static uint64_t last_p, last_r, last_f;
    uint64_t now, f, r;
    if (on < 0) on = (getenv("QRX_FPS") && atoi(getenv("QRX_FPS")) > 0) || w->verbose;
    if (!on || !qw_gpu_frames) return;
    now = w->be->now(w);
    if (!last_p) { last_p = now; last_r = qw_real_us(); last_f = qw_gpu_frames(); return; }
    if (now - last_p < 10000u) return;
    f = qw_gpu_frames(); r = qw_real_us();
    if (f > last_f && r > last_r)
        qw_log(w, "fps: %llu frames in %.1f s program time = %.2f fps, in %.1f s real time = %.2f fps",
               (unsigned long long)(f - last_f), (double)(now - last_p) / 1000.0, (double)(f - last_f) * 1000.0 / (double)(now - last_p),
               (double)(r - last_r) / 1e6, (double)(f - last_f) * 1e6 / (double)(r - last_r));
    last_p = now; last_r = r; last_f = f;
}

/* ---------------------------------------------------------------- logging */
void qw_log(qwin *w, const char *fmt, ...)
{
    va_list ap;
    FILE *f = w && w->log ? w->log : stderr;
    static long long written, cap = -1;                 /* QRX_WIN_LOG_MAX (MB, default 256): a runaway log stops there */
    int n;
    if (cap < 0) { const char *e = getenv("QRX_WIN_LOG_MAX"); cap = (e ? atoll(e) : 256) << 20; }
    if (cap && written > cap) return;
    va_start(ap, fmt);
    fputs("qrx-win32: ", f);
    n = vfprintf(f, fmt, ap);
    fputc('\n', f);
    written += n > 0 ? n + 12 : 12;
    if (cap && written > cap) fprintf(f, "qrx-win32: log limit (QRX_WIN_LOG_MAX=%lld MB) reached, no more log\n", cap >> 20);
    fflush(f);
    va_end(ap);
}

/* ---------------------------------------------------------------- strings */
int wlen16(const wchar16 *s) { int n = 0; while (s[n]) n++; return n; }
void wcpy16(wchar16 *d, const wchar16 *s, int max) { int i = 0; if (max <= 0) return; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
void a2w(wchar16 *d, const char *s, int max) { int i = 0; if (max <= 0) return; while (s[i] && i < max - 1) { d[i] = (uint8_t)s[i]; i++; } d[i] = 0; }
void w2a(char *d, const wchar16 *s, int max) { int i = 0; if (max <= 0) return; while (s[i] && i < max - 1) { d[i] = s[i] < 256 ? (char)s[i] : '?'; i++; } d[i] = 0; }
int wicmp16(const wchar16 *a, const wchar16 *b)
{
    for (;; a++, b++) {
        wchar16 x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (wchar16)(x - 32);
        if (y >= 'a' && y <= 'z') y = (wchar16)(y - 32);
        if (x != y) return (int)x - (int)y;
        if (!x) return 0;
    }
}
int qw_rd_wstr(qwin *w, uint32_t a, wchar16 *out, int max)
{
    int i;
    if (!a) { if (max) out[0] = 0; return 0; }
    for (i = 0; i < max - 1; i++) { out[i] = x86_rd16(&w->cpu, a + (uint32_t)i * 2); if (!out[i]) return i; }
    out[i] = 0;
    return i;
}
int qw_rd_str(qwin *w, uint32_t a, char *out, int max)
{
    int i;
    if (!a) { if (max) out[0] = 0; return 0; }
    for (i = 0; i < max - 1; i++) { out[i] = (char)x86_rd8(&w->cpu, a + (uint32_t)i); if (!out[i]) return i; }
    out[i] = 0;
    return i;
}
int qw_wr_wstr(qwin *w, uint32_t a, const wchar16 *s, int max)
{
    int i;
    if (!a || max <= 0) return 0;
    for (i = 0; s[i] && i < max - 1; i++) x86_wr16(&w->cpu, a + (uint32_t)i * 2, s[i]);
    x86_wr16(&w->cpu, a + (uint32_t)i * 2, 0);
    return i;
}

/* ---------------------------------------------------------------- guest heap */
typedef struct qblk { uint32_t a, n; struct qblk *next; } qblk;
#define QW_HBUCKETS 4096
static qblk *g_hash[QW_HBUCKETS];

static unsigned hb(uint32_t a) { return (a >> 4) & (QW_HBUCKETS - 1); }
/* freed blocks up to 4 KB: one list per 16-byte size class (taken back in O(1)); larger ones in w->freel
   (first fit, split). One list for everything made every allocation a walk over all small holes. */
#define QW_SMALL_MAX 4096u
static qblk *g_small[QW_SMALL_MAX / 16u + 1u];
uint64_t qw_heap_live, qw_heap_allocs, qw_heap_frees;       /* statistics (qrx-win64 -v progress) */
static uint32_t g_cls_live[QW_SMALL_MAX / 16u + 2u];        /* live blocks per size class (last: bigger) */
static void heap_report(qwin *w)
{
    int i, k;
    qw_log(w, "heap: top %08x, %llu MB live, %llu allocations, %llu frees", w->heap_top, (unsigned long long)(qw_heap_live >> 20), (unsigned long long)qw_heap_allocs, (unsigned long long)qw_heap_frees);
    for (k = 0; k < 6; k++) {
        int best = -1; uint64_t bb = 0;
        for (i = 0; i < (int)(QW_SMALL_MAX / 16u + 2u); i++) { uint64_t by = (uint64_t)g_cls_live[i] * (i <= (int)(QW_SMALL_MAX / 16u) ? (uint64_t)i * 16u : 65536u); if (by > bb) { bb = by; best = i; } }
        if (best < 0) break;
        qw_log(w, "  size %u: %u blocks live (%llu MB)", best <= (int)(QW_SMALL_MAX / 16u) ? best * 16 : 0, g_cls_live[best], (unsigned long long)(bb >> 20));
        g_cls_live[best] = (uint32_t)-g_cls_live[best];                  /* (marked, restored below) */
    }
    for (i = 0; i < (int)(QW_SMALL_MAX / 16u + 2u); i++) if ((int32_t)g_cls_live[i] < 0) g_cls_live[i] = (uint32_t)-g_cls_live[i];
}

#ifdef __AROS__
#include <proto/exec.h>
#include <exec/memory.h>
#define QW_HOST_RESERVE (3u * 1024u * 1024u)
#endif
/* A program without relocations whose image lies where the heap is (Gun Wing at 0x10000000,
   Barrow Hill at 0x20000000): the heap leaves out that range. */
uint32_t qw_hole_lo, qw_hole_hi;
static void vid_swap(qwin *w);
uint32_t qw_alloc(qwin *w, uint32_t n)
{
    qblk **pp, *b;
    uint32_t a;
    if (!n) n = 1;
    n = (n + 15u) & ~15u;
    if (n <= QW_SMALL_MAX && g_small[n / 16u]) {         /* a freed block of this size */
        b = g_small[n / 16u];
        g_small[n / 16u] = b->next;
        a = b->a;
        free(b);
        goto got;
    }
    if (n <= QW_SMALL_MAX) goto fresh;                   /* small: new memory, not a cut from a big hole */
    for (pp = &w->freel; *pp; pp = &(*pp)->next) {       /* first fit */
        b = *pp;
        if (b->n >= n) {
            a = b->a;
            if (b->n - n >= 32) { b->a += n; b->n -= n; }
            else { n = b->n; *pp = b->next; free(b); }
            goto got;
        }
    }
fresh:
    /* the program's own image lies in the heap's range (it has no relocations): jump over it */
    if (qw_hole_hi && w->heap_top < qw_hole_hi && (uint64_t)w->heap_top + n > qw_hole_lo && !w->heap_limit) {
        w->heap_top = qw_hole_hi;
        if (w->heap_mapped < qw_hole_hi) w->heap_mapped = qw_hole_hi;
    }
    if ((uint64_t)w->heap_top + n > (w->heap_limit ? w->heap_limit : QW_HEAP_LIMIT)) {
        /* the heap is full: a small request may still fit a big hole */
        if (n <= QW_SMALL_MAX) for (pp = &w->freel; *pp; pp = &(*pp)->next) {
            b = *pp;
            if (b->n >= n) {
                a = b->a;
                if (b->n - n >= 32) { b->a += n; b->n -= n; }
                else { n = b->n; *pp = b->next; free(b); }
                goto got;
            }
        }
        /* a big block goes to the surface region above 2 GB, as a large-address program's would
         * (FNaF's Clickteam runtime keeps some 700 MB of 1600x720 office frames) */
        if (!w->heap_limit && n > QW_SMALL_MAX) {
            vid_swap(w);
            a = qw_alloc(w, n);
            vid_swap(w);
            if (a) return a;
        }
        if (w->verbose) {
            extern uint32_t qw_cur_thunk;
            static int k;
            if (k++ < 20) qw_log(w, "heap: %u bytes do not fit (top %08x, limit %08x) in %s, called from %08x", n, w->heap_top, w->heap_limit ? w->heap_limit : QW_HEAP_LIMIT,
                                 qw_cur_thunk < (uint32_t)w->nthunk ? w->thunk_name[qw_cur_thunk] : "?", x86_rd32(&w->cpu, w->cpu.r[X86_ESP]));
        }
        return 0;
    }
    a = w->heap_top;
    if (a + n > w->heap_mapped) {
        uint32_t need = ((a + n - w->heap_mapped) + 0xFFFFu) & ~0xFFFFu;
        if (qw_hole_hi && w->heap_mapped < qw_hole_lo && w->heap_mapped + need > qw_hole_lo) need = qw_hole_lo - w->heap_mapped;
#ifdef __AROS__
        /* Programs probe with ever smaller requests until one succeeds: refuse
         * early, so a too large probe neither pages the machine dry nor leaves
         * the operating system without memory. */
        if ((uint64_t)AvailMem(MEMF_ANY) < (uint64_t)need + QW_HOST_RESERVE) return 0;
#endif
        if (!x86_map(&w->cpu, w->heap_mapped, need, 1)) {
            x86_unmap(&w->cpu, w->heap_mapped, need);
            return 0;
        }
        w->heap_mapped += need;
    }
    w->heap_top = a + n;
got:
    b = (qblk *)malloc(sizeof(*b));
    if (!b) return 0;
    qw_heap_live += n; qw_heap_allocs++;
    g_cls_live[n <= QW_SMALL_MAX ? n / 16u : QW_SMALL_MAX / 16u + 1u]++;
    {   static uint32_t reported; if (w->verbose && (w->heap_top >> 28) > reported) { reported = w->heap_top >> 28; heap_report(w); } }
    b->a = a; b->n = n; b->next = g_hash[hb(a)]; g_hash[hb(a)] = b;
    {   /* fresh memory is zeroed (several programs rely on calloc-like behaviour) */
        static const uint8_t zero[4096];
        uint32_t i;
        for (i = 0; i < n; i += sizeof(zero)) x86_write_mem(&w->cpu, a + i, zero, n - i < sizeof(zero) ? n - i : (uint32_t)sizeof(zero));
    }
    return a;
}

uint32_t qw_size(qwin *w, uint32_t a)
{
    qblk *b;
    (void)w;
    for (b = g_hash[hb(a)]; b; b = b->next) if (b->a == a) return b->n;
    return 0;
}

/* DirectDraw surface memory: on Windows it is video or AGP memory outside the program's heap
 * (Win9x shows it in the shared arena above 2 GB). Here big surfaces get their own region,
 * 0x80000000-0xBFFFFFFF, with the same allocator: the program's 512 MB stay its own. 3DMark2000
 * keeps some 250 MB of textures. qrx-win64 (heap_limit set) has room enough in its heap. */
static struct { uint32_t top, mapped; qblk *freel; } g_vid = { QW_VID_BASE, QW_VID_BASE, NULL };
static void vid_swap(qwin *w)                       /* only while heap_limit is 0 (the default) */
{
    uint32_t t = w->heap_top, m = w->heap_mapped;
    qblk *f = w->freel;
    w->heap_top = g_vid.top; w->heap_mapped = g_vid.mapped; w->freel = g_vid.freel;
    g_vid.top = t; g_vid.mapped = m; g_vid.freel = f;
    w->heap_limit = w->heap_limit ? 0 : QW_VID_LIMIT;
}
uint32_t qw_alloc_video(qwin *w, uint32_t n)
{
    uint32_t a;
    if (w->heap_limit || n <= QW_SMALL_MAX) return qw_alloc(w, n);
    vid_swap(w);
    a = qw_alloc(w, n);
    vid_swap(w);
    return a ? a : qw_alloc(w, n);                                /* full: the ordinary heap */
}
static void qw_free_in(qwin *w, uint32_t a);
void qw_free(qwin *w, uint32_t a)
{
    if (a >= QW_VID_BASE && a < QW_VID_LIMIT && !w->heap_limit) { vid_swap(w); qw_free_in(w, a); vid_swap(w); return; }
    qw_free_in(w, a);
}
static void qw_free_in(qwin *w, uint32_t a)
{
    qblk **pp, *b;
    if (!a) return;
    for (pp = &g_hash[hb(a)]; *pp; pp = &(*pp)->next) {
        b = *pp;
        if (b->a == a) {
            *pp = b->next;
            qw_heap_live -= b->n; qw_heap_frees++;
            g_cls_live[b->n <= QW_SMALL_MAX ? b->n / 16u : QW_SMALL_MAX / 16u + 1u]--;
            if (b->n <= QW_SMALL_MAX) { b->next = g_small[b->n / 16u]; g_small[b->n / 16u] = b; return; }
            {   /* Big holes stay sorted by address and grow together with their neighbours, and
                   one that reaches the top gives the space back. Unmerged, 3DMark2000's surfaces
                   cut the 512 MB into pieces until 1.4 MB found no place with 94 MB in use. */
                qblk **q = &w->freel, *prev = NULL, *nx;
                while (*q && (*q)->a < b->a) { prev = *q; q = &(*q)->next; }
                b->next = *q; *q = b;
                if ((nx = b->next) && b->a + b->n == nx->a) { b->n += nx->n; b->next = nx->next; free(nx); }
                if (prev && prev->a + prev->n == b->a) { prev->n += b->n; prev->next = b->next; free(b); b = prev; }
                if (b->a + b->n == w->heap_top && !b->next) {
                    for (q = &w->freel; *q && *q != b; q = &(*q)->next) ;
                    if (*q) { *q = NULL; w->heap_top = b->a; free(b); }
                }
            }
            return;
        }
    }
}

uint32_t qw_data(qwin *w, uint32_t n)
{
    uint32_t a = w->data_next;
    n = (n + 15u) & ~15u;
    if (a + n > QW_DATA_BASE + QW_DATA_SIZE) return 0;
    w->data_next += n;
    return a;
}

/* ---------------------------------------------------------------- thunks */
static const qhle *tables[] = { qw_wbridge, qw_compat, qw_crypt, qw_net, qw_dplay, qw_files, qw_extra, qw_kernel32, qw_user32, qw_gdi32, qw_misc, qw_ansi, qw_dx, qw_modern, qw_storage_hle, NULL };

static int dllcmp(const char *a, const char *b)
{
    while (*a && *b && *b != '.') { if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 1; a++; b++; }
    if (*a == '.' && (!*b || *b == '.')) return 0;
    return !(*a == 0 && (*b == 0 || *b == '.'));
}

const qhle *qw_find_hle(const char *dll, const char *name)
{
    int t;
    const qhle *e;
    for (t = 0; tables[t]; t++)
        for (e = tables[t]; e->name; e++)
            if (!strcmp(e->name, name) && (!dll || !dllcmp(e->dll, dll))) return e;
    /* the older C runtimes (CRTDLL of Windows 95 tools, MSVCRT40/20) are served by msvcrt's table */
    if (dll && (!dllcmp("crtdll", dll) || !dllcmp("msvcrt40", dll) || !dllcmp("msvcrt20", dll))) return qw_find_hle("msvcrt", name);
    /* the Visual C++ 2002-2008 runtimes, when a program or plug-in does not bring its own */
    if (dll && (!dllcmp("msvcr70", dll) || !dllcmp("msvcr71", dll) || !dllcmp("msvcr80", dll) || !dllcmp("msvcr90", dll))) return qw_find_hle("msvcrt", name);
    /* ntdll exports the C runtime's memory and string functions (cdecl, as msvcrt's) and
       the heap under its Rtl names */
    if (dll && !dllcmp("ntdll", dll)) {
        if (!strcmp(name, "RtlAllocateHeap")) return qw_find_hle("kernel32", "HeapAlloc");
        if (!strcmp(name, "RtlReAllocateHeap")) return qw_find_hle("kernel32", "HeapReAlloc");
        if (!strcmp(name, "RtlSizeHeap")) return qw_find_hle("kernel32", "HeapSize");
        if (!strncmp(name, "mem", 3) || !strncmp(name, "str", 3) || !strncmp(name, "wcs", 3) || !strncmp(name, "_wcs", 4) || !strncmp(name, "_str", 4)
            || !strncmp(name, "to", 2) || !strncmp(name, "is", 2) || !strcmp(name, "sprintf") || !strcmp(name, "swprintf") || !strcmp(name, "_snprintf")
            || !strcmp(name, "_snwprintf") || !strcmp(name, "_vsnprintf") || !strcmp(name, "atoi") || !strcmp(name, "atol") || !strcmp(name, "qsort") || !strcmp(name, "bsearch")
            || !strcmp(name, "_itoa") || !strcmp(name, "_ultoa") || !strcmp(name, "_wtoi") || !strcmp(name, "abs") || !strcmp(name, "_memicmp") || !strcmp(name, "_alldiv")
            || !strcmp(name, "_allmul") || !strcmp(name, "_allrem") || !strcmp(name, "_aulldiv") || !strcmp(name, "_aullrem") || !strcmp(name, "_allshl") || !strcmp(name, "_allshr") || !strcmp(name, "_aullshr"))
            return qw_find_hle("msvcrt", name);
    }
    /* SHFOLDER.DLL, the redistributable for SHGetFolderPath on old Windows, is shell32's */
    if (dll && !dllcmp("shfolder", dll)) return qw_find_hle("shell32", name);
    return strstr(name, "::") ? qw_find_dx(name) : NULL;      /* COM methods (dx.c) */
}

uint32_t qw_data_import(qwin *w, const char *dll, const char *name);

/* The function has set the registers and eip itself: no return to the caller. */
static int g_api_jumped;
void qw_api_jump(void) { g_api_jumped = 1; }

/* a thunk for an HLE function made at run time (COM proxies) */
uint32_t qw_thunk_dyn(qwin *w, const qhle *e, const char *name)
{
    uint32_t i;
    if (w->nthunk >= QW_THUNK_MAX) return 0;
    i = w->nthunk++;
    w->thunk[i] = e;
    snprintf(w->thunk_name[i], sizeof(w->thunk_name[i]), "%s", name);
    return QW_THUNK_BASE + i;
}
uint32_t qw_cur_thunk;                           /* the thunk of the HLE call in progress */
uint32_t qw_thunk(qwin *w, const char *dll, const char *name)
{
    const qhle *e = qw_find_hle(dll, name);
    uint32_t i, d;
    if (!e && (d = qw_data_import(w, dll, name)) != 0) return d;
    for (i = 0; i < w->nthunk; i++)
        if (w->thunk[i] == e && !strcmp(w->thunk_name[i], name) && (e || 1)) return QW_THUNK_BASE + i;
    if (w->nthunk >= QW_THUNK_MAX) return 0;
    i = w->nthunk++;
    w->thunk[i] = e;
    snprintf(w->thunk_name[i], sizeof(w->thunk_name[i]), "%s", name);
    if (!e && w->verbose) qw_log(w, "import %s!%s is not implemented (fails only if called)", dll ? dll : "?", name);
    return QW_THUNK_BASE + i;
}

static uint32_t door_alloc_cb(x86cpu *c, uint32_t size) { return qw_alloc((qwin *)c->user, size); }
#define DOOR_SVC_API 2u
/* block: service, serial, dir, op(0 query, 1 bind), thunk index, scratch, result, name[64] */
static int host_api_call(qwin *w, uint32_t op, uint32_t idx, const char *name)
{
    static uint32_t block[7 + 16];
    static uint32_t scratch;
#ifdef QRX_INPROC_HOSTAPI
    extern int qw_inproc_api(qwin *w, uint32_t op, uint32_t idx, const char *name);
    if (!w->cpu.door) return qw_inproc_api(w, op, idx, name);   /* host build: the APIs are linked in */
#endif
    if (!w->cpu.door && !(w->cpu.hostrun & 2)) return 0;      /* QRX OS One 64: the board's service 17 */
    if (!scratch) scratch = qw_alloc(w, 4096);
    block[0] = DOOR_SVC_API; block[3] = op; block[4] = idx; block[5] = scratch; block[6] = 0;
    memset(block + 7, 0, 64);
    strncpy((char *)(block + 7), name, 63);
    if (!x86_door_call(&w->cpu, block)) return 0;
    return (int)block[6];
}
int qw_host_bind(qwin *w, uint32_t idx) { return host_api_call(w, 1, idx, w->thunk_name[idx]); }
int qw_host_has(qwin *w, const char *name) { return host_api_call(w, 0, 0, name); }
/* Direct3D, OpenGL and Glide are drawn by the host: through the ARMithlon door, or linked in. */
int qw_host_gpu(qwin *w)
{
#ifdef QRX_INPROC_HOSTAPI
    (void)w;
    return 1;
#else
    return w->cpu.door || (w->cpu.hostrun & 2);
#endif
}
/* -v: which API functions take the time, printed with the frame rate. */
static uint32_t g_api_calls[QW_THUNK_MAX], g_api_ms[QW_THUNK_MAX];
void qw_api_report(qwin *w)
{
    int n;
    for (n = 0; n < 6; n++) {
        uint32_t best = 0;
        int i, b = -1;
        for (i = 0; i < w->nthunk; i++) if (g_api_ms[i] * 1000u + g_api_calls[i] > best) { best = g_api_ms[i] * 1000u + g_api_calls[i]; b = i; }
        if (b < 0) break;
        qw_log(w, "  API %s: %u calls, %u ms", w->thunk_name[b], g_api_calls[b], g_api_ms[b]);
        g_api_calls[b] = g_api_ms[b] = 0;
    }
    memset(g_api_calls, 0, sizeof(g_api_calls));
    memset(g_api_ms, 0, sizeof(g_api_ms));
}

/* Small functions the door also has on the host (qrx_api_k32 in the engine): asked for once at
 * their first call; from then on the door answers them without coming here. They keep their
 * state in the thread's TEB, as Windows does: TLS slots at +0x1000, the last error at +0x34. */
static int host_fast_name(const char *n)
{
    return !strcmp(n, "TlsGetValue") || !strcmp(n, "TlsSetValue") || !strcmp(n, "GetLastError") || !strcmp(n, "SetLastError");
}
static uint8_t g_host_tried[QW_THUNK_MAX];
static int hle_hook(x86cpu *c, uint32_t idx)
{
    qwin *w = (qwin *)c->user;
    const qhle *e = idx < w->nthunk ? w->thunk[idx] : NULL;
    uint32_t a[16], ret, r, sp = c->r[X86_ESP], teb;
    int i, trace_on;
#ifdef QRX_EXEC_PROFILE
    uint64_t profile_start = w->be->now(w);
    if (idx < QW_THUNK_MAX) w->prof_api_hits[idx]++;
#endif
    w->api_calls++;
#ifdef QRX_INPROC_HOSTAPI
    {
        extern int qw_inproc_call(qwin *w, x86cpu *c, uint32_t idx);
        if (qw_inproc_call(w, c, idx)) return 1;
    }
#endif
    /* The door stops here for a thunk it does not know yet. If the host has the
     * function it takes this and all later calls without coming back. */
    if (!e && idx < w->nthunk && qw_host_bind(w, idx)) return 1;
    if (e && idx < w->nthunk && !g_host_tried[idx] && host_fast_name(w->thunk_name[idx])) {
        g_host_tried[idx] = 1;
        if (qw_host_bind(w, idx)) return 1;           /* the door runs it again, host-side */
    }
    if (!e) {
        qw_log(w, "unimplemented API called: %s", idx < w->nthunk ? w->thunk_name[idx] : "?");
        c->fault = X86_FAULT_HOST;
        snprintf(c->fault_msg, sizeof(c->fault_msg), "unimplemented API %s", idx < w->nthunk ? w->thunk_name[idx] : "?");
        c->fault_eip = c->cur_eip;
        return 0;
    }
    ret = x86_rd32(c, sp);
    for (i = 0; i < 16; i++) a[i] = x86_rd32(c, sp + 4 + (uint32_t)i * 4);
    /* The last error lives in the calling thread's TEB (+0x34), where the door's SetLastError
     * writes it too: in before the call, out after it, to that thread's TEB. */
    teb = c->sbase[X86_FS];
    if (teb) w->last_error = x86_rd32(c, teb + 0x34);
    qw_cur_api = e->name;
    qw_cur_thunk = idx;
    fps_report(w);
    /* QRX_TRACE_SKIP=Name,Name,...: leave these APIs out of the -T trace (busy ones fill the log) */
    {   static unsigned char tskip[QW_THUNK_MAX];
        if (w->trace && idx < QW_THUNK_MAX) {
            if (!tskip[idx]) { const char *l = getenv("QRX_TRACE_SKIP"); size_t n = strlen(e->name); const char *p = l; tskip[idx] = 1;
                while (p && (p = strstr(p, e->name))) { if ((p == l || p[-1] == ',') && (p[n] == ',' || !p[n])) { tskip[idx] = 2; break; } p += n; } }
            trace_on = tskip[idx] == 1;
        } else trace_on = w->trace;
        /* QRX_TRACE_RET=lo-hi (hex): only calls made from code in that range (one DLL) */
        if (trace_on) {
            static int have = -1; static uint32_t lo, hi;
            if (have < 0) { const char *r = getenv("QRX_TRACE_RET"); have = r && sscanf(r, "%x-%x", &lo, &hi) == 2; }
            if (have && (ret < lo || ret >= hi)) trace_on = 0;
        }
    }
    if (trace_on) qw_log(w, "-> %s(%08x, %08x, %08x, %08x, %08x, %08x, %08x) ret=%08x esp=%08x", e->name, a[0], a[1], a[2], a[3], a[4], a[5], a[6], ret, sp);
    if (w->verbose) {
        uint64_t t0 = w->be->now(w);
        r = e->fn(w, a);
        g_api_calls[idx]++;
        g_api_ms[idx] += (uint32_t)(w->be->now(w) - t0);
        /* Also while no frames come: a stalled program shows where it spends its time. */
        {
            static uint64_t last;
            uint64_t now = w->be->now(w);
            if (!last) last = now;
            if (now - last >= 10000u) { last = now; qw_log(w, "API time over the last 10 s, %d frames so far:", w->frames); qw_api_report(w); }
        }
    } else
    r = e->fn(w, a);
#ifdef QRX_EXEC_PROFILE
    {
        uint64_t end = w->be->now(w);
        if (idx < QW_THUNK_MAX && end >= profile_start)
            w->prof_api_ms[idx] += end - profile_start;
    }
#endif
    if (teb) x86_wr32(c, teb + 0x34, w->last_error);
    if (trace_on) qw_log(w, "<- %s = %08x", e->name, r);
    if (c->fault) return 1;
    if (w->exiting) { c->stop = 1; g_api_jumped = 0; return 1; }
    if (g_api_jumped) { g_api_jumped = 0; return 1; }
    c->r[X86_ESP] = sp + 4 + (e->nargs > 0 ? 4u * (uint32_t)e->nargs : 0u);
    c->r[X86_EAX] = r;
    c->eip = ret;
    if (!(w->api_calls & 31u)) qw_thread_tick(w);
    return 1;
}

/* call a guest (or host thunk) function with up to 4 stdcall/cdecl arguments */
uint32_t qw_call(qwin *w, uint32_t fn, int n, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    uint32_t args[4];
    int ok;
    args[0] = a0; args[1] = a1; args[2] = a2; args[3] = a3;
    if (!fn) return 0;
    if (fn - QW_THUNK_BASE < w->nthunk) {
        const qhle *e = w->thunk[fn - QW_THUNK_BASE];
        uint32_t a[16];
        int i;
        if (!e) { qw_log(w, "call to unimplemented %s", w->thunk_name[fn - QW_THUNK_BASE]); return 0; }
        for (i = 0; i < 16; i++) a[i] = i < n ? args[i] : 0;
        return e->fn(w, a);
    }
    if (w->call_hook) return w->call_hook(w, fn, n, args);
    if (w->exiting || w->cpu.fault) return 0;
    return x86_call(&w->cpu, fn, n, args, &ok);
}

/* The images of the HLE DLLs. A program that reads one (BASS walks winmm's export table in its
   DllMain) finds, at its module handle, the headers of a DLL whose export table names every
   function QRX has for it; the addresses are the thunks GetProcAddress gives. Made on the first
   read, from the CPU's miss hook. */
#define QW_MODBASE_IMG 0x7E000000u
/* kernel32's image holds the code the entry point returns into, as on Windows: packers (Coffee
   Tycoon's) look for kernel32 by scanning down from that return address to its MZ header */
#define QW_K32_STUB 0xFFF0u
static int namecmp(const void *x, const void *y) { return strcmp(*(const char *const *)x, *(const char *const *)y); }
static int hle_image(x86cpu *c, uint32_t addr)
{
    qwin *w = (qwin *)c->user;
    uint32_t base = addr & ~0xFFFFu, n = 0, i, ed = 0x1000, fn, nm, ord, str, total;
    const char *dll = w ? qw_hle_module_name(w, base) : NULL;
    const char **names;
    int t;
    const qhle *e;
    if (!dll || addr < QW_MODBASE_IMG || x86_is_mapped(c, base)) return 0;
    for (t = 0; tables[t]; t++) for (e = tables[t]; e->name; e++) if (!dllcmp(e->dll, dll) && e->name[0] != '#' && !strstr(e->name, "::")) n++;
    names = (const char **)malloc((n ? n : 1) * sizeof(*names));
    if (!names) return 0;
    n = 0;
    for (t = 0; tables[t]; t++) for (e = tables[t]; e->name; e++)
        if (!dllcmp(e->dll, dll) && e->name[0] != '#' && !strstr(e->name, "::")) {
            for (i = 0; i < n && strcmp(names[i], e->name); i++) {}
            if (i == n) names[n++] = e->name;
        }
    qsort(names, n, sizeof(*names), namecmp);
    fn = ed + 40; nm = fn + n * 4; ord = nm + n * 4; str = (ord + n * 2 + 3) & ~3u;
    total = str + 16;
    for (i = 0; i < n; i++) total += (uint32_t)strlen(names[i]) + 1;
    if (total > QW_K32_STUB || !x86_map(c, base, 0x10000u, 1)) { free(names); return 0; }
    if (!dllcmp(dll, "kernel32")) {                 /* where the entry point returns: push eax; mov eax, ExitProcess; call eax */
        uint32_t ex = qw_thunk(w, "kernel32.dll", "ExitProcess"), k;
        static const uint8_t op[] = { 0x50, 0xB8, 0, 0, 0, 0, 0xFF, 0xD0 };
        for (k = 0; k < sizeof(op); k++) x86_wr8(c, base + QW_K32_STUB + k, op[k]);
        x86_wr32(c, base + QW_K32_STUB + 2, ex);
    }
    x86_wr16(c, base, 0x5A4D); x86_wr32(c, base + 0x3C, 0x40);
    x86_wr32(c, base + 0x40, 0x00004550u);
    x86_wr16(c, base + 0x44, 0x14C); x86_wr16(c, base + 0x46, 1); x86_wr16(c, base + 0x54, 0xE0); x86_wr16(c, base + 0x56, 0x2102);
    {   /* one section over the whole image: a DLL has at least one (packers check) */
        static const char sn[8] = ".text";
        uint32_t sh = base + 0x58 + 0xE0, k;
        for (k = 0; k < 8; k++) x86_wr8(c, sh + k, (uint8_t)sn[k]);
        x86_wr32(c, sh + 8, 0x10000u); x86_wr32(c, sh + 12, 0); x86_wr32(c, sh + 16, 0x10000u); x86_wr32(c, sh + 20, 0);
        x86_wr32(c, sh + 36, 0x60000020u);          /* code, execute, read */
    }
    x86_wr16(c, base + 0x58, 0x10B);
    x86_wr32(c, base + 0x58 + 28, base);            /* ImageBase */
    x86_wr32(c, base + 0x58 + 32, 0x1000); x86_wr32(c, base + 0x58 + 36, 0x200);
    x86_wr16(c, base + 0x58 + 40, 4);               /* OS 4.0 */
    x86_wr32(c, base + 0x58 + 56, 0x10000); x86_wr32(c, base + 0x58 + 60, 0x400);
    x86_wr32(c, base + 0x58 + 92, 16);              /* NumberOfRvaAndSizes */
    x86_wr32(c, base + 0x58 + 96, ed); x86_wr32(c, base + 0x58 + 100, total - ed);
    {   /* the DLL's own name */
        char dn[64]; size_t k, L;
        snprintf(dn, sizeof(dn), "%s.dll", dll);
        L = strlen(dn);
        for (k = 0; k <= L; k++) x86_wr8(c, base + str + (uint32_t)k, (uint8_t)toupper((unsigned char)dn[k]));
        x86_wr32(c, base + ed + 12, str);
        str += (uint32_t)L + 1;
    }
    x86_wr32(c, base + ed + 16, 1); x86_wr32(c, base + ed + 20, n); x86_wr32(c, base + ed + 24, n);
    x86_wr32(c, base + ed + 28, fn); x86_wr32(c, base + ed + 32, nm); x86_wr32(c, base + ed + 36, ord);
    for (i = 0; i < n; i++) {
        size_t k, L = strlen(names[i]);
        uint32_t th = qw_thunk(w, dll, names[i]);
        x86_wr32(c, base + fn + i * 4, th ? th - base : 0);
        x86_wr32(c, base + nm + i * 4, str);
        x86_wr16(c, base + ord + i * 2, (uint16_t)i);
        for (k = 0; k <= L; k++) x86_wr8(c, base + str + (uint32_t)k, (uint8_t)names[i][k]);
        str += (uint32_t)L + 1;
    }
    if (w->verbose) qw_log(w, "%s.dll: image with %u exports at %08x for the program to read", dll, n, base);
    free(names);
    return 1;
}

/* ---------------------------------------------------------------- process start */
const char *qw_cmdline_override;
int qw_load(qwin *w, const char *path, int argc, char **argv)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long n;
    x86cpu *c = &w->cpu;
    int i, k;
    if (!f) { qw_log(w, "cannot open %s", path); return 0; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f);
    if (n > 64 && b[0] == 'M' && b[1] == 'Z') {     /* a 16-bit starter: run what it would start */
        extern int qw_ne_redirect(qwin *w, const char *path, char *out, size_t max);
        static char alt[1200];
        uint32_t o = (uint32_t)b[60] | (uint32_t)b[61] << 8 | (uint32_t)b[62] << 16 | (uint32_t)b[63] << 24;
        if (o + 2u < (uint32_t)n && b[o] == 'N' && b[o + 1] == 'E' && qw_ne_redirect(w, path, alt, sizeof(alt))) {
            free(b);
            return qw_load(w, alt, argc, argv);
        }
        if (!(o + 4u < (uint32_t)n && b[o] == 'P' && b[o + 1] == 'E') && !(o + 2u < (uint32_t)n && b[o] == 'N' && b[o + 1] == 'E')) {
            extern int qw_dos_sfx(qwin *w, const char *path);      /* a DOS self-extractor: unpack and end */
            if (qw_dos_sfx(w, path)) { free(b); return 2; }
        }
    }
    snprintf(w->exe_path, sizeof(w->exe_path), "%s", path);
    {   /* Display gamma (QRX_GAMMA) for programs made for bright CRTs, unless the user set one:
           Tomb Raider II's own light values are this dark (it has no brightness option). */
        static const struct { const char *exe, *gamma; } dark[] = { { "tomb2.exe", "1.8" } };
        const char *b = strrchr(path, '/');
        unsigned k;
        b = b ? b + 1 : path;
        for (k = 0; k < sizeof(dark) / sizeof(dark[0]); k++)
            if (!strcasecmp(b, dark[k].exe) && !getenv("QRX_GAMMA")) { setenv("QRX_GAMMA", dark[k].gamma, 0); qw_log(w, "display gamma %s for %s (QRX_GAMMA)", dark[k].gamma, b); }
    }
    x86_init(c);
    c->user = w;
    c->miss_hook = hle_image;
    c->hle_base = QW_THUNK_BASE;
    c->hle_count = QW_THUNK_MAX;
    /* A program can import a variable where we have a function: it then reads the thunk's
     * address as data. Zeroes there let it go on; execution never reaches this memory. */
    x86_map(c, QW_THUNK_BASE, QW_THUNK_MAX, 0);
    c->hle_hook = hle_hook;
    w->data_next = QW_DATA_BASE;
    x86_map(c, QW_DATA_BASE, QW_DATA_SIZE, 1);
    /* Windows 9x lets programs read the BIOS area below 1 MB: system-information code (3DMark2001's)
       scans 0xF0000 for its date and tables. Here it is a quiet ROM: zeroes, the date at F000:FFF5. */
    if (x86_map(c, 0x000C0000u, 0x00040000u, 1)) {
        static const char date[] = "01/01/00";
        x86_write_mem(c, 0x000FFFF5u, date, 8);
        x86_map(c, 0x000C0000u, 0x00040000u, 0);              /* read-only from here on */
    }
    w->heap_top = w->heap_mapped = QW_HEAP_BASE;
    qw_hole_lo = qw_hole_hi = 0;
    if (n >= 0x40 && b[0] == 'M' && b[1] == 'Z') {
        uint32_t pe = (uint32_t)b[0x3C] | (uint32_t)b[0x3D] << 8 | (uint32_t)b[0x3E] << 16 | (uint32_t)b[0x3F] << 24;
        if ((uint64_t)pe + 0xF8 <= (uint64_t)n && !memcmp(b + pe, "PE\0\0", 4)) {
            const uint8_t *o = b + pe + 24;
            uint32_t pref = (uint32_t)o[28] | (uint32_t)o[29] << 8 | (uint32_t)o[30] << 16 | (uint32_t)o[31] << 24;
            uint32_t sz = (uint32_t)o[56] | (uint32_t)o[57] << 8 | (uint32_t)o[58] << 16 | (uint32_t)o[59] << 24;
            uint32_t rs = (uint32_t)o[140] | (uint32_t)o[141] << 8 | (uint32_t)o[142] << 16 | (uint32_t)o[143] << 24;
            if (!rs && (uint64_t)pref + sz > QW_HEAP_BASE && pref < QW_HEAP_LIMIT && (uint64_t)pref + sz <= QW_HEAP_LIMIT && pref >= 0x00400000u) {
                qw_hole_lo = pref & ~0xFFFFu;
                qw_hole_hi = (pref + sz + 0xFFFFu) & ~0xFFFFu;
                if (qw_hole_lo <= QW_HEAP_BASE) w->heap_top = w->heap_mapped = qw_hole_hi;
                qw_log(w, "image at %08x-%08x lies in the heap's range: the heap leaves it out", pref, pref + sz);
            }
        }
    }
    w->rand_seed = 1;
    /* command line: "prog" args */
    {
        char cl[1024];
        const char *base = strrchr(path, '/');
        int L;
        base = base ? base + 1 : path;
        L = snprintf(cl, sizeof(cl), "\"%s\"", base);
        for (i = 1; i < argc && L < (int)sizeof(cl) - 2; i++) L += snprintf(cl + L, sizeof(cl) - (size_t)L, " %s", argv[i]);
        a2w(w->cmdline, cl, 512);
        /* a started program's own command line (-P): before pe_load, which hands _acmdln out */
        if (qw_cmdline_override && qw_cmdline_override[0]) a2w(w->cmdline, qw_cmdline_override, 512);
    }
    user_init(w);
    gdi_init(w);
    if (!pe_load(w, b, (size_t)n)) { free(b); return 0; }
    free(b);
    qw_file_hold(path);                                            /* the running program is in use */
    /* stack, TEB, PEB */
    x86_map(c, QW_STACK_TOP - QW_STACK_SIZE, QW_STACK_SIZE, 1);
    x86_map(c, QW_TEB, 0x2000, 1);
    x86_map(c, QW_PEB, 0x1000, 1);
    x86_wr32(c, QW_TEB + 0x00, 0xFFFFFFFFu);
    x86_wr32(c, QW_TEB + 0x04, QW_STACK_TOP);
    x86_wr32(c, QW_TEB + 0x08, QW_STACK_TOP - QW_STACK_SIZE);
    x86_wr32(c, QW_TEB + 0x18, QW_TEB);
    x86_wr32(c, QW_TEB + 0x20, 0x100);
    x86_wr32(c, QW_TEB + 0x24, 0x104);
    x86_wr32(c, QW_TEB + 0x2C, QW_TEB + 0x1100);                  /* static TLS array, apart from the TlsAlloc slots (+0xE10, as on Windows) */
    { extern void qw_tls_new_thread(qwin *w, uint32_t teb); qw_tls_new_thread(w, QW_TEB); }
    x86_wr32(c, QW_TEB + 0x30, QW_PEB);
    x86_wr32(c, QW_PEB + 0x08, w->image_base);
    /* ProcessParameters (RTL_USER_PROCESS_PARAMETERS, read by the C runtime of Visual C++
     * 2015 and later) in the second half of the PEB's page: length, flags "normalized", the
     * rest zero. Then the processor count and the version GetVersion reports (5.1). */
    x86_wr32(c, QW_PEB + 0x10, QW_PEB + 0x800);
    x86_wr32(c, QW_PEB + 0x800, 0x2A0u);
    x86_wr32(c, QW_PEB + 0x804, 0x2A0u);
    x86_wr32(c, QW_PEB + 0x808, 1u);
    x86_wr32(c, QW_PEB + 0x18, 0x00150000u);
    x86_wr32(c, QW_PEB + 0x64, 1u);
    x86_wr32(c, QW_PEB + 0xA4, 5u);
    x86_wr32(c, QW_PEB + 0xA8, 1u);
    x86_wr16(c, QW_PEB + 0xAC, 2600u);
    x86_wr32(c, QW_PEB + 0xB0, 2u);
    c->sreg[X86_FS] = 0x3B;
    c->sbase[X86_FS] = QW_TEB;
    c->r[X86_ESP] = QW_STACK_TOP - 64;
    k = 0;
    (void)k;
    return 1;
}

/* RTL_USER_PROCESS_PARAMETERS where Windows XP keeps them, at 0x20000, the strings after the
   structure in XP's order: the current folder at 0x20290 (MAX_PATH reserved), then from 0x20498
   DllPath, ImagePathName, CommandLine, WindowTitle, DesktopInfo. Packers read 0x20498 directly
   (Coffee Tycoon's); the C runtime of Visual C++ 2015 and later reads the structure. */
static uint32_t pp_str(x86cpu *c, uint32_t field, uint32_t at, const char *t, uint32_t room)
{
    uint32_t i, L = (uint32_t)strlen(t);
    for (i = 0; i < L; i++) x86_wr16(c, at + i * 2, (uint8_t)t[i]);
    x86_wr16(c, at + L * 2, 0);
    x86_wr16(c, field, (uint16_t)(L * 2)); x86_wr16(c, field + 2, (uint16_t)(room ? room : L * 2 + 2)); x86_wr32(c, field + 4, at);
    return at + (room ? room : L * 2 + 2);
}
static void proc_params(qwin *w)
{
    x86cpu *c = &w->cpu;
    const uint32_t pp = 0x00020000u;
    char img[600], dir[600], dll[1400], cl[1100];
    const char *b = strrchr(w->exe_path, '/');
    char *e;
    uint32_t at, i;
    if (!x86_map(c, pp, 0x2000, 1)) return;
    if (w->exe_win[0]) snprintf(img, sizeof(img), "%s", w->exe_win);
    else snprintf(img, sizeof(img), "C:\\%s", b ? b + 1 : w->exe_path);
    snprintf(dir, sizeof(dir), "%s", img);
    e = strrchr(dir, '\\');
    if (e) e[e == dir + 2 ? 1 : 0] = 0;
    snprintf(dll, sizeof(dll), "%s;.;C:\\WINDOWS\\system32;C:\\WINDOWS\\system;C:\\WINDOWS;C:\\WINDOWS\\system32;C:\\WINDOWS", dir);
    for (i = 0; i < sizeof(cl) - 1 && w->cmdline[i]; i++) cl[i] = (char)(w->cmdline[i] < 256 ? w->cmdline[i] : '?');
    cl[i] = 0;
    x86_wr32(c, pp + 0x08, 1u);                               /* normalized */
    pp_str(c, pp + 0x24, pp + 0x290, dir, 0x208);              /* CurrentDirectory.DosPath */
    at = pp_str(c, pp + 0x30, pp + 0x498, dll, 0);             /* DllPath */
    at = pp_str(c, pp + 0x38, at, img, 0);                     /* ImagePathName */
    at = pp_str(c, pp + 0x40, at, cl, 0);                      /* CommandLine */
    at = pp_str(c, pp + 0x70, at, img, 0);                     /* WindowTitle */
    at = pp_str(c, pp + 0x78, at, "WinSta0\\Default", 0);     /* DesktopInfo */
    at = pp_str(c, pp + 0x80, at, "", 0);                      /* ShellInfo */
    x86_wr32(c, pp + 0x00, at - pp); x86_wr32(c, pp + 0x04, at - pp);
    x86_wr32(c, QW_PEB + 0x10, pp);
}

/* PEB->Ldr as on Windows XP: PEB_LDR_DATA with the load, memory and initialisation order lists
   of LDR_DATA_TABLE_ENTRYs (program, ntdll, kernel32, the program's DLLs). Packers and protectors
   find kernel32 there (Mad Tracks' does) instead of through the import table. */
static void ldr_link(x86cpu *c, uint32_t head, uint32_t ent)
{
    uint32_t last = x86_rd32(c, head + 4);
    x86_wr32(c, ent, head); x86_wr32(c, ent + 4, last);
    x86_wr32(c, last, ent); x86_wr32(c, head + 4, ent);
}
static void ldr_data(qwin *w)
{
    x86cpu *c = &w->cpu;
    const uint32_t ld = 0x00022000u;
    uint32_t at = ld + 0x30, str = ld + 0x1000, i;
    struct { uint32_t base, entry, size; char full[300]; int init; } m[40];
    int n = 0, k;
    if (!x86_map(c, ld, 0x2000, 1)) return;
    x86_wr32(c, ld, 0x28); x86_wr32(c, ld + 4, 1);
    for (i = 0; i < 3; i++) { x86_wr32(c, ld + 0x0C + i * 8, ld + 0x0C + i * 8); x86_wr32(c, ld + 0x10 + i * 8, ld + 0x0C + i * 8); }
    {
        uint32_t pe = w->image_base + x86_rd32(c, w->image_base + 0x3C);
        m[n].base = w->image_base; m[n].entry = w->image_base + w->entry; m[n].size = x86_rd32(c, pe + 0x50);
        snprintf(m[n].full, sizeof(m[n].full), "%s", w->exe_win[0] ? w->exe_win : "C:\\program.exe"); m[n++].init = 0;
    }
    {
        static const char *sys[] = { "ntdll", "kernel32" };
        for (k = 0; k < 2; k++) {
            uint32_t h;
            for (h = QW_MODBASE_IMG; h < QW_THUNK_BASE; h += 0x10000u) {
                const char *dn = qw_hle_module_name(w, h);
                if (!dn) break;
                if (!dllcmp(dn, sys[k])) {
                    m[n].base = h; m[n].entry = 0; m[n].size = 0x10000u;
                    snprintf(m[n].full, sizeof(m[n].full), "C:\\WINDOWS\\system32\\%s.dll", sys[k]); m[n++].init = 1;
                    break;
                }
            }
        }
    }
    for (i = 0; i < (uint32_t)w->nmod && n < 40; i++) {
        qmod *q = &w->mod[i];
        if (!q->is_dll || q->unloaded) continue;
        m[n].base = q->base; m[n].entry = q->entry ? q->base + q->entry : 0; m[n].size = q->size;
        snprintf(m[n].full, sizeof(m[n].full), "%s", q->win[0] ? q->win : q->name); m[n++].init = 1;
    }
    for (k = 0; k < n && at + 0x50 <= ld + 0x1000; k++, at += 0x50) {
        const char *bn = strrchr(m[k].full, '\\');
        size_t L = strlen(m[k].full), j, off = bn ? (size_t)(bn + 1 - m[k].full) : 0;
        if (str + (L + 1) * 2 > ld + 0x2000) break;
        for (j = 0; j <= L; j++) x86_wr16(c, str + (uint32_t)j * 2, (uint8_t)m[k].full[j]);
        ldr_link(c, ld + 0x0C, at);
        ldr_link(c, ld + 0x14, at + 8);
        if (m[k].init) ldr_link(c, ld + 0x1C, at + 0x10); else { x86_wr32(c, at + 0x10, 0); x86_wr32(c, at + 0x14, 0); }
        x86_wr32(c, at + 0x18, m[k].base); x86_wr32(c, at + 0x1C, m[k].entry); x86_wr32(c, at + 0x20, m[k].size);
        x86_wr16(c, at + 0x24, (uint16_t)(L * 2)); x86_wr16(c, at + 0x26, (uint16_t)(L * 2 + 2)); x86_wr32(c, at + 0x28, str);
        x86_wr16(c, at + 0x2C, (uint16_t)((L - off) * 2)); x86_wr16(c, at + 0x2E, (uint16_t)((L - off) * 2 + 2)); x86_wr32(c, at + 0x30, str + (uint32_t)off * 2);
        x86_wr32(c, at + 0x34, k ? 0x80004u : 0x4000u); x86_wr16(c, at + 0x38, 0xFFFF);
        x86_wr32(c, at + 0x3C, at + 0x3C); x86_wr32(c, at + 0x40, at + 0x3C);
        str += (uint32_t)(L + 1) * 2;
        str = (str + 3) & ~3u;
    }
    x86_wr32(c, QW_PEB + 0x0C, ld);
}

int qw_run(qwin *w)
{
    x86cpu *c = &w->cpu;
    int f;
    uint32_t exit_thunk = qw_thunk(w, "kernel32.dll", "ExitProcess"), k32;
    for (k32 = QW_MODBASE_IMG; k32 < QW_THUNK_BASE; k32 += 0x10000u) {
        const char *dn = qw_hle_module_name(w, k32);
        if (!dn) break;
        if (!dllcmp(dn, "kernel32")) {
            if (hle_image(c, k32 + QW_K32_STUB)) exit_thunk = k32 + QW_K32_STUB;
            break;
        }
    }
    /* the entry point returns into ExitProcess(eax) */
    c->r[X86_ESP] -= 4;
    x86_wr32(c, c->r[X86_ESP], 0);              /* argument slot for ExitProcess */
    c->r[X86_ESP] -= 4;
    x86_wr32(c, c->r[X86_ESP], exit_thunk);
    w->started = 1;
    proc_params(w);
    ldr_data(w);
    pe_init_dlls(w);                              /* DllMain of DLLs loaded with the program */
    c->eip = w->image_base + w->entry;
    /* SetEnv QRX86_HOST 1 in the board's startup: QRX86 runs on the host CPU. */
    /* QRX OS One 64: the board's x86 service is used unless QRX86_HOST=0. */
#ifdef __m68k64__
    if ((!getenv("QRX86_HOST") || strcmp(getenv("QRX86_HOST"), "0")) && x86_door_enable(c)) {
#else
    if (getenv("QRX86_HOST") && x86_door_enable(c)) {
#endif
        static uint32_t begin[3];
        c->door_alloc = door_alloc_cb;
        begin[0] = 7;                             /* a new process: the door forgets this page directory */
        x86_door_call(c, begin);
        qw_log(w, "x86 runs on the host door");
    }
    f = w->cpu.fault ? w->cpu.fault : x86_run(c, 0xFFFFFFFFu);
    {
        extern int qw_seh_cpu_fault(qwin *w);
        int n = 0;
        while (f && !w->exiting && n++ < 100000 && qw_seh_cpu_fault(w)) f = x86_run(c, 0xFFFFFFFFu);
    }
    if (f && !w->exiting) {
        char d[400];
        x86_describe_fault(c, d, sizeof(d));
        qw_log(w, "program stopped: %s", d);
        if (getenv("QRX_FAULT_DUMP")) {         /* the code where it stopped, as tools/fd.py reads it */
            char name[512];
            FILE *df;
            uint32_t at = c->fault_eip & ~0x7FFu, i, regs[8];
            snprintf(name, sizeof(name), "%s.stop", getenv("QRX_FAULT_DUMP"));
            if ((df = fopen(name, "wb")) != NULL) {
                fwrite(&at, 4, 1, df);
                for (i = 0; i < 0x1000u; i++) fputc(x86_is_mapped(c, at + i) ? x86_rd8(c, at + i) : 0, df);
                regs[0] = c->r[X86_EDI]; regs[1] = c->r[X86_ESI]; regs[2] = c->r[X86_EBX]; regs[3] = c->r[X86_EDX];
                regs[4] = c->r[X86_ECX]; regs[5] = c->r[X86_EAX]; regs[6] = c->r[X86_EBP]; regs[7] = c->fault_eip;
                fwrite(regs, 4, 8, df);
                fclose(df);
            }
        }
        {
            uint32_t sp = w->cpu.r[X86_ESP];
            qw_log(w, "stack: %08x %08x %08x %08x %08x %08x %08x %08x", x86_rd32(&w->cpu, sp), x86_rd32(&w->cpu, sp + 4), x86_rd32(&w->cpu, sp + 8), x86_rd32(&w->cpu, sp + 12),
                   x86_rd32(&w->cpu, sp + 16), x86_rd32(&w->cpu, sp + 20), x86_rd32(&w->cpu, sp + 24), x86_rd32(&w->cpu, sp + 28));
        }
        return 139;
    }
    return (int)w->exit_code;
}
