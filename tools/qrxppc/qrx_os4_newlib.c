/*
 * QRXOS4: newlib.library, the C library of AmigaOS 4 programs, implemented on the host.
 *
 * A program's libc.a only has stubs: "li r12,OFFSET; b __NewlibCall", which jumps through
 * INewlib + OFFSET, so each C function arrives here by name (gen_os4.py maps the offsets).
 * Arguments follow the PowerPC SysV ABI: integers in r3..r10, doubles in f1..f8, the rest in the
 * caller's parameter save area; a va_list is { char gpr, fpr; char *overflow, *reg_save }.
 *
 * FILE: each stream the program sees is a guest struct __sFILE with _r = _w = 0, so the inline
 * getc/putc macros always call __srget_r/__swbuf_r, and every operation lands here, where a host
 * FILE * stands behind it. struct _reent is { errno, stdin, stdout, stderr, ... }.
 */
#include "qrx_os4.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/time.h>

#define MEMF_CLEAR (1u << 16)
#define R(n) (m->ppc.cpu.gpr[3 + (n)])
#define FILE_SIZE 160u          /* struct __sFILE is smaller; room to spare */

/* ------------------------------------------------------------- arguments */

typedef struct {
    int gpr, fpr;               /* next register (0 = r3 / f1) */
    uint32_t ovf;               /* overflow (stack) area */
    uint32_t save;              /* va_list register save area, 0 for a direct call */
} va_t;

static void va_direct(qrx_mos_t *m, va_t *v, int first)
{
    v->gpr = first;
    v->fpr = 0;
    v->ovf = m->ppc.cpu.gpr[1] + 8u;
    v->save = 0;
}

static void va_from_list(qrx_mos_t *m, va_t *v, uint32_t ap)
{
    v->gpr = qrx_mos_rd8(m, ap);
    v->fpr = qrx_mos_rd8(m, ap + 1);
    v->ovf = qrx_mos_rd32(m, ap + 4);
    v->save = qrx_mos_rd32(m, ap + 8);
}

static uint32_t va_int(qrx_mos_t *m, va_t *v)
{
    uint32_t r;
    if (v->gpr < 8) {
        r = v->save ? qrx_mos_rd32(m, v->save + 4u * (uint32_t)v->gpr) : m->ppc.cpu.gpr[3 + v->gpr];
        v->gpr++;
        return r;
    }
    r = qrx_mos_rd32(m, v->ovf);
    v->ovf += 4;
    return r;
}

static uint64_t va_ll(qrx_mos_t *m, va_t *v)
{
    uint64_t hi, lo;
    if (v->gpr < 7) {
        if (v->gpr & 1)
            v->gpr++;
        hi = va_int(m, v);
        lo = va_int(m, v);
        return hi << 32 | lo;
    }
    v->gpr = 8;
    v->ovf = (v->ovf + 7u) & ~7u;
    hi = qrx_mos_rd32(m, v->ovf);
    lo = qrx_mos_rd32(m, v->ovf + 4);
    v->ovf += 8;
    return hi << 32 | lo;
}

static double va_double(qrx_mos_t *m, va_t *v)
{
    uint64_t bits;
    double d;
    if (v->fpr < 8) {
        if (v->save)
            bits = (uint64_t)qrx_mos_rd32(m, v->save + 32u + 8u * (uint32_t)v->fpr) << 32 |
                   qrx_mos_rd32(m, v->save + 36u + 8u * (uint32_t)v->fpr);
        else
            bits = m->ppc.cpu.fpr[1 + v->fpr];
        v->fpr++;
    } else {
        v->ovf = (v->ovf + 7u) & ~7u;
        bits = (uint64_t)qrx_mos_rd32(m, v->ovf) << 32 | qrx_mos_rd32(m, v->ovf + 4);
        v->ovf += 8;
    }
    memcpy(&d, &bits, 8);
    return d;
}

static double fpr_arg(qrx_mos_t *m, int n)
{
    double d;
    memcpy(&d, &m->ppc.cpu.fpr[1 + n], 8);
    return d;
}

static void set_fret(qrx_mos_t *m, double d)
{
    memcpy(&m->ppc.cpu.fpr[1], &d, 8);
}

/* ------------------------------------------------------------- output */

typedef struct {
    qrx_mos_t *m;
    FILE *fp;                   /* host stream, or */
    uint32_t buf, size, len;    /* a guest buffer (sprintf) */
    uint32_t count;
} sink_t;

static void sink_put(sink_t *s, const char *p, size_t n)
{
    size_t i;
    if (s->fp) {
        fwrite(p, 1, n, s->fp);
    } else if (s->buf) {
        for (i = 0; i < n; i++) {
            if (s->len + 1u < s->size)
                qrx_mos_wr8(s->m, s->buf + s->len++, (uint8_t)p[i]);
        }
    }
    s->count += (uint32_t)n;
}

/* The printf engine: each conversion is formatted by the host's snprintf with the value read from
 * the guest's arguments. */
static void do_format(qrx_mos_t *m, sink_t *s, uint32_t fmt, va_t *v)
{
    char f[64], out[512];
    uint32_t p = fmt;
    for (;;) {
        char c = (char)qrx_mos_rd8(m, p++);
        unsigned fl = 0;
        int lcount = 0, hcount = 0, star_w = 0, star_p = 0;
        size_t n;
        if (!c)
            break;
        if (c != '%') {
            sink_put(s, &c, 1);
            continue;
        }
        f[fl++] = '%';
        for (;;) {
            c = (char)qrx_mos_rd8(m, p++);
            if (!c)
                return;
            if (c == '*') {
                if (memchr(f, '.', fl))
                    star_p = 1;
                else
                    star_w = 1;
            }
            if (c == 'l') {
                lcount++;
                continue;
            }
            if (c == 'h') {
                hcount++;
                continue;
            }
            if (c == 'z' || c == 't' || c == 'j' || c == 'L' || c == 'q') {
                if (c == 'j' || c == 'q')
                    lcount = 2;
                continue;
            }
            if (fl < sizeof(f) - 4)
                f[fl++] = c;
            if (strchr("diouxXcspfFeEgGaA%n", c))
                break;
        }
        f[fl] = 0;
        {
            int wv = 0, pv = 0;
            if (star_w)
                wv = (int)va_int(m, v);
            if (star_p)
                pv = (int)va_int(m, v);
            switch (c) {
            case '%':
                sink_put(s, "%", 1);
                continue;
            case 'n':
                (void)va_int(m, v);
                continue;
            case 'd': case 'i': case 'o': case 'u': case 'x': case 'X': {
                char f2[72];
                size_t k = strlen(f) - 1;
                memcpy(f2, f, k);
                f2[k] = 0;
                strcat(f2, "ll");
                f2[strlen(f2) + 1] = 0;
                f2[strlen(f2)] = c;
                if (lcount >= 2) {
                    uint64_t x = va_ll(m, v);
                    long long sv = (long long)x;
                    if (star_w && star_p) n = (size_t)snprintf(out, sizeof(out), f2, wv, pv, (c == 'd' || c == 'i') ? sv : (long long)x);
                    else if (star_w || star_p) n = (size_t)snprintf(out, sizeof(out), f2, star_w ? wv : pv, (c == 'd' || c == 'i') ? sv : (long long)x);
                    else n = (size_t)snprintf(out, sizeof(out), f2, (c == 'd' || c == 'i') ? sv : (long long)x);
                } else {
                    uint32_t x = va_int(m, v);
                    long long val;
                    if (c == 'd' || c == 'i')
                        val = hcount == 1 ? (short)x : hcount >= 2 ? (signed char)x : (int32_t)x;
                    else
                        val = hcount == 1 ? (unsigned short)x : hcount >= 2 ? (unsigned char)x : (long long)x;
                    if (star_w && star_p) n = (size_t)snprintf(out, sizeof(out), f2, wv, pv, val);
                    else if (star_w || star_p) n = (size_t)snprintf(out, sizeof(out), f2, star_w ? wv : pv, val);
                    else n = (size_t)snprintf(out, sizeof(out), f2, val);
                }
                break;
            }
            case 'c': {
                int ch = (int)va_int(m, v);
                n = (size_t)(star_w ? snprintf(out, sizeof(out), f, wv, ch) : snprintf(out, sizeof(out), f, ch));
                break;
            }
            case 'p': {
                uint32_t x = va_int(m, v);
                n = (size_t)snprintf(out, sizeof(out), "0x%x", x);
                break;
            }
            case 's': {
                uint32_t a = va_int(m, v);
                uint32_t len = a ? qrx_mos_strlen(m, a) : 6u;
                char *str = (char *)malloc(len + 1u);
                if (a)
                    qrx_mos_str(m, a, str, len + 1u);
                else
                    strcpy(str, "(null)");
                {
                    int need = star_w && star_p ? snprintf(NULL, 0, f, wv, pv, str)
                             : star_w || star_p ? snprintf(NULL, 0, f, star_w ? wv : pv, str)
                             : snprintf(NULL, 0, f, str);
                    char *o2 = (char *)malloc((size_t)need + 1u);
                    if (star_w && star_p) snprintf(o2, (size_t)need + 1u, f, wv, pv, str);
                    else if (star_w || star_p) snprintf(o2, (size_t)need + 1u, f, star_w ? wv : pv, str);
                    else snprintf(o2, (size_t)need + 1u, f, str);
                    sink_put(s, o2, (size_t)need);
                    free(o2);
                }
                free(str);
                continue;
            }
            default: {      /* floating point */
                double d = va_double(m, v);
                if (star_w && star_p) n = (size_t)snprintf(out, sizeof(out), f, wv, pv, d);
                else if (star_w || star_p) n = (size_t)snprintf(out, sizeof(out), f, star_w ? wv : pv, d);
                else n = (size_t)snprintf(out, sizeof(out), f, d);
                break;
            }
            }
            if (n >= sizeof(out))
                n = sizeof(out) - 1;
            sink_put(s, out, n);
        }
    }
}

/* ------------------------------------------------------------- files */

static int file_slot(qrx_os4_t *o, uint32_t g)
{
    uint32_t i;
    for (i = 0; i < QRX_OS4_MAX_FILES; i++)
        if (o->files[i] == g && g)
            return (int)i;
    return -1;
}

/* fgetc's read buffer (FILE_BUF in the FILE, newlib's _p and _r at 0 and 4): bytes the host
 * file is ahead of the program by, given back before any other use of the file */
#define FILE_BUF 152u
#define FILE_BUFSIZE 4096u

static FILE *hostfp(qrx_mos_t *m, qrx_os4_t *o, uint32_t g)
{
    int i = file_slot(o, g);
    FILE *fp = i < 0 ? NULL : (FILE *)o->hostfp[i];
    if (fp && (int32_t)qrx_mos_rd32(m, g + 4) > 0) {
        fseek(fp, -(long)(int32_t)qrx_mos_rd32(m, g + 4), SEEK_CUR);
        qrx_mos_wr32(m, g + 4, 0);
    }
    return fp;
}

static uint32_t new_file(qrx_mos_t *m, qrx_os4_t *o, FILE *fp, int fd, int perm)
{
    uint32_t i, g;
    for (i = 0; i < QRX_OS4_MAX_FILES && o->files[i]; i++)
        ;
    if (i == QRX_OS4_MAX_FILES)
        return 0;
    g = perm ? qrx_mos_perm(m, FILE_SIZE, 8) : qrx_mos_alloc(m, FILE_SIZE, MEMF_CLEAR);
    if (!g)
        return 0;
    qrx_mos_wr16(m, g + 12, 0x0008 | 0x0004);   /* _flags: __SRW-ish, in use */
    qrx_mos_wr16(m, g + 14, (uint16_t)fd);      /* _file */
    qrx_mos_wr32(m, g + 28, o->reent);          /* _data */
    o->files[i] = g;
    o->hostfp[i] = fp;
    return g;
}

/* Host path of a guest path: PROGDIR: and the assigns QRXMorphOS knows; otherwise as given. */
static void host_path_(qrx_mos_t *m, uint32_t gp, char *out, size_t n);

static void host_path(qrx_mos_t *m, uint32_t gp, char *out, size_t n)
{
    host_path_(m, gp, out, n);
    if (qrx_mos_env_on("QRX_OS4_PATHDEBUG")) {
        char p[512];
        qrx_mos_str(m, gp, p, sizeof(p));
        qrx_mos_log(m, "newlib path \"%s\" -> \"%s\"", p, out);
    }
}

static void host_path_(qrx_mos_t *m, uint32_t gp, char *out, size_t n)
{
    char p[512];
    const char *colon;
    uint32_t i;
    qrx_mos_str(m, gp, p, sizeof(p));
    colon = strchr(p, ':');
    if (!colon) {
        snprintf(out, n, "%s", p);
        return;
    }
    /* "VOL:/name" is the volume's (drawer's) own name, as newlib reads it (Wesnoth's
     * "PROGDIR:/userdata"): for AmigaDOS (AROS) it would be the parent */
    while (colon[1] == '/')
        memmove((char *)colon + 1, colon + 2, strlen(colon + 2) + 1);
    if (!strncasecmp(p, "PROGDIR:", 8)) {
        snprintf(out, n, "%s/%s", m->progdir, colon + 1);
        return;
    }
    for (i = 0; i < m->nassigns; i++) {
        size_t l = strlen(m->assigns[i].name);
        if ((size_t)(colon - p) == l && !strncasecmp(p, m->assigns[i].name, l)) {
            snprintf(out, n, "%s/%s", m->assigns[i].path, colon + 1);
            return;
        }
    }
#ifdef __AROS__
    snprintf(out, n, "%s", p);           /* in QRX OS One, T:, SYS:, ENV:... are the system's own */
#else
    snprintf(out, n, "%s/%.*s/%s", m->root[0] ? m->root : ".", (int)(colon - p), p, colon + 1);
#endif
}

