/* QRXMorphOS: ixemul.library (MorphOS' native PPC ixemul, v50+) as HLE.
 *
 * A MorphOS ixemul program does not call through library vectors: its crt0 opens ixemul.library
 * and takes the function table from base+36 (ixemulbase->basearray); every libc stub then loads
 * entry (n - 1) of that table and jumps there, n being the function's number in ixemul's
 * include/sys/syscall.def (gen_glue: offset = (vec - 1) * 4).  The functions use the PPC SysV ABI.
 *
 * Startup (libsrc/crt0.c, NATIVE_MORPHOS): __init_stk_limit(&__stk_limit, argbytes), then
 * __stkext_startup with the arguments of ix_startup(aline, alen, expand, wb_window, start_stdio,
 * &errno) and r10 = the ix_startup stub; ix_startup makes argc/argv/environ and calls
 * start_stdio(argc, argv, env), which asks ix_get_vars() for _ctype_, SysBase, DOSBase, __sF ...
 * and calls main.
 *
 * What is here is the part of the C library that terminal programs use (neatvi): memory, strings,
 * printf, files as host descriptors, the console in raw mode (termios on a Unix host; SetMode,
 * WaitForChar and Read of the process' console on AROS), poll on the console.  No processes
 * (fork/exec/pipe fail with ENOSYS), no sockets, signals are only recorded.
 *
 * Numbers missing from the public syscall.def (the MorphOS library has more): 595 ix_get_long-like
 * (crt0's __errno: ix_get_long(3, 0) + 3244 is errno), 688 stpcpy (its result goes straight to
 * memcpy), 754 poll (called as poll(&pfd, 1, -1)). */

#include "qrx_mos.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <math.h>
#include <strings.h>
#include <sys/time.h>
#include <utime.h>
#ifdef __AROS__
#include <proto/dos.h>
#else
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#endif

#define RD8(a) qrx_mos_rd8(m, (a))
#define RD16(a) qrx_mos_rd16(m, (a))
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR32(a, v) qrx_mos_wr32(m, (a), (uint32_t)(v))
#define R(n) (m->ppc.cpu.gpr[(n)])
#define P(a) ((char *)m->mem + (a))

#define IX_FUNCS 800u            /* size of the function table */
#define IX_TABLE 64u             /* the table lies after the base, at base + 64 */
#define IX_UBLOCK 22016u         /* the block ix_get_long(3, 0) returns (errno at 3244) */
#define IX_ERRNO_U 3244u
#define MAX_ATEXIT 32
#define MAX_FD 64

/* BSD numbers the program sees */
#define B_EPERM 1
#define B_ENOENT 2
#define B_EINTR 4
#define B_EIO 5
#define B_EBADF 9
#define B_ENOMEM 12
#define B_EACCES 13
#define B_EEXIST 17
#define B_ENOTDIR 20
#define B_EISDIR 21
#define B_EINVAL 22
#define B_ENOTTY 25
#define B_ENOSPC 28
#define B_EAGAIN 35
#define B_ENOSYS 78

static struct {
    qrx_mos_t *m;
    uint32_t ublock, errnop, ctype, sf, files[3], environ;
    uint32_t atexit[MAX_ATEXIT];
    int natexit, raw;
    int fd[MAX_FD];               /* guest descriptor -> host descriptor (-1 free) */
    uint8_t termios[44];          /* the program's struct termios */
    FILE *fp[MAX_FD];             /* guest descriptor -> host stream of a guest FILE (files only) */
    int cunget;                   /* ungetc() on the console (-1 none) */
    uint32_t strtok, lconv, pw, envcache;
    struct ixenv { char *name, *value; } env[64];   /* putenv/unsetenv: overlay of the host's */
    int nenv;
#ifndef __AROS__
    struct termios saved;
    int saved_ok;
#endif
} IXS;

static int host_errno_to_bsd(int e)
{
    switch (e) {
    case EPERM: return B_EPERM;
    case ENOENT: return B_ENOENT;
    case EINTR: return B_EINTR;
    case EBADF: return B_EBADF;
    case ENOMEM: return B_ENOMEM;
    case EACCES: return B_EACCES;
    case EEXIST: return B_EEXIST;
    case ENOTDIR: return B_ENOTDIR;
    case EISDIR: return B_EISDIR;
    case EINVAL: return B_EINVAL;
    case ENOSPC: return B_ENOSPC;
    case EAGAIN: return B_EAGAIN;
    default: return B_EIO;
    }
}

static uint32_t fail(qrx_mos_t *m, int bsd)
{
    if (IXS.errnop)
        WR32(IXS.errnop, bsd);
    if (IXS.ublock)
        WR32(IXS.ublock + IX_ERRNO_U, bsd);
    return (uint32_t)-1;
}

static uint32_t fail_host(qrx_mos_t *m)
{
    return fail(m, host_errno_to_bsd(errno));
}

static int hfd(int g)
{
    return g >= 0 && g < MAX_FD ? IXS.fd[g] : -1;
}

#define F(name) static uint32_t ix_##name(qrx_mos_t *m)

/* ------------------------------------------------------------------ console */

#ifdef __AROS__
/* the console to read: Input(), or the window Output() writes to when the input is not one (a
 * program started with >CON: or <>CON: from a script reads the script otherwise); a console handle
 * reads and writes */
static BPTR con_in(void)
{
    if (IsInteractive(Input()) || !IsInteractive(Output()))
        return Input();
    return Output();
}
#endif

static void con_raw(int raw)
{
    if (raw == IXS.raw)
        return;
    IXS.raw = raw;
#ifdef __AROS__
    fflush(stdout);
    SetMode(con_in(), raw ? 1 : 0);
#else
    if (!isatty(0))
        return;
    if (raw) {
        struct termios t;
        if (!IXS.saved_ok && tcgetattr(0, &IXS.saved) == 0)
            IXS.saved_ok = 1;
        t = IXS.saved;
        t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &t);
    } else if (IXS.saved_ok) {
        tcsetattr(0, TCSANOW, &IXS.saved);
    }
#endif
}

/* bytes from the console; blocks for the first */
static long con_read(void *buf, long len)
{
    long n, i;
#ifdef __AROS__
    fflush(stdout);
    n = Read(con_in(), buf, len);
#else
    n = read(0, buf, (size_t)len);
#endif
    if (n > 0 && (IXS.termios[2] & 0x01u))      /* ICRNL (0x100): Return is a newline */
        for (i = 0; i < n; i++)
            if (((char *)buf)[i] == '\r')
                ((char *)buf)[i] = '\n';
    return n;
}

#ifdef __AROS__
/* The Amiga console knows the ANSI cursor and erase sequences, but not CHA (CSI n G), scrolling
 * regions (CSI t;b r) or the private modes (CSI ? ... h/l): CHA becomes a CUP on the row the cursor
 * is known to be on, the others are dropped.  Sequences may be cut between two writes. */
static struct { int row; int state; char seq[40]; int n; } CW = { 1, 0, { 0 }, 0 };

static void cw_out(FILE *f, const char *s, size_t n)
{
    fwrite(s, 1, n, f);
}

static void cw_seq(FILE *f)
{
    char fin = CW.seq[CW.n - 1], out[48];
    int a = 0, b = 0, k = 2, second = 0;
    if (CW.seq[2] == '?')
        return;                                  /* private mode */
    for (; k < CW.n - 1; k++) {
        if (CW.seq[k] == ';')
            second = 1;
        else if (CW.seq[k] >= '0' && CW.seq[k] <= '9') {
            if (second) b = b * 10 + (CW.seq[k] - '0');
            else a = a * 10 + (CW.seq[k] - '0');
        }
    }
    if (fin == 'r')
        return;
    if (fin == 'G') {
        snprintf(out, sizeof(out), "\033[%d;%dH", CW.row, a ? a : 1);
        cw_out(f, out, strlen(out));
        return;
    }
    if (fin == 'H' || fin == 'f')
        CW.row = a ? a : 1;
    cw_out(f, CW.seq, (size_t)CW.n);
}
#endif

static long con_write(int which, const void *buf, long len)
{
#ifdef __AROS__
    FILE *f = which == 2 ? stderr : stdout;
    const char *s = (const char *)buf;
    long i, from = 0;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (CW.state == 0) {
            if (c == 27) {
                cw_out(f, s + from, (size_t)(i - from));
                CW.state = 1;
                CW.n = 0;
                CW.seq[CW.n++] = c;
            } else if (c == '\n') {
                CW.row++;
            }
            continue;
        }
        if (CW.n < (int)sizeof(CW.seq) - 1)
            CW.seq[CW.n++] = c;
        if (CW.state == 1) {
            if (c != '[') {                       /* not a CSI: as it is */
                cw_out(f, CW.seq, (size_t)CW.n);
                CW.state = 0;
                from = i + 1;
            } else {
                CW.state = 2;
            }
        } else if (c >= 0x40 && c <= 0x7E) {
            cw_seq(f);
            CW.state = 0;
            from = i + 1;
        }
    }
    if (CW.state == 0 && from < len)
        cw_out(f, s + from, (size_t)(len - from));
    fflush(f);
    return len;
#else
    return write(which, buf, (size_t)len);
#endif
}

/* is there input within ms milliseconds (-1: wait) */
static int con_ready(int ms)
{
#ifdef __AROS__
    fflush(stdout);
    if (ms < 0) {
        while (!WaitForChar(con_in(), 1000000))
            ;
        return 1;
    }
    return WaitForChar(con_in(), (LONG)ms * 1000) ? 1 : 0;
#else
    struct pollfd p;
    p.fd = 0;
    p.events = POLLIN;
    return poll(&p, 1, ms) > 0;
#endif
}

/* ------------------------------------------------------------------ helpers */

static uint32_t gstr(qrx_mos_t *m, const char *s)
{
    size_t n = strlen(s) + 1;
    uint32_t g = qrx_mos_alloc(m, (uint32_t)n, 0);
    if (g)
        memcpy(P(g), s, n);
    return g;
}

static int host_name(qrx_mos_t *m, uint32_t gpath, char *out, size_t size)
{
    char p[QRX_MOS_PATH];
    char a[QRX_MOS_PATH], *s = p;
    size_t n = 0;
    qrx_mos_str(m, gpath, p, sizeof(p));
    if (strcmp(p, "/dev/null") == 0) {
        snprintf(out, size, "%s", "/dev/null");
        return 1;
    }
    /* ixemul's names are Unix names: "/vol/dir/file" is "vol:dir/file", "../" the parent ("/") */
    if (*s == '/' && !strchr(s, ':')) {
#ifndef __AROS__
        snprintf(out, size, "%s", s);   /* a Unix host: its own absolute names */
        return 1;
#else
        s++;
        while (*s && *s != '/' && n < sizeof(a) - 2)
            a[n++] = *s++;
        a[n++] = ':';
        if (*s == '/')
            s++;
#endif
    }
    while (*s && n < sizeof(a) - 1) {
        if (s[0] == '.' && s[1] == '/') {
            s += 2;
        } else if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || !s[2])) {
            a[n++] = '/';
            s += s[2] ? 3 : 2;
        } else {
            while (*s && *s != '/' && n < sizeof(a) - 1)
                a[n++] = *s++;
            if (*s == '/' && n < sizeof(a) - 1)
                a[n++] = *s++;
        }
    }
    a[n] = 0;
    return qrx_mos_host_path(m, a, out, size);
}

/* ------------------------------------------------------------------ printf */

struct ixargs {
    qrx_mos_t *m;
    unsigned gpr, fpr;            /* next argument register: r3 + gpr, f1 + fpr */
    uint32_t save, overflow;      /* save area (va_list) or 0 for the live registers */
};

static uint32_t a_word(struct ixargs *a)
{
    qrx_mos_t *m = a->m;
    uint32_t v;
    if (a->gpr < 8) {
        v = a->save ? RD32(a->save + a->gpr * 4) : R(3 + a->gpr);
        a->gpr++;
        return v;
    }
    v = RD32(a->overflow);
    a->overflow += 4;
    return v;
}

