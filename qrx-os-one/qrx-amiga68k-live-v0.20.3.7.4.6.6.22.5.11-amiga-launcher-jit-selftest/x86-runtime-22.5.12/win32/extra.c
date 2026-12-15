/* QRX OS One 22.5.12 - qrx-win32: further kernel32/user32/gdi32/msvcrt/winmm functions
 * needed by SDL 1.2 programs (PrBoom-plus): environment (shared by getenv,
 * GetEnvironmentVariable, _putenv, SetEnvironmentVariable and the -e option),
 * winmm time functions, C string helpers, display-mode queries, cursors and
 * palette/DIB functions.  Functions that need threads or processes report failure. */
#define _DEFAULT_SOURCE
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "qrxwin.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

/* ------------------------------------------------------------------ environment */
#define QW_MAXENV 128
static char g_env[QW_MAXENV][1024];
static uint32_t g_envguest[QW_MAXENV];     /* getenv() results live in guest memory */

/* What every Windows process finds in its environment; -e and the program's own
   SetEnvironmentVariable win over these. */
static void env_defaults(void);
static int env_find(const char *name)
{
    int i;
    size_t n = strlen(name);
    env_defaults();
    for (i = 0; i < QW_MAXENV; i++)
        if (g_env[i][0] && !strncasecmp(g_env[i], name, n) && g_env[i][n] == '=') return i;
    return -1;
}
void qw_env_set(const char *name, const char *value)      /* value NULL: remove */
{
    int i = env_find(name);
    if (i < 0) for (i = 0; i < QW_MAXENV && g_env[i][0]; i++) {}
    if (i >= QW_MAXENV) return;
    if (!value) { g_env[i][0] = 0; return; }
    snprintf(g_env[i], sizeof(g_env[i]), "%s=%s", name, value);
    g_envguest[i] = 0;
}
static void env_defaults(void)
{
    static const char *const def[][2] = {
        { "ALLUSERSPROFILE", "C:\\ProgramData" }, { "APPDATA", "C:\\users\\qrx\\AppData\\Roaming" },
        { "CommonProgramFiles", "C:\\Program Files\\Common Files" }, { "COMPUTERNAME", "QRX" },
        { "ComSpec", "C:\\WINDOWS\\system32\\cmd.exe" }, { "HOMEDRIVE", "C:" }, { "HOMEPATH", "\\users\\qrx" },
        { "LOCALAPPDATA", "C:\\users\\qrx\\AppData\\Local" }, { "NUMBER_OF_PROCESSORS", "1" }, { "OS", "Windows_NT" },
        { "Path", "C:\\WINDOWS\\system32;C:\\WINDOWS" }, { "ProgramFiles", "C:\\Program Files" },
        { "SystemDrive", "C:" }, { "SystemRoot", "C:\\WINDOWS" }, { "TEMP", "C:\\WINDOWS\\TEMP" }, { "TMP", "C:\\WINDOWS\\TEMP" },
        { "USERNAME", "qrx" }, { "USERPROFILE", "C:\\users\\qrx" }, { "windir", "C:\\WINDOWS" } };
    static int done;
    size_t k;
    if (done) return;
    done = 1;
    for (k = 0; k < sizeof(def) / sizeof(def[0]); k++) if (env_find(def[k][0]) < 0) qw_env_set(def[k][0], def[k][1]);
}
/* The block GetEnvironmentStrings hands out: NAME=value strings, an empty one ends it. */
static uint32_t env_block(qwin *w, int wide)
{
    uint32_t n = 0, p, at;
    int i;
    env_defaults();
    for (i = 0; i < QW_MAXENV; i++) if (g_env[i][0]) n += (uint32_t)strlen(g_env[i]) + 1;
    p = at = qw_alloc(w, (n + 2) << wide);
    if (!p) return qw_data(w, 8);
    for (i = 0; i < QW_MAXENV; i++) if (g_env[i][0]) {
        const char *v = g_env[i];
        do { if (wide) { x86_wr16(C, at, (uint8_t)*v); at += 2; } else x86_wr8(C, at++, (uint8_t)*v); } while (*v++);
    }
    if (wide) { x86_wr16(C, at, 0); x86_wr16(C, at + 2, 0); } else { x86_wr8(C, at, 0); x86_wr8(C, at + 1, 0); }
    return p;
}
static const char *env_get(const char *name) { int i = env_find(name); return i < 0 ? NULL : strchr(g_env[i], '=') + 1; }

FN(x_getenv) {
    char n[128];
    int i;
    qw_rd_str(w, a[0], n, sizeof(n));
    i = env_find(n);
    if (i < 0) return 0;
    if (!g_envguest[i]) {
        const char *v = strchr(g_env[i], '=') + 1;
        uint32_t k, L = (uint32_t)strlen(v);
        g_envguest[i] = qw_alloc(w, L + 1);
        for (k = 0; k <= L; k++) x86_wr8(C, g_envguest[i] + k, (uint8_t)v[k]);
    }
    return g_envguest[i];
}
FN(x_putenv) {
    char s[300], *eq;
    qw_rd_str(w, a[0], s, sizeof(s));
    eq = strchr(s, '=');
    if (!eq) return 0xFFFFFFFFu;
    *eq = 0;
    qw_env_set(s, eq[1] ? eq + 1 : NULL);
    return 0;
}
/* ExpandEnvironmentStrings (src, dst, size): %NAME% becomes the variable's value; an unknown
   one stays as it is. Returns the length with the terminating zero (HDB's UPX stub). */
static uint32_t expand_env(const char *in, char *out, size_t max)
{
    size_t o = 0;
    while (*in && o + 1 < max) {
        const char *e = *in == '%' ? strchr(in + 1, '%') : NULL;
        if (e && e > in + 1 && (size_t)(e - in) < 128) {
            char n[128];
            const char *v;
            memcpy(n, in + 1, (size_t)(e - in - 1)); n[e - in - 1] = 0;
            if ((v = env_get(n))) { while (*v && o + 1 < max) out[o++] = *v++; in = e + 1; continue; }
        }
        out[o++] = *in++;
    }
    out[o] = 0;
    return (uint32_t)o + 1;
}
FN(x_ExpandEnvironmentStringsA) {
    char s[1024], d[2048];
    uint32_t n, k;
    qw_rd_str(w, a[0], s, sizeof(s));
    n = expand_env(s, d, sizeof(d));
    if (a[1] && n <= a[2]) for (k = 0; k < n; k++) x86_wr8(C, a[1] + k, (uint8_t)d[k]);
    return n;
}
FN(x_ExpandEnvironmentStringsW) {
    wchar16 t[1024];
    char s[1024], d[2048];
    uint32_t n, k;
    qw_rd_wstr(w, a[0], t, 1024); w2a(s, t, 1024);
    n = expand_env(s, d, sizeof(d));
    if (a[1] && n <= a[2]) for (k = 0; k < n; k++) x86_wr16(C, a[1] + k * 2, (uint8_t)d[k]);
    return n;
}
FN(x_GetEnvironmentVariableA) {
    char n[128];
    const char *v;
    uint32_t L, k;
    qw_rd_str(w, a[0], n, sizeof(n));
    v = env_get(n);
    if (!v) { w->last_error = 203; return 0; }
    L = (uint32_t)strlen(v);
    if (L + 1 > a[2]) return L + 1;
    for (k = 0; k <= L; k++) x86_wr8(C, a[1] + k, (uint8_t)v[k]);
    return L;
}
FN(x_GetEnvironmentVariableW) {
    wchar16 t[128];
    char n[128];
    if (!a[0]) { w->last_error = 203; return 0; }
    const char *v;
    uint32_t L, k;
    qw_rd_wstr(w, a[0], t, 128); w2a(n, t, 128);
    v = env_get(n);
    if (!v) { w->last_error = 203; return 0; }
    L = (uint32_t)strlen(v);
    if (L + 1 > a[2]) return L + 1;
    for (k = 0; k <= L; k++) x86_wr16(C, a[1] + k * 2, (uint8_t)v[k]);
    return L;
}
FN(x_SetEnvironmentVariableW) {
    wchar16 t[1000];
    char n[128], v[1000];
    qw_rd_wstr(w, a[0], t, 128); w2a(n, t, 128);
    if (a[1]) { qw_rd_wstr(w, a[1], t, 1000); w2a(v, t, 1000); }
    qw_env_set(n, a[1] ? v : NULL);
    return 1;
}
FN(x_SetEnvironmentVariableA) {
    char n[128], v[1000];
    qw_rd_str(w, a[0], n, sizeof(n));
    if (a[1]) qw_rd_str(w, a[1], v, sizeof(v));
    qw_env_set(n, a[1] ? v : NULL);
    return 1;
}

/* ------------------------------------------------------------------ winmm */
FN(x_timeGetTime) { UNUSED; return (uint32_t)w->be->now(w); }
FN(x_ok0) { UNUSED; return 0; }
/* FormatMessage(flags, source, id, lang, buffer, size, args): system messages (a short text per
 * error, Mono asks for one when a library does not load and stops without it) and the program's
 * own strings, with %1..%9 from the argument list; message tables of modules are not read. */
