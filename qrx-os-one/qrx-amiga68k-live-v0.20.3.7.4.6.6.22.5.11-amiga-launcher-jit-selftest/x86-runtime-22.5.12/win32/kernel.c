/* QRX OS One 22.5.12 - qrx-win32: kernel32, msvcrt, advapi32 and small DLLs. */
#define _DEFAULT_SOURCE
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../qmath/qmath.h"    /* msvcrt math -> qm_* (deterministic, host libm not trusted) */
#include "../qmath/qfloat.h"
#include <time.h>
#include <ctype.h>
#include <sys/time.h>
#include "qrxwin.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define WR16(x, v) x86_wr16(C, (x), (uint16_t)(v))
#define UNUSED (void)w; (void)a

static const char *known_dlls[] = { "lz32", "dsetup", "advpack", "kernel32", "user32", "gdi32", "advapi32", "msvcrt", "comctl32", "shell32", "winmm", "ntdll", "ddraw", "dsound", "dinput", "opengl32", "glide2x", "glide3x", "d3d8", "d3d9", "vulkan-1", "dplayx", "dplay", "ole32", "imm32", "version", "msacm32", "dinput8", "wsock32", "ws2_32", "oleaut32", "comdlg32", "winspool", "setupapi", "rpcrt4", "msvfw32", "shlwapi", "shfolder", "wininet", "advapi32_vista", "kernel32_vista", "dbghelp", "urlmon", "apphelp", "riched20", "riched32", "richedit", NULL };
#define QW_NKNOWN ((uint32_t)(sizeof(known_dlls) / sizeof(known_dlls[0]) - 1))   /* the list without its NULL; a fixed 27 cut off wsock32 and ws2_32 */
/* RichEdit 1.0 (riched32) from ReactOS where QRX_REACTOS_DIR has it: Delphi's TRichEdit adds each
   line with EM_REPLACESEL and checks the selection after it with EM_EXGETSEL, which the built-in
   Edit-based RichEdit does not keep. ReactOS's riched32 runs on its riched20, so once a program
   has asked for riched32, riched20 comes from ReactOS as well. A program that asks only for
   riched20 (WordPad) keeps the built-in one, as does any program without the ReactOS DLLs. */
static int g_native_riched;   /* 0 not asked yet, 1 from ReactOS, -1 built in */
static int riched_native(const char *n)
{
    if (strncmp(n, "riched32", 8) && strncmp(n, "riched20", 8)) return 0;
    if (!g_native_riched && !strncmp(n, "riched32", 8)) {
        const char *ros = getenv("QRX_REACTOS_DIR");
        char p[1100];
        FILE *f = NULL;
#ifdef __AROS__
        if (!ros) ros = "SYS:WINDOWS/ReactOS";
#endif
        if (ros && *ros) { snprintf(p, sizeof(p), "%s/riched32.dll", ros); f = fopen(p, "rb"); }
        if (f) fclose(f);
        g_native_riched = f ? 1 : -1;
    }
    return g_native_riched > 0;
}
/* one of the DLLs qrx-win32 provides itself (name with or without ".dll", any case) */
int qw_known_dll(const char *dll)
{
    char n[64];
    size_t k;
    uint32_t i;
    for (k = 0; dll[k] && dll[k] != '.' && k < 63; k++) n[k] = (char)tolower((unsigned char)dll[k]);
    n[k] = 0;
    if (riched_native(n)) return 0;
    for (i = 0; i < QW_NKNOWN; i++) if (!strcmp(n, known_dlls[i])) return 1;
    return 0;
}
#define QW_MODBASE 0x7E000000u

static double argd(qwin *w, uint32_t addr) { uint64_t u = (uint64_t)RD32(addr) | ((uint64_t)RD32(addr + 4) << 32); double d; memcpy(&d, &u, 8); return d; }
static double dbl(uint32_t *a, int i) { uint64_t u = (uint64_t)a[i] | ((uint64_t)a[i + 1] << 32); double d; memcpy(&d, &u, 8); return d; }
static uint32_t retd(qwin *w, double v) { x86_fpu_push(C, v); return 0; }

static uint64_t host_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
}

/* ====================================================================== printf / scanf */
typedef struct { wchar16 *b; int n, max; } wbuf;
static void put(wbuf *o, wchar16 ch) { if (o->n < o->max - 1) o->b[o->n] = ch; o->n++; }
static void puts8(wbuf *o, const char *s) { while (*s) put(o, (uint8_t)*s++); }

/* fmt: wide or narrow string in guest memory; ap: guest address of first vararg */
static int qfmt(qwin *w, wbuf *o, uint32_t fmt, int fwide, uint32_t ap)
{
    uint32_t f = fmt;
#define FCH() (fwide ? x86_rd16(C, f) : x86_rd8(C, f))
#define FADV() (f += fwide ? 2u : 1u)
    for (;;) {
        uint32_t ch = FCH();
        char spec[32], tmp[512];
        int sl = 0, width = -1, prec = -1, lng = 0, hflag = 0, wflag = 0, left = 0;
        if (!ch) break;
        FADV();
        if (ch != '%') { put(o, (wchar16)ch); continue; }
        spec[sl++] = '%';
        for (;;) {
            ch = FCH();
            if (ch == '-' || ch == '+' || ch == ' ' || ch == '#' || ch == '0') { if (ch == '-') left = 1; spec[sl++] = (char)ch; FADV(); continue; }
            break;
        }
        if (ch == '*') { width = (int32_t)RD32(ap); ap += 4; FADV(); if (width < 0) { left = 1; width = -width; spec[sl++] = '-'; } }
        else while (ch >= '0' && ch <= '9') { width = (width < 0 ? 0 : width * 10) + (int)(ch - '0'); FADV(); ch = FCH(); }
        ch = FCH();
        if (ch == '.') {
            FADV(); ch = FCH(); prec = 0;
            if (ch == '*') { prec = (int32_t)RD32(ap); ap += 4; FADV(); }
            else while (ch >= '0' && ch <= '9') { prec = prec * 10 + (int)(ch - '0'); FADV(); ch = FCH(); }
        }
        for (;;) {
            ch = FCH();
            if (ch == 'l') { lng++; FADV(); continue; }
            if (ch == 'h') { hflag++; FADV(); continue; }
            if (ch == 'w') { wflag = 1; FADV(); continue; }
            if (ch == 'L' || ch == 'z' || ch == 'j' || ch == 't') { if (ch == 'j') lng = 2; FADV(); continue; }
            if (ch == 'I') {
                FADV();
                if (FCH() == '6' && x86_rd8(C, f + (fwide ? 2 : 1)) == '4') { FADV(); FADV(); lng = 2; }
                else if (FCH() == '3' && x86_rd8(C, f + (fwide ? 2 : 1)) == '2') { FADV(); FADV(); }
                continue;
            }
            break;
        }
        ch = FCH();
        if (!ch) break;
        FADV();
        if (width >= 0) sl += snprintf(spec + sl, sizeof(spec) - (size_t)sl, "%d", width);
        if (prec >= 0) sl += snprintf(spec + sl, sizeof(spec) - (size_t)sl, ".%d", prec);
        switch (ch) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
            long long v;
            if (lng >= 2) { v = (long long)((uint64_t)RD32(ap) | ((uint64_t)RD32(ap + 4) << 32)); ap += 8; }
            else {
                uint32_t u = RD32(ap); ap += 4;
                if (hflag) u &= 0xFFFF;
                v = (ch == 'd' || ch == 'i') ? (long long)(hflag ? (int16_t)u : (int32_t)u) : (long long)u;
            }
            snprintf(spec + sl, sizeof(spec) - (size_t)sl, "ll%c", (int)ch);
            if (ch == 'd' || ch == 'i') snprintf(tmp, sizeof(tmp), spec, v);
            else snprintf(tmp, sizeof(tmp), spec, (unsigned long long)v);
            puts8(o, tmp);
            break; }
        case 'p': snprintf(tmp, sizeof(tmp), "%08X", RD32(ap)); ap += 4; puts8(o, tmp); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            double d = argd(w, ap);
            int fl = 0, k;
            ap += 8;
            for (k = 1; k < sl && (spec[k] < '1' || spec[k] > '9') && spec[k] != '.'; k++) {
                if (spec[k] == '-') fl |= QF_LEFT; else if (spec[k] == '+') fl |= QF_PLUS; else if (spec[k] == ' ') fl |= QF_SPACE;
                else if (spec[k] == '#') fl |= QF_ALT; else if (spec[k] == '0') fl |= QF_ZERO;
            }
            /* exact digits independent of the host C library (AROS printf is not exact) */
            qf_format(tmp, sizeof(tmp), d, (int)ch, prec, fl, width < 0 ? 0 : width);
            puts8(o, tmp);
            break; }
        case 'a': case 'A': {
            double d = argd(w, ap); ap += 8;
            spec[sl++] = (char)ch; spec[sl] = 0;
            snprintf(tmp, sizeof(tmp), spec, d);
            puts8(o, tmp);
            break; }
        case 'c': case 'C': {
            uint32_t v = RD32(ap); ap += 4;
            int pad = width > 1 ? width - 1 : 0;
            if (!left) while (pad-- > 0) put(o, ' ');
            put(o, (wchar16)(((ch == 'c') == !fwide && !wflag && !lng) ? (v & 0xFF) : (v & 0xFFFF)));
            if (left) while (pad-- > 0) put(o, ' ');
            break; }
        case 's': case 'S': {
            uint32_t p = RD32(ap), i;
            int wide = (ch == 's') ? (fwide ? !hflag : (lng || wflag)) : !fwide;
            int len = 0, pad;
            ap += 4;
            if (!p) { static const char nul[] = "(null)"; for (i = 0; nul[i] && (prec < 0 || (int)i < prec); i++) put(o, (wchar16)nul[i]); break; }
            while ((prec < 0 || len < prec) && (wide ? x86_rd16(C, p + (uint32_t)len * 2) : x86_rd8(C, p + (uint32_t)len))) len++;
            pad = width > len ? width - len : 0;
            if (!left) while (pad-- > 0) put(o, ' ');
            for (i = 0; (int)i < len; i++) put(o, wide ? x86_rd16(C, p + i * 2) : x86_rd8(C, p + i));
            if (left) while (pad-- > 0) put(o, ' ');
            break; }
        case 'n': WR32(RD32(ap), (uint32_t)o->n); ap += 4; break;
        case '%': put(o, '%'); break;
        default: put(o, '%'); put(o, (wchar16)ch); break;
        }
    }
    if (o->max > 0) o->b[o->n < o->max ? o->n : o->max - 1] = 0;
    return o->n;
#undef FCH
#undef FADV
}

static int qscan(qwin *w, uint32_t in, int iwide, uint32_t fmt, int fwide, uint32_t ap)
{
    uint32_t s = in, f = fmt;
    int count = 0;
#define SCH() (iwide ? x86_rd16(C, s) : x86_rd8(C, s))
#define SADV() (s += iwide ? 2u : 1u)
#define FCH() (fwide ? x86_rd16(C, f) : x86_rd8(C, f))
#define FADV() (f += fwide ? 2u : 1u)
    for (;;) {
        uint32_t ch = FCH();
        int lng = 0, hflag = 0, width = 0, skip = 0;
        char tmp[128];
        int n = 0;
        if (!ch) break;
        FADV();
        if (ch == ' ' || ch == '\t' || ch == '\n') { while (SCH() == ' ' || SCH() == '\t' || SCH() == '\n') SADV(); continue; }
        if (ch != '%') { if (SCH() != ch) break; SADV(); continue; }
        if (FCH() == '*') { skip = 1; FADV(); }
        while (FCH() >= '0' && FCH() <= '9') { width = width * 10 + (int)(FCH() - '0'); FADV(); }
        for (;;) {
            ch = FCH();
            if (ch == 'l') { lng++; FADV(); continue; }
            if (ch == 'h') { hflag = 1; FADV(); continue; }
            if (ch == 'L') { lng = 2; FADV(); continue; }
            if (ch == 'I') { FADV(); if (FCH() == '6') { FADV(); FADV(); lng = 2; } continue; }
            break;
        }
        ch = FCH(); FADV();
        if (ch != 'c') while (SCH() == ' ' || SCH() == '\t' || SCH() == '\n') SADV();
        if (!width) width = 127;
        if (ch == 'd' || ch == 'i' || ch == 'u' || ch == 'x' || ch == 'X' || ch == 'o') {
            unsigned long long v;
            int base = (ch == 'x' || ch == 'X') ? 16 : ch == 'o' ? 8 : ch == 'i' ? 0 : 10;
            char *e;
            while (n < width && n < 120) {
                uint32_t k = SCH();
                if (!(isxdigit((int)(k & 0x7F)) || k == '-' || k == '+' || ((k == 'x' || k == 'X') && n == 1)) || k > 127) break;
                if (base == 10 && isalpha((int)k)) break;
                tmp[n++] = (char)k; SADV();
            }
            tmp[n] = 0;
            if (!n) break;
            v = (ch == 'd' || ch == 'i') ? (unsigned long long)strtoll(tmp, &e, base) : strtoull(tmp, &e, base);
            if (!skip) {
                uint32_t p = RD32(ap); ap += 4;
                if (lng >= 2) { WR32(p, (uint32_t)v); WR32(p + 4, (uint32_t)(v >> 32)); }
                else if (hflag) x86_wr16(C, p, (uint16_t)v);
                else WR32(p, (uint32_t)v);
                count++;
            }
        } else if (ch == 'f' || ch == 'e' || ch == 'g' || ch == 'E' || ch == 'G') {
            double d;
            while (n < width && n < 120) {
                uint32_t k = SCH();
                if (!(isdigit((int)(k & 0x7F)) || k == '-' || k == '+' || k == '.' || k == 'e' || k == 'E') || k > 127) break;
                tmp[n++] = (char)k; SADV();
            }
            tmp[n] = 0;
            if (!n) break;
            d = qf_strtod(tmp, NULL);
            if (!skip) {
                uint32_t p = RD32(ap); ap += 4;
                if (lng) { uint64_t u; memcpy(&u, &d, 8); WR32(p, (uint32_t)u); WR32(p + 4, (uint32_t)(u >> 32)); }
                else { float fl = (float)d; uint32_t u; memcpy(&u, &fl, 4); WR32(p, u); }
                count++;
            }
        } else if (ch == 's') {
            uint32_t p = skip ? 0 : RD32(ap);
            int wide = fwide ? !hflag : lng;
            if (!skip) ap += 4;
            while (n < width && SCH() && SCH() != ' ' && SCH() != '\t' && SCH() != '\n') {
                if (p) { if (wide) x86_wr16(C, p + (uint32_t)n * 2, (uint16_t)SCH()); else x86_wr8(C, p + (uint32_t)n, (uint8_t)SCH()); }
                n++; SADV();
            }
            if (p) { if (wide) x86_wr16(C, p + (uint32_t)n * 2, 0); else x86_wr8(C, p + (uint32_t)n, 0); }
            if (!n) break;
            if (!skip) count++;
        } else if (ch == 'c') {
            if (!SCH()) break;
            if (!skip) { uint32_t p = RD32(ap); ap += 4; if (fwide && !hflag) x86_wr16(C, p, (uint16_t)SCH()); else x86_wr8(C, p, (uint8_t)SCH()); count++; }
            SADV();
        } else break;
    }
    return count ? count : (SCH() ? 0 : -1);
#undef SCH
#undef SADV
#undef FCH
#undef FADV
}

/* write a wide result into guest buffer (wide or narrow) */
static int out_str(qwin *w, uint32_t dst, int max, const wchar16 *s, int n, int wide)
{
    int i;
    if (!dst || max <= 0) return n;
    for (i = 0; i < n && i < max; i++) { if (wide) x86_wr16(C, dst + (uint32_t)i * 2, s[i]); else x86_wr8(C, dst + (uint32_t)i, (uint8_t)s[i]); }
    if (i < max) { if (wide) x86_wr16(C, dst + (uint32_t)i * 2, 0); else x86_wr8(C, dst + (uint32_t)i, 0); }
    return n;
}

static wchar16 g_fbuf[16384];
static int fmt_to(qwin *w, uint32_t dst, int max, int dwide, uint32_t fmt, int fwide, uint32_t ap, int trunc_neg)
{
    wbuf o; int n;
    o.b = g_fbuf; o.n = 0; o.max = 16384;
    n = qfmt(w, &o, fmt, fwide, ap);
    if (n > 16383) n = 16383;
    if (max < 0) { out_str(w, dst, n + 1, g_fbuf, n, dwide); return n; }
    if (n >= max && trunc_neg) { out_str(w, dst, max, g_fbuf, max, dwide); return -1; }
    out_str(w, dst, max, g_fbuf, n < max ? n : max - 1, dwide);
    return n;
}

/* ====================================================================== msvcrt */
static uint32_t g_iob, g_wcmdln, g_acmdln, g_winitenv, g_initenv, g_fmode, g_commode, g_errno, g_argc, g_wargv, g_argv;

/* Windows starts a program with its full path as argv[0]; programs strip the name at the last
 * backslash to find their folder ("3dmark.exe" alone would give "3dmark.exe\\3dmark.ras"). */
static void fix_argv0(qwin *w)
{
    static int done;
    char full[300], rest[1100];
    wchar16 *s = w->cmdline;
    int i, e, L;
    if (done) return;
    done = 1;
    if (s[0] != '"') return;
    for (e = 1; s[e] && s[e] != '"'; e++) if (s[e] == '\\' || s[e] == ':' || s[e] == '/') return;
    if (s[e] != '"') return;
    qw_fs_cwd_win(w, full, sizeof(full));          /* settles exe_win */
    if (w->exe_win[0]) snprintf(full, sizeof(full), "%s", w->exe_win);
    else {
        const char *b = strrchr(w->exe_path, '/');
        snprintf(full, sizeof(full), "C:\\%s", b ? b + 1 : w->exe_path);
    }
    for (i = e + 1, L = 0; s[i] && L < (int)sizeof(rest) - 1; i++) rest[L++] = (char)s[i];
    rest[L] = 0;
    {   char cl[1500];
        snprintf(cl, sizeof(cl), "\"%s\"%s", full, rest);
        a2w(w->cmdline, cl, 512);
    }
}

uint32_t qw_data_import(qwin *w, const char *dll, const char *name)
{
    (void)dll;
    if (!strcmp(name, "_iob")) { if (!g_iob) g_iob = qw_data(w, 32 * 20); return g_iob; }
    if (!strcmp(name, "_wcmdln") || !strcmp(name, "_acmdln")) fix_argv0(w);
    if (!strcmp(name, "_wcmdln")) {
        if (!g_wcmdln) { uint32_t s = qw_data(w, 1024); qw_wr_wstr(w, s, w->cmdline, 512); g_wcmdln = qw_data(w, 4); WR32(g_wcmdln, s); }
        return g_wcmdln;
    }
    if (!strcmp(name, "_acmdln")) {
        if (!g_acmdln) { uint32_t s = qw_data(w, 512), i; for (i = 0; w->cmdline[i] && i < 511; i++) x86_wr8(C, s + i, (uint8_t)w->cmdline[i]); g_acmdln = qw_data(w, 4); WR32(g_acmdln, s); }
        return g_acmdln;
    }
    if (!strcmp(name, "__winitenv")) { if (!g_winitenv) { uint32_t arr = qw_data(w, 8); g_winitenv = qw_data(w, 4); WR32(g_winitenv, arr); } return g_winitenv; }
    if (!strcmp(name, "__initenv") || !strcmp(name, "_environ")) { if (!g_initenv) { uint32_t arr = qw_data(w, 8); g_initenv = qw_data(w, 4); WR32(g_initenv, arr); } return g_initenv; }
    if (!strcmp(name, "__lc_codepage")) { static uint32_t g_codepage; if (!g_codepage) { g_codepage = qw_data(w, 4); WR32(g_codepage, 1252); } return g_codepage; }
    if (!strcmp(name, "__mb_cur_max")) { static uint32_t g_mbmax; if (!g_mbmax) { g_mbmax = qw_data(w, 4); WR32(g_mbmax, 1); } return g_mbmax; }
    if (!strcmp(name, "_pctype") || !strcmp(name, "_pwctype")) {
        /* MS ctype table (C locale): pointer to short[256], index -1 (EOF) in front */
        static uint32_t g_pct, g_tab;
        if (!g_pct) { int c; g_tab = qw_data(w, 2 * 257);
            for (c = 0; c < 256; c++) { int f = 0;
                if (c < 128) { if (isupper(c)) f |= 1; if (islower(c)) f |= 2; if (isdigit(c)) f |= 4; if (isspace(c)) f |= 8;
                    if (ispunct(c)) f |= 0x10; if (iscntrl(c)) f |= 0x20; if (c == ' ') f |= 0x40; if (isxdigit(c)) f |= 0x80; if (isalpha(c)) f |= 0x100; }
                x86_wr8(C, g_tab + 2 + 2 * c, (uint8_t)f); x86_wr8(C, g_tab + 3 + 2 * c, (uint8_t)(f >> 8)); }
            g_pct = qw_data(w, 4); WR32(g_pct, g_tab + 2); }
        return g_pct;
    }
    if (!strcmp(name, "_adjust_fdiv")) { static uint32_t g_adj; if (!g_adj) g_adj = qw_data(w, 4); return g_adj; }   /* 0: no Pentium FDIV fix */
    if (!strcmp(name, "_mbctype")) { static uint32_t g_mbt; if (!g_mbt) g_mbt = qw_data(w, 260); return g_mbt; }
    if (!strcmp(name, "_fmode")) { if (!g_fmode) g_fmode = qw_data(w, 4); return g_fmode; }
    if (!strcmp(name, "_commode")) { if (!g_commode) g_commode = qw_data(w, 4); return g_commode; }
    return 0;
}

static void build_args(qwin *w)
{
    /* split the wide command line into argv (wide + narrow) */
    wchar16 *s;
    fix_argv0(w);
    s = w->cmdline;
    uint32_t wv, av, i = 0, n = 0;
    uint32_t parts[32][2];
    int k = 0;
    if (g_wargv) return;
    while (s[k] && n < 31) {
        int st, q = 0;
        while (s[k] == ' ') k++;
        if (!s[k]) break;
        st = k;
        while (s[k] && (q || s[k] != ' ')) { if (s[k] == '"') q = !q; k++; }
        parts[n][0] = (uint32_t)st; parts[n][1] = (uint32_t)(k - st); n++;
    }
    wv = qw_data(w, (n + 1) * 4); av = qw_data(w, (n + 1) * 4);
    for (i = 0; i < n; i++) {
        uint32_t L = parts[i][1], j, ws, as, o = 0;
        ws = qw_data(w, (L + 1) * 2); as = qw_data(w, L + 1);
        for (j = 0; j < L; j++) { wchar16 ch = s[parts[i][0] + j]; if (ch == '"') continue; x86_wr16(C, ws + o * 2, ch); x86_wr8(C, as + o, (uint8_t)ch); o++; }
        WR32(wv + i * 4, ws); WR32(av + i * 4, as);
    }
    g_argc = n; g_wargv = wv; g_argv = av;
}