void qrx_os4_newlib_init(qrx_mos_t *m, qrx_os4_t *o)
{
    uint32_t in, out, err;
    o->reent = qrx_mos_perm(m, 4u * 2048u + 64u, 16);
    in = new_file(m, o, stdin, 0, 1);
    out = new_file(m, o, stdout, 1, 1);
    err = new_file(m, o, stderr, 2, 1);
    qrx_mos_wr32(m, o->reent + 4, in);
    qrx_mos_wr32(m, o->reent + 8, out);
    qrx_mos_wr32(m, o->reent + 12, err);
}

static void set_errno(qrx_mos_t *m, qrx_os4_t *o, int e)
{
    qrx_mos_wr32(m, o->reent, (uint32_t)e);
}

/* ------------------------------------------------------------- functions */

static uint32_t guest_strdup(qrx_mos_t *m, const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1u, g = qrx_mos_alloc(m, n, 0);
    if (g)
        qrx_mos_put(m, g, s, n);
    return g;
}

static void do_exit(qrx_mos_t *m, qrx_os4_t *o, uint32_t code)
{
    while (o->natexit) {
        uint32_t fn = o->atexit_fn[--o->natexit];
        qrx_mos_call_ppc(m, fn, NULL, 0);
    }
    fflush(stdout);
    m->exit_code = code;
    m->exited = 1;
}

static int cmp_ctx_fn;
static qrx_mos_t *cmp_m;
static uint32_t cmp_size;

uint32_t qrx_os4_newlib_start(qrx_mos_t *m, qrx_os4_t *o, uint32_t line, uint32_t len, uint32_t dosdst,
                              uint32_t idosdst, uint32_t mainfn, uint32_t ctors, uint32_t dtors)
{
    {
        uint32_t dosbase = 0, idos = qrx_os4_open(m, o, "dos.library", "main", &dosbase);
        uint32_t argv, argc = 0, i, args[2], rc;
        char *buf = (char *)malloc(len + 1u), *p, *tok[64];
        if (dosdst)
            qrx_mos_wr32(m, dosdst, dosbase);
        if (idosdst)
            qrx_mos_wr32(m, idosdst, idos);
        qrx_mos_get(m, line, buf, len);
        buf[len] = 0;
        tok[argc++] = m->progname;
        for (p = buf; *p && argc < 63;) {          /* Amiga shell quoting: "..." with *" and *n */
            char *start;
            while (*p == ' ' || *p == '\t' || *p == '\n')
                p++;
            if (!*p)
                break;
            if (*p == '"') {
                char *w = ++p;
                start = w;
                while (*p && *p != '"') {
                    if (*p == '*' && p[1]) {
                        p++;
                        *w++ = *p == 'n' ? '\n' : *p == 'e' ? 27 : *p;
                        p++;
                        continue;
                    }
                    *w++ = *p++;
                }
                if (*p)
                    p++;
                *w = 0;
            } else {
                start = p;
                while (*p && *p != ' ' && *p != '\t' && *p != '\n')
                    p++;
                if (*p)
                    *p++ = 0;
            }
            tok[argc++] = start;
        }
        argv = qrx_mos_alloc(m, 4u * (argc + 1u), MEMF_CLEAR);
        for (i = 0; i < argc; i++)
            qrx_mos_wr32(m, argv + 4u * i, guest_strdup(m, tok[i]));
        free(buf);
        /* constructors run last to first, as GCC orders them */
        {
            uint32_t n = 0, k;
            while (ctors && n < 4096 && qrx_mos_rd32(m, ctors + 4u + 4u * n))
                n++;
            for (k = n; k > 0 && !m->exited; k--)
                qrx_mos_call_ppc(m, qrx_mos_rd32(m, ctors + 4u * k), NULL, 0);
            (void)args;
            (void)rc;
            if (m->exited)
                return 0;
            /* main(argc, argv) runs at the top level, not nested in this call: there the
             * program's processes can take turns (a nested call cannot wait). It returns to
             * the after-main service (qrx_os4_newlib_after_main), which runs the atexit
             * functions and .dtors and then returns to this call's caller. */
            o->start_lr = m->ppc.cpu.lr;
            o->start_dtors = dtors;
            if (getenv("QRX_OS4_WB")) {
                /* started from the Workbench (QRX_OS4_WB): argc 0 and argv the WBStartup message,
                 * sm_Process 20, sm_Segment 24, sm_NumArgs 28, sm_ToolWindow 32, sm_ArgList 36;
                 * its one WBArg is the program: the lock of its drawer and its name */
                uint32_t wb = qrx_mos_alloc(m, 64, MEMF_CLEAR), arg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
                uint32_t d[8] = { 0 }, pd = guest_strdup(m, "PROGDIR:");
                if (wb && arg && pd) {
                    d[1] = pd;
                    d[2] = (uint32_t)-2;                                   /* SHARED_LOCK */
                    qrx_mos_wr8(m, wb + 8, 5);                             /* NT_MESSAGE */
                    qrx_mos_wr16(m, wb + 18, 40);
                    qrx_mos_wr32(m, wb + 20, m->process + 92);             /* pr_MsgPort */
                    qrx_mos_wr32(m, wb + 28, 1);
                    qrx_mos_wr32(m, wb + 36, arg);
                    qrx_mos_wr32(m, arg, qrx_os4_mos_call(m, "dos.library", -84, d, NULL));   /* Lock */
                    qrx_mos_wr32(m, arg + 4, guest_strdup(m, m->progname));
                    argc = 0;
                    argv = wb;
                }
            }
            m->ppc.cpu.gpr[3] = argc;
            m->ppc.cpu.gpr[4] = argv;
            m->ppc.cpu.lr = qrx_os4_jump_stub(m, o->after_main, mainfn);
        }
        return argc;
    }
}


/* ------------------------------------------------------------- iconv
 * iconv_open (offset 264, not named in the SDK's interface), iconv and iconv_close between
 * UTF-8, ISO-8859-1/ASCII, UTF-16 and UTF-32/UCS-4/WCHAR_T (big endian unless named LE);
 * boost::locale and SDL convert with it. A handle is 1 + a slot of the table below. */
enum { CS_UTF8, CS_LATIN1, CS_ASCII, CS_UTF16BE, CS_UTF16LE, CS_UTF32BE, CS_UTF32LE, CS_NONE };
static struct { int used, from, to; } ic[32];

static int cs_of(const char *n)
{
    char u[64];
    size_t i;
    for (i = 0; n[i] && i + 1 < sizeof(u); i++)
        u[i] = (char)toupper((unsigned char)n[i]);
    u[i] = 0;
    if (strchr(u, '/'))
        *strchr(u, '/') = 0;                    /* "//TRANSLIT", "//IGNORE" */
    if (!strcmp(u, "UTF-8") || !strcmp(u, "UTF8") || !u[0]) return CS_UTF8;
    if (!strcmp(u, "ISO-8859-1") || !strcmp(u, "ISO8859-1") || !strcmp(u, "LATIN1") || !strcmp(u, "ISO_8859-1") ||
        !strcmp(u, "CP1252") || !strcmp(u, "WINDOWS-1252")) return CS_LATIN1;
    if (!strcmp(u, "ASCII") || !strcmp(u, "US-ASCII") || !strcmp(u, "ANSI_X3.4-1968")) return CS_ASCII;
    if (!strcmp(u, "UTF-16") || !strcmp(u, "UTF-16BE") || !strcmp(u, "UCS-2") || !strcmp(u, "UCS-2BE") ||
        !strcmp(u, "UTF16")) return CS_UTF16BE;
    if (!strcmp(u, "UTF-16LE") || !strcmp(u, "UCS-2LE")) return CS_UTF16LE;
    if (!strcmp(u, "UTF-32") || !strcmp(u, "UTF-32BE") || !strcmp(u, "UCS-4") || !strcmp(u, "UCS-4BE") ||
        !strcmp(u, "WCHAR_T") || !strcmp(u, "UTF32")) return CS_UTF32BE;
    if (!strcmp(u, "UTF-32LE") || !strcmp(u, "UCS-4LE")) return CS_UTF32LE;
    return CS_NONE;
}

/* one character from p (n bytes there): its length, 0 when more bytes are needed, -1 when bad */
static int cs_decode(int cs, const uint8_t *p, size_t n, uint32_t *c)
{
    switch (cs) {
    case CS_LATIN1: case CS_ASCII:
        if (!n) return 0;
        *c = p[0];
        return 1;
    case CS_UTF16BE: case CS_UTF16LE: {
        uint32_t a, b;
        if (n < 2) return 0;
        a = cs == CS_UTF16BE ? (uint32_t)(p[0] << 8 | p[1]) : (uint32_t)(p[1] << 8 | p[0]);
        if (a >= 0xD800 && a < 0xDC00) {
            if (n < 4) return 0;
            b = cs == CS_UTF16BE ? (uint32_t)(p[2] << 8 | p[3]) : (uint32_t)(p[3] << 8 | p[2]);
            *c = 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00);
            return 4;
        }
        *c = a;
        return 2;
    }
    case CS_UTF32BE: case CS_UTF32LE:
        if (n < 4) return 0;
        *c = cs == CS_UTF32BE ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                              : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
        return 4;
    default: {                                  /* UTF-8 */
        int len, i;
        if (!n) return 0;
        if (p[0] < 0x80) { *c = p[0]; return 1; }
        len = p[0] >= 0xF0 ? 4 : p[0] >= 0xE0 ? 3 : p[0] >= 0xC0 ? 2 : -1;
        if (len < 0) return -1;
        if (n < (size_t)len) return 0;
        *c = p[0] & (0x7F >> len);
        for (i = 1; i < len; i++) {
            if ((p[i] & 0xC0) != 0x80) return -1;
            *c = *c << 6 | (p[i] & 0x3F);
        }
        return len;
    }
    }
}

/* c into p (room n): its length, 0 when there is no room, -1 when it cannot be written */
static int cs_encode(int cs, uint32_t c, uint8_t *p, size_t n)
{
    switch (cs) {
    case CS_LATIN1: case CS_ASCII:
        if (c >= (cs == CS_ASCII ? 0x80u : 0x100u)) return -1;
        if (!n) return 0;
        p[0] = (uint8_t)c;
        return 1;
    case CS_UTF16BE: case CS_UTF16LE: {
        uint32_t u[2];
        int k = 1, i;
        if (c >= 0x10000) { c -= 0x10000; u[0] = 0xD800 + (c >> 10); u[1] = 0xDC00 + (c & 0x3FF); k = 2; }
        else u[0] = c;
        if (n < (size_t)(2 * k)) return 0;
        for (i = 0; i < k; i++) {
            p[2 * i] = (uint8_t)(cs == CS_UTF16BE ? u[i] >> 8 : u[i]);
            p[2 * i + 1] = (uint8_t)(cs == CS_UTF16BE ? u[i] : u[i] >> 8);
        }
        return 2 * k;
    }
    case CS_UTF32BE: case CS_UTF32LE:
        if (n < 4) return 0;
        if (cs == CS_UTF32BE) { p[0] = (uint8_t)(c >> 24); p[1] = (uint8_t)(c >> 16); p[2] = (uint8_t)(c >> 8); p[3] = (uint8_t)c; }
        else { p[3] = (uint8_t)(c >> 24); p[2] = (uint8_t)(c >> 16); p[1] = (uint8_t)(c >> 8); p[0] = (uint8_t)c; }
        return 4;
    default: {
        int len = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4, i;
        if (n < (size_t)len) return 0;
        if (len == 1) { p[0] = (uint8_t)c; return 1; }
        for (i = len - 1; i > 0; i--) { p[i] = (uint8_t)(0x80 | (c & 0x3F)); c >>= 6; }
        p[0] = (uint8_t)((0xF00u >> len) | c);
        return len;
    }
    }
}


/* ---- sockets: bsdsocket's errno (BSD numbers) in newlib's */
static uint8_t o_sock[1024], o_sock_nb[1024];

static uint32_t sock_errno(uint32_t e)
{
    static const uint16_t map[][2] = { { 35, 11 }, { 36, 119 }, { 37, 120 }, { 38, 108 }, { 39, 121 },
                                       { 40, 122 }, { 41, 107 }, { 42, 109 }, { 43, 123 }, { 45, 95 },
                                       { 47, 106 }, { 48, 112 }, { 49, 125 }, { 50, 115 }, { 51, 114 },
                                       { 53, 113 }, { 54, 104 }, { 55, 105 }, { 56, 127 }, { 57, 128 },
                                       { 60, 116 }, { 61, 111 }, { 64, 117 }, { 65, 118 } };
    unsigned i;
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (map[i][0] == e)
            return map[i][1];
    return e;
}

static void sock_fail(qrx_mos_t *m, qrx_os4_t *o)
{
    uint32_t none[6] = { 0 };
    int found;
    qrx_mos_wr32(m, o->reent, sock_errno(qrx_os4_bsd_call(m, "Errno", none, &found)));
}

static uint32_t sock_ret(qrx_mos_t *m, qrx_os4_t *o, uint32_t r)
{
    if (r == 0xFFFFFFFFu)
        sock_fail(m, o);
    return r;
}

/* getaddrinfo(node, service, hints, res) on gethostbyname: IPv4 addresses, each struct addrinfo
 * (BSD order: flags, family, socktype, protocol, addrlen, canonname, addr, next) with its
 * sockaddr_in (sin_len, sin_family, port, address) behind it */