static uint64_t a_dword(struct ixargs *a)
{
    uint64_t hi, lo;
    if (a->gpr < 8) {
        a->gpr += a->gpr & 1u;
        if (a->gpr < 7) {
            hi = a_word(a);
            lo = a_word(a);
            return hi << 32 | lo;
        }
        a->gpr = 8;
    }
    a->overflow = (a->overflow + 7) & ~7u;
    hi = a_word(a);
    lo = a_word(a);
    return hi << 32 | lo;
}

static double a_double(struct ixargs *a)
{
    qrx_mos_t *m = a->m;
    uint64_t bits;
    double d;
    if (a->fpr < 8) {
        if (a->save)
            bits = (uint64_t)RD32(a->save + 32 + a->fpr * 8) << 32 | RD32(a->save + 36 + a->fpr * 8);
        else
            bits = m->ppc.cpu.fpr[1 + a->fpr];
        a->fpr++;
    } else {
        a->overflow = (a->overflow + 7) & ~7u;
        bits = (uint64_t)RD32(a->overflow) << 32 | RD32(a->overflow + 4);
        a->overflow += 8;
    }
    memcpy(&d, &bits, 8);
    return d;
}

struct obuf { char *p; size_t n, cap; };

static void ob_put(struct obuf *o, const char *s, size_t n)
{
    if (o->n + n + 1 > o->cap) {
        size_t c = (o->cap ? o->cap * 2 : 256) + n;
        char *q = realloc(o->p, c);
        if (!q)
            return;
        o->p = q;
        o->cap = c;
    }
    memcpy(o->p + o->n, s, n);
    o->n += n;
    o->p[o->n] = 0;
}