static int fm_text(qwin *w, const uint32_t *a, int wide, char *out, size_t n)
{
    uint32_t fl = a[0];
    if (fl & 0x1000u) {                                  /* FORMAT_MESSAGE_FROM_SYSTEM */
        static const struct { uint32_t id; const char *t; } m[] = {
            { 0, "The operation completed successfully." }, { 2, "The system cannot find the file specified." },
            { 3, "The system cannot find the path specified." }, { 5, "Access is denied." }, { 6, "The handle is invalid." },
            { 8, "Not enough memory resources are available to process this command." }, { 87, "The parameter is incorrect." },
            { 126, "The specified module could not be found." }, { 127, "The specified procedure could not be found." },
            { 193, "%1 is not a valid Win32 application." },
        };
        unsigned i;
        for (i = 0; i < sizeof(m) / sizeof(m[0]); i++) if (m[i].id == a[2]) { snprintf(out, n, "%s\r\n", m[i].t); return 1; }
        snprintf(out, n, "Error %u.\r\n", a[2]);
        return 1;
    }
    if (fl & 0x400u) {                                   /* FORMAT_MESSAGE_FROM_STRING */
        char src[1024];
        size_t o = 0;
        const char *p;
        if (wide) { char t2[1024]; int i; for (i = 0; i < 1023; i++) { uint16_t ch = x86_rd16(C, a[1] + (uint32_t)i * 2u); t2[i] = (char)ch; if (!ch) break; } t2[1023] = 0; memcpy(src, t2, sizeof(src)); }
        else qw_rd_str(w, a[1], src, sizeof(src));
        for (p = src; *p && o + 1 < n; p++) {
            if (*p != '%' || (fl & 0x200u)) { out[o++] = *p; continue; }   /* IGNORE_INSERTS */
            p++;
            if (*p >= '1' && *p <= '9' && a[6] && (fl & 0x2000u)) {      /* ARGUMENT_ARRAY: strings */
                char arg[256];
                uint32_t ap = RD32(a[6] + (uint32_t)(*p - '1') * 4u);
                if (wide) { int i; for (i = 0; i < 255; i++) { uint16_t ch = x86_rd16(C, ap + (uint32_t)i * 2u); arg[i] = (char)ch; if (!ch) break; } arg[255] = 0; }
                else qw_rd_str(w, ap, arg, sizeof(arg));
                o += (size_t)snprintf(out + o, n - o, "%s", arg);
                if (o >= n) o = n - 1;
                if (p[1] == '!') { const char *q = strchr(p + 2, '!'); if (q) p = q; }
            } else if (*p == 'n') out[o++] = '\n';
            else if (*p == '%') out[o++] = '%';
            else if (*p == 0) break;
        }
        out[o] = 0;
        return 1;
    }
    return 0;
}
static uint32_t fm_common(qwin *w, uint32_t *a, int wide)
{
    char t[2048];
    uint32_t len, dst, i;
    if (!fm_text(w, a, wide, t, sizeof(t))) { w->last_error = 317; return 0; }   /* ERROR_MR_MID_NOT_FOUND */
    len = (uint32_t)strlen(t);
    if (a[0] & 0x100u) {                                 /* FORMAT_MESSAGE_ALLOCATE_BUFFER */
        dst = qw_alloc(w, (len + 1) * (wide ? 2u : 1u));
        if (!dst) return 0;
        WR32(a[4], dst);
    } else {
        dst = a[4];
        if (!dst || !a[5]) return 0;
        if (len + 1 > a[5]) len = a[5] - 1;
    }
    for (i = 0; i < len; i++) { if (wide) x86_wr16(C, dst + i * 2u, (uint8_t)t[i]); else x86_wr8(C, dst + i, (uint8_t)t[i]); }
    if (wide) x86_wr16(C, dst + len * 2u, 0); else x86_wr8(C, dst + len, 0);
    return len;
}
FN(x_FormatMessageA) { return fm_common(w, a, 0); }
FN(x_FormatMessageW) { return fm_common(w, a, 1); }
FN(x_chdrive) { UNUSED; return a[0] == 3 ? 0 : 0xFFFFFFFFu; }   /* _chdrive: there is only C: */
FN(x_getdrive) { UNUSED; return 3; }
static uint32_t hcall(qwin *w, const char *dll, const char *fn, uint32_t *b) { const qhle *e = qw_find_hle(dll, fn); return e ? e->fn(w, b) : 0; }
/* GetFileInformationByHandle: the MSVC CRT's _fstat uses it ("Failed to obtain file size" in Limbo) */
FN(x_GetFileInformationByHandle) {
    uint32_t b[8], size, i;
    memset(b, 0, sizeof(b)); b[0] = a[0];
    if (!a[1] || hcall(w, "kernel32", "GetFileType", b) != 1) { w->last_error = 6; return 0; }
    memset(b, 0, sizeof(b)); b[0] = a[0]; size = hcall(w, "kernel32", "GetFileSize", b);
    if (size == 0xFFFFFFFFu) { w->last_error = 6; return 0; }
    for (i = 0; i < 52; i += 4) WR32(a[1] + i, 0);
    WR32(a[1], 0x20);                                      /* FILE_ATTRIBUTE_ARCHIVE */
    WR32(a[1] + 28, 0x51525831u);                          /* volume serial */
    WR32(a[1] + 36, size); WR32(a[1] + 40, 1); WR32(a[1] + 48, a[0]);
    return 1;
}
FN(x_CreateHatchBrush) { uint32_t b[16] = { a[1] }; return hcall(w, "gdi32", "CreateSolidBrush", b); }   /* (style, color): solid */
FN(x_SetPolyFillMode) { UNUSED; return 1; }                     /* the previous mode, ALTERNATE */
/* (hdc, text, n, ntabs, tabs): the extent as MAKELONG(cx, cy); tabs as the text has them */
FN(x_GetTabbedTextExtentA) {
    uint32_t sz = qw_alloc(w, 8), b[16] = { a[0], a[1], a[2], sz }, r;
    WR32(sz, 0); WR32(sz + 4, 0);
    hcall(w, "gdi32", "GetTextExtentPoint32A", b);
    r = (RD32(sz) & 0xFFFF) | RD32(sz + 4) << 16;
    qw_free(w, sz);
    return r;
}
static uint32_t ucall(qwin *w, const char *fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
    const qhle *e = qw_find_hle("user32", fn);
    uint32_t b[16];
    memset(b, 0, sizeof(b)); b[0] = a0; b[1] = a1; b[2] = a2;
    return e ? e->fn(w, b) : 0;
}
/* (hwnd, WINDOWINFO*): the window and client rectangles on the screen, styles, borders */
FN(x_GetWindowInfo) {
    uint32_t p = a[1], st, ex;
    if (!p || !ucall(w, "GetWindowRect", a[0], p + 4, 0)) return 0;
    ucall(w, "GetClientRect", a[0], p + 20, 0);
    ucall(w, "ClientToScreen", a[0], p + 20, 0);
    ucall(w, "ClientToScreen", a[0], p + 28, 0);
    st = ucall(w, "GetWindowLongW", a[0], (uint32_t)-16, 0); ex = ucall(w, "GetWindowLongW", a[0], (uint32_t)-20, 0);
    WR32(p, 60); WR32(p + 36, st); WR32(p + 40, ex);
    WR32(p + 44, ucall(w, "GetActiveWindow", 0, 0, 0) == a[0] ? 1u : 0u);
    WR32(p + 48, (uint32_t)((int32_t)RD32(p + 20) - (int32_t)RD32(p + 4)));
    WR32(p + 52, (uint32_t)((int32_t)RD32(p + 16) - (int32_t)RD32(p + 32)));
    WR32(p + 56, 0x05000000u);                            /* atomWindowType 0, wCreatorVersion 0x0500 */
    return 1;
}
FN(x_SetThreadExecutionState) { UNUSED; return 0x80000000u; }   /* the previous state: ES_CONTINUOUS */
/* BeginUpdateResource: programs' resources are not rewritten (an installer's affiliate plug-in
   stamps its own .exe so); it fails as for a file that is in use */
/* imagehlp MapAndLoad(name, dllpath, LOADED_IMAGE *, dotdll, readonly): the file read into memory
   as a mapped view, its NT headers and section table found; UnMapAndLoad lets it go. The
   Reflexive Arcade wrapper looks at its game's image so. */