static uint32_t getaddrinfo_g(qrx_mos_t *m, qrx_os4_t *o, uint32_t node, uint32_t serv, uint32_t hints,
                              uint32_t res)
{
    char sv[64] = "";
    uint32_t addrs[16], n = 0, port = 0, socktype = 1, proto = 0, flags = 0, head = 0, prev = 0, i;
    (void)o;
    if (!res)
        return 8;
    qrx_mos_wr32(m, res, 0);
    if (hints) {
        flags = qrx_mos_rd32(m, hints);
        if (qrx_mos_rd32(m, hints + 4) && qrx_mos_rd32(m, hints + 4) != 2u)
            return 5;                                   /* EAI_FAMILY: IPv4 only */
        if (qrx_mos_rd32(m, hints + 8))
            socktype = qrx_mos_rd32(m, hints + 8);
        proto = qrx_mos_rd32(m, hints + 12);
    }
    if (serv) {
        qrx_mos_str(m, serv, sv, sizeof(sv));
        if (!strcmp(sv, "http")) port = 80;
        else if (!strcmp(sv, "https")) port = 443;
        else port = (uint32_t)atoi(sv);
    }
    if (!node) {
        addrs[n++] = (flags & 1u) ? 0 : 0x7F000001u;      /* AI_PASSIVE: any, else loopback */
    } else {
        char h[256];
        uint32_t args[6] = { node, 0, 0, 0, 0, 0 }, r;
        int found;
        qrx_mos_str(m, node, h, sizeof(h));
        r = qrx_os4_bsd_call(m, "inet_addr", args, &found);
        if (found && r != 0xFFFFFFFFu) {
            addrs[n++] = r;
        } else {
            uint32_t he, list;
            if (flags & 4u)                              /* AI_NUMERICHOST */
                return 8;
            he = qrx_os4_bsd_call(m, "gethostbyname", args, &found);
            if (!found || !he || he == 0xFFFFFFFFu || qrx_mos_rd32(m, he + 8) != 2u)
                return 8;                                /* EAI_NONAME */
            list = qrx_mos_rd32(m, he + 16);
            while (list && n < 16 && qrx_mos_rd32(m, list + 4u * n))
                n++, addrs[n - 1] = qrx_mos_rd32(m, qrx_mos_rd32(m, list + 4u * (n - 1)));
            if (!n)
                return 8;
        }
    }
    for (i = 0; i < n; i++) {
        uint32_t ai = qrx_mos_alloc(m, 48, MEMF_CLEAR);
        if (!ai)
            break;
        qrx_mos_wr32(m, ai + 4, 2);
        qrx_mos_wr32(m, ai + 8, socktype);
        qrx_mos_wr32(m, ai + 12, proto);
        qrx_mos_wr32(m, ai + 16, 16);
        qrx_mos_wr32(m, ai + 24, ai + 32);
        qrx_mos_wr8(m, ai + 32, 16);
        qrx_mos_wr8(m, ai + 33, 2);
        qrx_mos_wr16(m, ai + 34, (uint16_t)port);
        qrx_mos_wr32(m, ai + 36, addrs[i]);
        if (prev)
            qrx_mos_wr32(m, prev + 28, ai);
        else
            head = ai;
        prev = ai;
    }
    qrx_mos_wr32(m, res, head);
    return head ? 0 : 10;                                /* EAI_MEMORY */
}

