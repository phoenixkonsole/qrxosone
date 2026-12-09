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

F(malloc) { return qrx_mos_alloc(m, R(3) ? R(3) : 1, 0); }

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
        return qrx_mos_alloc(m, size ? size : 1, 0);
    if (!size) {
        qrx_mos_dealloc(m, old);
        return 0;
    }
    os = qrx_mos_alloc_size(m, old);
    if (os >= size)
        return old;
    n = qrx_mos_alloc(m, size, 0);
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
    if (h > 2)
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
    qrx_mos_str(m, R(3), name, sizeof(name));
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
F(stat)
{
    char h[QRX_MOS_PATH];
    struct stat st;
    uint32_t b = R(4), mode;
    if (!host_name(m, R(3), h, sizeof(h)) || stat(h, &st) != 0)
        return fail(m, B_ENOENT);
    memset(P(b), 0, 64);
    mode = (S_ISDIR(st.st_mode) ? 0040000u : 0100000u) | (st.st_mode & 0777u);
    WR32(b + 4, (uint32_t)st.st_ino);
    WR16(b + 8, mode);
    WR16(b + 10, 1);
    WR32(b + 20, (uint32_t)st.st_size);
    WR32(b + 24, (uint32_t)st.st_atime);
    WR32(b + 32, (uint32_t)st.st_mtime);
    WR32(b + 40, (uint32_t)st.st_ctime);
    WR32(b + 48, 512);
    WR32(b + 52, (uint32_t)((st.st_size + 511) / 512));
    return 0;
}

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

F(srget)
{
    uint8_t c;
    int g = (int)file_fd(m, R(3)), h = hfd(g);
    long n;
    if (h < 0)
        return (uint32_t)-1;
    n = h == 0 ? con_read(&c, 1) : (long)read(h, &c, 1);
    if (n <= 0) {
        WR16(R(3) + 12, RD16(R(3) + 12) | (n == 0 ? 0x20u : 0x40u));   /* __SEOF, __SERR */
        return (uint32_t)-1;
    }
    return c;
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
    return to_fd(m, (int)file_fd(m, R(3)), &o);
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
    V(147, "signal", signal), V(160, "stat", stat), V(163, "strchr", strchr),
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