FN(x_MapAndLoad) {
    uint32_t li = a[2], b[16], f, size, mem, got = qw_alloc(w, 4), nt, i, nm;
    char name[300];
    if (!a[0] || !li) { qw_free(w, got); return 0; }
    memset(b, 0, sizeof(b)); b[0] = a[0]; b[1] = 0x80000000u; b[2] = 1; b[4] = 3; b[5] = 0x80;
    f = hcall(w, "kernel32", "CreateFileA", b);
    if (f == 0xFFFFFFFFu && a[3]) {                        /* "name" -> "name.dll" */
        uint32_t k = 0;
        while (k < 290 && (name[k] = (char)x86_rd8(C, a[0] + k)) != 0) k++;
        name[k] = 0;
        if (!strchr(name, '.')) { strcat(name, ".dll"); nm = qw_alloc(w, 300); for (k = 0; k <= strlen(name); k++) x86_wr8(C, nm + k, (uint8_t)name[k]); b[0] = nm; f = hcall(w, "kernel32", "CreateFileA", b); qw_free(w, nm); }
    }
    if (f == 0xFFFFFFFFu) { qw_free(w, got); return 0; }
    memset(b, 0, sizeof(b)); b[0] = f; size = hcall(w, "kernel32", "GetFileSize", b);
    mem = size && size < 0x10000000u ? qw_alloc(w, size) : 0;
    memset(b, 0, sizeof(b)); b[0] = f; b[1] = mem; b[2] = size; b[3] = got;
    if (!mem || !hcall(w, "kernel32", "ReadFile", b) || x86_rd16(C, mem) != 0x5A4D || RD32(mem + 60) + 248 > size || RD32(mem + RD32(mem + 60)) != 0x4550) {
        memset(b, 0, sizeof(b)); b[0] = f; hcall(w, "kernel32", "CloseHandle", b);
        if (mem) qw_free(w, mem);
        qw_free(w, got);
        w->last_error = 193;                               /* ERROR_BAD_EXE_FORMAT */
        return 0;
    }
    qw_free(w, got);
    nt = mem + RD32(mem + 60);
    for (i = 0; i < 48; i += 4) WR32(li + i, 0);
    nm = qw_alloc(w, 300);
    for (i = 0; i < 299 && x86_rd8(C, a[0] + i); i++) x86_wr8(C, nm + i, x86_rd8(C, a[0] + i));
    x86_wr8(C, nm + i, 0);
    WR32(li, nm); WR32(li + 4, f); WR32(li + 8, mem); WR32(li + 12, nt);
    WR32(li + 16, nt + 24 + x86_rd16(C, nt + 20));                                      /* LastRvaSection */
    WR32(li + 20, x86_rd16(C, nt + 6));                                                 /* NumberOfSections */
    WR32(li + 24, nt + 24 + x86_rd16(C, nt + 20));                                      /* Sections */
    WR32(li + 28, x86_rd16(C, nt + 22));                                                /* Characteristics */
    x86_wr8(C, li + 34, a[4] ? 1 : 0);                                                  /* fReadOnly */
    WR32(li + 36, li + 36); WR32(li + 40, li + 36);                                     /* Links: an empty list */
    WR32(li + 44, size);
    return 1;
}
FN(x_UnMapAndLoad) {
    uint32_t li = a[0], b[16];
    if (!li) return 0;
    memset(b, 0, sizeof(b)); b[0] = RD32(li + 4); if (b[0]) hcall(w, "kernel32", "CloseHandle", b);
    if (RD32(li + 8)) qw_free(w, RD32(li + 8));
    if (RD32(li)) qw_free(w, RD32(li));
    WR32(li + 8, 0);
    return 1;
}
FN(x_BeginUpdateResource) { UNUSED; w->last_error = 32; return 0; }
FN(x_UpdateResource) { UNUSED; w->last_error = 6; return 0; }
/* (MSGBOXPARAMSA *): as MessageBoxA with the owner, text, caption and style */
FN(x_MessageBoxIndirectA) { uint32_t p = a[0], b[16] = { 0 }; if (!p) return 0; b[0] = RD32(p + 4); b[1] = RD32(p + 12); b[2] = RD32(p + 16); b[3] = RD32(p + 20); return hcall(w, "user32", "MessageBoxA", b); }
FN(x_MessageBoxIndirectW) { uint32_t p = a[0], b[16] = { 0 }; if (!p) return 0; b[0] = RD32(p + 4); b[1] = RD32(p + 12); b[2] = RD32(p + 16); b[3] = RD32(p + 20); return hcall(w, "user32", "MessageBoxW", b); }
/* GetIconInfo: an icon, hot spot in the middle of 32x32, no bitmaps to read */
FN(x_GetIconInfo) { UNUSED; if (!a[0] || !a[1]) return 0; WR32(a[1], 1); WR32(a[1] + 4, 16); WR32(a[1] + 8, 16); WR32(a[1] + 12, 0); WR32(a[1] + 16, 0); return 1; }
FN(x_mm_nodriver) { UNUSED; return 6; }                 /* MMSYSERR_NODRIVER */
/* CPINFO: MaxCharSize, DefaultChar[2], LeadByte[12]: single-byte code page. */
FN(x_GetCPInfo) {
    uint32_t i;
    for (i = 0; i < 20; i += 4) x86_wr32(C, a[1] + i, 0);
    x86_wr32(C, a[1], 1);
    x86_wr8(C, a[1] + 4, '?');
    (void)w;
    return 1;
}
FN(x_ok1) { UNUSED; return 1; }
FN(x_timeSetEvent) { UNUSED; qw_log(w, "timeSetEvent: periodic callbacks need a thread - not available"); return 0; }

/* ------------------------------------------------------------------ msvcrt strings */
static int rd_c(qwin *w, uint32_t p) { return x86_rd8(C, p); }
FN(x_stricmp) {
    uint32_t i;
    for (i = 0; ; i++) {
        int x = tolower(rd_c(w, a[0] + i)), y = tolower(rd_c(w, a[1] + i));
        if (x != y) return (uint32_t)(x - y);
        if (!x) return 0;
    }
}
FN(x_strnicmp) {
    uint32_t i;
    for (i = 0; i < a[2]; i++) {
        int x = tolower(rd_c(w, a[0] + i)), y = tolower(rd_c(w, a[1] + i));
        if (x != y) return (uint32_t)(x - y);
        if (!x) return 0;
    }
    return 0;
}
FN(x_strstr) {
    uint32_t i, j;
    if (!rd_c(w, a[1])) return a[0];
    for (i = 0; rd_c(w, a[0] + i); i++) {
        for (j = 0; ; j++) {
            int n = rd_c(w, a[1] + j);
            if (!n) return a[0] + i;
            if (rd_c(w, a[0] + i + j) != n) break;
        }
    }
    return 0;
}
FN(x_strtok) {                          /* static position, like msvcrt (single thread) */
    static uint32_t pos;
    uint32_t s = a[0] ? a[0] : pos, start;
    char delim[64];
    qw_rd_str(w, a[1], delim, sizeof(delim));
    if (!s) return 0;
    while (rd_c(w, s) && strchr(delim, rd_c(w, s))) s++;
    if (!rd_c(w, s)) { pos = 0; return 0; }
    start = s;
    while (rd_c(w, s) && !strchr(delim, rd_c(w, s))) s++;
    if (rd_c(w, s)) { x86_wr8(C, s, 0); pos = s + 1; } else pos = 0;
    return start;
}
static void rd_num(qwin *w, uint32_t p, char *b, int max) { qw_rd_str(w, p, b, max); }
FN(x_strtol) { char b[128], *e; long v; rd_num(w, a[0], b, sizeof(b)); v = strtol(b, &e, (int)a[2]); if (a[1]) WR32(a[1], a[0] + (uint32_t)(e - b)); return (uint32_t)v; }
FN(x_strtoul) { char b[128], *e; unsigned long v; rd_num(w, a[0], b, sizeof(b)); v = strtoul(b, &e, (int)a[2]); if (a[1]) WR32(a[1], a[0] + (uint32_t)(e - b)); return (uint32_t)v; }
FN(x_strtoi64) { char b[128], *e; long long v; rd_num(w, a[0], b, sizeof(b)); v = strtoll(b, &e, (int)a[2]); if (a[1]) WR32(a[1], a[0] + (uint32_t)(e - b)); C->r[X86_EDX] = (uint32_t)((unsigned long long)v >> 32); return (uint32_t)v; }
FN(x_strtoui64) { char b[128], *e; unsigned long long v; rd_num(w, a[0], b, sizeof(b)); v = strtoull(b, &e, (int)a[2]); if (a[1]) WR32(a[1], a[0] + (uint32_t)(e - b)); C->r[X86_EDX] = (uint32_t)(v >> 32); return (uint32_t)v; }
FN(x_memchr) { uint32_t i; for (i = 0; i < a[2]; i++) if (rd_c(w, a[0] + i) == (int)(a[1] & 0xFF)) return a[0] + i; return 0; }
FN(x_strncat) {
    uint32_t d = a[0], i;
    while (rd_c(w, d)) d++;
    for (i = 0; i < a[2] && rd_c(w, a[1] + i); i++) x86_wr8(C, d + i, (uint8_t)rd_c(w, a[1] + i));
    x86_wr8(C, d + i, 0);
    return a[0];
}
FN(x_isalnum) { UNUSED; return isalnum((int)(a[0] & 0xFF)) ? 1 : 0; }
FN(x_isxdigit) { UNUSED; return isxdigit((int)(a[0] & 0xFF)) ? 1 : 0; }
static uint32_t put_s(qwin *w, uint32_t d, const char *s) { uint32_t i; for (i = 0; ; i++) { x86_wr8(C, d + i, (uint8_t)s[i]); if (!s[i]) break; } return d; }
static void put_ws(qwin *w, uint32_t d, const char *s) { uint32_t i; for (i = 0; ; i++) { x86_wr16(C, d + i * 2u, (uint16_t)(uint8_t)s[i]); if (!s[i]) break; } }
/* GetCPInfoEx(codepage, flags, CPINFOEX*): CPINFO (MaxCharSize@0, DefaultChar[2]@4,
   LeadByte[12]@6) plus UnicodeDefaultChar WCHAR@18, CodePage@20, CodePageName@24. */