FN(m___wgetmainargs) { build_args(w); WR32(a[0], g_argc); WR32(a[1], g_wargv); qw_data_import(w, 0, "__winitenv"); WR32(a[2], RD32(g_winitenv)); return 0; }
FN(m___getmainargs) { build_args(w); WR32(a[0], g_argc); WR32(a[1], g_argv); qw_data_import(w, 0, "__initenv"); WR32(a[2], RD32(g_initenv)); return 0; }
FN(m_nop) { UNUSED; return 0; }
/* _clearfp, _statusfp: no floating-point exception flags are kept, so none are set */
FN(m_zero_fp) { UNUSED; return 0; }
FN(m_initterm) {
    uint32_t p;
    for (p = a[0]; p < a[1]; p += 4) { uint32_t fn = RD32(p); if (fn) qw_call(w, fn, 0, 0, 0, 0, 0); if (w->exiting || C->fault) break; }
    return 0;
}
FN(m_initterm_e) {
    uint32_t p;
    for (p = a[0]; p < a[1]; p += 4) { uint32_t fn = RD32(p); if (fn) { uint32_t r = qw_call(w, fn, 0, 0, 0, 0, 0); if (r) return r; } if (w->exiting || C->fault) break; }
    return 0;
}
FN(m_onexit) { if (w->nonexit < 64) w->onexit[w->nonexit++] = a[0]; return a[0]; }
/* atexit reports success as 0, unlike _onexit, which returns the function. */
FN(m_atexit) { if (w->nonexit < 64) w->onexit[w->nonexit++] = a[0]; return 0; }
FN(m_dllonexit) { return m_onexit(w, a); }
FN(m_exit) {
    if (w->verbose) qw_log(w, "exit(%u) / ExitProcess, called from %08x", a[0], x86_rd32(&w->cpu, w->cpu.r[X86_ESP]));
    while (w->nonexit > 0) { uint32_t fn = w->onexit[--w->nonexit]; qw_call(w, fn, 0, 0, 0, 0, 0); }
    w->exit_code = a[0]; w->exiting = 1; return 0;
}
FN(m__exit) { w->exit_code = a[0]; w->exiting = 1; return 0; }
FN(m_abort) { qw_log(w, "abort() called by the program"); w->exit_code = 3; w->exiting = 1; return 0; }
FN(m_amsg_exit) { qw_log(w, "_amsg_exit(%u)", a[0]); w->exit_code = 255; w->exiting = 1; return 0; }
FN(m_malloc) { return qw_alloc(w, a[0]); }
FN(m_calloc) { return qw_alloc(w, a[0] * a[1]); }
FN(m_free) { qw_free(w, a[0]); return 0; }
FN(m_realloc) {
    uint32_t n, old;
    if (!a[0]) return qw_alloc(w, a[1]);
    if (!a[1]) { qw_free(w, a[0]); return 0; }
    old = qw_size(w, a[0]);
    if (old >= a[1]) return a[0];
    n = qw_alloc(w, a[1]);
    if (n) { uint32_t i; for (i = 0; i < old; i++) x86_wr8(C, n + i, x86_rd8(C, a[0] + i)); qw_free(w, a[0]); }
    return n;
}
FN(m_msize) { return qw_size(w, a[0]); }
FN(m_memcpy) { uint32_t i; for (i = 0; i < a[2]; i++) x86_wr8(C, a[0] + i, x86_rd8(C, a[1] + i)); return a[0]; }
FN(m_memmove) {
    uint32_t i;
    if (a[0] < a[1]) for (i = 0; i < a[2]; i++) x86_wr8(C, a[0] + i, x86_rd8(C, a[1] + i));
    else for (i = a[2]; i-- > 0;) x86_wr8(C, a[0] + i, x86_rd8(C, a[1] + i));
    return a[0];
}
FN(m_memset) { uint32_t i; for (i = 0; i < a[2]; i++) x86_wr8(C, a[0] + i, (uint8_t)a[1]); return a[0]; }
FN(m_memcmp) { uint32_t i; for (i = 0; i < a[2]; i++) { int d = (int)x86_rd8(C, a[0] + i) - (int)x86_rd8(C, a[1] + i); if (d) return (uint32_t)d; } return 0; }
FN(m_strlen) { uint32_t n = 0; while (x86_rd8(C, a[0] + n)) n++; return n; }
FN(m_wcslen) { uint32_t n = 0; while (x86_rd16(C, a[0] + n * 2)) n++; return n; }
FN(m_strcmp) { uint32_t i; for (i = 0;; i++) { int x = x86_rd8(C, a[0] + i), y = x86_rd8(C, a[1] + i); if (x != y) return (uint32_t)(x - y); if (!x) return 0; } }
FN(m_strncmp) { uint32_t i; for (i = 0; i < a[2]; i++) { int x = x86_rd8(C, a[0] + i), y = x86_rd8(C, a[1] + i); if (x != y) return (uint32_t)(x - y); if (!x) return 0; } return 0; }
FN(m_wcscmp) { uint32_t i; for (i = 0;; i++) { int x = x86_rd16(C, a[0] + i * 2), y = x86_rd16(C, a[1] + i * 2); if (x != y) return (uint32_t)(x - y); if (!x) return 0; } }
FN(m_wcsicmp) { uint32_t i; for (i = 0;; i++) { int x = x86_rd16(C, a[0] + i * 2), y = x86_rd16(C, a[1] + i * 2); if (x >= 65 && x <= 90) x += 32; if (y >= 65 && y <= 90) y += 32; if (x != y) return (uint32_t)(x - y); if (!x) return 0; } }
FN(m_wcsncmp) { uint32_t i; for (i = 0; i < a[2]; i++) { int x = x86_rd16(C, a[0] + i * 2), y = x86_rd16(C, a[1] + i * 2); if (x != y) return (uint32_t)(x - y); if (!x) return 0; } return 0; }
FN(m_strcpy) { uint32_t i = 0; uint8_t ch; do { ch = x86_rd8(C, a[1] + i); x86_wr8(C, a[0] + i, ch); i++; } while (ch); return a[0]; }
/* wcstombs(dst, src, n) and mbstowcs(dst, src, n) in the "C" locale: one byte per character,
 * '?' for what Latin-1 lacks; a NULL dst asks for the length (FMOD 3 binds both in its DllMain
 * and fails to load without them). */
FN(m_wcstombs) {
    uint32_t i;
    for (i = 0; !a[0] || i < a[2]; i++) {
        uint16_t ch = x86_rd16(C, a[1] + i * 2);
        if (a[0]) x86_wr8(C, a[0] + i, (uint8_t)(ch < 256 ? ch : '?'));
        if (!ch) return i;
    }
    return i;
}
FN(m_mbstowcs) {
    uint32_t i;
    for (i = 0; !a[0] || i < a[2]; i++) {
        uint8_t ch = x86_rd8(C, a[1] + i);
        if (a[0]) x86_wr16(C, a[0] + i * 2, ch);
        if (!ch) return i;
    }
    return i;
}
FN(m_wcscpy) { uint32_t i = 0; uint16_t ch; do { ch = x86_rd16(C, a[1] + i * 2); x86_wr16(C, a[0] + i * 2, ch); i++; } while (ch); return a[0]; }
FN(m_strncpy) { uint32_t i; int end = 0; for (i = 0; i < a[2]; i++) { uint8_t ch = end ? 0 : x86_rd8(C, a[1] + i); if (!ch) end = 1; x86_wr8(C, a[0] + i, ch); } return a[0]; }
FN(m_wcsncpy) { uint32_t i; int end = 0; for (i = 0; i < a[2]; i++) { uint16_t ch = end ? 0 : x86_rd16(C, a[1] + i * 2); if (!ch) end = 1; x86_wr16(C, a[0] + i * 2, ch); } return a[0]; }
FN(m_strcat) { uint32_t n = m_strlen(w, a); uint32_t b[2]; b[0] = a[0] + n; b[1] = a[1]; m_strcpy(w, b); return a[0]; }
/* _wchdir/_wmkdir: the CRT forms of SetCurrentDirectoryW/CreateDirectoryW (0 = ok, -1 = error) */
static uint32_t m_kw(qwin *w, const char *name, uint32_t *a) { const qhle *e = qw_find_hle("kernel32", name); uint32_t b[8] = { a[0], 0 }; return e && e->fn(w, b) ? 0 : 0xFFFFFFFFu; }
FN(m_wchdir) { return m_kw(w, "SetCurrentDirectoryW", a); }
FN(m_wmkdir) { return m_kw(w, "CreateDirectoryW", a); }
FN(m_wcsncat) { uint32_t n = m_wcslen(w, a), i; for (i = 0; i < a[2]; i++) { uint16_t ch = x86_rd16(C, a[1] + i * 2); if (!ch) break; x86_wr16(C, a[0] + (n + i) * 2, ch); } x86_wr16(C, a[0] + (n + i) * 2, 0); return a[0]; }
FN(m_wcscat) { uint32_t n = m_wcslen(w, a); uint32_t b[2]; b[0] = a[0] + n * 2; b[1] = a[1]; m_wcscpy(w, b); return a[0]; }
FN(m_strchr) { uint32_t i; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (ch == (uint8_t)a[1]) return a[0] + i; if (!ch) return 0; } }
FN(m_strrchr) { uint32_t i, r = 0; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (ch == (uint8_t)a[1]) r = a[0] + i; if (!ch) return r; } }
FN(m_wcschr) { uint32_t i; for (i = 0;; i++) { uint16_t ch = x86_rd16(C, a[0] + i * 2); if (ch == (uint16_t)a[1]) return a[0] + i * 2; if (!ch) return 0; } }
FN(m_wcsrchr) { uint32_t i, r = 0; for (i = 0;; i++) { uint16_t ch = x86_rd16(C, a[0] + i * 2); if (ch == (uint16_t)a[1]) r = a[0] + i * 2; if (!ch) return r; } }
/* set_terminate / set_unexpected: the old handler (none); ours never calls them */
FN(m_set_terminate) { static uint32_t h; uint32_t o = h; (void)w; h = a[0]; return o; }
FN(m_set_unexpected) { static uint32_t h; uint32_t o = h; (void)w; h = a[0]; return o; }
/* _setmbcp / _getmbcp: the ANSI code page (1252) stays, single-byte */
FN(m_setmbcp) { (void)w; (void)a; return 0; }
FN(m_getmbcp) { (void)w; (void)a; return 0; }
FN(m_strpbrk) { uint32_t i, j; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (!ch) return 0; for (j = 0;; j++) { uint8_t r = x86_rd8(C, a[1] + j); if (!r) break; if (r == ch) return a[0] + i; } } }
FN(m_strcspn) { uint32_t i, j; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (!ch) return i; for (j = 0;; j++) { uint8_t r = x86_rd8(C, a[1] + j); if (!r) break; if (r == ch) return i; } } }
FN(m_strdup) { uint32_t n = m_strlen(w, a) + 1, d = qw_alloc(w, n), i; for (i = 0; i < n; i++) x86_wr8(C, d + i, x86_rd8(C, a[0] + i)); return d; }
FN(m_wcsdup) { uint32_t n = m_wcslen(w, a) + 1, d = qw_alloc(w, n * 2), i; for (i = 0; i < n; i++) x86_wr16(C, d + i * 2, x86_rd16(C, a[0] + i * 2)); return d; }
FN(m_strupr) { uint32_t i; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (!ch) break; x86_wr8(C, a[0] + i, (uint8_t)toupper(ch)); } return a[0]; }
FN(m_strlwr) { uint32_t i; for (i = 0;; i++) { uint8_t ch = x86_rd8(C, a[0] + i); if (!ch) break; x86_wr8(C, a[0] + i, (uint8_t)tolower(ch)); } return a[0]; }
FN(m_toupper) { UNUSED; return (uint32_t)toupper((int)(a[0] & 0xFF)); }
FN(m_tolower) { UNUSED; return (uint32_t)tolower((int)(a[0] & 0xFF)); }
FN(m_towupper) { UNUSED; return a[0] < 128 ? (uint32_t)toupper((int)a[0]) : a[0]; }
FN(m_towlower) { UNUSED; return a[0] < 128 ? (uint32_t)tolower((int)a[0]) : a[0]; }
FN(m_isdigit) { UNUSED; return a[0] < 256 && isdigit((int)a[0]); }
FN(m_isspace) { UNUSED; return a[0] < 256 && isspace((int)a[0]); }
FN(m_isalpha) { UNUSED; return a[0] < 256 && isalpha((int)a[0]); }
FN(m_atoi) { char b[64]; qw_rd_str(w, a[0], b, 64); return (uint32_t)atoi(b); }
FN(m_wtoi) { wchar16 t[64]; char b[64]; qw_rd_wstr(w, a[0], t, 64); w2a(b, t, 64); return (uint32_t)atoi(b); }
/* _fcvt (value, decimals, &dec, &sign) / _ecvt (value, digits, &dec, &sign): the digits alone in
   a static buffer, the decimal point's position in dec (Out of the Park Baseball 3) */
static uint32_t cvt_digits(qwin *w, uint32_t *a, int fixed)
{
    static uint32_t buf;
    char t[400], d[400];
    double v = dbl(a, 0);
    int n = (int)a[2], k = 0, dec = 0, i = 0;
    if (!buf) buf = qw_alloc(w, 400);
    if (a[5]) WR32(a[5], v < 0 ? 1u : 0u);
    if (v < 0) v = -v;
    if (n < 0) n = 0;
    if (n > 300) n = 300;
    if (fixed) {
        char *pt;
        qf_format(t, sizeof(t), v, 'f', n, 0, 0);
        pt = strchr(t, '.');
        dec = pt ? (int)(pt - t) : (int)strlen(t);
        for (i = 0; t[i]; i++) if (t[i] != '.') d[k++] = t[i];
        d[k] = 0;
        for (i = 0; d[i] == '0' && d[i + 1]; i++) dec--;       /* leading zeros move the point */
        if (d[i] == '0' && !d[i + 1]) { i++; dec = 0; }        /* zero: no digits */
        memmove(d, d + i, strlen(d + i) + 1);
    } else {
        char *e;
        if (n < 1) n = 1;
        qf_format(t, sizeof(t), v, 'e', n - 1, 0, 0);
        e = strchr(t, 'e');
        dec = e ? atoi(e + 1) + 1 : 1;
        for (i = 0; t[i] && t + i != e; i++) if (t[i] != '.') d[k++] = t[i];
        d[k] = 0;
        if (v == 0) dec = 0;
    }
    if (a[3]) WR32(a[3], (uint32_t)dec);
    for (i = 0; d[i] && i < 398; i++) x86_wr8(C, buf + (uint32_t)i, (uint8_t)d[i]);
    x86_wr8(C, buf + (uint32_t)i, 0);
    return buf;
}
/* MSVC RTTI (dynamic_cast, typeid).  The vtable's slot -1 is the complete object locator
 * {signature, offset, cdOffset, TypeDescriptor *, ClassHierarchyDescriptor *}; the hierarchy
 * lists base class descriptors {TypeDescriptor *, numContainedBases, mdisp, pdisp, vdisp,
 * attributes}.  Types match by descriptor or by decorated name (each DLL has its own copy). */
static uint32_t rt_complete(qwin *w, uint32_t p, uint32_t *col)
{
    uint32_t vft = RD32(p);
    *col = RD32(vft - 4);
    return p - RD32(*col + 4);
}
static int rt_same(qwin *w, uint32_t t1, uint32_t t2)
{
    uint32_t i;
    if (t1 == t2) return 1;
    if (!t1 || !t2) return 0;
    for (i = 8; i < 512; i++) {
        uint8_t c1 = x86_rd8(C, t1 + i), c2 = x86_rd8(C, t2 + i);
        if (c1 != c2) return 0;
        if (!c1) return 1;
    }
    return 0;
}
/* (object, vfdelta, source type, target type, is reference) */
FN(m_RTDynamicCast) {
    uint32_t col, obj, chd, n, arr, i, bcd, md, pd, vd;
    if (!a[0]) return 0;
    obj = rt_complete(w, a[0] - a[1], &col);
    chd = RD32(col + 16);
    n = RD32(chd + 8); arr = RD32(chd + 12);
    for (i = 0; i < n && i < 1024; i++) {
        bcd = RD32(arr + i * 4);
        if (!rt_same(w, RD32(bcd), a[3])) continue;
        md = RD32(bcd + 8); pd = RD32(bcd + 12); vd = RD32(bcd + 16);
        if ((int32_t)pd >= 0) return obj + pd + RD32(RD32(obj + pd) + vd) + md;
        return obj + md;
    }
    if (w->verbose) qw_log(w, "__RTDynamicCast: %08x is not a %.60s", a[0], "target");
    return 0;
}
FN(m_RTCastToVoid) { uint32_t col; return a[0] ? rt_complete(w, a[0], &col) : 0; }
FN(m_RTtypeid) { uint32_t col; if (!a[0]) return 0; (void)rt_complete(w, a[0], &col); return RD32(col + 12); }
FN(m_fcvt) { return cvt_digits(w, a, 1); }
FN(m_ecvt) { return cvt_digits(w, a, 0); }
FN(m_atof) { char b[128]; qw_rd_str(w, a[0], b, 128); return retd(w, qf_strtod(b, NULL)); }
FN(m_wcstod) {
    wchar16 t[128]; char b[128], *e; double d;
    qw_rd_wstr(w, a[0], t, 128); w2a(b, t, 128);
    d = qf_strtod(b, &e);
    if (a[1]) WR32(a[1], a[0] + (uint32_t)(e - b) * 2);
    return retd(w, d);
}
FN(m_rand) { w->rand_seed = w->rand_seed * 214013u + 2531011u; return (w->rand_seed >> 16) & 0x7FFF; }
FN(m_srand) { w->rand_seed = a[0]; return 0; }
FN(m_time) { uint32_t t = (uint32_t)time(NULL); if (a[0]) WR32(a[0], t); return t; }
FN(m_clock) { UNUSED; return (uint32_t)(w->be->now(w) & 0xFFFFFFFFu); }
FN(m_signal) { UNUSED; return 0; }
FN(m_sprintf) { return (uint32_t)fmt_to(w, a[0], -1, 0, a[1], 0, C->r[X86_ESP] + 12, 0); }
FN(m_swprintf) {   /* msvcrt swprintf(buf, fmt, ...) (no count) */
    return (uint32_t)fmt_to(w, a[0], -1, 1, a[1], 1, C->r[X86_ESP] + 12, 0);
}
FN(m_snprintf) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 0, a[2], 0, C->r[X86_ESP] + 16, 1); }
FN(m_snwprintf) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 1, a[2], 1, C->r[X86_ESP] + 16, 1); }
FN(m_vsnprintf) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 0, a[2], 0, a[3], 1); }
FN(m_vsnwprintf) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 1, a[2], 1, a[3], 1); }
FN(m_vsprintf) { return (uint32_t)fmt_to(w, a[0], -1, 0, a[1], 0, a[2], 0); }
FN(m_vswprintf) { return (uint32_t)fmt_to(w, a[0], -1, 1, a[1], 1, a[2], 0); }
/* _vscprintf / _vscwprintf: the character count the format WOULD produce, nothing written.
   ReactOS mspaint uses _vscwprintf to size a buffer before formatting. */
FN(m_vscprintf)  { wbuf o; o.b = g_fbuf; o.n = 0; o.max = 16384; return (uint32_t)qfmt(w, &o, a[0], 0, C->r[X86_ESP] + 8); }
FN(m_vscwprintf) { wbuf o; o.b = g_fbuf; o.n = 0; o.max = 16384; return (uint32_t)qfmt(w, &o, a[0], 1, C->r[X86_ESP] + 8); }
/* _itow / _ltow / _ultow: integer to wide-char string in the given radix (2..36). ReactOS
   mspaint uses _itow to format sizes. Returns the buffer pointer. */
static uint32_t itow_impl(qwin *w, uint32_t val, uint32_t buf, int radix, int is_signed)
{
    char tmp[40]; int n = 0, i, neg = 0; uint32_t u = val;
    if (radix < 2 || radix > 36 || !buf) return buf;
    if (is_signed && radix == 10 && (int32_t)val < 0) { neg = 1; u = (uint32_t)(-(int64_t)(int32_t)val); }
    do { int d = (int)(u % (uint32_t)radix); tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= (uint32_t)radix; } while (u && n < 38);
    if (neg) tmp[n++] = '-';
    for (i = 0; i < n; i++) x86_wr16(C, buf + (uint32_t)i * 2, (uint16_t)(uint8_t)tmp[n - 1 - i]);
    x86_wr16(C, buf + (uint32_t)n * 2, 0);
    return buf;
}
FN(m_itow)  { return itow_impl(w, a[0], a[1], (int)a[2], 1); }
FN(m_ultow) { return itow_impl(w, a[0], a[1], (int)a[2], 0); }
/* the secure forms of the Visual C++ 2005 runtime (msvcr80 imports served by msvcrt): a size
   for the buffer, the same output; the _l forms ignore their locale */