/* C printf over guest arguments: the conversions are done by the host's snprintf, one at a time */
static void ix_format(qrx_mos_t *m, uint32_t fmt, struct ixargs *a, struct obuf *o)
{
    char spec[32], buf[512];
    ob_put(o, "", 0);
    while (fmt) {
        char c = (char)RD8(fmt++);
        int n = 0, lng = 0;
        if (!c)
            break;
        if (c != '%') {
            ob_put(o, &c, 1);
            continue;
        }
        spec[n++] = '%';
        for (;;) {
            c = (char)RD8(fmt++);
            if (c == '*') {
                n += snprintf(spec + n, sizeof(spec) - (size_t)n, "%d", (int)a_word(a));
                continue;
            }
            if (strchr("-+ #0123456789.", c) && n < 24) {
                spec[n++] = c;
                continue;
            }
            break;
        }
        while (c == 'l' || c == 'h' || c == 'q' || c == 'L' || c == 'z' || c == 'j' || c == 't') {
            if (c == 'q' || c == 'L' || c == 'j' || (c == 'l' && lng == 1))
                lng = 2;
            else if (c == 'l' && !lng)
                lng = 1;
            c = (char)RD8(fmt++);
        }
        switch (c) {
        case 'd': case 'i':
            spec[n++] = 'l'; spec[n++] = 'l'; spec[n++] = c; spec[n] = 0;
            snprintf(buf, sizeof(buf), spec, lng == 2 ? (long long)a_dword(a) : (long long)(int32_t)a_word(a));
            ob_put(o, buf, strlen(buf));
            break;
        case 'u': case 'x': case 'X': case 'o':
            spec[n++] = 'l'; spec[n++] = 'l'; spec[n++] = c; spec[n] = 0;
            snprintf(buf, sizeof(buf), spec, lng == 2 ? (unsigned long long)a_dword(a) : (unsigned long long)a_word(a));
            ob_put(o, buf, strlen(buf));
            break;
        case 'p':
            snprintf(buf, sizeof(buf), "0x%x", a_word(a));
            ob_put(o, buf, strlen(buf));
            break;
        case 'c':
            spec[n++] = 'c'; spec[n] = 0;
            snprintf(buf, sizeof(buf), spec, (int)(uint8_t)a_word(a));
            ob_put(o, buf, strlen(buf));
            break;
        case 's': {
            uint32_t s = a_word(a);
            char *hs;
            uint32_t len = s ? qrx_mos_strlen(m, s) : 6;
            hs = malloc(len + 1);
            if (!hs)
                break;
            if (s)
                memcpy(hs, P(s), len);
            else
                memcpy(hs, "(null)", 6);
            hs[len] = 0;
            spec[n++] = 's'; spec[n] = 0;
            {
                int need = snprintf(NULL, 0, spec, hs);
                char *t = malloc((size_t)need + 1);
                if (t) {
                    snprintf(t, (size_t)need + 1, spec, hs);
                    ob_put(o, t, (size_t)need);
                    free(t);
                }
            }
            free(hs);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            spec[n++] = c; spec[n] = 0;
            snprintf(buf, sizeof(buf), spec, a_double(a));
            ob_put(o, buf, strlen(buf));
            break;
        case 'n':
            WR32(a_word(a), o->n);
            break;
        case '%':
            ob_put(o, "%", 1);
            break;
        case 0:
            fmt = 0;
            break;
        default:
            ob_put(o, &c, 1);
            break;
        }
    }
}

static void live_args(qrx_mos_t *m, struct ixargs *a, unsigned first)
{
    a->m = m;
    a->gpr = first;
    a->fpr = 0;
    a->save = 0;
    a->overflow = R(1) + 8;
}

static void va_args(qrx_mos_t *m, struct ixargs *a, uint32_t va)
{
    a->m = m;
    a->gpr = RD8(va);
    a->fpr = RD8(va + 1);
    a->overflow = RD32(va + 4);
    a->save = RD32(va + 8);
}

static uint32_t to_buffer(qrx_mos_t *m, uint32_t dst, uint32_t size, struct obuf *o)
{
    if (dst && size) {
        size_t k = o->n < size - 1 ? o->n : size - 1;
        memcpy(P(dst), o->p ? o->p : "", k);
        WR8(dst + k, 0);
    }
    free(o->p);
    return (uint32_t)o->n;
}

static uint32_t file_fd(qrx_mos_t *m, uint32_t fp)
{
    return fp ? (uint32_t)(int16_t)RD16(fp + 14) : (uint32_t)-1;
}

static long fd_write(qrx_mos_t *m, int g, const void *p, long n)
{
    int h = hfd(g);
    (void)m;
    if (h < 0)
        return -1;
    if (h <= 2)
        return con_write(h, p, n);
    if (IXS.fp[g])
        fflush(IXS.fp[g]);
    return write(h, p, (size_t)n);
}

static uint32_t to_fd(qrx_mos_t *m, int g, struct obuf *o)
{
    long w = o->n ? fd_write(m, g, o->p, (long)o->n) : 0;
    free(o->p);
    return w < 0 ? (uint32_t)-1 : (uint32_t)o->n;
}

/* ------------------------------------------------------------------ functions */


F(access)
{
    char h[QRX_MOS_PATH];
    if (!host_name(m, R(3), h, sizeof(h)))
        return fail(m, B_ENOENT);
    return access(h, F_OK) == 0 ? 0 : fail_host(m);
}

F(atexit)
{
    if (IXS.natexit >= MAX_ATEXIT)
        return (uint32_t)-1;
    IXS.atexit[IXS.natexit++] = R(3);
    return 0;
}

F(atoi) { return (uint32_t)atoi(P(R(3))); }

/* cleared, like fresh memory on MorphOS: the static tzcode in TeX Live's programs leaves its
 * malloc'ed time zone state as it is when no zone file is found (leapcnt garbage) */
F(malloc) { return qrx_mos_alloc(m, R(3) ? R(3) : 1, 1u << 16); }

F(calloc)
{
    uint64_t n = (uint64_t)R(3) * R(4);
    if (n > 0x7FFFFFFFu)
        return 0;
    return qrx_mos_alloc(m, n ? (uint32_t)n : 1, 1u << 16);   /* MEMF_CLEAR */
}

F(free)
{
    if (R(3))
        qrx_mos_dealloc(m, R(3));
    return 0;
}

F(realloc)
{
    uint32_t old = R(3), size = R(4), n, os;
    if (!old)
        return qrx_mos_alloc(m, size ? size : 1, 1u << 16);
    if (!size) {
        qrx_mos_dealloc(m, old);
        return 0;
    }
    os = qrx_mos_alloc_size(m, old);
    if (os >= size)
        return old;
    n = qrx_mos_alloc(m, size, 1u << 16);
    if (!n)
        return 0;
    memcpy(P(n), P(old), os);
    qrx_mos_dealloc(m, old);
    return n;
}

F(close)
{
    int g = (int)R(3), h = hfd(g);
    if (h < 0)
        return fail(m, B_EBADF);
    if (IXS.fp[g]) {
        fclose(IXS.fp[g]);
        IXS.fp[g] = NULL;
    } else if (h > 2)
        close(h);
    IXS.fd[g] = -1;
    return 0;
}

F(dup2)
{
    int a = (int)R(3), b = (int)R(4);
    if (hfd(a) < 0 || b < 0 || b >= MAX_FD)
        return fail(m, B_EBADF);
    IXS.fd[b] = IXS.fd[a];
    return (uint32_t)b;
}

F(fcntl) { (void)m; return 0; }

F(ftruncate)
{
    int h = hfd((int)R(3));
    if (h < 0)
        return fail(m, B_EBADF);
    return ftruncate(h, (off_t)(int32_t)R(4)) == 0 ? 0 : fail_host(m);
}

F(getcwd)
{
    char cwd[QRX_MOS_PATH];
    uint32_t buf = R(3), size = R(4);
    if (!getcwd(cwd, sizeof(cwd)))
        snprintf(cwd, sizeof(cwd), "/");
    if (!buf || strlen(cwd) + 1 > size)
        return fail(m, B_EINVAL), 0;
    memcpy(P(buf), cwd, strlen(cwd) + 1);
    return buf;
}

F(getenv)
{
    char name[128];
    const char *v;
    int i;
    qrx_mos_str(m, R(3), name, sizeof(name));
    for (i = 0; i < IXS.nenv; i++)
        if (strcmp(IXS.env[i].name, name) == 0)
            return IXS.env[i].value ? gstr(m, IXS.env[i].value) : 0;
    v = getenv(name);
    return v ? gstr(m, v) : 0;
}

/* ioctl(fd, req, arg): TIOCGWINSZ (_IOR('t', 104, struct winsize) = 0x40087468) from the host
 * terminal; FIONBIO and the rest succeed without effect */
F(ioctl)
{
    if (R(4) == 0x40087468u) {
#ifndef __AROS__
        struct winsize w;
        if (hfd((int)R(3)) >= 0 && hfd((int)R(3)) <= 2 && ioctl(hfd((int)R(3)), TIOCGWINSZ, &w) == 0 &&
            w.ws_row && w.ws_col) {
            WR16(R(5), w.ws_row);
            WR16(R(5) + 2, w.ws_col);
            WR16(R(5) + 4, w.ws_xpixel);
            WR16(R(5) + 6, w.ws_ypixel);
            return 0;
        }
#else
        /* the console's window bounds report: CSI 0 SP q -> CSI 1;1;rows;cols SP r */
        if (IsInteractive(con_in())) {
            char rep[32];
            int n = 0, raw = IXS.raw, rows = 0, cols = 0;
            if (!raw)
                SetMode(con_in(), 1);
            fflush(stdout);
            Write(con_in(), "\2330 q", 4);
            while (n < (int)sizeof(rep) - 1 && WaitForChar(con_in(), 200000) && Read(con_in(), rep + n, 1) == 1)
                if (rep[n++] == 'r')
                    break;
            rep[n] = 0;
            if (!raw)
                SetMode(con_in(), 0);
            if (n > 2 && sscanf(rep + 1, "1;1;%d;%d", &rows, &cols) == 2 && rows > 0 && cols > 0) {
                WR16(R(5), rows);
                WR16(R(5) + 2, cols);
                WR16(R(5) + 4, 0);
                WR16(R(5) + 6, 0);
                return 0;
            }
        }
#endif
        return fail(m, B_ENOTTY);
    }
    return 0;
}

F(isatty)
{
    int h = hfd((int)R(3));
    if (h < 0)
        return 0;
#ifdef __AROS__
    return h <= 2 ? (uint32_t)(IsInteractive(h == 0 ? con_in() : Output()) ? 1 : 0) : 0;
#else
    return isatty(h) ? 1u : 0u;
#endif
}

F(kill) { (void)m; return 0; }
F(signal) { (void)m; return 0; }

F(memchr)
{
    uint32_t s = R(3), n = R(5);
    uint8_t c = (uint8_t)R(4);
    void *p = n ? memchr(P(s), c, n) : NULL;
    return p ? s + (uint32_t)((char *)p - P(s)) : 0;
}

F(memcmp) { return (uint32_t)memcmp(P(R(3)), P(R(4)), R(5)); }
F(memcpy) { if (R(5)) memmove(P(R(3)), P(R(4)), R(5)); return R(3); }
F(memmove) { if (R(5)) memmove(P(R(3)), P(R(4)), R(5)); return R(3); }
F(memset) { if (R(5)) memset(P(R(3)), (int)R(4), R(5)); return R(3); }

F(open)
{
    char h[QRX_MOS_PATH];
    uint32_t bf = R(4);
    int f, g, fd;
    if (!host_name(m, R(3), h, sizeof(h)))
        return fail(m, B_ENOENT);
    f = (bf & 3u) == 1 ? O_WRONLY : (bf & 3u) == 2 ? O_RDWR : O_RDONLY;
    if (bf & 0x100u) f |= O_APPEND;
    if (bf & 0x200u) f |= O_CREAT;
    if (bf & 0x400u) f |= O_TRUNC;
    if (bf & 0x800u) f |= O_EXCL;
    for (g = 3; g < MAX_FD && IXS.fd[g] >= 0; g++)
        ;
    if (g >= MAX_FD)
        return fail(m, B_EIO);
    fd = open(h, f, (mode_t)(R(5) & 0777u));
    if (fd < 0)
        return fail_host(m);
    IXS.fd[g] = fd;
    return (uint32_t)g;
}

F(read)
{
    int h = hfd((int)R(3));
    long n;
    if (h < 0)
        return fail(m, B_EBADF);
    if (!qrx_mos_valid(m, R(4), R(5)))
        return fail(m, B_EINVAL);
    n = h == 0 ? con_read(P(R(4)), (long)R(5)) : (long)read(h, P(R(4)), R(5));
    return n < 0 ? fail_host(m) : (uint32_t)n;
}

F(write)
{
    long n;
    if (!qrx_mos_valid(m, R(4), R(5)))
        return fail(m, B_EINVAL);
    n = fd_write(m, (int)R(3), P(R(4)), (long)R(5));
    return n < 0 ? fail(m, B_EBADF) : (uint32_t)n;
}

F(nosys) { return fail(m, B_ENOSYS); }

/* struct stat (ixemul): dev i16 0, ino 4, mode u16 8, nlink 10, uid 12, gid 14, rdev 16, size 20,
 * atime 24, mtime 32, ctime 40, blksize 48, blocks 52, flags 56, gen 60 */
F(strchr)
{
    char *p = strchr(P(R(3)), (int)(uint8_t)R(4));
    return p ? R(3) + (uint32_t)(p - P(R(3))) : 0;
}

F(strrchr)
{
    char *p = strrchr(P(R(3)), (int)(uint8_t)R(4));
    return p ? R(3) + (uint32_t)(p - P(R(3))) : 0;
}

F(strstr)
{
    char *p = strstr(P(R(3)), P(R(4)));
    return p ? R(3) + (uint32_t)(p - P(R(3))) : 0;
}

F(strcmp) { return (uint32_t)strcmp(P(R(3)), P(R(4))); }
F(strncmp) { return (uint32_t)strncmp(P(R(3)), P(R(4)), R(5)); }
F(strlen) { return (uint32_t)strlen(P(R(3))); }
F(strcpy) { memmove(P(R(3)), P(R(4)), strlen(P(R(4))) + 1); return R(3); }

F(stpcpy)
{
    size_t n = strlen(P(R(4)));
    memmove(P(R(3)), P(R(4)), n + 1);
    return R(3) + (uint32_t)n;
}

/* struct termios: iflag 0, oflag 4, cflag 8, lflag 12 (ECHO 0x8, ISIG 0x80, ICANON 0x100),
 * cc[20] 16, ispeed 36, ospeed 40 */
F(tcgetattr)
{
    if (hfd((int)R(3)) != 0 && hfd((int)R(3)) != 1)
        return fail(m, B_ENOTTY);
    memcpy(P(R(4)), IXS.termios, 44);
    return 0;
}

F(tcsetattr)
{
    uint32_t lflag;
    if (hfd((int)R(3)) != 0 && hfd((int)R(3)) != 1)
        return fail(m, B_ENOTTY);
    memcpy(IXS.termios, P(R(5)), 44);
    lflag = RD32(R(5) + 12);
    con_raw(!(lflag & 0x100u));
    return 0;
}

/* poll(fds, n, timeout): struct pollfd { int fd; short events; short revents; }, POLLIN 1.
 * Only the console can be waited for; files are always ready. */
F(poll)
{
    uint32_t fds = R(3), n = R(4), i, ready = 0;
    int ms = (int)R(5), con = -1;
    for (i = 0; i < n; i++) {
        int g = (int)RD32(fds + i * 8), h = hfd(g);
        WR16(fds + i * 8 + 6, 0);
        if (g < 0)
            continue;
        if (h == 0)
            con = (int)i;
        else if (h > 2) {
            WR16(fds + i * 8 + 6, RD16(fds + i * 8 + 4) & 5u);
            ready++;
        }
    }
    if (con >= 0 && (RD16(fds + con * 8 + 4) & 1u) && con_ready(ready ? 0 : ms)) {
        WR16(fds + con * 8 + 6, 1);
        ready++;
    }
    return ready;
}

static int file_getc(qrx_mos_t *m, uint32_t fp);
static long file_write(qrx_mos_t *m, uint32_t fp, const void *p, long n);

F(srget) { return (uint32_t)file_getc(m, R(3)); }

static uint32_t to_file(qrx_mos_t *m, uint32_t fp, struct obuf *o)
{
    long w = o->n ? file_write(m, fp, o->p, (long)o->n) : 0;
    free(o->p);
    return w < 0 ? (uint32_t)-1 : (uint32_t)o->n;
}

F(puts)
{
    struct obuf o = { 0, 0, 0 };
    ob_put(&o, P(R(3)), strlen(P(R(3))));
    ob_put(&o, "\n", 1);
    return to_fd(m, 1, &o) == (uint32_t)-1 ? (uint32_t)-1 : 0;
}

F(printf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    live_args(m, &a, 1);
    ix_format(m, R(3), &a, &o);
    return to_fd(m, 1, &o);
}

F(fprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    live_args(m, &a, 2);
    ix_format(m, R(4), &a, &o);
    return to_file(m, R(3), &o);
}

F(sprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    live_args(m, &a, 2);
    ix_format(m, R(4), &a, &o);
    return to_buffer(m, R(3), 0x7FFFFFFFu, &o);
}

F(snprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    live_args(m, &a, 3);
    ix_format(m, R(5), &a, &o);
    return to_buffer(m, R(3), R(4), &o);
}

F(vsnprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    va_args(m, &a, R(6));
    ix_format(m, R(5), &a, &o);
    return to_buffer(m, R(3), R(4), &o);
}

static void run_atexit(qrx_mos_t *m)
{
    while (IXS.natexit > 0 && !m->exited) {
        uint32_t fn = IXS.atexit[--IXS.natexit];
        qrx_mos_call_ppc(m, fn, NULL, 0);
    }
    con_raw(0);
}

F(exit)
{
    uint32_t code = R(3);
    run_atexit(m);
    m->exit_code = code;
    m->exited = 1;
    return 0;
}

F(init_stk_limit)
{
    if (R(3))
        WR32(R(3), 0);   /* the stack is not extended: the limit check never fires */
    return 0;
}

/* __stkext_startup: continue at r10 with the arguments as they are */
F(stkext_startup)
{
    uint32_t args[6], i;
    for (i = 0; i < 6; i++)
        args[i] = R(3 + i);
    return qrx_mos_call_ppc(m, R(10), args, 6);
}

F(stkext) { (void)m; return 0; }

/* ix_get_long(3, 0): the user block (errno at 3244) */
F(get_long) { (void)m; return IXS.ublock; }

/* BSD _ctype_: 257 entries (EOF first); _U 1, _L 2, _N 4, _S 8, _P 16, _C 32, _X 64, _B 128 */
static uint32_t make_ctype(qrx_mos_t *m)
{
    uint32_t t = qrx_mos_perm(m, 260, 4), c;
    for (c = 0; c < 256; c++) {
        uint8_t f = 0;
        if (c < 128) {
            if (isupper((int)c)) f |= 1;
            if (islower((int)c)) f |= 2;
            if (isdigit((int)c)) f |= 4;
            if (isspace((int)c)) f |= 8;
            if (ispunct((int)c)) f |= 16;
            if (iscntrl((int)c)) f |= 32;
            if (isxdigit((int)c)) f |= 64;
            if (c == ' ') f |= 128;
        }
        WR8(t + 1 + c, f);
    }
    WR8(t, 0);
    return t;
}

/* ix_get_vars(n, &_ctype_, &sys_nerr, &SysBase, &DOSBase, &__sF, &environ, &environ2, &errno,
 * &h_errno, &_res, &_res_socket, ...) */
F(get_vars)
{
    uint32_t p[12], i, n = R(3);
    for (i = 0; i < 12; i++)
        p[i] = i < 7 ? R(4 + i) : RD32(R(1) + 8 + (i - 7) * 4);
    if (n > 0 && p[0]) WR32(p[0], IXS.ctype);
    if (n > 1 && p[1]) WR32(p[1], 80);
    if (n > 2 && p[2]) WR32(p[2], RD32(4));
    if (n > 3 && p[3]) WR32(p[3], qrx_mos_find_lib(m, "dos.library", 0));
    if (n > 4 && p[4]) WR32(p[4], IXS.sf);
    if (n > 5 && p[5]) WR32(p[5], IXS.environ);
    if (n > 7 && p[7])
        IXS.errnop = p[7];
    return 0;
}

/* ix_startup(aline, alen, expand, wb_window, start_stdio, &errno): argv from the command line
 * (words, "quoted words"), argv[0] the program's name */
F(startup)
{
    uint32_t aline = R(3), alen = R(4), start = R(7), argv, args[3], r, i;
    char line[1024], *w[64], *p;
    int argc = 0;
    IXS.errnop = R(8);
    if (alen >= sizeof(line))
        alen = sizeof(line) - 1;
    memcpy(line, aline ? P(aline) : "", aline ? alen : 0);
    line[aline ? alen : 0] = 0;
    w[argc++] = m->progname[0] ? m->progname : "a.out";
    for (p = line; argc < 63;) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        if (!*p)
            break;
        if (*p == '"') {
            w[argc++] = ++p;
            while (*p && *p != '"')
                p++;
        } else {
            w[argc++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
                p++;
        }
        if (*p)
            *p++ = 0;
    }
    argv = qrx_mos_alloc(m, (uint32_t)(argc + 1) * 4, 1u << 16);
    for (i = 0; i < (uint32_t)argc; i++)
        WR32(argv + i * 4, gstr(m, w[i]));
    args[0] = (uint32_t)argc;
    args[1] = argv;
    args[2] = IXS.environ;
    r = qrx_mos_call_ppc(m, start, args, 3);
    if (!m->exited) {
        run_atexit(m);
        m->exit_code = r;
        m->exited = 1;
    }
    return r;
}

/* ------------------------------------------------------------------ the rest of the C library
 * (TeX Live 2025 for MorphOS: tex, pdftex, luahbtex, kpsewhich, bibtex, makeindex).  Numbers and
 * structures from the MorphOS SDK's ixemul headers: time_t and off_t are 64 bits; struct stat is
 * packed to 2 bytes.  stdio: a guest FILE stays empty (_r = _w = _lbfsize = 0), so getc and putc
 * always call __srget and __swbuf; the data goes through a host stream (files) or the console
 * (descriptors 0..2).  feof, ferror and fileno are macros: _flags and _file are kept up to date. */

#define F_SRD 0x0004u
#define F_SWR 0x0008u
#define F_SRW 0x0010u
#define F_SEOF 0x0020u
#define F_SERR 0x0040u

static void set_f1(qrx_mos_t *m, double d)
{
    uint64_t b;
    memcpy(&b, &d, 8);
    m->ppc.cpu.fpr[1] = b;
}

static double fpr_d(qrx_mos_t *m, int n)
{
    double d;
    uint64_t b = m->ppc.cpu.fpr[n];
    memcpy(&d, &b, 8);
    return d;
}

/* a 64-bit result: r3 high, r4 low */
static uint32_t ret64(qrx_mos_t *m, uint64_t v)
{
    R(4) = (uint32_t)v;
    return (uint32_t)(v >> 32);
}

static int64_t arg64(qrx_mos_t *m, int hi)
{
    return (int64_t)((uint64_t)R(hi) << 32 | R(hi + 1));
}

static void wr64(qrx_mos_t *m, uint32_t a, uint64_t v)
{
    WR32(a, (uint32_t)(v >> 32));
    WR32(a + 4, (uint32_t)v);
}

static void wrd(qrx_mos_t *m, uint32_t a, double d)
{
    uint64_t b;
    memcpy(&b, &d, 8);
    wr64(m, a, b);
}

static void fl_set(qrx_mos_t *m, uint32_t fp, uint32_t f)
{
    if (fp)
        WR16(fp + 12, RD16(fp + 12) | f);
}

/* the host stream of a guest FILE; *con: the console (host 0..2) or -1 */
static FILE *gfp(qrx_mos_t *m, uint32_t fp, int *con)
{
    int g = (int)file_fd(m, fp), h = hfd(g);
    *con = -1;
    if (h < 0)
        return NULL;
    if (h <= 2) {
        *con = h;
        return NULL;
    }
    if (!IXS.fp[g]) {
        uint32_t fl = RD16(fp + 12);
        IXS.fp[g] = fdopen(h, (fl & F_SRW) ? "r+" : (fl & F_SWR) ? "w" : "r");
    }
    return IXS.fp[g];
}

static int file_getc(qrx_mos_t *m, uint32_t fp)
{
    int con, c;
    FILE *f = gfp(m, fp, &con);
    if (fp)
        WR32(fp + 4, 0);                         /* _r: getc decremented it */
    if (con >= 0) {
        uint8_t b;
        long n;
        if (IXS.cunget >= 0) {
            c = IXS.cunget;
            IXS.cunget = -1;
            return c;
        }
        n = con_read(&b, 1);
        if (n == 1)
            return b;
        fl_set(m, fp, n == 0 ? F_SEOF : F_SERR);
        return -1;
    }
    if (!f) {
        fl_set(m, fp, F_SERR);
        return -1;
    }
    c = getc(f);
    if (c == EOF) {
        fl_set(m, fp, feof(f) ? F_SEOF : F_SERR);
        return -1;
    }
    return c;
}

static int file_ungetc(qrx_mos_t *m, uint32_t fp, int c)
{
    int con;
    FILE *f = gfp(m, fp, &con);
    if (c < 0)
        return -1;
    if (fp)
        WR16(fp + 12, RD16(fp + 12) & ~F_SEOF);
    if (con >= 0) {
        IXS.cunget = c & 0xFF;
        return c & 0xFF;
    }
    return f ? ungetc(c, f) : -1;
}

static long file_write(qrx_mos_t *m, uint32_t fp, const void *p, long n)
{
    int con;
    FILE *f = gfp(m, fp, &con);
    long w = -1;
    if (fp)
        WR32(fp + 8, 0);                         /* _w: putc decremented it */
    if (con >= 0)
        w = con_write(con == 0 ? 1 : con, p, n);
    else if (f) {
        w = (long)fwrite(p, 1, (size_t)n, f);
        if (w < n)
            w = -1;
    }
    if (w < 0)
        fl_set(m, fp, F_SERR);
    return w;
}

static int new_fd(void)
{
    int g;
    for (g = 3; g < MAX_FD; g++)
        if (IXS.fd[g] < 0)
            return g;
    return -1;
}

static uint32_t mode_flags(const char *mo)
{
    uint32_t f = mo[0] == 'r' ? F_SRD : F_SWR;
    if (strchr(mo, '+'))
        f = F_SRW;
    return f;
}

static uint32_t new_file(qrx_mos_t *m, int g, uint32_t flags)
{
    uint32_t fp = qrx_mos_alloc(m, 96, 1u << 16);
    if (!fp)
        return 0;
    WR16(fp + 12, flags);
    WR16(fp + 14, g);
    WR32(fp + 76, 512);
    return fp;
}

static int is_std(uint32_t fp)
{
    return fp == IXS.files[0] || fp == IXS.files[1] || fp == IXS.files[2];
}

F(fopen)
{
    char h[QRX_MOS_PATH], mo[8];
    FILE *f;
    int g;
    uint32_t fp;
    qrx_mos_str(m, R(4), mo, sizeof(mo));
    if (!host_name(m, R(3), h, sizeof(h)))
        return fail(m, B_ENOENT), 0;
    if ((g = new_fd()) < 0)
        return fail(m, B_EIO), 0;
    if (!(f = fopen(h, mo)))
        return fail_host(m), 0;
    if (!(fp = new_file(m, g, mode_flags(mo)))) {
        fclose(f);
        return fail(m, B_ENOMEM), 0;
    }
    IXS.fd[g] = fileno(f);
    IXS.fp[g] = f;
    return fp;
}

F(freopen)
{
    char h[QRX_MOS_PATH], mo[8];
    uint32_t fp = R(5);
    int g = (int)file_fd(m, fp);
    FILE *f;
    if (g < 0 || g >= MAX_FD)
        return fail(m, B_EBADF), 0;
    qrx_mos_str(m, R(4), mo, sizeof(mo));
    if (IXS.fp[g]) {
        fclose(IXS.fp[g]);
        IXS.fp[g] = NULL;
    } else if (IXS.fd[g] > 2)
        close(IXS.fd[g]);
    IXS.fd[g] = -1;
    if (!host_name(m, R(3), h, sizeof(h)) || !(f = fopen(h, mo)))
        return fail(m, B_ENOENT), 0;
    IXS.fd[g] = fileno(f);
    IXS.fp[g] = f;
    WR16(fp + 12, mode_flags(mo));
    return fp;
}

F(tmpfile)
{
    FILE *f = tmpfile();
    int g = new_fd();
    uint32_t fp;
    if (!f || g < 0)
        return f ? (fclose(f), 0) : 0;
    if (!(fp = new_file(m, g, F_SRW))) {
        fclose(f);
        return 0;
    }
    IXS.fd[g] = fileno(f);
    IXS.fp[g] = f;
    return fp;
}

F(fclose)
{
    uint32_t fp = R(3);
    int g = (int)file_fd(m, fp), r = 0;
    if (g < 0 || g >= MAX_FD || IXS.fd[g] < 0)
        return (uint32_t)-1;
    if (g <= 2 && IXS.fd[g] <= 2) {              /* the console stays */
        fflush(stdout);
        return 0;
    }
    if (IXS.fp[g]) {
        r = fclose(IXS.fp[g]);
        IXS.fp[g] = NULL;
    } else
        close(IXS.fd[g]);
    IXS.fd[g] = g <= 2 ? g : -1;
    if (!is_std(fp))
        qrx_mos_dealloc(m, fp);
    return r ? (uint32_t)-1 : 0;
}

F(fflush)
{
    int con;
    FILE *f;
    if (!R(3)) {
        fflush(NULL);
        return 0;
    }
    f = gfp(m, R(3), &con);
    if (con >= 0)
        fflush(con == 2 ? stderr : stdout);
    else if (f)
        return fflush(f) == 0 ? 0 : (uint32_t)-1;
    return 0;
}

F(feof) { return (RD16(R(3) + 12) & F_SEOF) ? 1 : 0; }
F(ferror) { return (RD16(R(3) + 12) & F_SERR) ? 1 : 0; }
F(fgetc) { return (uint32_t)file_getc(m, R(3)); }
F(ungetc) { return (uint32_t)file_ungetc(m, R(4), (int)R(3)); }

F(fgets)
{
    uint32_t buf = R(3), fp = R(5);
    int n = (int)R(4), i = 0, con, c;
    FILE *f = gfp(m, fp, &con);
    if (n <= 0 || !qrx_mos_valid(m, buf, (uint32_t)n))
        return 0;
    if (f && IXS.cunget < 0) {
        if (!fgets(P(buf), n, f)) {
            fl_set(m, fp, feof(f) ? F_SEOF : F_SERR);
            return 0;
        }
        return buf;
    }
    while (i < n - 1) {
        if ((c = file_getc(m, fp)) < 0)
            break;
        WR8(buf + (uint32_t)i++, c);
        if (c == '\n')
            break;
    }
    WR8(buf + (uint32_t)i, 0);
    return i ? buf : 0;
}

F(fread)
{
    uint32_t buf = R(3), size = R(4), n = R(5), fp = R(6);
    uint64_t total = (uint64_t)size * n;
    int con;
    FILE *f = gfp(m, fp, &con);
    size_t got = 0;
    if (!total || !qrx_mos_valid(m, buf, (uint32_t)total))
        return 0;
    if (con >= 0) {
        while (got < total) {
            int c = file_getc(m, fp);
            if (c < 0)
                break;
            WR8(buf + (uint32_t)got++, c);
        }
    } else if (f) {
        got = fread(P(buf), 1, (size_t)total, f);
        if (got < total)
            fl_set(m, fp, feof(f) ? F_SEOF : F_SERR);
    }
    return (uint32_t)(got / size);
}

F(fwrite)
{
    uint32_t buf = R(3), size = R(4), n = R(5), fp = R(6);
    uint64_t total = (uint64_t)size * n;
    if (!total)
        return 0;
    if (!qrx_mos_valid(m, buf, (uint32_t)total))
        return 0;
    return file_write(m, fp, P(buf), (long)total) < 0 ? 0 : n;
}

F(fputc)
{
    char c = (char)R(3);
    return file_write(m, R(4), &c, 1) < 0 ? (uint32_t)-1 : (uint8_t)c;
}

F(swbuf)
{
    char c = (char)R(3);
    return file_write(m, R(4), &c, 1) < 0 ? (uint32_t)-1 : (uint8_t)c;
}

F(putchar)
{
    char c = (char)R(3);
    return file_write(m, IXS.files[1], &c, 1) < 0 ? (uint32_t)-1 : (uint8_t)c;
}

F(fputs)
{
    long n = (long)strlen(P(R(3)));
    return n && file_write(m, R(4), P(R(3)), n) < 0 ? (uint32_t)-1 : 0;
}

static uint32_t do_seek(qrx_mos_t *m, uint32_t fp, int64_t off, int whence)
{
    int con;
    FILE *f = gfp(m, fp, &con);
    if (!f)
        return fail(m, con >= 0 ? 29 /* ESPIPE */ : B_EBADF);
    if (fseeko(f, (off_t)off, whence) != 0)
        return fail_host(m);
    WR16(fp + 12, RD16(fp + 12) & ~F_SEOF);
    return 0;
}

static int64_t do_tell(qrx_mos_t *m, uint32_t fp)
{
    int con;
    FILE *f = gfp(m, fp, &con);
    if (!f)
        return fail(m, con >= 0 ? 29 : B_EBADF), -1;
    return (int64_t)ftello(f);
}

F(fseek) { return do_seek(m, R(3), (int32_t)R(4), (int)R(5)); }
F(fseeko) { return do_seek(m, R(3), arg64(m, 5), (int)R(7)); }
F(ftell) { return (uint32_t)do_tell(m, R(3)); }
F(ftello) { return ret64(m, (uint64_t)do_tell(m, R(3))); }

F(rewind)
{
    uint32_t fp = R(3);
    do_seek(m, fp, 0, SEEK_SET);
    WR16(fp + 12, RD16(fp + 12) & ~(F_SEOF | F_SERR));
    return 0;
}

F(setvbuf) { (void)m; return 0; }

F(lseek)
{
    int g = (int)R(3), h = hfd(g);
    off_t r;
    if (h < 0)
        return fail(m, B_EBADF), ret64(m, (uint64_t)-1);
    if (h <= 2)
        return fail(m, 29), ret64(m, (uint64_t)-1);
    if (IXS.fp[g])
        fflush(IXS.fp[g]);
    r = lseek(h, (off_t)arg64(m, 5), (int)R(7));
    if (r < 0)
        return fail_host(m), ret64(m, (uint64_t)-1);
    return ret64(m, (uint64_t)r);
}

F(fsync) { (void)m; return 0; }

F(vfprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    va_args(m, &a, R(5));
    ix_format(m, R(4), &a, &o);
    return to_file(m, R(3), &o);
}

F(vsprintf)
{
    struct ixargs a;
    struct obuf o = { 0, 0, 0 };
    va_args(m, &a, R(5));
    ix_format(m, R(4), &a, &o);
    return to_buffer(m, R(3), 0x7FFFFFFFu, &o);
}

F(perror)
{
    char s[256], line[320];
    extern const char *qrx_mos_ix_strerror(int);
    s[0] = 0;
    if (R(3))
        qrx_mos_str(m, R(3), s, sizeof(s));
    snprintf(line, sizeof(line), "%s%s%s\n", s, s[0] ? ": " : "",
             qrx_mos_ix_strerror(IXS.errnop ? (int)RD32(IXS.errnop) : 0));
    file_write(m, IXS.files[2], line, (long)strlen(line));
    return 0;
}

/* ---- scanf */

struct scin { qrx_mos_t *m; uint32_t s, fp; int n; };

static int sc_get(struct scin *in)
{
    qrx_mos_t *m = in->m;
    int c;
    if (in->fp)
        c = file_getc(m, in->fp);
    else {
        c = RD8(in->s);
        if (!c)
            c = -1;
        else
            in->s++;
    }
    if (c >= 0)
        in->n++;
    return c;
}

static void sc_unget(struct scin *in, int c)
{
    if (c < 0)
        return;
    in->n--;
    if (in->fp)
        file_ungetc(in->m, in->fp, c);
    else
        in->s--;
}

static void sc_store(qrx_mos_t *m, uint32_t p, int len, uint64_t v)
{
    if (len == -2) WR8(p, v);
    else if (len == -1) WR16(p, v);
    else if (len == 2) wr64(m, p, v);
    else WR32(p, v);
}

static uint32_t ix_scan(qrx_mos_t *m, uint32_t fmt, struct ixargs *a, struct scin *in)
{
    int count = 0, c;
    for (;;) {
        char f = (char)RD8(fmt++);
        int skip = 0, width = 0, len = 0;
        if (!f)
            break;
        if (isspace((unsigned char)f)) {
            while ((c = sc_get(in)) >= 0 && isspace(c))
                ;
            sc_unget(in, c);
            continue;
        }
        if (f != '%') {
            if ((c = sc_get(in)) != (unsigned char)f) {
                sc_unget(in, c);
                return c < 0 && !count ? (uint32_t)-1 : (uint32_t)count;
            }
            continue;
        }
        f = (char)RD8(fmt++);
        if (f == '*') {
            skip = 1;
            f = (char)RD8(fmt++);
        }
        while (f >= '0' && f <= '9') {
            width = width * 10 + (f - '0');
            f = (char)RD8(fmt++);
        }
        for (;;) {
            if (f == 'h') len = len == -1 ? -2 : -1;
            else if (f == 'l') len = len == 1 ? 2 : 1;
            else if (f == 'L' || f == 'q' || f == 'j') len = 2;
            else if (f == 'z' || f == 't') len = 0;
            else break;
            f = (char)RD8(fmt++);
        }
        if (!width)
            width = 0x7FFFFFFF;
        if (f == '%') {
            while ((c = sc_get(in)) >= 0 && isspace(c))
                ;
            if (c != '%') {
                sc_unget(in, c);
                return (uint32_t)count;
            }
            continue;
        }
        if (f == 'n') {
            if (!skip)
                sc_store(m, a_word(a), len, (uint64_t)(int64_t)in->n);
            continue;
        }
        if (f != 'c' && f != '[') {
            while ((c = sc_get(in)) >= 0 && isspace(c))
                ;
            sc_unget(in, c);
        }
        if (strchr("diouxXp", f) && f) {
            char buf[80];
            int n = 0, base = f == 'o' ? 8 : (f == 'x' || f == 'X' || f == 'p') ? 16 : f == 'i' ? 0 : 10;
            c = sc_get(in);
            if ((c == '-' || c == '+') && n < width) {
                buf[n++] = (char)c;
                c = sc_get(in);
            }
            if (c == '0' && (base == 0 || base == 16) && n < width) {
                buf[n++] = '0';
                c = sc_get(in);
                if ((c == 'x' || c == 'X') && n < width) {
                    buf[n++] = (char)c;
                    base = 16;
                    c = sc_get(in);
                } else if (base == 0)
                    base = 8;
            }
            if (base == 0)
                base = 10;
            while (c >= 0 && n < width && n < (int)sizeof(buf) - 1 &&
                   (base == 16 ? isxdigit(c) : base == 8 ? (c >= '0' && c <= '7') : isdigit(c))) {
                buf[n++] = (char)c;
                c = sc_get(in);
            }
            sc_unget(in, c);
            buf[n] = 0;
            if (!n || (n == 1 && (buf[0] == '-' || buf[0] == '+')))
                return c < 0 && !count ? (uint32_t)-1 : (uint32_t)count;
            if (!skip) {
                uint64_t v = (f == 'd' || f == 'i') ? (uint64_t)strtoll(buf, NULL, base)
                                                   : (uint64_t)strtoull(buf, NULL, base);
                sc_store(m, a_word(a), len, v);
                count++;
            }
        } else if (strchr("eEfFgGaA", f) && f) {
            char buf[80];
            int n = 0;
            while (n < width && n < (int)sizeof(buf) - 1) {
                c = sc_get(in);
                if (c >= 0 && (isdigit(c) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')) {
                    if ((c == '-' || c == '+') && n && buf[n - 1] != 'e' && buf[n - 1] != 'E') {
                        sc_unget(in, c);
                        break;
                    }
                    buf[n++] = (char)c;
                } else {
                    sc_unget(in, c);
                    break;
                }
            }
            buf[n] = 0;
            if (!n)
                return c < 0 && !count ? (uint32_t)-1 : (uint32_t)count;
            if (!skip) {
                double d = strtod(buf, NULL);
                uint32_t p = a_word(a);
                if (len) {
                    wrd(m, p, d);
                } else {
                    float fl = (float)d;
                    uint32_t b;
                    memcpy(&b, &fl, 4);
                    WR32(p, b);
                }
                count++;
            }
        } else if (f == 's' || f == 'c' || f == '[') {
            uint8_t set[256];
            uint32_t p = skip ? 0 : a_word(a);
            int n = 0;
            if (f == 'c' && width == 0x7FFFFFFF)
                width = 1;
            memset(set, 0, sizeof(set));
            if (f == '[') {
                int neg = 0, k;
                char ch = (char)RD8(fmt++);
                if (ch == '^') {
                    neg = 1;
                    ch = (char)RD8(fmt++);
                }
                if (ch == ']') {
                    set[(uint8_t)ch] = 1;
                    ch = (char)RD8(fmt++);
                }
                while (ch && ch != ']') {
                    char nx = (char)RD8(fmt);
                    if (nx == '-' && RD8(fmt + 1) && RD8(fmt + 1) != ']') {
                        for (k = (uint8_t)ch; k <= RD8(fmt + 1); k++)
                            set[k] = 1;
                        fmt += 2;
                    } else
                        set[(uint8_t)ch] = 1;
                    ch = (char)RD8(fmt++);
                }
                if (neg)
                    for (k = 0; k < 256; k++)
                        set[k] = !set[k];
            }
            while (n < width) {
                c = sc_get(in);
                if (c < 0)
                    break;
                if ((f == 's' && isspace(c)) || (f == '[' && !set[c])) {
                    sc_unget(in, c);
                    break;
                }
                if (p)
                    WR8(p + (uint32_t)n, c);
                n++;
            }
            if (!n)
                return c < 0 && !count ? (uint32_t)-1 : (uint32_t)count;
            if (p && f != 'c')
                WR8(p + (uint32_t)n, 0);
            if (p)
                count++;
        } else {
            break;
        }
    }
    return (uint32_t)count;
}

F(sscanf)
{
    struct ixargs a;
    struct scin in = { m, R(3), 0, 0 };
    live_args(m, &a, 2);
    return ix_scan(m, R(4), &a, &in);
}

F(fscanf)
{
    struct ixargs a;
    struct scin in = { m, 0, R(3), 0 };
    live_args(m, &a, 2);
    return ix_scan(m, R(4), &a, &in);
}

/* ---- files and directories */

#define PATHFN(name, call)                                         \
    F(name)                                                        \
    {                                                              \
        char h[QRX_MOS_PATH];                                      \
        if (!host_name(m, R(3), h, sizeof(h)))                     \
            return fail(m, B_ENOENT);                              \
        return (call) == 0 ? 0 : fail_host(m);                     \
    }

PATHFN(unlink, unlink(h))
PATHFN(remove, remove(h))
PATHFN(rmdir, rmdir(h))
PATHFN(chdir, chdir(h))
PATHFN(mkdir, mkdir(h, (mode_t)(R(4) & 0777u)))

F(rename)
{
    char a[QRX_MOS_PATH], b[QRX_MOS_PATH];
    if (!host_name(m, R(3), a, sizeof(a)) || !host_name(m, R(4), b, sizeof(b)))
        return fail(m, B_ENOENT);
#ifdef __AROS__
    remove(b);                                   /* AmigaDOS Rename does not replace */
#endif
    return rename(a, b) == 0 ? 0 : fail_host(m);
}

F(readlink) { return fail(m, B_EINVAL); }

/* struct stat (sys/stat.h, pack(2)): dev i16 0, ino 2, mode u16 6, nlink 8, uid 10, gid 12,
 * rdev 14, size i64 16, atime i64 24 (+ns 32), mtime 40 (+ns 48), ctime 56 (+ns 64),
 * blksize 72, blocks i64 76, spare 84, 88: 92 bytes */
static void put_stat(qrx_mos_t *m, uint32_t b, const struct stat *st)
{
    uint32_t mode = (S_ISDIR(st->st_mode) ? 0040000u : 0100000u) | (st->st_mode & 0777u);
    memset(P(b), 0, 92);
    WR16(b, 1);
    WR32(b + 2, (uint32_t)st->st_ino);
    WR16(b + 6, mode);
    WR16(b + 8, 1);
    wr64(m, b + 16, (uint64_t)st->st_size);
    wr64(m, b + 24, (uint64_t)(int64_t)st->st_atime);
    wr64(m, b + 40, (uint64_t)(int64_t)st->st_mtime);
    wr64(m, b + 56, (uint64_t)(int64_t)st->st_ctime);
    WR32(b + 72, 512);
    wr64(m, b + 76, (uint64_t)((st->st_size + 511) / 512));
}

F(stat2)
{
    char h[QRX_MOS_PATH];
    struct stat st;
    if (!host_name(m, R(3), h, sizeof(h)) || stat(h, &st) != 0)
        return fail(m, B_ENOENT);
    put_stat(m, R(4), &st);
    return 0;
}

F(fstat)
{
    struct stat st;
    int g = (int)R(3), h = hfd(g);
    if (h < 0)
        return fail(m, B_EBADF);
    if (h <= 2) {
        memset(&st, 0, sizeof(st));
        st.st_mode = 0020666;                    /* a character device */
        put_stat(m, R(4), &st);
        WR16(R(4) + 6, 0020666);
        return 0;
    }
    if (IXS.fp[g])
        fflush(IXS.fp[g]);
    if (fstat(h, &st) != 0)
        return fail_host(m);
    put_stat(m, R(4), &st);
    return 0;
}

/* __obsolete_fstat (46): the old struct stat of programs built before ixemul's 64-bit off_t and
 * time_t: dev0 ino2 mode6 nlink8 uid10 gid12 rdev14 size16 atime20 mtime28 ctime36 (each time
 * followed by a spare long) blksize44 blocks48 flags52 gen56 */
static void put_ostat(qrx_mos_t *m, uint32_t b, const struct stat *st, uint32_t mode)
{
    memset(P(b), 0, 60);
    WR16(b, 1);
    WR32(b + 2, (uint32_t)st->st_ino);
    WR16(b + 6, mode);
    WR16(b + 8, 1);
    WR32(b + 16, st->st_size > 0x7FFFFFFF ? 0x7FFFFFFFu : (uint32_t)st->st_size);
    WR32(b + 20, (uint32_t)st->st_atime);
    WR32(b + 28, (uint32_t)st->st_mtime);
    WR32(b + 36, (uint32_t)st->st_ctime);
    WR32(b + 44, 512);
    WR32(b + 48, (uint32_t)((st->st_size + 511) / 512));
}

#define OMODE(st) ((S_ISDIR((st).st_mode) ? 0040000u : 0100000u) | ((st).st_mode & 0777u))

F(ofstat)
{
    struct stat st;
    int g = (int)R(3), h = hfd(g);
    if (h < 0)
        return fail(m, B_EBADF);
    memset(&st, 0, sizeof(st));
    if (h <= 2) {
        put_ostat(m, R(4), &st, 0020666);            /* a character device */
        return 0;
    }
    if (IXS.fp[g])
        fflush(IXS.fp[g]);
    if (fstat(h, &st) != 0)
        return fail_host(m);
    put_ostat(m, R(4), &st, OMODE(st));
    return 0;
}

/* __obsolete_stat (160), __obsolete_lstat (97): the same by name (the layout as cabextract
 * reads it: st_mode at 6, st_dev 16 bits) */
F(olstat)
{
    char h[QRX_MOS_PATH];
    struct stat st;
    if (!host_name(m, R(3), h, sizeof(h)) || stat(h, &st) != 0)
        return fail(m, B_ENOENT);
    put_ostat(m, R(4), &st, OMODE(st));
    return 0;
}

/* __obsolete_utime (206): struct utimbuf with 32-bit times */
F(outime)
{
    char h[QRX_MOS_PATH];
    struct utimbuf u;
    if (!host_name(m, R(3), h, sizeof(h)))
        return fail(m, B_ENOENT);
    if (!R(4))
        return utime(h, NULL) == 0 ? 0 : fail_host(m);
    u.actime = (time_t)(int32_t)RD32(R(4));
    u.modtime = (time_t)(int32_t)RD32(R(4) + 4);
    return utime(h, &u) == 0 ? 0 : fail_host(m);
}

PATHFN(chmod, chmod(h, (mode_t)(R(4) & 0777u)))

/* umask (202): files are created with the host's own mask; the program sees 022 */
F(umask) { (void)m; return 022; }

/* sigaction (138): no signals reach the program; the old action reads as SIG_DFL */
F(sigaction) { if (R(5)) memset(P(R(5)), 0, 12); return 0; }

F(utime)
{
    char h[QRX_MOS_PATH];
    struct utimbuf u;
    if (!host_name(m, R(3), h, sizeof(h)))
        return fail(m, B_ENOENT);
    if (R(4)) {
        u.actime = (time_t)(int64_t)((uint64_t)RD32(R(4)) << 32 | RD32(R(4) + 4));
        u.modtime = (time_t)(int64_t)((uint64_t)RD32(R(4) + 8) << 32 | RD32(R(4) + 12));
        return utime(h, &u) == 0 ? 0 : fail_host(m);
    }
    return utime(h, NULL) == 0 ? 0 : fail_host(m);
}

static uint32_t make_temp(qrx_mos_t *m, uint32_t tmpl, int dir)
{
    char h[QRX_MOS_PATH];
    uint32_t len = qrx_mos_strlen(m, tmpl), i, x, tries;
    static uint32_t seq = 0x5a17;
    if (len < 6)
        return fail(m, B_EINVAL);
    for (tries = 0; tries < 100; tries++) {
        x = (uint32_t)time(NULL) ^ (seq += 0x9E37u) ^ (tries << 20);
        for (i = len - 6; i < len; i++) {
            WR8(tmpl + i, "abcdefghijklmnopqrstuvwxyz0123456789"[x % 36]);
            x = x / 36 + seq * 7u;
        }
        if (!host_name(m, tmpl, h, sizeof(h)))
            return fail(m, B_ENOENT);
        if (dir) {
            if (mkdir(h, 0700) == 0)
                return 0;
        } else {
            int g = new_fd(), fd;
            if (g < 0)
                return fail(m, B_EIO);
            fd = open(h, O_RDWR | O_CREAT | O_EXCL, 0600);
            if (fd >= 0) {
                IXS.fd[g] = fd;
                return (uint32_t)g;
            }
        }
        if (errno != EEXIST)
            break;
    }
    return fail_host(m);
}

F(mkstemp) { return make_temp(m, R(3), 0); }
F(mkdtemp) { return make_temp(m, R(3), 1) == 0 ? R(3) : 0; }

/* DIR (dirent.h): dd_fd 0 (here: our slot), struct dirent at 4: fileno 4, reclen u16 8,
 * type u8 10, namlen u8 11, name[256] 12 */
#define MAX_DIR 16
static DIR *ixdirs[MAX_DIR];

F(opendir)
{
    char h[QRX_MOS_PATH];
    int k;
    DIR *d;
    uint32_t g;
    for (k = 0; k < MAX_DIR && ixdirs[k]; k++)
        ;
    if (k >= MAX_DIR)
        return fail(m, B_EIO), 0;
    if (!host_name(m, R(3), h, sizeof(h)) || !(d = opendir(h)))
        return fail(m, B_ENOENT), 0;
    if (!(g = qrx_mos_alloc(m, 280, 1u << 16))) {
        closedir(d);
        return fail(m, B_ENOMEM), 0;
    }
    ixdirs[k] = d;
    WR32(g, (uint32_t)k);
    return g;
}

static DIR *gdir(qrx_mos_t *m, uint32_t g)
{
    uint32_t k = g ? RD32(g) : MAX_DIR;
    return k < MAX_DIR ? ixdirs[k] : NULL;
}

F(readdir)
{
    uint32_t g = R(3), e = g + 4;
    DIR *d = gdir(m, g);
    struct dirent *de;
    size_t n;
    if (!d)
        return fail(m, B_EBADF), 0;
    if (!(de = readdir(d)))
        return 0;
    n = strlen(de->d_name);
    if (n > 255)
        n = 255;
    WR32(e, 1);
    WR16(e + 4, 272);
    WR8(e + 6, 0);                               /* DT_UNKNOWN */
    WR8(e + 7, n);
    memcpy(P(e + 8), de->d_name, n);
    WR8(e + 8 + (uint32_t)n, 0);
    return e;
}

F(rewinddir)
{
    DIR *d = gdir(m, R(3));
    if (d)
        rewinddir(d);
    return 0;
}

F(closedir)
{
    uint32_t g = R(3), k = g ? RD32(g) : MAX_DIR;
    if (k >= MAX_DIR || !ixdirs[k])
        return fail(m, B_EBADF);
    closedir(ixdirs[k]);
    ixdirs[k] = NULL;
    qrx_mos_dealloc(m, g);
    return 0;
}

F(telldir) { (void)m; return 0; }
F(seekdir) { (void)m; return 0; }

/* ---- strings */

static uint32_t gofs(qrx_mos_t *m, uint32_t base, const char *hostbase, const char *p)
{
    (void)m;
    return p ? base + (uint32_t)(p - hostbase) : 0;
}

F(strcat) { strcat(P(R(3)), P(R(4))); return R(3); }
F(strncat) { strncat(P(R(3)), P(R(4)), R(5)); return R(3); }

F(strncpy)
{
    uint32_t d = R(3), s = R(4), n = R(5), i = 0;
    for (; i < n && RD8(s + i); i++)
        WR8(d + i, RD8(s + i));
    if (i < n)
        memset(P(d + i), 0, n - i);
    return d;
}

F(strlcpy)
{
    size_t n = strlen(P(R(4))), k;
    if (R(5)) {
        k = n < R(5) - 1 ? n : R(5) - 1;
        memmove(P(R(3)), P(R(4)), k);
        WR8(R(3) + (uint32_t)k, 0);
    }
    return (uint32_t)n;
}

F(strcasecmp) { return (uint32_t)strcasecmp(P(R(3)), P(R(4))); }
F(strncasecmp) { return (uint32_t)strncasecmp(P(R(3)), P(R(4)), R(5)); }
F(strcoll) { return (uint32_t)strcmp(P(R(3)), P(R(4))); }
F(strcspn) { return (uint32_t)strcspn(P(R(3)), P(R(4))); }
F(strspn) { return (uint32_t)strspn(P(R(3)), P(R(4))); }
F(strpbrk) { return gofs(m, R(3), P(R(3)), strpbrk(P(R(3)), P(R(4)))); }
F(strdup) { return gstr(m, P(R(3))); }

F(strtok)
{
    uint32_t s = R(3) ? R(3) : IXS.strtok, e;
    const char *d = P(R(4));
    if (!s)
        return 0;
    while (RD8(s) && strchr(d, RD8(s)))
        s++;
    if (!RD8(s)) {
        IXS.strtok = 0;
        return 0;
    }
    for (e = s; RD8(e) && !strchr(d, RD8(e)); e++)
        ;
    if (RD8(e)) {
        WR8(e, 0);
        IXS.strtok = e + 1;
    } else
        IXS.strtok = 0;
    return s;
}

F(strtol)
{
    char *end;
    long long v = strtoll(P(R(3)), &end, (int)R(5));
    if (v > 0x7FFFFFFFLL) v = 0x7FFFFFFFLL;
    if (v < -0x80000000LL) v = -0x80000000LL;
    if (R(4))
        WR32(R(4), gofs(m, R(3), P(R(3)), end));
    return (uint32_t)(int32_t)v;
}

F(strtoul)
{
    char *end;
    unsigned long long v = strtoull(P(R(3)), &end, (int)R(5));
    if (R(4))
        WR32(R(4), gofs(m, R(3), P(R(3)), end));
    return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)v;
}

F(strtoull)
{
    char *end;
    unsigned long long v = strtoull(P(R(3)), &end, (int)R(5));
    if (R(4))
        WR32(R(4), gofs(m, R(3), P(R(3)), end));
    return ret64(m, v);
}

F(strtod)
{
    char *end;
    double d = strtod(P(R(3)), &end);
    if (R(4))
        WR32(R(4), gofs(m, R(3), P(R(3)), end));
    set_f1(m, d);
    return 0;
}

F(atof) { set_f1(m, strtod(P(R(3)), NULL)); return 0; }

F(modf)
{
    double ip, fr = modf(fpr_d(m, 1), &ip);
    if (R(3))
        wrd(m, R(3), ip);
    set_f1(m, fr);
    return 0;
}

F(ldexp) { set_f1(m, ldexp(fpr_d(m, 1), (int)R(3))); return 0; }

F(difftime)
{
    set_f1(m, (double)(arg64(m, 3) - arg64(m, 5)));
    return 0;
}

static const char *const ix_errs[] = {
    "Undefined error: 0", "Operation not permitted", "No such file or directory", "No such process",
    "Interrupted system call", "Input/output error", "Device not configured", "Argument list too long",
    "Exec format error", "Bad file descriptor", "No child processes", "Resource deadlock avoided",
    "Cannot allocate memory", "Permission denied", "Bad address", "Block device required",
    "Device busy", "File exists", "Cross-device link", "Operation not supported by device",
    "Not a directory", "Is a directory", "Invalid argument", "Too many open files in system",
    "Too many open files", "Inappropriate ioctl for device", "Text file busy", "File too large",
    "No space left on device", "Illegal seek", "Read-only file system", "Too many links",
    "Broken pipe", "Numerical argument out of domain", "Result too large",
    "Resource temporarily unavailable"
};

const char *qrx_mos_ix_strerror(int e)
{
    if (e == B_ENOSYS)
        return "Function not implemented";
    return e >= 0 && e < (int)(sizeof(ix_errs) / sizeof(ix_errs[0])) ? ix_errs[e] : "Unknown error";
}

F(strerror)
{
    static uint32_t cache[80];
    int e = (int)R(3);
    if (e >= 0 && e < 80) {
        if (!cache[e])
            cache[e] = qrx_mos_perm_str(m, qrx_mos_ix_strerror(e));
        return cache[e];
    }
    return gstr(m, qrx_mos_ix_strerror(e));
}

/* struct tm: 9 ints, gmtoff 36, zone 40 */
F(strftime)
{
    struct tm t;
    uint32_t tm = R(6), n;
    char fmt[512], *out;
    memset(&t, 0, sizeof(t));
    t.tm_sec = (int)RD32(tm);
    t.tm_min = (int)RD32(tm + 4);
    t.tm_hour = (int)RD32(tm + 8);
    t.tm_mday = (int)RD32(tm + 12);
    t.tm_mon = (int)RD32(tm + 16);
    t.tm_year = (int)RD32(tm + 20);
    t.tm_wday = (int)RD32(tm + 24);
    t.tm_yday = (int)RD32(tm + 28);
    t.tm_isdst = (int)RD32(tm + 32);
    qrx_mos_str(m, R(5), fmt, sizeof(fmt));
    if (!R(4) || !(out = malloc(R(4))))
        return 0;
    n = (uint32_t)strftime(out, R(4), fmt, &t);
    if (n)
        memcpy(P(R(3)), out, n + 1);
    free(out);
    return n;
}

/* ---- ctype (ASCII, as _ctype_) */
#define CT(name, expr) F(name) { int c = (int)R(3); return c >= 0 && c < 128 && (expr) ? 1u : 0u; }
CT(isalnum, isalnum(c))
CT(isalpha, isalpha(c))
CT(iscntrl, iscntrl(c))
CT(isdigit, isdigit(c))
CT(isgraph, isgraph(c))
CT(islower, islower(c))
CT(isprint, isprint(c))
CT(ispunct, ispunct(c))
CT(isspace, isspace(c))
CT(isupper, isupper(c))
CT(isxdigit, isxdigit(c))

/* ---- qsort: an in-place heap sort over guest memory, so the comparator sees guest pointers */
static int qs_cmp(qrx_mos_t *m, uint32_t fn, uint32_t a, uint32_t b)
{
    uint32_t args[2];
    args[0] = a;
    args[1] = b;
    return (int32_t)qrx_mos_call_ppc(m, fn, args, 2);
}

static void qs_swap(qrx_mos_t *m, uint32_t a, uint32_t b, uint32_t sz)
{
    char t[256];
    while (sz) {
        uint32_t k = sz < sizeof(t) ? sz : (uint32_t)sizeof(t);
        memcpy(t, P(a), k);
        memmove(P(a), P(b), k);
        memcpy(P(b), t, k);
        a += k;
        b += k;
        sz -= k;
    }
}

static void qs_sift(qrx_mos_t *m, uint32_t base, uint32_t sz, uint32_t fn, uint32_t i, uint32_t n)
{
    for (;;) {
        uint32_t c = 2 * i + 1, big = i;
        if (c < n && qs_cmp(m, fn, base + c * sz, base + big * sz) > 0)
            big = c;
        if (c + 1 < n && qs_cmp(m, fn, base + (c + 1) * sz, base + big * sz) > 0)
            big = c + 1;
        if (big == i || m->exited)
            return;
        qs_swap(m, base + i * sz, base + big * sz, sz);
        i = big;
    }
}

F(qsort)
{
    uint32_t base = R(3), n = R(4), sz = R(5), fn = R(6), i, j;
    if (n < 2 || !sz)
        return 0;
    if (n <= 12) {                               /* insertion sort */
        for (i = 1; i < n; i++)
            for (j = i; j > 0 && qs_cmp(m, fn, base + (j - 1) * sz, base + j * sz) > 0 && !m->exited; j--)
                qs_swap(m, base + (j - 1) * sz, base + j * sz, sz);
        return 0;
    }
    for (i = n / 2; i-- > 0;)
        qs_sift(m, base, sz, fn, i, n);
    for (i = n - 1; i > 0 && !m->exited; i--) {
        qs_swap(m, base, base + i * sz, sz);
        qs_sift(m, base, sz, fn, 0, i);
    }
    return 0;
}

/* ---- setjmp/longjmp: jmp_buf (146 words) holds a mark, r1, r2, lr, cr, r13-r31, f14-f31 */
#define JB_MARK 0x51524A42u

F(setjmp)
{
    uint32_t b = R(3), i;
    WR32(b, JB_MARK);
    WR32(b + 4, R(1));
    WR32(b + 8, R(2));
    WR32(b + 12, m->ppc.cpu.lr);
    WR32(b + 16, m->ppc.cpu.cr);
    for (i = 13; i < 32; i++)
        WR32(b + 20 + (i - 13) * 4, R(i));
    for (i = 14; i < 32; i++)
        wr64(m, b + 96 + (i - 14) * 8, m->ppc.cpu.fpr[i]);
    return 0;
}

F(longjmp)
{
    uint32_t b = R(3), v = R(4), i;
    if (RD32(b) != JB_MARK) {
        qrx_mos_log(m, "ixemul: longjmp to a jmp_buf setjmp did not fill (0x%08x)", b);
        m->exit_code = 20;
        m->exited = 1;
        return 0;
    }
    R(1) = RD32(b + 4);
    R(2) = RD32(b + 8);
    m->ppc.cpu.lr = RD32(b + 12);
    m->ppc.cpu.cr = RD32(b + 16);
    for (i = 13; i < 32; i++)
        R(i) = RD32(b + 20 + (i - 13) * 4);
    for (i = 14; i < 32; i++)
        m->ppc.cpu.fpr[i] = (uint64_t)RD32(b + 96 + (i - 14) * 8) << 32 | RD32(b + 100 + (i - 14) * 8);
    R(3) = v ? v : 1;
    m->ppc.cpu.pc = m->ppc.cpu.lr;
    m->jumped = 1;
    return R(3);
}

/* ---- environment */
static void env_set(const char *name, const char *value)
{
    int i;
    for (i = 0; i < IXS.nenv; i++)
        if (strcmp(IXS.env[i].name, name) == 0)
            break;
    if (i == IXS.nenv) {
        if (IXS.nenv >= (int)(sizeof(IXS.env) / sizeof(IXS.env[0])))
            return;
        IXS.env[i].name = strdup(name);
        IXS.env[i].value = NULL;
        IXS.nenv++;
    }
    free(IXS.env[i].value);
    IXS.env[i].value = value ? strdup(value) : NULL;
}

F(putenv)
{
    char s[1024], *eq;
    qrx_mos_str(m, R(3), s, sizeof(s));
    if (!(eq = strchr(s, '=')))
        return fail(m, B_EINVAL);
    *eq = 0;
    env_set(s, eq + 1);
    return 0;
}

F(unsetenv)
{
    char s[256];
    qrx_mos_str(m, R(3), s, sizeof(s));
    env_set(s, NULL);
    return 0;
}

/* ---- processes, time, system */
F(abort)
{
    file_write(m, IXS.files[2], "Abort\n", 6);
    m->exit_code = 20;
    m->exited = 1;
    return 0;
}

F(zero) { (void)m; return 0; }
F(getpid) { (void)m; return 2; }
F(getpagesize) { (void)m; return 4096; }

F(sysconf)
{
    switch (R(3)) {
    case 3: return 100;                          /* _SC_CLK_TCK */
    case 5: return MAX_FD;                       /* _SC_OPEN_MAX */
    case 11: return 4096;                        /* _SC_PAGESIZE */
    default: return fail(m, B_EINVAL);
    }
}

F(gethostname)
{
    if (R(4) < 4)
        return fail(m, B_EINVAL);
    memcpy(P(R(3)), "qrx", 4);
    return 0;
}

F(uname)
{
    static const char *v[5] = { "MorphOS", "qrx", "3.19", "QRXMorphOS", "ppc" };
    int i;
    memset(P(R(3)), 0, 5 * 32);
    for (i = 0; i < 5; i++)
        memcpy(P(R(3) + (uint32_t)i * 32), v[i], strlen(v[i]));
    return 0;
}

F(clock) { (void)m; return (uint32_t)((uint64_t)clock() * 100 / CLOCKS_PER_SEC); }

F(times)
{
    uint32_t t = (uint32_t)((uint64_t)clock() * 100 / CLOCKS_PER_SEC);
    if (R(3)) {
        WR32(R(3), t);
        WR32(R(3) + 4, 0);
        WR32(R(3) + 8, 0);
        WR32(R(3) + 12, 0);
    }
    return t;
}

F(time)
{
    int64_t t = (int64_t)time(NULL);
    if (R(3))
        wr64(m, R(3), (uint64_t)t);
    return ret64(m, (uint64_t)t);
}

/* struct timeval: tv_sec i64 0, tv_usec 8 (16 bytes); struct timezone: 2 ints */
F(gettimeofday)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (R(3)) {
        wr64(m, R(3), (uint64_t)(int64_t)tv.tv_sec);
        WR32(R(3) + 8, (uint32_t)tv.tv_usec);
        WR32(R(3) + 12, 0);
    }
    if (R(4)) {
        WR32(R(4), 0);
        WR32(R(4) + 4, 0);
    }
    return 0;
}

