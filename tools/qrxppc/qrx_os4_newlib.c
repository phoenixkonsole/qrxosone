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
static void host_path(qrx_mos_t *m, uint32_t gp, char *out, size_t n)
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
    snprintf(out, n, "%s/%.*s/%s", m->root[0] ? m->root : ".", (int)(colon - p), p, colon + 1);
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
            m->ppc.cpu.gpr[4] = argv;
            m->ppc.cpu.lr = qrx_os4_jump_stub(m, o->after_main, mainfn);
        }
        return argc;
    }
}

uint32_t qrx_os4_newlib_call(qrx_mos_t *m, qrx_os4_t *o, uint32_t offset, const char *name,
                             int *handled)
{
    sink_t s;
    va_t v;
    char a[1024], b[1024];
    (void)offset;
    *handled = 1;
    memset(&s, 0, sizeof(s));
    s.m = m;
    if (m->trace)
        qrx_mos_log(m, "newlib %s(%08x, %08x, %08x)", name, R(0), R(1), R(2));

#define IS(x) (!strcmp(name, x))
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
    if (IS("stat") || IS("lstat")) {
        /* newlib's struct stat on PowerPC: st_mode at 4, st_size at 16, st_mtime at 28 */
        struct stat st;
        uint32_t sb = R(1);
        host_path(m, R(0), a, sizeof(a));
        if (stat(a, &st) != 0 || !sb) {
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
    if (IS("strcmp"))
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
        x = IS("strtol") ? strtol(a, &end, (int)R(2)) : (long long)strtoul(a, &end, (int)R(2));
        if (R(1))
            qrx_mos_wr32(m, R(1), R(0) + (uint32_t)(end - a));
        return (uint32_t)x;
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

    /* ---- files */
    if (IS("fopen")) {
        FILE *fp;
        qrx_mos_str(m, R(1), b, sizeof(b));
        host_path(m, R(0), a, sizeof(a));
        fp = fopen(a, b);
        if (!fp) {
            set_errno(m, o, errno);
            return 0;
        }
        return new_file(m, o, fp, fileno(fp), 0);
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
        FILE *fp = hostfp(m, o, R(1));
        return fp ? (uint32_t)ungetc((int)R(0), fp) : (uint32_t)-1;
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