FN(m_sprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 0, a[2], 0, C->r[X86_ESP] + 16, 1); }
FN(m_swprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 1, a[2], 1, C->r[X86_ESP] + 16, 1); }
FN(m_vsprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 0, a[2], 0, a[3], 1); }
FN(m_vswprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 1, a[2], 1, a[3], 1); }
FN(m_vswprintf_c_l) { return (uint32_t)fmt_to(w, a[0], (int)a[1], 1, a[2], 1, a[4], 1); }   /* (buf, n, fmt, locale, va) */
FN(m_vsnprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)(a[2] < a[1] ? a[2] : a[1]), 0, a[3], 0, a[4], 1); }   /* (buf, size, count, fmt, va) */
FN(m_vsnwprintf_s) { return (uint32_t)fmt_to(w, a[0], (int)(a[2] < a[1] ? a[2] : a[1]), 1, a[3], 1, a[4], 1); }
static uint32_t cpy_s(qwin *w, uint32_t d, uint32_t n, uint32_t s, uint32_t cnt, int wide, int cat)
{
    uint32_t i = 0, j = 0, cs = wide ? 2 : 1, ch;
    if (!d || !n) return 22;                                        /* EINVAL */
    if (cat) while (i < n && (wide ? x86_rd16(C, d + i * 2) : x86_rd8(C, d + i))) i++;
    if (i >= n) return 22;
    for (;; j++) {
        ch = !s || j >= cnt ? 0 : wide ? x86_rd16(C, s + j * 2) : x86_rd8(C, s + j);
        if (i + j >= n) { if (wide) x86_wr16(C, d, 0); else x86_wr8(C, d, 0); return 34; }   /* ERANGE */
        if (wide) x86_wr16(C, d + (i + j) * cs, (uint16_t)ch); else x86_wr8(C, d + i + j, (uint8_t)ch);
        if (!ch) return 0;
    }
}
FN(m_strcpy_s) { return cpy_s(w, a[0], a[1], a[2], ~0u, 0, 0); }
FN(m_wcscpy_s) { return cpy_s(w, a[0], a[1], a[2], ~0u, 1, 0); }
FN(m_strcat_s) { return cpy_s(w, a[0], a[1], a[2], ~0u, 0, 1); }
FN(m_wcscat_s) { return cpy_s(w, a[0], a[1], a[2], ~0u, 1, 1); }
FN(m_strncpy_s) { return cpy_s(w, a[0], a[1], a[2], a[3], 0, 0); }
FN(m_wcsncpy_s) { return cpy_s(w, a[0], a[1], a[2], a[3], 1, 0); }
FN(m_memcpy_s) { uint32_t i, n = a[3] < a[1] ? a[3] : a[1]; for (i = 0; i < n; i++) x86_wr8(C, a[0] + i, x86_rd8(C, a[2] + i)); return a[3] > a[1] ? 34u : 0u; }
static void file_out(qwin *w, uint32_t file, const wchar16 *s, int n)
{
    FILE *o = qw_stream_host(w, file);
    int i;
    if (!o) o = (g_iob && file == g_iob + 64) ? stderr : stdout;
    for (i = 0; i < n; i++) fputc(s[i] < 256 ? (int)s[i] : '?', o);
    fflush(o);
}
FN(m_vfprintf) { wbuf o; o.b = g_fbuf; o.n = 0; o.max = 16384; qfmt(w, &o, a[1], 0, a[2]); file_out(w, a[0], g_fbuf, o.n < 16383 ? o.n : 16383); return (uint32_t)o.n; }
FN(m_fprintf) { wbuf o; o.b = g_fbuf; o.n = 0; o.max = 16384; qfmt(w, &o, a[1], 0, C->r[X86_ESP] + 12); file_out(w, a[0], g_fbuf, o.n < 16383 ? o.n : 16383); return (uint32_t)o.n; }
FN(m_printf) { wbuf o; o.b = g_fbuf; o.n = 0; o.max = 16384; qfmt(w, &o, a[0], 0, C->r[X86_ESP] + 8); file_out(w, 0, g_fbuf, o.n < 16383 ? o.n : 16383); return (uint32_t)o.n; }
FN(m_fwrite) {
    uint32_t n = a[1] * a[2], i;
    FILE *o = qw_stream_host(w, a[3]);
    if (!o) o = (g_iob && a[3] == g_iob + 64) ? stderr : stdout;
    for (i = 0; i < n; i++) fputc(x86_rd8(C, a[0] + i), o);
    fflush(o);
    return a[2];
}
FN(m_fputc) { FILE *o = qw_stream_host(w, a[1]); if (!o) o = (g_iob && a[1] == g_iob + 64) ? stderr : stdout; fputc((int)(a[0] & 0xFF), o); return a[0]; }
FN(m_fflush) { FILE *o = qw_stream_host(w, a[0]); UNUSED; fflush(o ? o : stdout); return 0; }
FN(m_puts) { char b[1024]; qw_rd_str(w, a[0], b, sizeof(b)); puts(b); return 0; }
FN(m_swscanf) { return (uint32_t)qscan(w, a[0], 1, a[1], 1, C->r[X86_ESP] + 12); }
FN(m_sscanf) { return (uint32_t)qscan(w, a[0], 0, a[1], 0, C->r[X86_ESP] + 12); }
FN(m_finite) { double d = dbl(a, 0); UNUSED; return isfinite(d) ? 1 : 0; }
FN(m_isnan) { double d = dbl(a, 0); UNUSED; return isnan(d) ? 1 : 0; }
/* _fpclass: _FPCLASS_SNAN 1, QNAN 2, NINF 4, NN 8, ND 0x10, NZ 0x20, PZ 0x40, PD 0x80, PN 0x100, PINF 0x200 */
FN(m_fpclass)
{
    double d = dbl(a, 0);
    int neg = signbit(d) != 0;
    UNUSED;
    switch (fpclassify(d)) {
    case FP_NAN: return 2;
    case FP_INFINITE: return neg ? 4 : 0x200;
    case FP_ZERO: return neg ? 0x20 : 0x40;
    case FP_SUBNORMAL: return neg ? 0x10 : 0x80;
    default: return neg ? 8 : 0x100;
    }
}
FN(m_isleadbyte) { UNUSED; return 0; }
FN(m_iswalpha) { UNUSED; return (a[0] < 128 && isalpha((int)a[0])) || (a[0] >= 0xC0 && a[0] != 0xD7 && a[0] != 0xF7) ? 0x103 : 0; }
FN(m_iswpunct) { UNUSED; return a[0] < 128 && ispunct((int)a[0]) ? 0x10 : 0; }
FN(m_wctomb) { UNUSED; if (!a[0]) return 0; x86_wr8(C, a[0], (uint8_t)(a[1] < 256 ? a[1] : '?')); return 1; }
/* _strdate / _strtime: "MM/DD/YY", "HH:MM:SS" */
FN(m_strdate_time)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char b[16];
    UNUSED;
    if (!tm) return a[0];
    if (!a[1]) snprintf(b, sizeof(b), "%02d/%02d/%02d", tm->tm_mon + 1, tm->tm_mday, tm->tm_year % 100);
    else snprintf(b, sizeof(b), "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec);
    x86_write_mem(C, a[0], b, 9);
    return a[0];
}
FN(m_strdate) { uint32_t b[2]; b[0] = a[0]; b[1] = 0; return m_strdate_time(w, b); }
FN(m_strtime) { uint32_t b[2]; b[0] = a[0]; b[1] = 1; return m_strdate_time(w, b); }
#define MATH1(nm, f) FN(nm) { return retd(w, f(dbl(a, 0))); }
MATH1(m_sin, sin) MATH1(m_cos, cos) MATH1(m_tan, tan) MATH1(m_asin, asin) MATH1(m_acos, acos) MATH1(m_atan, atan)
MATH1(m_sinh, sinh) MATH1(m_cosh, cosh) MATH1(m_tanh, tanh) MATH1(m_exp, exp) MATH1(m_log, log) MATH1(m_log10, log10)
static double q_sqrt(double x) { return qm_sqrt(x); }
static double q_fabs(double x) { return __builtin_fabs(x); }
MATH1(m_sqrt, q_sqrt) MATH1(m_floor, floor) MATH1(m_ceil, ceil) MATH1(m_fabs, q_fabs)
FN(m_pow) { return retd(w, pow(dbl(a, 0), dbl(a, 2))); }
FN(m_fmod) { return retd(w, fmod(dbl(a, 0), dbl(a, 2))); }
FN(m_ldexp) { return retd(w, ldexp(dbl(a, 0), (int)(int32_t)a[2])); }
FN(m_frexp) { int e; double r = frexp(dbl(a, 0), &e); WR32(a[2], (uint32_t)e); return retd(w, r); }
FN(m_atan2) { return retd(w, atan2(dbl(a, 0), dbl(a, 2))); }
FN(m_modf) {
    double ip, fr = modf(dbl(a, 0), &ip); uint64_t u;
    memcpy(&u, &ip, 8); WR32(a[2], (uint32_t)u); WR32(a[2] + 4, (uint32_t)(u >> 32));
    return retd(w, fr);
}
FN(m_ftol) { double d = x86_fpu_pop(C); int64_t v = fabs(d) < 9.2e18 ? x86_d2i64(d) : INT64_MIN; C->r[X86_EDX] = (uint32_t)((uint64_t)v >> 32); return (uint32_t)v; }
/* MSVC's _CI intrinsics take their arguments on the x87 stack (the last one in ST0) */
FN(m_CIsin) { return retd(w, sin(x86_fpu_pop(C))); }
FN(m_CIcos) { return retd(w, cos(x86_fpu_pop(C))); }
FN(m_CItan) { return retd(w, tan(x86_fpu_pop(C))); }
FN(m_CIasin) { return retd(w, asin(x86_fpu_pop(C))); }
FN(m_CIacos) { return retd(w, acos(x86_fpu_pop(C))); }
FN(m_CIatan) { return retd(w, atan(x86_fpu_pop(C))); }
FN(m_CIexp) { return retd(w, exp(x86_fpu_pop(C))); }
FN(m_CIlog) { return retd(w, log(x86_fpu_pop(C))); }
FN(m_CIlog10) { return retd(w, log10(x86_fpu_pop(C))); }
FN(m_CIsqrt) { return retd(w, sqrt(x86_fpu_pop(C))); }
FN(m_CIsinh) { return retd(w, sinh(x86_fpu_pop(C))); }
FN(m_CIcosh) { return retd(w, cosh(x86_fpu_pop(C))); }
FN(m_CItanh) { return retd(w, tanh(x86_fpu_pop(C))); }
FN(m_CIatan2) { double x = x86_fpu_pop(C), y = x86_fpu_pop(C); return retd(w, atan2(y, x)); }
FN(m_CIfmod) { double y = x86_fpu_pop(C), x = x86_fpu_pop(C); return retd(w, fmod(x, y)); }
FN(m_CIpow) { double y = x86_fpu_pop(C), x = x86_fpu_pop(C); return retd(w, pow(x, y)); }
FN(m_bsearch) {
    uint32_t lo = 0, hi = a[2];
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2, el = a[1] + mid * a[3];
        int32_t r = (int32_t)qw_call(w, a[4], 2, a[0], el, 0, 0);
        if (!r) return el;
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}
FN(m_qsort) {
    /* insertion sort through the guest comparator (n is small in practice) */
    uint32_t n = a[1], sz = a[2], i, j, k, tmp = qw_alloc(w, sz);
    for (i = 1; i < n; i++) {
        for (k = 0; k < sz; k++) x86_wr8(C, tmp + k, x86_rd8(C, a[0] + i * sz + k));
        j = i;
        while (j > 0 && (int32_t)qw_call(w, a[3], 2, a[0] + (j - 1) * sz, tmp, 0, 0) > 0) {
            for (k = 0; k < sz; k++) x86_wr8(C, a[0] + j * sz + k, x86_rd8(C, a[0] + (j - 1) * sz + k));
            j--;
        }
        for (k = 0; k < sz; k++) x86_wr8(C, a[0] + j * sz + k, x86_rd8(C, tmp + k));
    }
    qw_free(w, tmp);
    return 0;
}
FN(m_errno) { if (!g_errno) g_errno = qw_data(w, 4); UNUSED; return g_errno; }
FN(m_p_fmode) { return qw_data_import(w, 0, "_fmode"); (void)a; }
FN(m_p_initenv) { return qw_data_import(w, 0, "__initenv"); (void)a; }
FN(m_p_mb_cur_max) { return qw_data_import(w, 0, "__mb_cur_max"); (void)a; }
/* MinGW's runtime asks for it with GetProcAddress and calls what it gets (GLQuake, any newer MinGW
   program): the ANSI code page of the C locale */
FN(m_lc_codepage_func) { (void)w; (void)a; return 1252; }
void qw_api_jump(void);
/* setjmp/longjmp with MSVCRT's _JUMP_BUFFER: Ebp, Ebx, Edi, Esi, Esp, Eip, Registration (FS:[0]),
   TryLevel ... The call itself is cdecl: Esp is the caller's stack after the return, Eip the return
   address. longjmp puts all of it back and returns val (1 for 0) from the setjmp. Quake's Host_Frame
   and every program with C error recovery use them. */
FN(m_setjmp) {
    x86cpu *c = C;
    uint32_t sp = c->r[X86_ESP], jb = a[0];
    (void)w;
    WR32(jb, c->r[X86_EBP]); WR32(jb + 4, c->r[X86_EBX]); WR32(jb + 8, c->r[X86_EDI]); WR32(jb + 12, c->r[X86_ESI]);
    WR32(jb + 16, sp + 4); WR32(jb + 20, RD32(sp));
    WR32(jb + 24, c->sbase[X86_FS] ? RD32(c->sbase[X86_FS]) : 0); WR32(jb + 28, 0xFFFFFFFFu);
    return 0;
}
FN(m_longjmp) {
    x86cpu *c = C;
    uint32_t jb = a[0], val = a[1] ? a[1] : 1u;
    (void)w;
    c->r[X86_EBP] = RD32(jb); c->r[X86_EBX] = RD32(jb + 4); c->r[X86_EDI] = RD32(jb + 8); c->r[X86_ESI] = RD32(jb + 12);
    c->r[X86_ESP] = RD32(jb + 16);
    if (c->sbase[X86_FS] && RD32(jb + 24)) WR32(c->sbase[X86_FS], RD32(jb + 24));   /* the SEH chain as at setjmp */
    c->r[X86_EAX] = val;
    c->eip = RD32(jb + 20);
    qw_api_jump();
    return val;
}
FN(m_pctype_func) { return RD32(qw_data_import(w, 0, "_pctype")); (void)a; }
FN(m_isctype) { uint32_t t = RD32(qw_data_import(w, 0, "_pctype")); int c = (int)a[0];
    if (c < -1 || c > 255) return 0; return (uint32_t)(x86_rd8(C, t + 2 * c) | (x86_rd8(C, t + 2 * c + 1) << 8)) & a[1]; }
/* SEH frame handler of MSVC code: no scope-table walk; let the exception go on to the next handler */
FN(m_except_handler3) { UNUSED; return 1; }
FN(m_XcptFilter) { UNUSED; return 0; }
FN(m_islower) { UNUSED; return (uint32_t)islower((int)(a[0] & 0xFF)); }
FN(m_isupper) { UNUSED; return (uint32_t)isupper((int)(a[0] & 0xFF)); }
FN(m_setmode) { UNUSED; return 0x8000u; }
FN(m_p_commode) { return qw_data_import(w, 0, "_commode"); (void)a; }
FN(m_p_acmdln) { (void)a; return qw_data_import(w, 0, "_acmdln"); }
FN(m_p_wcmdln) { (void)a; return qw_data_import(w, 0, "_wcmdln"); }
FN(m_ismbblead) { UNUSED; return 0; }
FN(m_iob_func) { return qw_data_import(w, 0, "_iob"); (void)a; }
FN(m_controlfp) { UNUSED; return 0x0009001Fu; }

/* ====================================================================== kernel32 */
FN(k_ExitProcess) { return m_exit(w, a); }
FN(k_TerminateProcess) { w->exit_code = a[1]; w->exiting = 1; return 1; }
FN(k_GetLastError) { UNUSED; return w->last_error; }
FN(k_SetLastError) { w->last_error = a[0]; return 0; }
FN(k_GetCurrentProcess) { UNUSED; return 0xFFFFFFFFu; }
FN(k_GetCurrentThread) { UNUSED; return 0xFFFFFFFEu; }
FN(k_GetCurrentProcessId) { UNUSED; return 0x100; }
FN(k_GetCurrentThreadId) { UNUSED; return 0x104; }
FN(k_one) { UNUSED; return 1; }
FN(k_zero) { UNUSED; return 0; }
FN(k_GetTickCount) { UNUSED; return (uint32_t)w->be->now(w); }
FN(k_Sleep) { (void)a; if (w->be->wait) { qevent ev; (void)ev; } return 0; }
/* Microseconds. The clock only knows milliseconds, so within one the instructions run since it
   began fill in the rest (10 per microsecond, the headless clock's ratio), and every call is
   later than the one before, as on a real PC. */
uint64_t qw_time_us(qwin *w)
{
    static uint64_t last, ms_seen, ic_base;
    uint64_t ms = w->be->now(w), ic = x86_icount(C), sub, t;
    if (ms != ms_seen) { ms_seen = ms; ic_base = ic; }
    sub = (ic - ic_base) / 10u;
    if (sub > 999u) sub = 999u;
    t = ms * 1000u + sub;
    if (t <= last) t = last + 1u;
    last = t;
    return t;
}
/* RDTSC of a 200 MHz Pentium on that clock. Counting executed instructions instead stood still
   while every thread waited and the clock jumped: Rogue Squadron timed 50 ms timers with it,
   measured 0 MHz and divided its frame time by that. */
uint64_t qw_tsc(x86cpu *c) { return qw_time_us((qwin *)c->user) * 200u; }
FN(k_QueryPerformanceCounter) { uint64_t t = qw_time_us(w); WR32(a[0], (uint32_t)t); WR32(a[0] + 4, (uint32_t)(t >> 32)); return 1; }
FN(k_QueryPerformanceFrequency) { WR32(a[0], 1000000u); WR32(a[0] + 4, 0); return 1; }
FN(k_GetSystemTimeAsFileTime) {
    uint64_t ft = qw_wall_ft(w);
    WR32(a[0], (uint32_t)ft); WR32(a[0] + 4, (uint32_t)(ft >> 32)); return 0;
}
/* GetProcessTimes / GetThreadTimes (Factorio reads them for its profiler): created when the
   program clock started, never exited, all of the time since as user time. */
FN(k_GetProcessTimes) {
    uint64_t us = qw_time_us(w), now = qw_wall_ft(w), cr = now - us * 10u, usr = us * 10u;
    if (a[1]) { WR32(a[1], (uint32_t)cr); WR32(a[1] + 4, (uint32_t)(cr >> 32)); }
    if (a[2]) { WR32(a[2], 0); WR32(a[2] + 4, 0); }
    if (a[3]) { WR32(a[3], 0); WR32(a[3] + 4, 0); }
    if (a[4]) { WR32(a[4], (uint32_t)usr); WR32(a[4] + 4, (uint32_t)(usr >> 32)); }
    return 1;
}
/* Wall clock as the program sees it: the host's time when it first asks, then advancing with
   the program clock (virtual or real). GetSystemTime and its FILETIME stay consistent with
   timeGetTime and QueryPerformanceCounter; 3DMark2001 checks each test's duration against it. */