F(sleep)
{
#ifdef __AROS__
    Delay((LONG)R(3) * 50);
#else
    sleep(R(3));
#endif
    return 0;
}

F(usleep)
{
#ifdef __AROS__
    Delay((LONG)(R(3) / 20000) + 1);
#else
    usleep(R(3));
#endif
    return 0;
}

/* nanosleep(const struct timespec *) - tv_sec i64, tv_nsec */
F(nanosleep)
{
    uint64_t us = 0;
    if (R(3))
        us = ((uint64_t)RD32(R(3) + 4) | (uint64_t)RD32(R(3)) << 32) * 1000000u + RD32(R(3) + 8) / 1000u;
#ifdef __AROS__
    Delay((LONG)(us / 20000) + 1);
#else
    usleep((useconds_t)us);
#endif
    if (R(4))
        memset(P(R(4)), 0, 16);
    return 0;
}

static unsigned long ix_rand_next = 1;
F(rand) { (void)m; ix_rand_next = ix_rand_next * 1103515245u + 12345u; return (uint32_t)((ix_rand_next >> 16) & 0x7FFF); }
F(random) { (void)m; ix_rand_next = ix_rand_next * 1103515245u + 12345u; return (uint32_t)(ix_rand_next & 0x7FFFFFFF); }
F(srand) { ix_rand_next = R(3); return 0; }