static uint32_t cpinfoex_fill(qwin *w, uint32_t cp, uint32_t p, int wide, const char *name) {
    uint32_t i;
    for (i = 0; i < 24; i += 4) x86_wr32(C, p + i, 0);
    x86_wr32(C, p, 1);                       /* MaxCharSize */
    x86_wr8(C, p + 4, '?');                   /* DefaultChar */
    x86_wr16(C, p + 18, '?');                 /* UnicodeDefaultChar */
    x86_wr32(C, p + 20, cp ? cp : 1252);      /* CodePage */
    if (wide) put_ws(w, p + 24, name); else put_s(w, p + 24, name);
    return 1;
}
FN(x_GetCPInfoExW) { return cpinfoex_fill(w, a[0], a[2], 1, "1252 (ANSI - Latin I)"); }
FN(x_GetCPInfoExA) { return cpinfoex_fill(w, a[0], a[2], 0, "1252 (ANSI - Latin I)"); }
static void utoa_r(unsigned long v, int radix, char *b)
{
    char t[40];
    int n = 0, i;
    if (radix < 2 || radix > 36) radix = 10;
    do { int dgt = (int)(v % (unsigned)radix); t[n++] = (char)(dgt < 10 ? '0' + dgt : 'a' + dgt - 10); v /= (unsigned)radix; } while (v);
    for (i = 0; i < n; i++) b[i] = t[n - 1 - i];
    b[n] = 0;
}
FN(x_ltoa) { char b[48]; long v = (int32_t)a[0]; if (v < 0 && a[2] == 10) { b[0] = '-'; utoa_r((unsigned long)-v, 10, b + 1); } else utoa_r((uint32_t)a[0], (int)a[2], b); return put_s(w, a[1], b); }
FN(x_ultoa) { char b[48]; utoa_r(a[0], (int)a[2], b); return put_s(w, a[1], b); }
FN(x_strrev) {
    uint32_t n = 0, i;
    while (rd_c(w, a[0] + n)) n++;
    for (i = 0; i < n / 2; i++) { int x = rd_c(w, a[0] + i); x86_wr8(C, a[0] + i, (uint8_t)rd_c(w, a[0] + n - 1 - i)); x86_wr8(C, a[0] + n - 1 - i, (uint8_t)x); }
    return a[0];
}
FN(x_strerror) { static uint32_t buf; char b[64]; if (!buf) buf = qw_alloc(w, 64); snprintf(b, sizeof(b), "error %d", (int)a[0]); return put_s(w, buf, b); }
FN(x_assert) {
    char e[200], f[200];
    qw_rd_str(w, a[0], e, sizeof(e)); qw_rd_str(w, a[1], f, sizeof(f));
    qw_log(w, "assertion failed: %s (%s:%u)", e, f, a[2]);
    w->exiting = 1; w->exit_code = 3;
    return 0;
}
FN(x_localeconv) { static uint32_t lc; UNUSED; if (!lc) { uint32_t i; lc = qw_alloc(w, 64); put_s(w, lc + 48, "."); for (i = 0; i < 48; i += 4) WR32(lc + i, lc + 49); WR32(lc, lc + 48); } return lc; }
FN(x_setlocale) { static uint32_t c; UNUSED; if (!c) { c = qw_alloc(w, 4); put_s(w, c, "C"); } return c; }
FN(x_fail_m1) { UNUSED; return 0xFFFFFFFFu; }
FN(x_mktemp) { UNUSED; return a[0]; }

/* ------------------------------------------------------------------ kernel32 */
FN(x_GetLocaleInfoA) {
    extern uint32_t qw_locale_for;
    const char *v = (qw_locale_for = a[0], qw_locale_str(w, a[1]));
    uint32_t L = (uint32_t)strlen(v);
    if (a[1] & 0x20000000u) { if (a[3] < 4) return 0; WR32(a[2], (uint32_t)strtoul(v, NULL, 10)); return 4; }   /* LOCALE_RETURN_NUMBER */
    if (!a[3]) return L + 1;
    if (a[3] < L + 1) return 0;
    put_s(w, a[2], v);
    return L + 1;
}

/* ------------------------------------------------------------------ user32 */
/* DEVMODEA: dmBitsPerPel 104, dmPelsWidth 108, dmPelsHeight 112, dmDisplayFrequency 120, dmSize 36, dmFields 40 */
FN(x_EnumDisplaySettingsA) {
    static const int modes[][3] = { { 640, 480, 16 }, { 640, 480, 8 }, { 320, 200, 8 }, { 320, 240, 8 }, { 800, 600, 16 }, { 800, 600, 8 } };
    uint32_t i = a[1] == 0xFFFFFFFFu || a[1] == 0xFFFFFFFEu ? 0 : a[1];
    if (i >= sizeof(modes) / sizeof(modes[0])) return 0;
    x86_wr16(C, a[2] + 36, 156);
    WR32(a[2] + 40, 0x00040000u | 0x00080000u | 0x00100000u | 0x00400000u);
    WR32(a[2] + 104, (uint32_t)modes[i][2]); WR32(a[2] + 108, (uint32_t)modes[i][0]); WR32(a[2] + 112, (uint32_t)modes[i][1]); WR32(a[2] + 120, 60);
    return 1;
}
/* EnumDisplaySettingsW: DEVMODEW offsets are 32 bytes higher than DEVMODEA
   (dmDeviceName is WCHAR[32]): dmSize@68, dmFields@72, dmBitsPerPel@168,
   dmPelsWidth@172, dmPelsHeight@176, dmDisplayFrequency@184. */
FN(x_EnumDisplaySettingsW) {
    static const int modes[][3] = { { 640, 480, 16 }, { 640, 480, 8 }, { 320, 200, 8 }, { 320, 240, 8 }, { 800, 600, 16 }, { 800, 600, 8 } };
    uint32_t i = a[1] == 0xFFFFFFFFu || a[1] == 0xFFFFFFFEu ? 0 : a[1];
    if (i >= sizeof(modes) / sizeof(modes[0])) return 0;
    x86_wr16(C, a[2] + 68, 220);                            /* dmSize = sizeof(DEVMODEW) */
    WR32(a[2] + 72, 0x00040000u | 0x00080000u | 0x00100000u | 0x00400000u);   /* dmFields: BPP|WIDTH|HEIGHT|FREQ */
    WR32(a[2] + 168, (uint32_t)modes[i][2]); WR32(a[2] + 172, (uint32_t)modes[i][0]); WR32(a[2] + 176, (uint32_t)modes[i][1]); WR32(a[2] + 184, 60);
    return 1;
}
/* EnumDisplayDevices(lpDevice, iDevNum, DISPLAY_DEVICE*, flags): one virtual
   adapter with one attached monitor. dxdiag walks this to list the display.
   DISPLAY_DEVICEW: cb@0, DeviceName WCHAR[32]@4, DeviceString WCHAR[128]@68,
   StateFlags@324, DeviceID WCHAR[128]@328, DeviceKey WCHAR[128]@584. */
FN(x_EnumDisplayDevicesW) {
    int adapter = (a[0] == 0);                 /* NULL lpDevice -> enumerate adapters */
    if (a[1] != 0) return 0;                    /* only one adapter, one monitor */
    if (!a[2]) return 0;
    if (adapter) {
        put_ws(w, a[2] + 4,   "\\\\.\\DISPLAY1");
        put_ws(w, a[2] + 68,  "QRX Virtual Display Adapter");
        WR32(a[2] + 324, 0x00000001u | 0x00000004u);      /* ATTACHED_TO_DESKTOP | PRIMARY_DEVICE */
        put_ws(w, a[2] + 328, "PCI\\VEN_QRX&DEV_0001");
        put_ws(w, a[2] + 584, "");
    } else {
        put_ws(w, a[2] + 4,   "\\\\.\\DISPLAY1\\Monitor0");
        put_ws(w, a[2] + 68,  "Generic PnP Monitor");
        WR32(a[2] + 324, 0x00000001u | 0x00000002u);      /* ACTIVE | ATTACHED */
        put_ws(w, a[2] + 328, "MONITOR\\QRX0001");
        put_ws(w, a[2] + 584, "");
    }
    return 1;
}
/* DISPLAY_DEVICEA: cb@0, DeviceName[32]@4, DeviceString[128]@36, StateFlags@164,
   DeviceID[128]@168, DeviceKey[128]@296. */
FN(x_EnumDisplayDevicesA) {
    int adapter = (a[0] == 0);
    if (a[1] != 0) return 0;
    if (!a[2]) return 0;
    if (adapter) {
        put_s(w, a[2] + 4,   "\\\\.\\DISPLAY1");
        put_s(w, a[2] + 36,  "QRX Virtual Display Adapter");
        WR32(a[2] + 164, 0x00000001u | 0x00000004u);
        put_s(w, a[2] + 168, "PCI\\VEN_QRX&DEV_0001");
        put_s(w, a[2] + 296, "");
    } else {
        put_s(w, a[2] + 4,   "\\\\.\\DISPLAY1\\Monitor0");
        put_s(w, a[2] + 36,  "Generic PnP Monitor");
        WR32(a[2] + 164, 0x00000001u | 0x00000002u);
        put_s(w, a[2] + 168, "MONITOR\\QRX0001");
        put_s(w, a[2] + 296, "");
    }
    return 1;
}
/* SystemTimeToTzSpecificLocalTime(tz, utc, local): no DST model, so local == utc.
   Copy the 16-byte SYSTEMTIME through. */