uint64_t qw_wall_ft(qwin *w)
{
    static int have;
    static uint64_t host0, prog0;
    if (!have) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        host0 = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10u;
        prog0 = qw_time_us(w);
        have = 1;
    }
    return host0 + (qw_time_us(w) - prog0) * 10u;
}
/* FILETIME <-> SYSTEMTIME (UTC, proleptic Gregorian, days counted from 1601-01-01) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d);   /* below, with the CRT time functions */
void qw_ft_to_st(qwin *w, uint64_t ft, uint32_t p)
{
    int64_t s = (int64_t)(ft / 10000000ull) - 11644473600ll, days = s >= 0 ? s / 86400 : (s - 86399) / 86400, z, era;
    unsigned doe, yoe, doy, mp, sec = (unsigned)(s - days * 86400);
    int y, m, dd;
    z = days + 719468; era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned)(z - era * 146097); yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = (int)(yoe + era * 400); doy = doe - (365 * yoe + yoe / 4 - yoe / 100); mp = (5 * doy + 2) / 153;
    dd = (int)(doy - (153 * mp + 2) / 5 + 1); m = (int)(mp < 10 ? mp + 3 : mp - 9); y += m <= 2;
    x86_wr16(C, p, (uint16_t)y); x86_wr16(C, p + 2, (uint16_t)m);
    x86_wr16(C, p + 4, (uint16_t)(((days % 7) + 11) % 7));                /* 1970-01-01 was a Thursday */
    x86_wr16(C, p + 6, (uint16_t)dd); x86_wr16(C, p + 8, (uint16_t)(sec / 3600)); x86_wr16(C, p + 10, (uint16_t)(sec / 60 % 60));
    x86_wr16(C, p + 12, (uint16_t)(sec % 60)); x86_wr16(C, p + 14, (uint16_t)(ft / 10000u % 1000u));
}
int qw_st_to_ft(qwin *w, uint32_t p, uint64_t *ft)
{
    int y = x86_rd16(C, p), m = x86_rd16(C, p + 2), d = x86_rd16(C, p + 6);
    int64_t s;
    if (y < 1601 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    s = days_from_civil(y, (unsigned)m, (unsigned)d) * 86400 + x86_rd16(C, p + 8) * 3600 + x86_rd16(C, p + 10) * 60 + x86_rd16(C, p + 12);
    *ft = (uint64_t)(s + 11644473600ll) * 10000000ull + (uint64_t)x86_rd16(C, p + 14) * 10000u;
    return 1;
}
static void systime(qwin *w, uint32_t p, int local)
{
    uint64_t ft = qw_wall_ft(w);
    if (local) {
        time_t t = (time_t)(ft / 10000000ull - 11644473600ull);
        struct tm g;
        gmtime_r(&t, &g);
        g.tm_isdst = -1;
        ft += (uint64_t)(int64_t)(t - mktime(&g)) * 10000000ull;          /* local offset, no tm_gmtoff */
    }
    qw_ft_to_st(w, ft, p);
}
FN(k_GetLocalTime) { systime(w, a[0], 1); return 0; }
FN(k_GetSystemTime) { systime(w, a[0], 0); return 0; }
/* As Explorer starts a program: STARTF_USESHOWWINDOW with SW_SHOWNORMAL (GameHouse's trial
   wrapper of Delicious 2 ends at once when it reads wShowWindow 0, SW_HIDE) */
FN(k_GetStartupInfo) { uint32_t i; for (i = 0; i < 68; i += 4) WR32(a[0] + i, 0); WR32(a[0], 68); WR32(a[0] + 0x2C, 1); WR16(a[0] + 0x30, 1); return 0; }
/* Programs linked before 1998 were written for Windows 95, and some refuse NT outright. */
static int is_win95_program(qwin *w)
{
    uint32_t t = RD32(w->image_base + RD32(w->image_base + 0x3C) + 8);
    /* Borland's linker writes the same 19 June 1992 into every Delphi program: no date at all */
    return t && t < 883612800u && t != 0x2A425E19u;
}
int qw_is_win95_program(qwin *w) { return is_win95_program(w); }
FN(k_GetVersion) { UNUSED; return is_win95_program(w) ? 0xC3B60004u : 0x0A280105u; }    /* 4.0 build 950, or 5.1 build 2600 */
FN(k_GetVersionEx) {
    static const char sp[] = "Service Pack 3";
    uint32_t i, wide = RD32(a[0]) >= 276, old = (uint32_t)is_win95_program(w);
    if (old) { WR32(a[0] + 4, 4); WR32(a[0] + 8, 0); WR32(a[0] + 12, 0x040003B6u); WR32(a[0] + 16, 1); }
    else { WR32(a[0] + 4, 5); WR32(a[0] + 8, 1); WR32(a[0] + 12, 2600); WR32(a[0] + 16, 2); }
    for (i = 0; i < sizeof(sp); i++) {
        uint8_t c = old ? 0 : (uint8_t)sp[i];
        if (wide) x86_wr16(C, a[0] + 20 + i * 2, c); else x86_wr8(C, a[0] + 20 + i, c);
    }
    return 1;
}
static uint32_t modhandle_for(const char *name)
{
    int i;
    char low[64];
    size_t k;
    const char *b = strrchr(name, '\\');
    /* setup helpers that installers carry beside them (ADVPACK in an IExpress temp folder,
       DSETUP on a CD) are served by the built-in ones, wherever the path points */
    if (!b) b = strrchr(name, '/');
    if (b && (!strncasecmp(b + 1, "advpack", 7) || !strncasecmp(b + 1, "dsetup", 6))) name = b + 1;
    /* a system DLL named with the system directory (C:\WINDOWS\SYSTEM\dsound.dll, as
       PathFindOnPath gives it) is the built-in one */
    if (b) {
        size_t d = (size_t)(b - name), j;
        char dir[64];
        for (j = 0; j < d && j < 63; j++) dir[j] = (char)tolower((unsigned char)name[j]);
        dir[j] = 0;
        if (d < 63 && (strstr(dir, "windows\\system") || strstr(dir, "windows/system"))) name = b + 1;
    }
    for (k = 0; name[k] && k < 63; k++) low[k] = (char)tolower((unsigned char)name[k]);
    low[k] = 0;
    {   /* OLE Automation from ReactOS (pe.c, qw_native_oleaut): the DLL the loader brought in */
        extern int qw_native_oleaut(void);
        const char *bb = strrchr(low, '\\');
        bb = bb ? bb + 1 : low;
        if ((!strncmp(bb, "oleaut32", 8) || !strncmp(bb, "olepro32", 8)) && qw_native_oleaut()) return 0;
        { extern int qw_native_rpcrt4(void); if (!strncmp(bb, "rpcrt4", 6) && qw_native_rpcrt4()) return 0; }
    }
    {   const char *bb = strrchr(low, '\\');
        if (riched_native(bb ? bb + 1 : low)) return 0;
    }
    for (i = 0; known_dlls[i]; i++) {
        size_t L = strlen(known_dlls[i]);
        if (!strncmp(low, known_dlls[i], L) && (low[L] == 0 || low[L] == '.')) return QW_MODBASE + (uint32_t)i * 0x10000u;
    }
    return 0;
}
/* module handles: HLE DLLs -> QW_MODBASE + i*0x10000; program and its own DLLs -> image base */
static uint32_t module_handle(qwin *w, const char *n, int load)
{
    uint32_t h = modhandle_for(n);
    qmod *m;
    if (h) return h;
    m = load ? pe_load_dll(w, n) : pe_module_by_name(w, n);
    if (m && load) m->refs++;
    if (m && !m->unloaded) return m->base;
    if (load) { qw_log(w, "LoadLibrary(%s): not available in QRX (program continues without it)", n); w->last_error = 126; }
    return 0;
}
/* qrx-win64: the HLE DLL behind a pseudo module handle */
const char *qw_hle_module_name(qwin *w, uint32_t h)
{
    uint32_t idx = (h - QW_MODBASE) / 0x10000u;
    (void)w;
    return h >= QW_MODBASE && idx < QW_NKNOWN && !((h - QW_MODBASE) & 0xFFFFu) ? known_dlls[idx] : NULL;
}
FN(k_GetModuleHandleA) { char n[64]; if (!a[0]) return w->image_base; qw_rd_str(w, a[0], n, 64); return module_handle(w, n, 0); }
FN(k_GetModuleHandleW) { wchar16 t[64]; char n[64]; if (!a[0]) return w->image_base; qw_rd_wstr(w, a[0], t, 64); w2a(n, t, 64); return module_handle(w, n, 0); }
FN(k_LoadLibraryA) { char n[300]; qw_rd_str(w, a[0], n, 300); return module_handle(w, n, 1); }
FN(k_LoadLibraryW) { wchar16 t[300]; char n[300]; qw_rd_wstr(w, a[0], t, 300); w2a(n, t, 300); return module_handle(w, n, 1); }
/* ResolveDelayLoadedAPI(base, descriptor, dll hook, system hook, thunk, flags): a delay-load
   import on first use (Wine's DLLs bind theirs so): load the DLL, find the function, write it to
   the import slot and return it. */
FN(k_GetProcAddress);
FN(k_ResolveDelayLoadedAPI) {
    uint32_t base = a[0], d = a[1], rel = (RD32(d) & 1u) ? base : 0;
    uint32_t iat = rel + RD32(d + 12), intab = rel + RD32(d + 16), hslot = RD32(d + 8) ? rel + RD32(d + 8) : 0;
    uint32_t i = (a[4] - iat) / 4u, e = RD32(intab + i * 4u), h, b[2], fn;
    char n[300];
    qw_rd_str(w, rel + RD32(d + 4), n, sizeof(n));
    h = hslot ? RD32(hslot) : 0;
    if (!h) { h = module_handle(w, n, 1); if (hslot) WR32(hslot, h); }
    if (!h) { qw_log(w, "delay-load: %s not found", n); return 0; }
    b[0] = h; b[1] = (e & 0x80000000u) ? (e & 0xFFFFu) : rel + e + 2u;
    fn = k_GetProcAddress(w, b);
    if (!fn) {
        char f[128] = "#";
        if (!(e & 0x80000000u)) qw_rd_str(w, b[1], f, sizeof(f));
        qw_log(w, "delay-load: %s!%s not found", n, f);
        fn = (e & 0x80000000u) ? 0 : qw_thunk(w, n, f);   /* reports the call if it comes */
    }
    WR32(a[4], fn);
    return fn;
}
FN(k_QrxLauncherPlay) { UNUSED; return 1; }
FN(k_GetProcAddress) {
    char n[96];
    uint32_t idx = (a[0] - QW_MODBASE) / 0x10000u;
    const qhle *e;
    qmod *m = pe_find_module(w, a[0]);
    if (m) {
        if (a[1] < 0x10000u) return pe_export(w, m, NULL, a[1]);
        qw_rd_str(w, a[1], n, sizeof(n));
        /* Doom95's launcher is a property-sheet dialog the game only needs to
         * have closed with "play": the command line carries the settings. */
        if (!strcmp(n, "_Launcher@4")) return qw_thunk(w, "kernel32", "QrxLauncherPlay");
        return pe_export(w, m, n, 0);
    }
    if (a[0] < QW_MODBASE || idx >= QW_NKNOWN) return 0;
    if (a[1] < 0x10000u) snprintf(n, sizeof(n), "#%u", a[1]);   /* by ordinal: the tables name them "#n" */
    else qw_rd_str(w, a[1], n, 64);
    e = qw_find_hle(known_dlls[idx], n);
    if (!e && qw_host_has(w, n)) return qw_thunk(w, known_dlls[idx], n);
    /* data exports too (msvcrt's __lc_codepage, _iob ...), as an import would get them */
    if (!e) { uint32_t d = qw_data_import(w, known_dlls[idx], n); if (d) return d; }
    /* QRX_GPA_STUB: a thunk that reports the call, to list in one run all a program asks for */
    if (!e && getenv("QRX_GPA_STUB")) { qw_log(w, "GetProcAddress(%s, %s): not implemented, stub", known_dlls[idx], n); return qw_thunk(w, known_dlls[idx], n); }
    if (!e) { if (w->verbose) qw_log(w, "GetProcAddress(%s, %s): not implemented", known_dlls[idx], n); return 0; }
    return qw_thunk(w, known_dlls[idx], n);
}
/* the Windows path of a module: the program, a DLL by the path it was loaded with, an HLE DLL
   in the system folder */
static void module_path(qwin *w, uint32_t h, char *p, size_t n)
{
    const char *b = strrchr(w->exe_path, '/'), *hn;
    qmod *m = h && h != w->image_base ? pe_find_module(w, h) : NULL;
    if (m && m->win[0]) { snprintf(p, n, "%s", m->win); return; }
    hn = h && h != w->image_base ? qw_hle_module_name(w, h) : NULL;
    if (hn) { snprintf(p, n, "C:\\WINDOWS\\SYSTEM\\%s.dll", hn); return; }
    if (w->exe_win[0]) snprintf(p, n, "%s", w->exe_win);
    else snprintf(p, n, "C:\\%s", b ? b + 1 : w->exe_path);
}
FN(k_GetModuleFileNameW) {
    char p[300]; wchar16 t[300];
    int n;
    module_path(w, a[0], p, sizeof(p));
    a2w(t, p, 300);
    n = qw_wr_wstr(w, a[1], t, (int)a[2]);
    return (uint32_t)n;
}
FN(k_GetModuleFileNameA) {
    char p[300]; uint32_t i;
    module_path(w, a[0], p, sizeof(p));
    for (i = 0; p[i] && i + 1 < a[2]; i++) x86_wr8(C, a[1] + i, (uint8_t)p[i]);
    if (a[2]) x86_wr8(C, a[1] + i, 0);
    return i;
}
FN(k_GetCommandLineW) { qw_data_import(w, 0, "_wcmdln"); return RD32(g_wcmdln); }
FN(k_GetCommandLineA) { qw_data_import(w, 0, "_acmdln"); return RD32(g_acmdln); }
/* GetLocaleInfo values for the program's language (-l): German by default, else US English. */
uint32_t qw_locale_for;     /* the LCID a caller asks about; 0 and the default LCIDs mean the program's language */
/* The system's language and region (QRX Settings, Language & Region: Sys/locale.prefs, read through
   tools/qrxlocale/qrx_syslocale.h): the default LCID of every program, and what GetLocaleInfo says
   for it. An explicit -l or QRX_LANG that differs keeps the built-in German and English answers. */
qrx_syslocale_t qw_sysloc;
static int qw_sysloc_for(qwin *w, uint16_t lang) { return qw_sysloc.iso[0] && qw_sysloc.lcid == lang && lang == w->lang; }
/* locale.library's date codes (%d.%m.%Y) as a Windows picture (dd.MM.yyyy) */
static const char *qw_date_picture(const char *f, char *out, size_t n)
{
    size_t o = 0;
    for (; *f && o + 6 < n; f++) {
        const char *r = NULL;
        if (*f == '%' && f[1]) {
            switch (*++f) {
            case 'd': r = "dd"; break; case 'e': r = "d"; break; case 'm': r = "MM"; break;
            case 'Y': r = "yyyy"; break; case 'y': r = "yy"; break; case 'b': case 'h': r = "MMM"; break;
            case 'B': r = "MMMM"; break; case 'A': r = "dddd"; break; case 'a': r = "ddd"; break;
            default: r = ""; break;
            }
            while (*r && o + 1 < n) out[o++] = *r++;
        } else out[o++] = *f;
    }
    out[o] = 0;
    return out;
}

const char *qw_locale_str(qwin *w, uint32_t type)
{
    static const char *dn_de[7] = { "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag" };
    static const char *dn_en[7] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
    static const char *mn_de[12] = { "Januar", "Februar", "M\xe4rz", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
    static const char *mn_en[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    static char buf[16];
    uint32_t lcid = qw_locale_for & 0xFFFFu;
    uint16_t lang = (lcid == 0x407 || lcid == 0x409) ? (uint16_t)lcid : w->lang;   /* an explicit locale answers for itself: msvcrt's setlocale("English") enumerates the locales and compares their names */
    int de = (lang & 0x3FF) == 7;
    static char pic[48];
    qw_locale_for = 0;
    type &= 0xFFFFu;
    if (qw_sysloc_for(w, lang)) {   /* the system's choice: its region, its names */
        const qrx_syslocale_t *l = &qw_sysloc;
        int en = !strcmp(l->iso, "en");
        switch (type) {
        case 0x02: if (!de && !en) { snprintf(buf, sizeof(buf), "%s", l->english); return buf; } break;
        case 0x04: if (!de && !en) return l->native; break;
        case 0x1001: return l->english;
        case 0x05: case 0x0A: snprintf(buf, sizeof(buf), "%d", l->telephone); return buf;
        case 0x0D: return l->metric ? "0" : "1";
        case 0x0E: case 0x16: return l->decimal;
        case 0x0F: case 0x17: return l->group;
        case 0x14: return !strcmp(l->currency, "EUR") ? "\x80" : l->currency_sign;
        case 0x15: return l->currency;
        case 0x1D: { const char *f = l->date_short; for (; *f; f++) if (*f == '%' && f[1]) f++; else { buf[0] = *f; buf[1] = 0; return buf; } return "/"; }
        case 0x1F: return qw_date_picture(l->date_short, pic, sizeof(pic));
        case 0x1003: return strstr(l->time_fmt, "%p") || strstr(l->time_fmt, "%I") ? "h:mm:ss tt" : "HH:mm:ss";
        case 0x1009: return l->monday_first ? "0" : "6";   /* IFIRSTDAYOFWEEK */
        case 0x59: return l->iso;
        case 0x5A: return l->country;
        }
    }
    if (type >= 0x2A && type <= 0x30) return de ? dn_de[type - 0x2A] : dn_en[type - 0x2A];
    if (type >= 0x31 && type <= 0x37) { snprintf(buf, sizeof(buf), "%.*s", de ? 2 : 3, (de ? dn_de : dn_en)[type - 0x31]); return buf; }
    if (type >= 0x38 && type <= 0x43) return de ? mn_de[type - 0x38] : mn_en[type - 0x38];
    if (type >= 0x44 && type <= 0x4F) { snprintf(buf, sizeof(buf), "%.3s", (de ? mn_de : mn_en)[type - 0x44]); return buf; }
    switch (type) {
    case 0x01: case 0x09: snprintf(buf, sizeof(buf), "%04x", lang); return buf;   /* ILANGUAGE, IDEFAULTLANGUAGE */
    case 0x02: return de ? "Deutsch (Deutschland)" : "English (United States)";
    case 0x03: return de ? "DEU" : "ENU";           /* SABBREVLANGNAME */
    case 0x04: return de ? "Deutsch" : "English";
    case 0x05: case 0x0A: return de ? "49" : "1";   /* ICOUNTRY */
    case 0x1002: return de ? "Germany" : "United States";    /* SENGCOUNTRY */
    case 0x06: case 0x08: return de ? "Deutschland" : "United States";
    case 0x07: return de ? "DEU" : "USA";
    case 0x0B: return de ? "850" : "437";           /* IDEFAULTCODEPAGE */
    case 0x1004: return "1252";                     /* IDEFAULTANSICODEPAGE */
    case 0x0C: return ";";
    case 0x0D: return de ? "0" : "1";               /* IMEASURE */
    case 0x0E: case 0x16: return de ? "," : ".";    /* SDECIMAL */
    case 0x0F: case 0x17: return de ? "." : ",";    /* STHOUSAND */
    case 0x10: case 0x18: return "3;0";
    case 0x11: case 0x19: return "2";
    case 0x12: return "1";
    case 0x13: return "0123456789";
    case 0x14: return de ? "\x80" : "$";   /* the euro sign in code page 1252 */
    case 0x15: return de ? "EUR" : "USD";
    case 0x1B: return de ? "3" : "0";
    case 0x1C: return de ? "8" : "0";
    case 0x1D: return de ? "." : "/";
    case 0x1E: return ":";
    case 0x1F: return de ? "dd.MM.yyyy" : "M/d/yyyy";
    case 0x20: return de ? "dddd, d. MMMM yyyy" : "dddd, MMMM dd, yyyy";
    case 0x21: case 0x22: return de ? "1" : "0";    /* IDATE, ILDATE */
    case 0x23: return de ? "1" : "0";               /* ITIME */
    case 0x25: return de ? "1" : "0";               /* ITLZERO */
    case 0x28: return de ? "" : "AM";
    case 0x29: return de ? "" : "PM";
    case 0x1001: return de ? "German" : "English";
    case 0x1003: return de ? "HH:mm:ss" : "h:mm:ss tt";   /* STIMEFORMAT */
    case 0x50: return "";
    case 0x51: return "-";
    case 0x59: return de ? "de" : "en";
    case 0x5A: return de ? "DE" : "US";
    default: return "0";
    }
}
FN(k_GetLocaleInfoW) {
    wchar16 t[64];
    if (a[1] & 0x20000000u) { if (a[3] < 2) return 0; qw_locale_for = a[0]; WR32(a[2], (uint32_t)strtoul(qw_locale_str(w, a[1]), NULL, 10)); return 2; }   /* LOCALE_RETURN_NUMBER */
    qw_locale_for = a[0];
    a2w(t, qw_locale_str(w, a[1]), 64);
    if (!a[3]) return (uint32_t)wlen16(t) + 1;
    return (uint32_t)qw_wr_wstr(w, a[2], t, (int)a[3]) + 1;
}
FN(k_GetUserDefaultLCID) { UNUSED; return w->lang; }
FN(k_GetACP) { UNUSED; return 1252; }
FN(k_GetProfileIntW) { UNUSED; return a[2]; }
FN(k_GetProfileStringW) { wchar16 t[256]; int n = qw_rd_wstr(w, a[2], t, 256); qw_wr_wstr(w, a[3], t, (int)a[4]); return (uint32_t)n; }
FN(k_GlobalAlloc) { return qw_alloc(w, a[1] ? a[1] : 1); }
FN(k_LocalAlloc) { return qw_alloc(w, a[1] ? a[1] : 1); }
FN(k_GlobalFree) { qw_free(w, a[0]); return 0; }
FN(k_GlobalLock) { UNUSED; return a[0]; }
FN(k_GlobalUnlock) { UNUSED; return 1; }
FN(k_GlobalSize) { return qw_size(w, a[0]); }
FN(k_LocalReAlloc) { uint32_t b[2]; b[0] = a[0]; b[1] = a[1]; return m_realloc(w, b); }
FN(k_HeapCreate) { UNUSED; return 0x00150000u; }
FN(k_GetProcessHeap) { UNUSED; return 0x00150000u; }
/* HEAP_ZERO_MEMORY (8): the block, or what a reallocation adds, reads as zero (calloc in Wine's
   ucrtbase counts on it; a reused block holds old data) */
static void zero_guest(qwin *w, uint32_t p, uint32_t n)
{
    static const uint8_t z[4096];
    uint32_t k;
    for (k = 0; k < n; k += sizeof(z)) x86_write_mem(C, p + k, z, n - k < sizeof(z) ? n - k : (uint32_t)sizeof(z));
}
FN(k_HeapAlloc) { uint32_t p = qw_alloc(w, a[2]); if (p && (a[1] & 8u)) zero_guest(w, p, qw_size(w, p) > a[2] ? qw_size(w, p) : a[2]); return p; }
FN(k_HeapFree) { qw_free(w, a[2]); return 1; }
FN(k_HeapReAlloc) {
    uint32_t b[2], old = (a[1] & 8u) && a[2] ? qw_size(w, a[2]) : 0, p;
    b[0] = a[2]; b[1] = a[3];
    p = m_realloc(w, b);
    if (p && (a[1] & 8u) && a[3] > old) zero_guest(w, p + old, a[3] - old);
    return p;
}
FN(k_HeapSize) { return qw_size(w, a[2]); }
/* Allocations VirtualAlloc made from the heap, so that MEM_RELEASE gives them back: Gish's
   setup runtime takes and releases 200 KB blocks thousands of times. */
static struct va { uint32_t ret, raw; } *g_va;
static int g_nva, g_cva;
static uint32_t va_note(qwin *w, uint32_t raw, uint32_t align, uint32_t n)
{
    uint32_t ret, k;
    uint8_t z[4096];
    if (!raw) return 0;
    ret = (raw + align - 1u) & ~(align - 1u);
    memset(z, 0, sizeof(z));                     /* committed pages read as zero, also when the heap reuses a block */
    for (k = 0; k < n; k += sizeof(z)) x86_write_mem(C, ret + k, z, n - k < sizeof(z) ? n - k : (uint32_t)sizeof(z));
    if (g_nva == g_cva) { int nc = g_cva ? g_cva * 2 : 256; struct va *p = (struct va *)realloc(g_va, (size_t)nc * sizeof(*p)); if (!p) return ret; g_va = p; g_cva = nc; }
    g_va[g_nva].ret = ret; g_va[g_nva].raw = raw; g_nva++;
    return ret;
}
FN(k_VirtualAlloc) {
    uint32_t n = (a[1] + 0xFFFu) & ~0xFFFu;
    /* Reserve first, commit page by page later: a commit inside memory the program already got
       is that memory. The heap of Microsoft's C runtime works this way. */
    if (a[0] && x86_is_mapped(C, a[0]) && (!n || x86_is_mapped(C, a[0] + n - 1u))) return a[0] & ~0xFFFu;
    /* An address that is free is the program's to have, as under Windows: Sonic & Knuckles asks
       for fixed ones and then uses them without looking at the answer. A reservation starts on
       a 64 KB boundary. */
    if (a[0] && a[0] < QW_HEAP_BASE && !x86_is_mapped(C, a[0])) {
        uint32_t from = (a[2] & 0x2000u) ? a[0] & ~0xFFFFu : a[0] & ~0xFFFu, len = (a[0] + n - from + 0xFFFu) & ~0xFFFu;
        if (x86_map(C, from, len, 1)) return from;
    }
    /* A reservation starts on a 64 KB boundary, as under Windows. Delphi's heap commits and
       decommits 16 KB units counted from the address: from 10002000 it left 8 KB of old data
       committed and later read it as a block header (the Inno Setup of islepro). */
    if (!a[0] && (a[2] & 0x2000u)) return va_note(w, qw_alloc(w, n + 0x10000), 0x10000u, n);
    return va_note(w, qw_alloc(w, n + 0x1000), 0x1000u, n);
}
/* Decommitted pages come back zero when they are committed again, and Delphi's heap counts on it.
   Nothing is unmapped: a later commit there is what VirtualAlloc above answers. MEM_RELEASE of a
   whole allocation gives its memory back to the heap. */
FN(k_VirtualFree) {
    if ((a[2] & 0x4000u) && qw_in_file_view(a[0])) { w->last_error = 87; return 0; }   /* not for file views */
    if (a[2] & 0x4000u) {               /* MEM_DECOMMIT */
        uint32_t i, from = a[0] & ~0xFFFu, n = (a[1] + (a[0] & 0xFFFu) + 0xFFFu) & ~0xFFFu;
        if (x86_is_mapped(C, from) && n && x86_is_mapped(C, from + n - 1u)) for (i = 0; i < n; i += 4u) WR32(from + i, 0);
    }
    if ((a[2] & 0x8000u) && a[0]) {     /* MEM_RELEASE */
        int i;
        for (i = g_nva - 1; i >= 0; i--) if (g_va[i].ret == a[0]) { qw_free(w, g_va[i].raw); g_va[i] = g_va[--g_nva]; break; }
    }
    return 1;
}
FN(k_VirtualProtect) { if (a[3]) WR32(a[3], 0x04); UNUSED; return 1; }
/* MEMORY_BASIC_INFORMATION {BaseAddress, AllocationBase, AllocationProtect, RegionSize, State,
 * Protect, Type}.  The program's image is one allocation (code walkers such as Inno Setup's
 * loader step through it while AllocationBase stays the same); other mapped pages are
 * committed read/write, unmapped ones free.  The region runs over pages of the same kind. */
FN(k_VirtualQuery) {
    uint32_t p = a[0] & ~0xFFFu, i, q, end, img = 0, m;
    if (!a[1] || a[2] < 28) { w->last_error = 24; return 0; }
    if (p >= QW_THUNK_BASE && p < QW_THUNK_BASE + 0x01000000u) {      /* API entry points: execute/read */
        WR32(a[1], p); WR32(a[1] + 4, QW_THUNK_BASE); WR32(a[1] + 8, 0x20); WR32(a[1] + 12, QW_THUNK_BASE + 0x01000000u - p);
        WR32(a[1] + 16, 0x1000); WR32(a[1] + 20, 0x20); WR32(a[1] + 24, 0x1000000u);
        return 28;
    }
    if (w->image_size && p - w->image_base < w->image_size) { img = 1; end = w->image_base + w->image_size; }
    else end = p + 0x01000000u;
    m = x86_is_mapped(C, p);
    for (q = p + 0x1000u; q < end && q > p && x86_is_mapped(C, q) == m; q += 0x1000u) {
        if (!img && w->image_size && q == w->image_base) break;
        if (q >= QW_THUNK_BASE && q < QW_THUNK_BASE + 0x01000000u) break;
    }
    for (i = 0; i < 28; i += 4) WR32(a[1] + i, 0);
    WR32(a[1], p); WR32(a[1] + 12, q - p);
    if (m || img) {
        uint32_t base = p;
        /* AllocationBase: where the mapped block starts (CRTs find their stack limit from it) */
        if (!img) while (base >= 0x1000u && p - base < 0x04000000u && x86_is_mapped(C, base - 0x1000u)
                         && !(w->image_size && base - 0x1000u - w->image_base < w->image_size)
                         && !(base - 0x1000u >= QW_THUNK_BASE && base - 0x1000u < QW_THUNK_BASE + 0x01000000u)) base -= 0x1000u;
        WR32(a[1] + 4, img ? w->image_base : base); WR32(a[1] + 8, img ? 0x80 : 0x04);
        WR32(a[1] + 16, 0x1000u); WR32(a[1] + 20, 0x04); WR32(a[1] + 24, img ? 0x1000000u : 0x20000u);
    } else WR32(a[1] + 16, 0x10000u), WR32(a[1] + 20, 0x01);                  /* MEM_FREE, PAGE_NOACCESS */
    return 28;
}
FN(k_lstrlenW) { return a[0] ? m_wcslen(w, a) : 0; }
FN(k_lstrlenA) { return a[0] ? m_strlen(w, a) : 0; }
FN(k_lstrcpyW) { return m_wcscpy(w, a); }
FN(k_lstrcpyA) { return m_strcpy(w, a); }
FN(k_lstrcatW) { return m_wcscat(w, a); }
FN(k_lstrcmpW) { return m_wcscmp(w, a); }
FN(k_lstrcmpiW) { return m_wcsicmp(w, a); }
FN(k_lstrcpynW) {
    uint32_t i;
    if (!a[2]) return a[0];
    for (i = 0; i + 1 < a[2]; i++) { uint16_t ch = x86_rd16(C, a[1] + i * 2); if (!ch) break; x86_wr16(C, a[0] + i * 2, ch); }
    x86_wr16(C, a[0] + i * 2, 0);
    return a[0];
}
FN(k_MultiByteToWideChar) {
    if (w->trace && a[2]) { char t[200]; qw_rd_str(w, a[2], t, sizeof(t)); qw_log(w, "   MultiByteToWideChar \"%s\"", t); }
    int32_t n = (int32_t)a[3];
    uint32_t i, cnt = 0;
    if (n < 0) { n = 0; while (x86_rd8(C, a[2] + (uint32_t)n)) n++; n++; }
    for (i = 0; i < (uint32_t)n; i++) { if (a[5] && cnt < a[5]) x86_wr16(C, a[4] + cnt * 2, x86_rd8(C, a[2] + i)); cnt++; }
    return a[5] && cnt > a[5] ? 0 : cnt;
}
FN(k_WideCharToMultiByte) {
    int32_t n = (int32_t)a[3];
    uint32_t i, cnt = 0;
    if (n < 0) { n = 0; while (x86_rd16(C, a[2] + (uint32_t)n * 2)) n++; n++; }
    for (i = 0; i < (uint32_t)n; i++) { uint16_t ch = x86_rd16(C, a[2] + i * 2); if (a[5] && cnt < a[5]) x86_wr8(C, a[4] + cnt, ch < 256 ? (uint8_t)ch : '?'); cnt++; }
    return a[5] && cnt > a[5] ? 0 : cnt;
}
FN(k_GetEnvironmentVariableA) { UNUSED; return 0; }
FN(k_GetEnvironmentVariableW) { UNUSED; return 0; }
/* A Delphi exception (0EEDFADE) carries its object as the second parameter; the object's
   message string follows the class pointer. Logged so an unhandled one says what it was. */
static void delphi_exc_log(qwin *w, uint32_t rec)
{
    uint32_t obj, msg, i;
    char buf[200];
    if (RD32(rec) != 0x0EEDFADEu || RD32(rec + 16) < 2) return;
    obj = RD32(rec + 24);
    if (!obj || !x86_is_mapped(C, obj + 4)) return;
    msg = RD32(obj + 4);
    if (!msg || !x86_is_mapped(C, msg)) return;
    for (i = 0; i < sizeof buf - 1 && x86_rd8(C, msg + i); i++) buf[i] = (char)x86_rd8(C, msg + i);
    buf[i] = 0;
    qw_log(w, "  Delphi exception: %s", buf);
}
FN(k_SetUnhandledExceptionFilter) { uint32_t o = w->unhandled_filter; w->unhandled_filter = a[0]; return o; }
FN(k_UnhandledExceptionFilter) {
    uint32_t rec = RD32(a[0]), r;
    if (w->unhandled_filter && (r = qw_call(w, w->unhandled_filter, 1, a[0], 0, 0, 0)) != 0) return r;
    qw_log(w, "unhandled exception %08x at %08x", RD32(rec), RD32(rec + 12));
    delphi_exc_log(w, rec);
    return 1;
}
FN(k_TlsAlloc) { static uint32_t n; UNUSED; return n < 64 ? n++ : 0xFFFFFFFFu; }
FN(k_TlsGetValue) { return a[0] < 64 ? RD32(QW_TEB + 0xE10 + a[0] * 4) : 0; }
FN(k_TlsSetValue) { if (a[0] < 64) WR32(QW_TEB + 0xE10 + a[0] * 4, a[1]); return 1; }
FN(k_GetStdHandle) { UNUSED; return 0x10 + (a[0] & 0xFF); }
FN(k_WriteFile) {
    uint32_t i;
    for (i = 0; i < a[2]; i++) fputc(x86_rd8(C, a[1] + i), a[0] == 0x10 + 0xF4 ? stderr : stdout);
    if (a[3]) WR32(a[3], a[2]);
    return 1;
}
FN(k_OutputDebugStringA) { char b[512]; qw_rd_str(w, a[0], b, 512); if (w->verbose) qw_log(w, "debug: %s", b); return 0; }
FN(k_OutputDebugStringW) { wchar16 t[512]; char b[512]; qw_rd_wstr(w, a[0], t, 512); w2a(b, t, 512); if (w->verbose) qw_log(w, "debug: %s", b); return 0; }
FN(k_IsDebuggerPresent) { UNUSED; return 0; }
FN(k_GetSystemInfo) {
    uint32_t i;
    for (i = 0; i < 36; i += 4) WR32(a[0] + i, 0);
    WR32(a[0] + 4, 0x1000); WR32(a[0] + 8, 0x10000); WR32(a[0] + 12, 0x7FFEFFFF); WR32(a[0] + 16, 1); WR32(a[0] + 20, 1);
    WR32(a[0] + 24, 586); WR32(a[0] + 28, 0x10000); x86_wr16(C, a[0] + 32, 6);
    return 0;
}
/* Structured exceptions, as far as software raises them. The record and the context lie on the
 * guest stack below the raiser. A handler runs as plain guest code and returns to a thunk: it may
 * also never return, as a C++ catch does, so nothing on the host side may wait for it. */
#define SEH_CTX   0x50u                    /* the CONTEXT follows the EXCEPTION_RECORD */
#define SEH_PTRS  (SEH_CTX + 0x2CCu)       /* EXCEPTION_POINTERS */
#define SEH_BLOCK (SEH_PTRS + 8u)
#define SEH_NONE  0xFFFFFFFFu
#define SEH_RESERVE (SEH_BLOCK + 0x100u)   /* stays free below the raiser's stack pointer */
void qw_api_jump(void);
uint32_t qw_thread_current_teb(void);

static const struct { uint8_t reg; uint8_t off; } seh_regs[] = {
    { X86_EDI, 0x9C }, { X86_ESI, 0xA0 }, { X86_EBX, 0xA4 }, { X86_EDX, 0xA8 }, { X86_ECX, 0xAC }, { X86_EAX, 0xB0 }, { X86_EBP, 0xB4 }, { X86_ESP, 0xC4 }
};

static void seh_resume(qwin *w, uint32_t ctx)
{
    x86cpu *c = &w->cpu;
    size_t i;
    for (i = 0; i < sizeof(seh_regs) / sizeof(seh_regs[0]); i++) c->r[seh_regs[i].reg] = RD32(ctx + seh_regs[i].off);
    c->eip = RD32(ctx + 0xB8);
}

/* QRX_FAULT_DUMP=file: the 4 KiB around the faulting code and the CONTEXT's registers (edi esi ebx
   edx ecx eax ebp eip), for following unpackers: file.N for the first 16 exceptions, file for the
   unhandled one */
static void fault_dump(qwin *w, uint32_t rec, int n)
{
    x86cpu *c = &w->cpu;
    const char *fn = getenv("QRX_FAULT_DUMP");
    char name[512];
    FILE *f;
    uint32_t at = RD32(rec + 12) & ~0x7FFu, i, ctx = rec + SEH_CTX;
    if (!fn || n > 16) return;
    if (n > 0) snprintf(name, sizeof(name), "%s.%d", fn, n); else snprintf(name, sizeof(name), "%s", fn);
    f = fopen(name, "wb");
    if (!f) return;
    fwrite(&at, 4, 1, f);
    for (i = 0; i < 0x1000u; i++) fputc(x86_is_mapped(c, at + i) ? x86_rd8(c, at + i) : 0, f);
    for (i = 0; i < 8; i++) { uint32_t v = RD32(ctx + 0x9C + i * 4); fwrite(&v, 4, 1, f); }
    fclose(f);
    {   /* QRX_FAULT_MEM=addr,len: that guest memory too, as file.mem (unpacked code, the stack) */
        const char *e = getenv("QRX_FAULT_MEM");
        if (e && n == 0) {
            char *q;
            uint32_t a0 = (uint32_t)strtoul(e, &q, 16), len = *q == ',' ? (uint32_t)strtoul(q + 1, NULL, 16) : 0x1000u;
            snprintf(name, sizeof(name), "%s.mem", fn);
            if ((f = fopen(name, "wb")) != NULL) {
                for (i = 0; i < len; i++) fputc(x86_is_mapped(c, a0 + i) ? x86_rd8(c, a0 + i) : 0, f);
                fclose(f);
            }
        }
    }
}
static void seh_unhandled(qwin *w, uint32_t rec)
{
    x86cpu *c = &w->cpu;
    uint32_t ptrs = rec + SEH_PTRS;
    static int in_filter;                 /* a fault inside the filter itself: no second call (host stack) */
    c->r[X86_ESP] = rec - 0x20u;
    if (w->unhandled_filter && !in_filter) {
        uint32_t r;
        in_filter = 1; r = qw_call(w, w->unhandled_filter, 1, ptrs, 0, 0, 0); in_filter = 0;
        if (r == SEH_NONE && !w->exiting) { seh_resume(w, rec + SEH_CTX); return; }
    }
    qw_log(w, "unhandled exception %08x at %08x", RD32(rec), RD32(rec + 12));
    delphi_exc_log(w, rec);
    fault_dump(w, rec, 0);
    w->exit_code = RD32(rec);
    w->exiting = 1;
}

/* Vectored exception handlers (AddVectoredExceptionHandler): asked before the frame chain,
 * first to last; EXCEPTION_CONTINUE_EXECUTION (-1) resumes with the context they leave. Mono
 * takes its null reference checks from them. */
static uint32_t g_veh[16];
static int g_nveh;
FN(k_AddVectoredExceptionHandler) {
    int i;
    UNUSED;
    if (!a[1] || g_nveh >= 16) return 0;
    if (a[0]) { for (i = g_nveh; i > 0; i--) g_veh[i] = g_veh[i - 1]; g_veh[0] = a[1]; }
    else g_veh[g_nveh] = a[1];
    g_nveh++;
    return a[1];
}
FN(k_RemoveVectoredExceptionHandler) {
    int i;
    UNUSED;
    for (i = 0; i < g_nveh; i++) if (g_veh[i] == a[0]) { for (; i + 1 < g_nveh; i++) g_veh[i] = g_veh[i + 1]; g_nveh--; return 1; }
    return 0;
}
static int seh_vectored(qwin *w, uint32_t rec)
{
    static int depth;
    int i;
    if (!g_nveh || depth > 2) return 0;
    for (i = 0; i < g_nveh; i++) {
        uint32_t r;
        w->cpu.r[X86_ESP] = rec - 0x20u;
        depth++; r = qw_call(w, g_veh[i], 1, rec + SEH_PTRS, 0, 0, 0); depth--;
        if (w->exiting) return 1;
        if (r == 0xFFFFFFFFu) { seh_resume(w, rec + SEH_CTX); return 1; }
    }
    return 0;
}
static void seh_dispatch(qwin *w, uint32_t rec, uint32_t frame)
{
    x86cpu *c = &w->cpu;
    uint32_t guard = rec - 8u, sp = guard - 0x14u, teb = qw_thread_current_teb();
    if (!frame || frame == SEH_NONE) { seh_unhandled(w, rec); return; }
    /* As Windows does, a frame of its own is on the chain while the handler runs. The C++ runtime
       counts on it: it takes the head of the chain, unwinds, and links that head in again. */
    WR32(guard, RD32(teb)); WR32(guard + 4, qw_thunk(w, "kernel32", "QrxSehGuard")); WR32(teb, guard);
    WR32(sp, qw_thunk(w, "kernel32", "QrxSehReturn"));
    WR32(sp + 4, rec); WR32(sp + 8, frame); WR32(sp + 12, rec + SEH_CTX); WR32(sp + 16, 0);
    WR32(rec + SEH_BLOCK, frame);       /* for the return: a handler may pop its arguments (stdcall) */
    c->r[X86_ESP] = sp;
    c->eip = RD32(frame + 4);
}

/* ---- more of msvcrt, for MFC42 and programs of its time (single-byte code page 1252, so the
 * _mbs functions are the str ones; time functions in UTC, QRX has no time zone) */
static uint32_t call_hle(qwin *w, const char *dll, const char *name, uint32_t *a)
{
    const qhle *e = qw_find_hle(dll, name);
    return e ? e->fn(w, a) : 0;
}
#define FWD(fn, dll, target) FN(fn) { return call_hle(w, dll, target, a); }
FWD(m_mbschr, "msvcrt", "strchr")
FWD(m_mbsrchr, "msvcrt", "strrchr")
FWD(m_mbsstr, "msvcrt", "strstr")
FWD(m_mbscmp, "msvcrt", "strcmp")
FWD(m_mbsicmp, "msvcrt", "_stricmp")
FWD(m_mbsnbcmp, "msvcrt", "strncmp")
FWD(m_mbsnbicmp, "msvcrt", "_strnicmp")
FWD(m_mbscspn, "msvcrt", "strcspn")
FWD(m_mbsrev, "msvcrt", "_strrev")
FWD(m_mbslwr, "msvcrt", "_strlwr")
FWD(m_mbsupr, "msvcrt", "_strupr")
FWD(m_itoa, "msvcrt", "_ltoa")
FWD(m_atol, "msvcrt", "atoi")
FWD(m_ismbcdigit, "msvcrt", "isdigit")
FWD(m_ismbcspace, "msvcrt", "isspace")
FWD(m_terminate, "msvcrt", "abort")
FWD(m_beginthreadex, "kernel32", "CreateThread")     /* same arguments, same stdcall start routine */
FWD(m_endthreadex, "kernel32", "ExitThread")
/* _beginthread(start, stack, arg): a thread whose cdecl start routine takes arg (the stack it
   leaves is the thread's own end) */
FN(m_beginthread) { uint32_t b[6]; b[0] = 0; b[1] = a[1]; b[2] = a[0]; b[3] = a[2]; b[4] = 0; b[5] = 0; return call_hle(w, "kernel32", "CreateThread", b); }
FN(m_endthread) { uint32_t b[1]; b[0] = 0; return call_hle(w, "kernel32", "ExitThread", b); }
FN(m_mbsinc) { (void)w; return a[0] + 1; }
FN(m_mbsdec) { (void)w; return a[1] > a[0] ? a[1] - 1 : 0; }
FN(m_mbclen) { UNUSED; return 1; }
FN(m_abs) { int32_t v = (int32_t)a[0]; (void)w; return (uint32_t)(v < 0 ? -v : v); }
static int in_set(qwin *w, uint32_t set, uint8_t ch)
{
    uint8_t c;
    for (; (c = x86_rd8(C, set)) != 0; set++) if (c == ch) return 1;
    return 0;
}
FN(m_mbsspn) { uint32_t p = a[0]; uint8_t c; while ((c = x86_rd8(C, p)) && in_set(w, a[1], c)) p++; return p - a[0]; }
FN(m_mbspbrk) { uint32_t p = a[0]; uint8_t c; for (; (c = x86_rd8(C, p)) != 0; p++) if (in_set(w, a[1], c)) return p; return 0; }
FN(m_strtod) {
    char b[512], *end;
    double v;
    qw_rd_str(w, a[0], b, sizeof(b));
    v = qf_strtod(b, &end);
    if (a[1]) WR32(a[1], a[0] + (uint32_t)(end - b));
    return retd(w, v);
}
FN(m_purecall) {
    qw_log(w, "pure virtual function call (_purecall)");
    C->fault = X86_FAULT_HOST;
    snprintf(C->fault_msg, sizeof(C->fault_msg), "pure virtual function call");
    C->fault_eip = C->cur_eip;
    return 0;
}
FN(m_expand) { UNUSED; return 0; }                 /* cannot grow in place: NULL, as allowed */
FN(m_type_info_dtor) { UNUSED; return 0; }        /* thiscall, nothing to free */
static uint32_t g_doserrno, g_pargc, g_pargv, g_mbctype;
FN(m_doserrno) { (void)a; if (!g_doserrno) g_doserrno = qw_data(w, 4); return g_doserrno; }
FN(m_p_argc) { (void)a; build_args(w); if (!g_pargc) { g_pargc = qw_data(w, 4); WR32(g_pargc, g_argc); } return g_pargc; }
FN(m_p_argv) { (void)a; build_args(w); if (!g_pargv) { g_pargv = qw_data(w, 4); WR32(g_pargv, g_argv); } return g_pargv; }
FN(m_p_mbctype) { (void)a; if (!g_mbctype) g_mbctype = qw_data(w, 260); return g_mbctype; }   /* no lead bytes */
/* _splitpath(path, drive, dir, fname, ext) */
FN(m_splitpath) {
    char p[600], *s, *slash, *dot;
    const char *dir_end;
    size_t n;
    qw_rd_str(w, a[0], p, sizeof(p));
    s = p;
    if (a[1]) { if (isalpha((unsigned char)s[0]) && s[1] == ':') { x86_wr8(C, a[1], (uint8_t)s[0]); x86_wr8(C, a[1] + 1, ':'); x86_wr8(C, a[1] + 2, 0); } else x86_wr8(C, a[1], 0); }
    if (isalpha((unsigned char)s[0]) && s[1] == ':') s += 2;
    slash = NULL;
    for (char *q = s; *q; q++) if (*q == '\\' || *q == '/') slash = q;
    dir_end = slash ? slash + 1 : s;
    if (a[2]) { n = (size_t)(dir_end - s); for (size_t i = 0; i < n; i++) x86_wr8(C, a[2] + (uint32_t)i, (uint8_t)s[i]); x86_wr8(C, a[2] + (uint32_t)n, 0); }
    dot = strrchr(dir_end, '.');
    n = dot ? (size_t)(dot - dir_end) : strlen(dir_end);
    if (a[3]) { for (size_t i = 0; i < n; i++) x86_wr8(C, a[3] + (uint32_t)i, (uint8_t)dir_end[i]); x86_wr8(C, a[3] + (uint32_t)n, 0); }
    if (a[4]) { const char *e = dot ? dot : ""; size_t i; for (i = 0; e[i]; i++) x86_wr8(C, a[4] + (uint32_t)i, (uint8_t)e[i]); x86_wr8(C, a[4] + (uint32_t)i, 0); }
    return 0;
}
/* _fullpath(buffer, path, max) through GetFullPathNameA; a NULL buffer gets one from the heap */
FN(m_fullpath) {
    uint32_t b[16], buf = a[0], max = a[0] ? a[2] : 260u, r;
    memset(b, 0, sizeof(b));
    if (!buf) buf = qw_alloc(w, max);
    b[0] = a[1]; b[1] = max; b[2] = buf; b[3] = 0;
    r = call_hle(w, "kernel32", "GetFullPathNameA", b);
    return r && r < max ? buf : 0;
}
/* struct tm: sec min hour mday mon year wday yday isdst (ints) */
static uint32_t g_tm;
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
static void tm_write(qwin *w, uint32_t at, int64_t t)
{
    int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400, sec = t - days * 86400, z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
    WR32(at, (uint32_t)(sec % 60)); WR32(at + 4, (uint32_t)(sec / 60 % 60)); WR32(at + 8, (uint32_t)(sec / 3600));
    WR32(at + 12, d); WR32(at + 16, m - 1); WR32(at + 20, (uint32_t)(y - 1900));
    WR32(at + 24, (uint32_t)((days % 7 + 11) % 7));                 /* 1970-01-01 was a Thursday */
    WR32(at + 28, (uint32_t)(days - days_from_civil(y, 1, 1)));
    WR32(at + 32, 0);
}
FN(m_gmtime) {                                     /* (time_t *) -> static struct tm */
    if (!a[0]) return 0;
    if (!g_tm) g_tm = qw_data(w, 36);
    tm_write(w, g_tm, (int64_t)(int32_t)RD32(a[0]));
    return g_tm;
}
FN(m_mktime) {                                     /* normalises the struct, UTC */
    int64_t y = 1900 + (int32_t)RD32(a[0] + 20), mon = (int32_t)RD32(a[0] + 16), t;
    y += mon >= 0 ? mon / 12 : (mon - 11) / 12;
    mon = ((mon % 12) + 12) % 12;
    t = days_from_civil(y, (unsigned)mon + 1, 1) + (int32_t)RD32(a[0] + 12) - 1;
    t = t * 86400 + (int64_t)(int32_t)RD32(a[0] + 8) * 3600 + (int64_t)(int32_t)RD32(a[0] + 4) * 60 + (int32_t)RD32(a[0]);
    if (t < 0 || t > 0x7FFFFFFF) return 0xFFFFFFFFu;
    tm_write(w, a[0], t);
    return (uint32_t)t;
}
FN(m_strftime) {                                   /* (buf, max, format, tm) in the "C" locale */
    char f[256], out[512];
    struct tm t;
    size_t n, i;
    memset(&t, 0, sizeof(t));
    qw_rd_str(w, a[2], f, sizeof(f));
    t.tm_sec = (int32_t)RD32(a[3]); t.tm_min = (int32_t)RD32(a[3] + 4); t.tm_hour = (int32_t)RD32(a[3] + 8);
    t.tm_mday = (int32_t)RD32(a[3] + 12); t.tm_mon = (int32_t)RD32(a[3] + 16); t.tm_year = (int32_t)RD32(a[3] + 20);
    t.tm_wday = (int32_t)RD32(a[3] + 24); t.tm_yday = (int32_t)RD32(a[3] + 28); t.tm_isdst = 0;
    n = strftime(out, sizeof(out), f, &t);
    if (!n || n >= a[1]) { if (a[1]) x86_wr8(C, a[0], 0); return 0; }
    for (i = 0; i <= n; i++) x86_wr8(C, a[0] + (uint32_t)i, (uint8_t)out[i]);
    return (uint32_t)n;
}
/* 64-bit time_t forms (Visual C++ 2005 and later, as mingw's msvcrt-os). QRX is UTC, so
 * _localtime64 == _gmtime64. The value is returned in EDX:EAX for the 32-bit ABI, and the x64
 * bridge zero-extends the 32-bit return into RAX (the time fits in 32 bits until 2038). */
FN(m_gmtime64) {                                   /* (const __time64_t *) -> static struct tm */
    if (!a[0]) return 0;
    if (!g_tm) g_tm = qw_data(w, 36);
    tm_write(w, g_tm, (int64_t)((uint64_t)RD32(a[0]) | ((uint64_t)RD32(a[0] + 4) << 32)));
    return g_tm;
}
FN(m_time64) {                                     /* (__time64_t *) -> __time64_t by value */
    uint64_t t = (uint64_t)time(NULL);
    if (a[0]) { WR32(a[0], (uint32_t)t); WR32(a[0] + 4, (uint32_t)(t >> 32)); }
    C->r[X86_EDX] = (uint32_t)(t >> 32);
    return (uint32_t)t;
}
FN(m_mktime64) {                                   /* normalises the struct, UTC, 64-bit result */
    int64_t y = 1900 + (int32_t)RD32(a[0] + 20), mon = (int32_t)RD32(a[0] + 16), t;
    y += mon >= 0 ? mon / 12 : (mon - 11) / 12;
    mon = ((mon % 12) + 12) % 12;
    t = days_from_civil(y, (unsigned)mon + 1, 1) + (int32_t)RD32(a[0] + 12) - 1;
    t = t * 86400 + (int64_t)(int32_t)RD32(a[0] + 8) * 3600 + (int64_t)(int32_t)RD32(a[0] + 4) * 60 + (int32_t)RD32(a[0]);
    if (t < 0) { C->r[X86_EDX] = 0xFFFFFFFFu; return 0xFFFFFFFFu; }
    tm_write(w, a[0], t);
    C->r[X86_EDX] = (uint32_t)((uint64_t)t >> 32);
    return (uint32_t)t;
}

/* _EH_prolog of the Visual C++ runtime (eax = the function's EH handler): builds the frame that
 * MSVC's code would, so it cannot return like a function. As the runtime's own code:
 *   push -1; push eax; push fs:[0]; mov fs:[0],esp; ebp saved over the return address,
 *   ebp = its slot, esp 12 lower, eax = the return address, on at the return address. */
FN(m_EH_prolog) {
    x86cpu *c = &w->cpu;
    uint32_t s = c->r[X86_ESP], ret = RD32(s), teb = qw_thread_current_teb();
    (void)a;
    WR32(s - 4, 0xFFFFFFFFu);
    WR32(s - 8, c->r[X86_EAX]);
    WR32(s - 12, RD32(teb));
    WR32(teb, s - 12);
    WR32(s, c->r[X86_EBP]);
    c->r[X86_EBP] = s;
    c->r[X86_ESP] = s - 12;
    c->r[X86_EAX] = ret;
    c->eip = ret;
    qw_api_jump();
    return ret;
}
FN(k_RaiseException) {
    x86cpu *c = &w->cpu;
    uint32_t sp = c->r[X86_ESP], rec = (sp - SEH_RESERVE) & ~3u, ctx = rec + SEH_CTX, n = a[2] > 15u ? 15u : a[2], i;
    if (w->verbose && a[0] == 0xE06D7363u && n >= 3) {
        /* a C++ throw: [1] the object, [2] its ThrowInfo -> catchable types -> type name */
        uint32_t obj = RD32(a[3] + 4), ti = RD32(a[3] + 8), cta = ti ? RD32(ti + 12) : 0;
        uint32_t ct = cta ? RD32(cta + 4) : 0, td = ct ? RD32(ct + 4) : 0;
        char tn[64] = "?", os[64] = "";
        if (td) qw_rd_str(w, td + 8, tn, sizeof(tn));
        if (obj) {
            /* a thrown pointer (".PAV..."): the first text in the object it points to */
            uint32_t p0 = RD32(obj), k;
            if (tn[0] == '.' && tn[1] == 'P' && p0 > 0x10000u)
                for (k = 4; k < 0x240; k++) {
                    uint8_t ch = (uint8_t)x86_rd8(C, p0 + k);
                    if (ch >= 32 && ch < 127 && x86_rd8(C, p0 + k + 1) >= 32 && x86_rd8(C, p0 + k + 2) >= 32) { qw_rd_str(w, p0 + k, os, sizeof(os)); break; }
                }
        }
        qw_log(w, "C++ throw %s from %08x (object %08x: %08x %08x \"%s\")", tn, RD32(c->r[X86_EBP] + 4), obj,
               obj ? RD32(obj) : 0, obj ? RD32(obj + 4) : 0, os);
    }
    for (i = 0; i < SEH_BLOCK; i += 4) WR32(rec + i, 0);
    WR32(rec, a[0]); WR32(rec + 4, a[1] & 1u); WR32(rec + 12, RD32(sp)); WR32(rec + 16, n);
    for (i = 0; i < n; i++) WR32(rec + 20 + i * 4, RD32(a[3] + i * 4));
    WR32(ctx, 0x10007u);
    for (i = 0; i < sizeof(seh_regs) / sizeof(seh_regs[0]); i++) WR32(ctx + seh_regs[i].off, c->r[seh_regs[i].reg]);
    WR32(ctx + 0xC4, sp + 20);          /* as after the return of this stdcall function */
    WR32(ctx + 0xB8, RD32(sp));
    WR32(ctx + 0xC0, c->eflags);
    WR32(rec + SEH_PTRS, rec); WR32(rec + SEH_PTRS + 4, ctx);
    if (!seh_vectored(w, rec)) seh_dispatch(w, rec, RD32(qw_thread_current_teb()));
    qw_api_jump();
    return 0;
}

/* A fault of the CPU (an access to unmapped memory, a division by zero) goes to the program's
   exception handlers as on Windows, when it has any. Hellbender and Monster Truck Madness probe the
   VGA window at 0xA0000 inside __try and take the __except branch on NT. 1: dispatched. */
int qw_seh_cpu_fault(qwin *w)
{
    x86cpu *c = &w->cpu;
    uint32_t teb = qw_thread_current_teb(), head, sp, rec, ctx, code, i;
    uint32_t eip = c->fault_eip, info0 = 0, info1 = 0, ninfo = 0;
    if (!teb) return 0;
    switch (c->fault) {
    case X86_FAULT_PAGE: code = 0xC0000005u; ninfo = 2; info0 = strstr(c->fault_msg, "write") ? 1u : 0u; info1 = c->fault_addr; break;
    case X86_FAULT_DE: code = 0xC0000094u; break;                      /* INT_DIVIDE_BY_ZERO */
    case X86_FAULT_INT3: code = 0x80000003u; ninfo = 1; break;          /* BREAKPOINT: eip on the CC */
    case X86_FAULT_UD: if (strcmp(c->fault_msg, "UD2")) return 0; code = 0xC000001Du; break;   /* ILLEGAL_INSTRUCTION */
    case X86_FAULT_GP:
        if (strstr(c->fault_msg, "HLT")) { code = 0xC0000096u; break; }  /* PRIVILEGED_INSTRUCTION */
        if (!strstr(c->fault_msg, "software interrupt")) return 0;
        /* INT n from user mode: INT 3 (CD 03) is a breakpoint whose eip the kernel puts one byte
           back, on the 03 (packers test exactly that); any other vector is an access violation */
        if (x86_is_mapped(c, eip + 1) && x86_rd8(c, eip + 1) == 3) { code = 0x80000003u; eip++; ninfo = 1; }
        else { code = 0xC0000005u; ninfo = 2; info0 = 0; info1 = 0xFFFFFFFFu; }
        break;
    default: return 0;
    }
    head = RD32(teb);
    /* no frame on the chain: Windows still asks the UnhandledExceptionFilter (protectors set one
       and raise on purpose; without a debugger the filter runs and resumes the program) */
    if ((!head || head == SEH_NONE) && !w->unhandled_filter && !g_nveh) return 0;
    sp = c->r[X86_ESP];
    rec = (sp - SEH_RESERVE) & ~3u; ctx = rec + SEH_CTX;
    if (!x86_is_mapped(c, rec) || !x86_is_mapped(c, rec + SEH_BLOCK)) return 0;
    c->fault = X86_OK; c->stop = 0;
    for (i = 0; i < SEH_BLOCK; i += 4) WR32(rec + i, 0);
    WR32(rec, code); WR32(rec + 12, eip);
    WR32(rec + 16, ninfo); WR32(rec + 20, info0); WR32(rec + 24, info1);
    WR32(ctx, 0x10007u);
    for (i = 0; i < sizeof(seh_regs) / sizeof(seh_regs[0]); i++) WR32(ctx + seh_regs[i].off, c->r[seh_regs[i].reg]);
    WR32(ctx + 0xC4, sp);
    WR32(ctx + 0xB8, eip);
    WR32(ctx + 0xC0, c->eflags);
    WR32(rec + SEH_PTRS, rec); WR32(rec + SEH_PTRS + 4, ctx);
    if (w->verbose) qw_log(w, "exception %08x at %08x (address %08x) goes to the program's handlers; esp %08x [esp] %08x %08x", code, c->fault_eip, c->fault_addr,
                           sp, x86_is_mapped(c, sp) ? RD32(sp) : 0, x86_is_mapped(c, sp + 4) ? RD32(sp + 4) : 0);
    { static int nd; fault_dump(w, rec, ++nd); }
    /* QRX_FAULT_STACK=n: n words of the stack, to find the callers */
    if (getenv("QRX_FAULT_STACK")) { int k, nw = atoi(getenv("QRX_FAULT_STACK")); for (k = 0; k < nw && x86_is_mapped(c, sp + 4u * (uint32_t)k); k += 8) qw_log(w, "  stack +%02x: %08x %08x %08x %08x %08x %08x %08x %08x", k * 4, RD32(sp + 4u * k), RD32(sp + 4u * k + 4), RD32(sp + 4u * k + 8), RD32(sp + 4u * k + 12), RD32(sp + 4u * k + 16), RD32(sp + 4u * k + 20), RD32(sp + 4u * k + 24), RD32(sp + 4u * k + 28)); }
    if (seh_vectored(w, rec)) return !w->exiting;
    if (!head || head == SEH_NONE) { seh_unhandled(w, rec); return !w->exiting; }
    seh_dispatch(w, rec, head);
    return !w->exiting;
}

/* A handler returned: [esp] is still its first argument. */
FN(k_SehReturn) {
    x86cpu *c = &w->cpu;
    uint32_t rec = RD32(c->r[X86_ESP]), frame = RD32(c->r[X86_ESP] + 4), g = RD32(qw_thread_current_teb());
    UNUSED;
    /* our guard frame is still the head of the chain: the record lies right above it, whatever the
       handler left on the stack (one declared stdcall pops its four arguments) */
    if (g && g != SEH_NONE && x86_is_mapped(c, g + 4) && RD32(g + 4) == qw_thunk(w, "kernel32", "QrxSehGuard") && g + 8u != rec) {
        if (w->verbose) qw_log(w, "exception handler returned with esp %08x, record %08x", c->r[X86_ESP], g + 8u);
        rec = g + 8u; frame = RD32(rec + SEH_BLOCK);
    }
    WR32(qw_thread_current_teb(), RD32(rec - 8u));
    if (c->r[X86_EAX] == 0) {            /* ExceptionContinueExecution */
        if (RD32(rec + 4) & 1u) seh_unhandled(w, rec);
        else seh_resume(w, rec + SEH_CTX);
    } else seh_dispatch(w, rec, RD32(frame));
    qw_api_jump();
    return c->r[X86_EAX];
}

FN(k_SehGuard) { UNUSED; return 1; }    /* ExceptionContinueSearch */

/* (TargetFrame, TargetIp, ExceptionRecord, ReturnValue): the handlers run again, to clean up. */
FN(k_RtlUnwind) {
    x86cpu *c = &w->cpu;
    uint32_t sp = c->r[X86_ESP], ret = RD32(sp), block = (sp - SEH_RESERVE) & ~3u, rec = a[2] ? a[2] : block, teb = qw_thread_current_teb(), frame, i;
    uint32_t keep[4];
    keep[0] = c->r[X86_EBX]; keep[1] = c->r[X86_ESI]; keep[2] = c->r[X86_EDI]; keep[3] = c->r[X86_EBP];
    for (i = 0; i < SEH_BLOCK; i += 4) WR32(block + i, 0);
    if (!a[2]) { WR32(rec, 0xC0000027u); WR32(rec + 12, ret); }      /* STATUS_UNWIND */
    WR32(rec + 4, RD32(rec + 4) | 2u | (a[0] && a[0] != SEH_NONE ? 0u : 4u));   /* UNWINDING, EXIT_UNWIND */
    c->r[X86_ESP] = block - 0x20u;
    for (frame = RD32(teb); frame && frame != SEH_NONE && frame != a[0]; frame = RD32(teb)) {
        qw_call(w, RD32(frame + 4), 4, rec, frame, block + SEH_CTX, 0);
        if (c->fault || w->exiting) return 0;
        WR32(teb, RD32(frame));
    }
    c->r[X86_EBX] = keep[0]; c->r[X86_ESI] = keep[1]; c->r[X86_EDI] = keep[2]; c->r[X86_EBP] = keep[3];
    c->r[X86_ESP] = sp + 20;
    c->r[X86_EAX] = a[3];
    c->eip = a[1] ? a[1] : ret;
    qw_api_jump();
    return a[3];
}
/* ---- C++ exceptions as MSVC builds them (Wine's cppexcept.c is the reference): _CxxThrowException
 * raises 0xE06D7363 with the object and its ThrowInfo; __CxxFrameHandler (EAX: the function's
 * FuncInfo) finds the try block around the frame's try level, a catch whose type matches, copies
 * the object into the catch's variable, unwinds the frames and the states in between, runs the
 * catch block and goes on where it says. 3DMark2000's CPU plug-ins throw when the CPU lacks
 * their instructions, and catch it themselves. */
#define CXX_EXC 0xE06D7363u
static uint32_t g_cxx_obj, g_cxx_ti;          /* the exception a catch block is handling (rethrow) */
FN(m_CxxThrowException) {                   /* (object, ThrowInfo) */
    uint32_t args[4], p = (C->r[X86_ESP] - SEH_RESERVE - 0x40u) & ~3u;
    uint32_t obj = a[0], ti = a[1];
    if (!obj && !ti) { obj = g_cxx_obj; ti = g_cxx_ti; }          /* throw; */
    WR32(p, 0x19930520u); WR32(p + 4, obj); WR32(p + 8, ti);
    args[0] = CXX_EXC; args[1] = 1; args[2] = 3; args[3] = p;
    return k_RaiseException(w, args);
}
/* a guest function run with EBP at the frame's (a funclet of the function the frame belongs to) */
static uint32_t cxx_call_ebp(qwin *w, uint32_t fn, uint32_t ebp)
{
    x86cpu *c = &w->cpu;
    uint32_t keep[4], r;
    keep[0] = c->r[X86_EBX]; keep[1] = c->r[X86_ESI]; keep[2] = c->r[X86_EDI]; keep[3] = c->r[X86_EBP];
    c->r[X86_EBP] = ebp;
    r = qw_call(w, fn, 0, 0, 0, 0, 0);
    c->r[X86_EBX] = keep[0]; c->r[X86_ESI] = keep[1]; c->r[X86_EDI] = keep[2]; c->r[X86_EBP] = keep[3];
    return r;
}
static uint32_t cxx_this(qwin *w, uint32_t offs, uint32_t obj)    /* this_ptr_offsets {this, vbase_descr, vbase_offset} */
{
    int32_t thisoff = (int32_t)RD32(offs), vbd = (int32_t)RD32(offs + 4), vbo = (int32_t)RD32(offs + 8);
    if (!obj) return 0;
    if (vbd >= 0) {
        uint32_t vbt = RD32(obj + (uint32_t)vbd);
        obj += (uint32_t)(int32_t)RD32(vbt + (uint32_t)vbo) + (uint32_t)vbd;
    }
    return obj + (uint32_t)thisoff;
}
/* the states from the frame's try level down to last: their unwind funclets */
static void cxx_local_unwind(qwin *w, uint32_t frame, uint32_t fi, int32_t last)
{
    int32_t lvl = (int32_t)RD32(frame + 8);
    uint32_t n = RD32(fi + 4), tab = RD32(fi + 8);
    int guard = 0;
    while (lvl != last && guard++ < 4096) {
        uint32_t h;
        if (lvl < 0 || (uint32_t)lvl >= n) break;
        h = RD32(tab + (uint32_t)lvl * 8u + 4u);
        lvl = (int32_t)RD32(tab + (uint32_t)lvl * 8u);
        WR32(frame + 8, (uint32_t)lvl);
        if (h) cxx_call_ebp(w, h, frame + 12u);
        if (w->cpu.fault || w->exiting) return;
    }
    WR32(frame + 8, (uint32_t)last);
}
FN(m_CxxFrameHandler) {                     /* (record, frame, context, dispatcher), EAX: FuncInfo */
    x86cpu *c = &w->cpu;
    uint32_t rec = a[0], frame = a[1], fi = c->r[X86_EAX], magic = RD32(fi), code = RD32(rec), flags = RD32(rec + 4);
    uint32_t ntry, tries, obj, ti, table, ntypes, i, j, k, teb;
    int32_t lvl;
    if ((magic & ~3u) != 0x19930520u) return 1;
    if (flags & 6u) {                                            /* unwinding: this frame's states go */
        if (RD32(fi + 4)) cxx_local_unwind(w, frame, fi, -1);
        return 1;
    }
    if (code != CXX_EXC || RD32(rec + 16) < 3 || (RD32(rec + 20) & ~3u) != 0x19930520u) return 1;
    obj = RD32(rec + 24); ti = RD32(rec + 28);
    if (!ti) return 1;
    table = RD32(ti + 12); ntypes = table ? RD32(table) : 0;
    ntry = RD32(fi + 12); tries = RD32(fi + 16); lvl = (int32_t)RD32(frame + 8);
    for (i = 0; i < ntry; i++) {
        uint32_t tb = tries + i * 20u, ncatch = RD32(tb + 12), catches = RD32(tb + 16);
        if ((int32_t)RD32(tb) > lvl || (int32_t)RD32(tb + 4) < lvl) continue;
        for (j = 0; j < ncatch; j++) {
            uint32_t cb = catches + j * 16u, cflags = RD32(cb), ctype = RD32(cb + 4), coff = RD32(cb + 8), handler = RD32(cb + 12);
            uint32_t match = 0, ebp = frame + 12u, cont, f;
            int any = !ctype || !x86_rd8(C, ctype + 8);
            char want[128], have[128];
            if (any) match = ntypes ? RD32(table + 4) : 0;
            else {
                qw_rd_str(w, ctype + 8, want, sizeof(want));
                for (k = 0; k < ntypes && !match; k++) {
                    uint32_t cti = RD32(table + 4 + k * 4u), tinfo = cti ? RD32(cti + 4) : 0;
                    if (!tinfo) continue;
                    if (tinfo == ctype) { match = cti; break; }
                    qw_rd_str(w, tinfo + 8, have, sizeof(have));
                    if (!strcmp(want, have)) match = cti;
                }
                if (!match) continue;
            }
            if (w->verbose) qw_log(w, "C++ exception caught in frame %08x, try level %d, catch %s", frame, lvl, any ? "(...)" : want);
            /* the catch's variable */
            if (!any && coff && match) {
                uint32_t dest = ebp + coff, tflags = RD32(match), size = RD32(match + 20), ctor = RD32(match + 24);
                if (cflags & 8u) WR32(dest, cxx_this(w, match + 8, obj));
                else if (tflags & 1u) {
                    for (k = 0; k < size; k++) x86_wr8(C, dest + k, x86_rd8(C, obj + k));
                    if (size == 4) WR32(dest, cxx_this(w, match + 8, RD32(dest)));
                } else if (ctor) {
                    c->r[X86_ECX] = dest;
                    qw_call(w, ctor, (tflags & 4u) ? 2 : 1, cxx_this(w, match + 8, obj), 1, 0, 0);
                } else {
                    uint32_t src = cxx_this(w, match + 8, obj);
                    for (k = 0; k < size; k++) x86_wr8(C, dest + k, x86_rd8(C, src + k));
                }
            }
            /* the frames above this one go, with their states */
            teb = qw_thread_current_teb();
            WR32(rec + 4, flags | 2u);
            for (f = RD32(teb); f && f != SEH_NONE && f != frame; f = RD32(teb)) {
                uint32_t h = RD32(f + 4);
                if (h != qw_thunk(w, "kernel32", "QrxSehGuard")) qw_call(w, h, 4, rec, f, rec + SEH_CTX, 0);
                if (c->fault || w->exiting) return 1;
                WR32(teb, RD32(f));
            }
            WR32(rec + 4, flags);
            cxx_local_unwind(w, frame, fi, (int32_t)RD32(tb));
            WR32(frame + 8, RD32(tb + 4) + 1u);
            g_cxx_obj = obj; g_cxx_ti = ti;
            cont = cxx_call_ebp(w, handler, ebp);
            g_cxx_obj = g_cxx_ti = 0;
            if (c->fault || w->exiting) return 1;
            if (RD32(ti + 4) && obj) { c->r[X86_ECX] = obj; qw_call(w, RD32(ti + 4), 0, 0, 0, 0, 0); }   /* the thrown object's destructor */
            /* on after the try block, on the function's own stack */
            WR32(teb, frame);
            c->r[X86_ESP] = RD32(frame - 4u);
            c->r[X86_EBP] = ebp;
            c->r[X86_EAX] = cont;
            c->eip = cont;
            qw_api_jump();
            return cont;
        }
    }
    return 1;
}
FN(k_FreeLibrary) { qmod *m = pe_find_module(w, a[0]); if (m) pe_free_dll(w, m); return 1; }
FN(k_IsBadReadPtr) { UNUSED; return !x86_is_mapped(C, a[0]); }
FN(k_FindResourceW) { uint32_t d, s; if (!res_find_in(w, a[0], a[2], a[1], &d, &s)) return 0; { uint32_t h = qw_alloc(w, 8); WR32(h, d); WR32(h + 4, s); return h; } }
FN(k_LoadResource) { UNUSED; return a[1] ? RD32(a[1]) : 0; }
FN(k_LockResource) { UNUSED; return a[0]; }
FN(k_SizeofResource) { UNUSED; return a[1] ? RD32(a[1] + 4) : 0; }
FN(k_InterlockedIncrement) { uint32_t v = RD32(a[0]) + 1; WR32(a[0], v); return v; }
FN(k_InterlockedDecrement) { uint32_t v = RD32(a[0]) - 1; WR32(a[0], v); return v; }
FN(k_InterlockedExchange) { uint32_t v = RD32(a[0]); WR32(a[0], a[1]); return v; }
FN(k_InterlockedExchangeAdd) { uint32_t v = RD32(a[0]); WR32(a[0], v + a[1]); return v; }
FN(k_InterlockedCompareExchange) { uint32_t v = RD32(a[0]); if (v == a[2]) WR32(a[0], a[1]); return v; }
FN(k_GetTimeZoneInformation) { uint32_t i; for (i = 0; i < 172; i += 4) WR32(a[0] + i, 0); UNUSED; return 0; }
/* synchronisation objects.  qrx-win32 runs one guest thread, so nothing can ever
 * release an object while the thread waits: a wait that cannot be satisfied
 * returns WAIT_TIMEOUT for a finite timeout and is reported (and treated as
 * signalled) for INFINITE instead of hanging. */
#define QW_SYNC_BASE 0x00005000u
#define QW_MAXSYNC 1024                       /* handles 0x5000..0x5FFC, below the file handles */
enum { SY_FREE, SY_MUTEX, SY_SEM, SY_EVENT };
static struct { int type; int32_t count, max; int manual; } g_sync[QW_MAXSYNC];
static uint32_t sync_new(int type, int32_t count, int32_t max, int manual)
{
    int i;
    for (i = 0; i < QW_MAXSYNC; i++) if (g_sync[i].type == SY_FREE) {
        g_sync[i].type = type; g_sync[i].count = count; g_sync[i].max = max; g_sync[i].manual = manual;
        return QW_SYNC_BASE + (uint32_t)i * 4u;
    }
    return 0;
}
static int sync_idx(uint32_t h) { uint32_t i = (h - QW_SYNC_BASE) / 4u; return (h >= QW_SYNC_BASE && i < QW_MAXSYNC && g_sync[i].type != SY_FREE && !(h & 3)) ? (int)i : -1; }
FN(k_CreateMutex) { UNUSED; return sync_new(SY_MUTEX, a[1] ? 0 : 1, 1, 0); }          /* count 1 = free */
FN(k_CreateSemaphore) { UNUSED; return sync_new(SY_SEM, (int32_t)a[1], (int32_t)a[2], 0); }
FN(k_CreateEvent) { UNUSED; return sync_new(SY_EVENT, a[2] ? 1 : 0, 1, a[1] != 0); }
FN(k_ReleaseMutex) { int i = sync_idx(a[0]); UNUSED; if (i < 0 || g_sync[i].type != SY_MUTEX) return 0; g_sync[i].count = 1; return 1; }
FN(k_ReleaseSemaphore) {
    int i = sync_idx(a[0]);
    if (i < 0 || g_sync[i].type != SY_SEM) return 0;
    if (a[2]) WR32(a[2], (uint32_t)g_sync[i].count);
    if (g_sync[i].count + (int32_t)a[1] > g_sync[i].max) return 0;
    g_sync[i].count += (int32_t)a[1];
    return 1;
}
FN(k_SetEvent) { int i = sync_idx(a[0]); UNUSED; if (i < 0) return 0; g_sync[i].count = 1; return 1; }
FN(k_ResetEvent) { int i = sync_idx(a[0]); UNUSED; if (i < 0) return 0; g_sync[i].count = 0; return 1; }
FN(k_PulseEvent) { int i = sync_idx(a[0]); UNUSED; if (i < 0) return 0; g_sync[i].count = 0; return 1; }
static uint32_t sync_wait(qwin *w, uint32_t h, uint32_t ms)
{
    int i = sync_idx(h);
    if (i < 0) return 0;                                /* unknown handles (threads, processes...): signalled */
    if (g_sync[i].count > 0) {
        if (g_sync[i].type != SY_EVENT || !g_sync[i].manual) g_sync[i].count--;
        if (g_sync[i].type == SY_MUTEX) g_sync[i].count = 0;
        return 0;                                       /* WAIT_OBJECT_0 */
    }
    if (g_sync[i].type == SY_MUTEX) return 0;           /* recursive acquire by the only thread */
    if (ms != 0xFFFFFFFFu) return 0x102;                /* WAIT_TIMEOUT */
    qw_log(w, "WaitForSingleObject(%08x, INFINITE) on an unsignalled object: single-threaded, treated as signalled", h);
    return 0;
}
FN(k_WaitForSingleObject) { return sync_wait(w, a[0], a[1]); }
FN(k_WaitForMultipleObjects) {
    uint32_t i;
    for (i = 0; i < a[0] && i < 64; i++) {
        int k = sync_idx(RD32(a[1] + i * 4));
        if (k < 0 || g_sync[k].count > 0 || g_sync[k].type == SY_MUTEX) {
            if (!a[2]) return sync_wait(w, RD32(a[1] + i * 4), a[3]) == 0 ? i : 0x102;
        } else if (a[2]) return a[3] != 0xFFFFFFFFu ? 0x102 : 0;
    }
    if (a[2]) { for (i = 0; i < a[0] && i < 64; i++) sync_wait(w, RD32(a[1] + i * 4), 0); return 0; }
    return a[3] != 0xFFFFFFFFu ? 0x102 : 0;
}
FN(k_CloseHandle) { int i = sync_idx(a[0]); UNUSED; if (i >= 0) g_sync[i].type = SY_FREE; else qw_file_close(w, a[0]); return 1; }

/* ====================================================================== advapi32: in-memory registry */
typedef struct qreg { char path[200]; char name[64]; uint32_t type, size; uint8_t data[512]; struct qreg *next; } qreg;
typedef struct qkey { int used; char path[200]; } qkey;
static qkey g_keys[64];

static void key_path(qwin *w, uint32_t hk, uint32_t sub, char *out, int n)
{
    wchar16 t[200]; char s[200];
    const char *root = hk == 0x80000001u ? "HKCU" : hk == 0x80000002u ? "HKLM" : hk == 0x80000000u ? "HKCR" : NULL;
    if (!root && hk >= 0x1000 && hk < 0x1000 + 64 && g_keys[hk - 0x1000].used) root = g_keys[hk - 0x1000].path;
    if (!root) root = "?";
    qw_rd_wstr(w, sub, t, 200); w2a(s, t, 200);
    if (s[0]) snprintf(out, (size_t)n, "%s\\%s", root, s); else snprintf(out, (size_t)n, "%s", root);
    { char *p; for (p = out; *p; p++) *p = (char)tolower((unsigned char)*p); }
}
static uint32_t key_open(const char *p)
{
    int i;
    for (i = 0; i < 64; i++) if (!g_keys[i].used) { g_keys[i].used = 1; snprintf(g_keys[i].path, sizeof(g_keys[i].path), "%s", p); return 0x1000u + (uint32_t)i; }
    return 0;
}
static int key_exists(qwin *w, const char *p)
{
    qreg *r;
    size_t L = strlen(p);
    for (r = w->reg; r; r = r->next) if (!strncmp(r->path, p, L) && (r->path[L] == 0 || r->path[L] == '\\')) return 1;
    return 0;
}
FN(a_RegOpenKeyExW) { char p[200]; key_path(w, a[0], a[1], p, 200); if (!key_exists(w, p)) return 2; WR32(a[4], key_open(p)); return 0; }
FN(a_RegCreateKeyExW) {
    char p[200]; qreg *r;
    key_path(w, a[0], a[1], p, 200);
    if (a[8]) WR32(a[8], key_exists(w, p) ? 2 : 1);
    if (!key_exists(w, p)) { r = (qreg *)calloc(1, sizeof(qreg)); if (r) { snprintf(r->path, sizeof(r->path), "%s", p); r->next = w->reg; w->reg = r; } }
    WR32(a[7], key_open(p));
    return 0;
}
FN(a_RegCloseKey) { if (a[0] >= 0x1000 && a[0] < 0x1000 + 64) g_keys[a[0] - 0x1000].used = 0; UNUSED; return 0; }
static qreg *val_find(qwin *w, uint32_t hk, uint32_t name)
{
    char p[200], n[64]; wchar16 t[64]; qreg *r;
    key_path(w, hk, 0, p, 200);
    qw_rd_wstr(w, name, t, 64); w2a(n, t, 64);
    { char *q; for (q = n; *q; q++) *q = (char)tolower((unsigned char)*q); }
    for (r = w->reg; r; r = r->next) if (!strcmp(r->path, p) && !strcmp(r->name, n) && r->type) return r;
    return NULL;
}
FN(a_RegQueryValueExW) {
    qreg *r = val_find(w, a[0], a[1]);
    uint32_t i;
    if (!r) return 2;
    if (a[3]) WR32(a[3], r->type);
    if (a[5]) {
        uint32_t cap = RD32(a[5]);
        WR32(a[5], r->size);
        if (a[4]) { if (cap < r->size) return 234; for (i = 0; i < r->size; i++) x86_wr8(C, a[4] + i, r->data[i]); }
    }
    return 0;
}
FN(a_RegSetValueExW) {
    qreg *r = val_find(w, a[0], a[1]);
    uint32_t i;
    if (!r) {
        char n[64]; wchar16 t[64];
        r = (qreg *)calloc(1, sizeof(qreg));
        if (!r) return 8;
        key_path(w, a[0], 0, r->path, 200);
        qw_rd_wstr(w, a[1], t, 64); w2a(n, t, 64);
        { char *q; for (q = n; *q; q++) *q = (char)tolower((unsigned char)*q); }
        snprintf(r->name, sizeof(r->name), "%s", n);
        r->next = w->reg; w->reg = r;
    }
    r->type = a[3] ? a[3] : 1;
    r->size = a[5] > sizeof(r->data) ? (uint32_t)sizeof(r->data) : a[5];
    for (i = 0; i < r->size; i++) r->data[i] = x86_rd8(C, a[4] + i);
    return 0;
}

/* ====================================================================== tables */
#define K(n, f, c) { "kernel32", n, c, f }
const qhle qw_kernel32[] = {
    K("ExitProcess", k_ExitProcess, 1), K("TerminateProcess", k_TerminateProcess, 2),
    K("GetLastError", k_GetLastError, 0), K("SetLastError", k_SetLastError, 1),
    K("GetCurrentProcess", k_GetCurrentProcess, 0), K("GetCurrentThread", k_GetCurrentThread, 0),
    K("GetCurrentProcessId", k_GetCurrentProcessId, 0), K("GetCurrentThreadId", k_GetCurrentThreadId, 0),
    K("InitializeCriticalSection", k_zero, 1), K("InitializeCriticalSectionAndSpinCount", k_one, 2), K("DeleteCriticalSection", k_zero, 1),
    K("EnterCriticalSection", k_zero, 1), K("LeaveCriticalSection", k_zero, 1), K("TryEnterCriticalSection", k_one, 1),
    K("GetTickCount", k_GetTickCount, 0), K("Sleep", k_Sleep, 1), K("SleepEx", k_zero, 2),
    K("QueryPerformanceCounter", k_QueryPerformanceCounter, 1), K("QueryPerformanceFrequency", k_QueryPerformanceFrequency, 1),
    K("GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime, 1), K("GetProcessTimes", k_GetProcessTimes, 5), K("GetThreadTimes", k_GetProcessTimes, 5), K("GetLocalTime", k_GetLocalTime, 1), K("GetSystemTime", k_GetSystemTime, 1),
    K("GetStartupInfoW", k_GetStartupInfo, 1), K("GetStartupInfoA", k_GetStartupInfo, 1),
    K("GetVersion", k_GetVersion, 0), K("GetVersionExW", k_GetVersionEx, 1), K("GetVersionExA", k_GetVersionEx, 1),
    K("GetModuleHandleA", k_GetModuleHandleA, 1), K("GetModuleHandleW", k_GetModuleHandleW, 1),
    K("LoadLibraryA", k_LoadLibraryA, 1), K("LoadLibraryW", k_LoadLibraryW, 1), K("LoadLibraryExW", k_LoadLibraryW, 3), K("FreeLibrary", k_FreeLibrary, 1),
    K("GetProcAddress", k_GetProcAddress, 2), { "ntdll", "LdrResolveDelayLoadedAPI", 6, k_ResolveDelayLoadedAPI }, K("ResolveDelayLoadedAPI", k_ResolveDelayLoadedAPI, 6),
    K("GetModuleFileNameW", k_GetModuleFileNameW, 3), K("GetModuleFileNameA", k_GetModuleFileNameA, 3),
    K("GetCommandLineW", k_GetCommandLineW, 0), K("GetCommandLineA", k_GetCommandLineA, 0),
    K("GetLocaleInfoW", k_GetLocaleInfoW, 4), K("GetUserDefaultLCID", k_GetUserDefaultLCID, 0), K("GetUserDefaultLangID", k_GetUserDefaultLCID, 0), K("GetUserDefaultUILanguage", k_GetUserDefaultLCID, 0), K("GetSystemDefaultUILanguage", k_GetUserDefaultLCID, 0),
    K("GetACP", k_GetACP, 0),
    K("GetProfileIntW", k_GetProfileIntW, 3), K("GetProfileStringW", k_GetProfileStringW, 5), K("WriteProfileStringW", k_one, 3),
    K("GlobalAlloc", k_GlobalAlloc, 2), K("GlobalFree", k_GlobalFree, 1), K("GlobalLock", k_GlobalLock, 1), K("GlobalUnlock", k_GlobalUnlock, 1), K("GlobalSize", k_GlobalSize, 1),
    K("LocalAlloc", k_LocalAlloc, 2), K("LocalFree", k_GlobalFree, 1), K("LocalReAlloc", k_LocalReAlloc, 3), K("LocalLock", k_GlobalLock, 1), K("LocalUnlock", k_GlobalUnlock, 1),
    K("HeapCreate", k_HeapCreate, 3), K("GetProcessHeap", k_GetProcessHeap, 0), K("HeapAlloc", k_HeapAlloc, 3), K("HeapFree", k_HeapFree, 3),
    K("HeapReAlloc", k_HeapReAlloc, 4), K("HeapSize", k_HeapSize, 3), K("HeapDestroy", k_one, 1),
    K("VirtualAlloc", k_VirtualAlloc, 4), K("VirtualFree", k_VirtualFree, 3), K("VirtualProtect", k_VirtualProtect, 4), K("VirtualQuery", k_VirtualQuery, 3),
    K("lstrlenW", k_lstrlenW, 1), K("lstrlenA", k_lstrlenA, 1), K("lstrcpyW", k_lstrcpyW, 2), K("lstrcpyA", k_lstrcpyA, 2),
    K("lstrcatW", k_lstrcatW, 2), K("lstrcmpW", k_lstrcmpW, 2), K("lstrcmpiW", k_lstrcmpiW, 2), K("lstrcpynW", k_lstrcpynW, 3),
    K("MultiByteToWideChar", k_MultiByteToWideChar, 6), K("WideCharToMultiByte", k_WideCharToMultiByte, 8),
    K("GetEnvironmentVariableA", k_GetEnvironmentVariableA, 3), K("GetEnvironmentVariableW", k_GetEnvironmentVariableW, 3),
    K("SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter, 1), K("UnhandledExceptionFilter", k_UnhandledExceptionFilter, 1),
    K("TlsAlloc", k_TlsAlloc, 0), K("TlsGetValue", k_TlsGetValue, 1), K("TlsSetValue", k_TlsSetValue, 2), K("TlsFree", k_one, 1),
    K("CreateMutexA", k_CreateMutex, 3), K("CreateMutexW", k_CreateMutex, 3), K("ReleaseMutex", k_ReleaseMutex, 1),
    K("CreateSemaphoreA", k_CreateSemaphore, 4), K("CreateSemaphoreW", k_CreateSemaphore, 4), K("ReleaseSemaphore", k_ReleaseSemaphore, 3),
    K("CreateEventA", k_CreateEvent, 4), K("CreateEventW", k_CreateEvent, 4), K("SetEvent", k_SetEvent, 1), K("ResetEvent", k_ResetEvent, 1),
    K("PulseEvent", k_PulseEvent, 1), K("WaitForSingleObject", k_WaitForSingleObject, 2), K("WaitForMultipleObjects", k_WaitForMultipleObjects, 4),
    K("GetStdHandle", k_GetStdHandle, 1), K("WriteFile", k_WriteFile, 5), K("CloseHandle", k_CloseHandle, 1),
    K("OutputDebugStringA", k_OutputDebugStringA, 1), K("OutputDebugStringW", k_OutputDebugStringW, 1), K("IsDebuggerPresent", k_IsDebuggerPresent, 0),
    K("GetSystemInfo", k_GetSystemInfo, 1), K("RaiseException", k_RaiseException, 4), K("RtlUnwind", k_RtlUnwind, 4), K("QrxSehReturn", k_SehReturn, 0), { "kernel32", "QrxSehGuard", -1, k_SehGuard }, K("IsBadReadPtr", k_IsBadReadPtr, 2), K("IsBadHugeReadPtr", k_IsBadReadPtr, 2), K("IsBadHugeWritePtr", k_IsBadReadPtr, 2),
    K("QrxLauncherPlay", k_QrxLauncherPlay, 1),
    K("FindResourceW", k_FindResourceW, 3), K("LoadResource", k_LoadResource, 2), K("LockResource", k_LockResource, 1), K("SizeofResource", k_SizeofResource, 2),
    K("InterlockedIncrement", k_InterlockedIncrement, 1), K("InterlockedDecrement", k_InterlockedDecrement, 1),
    K("InterlockedExchange", k_InterlockedExchange, 2), K("InterlockedExchangeAdd", k_InterlockedExchangeAdd, 2), K("AddVectoredExceptionHandler", k_AddVectoredExceptionHandler, 2), K("RemoveVectoredExceptionHandler", k_RemoveVectoredExceptionHandler, 1), K("InterlockedCompareExchange", k_InterlockedCompareExchange, 3),
    K("GetTimeZoneInformation", k_GetTimeZoneInformation, 1), K("SetErrorMode", k_zero, 1),
    { NULL, NULL, 0, NULL }
};

#define MS(n, f) { "msvcrt", n, -1, f }
#define AD(n, f, c) { "advapi32", n, c, f }
static uint32_t c_InitCommonControls(qwin *w, uint32_t *a) { UNUSED; return 0; }
static uint32_t c_InitCommonControlsEx(qwin *w, uint32_t *a) { UNUSED; return 1; }
/* status bar: a comctl32 status-bar child along the bottom of the parent. Created through the real
 * msctls_statusbar32 class so our status-bar window proc paints it (grey face + part text) and the
 * SB_* messages (SETPARTS / SETTEXT) are interpreted, rather than a plain STATIC whose low style
 * bits (here 0x03) would be read as SS_ICON and leave the strip unpainted (a black bar). */
static uint32_t status_window(qwin *w, uint32_t style, uint32_t wtext, uint32_t parent, uint32_t id)
{
    const qhle *cw = qw_find_hle("user32", "CreateWindowExW"), *gr = qw_find_hle("user32", "GetClientRect");
    uint32_t cls = qw_alloc(w, 48), rc = qw_alloc(w, 16), b[16], h;
    static const wchar16 st[] = { 'm','s','c','t','l','s','_','s','t','a','t','u','s','b','a','r','3','2', 0 };
    int pw = 300, ph = 200;
    memset(b, 0, sizeof(b));
    qw_wr_wstr(w, cls, st, 20);
    b[0] = parent; b[1] = rc;
    if (gr && gr->fn(w, b)) { pw = (int32_t)RD32(rc + 8); ph = (int32_t)RD32(rc + 12); }
    memset(b, 0, sizeof(b));
    b[0] = 0;                                         /* the status bar draws its own edges */
    b[1] = cls; b[2] = wtext; b[3] = (style | 0x40000000u | 0x10000000u) & ~0x00C00000u;   /* WS_CHILD|WS_VISIBLE */
    b[4] = 0; b[5] = (uint32_t)(ph - 20); b[6] = (uint32_t)pw; b[7] = 20; b[8] = parent; b[9] = id; b[10] = w->image_base;
    h = cw ? cw->fn(w, b) : 0;
    qw_free(w, cls); qw_free(w, rc);
    return h;
}
static uint32_t c_CreateStatusWindowW(qwin *w, uint32_t *a) { return status_window(w, a[0], a[1], a[2], a[3]); }
static uint32_t c_CreateStatusWindowA(qwin *w, uint32_t *a)
{
    char t[256]; wchar16 u[256]; uint32_t g = qw_alloc(w, 520), h;
    qw_rd_str(w, a[1], t, 256); a2w(u, t, 256); qw_wr_wstr(w, g, u, 256);
    h = status_window(w, a[0], g, a[2], a[3]);
    qw_free(w, g);
    return h;
}
static uint32_t s_ShellAboutW(qwin *w, uint32_t *a);
static uint32_t mm_PlaySound(qwin *w, uint32_t *a) { UNUSED; return 1; }
static uint32_t nt_DbgPrint(qwin *w, uint32_t *a) { UNUSED; return 0; }
/* vDbgPrintExWithPrefix(prefix, component, level, format, va_list): what Wine/ReactOS DLLs report
   (fixme/err), in the log with QRX_DBGPRINT=1; the arguments of a "%s" format are shown */
static uint32_t nt_vDbgPrintExWithPrefix(qwin *w, uint32_t *a)
{
    char pre[64], fmt[256], arg[256];
    if (!getenv("QRX_DBGPRINT")) return 0;
    pre[0] = fmt[0] = arg[0] = 0;
    if (a[0]) qw_rd_str(w, a[0], pre, sizeof(pre));
    if (a[3]) qw_rd_str(w, a[3], fmt, sizeof(fmt));
    if (!strcmp(fmt, "%s") && a[4] && RD32(a[4])) qw_rd_str(w, RD32(a[4]), arg, sizeof(arg));
    qw_log(w, "dbgprint %s%s%s", pre, fmt, arg);
    return 0;
}
/* RTL handle tables (ReactOS uxtheme keeps its theme handles in one). RTL_HANDLE_TABLE:
 * MaxHandleCount 0, SizeOfHandle 4, NextFree 16, FirstHandle 20, ReservedMemory 24 (first never
 * used), MaxHandle 28. An entry's first word is the free list link, or 1 while it is in use. */
FN(nt_RtlInitializeHandleTable) { uint32_t i; for (i = 0; i < 32; i += 4) WR32(a[2] + i, 0); WR32(a[2], a[0]); WR32(a[2] + 4, a[1]); return 0; }
FN(nt_RtlDestroyHandleTable) { (void)w; (void)a; return 0; }
FN(nt_RtlAllocateHandle) {                     /* (table, ULONG *index) -> entry */
    uint32_t t = a[0], sz = RD32(t + 4), e, i;
    if (!sz) return 0;
    if (!RD32(t + 20)) {
        uint32_t n = RD32(t) ? RD32(t) : 1, mem = qw_alloc(w, n * sz);
        if (!mem) return 0;
        for (i = 0; i < n * sz; i += 4) WR32(mem + i, 0);
        WR32(t + 20, mem); WR32(t + 24, mem); WR32(t + 28, mem + n * sz);
    }
    if ((e = RD32(t + 16)) != 0) WR32(t + 16, RD32(e));
    else if ((e = RD32(t + 24)) < RD32(t + 28)) WR32(t + 24, e + sz);
    else return 0;
    for (i = 0; i < sz; i += 4) WR32(e + i, 0);
    WR32(e, 1);
    if (a[1]) WR32(a[1], (e - RD32(t + 20)) / sz);
    return e;
}
static int rtl_handle_ok(qwin *w, uint32_t t, uint32_t h)
{
    uint32_t f = RD32(t + 20), sz = RD32(t + 4);
    return f && sz && h >= f && h < RD32(t + 24) && (h - f) % sz == 0 && (RD32(h) & 1u);
}
FN(nt_RtlIsValidHandle) { return (uint32_t)rtl_handle_ok(w, a[0], a[1]); }
FN(nt_RtlIsValidIndexHandle) {                 /* (table, index, RTL_HANDLE **out) */
    uint32_t h = RD32(a[0] + 20) + a[1] * RD32(a[0] + 4);
    if (!rtl_handle_ok(w, a[0], h)) return 0;
    WR32(a[2], h);
    return 1;
}
FN(nt_RtlFreeHandle) {
    uint32_t t = a[0], h = a[1], i;
    if (!rtl_handle_ok(w, t, h)) return 0;
    for (i = 0; i < RD32(t + 4); i += 4) WR32(h + i, 0);
    WR32(h, RD32(t + 16));
    WR32(t + 16, h);
    return 1;
}
/* NtQueryInformationProcess (process, class, buffer, length, *returned): the classes run-time
   libraries ask for. ProcessBasicInformation gives the PEB, whose Ldr lists psapi walks with
   ReadProcessMemory; the debug classes say no debugger is attached. */
FN(nt_NtQueryInformationProcess) {
    uint32_t n;
    switch (a[1]) {
    case 0:                                                   /* ProcessBasicInformation */
        n = 24; if (a[3] < n) return 0xC0000004u;
        WR32(a[2], 0x103u); WR32(a[2] + 4, QW_PEB); WR32(a[2] + 8, 1u); WR32(a[2] + 12, 8u);
        WR32(a[2] + 16, 0x100u); WR32(a[2] + 20, 0u);
        break;
    case 7: case 26: case 34:                                  /* DebugPort, Wow64Information, ExecuteFlags */
        n = 4; if (a[3] < n) return 0xC0000004u;
        WR32(a[2], 0u);
        break;
    case 31:                                                   /* ProcessDebugFlags: no debugger */
        n = 4; if (a[3] < n) return 0xC0000004u;
        WR32(a[2], 1u);
        break;
    case 30: return 0xC0000353u;                               /* ProcessDebugObjectHandle: STATUS_PORT_NOT_SET */
    default: return 0xC0000003u;                               /* STATUS_INVALID_INFO_CLASS */
    }
    if (a[4]) WR32(a[4], n);
    (void)w;
    return 0;
}
/* Read/WriteProcessMemory: only this process's memory is reachable, whatever the handle. */
static uint32_t proc_mem(qwin *w, uint32_t *a, int write)
{
    uint32_t i;
    for (i = 0; i < a[3]; i++) {
        if (write) x86_wr8(C, a[1] + i, x86_rd8(C, a[2] + i));
        else x86_wr8(C, a[2] + i, x86_rd8(C, a[1] + i));
    }
    if (a[4]) WR32(a[4], a[3]);
    return 1;
}
FN(k_ReadProcessMemory) { return proc_mem(w, a, 0); }
FN(k_WriteProcessMemory) { return proc_mem(w, a, 1); }
FN(nt_NtQuerySystemTime) { uint64_t ft = qw_wall_ft(w); WR32(a[0], (uint32_t)ft); WR32(a[0] + 4, (uint32_t)(ft >> 32)); return 0; }
static uint32_t nt_not_implemented(qwin *w, uint32_t *a) { UNUSED; return 0xC0000002u; }
/* Wine's own debug channels (DLLs from Wine, such as ucrtbase): every channel off */
static uint32_t nt_wine_dbg_flags(qwin *w, uint32_t *a) { UNUSED; return 0; }
static uint32_t nt_wine_dbg_strdup(qwin *w, uint32_t *a) { UNUSED; return a[0]; }
uint32_t user_message_box(qwin *w, uint32_t owner, const wchar16 *text, const wchar16 *title, uint32_t type);
static uint32_t s_ShellAboutW(qwin *w, uint32_t *a)
{
    wchar16 app[128], other[256], text[512];
    int n;
    qw_rd_wstr(w, a[1], app, 128);
    qw_rd_wstr(w, a[2], other, 256);
    { int i; for (i = 0; app[i]; i++) if (app[i] == '#') { app[i] = 0; break; } }
    a2w(text, "", 512);
    wcpy16(text, app, 512);
    n = wlen16(text);
    { static const char ver[] = "\nQRX OS One 22.5.12 Win32 subsystem (qrx86core)\n"; int i; for (i = 0; ver[i] && n < 500; i++) text[n++] = (wchar16)(uint8_t)ver[i]; text[n] = 0; }
    { int i; for (i = 0; other[i] && n < 510; i++) text[n++] = other[i]; text[n] = 0; }
    user_message_box(w, a[0], text, app, 0);
    return 1;
}
const qhle qw_misc[] = {
    MS("__wgetmainargs", m___wgetmainargs), MS("__getmainargs", m___getmainargs),
    MS("__set_app_type", m_nop), MS("__setusermatherr", m_nop), MS("__lconv_init", m_nop), MS("_fpreset", m_nop), MS("_clearfp", m_zero_fp), MS("_statusfp", m_zero_fp),
    MS("_EH_prolog", m_EH_prolog), 
    MS("_mbschr", m_mbschr), MS("_mbsrchr", m_mbsrchr), MS("_mbsstr", m_mbsstr), MS("_mbscmp", m_mbscmp), MS("_mbsicmp", m_mbsicmp),
    MS("_mbsnbcmp", m_mbsnbcmp), MS("_mbsnbicmp", m_mbsnbicmp), MS("_mbscspn", m_mbscspn), MS("_mbsspn", m_mbsspn), MS("_mbspbrk", m_mbspbrk),
    MS("_mbsrev", m_mbsrev), MS("_mbslwr", m_mbslwr), MS("_mbsupr", m_mbsupr), MS("_mbsinc", m_mbsinc), MS("_mbsdec", m_mbsdec), MS("_mbclen", m_mbclen),
    MS("_ismbcdigit", m_ismbcdigit), MS("_ismbcspace", m_ismbcspace), MS("_itoa", m_itoa), MS("atol", m_atol), MS("abs", m_abs), MS("labs", m_abs),
    MS("_itow", m_itow), MS("_ltow", m_itow), MS("_ultow", m_ultow),
    MS("strtod", m_strtod), MS("_purecall", m_purecall), MS("_expand", m_expand), MS("??1type_info@@UAE@XZ", m_type_info_dtor),
    MS("?terminate@@YAXXZ", m_terminate), MS("__doserrno", m_doserrno), MS("__p___argc", m_p_argc), MS("__p___argv", m_p_argv),
    MS("__p__mbctype", m_p_mbctype), MS("_splitpath", m_splitpath), MS("_fullpath", m_fullpath),
    MS("gmtime", m_gmtime), MS("localtime", m_gmtime), MS("mktime", m_mktime), MS("strftime", m_strftime),
    MS("_gmtime32", m_gmtime), MS("_localtime32", m_gmtime), MS("_mktime32", m_mktime), MS("_time32", m_time),
    MS("_gmtime64", m_gmtime64), MS("_localtime64", m_gmtime64), MS("_mktime64", m_mktime64), MS("_time64", m_time64),
    MS("_beginthreadex", m_beginthreadex), MS("_beginthread", m_beginthread), MS("_endthread", m_endthread), MS("_endthreadex", m_endthreadex),
    MS("_initterm", m_initterm), MS("_initterm_e", m_initterm_e), MS("_onexit", m_onexit), MS("__dllonexit", m_dllonexit), MS("atexit", m_atexit),
    MS("exit", m_exit), MS("_exit", m__exit), MS("_cexit", m_nop), MS("_c_exit", m_nop), MS("abort", m_abort), MS("_amsg_exit", m_amsg_exit),
    MS("_lock", m_nop), MS("_unlock", m_nop), MS("signal", m_signal), MS("_controlfp", m_controlfp), MS("_control87", m_controlfp),
    MS("??2@YAPAXI@Z", m_malloc), MS("??_U@YAPAXI@Z", m_malloc), MS("??3@YAXPAX@Z", m_free), MS("??_V@YAXPAX@Z", m_free),   /* operator new, new[], delete, delete[] */
    MS("__CxxFrameHandler", m_CxxFrameHandler), MS("_CxxThrowException", m_CxxThrowException),
    MS("malloc", m_malloc), MS("calloc", m_calloc), MS("free", m_free), MS("realloc", m_realloc), MS("_msize", m_msize),
    MS("memcpy", m_memcpy), MS("memmove", m_memmove), MS("memset", m_memset), MS("memcmp", m_memcmp),
    MS("strlen", m_strlen), MS("wcslen", m_wcslen), MS("strcmp", m_strcmp), MS("strncmp", m_strncmp), MS("wcscmp", m_wcscmp),
    MS("_wcsicmp", m_wcsicmp), MS("wcsncmp", m_wcsncmp), MS("strcpy", m_strcpy), MS("wcscpy", m_wcscpy), MS("wcstombs", m_wcstombs), MS("mbstowcs", m_mbstowcs), MS("strncpy", m_strncpy), MS("wcsncpy", m_wcsncpy),
    MS("strcat", m_strcat), MS("wcscat", m_wcscat), MS("wcsncat", m_wcsncat), MS("_wchdir", m_wchdir), MS("_wmkdir", m_wmkdir), MS("strchr", m_strchr), MS("strrchr", m_strrchr), MS("wcschr", m_wcschr), MS("wcsrchr", m_wcsrchr),
    MS("strcspn", m_strcspn), MS("strpbrk", m_strpbrk), MS("_setmbcp", m_setmbcp), MS("_getmbcp", m_getmbcp), MS("?set_terminate@@YAP6AXXZP6AXXZ@Z", m_set_terminate), MS("?set_unexpected@@YAP6AXXZP6AXXZ@Z", m_set_unexpected), MS("set_terminate", m_set_terminate), MS("_strdup", m_strdup), MS("_wcsdup", m_wcsdup), MS("_strupr", m_strupr), MS("_strlwr", m_strlwr),
    MS("toupper", m_toupper), MS("tolower", m_tolower), MS("towupper", m_towupper), MS("towlower", m_towlower),
    MS("isdigit", m_isdigit), MS("isspace", m_isspace), MS("isalpha", m_isalpha), MS("iswdigit", m_isdigit), MS("iswspace", m_isspace),
    MS("atoi", m_atoi), MS("_wtoi", m_wtoi), MS("atof", m_atof), MS("_fcvt", m_fcvt), MS("__RTDynamicCast", m_RTDynamicCast), MS("__RTCastToVoid", m_RTCastToVoid), MS("__RTtypeid", m_RTtypeid), MS("_ecvt", m_ecvt), MS("wcstod", m_wcstod),
    MS("rand", m_rand), MS("srand", m_srand), MS("time", m_time), MS("clock", m_clock),
    MS("sprintf", m_sprintf), MS("swprintf", m_swprintf), MS("_snprintf", m_snprintf), MS("_snwprintf", m_snwprintf),
    MS("_vsnprintf", m_vsnprintf), MS("_vsnwprintf", m_vsnwprintf), MS("vsprintf", m_vsprintf), MS("vswprintf", m_vswprintf),
    MS("_vscprintf", m_vscprintf), MS("_vscwprintf", m_vscwprintf),
    MS("sprintf_s", m_sprintf_s), MS("swprintf_s", m_swprintf_s), MS("vsprintf_s", m_vsprintf_s), MS("vswprintf_s", m_vswprintf_s),
    MS("_vswprintf_c_l", m_vswprintf_c_l), MS("_vsnprintf_s", m_vsnprintf_s), MS("_vsnwprintf_s", m_vsnwprintf_s),
    MS("strcpy_s", m_strcpy_s), MS("wcscpy_s", m_wcscpy_s), MS("strcat_s", m_strcat_s), MS("wcscat_s", m_wcscat_s),
    MS("strncpy_s", m_strncpy_s), MS("wcsncpy_s", m_wcsncpy_s), MS("memcpy_s", m_memcpy_s),
    MS("vfprintf", m_vfprintf), MS("fprintf", m_fprintf), MS("printf", m_printf), MS("fwrite", m_fwrite), MS("fputc", m_fputc),
    MS("fflush", m_fflush), MS("puts", m_puts), MS("swscanf", m_swscanf), MS("sscanf", m_sscanf),
    MS("_finite", m_finite), MS("_isnan", m_isnan), MS("_fpclass", m_fpclass), MS("isleadbyte", m_isleadbyte), MS("iswalpha", m_iswalpha), MS("iswpunct", m_iswpunct),
    MS("wctomb", m_wctomb), MS("_strdate", m_strdate), MS("_strtime", m_strtime),
    MS("ldexp", m_ldexp), MS("frexp", m_frexp), MS("sin", m_sin), MS("cos", m_cos), MS("tan", m_tan), MS("asin", m_asin), MS("acos", m_acos), MS("atan", m_atan), MS("atan2", m_atan2),
    MS("sinh", m_sinh), MS("cosh", m_cosh), MS("tanh", m_tanh), MS("exp", m_exp), MS("log", m_log), MS("log10", m_log10),
    MS("sqrt", m_sqrt), MS("floor", m_floor), MS("ceil", m_ceil), MS("fabs", m_fabs), MS("pow", m_pow), MS("fmod", m_fmod), MS("modf", m_modf),
    MS("_ftol", m_ftol), MS("_CIpow", m_CIpow), MS("_CIsin", m_CIsin), MS("_CIcos", m_CIcos), MS("_CItan", m_CItan), MS("_CIasin", m_CIasin), MS("_CIacos", m_CIacos), MS("_CIatan", m_CIatan), MS("_CIexp", m_CIexp), MS("_CIlog", m_CIlog), MS("_CIlog10", m_CIlog10), MS("_CIsqrt", m_CIsqrt), MS("_CIsinh", m_CIsinh), MS("_CIcosh", m_CIcosh), MS("_CItanh", m_CItanh), MS("_CIatan2", m_CIatan2), MS("_CIfmod", m_CIfmod),
    MS("bsearch", m_bsearch), MS("qsort", m_qsort), MS("_errno", m_errno),
    MS("__p__fmode", m_p_fmode), MS("__p__acmdln", m_p_acmdln), MS("__p__wcmdln", m_p_wcmdln), MS("_ismbblead", m_ismbblead), MS("__p__commode", m_p_commode), MS("__p__iob", m_iob_func), MS("__p___initenv", m_p_initenv), MS("__p__environ", m_p_initenv), MS("__p___mb_cur_max", m_p_mb_cur_max), MS("___lc_codepage_func", m_lc_codepage_func), MS("_setjmp3", m_setjmp), MS("_setjmp", m_setjmp), MS("setjmp", m_setjmp), MS("longjmp", m_longjmp), MS("islower", m_islower), MS("__pctype_func", m_pctype_func), MS("_isctype", m_isctype), MS("_except_handler3", m_except_handler3), MS("_XcptFilter", m_XcptFilter), MS("isupper", m_isupper), MS("_setmode", m_setmode), MS("__iob_func", m_iob_func),
    AD("RegOpenKeyExW", a_RegOpenKeyExW, 5), AD("RegCreateKeyExW", a_RegCreateKeyExW, 9), AD("RegCloseKey", a_RegCloseKey, 1),
    AD("RegQueryValueExW", a_RegQueryValueExW, 6), AD("RegSetValueExW", a_RegSetValueExW, 6),
    { "comctl32", "CreateStatusWindowW", 4, c_CreateStatusWindowW }, { "comctl32", "CreateStatusWindowA", 4, c_CreateStatusWindowA },
    { "comctl32", "InitCommonControls", 0, c_InitCommonControls }, { "comctl32", "InitCommonControlsEx", 1, c_InitCommonControlsEx },
    { "shell32", "ShellAboutW", 4, s_ShellAboutW },
    { "winmm", "PlaySoundW", 3, mm_PlaySound }, { "winmm", "#2", 3, mm_PlaySound }, { "winmm", "PlaySoundA", 3, mm_PlaySound },
    { "ntdll", "vDbgPrintExWithPrefix", -1, nt_vDbgPrintExWithPrefix }, { "ntdll", "DbgPrint", -1, nt_DbgPrint },
    { "ntdll", "NtQuerySystemTime", 1, nt_NtQuerySystemTime }, { "ntdll", "NtQueryInformationProcess", 5, nt_NtQueryInformationProcess }, K("ReadProcessMemory", k_ReadProcessMemory, 5), K("WriteProcessMemory", k_WriteProcessMemory, 5),
    { "ntdll", "RtlInitializeHandleTable", 3, nt_RtlInitializeHandleTable }, { "ntdll", "RtlDestroyHandleTable", 1, nt_RtlDestroyHandleTable },
    { "ntdll", "RtlAllocateHandle", 2, nt_RtlAllocateHandle }, { "ntdll", "RtlFreeHandle", 2, nt_RtlFreeHandle },
    { "ntdll", "RtlIsValidHandle", 2, nt_RtlIsValidHandle }, { "ntdll", "RtlIsValidIndexHandle", 3, nt_RtlIsValidIndexHandle }, K("GetSystemTimePreciseAsFileTime", k_GetSystemTimeAsFileTime, 1),
    { "ntdll", "NtQueryInformationFile", 5, nt_not_implemented }, { "ntdll", "RtlUnwind", 4, k_RtlUnwind },
    { "ntdll", "__wine_dbg_get_channel_flags", -1, nt_wine_dbg_flags }, { "ntdll", "__wine_dbg_header", -1, nt_DbgPrint },
    { "ntdll", "__wine_dbg_output", -1, nt_DbgPrint }, { "ntdll", "__wine_dbg_strdup", -1, nt_wine_dbg_strdup },
    { NULL, NULL, 0, NULL }
};

/* exported for user32 (wsprintfW / wvsprintfW) */
int qw_format(qwin *w, uint32_t dst, int max, int dwide, uint32_t fmt, int fwide, uint32_t ap)
{
    return fmt_to(w, dst, max, dwide, fmt, fwide, ap, 0);
}