uint32_t qrx_os4_newlib_call(qrx_mos_t *m, qrx_os4_t *o, uint32_t offset, const char *name,
                             int *handled)
{
    sink_t s;
    va_t v;
    char a[1024], b[1024];
    (void)offset;
    *handled = 1;
    {
        /* the 64-bit and "o" variants are the 32-bit functions here (files below 4 GB) */
        static const char *const alias[][2] = { { "fopen64", "fopen" }, { "freopen64", "freopen" },
                                                { "fseeko", "fseek" }, { "ftello", "ftell" },
                                                { "stat64", "stat" }, { "fstat64", "fstat" },
                                                { "lstat64", "lstat" }, { "tmpfile64", "tmpfile" } };
        unsigned k;
        for (k = 0; k < sizeof(alias) / sizeof(alias[0]); k++)
            if (name[0] == alias[k][0][0] && !strcmp(name, alias[k][0])) {
                name = alias[k][1];
                break;
            }
    }
    if (offset == 264)
        name = "iconv_open";                 /* not named in the SDK's interface */
    memset(&s, 0, sizeof(s));
    s.m = m;
    if (m->trace)
        qrx_mos_log(m, "newlib %s(%08x, %08x, %08x) lr %08x", name, R(0), R(1), R(2), m->ppc.cpu.lr);

/* (about 200 names are compared before the last ones: the first two characters first, a strcmp
 * into AROS' C library only when they match, cut the cost of each C library call a lot) */
#define IS(x) (name[0] == (x)[0] && name[1] == (x)[1] && !strcmp(name, x))
    /* ---- the private start of newlib.library (offset 80), which the startup code of libc.a
     * (crtbegin) calls: r4/r5 the argument line, r6/r7 where DOSBase and IDOS go, r8 the function
     * that calls main(argc, argv), and the 10th and 11th arguments (the caller's parameter save
     * area) .ctors and .dtors; its return value is the program's. */
    if (offset == 80) {
        uint32_t sp = m->ppc.cpu.gpr[1];
        return qrx_os4_newlib_start(m, o, R(1), R(2), R(3), R(4), R(5), qrx_mos_rd32(m, sp + 12),
                                    qrx_mos_rd32(m, sp + 16));
    }
    /* ---- reent, errno, process */
    if (IS("__getreent") || IS("__errno") || IS("___errno"))
        return o->reent;
    if (IS("exit") || IS("_exit") || IS("_Exit")) {
        do_exit(m, o, R(0));
        return 0;
    }
    if (IS("abort")) {
        fflush(stdout);
        qrx_mos_stop(m, "abort() called");
        return 0;
    }
    if (IS("signal") || IS("raise"))
        return 0;                        /* SIG_DFL: no signals are delivered here */
    if (IS("atexit")) {
        if (o->natexit < 32)
            o->atexit_fn[o->natexit++] = R(0);
        return 0;
    }
    if (IS("stat") || IS("lstat") || IS("fstat")) {
        /* newlib's struct stat on PowerPC: st_mode at 4, st_size at 16, st_mtime at 28 */
        struct stat st;
        uint32_t sb = R(1);
        int ok;
        if (IS("fstat")) {
            uint32_t i;
            FILE *fp = NULL;
            for (i = 0; i < QRX_OS4_MAX_FILES; i++)
                if (o->files[i] && qrx_mos_rd16(m, o->files[i] + 14) == (uint16_t)R(0)) {
                    fp = hostfp(m, o, o->files[i]);
                    break;
                }
            ok = fp ? fstat(fileno(fp), &st) == 0 : R(0) <= 2 && fstat((int)R(0), &st) == 0;
        } else {
            host_path(m, R(0), a, sizeof(a));
            ok = stat(a, &st) == 0;
            if (qrx_mos_env_on("QRX_OS4_PATHDEBUG"))
                qrx_mos_log(m, "newlib stat \"%s\": %s, mode 0%o", a, ok ? "there" : "not there",
                            ok ? (unsigned)st.st_mode : 0u);
        }
        if (!ok || !sb) {
            qrx_mos_wr32(m, o->reent, 2);              /* errno ENOENT */
            return (uint32_t)-1;
        }
        memset(m->mem + sb, 0, 60);
        qrx_mos_wr16(m, sb + 2, (uint16_t)st.st_ino);
        qrx_mos_wr32(m, sb + 4, (uint32_t)st.st_mode);
        qrx_mos_wr16(m, sb + 8, 1);
        qrx_mos_wr32(m, sb + 16, (uint32_t)st.st_size);
        qrx_mos_wr32(m, sb + 20, (uint32_t)st.st_atime);
        qrx_mos_wr32(m, sb + 28, (uint32_t)st.st_mtime);
        qrx_mos_wr32(m, sb + 36, (uint32_t)st.st_ctime);
        qrx_mos_wr32(m, sb + 44, 4096);
        qrx_mos_wr32(m, sb + 48, (uint32_t)((st.st_size + 511) / 512));
        return 0;
    }
    if (IS("strlwr") || IS("strupr")) {
        uint32_t p = R(0), i;
        for (i = 0; p && qrx_mos_valid(m, p + i, 1) && m->mem[p + i]; i++)
            m->mem[p + i] = (uint8_t)(IS("strlwr") ? tolower(m->mem[p + i]) : toupper(m->mem[p + i]));
        return p;
    }
    if (IS("clock_gettime")) {
        /* (clock, timespec): CLOCK_REALTIME 0, CLOCK_MONOTONIC 1; two 32-bit words */
        struct timespec ts;
        clock_gettime(R(0) == 1u ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts);
        if (R(1)) {
            qrx_mos_wr32(m, R(1), (uint32_t)ts.tv_sec);
            qrx_mos_wr32(m, R(1) + 4, (uint32_t)ts.tv_nsec);
        }
        return 0;
    }
    if (IS("gettimeofday")) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        if (R(0)) {
            qrx_mos_wr32(m, R(0), (uint32_t)tv.tv_sec);
            qrx_mos_wr32(m, R(0) + 4, (uint32_t)tv.tv_usec);
        }
        return 0;
    }
    if (IS("geteuid") || IS("getuid") || IS("getegid") || IS("getgid"))
        return 0;
    if (IS("getenv")) {
        const char *e;
        qrx_mos_str(m, R(0), a, sizeof(a));
        e = getenv(a);
        return e ? guest_strdup(m, e) : 0;
    }
    if (IS("setenv") || IS("unsetenv")) {
        /* the host's environment, which getenv reads */
        char v[1024];
        qrx_mos_str(m, R(0), a, sizeof(a));
        if (IS("unsetenv"))
            return (uint32_t)unsetenv(a);
        qrx_mos_str(m, R(1), v, sizeof(v));
        return (uint32_t)setenv(a, v, (int)R(2));
    }
    if (IS("iconv_open")) {
        int f, t, k;
        qrx_mos_str(m, R(0), a, sizeof(a));
        qrx_mos_str(m, R(1), b, sizeof(b));
        t = cs_of(a);
        f = cs_of(b);
        for (k = 0; k < 32 && ic[k].used; k++)
            ;
        if (t == CS_NONE || f == CS_NONE || k == 32) {
            qrx_mos_log(m, "iconv_open(\"%s\", \"%s\"): not done", a, b);
            set_errno(m, o, EINVAL);
            return 0xFFFFFFFFu;
        }
        ic[k].used = 1;
        ic[k].from = f;
        ic[k].to = t;
        return (uint32_t)k + 1u;
    }
    if (IS("iconv_close") || IS("_iconv_close_r")) {
        uint32_t h = IS("iconv_close") ? R(0) : R(1);
        if (h >= 1 && h <= 32)
            ic[h - 1].used = 0;
        return 0;
    }
    if (IS("iconv") || IS("_iconv_r")) {
        /* (cd, char **in, size_t *inleft, char **out, size_t *outleft) */
        int sh = IS("_iconv_r");
        uint32_t h = R(0 + sh), pin = R(1 + sh), pinl = R(2 + sh), pout = R(3 + sh), poutl = R(4 + sh);
        uint32_t in, inl, out, outl;
        if (h < 1 || h > 32 || !ic[h - 1].used) {
            set_errno(m, o, EBADF);
            return 0xFFFFFFFFu;
        }
        if (!pin || !qrx_mos_rd32(m, pin))       /* reset the state: none here */
            return 0;
        in = qrx_mos_rd32(m, pin);
        inl = qrx_mos_rd32(m, pinl);
        out = pout ? qrx_mos_rd32(m, pout) : 0;
        outl = poutl ? qrx_mos_rd32(m, poutl) : 0;
        while (inl) {
            uint32_t c;
            int k = cs_decode(ic[h - 1].from, m->mem + in, inl, &c), w;
            if (k <= 0) {
                set_errno(m, o, k == 0 ? 22 : 138);           /* newlib: EINVAL, EILSEQ */
                break;
            }
            w = cs_encode(ic[h - 1].to, c, m->mem + out, outl);
            if (w < 0)
                w = cs_encode(ic[h - 1].to, '?', m->mem + out, outl);
            if (w <= 0) {
                set_errno(m, o, 7);                          /* newlib E2BIG */
                break;
            }
            in += (uint32_t)k;
            inl -= (uint32_t)k;
            out += (uint32_t)w;
            outl -= (uint32_t)w;
        }
        qrx_mos_wr32(m, pin, in);
        qrx_mos_wr32(m, pinl, inl);
        if (pout) qrx_mos_wr32(m, pout, out);
        if (poutl) qrx_mos_wr32(m, poutl, outl);
        return inl ? 0xFFFFFFFFu : 0;
    }
    if (IS("dup2"))                         /* the standard streams stay as they are */
        return R(1);
    if (IS("localeconv")) {
        /* struct lconv of the C locale: ten strings, then the CHAR_MAX fields */
        static uint32_t lc;
        if (!lc && (lc = qrx_mos_perm(m, 64, 4)) != 0) {
            uint32_t dot = qrx_mos_perm_str(m, "."), empty = qrx_mos_perm_str(m, ""), k;
            for (k = 0; k < 10; k++)
                qrx_mos_wr32(m, lc + 4u * k, k == 0 ? dot : empty);
            for (k = 40; k < 64; k++)
                qrx_mos_wr8(m, lc + k, 127);
        }
        return lc;
    }
    if (IS("setlocale"))
        return qrx_mos_perm_str(m, "C");
    if (IS("time")) {
        uint32_t t = (uint32_t)time(NULL);
        if (R(0))
            qrx_mos_wr32(m, R(0), t);
        return t;
    }
    if (IS("clock"))
        return (uint32_t)(clock() / (CLOCKS_PER_SEC / 50));   /* CLOCKS_PER_SEC is 50 on AmigaOS 4 */
    if (IS("srand")) {
        srand(R(0));
        return 0;
    }
    if (IS("rand"))
        return (uint32_t)(rand() & 0x7FFFFFFF);
    if (IS("srandom")) {
        srand(R(0));
        return 0;
    }
    if (IS("random"))
        return (uint32_t)(rand() & 0x7FFFFFFF);
    if (IS("initstate") || IS("setstate")) {
        /* the generator keeps its own state; the previous state block given back is ours */
        static uint32_t st;
        uint32_t prev;
        if (!st)
            st = qrx_mos_perm(m, 256, 4);
        prev = st;
        if (IS("initstate"))
            srand(R(0));
        return prev;
    }
    if (IS("strerror")) {
        static uint32_t buf;
        if (!buf)
            buf = qrx_mos_perm(m, 64, 4);
        snprintf(a, sizeof(a), "%s", R(0) == 2 ? "No such file or directory" : R(0) == 13 ? "Permission denied" :
                 R(0) == 12 ? "Out of memory" : R(0) == 17 ? "File exists" : R(0) == 22 ? "Invalid argument" : "Error");
        if (buf)
            qrx_mos_put(m, buf, a, (uint32_t)strlen(a) + 1u);
        return buf;
    }
    if (IS("getpid"))
        return 1;
    /* ---- sockets: newlib's BSD functions on bsdsocket.library (QRXMorphOS' bsdsocket, in QRX OS
     * One through QRXHostSocket to the host's network); errno in newlib's numbers */
    {
        static const char *const sk[] = { "socket", "bind", "listen", "accept", "connect", "sendto", "send",
                                          "recvfrom", "recv", "shutdown", "setsockopt", "getsockopt",
                                          "getsockname", "getpeername", "gethostbyname", "gethostbyaddr",
                                          "getservbyname", "inet_addr", "inet_ntoa", "gethostname",
                                          "sendmsg", "recvmsg" };
        unsigned k;
        for (k = 0; k < sizeof(sk) / sizeof(sk[0]); k++)
            if (IS(sk[k])) {
                uint32_t args[6], r;
                int found;
                for (int i = 0; i < 6; i++)
                    args[i] = R(i);
                if (IS("inet_ntoa"))           /* struct in_addr by value: its word in r3 */
                    args[0] = R(0);
                r = qrx_os4_bsd_call(m, name, args, &found);
                if (!found) {
                    set_errno(m, o, ENOSYS);
                    return (uint32_t)-1;
                }
                if ((IS("socket") || IS("accept")) && r != 0xFFFFFFFFu && r < 1024u)
                    o_sock[r] = 1;
                if (IS("getsockopt") && r == 0 && R(1) == 0xFFFFu && R(2) == 0x1007u && R(3))
                    qrx_mos_wr32(m, R(3), sock_errno(qrx_mos_rd32(m, R(3))));    /* SO_ERROR */
                if (r == 0xFFFFFFFFu && !IS("inet_addr"))
                    sock_fail(m, o);
                return r;
            }
    }
    if (IS("_get_osfhandle")) {
        /* (fd): a socket's handle is its bsdsocket descriptor, which is the fd here (PuTTY hands it
         * to WaitSelect); other files have none to give */
        if (R(0) < 1024u && o_sock[R(0)])
            return R(0);
        set_errno(m, o, EBADF);
        return (uint32_t)-1;
    }
    if (IS("closesocket") || ((IS("close") || IS("ioctl")) && R(0) < 1024u && o_sock[R(0)])) {
        uint32_t args[6] = { R(0), R(1), R(2), 0, 0, 0 }, r;
        int found;
        if (IS("ioctl"))
            return sock_ret(m, o, qrx_os4_bsd_call(m, "IoctlSocket", args, &found));
        if (R(0) < 1024u)
            o_sock[R(0)] = 0;
        return sock_ret(m, o, qrx_os4_bsd_call(m, "CloseSocket", args, &found));
    }
    if (IS("select") || IS("waitselect")) {
        /* (nfds, read, write, except, timeout[, signal mask]): WaitSelect */
        uint32_t args[6] = { R(0), R(1), R(2), R(3), R(4), IS("waitselect") ? R(5) : 0 };
        int found;
        return sock_ret(m, o, qrx_os4_bsd_call(m, "WaitSelect", args, &found));
    }
    if (IS("fcntl") && R(0) < 1024u && o_sock[R(0)]) {
        /* F_GETFL 3, F_SETFL 4 with O_NONBLOCK (newlib 0x4000): FIONBIO */
        if (R(1) == 3u)
            return 2u | (o_sock_nb[R(0)] ? 0x4000u : 0);
        if (R(1) == 4u) {
            uint32_t on = qrx_mos_alloc(m, 4, MEMF_CLEAR), args[6] = { R(0), 0x8004667Eu, on, 0, 0, 0 }, r;
            int found;
            if (!on)
                return (uint32_t)-1;
            o_sock_nb[R(0)] = (R(2) & 0x4000u) != 0;
            qrx_mos_wr32(m, on, o_sock_nb[R(0)]);
            r = qrx_os4_bsd_call(m, "IoctlSocket", args, &found);
            qrx_mos_dealloc(m, on);
            return sock_ret(m, o, r);
        }
        return 0;
    }
    if (IS("getaddrinfo"))
        return getaddrinfo_g(m, o, R(0), R(1), R(2), R(3));
    if (IS("freeaddrinfo")) {
        uint32_t ai = R(0);
        while (ai && qrx_mos_valid(m, ai, 32)) {
            uint32_t next = qrx_mos_rd32(m, ai + 28);
            qrx_mos_dealloc(m, ai);
            ai = next;
        }
        return 0;
    }
    if (IS("gai_strerror")) {
        static uint32_t msg;
        if (!msg)
            msg = guest_strdup(m, "name not resolved");
        return msg;
    }
    if (IS("fcntl"))                        /* no flags to report or change */
        return 0;
    if (IS("rmdir")) {
        host_path(m, R(0), a, sizeof(a));
        return (uint32_t)rmdir(a);
    }
    if (IS("sleep")) {
        sleep(R(0));
        return 0;
    }
    if (IS("usleep")) {
        usleep(R(0));
        return 0;
    }
    if (IS("localtime") || IS("gmtime") || IS("localtime_r") || IS("gmtime_r")) {
        time_t t = (time_t)(int32_t)qrx_mos_rd32(m, R(0));
        struct tm tm;
        uint32_t g = (IS("localtime_r") || IS("gmtime_r")) ? R(1) : 0;
        static uint32_t tmbuf;
        if (name[0] == 'l')
            localtime_r(&t, &tm);
        else
            gmtime_r(&t, &tm);
        if (!g) {
            if (!tmbuf)
                tmbuf = qrx_mos_perm(m, 44, 4);
            g = tmbuf;
        }
        {
            int32_t f[9] = { tm.tm_sec, tm.tm_min, tm.tm_hour, tm.tm_mday, tm.tm_mon, tm.tm_year,
                             tm.tm_wday, tm.tm_yday, tm.tm_isdst };
            int i;
            for (i = 0; i < 9; i++)
                qrx_mos_wr32(m, g + 4u * (uint32_t)i, (uint32_t)f[i]);
        }
        return g;
    }
    if (IS("mktime")) {
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        tm.tm_sec = (int32_t)qrx_mos_rd32(m, R(0));
        tm.tm_min = (int32_t)qrx_mos_rd32(m, R(0) + 4);
        tm.tm_hour = (int32_t)qrx_mos_rd32(m, R(0) + 8);
        tm.tm_mday = (int32_t)qrx_mos_rd32(m, R(0) + 12);
        tm.tm_mon = (int32_t)qrx_mos_rd32(m, R(0) + 16);
        tm.tm_year = (int32_t)qrx_mos_rd32(m, R(0) + 20);
        tm.tm_isdst = -1;
        return (uint32_t)mktime(&tm);
    }
    if (IS("strftime")) {
        struct tm tm;
        char out[512];
        size_t n;
        memset(&tm, 0, sizeof(tm));
        tm.tm_sec = (int32_t)qrx_mos_rd32(m, R(3));
        tm.tm_min = (int32_t)qrx_mos_rd32(m, R(3) + 4);
        tm.tm_hour = (int32_t)qrx_mos_rd32(m, R(3) + 8);
        tm.tm_mday = (int32_t)qrx_mos_rd32(m, R(3) + 12);
        tm.tm_mon = (int32_t)qrx_mos_rd32(m, R(3) + 16);
        tm.tm_year = (int32_t)qrx_mos_rd32(m, R(3) + 20);
        tm.tm_wday = (int32_t)qrx_mos_rd32(m, R(3) + 24);
        tm.tm_yday = (int32_t)qrx_mos_rd32(m, R(3) + 28);
        qrx_mos_str(m, R(2), a, sizeof(a));
        n = strftime(out, sizeof(out), a, &tm);
        if (n + 1u > R(1))
            return 0;
        qrx_mos_put(m, R(0), out, (uint32_t)n + 1u);
        return (uint32_t)n;
    }

    /* ---- memory */
    if (IS("malloc"))
        return qrx_mos_alloc(m, R(0) ? R(0) : 1u, 0);
    if (IS("calloc"))
        return qrx_mos_alloc(m, R(0) * R(1) ? R(0) * R(1) : 1u, MEMF_CLEAR);
    if (IS("posix_memalign") || IS("memalign") || IS("aligned_alloc")) {
        /* posix_memalign(&p, align, size), memalign/aligned_alloc(align, size): the block with room
         * to round up; an aligned block that starts inside it is not given back by free (as
         * AllocVecTags' AVT_Alignment). Mupen64Plus takes its 512 MB N64 memory this way. */
        int px = IS("posix_memalign");
        uint32_t al = px ? R(1) : R(0), n = px ? R(2) : R(1), p;
        if (al < 8)
            al = 8;
        p = qrx_mos_alloc(m, (n ? n : 1u) + al, 0);
        if (p)
            p = (p + al - 1u) & ~(al - 1u);
        if (px) {
            if (!p)
                return 12;                                   /* ENOMEM */
            qrx_mos_wr32(m, R(0), p);
            return 0;
        }
        return p;
    }
    if (IS("free")) {
        if (R(0) && qrx_mos_alloc_size(m, R(0)))
            qrx_mos_dealloc(m, R(0));
        return 0;
    }
    if (IS("realloc")) {
        uint32_t old = R(0), n = R(1), osz, g;
        if (!old)
            return qrx_mos_alloc(m, n ? n : 1u, 0);
        osz = qrx_mos_alloc_size(m, old);
        g = qrx_mos_alloc(m, n ? n : 1u, 0);
        if (g && osz)
            memmove(m->mem + g, m->mem + old, osz < n ? osz : n);
        if (osz)
            qrx_mos_dealloc(m, old);
        return g;
    }
    if (IS("memcpy") || IS("memmove")) {
        if (R(2) && qrx_mos_valid(m, R(0), R(2)) && qrx_mos_valid(m, R(1), R(2)))
            memmove(m->mem + R(0), m->mem + R(1), R(2));
        return R(0);
    }
    if (IS("bcopy")) {
        if (R(2) && qrx_mos_valid(m, R(0), R(2)) && qrx_mos_valid(m, R(1), R(2)))
            memmove(m->mem + R(1), m->mem + R(0), R(2));
        return 0;
    }
    if (IS("memset")) {
        if (R(2) && qrx_mos_valid(m, R(0), R(2)))
            memset(m->mem + R(0), (int)R(1), R(2));
        return R(0);
    }
    if (IS("bzero")) {
        if (R(1) && qrx_mos_valid(m, R(0), R(1)))
            memset(m->mem + R(0), 0, R(1));
        return 0;
    }
    if (IS("memcmp")) {
        if (!R(2))
            return 0;
        return (uint32_t)memcmp(m->mem + R(0), m->mem + R(1), R(2));
    }
    if (IS("memchr")) {
        uint8_t *p;
        if (!R(2))
            return 0;
        p = (uint8_t *)memchr(m->mem + R(0), (int)(R(1) & 0xFF), R(2));
        return p ? (uint32_t)(p - m->mem) : 0;
    }

    /* ---- setjmp/longjmp: both are here, so the buffer's layout is ours: r1, r2, r13..r31, lr, cr,
     * then f14..f31 (236 of the 256 bytes of newlib's PowerPC jmp_buf) */
    if (IS("setjmp") || IS("_setjmp") || IS("sigsetjmp")) {
        uint32_t b = R(0), i;
        if (!qrx_mos_valid(m, b, 236))
            return 0;
        qrx_mos_wr32(m, b, m->ppc.cpu.gpr[1]);
        qrx_mos_wr32(m, b + 4, m->ppc.cpu.gpr[2]);
        for (i = 13; i < 32; i++)
            qrx_mos_wr32(m, b + 8 + (i - 13) * 4, m->ppc.cpu.gpr[i]);
        qrx_mos_wr32(m, b + 84, m->ppc.cpu.lr);
        qrx_mos_wr32(m, b + 88, m->ppc.cpu.cr);
        for (i = 14; i < 32; i++) {
            qrx_mos_wr32(m, b + 92 + (i - 14) * 8, (uint32_t)(m->ppc.cpu.fpr[i] >> 32));
            qrx_mos_wr32(m, b + 96 + (i - 14) * 8, (uint32_t)m->ppc.cpu.fpr[i]);
        }
        return 0;
    }
    if (IS("longjmp") || IS("_longjmp") || IS("siglongjmp")) {
        uint32_t b = R(0), v = R(1), i;
        if (!qrx_mos_valid(m, b, 236))
            return v;
        m->ppc.cpu.gpr[1] = qrx_mos_rd32(m, b);
        m->ppc.cpu.gpr[2] = qrx_mos_rd32(m, b + 4);
        for (i = 13; i < 32; i++)
            m->ppc.cpu.gpr[i] = qrx_mos_rd32(m, b + 8 + (i - 13) * 4);
        m->ppc.cpu.lr = qrx_mos_rd32(m, b + 84);              /* the call "returns" from setjmp */
        m->ppc.cpu.cr = qrx_mos_rd32(m, b + 88);
        for (i = 14; i < 32; i++)
            m->ppc.cpu.fpr[i] = (uint64_t)qrx_mos_rd32(m, b + 92 + (i - 14) * 8) << 32 | qrx_mos_rd32(m, b + 96 + (i - 14) * 8);
        return v ? v : 1u;
    }

    /* ---- strings: guest memory is one flat block, so the host functions work on it directly */
    if (IS("strlen"))
        return qrx_mos_strlen(m, R(0));
    if (IS("strcpy") || IS("stpcpy")) {
        uint32_t n = qrx_mos_strlen(m, R(1));
        if (!qrx_mos_valid(m, R(0), n + 1u))
            return R(0);
        if (!qrx_mos_valid(m, R(1), n + 1u)) {
            /* a source outside the program's memory (PuTTY's menu labels at 0xff000000 after
             * a menuclass object QRXOS4 cannot make): an empty string, not a host fault */
            qrx_mos_log(m, "newlib %s: source %08x outside the memory, copied as \"\"", name, R(1));
            m->mem[R(0)] = 0;
            return R(0);
        }
        memmove(m->mem + R(0), m->mem + R(1), n + 1u);
        return IS("strcpy") ? R(0) : R(0) + n;
    }
    if (IS("strncpy")) {
        uint32_t n = qrx_mos_strlen(m, R(1)), k = R(2);
        if (n > k)
            n = k;
        memmove(m->mem + R(0), m->mem + R(1), n);
        if (n < k)
            memset(m->mem + R(0) + n, 0, k - n);
        return R(0);
    }
    if (IS("strlcpy")) {
        /* (dst, src, size): returns strlen(src) */
        uint32_t n = qrx_mos_strlen(m, R(1)), k = R(2);
        if (k) {
            uint32_t c = n < k - 1u ? n : k - 1u;
            memmove(m->mem + R(0), m->mem + R(1), c);
            qrx_mos_wr8(m, R(0) + c, 0);
        }
        return n;
    }
    if (IS("strlcat")) {
        uint32_t dl = qrx_mos_strlen(m, R(0)), n = qrx_mos_strlen(m, R(1)), k = R(2);
        if (dl < k) {
            uint32_t c = n < k - dl - 1u ? n : k - dl - 1u;
            memmove(m->mem + R(0) + dl, m->mem + R(1), c);
            qrx_mos_wr8(m, R(0) + dl + c, 0);
        } else
            dl = k;
        return dl + n;
    }
    if (IS("strcat")) {
        uint32_t d = R(0) + qrx_mos_strlen(m, R(0)), n = qrx_mos_strlen(m, R(1));
        memmove(m->mem + d, m->mem + R(1), n + 1u);
        return R(0);
    }
    if (IS("strncat")) {
        uint32_t d = R(0) + qrx_mos_strlen(m, R(0)), n = qrx_mos_strlen(m, R(1));
        if (n > R(2))
            n = R(2);
        memmove(m->mem + d, m->mem + R(1), n);
        qrx_mos_wr8(m, d + n, 0);
        return R(0);
    }
    if (IS("strcmp") || IS("strcoll"))     /* (strcoll: the C locale; Freeciv sorts with it) */
        return (uint32_t)strcmp((char *)m->mem + R(0), (char *)m->mem + R(1));
    if (IS("strncmp"))
        return (uint32_t)strncmp((char *)m->mem + R(0), (char *)m->mem + R(1), R(2));
    if (IS("strcasecmp") || IS("stricmp"))
        return (uint32_t)strcasecmp((char *)m->mem + R(0), (char *)m->mem + R(1));
    if (IS("strncasecmp") || IS("strnicmp"))
        return (uint32_t)strncasecmp((char *)m->mem + R(0), (char *)m->mem + R(1), R(2));
    if (IS("strchr") || IS("index")) {
        char *p = strchr((char *)m->mem + R(0), (int)(R(1) & 0xFF));
        return p ? (uint32_t)((uint8_t *)p - m->mem) : 0;
    }
    if (IS("strrchr") || IS("rindex")) {
        char *p = strrchr((char *)m->mem + R(0), (int)(R(1) & 0xFF));
        return p ? (uint32_t)((uint8_t *)p - m->mem) : 0;
    }
    if (IS("strstr")) {
        char *p = strstr((char *)m->mem + R(0), (char *)m->mem + R(1));
        return p ? (uint32_t)((uint8_t *)p - m->mem) : 0;
    }
    if (IS("strpbrk")) {
        char *p = strpbrk((char *)m->mem + R(0), (char *)m->mem + R(1));
        return p ? (uint32_t)((uint8_t *)p - m->mem) : 0;
    }
    if (IS("strspn"))
        return (uint32_t)strspn((char *)m->mem + R(0), (char *)m->mem + R(1));
    if (IS("strcspn"))
        return (uint32_t)strcspn((char *)m->mem + R(0), (char *)m->mem + R(1));
    if (IS("strdup")) {
        qrx_mos_str(m, R(0), a, sizeof(a));
        return guest_strdup(m, a);
    }
    if (IS("strtok")) {
        static uint32_t last;
        uint32_t p = R(0) ? R(0) : last, d = R(1), start;
        if (!p)
            return 0;
        while (qrx_mos_rd8(m, p) && strchr((char *)m->mem + d, qrx_mos_rd8(m, p)))
            p++;
        if (!qrx_mos_rd8(m, p)) {
            last = 0;
            return 0;
        }
        start = p;
        while (qrx_mos_rd8(m, p) && !strchr((char *)m->mem + d, qrx_mos_rd8(m, p)))
            p++;
        if (qrx_mos_rd8(m, p)) {
            qrx_mos_wr8(m, p, 0);
            last = p + 1;
        } else {
            last = 0;
        }
        return start;
    }
    if (IS("strtol") || IS("strtoul") || IS("atoi") || IS("atol")) {
        char *end;
        long long x;
        qrx_mos_str(m, R(0), a, sizeof(a));
        if (IS("atoi") || IS("atol"))
            return (uint32_t)atol(a);
        x = IS("strtol") ? strtoll(a, &end, (int)R(2)) : (long long)strtoull(a, &end, (int)R(2));
        /* the PowerPC's long is 32 bits: out of range clamps as there (the host's is 64) */
        if (IS("strtol"))
            x = x > INT32_MAX ? INT32_MAX : x < INT32_MIN ? INT32_MIN : x;
        else if ((unsigned long long)x > UINT32_MAX && x > 0)
            x = UINT32_MAX;
        if (R(1))
            qrx_mos_wr32(m, R(1), R(0) + (uint32_t)(end - a));
        return (uint32_t)x;
    }
    if (IS("strtoll") || IS("strtoull") || IS("atoll")) {
        /* long long: the result in r3:r4 (V-MPlayer's option parser read the end pointer of these) */
        char *end = a;
        unsigned long long x;
        qrx_mos_str(m, R(0), a, sizeof(a));
        x = IS("strtoull") ? strtoull(a, &end, (int)R(2)) : (unsigned long long)strtoll(a, &end, IS("atoll") ? 10 : (int)R(2));
        if (!IS("atoll") && R(1))
            qrx_mos_wr32(m, R(1), R(0) + (uint32_t)(end - a));
        m->ppc.cpu.gpr[4] = (uint32_t)x;
        return (uint32_t)(x >> 32);
    }
    if (IS("nl_langinfo")) {
        /* newlib's items (langinfo.h) in the C locale; never NULL ("" for the others, as POSIX says) */
        static uint32_t kept[64];
        static const char *const c_locale[] = {
            "ISO-8859-1", "%a %b %e %H:%M:%S %Y", "%m/%d/%y", "%H:%M:%S", "%I:%M:%S %p", "AM", "PM",
            "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
            "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat",
            "January", "February", "March", "April", "May", "June", "July", "August", "September",
            "October", "November", "December",
            "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
            "", "", "", "", "", ".", "", "^[yY]", "^[nN]", "yes", "no", "-" };
        uint32_t item = R(0), n = sizeof(c_locale) / sizeof(c_locale[0]);
        if (item >= n)
            item = n;                           /* "" */
        if (item < 64 && !kept[item])
            kept[item] = qrx_mos_perm_str(m, item < n ? c_locale[item] : "");
        return item < 64 ? kept[item] : 0;
    }
    if (IS("strtod") || IS("atof")) {
        char *end;
        double d;
        qrx_mos_str(m, R(0), a, sizeof(a));
        d = strtod(a, &end);
        if (IS("strtod") && R(1))
            qrx_mos_wr32(m, R(1), R(0) + (uint32_t)(end - a));
        set_fret(m, d);
        return 0;
    }
    if (IS("toupper"))
        return (uint32_t)toupper((int)R(0));
    if (IS("tolower"))
        return (uint32_t)tolower((int)R(0));

    /* ---- formatted output */
    if (IS("printf") || IS("vprintf") || IS("fprintf") || IS("vfprintf") || IS("sprintf") ||
        IS("vsprintf") || IS("snprintf") || IS("vsnprintf") || IS("asprintf") || IS("vasprintf")) {
        int fi = 0;
        uint32_t fmt;
        int is_v = name[0] == 'v' || !strncmp(name, "va", 2);
        if (IS("printf") || IS("vprintf")) {
            s.fp = stdout;
        } else if (IS("fprintf") || IS("vfprintf")) {
            s.fp = hostfp(m, o, R(0));
            fi = 1;
            if (!s.fp)
                return (uint32_t)-1;
        } else if (IS("sprintf") || IS("vsprintf")) {
            s.buf = R(0);
            s.size = 0x7FFFFFFF;
            fi = 1;
        } else if (IS("snprintf") || IS("vsnprintf")) {
            s.buf = R(0);
            s.size = R(1);
            fi = 2;
        } else {                         /* asprintf: into a host buffer first */
            fi = 1;
        }
        fmt = R(fi);
        if (is_v)
            va_from_list(m, &v, R(fi + 1));
        else
            va_direct(m, &v, fi + 1);
        if (IS("asprintf") || IS("vasprintf")) {
            sink_t t;
            uint32_t g;
            memset(&t, 0, sizeof(t));
            t.m = m;
            t.buf = qrx_mos_alloc(m, 4096, MEMF_CLEAR);
            t.size = 4096;
            do_format(m, &t, fmt, &v);
            g = t.buf;
            if (g)
                qrx_mos_wr8(m, g + (t.len < 4095u ? t.len : 4095u), 0);
            qrx_mos_wr32(m, R(0), g);
            return t.count;
        }
        do_format(m, &s, fmt, &v);
        if (s.buf && s.size)
            qrx_mos_wr8(m, s.buf + (s.len < s.size ? s.len : s.size - 1u), 0);
        return s.count;
    }
    if (IS("puts")) {
        qrx_mos_str(m, R(0), a, sizeof(a));
        fputs(a, stdout);
        fputc('\n', stdout);
        return 1;
    }
    if (IS("putchar"))
        return (uint32_t)fputc((int)R(0), stdout);
    if (IS("fputs")) {
        FILE *fp = hostfp(m, o, R(1));
        uint32_t len = qrx_mos_strlen(m, R(0));
        if (!fp)
            return (uint32_t)-1;
        fwrite(m->mem + R(0), 1, len, fp);
        return 1;
    }
    if (IS("fputc") || IS("putc") || IS("__swbuf_r") || IS("__swbuf")) {
        int r_ = IS("__swbuf_r") ? 1 : 0;
        FILE *fp = hostfp(m, o, R(r_ + 1));
        if (!fp)
            return (uint32_t)-1;
        return (uint32_t)fputc((int)(R(r_) & 0xFF), fp);
    }
    if (IS("fwrite")) {
        FILE *fp = hostfp(m, o, R(3));
        uint32_t n = R(1) * R(2);
        if (!fp || !qrx_mos_valid(m, R(0), n))
            return 0;
        return R(1) ? (uint32_t)(fwrite(m->mem + R(0), 1, n, fp) / R(1)) : 0;
    }
    if (IS("fflush")) {
        FILE *fp = R(0) ? hostfp(m, o, R(0)) : NULL;
        fflush(fp);
        return 0;
    }

    /* ---- descriptors: the FILE whose _file (14) it is (fopen's, open's, 0-2 the standard ones) */
    if (IS("open") || IS("open64")) {
        /* (path, flags, mode): O_WRONLY 1, O_RDWR 2, O_APPEND 8, O_CREAT 0x200, O_TRUNC 0x400 */
        uint32_t fl = R(1);
        const char *md = (fl & 3u) == 0 ? "rb" : (fl & 0x400u) ? ((fl & 3u) == 2 ? "w+b" : "wb")
                       : (fl & 8u) ? ((fl & 3u) == 2 ? "a+b" : "ab") : (fl & 3u) == 2 ? "r+b" : "r+b";
        FILE *fp;
        uint32_t g;
        host_path(m, R(0), a, sizeof(a));
        fp = fopen(a, md);
        if (!fp && (fl & 0x200u))
            fp = fopen(a, (fl & 3u) == 2 ? "w+b" : "wb");
        if (!fp) {
            set_errno(m, o, errno);
            return (uint32_t)-1;
        }
        g = new_file(m, o, fp, fileno(fp), 0);
        return g ? (uint32_t)qrx_mos_rd16(m, g + 14) : (uint32_t)-1;
    }
    if (IS("write") || IS("read") || IS("writev") || IS("readv") || IS("lseek") || IS("close") || IS("fsync")) {
        uint32_t i;
        FILE *fp = NULL;
        int fd = (int)R(0), slot = -1;
        for (i = 0; i < QRX_OS4_MAX_FILES; i++)
            if (o->files[i] && qrx_mos_rd16(m, o->files[i] + 14) == (uint16_t)fd) {
                slot = (int)i;
                fp = hostfp(m, o, o->files[i]);
                break;
            }
        if (!fp && (IS("write") || IS("read")) && fd >= 0 && fd < 1024 && o_sock[fd]) {
            uint32_t args[6] = { (uint32_t)fd, R(1), R(2), 0, 0, 0 };
            int found;
            return sock_ret(m, o, qrx_os4_bsd_call(m, IS("write") ? "send" : "recv", args, &found));
        }
        if (!fp) {
            set_errno(m, o, EBADF);
            return (uint32_t)-1;
        }
        if (IS("write") || IS("read")) {
            size_t n;
            if (!qrx_mos_valid(m, R(1), R(2)))
                return (uint32_t)-1;
            n = IS("write") ? fwrite(m->mem + R(1), 1, R(2), fp) : fread(m->mem + R(1), 1, R(2), fp);
            if (IS("write"))
                fflush(fp);
            return (uint32_t)n;
        }
        if (IS("writev") || IS("readv")) {
            /* (fd, iov, count): struct iovec { base, len } */
            uint32_t k, total = 0;
            for (k = 0; k < R(2) && k < 1024u; k++) {
                uint32_t base = qrx_mos_rd32(m, R(1) + 8u * k), len = qrx_mos_rd32(m, R(1) + 8u * k + 4u);
                size_t n;
                if (!len)
                    continue;
                if (!qrx_mos_valid(m, base, len))
                    return (uint32_t)-1;
                n = IS("writev") ? fwrite(m->mem + base, 1, len, fp) : fread(m->mem + base, 1, len, fp);
                total += (uint32_t)n;
                if (n < len)
                    break;
            }
            if (IS("writev"))
                fflush(fp);
            return total;
        }
        if (IS("lseek")) {
            if (fseek(fp, (long)(int32_t)R(1), (int)R(2)) != 0)
                return (uint32_t)-1;
            return (uint32_t)ftell(fp);
        }
        if (IS("fsync")) {
            fflush(fp);
            return 0;
        }
        /* close */
        if (slot >= 3) {
            fclose(fp);
            if (qrx_mos_alloc_size(m, o->files[slot]))
                qrx_mos_dealloc(m, o->files[slot]);
            o->files[slot] = 0;
        }
        return 0;
    }

    /* ---- files */
    if (IS("fopen")) {
        FILE *fp;
        qrx_mos_str(m, R(1), b, sizeof(b));
        host_path(m, R(0), a, sizeof(a));
        fp = fopen(a, b);
        if (!fp) {
            if (qrx_mos_env_on("QRX_OS4_PATHDEBUG"))
                qrx_mos_log(m, "newlib fopen \"%s\" \"%s\": %s", a, b, strerror(errno));
            set_errno(m, o, errno);
            return 0;
        }
        {
            uint32_t g = new_file(m, o, fp, fileno(fp), 0);
            if (!g) {
                qrx_mos_log(m, "newlib fopen \"%s\": no free FILE (%u open)", a, QRX_OS4_MAX_FILES);
                fclose(fp);
                set_errno(m, o, EMFILE);
            }
            return g;
        }
    }
    if (IS("fclose")) {
        int i = file_slot(o, R(0));
        if (i < 0)
            return (uint32_t)-1;
        if (qrx_mos_rd32(m, R(0) + FILE_BUF) && qrx_mos_alloc_size(m, qrx_mos_rd32(m, R(0) + FILE_BUF))) {
            qrx_mos_dealloc(m, qrx_mos_rd32(m, R(0) + FILE_BUF));
            qrx_mos_wr32(m, R(0) + FILE_BUF, 0);
            qrx_mos_wr32(m, R(0) + 4, 0);
        }
        if (i >= 3) {
            fclose((FILE *)o->hostfp[i]);
            if (qrx_mos_alloc_size(m, o->files[i]))
                qrx_mos_dealloc(m, o->files[i]);
            o->files[i] = 0;
        }
        return 0;
    }
    if (IS("fread")) {
        FILE *fp = hostfp(m, o, R(3));
        uint32_t n = R(1) * R(2);
        if (!fp || !qrx_mos_valid(m, R(0), n))
            return 0;
        return R(1) ? (uint32_t)(fread(m->mem + R(0), 1, n, fp) / R(1)) : 0;
    }
    if (IS("fgets")) {
        FILE *fp = hostfp(m, o, R(2));
        uint32_t n = R(1) < sizeof(a) ? R(1) : sizeof(a);
        if (!fp || !n || !fgets(a, (int)n, fp))
            return 0;
        qrx_mos_put(m, R(0), a, (uint32_t)strlen(a) + 1u);
        return R(0);
    }
    if (IS("fgetc") || IS("getc") || IS("__srget_r") || IS("__srget")) {
        uint32_t g = IS("__srget_r") ? R(1) : R(0), buf;
        FILE *fp = hostfp(m, o, g);
        size_t n;
        if (!fp)
            return (uint32_t)-1;
        if (fp == stdin || ftell(fp) < 0)
            return (uint32_t)fgetc(fp);
        /* fill the FILE's buffer: the fast path (qrx_os4.c) reads the next ones itself */
        buf = qrx_mos_rd32(m, g + FILE_BUF);
        if (!buf) {
            buf = qrx_mos_alloc(m, FILE_BUFSIZE, 0);
            if (!buf)
                return (uint32_t)fgetc(fp);
            qrx_mos_wr32(m, g + FILE_BUF, buf);
        }
        n = fread(m->mem + buf, 1, FILE_BUFSIZE, fp);
        if (!n)
            return (uint32_t)-1;
        qrx_mos_wr32(m, g, buf + 1u);
        qrx_mos_wr32(m, g + 4, (uint32_t)n - 1u);
        return m->mem[buf];
    }
    if (IS("getchar"))
        return (uint32_t)getchar();
    if (IS("ungetc")) {
        /* the byte just read, as programs give back (bzlib in Freeciv, before its fread): a step
         * back in the file. AROS' ungetc followed by fread sets the stream's error (Freeciv's
         * data files could not be read in QRX OS One 64) */
        FILE *fp = hostfp(m, o, R(1));
        long at;
        int c;
        if (!fp || (int32_t)R(0) == -1)
            return (uint32_t)-1;
        if (fp != stdin && (at = ftell(fp)) > 0 && fseek(fp, at - 1, SEEK_SET) == 0) {
            if ((c = fgetc(fp)) == (int)(R(0) & 0xFFu) && fseek(fp, at - 1, SEEK_SET) == 0)
                return R(0) & 0xFFu;
            fseek(fp, at, SEEK_SET);
        }
        return (uint32_t)ungetc((int)R(0), fp);
    }
    if (IS("feof")) {
        FILE *fp = hostfp(m, o, R(0));
        return fp ? (uint32_t)feof(fp) : 1u;
    }
    if (IS("ferror")) {
        FILE *fp = hostfp(m, o, R(0));
        return fp ? (uint32_t)ferror(fp) : 1u;
    }
    if (IS("clearerr")) {
        FILE *fp = hostfp(m, o, R(0));
        if (fp)
            clearerr(fp);
        return 0;
    }
    if (IS("fseeko64")) {
        /* (stream r3, 64-bit offset in r5:r6, whence r7) */
        FILE *fp = hostfp(m, o, R(0));
        int64_t off = (int64_t)((uint64_t)R(2) << 32 | R(3));
        return fp ? (uint32_t)fseeko(fp, (off_t)off, (int)R(4)) : (uint32_t)-1;
    }
    if (IS("ftello64")) {
        /* the 64-bit position in r3:r4 */
        FILE *fp = hostfp(m, o, R(0));
        int64_t pos = fp ? (int64_t)ftello(fp) : -1;
        m->ppc.cpu.gpr[4] = (uint32_t)pos;
        return (uint32_t)((uint64_t)pos >> 32);
    }
    if (IS("fseek")) {
        FILE *fp = hostfp(m, o, R(0));
        return fp ? (uint32_t)fseek(fp, (long)(int32_t)R(1), (int)R(2)) : (uint32_t)-1;
    }
    if (IS("ftell")) {
        FILE *fp = hostfp(m, o, R(0));
        return fp ? (uint32_t)ftell(fp) : (uint32_t)-1;
    }
    if (IS("rewind")) {
        FILE *fp = hostfp(m, o, R(0));
        if (fp)
            rewind(fp);
        return 0;
    }
    if (IS("fileno")) {
        return qrx_mos_rd16(m, R(0) + 14);
    }
    if (IS("setvbuf") || IS("setbuf"))
        return 0;
    if (IS("remove") || IS("unlink")) {
        host_path(m, R(0), a, sizeof(a));
        return (uint32_t)remove(a);
    }
    if (IS("rename")) {
        host_path(m, R(0), a, sizeof(a));
        host_path(m, R(1), b, sizeof(b));
        return (uint32_t)rename(a, b);
    }
    if (IS("chdir")) {
        /* dos Lock + CurrentDir: the program's relative names follow it */
        uint32_t d[8] = { 0 }, l;
        d[1] = R(0);
        d[2] = (uint32_t)-2;                        /* SHARED_LOCK */
        l = qrx_os4_mos_call(m, "dos.library", -84, d, NULL);
        if (!l)
            return (uint32_t)-1;
        memset(d, 0, sizeof d);
        d[1] = l;
        qrx_os4_mos_call(m, "dos.library", -126, d, NULL);
        return 0;
    }
    if (IS("getcwd")) {
        /* (buf, size): NameFromLock of the current directory */
        uint32_t d[8] = { 0 }, l, buf = R(0), size = R(1) ? R(1) : 1024u;
        l = qrx_os4_mos_call(m, "dos.library", -126, d, NULL);   /* CurrentDir(0) gives it */
        d[1] = l;
        qrx_os4_mos_call(m, "dos.library", -126, d, NULL);       /* and back */
        if (!buf && !(buf = qrx_mos_alloc(m, size, MEMF_CLEAR)))
            return 0;
        memset(d, 0, sizeof d);
        d[1] = l;
        d[2] = buf;
        d[3] = size;
        if (!l || !qrx_os4_mos_call(m, "dos.library", -402, d, NULL)) {
            const char *pd = "PROGDIR:";
            if (size <= strlen(pd))
                return 0;
            qrx_mos_put(m, buf, pd, (uint32_t)strlen(pd) + 1u);
        }
        return buf;
    }
    if (IS("access")) {
        host_path(m, R(0), a, sizeof(a));
        return (uint32_t)access(a, (int)R(1));
    }

    /* ---- sorting: the comparator is guest code */
    if (IS("qsort")) {
        uint32_t base = R(0), n = R(1), size = R(2), fn = R(3), i, j;
        uint8_t *tmp = (uint8_t *)malloc(size ? size : 1u);
        (void)cmp_ctx_fn; (void)cmp_m; (void)cmp_size;
        for (i = 1; i < n && !m->exited; i++) {   /* insertion sort: stable, and few comparisons for small n */
            memcpy(tmp, m->mem + base + i * size, size);
            j = i;
            while (j > 0) {
                uint32_t args[2], tmpg = qrx_mos_alloc(m, size, 0);
                int32_t c;
                qrx_mos_put(m, tmpg, tmp, size);
                args[0] = base + (j - 1u) * size;
                args[1] = tmpg;
                c = (int32_t)qrx_mos_call_ppc(m, fn, args, 2);
                qrx_mos_dealloc(m, tmpg);
                if (c <= 0)
                    break;
                memmove(m->mem + base + j * size, m->mem + base + (j - 1u) * size, size);
                j--;
            }
            memcpy(m->mem + base + j * size, tmp, size);
        }
        free(tmp);
        return 0;
    }

    if (IS("strxfrm")) {
        /* (dst, src, n) in the C locale: a copy of at most n bytes; the length of src (Wesnoth sorts with it) */
        uint32_t len = qrx_mos_strlen(m, R(1));
        if (R(2) && R(0) && qrx_mos_valid(m, R(0), R(2))) {
            uint32_t c = len < R(2) ? len + 1u : R(2);
            memmove(m->mem + R(0), m->mem + R(1), c);
        }
        return len;
    }
    if (IS("ldexp") || IS("ldexpf") || IS("scalbn") || IS("scalbnf")) {
        /* (x in f1, int exp in r3): x * 2^exp (Freeciv's SDL3 client while it loads) */
        double x = ldexp(fpr_arg(m, 0), (int)R(0));
        set_fret(m, (IS("ldexpf") || IS("scalbnf")) ? (double)(float)x : x);
        return 0;
    }
    if (IS("frexp") || IS("frexpf")) {
        /* (x in f1, int *exp in r3): the mantissa in f1 (V-MPlayer's libavcodec builds tables with it) */
        int e = 0;
        double x = frexp(fpr_arg(m, 0), &e);
        if (R(0) && qrx_mos_valid(m, R(0), 4))
            qrx_mos_wr32(m, R(0), (uint32_t)e);
        set_fret(m, IS("frexpf") ? (double)(float)x : x);
        return 0;
    }
    if (IS("strsep")) {
        /* (char **stringp, delim): the token, *stringp after its delimiter or NULL */
        uint32_t sp = R(0), str, p;
        char delim[256];
        if (!sp || !qrx_mos_valid(m, sp, 4) || !(str = qrx_mos_rd32(m, sp)))
            return 0;
        qrx_mos_str(m, R(1), delim, sizeof(delim));
        for (p = str; qrx_mos_valid(m, p, 1); p++) {
            uint8_t c = qrx_mos_rd8(m, p);
            if (c && strchr(delim, c)) {
                qrx_mos_wr8(m, p, 0);
                qrx_mos_wr32(m, sp, p + 1u);
                return str;
            }
            if (!c)
                break;
        }
        qrx_mos_wr32(m, sp, 0);
        return str;
    }
    if (IS("bsearch")) {
        /* (key, base, n, size, compar): binary search with the program's comparison (key first) */
        uint32_t key = R(0), base = R(1), n = R(2), size = R(3), fn = R(4), lo = 0, hi = n;
        while (lo < hi && !m->exited) {
            uint32_t mid = lo + (hi - lo) / 2u, args[2];
            int32_t c;
            args[0] = key;
            args[1] = base + mid * size;
            c = (int32_t)qrx_mos_call_ppc(m, fn, args, 2);
            if (c == 0)
                return base + mid * size;
            if (c < 0)
                hi = mid;
            else
                lo = mid + 1u;
        }
        return 0;
    }
    if (IS("llrint") || IS("llrintf") || IS("llround") || IS("llroundf") || IS("lrint") || IS("lrintf") ||
        IS("lround") || IS("lroundf")) {
        /* to an integer: long long in r3:r4, long (32 bits) in r3 */
        double x = fpr_arg(m, 0);
        int round_half_away = IS("llround") || IS("llroundf") || IS("lround") || IS("lroundf");
        long long v = round_half_away ? llround(x) : llrint(x);
        if (name[1] == 'l') {
            m->ppc.cpu.gpr[4] = (uint32_t)v;
            return (uint32_t)((unsigned long long)v >> 32);
        }
        return (uint32_t)(int32_t)(v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v);
    }

    /* ---- the other math functions, double and float (a float is a double in an FPR too) */
    {
        static const char *const one[] = { "asin", "acos", "sinh", "cosh", "tanh", "exp2", "log2", "cbrt",
                                           "round", "trunc", "rint", "nearbyint", "expm1", "log1p", "asinh",
                                           "acosh", "atanh", "sqrt", "sin", "cos", "tan", "atan", "exp", "log",
                                           "log10", "floor", "ceil", "fabs", 0 };
        static const char *const two[] = { "hypot", "fmin", "fmax", "copysign", "pow", "atan2", "fmod",
                                           "remainder", "fdim", 0 };
        char base[32];
        size_t nl = strlen(name);
        int is_float = nl > 1 && nl < sizeof(base) && name[nl - 1] == 'f' && strcmp(name, "modf") &&
                       strcmp(name, "erf") && strcmp(name, "fdim");
        int k, found = 0, two_args = 0;
        snprintf(base, sizeof(base), "%.*s", (int)(is_float ? nl - 1 : nl), name);
        for (k = 0; one[k]; k++)
            if (!strcmp(base, one[k]))
                found = 1;
        for (k = 0; two[k]; k++)
            if (!strcmp(base, two[k]))
                found = two_args = 1;
        if (found && (is_float || (strcmp(base, "sqrt") && strcmp(base, "sin") && strcmp(base, "cos") &&
                                   strcmp(base, "tan") && strcmp(base, "atan") && strcmp(base, "exp") &&
                                   strcmp(base, "log") && strcmp(base, "log10") && strcmp(base, "floor") &&
                                   strcmp(base, "ceil") && strcmp(base, "fabs") && strcmp(base, "pow") &&
                                   strcmp(base, "atan2") && strcmp(base, "fmod")))) {
            double x = fpr_arg(m, 0), y = fpr_arg(m, 1), r;
            if (!strcmp(base, "asin")) r = asin(x); else if (!strcmp(base, "acos")) r = acos(x);
            else if (!strcmp(base, "sinh")) r = sinh(x); else if (!strcmp(base, "cosh")) r = cosh(x);
            else if (!strcmp(base, "tanh")) r = tanh(x); else if (!strcmp(base, "exp2")) r = exp2(x);
            else if (!strcmp(base, "log2")) r = log2(x); else if (!strcmp(base, "cbrt")) r = cbrt(x);
            else if (!strcmp(base, "round")) r = round(x); else if (!strcmp(base, "trunc")) r = trunc(x);
            else if (!strcmp(base, "rint") || !strcmp(base, "nearbyint")) r = nearbyint(x);
            else if (!strcmp(base, "expm1")) r = expm1(x); else if (!strcmp(base, "log1p")) r = log1p(x);
            else if (!strcmp(base, "asinh")) r = asinh(x); else if (!strcmp(base, "acosh")) r = acosh(x);
            else if (!strcmp(base, "atanh")) r = atanh(x); else if (!strcmp(base, "sqrt")) r = sqrt(x);
            else if (!strcmp(base, "sin")) r = sin(x); else if (!strcmp(base, "cos")) r = cos(x);
            else if (!strcmp(base, "tan")) r = tan(x); else if (!strcmp(base, "atan")) r = atan(x);
            else if (!strcmp(base, "exp")) r = exp(x); else if (!strcmp(base, "log")) r = log(x);
            else if (!strcmp(base, "log10")) r = log10(x); else if (!strcmp(base, "floor")) r = floor(x);
            else if (!strcmp(base, "ceil")) r = ceil(x); else if (!strcmp(base, "fabs")) r = fabs(x);
            else if (!strcmp(base, "hypot")) r = hypot(x, y); else if (!strcmp(base, "fmin")) r = fmin(x, y);
            else if (!strcmp(base, "fmax")) r = fmax(x, y); else if (!strcmp(base, "copysign")) r = copysign(x, y);
            else if (!strcmp(base, "pow")) r = pow(x, y); else if (!strcmp(base, "atan2")) r = atan2(x, y);
            else if (!strcmp(base, "fmod")) r = fmod(x, y); else if (!strcmp(base, "remainder")) r = remainder(x, y);
            else r = fdim(x, y);
            (void)two_args;
            set_fret(m, is_float ? (double)(float)r : r);
            return 0;
        }
    }
    /* ---- directories: newlib's DIR { numentries, allocatedentries, currententry, entries } with
     * every struct dirent (264 bytes: d_ino, d_reclen, d_type, d_namlen, d_name[256]) read at once */
    if (IS("opendir")) {
        DIR *d;
        struct dirent *e;
        uint32_t dir, ents = 0, n = 0, cap = 0;
        host_path(m, R(0), a, sizeof(a));
        if (!(d = opendir(a))) {
            set_errno(m, o, errno);
            return 0;
        }
        dir = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        while (dir && (e = readdir(d)) != NULL) {
            uint32_t g;
            size_t l = strlen(e->d_name);
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || l > 255)
                continue;
            if (n == cap) {
                uint32_t bigger = qrx_mos_alloc(m, (cap ? cap * 2u : 16u) * 264u, MEMF_CLEAR);
                if (!bigger)
                    break;
                if (ents) {
                    memcpy(m->mem + bigger, m->mem + ents, n * 264u);
                    qrx_mos_dealloc(m, ents);
                }
                ents = bigger;
                cap = cap ? cap * 2u : 16u;
            }
            g = ents + n * 264u;
            qrx_mos_wr32(m, g, (uint32_t)e->d_ino);
            qrx_mos_wr16(m, g + 4, 264);
            qrx_mos_wr8(m, g + 6, e->d_type == DT_DIR ? 4 : e->d_type == DT_REG ? 8 : 0);
            qrx_mos_wr8(m, g + 7, (uint8_t)l);
            qrx_mos_put(m, g + 8, e->d_name, (uint32_t)l + 1u);
            n++;
        }
        closedir(d);
        if (!dir)
            return 0;
        qrx_mos_wr32(m, dir, n);
        qrx_mos_wr32(m, dir + 4, cap);
        qrx_mos_wr32(m, dir + 12, ents);
        return dir;
    }
    if (IS("readdir")) {
        uint32_t dir = R(0), cur;
        if (!dir)
            return 0;
        cur = qrx_mos_rd32(m, dir + 8);
        if (cur >= qrx_mos_rd32(m, dir))
            return 0;
        qrx_mos_wr32(m, dir + 8, cur + 1u);
        return qrx_mos_rd32(m, dir + 12) + cur * 264u;
    }
    if (IS("rewinddir")) {
        if (R(0))
            qrx_mos_wr32(m, R(0) + 8, 0);
        return 0;
    }
    if (IS("telldir"))
        return R(0) ? qrx_mos_rd32(m, R(0) + 8) : (uint32_t)-1;
    if (IS("seekdir")) {
        if (R(0))
            qrx_mos_wr32(m, R(0) + 8, R(1));
        return 0;
    }
    if (IS("closedir")) {
        if (R(0)) {
            if (qrx_mos_rd32(m, R(0) + 12))
                qrx_mos_dealloc(m, qrx_mos_rd32(m, R(0) + 12));
            qrx_mos_dealloc(m, R(0));
        }
        return 0;
    }
    if (IS("__assert") || IS("__assert_func")) {
        /* (file, line, expression) or (file, line, function, expression) */
        char f[256], e[512];
        qrx_mos_str(m, R(0), f, sizeof(f));
        qrx_mos_str(m, IS("__assert") ? R(2) : R(3), e, sizeof(e));
        fprintf(stderr, "QRXOS4: assertion \"%s\" failed: file \"%s\", line %u\n", e, f, R(1));
        qrx_mos_stop(m, "assertion failed");
        return 0;
    }
    if (IS("sscanf") || IS("vsscanf")) {
        /* each conversion by the host's sscanf (with %n), the results into the guest's pointers */
        char in[2048], fmt[512], piece[64];
        const char *f = fmt, *ip = in;
        int got = 0;
        va_t v;
        qrx_mos_str(m, R(0), in, sizeof(in));
        qrx_mos_str(m, R(1), fmt, sizeof(fmt));
        if (IS("sscanf"))
            va_direct(m, &v, 2);
        else
            va_from_list(m, &v, R(2));
        while (*f) {
            if (*f == '%' && f[1] == '%') {
                while (*ip == ' ' || *ip == '\t' || *ip == '\n') ip++;
                if (*ip != '%') break;
                ip++;
                f += 2;
                continue;
            }
            if (*f != '%') {
                if (*f == ' ' || *f == '\t' || *f == '\n') {
                    while (*ip == ' ' || *ip == '\t' || *ip == '\n') ip++;
                } else if (*ip == *f) {
                    ip++;
                } else
                    break;
                f++;
                continue;
            }
            {
                const char *start = f++;
                int skip = 0, n = -1, longs = 0, k;
                char conv;
                if (*f == '*') { skip = 1; f++; }
                while (*f >= '0' && *f <= '9') f++;
                while (*f == 'l' || *f == 'h' || *f == 'L' || *f == 'z' || *f == 'j') { if (*f == 'l') longs++; f++; }
                conv = *f;
                if (conv == '[') {
                    f++;
                    if (*f == '^') f++;
                    if (*f == ']') f++;
                    while (*f && *f != ']') f++;
                }
                if (!*f) break;
                f++;
                k = (int)(f - start);
                if (k > 40) break;
                snprintf(piece, sizeof(piece), "%.*s%%n", k, start);
                if (conv == 'n') {
                    if (!skip) qrx_mos_wr32(m, va_int(m, &v), (uint32_t)(ip - in));
                    continue;
                }
                if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
                    long long val = 0;
                    char p2[64];
                    {
                        const char *w = start + 1;
                        int wl = 0;
                        while (w[wl] >= '0' && w[wl] <= '9') wl++;
                        snprintf(p2, sizeof(p2), "%%%.*sll%c%%n", wl, w, conv);
                    }
                    if (skip) snprintf(p2, sizeof(p2), "%%*%c%%n", conv);
                    if ((skip ? sscanf(ip, p2, &n) : sscanf(ip, p2, &val, &n)) < (skip ? 0 : 1) || n < 0) break;
                    if (!skip) {
                        uint32_t dst = va_int(m, &v);
                        if (longs >= 2) { qrx_mos_wr32(m, dst, (uint32_t)((unsigned long long)val >> 32)); qrx_mos_wr32(m, dst + 4, (uint32_t)val); }
                        else if (strstr(start, "hh") && strstr(start, "hh") < f) qrx_mos_wr8(m, dst, (uint8_t)val);
                        else if (strchr(start, 'h') && strchr(start, 'h') < f) qrx_mos_wr16(m, dst, (uint16_t)val);
                        else qrx_mos_wr32(m, dst, (uint32_t)val);
                        got++;
                    }
                } else if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a') {
                    double d = 0;
                    if (skip) { if (sscanf(ip, "%*lf%n", &n) < 0 || n < 0) break; }
                    else {
                        uint32_t dst;
                        if (sscanf(ip, "%lf%n", &d, &n) < 1 || n < 0) break;
                        dst = va_int(m, &v);
                        if (longs) { uint64_t b; memcpy(&b, &d, 8); qrx_mos_wr32(m, dst, (uint32_t)(b >> 32)); qrx_mos_wr32(m, dst + 4, (uint32_t)b); }
                        else { float fl = (float)d; uint32_t b; memcpy(&b, &fl, 4); qrx_mos_wr32(m, dst, b); }
                        got++;
                    }
                } else if (conv == 's' || conv == 'c' || conv == '[') {
                    char out[2048];
                    if (skip) {
                        if (sscanf(ip, piece, &n) < 0 || n < 0) break;
                    } else {
                        char p2[80];
                        uint32_t dst;
                        snprintf(p2, sizeof(p2), "%.*s%%n", k, start);
                        memset(out, 0, sizeof(out));
                        if (sscanf(ip, p2, out, &n) < 1 || n < 0) break;
                        dst = va_int(m, &v);
                        qrx_mos_put(m, dst, out, conv == 'c' ? (uint32_t)(n > 0 ? n : 1) : (uint32_t)strlen(out) + 1u);
                        got++;
                    }
                } else
                    break;
                ip += n;
            }
        }
        return (uint32_t)(got ? got : (*in ? 0 : (uint32_t)-1));
    }
    {
        /* <ctype.h> as functions (the C locale) */
        static const char *const cls[] = { "isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph",
                                           "islower", "isprint", "ispunct", "isspace", "isupper", "isxdigit",
                                           "isascii", 0 };
        int k;
        for (k = 0; cls[k]; k++)
            if (IS(cls[k])) {
                int c = (int)R(0), r = 0;
                if (c >= 0 && c < 256) {
                    switch (k) {
                    case 0: r = isalnum(c); break;  case 1: r = isalpha(c); break;
                    case 2: r = c == ' ' || c == '\t'; break;
                    case 3: r = iscntrl(c); break;  case 4: r = isdigit(c); break;
                    case 5: r = isgraph(c); break;  case 6: r = islower(c); break;
                    case 7: r = isprint(c); break;  case 8: r = ispunct(c); break;
                    case 9: r = isspace(c); break;  case 10: r = isupper(c); break;
                    case 11: r = isxdigit(c); break; case 12: r = c < 128; break;
                    }
                }
                return r != 0;
            }
        /* the wide ones (PuTTY prints a server's banner through iswprint): ASCII as above, the
         * characters above Latin-1's controls are printable, the letters among them alphabetic */
        for (k = 0; cls[k] && k < 12; k++) {
            char wn[16];
            snprintf(wn, sizeof(wn), "isw%s", cls[k] + 2);
            if (IS(wn)) {
                uint32_t c = R(0);
                int r = 0;
                if (c < 128) {
                    switch (k) {
                    case 0: r = isalnum((int)c); break;  case 1: r = isalpha((int)c); break;
                    case 2: r = c == ' ' || c == '\t'; break;
                    case 3: r = iscntrl((int)c); break;  case 4: r = isdigit((int)c); break;
                    case 5: r = isgraph((int)c); break;  case 6: r = islower((int)c); break;
                    case 7: r = isprint((int)c); break;  case 8: r = ispunct((int)c); break;
                    case 9: r = isspace((int)c); break;  case 10: r = isupper((int)c); break;
                    case 11: r = isxdigit((int)c); break;
                    }
                } else if (c >= 0xA0u && c <= 0x10FFFFu && !(c >= 0xD800u && c <= 0xDFFFu)) {
                    int alpha = c >= 0xC0u && c != 0xD7u && c != 0xF7u;
                    r = k == 7 || (k == 5 && c != 0xA0u) || ((k == 0 || k == 1) && alpha) ||
                        (k == 8 && !alpha && c != 0xA0u) || (k == 9 && c == 0x3000u);
                }
                return r != 0;
            }
        }
        if (IS("towupper") || IS("towlower")) {
            uint32_t c = R(0);
            if (c < 128)
                return (uint32_t)(IS("towupper") ? toupper((int)c) : tolower((int)c));
            if (c >= 0xC0u && c <= 0xFEu && c != 0xD7u && c != 0xF7u) {
                if (IS("towupper") && c >= 0xE0u) return c - 0x20u;
                if (IS("towlower") && c <= 0xDEu) return c + 0x20u;
            }
            return c;
        }
        if (IS("toupper") || IS("tolower") || IS("toascii")) {
            int c = (int)R(0);
            if (c < 0 || c > 255) return (uint32_t)c;
            return (uint32_t)(IS("toupper") ? toupper(c) : IS("tolower") ? tolower(c) : (c & 0x7F));
        }
    }
    /* wide characters: wchar_t is 4 bytes; the C locale maps bytes 0..255 to the same code points
     * (7-Zip keeps its names as wchar_t) */
    if (IS("wmemcpy") || IS("wmemmove")) {
        if (R(2))
            memmove(m->mem + R(0), m->mem + R(1), (size_t)R(2) * 4u);
        return R(0);
    }
    if (IS("wmemset")) {
        uint32_t i;
        for (i = 0; i < R(2); i++)
            qrx_mos_wr32(m, R(0) + 4u * i, R(1));
        return R(0);
    }
    if (IS("wmemcmp") || IS("wcsncmp") || IS("wcscmp") || IS("wcscoll")) {
        int stop0 = !IS("wmemcmp");
        uint32_t n = (IS("wcscmp") || IS("wcscoll")) ? 0xFFFFFFFFu : R(2), i;
        for (i = 0; i < n; i++) {
            int32_t x = (int32_t)qrx_mos_rd32(m, R(0) + 4u * i), y = (int32_t)qrx_mos_rd32(m, R(1) + 4u * i);
            if (x != y)
                return x < y ? 0xFFFFFFFFu : 1u;
            if (stop0 && !x)
                break;
        }
        return 0;
    }
    if (IS("wmemchr")) {
        uint32_t i;
        for (i = 0; i < R(2); i++)
            if (qrx_mos_rd32(m, R(0) + 4u * i) == R(1))
                return R(0) + 4u * i;
        return 0;
    }
    if (IS("wcslen") || IS("wcsnlen")) {
        uint32_t i, n = IS("wcsnlen") ? R(1) : 0xFFFFFFFFu;
        for (i = 0; i < n && qrx_mos_rd32(m, R(0) + 4u * i); i++)
            ;
        return i;
    }
    if (IS("wcscpy") || IS("wcsncpy") || IS("wcscat") || IS("wcsncat")) {
        int cat = IS("wcscat") || IS("wcsncat"), lim = IS("wcsncpy") || IS("wcsncat");
        uint32_t d = R(0), i, c;
        if (cat)
            while (qrx_mos_rd32(m, d))
                d += 4u;
        for (i = 0; !lim || i < R(2); i++) {
            c = qrx_mos_rd32(m, R(1) + 4u * i);
            if (!c)
                break;
            qrx_mos_wr32(m, d + 4u * i, c);
        }
        if (IS("wcsncpy"))
            for (; i < R(2); i++)
                qrx_mos_wr32(m, d + 4u * i, 0);
        else
            qrx_mos_wr32(m, d + 4u * i, 0);
        return R(0);
    }
    if (IS("wcschr") || IS("wcsrchr")) {
        uint32_t p = R(0), last = 0, c;
        for (;; p += 4u) {
            c = qrx_mos_rd32(m, p);
            if (c == R(1)) {
                if (IS("wcschr"))
                    return p;
                last = p;
            }
            if (!c)
                return last;
        }
    }
    if (IS("wcsdup")) {
        uint32_t n = 0, g;
        while (qrx_mos_rd32(m, R(0) + 4u * n))
            n++;
        g = qrx_mos_alloc(m, 4u * (n + 1u), 0);
        if (g)
            memmove(m->mem + g, m->mem + R(0), 4u * (n + 1u));
        return g;
    }
    if (IS("wcstombs") || IS("wcsrtombs")) {
        /* (dst, src, n) / (dst, &src, n, state): code points above 255 become '?' */
        uint32_t src = IS("wcsrtombs") ? qrx_mos_rd32(m, R(1)) : R(1), i, c;
        for (i = 0;; i++) {
            c = qrx_mos_rd32(m, src + 4u * i);
            if (R(0) && i >= R(2))
                return i;
            if (R(0))
                qrx_mos_wr8(m, R(0) + i, (uint8_t)(c < 256u ? c : '?'));
            if (!c) {
                if (IS("wcsrtombs") && R(0))
                    qrx_mos_wr32(m, R(1), 0);
                return i;
            }
        }
    }
    if (IS("mbstowcs") || IS("mbsrtowcs")) {
        uint32_t src = IS("mbsrtowcs") ? qrx_mos_rd32(m, R(1)) : R(1), i, c;
        for (i = 0;; i++) {
            c = qrx_mos_rd8(m, src + i);
            if (R(0) && i >= R(2))
                return i;
            if (R(0))
                qrx_mos_wr32(m, R(0) + 4u * i, c);
            if (!c) {
                if (IS("mbsrtowcs") && R(0))
                    qrx_mos_wr32(m, R(1), 0);
                return i;
            }
        }
    }
    if (IS("mbtowc") || IS("mbrtowc")) {
        /* (pwc, s, n[, state]): one byte */
        uint32_t c;
        if (!R(1))
            return 0;
        if (!R(2))
            return 0xFFFFFFFEu;
        c = qrx_mos_rd8(m, R(1));
        if (R(0))
            qrx_mos_wr32(m, R(0), c);
        return c ? 1u : 0u;
    }
    if (IS("wctomb") || IS("wcrtomb")) {
        if (!R(0))
            return 0;
        qrx_mos_wr8(m, R(0), (uint8_t)(R(1) < 256u ? R(1) : '?'));
        return 1;
    }
    if (IS("mblen") || IS("mbrlen"))
        return !R(0) ? 0 : qrx_mos_rd8(m, R(0)) ? 1u : 0u;
    if (IS("mbsinit"))
        return 1;
    if (IS("wcwidth"))
        return R(0) ? 1u : 0u;
    if (IS("isatty"))                       /* the console streams are no terminal here */
        return 0;
    if (IS("sysconf")) {
        /* newlib's _SC_OPEN_MAX (4), _SC_PAGESIZE (8), _SC_NPROCESSORS_CONF/ONLN (9/10) */
        uint32_t k = R(0);
        return k == 4 ? 64u : k == 8 ? 4096u : (k == 9 || k == 10) ? 1u : 0xFFFFFFFFu;
    }
    if (IS("wctob"))                        /* the C locale: one byte for 0..255 */
        return R(0) < 256u ? R(0) : (uint32_t)-1;
    if (IS("btowc"))
        return (int32_t)R(0) >= 0 && R(0) < 256u ? R(0) : 0xFFFFFFFFu;
    if (IS("wctype")) {
        static const char *const cls[] = { "alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower", "print",
                                           "punct", "space", "upper", "xdigit", 0 };
        int k;
        qrx_mos_str(m, R(0), a, sizeof(a));
        for (k = 0; cls[k]; k++)
            if (!strcmp(a, cls[k]))
                return (uint32_t)k + 1u;
        return 0;
    }
    if (IS("iswctype")) {
        /* ctype for 0..255; above, letters (alnum, alpha, graph, print) */
        uint32_t c = R(0);
        int r = 0, big = c > 255u, b = (int)(c & 0xFFu);
        switch (R(1)) {
        case 1: r = big || isalnum(b); break;   case 2: r = big || isalpha(b); break;
        case 3: r = !big && (b == ' ' || b == '\t'); break;
        case 4: r = !big && iscntrl(b); break;  case 5: r = !big && isdigit(b); break;
        case 6: r = big || isgraph(b); break;   case 7: r = !big && islower(b); break;
        case 8: r = big || isprint(b); break;   case 9: r = !big && ispunct(b); break;
        case 10: r = !big && isspace(b); break; case 11: r = !big && isupper(b); break;
        case 12: r = !big && isxdigit(b); break;
        }
        return r != 0;
    }
    if (IS("mkdir")) {
        host_path(m, R(0), a, sizeof(a));
        return (uint32_t)mkdir(a, (mode_t)R(1));
    }
    if (IS("freopen")) {
        /* (path, mode, stream): the stream's FILE goes on with the new file */
        int i = file_slot(o, R(2));
        FILE *fp;
        if (i < 0)
            return 0;
        qrx_mos_str(m, R(1), b, sizeof(b));
        if (!R(0))
            return R(2);
        host_path(m, R(0), a, sizeof(a));
        fp = fopen(a, b);
        if (!fp) {
            set_errno(m, o, errno);
            return 0;
        }
        hostfp(m, o, R(2));
        if (i >= 3)
            fclose((FILE *)o->hostfp[i]);
        o->hostfp[i] = fp;
        qrx_mos_wr16(m, R(2) + 14, (uint16_t)fileno(fp));
        return R(2);
    }

    /* ---- math with double arguments in f1, f2 */
    if (IS("sqrt") || IS("sin") || IS("cos") || IS("tan") || IS("atan") || IS("exp") || IS("log") ||
        IS("log10") || IS("floor") || IS("ceil") || IS("fabs") || IS("pow") || IS("atan2") || IS("fmod")) {
        double x = fpr_arg(m, 0), y = fpr_arg(m, 1), r;
        if (IS("sqrt")) r = sqrt(x); else if (IS("sin")) r = sin(x); else if (IS("cos")) r = cos(x);
        else if (IS("tan")) r = tan(x); else if (IS("atan")) r = atan(x); else if (IS("exp")) r = exp(x);
        else if (IS("log")) r = log(x); else if (IS("log10")) r = log10(x); else if (IS("floor")) r = floor(x);
        else if (IS("ceil")) r = ceil(x); else if (IS("fabs")) r = fabs(x); else if (IS("pow")) r = pow(x, y);
        else if (IS("atan2")) r = atan2(x, y); else r = fmod(x, y);
        set_fret(m, r);
        return 0;
    }