FN(x_SystemTimeToTzSpecificLocalTime) {
    uint32_t i;
    if (a[1] && a[2]) for (i = 0; i < 16; i += 2) x86_wr16(C, a[2] + i, x86_rd16(C, a[1] + i));
    return 1;
}
FN(x_CreateCursor) { UNUSED; return gdi_new(w, GO_CURSOR); }
FN(x_CreateIconFromResourceEx) { UNUSED; return gdi_new(w, GO_ICON); }
/* CopyImage(hImage, uType, cx, cy, flags): duplicate a bitmap (keeps the pixels,
   so an app that reloads its toolbar/key bitmaps this way still has images), or
   hand back a fresh icon/cursor. osk loads its key glyphs through this. */
FN(x_CopyImage) {
    uint32_t nh;
    qobj *src, *dst;
    if (a[1] == 0) {                                 /* IMAGE_BITMAP */
        if (a[4] & 0x4u) return a[0];                /* LR_COPYRETURNORG: the original */
        src = O(w, a[0], GO_BITMAP);
        nh = gdi_new(w, GO_BITMAP);
        dst = O(w, nh, GO_BITMAP);
        if (src && dst && src->bmp.pix && src->bmp.w > 0 && src->bmp.h > 0) {
            surf_resize(&dst->bmp, src->bmp.w, src->bmp.h);
            if (dst->bmp.pix) memcpy(dst->bmp.pix, src->bmp.pix, (size_t)src->bmp.w * (size_t)src->bmp.h * 4u);
        }
        return nh;
    }
    return gdi_new(w, a[1] == 2 ? GO_CURSOR : GO_ICON);
}
FN(x_GetClassInfoA) {                    /* (hinst, name, WNDCLASSA*) via GetClassInfoExW */
    const qhle *ex = qw_find_hle("user32", "GetClassInfoExA");
    uint32_t b[16], tmp = qw_alloc(w, 48), r, i;
    memset(b, 0, sizeof(b));
    b[0] = a[0]; b[1] = a[1]; b[2] = tmp;
    r = ex ? ex->fn(w, b) : 0;
    if (r) for (i = 0; i < 40; i += 4) WR32(a[2] + i, RD32(tmp + 4 + i));
    qw_free(w, tmp);
    return r;
}
FN(x_GetClassInfoW) {                    /* (hinst, name, WNDCLASSW*) via GetClassInfoExW */
    const qhle *ex = qw_find_hle("user32", "GetClassInfoExW");
    uint32_t b[16], tmp = qw_alloc(w, 48), r, i;
    memset(b, 0, sizeof(b));
    b[0] = a[0]; b[1] = a[1]; b[2] = tmp;
    WR32(tmp, 48);
    r = ex ? ex->fn(w, b) : 0;
    if (r) for (i = 0; i < 40; i += 4) WR32(a[2] + i, RD32(tmp + 4 + i));
    qw_free(w, tmp);
    return r;
}
FN(x_GetKeyboardLayoutNameA) { UNUSED; put_s(w, a[0], "00000409"); return 1; }
FN(x_LoadKeyboardLayoutA) { UNUSED; return 0x04090409u; }
FN(x_ActivateKeyboardLayout) { UNUSED; return a[0] ? a[0] : 0x04070407u; }   /* returns the previous HKL */
/* (n, handles, waitall, ms, mask): an object, or n for input, as WaitForMultipleObjects plus the
   window system. Events and threads count too: the IExpress extractor of the Microsoft Soccer
   trial waits so on its extraction thread, and this said WAIT_TIMEOUT for ever. */
FN(x_MsgWaitForMultipleObjects) {
    extern int qw_wait_try(qwin *w, uint32_t h, int take);
    qevent ev;
    uint32_t n = a[0] < 64 ? a[0] : 64, i, h[64];
    uint64_t end = a[3] == 0xFFFFFFFFu ? 0 : w->be->now(w) + a[3];
    int r, k;
    for (i = 0; i < n; i++) h[i] = x86_rd32(&w->cpu, a[1] + i * 4);
    for (;;) {
        uint64_t now;
        uint32_t slice;
        if ((k = qw_dinput_ready(w, a[1], a[0])) >= 0) return (uint32_t)k;   /* DirectInput device has data */
        if (a[2] && n) {
            for (i = 0; i < n; i++) if (!qw_wait_try(w, h[i], 0)) break;
            if (i == n) { for (i = 0; i < n; i++) qw_wait_try(w, h[i], 1); return 0; }
        } else for (i = 0; i < n; i++) if (qw_wait_try(w, h[i], 1)) return i;
        now = w->be->now(w);
        if (end && now >= end) slice = 0;
        else slice = end ? (uint32_t)(end - now < 10 ? end - now : 10) : 10;
        memset(&ev, 0, sizeof(ev));
        r = qw_be_wait(w, slice, &ev);
        if (r > 0) {
            user_input_event(w, &ev);
            k = qw_dinput_ready(w, a[1], a[0]);
            return k >= 0 ? (uint32_t)k : a[0];              /* device data, else "window message" */
        }
        if (w->exiting || (a[3] != 0xFFFFFFFFu && w->be->now(w) >= end)) return 0x102;
    }
}
FN(x_ToUnicode) { const qhle *t = qw_find_hle("user32", "ToAsciiEx"); return t ? t->fn(w, a) : 0; }
FN(x_WindowFromPoint) { UNUSED; return w->main_wnd; }
FN(x_GetLastActivePopup) { UNUSED; return a[0]; }
FN(x_GetCursor) { static uint32_t c; UNUSED; if (!c) c = gdi_new(w, GO_CURSOR); return c; }

/* ------------------------------------------------------------------ gdi32 */
/* CreateDIBSection: the pixel memory is guest memory the program writes to; a
 * bitmap object mirrors it when it is selected and blitted (copied on use) */
FN(x_CreateDIBSection) {                 /* (hdc, BITMAPINFO*, usage, void **bits, hsection, offset) */
    uint32_t bi = a[1];
    int32_t bw = (int32_t)RD32(bi + 4), bh = (int32_t)RD32(bi + 8);
    int bpp = x86_rd16(C, bi + 14);
    uint32_t stride, mem, h;
    qobj *o;
    if (bw <= 0 || bw > 4096 || bh == 0 || bh > 4096 || bh < -4096) { qw_log(w, "CreateDIBSection: refused %dx%d %d bits", (int)bw, (int)bh, bpp); return 0; }
    stride = (uint32_t)(((bw * bpp + 31) / 32) * 4);
    mem = qw_alloc(w, stride * (uint32_t)(bh < 0 ? -bh : bh));
    if (!mem) return 0;
    h = gdi_new(w, GO_BITMAP);
    o = O(w, h, GO_BITMAP);
    if (o) surf_resize(&o->bmp, bw, bh < 0 ? -bh : bh);
    if (a[3]) WR32(a[3], mem);
    qw_dib_register(w, h, mem, bi, (int)bw, (int)bh, bpp, stride);
    if (w->verbose) qw_log(w, "CreateDIBSection %dx%d %d bits, compression %u -> %x", (int)bw, (int)bh, bpp, RD32(bi + 16), h);
    return h;
}
/* GetDIBits(hdc, bitmap, first, lines, bits, BITMAPINFO, usage).  Without bits it fills in the
 * header (a zero biBitCount asks for the bitmap's own format: 32 bits here); with bits it
 * converts the lines to the header's format, 32/24/16 (5-5-5) bits or 8 bits on a 3-3-2
 * colour table, bottom-up unless biHeight is negative.  Delphi's TBitmap and the colour-depth
 * check of Space Empires IV read pictures this way. */
FN(x_GetDIBits) {
    qobj *o = O(w, a[1], GO_BITMAP);
    uint32_t bi = a[5], bits = a[4], first = a[2], lines = a[3], stride, n = 0, y, x, i, p, off;
    int32_t bh;
    int bpp, bw, h, top;
    if (!o || !o->bmp.pix || !bi) return 0;
    bw = o->bmp.w; h = o->bmp.h;
    bpp = x86_rd16(C, bi + 14);
    if (!bits && bpp == 0) {
        WR32(bi + 4, (uint32_t)bw); WR32(bi + 8, (uint32_t)h); x86_wr16(C, bi + 12, 1); x86_wr16(C, bi + 14, 32);
        WR32(bi + 16, 0); WR32(bi + 20, (uint32_t)bw * 4u * (uint32_t)h); WR32(bi + 32, 0); WR32(bi + 36, 0);
        return 1;
    }
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
    bh = (int32_t)RD32(bi + 8);
    top = bh < 0;
    stride = (((uint32_t)bw * (uint32_t)bpp + 31u) / 32u) * 4u;
    if (!RD32(bi + 20)) WR32(bi + 20, stride * (uint32_t)h);
    if (bpp == 8 && a[6] == 0)
        for (i = 0; i < 256; i++) WR32(bi + 40 + i * 4, ((i >> 5) * 255 / 7) << 16 | (((i >> 2) & 7) * 255 / 7) << 8 | ((i & 3) * 255 / 3));
    if (bpp == 16 && RD32(bi + 16) == 3) { WR32(bi + 40, 0x7C00); WR32(bi + 44, 0x03E0); WR32(bi + 48, 0x001F); }
    if (!bits) return 1;
    for (y = first; y < first + lines && (int)y < h; y++, n++) {
        int sy = top ? (int)y : h - 1 - (int)y;          /* line y of the DIB, counted from its first row in memory */
        off = bits + (y - first) * stride;
        for (x = 0; (int)x < bw; x++) {
            p = o->bmp.pix[(size_t)sy * (size_t)bw + x];
            switch (bpp) {
            case 32: WR32(off + x * 4, p & 0xFFFFFFu); break;
            case 24: x86_wr8(C, off + x * 3, (uint8_t)p); x86_wr8(C, off + x * 3 + 1, (uint8_t)(p >> 8)); x86_wr8(C, off + x * 3 + 2, (uint8_t)(p >> 16)); break;
            case 16: x86_wr16(C, off + x * 2, (uint16_t)(((p >> 9) & 0x7C00) | ((p >> 6) & 0x03E0) | ((p >> 3) & 0x1F))); break;
            default: x86_wr8(C, off + x, (uint8_t)(((p >> 16) & 0xE0) | ((p >> 11) & 0x1C) | ((p >> 6) & 3))); break;
            }
        }
    }
    return n;
}
FN(x_SetDIBColorTable) { return qw_dib_colortable(w, a[0], a[1], a[2], a[3]); }
FN(x_GetSystemPaletteEntries) {
    uint32_t i;
    UNUSED;
    if (!a[3]) return 256;
    for (i = 0; i < a[2]; i++) { uint32_t k = a[1] + i; WR32(a[3] + i * 4, (k & 0xFF) | ((k & 0xFF) << 8) | ((k & 0xFF) << 16)); }
    return a[2];
}
FN(x_SetPaletteEntries) { UNUSED; return a[2]; }