F(sigfillset) { if (R(3)) WR32(R(3), 0xFFFFFFFFu); return 0; }
F(sigprocmask) { if (R(5)) WR32(R(5), 0); return 0; }

/* struct passwd: name 0, passwd 4, uid 8, gid 12, change i64 16, class 24, gecos 28, dir 32,
 * shell 36, expire i64 40 */
F(getpw)
{
    if (!IXS.pw) {
        const char *home = getenv("HOME");
        IXS.pw = qrx_mos_perm(m, 48, 8);
        memset(P(IXS.pw), 0, 48);
        WR32(IXS.pw, qrx_mos_perm_str(m, "user"));
        WR32(IXS.pw + 4, qrx_mos_perm_str(m, ""));
        WR32(IXS.pw + 24, qrx_mos_perm_str(m, ""));
        WR32(IXS.pw + 28, qrx_mos_perm_str(m, "user"));
        WR32(IXS.pw + 32, qrx_mos_perm_str(m, home && *home ? home : "SYS:"));
        WR32(IXS.pw + 36, qrx_mos_perm_str(m, "C:Shell"));
    }
    return IXS.pw;
}

/* struct lconv: 10 strings, then the char fields (CHAR_MAX: not available) */
F(setlocale) { return qrx_mos_perm_str(m, "C"); }