#undef IS
    *handled = 0;
    return 0;
}

/* main returned (r3): atexit functions, .dtors, then back to the caller of the start. */
uint32_t qrx_os4_newlib_after_main(qrx_mos_t *m, qrx_os4_t *o)
{
    uint32_t rc = m->ppc.cpu.gpr[3], k, dtors = o->start_dtors;
    if (!m->exited) {
        while (o->natexit)
            qrx_mos_call_ppc(m, o->atexit_fn[--o->natexit], NULL, 0);
        for (k = 1; dtors && k < 4096 && qrx_mos_rd32(m, dtors + 4u * k) && !m->exited; k++)
            qrx_mos_call_ppc(m, qrx_mos_rd32(m, dtors + 4u * k), NULL, 0);
        fflush(stdout);
    }
    m->ppc.cpu.lr = o->start_lr;
    return rc;
}

/* utility.library's SNPrintf/VSNPrintf/ASPrintf: printf conversions with the arguments in one
 * linear array (AmigaOS 4's linearvarargs); size 0 with buf 0 just counts. The length. */
uint32_t qrx_os4_format_linear(qrx_mos_t *m, uint32_t buf, uint32_t size, uint32_t fmt, uint32_t args)
{
    sink_t s;
    va_t v;
    memset(&s, 0, sizeof(s));
    memset(&v, 0, sizeof(v));
    s.m = m;
    s.buf = buf;
    s.size = size;
    v.gpr = 8;
    v.fpr = 8;
    v.ovf = args;
    do_format(m, &s, fmt, &v);
    if (buf && size)
        qrx_mos_wr8(m, buf + (s.len < size ? s.len : size - 1u), 0);
    return s.count;
}
