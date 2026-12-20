/* QRX OS One - qrx-win32: the rest of what Win9x games import.
 * Synchronisation with real waiting, a registry kept in a file next to the game, INI files,
 * file mappings, old-style file calls, multimedia files, waveOut and many small GDI and USER
 * functions. This table is searched first, so it replaces older single-thread versions. */
#include "qrxwin.h"
#include <unistd.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <dirent.h>
#ifdef __AROS__
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dostags.h>
#endif

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define RD16(x) x86_rd16(C, (x))
#define WR16(x, v) x86_wr16(C, (x), (v))
#define RD8(x) x86_rd8(C, (x))
#define WR8(x, v) x86_wr8(C, (x), (v))
#define UNUSED (void)w; (void)a

static void rd_str(qwin *w, uint32_t p, char *out, int max)
{
    int i = 0;
    if (p) for (; i < max - 1; i++) { out[i] = (char)RD8(p + (uint32_t)i); if (!out[i]) break; }
    out[i] = 0;
}
static uint32_t wr_str(qwin *w, uint32_t p, uint32_t max, const char *s)
{
    uint32_t i = 0;
    if (!max) return 0;
    for (; s[i] && i + 1 < max; i++) WR8(p + i, (uint8_t)s[i]);
    WR8(p + i, 0);
    return i;
}
extern const qhle qw_files[];
/* shlwapi path and string helpers (ANSI) */
static int path_root_len(const char *s)
{
    if (s[0] && s[1] == ':') return s[2] == '\\' ? 3 : 2;
    if (s[0] == '\\' && s[1] == '\\') { int i = 2, n = 0; for (; s[i]; i++) if (s[i] == '\\' && ++n == 2) break; return i; }
    return s[0] == '\\' ? 1 : 0;
}
static uint32_t c_PathStripToRootA(qwin *w, uint32_t *a)
{
    char s[1024]; int r; rd_str(w, a[0], s, sizeof(s)); r = path_root_len(s);
    WR8(a[0] + (uint32_t)r, 0); return r > 0;
}
static uint32_t c_PathIsRootA(qwin *w, uint32_t *a)
{
    char s[1024]; int r; rd_str(w, a[0], s, sizeof(s)); r = path_root_len(s);
    return r > 0 && !s[r] && !(r == 2 && s[1] == ':');
}
static uint32_t c_PathSkipRootA(qwin *w, uint32_t *a)
{
    char s[1024]; int r; rd_str(w, a[0], s, sizeof(s)); r = path_root_len(s);
    if (r && s[r] == '\\') r++;
    return r ? a[0] + (uint32_t)r : 0;
}
static uint32_t c_PathIsUNCA(qwin *w, uint32_t *a) { return a[0] && RD8(a[0]) == '\\' && RD8(a[0] + 1) == '\\'; }
static uint32_t c_PathIsFileSpecA(qwin *w, uint32_t *a)
{
    char s[1024]; rd_str(w, a[0], s, sizeof(s)); return !strpbrk(s, "\\:");
}
static uint32_t c_PathGetDriveNumberA(qwin *w, uint32_t *a)
{
    uint8_t c = a[0] ? RD8(a[0]) : 0; (void)w;
    if (c && RD8(a[0] + 1) == ':') { c |= 0x20; if (c >= 'a' && c <= 'z') return (uint32_t)(c - 'a'); }
    return (uint32_t)-1;
}
static uint32_t c_PathAddExtensionA(qwin *w, uint32_t *a)
{
    char s[1024], e[64]; const char *b, *d;
    rd_str(w, a[0], s, sizeof(s)); rd_str(w, a[1], e, sizeof(e));
    b = strrchr(s, '\\'); b = b ? b + 1 : s; d = strrchr(b, '.');
    if (d) return 0;
    if (strlen(s) + strlen(e[0] ? e : ".exe") >= 260) return 0;
    strcat(s, e[0] ? e : ".exe"); wr_str(w, a[0], 260, s); return 1;
}
static int spec_match(const char *n, const char *m)
{
    for (; *m; m++, n++) {
        if (*m == '*') { for (m++; ; n++) { if (spec_match(n, m)) return 1; if (!*n) return 0; } }
        if (!*n) return 0;
        if (*m != '?' && tolower((unsigned char)*m) != tolower((unsigned char)*n)) return 0;
    }
    return !*n;
}
static uint32_t c_PathMatchSpecA(qwin *w, uint32_t *a)
{
    char s[1024], m[1024], *t, *sv = NULL;
    rd_str(w, a[0], s, sizeof(s)); rd_str(w, a[1], m, sizeof(m));
    for (t = strtok_r(m, ";", &sv); t; t = strtok_r(NULL, ";", &sv)) { while (*t == ' ') t++; if (spec_match(s, t)) return 1; }
    return 0;
}
static uint32_t shl_strstr(qwin *w, uint32_t *a, int nocase)
{
    char s[4096], f[1024]; size_t i, ls, lf;
    rd_str(w, a[0], s, sizeof(s)); rd_str(w, a[1], f, sizeof(f)); ls = strlen(s); lf = strlen(f);
    if (!lf || lf > ls) return 0;
    for (i = 0; i + lf <= ls; i++) if (!(nocase ? strncasecmp(s + i, f, lf) : strncmp(s + i, f, lf))) return a[0] + (uint32_t)i;
    return 0;
}
static uint32_t c_StrStrA(qwin *w, uint32_t *a) { return shl_strstr(w, a, 0); }
static uint32_t c_StrStrIA(qwin *w, uint32_t *a) { return shl_strstr(w, a, 1); }
static uint32_t c_StrChrA(qwin *w, uint32_t *a)
{
    uint32_t p = a[0]; uint8_t c;
    for (; p && (c = RD8(p)); p++) if (c == (uint8_t)a[1]) return p;
    return 0;
}
static uint32_t c_StrRChrA(qwin *w, uint32_t *a)
{
    uint32_t p = a[0], r = 0; uint8_t c;
    for (; p && (!a[1] || p < a[1]) && (c = RD8(p)); p++) if (c == (uint8_t)a[2]) r = p;
    return r;
}
static uint32_t c_StrToIntA(qwin *w, uint32_t *a) { char s[64]; rd_str(w, a[0], s, sizeof(s)); return (uint32_t)atoi(s); }
static uint32_t shl_cmpn(qwin *w, uint32_t *a, int nocase)
{
    char s[1024], t[1024]; int r, n = (int)a[2];
    rd_str(w, a[0], s, sizeof(s)); rd_str(w, a[1], t, sizeof(t));
    if (n < 0) n = 0;
    r = nocase ? strncasecmp(s, t, (size_t)n) : strncmp(s, t, (size_t)n);
    return (uint32_t)(r < 0 ? -1 : r > 0);
}
static uint32_t c_StrCmpNA(qwin *w, uint32_t *a) { return shl_cmpn(w, a, 0); }
static uint32_t c_StrCmpNIA(qwin *w, uint32_t *a) { return shl_cmpn(w, a, 1); }
/* PathCanonicalize: drop "." parts and resolve ".." parts (never above the root) */
static void path_canon(char *s)
{
    char out[1024]; int o = 0, root = 0, i = 0;
    if (s[0] && s[1] == ':') { out[o++] = s[0]; out[o++] = ':'; i = 2; }
    if (s[i] == '\\') { out[o++] = '\\'; i++; }
    root = o;
    while (s[i] && o < 1000) {
        int j = i, len;
        while (s[j] && s[j] != '\\') j++;
        len = j - i;
        if (len == 1 && s[i] == '.') { }
        else if (len == 2 && s[i] == '.' && s[i + 1] == '.') {
            if (o > root) { o--; while (o > root && out[o - 1] != '\\') o--; }
        } else if (len > 0) {
            if (o + len >= 1000) break;
            memcpy(out + o, s + i, (size_t)len); o += len;
            if (s[j] == '\\') out[o++] = '\\';
        }
        i = s[j] ? j + 1 : j;
    }
    if (o > root + 0 && o > 1 && out[o - 1] == '\\' && !(o == 3 && out[1] == ':') && s[0] && s[strlen(s) - 1] != '\\') o--;
    if (!o) out[o++] = '\\';
    out[o] = 0; strcpy(s, out);
}
static uint32_t c_PathCanonicalizeA(qwin *w, uint32_t *a)
{
    char s[1024]; rd_str(w, a[1], s, sizeof(s)); path_canon(s); wr_str(w, a[0], 260, s); return 1;
}
static uint32_t c_PathCanonicalizeW(qwin *w, uint32_t *a)
{
    char s[1024]; uint32_t i = 0;
    for (; i < 1023; i++) { uint16_t c = RD16(a[1] + i * 2); if (!c) break; s[i] = c < 256 ? (char)c : '?'; }
    s[i] = 0; path_canon(s);
    for (i = 0; s[i] && i < 259; i++) WR16(a[0] + i * 2, (uint8_t)s[i]);
    WR16(a[0] + i * 2, 0); return 1;
}
static uint32_t call_api(qwin *w, const char *dll, const char *name, uint32_t *a)
{
    const qhle *e = NULL;
    if (!strcmp(dll, "files-next")) {            /* the version this table wraps */
        for (e = qw_files; e->name; e++) if (!strcmp(e->name, name)) break;
        if (!e->name) e = NULL;
    } else e = qw_find_hle(dll, name);
    return e ? e->fn(w, a) : 0;
}
FN(c_ok0) { UNUSED; return 0; }
FN(c_ok1) { UNUSED; return 1; }
/* wglGetProcAddress: the extension functions the host's OpenGL has (framebuffer objects for
   Allegro 5), as callable thunks; NULL for the rest, as a driver without the extension answers. */
FN(c_wglGetProcAddress)
{
    char n[96];
    if (!a[0] || a[0] < 0x10000u) return 0;
    qw_rd_str(w, a[0], n, sizeof(n));
    if (!qw_host_gpu(w) || !qw_host_has(w, n)) return 0;
    if (w->verbose) qw_log(w, "wglGetProcAddress(%s): host function", n);
    return qw_thunk(w, "opengl32", n);
}
FN(c_DisableThreadLibraryCalls) { qmod *m = pe_find_module(w, a[0]); if (m) m->no_thread_calls = 1; return 1; }
/* GetAdaptersInfo, GetAdaptersAddresses: ERROR_NO_DATA, no network adapters to list */
FN(c_no_data) { UNUSED; return 232; }
/* OleCreate: no embeddable objects (GameHouse's wrapper asks for a web browser): REGDB_E_CLASSNOTREG */
FN(c_OleCreate) { UNUSED; if (a[6]) x86_wr32(C, a[6], 0); return 0x80040154u; }
FN(c_bad_device) { UNUSED; return 2; }                         /* MMSYSERR_BADDEVICEID */
/* CompareFileTime(a, b): -1, 0 or 1 */
FN(c_CompareFileTime) {
    uint64_t x = (uint64_t)RD32(a[0]) | (uint64_t)RD32(a[0] + 4) << 32, y = (uint64_t)RD32(a[1]) | (uint64_t)RD32(a[1] + 4) << 32;
    return x < y ? 0xFFFFFFFFu : x > y;
}
/* Toolhelp: a snapshot that lists no other processes (programs look for a running copy) */
FN(c_CreateToolhelp32Snapshot) { UNUSED; return 0x00C0FFEEu; }
FN(c_Process32First) { UNUSED; w->last_error = 18; return 0; }   /* ERROR_NO_MORE_FILES */
/* AddFontMemResourceEx: the font stays private to the program; text is drawn with the built-in face, so
   report one font loaded and hand back a non-zero handle */
FN(c_AddFontMemResourceEx) { UNUSED; if (a[3]) x86_wr32(C, a[3], 1); return a[0] ? 0x0F0A0001u : 0; }
FN(c_GdiBatchLimit) { UNUSED; return 20; }                    /* GDI draws at once: the previous (default) limit */
/* The NT security calls, as Windows 95 has them: they fail with ERROR_CALL_NOT_IMPLEMENTED, and
   setup programs take that as "no NT, no rights to check". */
FN(c_nosec) { (void)a; w->last_error = 120; return 0; }
/* AccessCheck(sd, token, desired, mapping, privset, &privlen, &granted, &status): the token
   functions answer as for an administrator, so the classic "am I admin" check (an ACL that
   grants the Administrators group) must pass too; To the Moon's installer stopped there. */
FN(c_AccessCheck) { (void)w; if (a[6]) WR32(a[6], a[2]); if (a[7]) WR32(a[7], 1); return 1; }
FN(c_arg0) { (void)w; return a[0]; }
/* What the emulated CPU has, as its CPUID says: with SIMD (the default) MMX, SSE, SSE2, SSE3,
   CMPXCHG8B, RDTSC; QRX86_CPU=i686 only the last two. 3DMark2001 asks for MMX this way. */
FN(c_IsProcessorFeaturePresent) {
    int simd = w->cpu.cpu_level == 0;
    switch (a[0]) {
    case 2: case 8: return 1;                                  /* COMPARE_EXCHANGE_DOUBLE, RDTSC */
    case 3: case 6: case 10: case 13: return simd ? 1u : 0u;   /* MMX, XMMI (SSE), XMMI64 (SSE2), SSE3 */
    default: return 0;                                         /* FP errata/emulation, 3DNow!, PAE, NX ... */
    }
}
FN(c_invalid) { (void)a; w->last_error = 120; return 0xFFFFFFFFu; }   /* INVALID_HANDLE_VALUE, not supported */
FN(c_cm_nodev) { UNUSED; return 0x0Du; }                               /* CR_NO_SUCH_DEVNODE */
/* EnumPorts (name, level, buffer, size, needed, returned): no printer ports, and nothing needed.
   The InstallShield 5 engine imports it from WINSPOOL.DRV. */
FN(c_EnumPortsA) { (void)w; if (a[4]) WR32(a[4], 0); if (a[5]) WR32(a[5], 0); return 1; }
FN(c_EnumPrintersA) { (void)w; if (a[5]) WR32(a[5], 0); if (a[6]) WR32(a[6], 0); return 1; }   /* (flags, name, level, buf, size, needed, returned) */
/* GetDiskFreeSpaceEx (dir, avail, total, free): 64-bit byte counts, 1.5 of 2 GB free */
FN(c_GetDiskFreeSpaceExA) {
    UNUSED;
    if (a[1]) { WR32(a[1], 0x60000000u); WR32(a[1] + 4, 0); }
    if (a[2]) { WR32(a[2], 0x80000000u); WR32(a[2] + 4, 0); }
    if (a[3]) { WR32(a[3], 0x60000000u); WR32(a[3] + 4, 0); }
    return 1;
}
FN(c_fail_mm) { UNUSED; return 2u; /* MMSYSERR_BADDEVICEID */ }

/* ================================================================ synchronisation */
#define MAXSYNC 1024
#define SYNC_BASE 0x7E310000u                   /* above the child-process handles (0x7E300000..) */
enum { S_FREE, S_EVENT, S_MUTEX, S_SEM, S_TIMER };
/* a timer is an event that becomes signalled when due (monotonic ms), again every period ms */
typedef struct { int type, manual; int32_t count, max; uint32_t owner; int rec; char name[64]; uint64_t due, period; int refs; } qsync;   /* refs: handles to it (DuplicateHandle, Open*) */
static qsync g_s[MAXSYNC];
uint32_t qw_sync_cur_tid;                       /* qrx-win64: the calling thread of the x64 bridge (0: qrx-win32's own threads) */
static uint32_t me_id(void) { extern uint32_t qw_thread_current_id(void); return qw_sync_cur_tid ? qw_sync_cur_tid : qw_thread_current_id(); }
uint64_t (*qw_clock_ms_hook)(void);              /* qrx-win64: the program's clock (time scale) for timers */
static uint64_t mono_ms(void) { struct timeval tv; if (qw_clock_ms_hook) return qw_clock_ms_hook(); gettimeofday(&tv, NULL); return (uint64_t)tv.tv_sec * 1000u + (uint64_t)(tv.tv_usec / 1000); }

static uint32_t sync_new(qwin *w, int type, int32_t count, int32_t max, int manual, uint32_t nameptr)
{
    int i;
    char name[64];
    rd_str(w, nameptr, name, sizeof(name));
    if (name[0]) {
        for (i = 0; i < MAXSYNC; i++) if (g_s[i].type == type && !strcmp(g_s[i].name, name)) {
            w->last_error = 183;                 /* ERROR_ALREADY_EXISTS */
            g_s[i].refs++;
            return SYNC_BASE + (uint32_t)i * 4u;
        }
    }
    w->last_error = 0;
    for (i = 0; i < MAXSYNC; i++) if (g_s[i].type == S_FREE) {
        memset(&g_s[i], 0, sizeof(g_s[i]));
        g_s[i].type = type; g_s[i].count = count; g_s[i].max = max; g_s[i].manual = manual; g_s[i].refs = 1;
        snprintf(g_s[i].name, sizeof(g_s[i].name), "%s", name);
        return SYNC_BASE + (uint32_t)i * 4u;
    }
    return 0;
}
/* the W forms: the name as ANSI in guest memory for sync_new */
static uint32_t sync_new_w(qwin *w, int type, int32_t count, int32_t max, int manual, uint32_t wname)
{
    uint32_t r, tmp = 0;
    if (wname) {
        wchar16 t[64]; char n[64]; uint32_t i;
        qw_rd_wstr(w, wname, t, 64); w2a(n, t, 64);
        tmp = qw_alloc(w, (uint32_t)strlen(n) + 1);
        for (i = 0; i <= strlen(n); i++) x86_wr8(C, tmp + i, (uint8_t)n[i]);
    }
    r = sync_new(w, type, count, max, manual, tmp);
    if (tmp) qw_free(w, tmp);
    return r;
}
static qsync *sync_of(uint32_t h)
{
    uint32_t i = (h - SYNC_BASE) / 4u;
    return h >= SYNC_BASE && i < MAXSYNC && g_s[i].type != S_FREE ? &g_s[i] : NULL;
}
FN(c_CreateEventA) { return sync_new(w, S_EVENT, a[2] ? 1 : 0, 1, a[1] != 0, a[3]); }
FN(c_CreateMutexA) {
    uint32_t h = sync_new(w, S_MUTEX, 1, 1, 0, a[2]);
    qsync *s = sync_of(h);
    if (s && a[1] && !s->owner) { s->owner = qw_thread_current_id(); s->rec = 1; s->count = 0; }
    return h;
}
FN(c_CreateSemaphoreA) { return sync_new(w, S_SEM, (int32_t)a[1], (int32_t)a[2], 0, a[3]); }
FN(c_CreateEventW) { return sync_new_w(w, S_EVENT, a[2] ? 1 : 0, 1, a[1] != 0, a[3]); }
FN(c_CreateEventExW) { return sync_new_w(w, S_EVENT, (a[2] & 2) ? 1 : 0, 1, (a[2] & 1) != 0, a[1]); }   /* (sa, name, flags: MANUAL_RESET 1, INITIAL_SET 2, access) */
FN(c_CreateMutexW) {
    uint32_t h = sync_new_w(w, S_MUTEX, 1, 1, 0, a[2]);
    qsync *s = sync_of(h);
    if (s && a[1] && !s->owner) { s->owner = me_id(); s->rec = 1; s->count = 0; }
    return h;
}
FN(c_CreateMutexExW) { uint32_t b[3] = { a[0], a[2] & 1, a[1] }; return c_CreateMutexW(w, b); }   /* (sa, name, flags: INITIAL_OWNER 1, access) */
FN(c_CreateSemaphoreW) { return sync_new_w(w, S_SEM, (int32_t)a[1], (int32_t)a[2], 0, a[3]); }
FN(c_CreateSemaphoreExW) { return sync_new_w(w, S_SEM, (int32_t)a[1], (int32_t)a[2], 0, a[3]); }
/* OpenEventW/OpenMutexW/OpenSemaphoreW(access, inherit, name): an object of that name */
static uint32_t sync_open_w(qwin *w, uint32_t wname, int type)
{
    wchar16 t[64]; char n[64]; int i;
    qw_rd_wstr(w, wname, t, 64); w2a(n, t, 64);
    for (i = 0; i < MAXSYNC; i++) if (g_s[i].type == type && n[0] && !strcmp(g_s[i].name, n)) { g_s[i].refs++; return SYNC_BASE + (uint32_t)i * 4u; }
    w->last_error = 2;
    return 0;
}
FN(c_OpenEventW) { return sync_open_w(w, a[2], S_EVENT); }
FN(c_OpenMutexW) { return sync_open_w(w, a[2], S_MUTEX); }
FN(c_OpenSemaphoreW) { return sync_open_w(w, a[2], S_SEM); }
/* waitable timers: CreateWaitableTimerW(sa, manual, name), ...ExW(sa, name, flags: MANUAL_RESET 1, access) */
FN(c_CreateWaitableTimerW) { return sync_new_w(w, S_TIMER, 0, 1, a[1] != 0, a[2]); }
FN(c_CreateWaitableTimerExW) { return sync_new_w(w, S_TIMER, 0, 1, (a[2] & 1) != 0, a[1]); }
/* SetWaitableTimer(h, LARGE_INTEGER *due, period, routine, arg, resume): due < 0 relative in 100 ns, else a FILETIME */
FN(c_SetWaitableTimer) {
    qsync *s = sync_of(a[0]);
    int64_t due;
    uint64_t ms;
    if (!s || s->type != S_TIMER) { w->last_error = 6; return 0; }
    due = (int64_t)((uint64_t)RD32(a[1]) | (uint64_t)RD32(a[1] + 4) << 32);
    if (due < 0) ms = (uint64_t)(-due) / 10000u;
    else {
        struct timeval tv; uint64_t now;
        gettimeofday(&tv, NULL);
        now = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10u;
        ms = (uint64_t)due > now ? ((uint64_t)due - now) / 10000u : 0;
    }
    s->count = 0; s->due = mono_ms() + ms + (ms == 0); s->period = a[2];
    return 1;
}
FN(c_CancelWaitableTimer) { qsync *s = sync_of(a[0]); UNUSED; if (!s || s->type != S_TIMER) return 0; s->due = 0; return 1; }
static void timer_due(qsync *s)
{
    if (s->type != S_TIMER || !s->due || mono_ms() < s->due) return;
    s->count = 1;
    s->due = s->period ? mono_ms() + s->period : 0;
}
FN(c_SetEvent) { qsync *s = sync_of(a[0]); UNUSED; if (!s) return 0; s->count = 1; return 1; }
FN(c_ResetEvent) { qsync *s = sync_of(a[0]); UNUSED; if (!s) return 0; s->count = 0; return 1; }
FN(c_PulseEvent) {
    /* Lets every thread already waiting see it once, then clears it. */
    qsync *s = sync_of(a[0]);
    if (!s) return 0;
    s->count = 1;
    qw_thread_yield(w);
    s->count = 0;
    return 1;
}
FN(c_ReleaseMutex) {
    qsync *s = sync_of(a[0]);
    UNUSED;
    if (!s || s->type != S_MUTEX || s->owner != me_id()) return 0;
    if (--s->rec <= 0) { s->rec = 0; s->owner = 0; s->count = 1; }
    return 1;
}
FN(c_ReleaseSemaphore) {
    qsync *s = sync_of(a[0]);
    if (!s || s->type != S_SEM) return 0;
    if (a[2]) WR32(a[2], (uint32_t)s->count);
    if (s->count + (int32_t)a[1] > s->max) return 0;
    s->count += (int32_t)a[1];
    return 1;
}
/* 1 if signalled, and takes it when take is set. Unknown handles count as signalled. */
static int sig_try(qwin *w, uint32_t h, int take)
{
    int t = qw_thread_handle_index(h);
    qsync *s;
    if (t >= 0) return qw_thread_finished(t);
    t = qw_proc_signalled(w, h);
    if (t >= 0) return t;
    s = sync_of(h);
    if (!s) return 1;
    { extern int qw_di_event_pending(qwin *w, uint32_t h); if (s->type == S_EVENT && qw_di_event_pending(w, h)) return 1; }
    { extern int qw_ds_notify_pending(qwin *w, uint32_t h); if (s->type == S_EVENT && qw_ds_notify_pending(w, h)) return 1; }
    timer_due(s);
    if (s->type == S_MUTEX) {
        uint32_t me = me_id();
        if (s->owner && s->owner != me) return 0;
        if (take) { s->owner = me; s->rec++; s->count = 0; }
        return 1;
    }
    if (s->count <= 0) return 0;
    if (take && !((s->type == S_EVENT || s->type == S_TIMER) && s->manual)) s->count--;
    return 1;
}
/* MsgWaitForMultipleObjects (extra.c): the same test as the other waits. */
int qw_wait_try(qwin *w, uint32_t h, int take) { return sig_try(w, h, take); }
/* qrx-win64: is h signalled for thread tid (taken when consume)? 1 yes, 0 no, -1 not an object of these */
int qw_sync_poll(qwin *w, uint32_t h, uint32_t tid, int consume)
{
    uint32_t keep = qw_sync_cur_tid;
    int r;
    if (!sync_of(h) && qw_proc_signalled(w, h) < 0) return -1;
    qw_sync_cur_tid = tid;
    r = sig_try(w, h, consume);
    qw_sync_cur_tid = keep;
    return r;
}
static uint32_t wait_many_inner(qwin *w, uint32_t n, uint32_t *hs, int all, uint32_t ms, int alertable);
static int apc_pending(qwin *w);
static int run_apcs(qwin *w);
/* QRX_WAIT_LOG=1: every wait as it starts; =2: the waits that took time, with the time */
static uint32_t wait_many_al(qwin *w, uint32_t n, uint32_t *hs, int all, uint32_t ms, int alertable)
{
    static int wlog = -1;
    uint64_t t0;
    uint32_t r;
    if (wlog < 0) { const char *e = getenv("QRX_WAIT_LOG"); wlog = e ? (atoi(e) == 2 ? 2 : 1) : 0; }
    if (wlog == 1) {
        qsync *s = sync_of(hs[0]);
        qw_log(w, "wait tid %u n %u h0 %08x type %d count %d owner %u ms %u", me_id(), n, hs[0],
               s ? s->type : -1, s ? (int)s->count : 0, s ? s->owner : 0, ms);
    }
    if (wlog != 2) return wait_many_inner(w, n, hs, all, ms, alertable);
    t0 = w->be->now(w);
    r = wait_many_inner(w, n, hs, all, ms, alertable);
    if (w->be->now(w) - t0 >= 5) qw_log(w, "waited tid %u h0 %08x ms %u: %u ms -> %x", me_id(), hs[0], ms, (unsigned)(w->be->now(w) - t0), r);
    return r;
}
static uint32_t wait_many(qwin *w, uint32_t n, uint32_t *hs, int all, uint32_t ms) { return wait_many_al(w, n, hs, all, ms, 0); }
/* alertable: the APCs queued for the thread end the wait (WAIT_IO_COMPLETION) */
static uint32_t wait_many_inner(qwin *w, uint32_t n, uint32_t *hs, int all, uint32_t ms, int alertable)
{
    uint64_t end = ms == 0xFFFFFFFFu ? 0 : w->be->now(w) + ms;
    uint32_t i;
    for (;;) {
        if (all) {
            for (i = 0; i < n; i++) if (!sig_try(w, hs[i], 0)) break;
            if (i == n) { for (i = 0; i < n; i++) sig_try(w, hs[i], 1); return 0; }
        } else {
            for (i = 0; i < n; i++) if (sig_try(w, hs[i], 1)) return i;
        }
        if (w->exiting) return 0;
        if (alertable && apc_pending(w)) { run_apcs(w); return 0xC0; }   /* WAIT_IO_COMPLETION */
        if (ms == 0xFFFFFFFFu) qw_thread_block(w, 2);
        else {
            uint64_t now = w->be->now(w);
            if (now >= end) return 0x102;      /* WAIT_TIMEOUT */
            qw_thread_block(w, (uint32_t)(end - now));
        }
    }
}
/* LoadModule: only DISPDIB.DLL "loads" (the 16-bit DisplayDib whose window class user.c provides;
   Monster Truck Madness and Hellbender show their races through it). Others: file not found. */
FN(c_LoadModule) {
    char n[260];
    size_t L;
    rd_str(w, a[0], n, sizeof(n));
    L = strlen(n);
    if (L >= 11 && !strcasecmp(n + L - 11, "dispdib.dll")) { extern void qw_vga_enable(qwin *w); qw_vga_enable(w); return 33; }
    qw_log(w, "LoadModule(%s): not supported", n);
    return 2;
}
FN(c_WaitForSingleObject) { uint32_t h = a[0]; return wait_many(w, 1, &h, 0, a[1]); }
FN(c_WaitForMultipleObjects) {
    uint32_t h[64], n = a[0] < 64 ? a[0] : 64, i;
    for (i = 0; i < n; i++) h[i] = RD32(a[1] + i * 4);
    return wait_many(w, n, h, a[2] != 0, a[3]);
}
static int map_close(uint32_t h);
FN(c_CloseHandle) {
    qsync *s = sync_of(a[0]);
    if (s) { if (--s->refs <= 0) s->type = S_FREE; return 1; }
    if (qw_thread_handle_index(a[0]) >= 0) { extern void qw_thread_handle_closed(int idx); qw_thread_handle_closed(qw_thread_handle_index(a[0])); return 1; }
    if (qw_proc_close(a[0])) return 1;
    if (map_close(a[0])) return 1;
    return qw_file_close(w, a[0]);
}
/* ------------------------------------------------------------------ child processes
 * A child is another qrx-win32 task with its own x86 memory and window. What it must know
 * goes through a file in T:, because quotes in a command line do not survive the shell; it
 * reports its exit code in a second file, the file name plus ".x". */
#define QP_MAX 32
#define QP_BASE 0x7E300000u
#define QP_THREADS 0x100u
typedef struct qproc { int used, started, done, open; uint32_t code; char file[64]; uint64_t next_poll; } qproc;
static qproc g_p[QP_MAX];
static qproc *proc_of(uint32_t h)
{
    uint32_t i = h - QP_BASE;
    if (i >= QP_THREADS) i -= QP_THREADS;
    return i < QP_MAX && g_p[i].used ? &g_p[i] : NULL;
}
static void proc_poll(qwin *w, qproc *p)
{
    uint64_t now;
    FILE *f;
    if (p->done || !p->started) return;
    now = w->be->now(w);
    if (now < p->next_poll) return;
    p->next_poll = now + 20;
    {
        char x[80];
        snprintf(x, sizeof(x), "%s.x", p->file);
        f = fopen(x, "r");
    }
    if (f) {
        unsigned code;
        if (fscanf(f, "%u\n", &code) == 1) { p->code = code; p->done = 1; }
        fclose(f);
    }
}
/* A thread of a child process, from DuplicateHandle(child, its thread handle): it has ended when
   the child wrote "<file>.x.t<index>" (qrx_win32_main.c, qw_thread_report_exit). */
#define QR_MAX 32
#define QR_BASE 0x7E3C0000u
typedef struct qrthread { int used, done; uint32_t code; char file[80]; uint64_t next_poll; } qrthread;
static qrthread g_rt[QR_MAX];
static qrthread *rthread_of(uint32_t h) { uint32_t i = h - QR_BASE; return i < QR_MAX && g_rt[i].used ? &g_rt[i] : NULL; }
static int rthread_poll(qwin *w, qrthread *r)
{
    FILE *f;
    uint64_t now = w->be->now(w);
    if (r->done || now < r->next_poll) return r->done;
    r->next_poll = now + 10;
    if ((f = fopen(r->file, "r"))) {
        unsigned code;
        if (fscanf(f, "%u", &code) == 1) { r->code = code; r->done = 1; }
        fclose(f);
    }
    return r->done;
}
int qw_rthread_exit_code(qwin *w, uint32_t h, uint32_t *code)
{
    qrthread *r = rthread_of(h);
    if (!r) return 0;
    *code = rthread_poll(w, r) ? r->code : 259u;    /* STILL_ACTIVE */
    return 1;
}
static uint32_t rthread_new(qproc *p, uint32_t th)
{
    int i;
    for (i = 0; i < QR_MAX; i++) if (!g_rt[i].used) {
        memset(&g_rt[i], 0, sizeof(g_rt[i]));
        g_rt[i].used = 1;
        snprintf(g_rt[i].file, sizeof(g_rt[i].file), "%s.x.t%u", p->file, th - 0x7E200000u);
        return QR_BASE + (uint32_t)i;
    }
    return 0;
}
int qw_proc_signalled(qwin *w, uint32_t h)
{
    qproc *p = proc_of(h);
    { qrthread *r = rthread_of(h); if (r) return rthread_poll(w, r); }
    if (!p) return -1;
    proc_poll(w, p);
    return p->done;
}
int qw_proc_close(uint32_t h)
{
    qproc *p = proc_of(h);
    { qrthread *r = rthread_of(h); if (r) { if (r->done) remove(r->file); r->used = 0; return 1; } }
    if (!p) return 0;
    if (--p->open <= 0) {
        if (p->done) { char x[80]; snprintf(x, sizeof(x), "%s.x", p->file); remove(x); }
        p->used = 0;
    }
    return 1;
}
/* x86-64 (PE32+) programs run in qrx-win64, the others in qrx-win32 */
static int child_is_x64(const char *file)
{
    char host[1200];
    uint8_t b[64], pe[6];
    FILE *f = fopen(file, "r"), *e;
    int x64 = 0;
    if (!f) return 0;
    if (!fgets(host, sizeof(host), f)) { fclose(f); return 0; }
    fclose(f);
    host[strcspn(host, "\r\n")] = 0;
    if (!(e = fopen(host, "rb"))) return 0;
    if (fread(b, 1, 64, e) == 64 && b[0] == 'M' && b[1] == 'Z') {
        long off = (long)b[60] | (long)b[61] << 8 | (long)b[62] << 16 | (long)b[63] << 24;
        if (off > 0 && !fseek(e, off, SEEK_SET) && fread(pe, 1, 6, e) == 6 && !memcmp(pe, "PE\0\0", 4) && pe[4] == 0x64 && pe[5] == 0x86) x64 = 1;
    }
    fclose(e);
    return x64;
}
static int proc_start(qwin *w, qproc *p)
{
#ifdef __AROS__
    char cmd[120];
    BPTR in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE), out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    LONG r;
    (void)w;
    snprintf(cmd, sizeof(cmd), "C:%s -P \"%s\"", child_is_x64(p->file) ? "qrx-win64" : "qrx-win32", p->file);
    r = SystemTags((CONST_STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE, TAG_END);
    if (r == -1) { Close(in); Close(out); return 0; }
    p->started = 1;
    return 1;
#elif defined(__linux__)
    /* a host build: the sibling binary next to this one, as its own process */
    char self[1024], bin[1100];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    pid_t pid;
    (void)w;
    if (n <= 0) return 0;
    self[n] = 0;
    /* the same flavour as this one: qrx-win32-hg starts qrx-win32-hg (Direct3D linked in) */
    {
        char *base = strrchr(self, '/'), suf[64] = "";
        if (base) { *base++ = 0; if (!strncmp(base, "qrx-win", 7) && strlen(base) > 9) snprintf(suf, sizeof(suf), "%s", base + 9); }
        snprintf(bin, sizeof(bin), "%s/%s%s", self, child_is_x64(p->file) ? "qrx-win64" : "qrx-win32", suf);
        if (suf[0] && access(bin, X_OK)) snprintf(bin, sizeof(bin), "%s/%s", self, child_is_x64(p->file) ? "qrx-win64" : "qrx-win32");
    }
    if ((pid = fork()) < 0) return 0;
    if (!pid) { execl(bin, bin, "-P", p->file, (char *)NULL); _exit(127); }
    p->started = 1;
    return 1;
#else
    (void)w; (void)p;
    return 0;
#endif
}
int qw_proc_resume(qwin *w, uint32_t h)
{
    qproc *p = proc_of(h);
    if (!p) return 0;
    if (!p->started && !proc_start(w, p)) { p->done = 1; p->code = 1; }
    return 1;
}
/* 0 no such file, 1 a 32-bit Windows program, 2 anything else */
static int exe_kind(const char *host)
{
    uint8_t b[64], pe[4];
    FILE *f = fopen(host, "rb");
    int k = 2;
    if (!f) return 0;
    if (fread(b, 1, 64, f) == 64 && b[0] == 'M' && b[1] == 'Z') {
        long off = (long)b[60] | (long)b[61] << 8 | (long)b[62] << 16 | (long)b[63] << 24;
        if (off > 0 && !fseek(f, off, SEEK_SET) && fread(pe, 1, 4, f) == 4 && !memcmp(pe, "PE\0\0", 4)) k = 1;
    }
    fclose(f);
    return k;
}
static int try_exe(qwin *w, const char *dir, const char *name, char *host, size_t hmax, char *win, size_t wmax)
{
    const char *base = strrchr(name, '\\');
    int ext = strchr(base ? base : name, '.') != NULL, round;
    size_t L = strlen(dir);
    for (round = ext ? 1 : 0; round < 2; round++) {
        int k;
        if (L) snprintf(win, wmax, "%s%s%s%s", dir, dir[L - 1] == '\\' ? "" : "\\", name, round ? "" : ".exe");
        else snprintf(win, wmax, "%s%s", name, round ? "" : ".exe");
        qw_fs_map(w, win, host, hmax);
        k = exe_kind(host);
        if (k == 2) {                            /* a 16-bit starter for a 32-bit program? */
            extern int qw_ne_redirect(qwin *w, const char *path, char *out, size_t max);
            char alt[1200];
            if (qw_ne_redirect(w, host, alt, sizeof(alt))) {
                const char *ab = strrchr(alt, '/') ? strrchr(alt, '/') + 1 : alt;
                char *wb = strrchr(win, '\\');
                snprintf(host, hmax, "%s", alt);
                if (wb && (size_t)(wb + 1 - win) + strlen(ab) < wmax) strcpy(wb + 1, ab);
                k = 1;
            }
        }
        if (k) return k;
    }
    return 0;
}
static int find_exe(qwin *w, const char *name, char *host, size_t hmax, char *win, size_t wmax)
{
    int k;
    char dir[600];
    uint32_t n;
    if (strchr(name, ':') || name[0] == '\\' || name[0] == '/') {
        if ((k = try_exe(w, "", name, host, hmax, win, wmax))) return k;
        /* C:\WINDOWS\SYSTEM32\msiexec.exe and the like: the ReactOS program, below */
        if (strncasecmp(name, "C:\\WINDOWS\\SYSTEM32\\", 20) && strncasecmp(name, "C:\\WINDOWS\\SYSTEM\\", 18)) return 0;
        name = strrchr(name, '\\') + 1;
    } else {
        qw_fs_cwd_win(w, dir, sizeof(dir));
        if ((k = try_exe(w, dir, name, host, hmax, win, wmax))) return k;
        if (w->exe_win[0]) {
            snprintf(dir, sizeof(dir), "%s", w->exe_win);
            n = (uint32_t)(strrchr(dir, '\\') ? strrchr(dir, '\\') - dir : 0);
            dir[n] = 0;
        } else snprintf(dir, sizeof(dir), "C:\\");
        if ((k = try_exe(w, dir, name, host, hmax, win, wmax))) return k;
        if ((k = try_exe(w, "C:\\WINDOWS\\SYSTEM", name, host, hmax, win, wmax))) return k;
        if ((k = try_exe(w, "C:\\WINDOWS", name, host, hmax, win, wmax))) return k;
    }
    {   /* last, the ReactOS programs QRX runs as they are (msiexec.exe for .msi packages) */
        const char *ros = getenv("QRX_REACTOS_DIR");
        const char *b = strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name;
        int ext = strchr(b, '.') != NULL;
#ifdef __AROS__
        if (!ros) ros = "SYS:WINDOWS/ReactOS";
#endif
        if (!ros || !*ros || strchr(name, '\\')) return 0;
        snprintf(host, hmax, "%s/%s%s", ros, b, ext ? "" : ".exe");
#ifdef __AROS__
        if (ros[strlen(ros) - 1] == ':') snprintf(host, hmax, "%s%s%s", ros, b, ext ? "" : ".exe");
#endif
        if (exe_kind(host) != 1) return 0;
        snprintf(win, wmax, "C:\\WINDOWS\\SYSTEM32\\%s%s", b, ext ? "" : ".exe");
        return 1;
    }
}
/* The program a command line names: an unquoted one may contain spaces, as on Windows. */
static int find_cmd(qwin *w, const char *cmd, char *host, size_t hmax, char *win, size_t wmax)
{
    char name[600];
    size_t i = 0;
    int k;
    while (*cmd == ' ') cmd++;
    if (*cmd == '"') {
        for (cmd++; cmd[i] && cmd[i] != '"' && i + 1 < sizeof(name); i++) name[i] = cmd[i];
        name[i] = 0;
        return find_exe(w, name, host, hmax, win, wmax);
    }
    for (;; i++) {
        if (i + 1 >= sizeof(name)) return 0;
        if (!cmd[i] || cmd[i] == ' ') {
            name[i] = 0;
            if (i && (k = find_exe(w, name, host, hmax, win, wmax))) return k;
            if (!cmd[i]) return 0;
        }
        name[i] = cmd[i];
    }
}
/* Returns the slot, or -1 with last_error set. */
static int proc_create(qwin *w, const char *app, const char *cmd, const char *cwd, int suspended, int report)
{
    char host[1200], win[600], root[1024], cur[512], rel[1024], line[1100];
    static int seq;
    int i, kind;
    qproc *p;
    FILE *f;
    kind = app && app[0] ? find_exe(w, app, host, sizeof(host), win, sizeof(win)) : cmd ? find_cmd(w, cmd, host, sizeof(host), win, sizeof(win)) : 0;
    if (kind != 1) {
        qw_log(w, "CreateProcess(%s, %s): %s", app ? app : "", cmd ? cmd : "", kind ? "not a 32-bit Windows program" : "not found");
        w->last_error = kind ? 193 : 2;
        return -1;
    }
    for (i = 0; i < QP_MAX; i++) if (!g_p[i].used) break;
    if (i >= QP_MAX) { w->last_error = 8; return -1; }
    p = &g_p[i];
    memset(p, 0, sizeof(*p));
    if (cmd && cmd[0]) snprintf(line, sizeof(line), "%s", cmd);
    else snprintf(line, sizeof(line), "\"%s\"", win);
    qw_fs_state(w, root, sizeof(root), cur, sizeof(cur));
    if (cwd && cwd[0]) { qw_fs_rel(w, cwd, rel, sizeof(rel)); snprintf(cur, sizeof(cur), "%s", rel); }
#ifdef __AROS__
    snprintf(p->file, sizeof(p->file), "T:qrxp.%lx.%d", (unsigned long)(uintptr_t)FindTask(NULL), ++seq);
#else
    /* the process id in the name: children of different processes share the folder, and
       a child's "qrxp.1.x" (it has ended) must not end its parent's own "qrxp.1" */
    snprintf(p->file, sizeof(p->file), "qrxp.%ld.%d", (long)getpid(), ++seq);
#endif
    f = fopen(p->file, "w");
    if (!f) { w->last_error = 5; return -1; }
    fprintf(f, "%s\n%s\n%s\n%s\n%s\n", host, win, root, cur, line);
    if (w->log_path[0]) fprintf(f, "%s.%d\n", w->log_path, seq); else fprintf(f, "\n");
    fprintf(f, "%d\n%d\n%d\n", w->windowed, w->verbose, report);
    fclose(f);
    p->used = 1;
    p->open = 2;
    if (!suspended && !proc_start(w, p)) { remove(p->file); p->used = 0; w->last_error = 8; return -1; }
    qw_log(w, "started %s: %s", win, line);
    return i;
}
/* a program started from inside (COM local servers): the slot, or -1 */
int qw_proc_start_cmdline(qwin *w, const char *cmd)
{
    int i = proc_create(w, NULL, cmd, NULL, 0, 0);
    if (i >= 0) g_p[i].used = 0;
    return i;
}
static uint32_t create_process(qwin *w, uint32_t *a, const char *app, const char *cmd, const char *cwd)
{
    int i = proc_create(w, app, cmd, cwd, (a[5] & 4u) != 0, 1);    /* CREATE_SUSPENDED */
    if (i < 0) return 0;
    if (a[9]) {
        WR32(a[9], QP_BASE + (uint32_t)i);
        WR32(a[9] + 4, QP_BASE + QP_THREADS + (uint32_t)i);
        WR32(a[9] + 8, 0x1000u + (uint32_t)i * 4u);
        WR32(a[9] + 12, 0x1004u + (uint32_t)i * 4u);
    }
    return 1;
}
FN(c_CreateProcessA) {
    char app[600], cmd[1024], cwd[600];
    if (a[0]) rd_str(w, a[0], app, sizeof(app));
    if (a[1]) rd_str(w, a[1], cmd, sizeof(cmd));
    if (a[7]) rd_str(w, a[7], cwd, sizeof(cwd));
    return create_process(w, a, a[0] ? app : NULL, a[1] ? cmd : NULL, a[7] ? cwd : NULL);
}
FN(c_CreateProcessW) {
    char app[600], cmd[1024], cwd[600];
    wchar16 t[1024];
    if (a[0]) { qw_rd_wstr(w, a[0], t, 1024); w2a(app, t, sizeof(app)); }
    if (a[1]) { qw_rd_wstr(w, a[1], t, 1024); w2a(cmd, t, sizeof(cmd)); }
    if (a[7]) { qw_rd_wstr(w, a[7], t, 1024); w2a(cwd, t, sizeof(cwd)); }
    return create_process(w, a, a[0] ? app : NULL, a[1] ? cmd : NULL, a[7] ? cwd : NULL);
}
FN(c_WinExec) {
    char cmd[1024];
    int i;
    rd_str(w, a[0], cmd, sizeof(cmd));
    i = proc_create(w, NULL, cmd, NULL, 0, 0);
    if (i < 0) return w->last_error == 2 ? 2 : 11;                 /* file not found, bad format */
    g_p[i].used = 0;                                               /* no handle: nobody can ask */
    return 33;
}
/* ShellExecute of a program: returns > 32 when started; *proc gets the child (or -1) */
static uint32_t sh_exec(qwin *w, uint32_t pfile, uint32_t pparams, uint32_t pdir, int keep, int *proc)
{
    char file[600], params[400], dir[600], cmd[1024], host[1200], win[600];
    int i, k;
    *proc = -1;
    rd_str(w, pfile, file, sizeof(file));
    params[0] = dir[0] = 0;
    if (pparams) rd_str(w, pparams, params, sizeof(params));
    if (pdir) rd_str(w, pdir, dir, sizeof(dir));
    {   /* the folder without quotes; one that does not exist is left out (AGS' winsetup passes its
           quoted command line up to the last backslash: "C:\GAME) */
        size_t L;
        struct stat st;
        if (dir[0] == '"') memmove(dir, dir + 1, strlen(dir));
        L = strlen(dir);
        if (L && dir[L - 1] == '"') dir[--L] = 0;
        if (dir[0]) { qw_fs_map(w, dir, host, sizeof(host)); if (stat(host, &st) || !S_ISDIR(st.st_mode)) dir[0] = 0; }
    }
    {   /* a folder: Explorer would show it (setups open their Start menu group); taken as done */
        struct stat st;
        qw_fs_map(w, file, host, sizeof(host));
        if (file[0] && !stat(host, &st) && S_ISDIR(st.st_mode)) { qw_log(w, "ShellExecute: folder %s (no Explorer window)", file); return 42; }
    }
    {   /* a Windows Installer package opens with msiexec /i, as its file type says */
        size_t L = strlen(file);
        if (L > 4 && !strcasecmp(file + L - 4, ".msi")) {
            char full[600];
            if (strchr(file, ':') || file[0] == '\\') snprintf(full, sizeof(full), "%s", file);
            else {
                char cur[600];
                if (dir[0]) snprintf(cur, sizeof(cur), "%s", dir); else qw_fs_cwd_win(w, cur, sizeof(cur));
                L = strlen(cur);
                snprintf(full, sizeof(full), "%s%s%s", cur, L && cur[L - 1] == '\\' ? "" : "\\", file);
            }
            qw_fs_map(w, full, host, sizeof(host));
            if (access(host, 0)) return 2;
            snprintf(cmd, sizeof(cmd), "msiexec.exe /i \"%s\"%s%s", full, params[0] ? " " : "", params);
            i = proc_create(w, NULL, cmd, dir[0] ? dir : NULL, 0, keep);
            if (i < 0) return 2;
            if (!keep) g_p[i].used = 0;
            *proc = i;
            return 33;
        }
    }
    k = find_exe(w, file, host, sizeof(host), win, sizeof(win));
    if (!k) return 2;                                              /* file not found */
    if (k != 1) return 31;                                         /* documents have no application here */
    snprintf(cmd, sizeof(cmd), "\"%s\"%s%s", win, params[0] ? " " : "", params);
    i = proc_create(w, NULL, cmd, dir[0] ? dir : NULL, 0, keep);
    if (i < 0) return 2;
    if (!keep) g_p[i].used = 0;                                    /* no handle: nobody can ask */
    *proc = i;
    return 33;
}
FN(c_ShellExecuteA) {                    /* (hwnd, verb, file, params, dir, show) */
    int i;
    return sh_exec(w, a[2], a[3], a[4], 0, &i);
}
/* ShellExecuteExA(SHELLEXECUTEINFOA *): fMask +4, lpFile +16, lpParameters +20,
 * lpDirectory +24, hInstApp +32, hProcess +56 (SEE_MASK_NOCLOSEPROCESS 0x40) */
FN(c_ShellExecuteExA) {
    uint32_t e = a[0], mask = RD32(e + 4), r;
    int i;
    r = sh_exec(w, RD32(e + 16), RD32(e + 20), RD32(e + 24), (mask & 0x40u) != 0, &i);
    WR32(e + 32, r);
    if (RD32(e) >= 60) WR32(e + 56, (mask & 0x40u) && i >= 0 ? QP_BASE + (uint32_t)i : 0);
    if (r <= 32) { w->last_error = r == 2 ? 2u : 1155u; return 0; }
    return 1;
}
FN(c_GetExitCodeProcess) {
    qproc *p = proc_of(a[0]);
    uint32_t code = 259;                                           /* STILL_ACTIVE */
    if (p) { proc_poll(w, p); if (p->done) code = p->code; }
    if (a[1]) WR32(a[1], code);
    return 1;
}
FN(c_TerminateProcess) {
    qproc *p = proc_of(a[0]);
    if (p) {
        /* The task cannot be stopped from here; the program that asked goes on as if it had. */
        qw_log(w, "TerminateProcess on a child: it keeps running");
        p->done = 1;
        p->code = a[1];
        return 1;
    }
    w->exit_code = a[1];
    w->exiting = 1;
    return 1;
}
/* (locale, flags, value, format, out, size) */
FN(c_GetNumberFormatA) {
    char v[64], res[128], dec[8] = ".", sep[8] = ",";
    int digits = 2, group = 3, o = 0, i, L, intlen, have;
    const char *dot;
    rd_str(w, a[2], v, sizeof(v));
    if (a[3]) {
        digits = (int)RD32(a[3]); group = (int)RD32(a[3] + 8);
        rd_str(w, RD32(a[3] + 12), dec, sizeof(dec)); rd_str(w, RD32(a[3] + 16), sep, sizeof(sep));
    }
    i = v[0] == '-' ? 1 : 0;
    if (i) res[o++] = '-';
    dot = strchr(v, '.');
    L = (int)strlen(v);
    intlen = (dot ? (int)(dot - v) : L) - i;
    for (have = 0; have < intlen && o < 100; have++) {
        res[o++] = v[i + have];
        if (group > 0 && have + 1 < intlen && (intlen - have - 1) % group == 0) { int k; for (k = 0; sep[k]; k++) res[o++] = sep[k]; }
    }
    if (digits > 0) {
        const char *f = dot ? dot + 1 : "";
        int k;
        for (k = 0; dec[k]; k++) res[o++] = dec[k];
        for (k = 0; k < digits && o < 120; k++) res[o++] = *f ? *f++ : '0';
    }
    res[o] = 0;
    if (!a[5]) return (uint32_t)o + 1;
    if ((uint32_t)o + 1 > a[5]) { w->last_error = 122; return 0; }
    return wr_str(w, a[4], a[5], res) + 1;
}
FN(c_Sleep) { qw_thread_sleep(w, a[0]); return 0; }
/* Asynchronous procedure calls: queued for a thread, run when it waits alertably (SleepEx, the
   Wait...Ex calls with bAlertable) */
#define APC_MAX 64
static struct { uint32_t thread, fn, arg; } g_apc[APC_MAX];
static unsigned g_napc;
FN(c_QueueUserAPC) {                     /* (fn, thread handle, data) */
    uint32_t h = a[1] == 0xFFFFFFFEu ? qw_thread_current_handle(w) : a[1];
    if (!a[0] || g_napc >= APC_MAX) return 0;
    g_apc[g_napc].thread = h; g_apc[g_napc].fn = a[0]; g_apc[g_napc].arg = a[2]; g_napc++;
    return 1;
}
static int apc_pending(qwin *w)
{
    uint32_t me = qw_thread_current_handle(w);
    unsigned i;
    for (i = 0; i < g_napc; i++) if (g_apc[i].thread == me) return 1;
    return 0;
}
static int run_apcs(qwin *w)
{
    uint32_t me = qw_thread_current_handle(w);
    unsigned i;
    int ran = 0;
    for (i = 0; i < g_napc; ) {
        if (g_apc[i].thread == me) {
            uint32_t fn = g_apc[i].fn, arg = g_apc[i].arg;
            g_apc[i] = g_apc[--g_napc];
            qw_call(w, fn, 1, arg, 0, 0, 0);
            ran = 1;
            i = 0;
        } else i++;
    }
    return ran;
}
/* An alertable wait runs the APCs queued for the thread, also those queued while it waits (BASS
   queues one to its update thread, which sleeps in WaitForSingleObjectEx, and polls until it ran). */
FN(c_SleepEx) {
    uint64_t end;
    if (!a[1]) { qw_thread_sleep(w, a[0]); return 0; }
    if (run_apcs(w)) return 0xC0;
    end = a[0] == 0xFFFFFFFFu ? 0 : w->be->now(w) + a[0];
    for (;;) {
        uint64_t now = w->be->now(w);
        if (end && now >= end) return 0;
        qw_thread_sleep(w, end && end - now < 2 ? (uint32_t)(end - now) : 2u);
        if (run_apcs(w)) return 0xC0;
        if (w->exiting) return 0;
    }
}
FN(c_WaitForSingleObjectEx) {
    uint32_t h = a[0], r;
    if (a[2] && run_apcs(w)) return 0xC0;
    r = wait_many_al(w, 1, &h, 0, a[1], a[2] != 0);
    return r;
}
FN(c_WaitForMultipleObjectsEx) {
    uint32_t h[64], n = a[0] < 64 ? a[0] : 64, i, r;
    if (a[4] && run_apcs(w)) return 0xC0;
    for (i = 0; i < n; i++) h[i] = RD32(a[1] + i * 4);
    r = wait_many_al(w, n, h, a[2] != 0, a[3], a[4] != 0);
    return r;
}
FN(c_GetCurrentThreadId) { UNUSED; return qw_thread_current_id(); }
/* CRITICAL_SECTION: +8 RecursionCount, +0xC OwningThread */
/* DebugInfo points at a block that is there, as on Windows: Wine/ReactOS code names its critical
   sections in DebugInfo->Spare[0] (windowscodecs). All of them share one. */
FN(c_InitializeCriticalSection) {
    static uint32_t dbg; static qwin *dbg_w;
    uint32_t i;
    if (dbg_w != w) { dbg = qw_alloc(w, 64); dbg_w = w; if (dbg) for (i = 0; i < 64; i += 4) WR32(dbg + i, 0); }
    for (i = 0; i < 24; i += 4) WR32(a[0] + i, 0);
    WR32(a[0], dbg);
    return 1;
}
FN(c_EnterCriticalSection) {
    uint32_t me = qw_thread_current_id();
    for (;;) {
        uint32_t o = RD32(a[0] + 0xC);
        if (!o || o == me) break;
        qw_thread_block(w, 2);
        if (w->exiting) return 0;
    }
    WR32(a[0] + 0xC, me);
    WR32(a[0] + 8, RD32(a[0] + 8) + 1);
    return 0;
}
FN(c_TryEnterCriticalSection) {
    uint32_t me = qw_thread_current_id(), o = RD32(a[0] + 0xC);
    if (o && o != me) return 0;
    WR32(a[0] + 0xC, me);
    WR32(a[0] + 8, RD32(a[0] + 8) + 1);
    return 1;
}
FN(c_LeaveCriticalSection) {
    uint32_t n = RD32(a[0] + 8);
    if (n) n--;
    WR32(a[0] + 8, n);
    if (!n) WR32(a[0] + 0xC, 0);
    return 0;
}
/* Condition variables: a sleeper gives up the lock, lets the other threads run once and takes
   the lock again. Waking early is allowed (callers test their condition in a loop), so a wake
   needs to do nothing. */
FN(c_SleepConditionVariableCS) {
    uint32_t n = RD32(a[1] + 8), me = qw_thread_current_id();
    uint32_t b[1];
    WR32(a[1] + 8, 0); WR32(a[1] + 0xC, 0);
    qw_thread_sleep(w, a[2] == 0 ? 0 : 1);
    b[0] = a[1];
    c_EnterCriticalSection(w, b);
    WR32(a[1] + 8, n ? n : 1); WR32(a[1] + 0xC, me);
    return 1;
}
FN(c_SleepConditionVariableSRW) { uint32_t b[1]; b[0] = a[1]; WR32(a[1], 0); qw_thread_sleep(w, a[2] == 0 ? 0 : 1); (void)b; WR32(a[1], 1); return 1; }
/* SRW locks: the word is 0 (free) or 1 (taken); shared takers count up from 2 */
FN(c_AcquireSRWLockExclusive) { while (RD32(a[0])) { qw_thread_block(w, 2); if (w->exiting) return 0; } WR32(a[0], 1); return 0; }
FN(c_ReleaseSRWLockExclusive) { WR32(a[0], 0); return 0; }
FN(c_AcquireSRWLockShared) { while (RD32(a[0]) == 1) { qw_thread_block(w, 2); if (w->exiting) return 0; } WR32(a[0], RD32(a[0]) ? RD32(a[0]) + 1 : 2); return 0; }
FN(c_ReleaseSRWLockShared) { uint32_t v = RD32(a[0]); WR32(a[0], v <= 2 ? 0 : v - 1); return 0; }
FN(c_TryAcquireSRWLockExclusive) { if (RD32(a[0])) return 0; WR32(a[0], 1); return 1; }
/* InitOnceExecuteOnce(once, fn, param, context): the first caller runs fn(once, param, context) */
FN(c_InitOnceExecuteOnce) {
    uint32_t r;
    if (RD32(a[0]) == 2) return 1;
    while (RD32(a[0]) == 1) { qw_thread_block(w, 2); if (w->exiting) return 0; if (RD32(a[0]) == 2) return 1; }
    WR32(a[0], 1);
    r = qw_call(w, a[1], 3, a[0], a[2], a[3], 0);
    WR32(a[0], r ? 2 : 0);
    return r ? 1 : 0;
}
FN(c_InitializeCriticalSectionEx) { return c_InitializeCriticalSection(w, a); }
/* the clock in UTC is the local clock (no time zones) */
FN(c_SystemTimeToTzSpecificLocalTime) { uint32_t i; for (i = 0; i < 16; i += 4) WR32(a[2] + i, RD32(a[1] + i)); return 1; }
FN(c_TlsGetValue) { return a[0] < 64 ? RD32(qw_thread_current_teb() + 0xE10 + a[0] * 4) : 0; }
FN(c_TlsSetValue) { if (a[0] < 64) WR32(qw_thread_current_teb() + 0xE10 + a[0] * 4, a[1]); return 1; }
static uint32_t dup_child_thread(uint32_t proc, uint32_t th)
{
    qproc *p = proc_of(proc);
    if (!p || proc == 0xFFFFFFFFu || th < 0x7E200000u || th >= 0x7E200000u + 0x100u) return 0;
    return rthread_new(p, th);
}
FN(c_DuplicateHandle) {
    uint32_t rt = dup_child_thread(a[0], a[1]);
    qsync *s;
    if (rt) { if (a[3]) WR32(a[3], rt); return 1; }
    s = sync_of(a[1]);
    if (s && !(a[6] & 1)) s->refs++;   /* DUPLICATE_CLOSE_SOURCE: the same count */
    if (a[3]) WR32(a[3], a[1] == 0xFFFFFFFEu ? qw_thread_current_handle(w) : a[1]);
    return 1;
}

/* ================================================================ registry */
/* One registry for all programs, as on Windows: an installer's entries must reach the
   game it installs. Older versions kept a file per program folder; it is merged once. */
#define REG_FILE_OLD "QRXREG.TXT"
#ifdef __AROS__
#define REG_FILE "SYS:QRXREG.TXT"
#else
/* On a host the registry belongs to drive C: an installer run at the drive's top and the game
   it installed, run from its own folder, must see the same one (Final Fantasy VII's AppPath). */
static const char *reg_file(void)
{
    static char f[1100];
    const char *c = getenv("QRX_WIN_DRIVE_C");
    if (!c || !*c) return REG_FILE_OLD;
    if (!f[0]) snprintf(f, sizeof(f), "%s/%s", c, REG_FILE_OLD);
    return f;
}
#define REG_FILE reg_file()
#endif
#if !defined(__AROS__) && !defined(__m68k64__)
#include <sys/stat.h>
static int reg_same_file(const char *a, const char *b)
{
    struct stat x, y;
    return !stat(a, &x) && !stat(b, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}
#else
static int reg_same_file(const char *a, const char *b) { (void)a; (void)b; return 0; }
#endif
#define REG_KEYS 8192             /* windowscodecs alone registers some 330 keys */
typedef struct qval { char key[160], name[64]; uint32_t type, size; uint8_t *data; struct qval *next; } qval;
static qval *g_vals;
static struct { int used; char path[160]; } g_hk[64];
static char g_known[REG_KEYS][160];
static int g_loaded;

static void key_lower(char *s) { for (; *s; s++) *s = *s == '/' ? '\\' : (char)tolower((unsigned char)*s); }
static void key_known(const char *p)
{
    int i;
    for (i = 0; i < REG_KEYS; i++) {
        if (!strcmp(g_known[i], p)) return;
        if (!g_known[i][0]) { snprintf(g_known[i], sizeof(g_known[i]), "%s", p); return; }
    }
}
static qval *val_find(const char *k, const char *n)
{
    qval *v;
    for (v = g_vals; v; v = v->next) if (!strcmp(v->key, k) && !strcmp(v->name, n)) return v;
    return NULL;
}
static void val_set(const char *k, const char *n, uint32_t type, const uint8_t *d, uint32_t size)
{
    qval *v = val_find(k, n);
    if (!v) {
        v = (qval *)calloc(1, sizeof(*v));
        snprintf(v->key, sizeof(v->key), "%s", k);
        snprintf(v->name, sizeof(v->name), "%s", n);
        v->next = g_vals; g_vals = v;
    }
    free(v->data);
    v->data = (uint8_t *)malloc(size ? size : 1);
    if (size) memcpy(v->data, d, size);
    v->type = type; v->size = size;
    key_known(k);
}
static void reg_read(const char *file)
{
    FILE *f = fopen(file, "r");
    char line[1024];
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *k = line, *n = strchr(line, '|'), *t, *h;
        uint8_t buf[256];
        uint32_t size = 0;
        if (!n) continue;
        *n++ = 0;
        t = strchr(n, '|');
        if (!t) continue;
        *t++ = 0;
        h = strchr(t, '|');
        if (!h) continue;
        *h++ = 0;
        while (isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1]) && size < sizeof(buf)) {
            unsigned b = 0;
            sscanf(h, "%2x", &b);
            buf[size++] = (uint8_t)b;
            h += 2;
        }
        key_lower(k);
        if (t[0] == 'k') key_known(k);                     /* a key without values */
        else val_set(k, n, (uint32_t)strtoul(t, NULL, 10), buf, size);
    }
    fclose(f);
}
static int reg_write(const char *file)
{
    FILE *f = fopen(file, "w");
    qval *v;
    int i;
    if (!f) return 0;
    for (i = 0; i < REG_KEYS && g_known[i][0]; i++) fprintf(f, "%s||k|\n", g_known[i]);
    for (v = g_vals; v; v = v->next) {
        uint32_t j;
        if (v->size > 256) continue;
        fprintf(f, "%s|%s|%u|", v->key, v->name, (unsigned)v->type);
        for (j = 0; j < v->size; j++) fprintf(f, "%02x", v->data[j]);
        fputc('\n', f);
    }
    fclose(f);
    return 1;
}
static void reg_save(void)
{
    if (!reg_write(REG_FILE)) reg_write(REG_FILE_OLD);     /* a read-only system disk */
}
static int key_exists(const char *p);
static void reg_read(const char *file);
static void reg_load(void);
/* a string value as the registry file has it now (another process may have written it) */
int qw_reg_read_str(const char *key, const char *name, char *out, size_t n)
{
    qval *v;
    char k[160];
    reg_load();
    reg_read(REG_FILE);
    snprintf(k, sizeof(k), "%s", key);
    key_lower(k);
    v = val_find(k, name);
    if (!v || !v->data) return 0;
    snprintf(out, n, "%.*s", (int)v->size, (const char *)v->data);
    return 1;
}
static void reg_load(void)
{
    FILE *old;
    if (g_loaded) return;
    g_loaded = 1;
    reg_read(REG_FILE);
    {   /* keys every Windows has: COM servers register below them (IKernel.exe opens HKCR\CLSID) */
        static const char *const std_keys[] = { "hkcr\\clsid", "hkcr\\interface", "hkcr\\typelib", "hkcr\\appid",
                                                "hklm\\software\\classes", "hkcu\\software" };
        size_t i;
        for (i = 0; i < sizeof(std_keys) / sizeof(std_keys[0]); i++) if (!key_exists(std_keys[i])) key_known(std_keys[i]);
    }
    {   /* Programs read the DirectX version from here. */
        static const char ver[] = "4.09.00.0904";
        static const uint8_t inst[] = { 0, 0, 0, 4, 0, 9, 0, 0 };  
        val_set("hklm\\software\\microsoft\\directx", "Version", 1, (const uint8_t *)ver, sizeof(ver));
        val_set("hklm\\software\\microsoft\\directx", "InstalledVersion", 3, inst, sizeof(inst));
    }
    {   /* What every Windows has there: installers (InstallShield) build their default folder
         * from ProgramFilesDir and show the owner on their user information page. Only where
         * the registry file has no value of its own. */
        static const char *const cv[][2] = {
            { "ProgramFilesDir", "C:\\Program Files" }, { "CommonFilesDir", "C:\\Program Files\\Common Files" },
            { "RegisteredOwner", "QRX User" }, { "RegisteredOrganization", "" },
        };
        const char *k = "hklm\\software\\microsoft\\windows\\currentversion";
        size_t i;
        for (i = 0; i < sizeof(cv) / sizeof(cv[0]); i++)
            if (!val_find(k, cv[i][0])) val_set(k, cv[i][0], 1, (const uint8_t *)cv[i][1], (uint32_t)strlen(cv[i][1]) + 1u);
    }
    {   /* Explorer's Shell Folders: setups put their Start menu links where these point (the
         * Diablo setup failed without them). The same folders as SHGetFolderPath. */
        static const char *const sf[][2] = {
            { "Desktop", "C:\\users\\qrx\\Desktop" }, { "Personal", "C:\\users\\qrx\\Documents" },
            { "AppData", "C:\\users\\qrx\\AppData\\Roaming" }, { "Local AppData", "C:\\users\\qrx\\AppData\\Local" },
            { "Start Menu", "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu" },
            { "Programs", "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs" },
            { "Startup", "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup" },
            { "Favorites", "C:\\users\\qrx\\Favorites" }, { "My Music", "C:\\users\\qrx\\Music" }, { "Fonts", "C:\\windows\\Fonts" },
            { "SendTo", "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\SendTo" }, { "Templates", "C:\\windows\\ShellNew" },
        };
        static const char *const cf[][2] = {
            { "Common Desktop", "C:\\users\\Public\\Desktop" }, { "Common Documents", "C:\\users\\Public\\Documents" },
            { "Common Start Menu", "C:\\ProgramData\\Microsoft\\Windows\\Start Menu" },
            { "Common Programs", "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs" },
            { "Common Startup", "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\Startup" },
            { "Common AppData", "C:\\ProgramData" },
        };
        static const char *const uk[] = { "hkcu\\software\\microsoft\\windows\\currentversion\\explorer\\shell folders",
                                          "hkcu\\software\\microsoft\\windows\\currentversion\\explorer\\user shell folders" };
        const char *ck = "hklm\\software\\microsoft\\windows\\currentversion\\explorer\\shell folders";
        size_t i, k;
        for (k = 0; k < 2; k++) {
            key_known(uk[k]);
            for (i = 0; i < sizeof(sf) / sizeof(sf[0]); i++)
                if (!val_find(uk[k], sf[i][0])) val_set(uk[k], sf[i][0], 1, (const uint8_t *)sf[i][1], (uint32_t)strlen(sf[i][1]) + 1u);
        }
        key_known(ck);
        for (i = 0; i < sizeof(cf) / sizeof(cf[0]); i++)
            if (!val_find(ck, cf[i][0])) val_set(ck, cf[i][0], 1, (const uint8_t *)cf[i][1], (uint32_t)strlen(cf[i][1]) + 1u);
    }
    {   /* The keys of Windows NT the system information of programs reads (3DMark2001: the CPU,
         * its clock and features; the Windows version). The system reports Windows XP SP3 and
         * a CPU of 200 MHz (as RDTSC counts). Only where the registry file has no value. */
        static const char *const sz[][3] = {
            { "hklm\\hardware\\description\\system", "Identifier", "AT/AT COMPATIBLE" },
            { "hklm\\hardware\\description\\system", "SystemBiosDate", "01/01/00" },
            { "hklm\\hardware\\description\\system\\centralprocessor\\0", "Identifier", "x86 Family 6 Model 15 Stepping 11" },
            { "hklm\\hardware\\description\\system\\centralprocessor\\0", "VendorIdentifier", "GenuineIntel" },
            { "hklm\\hardware\\description\\system\\centralprocessor\\0", "ProcessorNameString", "QRX86 Virtual CPU (SSE3/SSSE3)" },
            { "hklm\\software\\microsoft\\windows nt\\currentversion", "CurrentVersion", "5.1" },
            { "hklm\\software\\microsoft\\windows nt\\currentversion", "CurrentBuildNumber", "2600" },
            { "hklm\\software\\microsoft\\windows nt\\currentversion", "CSDVersion", "Service Pack 3" },
            { "hklm\\software\\microsoft\\windows nt\\currentversion", "ProductName", "Microsoft Windows XP" },
            { "hklm\\software\\microsoft\\windows nt\\currentversion", "RegisteredOwner", "QRX User" },
        };
        static const uint8_t mhz[4] = { 200, 0, 0, 0 }, feat[4] = { 0xFF, 0x3F, 0, 0 };   /* FeatureSet: FPU MMX ... */
        const char *cpu = "hklm\\hardware\\description\\system\\centralprocessor\\0";
        size_t i;
        for (i = 0; i < sizeof(sz) / sizeof(sz[0]); i++)
            if (!val_find(sz[i][0], sz[i][1])) val_set(sz[i][0], sz[i][1], 1, (const uint8_t *)sz[i][2], (uint32_t)strlen(sz[i][2]) + 1u);
        if (!val_find(cpu, "~MHz")) val_set(cpu, "~MHz", 4, mhz, 4);
        if (!val_find(cpu, "FeatureSet")) val_set(cpu, "FeatureSet", 4, feat, 4);
    }
    if (strcmp(REG_FILE, REG_FILE_OLD) && !reg_same_file(REG_FILE, REG_FILE_OLD) && (old = fopen(REG_FILE_OLD, "r")) != NULL) {
        fclose(old);
        reg_read(REG_FILE_OLD);
        if (reg_write(REG_FILE)) remove(REG_FILE_OLD);
    }
}
/* A string value for the file system's start (key in lower case, "hklm\\..."); 0 if none. */
int qw_reg_get_str(const char *key, const char *name, char *out, size_t max)
{
    qval *v;
    size_t n;
    reg_load();
    v = val_find(key, name);
    if (!v || (v->type != 1 && v->type != 2) || !max) return 0;
    n = v->size < max - 1 ? v->size : max - 1;
    memcpy(out, v->data, n);
    out[n] = 0;
    return 1;
}
static void reg_path(qwin *w, uint32_t hk, uint32_t sub, char *out, size_t n)
{
    const char *root = hk == 0x80000000u ? "hkcr" : hk == 0x80000001u ? "hkcu" : hk == 0x80000002u ? "hklm" : hk == 0x80000003u ? "hku" : NULL;
    char s[160];
    uint32_t i = hk - 0x7E400000u;
    if (!root && i < 64 && g_hk[i].used) root = g_hk[i].path;
    if (!root) root = "?";
    rd_str(w, sub, s, sizeof(s));
    if (s[0]) snprintf(out, n, "%s\\%s", root, s); else snprintf(out, n, "%s", root);
    key_lower(out);
}
static uint32_t hk_new(const char *p)
{
    int i;
    for (i = 0; i < 64; i++) if (!g_hk[i].used) {
        g_hk[i].used = 1;
        snprintf(g_hk[i].path, sizeof(g_hk[i].path), "%s", p);
        return 0x7E400000u + (uint32_t)i;
    }
    return 0;
}
static int key_exists(const char *p)
{
    size_t L = strlen(p);
    int i;
    qval *v;
    for (i = 0; i < REG_KEYS && g_known[i][0]; i++) {
        if (!strncmp(g_known[i], p, L) && (g_known[i][L] == 0 || g_known[i][L] == '\\')) return 1;
    }
    /* a key that holds values, or keys below it with values, exists too */
    for (v = g_vals; v; v = v->next) if (!strncmp(v->key, p, L) && (v->key[L] == 0 || v->key[L] == '\\')) return 1;
    return 0;
}
static uint32_t reg_open(qwin *w, uint32_t hk, uint32_t sub, uint32_t out, int create, uint32_t disp)
{
    char p[160];
    reg_load();
    reg_path(w, hk, sub, p, sizeof(p));
    /* A predefined root itself (no subkey) always opens, even with nothing stored under it:
       To the Moon's installer tests write access on HKEY_USERS that way. */
    if (!key_exists(p) && !(hk >= 0x80000000u && hk <= 0x80000006u && !strchr(p, '\\'))) {
        if (!create) { if (out) WR32(out, 0); if (w->verbose > 1) qw_log(w, "RegOpenKey(%s): not found", p); return 2; }
        key_known(p);
        if (disp) WR32(disp, 1);
        reg_save();
    } else if (disp) WR32(disp, 2);
    if (out) WR32(out, hk_new(p));
    return 0;
}
FN(c_RegOpenKeyA) { return reg_open(w, a[0], a[1], a[2], 0, 0); }
FN(c_RegOpenKeyExA) { return reg_open(w, a[0], a[1], a[4], 0, 0); }
FN(c_RegCreateKeyA) { return reg_open(w, a[0], a[1], a[2], 1, 0); }
FN(c_RegCreateKeyExA) { return reg_open(w, a[0], a[1], a[7], 1, a[8]); }
FN(c_RegCloseKey) { uint32_t i = a[0] - 0x7E400000u; UNUSED; if (i < 64) g_hk[i].used = 0; return 0; }
FN(c_RegQueryValueExA) {
    char p[160], n[64];
    qval *v;
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    rd_str(w, a[1], n, sizeof(n));
    v = val_find(p, n);
    if (!v && !strcmp(p, "hklm\\software\\microsoft\\windows\\currentversion")) {
        /* Windows 95 keeps its version here (NT has no such values): programs of 1995-97, which
           GetVersion tells Windows 95, read it too (the NBA Jam Extreme setup refused "NT") */
        extern int qw_is_win95_program(qwin *w);
        static const char *const w95[][2] = { { "Version", "Windows 95" }, { "VersionNumber", "4.00.950" }, { "SubVersionNumber", "" } };
        size_t i;
        for (i = 0; i < 3 && !v; i++)
            if (!strcasecmp(n, w95[i][0]) && qw_is_win95_program(w)) { val_set(p, w95[i][0], 1, (const uint8_t *)w95[i][1], (uint32_t)strlen(w95[i][1]) + 1u); v = val_find(p, n); }
    }
    if (!v) { if (w->verbose) qw_log(w, "RegQueryValueEx(%s, %s): not found", p, n); return 2; }
    if (w->verbose > 1) qw_log(w, "RegQueryValueEx(%s, %s): found", p, n);
    if (a[3]) WR32(a[3], v->type);
    if (a[5]) {
        uint32_t cap = RD32(a[5]);
        WR32(a[5], v->size);
        if (a[4]) {
            if (cap < v->size) return 234;     /* ERROR_MORE_DATA */
            x86_write_mem(C, a[4], v->data, v->size);
        }
    }
    return 0;
}
FN(c_RegSetValueExA) {
    char p[160], n[64];
    uint8_t *d;
    uint32_t size = a[5];
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    rd_str(w, a[1], n, sizeof(n));
    d = (uint8_t *)malloc(size ? size : 1);
    if (size) x86_read_mem(C, a[4], d, size);
    val_set(p, n, a[3], d, size);
    free(d);
    reg_save();
    return 0;
}
FN(c_RegDeleteValueA) {
    char p[160], n[64];
    qval **pv, *v;
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    rd_str(w, a[1], n, sizeof(n));
    for (pv = &g_vals; (v = *pv) != NULL; pv = &v->next) {
        if (!strcmp(v->key, p) && !strcmp(v->name, n)) { *pv = v->next; free(v->data); free(v); reg_save(); return 0; }
    }
    return 2;
}
FN(c_RegEnumValueA) {
    char p[160];
    qval *v;
    uint32_t i = 0;
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    for (v = g_vals; v; v = v->next) {
        if (strcmp(v->key, p)) continue;
        if (i++ != a[1]) continue;
        wr_str(w, a[2], RD32(a[3]), v->name);
        WR32(a[3], (uint32_t)strlen(v->name));
        if (a[5]) WR32(a[5], v->type);
        if (a[7]) {
            if (a[6]) x86_write_mem(C, a[6], v->data, v->size < RD32(a[7]) ? v->size : RD32(a[7]));
            WR32(a[7], v->size);
        }
        return 0;
    }
    return 259;   /* ERROR_NO_MORE_ITEMS */
}
/* The index-th direct child of key p, also when only a deeper key was ever created. */
static int key_child(const char *p, uint32_t index, char *out, size_t max)
{
    size_t L = strlen(p);
    uint32_t n = 0;
    int i, j;
    for (i = 0; i < REG_KEYS && g_known[i][0]; i++) {
        const char *c = g_known[i] + L + 1, *e;
        size_t cl;
        int seen = 0;
        if (strncmp(g_known[i], p, L) || g_known[i][L] != '\\') continue;
        e = strchr(c, '\\');
        cl = e ? (size_t)(e - c) : strlen(c);
        for (j = 0; j < i && !seen; j++)
            if (!strncmp(g_known[j], p, L) && g_known[j][L] == '\\' && !strncmp(g_known[j] + L + 1, c, cl)
                && (g_known[j][L + 1 + cl] == 0 || g_known[j][L + 1 + cl] == '\\')) seen = 1;
        if (seen) continue;
        if (n++ == index) {
            if (cl >= max) cl = max - 1;
            memcpy(out, c, cl); out[cl] = 0;
            return 1;
        }
    }
    return 0;
}
FN(c_RegEnumKeyExA) {
    char p[160], c[160];
    uint32_t cap = RD32(a[3]), L, i;
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    if (!key_child(p, a[1], c, sizeof(c))) return 259;     /* ERROR_NO_MORE_ITEMS */
    L = (uint32_t)strlen(c);
    if (L + 1 > cap) return 234;                           /* ERROR_MORE_DATA */
    wr_str(w, a[2], cap, c);
    WR32(a[3], L);
    if (a[6]) WR32(a[6], 0);
    if (a[7]) for (i = 0; i < 8; i++) WR8(a[7] + i, 0);
    return 0;
}
FN(c_RegEnumKeyA) {
    char p[160], c[160];
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    if (!key_child(p, a[1], c, sizeof(c))) return 259;
    if (strlen(c) + 1 > a[3]) return 234;
    wr_str(w, a[2], a[3], c);
    return 0;
}
/* Removes the whole subtree, as Windows 95 does. */
static int key_within(const char *k, const char *p, size_t L) { return !strncmp(k, p, L) && (k[L] == 0 || k[L] == '\\'); }
FN(c_RegDeleteKeyA) {
    char p[160];
    qval **pv, *v;
    int i, n = 0;
    size_t L;
    reg_load();
    reg_path(w, a[0], a[1], p, sizeof(p));
    if (!key_exists(p)) return 2;
    L = strlen(p);
    for (pv = &g_vals; (v = *pv) != NULL; ) {
        if (key_within(v->key, p, L)) { *pv = v->next; free(v->data); free(v); }
        else pv = &v->next;
    }
    for (i = 0; i < REG_KEYS && g_known[i][0]; i++) {
        if (key_within(g_known[i], p, L)) continue;
        if (n != i) memcpy(g_known[n], g_known[i], sizeof(g_known[n]));
        n++;
    }
    if (n < REG_KEYS) g_known[n][0] = 0;
    reg_save();
    return 0;
}
FN(c_RegQueryInfoKeyA) {
    char p[160], c[160];
    uint32_t i, subs = 0, maxsub = 0, vals = 0, maxname = 0, maxdata = 0;
    qval *v;
    reg_load();
    reg_path(w, a[0], 0, p, sizeof(p));
    while (key_child(p, subs, c, sizeof(c))) { if (strlen(c) > maxsub) maxsub = (uint32_t)strlen(c); subs++; }
    for (v = g_vals; v; v = v->next) if (!strcmp(v->key, p)) {
        vals++;
        if (strlen(v->name) > maxname) maxname = (uint32_t)strlen(v->name);
        if (v->size > maxdata) maxdata = v->size;
    }
    if (a[2]) WR32(a[2], 0);
    for (i = 4; i < 11; i++) if (a[i]) WR32(a[i], 0);
    if (a[4]) WR32(a[4], subs);
    if (a[5]) WR32(a[5], maxsub);
    if (a[7]) WR32(a[7], vals);
    if (a[8]) WR32(a[8], maxname);
    if (a[9]) WR32(a[9], maxdata);
    return 0;
}

/* ================================================================ INI files */
static void ini_path(qwin *w, uint32_t path, char *out, size_t max)
{
    char p[300], *s;
    rd_str(w, path, p, sizeof(p));
    /* A full or relative Windows path goes where CreateFile puts it (C:\ = the program's
     * drive, C:\WINDOWS shared): InstallShield writes C:\_ISTMP0.DIR\~reg.tmp. */
    if (p[0] && (strchr(p, '\\') || (isalpha((unsigned char)p[0]) && p[1] == ':'))) { qw_fs_map(w, p, out, max); return; }
    for (s = p; *s; s++) if (*s == '\\') *s = '/';
    s = p;
    if (isalpha((unsigned char)s[0]) && s[1] == ':') s += 2;
    while (*s == '/') s++;
#ifdef __AROS__
    if (!strncasecmp(s, "windows/", 8)) { snprintf(out, max, "SYS:%s", s); return; }   /* one C:\WINDOWS for all programs */
#endif
    snprintf(out, max, "%s", s);
}
static FILE *ini_open(qwin *w, uint32_t path)
{
    char s[310];
    FILE *f;
    ini_path(w, path, s, sizeof(s));
    if (!s[0]) return NULL;                                 /* "" is no file (AROS: the current directory) */
    /* Windows paths from a game: a plain name lives in \WINDOWS, here beside the game. */
    f = fopen(s, "r");
    if (!f) { char *b = strrchr(s, '/'); if (b) f = fopen(b + 1, "r"); }
#ifdef __AROS__
    if (!f) {
        char g[330], *b = strrchr(s, '/');
        snprintf(g, sizeof(g), "SYS:WINDOWS/%s", b ? b + 1 : s);
        f = fopen(g, "r");
    }
#endif
    return f;
}
/* Rewrites file: key = val in section sec. val NULL removes the key, key NULL the section. */
static int ini_update(const char *file, const char *sec, const char *key, const char *val)
{
    FILE *f = fopen(file, "r");
    char *old = NULL, *neu, *p;
    long n = 0;
    size_t k = 0, room;
    int in = 0, seen = 0, done = 0;
    if (f) {
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        if (n < 0) n = 0;
        old = (char *)malloc((size_t)n + 1);
        if (!old) { fclose(f); return 0; }
        n = (long)fread(old, 1, (size_t)n, f);
        old[n] = 0;
        fclose(f);
    }
    room = (size_t)n + strlen(sec) + (key ? strlen(key) : 0) + (val ? strlen(val) : 0) + 16;
    neu = (char *)malloc(room);
    if (!neu) { free(old); return 0; }
    for (p = old; p && *p; ) {
        char *e = strchr(p, '\n'), *s = p, *t;
        size_t L = e ? (size_t)(e - p) + 1 : strlen(p);
        int drop = 0;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '[' && (t = strchr(s, ']')) != NULL && t < p + L) {
            if (in && !done && key && val) { k += (size_t)sprintf(neu + k, "%s=%s\r\n", key, val); done = 1; }
            in = (size_t)(t - s - 1) == strlen(sec) && !strncasecmp(s + 1, sec, strlen(sec));
            if (in) seen = 1;
            if (in && !key) drop = 1;
        } else if (in && !key) drop = 1;
        else if (in && !done && *s != ';' && (t = strchr(s, '=')) != NULL && t < p + L) {
            char *q = t;
            while (q > s && (q[-1] == ' ' || q[-1] == '\t')) q--;
            if ((size_t)(q - s) == strlen(key) && !strncasecmp(s, key, strlen(key))) {
                drop = 1; done = 1;
                if (val) k += (size_t)sprintf(neu + k, "%s=%s\r\n", key, val);
            }
        }
        if (!drop) { memcpy(neu + k, p, L); k += L; }
        p += L;
    }
    if (!done && key && val) {
        if (!seen) k += (size_t)sprintf(neu + k, "[%s]\r\n", sec);
        k += (size_t)sprintf(neu + k, "%s=%s\r\n", key, val);
    }
    f = fopen(file, "w");
    if (f) { fwrite(neu, 1, k, f); fclose(f); }
    free(old); free(neu);
    return f != NULL;
}
FN(c_WritePrivateProfileStringA) {
    char file[310], sec[128], key[128], val[512];
    if (!a[3] || !a[0]) return 1;                           /* flush (no file, or no section) */
    ini_path(w, a[3], file, sizeof(file));
    /* An empty name is no file (on AROS "" is the current directory, and opening that to
     * write blocks): fail as Windows does. */
    if (!file[0]) { w->last_error = 2; return 0; }
    rd_str(w, a[0], sec, sizeof(sec));
    rd_str(w, a[1], key, sizeof(key));
    rd_str(w, a[2], val, sizeof(val));
    if (w->verbose) { char raw[300]; rd_str(w, a[3], raw, sizeof(raw)); qw_log(w, "WritePrivateProfileString(%s -> %s) [%s] %s", raw, file, sec, a[1] ? key : "(section)"); }
    return (uint32_t)ini_update(file, sec, a[1] ? key : NULL, a[2] ? val : NULL);
}
FN(c_GetPrivateProfileSectionA) {
    char sec[128], line[512];
    FILE *f = ini_open(w, a[3]);
    uint32_t k = 0, cap = a[2];
    int in = 0;
    rd_str(w, a[0], sec, sizeof(sec));
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char *s = line, *e;
            uint32_t L, i;
            while (*s == ' ' || *s == '\t') s++;
            for (e = s + strlen(s); e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;
            if (*s == '[') { e = strchr(s, ']'); if (e) *e = 0; in = !strcasecmp(s + 1, sec); continue; }
            if (!in || !*s || *s == ';') continue;
            /* Windows gives each entry back as key=value, the blanks around '=' dropped (Kudos'
               config.txt has "GV_STARTINGCASH = 64.00") */
            if ((e = strchr(s, '=')) != NULL) {
                char *k = e, *v = e + 1;
                while (k > s && (k[-1] == ' ' || k[-1] == '\t')) k--;
                while (*v == ' ' || *v == '\t') v++;
                *k++ = '=';
                memmove(k, v, strlen(v) + 1);
            }
            L = (uint32_t)strlen(s);
            if (k + L + 2 > cap) break;
            for (i = 0; i <= L; i++) WR8(a[1] + k + i, (uint8_t)s[i]);
            k += L + 1;
        }
        fclose(f);
    }
    if (cap) WR8(a[1] + k, 0);
    return k;
}
FN(c_WritePrivateProfileSectionA) {
    char file[310], sec[128], line[512];
    uint32_t p = a[1];
    ini_path(w, a[2], file, sizeof(file));
    if (!file[0]) { w->last_error = 2; return 0; }
    rd_str(w, a[0], sec, sizeof(sec));
    ini_update(file, sec, NULL, NULL);
    for (; p && RD8(p); ) {
        char *e;
        uint32_t L;
        rd_str(w, p, line, sizeof(line));
        L = (uint32_t)strlen(line);
        p += L + 1;
        e = strchr(line, '=');
        if (!e) continue;
        *e++ = 0;
        ini_update(file, sec, line, e);
    }
    return 1;
}
/* DirectX is built in: the setup a game ships finds it installed. */
/* Threads share the one address space: marshaling an interface to another thread passes the
   pointer in a small IUnknown that stands for the stream */
FN(ms_QI) { if (a[2]) WR32(a[2], a[0]); return 0; }
FN(ms_AddRef) { UNUSED; return 1; }
FN(ms_Release) { UNUSED; return 0; }
FN(c_CoMarshalInterThreadInterfaceInStream) {                  /* (riid, IUnknown *, IStream **) */
    static uint32_t vt;
    uint32_t o, out = qw_alloc(w, 4), hr;
    if (!a[2] || !a[1]) return 0x80070057u;
    if (!vt) {
        vt = qw_alloc(w, 12);
        WR32(vt, qw_thunk(w, "ole32", "QrxMarshalStream::QueryInterface"));
        WR32(vt + 4, qw_thunk(w, "ole32", "QrxMarshalStream::AddRef"));
        WR32(vt + 8, qw_thunk(w, "ole32", "QrxMarshalStream::Release"));
    }
    WR32(out, 0);
    hr = qw_call(w, RD32(RD32(a[1])), 3, a[1], a[0], out, 0);     /* QueryInterface: holds a reference */
    if (hr) { qw_free(w, out); WR32(a[2], 0); return hr; }
    o = qw_alloc(w, 8);
    WR32(o, vt); WR32(o + 4, RD32(out));
    qw_free(w, out);
    WR32(a[2], o);
    return 0;
}
FN(c_CoGetInterfaceAndReleaseStream) {                         /* (IStream *, riid, void **) */
    uint32_t p, hr;
    if (!a[0] || !a[2]) return 0x80070057u;
    p = RD32(a[0] + 4);
    hr = qw_call(w, RD32(RD32(p)), 3, p, a[1], a[2], 0);
    qw_call(w, RD32(RD32(p) + 8), 1, p, 0, 0, 0);               /* the reference of the stream */
    qw_free(w, a[0]);
    return hr;
}
FN(c_classna) { (void)a; return 0x80040111u; }
FN(c_DirectXSetupGetVersion) { if (a[0]) WR32(a[0], 0x00040009u); if (a[1]) WR32(a[1], 904u); return 1; }
FN(c_VerLanguageNameA) { return wr_str(w, a[1], a[2], "English (United States)"); }
FN(c_efail) { (void)w; (void)a; return 0x80004005u; }
static int ini_find(FILE *f, const char *sec, const char *key, char *out, size_t max)
{
    char line[512];
    int in = 0;
    while (fgets(line, sizeof(line), f)) {
        char *s = line, *e;
        while (*s == ' ' || *s == '\t') s++;
        for (e = s + strlen(s); e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
        if (*s == '[') {
            e = strchr(s, ']');
            if (e) *e = 0;
            in = !strcasecmp(s + 1, sec);
            continue;
        }
        if (!in || *s == ';') continue;
        e = strchr(s, '=');
        if (!e) continue;
        *e = 0;
        { char *t = e; while (t > s && (t[-1] == ' ' || t[-1] == '\t')) *--t = 0; }
        if (!strcasecmp(s, key)) {
            e++;
            while (*e == ' ' || *e == '\t') e++;
            {   /* Windows drops one pair of quotes around the value (Battle for Naboo's
                   setup.ini: Splash1 = "Scrn_01.bmp") */
                size_t L = strlen(e);
                if (L >= 2 && (e[0] == '"' || e[0] == '\'') && e[L - 1] == e[0]) { e[L - 1] = 0; e++; }
            }
            snprintf(out, max, "%s", e);
            return 1;
        }
    }
    return 0;
}
FN(c_GetPrivateProfileStringA) {
    char sec[128], key[128], val[512];
    FILE *f = ini_open(w, a[5]);
    int found = 0;
    rd_str(w, a[0], sec, sizeof(sec));
    rd_str(w, a[1], key, sizeof(key));
    if (f) { found = a[1] && ini_find(f, sec, key, val, sizeof(val)); fclose(f); }
    if (!found) rd_str(w, a[2], val, sizeof(val));
    return wr_str(w, a[3], a[4], val);
}
FN(c_GetPrivateProfileIntA) {
    char sec[128], key[128], val[64];
    FILE *f = ini_open(w, a[3]);
    int found = 0;
    rd_str(w, a[0], sec, sizeof(sec));
    rd_str(w, a[1], key, sizeof(key));
    if (f) { found = ini_find(f, sec, key, val, sizeof(val)); fclose(f); }
    return found ? (uint32_t)strtol(val, NULL, 10) : a[2];
}
FN(c_GetProfileStringA) { char v[256]; rd_str(w, a[2], v, sizeof(v)); return wr_str(w, a[3], a[4], v); }
FN(c_GetProfileIntA) { (void)w; return a[2]; }

/* ================================================================ old-style file calls */
static uint32_t lopen_mode(qwin *w, uint32_t path, uint32_t access, uint32_t disp)
{
    uint32_t b[7];
    b[0] = path; b[1] = access; b[2] = 3; b[3] = 0; b[4] = disp; b[5] = 0x80; b[6] = 0;
    return call_api(w, "kernel32", "CreateFileA", b);
}
FN(c_lopen) { return lopen_mode(w, a[0], (a[1] & 3u) == 0 ? 0x80000000u : (a[1] & 3u) == 1 ? 0x40000000u : 0xC0000000u, 3); }
FN(c_lcreat) { return lopen_mode(w, a[0], 0xC0000000u, 2); }
FN(c_lclose) { return qw_file_close(w, a[0]) ? 0 : 0xFFFFFFFFu; }
extern int qw_is_hle_dll(const char *dll);
static uint32_t scratch_u32(qwin *w)
{
    static uint32_t p;
    if (!p) p = qw_alloc(w, 16);
    return p;
}
FN(c_lread) {
    uint32_t got = scratch_u32(w), b[5];
    b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = got; b[4] = 0;
    return call_api(w, "kernel32", "ReadFile", b) ? RD32(got) : 0xFFFFFFFFu;
}
FN(c_lwrite) {
    uint32_t got = scratch_u32(w), b[5];
    b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = got; b[4] = 0;
    return call_api(w, "kernel32", "WriteFile", b) ? RD32(got) : 0xFFFFFFFFu;
}
FN(c_llseek) {
    uint32_t b[4];
    b[0] = a[0]; b[1] = a[1]; b[2] = 0; b[3] = a[2];
    return call_api(w, "kernel32", "SetFilePointer", b);
}
/* OFSTRUCT: +0 cBytes, +8 szPathName */
FN(c_OpenFile) {
    uint32_t mode = a[2], acc = (mode & 3u) == 0 ? 0x80000000u : (mode & 3u) == 1 ? 0x40000000u : 0xC0000000u;
    uint32_t h;
    char p[128];
    rd_str(w, a[0], p, sizeof(p));
    if (a[1]) { WR8(a[1], 136); wr_str(w, a[1] + 8, 128, p); }
    if (mode & 0x1000u) {                 /* OF_CREATE */
        h = lopen_mode(w, a[0], 0xC0000000u, 2);
    } else {
        h = lopen_mode(w, a[0], acc, 3);
    }
    if (h == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    if (mode & 0x4000u) { qw_file_close(w, h); return 1; }  /* OF_EXIST */
    return h;
}
FN(c_GetSystemDirectoryA) { return wr_str(w, a[0], a[1], "C:\\WINDOWS\\SYSTEM"); }
FN(c_GetWindowsDirectoryA) { return wr_str(w, a[0], a[1], "C:\\WINDOWS"); }
/* As on Windows: with uUnique 0 the name is new and an empty file of that name is made (NSIS
 * deletes it and makes its plug-ins folder there); a path may end in a backslash or not. */
FN(c_GetTempFileNameA) {
    static unsigned n;
    char p[200], pre[8], out[260];
    size_t L;
    int tries;
    rd_str(w, a[0], p, sizeof(p));
    rd_str(w, a[1], pre, sizeof(pre));
    L = strlen(p);
    if (L && (p[L - 1] == '\\' || p[L - 1] == '/')) p[--L] = 0;
    if (a[2]) {
        snprintf(out, sizeof(out), "%s\\%.3s%04X.TMP", L ? p : ".", pre, a[2] & 0xFFFFu);
        wr_str(w, a[3], 260, out);
        return a[2] & 0xFFFFu;
    }
    if (!n) n = (unsigned)(w->be->now(w) & 0xFFFFu);
    for (tries = 0; tries < 0x10000; tries++) {
        uint32_t h;
        if (!(n = (n + 1) & 0xFFFFu)) n = 1;
        snprintf(out, sizeof(out), "%s\\%.3s%04X.TMP", L ? p : ".", pre, n);
        wr_str(w, a[3], 260, out);
        h = lopen_mode(w, a[3], 0xC0000000u, 1);          /* CREATE_NEW */
        if (h != 0xFFFFFFFFu) { qw_file_close(w, h); return n; }
        if (w->last_error != 80 && w->last_error != 183) break;   /* exists: try the next */
    }
    w->last_error = 3;
    return 0;
}
FN(c_CopyFileA) {
    char s[300], d[300], buf[4096];
    uint32_t b[7], got = scratch_u32(w), hs, hd;
    (void)s; (void)d;
    hs = lopen_mode(w, a[0], 0x80000000u, 3);
    if (hs == 0xFFFFFFFFu) return 0;
    hd = lopen_mode(w, a[1], 0xC0000000u, a[2] ? 1 : 2);
    if (hd == 0xFFFFFFFFu) { qw_file_close(w, hs); return 0; }
    {
        uint32_t tmp = qw_alloc(w, sizeof(buf));
        for (;;) {
            b[0] = hs; b[1] = tmp; b[2] = sizeof(buf); b[3] = got; b[4] = 0;
            if (!call_api(w, "kernel32", "ReadFile", b) || !RD32(got)) break;
            b[0] = hd; b[2] = RD32(got);
            call_api(w, "kernel32", "WriteFile", b);
        }
    }
    qw_file_close(w, hs);
    qw_file_close(w, hd);
    return 1;
}

/* ================================================================ memory */
FN(c_GlobalMemoryStatus) {
    uint32_t p = a[0];
    WR32(p, 32); WR32(p + 4, 20);
    WR32(p + 8, 256u << 20); WR32(p + 12, 192u << 20);
    /* Demos of the time refuse to start below some amount of free page file. */
    WR32(p + 16, 1024u << 20); WR32(p + 20, 900u << 20);
    WR32(p + 24, 0x7FFE0000u); WR32(p + 28, 0x7F000000u);
    return 0;
}
/* Global and Local memory is a plain pointer here, so a handle is its own address. */
FN(c_GlobalReAlloc) {
    uint32_t b[4];
    if (!a[0]) { b[0] = a[2]; b[1] = a[1]; return call_api(w, "kernel32", "GlobalAlloc", b); }
    /* Size 0 keeps a movable block's handle (Windows discards the contents, not the handle);
       the Astrum installer of To the Moon takes NULL for an error. */
    b[0] = 0x00150000u; b[1] = (a[2] & 0x40u) ? 8u : 0u; b[2] = a[0]; b[3] = a[1] ? a[1] : 1u;
    return call_api(w, "kernel32", "HeapReAlloc", b);
}
FN(c_LocalSize) { uint32_t b[1]; b[0] = a[0]; return call_api(w, "kernel32", "GlobalSize", b); }

/* File mappings: read into memory. Writes do not reach the file. */
#define MAXMAP 32
#define MAP_BASE 0x7E500000u
static struct { int used; uint32_t file, size; char name[64]; uint32_t view; char host[1024]; } g_map[MAXMAP];
/* Views stay valid after the mapping handle is closed; a file mapping's slot is free again. */
static int map_close(uint32_t h)
{
    uint32_t i = h - MAP_BASE;
    if (i >= MAXMAP) return 0;
    if (g_map[i].used && g_map[i].file != 0xFFFFFFFFu) g_map[i].used = 0;
    return 1;
}
FN(c_CreateFileMappingA) {
    int i;
    char name[64];
    rd_str(w, a[5], name, sizeof(name));
    if (name[0]) for (i = 0; i < MAXMAP; i++) if (g_map[i].used && !strcmp(g_map[i].name, name)) {
        w->last_error = 183;
        return MAP_BASE + (uint32_t)i;
    }
    w->last_error = 0;
    for (i = 0; i < MAXMAP; i++) if (!g_map[i].used) {
        g_map[i].used = 1;
        g_map[i].file = a[0];
        g_map[i].size = a[4];
        g_map[i].view = 0;
        snprintf(g_map[i].name, sizeof(g_map[i].name), "%s", name);
        /* The mapping keeps the file open on its own: programs close the file handle before
           MapViewOfFile (Age of Empires), so the view reads the file by its name. */
        { const char *hp = a[0] != 0xFFFFFFFFu ? qw_file_host(a[0]) : NULL; snprintf(g_map[i].host, sizeof(g_map[i].host), "%s", hp ? hp : ""); }
        if (a[0] != 0xFFFFFFFFu && !a[4]) {
            uint32_t b[2];
            b[0] = a[0]; b[1] = 0;
            g_map[i].size = call_api(w, "kernel32", "GetFileSize", b);
        }
        return MAP_BASE + (uint32_t)i;
    }
    return 0;
}
FN(c_OpenFileMappingA) {
    int i;
    char name[64];
    rd_str(w, a[2], name, sizeof(name));
    for (i = 0; i < MAXMAP; i++) if (name[0] && g_map[i].used && !strcmp(g_map[i].name, name)) return MAP_BASE + (uint32_t)i;
    return 0;
}
/* Views of files, so that VirtualFree leaves them alone (Age of Empires decommits resources
   inside its mapped DRS files; on Windows that fails and the data stays). */
#define MAXVIEW 64
static struct { uint32_t base, size; } g_view[MAXVIEW];
static void view_add(uint32_t base, uint32_t size)
{
    int i;
    for (i = 0; i < MAXVIEW; i++) if (!g_view[i].base) { g_view[i].base = base; g_view[i].size = size; return; }
}
int qw_in_file_view(uint32_t addr)
{
    int i;
    for (i = 0; i < MAXVIEW; i++) if (g_view[i].base && addr - g_view[i].base < g_view[i].size) return 1;
    return 0;
}
FN(c_UnmapViewOfFile) {
    int i;
    UNUSED;
    for (i = 0; i < MAXVIEW; i++) if (g_view[i].base && a[0] - g_view[i].base < g_view[i].size) g_view[i].base = 0;
    return 1;
}
FN(c_MapViewOfFile) {
    uint32_t i = a[0] - MAP_BASE, off = a[3], size = a[4], p, b[5];
    if (i >= MAXMAP || !g_map[i].used) return 0;
    if (g_map[i].view && g_map[i].file == 0xFFFFFFFFu) return g_map[i].view + off;
    if (!size) size = g_map[i].size - off;
    p = qw_alloc(w, size + 16);
    if (!p) return 0;
    if (g_map[i].file == 0xFFFFFFFFu) {
        g_map[i].view = p;                      /* qw_alloc has zeroed it */
        return p + off;
    }
    if (g_map[i].host[0]) {
        const char *hp = qw_file_host(g_map[i].file);
        if (!hp || strcmp(hp, g_map[i].host)) {         /* the handle is closed (or reused) */
            FILE *f = fopen(g_map[i].host, "rb");
            uint8_t buf[16384];
            uint32_t n = 0;
            size_t got;
            if (!f) return 0;
            fseek(f, (long)off, SEEK_SET);
            while (n < size && (got = fread(buf, 1, size - n < sizeof(buf) ? size - n : sizeof(buf), f)) > 0) {
                x86_write_mem(C, p + n, buf, (uint32_t)got);
                n += (uint32_t)got;
            }
            fclose(f);
            view_add(p, size);
            return p;
        }
    }
    b[0] = g_map[i].file; b[1] = off; b[2] = 0; b[3] = 0;
    call_api(w, "kernel32", "SetFilePointer", b);
    b[0] = g_map[i].file; b[1] = p; b[2] = size; b[3] = scratch_u32(w); b[4] = 0;
    call_api(w, "kernel32", "ReadFile", b);
    view_add(p, size);
    return p;
}

/* ================================================================ strings, numbers */
FN(c_lstrcmpA) {
    uint32_t i;
    for (i = 0;; i++) {
        int x = RD8(a[0] + i), y = RD8(a[1] + i);
        if (x != y) return x < y ? 0xFFFFFFFFu : 1u;
        if (!x) return 0;
    }
}
FN(c_lstrcmpiA) {
    uint32_t i;
    for (i = 0;; i++) {
        int x = tolower(RD8(a[0] + i)), y = tolower(RD8(a[1] + i));
        if (x != y) return x < y ? 0xFFFFFFFFu : 1u;
        if (!x) return 0;
    }
}
FN(c_lstrcpynA) {
    uint32_t i, n = a[2];
    if (!n) return a[0];
    for (i = 0; i + 1 < n; i++) {
        uint8_t ch = (uint8_t)RD8(a[1] + i);
        if (!ch) break;
        WR8(a[0] + i, ch);
    }
    WR8(a[0] + i, 0);
    return a[0];
}
FN(c_MulDiv) {
    int64_t r;
    (void)w;
    if (!a[2]) return 0xFFFFFFFFu;
    r = (int64_t)(int32_t)a[0] * (int32_t)a[1];
    r = (r >= 0) == ((int32_t)a[2] >= 0) ? (r + (int32_t)a[2] / 2) / (int32_t)a[2] : (r - (int32_t)a[2] / 2) / (int32_t)a[2];
    return (uint32_t)r;
}
FN(c_GetComputerNameA) { uint32_t n = wr_str(w, a[0], RD32(a[1]), "QRXOSONE"); WR32(a[1], n); return 1; }
FN(c_LangId) { UNUSED; return 0x409; }
FN(c_SystemTimeToFileTime) {
    uint64_t ft;
    if (!qw_st_to_ft(w, a[0], &ft)) return 0;
    WR32(a[1], (uint32_t)ft); WR32(a[1] + 4, (uint32_t)(ft >> 32)); return 1;
}
FN(c_FormatDT) { uint32_t cap = a[5]; return cap ? wr_str(w, a[4], cap, "1998-01-01") + 1 : 11; }
FN(c_CharUpperBuffA) { uint32_t i; for (i = 0; i < a[1]; i++) WR8(a[0] + i, (uint8_t)toupper(RD8(a[0] + i))); return a[1]; }
/* IsCharAlpha/AlphaNumeric/Upper/Lower: Windows-1252 letters for A, Latin-1 for W */
static int ch_alpha(uint32_t c) { return (c < 128 && isalpha((int)c)) || (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7) || c == 0x8A || c == 0x8C || c == 0x8E || c == 0x9A || c == 0x9C || c == 0x9E || c == 0x9F; }
FN(c_IsCharAlpha) { UNUSED; return (uint32_t)ch_alpha(a[0] & 0xFFFF); }
FN(c_IsCharAlphaNumeric) { UNUSED; return (uint32_t)(ch_alpha(a[0] & 0xFFFF) || ((a[0] & 0xFFFF) >= '0' && (a[0] & 0xFFFF) <= '9')); }
FN(c_IsCharUpper) { uint32_t c = a[0] & 0xFFFF; UNUSED; return (uint32_t)((c < 128 && isupper((int)c)) || (c >= 0xC0 && c <= 0xDE && c != 0xD7)); }
FN(c_IsCharLower) { uint32_t c = a[0] & 0xFFFF; UNUSED; return (uint32_t)((c < 128 && islower((int)c)) || (c >= 0xDF && c <= 0xFF && c != 0xF7)); }
FN(c_CharLowerBuffW) { uint32_t i; for (i = 0; i < a[1]; i++) { uint16_t ch = x86_rd16(C, a[0] + 2 * i); if (ch < 128) x86_wr16(C, a[0] + 2 * i, (uint16_t)tolower(ch)); } return a[1]; }
FN(c_CharUpperBuffW) { uint32_t i; for (i = 0; i < a[1]; i++) { uint16_t ch = x86_rd16(C, a[0] + 2 * i); if (ch < 128) x86_wr16(C, a[0] + 2 * i, (uint16_t)toupper(ch)); } return a[1]; }
/* EnumFontFamiliesExW(hdc, LOGFONTW *, proc, lparam, flags): the asked face (Arial without one),
   once, as a TrueType font with ENUMLOGFONTEXW and NEWTEXTMETRICEXW */
FN(c_EnumFontFamiliesExW) {
    uint32_t lf = qw_alloc(w, 92 + 64 * 2 + 32 * 2 + 32 * 2), tm = qw_alloc(w, 120), i, r;
    if (!lf || !tm) return 0;
    for (i = 0; i < 348u; i += 4u) WR32(lf + i, 0);
    for (i = 0; i < 120u; i += 4u) WR32(tm + i, 0);
    WR32(lf, 16); WR32(lf + 16, 400);
    if (a[1] && x86_rd16(C, a[1] + 28)) { for (i = 0; i < 31; i++) { uint16_t ch = x86_rd16(C, a[1] + 28 + i * 2); x86_wr16(C, lf + 28 + i * 2, ch); if (!ch) break; } x86_wr8(C, lf + 23, x86_rd8(C, a[1] + 23)); }
    else { const char *f = "Arial"; for (i = 0; f[i]; i++) x86_wr16(C, lf + 28 + i * 2, (uint8_t)f[i]); }
    for (i = 0; i < 32; i++) { uint16_t ch = x86_rd16(C, lf + 28 + i * 2); x86_wr16(C, lf + 92 + i * 2, ch); if (!ch) break; }   /* elfFullName */
    WR32(tm, 16); WR32(tm + 4, 13); WR32(tm + 8, 3); WR32(tm + 20, 7); WR32(tm + 24, 14); WR32(tm + 28, 400);
    r = qw_call(w, a[2], 4, lf, tm, 4, a[3]);
    qw_free(w, lf); qw_free(w, tm);
    return r;
}
/* EnumFontsW / EnumFontFamiliesW (hdc, face or NULL, proc, lparam): as EnumFontFamiliesExW with a
   LOGFONTW naming the face. */
FN(c_EnumFontFamiliesW) {
    uint32_t lf = qw_alloc(w, 92), b[5], i, r;
    if (!lf) return 0;
    for (i = 0; i < 92u; i += 4u) WR32(lf + i, 0);
    WR8(lf + 23, 1);                                            /* DEFAULT_CHARSET */
    if (a[1]) for (i = 0; i < 31; i++) { uint16_t ch = x86_rd16(C, a[1] + i * 2); x86_wr16(C, lf + 28 + i * 2, ch); if (!ch) break; }
    b[0] = a[0]; b[1] = lf; b[2] = a[2]; b[3] = a[3]; b[4] = 0;
    r = c_EnumFontFamiliesExW(w, b);
    qw_free(w, lf);
    return r;
}
FN(c_CharLowerBuffA) { uint32_t i; for (i = 0; i < a[1]; i++) WR8(a[0] + i, (uint8_t)tolower(RD8(a[0] + i))); return a[1]; }
FN(c_CharToOemA) {
    uint32_t i = 0;
    for (;; i++) { uint8_t ch = (uint8_t)RD8(a[0] + i); WR8(a[1] + i, ch); if (!ch) break; }
    return 1;
}
/* SendMessageTimeout (hwnd, msg, wp, lp, flags, timeout, &result): a broadcast (Wise setups
   announce WM_SETTINGCHANGE) reaches no other program; otherwise a plain SendMessage. */
static uint32_t send_timeout(qwin *w, uint32_t *a, const char *send)
{
    uint32_t r = 0;
    if (a[0] != 0xFFFFu && a[0]) r = call_api(w, "user32", send, a);
    if (a[6]) WR32(a[6], r);
    return 1;
}
FN(c_SendMessageTimeoutA) { return send_timeout(w, a, "SendMessageA"); }
FN(c_SendMessageTimeoutW) { return send_timeout(w, a, "SendMessageW"); }
/* SendNotifyMessage: sent at once (a window of this process is always on the calling thread's
 * queue here); a broadcast or a window of another process is not reached and still succeeds. */
static uint32_t send_notify(qwin *w, uint32_t *a, const char *send)
{
    if (a[0] != 0xFFFFu && a[0]) call_api(w, "user32", send, a);
    return 1;
}
/* PathFindOnPath (file, dirs or NULL): the file in one of the NULL-terminated directories, else
   along the search path; found, the buffer receives the full path. */
static uint32_t path_find_on_path(qwin *w, uint32_t *a, int wide)
{
    uint32_t buf = qw_alloc(w, 1040), b[6], i, d, k, n, r = 0;
    if (!buf) return 0;
    for (i = 0; a[1] && (d = RD32(a[1] + i * 4)) && !r; i++) {
        for (n = 0, k = 0; n < 250; n++, k++) { uint32_t ch = wide ? x86_rd16(C, d + n * 2) : RD8(d + n); if (!ch) break; WR8(buf + k, (uint8_t)(ch < 256 ? ch : '?')); }
        if (k && RD8(buf + k - 1) != '\\') WR8(buf + k++, '\\');
        for (n = 0; k < 1030; n++, k++) { uint32_t ch = wide ? x86_rd16(C, a[0] + n * 2) : RD8(a[0] + n); WR8(buf + k, (uint8_t)(ch < 256 ? ch : '?')); if (!ch) break; }
        b[0] = buf;
        if (call_api(w, "kernel32", "GetFileAttributesA", b) != 0xFFFFFFFFu) r = 1;
    }
    if (!r) {
        uint32_t nm = buf + 520;
        for (n = 0; n < 500; n++) { uint32_t ch = wide ? x86_rd16(C, a[0] + n * 2) : RD8(a[0] + n); WR8(nm + n, (uint8_t)(ch < 256 ? ch : '?')); if (!ch) break; }
        b[0] = 0; b[1] = nm; b[2] = 0; b[3] = 260; b[4] = buf; b[5] = 0;
        n = call_api(w, "kernel32", "SearchPathA", b);
        r = n && n < 260;
        if (!r) {                                   /* a system DLL that QRX provides itself */
            char nm8[64];
            extern int qw_is_hle_dll(const char *dll);
            for (n = 0; n < 63 && (nm8[n] = (char)RD8(nm + n)); n++) ;
            nm8[n] = 0;
            if (!strchr(nm8, '\\') && qw_is_hle_dll(nm8)) {
                b[0] = buf; b[1] = 200;
                n = call_api(w, "kernel32", "GetSystemDirectoryA", b);
                if (n && n < 200) {
                    WR8(buf + n++, '\\');
                    for (k = 0; nm8[k]; k++) WR8(buf + n + k, (uint8_t)nm8[k]);
                    WR8(buf + n + k, 0);
                    r = 1;
                }
            }
        }
    }
    if (r) for (n = 0;; n++) { uint8_t ch = (uint8_t)RD8(buf + n); if (wide) x86_wr16(C, a[0] + n * 2, ch); else WR8(a[0] + n, ch); if (!ch || n >= 259) break; }
    qw_free(w, buf);
    return r;
}
FN(c_PathFindOnPathA) { return path_find_on_path(w, a, 0); }
FN(c_PathFindOnPathW) { return path_find_on_path(w, a, 1); }
/* PROPVARIANT (vt at 0, value at 8): PropVariantCopy duplicates strings, CLSIDs and blobs with
   CoTaskMemAlloc and AddRefs interfaces; PropVariantClear frees or releases them. */
static uint32_t pv_dup(qwin *w, uint32_t src, uint32_t n)
{
    uint32_t d = qw_alloc(w, n ? n : 1), i;
    if (d) for (i = 0; i < n; i++) WR8(d + i, RD8(src + i));
    return d;
}
static void pv_com(qwin *w, uint32_t obj, int slot)
{
    if (obj) qw_call(w, RD32(RD32(obj) + (uint32_t)slot * 4u), 1, obj, 0, 0, 0);
}
FN(c_PropVariantCopy) {
    uint32_t i, p, n, vt = x86_rd16(C, a[1]);
    for (i = 0; i < 16; i += 4) WR32(a[0] + i, RD32(a[1] + i));
    p = RD32(a[1] + 8);
    switch (vt) {
    case 30: if (p) { for (n = 0; RD8(p + n); n++) ; WR32(a[0] + 8, pv_dup(w, p, n + 1)); } break;               /* VT_LPSTR */
    case 31: if (p) { for (n = 0; x86_rd16(C, p + n); n += 2) ; WR32(a[0] + 8, pv_dup(w, p, n + 2)); } break;   /* VT_LPWSTR */
    case 8: if (p) { n = RD32(p - 4); { uint32_t d = pv_dup(w, p - 4, n + 6); WR32(a[0] + 8, d ? d + 4 : 0); } } break;   /* VT_BSTR */
    case 72: if (p) WR32(a[0] + 8, pv_dup(w, p, 16)); break;                                                     /* VT_CLSID */
    case 65: if (RD32(a[1] + 12)) WR32(a[0] + 12, pv_dup(w, RD32(a[1] + 12), RD32(a[1] + 8))); break;           /* VT_BLOB */
    case 9: case 13: pv_com(w, p, 1); break;                                                                       /* AddRef */
    default: break;
    }
    return 0;
}
FN(c_PropVariantClear) {
    uint32_t i, vt, p;
    if (!a[0]) return 0;
    vt = x86_rd16(C, a[0]); p = RD32(a[0] + 8);
    switch (vt) {
    case 30: case 31: case 72: if (p) qw_free(w, p); break;
    case 8: if (p) qw_free(w, p - 4); break;
    case 65: if (RD32(a[0] + 12)) qw_free(w, RD32(a[0] + 12)); break;
    case 9: case 13: pv_com(w, p, 2); break;
    default: break;
    }
    for (i = 0; i < 16; i += 4) WR32(a[0] + i, 0);
    return 0;
}
/* Image lists keep their icon size and image count only; nothing is drawn from them. Handles
   are small numbers (index + 1). ImageList_Read takes the size and count from the ILHEAD at the
   start of the stream (Delphi forms read theirs from the form resource). */
static struct { uint16_t cx, cy; int n, used; } iml[256];
static uint32_t iml_new(int cx, int cy, int n)
{
    int i;
    for (i = 0; i < 256; i++) if (!iml[i].used) { iml[i].used = 1; iml[i].cx = (uint16_t)cx; iml[i].cy = (uint16_t)cy; iml[i].n = n; return (uint32_t)i + 1; }
    return 1;
}
#define IML(h) ((h) >= 1 && (h) <= 256 ? &iml[(h) - 1] : &iml[0])
FN(c_ImageList_Create) { return iml_new((int)a[0], (int)a[1], 0); }
FN(c_ImageList_Destroy) { if (a[0] >= 1 && a[0] <= 256) IML(a[0])->used = 0; return 1; }
FN(c_ImageList_Add) { return a[0] ? (uint32_t)(IML(a[0])->n++) : 0xFFFFFFFFu; }
FN(c_ImageList_Remove) { if ((int32_t)a[1] < 0) IML(a[0])->n = 0; else if (IML(a[0])->n) IML(a[0])->n--; return 1; }
FN(c_ImageList_GetImageCount) { return (uint32_t)IML(a[0])->n; }
FN(c_ImageList_SetImageCount) { IML(a[0])->n = (int)a[1]; return 1; }
FN(c_ImageList_GetIconSize) { if (a[1]) WR32(a[1], IML(a[0])->cx); if (a[2]) WR32(a[2], IML(a[0])->cy); return 1; }
FN(c_ImageList_SetIconSize) { IML(a[0])->cx = (uint16_t)a[1]; IML(a[0])->cy = (uint16_t)a[2]; IML(a[0])->n = 0; return 1; }
FN(c_ImageList_Read) {
    uint32_t buf = qw_alloc(w, 32), got = 0, h;
    if (!buf || !a[0]) return 0;
    WR32(buf + 28, 0);
    qw_call(w, RD32(RD32(a[0]) + 3u * 4u), 4, a[0], buf, 28, buf + 28);   /* IStream::Read */
    got = RD32(buf + 28);
    if (got < 28 || x86_rd16(C, buf) != 0x4C49) { qw_free(w, buf); return iml_new(16, 16, 0); }
    h = iml_new(x86_rd16(C, buf + 10), x86_rd16(C, buf + 12), x86_rd16(C, buf + 4));
    qw_free(w, buf);
    return h;
}
/* ImageList_LoadImageA/W(hinst, name, cx, grow, mask, type, flags): as many cx wide images as
   the bitmap holds (MFC's CToolBar::LoadToolBar, CImageList::Create(nBitmapID, ...)) */
static uint32_t iml_load(qwin *w, uint32_t *a, int wide)
{
    uint32_t li[6], go[3], buf, hbm, n = 1, cy = a[2];
    li[0] = a[0]; li[1] = a[1]; li[2] = a[5]; li[3] = 0; li[4] = 0; li[5] = a[6] & ~0x10u;   /* not LR_LOADFROMFILE */
    if (a[6] & 0x10u) li[5] = a[6];
    hbm = call_api(w, "user32", wide ? "LoadImageW" : "LoadImageA", li);
    if (!hbm) return 0;
    buf = qw_alloc(w, 32);
    go[0] = hbm; go[1] = 24; go[2] = buf;
    if (buf && call_api(w, "gdi32", "GetObjectA", go)) {
        uint32_t bw = RD32(buf + 4), bh = RD32(buf + 8);
        if (!a[2] && bh) a[2] = bh;
        if (a[2]) n = bw / a[2];
        cy = bh;
    }
    if (buf) qw_free(w, buf);
    return iml_new((int)a[2], (int)cy, (int)(n ? n : 1));
}
FN(c_ImageList_LoadImageA) { return iml_load(w, a, 0); }
FN(c_ImageList_LoadImageW) { return iml_load(w, a, 1); }
FN(c_ImageList_Duplicate) { return iml_new(IML(a[0])->cx, IML(a[0])->cy, IML(a[0])->n); }
FN(c_SendNotifyMessageA) { return send_notify(w, a, "SendMessageA"); }
FN(c_SendNotifyMessageW) { return send_notify(w, a, "SendMessageW"); }
/* Flat scroll bars (comctl32): drawn as ordinary scroll bars, as Wine does. */
FN(c_FlatSB_SetScrollInfo) { return call_api(w, "user32", "SetScrollInfo", a); }
FN(c_FlatSB_GetScrollInfo) { return call_api(w, "user32", "GetScrollInfo", a); }
FN(c_FlatSB_SetScrollPos) { return call_api(w, "user32", "SetScrollPos", a); }
FN(c_FlatSB_GetScrollPos) { return call_api(w, "user32", "GetScrollPos", a); }
FN(c_FlatSB_SetScrollRange) { return call_api(w, "user32", "SetScrollRange", a); }
FN(c_FlatSB_GetScrollRange) { return call_api(w, "user32", "GetScrollRange", a); }
FN(c_FlatSB_ShowScrollBar) { return call_api(w, "user32", "ShowScrollBar", a); }
FN(c_FlatSB_EnableScrollBar) { return call_api(w, "user32", "EnableScrollBar", a); }
FN(c_FlatSB_GetScrollProp) { if (a[2]) WR32(a[2], 0); (void)w; return 1; }
/* CharToOemBuff/OemToCharBuff: the same copy for a counted buffer. */
FN(c_CharToOemBuffA) { uint32_t i; for (i = 0; i < a[2]; i++) WR8(a[1] + i, RD8(a[0] + i)); (void)w; return 1; }
/* Only MM_TEXT is kept, so window and viewport extents are 1:1 and the origins 0,0. */
FN(c_GetExtEx1) { if (a[1]) { WR32(a[1], 1); WR32(a[1] + 4, 1); } (void)w; return 1; }
/* DrawTextEx is DrawText; the DRAWTEXTPARAMS margins and tab length are left out. */
FN(c_DrawTextExA) { uint32_t b[5]; b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = a[3]; b[4] = a[4]; return call_api(w, "user32", "DrawTextA", b); }
FN(c_DrawTextExW) { uint32_t b[5]; b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = a[3]; b[4] = a[4]; return call_api(w, "user32", "DrawTextW", b); }
FN(c_GetKeyNameTextA) { return wr_str(w, a[1], a[2], "KEY"); }
FN(c_GetWindowThreadProcessId) { if (a[1]) WR32(a[1], 0x100); (void)w; return 0x104; }

/* ================================================================ advpack: INF installs
 * The INF engine of IExpress packages (wextract calls advpack!DoInfInstall) and of programs that
 * install with LaunchINFSection/RunSetupCommand. The real ADVPACK.DLL of Windows 95 hands the
 * work to the 16-bit SETUPX through W95INF32.DLL's flat thunks (ThunkConnect32), which this
 * runtime has not got; so it is done here: CustomDestination, DestinationDirs with their LDIDs,
 * CopyFiles, AddReg and DelReg. UpdateInis (Start menu links) and Run*Commands are logged. */
#define INF_MAXSEC 256
typedef struct { char name[64]; char **line; int n; } infsec;
typedef struct { infsec s[INF_MAXSEC]; int n; char ldid[16][2][300]; int nldid; char src[300]; } inffile;

static char *inf_trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}
static infsec *inf_sec(inffile *f, const char *name)
{
    int i;
    for (i = 0; i < f->n; i++) if (!strcasecmp(f->s[i].name, name)) return &f->s[i];
    return NULL;
}
static int inf_load(inffile *f, const char *host)
{
    FILE *fp = fopen(host, "rb");
    char l[1024];
    infsec *cur = NULL;
    if (!fp) return 0;
    while (fgets(l, sizeof(l), fp)) {
        char *s = l, *p;
        int q = 0;
        for (p = s; *p; p++) { if (*p == '"') q = !q; else if (*p == ';' && !q) { *p = 0; break; } }
        s = inf_trim(s);
        if (!*s) continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (!e) continue;
            *e = 0;
            cur = inf_sec(f, inf_trim(s + 1));
            if (!cur && f->n < INF_MAXSEC) { cur = &f->s[f->n++]; snprintf(cur->name, sizeof(cur->name), "%s", inf_trim(s + 1)); }
            continue;
        }
        if (!cur) continue;
        cur->line = (char **)realloc(cur->line, sizeof(char *) * (size_t)(cur->n + 1));
        cur->line[cur->n++] = strdup(s);
    }
    fclose(fp);
    return 1;
}
static void inf_free(inffile *f)
{
    int i, k;
    for (i = 0; i < f->n; i++) { for (k = 0; k < f->s[i].n; k++) free(f->s[i].line[k]); free(f->s[i].line); }
}
/* key = value: the key part (empty when the line has no '=') */
static const char *inf_val(const char *line, char *key, size_t kn)
{
    const char *eq = strchr(line, '=');
    if (!eq || (strchr(line, '"') && strchr(line, '"') < eq)) { if (kn) key[0] = 0; return line; }
    snprintf(key, kn, "%.*s", (int)(eq - line), line);
    { char *k = inf_trim(key); memmove(key, k, strlen(k) + 1); }
    eq++;
    while (*eq == ' ' || *eq == '\t') eq++;
    return eq;
}
static const char *inf_ldid(qwin *w, inffile *f, long id, char *buf, size_t n)
{
    int i;
    char num[16];
    snprintf(num, sizeof(num), "%ld", id);
    for (i = 0; i < f->nldid; i++) if (!strcmp(f->ldid[i][0], num)) return f->ldid[i][1];
    switch (id) {
    case 1: return f->src;
    case 10: snprintf(buf, n, "C:\\WINDOWS"); return buf;
    case 11: snprintf(buf, n, "C:\\WINDOWS\\SYSTEM"); return buf;
    case 17: snprintf(buf, n, "C:\\WINDOWS\\INF"); return buf;
    case 18: snprintf(buf, n, "C:\\WINDOWS\\HELP"); return buf;
    case 20: snprintf(buf, n, "C:\\WINDOWS\\FONTS"); return buf;
    case 24: case 30: snprintf(buf, n, "C:"); return buf;
    case 25: snprintf(buf, n, "C:\\WINDOWS"); return buf;
    default: break;
    }
    (void)w;
    snprintf(buf, n, "C:\\WINDOWS");
    return buf;
}
/* %strings% and %ldid% in place */
static void inf_subst(qwin *w, inffile *f, const char *in, char *out, size_t n)
{
    size_t o = 0;
    while (*in && o + 1 < n) {
        const char *e;
        if (*in == '%' && (e = strchr(in + 1, '%')) != NULL) {
            char name[128], buf[300];
            const char *v = NULL;
            infsec *st = inf_sec(f, "Strings");
            int i;
            snprintf(name, sizeof(name), "%.*s", (int)(e - in - 1), in + 1);
            if (!name[0]) v = "%";
            else if (isdigit((unsigned char)name[0])) v = inf_ldid(w, f, strtol(name, NULL, 10), buf, sizeof(buf));
            else for (i = 0; st && i < st->n; i++) {
                char k[128];
                const char *val = inf_val(st->line[i], k, sizeof(k));
                if (!strcasecmp(k, name)) { snprintf(buf, sizeof(buf), "%s", val); v = buf; break; }
            }
            if (v) {
                char tmp[300];
                size_t L;
                snprintf(tmp, sizeof(tmp), "%s", v);
                L = strlen(tmp);
                if (L >= 2 && tmp[0] == '"' && tmp[L - 1] == '"') { tmp[L - 1] = 0; memmove(tmp, tmp + 1, L - 1); }
                for (i = 0; tmp[i] && o + 1 < n; i++) out[o++] = tmp[i];
                in = e + 1;
                continue;
            }
        }
        out[o++] = *in++;
    }
    out[o] = 0;
}
/* comma fields, quotes removed; returns the count */
static int inf_fields(qwin *w, inffile *f, const char *line, char fld[][300], int max)
{
    char s[1024];
    int n = 0, q = 0;
    size_t o = 0;
    const char *p;
    inf_subst(w, f, line, s, sizeof(s));
    for (p = s;; p++) {
        if (*p == '"') { q = !q; continue; }
        if ((*p == ',' && !q) || !*p) {
            if (n < max) { fld[n][o < 300 ? o : 299] = 0; { char *t = inf_trim(fld[n]); memmove(fld[n], t, strlen(t) + 1); } n++; }
            o = 0;
            if (!*p) break;
            continue;
        }
        if (n < max && o < 299) fld[n][o++] = *p;
    }
    return n;
}
static const char *inf_key(infsec *s, const char *key, char *k, size_t kn)
{
    int i;
    for (i = 0; s && i < s->n; i++) { const char *v = inf_val(s->line[i], k, kn); if (!strcasecmp(k, key)) return v; }
    return NULL;
}
static void inf_mkdirs(qwin *w, const char *win)
{
    char part[600], host[1200];
    size_t i;
    for (i = 0; win[i] && i < sizeof(part) - 1; i++) {
        part[i] = win[i];
        if ((win[i] == '\\' || win[i] == '/') && i > 2) { part[i] = 0; qw_fs_map(w, part, host, sizeof(host)); mkdir(host, 0777); part[i] = '\\'; }
    }
    part[i] = 0;
    qw_fs_map(w, part, host, sizeof(host));
    mkdir(host, 0777);
}
/* the folder a CopyFiles section goes to */
static void inf_destdir(qwin *w, inffile *f, const char *sec, char *out, size_t n)
{
    char k[128], fld[2][300], buf[300];
    const char *v = inf_key(inf_sec(f, "DestinationDirs"), sec, k, sizeof(k));
    if (!v) v = inf_key(inf_sec(f, "DestinationDirs"), "DefaultDestDir", k, sizeof(k));
    if (!v) { snprintf(out, n, "C:\\WINDOWS"); return; }
    memset(fld, 0, sizeof(fld));
    if (inf_fields(w, f, v, fld, 2) >= 2 && fld[1][0]) snprintf(out, n, "%s\\%s", inf_ldid(w, f, strtol(fld[0], NULL, 10), buf, sizeof(buf)), fld[1]);
    else snprintf(out, n, "%s", inf_ldid(w, f, strtol(fld[0], NULL, 10), buf, sizeof(buf)));
}
static int inf_copy(qwin *w, inffile *f, const char *srcname, const char *dstwin)
{
    char sh[1200], dh[1200], dirh[1200], want[260];
    DIR *d;
    struct dirent *e;
    FILE *in, *out;
    int ok = 0;
    snprintf(want, sizeof(want), "%s", srcname);
    qw_fs_map(w, f->src, dirh, sizeof(dirh));
    sh[0] = 0;
    if ((d = opendir(dirh)) != NULL) {
        while ((e = readdir(d)) != NULL) if (!strcasecmp(e->d_name, want)) { snprintf(sh, sizeof(sh), "%s/%s", dirh, e->d_name); break; }
        closedir(d);
    }
    if (!sh[0]) { qw_log(w, "advpack: %s not in the source folder", want); return 0; }
    qw_fs_map(w, dstwin, dh, sizeof(dh));
    if ((in = fopen(sh, "rb")) != NULL) {
        if ((out = fopen(dh, "wb")) != NULL) {
            char buf[65536];
            size_t k;
            while ((k = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, k, out);
            fclose(out);
            ok = 1;
        }
        fclose(in);
    }
    if (!ok) qw_log(w, "advpack: cannot copy %s to %s", want, dstwin);
    return ok;
}
static void inf_copyfiles(qwin *w, inffile *f, const char *list)
{
    char fld[32][300];
    int n = inf_fields(w, f, list, fld, 32), i, k, copied = 0;
    for (i = 0; i < n; i++) {
        char dir[600], dst[900], lf[4][300];
        infsec *s;
        if (!fld[i][0]) continue;
        if (fld[i][0] == '@') {                  /* one file to DefaultDestDir */
            inf_destdir(w, f, "DefaultDestDir", dir, sizeof(dir));
            inf_mkdirs(w, dir);
            snprintf(dst, sizeof(dst), "%s\\%s", dir, fld[i] + 1);
            copied += inf_copy(w, f, fld[i] + 1, dst);
            continue;
        }
        s = inf_sec(f, fld[i]);
        if (!s) { qw_log(w, "advpack: no section [%s]", fld[i]); continue; }
        inf_destdir(w, f, fld[i], dir, sizeof(dir));
        inf_mkdirs(w, dir);
        for (k = 0; k < s->n; k++) {
            int m;
            memset(lf, 0, sizeof(lf));
            m = inf_fields(w, f, s->line[k], lf, 4);
            if (m < 1 || !lf[0][0]) continue;
            snprintf(dst, sizeof(dst), "%s\\%s", dir, lf[0]);
            copied += inf_copy(w, f, m >= 2 && lf[1][0] ? lf[1] : lf[0], dst);
        }
    }
    qw_log(w, "advpack: CopyFiles=%s: %d files", list, copied);
}
static void inf_reg_key(const char *root, const char *sub, char *out, size_t n)
{
    const char *r = !strcasecmp(root, "HKLM") ? "hklm" : !strcasecmp(root, "HKCU") ? "hkcu" : !strcasecmp(root, "HKCR") ? "hkcr" : !strcasecmp(root, "HKU") ? "hku" : NULL;
    if (!r) { out[0] = 0; return; }
    if (sub[0]) snprintf(out, n, "%s\\%s", r, sub); else snprintf(out, n, "%s", r);
    key_lower(out);
}
static void inf_addreg(qwin *w, inffile *f, const char *list, int del)
{
    char secs[16][300];
    int ns = inf_fields(w, f, list, secs, 16), i, k, done = 0;
    reg_load();
    for (i = 0; i < ns; i++) {
        infsec *s = inf_sec(f, secs[i]);
        for (k = 0; s && k < s->n; k++) {
            char fld[24][300], key[400];
            int m, j;
            uint32_t fl;
            memset(fld, 0, sizeof(fld));
            m = inf_fields(w, f, s->line[k], fld, 24);
            if (m < 2) continue;
            inf_reg_key(fld[0], fld[1], key, sizeof(key));
            if (!key[0]) continue;
            key_known(key);
            if (m < 3) continue;
            if (del) { qval *v = val_find(key, fld[2]); if (v) { v->type = 0; v->size = 0; } done++; continue; }
            fl = m >= 4 ? (uint32_t)strtoul(fld[3], NULL, 0) : 0;
            if ((fl & 2u) && val_find(key, fld[2])) continue;               /* NOCLOBBER */
            if (fl & 1u) {                                                   /* binary, 0x10001 = DWORD */
                uint8_t b[32];
                int nb = 0;
                for (j = 4; j < m && nb < 32; j++) b[nb++] = (uint8_t)strtoul(fld[j], NULL, 16);
                val_set(key, fld[2], (fl & 0x10000u) ? 4u : 3u, b, (uint32_t)nb);
            } else {
                const char *v = m >= 5 ? fld[4] : "";
                val_set(key, fld[2], (fl & 0x20000u) ? 2u : 1u, (const uint8_t *)v, (uint32_t)strlen(v) + 1);
            }
            done++;
        }
    }
    reg_save();
    qw_log(w, "advpack: %s=%s: %d values", del ? "DelReg" : "AddReg", list, done);
}
/* CustomDestination: the folder from the registry if a value names it, else the default. No
   prompt: the default is taken as a user would by pressing Enter. */
static void inf_customdest(qwin *w, inffile *f, const char *list)
{
    char secs[8][300];
    int ns = inf_fields(w, f, list, secs, 8), i, k;
    for (i = 0; i < ns; i++) {
        infsec *s = inf_sec(f, secs[i]);
        for (k = 0; s && k < s->n && f->nldid < 16; k++) {
            char key[64], fld[3][300], path[300] = "";
            const char *v = inf_val(s->line[k], key, sizeof(key));
            infsec *ps;
            int j;
            if (!key[0]) continue;
            memset(fld, 0, sizeof(fld));
            inf_fields(w, f, v, fld, 3);
            ps = inf_sec(f, fld[0]);
            for (j = 0; ps && j < ps->n && !path[0]; j++) {
                char pf[6][300], rk[400], val[300];
                int m;
                memset(pf, 0, sizeof(pf));
                m = inf_fields(w, f, ps->line[j], pf, 6);
                if (m >= 3) { inf_reg_key(pf[0], pf[1], rk, sizeof(rk)); if (rk[0] && qw_reg_get_str(rk, pf[2], val, sizeof(val)) && val[0]) snprintf(path, sizeof(path), "%s", val); }
                if (!path[0] && j == ps->n - 1 && m >= 5) snprintf(path, sizeof(path), "%s", pf[4]);
            }
            if (!path[0]) continue;
            snprintf(f->ldid[f->nldid][0], 300, "%s", key);
            snprintf(f->ldid[f->nldid][1], 300, "%s", path);
            f->nldid++;
            qw_log(w, "advpack: LDID %s is %s", key, path);
        }
    }
}
static uint32_t inf_install(qwin *w, const char *infwin, const char *srcwin, const char *section)
{
    static inffile f;
    char host[1200], k[64], win[600];
    infsec *s;
    const char *v;
    int i;
    inf_free(&f);
    memset(&f, 0, sizeof(f));
    if (srcwin && srcwin[0]) snprintf(f.src, sizeof(f.src), "%s", srcwin);
    else { const char *b = strrchr(infwin, '\\'); snprintf(f.src, sizeof(f.src), "%.*s", b ? (int)(b - infwin) : 0, infwin); }
    { size_t L = strlen(f.src); while (L > 3 && (f.src[L - 1] == '\\' || f.src[L - 1] == '/')) f.src[--L] = 0; }
    if (!strchr(infwin, '\\') && !strchr(infwin, ':')) snprintf(win, sizeof(win), "%s\\%s", f.src, infwin);
    else snprintf(win, sizeof(win), "%s", infwin);
    qw_fs_map(w, win, host, sizeof(host));
    if (!inf_load(&f, host)) { qw_log(w, "advpack: cannot read %s", win); return 0x80070002u; }
    if (!section || !section[0]) section = "DefaultInstall";
    s = inf_sec(&f, section);
    qw_log(w, "advpack: install [%s] of %s from %s", section, win, f.src);
    if (!s) return 0x80070002u;
    if ((v = inf_key(s, "CustomDestination", k, sizeof(k))) != NULL) inf_customdest(w, &f, v);
    for (i = 0; i < s->n; i++) {
        v = inf_val(s->line[i], k, sizeof(k));
        if (!strcasecmp(k, "CopyFiles")) inf_copyfiles(w, &f, v);
        else if (!strcasecmp(k, "AddReg")) inf_addreg(w, &f, v, 0);
        else if (!strcasecmp(k, "DelReg")) inf_addreg(w, &f, v, 1);
        else if (strcasecmp(k, "CustomDestination")) qw_log(w, "advpack: %s=%s left out", k, v);
    }
    return 0;
}
/* DoInfInstall(ADVPACKARGS *): hWnd, title, inf, source dir, section, OS version, flags */
FN(c_DoInfInstall) {
    char inf[600], src[600], sec[128];
    uint32_t p = a[0];
    if (!p) return 0x80070057u;
    rd_str(w, RD32(p + 8), inf, sizeof(inf));
    rd_str(w, RD32(p + 12), src, sizeof(src));
    if (RD32(p + 16)) rd_str(w, RD32(p + 16), sec, sizeof(sec)); else sec[0] = 0;
    return inf_install(w, inf, src, sec);
}
/* RunSetupCommand(hwnd, cmd, section, dir, title, phexe, flags, reserved): INFs only */
FN(c_RunSetupCommandA) {
    char cmd[600], dir[600], sec[128];
    size_t L;
    rd_str(w, a[1], cmd, sizeof(cmd));
    if (a[3]) rd_str(w, a[3], dir, sizeof(dir)); else dir[0] = 0;
    if (a[2]) rd_str(w, a[2], sec, sizeof(sec)); else sec[0] = 0;
    L = strlen(cmd);
    if (L < 4 || strcasecmp(cmd + L - 4, ".inf")) { qw_log(w, "advpack: RunSetupCommand %s not supported", cmd); return 0x80004001u; }
    return inf_install(w, cmd, dir, sec);
}
/* LaunchINFSection(hwnd, hinst, "file.inf,section,flags", show) */
FN(c_LaunchINFSectionA) {
    char cmd[700], *sec, *fl;
    rd_str(w, a[2], cmd, sizeof(cmd));
    sec = strchr(cmd, ',');
    if (sec) { *sec++ = 0; fl = strchr(sec, ','); if (fl) *fl = 0; }
    return inf_install(w, inf_trim(cmd), "", sec ? inf_trim(sec) : "") ? 1u : 0u;
}

/* ================================================================ multimedia */
FN(c_timeGetDevCaps) { WR32(a[0], 1); WR32(a[0] + 4, 1000000); return 0; }
FN(c_mciGetErrorStringA) { wr_str(w, a[1], a[2], "No MCI device"); return 1; }

/* mmio on file handles, with RIFF chunk navigation */
FN(c_mmioOpenA) {
    uint32_t h = lopen_mode(w, a[0], (a[2] & 3u) == 0 ? 0x80000000u : 0xC0000000u, (a[2] & 0x1000u) ? 2u : 3u);
    return h == 0xFFFFFFFFu ? 0 : h;
}
FN(c_mmioRead) { return c_lread(w, a); }
FN(c_mmioWrite) { return c_lwrite(w, a); }
FN(c_mmioSeek) { return c_llseek(w, a); }
/* MMCKINFO: ckid, cksize, fccType, dwDataOffset, dwFlags */
static uint32_t mm_tell(qwin *w, uint32_t h) { uint32_t b[4]; b[0] = h; b[1] = 0; b[2] = 0; b[3] = 1; return call_api(w, "kernel32", "SetFilePointer", b); }
static void mm_seek(qwin *w, uint32_t h, uint32_t pos) { uint32_t b[4]; b[0] = h; b[1] = pos; b[2] = 0; b[3] = 0; call_api(w, "kernel32", "SetFilePointer", b); }
static uint32_t mm_read(qwin *w, uint32_t h, uint32_t p, uint32_t n) { uint32_t b[3]; b[0] = h; b[1] = p; b[2] = n; return c_lread(w, b); }
FN(c_mmioDescend) {
    uint32_t h = a[0], ck = a[1], par = a[2], fl = a[3], end = par ? RD32(par + 12) + RD32(par + 4) : 0xFFFFFFFFu;
    uint32_t want_id = fl & 0x10u ? RD32(ck) : 0, want_ty = fl & 0x60u ? RD32(ck + 8) : 0;
    uint32_t find_riff = fl & 0x20u, find_list = fl & 0x40u;
    for (;;) {
        uint32_t pos = mm_tell(w, h), id, size, ty = 0;
        if (pos + 8 > end) return 0x103;        /* MMIOERR_CHUNKNOTFOUND */
        if (mm_read(w, h, ck, 8) != 8) return 0x103;
        id = RD32(ck); size = RD32(ck + 4);
        WR32(ck + 12, pos + 8);
        WR32(ck + 16, 0);
        if (id == 0x46464952u || id == 0x5453494Cu) {       /* RIFF, LIST */
            if (mm_read(w, h, ck + 8, 4) != 4) return 0x103;
            ty = RD32(ck + 8);              /* dwDataOffset stays at the form type */
        }
        if (!(fl & 0x70u)) return 0;
        if ((fl & 0x10u) && id == want_id) return 0;
        if (find_riff && id == 0x46464952u && ty == want_ty) return 0;
        if (find_list && id == 0x5453494Cu && ty == want_ty) return 0;
        mm_seek(w, h, pos + 8 + ((size + 1u) & ~1u));
    }
}
FN(c_mmioAscend) {
    uint32_t off = RD32(a[1] + 12), size = RD32(a[1] + 4);
    mm_seek(w, a[0], off + ((size + 1u) & ~1u));
    return 0;
}

/* Buffered mmio: mmioGetInfo hands out an I/O buffer the program walks with
   pchNext/pchEndRead, mmioAdvance refills it, mmioSetInfo syncs the file position.
   MMIOINFO: cchBuffer +20, pchBuffer +24, pchNext +28, pchEndRead +32, pchEndWrite +36,
   lBufOffset +40, lDiskOffset +44, hmmio +68. */
#define MM_BUF 16384u
static struct { uint32_t h, buf; } g_mmbuf[16];
static uint32_t mm_buffer(qwin *w, uint32_t h, int make) {
    int i, f = -1;
    for (i = 0; i < 16; i++) { if (g_mmbuf[i].h == h && g_mmbuf[i].buf) return g_mmbuf[i].buf; if (!g_mmbuf[i].buf && f < 0) f = i; }
    if (!make || f < 0) return 0;
    g_mmbuf[f].h = h; g_mmbuf[f].buf = qw_alloc(w, MM_BUF);
    return g_mmbuf[f].buf;
}
FN(c_mmioClose) {
    int i;
    for (i = 0; i < 16; i++) if (g_mmbuf[i].h == a[0] && g_mmbuf[i].buf) { qw_free(w, g_mmbuf[i].buf); g_mmbuf[i].h = 0; g_mmbuf[i].buf = 0; }
    qw_file_close(w, a[0]);
    return 0;
}
FN(c_mmioGetInfo) {
    uint32_t h = a[0], p = a[1], buf = mm_buffer(w, h, 1), pos = mm_tell(w, h), i;
    if (!p || !buf) return 11;  /* MMSYSERR_INVALPARAM */
    for (i = 0; i < 72; i += 4) WR32(p + i, 0);
    WR32(p + 20, MM_BUF); WR32(p + 24, buf); WR32(p + 28, buf); WR32(p + 32, buf); WR32(p + 36, buf + MM_BUF);
    WR32(p + 40, pos); WR32(p + 44, pos); WR32(p + 68, h);
    return 0;
}
FN(c_mmioAdvance) {
    uint32_t h = a[0], p = a[1], buf, pos, n;
    if (!p) return 0;
    buf = RD32(p + 24);
    pos = RD32(p + 40) + (RD32(p + 28) - buf);
    mm_seek(w, h, pos);
    n = mm_read(w, h, buf, RD32(p + 20));
    if (n == 0xFFFFFFFFu) n = 0;
    WR32(p + 40, pos); WR32(p + 28, buf); WR32(p + 32, buf + n); WR32(p + 44, pos + n);
    return 0;
}
FN(c_mmioSetInfo) {
    uint32_t p = a[1];
    if (p && RD32(p + 24)) mm_seek(w, a[0], RD32(p + 40) + (RD32(p + 28) - RD32(p + 24)));
    return 0;
}

/* waveOut goes to the host mixer as one looping voice over a ring in guest memory. */
#define WO_RING (1u << 19)
#define WO_MAXQ 64
typedef struct {
    int open;
    uint32_t cbtype, cb, inst, rate, ch, bits, ba, ring;
    uint64_t written, played;
    uint32_t q[WO_MAXQ];
    uint64_t qend[WO_MAXQ];
    int qn, playing, paused;
    uint32_t lastpos;
    uint64_t clock0;
} qwo;
static qwo g_wo[2];
#define WO_HANDLE 0x7E600000u
#define WO_VOICE_BASE 124u
int qw_ds_voice(qwin *w, uint32_t op, uint32_t voice, uint32_t mem, uint32_t size, uint32_t rate, uint32_t ch, uint32_t bits, int loop, uint32_t arg, uint32_t *pos, int *playing);
enum { DSV_START = 1, DSV_STOP, DSV_SET, DSV_POS, DSV_FREE };

static void wo_notify(qwin *w, uint32_t h, qwo *o, uint32_t msg, uint32_t p1)
{
    uint32_t args[5];
    int ok;
    switch (o->cbtype) {
    case 0x30000u:
        args[0] = h; args[1] = msg; args[2] = o->inst; args[3] = p1; args[4] = 0;
        x86_call(C, o->cb, 5, args, &ok);
        break;
    case 0x10000u: win_post(w, o->cb, msg, h, p1); break;
    case 0x50000u: { qsync *s = sync_of(o->cb); if (s) s->count = 1; break; }
    default: break;
    }
}
static int g_service_up;
static void service_main(qwin *w);
static void service_up(qwin *w) { if (!g_service_up) { g_service_up = 1; qw_thread_spawn_service(w, service_main); } }

static void wo_tick(qwin *w, int idx)
{
    qwo *o = &g_wo[idx];
    uint32_t pos = 0;
    int on = 0;
    if (!o->open || !o->playing) return;
    if (qw_ds_voice(w, DSV_POS, WO_VOICE_BASE + (uint32_t)idx, 0, 0, 0, 0, 0, 0, 0, &pos, &on)) {
        o->played += (uint64_t)((pos - o->lastpos) & (WO_RING - 1u));
        o->lastpos = pos;
    } else {
        o->played = (w->be->now(w) - o->clock0) * (uint64_t)o->rate * o->ba / 1000u;
    }
    while (o->qn && o->played >= o->qend[0]) {
        uint32_t hdr = o->q[0];
        int i;
        WR32(hdr + 16, (RD32(hdr + 16) & ~0x10u) | 1u);    /* DONE, not INQUEUE */
        for (i = 1; i < o->qn; i++) { o->q[i - 1] = o->q[i]; o->qend[i - 1] = o->qend[i]; }
        o->qn--;
        wo_notify(w, WO_HANDLE + (uint32_t)idx, o, 0x3BD, hdr);
    }
    if (!o->qn && o->played >= o->written) {
        qw_ds_voice(w, DSV_STOP, WO_VOICE_BASE + (uint32_t)idx, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
        o->playing = 0;
    }
}
FN(c_waveOutOpen) {
    uint32_t fmt = a[2], tag = RD16(fmt), flags = a[5], rate = RD32(fmt + 4), ch = RD16(fmt + 2), bits = RD16(fmt + 14);
    int i;
    qwo *o;
    if (tag != 1 || (bits != 8 && bits != 16) || (ch != 1 && ch != 2)) return 32;   /* WAVERR_BADFORMAT */
    if (flags & 1u) return 0;                                                       /* query only */
    for (i = 0; i < 2; i++) if (!g_wo[i].open) break;
    if (i == 2) return 4;                                                           /* MMSYSERR_ALLOCATED */
    o = &g_wo[i];
    if (!o->ring) o->ring = qw_alloc(w, WO_RING + 16);
    if (!o->ring) return 7;
    o->open = 1; o->cbtype = flags & 0x70000u; o->cb = a[3]; o->inst = a[4];
    o->rate = rate; o->ch = ch; o->bits = bits; o->ba = ch * bits / 8u;
    o->written = o->played = 0; o->qn = 0; o->playing = 0; o->lastpos = 0;
    if (a[0]) WR32(a[0], WO_HANDLE + (uint32_t)i);
    service_up(w);
    wo_notify(w, WO_HANDLE + (uint32_t)i, o, 0x3BB, 0);
    return 0;
}
FN(c_waveOutClose) {
    uint32_t i = a[0] - WO_HANDLE;
    if (i >= 2 || !g_wo[i].open) return 5;
    qw_ds_voice(w, DSV_FREE, WO_VOICE_BASE + i, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
    g_wo[i].open = 0;
    wo_notify(w, a[0], &g_wo[i], 0x3BC, 0);
    return 0;
}
FN(c_waveOutPrepareHeader) { WR32(a[1] + 16, RD32(a[1] + 16) | 2u); return 0; }
FN(c_waveOutUnprepareHeader) { WR32(a[1] + 16, RD32(a[1] + 16) & ~2u); return 0; }
static void wo_start(qwin *w, uint32_t i)
{
    qwo *o = &g_wo[i];
    o->playing = 1;
    o->clock0 = w->be->now(w) - (o->played * 1000u) / (o->rate * o->ba);
    o->lastpos = (uint32_t)(o->played & (WO_RING - 1u));
    qw_ds_voice(w, DSV_SET, WO_VOICE_BASE + i, o->ring, WO_RING, o->rate, o->ch, o->bits, 1, o->lastpos + 1u, NULL, NULL);
    qw_ds_voice(w, DSV_START, WO_VOICE_BASE + i, o->ring, WO_RING, o->rate, o->ch, o->bits, 1, 0, NULL, NULL);
}
FN(c_waveOutWrite) {
    uint32_t i = a[0] - WO_HANDLE, hdr = a[1], data, len, wp, n;
    qwo *o;
    if (i >= 2 || !g_wo[i].open) return 5;
    o = &g_wo[i];
    data = RD32(hdr); len = RD32(hdr + 4);
    if (o->qn >= WO_MAXQ || o->written + len > o->played + WO_RING - o->ba) {
        /* The ring holds half a second or more of data; beyond that the caller waits. */
        while (!w->exiting && (o->qn >= WO_MAXQ || o->written + len > o->played + WO_RING - o->ba)) {
            qw_thread_block(w, 2);
            wo_tick(w, (int)i);
        }
    }
    wp = (uint32_t)(o->written & (WO_RING - 1u));
    /* Guest pages do not lie next to each other in our memory: never copy past one. */
    for (n = 0; n < len; ) {
        uint8_t chunk[1024];
        uint32_t k = len - n, room = WO_RING - wp;
        if (k > sizeof(chunk)) k = (uint32_t)sizeof(chunk);
        if (k > room) k = room;
        x86_read_mem(C, data + n, chunk, k);
        x86_write_mem(C, o->ring + wp, chunk, k);
        n += k;
        wp = (wp + k) & (WO_RING - 1u);
    }
    o->written += len;
    WR32(hdr + 16, (RD32(hdr + 16) | 0x10u) & ~1u);
    o->q[o->qn] = hdr;
    o->qend[o->qn] = o->written;
    o->qn++;
    if (!o->playing && !o->paused) wo_start(w, i);
    return 0;
}
FN(c_waveOutReset) {
    uint32_t i = a[0] - WO_HANDLE;
    qwo *o;
    if (i >= 2 || !g_wo[i].open) return 5;
    o = &g_wo[i];
    qw_ds_voice(w, DSV_STOP, WO_VOICE_BASE + i, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
    o->playing = 0;
    o->played = o->written;
    while (o->qn) {
        uint32_t hdr = o->q[0];
        int k;
        WR32(hdr + 16, (RD32(hdr + 16) & ~0x10u) | 1u);
        for (k = 1; k < o->qn; k++) o->q[k - 1] = o->q[k];
        o->qn--;
        wo_notify(w, a[0], o, 0x3BD, hdr);
    }
    return 0;
}
FN(c_waveOutPause) { uint32_t i = a[0] - WO_HANDLE; if (i < 2) { g_wo[i].paused = 1; if (g_wo[i].playing) { qw_ds_voice(w, DSV_STOP, WO_VOICE_BASE + i, 0, 0, 0, 0, 0, 0, 0, NULL, NULL); g_wo[i].playing = 0; } } return 0; }
/* What was written during the pause starts now: Freddi Fish tests the sound card this way. */
FN(c_waveOutRestart) {
    uint32_t i = a[0] - WO_HANDLE;
    if (i < 2) {
        g_wo[i].paused = 0;
        if (g_wo[i].open && !g_wo[i].playing && g_wo[i].qn) wo_start(w, i);
    }
    return 0;
}
/* MMTIME: wType, then the value */
FN(c_waveOutGetPosition) {
    uint32_t i = a[0] - WO_HANDLE;
    qwo *o;
    if (i >= 2) return 5;
    o = &g_wo[i];
    wo_tick(w, (int)i);
    if (RD32(a[1]) == 2) WR32(a[1] + 4, (uint32_t)(o->played / o->ba));      /* TIME_SAMPLES */
    else { WR32(a[1], 4); WR32(a[1] + 4, (uint32_t)o->played); }             /* TIME_BYTES */
    return 0;
}
FN(c_waveOutGetDevCapsA) {
    uint32_t p = a[1], k;
    for (k = 0; k < a[2] && k < 52; k += 4) WR32(p + k, 0);
    WR16(p, 1); WR16(p + 2, 1); WR32(p + 4, 0x400);
    wr_str(w, p + 8, 32, "QRX Wave Out");
    WR32(p + 40, 0xFFF);                     /* every format up to 44 kHz 16 bit stereo */
    WR16(p + 44, 2);
    WR32(p + 48, 0x0C);
    return 0;
}
FN(c_waveOutGetDevCapsW) {               /* WAVEOUTCAPSW: szPname is WCHAR[32], so fields after it shift +32 */
    static const char nm[] = "QRX Wave Out";
    uint32_t p = a[1], k;
    for (k = 0; k < a[2] && k < 84; k += 4) WR32(p + k, 0);
    WR16(p, 1); WR16(p + 2, 1); WR32(p + 4, 0x400);
    for (k = 0; k < sizeof(nm); k++) WR16(p + 8 + k * 2u, (uint16_t)(uint8_t)nm[k]);
    WR32(p + 72, 0xFFF);                     /* dwFormats */
    WR16(p + 76, 2);                         /* wChannels */
    WR32(p + 80, 0x0C);                      /* dwSupport */
    return 0;
}
FN(c_waveOutGetID) { WR32(a[1], 0); (void)w; return 0; }

/* ================================================================ MCI cdaudio: the CD is a folder of track files
 * The audio CD a game asks for is a folder next to it: track02.wav, track03.wav ... (PCM WAV of any
 * rate, 8 or 16 bit, mono or stereo) or raw CD audio (44.1 kHz 16 bit stereo .raw/.bin/.cdr). The
 * folder is $QRX_CDAUDIO, else cdaudio, music or cd beside the program, else the program's own
 * folder. A track number without a file is a data track; with no files at all there is no CD,
 * as before. Playback streams 44.1 kHz stereo into a host mixer voice from the service thread. */
#define CD_DEV 1u
#define CD_RING (1u << 18)
#define CD_VOICE 126u
#define CD_MAXT 99
#define CD_FB 2352u                          /* bytes of one CD frame: 588 stereo samples */
typedef struct { char path[1024]; uint32_t start, frames, off, bytes, rate, ch, bits; int audio; } cdtrack;
static struct {
    int scanned, ntr, open, playing, paused, pending;
    uint32_t fmt, ring, hwnd, pos, to, from0, lastpos, endfill;
    uint64_t written, played, endbytes, clock0;
    cdtrack t[CD_MAXT + 1];
    FILE *f; int ftr;
    char alias[64];
} g_cd;

static int cd_wav(cdtrack *t)
{
    FILE *f = fopen(t->path, "rb");
    uint8_t h[12], c[8], fm[16];
    long p = 12;
    int ok = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    t->bytes = (uint32_t)ftell(f);
    t->off = 0; t->rate = 44100; t->ch = 2; t->bits = 16;
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        int fmt_ok = 0;
        while (fseek(f, p, SEEK_SET) == 0 && fread(c, 1, 8, f) == 8) {
            uint32_t n = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
            if (!memcmp(c, "fmt ", 4) && n >= 16 && fread(fm, 1, 16, f) == 16) {
                uint32_t tag = fm[0] | fm[1] << 8;
                t->ch = fm[2] | fm[3] << 8;
                t->rate = fm[4] | fm[5] << 8 | fm[6] << 16 | (uint32_t)fm[7] << 24;
                t->bits = fm[14] | fm[15] << 8;
                fmt_ok = (tag == 1 || tag == 0xFFFE) && (t->bits == 8 || t->bits == 16) && (t->ch == 1 || t->ch == 2) && t->rate >= 4000 && t->rate <= 96000;
            } else if (!memcmp(c, "data", 4)) {
                t->off = (uint32_t)p + 8;
                if (n > t->bytes - t->off) n = t->bytes - t->off;
                t->bytes = n;
                ok = fmt_ok;
                break;
            }
            p += 8 + ((n + 1u) & ~1u);
        }
    } else ok = 1;                           /* raw CD audio */
    fclose(f);
    if (!ok) return 0;
    t->frames = (uint32_t)((uint64_t)(t->bytes / (t->ch * t->bits / 8u)) * 75u / t->rate);
    return t->frames > 0;
}
static int cd_scan_dir(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d))) {
        char lo[256], ext[8] = "";
        int k, num = 0;
        cdtrack *t;
        for (k = 0; e->d_name[k] && k < 255; k++) lo[k] = (char)tolower((unsigned char)e->d_name[k]);
        lo[k] = 0;
        if (sscanf(lo, "track%d.%7s", &num, ext) != 2 || num < 1 || num > CD_MAXT) continue;
        if (strcmp(ext, "wav") && strcmp(ext, "raw") && strcmp(ext, "bin") && strcmp(ext, "cdr")) continue;
        t = &g_cd.t[num];
        if (t->audio) continue;
        snprintf(t->path, sizeof(t->path), "%s/%s", dir, e->d_name);
        if (!cd_wav(t)) continue;
        t->audio = 1;
        if (num > g_cd.ntr) g_cd.ntr = num;
        n++;
    }
    closedir(d);
    return n;
}
static void cd_scan(qwin *w)
{
    char base[1024], dir[1100];
    const char *env = getenv("QRX_CDAUDIO"), *sub[4] = { "cdaudio", "music", "cd", "" };
    char *sl;
    uint32_t at = 150;
    int i;
    if (g_cd.scanned) return;
    g_cd.scanned = 1;
    g_cd.ntr = 0;
    snprintf(base, sizeof(base), "%s", w->exe_path);
    sl = strrchr(base, '/');
    if (sl) *sl = 0; else strcpy(base, ".");
    if (env && *env) cd_scan_dir(env);
    for (i = 0; i < 4 && !g_cd.ntr; i++) {
        snprintf(dir, sizeof(dir), "%s%s%s", base, *sub[i] ? "/" : "", sub[i]);
        cd_scan_dir(dir);
    }
    for (i = 1; i <= g_cd.ntr; i++) {        /* the disc: data where no file is, 2 s gaps */
        cdtrack *t = &g_cd.t[i];
        if (!t->audio) t->frames = i == 1 ? 60u * 75u : 75u;
        t->start = at;
        at += t->frames + 150u;
    }
    if (g_cd.ntr) fprintf(stderr, "qrx-win32: CD audio: %d tracks from track files\n", g_cd.ntr);
}
static uint32_t cd_end(void) { cdtrack *t = &g_cd.t[g_cd.ntr]; return t->start + t->frames; }
static int cd_track_of(uint32_t abs) { int i; for (i = g_cd.ntr; i > 1; i--) if (abs >= g_cd.t[i].start) return i; return 1; }
/* Time formats: 0 milliseconds, 2 MSF, 10 TMSF */
static uint32_t cd_to_abs(uint32_t v, uint32_t fmt)
{
    if (fmt == 0) return v * 75u / 1000u;
    if (fmt == 2) return (v & 0xFF) * 4500u + ((v >> 8) & 0xFF) * 75u + ((v >> 16) & 0xFF);
    {
        uint32_t tr = v & 0xFF;
        if (tr < 1) tr = 1;
        if ((int)tr > g_cd.ntr) return cd_end();
        return g_cd.t[tr].start + ((v >> 8) & 0xFF) * 4500u + ((v >> 16) & 0xFF) * 75u + (v >> 24);
    }
}
static uint32_t cd_msf(uint32_t fr) { return fr / 4500u | (fr / 75u % 60u) << 8 | (fr % 75u) << 16; }
static uint32_t cd_from_abs(uint32_t abs, uint32_t fmt)
{
    int tr;
    if (fmt == 0) return (uint32_t)((uint64_t)abs * 1000u / 75u);
    if (fmt == 2) return cd_msf(abs);
    tr = cd_track_of(abs);
    return (uint32_t)tr | cd_msf(abs - g_cd.t[tr].start) << 8;
}
static uint32_t cd_len(uint32_t fr, uint32_t fmt) { return fmt == 0 ? (uint32_t)((uint64_t)fr * 1000u / 75u) : cd_msf(fr); }
static void cd_notify(qwin *w, uint32_t code) { if (g_cd.pending && g_cd.hwnd) win_post(w, g_cd.hwnd, 0x3B9, code, CD_DEV); g_cd.pending = 0; }
static uint32_t cd_now(qwin *w)
{
    if (!g_cd.playing) return g_cd.pos;
    {
        uint64_t p = g_cd.played / CD_FB + g_cd.from0;
        return p > g_cd.to ? g_cd.to : (uint32_t)p;
    }
}
static void cd_halt(qwin *w, uint32_t code)
{
    if (g_cd.playing) {
        uint32_t p = cd_now(w);
        qw_ds_voice(w, DSV_STOP, CD_VOICE, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
        g_cd.playing = 0;
        g_cd.pos = p;
    }
    if (g_cd.f) { fclose(g_cd.f); g_cd.f = NULL; }
    cd_notify(w, code);
}
/* One CD frame of 44.1 kHz stereo at the feed position, silence in gaps and data tracks. */
static void cd_frame(int16_t *out)
{
    int tr = cd_track_of(g_cd.pos), j;
    cdtrack *t = &g_cd.t[tr];
    uint32_t rel;
    memset(out, 0, CD_FB);
    if (!t->audio || g_cd.pos < t->start || g_cd.pos >= t->start + t->frames) return;
    if (g_cd.ftr != tr || !g_cd.f) {
        if (g_cd.f) fclose(g_cd.f);
        g_cd.f = fopen(t->path, "rb");
        g_cd.ftr = tr;
        if (!g_cd.f) return;
    }
    rel = g_cd.pos - t->start;
    {
        uint32_t ba = t->ch * t->bits / 8u, nsrc = (uint32_t)(t->bytes / ba);
        uint64_t s0 = (uint64_t)rel * 588u, i0 = s0 * t->rate / 44100u, i1 = (s0 + 588u) * t->rate / 44100u + 1u;
        uint8_t buf[8192];
        uint32_t n;
        if (i1 > nsrc) i1 = nsrc;
        if (i0 >= i1) return;
        if ((i1 - i0) * ba > sizeof(buf)) i1 = i0 + sizeof(buf) / ba;
        fseek(g_cd.f, (long)(t->off + i0 * ba), SEEK_SET);
        n = (uint32_t)fread(buf, 1, (size_t)((i1 - i0) * ba), g_cd.f) / ba;
        if (!n) return;
        for (j = 0; j < 588; j++) {
            uint64_t si = (s0 + (uint32_t)j) * t->rate / 44100u - i0;
            const uint8_t *s;
            int l, r;
            if (si >= n) si = n - 1;
            s = buf + si * ba;
            if (t->bits == 16) { l = (int16_t)(s[0] | s[1] << 8); r = t->ch == 2 ? (int16_t)(s[2] | s[3] << 8) : l; }
            else { l = (s[0] - 128) << 8; r = t->ch == 2 ? (s[1] - 128) << 8 : l; }
            out[2 * j] = (int16_t)l; out[2 * j + 1] = (int16_t)r;
        }
    }
}
static void cd_tick(qwin *w)
{
    uint32_t vp = 0;
    int on = 0;
    if (!g_cd.playing) return;
    if (qw_ds_voice(w, DSV_POS, CD_VOICE, 0, 0, 0, 0, 0, 0, 0, &vp, &on)) {
        g_cd.played += (uint64_t)((vp - g_cd.lastpos) & (CD_RING - 1u));
        g_cd.lastpos = vp;
    } else {
        g_cd.played = (w->be->now(w) - g_cd.clock0) * 44100u * 4u / 1000u;
    }
    if (g_cd.played >= g_cd.endbytes) {
        g_cd.played = g_cd.endbytes;
        g_cd.pos = g_cd.to;
        cd_halt(w, 1);                       /* MCI_NOTIFY_SUCCESSFUL */
        return;
    }
    /* Keep the ring a little behind full; past the end it fills with silence. */
    while (g_cd.written + CD_FB < g_cd.played + CD_RING - 4096u) {
        int16_t fr[CD_FB / 2];
        uint32_t wp = (uint32_t)(g_cd.written & (CD_RING - 1u)), n, k;
        if (g_cd.pos < g_cd.to) { cd_frame((int16_t *)fr); g_cd.pos++; }
        else memset(fr, 0, CD_FB);
        for (n = 0; n < CD_FB; n += k) {
            k = CD_FB - n;
            if (k > CD_RING - wp) k = CD_RING - wp;
            x86_write_mem(C, g_cd.ring + wp, (uint8_t *)fr + n, k);
            wp = (wp + k) & (CD_RING - 1u);
        }
        g_cd.written += CD_FB;
    }
}
static uint32_t cd_play(qwin *w, uint32_t from, uint32_t to, uint32_t hwnd, int notify)
{
    if (!g_cd.ntr) return 275;
    if (from >= cd_end() || to > cd_end() || from >= to) return 282;   /* MCIERR_OUTOFRANGE */
    cd_halt(w, 2);                           /* MCI_NOTIFY_SUPERSEDED */
    if (!g_cd.ring) g_cd.ring = qw_alloc(w, CD_RING + 16);
    if (!g_cd.ring) return 7;
    g_cd.pos = g_cd.from0 = from; g_cd.to = to;
    g_cd.written = g_cd.played = 0; g_cd.lastpos = 0;
    g_cd.endbytes = (uint64_t)(to - from) * CD_FB;
    g_cd.hwnd = hwnd; g_cd.pending = notify;
    g_cd.playing = 1; g_cd.paused = 0;
    g_cd.clock0 = w->be->now(w);
    service_up(w);
    {
        uint32_t k;
        for (k = 0; k < CD_RING; k += 4096) { uint8_t z[4096]; memset(z, 0, sizeof(z)); x86_write_mem(C, g_cd.ring + k, z, sizeof(z)); }
    }
    cd_tick(w);
    qw_ds_voice(w, DSV_SET, CD_VOICE, g_cd.ring, CD_RING, 44100, 2, 16, 1, 1, NULL, NULL);
    qw_ds_voice(w, DSV_START, CD_VOICE, g_cd.ring, CD_RING, 44100, 2, 16, 1, 0, NULL, NULL);
    return 0;
}
static uint32_t cd_open(qwin *w)
{
    cd_scan(w);
    if (!g_cd.ntr) return 275;               /* no track files: no CD, as before */
    g_cd.open++;
    if (g_cd.open == 1) { g_cd.fmt = 0; g_cd.pos = g_cd.t[1].start; }
    return 0;
}
static void cd_close(qwin *w) { if (g_cd.open && !--g_cd.open) { cd_halt(w, 4); g_cd.alias[0] = 0; } }
static int cd_is_cd(qwin *w, const char *s)
{
    cd_scan(w);
    return !strcasecmp(s, "cdaudio") || (g_cd.alias[0] && !strcasecmp(s, g_cd.alias));
}
static uint32_t cd_mode(void) { return g_cd.playing ? 526u : g_cd.paused ? 529u : 525u; }

/* MCI_STATUS items; *s gets the string form for mciSendString. */
static uint32_t cd_status(qwin *w, uint32_t item, int trk, int start, uint32_t *ret, char *s, int sn)
{
    uint32_t v;
    int sfmt = 0;                            /* 0 number, 1 position, 2 length, 3 mode, 4 bool, 5 fmt, 6 type */
    switch (item) {
    case 1:                                  /* LENGTH */
        if (trk) { if (trk < 1 || trk > g_cd.ntr) return 282; v = cd_len(g_cd.t[trk].frames, g_cd.fmt); }
        else v = cd_len(cd_end() - 150u, g_cd.fmt);
        sfmt = 2; break;
    case 2:                                  /* POSITION */
        if (trk) { if (trk < 1 || trk > g_cd.ntr) return 282; v = cd_from_abs(g_cd.t[trk].start, g_cd.fmt); }
        else if (start) v = cd_from_abs(g_cd.t[1].start, g_cd.fmt);
        else v = cd_from_abs(cd_now(w), g_cd.fmt);
        sfmt = 1; break;
    case 3: v = (uint32_t)g_cd.ntr; break;   /* NUMBER_OF_TRACKS */
    case 4: v = cd_mode(); sfmt = 3; break;  /* MODE */
    case 5: case 7: v = 1; sfmt = 4; break;  /* MEDIA_PRESENT, READY */
    case 6: v = g_cd.fmt; sfmt = 5; break;   /* TIME_FORMAT */
    case 8: v = (uint32_t)cd_track_of(cd_now(w)); break;   /* CURRENT_TRACK */
    case 0x4001:                             /* MCI_CDA_STATUS_TYPE_TRACK */
        if (trk < 1 || trk > g_cd.ntr) return 282;
        v = g_cd.t[trk].audio ? 1088u : 1089u; sfmt = 6; break;
    default: return 274;                     /* MCIERR_UNSUPPORTED_FUNCTION */
    }
    if (ret) *ret = v;
    if (s) {
        switch (sfmt) {
        case 1: case 2:
            if (g_cd.fmt == 0) snprintf(s, (size_t)sn, "%u", v);
            else if (g_cd.fmt == 10 && sfmt == 1) snprintf(s, (size_t)sn, "%02u:%02u:%02u:%02u", v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24);
            else snprintf(s, (size_t)sn, "%02u:%02u:%02u", v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF);
            break;
        case 3: snprintf(s, (size_t)sn, "%s", v == 526 ? "playing" : v == 529 ? "paused" : "stopped"); break;
        case 4: snprintf(s, (size_t)sn, "true"); break;
        case 5: snprintf(s, (size_t)sn, "%s", v == 10 ? "tmsf" : v == 2 ? "msf" : "milliseconds"); break;
        case 6: snprintf(s, (size_t)sn, "%s", v == 1088 ? "audio" : "other"); break;
        default: snprintf(s, (size_t)sn, "%u", v); break;
        }
    }
    return 0;
}

uint32_t qw_mcif_command(qwin *w, uint32_t dev, uint32_t msg, uint32_t fl, uint32_t p, int *handled);
uint32_t qw_mcif_string(qwin *w, char **tok, char **otok, int nt, char *out, int outn, uint32_t hwnd, int notify, int *handled);
uint32_t qw_mcif_devid(const char *name);
void qw_mcif_tick(qwin *w);
/* mciSendCommandA(dev, msg, flags, parms) */
FN(c_mciSendCommandA) {
    uint32_t dev = a[0], msg = a[1], fl = a[2], p = a[3], r;
    if (getenv("QRX_MCI_LOG")) fprintf(stderr, "qrx-win32: mciSendCommand dev %u msg %#x flags %#x\n", dev, msg, fl);
    { int h; uint32_t rr = qw_mcif_command(w, dev, msg, fl, p, &h); if (h) return rr; }
    if (msg == 0x803) {                      /* MCI_OPEN */
        uint32_t ty = p ? RD32(p + 8) : 0;
        char s[64] = "";
        if (!(fl & 0x2000u)) return 275;     /* only MCI_OPEN_TYPE: no files to open here */
        if (fl & 0x1000u) { if ((ty & 0xFFFF) != 516) return 275; }   /* MCI_DEVTYPE_CD_AUDIO */
        else { rd_str(w, ty, s, sizeof(s)); if (strcasecmp(s, "cdaudio")) return 275; }
        if ((r = cd_open(w)) != 0) return r;
        WR32(p + 4, CD_DEV);
        if ((fl & 0x400u) && RD32(p + 16)) rd_str(w, RD32(p + 16), g_cd.alias, sizeof(g_cd.alias));   /* MCI_OPEN_ALIAS */
        if (fl & 1u) win_post(w, RD32(p), 0x3B9, 1, CD_DEV);
        return 0;
    }
    if (dev == 0xFFFFu && msg == 0x804) { while (g_cd.open) cd_close(w); return 0; }
    if (dev != CD_DEV || !g_cd.open) return 257;   /* MCIERR_INVALID_DEVICE_ID */
    r = 0;
    switch (msg) {
    case 0x804: cd_close(w); break;          /* CLOSE */
    case 0x806: {                            /* PLAY */
        uint32_t from = (fl & 4u) ? cd_to_abs(RD32(p + 4), g_cd.fmt) : cd_now(w);
        uint32_t to = (fl & 8u) ? cd_to_abs(RD32(p + 8), g_cd.fmt) : cd_end();
        if (to > cd_end()) to = cd_end();
        r = cd_play(w, from, to, p ? RD32(p) : 0, (fl & 1u) != 0);
        return r;
    }
    case 0x807:                              /* SEEK */
        cd_halt(w, 4);
        g_cd.paused = 0;
        g_cd.pos = (fl & 0x200u) ? cd_end() : (fl & 8u) ? cd_to_abs(RD32(p + 4), g_cd.fmt) : g_cd.t[1].start;
        break;
    case 0x808: cd_halt(w, 4); g_cd.paused = 0; break;   /* STOP */
    case 0x809: if (g_cd.playing) { cd_halt(w, 4); g_cd.paused = 1; } break;   /* PAUSE */
    case 0x855:                              /* RESUME */
        if (g_cd.paused) { g_cd.paused = 0; return cd_play(w, g_cd.pos, g_cd.to, p ? RD32(p) : 0, (fl & 1u) != 0); }
        break;
    case 0x80D:                              /* SET */
        if (fl & 0x400u) {
            uint32_t f = RD32(p + 4);
            if (f != 0 && f != 2 && f != 10) return 274;
            g_cd.fmt = f;
        }
        break;
    case 0x814: {                            /* STATUS */
        uint32_t v = 0;
        if (!(fl & 0x100u)) return 274;
        r = cd_status(w, RD32(p + 8), (fl & 0x10u) ? (int)RD32(p + 12) : 0, (fl & 0x200u) != 0, &v, NULL, 0);
        if (!r) WR32(p + 4, v);
        break;
    }
    case 0x80B: {                            /* GETDEVCAPS: plays audio, ejects, records nothing */
        uint32_t it = RD32(p + 8);
        WR32(p + 4, it == 4 ? 516u : (it == 1 || it == 3 || it == 5 || it == 6 || it == 9) ? 0u : 1u);
        break;
    }
    case 0x80A: if (p && RD32(p + 4)) wr_str(w, RD32(p + 4), RD32(p + 8), "QRX CD Audio"); break;   /* INFO */
    default: break;
    }
    if (!r && (fl & 1u) && msg != 0x806 && p) win_post(w, RD32(p), 0x3B9, 1, CD_DEV);
    return r;
}

/* mciSendStringA(command, ret, retlen, hwndCallback): the cdaudio subset games use. */
static uint32_t cd_str_val(const char *s, uint32_t fmt)
{
    unsigned v[4] = { 0, 0, 0, 0 };
    int n = sscanf(s, "%u:%u:%u:%u", &v[0], &v[1], &v[2], &v[3]);
    if (fmt == 0) return v[0];
    if (fmt == 2) return v[0] | v[1] << 8 | v[2] << 16;
    (void)n;
    return v[0] | v[1] << 8 | v[2] << 16 | v[3] << 24;
}
FN(c_mciSendStringA) {
    char cmd[512], ocmd[512], *tok[32], *otok[32], out[128] = "";
    int nt = 0, i, notify = 0;
    uint32_t r = 0;
    rd_str(w, a[0], cmd, sizeof(cmd));
    if (getenv("QRX_MCI_LOG")) fprintf(stderr, "qrx-win32: mciSendString \"%s\"\n", cmd);
    memcpy(ocmd, cmd, sizeof(cmd));
    for (i = 0; cmd[i]; i++) cmd[i] = (char)tolower((unsigned char)cmd[i]);
    {
        char *s = strtok(cmd, " \t\r\n");
        while (s && nt < 32) { otok[nt] = ocmd + (s - cmd); tok[nt++] = s; s = strtok(NULL, " \t\r\n"); }
        for (i = 0; i < nt; i++) otok[i][strlen(tok[i])] = 0;
    }
    if (nt < 2) return 261;                  /* MCIERR_UNRECOGNIZED_COMMAND */
    for (i = 2; i < nt; i++) if (!strcmp(tok[i], "notify")) notify = 1;
    {
        int h;
        r = qw_mcif_string(w, tok, otok, nt, out, sizeof(out), a[3], notify, &h);
        if (h) { if (!r && a[1] && a[2]) wr_str(w, a[1], a[2], out); return r; }
    }
    if (!strcmp(tok[0], "open")) {
        int cd = !strcmp(tok[1], "cdaudio");
        for (i = 2; i + 1 < nt; i++) if (!strcmp(tok[i], "type") && !strcmp(tok[i + 1], "cdaudio")) cd = 1;
        if (!cd) return 275;
        if ((r = cd_open(w)) != 0) return r;
        for (i = 2; i + 1 < nt; i++) if (!strcmp(tok[i], "alias")) snprintf(g_cd.alias, sizeof(g_cd.alias), "%s", tok[i + 1]);
        snprintf(out, sizeof(out), "%u", CD_DEV);
    } else if (!strcmp(tok[1], "all") && !strcmp(tok[0], "close")) {
        while (g_cd.open) cd_close(w);
    } else {
        if (!cd_is_cd(w, tok[1])) return 263;    /* MCIERR_INVALID_DEVICE_NAME */
        if (!g_cd.open) return 263;
        if (!strcmp(tok[0], "close")) cd_close(w);
        else if (!strcmp(tok[0], "play")) {
            uint32_t from = cd_now(w), to = cd_end();
            for (i = 2; i + 1 < nt; i++) {
                if (!strcmp(tok[i], "from")) from = cd_to_abs(cd_str_val(tok[i + 1], g_cd.fmt), g_cd.fmt);
                if (!strcmp(tok[i], "to")) to = cd_to_abs(cd_str_val(tok[i + 1], g_cd.fmt), g_cd.fmt);
            }
            if (to > cd_end()) to = cd_end();
            return cd_play(w, from, to, a[3], notify);
        } else if (!strcmp(tok[0], "stop")) { cd_halt(w, 4); g_cd.paused = 0; }
        else if (!strcmp(tok[0], "pause")) { if (g_cd.playing) { cd_halt(w, 4); g_cd.paused = 1; } }
        else if (!strcmp(tok[0], "resume")) { if (g_cd.paused) { g_cd.paused = 0; return cd_play(w, g_cd.pos, g_cd.to, a[3], notify); } }
        else if (!strcmp(tok[0], "seek")) {
            cd_halt(w, 4); g_cd.paused = 0;
            g_cd.pos = g_cd.t[1].start;
            for (i = 2; i + 1 < nt; i++) if (!strcmp(tok[i], "to"))
                g_cd.pos = !strcmp(tok[i + 1], "start") ? g_cd.t[1].start : !strcmp(tok[i + 1], "end") ? cd_end() : cd_to_abs(cd_str_val(tok[i + 1], g_cd.fmt), g_cd.fmt);
        } else if (!strcmp(tok[0], "set")) {
            for (i = 2; i + 2 < nt; i++) if (!strcmp(tok[i], "time") && !strcmp(tok[i + 1], "format")) {
                const char *f = tok[i + 2];
                g_cd.fmt = !strcmp(f, "tmsf") ? 10u : !strcmp(f, "msf") ? 2u : 0u;
            }
        } else if (!strcmp(tok[0], "status")) {
            int trk = 0;
            uint32_t item = 0;
            const char *it = nt > 2 ? tok[2] : "";
            for (i = 2; i + 1 < nt; i++) if (!strcmp(tok[i], "track")) trk = atoi(tok[i + 1]);
            if (!strcmp(it, "length")) item = 1;
            else if (!strcmp(it, "position")) item = 2;
            else if (!strcmp(it, "number")) item = 3;
            else if (!strcmp(it, "mode")) item = 4;
            else if (!strcmp(it, "media")) item = 5;
            else if (!strcmp(it, "time")) item = 6;
            else if (!strcmp(it, "ready")) item = 7;
            else if (!strcmp(it, "current")) item = 8;
            else if (!strcmp(it, "type")) item = 0x4001;
            else if (!strcmp(it, "start")) { item = 2; }
            else return 274;
            if ((r = cd_status(w, item, trk, !strcmp(it, "start"), NULL, out, sizeof(out))) != 0) return r;
        } else if (!strcmp(tok[0], "info")) snprintf(out, sizeof(out), "QRX CD Audio");
        else if (strcmp(tok[0], "sysinfo") && strcmp(tok[0], "capability")) return 261;
    }
    if (a[1] && a[2]) wr_str(w, a[1], a[2], out);
    if (notify && a[3]) win_post(w, a[3], 0x3B9, 1, CD_DEV);
    return 0;
}
FN(c_mciGetDeviceIDA) { char s[64]; rd_str(w, a[0], s, sizeof(s)); return g_cd.open && cd_is_cd(w, s) ? CD_DEV : qw_mcif_devid(s); }

/* Timers run on the service thread, which has a guest stack for their callbacks. */
#define MAXTIMER 16
static struct { int used, periodic; uint32_t delay, cb, user, flags; uint64_t next; } g_tm[MAXTIMER];
FN(c_timeSetEvent) {
    int i;
    for (i = 0; i < MAXTIMER; i++) if (!g_tm[i].used) {
        g_tm[i].used = 1;
        g_tm[i].delay = a[0] ? a[0] : 1;
        g_tm[i].cb = a[2];
        g_tm[i].user = a[3];
        g_tm[i].flags = a[4];
        g_tm[i].periodic = (a[4] & 1u) != 0;
        g_tm[i].next = w->be->now(w) + g_tm[i].delay;
        service_up(w);
        return (uint32_t)i + 1u;
    }
    return 0;
}
FN(c_timeKillEvent) { uint32_t i = a[0] - 1u; UNUSED; if (i < MAXTIMER && g_tm[i].used) { g_tm[i].used = 0; return 0; } return 97; }
void qw_midi_tick(qwin *w);
static void service_main(qwin *w)
{
    while (!w->exiting) {
        uint64_t now = w->be->now(w);
        int i;
        for (i = 0; i < MAXTIMER; i++) {
            if (!g_tm[i].used || now < g_tm[i].next) continue;
            if (g_tm[i].periodic) g_tm[i].next = now + g_tm[i].delay; else g_tm[i].used = 0;
            if (g_tm[i].flags & 0x30u) {          /* TIME_CALLBACK_EVENT_SET / PULSE */
                qsync *s = sync_of(g_tm[i].cb);
                if (s) s->count = 1;
            } else {
                uint32_t args[5];
                int ok;
                args[0] = (uint32_t)i + 1u; args[1] = 0; args[2] = g_tm[i].user; args[3] = 0; args[4] = 0;
                x86_call(C, g_tm[i].cb, 5, args, &ok);
            }
        }
        wo_tick(w, 0);
        wo_tick(w, 1);
        cd_tick(w);
        qw_mcif_tick(w);
        qw_midi_tick(w);
        qw_thread_block(w, 2);
    }
}
void qw_service_start(qwin *w) { service_up(w); }

/* ================================================================ MIDI, played by the host */
#define DOOR_SVC_MIDI 3u
#define MIDI_HANDLE 0x7E800000u
#define MIDI_STREAM 0x7E800010u
#define MIDI_MAXQ 32
static uint32_t midi_send(qwin *w, uint32_t op, uint32_t msg, uint32_t data, uint32_t len)
{
    static uint32_t q[16];
    if (!C->door) return 0;
    q[0] = DOOR_SVC_MIDI; q[3] = op; q[4] = msg; q[5] = data; q[6] = len;
    return (uint32_t)x86_door_call(C, q);
}
enum { MD_SHORT = 1, MD_LONG, MD_RESET };
static struct {
    int open, playing;
    uint32_t cbtype, cb, inst, ppqn, tempo;    /* tempo: microseconds per quarter note */
    uint32_t q[MIDI_MAXQ];
    int qn;
    uint32_t off;                              /* in the first buffer */
    uint64_t now_ticks_x, last_ms;             /* ticks scaled by 1000 */
    uint64_t due;                              /* tick of the next event, scaled */
    int have_due;
    uint32_t volume;
} g_st;
static uint32_t g_mo_cbtype, g_mo_cb, g_mo_inst;
static void midi_notify(qwin *w, uint32_t cbtype, uint32_t cb, uint32_t inst, uint32_t h, uint32_t msg, uint32_t p1)
{
    uint32_t args[5];
    int ok;
    switch (cbtype) {
    case 0x30000u:
        args[0] = h; args[1] = msg; args[2] = inst; args[3] = p1; args[4] = 0;
        x86_call(C, cb, 5, args, &ok);
        break;
    case 0x10000u: win_post(w, cb, msg, h, p1); break;
    case 0x50000u: { qsync *s = sync_of(cb); if (s) s->count = 1; break; }
    default: break;
    }
}
FN(c_midiOutGetNumDevs) { UNUSED; return C->door ? 1u : 0u; }
FN(c_midiOutGetDevCapsA) {
    uint32_t p = a[1], k;
    for (k = 0; k < a[2] && k < 52; k += 4) WR32(p + k, 0);
    WR16(p, 1); WR16(p + 2, 1); WR32(p + 4, 0x100);
    wr_str(w, p + 8, 32, "QRX MIDI Synthesizer");
    WR16(p + 40, 4);                 /* MOD_SYNTH */
    WR16(p + 42, 128); WR16(p + 44, 16); WR16(p + 46, 0xFFFF);
    WR32(p + 48, 1);                 /* MIDICAPS_VOLUME */
    return 0;
}
FN(c_midiOutOpen) {
    if (!C->door) return 2;
    g_mo_cbtype = a[4] & 0x70000u; g_mo_cb = a[2]; g_mo_inst = a[3];
    if (a[0]) WR32(a[0], MIDI_HANDLE);
    midi_notify(w, g_mo_cbtype, g_mo_cb, g_mo_inst, MIDI_HANDLE, 0x3C7, 0);
    return 0;
}
FN(c_midiOutClose) {
    midi_send(w, MD_RESET, 0, 0, 0);
    midi_notify(w, g_mo_cbtype, g_mo_cb, g_mo_inst, MIDI_HANDLE, 0x3C8, 0);
    return 0;
}
FN(c_midiOutShortMsg) { midi_send(w, MD_SHORT, a[1], 0, 0); return 0; }
FN(c_midiOutLongMsg) {
    uint32_t len = RD32(a[1] + 4);
    midi_send(w, MD_LONG, 0, RD32(a[1]), len);
    WR32(a[1] + 16, RD32(a[1] + 16) | 1u);
    midi_notify(w, g_mo_cbtype, g_mo_cb, g_mo_inst, a[0], 0x3C9, a[1]);
    return 0;
}
FN(c_midiOutReset) { midi_send(w, MD_RESET, 0, 0, 0); return 0; }
FN(c_midiPrepare) { WR32(a[1] + 16, RD32(a[1] + 16) | 2u); return 0; }
FN(c_midiUnprepare) { WR32(a[1] + 16, RD32(a[1] + 16) & ~2u); return 0; }
FN(c_midiOutGetVolume) { if (a[1]) WR32(a[1], g_st.volume); return 0; }
FN(c_midiOutSetVolume) {
    /* Device volume as channel volume on all 16 channels. */
    uint32_t ch, v = ((a[1] & 0xFFFFu) * 127u) / 0xFFFFu;
    g_st.volume = a[1];
    for (ch = 0; ch < 16; ch++) midi_send(w, MD_SHORT, 0xB0u | ch | (7u << 8) | (v << 16), 0, 0);
    return 0;
}
FN(c_midiStreamOpen) {
    if (!C->door) return 2;
    memset(&g_st.q, 0, sizeof(g_st.q));
    g_st.open = 1; g_st.playing = 0; g_st.qn = 0; g_st.off = 0; g_st.have_due = 0;
    g_st.cbtype = a[5] & 0x70000u; g_st.cb = a[3]; g_st.inst = a[4];
    g_st.ppqn = 96; g_st.tempo = 500000;
    g_st.now_ticks_x = 0;
    if (a[0]) WR32(a[0], MIDI_STREAM);
    service_up(w);
    midi_notify(w, g_st.cbtype, g_st.cb, g_st.inst, MIDI_STREAM, 0x3C7, 0);
    return 0;
}
FN(c_midiStreamClose) {
    g_st.open = 0; g_st.qn = 0;
    midi_send(w, MD_RESET, 0, 0, 0);
    midi_notify(w, g_st.cbtype, g_st.cb, g_st.inst, MIDI_STREAM, 0x3C8, 0);
    return 0;
}
FN(c_midiStreamOut) {
    if (!g_st.open || g_st.qn >= MIDI_MAXQ) return 3;
    g_st.q[g_st.qn++] = a[1];
    WR32(a[1] + 16, (RD32(a[1] + 16) | 0x10u) & ~1u);
    return 0;
}
FN(c_midiStreamRestart) { g_st.playing = 1; g_st.last_ms = w->be->now(w); return 0; }
FN(c_midiStreamPause) { g_st.playing = 0; (void)w; (void)a; return 0; }
static void stream_done_first(qwin *w)
{
    uint32_t hdr = g_st.q[0];
    int i;
    WR32(hdr + 16, (RD32(hdr + 16) & ~0x10u) | 1u);
    for (i = 1; i < g_st.qn; i++) g_st.q[i - 1] = g_st.q[i];
    g_st.qn--;
    g_st.off = 0;
    g_st.have_due = 0;
    midi_notify(w, g_st.cbtype, g_st.cb, g_st.inst, MIDI_STREAM, 0x3C9, hdr);
}
FN(c_midiStreamStop) {
    g_st.playing = 0;
    midi_send(w, MD_RESET, 0, 0, 0);
    while (g_st.qn) stream_done_first(w);
    (void)a;
    return 0;
}
FN(c_midiStreamProperty) {
    uint32_t fl = a[2];
    if (fl & 2u) {                                  /* GET */
        if (fl & 0x40000000u) WR32(a[1] + 4, g_st.tempo);
        if (fl & 0x80000000u) WR32(a[1] + 4, g_st.ppqn);
    } else if (fl & 1u) {                           /* SET */
        if (fl & 0x40000000u) g_st.tempo = RD32(a[1] + 4);
        if (fl & 0x80000000u) g_st.ppqn = RD32(a[1] + 4);
    }
    return 0;
}
FN(c_midiStreamPosition) {
    uint32_t t = g_st.ppqn ? (uint32_t)(g_st.now_ticks_x / 1000u) : 0;
    WR32(a[1], 0x10);       /* TIME_TICKS */
    WR32(a[1] + 4, t);
    return 0;
}
void qw_midi_tick(qwin *w)
{
    uint64_t now;
    if (!g_st.open || !g_st.playing) return;
    now = w->be->now(w);
    if (g_st.tempo) g_st.now_ticks_x += (now - g_st.last_ms) * 1000u * 1000u * (uint64_t)g_st.ppqn / g_st.tempo;
    g_st.last_ms = now;
    while (g_st.qn) {
        uint32_t hdr = g_st.q[0], data = RD32(hdr), used = RD32(hdr + 8) ? RD32(hdr + 8) : RD32(hdr + 4);
        uint32_t ev;
        if (g_st.off + 12u > used) { stream_done_first(w); continue; }
        if (!g_st.have_due) {
            g_st.due = (g_st.qn && g_st.off == 0 ? g_st.now_ticks_x : g_st.due) + (uint64_t)RD32(data + g_st.off) * 1000u;
            g_st.have_due = 1;
        }
        if (g_st.now_ticks_x < g_st.due) return;
        ev = RD32(data + g_st.off + 8);
        if (ev & 0x80000000u) {                    /* MEVT_F_LONG */
            uint32_t len = ev & 0xFFFFFFu;
            if ((ev >> 24 & 0x7Fu) == 0x80u) midi_send(w, MD_LONG, 0, data + g_st.off + 12u, len);
            g_st.off += 12u + ((len + 3u) & ~3u);
        } else {
            uint32_t type = ev >> 24 & 0x3Fu;
            if (type == 0) midi_send(w, MD_SHORT, ev & 0xFFFFFFu, 0, 0);
            else if (type == 1) g_st.tempo = ev & 0xFFFFFFu;
            g_st.off += 12u;
        }
        g_st.have_due = 0;
        { uint64_t d = g_st.due; if (g_st.off + 12u <= used) { g_st.due = d + (uint64_t)RD32(data + g_st.off) * 1000u; g_st.have_due = 1; } else g_st.due = d; }
    }
}

/* (hdc, family, callback, lparam): the one font there is, under the name asked for. EnumFontsA
   takes the same arguments and calls back the same way. */
FN(c_EnumFontFamiliesA) {
    uint32_t lf = qw_alloc(w, 60 + 32), tm = qw_alloc(w, 80), i, r;
    char face[32];
    if (!lf || !tm) return 0;
    for (i = 0; i < 92u; i += 4u) WR32(lf + i, 0);
    for (i = 0; i < 80u; i += 4u) WR32(tm + i, 0);
    snprintf(face, sizeof(face), "Arial");
    if (a[1]) rd_str(w, a[1], face, sizeof(face));
    WR32(lf, 16); WR32(lf + 16, 400);        /* lfHeight, lfWeight */
    for (i = 0; face[i]; i++) x86_wr8(C, lf + 28 + i, (uint8_t)face[i]);
    WR32(tm, 16); WR32(tm + 4, 13); WR32(tm + 8, 3); WR32(tm + 20, 7); WR32(tm + 24, 14); WR32(tm + 28, 400);
    r = qw_call(w, a[2], 4, lf, tm, 4 /* TRUETYPE_FONTTYPE */, a[3]);
    qw_free(w, lf); qw_free(w, tm);
    return r;
}

/* EnumFontFamiliesEx (hdc, LOGFONT *, callback, lparam, flags): the family the LOGFONT names
   (or Arial for an empty name), as above; the callback gets ENUMLOGFONTEX and NEWTEXTMETRICEX,
   whose heads are LOGFONT and TEXTMETRIC. InstallShield's dialogs look for their font so. */
FN(c_EnumFontFamiliesExA) {
    uint32_t b[4];
    char face[32] = "";
    if (a[1]) rd_str(w, a[1] + 28, face, sizeof(face));
    b[0] = a[0]; b[1] = face[0] ? a[1] + 28 : 0; b[2] = a[2]; b[3] = a[3];
    return c_EnumFontFamiliesA(w, b);
}

/* ================================================================ BSTR and VARIANT */
/* A BSTR is UTF-16 with its length in bytes in the dword before it. */
static uint32_t bstr_new(qwin *w, uint32_t from, uint32_t chars)
{
    uint32_t m = qw_alloc(w, chars * 2u + 6u), i;
    if (!m) return 0;
    WR32(m, chars * 2u);
    for (i = 0; i < chars; i++) x86_wr16(C, m + 4u + i * 2u, from ? x86_rd16(C, from + i * 2u) : 0);
    x86_wr16(C, m + 4u + chars * 2u, 0);
    return m + 4u;
}
FN(ole_SysAllocStringLen) { return bstr_new(w, a[0], a[1]); }
/* Type libraries: LoadTypeLib gives an ITypeLib that knows nothing, enough for a COM server's
   -RegServer (InstallShield 6's IKernel.exe) to register it; RegisterTypeLib does nothing. */
int qw_com_typelib(qwin *w, uint32_t guid_p, const char *win_file, uint32_t pptlib);
FN(tl_QI) { if (a[2]) WR32(a[2], a[0]); return 0; }
FN(tl_AddRef) { UNUSED; return 1; }
FN(tl_Release) { UNUSED; return 0; }
FN(tl_zero) { UNUSED; return 0; }
extern uint32_t qw_cur_thunk;
FN(tl_notimpl) {                                               /* E_NOTIMPL */
    (void)a;
    qw_log(w, "%s: not implemented", qw_cur_thunk < w->nthunk ? w->thunk_name[qw_cur_thunk] : "ITypeLib");
    return 0x80004001u;
}
FN(tl_GetLibAttr) {                                            /* TLIBATTR: guid, lcid, syskind, versions, flags */
    uint32_t m = qw_alloc(w, 32), i;
    for (i = 0; i < 32; i += 4) WR32(m + i, 0);
    WR32(m + 20, 1);                                            /* SYS_WIN32 */
    WR32(a[1], m);
    return 0;
}
/* GetDocumentation(index, *name, *doc, *helpcontext, *helpfile): a library without names; ATL's
   registration asks for the library's name and writes what it gets */
FN(tl_GetDocumentation) {
    static const uint16_t nm[] = { 'L', 'i', 'b', 'r', 'a', 'r', 'y', 0 };
    uint32_t s = 0, i;
    if (a[2]) { s = qw_alloc(w, 4 + sizeof(nm)); WR32(s, 14); for (i = 0; i < 8; i++) x86_wr16(C, s + 4 + i * 2, nm[i]); WR32(a[2], s + 4); }
    if (a[3]) WR32(a[3], 0);
    if (a[4]) WR32(a[4], 0);
    if (a[5]) WR32(a[5], 0);
    return 0;
}
FN(tl_ReleaseTLibAttr) { if (a[1]) qw_free(w, a[1]); return 0; }
FN(ole_LoadTypeLib) {                                          /* (file, ITypeLib **) */
    {
        char f[600];
        uint32_t k;
        for (k = 0; k < sizeof(f) - 1; k++) { uint16_t ch = a[0] ? x86_rd16(C, a[0] + k * 2u) : 0; f[k] = (char)ch; if (!ch) break; }
        f[sizeof(f) - 1] = 0;
        if (a[0] && a[1] && qw_com_typelib(w, 0, f, a[1])) return 0;
    }
    static const struct { const char *n; } m[] = {
        { "ITypeLib::QueryInterface" }, { "ITypeLib::AddRef" }, { "ITypeLib::Release" }, { "ITypeLib::GetTypeInfoCount" },
        { "ITypeLib::GetTypeInfo" }, { "ITypeLib::GetTypeInfoType" }, { "ITypeLib::GetTypeInfoOfGuid" }, { "ITypeLib::GetLibAttr" },
        { "ITypeLib::GetTypeComp" }, { "ITypeLib::GetDocumentation" }, { "ITypeLib::IsName" }, { "ITypeLib::FindName" },
        { "ITypeLib::ReleaseTLibAttr" },
    };
    static uint32_t vt;
    uint32_t o, i;
    if (!vt) {
        vt = qw_alloc(w, (uint32_t)(sizeof(m) / sizeof(m[0])) * 4u);
        for (i = 0; i < sizeof(m) / sizeof(m[0]); i++) WR32(vt + i * 4u, qw_thunk(w, "oleaut32", m[i].n));
    }
    o = qw_alloc(w, 8);
    WR32(o, vt); WR32(o + 4, 1);
    WR32(a[1], o);
    return 0;
}
FN(ole_RegisterTypeLib) { UNUSED; return 0; }
static int guid_text(qwin *w, uint32_t g, char t[40]);
int qw_com_typelib(qwin *w, uint32_t guid_p, const char *host, uint32_t pptlib);
/* A registered library: the same ITypeLib that knows nothing (IS6's IKernel asks for its own,
   which its -RegServer registered) */
FN(ole_LoadRegTypeLib) {
    uint32_t b[2] = { 0, a[4] };
    char g[40];
    guid_text(w, a[0], g);
    qw_log(w, "LoadRegTypeLib(%s %u.%u)", g, a[1], a[2]);
    if (!a[4]) return 0x80070057u;
    if (qw_com_typelib(w, a[0], NULL, a[4])) return 0;
    return ole_LoadTypeLib(w, b);
}
/* VarI4FromStr(str, lcid, flags, LONG *), VarR8FromStr(str, lcid, flags, double *): the
 * Windows Media Player 6 control registers itself with them (Distorted's installer) */
static int ole_wstr(qwin *w, uint32_t p, char *out, int max)
{
    int i = 0;
    if (!p) return 0;
    for (; i < max - 1; i++) { uint16_t c = x86_rd16(C, p + 2u * (uint32_t)i); if (!c) break; out[i] = c < 128 ? (char)c : '?'; }
    out[i] = 0;
    return 1;
}
/* CoRegisterMessageFilter(filter, old): no message filter before (VB6 programs) */
FN(c_CoRegisterMessageFilter) { (void)w; if (a[1]) WR32(a[1], 0); return 0; }
/* SetErrorInfo/GetErrorInfo: the thread's IErrorInfo, kept with a reference; GetErrorInfo hands it
   over and clears it (S_FALSE when there is none). CreateErrorInfo has no object yet. */
static uint32_t g_errinfo;
FN(c_sfalse) { UNUSED; return 1; }                              /* S_FALSE */
FN(c_regdb_notreg) { if (a[2]) WR32(a[2], 0); return 0x80040154u; }   /* OleRegGetMiscStatus/UserType(clsid, x, out) */
FN(c_SetErrorInfo) {
    uint32_t old = g_errinfo;
    if (a[1]) qw_call(w, RD32(RD32(a[1]) + 4), 1, a[1], 0, 0, 0);
    g_errinfo = a[1];
    if (old) qw_call(w, RD32(RD32(old) + 8), 1, old, 0, 0, 0);
    return 0;
}
FN(c_GetErrorInfo) { if (!a[1]) return 0x80004003u; WR32(a[1], g_errinfo); g_errinfo = 0; return RD32(a[1]) ? 0 : 1; }
FN(c_CreateErrorInfo) { if (a[0]) WR32(a[0], 0); return 0x80004001u; }
/* OaBuildVersion: OLE Automation 2.40 as on Windows 2000 (the VB6 runtime asks) */
FN(ole_OaBuildVersion) { (void)w; (void)a; return (40u << 16) | 4522u; }
FN(ole_VarI4FromStr) {
    char t[128], *e; long v;
    if (!ole_wstr(w, a[0], t, sizeof(t)) || !a[3]) return 0x80070057u;      /* E_INVALIDARG */
    v = strtol(t, &e, 0);
    while (*e == ' ') e++;
    if (e == t || *e) return 0x80020005u;                                   /* DISP_E_TYPEMISMATCH */
    WR32(a[3], (uint32_t)v);
    return 0;
}
FN(ole_VarR8FromStr) {
    char t[128], *e; double v; uint64_t u;
    if (!ole_wstr(w, a[0], t, sizeof(t)) || !a[3]) return 0x80070057u;
    v = strtod(t, &e);
    while (*e == ' ') e++;
    if (e == t || *e) return 0x80020005u;
    memcpy(&u, &v, 8); WR32(a[3], (uint32_t)u); WR32(a[3] + 4, (uint32_t)(u >> 32));
    return 0;
}
FN(ole_SysAllocString) {
    uint32_t n = 0;
    if (!a[0]) return 0;
    while (x86_rd16(C, a[0] + n * 2u)) n++;
    return bstr_new(w, a[0], n);
}
FN(ole_SysFreeString) { if (a[0]) qw_free(w, a[0] - 4u); return 0; }
FN(ole_SysStringLen) { UNUSED; return a[0] ? RD32(a[0] - 4u) / 2u : 0; }
FN(ole_SysReAllocStringLen) {
    uint32_t n = bstr_new(w, a[1], a[2]), old = RD32(a[0]);
    if (!n) return 0;
    if (old) qw_free(w, old - 4u);
    WR32(a[0], n);
    return 1;
}
FN(ole_VariantInit) { UNUSED; WR32(a[0], 0); WR32(a[0] + 4, 0); WR32(a[0] + 8, 0); WR32(a[0] + 12, 0); return 0; }
/* VARIANTs own what they hold: a string, an array (copied whole), a reference on an object */
static uint32_t ole_SafeArrayDestroy(qwin *w, uint32_t *a);
static uint32_t ole_SafeArrayCopy(qwin *w, uint32_t *a);
FN(ole_VariantClear) {
    uint16_t vt = x86_rd16(C, a[0]);
    uint32_t p = RD32(a[0] + 8);
    if (!(vt & 0x4000) && p) {                                  /* VT_BYREF: not ours */
        if (vt & 0x2000) { uint32_t b[1] = { p }; ole_SafeArrayDestroy(w, b); }
        else if (vt == 8u) qw_free(w, p - 4u);                  /* VT_BSTR */
        else if (vt == 9u || vt == 13u) qw_call(w, RD32(RD32(p) + 8), 1, p, 0, 0, 0);   /* Release */
    }
    WR32(a[0], 0);
    return 0;
}
FN(ole_VariantCopy) {
    uint32_t i, p;
    uint16_t vt;
    if (a[0] == a[1]) return 0;
    for (i = 0; i < 16u; i += 4u) WR32(a[0] + i, RD32(a[1] + i));
    vt = x86_rd16(C, a[1]); p = RD32(a[1] + 8);
    if ((vt & 0x4000) || !p) return 0;
    if (vt & 0x2000) { uint32_t b[2] = { p, a[0] + 8 }; return ole_SafeArrayCopy(w, b); }
    if (vt == 8u) WR32(a[0] + 8, bstr_new(w, p, RD32(p - 4u) / 2u));
    else if (vt == 9u || vt == 13u) qw_call(w, RD32(RD32(p) + 4), 1, p, 0, 0, 0);       /* AddRef */
    return 0;
}
FN(ole_VariantCopyInd) {                                       /* (dst, src): through VT_BYREF */
    uint16_t vt = x86_rd16(C, a[1]);
    uint32_t p = RD32(a[1] + 8), t, b[2], r;
    if (!(vt & 0x4000)) return ole_VariantCopy(w, a);
    if (!p) return 0x80070057u;
    t = qw_alloc(w, 16);
    if ((vt & 0xBFFFu) == 12u) { uint32_t i; for (i = 0; i < 16; i += 4) WR32(t + i, RD32(p + i)); }
    else {
        uint16_t base = vt & 0xBFFFu;
        WR32(t, base); WR32(t + 4, 0); WR32(t + 8, RD32(p)); WR32(t + 12, 0);
        if (base == 5 || base == 6 || base == 7 || base == 20 || base == 21) WR32(t + 12, RD32(p + 4));
        if (base == 2 || base == 11 || base == 18) WR32(t + 8, x86_rd16(C, p));
        if (base == 16 || base == 17) WR32(t + 8, x86_rd8(C, p));
    }
    b[0] = a[0]; b[1] = t;
    r = ole_VariantCopy(w, b);
    qw_free(w, t);
    return r;
}
/* VariantChangeType(dst, src, flags, vt): between the integers, BOOL, floats and BSTR */
static double var_num(qwin *w, uint32_t v, int *ok)
{
    uint16_t vt = (uint16_t)(x86_rd16(C, v) & 0xFFFu);
    uint32_t lo = RD32(v + 8), hi = RD32(v + 12);
    *ok = 1;
    switch (vt) {
    case 0: case 1: return 0;
    case 2: return (int16_t)lo;
    case 3: case 22: case 10: return (int32_t)lo;
    case 19: case 23: return lo;
    case 16: return (int8_t)lo;
    case 17: return (uint8_t)lo;
    case 18: return (uint16_t)lo;
    case 11: return (int16_t)lo ? -1 : 0;
    case 4: { float f; memcpy(&f, &lo, 4); return f; }
    case 5: case 7: { uint64_t u = (uint64_t)hi << 32 | lo; double d; memcpy(&d, &u, 8); return d; }
    case 8: {
        char t[64]; uint32_t i;
        for (i = 0; i < 63 && lo && x86_rd16(C, lo + i * 2); i++) t[i] = (char)x86_rd16(C, lo + i * 2);
        t[i] = 0;
        if (!strcasecmp(t, "true")) return -1;
        if (!strcasecmp(t, "false")) return 0;
        { char *e; double d = strtod(t, &e); if (e == t) *ok = 0; return d; }
    }
    default: *ok = 0; return 0;
    }
}
FN(ole_VariantChangeType) {
    uint32_t dst = a[0], src = a[1], vt = a[3] & 0xFFFu, tmp[4], i;
    int ok;
    double d;
    uint16_t svt = x86_rd16(C, src);
    if (svt & 0x4000) {                                         /* VT_BYREF: the value it points at */
        uint32_t t = qw_alloc(w, 16), p = RD32(src + 8), r, b2[4];
        uint16_t base = (uint16_t)(svt & 0xFFFu);
        WR32(t, base); WR32(t + 4, 0); WR32(t + 12, 0);
        if (base == 12) { for (i = 0; i < 16; i += 4) WR32(t + i, RD32(p + i)); }
        else { WR32(t + 8, RD32(p)); if (base == 5 || base == 7 || base == 6 || base == 20 || base == 21) WR32(t + 12, RD32(p + 4)); }
        b2[0] = dst; b2[1] = t; b2[2] = a[2]; b2[3] = a[3];
        r = ole_VariantChangeType(w, b2);
        qw_free(w, t);
        return r;
    }
    if ((svt & 0xFFFu) == vt) {
        if (dst != src) { uint32_t b[2] = { dst, src }; return ole_VariantCopy(w, b); }
        return 0;
    }
    if ((vt == 9 || vt == 13) && ((svt & 0xFFFu) == 9 || (svt & 0xFFFu) == 13 || (svt & 0xFFFu) == 0)) {   /* objects: QueryInterface */
        static const uint8_t iu[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
        uint32_t o = (svt & 0xFFFu) ? RD32(src + 8) : 0, iid = qw_alloc(w, 16), out = qw_alloc(w, 4), hr = 0;
        for (i = 0; i < 16; i++) x86_wr8(C, iid + i, i == 1 && vt == 9 ? 4 : i == 2 && vt == 9 ? 2 : iu[i]);
        WR32(out, 0);
        if (o) hr = qw_call(w, RD32(RD32(o)), 3, o, iid, out, 0);
        if (!hr) { WR32(dst, vt); WR32(dst + 4, 0); WR32(dst + 8, RD32(out)); WR32(dst + 12, 0); }
        qw_free(w, iid); qw_free(w, out);
        return hr ? 0x80020005u : 0;
    }
    if (vt == 8) {                                              /* to a string */
        char t[64];
        int n;
        uint32_t s;
        d = var_num(w, src, &ok);
        if (!ok) { qw_log(w, "VariantChangeType %u -> string: not supported", svt); return 0x80020005u; }
        if ((x86_rd16(C, src) & 0xFFFu) == 11) n = snprintf(t, sizeof(t), "%s", d ? "True" : "False");
        else n = snprintf(t, sizeof(t), "%.15g", d);
        s = bstr_new(w, 0, (uint32_t)n);
        for (i = 0; i < (uint32_t)n; i++) x86_wr16(C, s + i * 2, (uint8_t)t[i]);
        if (dst == src) { uint32_t b[1] = { dst }; ole_VariantClear(w, b); }
        WR32(dst, 8); WR32(dst + 4, 0); WR32(dst + 8, s); WR32(dst + 12, 0);
        return 0;
    }
    d = var_num(w, src, &ok);
    if (!ok) { qw_log(w, "VariantChangeType %u -> %u: not supported", svt, vt); return 0x80020005u; }   /* DISP_E_TYPEMISMATCH */
    tmp[0] = vt; tmp[1] = 0; tmp[2] = 0; tmp[3] = 0;
    switch (vt) {
    case 0: case 1: break;
    case 2: case 3: case 22: case 10: case 16: tmp[2] = (uint32_t)(int32_t)(d < 0 ? d - 0.5 : d + 0.5); break;
    case 17: case 18: case 19: case 23: tmp[2] = (uint32_t)(d + 0.5); break;
    case 11: tmp[2] = d != 0 ? 0xFFFFu : 0; break;
    case 4: { float f = (float)d; memcpy(&tmp[2], &f, 4); break; }
    case 5: case 7: { uint64_t u; memcpy(&u, &d, 8); tmp[2] = (uint32_t)u; tmp[3] = (uint32_t)(u >> 32); break; }
    default: qw_log(w, "VariantChangeType %u -> %u: not supported", svt, vt); return 0x80020005u;
    }
    if (dst == src) { uint32_t b[1] = { dst }; ole_VariantClear(w, b); }
    for (i = 0; i < 4; i++) WR32(dst + i * 4, tmp[i]);
    return 0;
}
FN(ole_VariantChangeTypeEx) { uint32_t b[4] = { a[0], a[1], a[3], a[4] }; return ole_VariantChangeType(w, b); }   /* (dst, src, lcid, flags, vt) */

/* SAFEARRAY: cDims, fFeatures, cbElements, cLocks, pvData, bounds (last dimension first); the
   variant type sits 4 bytes before (FADF_HAVEVARTYPE) */
static uint32_t sa_elem_size(uint32_t vt)
{
    switch (vt) { case 12: return 16; case 2: case 11: case 18: return 2; case 16: case 17: return 1; case 5: case 6: case 7: case 20: case 21: return 8; default: return 4; }
}
static uint32_t sa_count(qwin *w, uint32_t sa)
{
    uint32_t n = 1, d, dims = x86_rd16(C, sa);
    for (d = 0; d < dims; d++) n *= RD32(sa + 16 + d * 8);
    return n;
}
static uint32_t sa_new(qwin *w, uint32_t vt, uint32_t dims, const uint32_t *cnt, const int32_t *lb)
{
    uint32_t m = qw_alloc(w, 4 + 16 + dims * 8), sa = m + 4, es = sa_elem_size(vt), n = 1, d, data;
    uint16_t feat = 0x80;                                        /* FADF_HAVEVARTYPE */
    for (d = 0; d < dims; d++) n *= cnt[d];
    if (vt == 8) feat |= 0x100; else if (vt == 12) feat |= 0x800; else if (vt == 13) feat |= 0x200; else if (vt == 9) feat |= 0x400;
    WR32(m, vt);
    x86_wr16(C, sa, (uint16_t)dims); x86_wr16(C, sa + 2, feat);
    WR32(sa + 4, es); WR32(sa + 8, 0);
    data = qw_alloc(w, n * es ? n * es : 4);
    for (d = 0; d < n * es; d += 4) WR32(data + d, 0);
    WR32(sa + 12, data);
    for (d = 0; d < dims; d++) { WR32(sa + 16 + (dims - 1 - d) * 8, cnt[d]); WR32(sa + 20 + (dims - 1 - d) * 8, (uint32_t)lb[d]); }
    return sa;
}
FN(ole_SafeArrayCreate) {                                        /* (vt, cDims, SAFEARRAYBOUND *) */
    uint32_t cnt[8], d;
    int32_t lb[8];
    if (!a[1] || a[1] > 8) return 0;
    for (d = 0; d < a[1]; d++) { cnt[d] = RD32(a[2] + d * 8); lb[d] = (int32_t)RD32(a[2] + d * 8 + 4); }
    if (w->verbose) qw_log(w, "SafeArrayCreate(vt %u, dims %u, count %u, lbound %d) from %08x", a[0], a[1], cnt[0], lb[0], x86_rd32(C, w->cpu.r[X86_ESP]));
    return sa_new(w, a[0] & 0xFFFu, a[1], cnt, lb);
}
FN(ole_SafeArrayCreateVector) {                                  /* (vt, lbound, count) */
    uint32_t cnt = a[2];
    int32_t lb = (int32_t)a[1];
    return sa_new(w, a[0] & 0xFFFu, 1, &cnt, &lb);
}
static uint32_t sa_vt(qwin *w, uint32_t sa) { uint16_t f = x86_rd16(C, sa + 2); return (f & 0x80) ? RD32(sa - 4) : (f & 0x100) ? 8 : (f & 0x800) ? 12 : (f & 0x200) ? 13 : (f & 0x400) ? 9 : 3; }
FN(ole_SafeArrayDestroy) {
    uint32_t sa = a[0], n, i, vt, es, data;
    if (!sa) return 0;
    n = sa_count(w, sa); vt = sa_vt(w, sa); es = RD32(sa + 4); data = RD32(sa + 12);
    for (i = 0; i < n && data; i++) {
        uint32_t e = data + i * es;
        if (vt == 8 && RD32(e)) qw_free(w, RD32(e) - 4u);
        else if (vt == 12) { uint32_t b[1] = { e }; ole_VariantClear(w, b); }
        else if ((vt == 9 || vt == 13) && RD32(e)) qw_call(w, RD32(RD32(RD32(e)) + 8), 1, RD32(e), 0, 0, 0);
    }
    if (data) qw_free(w, data);
    qw_free(w, sa - 4);
    return 0;
}
FN(ole_SafeArrayGetDim) { return a[0] ? x86_rd16(C, a[0]) : 0; }
FN(ole_SafeArrayGetElemsize) { return a[0] ? RD32(a[0] + 4) : 0; }
static uint32_t sa_bound(qwin *w, uint32_t sa, uint32_t dim) { return sa + 16 + (x86_rd16(C, sa) - dim) * 8; }   /* dim from 1 */
FN(ole_SafeArrayGetUBound) {
    if (!a[0] || a[1] < 1 || a[1] > x86_rd16(C, a[0])) return 0x8002000Bu;   /* DISP_E_BADINDEX */
    { uint32_t b = sa_bound(w, a[0], a[1]); WR32(a[2], RD32(b + 4) + RD32(b) - 1); }
    return 0;
}
FN(ole_SafeArrayGetLBound) {
    if (!a[0] || a[1] < 1 || a[1] > x86_rd16(C, a[0])) return 0x8002000Bu;
    WR32(a[2], RD32(sa_bound(w, a[0], a[1]) + 4));
    return 0;
}
static int sa_offset(qwin *w, uint32_t sa, uint32_t idx, uint32_t *off)
{
    uint32_t dims = x86_rd16(C, sa), d, o = 0, mul = 1;
    for (d = 1; d <= dims; d++) {                                /* rgIndices: first dimension first */
        uint32_t b = sa_bound(w, sa, d), cnt = RD32(b);
        int32_t i = (int32_t)RD32(idx + (d - 1) * 4) - (int32_t)RD32(b + 4);
        if (i < 0 || (uint32_t)i >= cnt) return 0;
        o += (uint32_t)i * mul; mul *= cnt;
    }
    *off = RD32(sa + 12) + o * RD32(sa + 4);
    return 1;
}
FN(ole_SafeArrayGetElement) {                                    /* (sa, indices, pv) */
    uint32_t e, vt, es, i;
    if (!a[0] || !sa_offset(w, a[0], a[1], &e)) return 0x8002000Bu;
    vt = sa_vt(w, a[0]); es = RD32(a[0] + 4);
    if (vt == 8) WR32(a[2], RD32(e) ? bstr_new(w, RD32(e), RD32(RD32(e) - 4u) / 2u) : 0);
    else if (vt == 12) { uint32_t b[2] = { a[2], e }; ole_VariantCopy(w, b); }
    else for (i = 0; i < es; i++) x86_wr8(C, a[2] + i, x86_rd8(C, e + i));
    return 0;
}
FN(ole_SafeArrayPutElement) {                                    /* (sa, indices, pv) */
    uint32_t e, vt, es, i;
    if (!a[0] || !sa_offset(w, a[0], a[1], &e)) return 0x8002000Bu;
    vt = sa_vt(w, a[0]); es = RD32(a[0] + 4);
    if (vt == 8) { if (RD32(e)) qw_free(w, RD32(e) - 4u); WR32(e, a[2] ? bstr_new(w, a[2], RD32(a[2] - 4u) / 2u) : 0); }
    else if (vt == 12) { uint32_t b[2] = { e, a[2] }, c[1] = { e }; ole_VariantClear(w, c); ole_VariantCopy(w, b); }
    else for (i = 0; i < es; i++) x86_wr8(C, e + i, x86_rd8(C, a[2] + i));
    return 0;
}
FN(ole_SafeArrayCopy) {                                          /* (sa, out) */
    uint32_t sa = a[0], dims, cnt[8], d, n, i, vt, es, src, dst, out;
    int32_t lb[8];
    if (!sa) { WR32(a[1], 0); return 0; }
    dims = x86_rd16(C, sa); vt = sa_vt(w, sa);
    for (d = 0; d < dims && d < 8; d++) { uint32_t b = sa_bound(w, sa, d + 1); cnt[d] = RD32(b); lb[d] = (int32_t)RD32(b + 4); }
    if (w->verbose) qw_log(w, "SafeArrayCopy(%08x): dims %u features %04x size %u locks %u data %08x count %u lbound %d vt %u [-4] %08x",
                           sa, dims, x86_rd16(C, sa + 2), RD32(sa + 4), RD32(sa + 8), RD32(sa + 12), dims ? cnt[0] : 0, dims ? lb[0] : 0, vt, RD32(sa - 4));
    out = sa_new(w, vt, dims, cnt, lb);
    n = sa_count(w, sa); es = RD32(sa + 4); src = RD32(sa + 12); dst = RD32(out + 12);
    for (i = 0; i < n; i++) {
        uint32_t s = src + i * es, t = dst + i * es, k;
        if (vt == 8) WR32(t, RD32(s) ? bstr_new(w, RD32(s), RD32(RD32(s) - 4u) / 2u) : 0);
        else if (vt == 12) { uint32_t b[2] = { t, s }; ole_VariantCopy(w, b); }
        else for (k = 0; k < es; k++) x86_wr8(C, t + k, x86_rd8(C, s + k));
        if ((vt == 9 || vt == 13) && RD32(t)) qw_call(w, RD32(RD32(RD32(t)) + 4), 1, RD32(t), 0, 0, 0);
    }
    WR32(a[1], out);
    return 0;
}
FN(ole_SafeArrayRedim) {                                         /* (sa, SAFEARRAYBOUND *): the last dimension only */
    uint32_t sa = a[0], old_n, new_n, es, data, nd, cnt0;
    if (!sa || !a[1] || RD32(sa + 8)) return sa ? 0x8002000Du : 0x80070057u;   /* DISP_E_ARRAYISLOCKED */
    old_n = sa_count(w, sa); es = RD32(sa + 4); data = RD32(sa + 12);
    cnt0 = RD32(sa + 16);
    new_n = cnt0 ? old_n / cnt0 * RD32(a[1]) : RD32(a[1]);
    nd = qw_alloc(w, new_n * es ? new_n * es : 4);
    {
        uint32_t i, keep = (old_n < new_n ? old_n : new_n) * es;
        for (i = 0; i < new_n * es; i++) x86_wr8(C, nd + i, i < keep ? x86_rd8(C, data + i) : 0);
    }
    if (data) qw_free(w, data);
    WR32(sa + 12, nd);
    WR32(sa + 16, RD32(a[1])); WR32(sa + 20, RD32(a[1] + 4));
    return 0;
}
/* DispGetParam(DISPPARAMS *, position, vt, VARIANT *result, UINT *argerr) */
FN(ole_DispGetParam) {
    uint32_t dp = a[0], rgv = RD32(dp), named = RD32(dp + 4), n = RD32(dp + 8), nn = RD32(dp + 12), i, arg = 0, b[4], hr;
    int found = 0;
    for (i = 0; i < nn; i++) if (RD32(named + i * 4) == a[1]) { arg = rgv + i * 16; found = 1; }
    if (!found && a[1] < n - nn) { arg = rgv + (n - 1 - a[1]) * 16; found = 1; }
    if (!found) return 0x80020004u;                            /* DISP_E_PARAMNOTFOUND */
    WR32(a[3], 0); WR32(a[3] + 4, 0); WR32(a[3] + 8, 0); WR32(a[3] + 12, 0);
    b[0] = a[3]; b[1] = arg; b[2] = 0; b[3] = a[2];
    hr = ole_VariantChangeType(w, b);
    if (hr && a[4]) WR32(a[4], a[1]);
    return hr;
}
FN(ole_SafeArrayLock) { if (a[0]) WR32(a[0] + 8, RD32(a[0] + 8) + 1); return 0; }
FN(ole_SafeArrayUnlock) { if (a[0] && RD32(a[0] + 8)) WR32(a[0] + 8, RD32(a[0] + 8) - 1); return 0; }
FN(ole_SafeArrayAccessData) { if (!a[0]) return 0x80070057u; WR32(a[1], RD32(a[0] + 12)); return ole_SafeArrayLock(w, a); }
FN(ole_SafeArrayUnaccessData) { return ole_SafeArrayUnlock(w, a); }
FN(ole_SysStringByteLen) { UNUSED; return a[0] ? RD32(a[0] - 4u) : 0; }
FN(ole_SysAllocStringByteLen) {                                  /* (const char *, bytes) */
    uint32_t m = qw_alloc(w, a[1] + 6u), i;
    WR32(m, a[1]);
    for (i = 0; i < a[1]; i++) x86_wr8(C, m + 4 + i, a[0] ? x86_rd8(C, a[0] + i) : 0);
    x86_wr16(C, m + 4 + a[1], 0);
    return m + 4;
}
/* error info: none is kept */
FN(ole_SetErrorInfo) { UNUSED; return 0; }
FN(ole_GetErrorInfo) { if (a[1]) WR32(a[1], 0); return 1; }        /* S_FALSE */
FN(ole_CreateErrorInfo) { if (a[0]) WR32(a[0], 0); return 0x8007000Eu; }   /* E_OUTOFMEMORY: callers then skip it */

/* ================================================================ system DLLs as files */
/* Our system DLLs have a version too: games refuse to start below the DirectX they need, and
 * The Gungan Frontier reads the answer without checking it. As in a real block, the fixed part
 * follows a header of 0x28 bytes. Other files report the version resource they carry: Inno
 * Setup stops with "Internal error S104" when the SHFOLDR.DLL it unpacked has none. */
#define VER_BLOCK 0x400u
/* Builds a version resource node: wLength (set by vb_end), wValueLength, wType, the key in UTF-16,
   the value; both 4-byte aligned. Returns where the children go. */
static void le32put(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t vb_begin(uint8_t *b, uint32_t at, const char *key, int type, const uint8_t *val, uint32_t vbytes, uint32_t vlen)
{
    uint32_t q = at + 6, i;
    for (i = 0; key[i]; i++) { b[q] = (uint8_t)key[i]; b[q + 1] = 0; q += 2; }
    b[q] = b[q + 1] = 0; q += 2;
    q = (q + 3) & ~3u;
    if (vbytes) memcpy(b + q, val, vbytes);
    q = (q + vbytes + 3) & ~3u;
    b[at + 2] = (uint8_t)vlen; b[at + 3] = (uint8_t)(vlen >> 8); b[at + 4] = (uint8_t)type; b[at + 5] = 0;
    return q;
}
static void vb_end(uint8_t *b, uint32_t at, uint32_t end) { b[at] = (uint8_t)(end - at); b[at + 1] = (uint8_t)((end - at) >> 8); }
#define VER_FIXED 0x28u
/* The core of Windows (kernel32, kernelbase, ntdll, user32): programs read the build of Windows
   from it (Chromium: kernelbase.dll), so it has the version the system reports, 10.0.19041. */
static int version_is_core(qwin *w, uint32_t path)
{
    static const char *const core[] = { "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll", "gdi32.dll", NULL };
    char p[300];
    const char *b;
    int i;
    rd_str(w, path, p, sizeof(p));
    b = strrchr(p, '\\');
    b = b ? b + 1 : p;
    for (i = 0; core[i]; i++) if (!strcasecmp(b, core[i])) return 1;
    return 0;
}
static int version_is_system(qwin *w, uint32_t path)
{
    char p[300];
    const char *b;
    rd_str(w, path, p, sizeof(p));
    b = strrchr(p, '\\');
    /* DDHELP.EXE and such are asked for too: all of the system folder has our version. */
    if (!strncasecmp(p, "C:\\WINDOWS\\SYSTEM", 17)) return 1;
    if (version_is_core(w, path)) return 1;
    return qw_is_hle_dll(b ? b + 1 : p);
}
static uint32_t le32at(const uint8_t *d, uint32_t n, uint32_t o) { return o + 4u <= n && o + 4u > o ? (uint32_t)d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24 : 0u; }
/* The file offset of an address, from the section that holds it; 0 if none does. */
static uint32_t rva_off(const uint8_t *d, uint32_t n, uint32_t sec, uint32_t nsec, uint32_t r)
{
    uint32_t k;
    for (k = 0; k < nsec; k++) {
        uint32_t s = sec + k * 40u, va = le32at(d, n, s + 12), vs = le32at(d, n, s + 8), rs = le32at(d, n, s + 16);
        if (r >= va && r < va + (vs > rs ? vs : rs)) return le32at(d, n, s + 20) + (r - va);
    }
    return 0;
}
/* The RT_VERSION resource of a PE file (its first name and language), copied to *out.
   Returns its size, 0 when the file has none. */
static uint32_t version_of_file(qwin *w, uint32_t path, uint8_t **out)
{
    char p[300], host[1200];
    FILE *f;
    uint8_t *d = NULL;
    long fl;
    uint32_t n, pe, nsec, opt, rva, sec, dir = 0, lvl, at = 0, size = 0, off = 0;
    *out = NULL;
    rd_str(w, path, p, sizeof(p));
    qw_fs_map(w, p, host, sizeof(host));
    if (!(f = fopen(host, "rb"))) return 0;
    fseek(f, 0, SEEK_END); fl = ftell(f); fseek(f, 0, SEEK_SET);
    if (fl < 0x100 || fl > (64L << 20) || !(d = (uint8_t *)malloc((size_t)fl)) || fread(d, 1, (size_t)fl, f) != (size_t)fl) { fclose(f); free(d); return 0; }
    fclose(f);
    n = (uint32_t)fl;
#define OFF(r) rva_off(d, n, sec, nsec, r)
    pe = le32at(d, n, 60);
    if (d[0] != 'M' || d[1] != 'Z' || pe + 0x80u > n || memcmp(d + pe, "PE\0\0", 4)) goto done;
    nsec = (uint32_t)(d[pe + 6] | d[pe + 7] << 8);
    opt = (uint32_t)(d[pe + 20] | d[pe + 21] << 8);
    sec = pe + 24u + opt;
    if (opt < 0x78u || sec + nsec * 40u > n) goto done;
    rva = le32at(d, n, pe + 24 + 0x70);
    if (!rva || !(off = OFF(rva))) goto done;
    /* Three levels: type 16, then the first name, then the first language's data entry. */
    for (dir = 0, lvl = 0; lvl < 2; lvl++) {
        uint32_t e, cnt = (le32at(d, n, off + dir + 12) & 0xFFFFu) + (le32at(d, n, off + dir + 12) >> 16);
        for (e = 0, at = 0; e < cnt && e < 4096u; e++)
            if (lvl || le32at(d, n, off + dir + 16 + e * 8) == 16u) { at = le32at(d, n, off + dir + 20 + e * 8); break; }
        if (!(at & 0x80000000u)) goto done;
        dir = at & 0x7FFFFFFFu;
    }
    {
        uint32_t cnt = (le32at(d, n, off + dir + 12) & 0xFFFFu) + (le32at(d, n, off + dir + 12) >> 16), data, from;
        if (!cnt) goto done;
        at = le32at(d, n, off + dir + 20);
        if (at & 0x80000000u) goto done;
        data = le32at(d, n, off + at);
        size = le32at(d, n, off + at + 4);
        from = OFF(data);
        if (!size || size > (1u << 20) || !from || from + size > n || !(*out = (uint8_t *)malloc(size))) { size = 0; goto done; }
        memcpy(*out, d + from, size);
    }
#undef OFF
done:
    free(d);
    return size;
}
/* A real block holds UTF-16 text; VerQueryValueA answers in ANSI, which it writes into the
   second half of the buffer, so the size asked for is twice the resource. */
FN(c_GetFileVersionInfoSizeA) {
    uint8_t *v;
    uint32_t k;
    if (a[1]) WR32(a[1], 0);
    if (version_is_system(w, a[0])) return VER_BLOCK;
    k = version_of_file(w, a[0], &v);
    free(v);
    if (!k && w->verbose) { char p[300]; rd_str(w, a[0], p, sizeof(p)); qw_log(w, "GetFileVersionInfoSize(%s): no version", p); }
    return k ? k * 2u : 0;
}
FN(c_GetFileVersionInfoA) {
    uint32_t i;
    uint8_t *v;
    if (!version_is_system(w, a[0])) {
        uint32_t k = version_of_file(w, a[0], &v);
        if (!k) return 0;
        for (i = 0; i < a[2]; i++) x86_wr8(C, a[3] + i, i < k ? v[i] : 0);
        free(v);
        return 1;
    }
    if (a[2] < VER_BLOCK) return 0;
    {   /* VS_VERSIONINFO as Windows has it: the fixed part at 0x28, then StringFileInfo\040904B0
           with FileVersion, ProductVersion and CompanyName, and VarFileInfo\Translation. The
           core of Windows has the build the system reports, the rest the version of DirectX 9.0c
           (4.09.00.0904), as the registry says. 3DMark2001 reads d3d8.dll's FileVersion text. */
        uint8_t b[VER_BLOCK];
        uint8_t fixed[52];
        int core = version_is_core(w, a[0]);
        uint32_t ms = core ? 0x000A0000u : 0x00040009u, ls = core ? 0x4A610E34u : 0x00000384u, root, sfi, st, vfi, tr, pp, k;
        const char *ver = core ? "10.0.19041.3636" : "4.09.00.0904";
        const char *names[3] = { "FileVersion", "ProductVersion", "CompanyName" };
        const char *vals[3] = { ver, ver, "Microsoft Corporation" };
        static const uint8_t trans[4] = { 0x09, 0x04, 0xE4, 0x04 };
        memset(b, 0, sizeof b);
        memset(fixed, 0, sizeof fixed);
        le32put(fixed, 0xFEEF04BDu); le32put(fixed + 4, 0x00010000u);
        le32put(fixed + 8, ms); le32put(fixed + 12, ls); le32put(fixed + 16, ms); le32put(fixed + 20, ls);
        le32put(fixed + 24, 0x3Fu); le32put(fixed + 32, 0x40004u); le32put(fixed + 36, 2u);
        root = 0; pp = vb_begin(b, root, "VS_VERSION_INFO", 0, fixed, 52, 52);
        sfi = pp; pp = vb_begin(b, sfi, "StringFileInfo", 1, NULL, 0, 0);
        {   /* English in code page 1252 (the DirectX DLLs of Windows 9x; 3DMark2001 asks for it
               by name) and in Unicode */
            static const char *const tables[2] = { "040904E4", "040904B0" };
            uint32_t t;
            for (t = 0; t < 2; t++) {
                st = pp; pp = vb_begin(b, st, tables[t], 1, NULL, 0, 0);
                for (k = 0; k < 3; k++) {
                    uint8_t u[64];
                    uint32_t n = (uint32_t)strlen(vals[k]) + 1, j, one = pp;
                    for (j = 0; j < n; j++) { u[j * 2] = (uint8_t)vals[k][j]; u[j * 2 + 1] = 0; }
                    pp = vb_begin(b, one, names[k], 1, u, n * 2, n);
                    vb_end(b, one, pp);
                }
                vb_end(b, st, pp);
            }
        }
        vb_end(b, sfi, pp);
        vfi = pp; pp = vb_begin(b, vfi, "VarFileInfo", 1, NULL, 0, 0);
        tr = pp; pp = vb_begin(b, tr, "Translation", 0, trans, 4, 4);
        vb_end(b, tr, pp); vb_end(b, vfi, pp); vb_end(b, root, pp);
        /* the block, then room for VerQueryValueA's ANSI copies (VER_BLOCK is twice the block) */
        for (k = 0; k < VER_BLOCK; k++) x86_wr8(C, a[3] + k, k < pp ? b[k] : 0);
    }
    return 1;
}
/* Walks the blocks: wLength, wValueLength, wType, the key in UTF-16, the value, the children,
   each on a 4-byte boundary. "\" is the fixed part; text values come back as ANSI. */
static uint32_t ver_query(qwin *w, uint32_t *a, int wide)
{
    char q[200], *part, *next;
    uint32_t blk = a[0], total = x86_rd16(C, a[0]), val, vlen;
    if (wide) { uint32_t i; for (i = 0; i + 1 < sizeof(q) && x86_rd16(C, a[1] + 2 * i); i++) q[i] = (char)x86_rd16(C, a[1] + 2 * i); q[i] = 0; }
    else rd_str(w, a[1], q, sizeof(q));
    if (a[2]) WR32(a[2], 0);
    if (a[3]) WR32(a[3], 0);
    for (part = q; *part; part = next) {
        while (*part == '\\') part++;
        if (!*part) break;
        for (next = part; *next && *next != '\\'; next++) ;
        if (*next) *next++ = 0;
        uint32_t len = x86_rd16(C, blk), key = blk + 6, c = key, child, found = 0;
        while (x86_rd16(C, c)) c += 2;
        child = ((c + 2 + 3) & ~3u) + ((x86_rd16(C, blk + 2) * (x86_rd16(C, blk + 4) == 1 ? 2u : 1u) + 3) & ~3u);
        while (child + 6 < blk + len) {
            uint32_t cl = x86_rd16(C, child), k = 0;
            char name[100];
            if (cl < 6) break;
            for (c = child + 6; k + 1 < sizeof(name) && x86_rd16(C, c); c += 2) name[k++] = (char)x86_rd16(C, c);
            name[k] = 0;
            if (!strcasecmp(name, part)) { blk = child; found = 1; break; }
            child = (child + cl + 3) & ~3u;
        }
        if (!found) { if (w->verbose > 1) { char q2[200]; rd_str(w, a[1], q2, sizeof(q2)); qw_log(w, "VerQueryValue(%s): no %s", q2, part); } return 0; }
    }
    {
        uint32_t c = blk + 6;
        while (x86_rd16(C, c)) c += 2;
        val = (c + 2 + 3) & ~3u;
        vlen = x86_rd16(C, blk + 2);
    }
    if (blk == a[0]) {                                     /* "\": VS_FIXEDFILEINFO */
        if (RD32(val) != 0xFEEF04BDu) val = a[0] + VER_FIXED;   /* our own block has no key */
        if (RD32(val) != 0xFEEF04BDu) return 0;
        vlen = 0x34u;
    } else if (x86_rd16(C, blk + 4) == 1 && !wide) {      /* text: an ANSI copy in the second half */
        uint32_t to = a[0] + total + (val - a[0]), i;
        for (i = 0; i < vlen; i++) x86_wr8(C, to + i, (uint8_t)x86_rd16(C, val + i * 2));
        val = to;
    }
    if (a[2]) WR32(a[2], val);
    if (a[3]) WR32(a[3], vlen);
    return 1;
}
FN(c_VerQueryValueA) { return ver_query(w, a, 0); }
FN(c_VerQueryValueW) { return ver_query(w, a, 1); }   /* text values stay UTF-16 */
/* Some engines look for ddraw.dll in the system directory before loading it. */
#define FIND_FAKE 0x7E700001u
static int is_system_dll_path(const char *p)
{
    const char *b = strrchr(p, '\\');
    static const char *const helpers[] = { "ddhelp.exe", "ddraw16.dll", "dsound.vxd", "d3dim.dll", "d3drm.dll", NULL };   /* the rest of DirectX */
    int i;
    if (strncasecmp(p, "C:\\WINDOWS\\SYSTEM", 17) || !b) return 0;
    for (i = 0; helpers[i]; i++) if (!strcasecmp(b + 1, helpers[i])) return 1;
    return qw_is_hle_dll(b + 1);
}
FN(c_FindFirstFileA) {
    char p[300];
    rd_str(w, a[0], p, sizeof(p));
    if (is_system_dll_path(p)) {
        uint32_t k;
        const char *b = strrchr(p, '\\') + 1;
        const uint64_t ft = (893980800ull + 11644473600ull) * 10000000ull;   /* 1 May 1998: setups compare dates, localtime fails on 1601 */
        for (k = 0; k < 320; k += 4) WR32(a[1] + k, 0);
        WR32(a[1], 0x20);
        for (k = 4; k < 28; k += 8) { WR32(a[1] + k, (uint32_t)ft); WR32(a[1] + k + 4, (uint32_t)(ft >> 32)); }
        WR32(a[1] + 32, 100000);
        wr_str(w, a[1] + 44, 260, b);
        return FIND_FAKE;
    }
    {
        uint32_t r = call_api(w, "files-next", "FindFirstFileA", a);
        if (w->verbose && r == 0xFFFFFFFFu) qw_log(w, "FindFirstFile(%s): nothing found", p);
        else if (w->verbose > 1) qw_log(w, "FindFirstFile(%s)", p);
        return r;
    }
}
FN(c_FindClose) {
    if (a[0] == FIND_FAKE) return 1;
    return call_api(w, "files-next", "FindClose", a);
}
FN(c_FindNextFileA) {
    if (a[0] == FIND_FAKE) { w->last_error = 18; return 0; }
    return call_api(w, "files-next", "FindNextFileA", a);
}

/* ================================================================ small answers */
FN(c_GetPaletteEntries) { UNUSED; if (a[3]) { uint32_t i; for (i = 0; i < a[2]; i++) WR32(a[3] + i * 4, 0); } return a[2]; }
FN(c_GetDIBColorTable) { return qw_dib_getcolortable(w, a[0], a[1], a[2], a[3]); }
FN(c_GetShortPathNameA) { char p[300]; rd_str(w, a[0], p, sizeof(p)); return wr_str(w, a[1], a[2], p); }
FN(c_FatalAppExitA) { char m[200]; rd_str(w, a[1], m, sizeof(m)); qw_log(w, "FatalAppExit: %s", m); w->exiting = 1; C->stop = 1; return 0; }
FN(c_GetClipBox) { if (a[1]) { WR32(a[1], 0); WR32(a[1] + 4, 0); WR32(a[1] + 8, 640); WR32(a[1] + 12, 480); } return 2; /* SIMPLEREGION */ }
FN(c_GetProcessVersion) { UNUSED; return 0x00040000u; }
/* RegQueryValue(key, subkey, buffer, size): the default value of the subkey, a string */
static uint32_t reg_query_default(qwin *w, uint32_t hk, uint32_t sub, uint32_t buf, uint32_t pcb, int wide)
{
    char p[160];
    qval *v;
    uint32_t n, i, cap;
    reg_load();
    reg_path(w, hk, sub, p, sizeof(p));
    v = val_find(p, "");
    if (!v && !key_exists(p)) return 2;
    n = v && v->data ? (uint32_t)strnlen((const char *)v->data, v->size) : 0;
    cap = pcb ? RD32(pcb) : 0;
    if (pcb) WR32(pcb, (n + 1) * (wide ? 2u : 1u));
    if (!buf) return 0;
    if ((n + 1) * (wide ? 2u : 1u) > cap) return 234;                 /* ERROR_MORE_DATA */
    for (i = 0; i < n; i++) { if (wide) WR16(buf + i * 2, v->data[i]); else WR8(buf + i, v->data[i]); }
    if (wide) WR16(buf + n * 2, 0); else WR8(buf + n, 0);
    return 0;
}
FN(c_RegQueryValueA) { return reg_query_default(w, a[0], a[1], a[2], a[3], 0); }
FN(c_RegQueryValueW) {
    uint32_t sub = 0, r, i;
    if (a[1]) {
        sub = qw_alloc(w, 260);
        for (i = 0; i < 259; i++) { uint16_t c = RD16(a[1] + i * 2); WR8(sub + i, c < 256 ? (uint8_t)c : '?'); if (!c) break; }
        WR8(sub + 259, 0);
    }
    r = reg_query_default(w, a[0], sub, a[2], a[3], 1);
    if (sub) qw_free(w, sub);
    return r;
}
/* No codecs: only metric asked by games at start, the largest format size, gets an answer. */
FN(c_LoadLibraryExA) {
    const qhle *e = qw_find_hle("kernel32", "LoadLibraryA");
    uint32_t b[16];
    memset(b, 0, sizeof(b));
    b[0] = a[0];
    return e ? e->fn(w, b) : 0;
}
/* CoLoadLibrary (name, autofree) and CoFreeLibrary: InstallShield loads a DLL that way to call
 * its DllRegisterServer. Same as LoadLibraryW and FreeLibrary. */
FN(c_CoLoadLibrary) {
    const qhle *e = qw_find_hle("kernel32", "LoadLibraryW");
    uint32_t b[16];
    memset(b, 0, sizeof(b));
    b[0] = a[0];
    return e ? e->fn(w, b) : 0;
}
FN(c_CoFreeLibrary) {
    const qhle *e = qw_find_hle("kernel32", "FreeLibrary");
    uint32_t b[16];
    memset(b, 0, sizeof(b));
    b[0] = a[0];
    if (e) (void)e->fn(w, b);
    return 0;
}
FN(c_StringFromGUID2) {
    char t[64];
    int i, n;
    uint8_t g[16];
    for (i = 0; i < 16; i++) g[i] = x86_rd8(C, a[0] + (uint32_t)i);
    n = snprintf(t, sizeof(t), "{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                 g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    if ((int)a[2] < n + 1) return 0;
    for (i = 0; i <= n; i++) x86_wr16(C, a[1] + (uint32_t)i * 2, (uint16_t)(uint8_t)t[i]);
    return (uint32_t)n + 1;
}
/* GUID <-> "{...}" strings (InstallShield 6's IKernel.exe registers itself with them) */
static int guid_text(qwin *w, uint32_t g, char t[40])
{
    uint8_t b[16];
    int i;
    for (i = 0; i < 16; i++) b[i] = x86_rd8(C, g + (uint32_t)i);
    return snprintf(t, 40, "{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                    b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}
FN(c_StringFromCLSID) {                                        /* (clsid, LPOLESTR *out): CoTaskMem */
    char t[40];
    int i, n = guid_text(w, a[0], t);
    uint32_t m = qw_alloc(w, (uint32_t)(n + 1) * 2u);
    for (i = 0; i <= n; i++) x86_wr16(C, m + (uint32_t)i * 2u, (uint16_t)(uint8_t)t[i]);
    WR32(a[1], m);
    return 0;
}
FN(c_CLSIDFromString) {                                        /* (LPCOLESTR, CLSID *): "{8-4-4-4-12}" */
    char t[64];
    unsigned v[11];
    int i;
    for (i = 0; i < 63; i++) { uint16_t ch = a[0] ? x86_rd16(C, a[0] + (uint32_t)i * 2u) : 0; t[i] = (char)ch; if (!ch) break; }
    t[63] = 0;
    if (sscanf(t, "{%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10]) != 11)
        return 0x800401F3u;                                    /* CO_E_CLASSSTRING */
    WR32(a[1], v[0]); x86_wr16(C, a[1] + 4, (uint16_t)v[1]); x86_wr16(C, a[1] + 6, (uint16_t)v[2]);
    for (i = 0; i < 8; i++) x86_wr8(C, a[1] + 8u + (uint32_t)i, (uint8_t)v[3 + i]);
    return 0;
}
FN(c_CoCreateGuid) {
    uint32_t i;
    for (i = 0; i < 16; i++) x86_wr8(C, a[0] + i, (uint8_t)(rand() >> 7));
    x86_wr8(C, a[0] + 7, (uint8_t)((x86_rd8(C, a[0] + 7) & 0x0F) | 0x40));      /* version 4 */
    x86_wr8(C, a[0] + 8, (uint8_t)((x86_rd8(C, a[0] + 8) & 0x3F) | 0x80));
    return 0;
}
FN(c_ProgIDFromCLSID) { UNUSED; return 0x80040154u; }          /* REGDB_E_CLASSNOTREG */
static uint32_t c_CoCreateInstance(qwin *w, uint32_t *a);
FN(c_CoTreatAsClass) { UNUSED; return 0; }
/* CLSIDFromProgID(progid, clsid *): HKCR\progid\CLSID */
/* Windows' own COM servers that a Windows installation registers itself (script engines, WIC
   codecs, ATL's registrar): with QRX_REACTOS_DIR, the ReactOS DLL registers itself once, through
   its DllRegisterServer, the first time a program asks for one of its classes or ProgIDs. */
static int ros_register(qwin *w, const char *dll)
{
    static char done[16][24];
    uint32_t name, b[2], h, fn, hr;
    int i;
    if (!getenv("QRX_REACTOS_DIR")) return 0;
    for (i = 0; i < 16 && done[i][0]; i++) if (!strcmp(done[i], dll)) return 0;
    if (i < 16) snprintf(done[i], sizeof(done[i]), "%s", dll);
    name = qw_alloc(w, 32);
    wr_str(w, name, 32, dll); b[0] = name;
    h = call_api(w, "kernel32", "LoadLibraryA", b);
    wr_str(w, name, 32, "DllRegisterServer"); b[0] = h; b[1] = name;
    fn = h ? call_api(w, "kernel32", "GetProcAddress", b) : 0;
    qw_free(w, name);
    if (!fn) return 0;
    hr = qw_call(w, fn, 0, 0, 0, 0, 0);
    qw_log(w, "%s DllRegisterServer: %08x", dll, hr);
    return 1;
}
void qw_ros_register_loaded(qwin *w, const char *dll) { ros_register(w, dll); }
static const char *ros_server_of_progid(const char *p)
{
    if (!strncasecmp(p, "VBScript", 8)) return "vbscript.dll";
    if (!strncasecmp(p, "JScript", 7) || !strncasecmp(p, "JavaScript", 10) || !strncasecmp(p, "ECMAScript", 10)) return "jscript.dll";
    if (!strncasecmp(p, "Scripting.", 10)) return "scrrun.dll";
    return NULL;
}
FN(c_CLSIDFromProgID) {
    char p[200], key[260], val[64];
    uint32_t k, ws, b2[2], r;
    for (k = 0; k < sizeof(p) - 1; k++) { uint16_t ch = a[0] ? x86_rd16(C, a[0] + k * 2u) : 0; p[k] = (char)ch; if (!ch) break; }
    p[sizeof(p) - 1] = 0;
    snprintf(key, sizeof(key), "hkcr\\%s\\clsid", p);
    if (!qw_reg_read_str(key, "", val, sizeof(val))) {
        const char *srv = ros_server_of_progid(p);
        if (!srv || !ros_register(w, srv) || !qw_reg_read_str(key, "", val, sizeof(val))) { qw_log(w, "CLSIDFromProgID(%s): not registered", p); return 0x800401F3u; }   /* CO_E_CLASSSTRING */
    }
    ws = qw_alloc(w, 2u * (uint32_t)strlen(val) + 2u);
    for (k = 0; k <= strlen(val); k++) x86_wr16(C, ws + k * 2u, (uint8_t)val[k]);
    b2[0] = ws; b2[1] = a[1];
    r = c_CLSIDFromString(w, b2);
    qw_free(w, ws);
    return r;
}
/* streams of objects: the class ID, then what IPersistStream writes */
FN(c_WriteClassStm) { return qw_call(w, RD32(RD32(a[0]) + 16), 4, a[0], a[1], 16, 0); }   /* IStream::Write */
FN(c_ReadClassStm) {
    uint32_t got = qw_alloc(w, 4), hr;
    WR32(got, 0);
    hr = qw_call(w, RD32(RD32(a[0]) + 12), 4, a[0], a[1], 16, got);                       /* IStream::Read */
    if (!hr && RD32(got) != 16) hr = 0x80030026u;                                            /* STG_E_READFAULT */
    qw_free(w, got);
    return hr;
}
FN(c_OleSaveToStream) {                                        /* (IPersistStream *, IStream *) */
    uint32_t cls = qw_alloc(w, 16), hr, b2[2];
    if (!a[0]) { uint32_t i; for (i = 0; i < 16; i += 4) WR32(cls + i, 0); b2[0] = a[1]; b2[1] = cls; hr = c_WriteClassStm(w, b2); qw_free(w, cls); return hr; }
    hr = qw_call(w, RD32(RD32(a[0]) + 12), 2, a[0], cls, 0, 0);                              /* IPersist::GetClassID */
    if (!hr) { b2[0] = a[1]; b2[1] = cls; hr = c_WriteClassStm(w, b2); }
    if (!hr) hr = qw_call(w, RD32(RD32(a[0]) + 24), 3, a[0], a[1], 1, 0);                   /* IPersistStream::Save(stm, TRUE) */
    qw_free(w, cls);
    return hr;
}
FN(c_OleLoadFromStream) {                                      /* (IStream *, riid, void **) */
    static const uint8_t iid_ps[16] = { 0x09, 0x01, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };   /* IPersistStream */
    uint32_t cls = qw_alloc(w, 16), piid = qw_alloc(w, 16), out = qw_alloc(w, 4), hr, b2[5], ps, i;
    for (i = 0; i < 16; i++) x86_wr8(C, piid + i, iid_ps[i]);
    WR32(a[2], 0);
    b2[0] = a[0]; b2[1] = cls;
    hr = c_ReadClassStm(w, b2);
    if (!hr) { b2[0] = cls; b2[1] = 0; b2[2] = 5; b2[3] = piid; b2[4] = out; WR32(out, 0); hr = c_CoCreateInstance(w, b2); }
    ps = hr ? 0 : RD32(out);
    if (ps) hr = qw_call(w, RD32(RD32(ps) + 20), 2, ps, a[0], 0, 0);                        /* IPersistStream::Load */
    if (ps && !hr) hr = qw_call(w, RD32(RD32(ps)), 3, ps, a[1], a[2], 0);
    if (ps) qw_call(w, RD32(RD32(ps) + 8), 1, ps, 0, 0, 0);
    qw_free(w, cls); qw_free(w, piid); qw_free(w, out);
    return hr;
}

/* An event or mutex nobody created: not found, what a program checks for its running twin. */
FN(c_OpenEventA) { UNUSED; w->last_error = 2; return 0; }
FN(c_DdeInitializeA) { if (a[0]) WR32(a[0], 1); return 0; }
FN(c_GetKeyboardLayoutList) { if (a[0] > 0 && a[1]) WR32(a[1], 0x04070407u); return 1; }
/* ---- lz32: files packed with COMPRESS.EXE ("SZDD"), and plain ones, read through one call */
#define LZ_MAX 16
#define LZ_BASE 0x7A000000u
static struct { uint8_t *data; uint32_t size, pos; } g_lz[LZ_MAX];
static uint8_t *lz_expand(const uint8_t *src, uint32_t n, uint32_t *out_size)
{
    static const uint8_t magic[8] = { 'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33 };
    uint8_t win[4096], *out;
    uint32_t want, i = 14, o = 0, w = 4096 - 16, k;
    if (n < 14 || memcmp(src, magic, 8)) return NULL;
    want = (uint32_t)src[10] | ((uint32_t)src[11] << 8) | ((uint32_t)src[12] << 16) | ((uint32_t)src[13] << 24);
    out = (uint8_t *)malloc(want ? want : 1);
    if (!out) return NULL;
    memset(win, ' ', sizeof(win));
    while (i < n && o < want) {
        int flags = src[i++], b;
        for (b = 0; b < 8 && i < n && o < want; b++, flags >>= 1) {
            if (flags & 1) {
                out[o++] = win[w] = src[i++];
                w = (w + 1) & 4095;
            } else {
                uint32_t pos, len;
                if (i + 1 >= n) break;
                pos = src[i] | ((src[i + 1] & 0xF0u) << 4);
                len = (src[i + 1] & 0x0Fu) + 3;
                i += 2;
                for (k = 0; k < len && o < want; k++) {
                    out[o++] = win[w] = win[(pos + k) & 4095];
                    w = (w + 1) & 4095;
                }
            }
        }
    }
    *out_size = o;
    return out;
}
/* Takes the whole of an open file into memory, unpacked. Returns an LZ handle. */
static uint32_t lz_take(qwin *w, uint32_t h)
{
    const qhle *sk = qw_find_hle("kernel32", "_llseek"), *rd = qw_find_hle("kernel32", "_lread"), *cl = qw_find_hle("kernel32", "_lclose");
    uint32_t b[16], size, tmp;
    int i;
    uint8_t *data, *x;
    if (!sk || !rd || !cl) return 0xFFFFFFFFu;
    for (i = 0; i < LZ_MAX; i++) if (!g_lz[i].data) break;
    if (i == LZ_MAX) return 0xFFFFFFFFu;
    memset(b, 0, sizeof(b)); b[0] = h; b[1] = 0; b[2] = 2;
    size = sk->fn(w, b);
    memset(b, 0, sizeof(b)); b[0] = h; b[1] = 0; b[2] = 0;
    sk->fn(w, b);
    tmp = qw_alloc(w, size ? size : 1);
    data = (uint8_t *)malloc(size ? size : 1);
    memset(b, 0, sizeof(b)); b[0] = h; b[1] = tmp; b[2] = size;
    rd->fn(w, b);
    if (data) x86_read_mem(C, tmp, data, size);
    qw_free(w, tmp);
    memset(b, 0, sizeof(b)); b[0] = h;
    cl->fn(w, b);
    if (!data) return 0xFFFFFFFFu;
    x = lz_expand(data, size, &tmp);
    if (x) { free(data); data = x; size = tmp; }
    g_lz[i].data = data; g_lz[i].size = size; g_lz[i].pos = 0;
    return LZ_BASE + (uint32_t)i;
}
FN(c_LZOpenFileA) {
    const qhle *op = qw_find_hle("kernel32", "_lopen");
    uint32_t b[16], h;
    if (!op) return 0xFFFFFFFFu;
    memset(b, 0, sizeof(b)); b[0] = a[0]; b[1] = 0;
    h = op->fn(w, b);
    if (h == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    return lz_take(w, h);
}
/* The handle of a file opened otherwise, or one of ours, which stays what it is. */
FN(c_LZInit) {
    if (a[0] - LZ_BASE < LZ_MAX) return a[0];
    return lz_take(w, a[0]);
}
FN(c_LZRead) {
    uint32_t i = a[0] - LZ_BASE, n = a[2];
    if (i >= LZ_MAX || !g_lz[i].data) return 0xFFFFFFFFu;
    if (n > g_lz[i].size - g_lz[i].pos) n = g_lz[i].size - g_lz[i].pos;
    x86_write_mem(C, a[1], g_lz[i].data + g_lz[i].pos, n);
    g_lz[i].pos += n;
    return n;
}
FN(c_LZSeek) {
    uint32_t i = a[0] - LZ_BASE;
    int64_t p;
    (void)w;
    if (i >= LZ_MAX || !g_lz[i].data) return 0xFFFFFFFFu;
    p = a[2] == 0 ? (int64_t)(int32_t)a[1] : a[2] == 1 ? (int64_t)g_lz[i].pos + (int32_t)a[1] : (int64_t)g_lz[i].size + (int32_t)a[1];
    if (p < 0 || p > (int64_t)g_lz[i].size) return 0xFFFFFFFFu;
    g_lz[i].pos = (uint32_t)p;
    return g_lz[i].pos;
}
/* LZCopy (source, dest): the source (an LZ handle or a file, then taken in as LZInit does)
   unpacked into the open file dest; the bytes written. InstallShield's web packages unpack their
   setup with it. */
FN(c_LZCopy) {
    const qhle *wr = qw_find_hle("kernel32", "_lwrite");
    uint32_t src = a[0] - LZ_BASE < LZ_MAX ? a[0] : lz_take(w, a[0]), i = src - LZ_BASE, done = 0, b[16], buf;
    if (i >= LZ_MAX || !g_lz[i].data || !wr) return (uint32_t)-3;          /* LZERROR_READ */
    buf = qw_alloc(w, 0x10000u);
    if (!buf) return (uint32_t)-5;                                         /* LZERROR_GLOBALLOC */
    while (done < g_lz[i].size) {
        uint32_t n = g_lz[i].size - done > 0x10000u ? 0x10000u : g_lz[i].size - done;
        x86_write_mem(C, buf, g_lz[i].data + done, n);
        memset(b, 0, sizeof(b)); b[0] = a[1]; b[1] = buf; b[2] = n;
        if (wr->fn(w, b) != n) { qw_free(w, buf); return (uint32_t)-4; }   /* LZERROR_WRITE */
        done += n;
    }
    qw_free(w, buf);
    if (src != a[0]) { free(g_lz[i].data); g_lz[i].data = NULL; }         /* taken in only for this copy */
    return done;
}
/* VerInstallFile (flags, source name, dest name, source dir, dest dir, current dir, temp file,
   temp length): the source copied to the destination, unpacked if it is LZ-compressed (SZDD).
   3DMark2001's setup installs its engine (IKERNEL.EX_) so. 0 is success. */
/* VerFindFileA (flags, file, windir, appdir, curdir, &curlen, destdir, &destlen): a shared file
   (VFFF_ISSHAREDFILE) goes to the system folder, any other one to the program's folder; no
   older copy is looked for (Out of the Park Baseball 3's Wise setup) */
FN(c_VerFindFileA) {
    char dest[300];
    uint32_t n;
    if (a[0] & 1u) snprintf(dest, sizeof(dest), "C:\\WINDOWS\\SYSTEM\\");
    else rd_str(w, a[3], dest, sizeof(dest));
    if (a[5]) { n = RD32(a[5]); if (a[4] && n) WR8(a[4], 0); WR32(a[5], 1); }
    if (a[7]) { n = RD32(a[7]); if (a[6] && n) wr_str(w, a[6], n, dest); WR32(a[7], (uint32_t)strlen(dest) + 1); }
    return 0;
}
FN(c_VerInstallFileA) {
    char sn[260], dn[260], sd[300], dd[300], src[600], dst[600], hs[1200], hd[1200];
    FILE *f;
    long n;
    uint8_t *d = NULL, *x;
    uint32_t size;
    rd_str(w, a[1], sn, sizeof(sn)); rd_str(w, a[2], dn, sizeof(dn));
    rd_str(w, a[3], sd, sizeof(sd)); rd_str(w, a[4], dd, sizeof(dd));
    snprintf(src, sizeof(src), "%s%s%s", sd, sd[0] && sd[strlen(sd) - 1] != '\\' ? "\\" : "", sn);
    snprintf(dst, sizeof(dst), "%s%s%s", dd, dd[0] && dd[strlen(dd) - 1] != '\\' ? "\\" : "", dn);
    qw_fs_map(w, src, hs, sizeof(hs)); qw_fs_map(w, dst, hd, sizeof(hd));
    if (a[7]) WR32(a[7], 0);
    if (!(f = fopen(hs, "rb"))) { if (w->verbose) qw_log(w, "VerInstallFile: no %s", src); return 0x40000000u; }   /* VIF_CANNOTREADSRC */
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0 || !(d = (uint8_t *)malloc((size_t)n + 1u)) || fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return 0x40000000u; }
    fclose(f);
    size = (uint32_t)n;
    if ((x = lz_expand(d, size, &size)) != NULL) { free(d); d = x; } else size = (uint32_t)n;
    {   /* the destination folder may not exist yet (Common Files\InstallShield\Engine\...) */
        char t[1200]; size_t k;
        snprintf(t, sizeof(t), "%s", hd);
        for (k = 1; t[k]; k++) if (t[k] == '/') { t[k] = 0; mkdir(t, 0755); t[k] = '/'; }
    }
    if (!(f = fopen(hd, "wb")) || fwrite(d, 1, size, f) != size) { if (f) fclose(f); free(d); return 0x00002000u; }   /* VIF_CANNOTCREATE */
    fclose(f);
    free(d);
    if (w->verbose) qw_log(w, "VerInstallFile: %s -> %s (%u bytes)", src, dst, (unsigned)size);
    return 0;
}
FN(c_LZClose) {
    uint32_t i = a[0] - LZ_BASE;
    (void)w;
    if (i < LZ_MAX && g_lz[i].data) { free(g_lz[i].data); g_lz[i].data = NULL; }
    return 0;
}
FN(c_RegisterClipboardFormatA) { static uint32_t next = 0xC000u; UNUSED; return next++; }
/* class factories registered in this process, and in-process servers (InprocServer32 DLLs) */
static struct { uint32_t clsid[4], factory; } g_cfac[32];
static int g_ncfac;
static uint32_t guid_ptr_alloc(qwin *w, const uint8_t *g) { uint32_t m = qw_alloc(w, 16), i; for (i = 0; i < 16; i++) x86_wr8(C, m + i, g[i]); return m; }
FN(c_CoGetClassObject) {                                       /* (clsid, context, server info, riid, ppv) */
    char t[40], key[96], dll[1024];
    int i, fallback = 0;
    if (!a[4]) return 0x80070057u;
    WR32(a[4], 0);
    for (i = 0; i < g_ncfac; i++) {
        int k, same = 1;
        for (k = 0; k < 4; k++) if (g_cfac[i].clsid[k] != RD32(a[0] + (uint32_t)k * 4u)) same = 0;
        if (same) return qw_call(w, RD32(RD32(g_cfac[i].factory)), 3, g_cfac[i].factory, a[3], a[4], 0);
    }
    guid_text(w, a[0], t);
    snprintf(key, sizeof(key), "hkcr\\clsid\\%s\\inprocserver32", t);
    {   /* Windows' own in-process servers a Windows installation registers itself: served by the
           ReactOS DLLs (QRX_REACTOS_DIR) when the registry does not name one. The WIC imaging
           factory decodes JPEG/GIF/PNG pictures for ReactOS' oleaut32 (VB6 forms). */
        static const struct { const char *clsid, *dll; } sys[] = {
            { "{CACAF262-9370-4615-A13B-9F5539DA4C0A}", "windowscodecs.dll" },
            { "{317D06E8-5F24-433D-BDF7-79CE68D8ABC2}", "windowscodecs.dll" },
            { "{44EC053A-400F-11D0-9DCD-00A0C90391D3}", "atl.dll" },          /* CLSID_Registrar: the .rgs scripts of DllRegisterServer */
            { "{8856F961-340A-11D0-A96B-00C04FD705A2}", "ieframe.dll" },      /* CLSID_WebBrowser (Delphi TWebBrowser: GameMaker 8 runners) */
            { "{EAB22AC3-30C1-11CF-A7EB-0000C05BAE0B}", "ieframe.dll" },      /* CLSID_WebBrowser_V1 */
        };
        static int wic_registered;
        size_t k;
        int have = qw_reg_read_str(key, "", dll, sizeof(dll));
        for (k = 0; !have && k < sizeof(sys) / sizeof(sys[0]); k++)
            if (!strcasecmp(t, sys[k].clsid) && getenv("QRX_REACTOS_DIR")) { snprintf(dll, sizeof(dll), "%s", sys[k].dll); have = 1; }
        /* Any other class: once, let windowscodecs.dll register its codecs (decoders, encoders,
           pixel formats) as Windows setup does, then look again */
        if (!have && !wic_registered && getenv("QRX_REACTOS_DIR")) {
            wic_registered = 1;
            ros_register(w, "windowscodecs.dll");
            have = qw_reg_read_str(key, "", dll, sizeof(dll));
        }
        /* its rgs part (InprocServer32) needs ATL's registrar: ask windowscodecs.dll itself */
        if (!have && wic_registered && getenv("QRX_REACTOS_DIR")) { snprintf(dll, sizeof(dll), "windowscodecs.dll"); have = 2; }
        fallback = have == 2;
        if (!have) dll[0] = 0;
    }
    if ((a[1] & 3u) && dll[0]) {
        /* the buffer holds the DLL's name and then "DllGetClassObject" (longer than "ieframe.dll") */
        uint32_t len = (uint32_t)strlen(dll) + 1u < 32u ? 32u : (uint32_t)strlen(dll) + 1u;
        uint32_t name = qw_alloc(w, len), b[2], h, fn, hr;
        wr_str(w, name, len, dll);
        b[0] = name;
        h = call_api(w, "kernel32", "LoadLibraryA", b);
        wr_str(w, name, len, "DllGetClassObject");
        b[0] = h; b[1] = name;
        fn = h ? call_api(w, "kernel32", "GetProcAddress", b) : 0;
        qw_free(w, name);
        if (!fn) { qw_log(w, "CoGetClassObject(%s, context %x): %s (module %x) has no DllGetClassObject", t, a[1], dll, h); return 0x80040154u; }
        hr = qw_call(w, fn, 3, a[0], a[3], a[4], 0);
        qw_log(w, "CoGetClassObject(%s) from %s: %08x", t, dll, hr);
        if (fallback && hr) { WR32(a[4], 0); return 0x80040154u; }
        return hr;
    }
    qw_log(w, "CoGetClassObject(%s, context %x): class not registered", t, a[1]);
    return 0x80040154u;                                        /* REGDB_E_CLASSNOTREG */
}
FN(c_CoRegisterClassObject) {                                  /* (clsid, factory, context, flags, cookie) */
    static uint32_t cookie;
    char cl[1024];
    if (g_ncfac < 32) {
        int k;
        for (k = 0; k < 4; k++) g_cfac[g_ncfac].clsid[k] = RD32(a[0] + (uint32_t)k * 4u);
        g_cfac[g_ncfac++].factory = a[1];
    }
    { char t[40]; guid_text(w, a[0], t); qw_log(w, "CoRegisterClassObject(%s, context %x, flags %x)", t, a[2], a[3]); }
    w2a(cl, w->cmdline, sizeof(cl));
    if (a[4]) WR32(a[4], ++cookie);
    if ((strstr(cl, "-Embedding") || strstr(cl, "/Embedding")) && (a[2] & 4u)) {    /* CLSCTX_LOCAL_SERVER */
        extern void qw_com_register(qwin *w, uint32_t clsid, uint32_t factory);
        qw_com_register(w, a[0], a[1]);
    }
    return 0;
}
/* ACM 4.0 (Windows 98/2000/XP) */
FN(c_acmGetVersion) { (void)w; (void)a; return 0x04000000u; }
FN(c_acmMetrics) { if (a[2]) WR32(a[2], a[1] == 50 ? 50u : 0u); return 0; }
static uint32_t g_prio_class = 0x20, g_thread_prio;
FN(c_SetPriorityClass) { (void)w; g_prio_class = a[1]; return 1; }
FN(c_GetPriorityClass) { UNUSED; return g_prio_class; }
/* A process handle is not a thread: real Windows fails, and Fury3, which passes
 * GetCurrentProcess() by mistake, reads success here as an error. */
/* Without an MDI client the frame and child defaults are DefWindowProc's (MFC's CFrameWnd sends
   WM_NCCREATE there: 0 refused every Monster Truck Madness / Hellbender window) */
uint32_t qw_def_window_proc(qwin *w, uint32_t h, uint32_t msg, uint32_t wp, uint32_t lp);
FN(c_DefFrameProc) { return qw_def_window_proc(w, a[0], a[2], a[3], a[4]); }
FN(c_DefMDIChildProc) { return qw_def_window_proc(w, a[0], a[1], a[2], a[3]); }
FN(c_SetThreadAffinityMask) { (void)w; (void)a; return 1; }   /* the previous mask: one processor */
FN(c_SetThreadPriority) { (void)w; if (a[0] == 0xFFFFFFFFu) return 0; g_thread_prio = a[1]; return 1; }
FN(c_GetThreadPriority) { UNUSED; return g_thread_prio; }
/* A movable block that is no longer locked: 0, and no error. */
FN(c_GlobalUnlock) { UNUSED; w->last_error = 0; return 0; }
/* ================================================================ ACM: built-in codecs
 * MSACM32 with the codecs of a Windows 95 box that games lean on: MS ADPCM (2) and IMA ADPCM
 * (0x11) decode to PCM, and PCM converts to any PCM (8/16 bit, mono/stereo, any rate). Encoding
 * to ADPCM is not offered: acmFormatSuggest/acmStreamOpen say ACMERR_NOTPOSSIBLE for it. */
#define ACM_MAXS 16
#define ACM_HBASE 0x7E900000u
typedef struct { uint16_t tag, ch, bits, ba; uint32_t rate; uint16_t spb, ncoef; int16_t coef[64]; } acmfmt;
typedef struct { int used; acmfmt s, d; uint32_t cb, inst, flags; uint64_t pos; } acmstr;
static acmstr g_acm[ACM_MAXS];
static void acm_rdfmt(qwin *w, uint32_t p, acmfmt *f)
{
    uint16_t cb, i;
    memset(f, 0, sizeof(*f));
    f->tag = RD16(p); f->ch = RD16(p + 2); f->rate = RD32(p + 4); f->ba = RD16(p + 12); f->bits = RD16(p + 14);
    cb = f->tag == 1 ? 0 : RD16(p + 16);
    if (cb >= 2) f->spb = RD16(p + 18);
    if (f->tag == 2 && cb >= 4) {
        f->ncoef = RD16(p + 20);
        if (f->ncoef > 32) f->ncoef = 32;
        for (i = 0; i < f->ncoef * 2 && 4u + 2u * i + 2u <= cb; i++) f->coef[i] = (int16_t)RD16(p + 22 + 2 * i);
    }
    if (f->tag == 0x11 && !f->spb && f->ch) f->spb = (uint16_t)((f->ba - 4 * f->ch) * 8 / (4 * f->ch) + 1);
    if (f->tag == 2 && !f->spb && f->ch) f->spb = (uint16_t)((f->ba - 7 * f->ch) * 2 / f->ch + 2);
}
static int acm_ok_src(const acmfmt *f)
{
    if (!f->ch || f->ch > 2 || !f->rate) return 0;
    if (f->tag == 1) return f->bits == 8 || f->bits == 16;
    if (f->tag == 2 || f->tag == 0x11) return f->ba > 7u * f->ch && f->spb > 1;
    return 0;
}
static int acm_pcm(const acmfmt *f) { return f->tag == 1 && (f->bits == 8 || f->bits == 16) && f->ch && f->ch <= 2 && f->rate; }
static void acm_wrpcm(qwin *w, uint32_t p, uint32_t max, uint16_t ch, uint32_t rate, uint16_t bits)
{
    WR16(p, 1); WR16(p + 2, ch); WR32(p + 4, rate); WR32(p + 8, rate * ch * (bits / 8u));
    WR16(p + 12, (uint16_t)(ch * (bits / 8u))); WR16(p + 14, bits);
    if (max >= 18) WR16(p + 16, 0);
}
/* acmFormatSuggest(had, pwfxSrc, pwfxDst, cbwfxDst, fdwSuggest) */
FN(c_acmFormatSuggest) {
    acmfmt s;
    uint32_t fl = a[4];
    uint16_t ch, bits, tag;
    uint32_t rate;
    acm_rdfmt(w, a[1], &s);
    if (!acm_ok_src(&s) || a[3] < 16) return 0x200u;
    tag = (fl & 0x10000u) ? RD16(a[2]) : 1;
    if (tag != 1) return 0x200u;
    ch = (fl & 0x20000u) ? RD16(a[2] + 2) : s.ch;
    rate = (fl & 0x40000u) ? RD32(a[2] + 4) : s.rate;
    bits = (fl & 0x80000u) ? RD16(a[2] + 14) : (s.tag == 1 ? s.bits : 16);
    if (!ch || ch > 2 || !rate || (bits != 8 && bits != 16)) return 0x200u;
    acm_wrpcm(w, a[2], a[3], ch, rate, bits);
    return 0;
}
/* acmStreamOpen(phas, had, pwfxSrc, pwfxDst, pwfltr, dwCallback, dwInstance, fdwOpen) */
FN(c_acmStreamOpen) {
    acmfmt s, d;
    int i;
    acm_rdfmt(w, a[2], &s);
    acm_rdfmt(w, a[3], &d);
    if (!acm_ok_src(&s) || !acm_pcm(&d)) return 0x200u;
    if (a[7] & 1u) return 0;                                         /* ACM_STREAMOPENF_QUERY */
    for (i = 0; i < ACM_MAXS; i++) if (!g_acm[i].used) break;
    if (i == ACM_MAXS) return 4;                                     /* MMSYSERR_ALLOCATED */
    memset(&g_acm[i], 0, sizeof(g_acm[i]));
    g_acm[i].used = 1; g_acm[i].s = s; g_acm[i].d = d;
    g_acm[i].cb = a[5]; g_acm[i].inst = a[6]; g_acm[i].flags = a[7];
    if (a[0]) WR32(a[0], ACM_HBASE + (uint32_t)i);
    return 0;
}
static acmstr *acm_of(uint32_t h) { uint32_t i = h - ACM_HBASE; return i < ACM_MAXS && g_acm[i].used ? &g_acm[i] : NULL; }
FN(c_acmStreamClose) { acmstr *s = acm_of(a[0]); UNUSED; if (!s) return 5; s->used = 0; return 0; }
FN(c_acmStreamReset) { acmstr *s = acm_of(a[0]); UNUSED; if (!s) return 5; s->pos = 0; return 0; }
/* frames per block and bytes per frame of the source */
static uint32_t acm_src_frames(const acmfmt *f, uint32_t bytes)
{
    if (f->tag == 1) return bytes / (f->ch * (f->bits / 8u));
    return bytes / f->ba * f->spb;
}
static uint32_t acm_dst_frames(const acmstr *s, uint32_t sf) { return (uint32_t)(((uint64_t)sf * s->d.rate + s->s.rate - 1) / s->s.rate); }
/* acmStreamSize(has, cbInput, pdwOutputBytes, fdwSize): 0 = from source, 1 = from destination */
FN(c_acmStreamSize) {
    acmstr *s = acm_of(a[0]);
    uint32_t r, dfb;
    if (!s) return 5;
    dfb = s->d.ch * (s->d.bits / 8u);
    if (!(a[3] & 1u)) {
        r = acm_dst_frames(s, acm_src_frames(&s->s, a[1])) * dfb;
    } else {
        uint32_t sf = (uint32_t)((uint64_t)(a[1] / dfb) * s->s.rate / s->d.rate);
        if (s->s.tag == 1) r = sf * s->s.ch * (s->s.bits / 8u);
        else r = (sf + s->s.spb - 1) / s->s.spb * s->s.ba;
    }
    if (!r) return 0x200u;
    WR32(a[2], r);
    return 0;
}
static int16_t acm_clamp(int v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }
static uint32_t acm_msadpcm(const acmfmt *f, const uint8_t *in, int16_t *out)
{
    static const int adapt[16] = { 230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230 };
    static const int16_t defc[14] = { 256, 0, 512, -256, 0, 0, 192, 64, 240, 0, 460, -208, 392, -232 };
    int c1[2], c2[2], dl[2], s1[2], s2[2], ch, nch = f->ch, n, k = 0;
    const uint8_t *p = in;
    for (ch = 0; ch < nch; ch++) {
        int idx = *p++;
        const int16_t *co = f->ncoef ? f->coef : defc;
        int nco = f->ncoef ? f->ncoef : 7;
        if (idx >= nco) idx = 0;
        c1[ch] = co[idx * 2]; c2[ch] = co[idx * 2 + 1];
    }
    for (ch = 0; ch < nch; ch++, p += 2) dl[ch] = (int16_t)(p[0] | p[1] << 8);
    for (ch = 0; ch < nch; ch++, p += 2) s1[ch] = (int16_t)(p[0] | p[1] << 8);
    for (ch = 0; ch < nch; ch++, p += 2) s2[ch] = (int16_t)(p[0] | p[1] << 8);
    for (ch = 0; ch < nch; ch++) out[k++] = (int16_t)s2[ch];
    for (ch = 0; ch < nch; ch++) out[k++] = (int16_t)s1[ch];
    for (n = 0; n < (int)(f->spb - 2) * nch; n++) {
        int nib = (n & 1) ? (p[n >> 1] & 15) : (p[n >> 1] >> 4), sn = nib & 8 ? nib - 16 : nib, pred;
        ch = nch == 2 ? (n & 1) : 0;
        pred = (s1[ch] * c1[ch] + s2[ch] * c2[ch]) / 256 + sn * dl[ch];
        pred = acm_clamp(pred);
        s2[ch] = s1[ch]; s1[ch] = pred;
        dl[ch] = adapt[nib] * dl[ch] / 256;
        if (dl[ch] < 16) dl[ch] = 16;
        out[k++] = (int16_t)pred;
    }
    return f->spb;
}
static uint32_t acm_ima(const acmfmt *f, const uint8_t *in, int16_t *out)
{
    static const int steps[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
        118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
        1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
        12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
    static const int idxt[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    int pv[2], ix[2], ch, nch = f->ch, n;
    const uint8_t *p = in;
    for (ch = 0; ch < nch; ch++, p += 4) {
        pv[ch] = (int16_t)(p[0] | p[1] << 8); ix[ch] = p[2] > 88 ? 88 : p[2];
        out[ch] = (int16_t)pv[ch];
    }
    /* then groups of 4 bytes (8 samples) per channel, low nibble first */
    for (n = 0; n < (int)(f->spb - 1) * nch; n++) {
        int grp = n / (8 * nch), within = n % (8 * nch), c = within / 8, j = within % 8, nib, st, dif;
        const uint8_t b = p[grp * 4 * nch + c * 4 + j / 2];
        nib = (j & 1) ? b >> 4 : b & 15;
        st = steps[ix[c]];
        dif = st >> 3;
        if (nib & 4) dif += st;
        if (nib & 2) dif += st >> 1;
        if (nib & 1) dif += st >> 2;
        pv[c] = acm_clamp(nib & 8 ? pv[c] - dif : pv[c] + dif);
        ix[c] += idxt[nib & 7];
        if (ix[c] < 0) ix[c] = 0; else if (ix[c] > 88) ix[c] = 88;
        out[nch + (grp * 8 + j) * nch + c] = (int16_t)pv[c];
    }
    return f->spb;
}
/* acmStreamConvert(has, pash, fdwConvert) */
FN(c_acmStreamConvert) {
    acmstr *s = acm_of(a[0]);
    uint32_t h = a[1], src, slen, dst, dlen, used = 0, out = 0, dfb, frames = 0, i, k;
    int16_t *pcm;
    uint8_t *raw, *ob;
    if (!s) return 5;
    src = RD32(h + 12); slen = RD32(h + 16); dst = RD32(h + 28); dlen = RD32(h + 32);
    if (a[2] & 0x10u) s->pos = 0;                                    /* ACM_STREAMCONVERTF_START */
    raw = (uint8_t *)malloc(slen ? slen : 1);
    x86_read_mem(C, src, raw, slen);
    /* the source as 16-bit frames, whole blocks only */
    if (s->s.tag == 1) {
        uint32_t sfb = s->s.ch * (s->s.bits / 8u);
        frames = slen / sfb;
        pcm = (int16_t *)malloc(sizeof(int16_t) * s->s.ch * (frames ? frames : 1));
        for (i = 0; i < frames * s->s.ch; i++) pcm[i] = s->s.bits == 8 ? (int16_t)((raw[i] - 128) << 8) : (int16_t)(raw[2 * i] | raw[2 * i + 1] << 8);
        used = frames * sfb;
    } else {
        uint32_t nb = slen / s->s.ba;
        pcm = (int16_t *)malloc(sizeof(int16_t) * s->s.ch * s->s.spb * (nb ? nb : 1));
        for (i = 0; i < nb; i++) frames += (s->s.tag == 2 ? acm_msadpcm : acm_ima)(&s->s, raw + i * s->s.ba, pcm + frames * s->s.ch);
        used = nb * s->s.ba;
    }
    /* resample (nearest, with the fractional position kept across calls) and write the destination format */
    dfb = s->d.ch * (s->d.bits / 8u);
    ob = (uint8_t *)malloc(dlen ? dlen : 1);
    for (;;) {
        uint64_t sp = (s->pos * s->s.rate) / s->d.rate;
        if (sp >= frames || out + dfb > dlen) break;
        for (k = 0; k < s->d.ch; k++) {
            int v;
            if (s->s.ch == s->d.ch) v = pcm[sp * s->s.ch + k];
            else if (s->s.ch == 1) v = pcm[sp];
            else v = (pcm[sp * 2] + pcm[sp * 2 + 1]) / 2;
            if (s->d.bits == 8) ob[out++] = (uint8_t)((v >> 8) + 128);
            else { ob[out++] = (uint8_t)v; ob[out++] = (uint8_t)(v >> 8); }
        }
        s->pos++;
    }
    /* the position counts from the start of the next source chunk */
    {
        uint64_t consumed = (uint64_t)frames * s->d.rate / s->s.rate;
        s->pos = s->pos >= consumed ? s->pos - consumed : 0;
    }
    x86_write_mem(C, dst, ob, out);
    WR32(h + 20, used);
    WR32(h + 36, out);
    WR32(h + 4, (RD32(h + 4) | 0x10000u) & ~0x100000u);              /* DONE, no longer queued */
    free(raw); free(pcm); free(ob);
    if ((s->flags & 2u) && s->cb) {                                  /* ACM_STREAMOPENF_ASYNC */
        uint32_t cbt = s->flags & 0x70000u;
        if (cbt == 0x10000u) win_post(w, s->cb, 0x3D6, a[0], h);    /* MM_ACM_DONE to a window */
        else if (cbt == 0x50000u) { qsync *e = sync_of(s->cb); if (e) e->count = 1; }
        else if (cbt == 0x30000u) { uint32_t ar[5]; int ok; ar[0] = a[0]; ar[1] = 0x3D6; ar[2] = s->inst; ar[3] = h; ar[4] = 0; x86_call(C, s->cb, 5, ar, &ok); }
    }
    return 0;
}
FN(c_acmStreamPrepareHeader) { UNUSED; if (!acm_of(a[0])) return 5; WR32(a[1] + 4, RD32(a[1] + 4) | 0x20000u); return 0; }
FN(c_acmStreamUnprepareHeader) { UNUSED; if (!acm_of(a[0])) return 5; WR32(a[1] + 4, RD32(a[1] + 4) & ~0x20000u); return 0; }
/* acmDriverEnum: the built-in converter shows itself as Microsoft's ADPCM codec. Tomb Raider IV
 * looks for the driver named "MS-ADPCM" and opens it before its streams; without it the game
 * loads no samples and crashes on its first sound. */
#define ACM_DRVID 0x4D530001u
#define ACM_DRVH  0x4D530002u
FN(c_acmDriverEnum) {                                   /* (callback, instance, flags) */
    uint32_t args[3]; int ok;
    if (!a[0]) return 11;                               /* MMSYSERR_INVALPARAM */
    args[0] = ACM_DRVID; args[1] = a[1]; args[2] = 1;  /* ACMDRIVERDETAILS_SUPPORTF_CODEC */
    x86_call(C, a[0], 3, args, &ok);
    return 0;
}
static void acm_wrs(qwin *w, uint32_t p, uint32_t room, const char *t)
{
    uint32_t i;
    for (i = 0; i + 1 < room && t[i]; i++) WR8(p + i, (uint8_t)t[i]);
    WR8(p + i, 0);
}
FN(c_acmDriverDetailsA) {                               /* (hadid, ACMDRIVERDETAILSA *, flags) */
    uint32_t p = a[1], cb, i;
    if (!p || (a[0] != ACM_DRVID && a[0] != ACM_DRVH)) return 11;
    cb = RD32(p);
    if (cb < 40) return 11;
    if (cb > 920) cb = 920;
    for (i = 4; i < cb; i++) WR8(p + i, 0);
    WR32(p + 4, 0x63647561u);                           /* fccType 'audc' */
    WR16(p + 12, 1); WR16(p + 14, 33);                  /* MM_MICROSOFT, MM_MSFT_ACM_MSADPCM */
    WR32(p + 16, 0x03320000u); WR32(p + 20, 0x04000000u);
    WR32(p + 24, 1); WR32(p + 28, 2);                   /* CODEC; PCM and MS ADPCM */
    if (cb >= 72) acm_wrs(w, p + 40, 32, "MS-ADPCM");
    if (cb >= 200) acm_wrs(w, p + 72, 128, "Microsoft ADPCM");
    return 0;
}
FN(c_acmDriverOpen) { UNUSED; if (!a[0] || (a[1] != ACM_DRVID && a[1] != ACM_DRVH)) return 11; WR32(a[0], ACM_DRVH); return 0; }
FN(c_acmDriverClose) { UNUSED; return a[0] == ACM_DRVH ? 0 : 5; }

FN(c_FileVersionNone) { UNUSED; return 0; }
FN(c_GetCharWidthA) { uint32_t i; for (i = a[1]; i <= a[2] && i - a[1] < 256; i++) WR32(a[3] + (i - a[1]) * 4, 8); return 1; }
FN(c_CharPrevA) { (void)w; return a[1] > a[0] ? a[1] - 1 : a[0]; }
/* atoms: local and global share one table (one process in view) */
static char g_atom[256][256];
static int g_natom;
static uint32_t atom_add(const char *t)
{
    int i;
    if (t[0] == '#') return (uint32_t)strtoul(t + 1, NULL, 10) & 0xFFFFu;
    for (i = 0; i < g_natom; i++) if (!strcasecmp(g_atom[i], t)) return 0xC000u + (uint32_t)i;
    if (g_natom >= 256) return 0;
    snprintf(g_atom[g_natom], sizeof(g_atom[0]), "%s", t);
    return 0xC000u + (uint32_t)g_natom++;
}
static uint32_t atom_find(const char *t)
{
    int i;
    for (i = 0; i < g_natom; i++) if (!strcasecmp(g_atom[i], t)) return 0xC000u + (uint32_t)i;
    return 0;
}
static void atom_rd(qwin *w, uint32_t p, int wide, char t[256])
{
    if (wide) { int i; for (i = 0; i < 255; i++) { uint16_t ch = x86_rd16(&w->cpu, p + (uint32_t)i * 2u); t[i] = (char)ch; if (!ch) break; } t[255] = 0; }
    else rd_str(w, p, t, 256);
}
FN(c_atom_add) {
    char t[256];
    if (a[0] < 0x10000u) return a[0];                          /* MAKEINTATOM */
    atom_rd(w, a[0], 0, t);
    return atom_add(t);
}
FN(c_atom_addW) {
    char t[256];
    if (a[0] < 0x10000u) return a[0];
    atom_rd(w, a[0], 1, t);
    return atom_add(t);
}
FN(c_atom_find) {
    char t[256];
    if (a[0] < 0x10000u) return a[0];
    atom_rd(w, a[0], 0, t);
    return atom_find(t);
}
FN(c_atom_findW) {
    char t[256];
    if (a[0] < 0x10000u) return a[0];
    atom_rd(w, a[0], 1, t);
    return atom_find(t);
}
FN(c_atom_name) {                                              /* (atom, buf, size) */
    char t[16];
    const char *s = t;
    if (a[0] >= 0xC000u && a[0] - 0xC000u < (uint32_t)g_natom) s = g_atom[a[0] - 0xC000u];
    else if (a[0] && a[0] < 0xC000u) snprintf(t, sizeof(t), "#%u", a[0]);
    else return 0;
    return wr_str(w, a[1], a[2], s);
}
FN(c_atom_nameW) {                                             /* (atom, buf, size in characters) */
    char t[16];
    const char *s = t;
    uint32_t i, n;
    if (a[0] >= 0xC000u && a[0] - 0xC000u < (uint32_t)g_natom) s = g_atom[a[0] - 0xC000u];
    else if (a[0] && a[0] < 0xC000u) snprintf(t, sizeof(t), "#%u", a[0]);
    else return 0;
    if (!a[2]) return 0;
    n = (uint32_t)strlen(s);
    if (n > a[2] - 1) n = a[2] - 1;
    for (i = 0; i < n; i++) x86_wr16(&w->cpu, a[1] + i * 2u, (uint8_t)s[i]);
    x86_wr16(&w->cpu, a[1] + n * 2u, 0);
    return n;
}
FN(c_atom_delete) { UNUSED; return 0; }
/* window properties: (window, name or atom) -> value; an atom and its name are the same key */
#define PROP_MAX 512
static struct { uint32_t hwnd, val; char key[64]; } g_prop[PROP_MAX];
static int g_nprop;
static void prop_key(qwin *w, uint32_t k, int wide, char out[64])
{
    if (k < 0x10000u) {
        if (k >= 0xC000u && k - 0xC000u < (uint32_t)g_natom) snprintf(out, 64, "%s", g_atom[k - 0xC000u]);
        else snprintf(out, 64, "#%u", k);
        return;
    }
    if (wide) { int i; for (i = 0; i < 63; i++) { uint16_t ch = x86_rd16(C, k + (uint32_t)i * 2u); out[i] = (char)ch; if (!ch) break; } out[63] = 0; }
    else rd_str(w, k, out, 64);
}
static int prop_find(uint32_t hwnd, const char *key)
{
    int i;
    for (i = 0; i < g_nprop; i++) if (g_prop[i].hwnd == hwnd && !strcasecmp(g_prop[i].key, key)) return i;
    return -1;
}
static uint32_t prop_set(qwin *w, uint32_t *a, int wide)
{
    char k[64];
    int i;
    prop_key(w, a[1], wide, k);
    i = prop_find(a[0], k);
    if (i < 0) {
        for (i = 0; i < g_nprop && g_prop[i].hwnd; i++) {}
        if (i == g_nprop) { if (g_nprop >= PROP_MAX) return 0; g_nprop++; }
        g_prop[i].hwnd = a[0];
        snprintf(g_prop[i].key, sizeof(g_prop[i].key), "%s", k);
    }
    g_prop[i].val = a[2];
    return 1;
}
static uint32_t prop_get(qwin *w, uint32_t *a, int wide, int remove)
{
    char k[64];
    int i;
    uint32_t v;
    prop_key(w, a[1], wide, k);
    i = prop_find(a[0], k);
    if (i < 0) return 0;
    v = g_prop[i].val;
    if (remove) g_prop[i].hwnd = 0;
    return v;
}
FN(c_SetPropA) { return prop_set(w, a, 0); }
FN(c_SetPropW) { return prop_set(w, a, 1); }
FN(c_GetPropA) { return prop_get(w, a, 0, 0); }
FN(c_GetPropW) { return prop_get(w, a, 1, 0); }
FN(c_RemovePropA) { return prop_get(w, a, 0, 1); }
FN(c_RemovePropW) { return prop_get(w, a, 1, 1); }
/* GetPrivateProfileSectionNamesA(buf, size, file): the [names], each 0-terminated, then 0 */
FN(c_GetPrivateProfileSectionNamesA) {
    FILE *f = ini_open(w, a[2]);
    char line[512];
    uint32_t at = 0;
    if (!a[0] || a[1] < 2) return 0;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char *p = line, *e;
            uint32_t n;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '[' || !(e = strchr(p, ']'))) continue;
            n = (uint32_t)(e - p - 1);
            if (at + n + 2 > a[1]) break;
            for (uint32_t k = 0; k < n; k++) x86_wr8(C, a[0] + at + k, (uint8_t)p[1 + k]);
            x86_wr8(C, a[0] + at + n, 0);
            at += n + 1;
        }
        fclose(f);
    }
    x86_wr8(C, a[0] + at, 0);
    return at;
}
FN(c_RegConnectRegistryA) { if (a[2]) WR32(a[2], a[1]); UNUSED; return 0; }   /* this machine */

/* ================================================================ COM */
FN(c_CoCreateInstance) {
    uint32_t r = qw_dx_cocreate(w, a), hr;               /* DirectX classes; else REGDB_E_CLASSNOTREG */
    extern int qw_com_create_local(qwin *w, uint32_t clsid, uint32_t iid, uint32_t ppv, uint32_t *hr);
    if (r == 0x80040154u && a[4]) {                            /* a class of this process or an in-process server */
        static const uint8_t iid_cf[16] = { 1, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
        uint32_t piid = guid_ptr_alloc(w, iid_cf), out = qw_alloc(w, 4), b[5], f;
        b[0] = a[0]; b[1] = a[2]; b[2] = 0; b[3] = piid; b[4] = out;
        WR32(out, 0);
        hr = c_CoGetClassObject(w, b);
        f = RD32(out);
        qw_free(w, piid); qw_free(w, out);
        if (!hr && f) {
            hr = qw_call(w, RD32(RD32(f) + 12), 4, f, a[1], a[3], a[4]);   /* IClassFactory::CreateInstance */
            qw_call(w, RD32(RD32(f) + 8), 1, f, 0, 0, 0);
            return hr;
        }
    }
    if (r == 0x80040154u && (a[2] & 4u) && a[4] && qw_com_create_local(w, a[0], a[3], a[4], &hr)) return hr;   /* a local server */
    return r;
}

/* ------------------------------------------------------------------ the C runtime of
 * Visual C++ 2015 and later (CrystalMark Retro): pointer encoding, interlocked singly linked
 * lists (one thread at a time runs x86 code here, so plain reads and writes are atomic),
 * GetModuleHandleExW, the 64-bit file size and position calls, console output in UTF-16 and
 * CommandLineToArgvW. */
FN(c_EncodePointer) { (void)w; return a[0]; }
FN(c_InitializeSListHead) { WR32(a[0], 0); WR32(a[0] + 4, 0); return 0; }
FN(c_InterlockedPushEntrySList) {
    uint32_t first = RD32(a[0]), depth = RD32(a[0] + 4);
    WR32(a[1], first); WR32(a[0], a[1]);
    WR32(a[0] + 4, ((depth & 0xFFFFu) + 1u) | ((depth + 0x10000u) & 0xFFFF0000u));
    return first;
}
FN(c_InterlockedPopEntrySList) {
    uint32_t first = RD32(a[0]), depth = RD32(a[0] + 4);
    if (!first) return 0;
    WR32(a[0], RD32(first));
    WR32(a[0] + 4, ((depth - 1u) & 0xFFFFu) | ((depth + 0x10000u) & 0xFFFF0000u));
    return first;
}
FN(c_InterlockedFlushSList) { uint32_t first = RD32(a[0]); WR32(a[0], 0); WR32(a[0] + 4, RD32(a[0] + 4) & 0xFFFF0000u); return first; }
FN(c_QueryDepthSList) { return RD32(a[0] + 4) & 0xFFFFu; }
FN(c_GetModuleHandleExW) {             /* (flags, name or address, HMODULE *) */
    uint32_t h;
    if (!a[2]) return 0;
    if (a[0] & 4u) h = w->image_base;  /* FROM_ADDRESS: the program's own code asks */
    else { uint32_t b[1]; b[0] = a[1]; h = call_api(w, "kernel32", "GetModuleHandleW", b); }
    WR32(a[2], h);
    return h != 0;
}
FN(c_GetModuleHandleExA) {             /* the same with an ANSI name */
    uint32_t h;
    if (!a[2]) return 0;
    if (a[0] & 4u) h = w->image_base;
    else { uint32_t b[1]; b[0] = a[1]; h = call_api(w, "kernel32", "GetModuleHandleA", b); }
    WR32(a[2], h);
    return h != 0;
}
FN(c_FindFirstFileExW) { uint32_t b[2]; b[0] = a[0]; b[1] = a[2]; return call_api(w, "kernel32", "FindFirstFileW", b); }
FN(c_GetFileSizeEx) {
    uint32_t b[2], lo;
    b[0] = a[0]; b[1] = 0;
    lo = call_api(w, "kernel32", "GetFileSize", b);
    if (lo == 0xFFFFFFFFu) return 0;
    WR32(a[1], lo); WR32(a[1] + 4, 0);
    return 1;
}
FN(c_SetFilePointerEx) {               /* (h, distance low, distance high, LARGE_INTEGER *new, method) */
    uint32_t b[4], r;
    b[0] = a[0]; b[1] = a[1]; b[2] = 0; b[3] = a[4];
    r = call_api(w, "kernel32", "SetFilePointer", b);
    if (r == 0xFFFFFFFFu) return 0;
    if (a[3]) { WR32(a[3], r); WR32(a[3] + 4, 0); }
    return 1;
}
FN(c_GetConsoleOutputCP) { UNUSED; return 437; }
FN(c_WriteConsoleW) {                  /* (h, const WCHAR *, n, DWORD *written, reserved) */
    uint32_t n = a[2], tmp, i, b[5];
    if (!n) { if (a[3]) WR32(a[3], 0); return 1; }
    tmp = qw_alloc(w, n);
    if (!tmp) return 0;
    for (i = 0; i < n; i++) { uint16_t ch = RD16(a[1] + 2u * i); WR8(tmp + i, ch < 256 ? ch : '?'); }
    b[0] = a[0]; b[1] = tmp; b[2] = n; b[3] = a[3]; b[4] = 0;
    i = call_api(w, "kernel32", "WriteFile", b);
    qw_free(w, tmp);
    return i;
}
FN(c_FreeLibraryAndExitThread) { uint32_t b[1]; b[0] = a[1]; return call_api(w, "kernel32", "ExitThread", b); }
FN(c_CommandLineToArgvW) {             /* the Windows rules for quotes and backslashes */
    static wchar16 cmd[2048], out[2048];
    uint32_t starts[128], argc = 0, n = 0, blk, i, p = 0, len = (uint32_t)qw_rd_wstr(w, a[0], cmd, 2048);
    for (;;) {
        int quote = 0;
        while (p < len && (cmd[p] == ' ' || cmd[p] == '\t')) p++;
        if (p >= len || argc >= 127 || n >= 2040) break;
        starts[argc++] = n;
        while (p < len && n < 2040) {
            wchar16 ch = cmd[p];
            if (ch == '\\') {
                uint32_t bs = 0;
                while (p < len && cmd[p] == '\\') { bs++; p++; }
                if (p < len && cmd[p] == '"') {
                    for (i = 0; i < bs / 2 && n < 2040; i++) out[n++] = '\\';
                    if (bs & 1) { out[n++] = '"'; p++; }
                } else for (i = 0; i < bs && n < 2040; i++) out[n++] = '\\';
                continue;
            }
            if (ch == '"') { quote = !quote; p++; continue; }
            if (!quote && (ch == ' ' || ch == '\t')) break;
            out[n++] = ch;
            p++;
        }
        out[n++] = 0;
    }
    blk = qw_alloc(w, (argc + 1u) * 4u + n * 2u);
    if (!blk) return 0;
    for (i = 0; i < argc; i++) WR32(blk + i * 4u, blk + (argc + 1u) * 4u + starts[i] * 2u);
    WR32(blk + argc * 4u, 0);
    for (i = 0; i < n; i++) WR16(blk + (argc + 1u) * 4u + i * 2u, out[i]);
    if (a[1]) WR32(a[1], argc);
    return blk;
}

/* ---- what ReactOS's rpcrt4 (MSI DLL custom actions over ncalrpc) needs besides the pipes */
FN(c_RtlLengthSid) { UNUSED; return a[0] ? 8u + 4u * RD8(a[0] + 1) : 0; }
FN(c_RtlNtStatusToDosError)
{
    UNUSED;
    switch (a[0]) {
    case 0: return 0;
    case 0x103: return 997;                 /* ERROR_IO_PENDING */
    case 0xC0000008u: return 6;
    case 0xC0000017u: return 8;
    case 0xC0000022u: return 5;
    case 0xC0000034u: return 2;
    case 0xC000003Au: return 3;
    case 0xC0000120u: return 995;           /* ERROR_OPERATION_ABORTED */
    case 0xC000014Bu: return 109;           /* ERROR_BROKEN_PIPE */
    case 0xC00000B0u: return 233;           /* ERROR_PIPE_NOT_CONNECTED */
    case 0xC0000011u: return 38;            /* ERROR_HANDLE_EOF */
    case 0xC000000Du: return 87;
    case 0xC0000010u: return 1;
    }
    return (a[0] & 0xFFFF0000u) == 0x80070000u ? (a[0] & 0xFFFF) : 317;   /* ERROR_MR_MID_NOT_FOUND */
}
/* RTL_RESOURCE: the guest threads are coroutines, so exclusive ownership is always granted */
FN(c_RtlInitializeResource) { UNUSED; if (a[0]) { uint32_t i; for (i = 0; i < 0x38; i += 4) WR32(a[0] + i, 0); } return 0; }
FN(c_RtlAcquireResource) { UNUSED; return 1; }
FN(c_RtlVoid1) { UNUSED; return 0; }
FN(c_SystemFunction036) { uint32_t i; static uint32_t x = 0x9E3779B9u; UNUSED; x ^= (uint32_t)w->be->now(w) * 2654435761u;
    for (i = 0; i < a[1]; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; WR8(a[0] + i, (uint8_t)x); } return 1; }
FN(c_GetThreadId)
{
    int idx;
    UNUSED;
    if (a[0] == 0xFFFFFFFEu) return qw_thread_current_id();
    idx = qw_thread_handle_index(a[0]);
    return idx >= 0 ? qw_thread_id_of(idx) : 0;
}
/* QueueUserWorkItem(fn, ctx, flags): a thread of its own per item */
FN(c_QueueUserWorkItem)
{
    const qhle *e = qw_find_hle("kernel32", "CreateThread");
    uint32_t args[6], h;
    args[0] = 0; args[1] = 0; args[2] = a[0]; args[3] = a[1]; args[4] = 0; args[5] = 0;
    h = e ? e->fn(w, args) : 0;
    if (h) { const qhle *cl = qw_find_hle("kernel32", "CloseHandle"); uint32_t c1[1]; c1[0] = h; if (cl) cl->fn(w, c1); }
    return h ? 1 : 0;
}
/* MakeSelfRelativeSD(abs, rel, *len): the descriptors here are already self-contained enough */
FN(c_MakeSelfRelativeSD)
{
    uint32_t need = 20, have;
    UNUSED;
    if (!a[2]) return 0;
    have = RD32(a[2]);
    if (have < need || !a[1]) { WR32(a[2], need); w->last_error = 122; return 0; }
    WR8(a[1], 1); WR8(a[1] + 1, 0); WR16(a[1] + 2, (uint16_t)(RD16(a[0] + 2) | 0x8000u));
    WR32(a[1] + 4, 0); WR32(a[1] + 8, 0); WR32(a[1] + 12, 0); WR32(a[1] + 16, 0);
    return 1;
}

#define K(n, f, c) { "kernel32", n, c, f }
#define U(n, f, c) { "user32", n, c, f }
#define G(n, f, c) { "gdi32", n, c, f }
#define ADV(n, f, c) { "advapi32", n, c, f }
#define WM(n, f, c) { "winmm", n, c, f }
const qhle qw_compat[] = {
    { "ntdll", "RtlLengthSid", 1, c_RtlLengthSid }, { "ntdll", "RtlNtStatusToDosError", 1, c_RtlNtStatusToDosError },
    { "ntdll", "RtlInitializeResource", 1, c_RtlInitializeResource }, { "ntdll", "RtlDeleteResource", 1, c_RtlVoid1 },
    { "ntdll", "RtlAcquireResourceExclusive", 2, c_RtlAcquireResource }, { "ntdll", "RtlAcquireResourceShared", 2, c_RtlAcquireResource },
    { "ntdll", "RtlReleaseResource", 1, c_RtlVoid1 }, ADV("SystemFunction036", c_SystemFunction036, 2),
    K("GetThreadId", c_GetThreadId, 1), K("QueueUserWorkItem", c_QueueUserWorkItem, 3), K("PostQueuedCompletionStatus", c_ok1, 4),
    ADV("ImpersonateNamedPipeClient", c_ok1, 1), ADV("MakeSelfRelativeSD", c_MakeSelfRelativeSD, 3), ADV("RegSetValueW", c_ok0, 5),
    /* the C runtime of Visual C++ 2015 and later */
    K("EncodePointer", c_EncodePointer, 1), K("DecodePointer", c_EncodePointer, 1),
    K("InitializeSListHead", c_InitializeSListHead, 1), K("InterlockedPushEntrySList", c_InterlockedPushEntrySList, 2),
    K("InterlockedPopEntrySList", c_InterlockedPopEntrySList, 1), K("InterlockedFlushSList", c_InterlockedFlushSList, 1),
    K("QueryDepthSList", c_QueryDepthSList, 1), K("GetModuleHandleExW", c_GetModuleHandleExW, 3), K("GetModuleHandleExA", c_GetModuleHandleExA, 3),
    K("FindFirstFileExW", c_FindFirstFileExW, 6), K("GetFileSizeEx", c_GetFileSizeEx, 2),
    K("SetFilePointerEx", c_SetFilePointerEx, 5), K("GetConsoleOutputCP", c_GetConsoleOutputCP, 0),
    K("WriteConsoleW", c_WriteConsoleW, 5), K("FreeLibraryAndExitThread", c_FreeLibraryAndExitThread, 2),
    { "shell32", "CommandLineToArgvW", 2, c_CommandLineToArgvW },

    /* threads and synchronisation */
    K("CreateThread", qw_api_CreateThread, 6), K("ExitThread", qw_api_ExitThread, 1), K("ResumeThread", qw_api_ResumeThread, 1),
    K("SuspendThread", qw_api_SuspendThread, 1), K("GetThreadContext", qw_api_GetThreadContext, 2), K("OpenThread", qw_api_OpenThread, 3), K("SetThreadContext", qw_api_SetThreadContext, 2), K("TerminateThread", qw_api_TerminateThread, 2), K("GetExitCodeThread", qw_api_GetExitCodeThread, 2),
    K("SetThreadAffinityMask", c_SetThreadAffinityMask, 2),
    K("SetThreadPriority", c_SetThreadPriority, 2), K("GetThreadPriority", c_GetThreadPriority, 1), K("GetPriorityClass", c_GetPriorityClass, 1), K("SetPriorityClass", c_SetPriorityClass, 2), K("GlobalUnlock", c_GlobalUnlock, 1),
    K("CreateEventA", c_CreateEventA, 4), K("CreateMutexA", c_CreateMutexA, 3), K("CreateSemaphoreA", c_CreateSemaphoreA, 4),
    K("CreateEventW", c_CreateEventW, 4), K("CreateEventExW", c_CreateEventExW, 4), K("CreateMutexW", c_CreateMutexW, 3), K("CreateMutexExW", c_CreateMutexExW, 4),
    K("CreateSemaphoreW", c_CreateSemaphoreW, 4), K("CreateSemaphoreExW", c_CreateSemaphoreExW, 6),
    K("OpenEventW", c_OpenEventW, 3), K("OpenMutexW", c_OpenMutexW, 3), K("OpenSemaphoreW", c_OpenSemaphoreW, 3),
    K("CreateWaitableTimerW", c_CreateWaitableTimerW, 3), K("CreateWaitableTimerA", c_CreateWaitableTimerW, 3), K("CreateWaitableTimerExW", c_CreateWaitableTimerExW, 4),
    K("SetWaitableTimer", c_SetWaitableTimer, 6), K("SetWaitableTimerEx", c_SetWaitableTimer, 7), K("CancelWaitableTimer", c_CancelWaitableTimer, 1),
    K("SetEvent", c_SetEvent, 1), K("ResetEvent", c_ResetEvent, 1), K("PulseEvent", c_PulseEvent, 1),
    K("ReleaseMutex", c_ReleaseMutex, 1), K("ReleaseSemaphore", c_ReleaseSemaphore, 3),
    K("WaitForSingleObject", c_WaitForSingleObject, 2), K("WaitForMultipleObjects", c_WaitForMultipleObjects, 4),
    K("WaitForSingleObjectEx", c_WaitForSingleObjectEx, 3), K("WaitForMultipleObjectsEx", c_WaitForMultipleObjectsEx, 5), K("QueueUserAPC", c_QueueUserAPC, 3),
    K("CloseHandle", c_CloseHandle, 1), K("Sleep", c_Sleep, 1), K("SleepEx", c_SleepEx, 2),
    K("GetCurrentThreadId", c_GetCurrentThreadId, 0),
    K("InitializeCriticalSection", c_InitializeCriticalSection, 1), K("InitializeCriticalSectionAndSpinCount", c_InitializeCriticalSection, 2),
    K("EnterCriticalSection", c_EnterCriticalSection, 1), K("LeaveCriticalSection", c_LeaveCriticalSection, 1),
    K("TryEnterCriticalSection", c_TryEnterCriticalSection, 1), K("InitializeCriticalSectionEx", c_InitializeCriticalSectionEx, 3),
    K("InitializeConditionVariable", c_ok0, 1), K("WakeConditionVariable", c_ok0, 1), K("WakeAllConditionVariable", c_ok0, 1),
    K("SleepConditionVariableCS", c_SleepConditionVariableCS, 3), K("SleepConditionVariableSRW", c_SleepConditionVariableSRW, 4),
    K("InitializeSRWLock", c_ok0, 1), K("AcquireSRWLockExclusive", c_AcquireSRWLockExclusive, 1), K("ReleaseSRWLockExclusive", c_ReleaseSRWLockExclusive, 1),
    K("AcquireSRWLockShared", c_AcquireSRWLockShared, 1), K("ReleaseSRWLockShared", c_ReleaseSRWLockShared, 1), K("TryAcquireSRWLockExclusive", c_TryAcquireSRWLockExclusive, 1),
    K("InitOnceExecuteOnce", c_InitOnceExecuteOnce, 4), K("InitOnceInitialize", c_ok0, 1),
    K("SystemTimeToTzSpecificLocalTime", c_SystemTimeToTzSpecificLocalTime, 3),
    K("TlsGetValue", c_TlsGetValue, 1), K("TlsSetValue", c_TlsSetValue, 2), K("DuplicateHandle", c_DuplicateHandle, 7),
    /* registry */
    ADV("RegOpenKeyA", c_RegOpenKeyA, 3), ADV("RegOpenKeyExA", c_RegOpenKeyExA, 5), ADV("RegCreateKeyA", c_RegCreateKeyA, 3),
    ADV("RegCreateKeyExA", c_RegCreateKeyExA, 9), ADV("RegCloseKey", c_RegCloseKey, 1), ADV("RegQueryValueExA", c_RegQueryValueExA, 6),
    ADV("RegSetValueExA", c_RegSetValueExA, 6), ADV("RegDeleteValueA", c_RegDeleteValueA, 2), ADV("RegEnumValueA", c_RegEnumValueA, 8),
    ADV("RegEnumKeyExA", c_RegEnumKeyExA, 8), ADV("RegEnumKeyA", c_RegEnumKeyA, 4), ADV("RegFlushKey", c_ok0, 1), ADV("RegDeleteKeyA", c_RegDeleteKeyA, 2),
    ADV("RegQueryInfoKeyA", c_RegQueryInfoKeyA, 12),
    /* INI files */
    K("GetPrivateProfileStringA", c_GetPrivateProfileStringA, 6), K("GetPrivateProfileIntA", c_GetPrivateProfileIntA, 4),
    K("WritePrivateProfileStringA", c_WritePrivateProfileStringA, 4), K("WriteProfileStringA", c_ok1, 3), K("GetPrivateProfileSectionA", c_GetPrivateProfileSectionA, 4), K("WritePrivateProfileSectionA", c_WritePrivateProfileSectionA, 3), K("GetProfileStringA", c_GetProfileStringA, 5), K("GetProfileIntA", c_GetProfileIntA, 3),
    /* old-style files */
    K("_lopen", c_lopen, 2), K("_lcreat", c_lcreat, 2), K("_lclose", c_lclose, 1), K("_lread", c_lread, 3), K("_hread", c_lread, 3),
    K("_lwrite", c_lwrite, 3), K("_hwrite", c_lwrite, 3), K("_llseek", c_llseek, 3), K("OpenFile", c_OpenFile, 3),
    K("GetSystemDirectoryA", c_GetSystemDirectoryA, 2), K("GetWindowsDirectoryA", c_GetWindowsDirectoryA, 2),
    K("GetTempFileNameA", c_GetTempFileNameA, 4), K("CopyFileA", c_CopyFileA, 3),   /* SetFileTime: real impl in files.c */
    /* memory */
    K("GlobalMemoryStatus", c_GlobalMemoryStatus, 1), K("GlobalHandle", c_arg0, 1), K("LocalHandle", c_arg0, 1), K("GlobalReAlloc", c_GlobalReAlloc, 3),
    K("LocalSize", c_LocalSize, 1), K("VirtualLock", c_ok1, 2), K("VirtualUnlock", c_ok1, 2), K("HeapCompact", c_ok0, 2), K("HeapValidate", c_ok1, 3),
    K("CreateFileMappingA", c_CreateFileMappingA, 6), K("OpenFileMappingA", c_OpenFileMappingA, 3), K("MapViewOfFile", c_MapViewOfFile, 5),
    K("UnmapViewOfFile", c_UnmapViewOfFile, 1), K("FlushViewOfFile", c_ok1, 2), K("FreeResource", c_ok0, 1),
    /* strings and misc */
    K("lstrcmpA", c_lstrcmpA, 2), K("lstrcmpiA", c_lstrcmpiA, 2), K("lstrcpynA", c_lstrcpynA, 3), K("MulDiv", c_MulDiv, 3),
    K("SetConsoleCtrlHandler", c_ok1, 2), K("GetComputerNameA", c_GetComputerNameA, 2), K("GetSystemDefaultLangID", c_LangId, 0),
    K("GetUserDefaultLangID", c_LangId, 0), K("GetSystemDefaultLCID", c_LangId, 0), K("GetThreadLocale", c_LangId, 0), K("SystemTimeToFileTime", c_SystemTimeToFileTime, 2),
    K("GetExitCodeProcess", c_GetExitCodeProcess, 2), K("WinExec", c_WinExec, 2), K("CreateProcessA", c_CreateProcessA, 10), K("GetNumberFormatA", c_GetNumberFormatA, 6), K("CreateProcessW", c_CreateProcessW, 10), K("TerminateProcess", c_TerminateProcess, 2), K("GetDateFormatA", c_FormatDT, 6), K("GetTimeFormatA", c_FormatDT, 6),
    K("IsValidLocale", c_ok1, 2), K("CompareFileTime", c_CompareFileTime, 2), K("SetVolumeLabelA", c_ok1, 2), K("CreateToolhelp32Snapshot", c_CreateToolhelp32Snapshot, 2), K("Process32First", c_Process32First, 2), K("Process32Next", c_Process32First, 2), K("Module32First", c_Process32First, 2), K("Module32Next", c_Process32First, 2), K("IsValidCodePage", c_ok1, 1), K("UTRegister", c_ok0, 7), K("UTUnRegister", c_ok0, 1),
    K("GetOverlappedResult", c_ok0, 4), K("PeekNamedPipe", c_ok0, 6), K("GetCommState", c_ok0, 2), K("SetCommState", c_ok0, 2), K("SetCommTimeouts", c_ok0, 2),
    K("GetCommModemStatus", c_ok0, 2), K("GetCommProperties", c_ok0, 2), K("PurgeComm", c_ok0, 2), K("EscapeCommFunction", c_ok0, 2),
    K("LoadModule", c_LoadModule, 2),
    /* user32 */
    U("WaitForInputIdle", c_ok0, 2), U("GetWindowThreadProcessId", c_GetWindowThreadProcessId, 2),
    U("EnumThreadWindows", c_ok1, 3), U("EnumWindows", c_ok1, 2), U("SetSysColors", c_ok1, 3),
    U("GetKeyNameTextA", c_GetKeyNameTextA, 3), U("CharUpperBuffA", c_CharUpperBuffA, 2), U("CharLowerBuffA", c_CharLowerBuffA, 2), U("CharLowerBuffW", c_CharLowerBuffW, 2), U("IsCharAlphaA", c_IsCharAlpha, 1), U("IsCharAlphaW", c_IsCharAlpha, 1), U("IsCharAlphaNumericA", c_IsCharAlphaNumeric, 1), U("IsCharAlphaNumericW", c_IsCharAlphaNumeric, 1), U("IsCharUpperA", c_IsCharUpper, 1), U("IsCharUpperW", c_IsCharUpper, 1), U("IsCharLowerA", c_IsCharLower, 1), U("IsCharLowerW", c_IsCharLower, 1), U("CharUpperBuffW", c_CharUpperBuffW, 2), U("CharToOemA", c_CharToOemA, 2), U("OemToCharA", c_CharToOemA, 2), U("OemToCharBuffA", c_CharToOemBuffA, 3), U("SendMessageTimeoutA", c_SendMessageTimeoutA, 7), U("SendMessageTimeoutW", c_SendMessageTimeoutW, 7), U("CharToOemBuffA", c_CharToOemBuffA, 3),
    U("mouse_event", c_ok0, 5), U("keybd_event", c_ok0, 4), U("GetCaretBlinkTime", c_ok1, 0), U("GetDoubleClickTime", c_ok1, 0),
    U("ShowWindowAsync", c_ok1, 2), U("CloseWindow", c_ok1, 1), U("SetScrollPos", c_ok0, 4), U("SetScrollRange", c_ok1, 5), U("GetScrollPos", c_ok0, 2),
    U("ShowScrollBar", c_ok1, 3), U("SetScrollInfo", c_ok0, 4), U("GetKeyboardType", c_ok0, 1), U("GetInputState", c_ok0, 0),
    U("SetCaretPos", c_ok1, 2), U("CreateCaret", c_ok1, 4), U("DestroyCaret", c_ok1, 0), U("HideCaret", c_ok1, 1), U("ShowCaret", c_ok1, 1),
    U("DestroyAcceleratorTable", c_ok1, 1), U("CreateAcceleratorTableA", c_ok1, 2), U("GetClipCursor", c_ok1, 1), U("AnyPopup", c_ok0, 0), U("InsertMenuA", c_ok1, 5),
    /* gdi32 */
    G("SetStretchBltMode", c_ok1, 2), G("GetStretchBltMode", c_ok1, 1), G("GdiFlush", c_ok1, 0), G("GdiSetBatchLimit", c_GdiBatchLimit, 1), G("GdiGetBatchLimit", c_GdiBatchLimit, 0), G("SetMapMode", c_ok1, 2), G("GetMapMode", c_ok1, 1),
    G("GetBkMode", c_ok1, 1), G("ResizePalette", c_ok1, 2), G("AnimatePalette", qw_gdi_AnimatePalette, 4),
    G("GetNearestPaletteIndex", c_ok0, 2), G("CreateHalftonePalette", c_ok1, 1), G("AddFontResourceA", c_ok1, 1),
    G("RemoveFontResourceA", c_ok1, 1), G("AddFontMemResourceEx", c_AddFontMemResourceEx, 4), G("RemoveFontMemResourceEx", c_ok1, 1), G("AddFontResourceExA", c_ok1, 3), G("AddFontResourceExW", c_ok1, 3), G("RemoveFontResourceExA", c_ok1, 3), G("RemoveFontResourceExW", c_ok1, 3),
    /* winmm */
    WM("timeGetDevCaps", c_timeGetDevCaps, 2), WM("timeSetEvent", c_timeSetEvent, 5), WM("timeKillEvent", c_timeKillEvent, 1),
    WM("mciSendCommandA", c_mciSendCommandA, 4), WM("mciSendStringA", c_mciSendStringA, 4), WM("mciGetErrorStringA", c_mciGetErrorStringA, 3), WM("mciGetDeviceIDA", c_mciGetDeviceIDA, 1),
    WM("mmioOpenA", c_mmioOpenA, 3), WM("mmioClose", c_mmioClose, 2), WM("mmioRead", c_mmioRead, 3), WM("mmioWrite", c_mmioWrite, 3), WM("mmioSeek", c_mmioSeek, 3),
    WM("mmioDescend", c_mmioDescend, 4), WM("mmioAscend", c_mmioAscend, 3), WM("mmioGetInfo", c_mmioGetInfo, 3), WM("mmioSetInfo", c_mmioSetInfo, 3), WM("mmioAdvance", c_mmioAdvance, 3),
    WM("joyGetPos", c_fail_mm, 2), WM("joySetCapture", c_fail_mm, 4), WM("joyReleaseCapture", c_ok0, 1),
    WM("auxGetNumDevs", c_ok0, 0), WM("auxGetDevCapsA", c_fail_mm, 3), WM("auxSetVolume", c_fail_mm, 2), WM("auxGetVolume", c_fail_mm, 2),
    WM("mixerGetNumDevs", c_ok0, 0), WM("mixerOpen", c_fail_mm, 5), WM("mixerClose", c_ok0, 1), WM("mixerGetDevCapsA", c_fail_mm, 3),
    WM("mixerGetLineInfoA", c_fail_mm, 3), WM("mixerGetLineControlsA", c_fail_mm, 3), WM("mixerGetControlDetailsA", c_fail_mm, 3), WM("mixerSetControlDetails", c_fail_mm, 3),
    WM("sndPlaySoundA", c_ok1, 2),
    WM("midiOutGetNumDevs", c_midiOutGetNumDevs, 0), WM("midiOutGetDevCapsA", c_midiOutGetDevCapsA, 3), WM("midiOutOpen", c_midiOutOpen, 5),
    WM("midiOutClose", c_midiOutClose, 1), WM("midiOutShortMsg", c_midiOutShortMsg, 2), WM("midiOutLongMsg", c_midiOutLongMsg, 3),
    WM("midiOutReset", c_midiOutReset, 1), WM("midiOutPrepareHeader", c_midiPrepare, 3), WM("midiOutUnprepareHeader", c_midiUnprepare, 3),
    WM("midiOutGetVolume", c_midiOutGetVolume, 2), WM("midiOutSetVolume", c_midiOutSetVolume, 2),
    WM("midiStreamOpen", c_midiStreamOpen, 6), WM("midiStreamClose", c_midiStreamClose, 1), WM("midiStreamOut", c_midiStreamOut, 3),
    WM("midiStreamRestart", c_midiStreamRestart, 1), WM("midiStreamPause", c_midiStreamPause, 1), WM("midiStreamStop", c_midiStreamStop, 1),
    WM("midiStreamProperty", c_midiStreamProperty, 3), WM("midiStreamPosition", c_midiStreamPosition, 3),
    /* no recording device: waveIn has none, its calls fail with MMSYSERR_BADDEVICEID */
    WM("waveInGetNumDevs", c_ok0, 0), WM("waveInGetDevCapsA", c_bad_device, 3), WM("waveInGetDevCapsW", c_bad_device, 3), WM("waveInOpen", c_bad_device, 6),
    WM("waveInClose", c_bad_device, 1), WM("waveInPrepareHeader", c_bad_device, 3), WM("waveInUnprepareHeader", c_bad_device, 3), WM("waveInAddBuffer", c_bad_device, 3),
    WM("waveInStart", c_bad_device, 1), WM("waveInStop", c_bad_device, 1), WM("waveInReset", c_bad_device, 1),
    WM("waveOutGetNumDevs", c_ok1, 0), WM("waveOutOpen", c_waveOutOpen, 6), WM("waveOutClose", c_waveOutClose, 1),
    WM("waveOutPrepareHeader", c_waveOutPrepareHeader, 3), WM("waveOutUnprepareHeader", c_waveOutUnprepareHeader, 3), WM("waveOutWrite", c_waveOutWrite, 3),
    WM("waveOutReset", c_waveOutReset, 1), WM("waveOutPause", c_waveOutPause, 1), WM("waveOutRestart", c_waveOutRestart, 1),
    WM("waveOutGetPosition", c_waveOutGetPosition, 3), WM("waveOutGetDevCapsA", c_waveOutGetDevCapsA, 3), WM("waveOutGetDevCapsW", c_waveOutGetDevCapsW, 3), WM("waveOutGetID", c_waveOutGetID, 2),
    WM("waveOutSetVolume", c_ok0, 2), WM("waveOutGetVolume", c_ok0, 2),
    K("FindFirstFileA", c_FindFirstFileA, 2), K("FindNextFileA", c_FindNextFileA, 2), K("FindClose", c_FindClose, 1),
    { "comctl32", "#17", 0, c_ok0 }, { "comctl32", "InitCommonControls", 0, c_ok0 },
    G("GetPaletteEntries", qw_gdi_GetPaletteEntries, 4), G("GetDIBColorTable", c_GetDIBColorTable, 4), G("RectVisible", c_ok1, 2), G("PtVisible", c_ok1, 3),
    G("GetClipBox", c_GetClipBox, 2), G("SetWindowExtEx", c_ok1, 4), G("SetViewportExtEx", c_ok1, 4), G("GetViewportExtEx", c_GetExtEx1, 2), G("GetWindowExtEx", c_GetExtEx1, 2),
    G("ScaleViewportExtEx", c_ok1, 6), G("ScaleWindowExtEx", c_ok1, 6), G("GetCharWidthA", c_GetCharWidthA, 4), G("DPtoLP", c_ok1, 3), G("LPtoDP", c_ok1, 3),
    G("SetRectRgn", c_ok1, 5), G("CombineRgn", c_ok1, 4), G("CreateICA", c_ok0, 4), G("GetTextAlign", c_ok0, 1), G("GetNearestColor", c_ok0, 2),
    G("StartDocA", c_ok0, 2), G("StartPage", c_ok0, 1), G("EndPage", c_ok0, 1), G("EndDoc", c_ok0, 1), G("AbortDoc", c_ok0, 1), G("SetAbortProc", c_ok0, 2),
    G("PlayMetaFile", c_ok1, 2), G("GetCurrentPositionEx", c_ok1, 2), G("TabbedTextOutA", c_ok0, 8),
    U("GetScrollRange", c_ok1, 4), U("ScrollWindow", c_ok1, 5),
    U("ShowOwnedPopups", c_ok1, 2), U("GrayStringA", c_ok1, 9), U("DefMDIChildProcA", c_DefMDIChildProc, 4), U("DefFrameProcA", c_DefFrameProc, 5), U("DefMDIChildProcW", c_DefMDIChildProc, 4), U("DefFrameProcW", c_DefFrameProc, 5), U("TranslateMDISysAccel", c_ok0, 2),
    U("ReuseDDElParam", c_ok0, 5), U("UnpackDDElParam", c_ok1, 4), U("GetMenuStringA", c_ok0, 5), U("GetDCEx", c_ok0, 3), U("GetMenuCheckMarkDimensions", c_ok0, 0),
    U("SetMenuItemBitmaps", c_ok1, 5), U("LockWindowUpdate", c_ok1, 1), U("GetScrollInfo", c_ok0, 3), U("CharPrevA", c_CharPrevA, 2),
    U("SetPropA", c_SetPropA, 3), U("GetPropA", c_GetPropA, 2), U("RemovePropA", c_RemovePropA, 2), U("SetPropW", c_SetPropW, 3), U("GetPropW", c_GetPropW, 2), U("RemovePropW", c_RemovePropW, 2), U("SendNotifyMessageA", c_SendNotifyMessageA, 4), U("SendNotifyMessageW", c_SendNotifyMessageW, 4),
    U("FindWindowExA", c_ok0, 4), U("DrawTextExA", c_DrawTextExA, 6), U("DrawTextExW", c_DrawTextExW, 6),
    K("GetShortPathNameA", c_GetShortPathNameA, 3), K("GetLongPathNameA", c_GetShortPathNameA, 3), K("FatalAppExitA", c_FatalAppExitA, 2), K("FatalExit", c_FatalAppExitA, 1), K("GlobalFlags", c_ok0, 1),
    K("GlobalAddAtomA", c_atom_add, 1), K("GlobalDeleteAtom", c_atom_delete, 1), K("GlobalGetAtomNameA", c_atom_name, 3), K("GlobalFindAtomA", c_atom_find, 1), K("AddAtomA", c_atom_add, 1), K("DeleteAtom", c_atom_delete, 1), K("GetAtomNameA", c_atom_name, 3), K("FindAtomA", c_atom_find, 1), K("GlobalAddAtomW", c_atom_addW, 1), K("GlobalFindAtomW", c_atom_findW, 1), K("GlobalGetAtomNameW", c_atom_nameW, 3), K("AddAtomW", c_atom_addW, 1), K("FindAtomW", c_atom_findW, 1), K("GetAtomNameW", c_atom_nameW, 3), K("GetPrivateProfileSectionNamesA", c_GetPrivateProfileSectionNamesA, 3), K("GetProcessVersion", c_GetProcessVersion, 1),
    K("GetStringTypeExA", c_ok1, 5), K("LockFile", c_ok1, 5), K("UnlockFile", c_ok1, 5), K("GetProcessAffinityMask", c_ok0, 3), K("IsProcessorFeaturePresent", c_IsProcessorFeaturePresent, 1),
    ADV("RegQueryValueA", c_RegQueryValueA, 4), ADV("RegQueryValueW", c_RegQueryValueW, 4), ADV("RegSetValueA", c_ok0, 5), ADV("SetFileSecurityA", c_ok1, 3), ADV("GetFileSecurityA", c_ok0, 5),
    { "shell32", "ShellExecuteA", 6, c_ShellExecuteA }, { "shell32", "ShellExecuteExA", 1, c_ShellExecuteExA }, { "shell32", "DragFinish", 1, c_ok0 },
    /* no icons in a file: a NULL icon, none extracted (Sam & Max asks for its own) */
    { "shell32", "ExtractIconExA", 5, c_ok0 }, { "shell32", "ExtractIconExW", 5, c_ok0 }, { "shell32", "ExtractIconA", 3, c_ok0 }, { "shell32", "ExtractIconW", 3, c_ok0 }, { "shell32", "DragQueryFileA", 4, c_ok0 }, { "shell32", "DragAcceptFiles", 2, c_ok0 },
    { "shell32", "SHGetFileInfoA", 5, c_ok0 }, { "shell32", "SHChangeNotify", 4, c_ok0 }, { "gdi32", "GetClipRgn", 2, c_ok0 }, { "gdi32", "OffsetClipRgn", 3, c_ok1 }, { "shell32", "SHBrowseForFolder", 1, c_ok0 },
    { "version", "VerLanguageNameA", 3, c_VerLanguageNameA }, { "dsetup", "DirectXSetupGetVersion", 2, c_DirectXSetupGetVersion },
    { "advpack", "DoInfInstall", 1, c_DoInfInstall }, { "advpack", "RunSetupCommandA", 8, c_RunSetupCommandA }, { "advpack", "RunSetupCommand", 8, c_RunSetupCommandA },
    { "advpack", "LaunchINFSectionA", 4, c_LaunchINFSectionA }, { "advpack", "LaunchINFSection", 4, c_LaunchINFSectionA }, { "advpack", "LaunchINFSectionEx", 4, c_LaunchINFSectionA }, { "advpack", "IsNTAdmin", 2, c_ok1 },
    { "dsetup", "DirectXSetupA", 3, c_ok0 }, { "dsetup", "DirectXSetupW", 3, c_ok0 }, { "dsetup", "DirectXSetup", 3, c_ok0 }, { "dsetup", "DirectXDeviceDriverSetupA", 4, c_ok0 },
    { "dsetup", "DirectXRegisterApplicationA", 2, c_ok1 }, { "dsetup", "DirectXRegisterApplicationW", 2, c_ok1 }, { "dsetup", "DirectXUnRegisterApplication", 2, c_ok1 },
    /* MIDL proxy/stub DLLs (IS6's objectps.dll): marshaling runs in com.c from the type library,
     * so their registration only has to succeed */
    { "rpcrt4", "NdrDllRegisterProxy", 3, c_ok0 }, { "rpcrt4", "NdrDllUnregisterProxy", 3, c_ok0 },
    { "rpcrt4", "NdrDllGetClassObject", 6, c_classna }, { "rpcrt4", "NdrDllCanUnloadNow", 1, c_ok1 },
    { "dsetup", "DirectXSetupSetCallback", 1, c_ok0 }, { "dsetup", "DirectXSetupGetEULAA", 3, c_ok1 }, { "user32", "ExitWindowsEx", 2, c_ok0 },
    { "user32", "DdeDisconnect", 1, c_ok1 }, { "user32", "DdeClientTransaction", 8, c_ok0 }, { "user32", "DdeCreateDataHandle", 7, c_ok0 },
    { "shlwapi", "PathFindOnPathA", 2, c_PathFindOnPathA }, { "shlwapi", "PathFindOnPathW", 2, c_PathFindOnPathW },
    { "ole32", "PropVariantCopy", 2, c_PropVariantCopy }, { "ole32", "PropVariantClear", 1, c_PropVariantClear },
    { "comctl32", "InitializeFlatSB", 1, c_ok1 }, { "comctl32", "UninitializeFlatSB", 1, c_ok1 },
    { "comctl32", "FlatSB_SetScrollProp", 4, c_ok1 }, { "comctl32", "FlatSB_GetScrollProp", 3, c_FlatSB_GetScrollProp },
    { "comctl32", "FlatSB_SetScrollInfo", 4, c_FlatSB_SetScrollInfo }, { "comctl32", "FlatSB_GetScrollInfo", 3, c_FlatSB_GetScrollInfo },
    { "comctl32", "FlatSB_SetScrollPos", 4, c_FlatSB_SetScrollPos }, { "comctl32", "FlatSB_GetScrollPos", 2, c_FlatSB_GetScrollPos },
    { "comctl32", "FlatSB_SetScrollRange", 5, c_FlatSB_SetScrollRange }, { "comctl32", "FlatSB_GetScrollRange", 4, c_FlatSB_GetScrollRange },
    { "comctl32", "FlatSB_ShowScrollBar", 3, c_FlatSB_ShowScrollBar }, { "comctl32", "FlatSB_EnableScrollBar", 3, c_FlatSB_EnableScrollBar },
    { "comctl32", "ImageList_Create", 5, c_ImageList_Create }, { "comctl32", "ImageList_Add", 3, c_ImageList_Add }, { "comctl32", "ImageList_Remove", 2, c_ImageList_Remove },
    { "comctl32", "ImageList_AddMasked", 3, c_ImageList_Add }, { "comctl32", "ImageList_Destroy", 1, c_ImageList_Destroy },
    { "comctl32", "ImageList_Read", 1, c_ImageList_Read }, { "comctl32", "ImageList_Write", 2, c_ok1 }, { "comctl32", "ImageList_Duplicate", 1, c_ImageList_Duplicate }, { "comctl32", "ImageList_LoadImageA", 7, c_ImageList_LoadImageA }, { "comctl32", "ImageList_LoadImageW", 7, c_ImageList_LoadImageW },
    { "comctl32", "ImageList_GetImageCount", 1, c_ImageList_GetImageCount }, { "comctl32", "ImageList_SetImageCount", 2, c_ImageList_SetImageCount },
    { "comctl32", "ImageList_GetIconSize", 3, c_ImageList_GetIconSize }, { "comctl32", "ImageList_SetIconSize", 3, c_ImageList_SetIconSize },
    { "comctl32", "ImageList_SetBkColor", 2, c_ok0 }, { "comctl32", "ImageList_GetBkColor", 1, c_ok0 }, { "comctl32", "ImageList_Draw", 6, c_ok1 },
    { "comctl32", "ImageList_DrawEx", 10, c_ok1 }, { "comctl32", "ImageList_ReplaceIcon", 3, c_ImageList_Add }, { "comctl32", "ImageList_Replace", 4, c_ok1 },
    { "comctl32", "ImageList_SetOverlayImage", 3, c_ok1 }, { "comctl32", "ImageList_GetIcon", 3, c_ok0 },
    { "imm32", "ImmGetContext", 1, c_ok0 }, { "imm32", "ImmReleaseContext", 2, c_ok1 }, { "imm32", "ImmSetOpenStatus", 2, c_ok1 }, { "imm32", "ImmGetOpenStatus", 1, c_ok0 },
    { "imm32", "ImmAssociateContext", 2, c_ok0 }, { "imm32", "ImmNotifyIME", 4, c_ok1 }, { "imm32", "ImmGetDefaultIMEWnd", 1, c_ok0 },
    { "oleaut32", "LoadTypeLib", 2, ole_LoadTypeLib }, { "oleaut32", "#161", 2, ole_LoadTypeLib },
    { "oleaut32", "LoadTypeLibEx", 3, ole_LoadTypeLib }, { "oleaut32", "#183", 3, ole_LoadTypeLib },
    { "oleaut32", "RegisterTypeLib", 3, ole_RegisterTypeLib }, { "oleaut32", "#163", 3, ole_RegisterTypeLib },
    { "oleaut32", "UnRegisterTypeLib", 5, ole_RegisterTypeLib }, { "oleaut32", "#186", 5, ole_RegisterTypeLib },
    { "oleaut32", "LoadRegTypeLib", 5, ole_LoadRegTypeLib }, { "oleaut32", "SafeArrayRedim", 2, ole_SafeArrayRedim }, { "oleaut32", "#40", 2, ole_SafeArrayRedim },
    { "oleaut32", "DispGetParam", 5, ole_DispGetParam }, { "oleaut32", "#28", 5, ole_DispGetParam }, { "oleaut32", "#162", 5, ole_LoadRegTypeLib },
    { "oleaut32", "ITypeLib::QueryInterface", 3, tl_QI }, { "oleaut32", "ITypeLib::AddRef", 1, tl_AddRef }, { "oleaut32", "ITypeLib::Release", 1, tl_Release },
    { "oleaut32", "ITypeLib::GetTypeInfoCount", 1, tl_zero }, { "oleaut32", "ITypeLib::GetTypeInfo", 3, tl_notimpl },
    { "oleaut32", "ITypeLib::GetTypeInfoType", 3, tl_notimpl }, { "oleaut32", "ITypeLib::GetTypeInfoOfGuid", 3, tl_notimpl },
    { "oleaut32", "ITypeLib::GetLibAttr", 2, tl_GetLibAttr }, { "oleaut32", "ITypeLib::GetTypeComp", 2, tl_notimpl },
    { "oleaut32", "ITypeLib::GetDocumentation", 6, tl_GetDocumentation }, { "oleaut32", "ITypeLib::IsName", 4, tl_notimpl },
    { "oleaut32", "ITypeLib::FindName", 6, tl_notimpl }, { "oleaut32", "ITypeLib::ReleaseTLibAttr", 2, tl_ReleaseTLibAttr },
    { "oleaut32", "SysAllocString", 1, ole_SysAllocString }, { "oleaut32", "VarI4FromStr", 4, ole_VarI4FromStr }, { "oleaut32", "#64", 4, ole_VarI4FromStr }, { "oleaut32", "OaBuildVersion", 0, ole_OaBuildVersion }, { "oleaut32", "#170", 0, ole_OaBuildVersion }, { "oleaut32", "VarR8FromStr", 4, ole_VarR8FromStr }, { "oleaut32", "#84", 4, ole_VarR8FromStr }, { "oleaut32", "#2", 1, ole_SysAllocString }, { "oleaut32", "SysAllocStringLen", 2, ole_SysAllocStringLen }, { "oleaut32", "#4", 2, ole_SysAllocStringLen },
    { "oleaut32", "SysReAllocStringLen", 3, ole_SysReAllocStringLen }, { "oleaut32", "#5", 3, ole_SysReAllocStringLen }, { "oleaut32", "SysFreeString", 1, ole_SysFreeString }, { "oleaut32", "#6", 1, ole_SysFreeString },
    { "oleaut32", "SysStringLen", 1, ole_SysStringLen }, { "oleaut32", "#7", 1, ole_SysStringLen }, { "oleaut32", "VariantInit", 1, ole_VariantInit }, { "oleaut32", "#8", 1, ole_VariantInit },
    { "oleaut32", "VariantClear", 1, ole_VariantClear }, { "oleaut32", "#9", 1, ole_VariantClear }, { "oleaut32", "VariantCopy", 2, ole_VariantCopy }, { "oleaut32", "#10", 2, ole_VariantCopy },
    { "oleaut32", "VariantCopyInd", 2, ole_VariantCopyInd }, { "oleaut32", "#11", 2, ole_VariantCopyInd },
    { "oleaut32", "VariantChangeTypeEx", 5, ole_VariantChangeTypeEx }, { "oleaut32", "#147", 5, ole_VariantChangeTypeEx },
    { "oleaut32", "VariantChangeType", 4, ole_VariantChangeType }, { "oleaut32", "#12", 4, ole_VariantChangeType },
    { "oleaut32", "SafeArrayCreate", 3, ole_SafeArrayCreate }, { "oleaut32", "#15", 3, ole_SafeArrayCreate },
    { "oleaut32", "SafeArrayDestroy", 1, ole_SafeArrayDestroy }, { "oleaut32", "#16", 1, ole_SafeArrayDestroy },
    { "oleaut32", "SafeArrayGetDim", 1, ole_SafeArrayGetDim }, { "oleaut32", "#17", 1, ole_SafeArrayGetDim },
    { "oleaut32", "SafeArrayGetElemsize", 1, ole_SafeArrayGetElemsize }, { "oleaut32", "#18", 1, ole_SafeArrayGetElemsize },
    { "oleaut32", "SafeArrayGetUBound", 3, ole_SafeArrayGetUBound }, { "oleaut32", "#19", 3, ole_SafeArrayGetUBound },
    { "oleaut32", "SafeArrayGetLBound", 3, ole_SafeArrayGetLBound }, { "oleaut32", "#20", 3, ole_SafeArrayGetLBound },
    { "oleaut32", "SafeArrayLock", 1, ole_SafeArrayLock }, { "oleaut32", "#21", 1, ole_SafeArrayLock },
    { "oleaut32", "SafeArrayUnlock", 1, ole_SafeArrayUnlock }, { "oleaut32", "#22", 1, ole_SafeArrayUnlock },
    { "oleaut32", "SafeArrayAccessData", 2, ole_SafeArrayAccessData }, { "oleaut32", "#23", 2, ole_SafeArrayAccessData },
    { "oleaut32", "SafeArrayUnaccessData", 1, ole_SafeArrayUnaccessData }, { "oleaut32", "#24", 1, ole_SafeArrayUnaccessData },
    { "oleaut32", "SafeArrayGetElement", 3, ole_SafeArrayGetElement }, { "oleaut32", "#25", 3, ole_SafeArrayGetElement },
    { "oleaut32", "SafeArrayPutElement", 3, ole_SafeArrayPutElement }, { "oleaut32", "#26", 3, ole_SafeArrayPutElement },
    { "oleaut32", "SafeArrayCopy", 2, ole_SafeArrayCopy }, { "oleaut32", "#27", 2, ole_SafeArrayCopy },
    { "oleaut32", "SafeArrayCreateVector", 3, ole_SafeArrayCreateVector }, { "oleaut32", "#411", 3, ole_SafeArrayCreateVector },
    { "oleaut32", "SysStringByteLen", 1, ole_SysStringByteLen }, { "oleaut32", "#149", 1, ole_SysStringByteLen },
    { "oleaut32", "SysAllocStringByteLen", 2, ole_SysAllocStringByteLen }, { "oleaut32", "#150", 2, ole_SysAllocStringByteLen },
    { "oleaut32", "SetErrorInfo", 2, ole_SetErrorInfo }, { "oleaut32", "#201", 2, ole_SetErrorInfo },
    { "oleaut32", "GetErrorInfo", 2, ole_GetErrorInfo }, { "oleaut32", "#200", 2, ole_GetErrorInfo },
    { "oleaut32", "CreateErrorInfo", 1, ole_CreateErrorInfo }, { "oleaut32", "#202", 1, ole_CreateErrorInfo },
    { "gdi32", "EnumFontFamiliesA", 4, c_EnumFontFamiliesA }, { "gdi32", "EnumFontFamiliesExW", 5, c_EnumFontFamiliesExW }, { "gdi32", "EnumFontsA", 4, c_EnumFontFamiliesA }, { "gdi32", "EnumFontsW", 4, c_EnumFontFamiliesW }, { "gdi32", "EnumFontFamiliesW", 4, c_EnumFontFamiliesW }, { "gdi32", "EnumFontFamiliesExA", 5, c_EnumFontFamiliesExA }, { "advapi32", "InitializeSecurityDescriptor", 2, c_ok1 }, { "advapi32", "SetSecurityDescriptorDacl", 4, c_ok1 }, { "advapi32", "SetSecurityDescriptorGroup", 3, c_ok1 }, { "advapi32", "SetSecurityDescriptorSacl", 4, c_ok1 }, { "advapi32", "SetSecurityDescriptorOwner", 3, c_ok1 }, { "iphlpapi", "GetAdaptersInfo", 2, c_no_data }, 
    
    
    /* No service control manager, as on Windows 9x: 3DMark2001's system information then
       skips loading its PCI driver. Neither a device configuration manager nor SetupAPI. */
    { "advapi32", "OpenSCManagerA", 3, c_nosec }, { "advapi32", "OpenSCManagerW", 3, c_nosec }, { "advapi32", "OpenServiceA", 3, c_nosec },
    { "advapi32", "OpenServiceW", 3, c_nosec }, { "advapi32", "CreateServiceA", 13, c_nosec }, { "advapi32", "StartServiceA", 3, c_nosec },
    { "advapi32", "ControlService", 3, c_nosec }, { "advapi32", "DeleteService", 1, c_nosec }, { "advapi32", "CloseServiceHandle", 1, c_ok1 },
    { "winspool", "EnumPortsA", 6, c_EnumPortsA }, { "winspool", "EnumPrintersA", 7, c_EnumPrintersA }, { "winspool", "OpenPrinterA", 3, c_nosec },
    { "winspool", "ClosePrinter", 1, c_ok1 },
    { "cfgmgr32", "CM_Locate_DevNodeA", 3, c_cm_nodev }, { "cfgmgr32", "CM_Get_First_Log_Conf", 3, c_cm_nodev }, { "cfgmgr32", "CM_Get_Next_Res_Des", 5, c_cm_nodev },
    { "cfgmgr32", "CM_Get_Res_Des_Data", 4, c_cm_nodev }, { "cfgmgr32", "CM_Get_Res_Des_Data_Size", 3, c_cm_nodev }, { "cfgmgr32", "CM_Free_Log_Conf_Handle", 1, c_ok0 },
    { "setupapi", "SetupDiGetClassDevsA", 4, c_invalid }, { "setupapi", "SetupDiEnumDeviceInterfaces", 5, c_nosec },
    { "setupapi", "SetupDiGetDeviceInterfaceDetailA", 6, c_nosec }, { "setupapi", "SetupDiDestroyDeviceInfoList", 1, c_ok1 },
    { "kernel32", "GetDiskFreeSpaceExA", 4, c_GetDiskFreeSpaceExA }, { "kernel32", "Beep", 2, c_ok1 }, { "kernel32", "IsBadStringPtrA", 2, c_ok0 },
    { "kernel32", "IsBadStringPtrW", 2, c_ok0 }, { "kernel32", "GlobalFindAtomA", 1, c_ok0 }, { "user32", "InSendMessage", 0, c_ok0 },
    { "user32", "CountClipboardFormats", 0, c_ok0 },
    { "advapi32", "InitializeAcl", 3, c_ok1 }, { "advapi32", "AddAccessAllowedAce", 4, c_ok1 }, { "advapi32", "AccessCheck", 8, c_AccessCheck },
    { "version", "GetFileVersionInfoSizeA", 2, c_GetFileVersionInfoSizeA }, { "version", "GetFileVersionInfoA", 4, c_GetFileVersionInfoA }, { "version", "VerQueryValueA", 4, c_VerQueryValueA }, { "version", "VerQueryValueW", 4, c_VerQueryValueW },
    { "msacm32", "acmMetrics", 3, c_acmMetrics }, { "msacm32", "acmGetVersion", 0, c_acmGetVersion }, { "msacm32", "acmStreamOpen", 8, c_acmStreamOpen }, { "msacm32", "acmStreamClose", 2, c_acmStreamClose }, { "msacm32", "acmStreamReset", 2, c_acmStreamReset }, { "msacm32", "acmDriverEnum", 3, c_acmDriverEnum }, { "msacm32", "acmDriverDetailsA", 3, c_acmDriverDetailsA }, { "msacm32", "acmDriverOpen", 3, c_acmDriverOpen }, { "msacm32", "acmDriverClose", 2, c_acmDriverClose }, { "msacm32", "acmStreamSize", 4, c_acmStreamSize },
    { "msacm32", "acmStreamPrepareHeader", 3, c_acmStreamPrepareHeader }, { "msacm32", "acmStreamUnprepareHeader", 3, c_acmStreamUnprepareHeader }, { "msacm32", "acmStreamConvert", 3, c_acmStreamConvert },
    { "kernel32", "LoadLibraryExA", 3, c_LoadLibraryExA }, { "kernel32", "DisableThreadLibraryCalls", 1, c_DisableThreadLibraryCalls }, { "opengl32", "wglGetProcAddress", 1, c_wglGetProcAddress },
    { "user32", "RegisterClipboardFormatA", 1, c_RegisterClipboardFormatA }, { "user32", "RegisterClipboardFormatW", 1, c_RegisterClipboardFormatA },
    { "user32", "InsertMenuW", 5, c_ok1 },
    { "lz32", "LZOpenFileA", 3, c_LZOpenFileA }, { "lz32", "LZRead", 3, c_LZRead }, { "lz32", "LZSeek", 3, c_LZSeek },
    { "lz32", "LZClose", 1, c_LZClose }, { "lz32", "LZCopy", 2, c_LZCopy }, { "version", "VerInstallFileA", 8, c_VerInstallFileA }, { "version", "VerFindFileA", 8, c_VerFindFileA }, { "ole32", "CoFreeAllLibraries", 0, c_ok0 }, { "ole32", "CoFreeUnusedLibraries", 0, c_ok0 }, { "user32", "SetWindowRgn", 3, c_ok1 }, { "advapi32", "IsValidSecurityDescriptor", 1, c_ok1 }, { "advapi32", "RegConnectRegistryA", 3, c_RegConnectRegistryA },
    { "gdi32", "DeleteMetaFile", 1, c_ok1 }, { "gdi32", "SetMetaFileBitsEx", 2, c_ok0 }, { "ole32", "CoReleaseMarshalData", 1, c_ok0 },
    { "ole32", "CLSIDFromProgID", 2, c_CLSIDFromProgID }, { "ole32", "WriteClassStm", 2, c_WriteClassStm }, { "ole32", "ReadClassStm", 2, c_ReadClassStm },
    { "ole32", "OleSaveToStream", 2, c_OleSaveToStream }, { "ole32", "OleLoadFromStream", 3, c_OleLoadFromStream }, { "kernel32", "FlushInstructionCache", 3, c_ok1 }, { "ole32", "CoGetClassObject", 5, c_CoGetClassObject }, { "ole32", "CoMarshalInterThreadInterfaceInStream", 3, c_CoMarshalInterThreadInterfaceInStream },
    { "ole32", "CoGetInterfaceAndReleaseStream", 3, c_CoGetInterfaceAndReleaseStream }, { "ole32", "QrxMarshalStream::QueryInterface", 3, ms_QI },
    { "ole32", "QrxMarshalStream::AddRef", 1, ms_AddRef }, { "ole32", "QrxMarshalStream::Release", 1, ms_Release }, { "lz32", "LZInit", 1, c_LZInit }, { "lz32", "LZStart", 0, c_ok1 }, { "lz32", "LZDone", 0, c_ok0 },
    { "user32", "SetMessageQueue", 1, c_ok1 }, { "user32", "GetKeyboardLayoutList", 2, c_GetKeyboardLayoutList },
    { "kernel32", "OpenMutexA", 3, c_OpenEventA },
    { "kernel32", "OpenEventA", 3, c_OpenEventA }, { "msacm32", "acmFormatSuggest", 5, c_acmFormatSuggest },
    { "user32", "DdeInitializeA", 4, c_DdeInitializeA }, { "user32", "DdeUninitialize", 1, c_ok1 },
    { "user32", "DdeCreateStringHandleA", 3, c_ok0 }, { "user32", "DdeFreeStringHandle", 2, c_ok1 },
    { "user32", "DdeNameService", 4, c_ok0 }, { "user32", "DdeConnect", 4, c_ok0 }, { "user32", "DdeGetLastError", 1, c_ok0 },
    { "comctl32", "#6", 4, c_ok0 }, { "comctl32", "#16", 12, c_ok0 }, { "comctl32", "#8", 13, c_ok0 },
    { "ole32", "StringFromGUID2", 3, c_StringFromGUID2 }, { "ole32", "StringFromCLSID", 2, c_StringFromCLSID },
    { "ole32", "StringFromIID", 2, c_StringFromCLSID }, { "ole32", "CLSIDFromString", 2, c_CLSIDFromString }, { "ole32", "IIDFromString", 2, c_CLSIDFromString },
    { "ole32", "CoCreateGuid", 1, c_CoCreateGuid }, { "ole32", "ProgIDFromCLSID", 2, c_ProgIDFromCLSID }, { "ole32", "CoTreatAsClass", 2, c_CoTreatAsClass }, { "ole32", "CoRegisterClassObject", 5, c_CoRegisterClassObject },
    { "ole32", "CoRevokeClassObject", 1, c_ok0 },
    /* ole32 */
    { "ole32", "CoLoadLibrary", 2, c_CoLoadLibrary }, { "ole32", "CoFreeLibrary", 1, c_CoFreeLibrary },
    { "ole32", "CoInitialize", 1, c_ok0 }, { "ole32", "CoRegisterMessageFilter", 2, c_CoRegisterMessageFilter }, { "ole32", "CoDisconnectObject", 2, c_ok0 }, { "ole32", "CoLockObjectExternal", 3, c_ok0 }, { "ole32", "CoIsOle1Class", 1, c_ok0 },
    { "ole32", "OleIsCurrentClipboard", 1, c_sfalse }, { "ole32", "OleFlushClipboard", 0, c_ok0 }, { "ole32", "IsAccelerator", 4, c_ok0 }, { "ole32", "OleTranslateAccelerator", 3, c_sfalse },
    { "ole32", "OleSetMenuDescriptor", 5, c_ok0 }, { "ole32", "OleDestroyMenuDescriptor", 1, c_ok0 }, { "ole32", "OleCreateMenuDescriptor", 2, c_ok0 },
    { "ole32", "OleRegGetMiscStatus", 3, c_regdb_notreg }, { "ole32", "OleRegGetUserType", 3, c_regdb_notreg }, { "ole32", "OleIsRunning", 1, c_ok1 }, { "ole32", "OleLockRunning", 3, c_ok0 }, { "ole32", "OleRun", 1, c_ok0 }, { "ole32", "SetErrorInfo", 2, c_SetErrorInfo }, { "ole32", "GetErrorInfo", 2, c_GetErrorInfo }, { "ole32", "CreateErrorInfo", 1, c_CreateErrorInfo }, { "ole32", "RegisterDragDrop", 2, c_ok0 }, { "shlwapi", "PathCanonicalizeA", 2, c_PathCanonicalizeA }, { "shlwapi", "PathStripToRootA", 1, c_PathStripToRootA }, { "shlwapi", "PathIsRootA", 1, c_PathIsRootA }, { "shlwapi", "PathSkipRootA", 1, c_PathSkipRootA }, { "shlwapi", "PathIsUNCA", 1, c_PathIsUNCA }, { "shlwapi", "PathIsFileSpecA", 1, c_PathIsFileSpecA }, { "shlwapi", "PathGetDriveNumberA", 1, c_PathGetDriveNumberA }, { "shlwapi", "PathAddExtensionA", 2, c_PathAddExtensionA }, { "shlwapi", "PathMatchSpecA", 2, c_PathMatchSpecA }, { "shlwapi", "StrStrA", 2, c_StrStrA }, { "shlwapi", "StrStrIA", 2, c_StrStrIA }, { "shlwapi", "StrChrA", 2, c_StrChrA }, { "shlwapi", "StrRChrA", 3, c_StrRChrA }, { "shlwapi", "StrToIntA", 1, c_StrToIntA }, { "shlwapi", "StrCmpNA", 3, c_StrCmpNA }, { "shlwapi", "StrCmpNIA", 3, c_StrCmpNIA }, { "shlwapi", "PathCanonicalizeW", 2, c_PathCanonicalizeW }, { "ole32", "RevokeDragDrop", 1, c_ok0 }, { "ole32", "OleInitialize", 1, c_ok0 }, { "ole32", "OleCreate", 7, c_OleCreate }, { "ole32", "OleSetContainedObject", 2, c_ok0 }, { "ole32", "OleUninitialize", 0, c_ok0 }, { "ole32", "CoUninitialize", 0, c_ok0 }, { "ole32", "CoCreateInstance", 5, c_CoCreateInstance },
    { NULL, NULL, 0, NULL }
};