FN(x_GetEnvironmentStrings) { (void)a; return env_block(w, 0); }
FN(x_WriteConsoleA) {
    char buf[512]; uint32_t i, n = a[2] < sizeof(buf) - 1 ? a[2] : (uint32_t)sizeof(buf) - 1;
    for (i = 0; i < n; i++) buf[i] = (char)x86_rd8(C, a[1] + i);
    buf[n] = 0; qw_log(w, "console: %s", buf);
    if (a[3]) x86_wr32(C, a[3], a[2]);
    return 1;
}
FN(x_FileTimeToDosDateTime) { if (a[1]) x86_wr16(C, a[1], 0x2821); if (a[2]) x86_wr16(C, a[2], 0); return 1; }
FN(x_DosDateTimeToFileTime) { if (a[2]) { x86_wr32(C, a[2], 0); x86_wr32(C, a[2] + 4, 0); } return 1; }
FN(x_FileTimeCopy) { x86_wr32(C, a[1], x86_rd32(C, a[0])); x86_wr32(C, a[1] + 4, x86_rd32(C, a[0] + 4)); return 1; }
FN(x_GetEnvironmentStringsW) { (void)a; return env_block(w, 1); }
FN(x_SetHandleCount) { UNUSED; return a[0]; }
FN(x_GetOEMCP) { UNUSED; return 437; }
/* GetStringTypeA(lcid, type, src, n, out) / W(type, src, n, out): C1 classes for plain ASCII */
static uint16_t ctype1(unsigned c)
{
    uint16_t t = 0;
    if (c >= '0' && c <= '9') t |= 0x04;
    if (c >= 'a' && c <= 'z') t |= 0x02 | 0x100;
    if (c >= 'A' && c <= 'Z') t |= 0x01 | 0x100;
    if (c == ' ' || (c >= 9 && c <= 13)) t |= 0x08;
    if (c == ' ') t |= 0x40;
    if (c < 32 || c == 127) t |= 0x20;
    if (c > 32 && c < 127 && !(t & 0x107)) t |= 0x10;
    return t;
}
FN(x_GetStringTypeA) {
    uint32_t i, n = a[3];
    if (n == 0xFFFFFFFFu) { for (n = 0; x86_rd8(C, a[2] + n); n++) {} n++; }
    for (i = 0; i < n; i++) x86_wr16(C, a[4] + i * 2, ctype1(x86_rd8(C, a[2] + i)));
    (void)w;
    return 1;
}
FN(x_GetStringTypeW) {
    uint32_t i, n = a[2];
    if (n == 0xFFFFFFFFu) { for (n = 0; x86_rd16(C, a[1] + n * 2); n++) {} n++; }
    for (i = 0; i < n; i++) x86_wr16(C, a[3] + i * 2, ctype1(x86_rd16(C, a[1] + i * 2)));
    (void)w;
    return 1;
}
/* LCMapStringA(lcid, flags, src, n, dst, dstn): case maps ASCII, flags 0x100 lower 0x200 upper */
FN(x_LCMapStringA) {
    uint32_t i, n = a[3];
    if (n == 0xFFFFFFFFu) { for (n = 0; x86_rd8(C, a[2] + n); n++) {} n++; }
    if (!a[5]) return n;
    if (n > a[5]) return 0;
    for (i = 0; i < n; i++) {
        uint8_t c = x86_rd8(C, a[2] + i);
        if ((a[1] & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        if ((a[1] & 0x200) && c >= 'a' && c <= 'z') c -= 32;
        x86_wr8(C, a[4] + i, c);
    }
    (void)w;
    return n;
}
FN(x_LCMapStringW) {
    uint32_t i, n = a[3];
    if (n == 0xFFFFFFFFu) { for (n = 0; x86_rd16(C, a[2] + n * 2); n++) {} n++; }
    if (!a[5]) return n;
    if (n > a[5]) return 0;
    for (i = 0; i < n; i++) {
        uint16_t c = x86_rd16(C, a[2] + i * 2);
        if ((a[1] & 0x100) && c >= 'A' && c <= 'Z') c += 32;
        if ((a[1] & 0x200) && c >= 'a' && c <= 'z') c -= 32;
        x86_wr16(C, a[4] + i * 2, c);
    }
    (void)w;
    return n;
}
/* CompareStringA(lcid, flags, s1, n1, s2, n2): returns 1 less, 2 equal, 3 greater */
FN(x_CompareStringA) {
    uint32_t n1 = a[3], n2 = a[5], i;
    if (n1 == 0xFFFFFFFFu) for (n1 = 0; x86_rd8(C, a[2] + n1); n1++) {}
    if (n2 == 0xFFFFFFFFu) for (n2 = 0; x86_rd8(C, a[4] + n2); n2++) {}
    for (i = 0; i < n1 && i < n2; i++) {
        unsigned x = x86_rd8(C, a[2] + i), y = x86_rd8(C, a[4] + i);
        if (a[1] & 1) { if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; }
        if (x != y) return x < y ? 1 : 3;
    }
    (void)w;
    return n1 == n2 ? 2 : (n1 < n2 ? 1 : 3);
}
FN(x_CompareStringW) {
    uint32_t n1 = a[3], n2 = a[5], i;
    if (n1 == 0xFFFFFFFFu) for (n1 = 0; x86_rd16(C, a[2] + n1 * 2); n1++) {}
    if (n2 == 0xFFFFFFFFu) for (n2 = 0; x86_rd16(C, a[4] + n2 * 2); n2++) {}
    for (i = 0; i < n1 && i < n2; i++) {
        unsigned x = x86_rd16(C, a[2] + i * 2), y = x86_rd16(C, a[4] + i * 2);
        if (a[1] & 1) { if ((x >= 'a' && x <= 'z') || (x >= 0xE0 && x <= 0xFE && x != 0xF7)) x -= 32; if ((y >= 'a' && y <= 'z') || (y >= 0xE0 && y <= 0xFE && y != 0xF7)) y -= 32; }
        if (x != y) return x < y ? 1 : 3;
    }
    (void)w;
    return n1 == n2 ? 2 : (n1 < n2 ? 1 : 3);
}
/* EnumResourceLanguages(module, type, name, proc, lparam): one language, US English, when the
   resource is there. FindResource takes (module, name, type). */
static uint32_t enum_res_lang(qwin *w, uint32_t *a, const char *find)
{
    uint32_t b[16] = { 0 }, args[5];
    int ok;
    b[0] = a[0]; b[1] = a[2]; b[2] = a[1];
    if (!hcall(w, "kernel32", find, b)) { w->last_error = 1813; return 0; }    /* ERROR_RESOURCE_TYPE_NOT_FOUND */
    args[0] = a[0]; args[1] = a[1]; args[2] = a[2]; args[3] = 0x409; args[4] = a[4];
    x86_call(C, a[3], 5, args, &ok);
    return 1;
}
FN(x_EnumResourceLanguagesA) { return enum_res_lang(w, a, "FindResourceA"); }
FN(x_EnumResourceLanguagesW) { return enum_res_lang(w, a, "FindResourceW"); }
FN(x_ConvertDefaultLocale) { UNUSED; return a[0] == 0 || a[0] == 0x400 || a[0] == 0x800 ? 0x409u : a[0]; }
FN(x_GetTextCharsetInfo) { uint32_t i; UNUSED; if (a[1]) for (i = 0; i < 24; i += 4) WR32(a[1] + i, 0); return 0; }   /* ANSI_CHARSET */
FN(x_gdi_error) { UNUSED; return 0xFFFFFFFFu; }
FN(x_lstrcatA) {
    uint32_t e = a[0], i = 0;
    uint8_t c;
    while (x86_rd8(C, e)) e++;
    do { c = x86_rd8(C, a[1] + i); x86_wr8(C, e + i, c); i++; } while (c);
    (void)w;
    return a[0];
}
FN(x_FileTimeToSystemTime) { qw_ft_to_st(w, (uint64_t)RD32(a[0]) | (uint64_t)RD32(a[0] + 4) << 32, a[1]); return 1; }
FN(x_GetUserNameA) {
    static const char n[] = "QRX";
    uint32_t i;
    for (i = 0; i < sizeof(n); i++) x86_wr8(C, a[0] + i, (uint8_t)n[i]);
    if (a[1]) x86_wr32(C, a[1], (uint32_t)sizeof(n));
    (void)w;
    return 1;
}
/* No cooperative scheduler yet: the thread is recorded and never runs. */
FN(x_CreateThread) {
    qw_log(w, "CreateThread start=%08x param=%08x flags=%08x: not run", a[2], a[3], a[4]);
    if (a[5]) x86_wr32(C, a[5], 0x200);
    return 0x7E200001u;
}
FN(x_ExitThread) { qw_log(w, "ExitThread(%u)", a[0]); w->exit_code = (int)a[0]; w->exiting = 1; C->stop = 1; return 0; }
/* No registry on this board: games fall back to their defaults. */
#define REG_NOT_FOUND 2u
FN(x_RegNotFound) { UNUSED; return REG_NOT_FOUND; }
FN(x_RegCreateKeyA) { if (a[2]) x86_wr32(C, a[2], 0x7E000001u); return 0; }
FN(x_MidiFail) { UNUSED; return 2u; /* MMSYSERR_BADDEVICEID */ }
FN(x_DeviceIoControl) { UNUSED; return 0; }
/* comdlg32 GetFileTitle: the file-name part of a path (after the last \ / :). ReactOS Notepad
   calls GetFileTitleW to build its window caption. Returns 0 on success, the needed size
   (characters incl. NUL) if the buffer is too small, or a negative value on a bad path. */
static uint32_t get_file_title(qwin *w, uint32_t path, uint32_t out, int cb, int wide)
{
    uint32_t p, last; int len, i, cs = wide ? 2 : 1;
    if (!path) return 0xFFFFFFFFu;                                  /* invalid parameter */
    last = path;
    for (p = path;; p += cs) {
        uint32_t ch = wide ? x86_rd16(C, p) : x86_rd8(C, p);
        if (!ch) break;
        if (ch == '\\' || ch == '/' || ch == ':') last = p + cs;
    }
    for (len = 0, p = last; (wide ? x86_rd16(C, p) : x86_rd8(C, p)); p += cs) len++;
    if (!out || cb <= len) return (uint32_t)(len + 1);             /* size needed incl. NUL */
    for (i = 0; i <= len; i++) {
        uint32_t ch = wide ? x86_rd16(C, last + (uint32_t)i * 2) : x86_rd8(C, last + (uint32_t)i);
        if (wide) x86_wr16(C, out + (uint32_t)i * 2, (uint16_t)ch); else x86_wr8(C, out + (uint32_t)i, (uint8_t)ch);
    }
    return 0;
}
FN(x_GetFileTitleW) { return get_file_title(w, a[0], a[1], (int)(a[2] & 0xFFFF), 1); }
FN(x_GetFileTitleA) { return get_file_title(w, a[0], a[1], (int)(a[2] & 0xFFFF), 0); }
#define K(n, f, c) { "kernel32", n, c, f }
#define U(n, f, c) { "user32", n, c, f }
#define G(n, f, c) { "gdi32", n, c, f }
#define ADV(n, f, c) { "advapi32", n, c, f }
#define M(n, f) { "msvcrt", n, -1, f }
#define W_(n, f, c) { "winmm", n, c, f }
const qhle qw_extra[] = {
    M("_chdrive", x_chdrive), { "imagehlp", "MapAndLoad", 5, x_MapAndLoad }, { "imagehlp", "UnMapAndLoad", 1, x_UnMapAndLoad }, K("BeginUpdateResourceA", x_BeginUpdateResource, 2), K("BeginUpdateResourceW", x_BeginUpdateResource, 2),
    K("UpdateResourceA", x_UpdateResource, 6), K("UpdateResourceW", x_UpdateResource, 6), K("EndUpdateResourceA", x_UpdateResource, 2), K("EndUpdateResourceW", x_UpdateResource, 2),
    U("MessageBoxIndirectA", x_MessageBoxIndirectA, 1), U("MessageBoxIndirectW", x_MessageBoxIndirectW, 1), M("_heapmin", x_ok0), G("CreateHatchBrush", x_CreateHatchBrush, 2), G("SetPolyFillMode", x_SetPolyFillMode, 2), U("GetTabbedTextExtentA", x_GetTabbedTextExtentA, 5), U("GetWindowInfo", x_GetWindowInfo, 2), K("SetThreadExecutionState", x_SetThreadExecutionState, 1), M("_getdrive", x_getdrive), U("GetIconInfo", x_GetIconInfo, 2),
    K("GetEnvironmentStringsW", x_GetEnvironmentStringsW, 0), K("FreeEnvironmentStringsW", x_ok1, 1), K("FreeEnvironmentStringsA", x_ok1, 1),
    K("SetHandleCount", x_SetHandleCount, 1), K("GetOEMCP", x_GetOEMCP, 0), K("GetStringTypeA", x_GetStringTypeA, 5),
    K("GetStringTypeW", x_GetStringTypeW, 4), K("LCMapStringA", x_LCMapStringA, 6), K("LCMapStringW", x_LCMapStringW, 6),
    K("CompareStringA", x_CompareStringA, 6), K("CompareStringW", x_CompareStringW, 6), K("IsBadCodePtr", x_ok0, 1), U("IsWindowUnicode", x_ok0, 1), U("SetLayeredWindowAttributes", x_ok1, 4), U("UpdateLayeredWindow", x_ok1, 9), K("GetConsoleCP", x_ok0, 0), K("IsBadWritePtr", x_ok0, 2),
    K("DebugBreak", x_ok0, 0), K("lstrcatA", x_lstrcatA, 2), K("FileTimeToSystemTime", x_FileTimeToSystemTime, 2),
    K("CreateThread", x_CreateThread, 6), K("ExitThread", x_ExitThread, 1),
    ADV("GetUserNameA", x_GetUserNameA, 2), ADV("RegDeleteKeyA", x_ok0, 2), ADV("RegEnumKeyExA", x_RegNotFound, 8),
    U("WinHelpA", x_ok1, 4),   /* SetWindowPlacement: real impl in user.c (restores rect + showCmd) */
    { "comdlg32", "GetOpenFileNameA", 1, x_ok0 }, { "comdlg32", "GetSaveFileNameA", 1, x_ok0 }, { "comdlg32", "CommDlgExtendedError", 0, x_ok0 },
    { "comdlg32", "GetFileTitleW", 3, x_GetFileTitleW }, { "comdlg32", "GetFileTitleA", 3, x_GetFileTitleA },
    { "comdlg32", "PrintDlgW", 1, x_ok0 }, { "comdlg32", "PrintDlgA", 1, x_ok0 },  /* no printer: the dialog is cancelled (FALSE) */
    K("GetEnvironmentStrings", x_GetEnvironmentStrings, 0), K("GetEnvironmentStringsA", x_GetEnvironmentStrings, 0), K("SetStdHandle", x_ok1, 2), K("GetConsoleMode", x_ok0, 2),
    K("SetConsoleMode", x_ok1, 2), K("WriteConsoleA", x_WriteConsoleA, 5), K("ReadConsoleInputA", x_ok0, 4),
    K("DosDateTimeToFileTime", x_DosDateTimeToFileTime, 3), K("FileTimeToDosDateTime", x_FileTimeToDosDateTime, 3),
    K("FileTimeToLocalFileTime", x_FileTimeCopy, 2), K("LocalFileTimeToFileTime", x_FileTimeCopy, 2),
    K("SystemTimeToTzSpecificLocalTime", x_SystemTimeToTzSpecificLocalTime, 3),
    /* setupapi.dll: no device database. Device/driver enumeration reports "none"
       so dxdiag (and other PnP walkers) skip it instead of trapping. */
    { "setupapi", "SetupDiGetClassDevsW", 4, x_fail_m1 }, { "setupapi", "SetupDiGetClassDevsA", 4, x_fail_m1 },
    { "setupapi", "SetupDiEnumDeviceInfo", 3, x_ok0 }, { "setupapi", "SetupDiEnumDeviceInterfaces", 5, x_ok0 },
    { "setupapi", "SetupDiGetDeviceRegistryPropertyW", 7, x_ok0 }, { "setupapi", "SetupDiGetDeviceRegistryPropertyA", 7, x_ok0 },
    { "setupapi", "SetupDiGetDeviceInstanceIdW", 4, x_ok0 }, { "setupapi", "SetupDiGetDeviceInstanceIdA", 4, x_ok0 },
    { "setupapi", "SetupDiBuildDriverInfoList", 3, x_ok0 }, { "setupapi", "SetupDiEnumDriverInfoW", 4, x_ok0 }, { "setupapi", "SetupDiEnumDriverInfoA", 4, x_ok0 },
    { "setupapi", "SetupDiGetDeviceInstallParamsW", 2, x_ok1 }, { "setupapi", "SetupDiSetDeviceInstallParamsW", 2, x_ok1 },
    { "setupapi", "SetupDiSetSelectedDriverW", 2, x_ok0 }, { "setupapi", "SetupDiCallClassInstaller", 3, x_ok0 },
    { "setupapi", "SetupDiDestroyDeviceInfoList", 1, x_ok1 }, { "setupapi", "SetupDiDestroyDriverInfoList", 3, x_ok1 },
    { "setupapi", "SetupOpenFileQueue", 0, x_fail_m1 }, { "setupapi", "SetupCloseFileQueue", 1, x_ok1 }, { "setupapi", "SetupScanFileQueueW", 7, x_ok1 },
    K("DeviceIoControl", x_DeviceIoControl, 8),
    ADV("RegOpenKeyA", x_RegNotFound, 3), ADV("RegCreateKeyA", x_RegCreateKeyA, 3),
    ADV("RegQueryValueExA", x_RegNotFound, 6), ADV("RegSetValueExA", x_ok0, 6),
    W_("joyGetNumDevs", x_ok0, 0), W_("joyGetDevCapsA", x_MidiFail, 3), W_("joyGetPosEx", x_MidiFail, 2),
    W_("midiStreamOpen", x_MidiFail, 6), W_("midiStreamClose", x_ok0, 1), W_("midiStreamOut", x_MidiFail, 3),
    W_("midiStreamPause", x_ok0, 1), W_("midiStreamRestart", x_ok0, 1), W_("midiStreamProperty", x_MidiFail, 3),
    W_("midiOutPrepareHeader", x_MidiFail, 3), W_("midiOutUnprepareHeader", x_ok0, 3), W_("midiOutReset", x_ok0, 1),

    K("ExpandEnvironmentStringsA", x_ExpandEnvironmentStringsA, 3), K("ExpandEnvironmentStringsW", x_ExpandEnvironmentStringsW, 3), K("GetEnvironmentVariableA", x_GetEnvironmentVariableA, 3), K("GetEnvironmentVariableW", x_GetEnvironmentVariableW, 3),
    K("SetEnvironmentVariableA", x_SetEnvironmentVariableA, 2), K("SetEnvironmentVariableW", x_SetEnvironmentVariableW, 2), K("FormatMessageA", x_FormatMessageA, 7), K("FormatMessageW", x_FormatMessageW, 7), K("GetLocaleInfoA", x_GetLocaleInfoA, 4),
    K("GetCPInfo", x_GetCPInfo, 2), K("GetCPInfoExW", x_GetCPInfoExW, 3), K("GetCPInfoExA", x_GetCPInfoExA, 3), K("ConvertDefaultLocale", x_ConvertDefaultLocale, 1), K("EnumResourceLanguagesA", x_EnumResourceLanguagesA, 5), K("EnumResourceLanguagesW", x_EnumResourceLanguagesW, 5), G("GetTextCharsetInfo", x_GetTextCharsetInfo, 3),
    G("GetFontData", x_gdi_error, 5), G("GetOutlineTextMetricsW", x_ok0, 3), G("GetOutlineTextMetricsA", x_ok0, 3), U("EnableScrollBar", x_ok1, 3), U("GetScrollBarInfo", x_ok0, 3),
    { "imm32", "ImmGetCompositionStringW", 4, x_ok0 }, { "imm32", "ImmIsIME", 1, x_ok0 }, { "imm32", "ImmLockIMC", 1, x_ok0 }, { "imm32", "ImmUnlockIMC", 1, x_ok0 },
    { "imm32", "ImmSetCompositionFontW", 2, x_ok0 }, { "imm32", "ImmSetCompositionWindow", 2, x_ok0 }, K("IsDBCSLeadByte", x_ok0, 1), K("GetFileInformationByHandle", x_GetFileInformationByHandle, 2),
    U("MapVirtualKeyExA", x_ok0, 3),
    K("IsDBCSLeadByteEx", x_ok0, 2), K("SetHandleInformation", x_ok1, 3), K("SetPriorityClass", x_ok1, 2),
    K("CreatePipe", x_ok0, 4), K("CreateProcessA", x_ok0, 10),
    M("getenv", x_getenv), M("_putenv", x_putenv), M("_stricmp", x_stricmp), M("_strnicmp", x_strnicmp), M("strstr", x_strstr),
    M("strtok", x_strtok), M("strtol", x_strtol), M("strtoul", x_strtoul), M("_strtoi64", x_strtoi64), M("_strtoui64", x_strtoui64),
    M("memchr", x_memchr), M("strncat", x_strncat), M("isalnum", x_isalnum), M("isxdigit", x_isxdigit), M("_ltoa", x_ltoa),
    M("_ultoa", x_ultoa), M("_strrev", x_strrev), M("strerror", x_strerror), M("_assert", x_assert), M("localeconv", x_localeconv),
    M("setlocale", x_setlocale), M("_fdopen", x_ok0), M("_open_osfhandle", x_fail_m1), M("freopen", x_ok0), M("setbuf", x_ok0),
    M("_isatty", x_ok0), M("_fstat", x_fail_m1), M("_mktemp", x_mktemp), M("system", x_fail_m1), M("raise", x_ok0),
    U("ChangeDisplaySettingsA", x_ok0, 2), U("EnumDisplaySettingsA", x_EnumDisplaySettingsA, 3), U("ClipCursor", x_ok1, 1),
    U("EnumDisplayDevicesW", x_EnumDisplayDevicesW, 4), U("EnumDisplayDevicesA", x_EnumDisplayDevicesA, 4),
    U("EnumDisplaySettingsW", x_EnumDisplaySettingsW, 3), U("CopyImage", x_CopyImage, 5), U("ActivateKeyboardLayout", x_ActivateKeyboardLayout, 2),
    U("GetClassInfoW", x_GetClassInfoW, 3), U("CreateCursor", x_CreateCursor, 7), U("CreateIcon", x_CreateCursor, 7), U("CreateIconIndirect", x_CreateIconFromResourceEx, 1), U("CreateIconFromResourceEx", x_CreateIconFromResourceEx, 7), U("GetClassInfoA", x_GetClassInfoA, 3),
    U("GetCursor", x_GetCursor, 0), U("GetKeyboardLayoutNameA", x_GetKeyboardLayoutNameA, 1), U("LoadKeyboardLayoutA", x_LoadKeyboardLayoutA, 2),
    U("MsgWaitForMultipleObjects", x_MsgWaitForMultipleObjects, 5), U("ScrollWindowEx", x_ok0, 8),
    U("ToUnicode", x_ToUnicode, 6), U("WindowFromPoint", x_WindowFromPoint, 2), U("GetLastActivePopup", x_GetLastActivePopup, 1),
    G("CreateDIBSection", x_CreateDIBSection, 6), G("GetDIBits", x_GetDIBits, 7), G("GetDeviceGammaRamp", x_ok0, 2),
    G("SetDeviceGammaRamp", x_ok0, 2), G("GetSystemPaletteEntries", qw_gdi_GetSystemPaletteEntries, 4), G("GetSystemPaletteUse", x_ok1, 1),
    G("SetSystemPaletteUse", x_ok1, 2), G("SetDIBColorTable", x_SetDIBColorTable, 4), G("SetPaletteEntries", qw_gdi_SetPaletteEntries, 4),
    G("UnrealizeObject", x_ok1, 1),
    W_("timeGetTime", x_timeGetTime, 0), W_("timeBeginPeriod", x_ok0, 1), W_("timeEndPeriod", x_ok0, 1), W_("timeSetEvent", x_timeSetEvent, 5),
    /* Video for Windows: no codecs and no MCI video window, so programs skip their films (Age of Empires). */
    { "msvfw32", "ICInfo", 3, x_ok0 }, { "msvfw32", "MCIWndCreateA", 4, x_ok0 }, { "msvfw32", "MCIWndCreate", 4, x_ok0 },
    /* WinINet: QRX has no web stack for programs; they see a machine that is offline (Kudos checks for news). */
    { "wininet", "InternetOpenA", 5, x_ok0 }, { "wininet", "InternetOpenW", 5, x_ok0 }, { "wininet", "InternetOpenUrlA", 6, x_ok0 },
    { "wininet", "InternetOpenUrlW", 6, x_ok0 }, { "wininet", "InternetConnectA", 8, x_ok0 }, { "wininet", "InternetConnectW", 8, x_ok0 },
    { "wininet", "InternetReadFile", 4, x_ok0 }, { "wininet", "InternetCloseHandle", 1, x_ok1 }, { "wininet", "InternetGetConnectedState", 2, x_ok0 },
    { "wininet", "InternetCheckConnectionA", 3, x_ok0 }, { "wininet", "InternetAttemptConnect", 1, x_ok1 },
    { "wininet", "HttpOpenRequestA", 8, x_ok0 }, { "wininet", "HttpSendRequestA", 5, x_ok0 }, { "wininet", "HttpQueryInfoA", 5, x_ok0 },
    W_("timeKillEvent", x_ok0, 1), W_("midiOutGetNumDevs", x_ok0, 0), W_("midiInGetNumDevs", x_ok0, 0), W_("midiInGetDevCapsA", x_mm_nodriver, 3), W_("midiInOpen", x_mm_nodriver, 5), W_("midiInClose", x_mm_nodriver, 1), W_("midiInStart", x_mm_nodriver, 1), W_("midiInStop", x_mm_nodriver, 1), W_("midiInReset", x_mm_nodriver, 1), W_("midiInPrepareHeader", x_mm_nodriver, 3), W_("midiInUnprepareHeader", x_mm_nodriver, 3), W_("midiInAddBuffer", x_mm_nodriver, 3), W_("midiInGetErrorTextA", x_mm_nodriver, 3), W_("midiOutGetDevCapsA", x_fail_m1, 3), W_("midiOutSetVolume", x_ok0, 2),
    { NULL, NULL, 0, NULL }
};