F(localeconv)
{
    if (!IXS.lconv) {
        uint32_t e = qrx_mos_perm_str(m, ""), i;
        IXS.lconv = qrx_mos_perm(m, 64, 4);
        for (i = 0; i < 10; i++)
            WR32(IXS.lconv + i * 4, e);
        WR32(IXS.lconv, qrx_mos_perm_str(m, "."));
        for (i = 40; i < 64; i++)
            WR8(IXS.lconv + i, 127);
    }
    return IXS.lconv;
}

/* mmap: only anonymous memory (MAP_ANON 0x1000); MAP_FAILED is -1 */
F(mmap)
{
    uint32_t len = R(4), p;
    if (!(R(6) & 0x1000u) || !len)
        return fail(m, B_ENOSYS);
    p = qrx_mos_alloc_aligned(m, len, 1u << 16, 4096);
    return p ? p : fail(m, B_ENOMEM);
}

F(munmap)
{
    if (R(3) && qrx_mos_alloc_size(m, R(3)))
        qrx_mos_dealloc(m, R(3));
    return 0;
}

F(nullp) { (void)m; return 0; }
F(nosys0) { return fail(m, B_ENOSYS), 0; }

F(hstrerror) { return qrx_mos_perm_str(m, "Unknown host"); }

#define V(n, name, fn) { (int16_t)(-6 * (n)), name, ix_##fn, 1 }
static const qrx_mos_func_t ixemul_funcs[] = {
    V(3, "access", access), V(5, "atexit", atexit), V(7, "atoi", atoi), V(13, "calloc", calloc),
    V(25, "close", close), V(38, "dup2", dup2), V(39, "exit", exit), V(41, "fcntl", fcntl),
    V(44, "free", free), V(49, "ftruncate", ftruncate), V(50, "getcwd", getcwd),
    V(53, "getenv", getenv), V(75, "ioctl", ioctl), V(78, "isatty", isatty),
    V(88, "ix_startup", startup), V(89, "kill", kill), V(98, "malloc", malloc),
    V(101, "memchr", memchr), V(102, "memcmp", memcmp), V(103, "memcpy", memcpy),
    V(104, "memmove", memmove), V(105, "memset", memset), V(109, "open", open),
    V(112, "pipe", nosys), V(119, "read", read), V(122, "realloc", realloc),
    V(147, "signal", signal), V(46, "__obsolete_fstat", ofstat), V(97, "__obsolete_lstat", olstat), V(206, "__obsolete_utime", outime), V(22, "chmod", chmod), V(202, "umask", umask), V(138, "sigaction", sigaction), V(160, "__obsolete_stat", olstat), V(163, "strchr", strchr),
    V(164, "strcmp", strcmp), V(166, "strcpy", strcpy), V(171, "strlen", strlen),
    V(175, "strncmp", strncmp), V(178, "strrchr", strrchr), V(181, "strstr", strstr),
    V(192, "tcgetattr", tcgetattr), V(194, "tcsetattr", tcsetattr), V(210, "write", write),
    V(312, "ix_exec_entry", nosys), V(313, "ix_get_vars", get_vars), V(319, "execvp", nosys),
    V(324, "waitpid", nosys), V(341, "fprintf", fprintf), V(357, "printf", printf),
    V(360, "puts", puts), V(368, "snprintf", snprintf), V(369, "sprintf", sprintf),
    V(377, "vsnprintf", vsnprintf), V(411, "__srget", srget), V(438, "fork", nosys),
    V(451, "connect", nosys), V(458, "shutdown", nosys), V(464, "socket", nosys),
    V(480, "__init_stk_limit", init_stk_limit), V(482, "__stkext", stkext),
    V(483, "__stkext_f", stkext), V(571, "__stkext_startup", stkext_startup),
    V(595, "ix_get_long", get_long), V(688, "stpcpy", stpcpy), V(754, "poll", poll),
    V(1, "abort", abort), V(6, "atof", atof), V(21, "chdir", chdir), V(24, "clock", clock),
    V(47, "fsync", fsync), V(58, "gethostname", gethostname), V(60, "getpagesize", getpagesize),
    V(62, "getpid", getpid), V(70, "getuid", zero), V(76, "isalnum", isalnum),
    V(77, "isalpha", isalpha), V(79, "iscntrl", iscntrl), V(80, "isdigit", isdigit),
    V(81, "isgraph", isgraph), V(82, "islower", islower), V(83, "isprint", isprint),
    V(84, "ispunct", ispunct), V(85, "isspace", isspace), V(86, "isupper", isupper),
    V(87, "isxdigit", isxdigit), V(93, "link", nosys), V(106, "mkdir", mkdir),
    V(107, "mkstemp", mkstemp), V(111, "perror", perror), V(115, "putenv", putenv),
    V(116, "qsort", qsort), V(117, "rand", rand), V(118, "random", random),
    V(120, "readlink", readlink), V(123, "remove", remove), V(125, "rename", rename),
    V(127, "rmdir", rmdir), V(143, "sigfillset", sigfillset), V(150, "sigprocmask", sigprocmask),
    V(153, "sigsetmask", zero), V(157, "sleep", sleep), V(158, "srand", srand),
    V(159, "srandom", srand), V(161, "strcasecmp", strcasecmp), V(162, "strcat", strcat),
    V(165, "strcoll", strcoll), V(167, "strcspn", strcspn), V(168, "strdup", strdup),
    V(169, "strerror", strerror), V(170, "strftime", strftime), V(173, "strncasecmp", strncasecmp),
    V(174, "strncat", strncat), V(176, "strncpy", strncpy), V(177, "strpbrk", strpbrk),
    V(180, "strspn", strspn), V(182, "strtok", strtok), V(183, "strtol", strtol),
    V(184, "strtoul", strtoul), V(190, "symlink", nosys), V(203, "unlink", unlink),
    V(205, "usleep", usleep), V(280, "modf", modf), V(281, "opendir", opendir),
    V(282, "readdir", readdir), V(283, "rewinddir", rewinddir), V(284, "closedir", closedir),
    V(285, "telldir", telldir), V(286, "seekdir", seekdir), V(290, "ldexp", ldexp),
    V(314, "execve", nosys), V(316, "execv", nosys), V(329, "fclose", fclose),
    V(331, "feof", feof), V(332, "ferror", ferror), V(333, "fflush", fflush),
    V(334, "fgetc", fgetc), V(337, "fgets", fgets), V(340, "fopen", fopen),
    V(343, "fputc", fputc), V(344, "fputs", fputs), V(345, "fread", fread),
    V(346, "freopen", freopen), V(347, "fscanf", fscanf), V(348, "fseek", fseek),
    V(350, "ftell", ftell), V(352, "fwrite", fwrite), V(359, "putchar", putchar),
    V(362, "rewind", rewind), V(367, "setvbuf", setvbuf), V(370, "sscanf", sscanf),
    V(372, "tmpfile", tmpfile), V(373, "ungetc", ungetc), V(374, "vfprintf", vfprintf),
    V(378, "vsprintf", vsprintf), V(396, "times", times), V(417, "__swbuf", swbuf),
    V(420, "strtod", strtod), V(428, "sysconf", sysconf), V(446, "vfork", nosys),
    V(452, "sendto", nosys), V(453, "send", nosys), V(455, "recvfrom", nosys),
    V(456, "recv", nosys), V(459, "setsockopt", nosys), V(460, "getsockopt", nosys),
    V(461, "getsockname", nosys), V(462, "getpeername", nosys), V(463, "unsetenv", unsetenv),
    V(465, "bind", nosys), V(466, "listen", nosys), V(467, "accept", nosys),
    V(472, "raise", zero), V(478, "uname", uname), V(486, "inet_aton", zero),
    V(491, "inet_ntoa", nosys0), V(492, "gethostbyname", nosys0), V(493, "gethostbyaddr", nosys0),
    V(511, "getservbyname", nosys0), V(512, "getservbyport", nosys0), V(559, "munmap", munmap),
    V(563, "mprotect", zero), V(565, "setlocale", setlocale), V(566, "localeconv", localeconv),
    V(575, "popen", nosys0), V(576, "pclose", nosys), V(589, "hstrerror", hstrerror),
    V(678, "strtoull", strtoull), V(682, "strlcpy", strlcpy), V(722, "lseek", lseek),
    V(727, "fseeko", fseeko), V(730, "ftello", ftello), V(731, "mmap", mmap),
    V(746, "ix_user_release_sockets", nullp), V(747, "ix_user_clone_parent", zero),
    V(748, "ix_user_cleanup", nullp), V(756, "setjmp", setjmp), V(758, "_setjmp", setjmp),
    V(759, "longjmp", longjmp), V(761, "_longjmp", longjmp), V(762, "difftime", difftime),
    V(763, "fstat", fstat), V(766, "getpwnam", getpw), V(767, "getpwuid", getpw),
    V(769, "gettimeofday", gettimeofday), V(770, "lstat", stat2), V(771, "select", zero),
    V(774, "stat", stat2), V(775, "time", time), V(776, "utime", utime),
    V(821, "mkdtemp", mkdtemp), V(859, "nanosleep", nanosleep),
};

const qrx_mos_libdef_t qrx_mos_ixemul_lib = {
    "ixemul.library", 51, 30, IX_TABLE + IX_FUNCS * 4u, ixemul_funcs,
    sizeof(ixemul_funcs) / sizeof(ixemul_funcs[0])
};

/* make_library calls this for ixemul.library: the function table and the program's state */
void qrx_mos_ixemul_init(qrx_mos_t *m, uint32_t base, uint32_t index)
{
    uint32_t i;
    WR32(base + 36, base + IX_TABLE);
    for (i = 0; i < IX_FUNCS; i++)
        WR32(base + IX_TABLE + i * 4, QRX_MOS_MAGIC_LIB(index, 6u * (i + 1u)));
    memset(&IXS, 0, sizeof(IXS));
    IXS.m = m;
    for (i = 0; i < MAX_FD; i++)
        IXS.fd[i] = i < 3 ? (int)i : -1;
    IXS.cunget = -1;
    IXS.ublock = qrx_mos_perm(m, IX_UBLOCK, 8);
    IXS.ctype = make_ctype(m);
    IXS.environ = qrx_mos_perm(m, 4, 4);
    WR32(IXS.environ, 0);
    /* FILE *__sF[3]: FILE has _p 0, _r 4, _w 8, _flags 12, _file 14; _r stays 0, so getc() always
     * calls __srget */
    IXS.sf = qrx_mos_perm(m, 12, 4);
    for (i = 0; i < 3; i++) {
        IXS.files[i] = qrx_mos_perm(m, 96, 4);
        WR16(IXS.files[i] + 12, i == 0 ? 0x4u : 0x8u);      /* __SRD, __SWR */
        WR16(IXS.files[i] + 14, i);
        WR32(IXS.sf + i * 4, IXS.files[i]);
    }
    /* cooked: ICRNL | IXON, OPOST | ONLCR, CS8 | CREAD, ECHO | ICANON | ISIG | IEXTEN */
    {
        uint8_t *t = IXS.termios;
        uint32_t v[4] = { 0x00000300u, 0x00000003u, 0x00000B00u, 0x000005CBu };
        int k;
        memset(t, 0, sizeof(IXS.termios));
        for (k = 0; k < 4; k++) {
            t[k * 4] = (uint8_t)(v[k] >> 24);
            t[k * 4 + 1] = (uint8_t)(v[k] >> 16);
            t[k * 4 + 2] = (uint8_t)(v[k] >> 8);
            t[k * 4 + 3] = (uint8_t)v[k];
        }
        t[16 + 0] = 4; t[16 + 3] = 127; t[16 + 5] = 21; t[16 + 8] = 3; t[16 + 9] = 28;
        t[16 + 10] = 26; t[16 + 16] = 1;
    }
}
