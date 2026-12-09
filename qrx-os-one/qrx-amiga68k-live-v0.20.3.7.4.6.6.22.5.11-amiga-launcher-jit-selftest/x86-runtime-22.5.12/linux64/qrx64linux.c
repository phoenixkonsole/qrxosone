/* QRX OS One - Linux x86-64 user-mode personality for qrx64core (qrx-x64).
 * Static and dynamically linked (PT_INTERP: ld-linux-x86-64.so.2 below ROOT) ELF64
 * programs, the SYSCALL ABI of x86-64 Linux on portable POSIX host calls (Linux host
 * for the tests, AROS posixc on the m68k/68100EC64 target, the ARMithlon hosts).
 *
 * Threads: clone with CLONE_VM gives a guest thread; all threads of the process run
 * under a cooperative scheduler in one host thread (time slices by instruction budget),
 * so guest atomics stay atomic. A system call that has to wait (futex, a socket or pipe
 * without data, poll/select/epoll, sleep) rewinds RIP and runs again when its thread
 * is resumed; when every thread waits, one host poll() waits for their descriptors.
 * Sockets are host BSD sockets (AF_INET, AF_INET6, AF_UNIX incl. SCM_RIGHTS), with
 * epoll, eventfd and memfd on top. Not yet: fork/execve, signal delivery. */
#define _DEFAULT_SOURCE
#define _BSD_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#ifdef __AROS__
int qrx_mkstemp(char *);            /* aros_compat.c: the AROS 64 C library has only a stub */
int qrx_link_make(const char *target, const char *path);
int qrx_link_read(const char *path, char *out, size_t n);
#define mkstemp qrx_mkstemp
#endif
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <poll.h>
#ifdef __linux__
#include <sys/eventfd.h>
#endif
#include <signal.h>
#include "qrx_xsrv.h"
#include "qrx_dbus.h"
#if !defined(__AROS__) && !defined(QRX_NO_HOST_SOCKETS)
#define QRX_HOST_SOCKETS 1
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <arpa/inet.h>
#endif
#if !defined(__AROS__) && !defined(QRX_NO_SYSV_SHM)
#define QRX_SYSV_SHM 1
#include <sys/ipc.h>
#include <sys/shm.h>
#endif
#ifdef __linux__
#include <sys/vfs.h>
#endif
#include <sys/statvfs.h>
#include "qrx64linux.h"

#define L_EPERM 1
#define L_ENOENT 2
#define L_EINTR 4
#define L_EIO 5
#define L_EBADF 9
#define L_ECHILD 10
#define L_EAGAIN 11
#define L_ENOMEM 12
#define L_EACCES 13
#define L_EFAULT 14
#define L_EEXIST 17
#define L_ENOTDIR 20
#define L_EISDIR 21
#define L_EINVAL 22
#define L_EMFILE 24
#define L_ENOTTY 25
#define L_ENOSPC 28
#define L_ESPIPE 29
#define L_EPIPE 32
#define L_ERANGE 34
#define L_ENAMETOOLONG 36
#define L_ENOSYS 38
#define L_ENOTEMPTY 39
#define L_ETIMEDOUT 110
#define L_ENOTSOCK 88
#define L_EDESTADDRREQ 89
#define L_EMSGSIZE 90
#define L_ENOPROTOOPT 92
#define L_EPROTONOSUPPORT 93
#define L_EOPNOTSUPP 95
#define L_EAFNOSUPPORT 97
#define L_EADDRINUSE 98
#define L_EADDRNOTAVAIL 99
#define L_ENETUNREACH 101
#define L_ECONNABORTED 103
#define L_ECONNRESET 104
#define L_ENOBUFS 105
#define L_EISCONN 106
#define L_ENOTCONN 107
#define L_ECONNREFUSED 111
#define L_EHOSTUNREACH 113
#define L_EALREADY 114
#define L_EINPROGRESS 115

#define LX_MAXFD 1024
#define LX_STACK_TOP  0x7FFFFFFFF000ull
#define LX_STACK_SIZE (8ull << 20)
#define LX_MMAP_BASE  0x7F0000000000ull
#define LX_EXEC_BIAS  0x555555554000ull
#define LX_INTERP_BIAS 0x7FFFF7DC0000ull

enum { F_FREE, F_HOST, F_DIR, F_NULL, F_EVENT, F_EPOLL, F_TIMER, F_SVC, F_LOOP };
typedef struct { int fd; uint32_t events; uint64_t data; uint64_t seen; short last; } l64epi;   /* EPOLLET: seen = the eventfd's writes when last reported; last = readiness last reported (host eventfds, timerfds) */
/* eventfd and epoll objects: shared by dup'ed descriptors */
typedef struct { int refs; uint64_t count; int sema; int n, cap; l64epi *v; uint64_t writes;   /* writes: eventfd writes so far (EPOLLET edges) */
    int t_mono; uint64_t t_next, t_iv; } l64obj;                       /* timerfd: clock, next expiry (ns of that clock, 0 = disarmed), interval */
typedef struct {
    int kind, hfd, cloexec, zero;
    int nbio;               /* host fd is non-blocking; a blocking guest read/write waits in the scheduler */
    int nonblock;           /* the guest asked for O_NONBLOCK */
    int sock;
    int acc;                /* O_ACCMODE as opened: 0 read, 1 write, 2 both */
    int passcred;
    int acc_host;           /* access mode unknown here (received with SCM_RIGHTS): ask the host */           /* SO_PASSCRED: recvmsg adds SCM_CREDENTIALS with the guest pid */
    int append;
    uint32_t seals;         /* memfd F_ADD_SEALS */
    char **vlist; int vn, vpos;  /* a directory made up here (/proc/<pid>/fd, task) */
    DIR *dir; char *path, *gpath;
    l64obj *obj;
    struct l64svc *svc;     /* F_SVC: an in-process service behind a Unix socket path (X11 display, D-Bus) */
    struct lend *loop;      /* F_LOOP: a pipe end or Unix socket inside the emulator (loop.inc) */
    struct l64sfile *sf; unsigned sgen;   /* F_HOST: the file's MAP_SHARED pages, if any (looked up at generation sgen) */
} l64file;
typedef struct l64resv { uint64_t a, b; struct l64resv *next; } l64resv;
enum { W_NONE, W_FUTEX, W_IO, W_SLEEP, W_CHILD, W_VFORK, W_SIGSUSPEND };
#define LX_IOW 64
typedef struct l64thr {
    x64cpu cpu;
    struct l64proc *proc;
    struct l64thr *next;
    int tid, dead;
    int in_wait, again, wait_kind, io_ready;
    uint64_t wait_nr, deadline;            /* deadline: monotonic ns, 0 = none; when the thread looks again */
    uint64_t udl;                          /* the waiting call's own deadline (its timeout), 0 = none */
    uint64_t fx_addr; uint32_t fx_bits; int fx_woken;
    int io_n; int io_fd[LX_IOW]; short io_ev[LX_IOW];
    uint64_t clear_tid;
    uint64_t sigmask, pending, saved_mask;  /* signals: bit (n - 1) for signal n */
    int have_saved_mask, vfork_wait;
    uint64_t ss_sp, ss_size; int ss_flags;  /* sigaltstack */
    struct { uint64_t nr, a1, a2, a3, r; } ring[16]; unsigned ring_n;   /* last calls, for fault reports */
} l64thr;
#define LX_NORET 0x8000000000000002ull     /* the handler set every register itself (rt_sigreturn, execve) */
#define LX_BLOCK 0x8000000000000001ull     /* a handler's "wait and run me again" */
#define LX_SLICE 1000000u
typedef struct { uint64_t handler, flags, restorer, mask; } l64sigact;
typedef struct l64proc {
    struct l64proc *next, *parent;          /* all processes of the session */
    int pid, zombie, wstatus;               /* wstatus: Linux wait status once it ended */
    l64thr *vfork_parent;                   /* a vfork child releases this thread at execve/exit */
    l64sigact sa[65];
    uint64_t pending;                       /* process-directed signals */
    uint64_t alarm_at, alarm_every;         /* ITIMER_REAL: monotonic ns */
    l64thr *threads, *cur;
    int next_tid, nthreads;
    const lx64opts *o;
    l64file fd[LX_MAXFD];
    char cwd[1024], exe[1024];
    uint64_t brk_base, brk_cur, mmap_next;
    l64resv *resv;
    int exited, status;
    uint32_t umask_v;
    uint64_t tid_addr;
    char *cmdline, *environ_, *auxv; size_t cmdline_n, environ_n, auxv_n;   /* for /proc */
} l64proc;
#define PCPU(p) (&(p)->cur->cpu)
static l64proc *g_procs;                 /* every process of the session, the first one first */
#ifdef __AROS__
/* AROS deletes a file that is still open, and its descriptors stop working; Linux programs delete
 * open files and go on using them. Here a file deleted while open goes when its last descriptor
 * closes (each F_HOST file keeps its host path in path). */
static char *g_unlinked[256];
static int host_path_open(const char *hp)
{
    l64proc *q;
    int i;
    for (q = g_procs; q; q = q->next) for (i = 0; i < LX_MAXFD; i++)
        if (q->fd[i].kind == F_HOST && q->fd[i].path && !strcmp(q->fd[i].path, hp)) return 1;
    return 0;
}
static int host_unlink(const char *hp)
{
    int i;
    if (!host_path_open(hp)) return unlink(hp);
    for (i = 0; i < 256; i++) if (g_unlinked[i] && !strcmp(g_unlinked[i], hp)) return 0;
    for (i = 0; i < 256; i++) if (!g_unlinked[i]) { g_unlinked[i] = strdup(hp); return 0; }
    return unlink(hp);
}
static void host_closed(const char *hp)
{
    int i;
    for (i = 0; i < 256; i++) if (g_unlinked[i] && !strcmp(g_unlinked[i], hp)) {
        if (host_path_open(hp)) return;
        unlink(hp); free(g_unlinked[i]); g_unlinked[i] = NULL; return;
    }
}
#else
#define host_unlink(hp) unlink(hp)
#endif
static int g_next_pid = 1000;
static l64proc *g_procs_fwd(void) { return g_procs; }
static l64proc *proc_by_pid(int pid);

#define NEG(e) ((uint64_t)-(int64_t)(e))
static int lerr(int e)
{
    switch (e) {
    case EPERM: return L_EPERM; case ENOENT: return L_ENOENT; case EINTR: return L_EINTR; case EBADF: return L_EBADF;
    case EAGAIN: return L_EAGAIN; case ENOMEM: return L_ENOMEM; case EACCES: return L_EACCES; case EEXIST: return L_EEXIST;
    case ENOTDIR: return L_ENOTDIR; case EISDIR: return L_EISDIR; case EINVAL: return L_EINVAL; case EMFILE: return L_EMFILE;
    case ENOSPC: return L_ENOSPC; case EPIPE: return L_EPIPE; case ERANGE: return L_ERANGE;
#ifdef ENOTTY
    case ENOTTY: return L_ENOTTY;
#endif
#ifdef ESPIPE
    case ESPIPE: return L_ESPIPE;
#endif
#ifdef ENAMETOOLONG
    case ENAMETOOLONG: return L_ENAMETOOLONG;
#endif
#ifdef ENOTEMPTY
    case ENOTEMPTY: return L_ENOTEMPTY;
#endif
#ifdef ENOTSOCK
    case ENOTSOCK: return L_ENOTSOCK;
#endif
#ifdef EINPROGRESS
    case EINPROGRESS: return L_EINPROGRESS;
    case EALREADY: return L_EALREADY;
    case ECONNREFUSED: return L_ECONNREFUSED;
    case ECONNRESET: return L_ECONNRESET;
    case ENOTCONN: return L_ENOTCONN;
    case EISCONN: return L_EISCONN;
    case EADDRINUSE: return L_EADDRINUSE;
    case EADDRNOTAVAIL: return L_EADDRNOTAVAIL;
    case ENETUNREACH: return L_ENETUNREACH;
    case EHOSTUNREACH: return L_EHOSTUNREACH;
    case ETIMEDOUT: return L_ETIMEDOUT;
    case EAFNOSUPPORT: return L_EAFNOSUPPORT;
    case EOPNOTSUPP: return L_EOPNOTSUPP;
    case EPROTONOSUPPORT: return L_EPROTONOSUPPORT;
    case EMSGSIZE: return L_EMSGSIZE;
    case ENOBUFS: return L_ENOBUFS;
    case ECONNABORTED: return L_ECONNABORTED;
    case EDESTADDRREQ: return L_EDESTADDRREQ;
    case ENOPROTOOPT: return L_ENOPROTOOPT;
#endif
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK: return L_EAGAIN;
#endif
    default: return L_EIO;
    }
}
#define HERR() NEG(lerr(errno))

/* ---------------------------------------------------------------- paths */
static int gstr(l64proc *p, uint64_t a, char *buf, size_t n)
{
    size_t i;
    if (!a) return 0;
    for (i = 0; i + 1 < n; i++) {
        uint8_t *h = x64_host_ptr(PCPU(p), a + i);
        if (!h) return 0;
        buf[i] = (char)*h;
        if (!buf[i]) return 1;
    }
    buf[n - 1] = 0;
    return 1;
}
static void normalize(char *out, size_t n, const char *cwd, const char *path)
{
    char tmp[2048], *seg, *save = NULL;
    size_t len = 0;
    if (path[0] == '/') snprintf(tmp, sizeof(tmp), "%s", path);
    else snprintf(tmp, sizeof(tmp), "%s/%s", cwd, path);
    out[0] = 0;
    for (seg = strtok_r(tmp, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!strcmp(seg, ".")) continue;
        if (!strcmp(seg, "..")) { char *s = strrchr(out, '/'); if (s) { *s = 0; len = (size_t)(s - out); } continue; }
        if (len + strlen(seg) + 2 >= n) break;
        out[len++] = '/'; strcpy(out + len, seg); len += strlen(seg);
    }
    if (!out[0]) strcpy(out, "/");
}
static void guest_to_host(const lx64opts *o, const char *ab, char *h, size_t n)
{
#ifdef __AROS__
    if (o->root && o->root[0]) {
        size_t L = strlen(o->root);
        if (!ab[1]) snprintf(h, n, "%s", o->root);
        else if (o->root[L - 1] == ':' || o->root[L - 1] == '/') snprintf(h, n, "%s%s", o->root, ab + 1);
        else snprintf(h, n, "%s/%s", o->root, ab + 1);
        return;
    }
    {
        const char *v = ab + 1, *sl = strchr(v, '/');
        if (!*v) { snprintf(h, n, "SYS:"); return; }
        if (!sl) snprintf(h, n, "%s:", v);
        else snprintf(h, n, "%.*s:%s", (int)(sl - v), v, sl + 1);
    }
#else
    if (o->root && o->root[0]) snprintf(h, n, "%s%s", o->root, strcmp(ab, "/") ? ab : "/");
    else snprintf(h, n, "%s", ab);
#endif
}
static void hostpath(l64proc *p, const char *g, char *h, size_t n)
{
    char ab[1536];
    normalize(ab, sizeof(ab), p->cwd, g);
    if (!strcmp(ab, "/proc/self/exe")) normalize(ab, sizeof(ab), "/", p->exe);
    guest_to_host(p->o, ab, h, n);
}
#ifdef __AROS__
/* symbolic links on AROS are small files (aros_compat.c): a host path whose file is one becomes the
 * host path of its target, up to 8 links deep; st is the file's stat, updated */
static int link_target(const struct stat *st, const char *hp, char *t, size_t n)
{
    int k;
    if (!S_ISREG(st->st_mode) || st->st_size < 15 || st->st_size > 1100) return -1;
    if ((k = qrx_link_read(hp, t, n - 1)) < 0) return -1;
    t[k] = 0;
    return k;
}
static int link_follow(l64proc *p, const char *g, char *hp, size_t n, struct stat *st)
{
    char ab[1536], t[1100], nx[1536];
    int depth;
    normalize(ab, sizeof ab, p->cwd, g);
    for (depth = 0; depth < 8; depth++) {
        if (link_target(st, hp, t, sizeof t) < 0) return 0;
        if (t[0] == '/') snprintf(nx, sizeof nx, "%s", t);
        else { char *sl = strrchr(ab, '/'); snprintf(nx, sizeof nx, "%.*s/%s", sl ? (int)(sl - ab) : 0, ab, t); }
        normalize(ab, sizeof ab, "/", nx);
        guest_to_host(p->o, ab, hp, n);
        if (stat(hp, st)) return -1;
    }
    errno = ELOOP;
    return -1;
}
/* stat (follow) or lstat of a host path: links as above */
static int stat_follow(l64proc *p, const char *g, char *hp, size_t n, struct stat *st, int follow)
{
    char t[1100];
    if (stat(hp, st)) return -1;
    if (follow) return link_follow(p, g, hp, n, st);
    if (link_target(st, hp, t, sizeof t) >= 0) { st->st_mode = S_IFLNK | 0777; st->st_size = (off_t)strlen(t); }
    return 0;
}
#endif

/* ---------------------------------------------------------------- files */
static int falloc(l64proc *p, int from)
{
    int i;
    for (i = from; i < LX_MAXFD; i++) if (p->fd[i].kind == F_FREE) return i;
    return -1;
}
/* ---- in-process services behind Unix socket paths: the X11 display (QRX64_X11=1, always on AROS; DISPLAY=:N
 * reaches /tmp/.X11-unix/XN) and a D-Bus session bus (QRX64_DBUS=1, always on AROS; the guest's
 * DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/qrx-dbus-session). A connect to such a path gets the service
 * instead of a host socket; it answers in the same call, so reads after a request find the reply. */
enum { SVC_NONE, SVC_X11, SVC_DBUS };
typedef struct l64svc { int refs, kind; void *p; } l64svc;
static void svc_drop(l64svc *s)
{
    if (--s->refs > 0) return;
    if (s->kind == SVC_X11 && s->p) qxs_free((qxs *)s->p);
    if (s->kind == SVC_DBUS && s->p) qdb_free((qdb *)s->p);
    free(s);
}
static int svc_on(const char *var)
{
#ifdef __AROS__
    (void)var; return 1;
#else
    const char *e = getenv(var); return e && *e && strcmp(e, "0");
#endif
}
static const char *svc_dbus_path(void) { const char *e = getenv("QRX64_DBUS_PATH"); return e && *e ? e : "/tmp/qrx-dbus-session"; }
static int svc_for_path(const char *path)
{
    if (!strncmp(path, "/tmp/.X11-unix/X", 16) && path[16] >= '0' && path[16] <= '9' && svc_on("QRX64_X11")) return SVC_X11;
    if (!strcmp(path, svc_dbus_path()) && svc_on("QRX64_DBUS")) return SVC_DBUS;
    return SVC_NONE;
}
static int svc_write(l64svc *s, const void *d, size_t n)
{
    if (!s->p) return -1;
    return s->kind == SVC_X11 ? qxs_write((qxs *)s->p, d, n) : qdb_write((qdb *)s->p, d, n);
}
static int svc_read(l64svc *s, void *d, size_t n)
{
    if (!s->p) return 0;
    return s->kind == SVC_X11 ? qxs_read((qxs *)s->p, d, n) : qdb_read((qdb *)s->p, d, n);
}
static int svc_ready(l64svc *s)
{
    if (!s->p) return 0;
    if (s->kind == SVC_X11) return qxs_ready((qxs *)s->p);
    return qdb_ready((qdb *)s->p);
}
/* random bytes for getrandom and /dev/urandom: the host kernel's on Linux hosts; elsewhere (AROS has no
 * secure source) a xorshift generator stirred with the clock - not good enough for keys, said here */
static void qrx_random(uint8_t *b, size_t n)
{
#ifdef __linux__
    static int fd = -2;
    if (fd == -2) fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    while (n && fd >= 0) { ssize_t r = read(fd, b, n); if (r <= 0) break; b += r; n -= (size_t)r; }
#endif
    if (n) {
        static uint64_t st;
        struct timespec ts; size_t i;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        st ^= (uint64_t)ts.tv_nsec * 0x9E3779B97F4A7C15ull ^ (uint64_t)ts.tv_sec ^ (uint64_t)(uintptr_t)b;
        if (!st) st = 0x2545F4914F6CDD1Dull;
        for (i = 0; i < n; i++) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; b[i] = (uint8_t)(st >> 24); }
    }
}
static l64file *fget(l64proc *p, uint64_t fd) { fd = (uint32_t)fd; return fd < LX_MAXFD && p->fd[fd].kind != F_FREE ? &p->fd[fd] : NULL; }   /* fds are C ints: the kernel ignores the upper half */
static void lend_drop(struct lend *e);
static void lend_ref(struct lend *e);
static int lend_is_sock(const struct lend *e);
static void fclose_(l64file *f)
{
    if (f->loop) lend_drop(f->loop);
    if (f->kind == F_HOST && f->hfd > 2) close(f->hfd);
    if (f->dir) closedir(f->dir);
    if (f->obj && !--f->obj->refs) { free(f->obj->v); free(f->obj); }
    if (f->svc) svc_drop(f->svc);
#ifdef __AROS__
    if (f->kind != F_HOST)
#endif
    free(f->path);
    free(f->gpath);
    if (f->vlist) { int i; for (i = 0; i < f->vn; i++) free(f->vlist[i]); free(f->vlist); }
#ifdef __AROS__
    if (f->kind == F_HOST && f->path) { char *hp = f->path; memset(f, 0, sizeof(*f)); host_closed(hp); free(hp); return; }
#endif
    memset(f, 0, sizeof(*f));
}

#ifdef QRX_HOST_SOCKETS
static void cred_sent(struct l64proc *p, int hfd);
#endif
/* ---------------------------------------------------------------- waiting */
static uint64_t now_ns(int mono);
static void kick_io(l64proc *p)                 /* an in-process object changed: pollers look again */
{
    l64thr *t;
    for (t = p->threads; t; t = t->next) if (t->wait_kind == W_IO) t->io_ready = 1;
}
/* deadline of a waiting call: set on the first try, kept when it runs again. Waits on objects inside
 * the emulator may bring the wake-up (deadline) forward to look again; only udl is the call's timeout. */
static uint64_t wait_deadline(l64thr *t, int64_t timeout_ns)
{
    if (!t->again) t->udl = timeout_ns < 0 ? 0 : now_ns(1) + (uint64_t)timeout_ns;
    return t->deadline = t->udl;
}
static int timed_out(l64thr *t) { return t->again && t->udl && now_ns(1) >= t->udl; }
static void io_add(l64thr *t, int hfd, short ev)
{
    if (t->io_n < LX_IOW) { t->io_fd[t->io_n] = hfd; t->io_ev[t->io_n] = ev; t->io_n++; }
}
static uint64_t block_io(l64thr *t) { t->wait_kind = W_IO; t->io_ready = 0; return LX_BLOCK; }
static int host_ready(int hfd, short ev)
{
    struct pollfd q;
    q.fd = hfd; q.events = ev; q.revents = 0;
    return poll(&q, 1, 0) > 0 ? q.revents : 0;
}
static void set_host_nonblock(int hfd)
{
    int fl = fcntl(hfd, F_GETFL);
    if (fl >= 0) fcntl(hfd, F_SETFL, fl | O_NONBLOCK);
}
/* timerfd: the expirations since the last read, the timer moved on past them */
static uint64_t timer_take(l64obj *o)
{
    uint64_t now = now_ns(o->t_mono), n;
    if (!o->t_next || now < o->t_next) return 0;
    if (!o->t_iv) { o->t_next = 0; return 1; }
    n = 1 + (now - o->t_next) / o->t_iv;
    o->t_next += n * o->t_iv;
    return n;
}
static int timer_due(const l64obj *o) { return o->t_next && now_ns(o->t_mono) >= o->t_next; }
/* a thread waiting on a timer: its deadline no later than the expiry (in monotonic time) */
static void timer_deadline(l64thr *t, const l64obj *o)
{
    uint64_t at;
    if (!o->t_next) return;
    at = o->t_mono ? o->t_next : now_ns(1) + (o->t_next > now_ns(0) ? o->t_next - now_ns(0) : 0);
    if (!t->deadline || at < t->deadline) t->deadline = at;
}
static uint64_t timer_read(l64proc *p, l64file *f, uint64_t buf, uint64_t n)
{
    uint64_t k;
    if (n < 8) return NEG(L_EINVAL);
    if (!(k = timer_take(f->obj))) {
        if (f->nonblock) return NEG(L_EAGAIN);
        wait_deadline(p->cur, -1); timer_deadline(p->cur, f->obj);
        p->cur->wait_kind = W_IO; p->cur->io_ready = 0;
        return LX_BLOCK;
    }
    x64_wr64(PCPU(p), buf, k);
    return 8;
}
static uint64_t event_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr)
{
    l64obj *o = f->obj;
    if (n < 8) return NEG(L_EINVAL);
    if (wr) {
        uint64_t v = x64_rd64(PCPU(p), buf);
        if (v == ~0ull) return NEG(L_EINVAL);
        o->count += v; o->writes++;
        kick_io(p);
        return 8;
    }
    if (!o->count) {
        if (f->nonblock) return NEG(L_EAGAIN);
        return block_io(p->cur);
    }
    if (o->sema) { x64_wr64(PCPU(p), buf, 1); o->count--; }
    else { x64_wr64(PCPU(p), buf, o->count); o->count = 0; }
    kick_io(p);
    return 8;
}
/* a second descriptor for the same open file: everything owned is copied or referenced */
static void fd_clone(l64file *g, const l64file *f)
{
    *g = *f;
    g->path = f->path ? strdup(f->path) : NULL;
    g->gpath = f->gpath ? strdup(f->gpath) : NULL;
    g->vlist = NULL;
    if (f->vlist) { int k; g->vlist = (char **)calloc((size_t)f->vn + 1, sizeof(char *)); for (k = 0; k < f->vn; k++) g->vlist[k] = strdup(f->vlist[k]); }
    if (f->obj) f->obj->refs++;
    if (f->svc) f->svc->refs++;
    if (f->loop) lend_ref(f->loop);
    if (f->kind == F_HOST) g->hfd = f->hfd > 2 ? dup(f->hfd) : f->hfd;
    g->dir = f->kind == F_DIR && f->path ? opendir(f->path) : NULL;
}
/* F_GETFL as Linux reports it: the access mode of a host file from the host itself */
static uint64_t getfl(const l64file *f)
{
    int acc = f->acc, app = f->append;
    if (f->kind == F_DIR) return 0300000u;
    if (f->kind == F_HOST && f->acc_host) {
        int hfl = fcntl(f->hfd, F_GETFL);
        if (hfl >= 0) { acc = (hfl & O_ACCMODE) == O_RDONLY ? 0 : (hfl & O_ACCMODE) == O_WRONLY ? 1 : 2; app = (hfl & O_APPEND) != 0; }
    }
    return (uint64_t)(acc | (app ? 02000 : 0) | (f->nonblock ? 04000 : 0) | 0100000);
}
static uint32_t lmode(const struct stat *st)
{
    uint32_t m = (uint32_t)st->st_mode & 07777u;
    if (S_ISDIR(st->st_mode)) m |= 0040000u;
    else if (S_ISREG(st->st_mode)) m |= 0100000u;
#ifdef S_ISLNK
    else if (S_ISLNK(st->st_mode)) m |= 0120000u;
#endif
    else if (S_ISCHR(st->st_mode)) m |= 0020000u;
#ifdef S_ISFIFO
    else if (S_ISFIFO(st->st_mode)) m |= 0010000u;
#endif
#ifdef S_ISSOCK
    else if (S_ISSOCK(st->st_mode)) m |= 0140000u;      /* wine checks its server socket */
#endif
#ifdef S_ISBLK
    else if (S_ISBLK(st->st_mode)) m |= 0060000u;
#endif
    else m |= 0100000u;
    return m;
}
static void wle(uint8_t *b, unsigned o, uint64_t v, int n) { int i; for (i = 0; i < n; i++) b[o + i] = (uint8_t)(v >> (8 * i)); }
/* struct stat of x86-64 Linux: 144 bytes */
static void put_stat(l64proc *p, uint64_t a, const struct stat *st)
{
    uint8_t b[144];
    memset(b, 0, sizeof(b));
    wle(b, 0, (uint64_t)st->st_dev, 8); wle(b, 8, (uint64_t)st->st_ino, 8); wle(b, 16, (uint64_t)st->st_nlink, 8);
    wle(b, 24, lmode(st), 4); wle(b, 28, st->st_uid, 4); wle(b, 32, st->st_gid, 4);
    wle(b, 48, (uint64_t)st->st_size, 8); wle(b, 56, 4096, 8); wle(b, 64, ((uint64_t)st->st_size + 511) / 512, 8);
    wle(b, 72, (uint64_t)(int64_t)st->st_atime, 8); wle(b, 88, (uint64_t)(int64_t)st->st_mtime, 8); wle(b, 104, (uint64_t)(int64_t)st->st_ctime, 8);
    x64_write_mem(PCPU(p), a, b, sizeof(b));
}
static void put_statx(l64proc *p, uint64_t a, const struct stat *st)
{
    uint8_t b[256];
    memset(b, 0, sizeof(b));
    wle(b, 0, 0x7FFu, 4); wle(b, 4, 4096, 4); wle(b, 16, st->st_nlink, 4); wle(b, 20, st->st_uid, 4); wle(b, 24, st->st_gid, 4);
    wle(b, 28, lmode(st), 2); wle(b, 32, (uint64_t)st->st_ino, 8); wle(b, 40, (uint64_t)st->st_size, 8);
    wle(b, 48, ((uint64_t)st->st_size + 511) / 512, 8);
    wle(b, 64, (uint64_t)(int64_t)st->st_atime, 8); wle(b, 80, (uint64_t)(int64_t)st->st_mtime, 8);
    wle(b, 96, (uint64_t)(int64_t)st->st_ctime, 8); wle(b, 112, (uint64_t)(int64_t)st->st_mtime, 8);
    wle(b, 136, (uint64_t)(st->st_dev >> 8), 4); wle(b, 140, (uint64_t)(st->st_dev & 0xFF), 4);
    x64_write_mem(PCPU(p), a, b, sizeof(b));
}
/* ---------------------------------------------------------------- /proc */
static l64proc *g_procs_fwd(void);
static l64proc *proc_by_pid(int pid);
/* a file with made-up contents: an unlinked temporary file, so read/lseek/fstat/mmap just work */
#ifdef __AROS__
static char g_tmpname[64];                          /* the last temporary file made */
#endif
static int tmp_with(const char *data, size_t n)
{
    char tmpl[64];
    int hf;
#ifdef __AROS__
    snprintf(tmpl, sizeof tmpl, "T:qrx-proc-XXXXXX");
#else
    snprintf(tmpl, sizeof tmpl, "/tmp/qrx-proc-XXXXXX");
#endif
    if ((hf = mkstemp(tmpl)) < 0) return -1;
#ifdef __AROS__
    snprintf(g_tmpname, sizeof g_tmpname, "%s", tmpl);      /* deleted when closed: see host_unlink */
#else
    unlink(tmpl);
#endif
    if (n && write(hf, data, n) != (ssize_t)n) { close(hf); return -1; }
    lseek(hf, 0, SEEK_SET);
    return hf;
}
typedef struct { char *b; size_t n, cap; } l64sb;
static void sbf(l64sb *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void sbf(l64sb *s, const char *fmt, ...)
{
    va_list ap; int k;
    if (s->cap - s->n < 512) { size_t nc = s->cap ? s->cap * 2 : 4096; char *nb = (char *)realloc(s->b, nc); if (!nb) return; s->b = nb; s->cap = nc; }
    va_start(ap, fmt); k = vsnprintf(s->b + s->n, s->cap - s->n, fmt, ap); va_end(ap);
    if (k > 0) s->n += (size_t)k < s->cap - s->n ? (size_t)k : s->cap - s->n - 1;
}
static void proc_maps(l64proc *q, l64sb *sb)
{
    x64mem *m = q->threads ? q->threads->cpu.mem : NULL;
    unsigned i, j, k;
    uint64_t run = 0, runend = 0; int runw = -1;
    l64resv *r;
    if (!m) return;
    for (i = 0; i < X64_L1; i++) if (m->l1[i]) for (j = 0; j < X64_L2; j++) if (m->l1[i][j]) for (k = 0; k < X64_L3; k++) {
        x86page *t = &m->l1[i][j][k];
        uint64_t a = ((uint64_t)i << 36) | ((uint64_t)j << 24) | ((uint64_t)k << 12);
        int w = t->mem ? (int)(t->flags & X86_PG_W) : -1;
        if (w >= 0 && w == runw && a == runend) { runend += X86_PAGE_SIZE; continue; }
        if (runw >= 0) sbf(sb, "%012llx-%012llx %s 00000000 00:00 0%s\n", (unsigned long long)run, (unsigned long long)runend, runw ? "rw-p" : "r-xp",
                           run <= LX_STACK_TOP - 4096 && runend >= LX_STACK_TOP - 4096 ? "                          [stack]" : "");
        runw = w; run = a; runend = a + X86_PAGE_SIZE;
    }
    if (runw >= 0) sbf(sb, "%012llx-%012llx %s 00000000 00:00 0%s\n", (unsigned long long)run, (unsigned long long)runend, runw ? "rw-p" : "r-xp",
                       runend >= LX_STACK_TOP - 4096 && run <= LX_STACK_TOP - 4096 ? "                          [stack]" : "");
    for (r = q->resv; r; r = r->next) sbf(sb, "%012llx-%012llx ---p 00000000 00:00 0\n", (unsigned long long)r->a, (unsigned long long)r->b);
}
static uint64_t proc_pages(l64proc *q)
{
    x64mem *m = q->threads ? q->threads->cpu.mem : NULL;
    unsigned i, j, k; uint64_t n = 0;
    if (!m) return 0;
    for (i = 0; i < X64_L1; i++) if (m->l1[i]) for (j = 0; j < X64_L2; j++) if (m->l1[i][j]) for (k = 0; k < X64_L3; k++) if (m->l1[i][j][k].mem) n++;
    return n;
}
static const char *comm_of(l64proc *q) { const char *b = strrchr(q->exe, '/'); return b ? b + 1 : q->exe; }
/* /proc/... opened by a guest: -1 not ours (the host's /proc file then), else a guest fd or -errno */
static int64_t proc_open(l64proc *p, const char *ab, uint64_t fl, int fd)
{
    char path[1536], rest[1536];
    const char *s;
    l64proc *q = p;
    l64sb sb = { NULL, 0, 0 };
    int pid = p->pid, tid = p->cur->tid, hf = -1, n;
    if (strncmp(ab, "/proc/", 6)) return -1;
    s = ab + 6;
    if (!strncmp(s, "self", 4) && (!s[4] || s[4] == '/')) s += 4;
    else if (!strncmp(s, "thread-self", 11) && (!s[11] || s[11] == '/')) { snprintf(rest, sizeof rest, "/task/%d%s", tid, s + 11); snprintf(path, sizeof path, "%s", rest); s = path; goto have; }
    else if (*s >= '0' && *s <= '9') { pid = (int)strtol(s, (char **)&s, 10); if (!(q = proc_by_pid(pid))) return -(int64_t)L_ENOENT; }
    else {
        if (!strcmp(s, "cpuinfo")) {
            int c;
            for (c = 0; c < 1; c++) sbf(&sb, "processor\t: %d\nvendor_id\t: GenuineIntel\ncpu family\t: 6\nmodel\t\t: 15\nmodel name\t: QRX86-64 Virtual CPU (SSE3/SSSE3)\nstepping\t: 6\ncpu MHz\t\t: 1000.000\ncache size\t: 4096 KB\nphysical id\t: 0\nsiblings\t: 1\ncore id\t\t: 0\ncpu cores\t: 1\nfpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: 1\nwp\t\t: yes\nflags\t\t: fpu tsc cx8 cmov clflush mmx fxsr sse sse2 syscall nx lm pni ssse3 cx16 lahf_lm\nbogomips\t: 2000.00\nclflush size\t: 64\naddress sizes\t: 39 bits physical, 48 bits virtual\n\n", c);
            goto file;
        }
        return -1;                                                 /* meminfo, stat, uptime, sys/...: the host's */
    }
    snprintf(path, sizeof path, "%s", s);
    s = path;
have:
    if (!*s || !strcmp(s, "/")) {                                  /* /proc/<pid> itself: a directory */
        p->fd[fd].kind = F_DIR; p->fd[fd].gpath = strdup(ab); p->fd[fd].vlist = (char **)calloc(16, sizeof(char *));
        { static const char *e[] = { ".", "..", "fd", "task", "maps", "status", "stat", "statm", "cmdline", "comm", "exe", "auxv", "environ" };
          for (n = 0; n < 13; n++) p->fd[fd].vlist[n] = strdup(e[n]); p->fd[fd].vn = 13; }
        return fd;
    }
    if (!strcmp(s, "/fd") || !strcmp(s, "/fd/") || !strcmp(s, "/task") || !strcmp(s, "/task/")) {
        int task = s[1] == 't', cap = 8, k = 2, i;
        char **v = (char **)calloc((size_t)cap, sizeof(char *)), num[24];
        l64thr *x;
        v[0] = strdup("."); v[1] = strdup("..");
        if (task) { for (x = q->threads; x; x = x->next) if (!x->dead) { if (k + 1 >= cap) v = (char **)realloc(v, sizeof(char *) * (size_t)(cap *= 2)); snprintf(num, sizeof num, "%d", x->tid); v[k++] = strdup(num); } }
        else for (i = 0; i < LX_MAXFD; i++) if (q->fd[i].kind || (q == p && i == fd)) { if (k + 1 >= cap) v = (char **)realloc(v, sizeof(char *) * (size_t)(cap *= 2)); snprintf(num, sizeof num, "%d", i); v[k++] = strdup(num); }
        p->fd[fd].kind = F_DIR; p->fd[fd].gpath = strdup(ab); p->fd[fd].vlist = v; p->fd[fd].vn = k;
        return fd;
    }
    if (!strncmp(s, "/fd/", 4)) {                                  /* open the file behind a descriptor again */
        int g = atoi(s + 4);
        l64file *f = g >= 0 && g < LX_MAXFD && q->fd[g].kind ? &q->fd[g] : NULL;
        int acc = (int)(fl & 3);
        if (!f) return -(int64_t)L_ENOENT;
        {   int keep = f->kind == F_HOST ? f->hfd : -1;
            fd_clone(&p->fd[fd], f);
            if (keep >= 0 && p->fd[fd].hfd > 2) close(p->fd[fd].hfd);   /* reopened below instead */
            p->fd[fd].hfd = keep; }
        p->fd[fd].cloexec = (fl & 02000000u) != 0;
        if (f->kind == F_HOST) {
            int nh = -1;
#ifdef __linux__
            char hp[64];
            snprintf(hp, sizeof hp, "/proc/self/fd/%d", f->hfd);
            if (!f->sock) nh = open(hp, acc == 0 ? O_RDONLY : acc == 1 ? O_WRONLY : O_RDWR);
#endif
            if (nh < 0) nh = f->hfd > 2 ? dup(f->hfd) : f->hfd;
            if (nh < 0) { memset(&p->fd[fd], 0, sizeof p->fd[fd]); return -(int64_t)lerr(errno); }
            p->fd[fd].hfd = nh;
            p->fd[fd].acc = acc;
        }
        return fd;
    }
    if (!strncmp(s, "/task/", 6)) {                                /* /proc/<pid>/task/<tid>/...: the process' own files */
        const char *t = strchr(s + 6, '/');
        snprintf(rest, sizeof rest, "/proc/%d%s", q->pid, t ? t : "");
        return proc_open(p, rest, fl, fd);
    }
    if (!strcmp(s, "/maps") || !strcmp(s, "/smaps")) proc_maps(q, &sb);
    else if (!strcmp(s, "/status")) {
        l64thr *x; int nt = 0;
        uint64_t kb = proc_pages(q) * 4;
        for (x = q->threads; x; x = x->next) if (!x->dead) nt++;
        sbf(&sb, "Name:\t%.15s\nUmask:\t%04o\nState:\tR (running)\nTgid:\t%d\nNgid:\t0\nPid:\t%d\nPPid:\t%d\nTracerPid:\t0\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\nFDSize:\t%d\nGroups:\t\nVmPeak:\t%8llu kB\nVmSize:\t%8llu kB\nVmRSS:\t%8llu kB\nVmData:\t%8llu kB\nVmStk:\t     132 kB\nThreads:\t%d\nSigQ:\t0/63432\nSigPnd:\t0000000000000000\nShdPnd:\t%016llx\nSigBlk:\t%016llx\nSigIgn:\t0000000000000000\nSigCgt:\t0000000000000000\nCapInh:\t0000000000000000\nCapPrm:\t0000000000000000\nCapEff:\t0000000000000000\nSeccomp:\t0\nCpus_allowed_list:\t0\nvoluntary_ctxt_switches:\t1\nnonvoluntary_ctxt_switches:\t1\n",
            comm_of(q), q->umask_v, q->pid, q->pid, q->parent ? q->parent->pid : 1, (unsigned)getuid(), (unsigned)getuid(), (unsigned)getuid(), (unsigned)getuid(),
            (unsigned)getgid(), (unsigned)getgid(), (unsigned)getgid(), (unsigned)getgid(), LX_MAXFD, (unsigned long long)kb, (unsigned long long)kb, (unsigned long long)kb, (unsigned long long)kb, nt,
            (unsigned long long)q->pending, (unsigned long long)(q->threads ? q->threads->sigmask : 0));
    } else if (!strcmp(s, "/stat")) {
        l64thr *x; int nt = 0;
        for (x = q->threads; x; x = x->next) if (!x->dead) nt++;
        sbf(&sb, "%d (%.15s) R %d %d %d 0 -1 4194304 0 0 0 0 0 0 0 0 20 0 %d 0 1 %llu %llu 18446744073709551615 0 0 %llu 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
            q->pid, comm_of(q), q->parent ? q->parent->pid : 1, g_procs_fwd()->pid, g_procs_fwd()->pid, nt, (unsigned long long)(proc_pages(q) * 4096), (unsigned long long)proc_pages(q),
            (unsigned long long)(LX_STACK_TOP - 4096));
    } else if (!strcmp(s, "/statm")) { uint64_t n2 = proc_pages(q); sbf(&sb, "%llu %llu 0 0 0 %llu 0\n", (unsigned long long)n2, (unsigned long long)n2, (unsigned long long)n2); }
    else if (!strcmp(s, "/comm")) sbf(&sb, "%.15s\n", comm_of(q));
    else if (!strcmp(s, "/cmdline") || !strcmp(s, "/environ") || !strcmp(s, "/auxv")) {
        const char *d = s[1] == 'c' ? q->cmdline : s[1] == 'e' ? q->environ_ : q->auxv;
        size_t dn = s[1] == 'c' ? q->cmdline_n : s[1] == 'e' ? q->environ_n : q->auxv_n;
        hf = tmp_with(d ? d : "", d ? dn : 0);
        goto fdhave;
    }
    else if (!strcmp(s, "/oom_score_adj") || !strcmp(s, "/oom_adj") || !strcmp(s, "/timerslack_ns") || !strcmp(s, "/setgroups") || !strcmp(s, "/uid_map") || !strcmp(s, "/gid_map")) {
        if (fl & 3) { p->fd[fd].kind = F_NULL; p->fd[fd].acc = (int)(fl & 3); return fd; }
        sbf(&sb, "0\n");
    }
    else if (!strcmp(s, "/limits")) sbf(&sb, "Limit                     Soft Limit           Hard Limit           Units     \nMax open files            %d                 %d                 files     \nMax stack size            8388608              unlimited            bytes     \n", LX_MAXFD, LX_MAXFD);
    else if (!strcmp(s, "/mountinfo") || !strcmp(s, "/mounts")) sbf(&sb, "%s", s[2] == 'o' && s[6] == 'i' ? "1 0 0:1 / / rw - rootfs rootfs rw\n" : "rootfs / rootfs rw 0 0\n");
    else if (!strcmp(s, "/cgroup")) sbf(&sb, "0::/\n");
    else if (!strcmp(s, "/exe")) return -1;
    else return -(int64_t)L_ENOENT;
file:
    hf = tmp_with(sb.b ? sb.b : "", sb.n);
fdhave:
    free(sb.b);
    if (hf < 0) return -(int64_t)L_EIO;
    p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hf; p->fd[fd].acc = 0; p->fd[fd].gpath = strdup(ab);
#ifdef __AROS__
    if (g_tmpname[0]) { p->fd[fd].path = strdup(g_tmpname); host_unlink(g_tmpname); g_tmpname[0] = 0; }
#endif
    p->fd[fd].cloexec = (fl & 02000000u) != 0;
    return fd;
}

static uint64_t do_open(l64proc *p, const char *g, uint64_t fl, uint64_t mode)
{
    char hp[1600], ab[1536];
    struct stat st;
    int hfl, hf, fd;
    normalize(ab, sizeof(ab), p->cwd, g);
    fd = falloc(p, 0);
    if (fd < 0) return NEG(L_EMFILE);
    if (!strcmp(ab, "/dev/null") || !strcmp(ab, "/dev/zero")) { p->fd[fd].kind = F_NULL; p->fd[fd].zero = ab[5] == 'z'; return (uint64_t)fd; }
    if (!strcmp(ab, "/dev/urandom") || !strcmp(ab, "/dev/random")) { p->fd[fd].kind = F_NULL; p->fd[fd].zero = 2; return (uint64_t)fd; }
    if (!strncmp(ab, "/proc/", 6)) {
        int64_t r = proc_open(p, ab, fl, fd);
        if (r >= 0) return (uint64_t)r;
        if (r < -1) { memset(&p->fd[fd], 0, sizeof p->fd[fd]); return NEG(-r); }
        if (strcmp(ab, "/proc/self/exe")) {                       /* the rest of /proc: the host's, read only */
            int hf = open(ab, O_RDONLY);
            struct stat st2;
            if (hf < 0) return HERR();
            if (!fstat(hf, &st2) && S_ISDIR(st2.st_mode)) { close(hf); p->fd[fd].dir = opendir(ab); if (!p->fd[fd].dir) return HERR(); p->fd[fd].kind = F_DIR; p->fd[fd].path = strdup(ab); p->fd[fd].gpath = strdup(ab); return (uint64_t)fd; }
            p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hf; p->fd[fd].cloexec = (fl & 02000000u) != 0;
            return (uint64_t)fd;
        }
    }
    if (!strcmp(ab, "/dev/tty") || !strcmp(ab, "/dev/stdout") || !strcmp(ab, "/dev/stderr") || !strcmp(ab, "/dev/stdin")) {
        p->fd[fd].kind = F_HOST; p->fd[fd].hfd = !strcmp(ab, "/dev/stdin") ? 0 : !strcmp(ab, "/dev/stderr") ? 2 : 1; return (uint64_t)fd;
    }
    hostpath(p, g, hp, sizeof(hp));
#ifdef __AROS__
    if (stat(hp, &st) == 0 && link_follow(p, g, hp, sizeof hp, &st) < 0) return HERR();
#endif
    if (stat(hp, &st) == 0 && S_ISDIR(st.st_mode)) {
        if ((fl & 3) != 0) return NEG(L_EISDIR);
        p->fd[fd].dir = opendir(hp);
        if (!p->fd[fd].dir) return HERR();
        p->fd[fd].kind = F_DIR; p->fd[fd].path = strdup(hp); p->fd[fd].gpath = strdup(ab);
    } else {
        if (fl & 0200000u) { if (stat(hp, &st) != 0) return HERR(); return NEG(L_ENOTDIR); }   /* O_DIRECTORY: nothing there, or a file */
        hfl = (fl & 3) == 0 ? O_RDONLY : (fl & 3) == 1 ? O_WRONLY : O_RDWR;
        if (fl & 0100u) hfl |= O_CREAT;
        if (fl & 0200u) hfl |= O_EXCL;
        if (fl & 01000u) hfl |= O_TRUNC;
        if (fl & 02000u) hfl |= O_APPEND;
        hf = open(hp, hfl, (mode_t)(mode & 0777u & ~p->umask_v));
        if (hf < 0) return HERR();
        p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hf;
        p->fd[fd].acc = (int)(fl & 3); p->fd[fd].append = (fl & 02000u) != 0;
#ifdef __AROS__
        p->fd[fd].path = strdup(hp);                                  /* for host_unlink */
#endif
    }
    p->fd[fd].cloexec = (fl & 02000000u) != 0;
    return (uint64_t)fd;
}
static uint64_t do_getdents64(l64proc *p, l64file *f, uint64_t buf, uint64_t cnt)
{
    uint64_t pos = 0;
    if (!f || f->kind != F_DIR) return NEG(L_ENOTDIR);
    if (f->vlist) {                                                /* made-up directory */
        while (f->vpos < f->vn) {
            uint8_t b[300];
            size_t nl = strlen(f->vlist[f->vpos]), rl = (19 + nl + 1 + 7) & ~(size_t)7;
            if (pos + rl > cnt) { if (!pos) return NEG(L_EINVAL); break; }
            memset(b, 0, rl);
            wle(b, 0, (uint64_t)f->vpos + 100, 8); wle(b, 8, (uint64_t)f->vpos + 1, 8); wle(b, 16, rl, 2);
            b[18] = f->vpos < 2 ? 4 : 10;
            memcpy(b + 19, f->vlist[f->vpos], nl);
            x64_write_mem(PCPU(p), buf + pos, b, rl);
            pos += rl; f->vpos++;
        }
        return pos;
    }
    if (!f->dir) return 0;
    for (;;) {
        long at = telldir(f->dir);
        struct dirent *d = readdir(f->dir);
        uint8_t b[300];
        size_t nl, rl;
        if (!d) break;
        nl = strlen(d->d_name);
        if (nl > 255) nl = 255;
        rl = (19 + nl + 1 + 7) & ~(size_t)7;
        if (pos + rl > cnt) { seekdir(f->dir, at); if (!pos) return NEG(L_EINVAL); break; }
        memset(b, 0, rl);
        wle(b, 0, (uint64_t)d->d_ino ? (uint64_t)d->d_ino : 1u, 8); wle(b, 8, (uint64_t)(pos + rl), 8); wle(b, 16, rl, 2);
#ifdef DT_DIR
        b[18] = d->d_type == DT_DIR ? 4 : d->d_type == DT_REG ? 8 : d->d_type == DT_LNK ? 10 : 0;
#endif
        memcpy(b + 19, d->d_name, nl);
        x64_write_mem(PCPU(p), buf + pos, b, rl);
        pos += rl;
    }
    return pos;
}
static uint64_t loop_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr);
static short loop_ready(l64file *f, short ev);
/* reads and writes of a service socket; a read with nothing there waits (looked at again every 20 ms:
 * an X display's input comes from the host's windows) */
static uint64_t svc_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr)
{
    uint8_t *tmp;
    int r;
    if (!f->svc || !f->svc->p) return NEG(L_ENOTCONN);
    if (n > (8u << 20)) n = 8u << 20;
    if (!(tmp = (uint8_t *)malloc(n ? (size_t)n : 1))) return NEG(L_ENOMEM);
    if (wr) {
        x64_read_mem(PCPU(p), buf, tmp, n);
        r = svc_write(f->svc, tmp, (size_t)n);
        free(tmp);
        kick_io(p);                                                    /* replies (and D-Bus messages to others) are there now */
        return r < 0 ? NEG(L_EPIPE) : n;
    }
    if (svc_ready(f->svc) <= 0) {
        free(tmp);
        if (f->nonblock) return NEG(L_EAGAIN);
        p->cur->deadline = now_ns(1) + 20000000u;
        return block_io(p->cur);
    }
    r = svc_read(f->svc, tmp, (size_t)n);
    if (r > 0) x64_write_mem(PCPU(p), buf, tmp, (uint64_t)r);
    free(tmp);
    return r > 0 ? (uint64_t)r : 0;
}
typedef struct l64sfile l64sfile;
static l64sfile *sfile_of(l64file *f);
static void sfile_flush(l64sfile *sf);
static void sfile_wrote(l64sfile *sf, uint64_t at, const uint8_t *d, uint64_t n);
static uint64_t do_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr, int64_t off)
{
    uint64_t done = 0;
    l64sfile *sf;
    if (!f) return NEG(L_EBADF);
    if (f->kind == F_DIR) return NEG(L_EISDIR);
    if (f->kind == F_EVENT) return event_rw(p, f, buf, n, wr);
    if (f->kind == F_TIMER) return wr ? NEG(L_EINVAL) : timer_read(p, f, buf, n);
    if (f->kind == F_EPOLL) return NEG(L_EINVAL);
    if (f->kind == F_SVC) return svc_rw(p, f, buf, n, wr);
    if (f->kind == F_LOOP) return loop_rw(p, f, buf, n, wr);
    sf = sfile_of(f);
    if (sf && !wr) sfile_flush(sf);
    while (done < n) {
        uint8_t *h = x64_host_ptr(PCPU(p), buf + done);
        uint64_t k = X86_PAGE_SIZE - ((buf + done) & X86_PAGE_MASK);
        ssize_t r;
        if (!h) return done ? done : NEG(L_EFAULT);
        if (k > n - done) k = n - done;
        if (f->kind == F_NULL) { if (!wr) { if (!f->zero) return done; if (f->zero == 2) qrx_random(h, (size_t)k); else memset(h, 0, (size_t)k); } r = (ssize_t)k; }
        else if (off >= 0) r = wr ? pwrite(f->hfd, h, (size_t)k, (off_t)(off + (int64_t)done)) : pread(f->hfd, h, (size_t)k, (off_t)(off + (int64_t)done));
        else r = wr ? write(f->hfd, h, (size_t)k) : read(f->hfd, h, (size_t)k);
        if (sf && wr && r > 0) {
            off_t at = off >= 0 ? (off_t)(off + (int64_t)done) : lseek(f->hfd, 0, SEEK_CUR) - (off_t)r;
            if (at >= 0) sfile_wrote(sf, (uint64_t)at, h, (uint64_t)r);
        }
#ifdef QRX_HOST_SOCKETS
        if (wr && r > 0 && f->sock) cred_sent(p, f->hfd);
#endif
        if (r < 0) {
            if (done) return done;
            if (f->nbio && (errno == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
                            || errno == EWOULDBLOCK
#endif
                            )) {
                if (f->nonblock) return NEG(L_EAGAIN);
                io_add(p->cur, f->hfd, wr ? POLLOUT : POLLIN);
                return block_io(p->cur);
            }
            return HERR();
        }
        done += (uint64_t)r;
        if ((uint64_t)r < k) break;
    }
    return done;
}

/* ---------------------------------------------------------------- memory */
static int resv_hit(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv *r;
    for (r = p->resv; r; r = r->next) if (a < r->b && r->a < b) return 1;
    return 0;
}
static void resv_add(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv *r = (l64resv *)malloc(sizeof(*r));
    if (!r) return;
    r->a = a; r->b = b; r->next = p->resv; p->resv = r;
}
static void resv_drop(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv **pp = &p->resv;
    while (*pp) {
        l64resv *r = *pp;
        if (r->a >= a && r->b <= b) { *pp = r->next; free(r); continue; }
        if (a <= r->a && b > r->a) r->a = b;
        else if (a < r->b && b >= r->b) r->b = a;
        pp = &r->next;
    }
}
static int range_free(l64proc *p, uint64_t a, uint64_t len)
{
    uint64_t x;
    if (resv_hit(p, a, a + len)) return 0;
    for (x = a; x < a + len; x += X86_PAGE_SIZE) if (x64_is_mapped(PCPU(p), x)) return 0;
    return 1;
}
/* PROT_NONE reservations (glibc, V8 and the like reserve big ranges) are bookkeeping only */
static uint64_t find_space(l64proc *p, uint64_t len)
{
    uint64_t a = p->mmap_next;
    while (a + len < LX_STACK_TOP - LX_STACK_SIZE - 0x10000000ull) {
        if (range_free(p, a, len)) { p->mmap_next = a + len; return a; }
        a += X86_PAGE_SIZE * 16;
    }
    for (a = LX_MMAP_BASE; a + len < p->mmap_next; a += X86_PAGE_SIZE * 16) if (range_free(p, a, len)) return a;
    return 0;
}
/* MAP_SHARED: one host page per (file, offset), shared by every process that maps it (fork shares
 * the host pages too). The pages stay coherent with the file: writes through a descriptor go into them
 * as well, ftruncate clears what lies beyond the end, and pages mapped writable are written back before
 * the file is read through a descriptor, on msync and when a process ends (SQLite reads its database
 * through such a mapping right after writing it with pwrite). */
typedef struct l64spage { uint64_t dev, ino, pgoff; uint8_t *mem; int wr; struct l64sfile *file; struct l64spage *next, *fnext; } l64spage;
struct l64sfile { uint64_t dev, ino; int hfd, wr; l64spage *pages; struct l64sfile *next; };
static l64spage *g_spages[4096];
static l64sfile *g_sfiles;
static unsigned g_sgen;                            /* changes when a file gets its first shared page */
static l64spage *spage_find(l64sfile *sf, uint64_t pgoff)
{
    l64spage *sp;
    for (sp = g_spages[(unsigned)((sf->ino * 2654435761u + pgoff) & 4095u)]; sp; sp = sp->next)
        if (sp->file == sf && sp->pgoff == pgoff) return sp;
    return NULL;
}
static l64sfile *sfile_get(int hfd)                /* the shared pages' record of a host file (one fstat) */
{
    struct stat st;
    l64sfile *sf;
    if (fstat(hfd, &st)) return NULL;
    for (sf = g_sfiles; sf; sf = sf->next) if (sf->dev == (uint64_t)st.st_dev && sf->ino == (uint64_t)st.st_ino) return sf;
    if (!(sf = (l64sfile *)calloc(1, sizeof(*sf)))) return NULL;   /* one host descriptor per file (it keeps the inode, so its number stays unique) */
    sf->dev = (uint64_t)st.st_dev; sf->ino = (uint64_t)st.st_ino; sf->hfd = dup(hfd);
    sf->next = g_sfiles; g_sfiles = sf; g_sgen++;
    return sf;
}
static l64spage *spage_add(l64sfile *sf, uint64_t pgoff, const uint8_t *data)   /* a new page with these contents */
{
    unsigned h = (unsigned)((sf->ino * 2654435761u + pgoff) & 4095u);
    l64spage *sp = (l64spage *)calloc(1, sizeof(*sp));
    if (!sp) return NULL;
#if defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L
    if (posix_memalign((void **)&sp->mem, 4096, X86_PAGE_SIZE)) sp->mem = NULL;
#else
    sp->mem = (uint8_t *)malloc(X86_PAGE_SIZE);
#endif
    if (!sp->mem) { free(sp); return NULL; }
    memcpy(sp->mem, data, X86_PAGE_SIZE);
    sp->dev = sf->dev; sp->ino = sf->ino; sp->pgoff = pgoff; sp->file = sf;
    sp->next = g_spages[h]; g_spages[h] = sp;
    sp->fnext = sf->pages; sf->pages = sp;
    return sp;
}
/* the pages pgoff .. pgoff+n-1 of a file, made where missing: runs of missing pages are read with one
 * pread each (on AROS every read is several DOS packets, and Chromium maps files of 10-20 MB shared) */
static int spages_ensure(l64sfile *sf, uint64_t pgoff, uint64_t n)
{
    uint64_t i = 0;
    while (i < n) {
        uint64_t k = 0, j;
        uint8_t *buf;
        if (spage_find(sf, pgoff + i)) { i++; continue; }
        while (i + k < n && k < 512 && !spage_find(sf, pgoff + i + k)) k++;
        if (!(buf = (uint8_t *)calloc((size_t)k, X86_PAGE_SIZE))) return 0;
        if (pread(sf->hfd, buf, (size_t)(k * X86_PAGE_SIZE), (off_t)((pgoff + i) * X86_PAGE_SIZE)) < 0) { }
        for (j = 0; j < k; j++) if (!spage_add(sf, pgoff + i + j, buf + j * X86_PAGE_SIZE)) { free(buf); return 0; }
        free(buf);
        i += k;
    }
    return 1;
}
static l64sfile *sfile_of(l64file *f)              /* the shared pages of a descriptor's file, or NULL */
{
    struct stat st;
    l64sfile *sf;
    if (!g_sfiles || f->kind != F_HOST) return NULL;
    if (f->sgen == g_sgen) return f->sf;
    f->sgen = g_sgen; f->sf = NULL;
    if (fstat(f->hfd, &st) || !S_ISREG(st.st_mode)) return NULL;
    for (sf = g_sfiles; sf; sf = sf->next) if (sf->dev == (uint64_t)st.st_dev && sf->ino == (uint64_t)st.st_ino) return f->sf = sf;
    return NULL;
}
static void sfile_flush(l64sfile *sf)              /* pages mapped writable back into the file */
{
    struct stat st;
    l64spage *sp;
    if (!sf->wr || fstat(sf->hfd, &st)) return;
    for (sp = sf->pages; sp; sp = sp->fnext) {
        uint64_t at = sp->pgoff * X86_PAGE_SIZE, n;
        if (!sp->wr || (uint64_t)st.st_size <= at) continue;
        n = (uint64_t)st.st_size - at;
        if (n > X86_PAGE_SIZE) n = X86_PAGE_SIZE;
        if (pwrite(sf->hfd, sp->mem, (size_t)n, (off_t)at) < 0) { }
    }
}
static void spage_flush(void)
{
    l64sfile *sf;
    for (sf = g_sfiles; sf; sf = sf->next) sfile_flush(sf);
}
static void sfile_wrote(l64sfile *sf, uint64_t at, const uint8_t *d, uint64_t n)   /* n bytes went to the file at offset at */
{
    while (n) {
        uint64_t in = at & X86_PAGE_MASK, k = X86_PAGE_SIZE - in;
        l64spage *sp = spage_find(sf, at / X86_PAGE_SIZE);
        if (k > n) k = n;
        if (sp) memcpy(sp->mem + in, d, (size_t)k);
        at += k; d += k; n -= k;
    }
}
static void sfile_truncated(l64sfile *sf, uint64_t len)
{
    l64spage *sp;
    for (sp = sf->pages; sp; sp = sp->fnext) {
        uint64_t at = sp->pgoff * X86_PAGE_SIZE;
        if (at + X86_PAGE_SIZE <= len) continue;
        memset(sp->mem + (len > at ? len - at : 0), 0, (size_t)(X86_PAGE_SIZE - (len > at ? len - at : 0)));
    }
}
static uint64_t do_mmap(l64proc *p, uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int64_t fd, uint64_t off)
{
    uint64_t a;
    len = (len + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
    if (!len) return NEG(L_EINVAL);
    if (flags & 0x10) {                                            /* MAP_FIXED */
        if (addr & X86_PAGE_MASK) return NEG(L_EINVAL);
        a = addr;
        x64_unmap(PCPU(p), a, len); resv_drop(p, a, a + len);
    } else if (addr && !(addr & X86_PAGE_MASK) && range_free(p, addr, len)) a = addr;
    else if (!(a = find_space(p, len))) return NEG(L_ENOMEM);
    if (!(prot & 7)) { resv_add(p, a, a + len); return a; }
    if ((flags & 3) == 1) {                                        /* MAP_SHARED */
        uint64_t x;
        if (flags & 0x20) {                                        /* anonymous: one host block */
            uint8_t *m = NULL;
#if defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L
            if (posix_memalign((void **)&m, 4096, (size_t)len)) m = NULL;
#else
            m = (uint8_t *)malloc((size_t)len);
#endif
            if (!m) return NEG(L_ENOMEM);
            memset(m, 0, (size_t)len);
            if (!x64_map_ext(PCPU(p), a, len, m, (prot & 2) != 0)) return NEG(L_ENOMEM);
            return a;
        } else {
            l64file *f = fget(p, (uint64_t)fd);
            l64sfile *sf;
            if (!f || f->kind != F_HOST) return NEG(L_EBADF);
            if (off & X86_PAGE_MASK) return NEG(L_EINVAL);
            if (!(sf = sfile_get(f->hfd)) || !spages_ensure(sf, off / X86_PAGE_SIZE, len / X86_PAGE_SIZE)) return NEG(L_ENOMEM);
            for (x = 0; x < len; x += X86_PAGE_SIZE) {
                l64spage *sp = spage_find(sf, off / X86_PAGE_SIZE + x / X86_PAGE_SIZE);
                if (!sp || !x64_map_ext(PCPU(p), a + x, X86_PAGE_SIZE, sp->mem, (prot & 2) != 0)) return NEG(L_ENOMEM);
                if (prot & 2) sp->wr = sp->file->wr = 1;
            }
            return a;
        }
    }
    if (!x64_map(PCPU(p), a, len, (prot & 2) != 0)) return NEG(L_ENOMEM);
    if (!(flags & 0x20) && fd >= 0) {                              /* file: a private copy */
        l64file *f = fget(p, (uint64_t)fd);
        uint64_t done = 0;
        l64sfile *sf;
        if (!f || f->kind != F_HOST) return NEG(L_EBADF);
        if ((sf = sfile_of(f))) sfile_flush(sf);
        while (done < len) {
            uint8_t *h = x64_host_ptr(PCPU(p), a + done);
            ssize_t r = pread(f->hfd, h, X86_PAGE_SIZE, (off_t)(off + done));
            if (r <= 0) break;
            done += (uint64_t)r;
            if (r < (ssize_t)X86_PAGE_SIZE) break;
        }
    }
    return a;
}

/* ---------------------------------------------------------------- ELF */
typedef struct { uint64_t entry, phdr, phnum, base, end; } l64image;
static uint16_t le16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static uint64_t le64(const uint8_t *b) { return (uint64_t)le32(b) | ((uint64_t)le32(b + 4) << 32); }
static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    long L;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (L = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 && (b = (uint8_t *)malloc((size_t)L))) {
        if (fread(b, 1, (size_t)L, f) != (size_t)L) { free(b); b = NULL; } else *n = (size_t)L;
    }
    fclose(f);
    return b;
}
static const char *load_elf(l64proc *p, const uint8_t *b, size_t n, uint64_t bias_dyn, l64image *im, char *interp, size_t in)
{
    uint64_t phoff, bias = 0, lo = ~0ull, hi = 0;
    unsigned phnum, phent, i;
    if (n < 64 || memcmp(b, "\177ELF", 4) || b[4] != 2 || b[5] != 1) return "not an ELF64 little-endian file";
    if (le16(b + 18) != 62) return "not an x86-64 ELF (e_machine)";
    if (le16(b + 16) == 3) bias = bias_dyn; else if (le16(b + 16) != 2) return "not an executable";
    phoff = le64(b + 32); phent = le16(b + 54); phnum = le16(b + 56);
    if (phoff + (uint64_t)phent * phnum > n) return "bad program headers";
    if (interp) interp[0] = 0;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = b + phoff + (uint64_t)i * phent;
        uint32_t type = le32(ph), fl = le32(ph + 4);
        uint64_t off = le64(ph + 8), va = le64(ph + 16) + bias, fsz = le64(ph + 32), msz = le64(ph + 40);
        if (type == 3 && interp) {
            if (off + fsz > n || fsz >= in) return "bad PT_INTERP";
            memcpy(interp, b + off, (size_t)fsz); interp[fsz] = 0;
        }
        if (type != 1) continue;
        if (off + fsz > n || fsz > msz) return "bad PT_LOAD";
        if (!x64_map(PCPU(p), va & ~(uint64_t)X86_PAGE_MASK, msz + (va & X86_PAGE_MASK), (fl & 2) != 0)) return "out of memory";
        x64_write_mem_force(PCPU(p), va, b + off, fsz);
        if (va < lo) lo = va;
        if (va + msz > hi) hi = va + msz;
    }
    im->entry = le64(b + 24) + bias;
    im->phdr = 0; im->phnum = phnum; im->base = bias;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = b + phoff + (uint64_t)i * phent;
        if (le32(ph) == 6) im->phdr = le64(ph + 16) + bias;           /* PT_PHDR */
    }
    if (!im->phdr && lo != ~0ull) im->phdr = lo + phoff;
    im->end = (hi + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
    return NULL;
}

static int sys_hook(x64cpu *c);

static const char *exec_image(l64proc *p, const char *gpath, int argc, char **argv, char **envp)
{
    char hp[1600], interp[512], ihp[1600];
    size_t n = 0, ni = 0;
    uint8_t *b, *bi = NULL;
    l64image im, ii;
    const char *err;
    uint64_t sp, entry, ainfo[64], rnd, execfn;
    int envc = 0, i, k = 0;
    uint64_t *av, *ev;
    hostpath(p, gpath, hp, sizeof(hp));
    if (!(b = slurp(hp, &n))) return "cannot read program";
    normalize(p->exe, sizeof(p->exe), p->cwd, gpath);
    if ((err = load_elf(p, b, n, LX_EXEC_BIAS, &im, interp, sizeof(interp)))) { free(b); return err; }
    free(b);
    entry = im.entry;
    memset(&ii, 0, sizeof(ii));
    if (interp[0]) {
        hostpath(p, interp, ihp, sizeof(ihp));
        if (!(bi = slurp(ihp, &ni))) return "cannot read the program interpreter (ld-linux-x86-64.so.2) below ROOT";
        if ((err = load_elf(p, bi, ni, LX_INTERP_BIAS, &ii, NULL, 0))) { free(bi); return err; }
        free(bi);
        entry = ii.entry;
    }
    p->brk_base = p->brk_cur = im.end + X86_PAGE_SIZE * 16;
    p->mmap_next = LX_MMAP_BASE;
    if (!x64_map(PCPU(p), LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_SIZE, 1)) return "out of memory (stack)";
    /* strings, then the vectors */
    sp = LX_STACK_TOP - 64;
    av = (uint64_t *)calloc((size_t)argc + 1, sizeof(*av));
    while (envp && envp[envc]) envc++;
    ev = (uint64_t *)calloc((size_t)envc + 1, sizeof(*ev));
    if (!av || !ev) { free(av); free(ev); return "out of memory"; }
    for (i = 0; i < argc; i++) { size_t L = strlen(argv[i]) + 1; sp -= L; x64_write_mem(PCPU(p), sp, argv[i], L); av[i] = sp; }
    for (i = 0; i < envc; i++) { size_t L = strlen(envp[i]) + 1; sp -= L; x64_write_mem(PCPU(p), sp, envp[i], L); ev[i] = sp; }
    sp -= strlen(p->exe) + 1; x64_write_mem(PCPU(p), sp, p->exe, strlen(p->exe) + 1); execfn = sp;
    sp -= 7; x64_write_mem(PCPU(p), sp, "x86_64", 7);
    { uint64_t plat = sp; uint8_t r16[16]; for (i = 0; i < 16; i++) r16[i] = (uint8_t)(rand() ^ (i * 77));
      sp -= 16; x64_write_mem(PCPU(p), sp, r16, 16); rnd = sp;
#define AUX(t, v) do { ainfo[k++] = (t); ainfo[k++] = (v); } while (0)
      AUX(3, im.phdr); AUX(4, 56); AUX(5, im.phnum); AUX(6, X86_PAGE_SIZE); AUX(7, ii.base); AUX(8, 0); AUX(9, im.entry);
      AUX(11, 1000); AUX(12, 1000); AUX(13, 1000); AUX(14, 1000); AUX(16, 0x07888111u); AUX(17, 100);
      AUX(15, plat); AUX(23, 0); AUX(25, rnd); AUX(31, execfn); AUX(51, 2048); AUX(0, 0); }
    {   size_t L = 0; free(p->cmdline); free(p->environ_); free(p->auxv);
        for (i = 0; i < argc; i++) L += strlen(argv[i]) + 1;
        if ((p->cmdline = (char *)malloc(L + 1))) { L = 0; for (i = 0; i < argc; i++) { strcpy(p->cmdline + L, argv[i]); L += strlen(argv[i]) + 1; } p->cmdline_n = L; }
        L = 0; for (i = 0; i < envc; i++) L += strlen(envp[i]) + 1;
        if ((p->environ_ = (char *)malloc(L + 1))) { L = 0; for (i = 0; i < envc; i++) { strcpy(p->environ_ + L, envp[i]); L += strlen(envp[i]) + 1; } p->environ_n = L; }
        if ((p->auxv = (char *)malloc((size_t)k * 8))) { for (i = 0; i < k; i++) wle((uint8_t *)p->auxv, (unsigned)i * 8, ainfo[i], 8); p->auxv_n = (size_t)k * 8; } }
    sp &= ~15ull;
    if (((uint64_t)(1 + argc + 1 + envc + 1 + k) & 1)) sp -= 8;      /* rsp 16-byte aligned at entry */
    sp -= (uint64_t)k * 8; for (i = 0; i < k; i++) x64_wr64(PCPU(p), sp + (uint64_t)i * 8, ainfo[i]);
    sp -= 8; x64_wr64(PCPU(p), sp, 0);
    for (i = envc - 1; i >= 0; i--) { sp -= 8; x64_wr64(PCPU(p), sp, ev[i]); }
    sp -= 8; x64_wr64(PCPU(p), sp, 0);
    for (i = argc - 1; i >= 0; i--) { sp -= 8; x64_wr64(PCPU(p), sp, av[i]); }
    sp -= 8; x64_wr64(PCPU(p), sp, (uint64_t)argc);
    free(av); free(ev);
    PCPU(p)->r[X64_RSP] = sp;
    PCPU(p)->eip = entry;
    PCPU(p)->syscall_hook = sys_hook;
    PCPU(p)->yield_on_pause = 1;
    return NULL;
}

/* ---------------------------------------------------------------- system calls */
static uint64_t host_ns(int mono)
{
    struct timespec ts;
#ifdef CLOCK_MONOTONIC
    if (clock_gettime(mono ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts) == 0) return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
    { struct timeval tv; gettimeofday(&tv, NULL); (void)mono; return (uint64_t)tv.tv_sec * 1000000000ull + (uint64_t)tv.tv_usec * 1000u; }
}
/* The guest's clocks. QRX64_TIME_SCALE=N lets them run N times slower than the host's, so that
 * timeouts a program measures in wall time (Chromium's child processes give up after 15 s
 * without a connection) are met by an emulated CPU that is many times slower. Every guest
 * time, deadline and sleep goes through here; time_scale() converts waits back to host time. */
static unsigned g_time_scale;
static uint64_t g_base_host[2], g_base_guest[2];
static unsigned time_scale(void)
{
    if (!g_time_scale) { const char *e = getenv("QRX64_TIME_SCALE"); g_time_scale = e && atoi(e) > 1 ? (unsigned)atoi(e) : 1; }
    return g_time_scale;
}
static uint64_t now_ns(int mono)
{
    uint64_t h = host_ns(mono);
    int k = mono ? 1 : 0;
    if (time_scale() == 1) return h;
    if (!g_base_host[k]) { g_base_host[k] = h; g_base_guest[k] = h; }
    return g_base_guest[k] + (h - g_base_host[k]) / time_scale();
}
static uint64_t do_stat_path(l64proc *p, uint64_t pa, uint64_t buf, int follow, int statx)
{
    char g[1024], hp[1600];
    struct stat st;
    int r;
    if (!gstr(p, pa, g, sizeof g)) return NEG(L_EFAULT);
    hostpath(p, g, hp, sizeof hp);
#ifdef __AROS__
    r = stat_follow(p, g, hp, sizeof hp, &st, follow);
#elif defined(S_ISLNK)
    r = follow ? stat(hp, &st) : lstat(hp, &st);
#else
    (void)follow; r = stat(hp, &st);
#endif
    if (r) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}
static uint64_t do_fstat(l64proc *p, uint64_t fd, uint64_t buf, int statx)
{
    l64file *f = fget(p, fd);
    struct stat st;
    if (!f) return NEG(L_EBADF);
    memset(&st, 0, sizeof st);
    if (f->kind == F_NULL) st.st_mode = S_IFCHR | 0666;
    else if (f->kind == F_LOOP) st.st_mode = (f->loop && lend_is_sock(f->loop) ? S_IFSOCK : S_IFIFO) | 0600;   /* in-emulator pipe or socket */
    else if (f->kind == F_SVC) st.st_mode = S_IFSOCK | 0600;
    else if (f->kind == F_EVENT || f->kind == F_TIMER || f->kind == F_EPOLL) st.st_mode = 0600;         /* anon_inode */
    else if (f->kind == F_DIR) { if (!f->path) st.st_mode = S_IFDIR | 0555; else if (stat(f->path, &st)) return HERR(); }
    else if (fstat(f->hfd, &st)) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}
#define AT_FDCWD_L ((uint64_t)(int64_t)-100)
#define IS_FDCWD(d) ((int32_t)(d) == -100)
/* the guest path of an *at() call: relative paths are relative to dirfd's directory */
static uint64_t at_path(l64proc *p, uint64_t dirfd, uint64_t pa, char *out, size_t n)
{
    char g[1024];
    l64file *f;
    if (!gstr(p, pa, g, sizeof g)) return NEG(L_EFAULT);
    if (g[0] == '/' || IS_FDCWD(dirfd)) { snprintf(out, n, "%s", g); return 0; }
    f = fget(p, (uint32_t)dirfd);
    if (!f) return NEG(L_EBADF);
    if (f->kind != F_DIR || !f->gpath) return NEG(L_ENOTDIR);
    if (!g[0]) snprintf(out, n, "%s", f->gpath);
    else snprintf(out, n, "%s/%s", f->gpath, g);
    return 0;
}
/* stat of a guest path given as a string */
static uint64_t stat_g(l64proc *p, const char *g, uint64_t buf, int follow, int statx)
{
    char hp[1600];
    struct stat st;
    int r;
    hostpath(p, g, hp, sizeof hp);
#ifdef __AROS__
    r = stat_follow(p, g, hp, sizeof hp, &st, follow);
#elif defined(S_ISLNK)
    r = follow ? stat(hp, &st) : lstat(hp, &st);
#else
    (void)follow; r = stat(hp, &st);
#endif
    if (r) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}

/* ================================================================ threads, waiting, sockets */
static l64thr *thr_find(l64proc *p, int tid) { l64thr *t; for (t = p->threads; t; t = t->next) if (t->tid == tid && !t->dead) return t; return NULL; }

/* futex key: the host address of the word, so that processes sharing a page (MAP_SHARED,
 * shared memory) meet on it like Linux keys shared futexes by physical page */
static uint64_t fx_key(l64proc *p, uint64_t addr) { uint8_t *h = x64_host_ptr(PCPU(p), addr); return h ? (uint64_t)(uintptr_t)h : 0; }
static int futex_wake(l64proc *p, uint64_t addr, int n, uint32_t bits)
{
    l64proc *q;
    l64thr *t;
    uint64_t key = fx_key(p, addr);
    int k = 0;
    if (!key) return 0;
    for (q = g_procs; q && k < n; q = q->next) if (!q->zombie)
        for (t = q->threads; t && k < n; t = t->next)
            if (!t->dead && t->wait_kind == W_FUTEX && !t->fx_woken && t->fx_addr == key && (t->fx_bits & bits)) { t->fx_woken = 1; k++; }
    return k;
}
static uint64_t ts_ns(l64proc *p, uint64_t a) { return x64_rd64(PCPU(p), a) * 1000000000ull + x64_rd64(PCPU(p), a + 8); }
static uint64_t do_futex(l64proc *p, uint64_t ua, uint64_t op_, uint64_t val, uint64_t tsa, uint64_t ua2, uint64_t val3)
{
    l64thr *t = p->cur;
    unsigned op = (unsigned)op_ & 0x7F;
    switch (op) {
    case 0: case 9: {                                            /* WAIT, WAIT_BITSET */
        if (t->again) {
            if (t->fx_woken) { t->fx_woken = 0; t->fx_addr = 0; return 0; }
            if (timed_out(t)) { t->fx_addr = 0; return NEG(L_ETIMEDOUT); }
            t->wait_kind = W_FUTEX;
            return LX_BLOCK;
        }
        if (x64_rd32(PCPU(p), ua) != (uint32_t)val) return NEG(L_EAGAIN);
        if (op == 9 && !(uint32_t)val3) return NEG(L_EINVAL);
        if (!tsa) wait_deadline(t, -1);
        else if (op == 0) wait_deadline(t, (int64_t)ts_ns(p, tsa));
        else {                                                   /* absolute: CLOCK_REALTIME with flag 256 */
            uint64_t abs = ts_ns(p, tsa), now = now_ns(!(op_ & 256));
            wait_deadline(t, abs > now ? (int64_t)(abs - now) : 0);
        }
        t->fx_addr = fx_key(p, ua); t->fx_bits = op == 9 ? (uint32_t)val3 : ~0u; t->fx_woken = 0;
        t->wait_kind = W_FUTEX;
        return LX_BLOCK; }
    case 1: case 10: return (uint64_t)futex_wake(p, ua, (int)val, op == 10 ? (uint32_t)val3 : ~0u);
    case 3: case 4: {                                            /* REQUEUE, CMP_REQUEUE */
        l64thr *w; int k, moved = 0;
        if (op == 4 && x64_rd32(PCPU(p), ua) != (uint32_t)val3) return NEG(L_EAGAIN);
        k = futex_wake(p, ua, (int)val, ~0u);
        {   uint64_t k1 = fx_key(p, ua), k2 = fx_key(p, ua2); l64proc *q;
            for (q = g_procs; q; q = q->next) if (!q->zombie) for (w = q->threads; w; w = w->next)
                if (!w->dead && w->wait_kind == W_FUTEX && !w->fx_woken && w->fx_addr == k1 && moved < (int)tsa) { w->fx_addr = k2; moved++; } }
        return (uint64_t)(k + moved); }
    case 5: {                                                    /* WAKE_OP */
        uint32_t enc = (uint32_t)val3, oparg = (enc >> 12) & 0xFFF, cmparg = enc & 0xFFF, old, nv;
        int opn = (enc >> 28) & 7, cmp = (enc >> 24) & 15, k, hit;
        if (enc & (8u << 28)) oparg = 1u << oparg;
        old = x64_rd32(PCPU(p), ua2);
        switch (opn) { case 0: nv = oparg; break; case 1: nv = old + oparg; break; case 2: nv = old | oparg; break; case 3: nv = old & ~oparg; break; default: nv = old ^ oparg; break; }
        x64_wr32(PCPU(p), ua2, nv);
        k = futex_wake(p, ua, (int)val, ~0u);
        switch (cmp) { case 0: hit = old == cmparg; break; case 1: hit = old != cmparg; break; case 2: hit = (int32_t)old < (int32_t)cmparg; break;
                       case 3: hit = (int32_t)old <= (int32_t)cmparg; break; case 4: hit = (int32_t)old > (int32_t)cmparg; break; default: hit = (int32_t)old >= (int32_t)cmparg; break; }
        if (hit) k += futex_wake(p, ua2, (int)tsa, ~0u);
        return (uint64_t)k; }
    default: return NEG(L_ENOSYS);                               /* PI futexes */
    }
}

/* clone(flags, stack, parent_tid, child_tid, tls) with CLONE_VM: a thread */
static uint64_t do_clone(l64proc *p, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid, uint64_t tls)
{
    l64thr *t, *cur = p->cur, **pp;
    if (!(flags & 0x100)) return NEG(L_EINVAL);
    t = (l64thr *)calloc(1, sizeof(*t));
    if (!t) return NEG(L_ENOMEM);
    memcpy(&t->cpu, &cur->cpu, sizeof(t->cpu));
    t->cpu.mem->refs++;
    t->cpu.jb = NULL; t->cpu.stop = 0; t->cpu.fault = 0;
    t->cpu.r[X64_RAX] = 0;
    if (stack) t->cpu.r[X64_RSP] = stack;
    if (flags & 0x80000) t->cpu.fs_base = tls;                       /* CLONE_SETTLS */
    t->cpu.user = t;
    t->proc = p;
    t->tid = g_next_pid++;
    if (flags & 0x100000) x64_wr32(PCPU(p), ptid, (uint32_t)t->tid); /* CLONE_PARENT_SETTID */
    if (flags & 0x01000000) x64_wr32(PCPU(p), ctid, (uint32_t)t->tid);  /* CLONE_CHILD_SETTID */
    if (flags & 0x200000) t->clear_tid = ctid;                       /* CLONE_CHILD_CLEARTID */
    for (pp = &p->threads; *pp; pp = &(*pp)->next) ;
    *pp = t;
    p->nthreads++;
    return (uint64_t)t->tid;
}
static void thread_exit(l64proc *p, l64thr *t);

/* readiness of one guest descriptor for poll events (POLLIN 1, POLLOUT 4; ERR/HUP/NVAL come anyway) */
static short fd_ready(l64proc *p, int fd, short ev)
{
    l64file *f = fd >= 0 ? fget(p, (uint64_t)fd) : NULL;
    if (fd < 0) return 0;
    if (!f) return POLLNVAL;
    switch (f->kind) {
    case F_HOST: return (short)host_ready(f->hfd, ev);
    case F_EVENT: return (short)((f->obj->count ? POLLIN : 0) | POLLOUT) & (ev | POLLERR | POLLHUP);
    case F_TIMER: return timer_due(f->obj) ? (ev & POLLIN) : 0;
    case F_LOOP: return loop_ready(f, ev);
    case F_SVC: { int k = f->svc ? svc_ready(f->svc) : -1; return (short)((k < 0 ? POLLHUP : k > 0 ? (ev & POLLIN) : 0) | (ev & POLLOUT)); }
    case F_NULL: return ev & (POLLIN | POLLOUT);
    case F_DIR: return ev & POLLIN;
    case F_EPOLL: {
        int i;
        for (i = 0; i < f->obj->n; i++) if (fd_ready(p, f->obj->v[i].fd, (short)(f->obj->v[i].events & 0xFFFF))) return ev & POLLIN;
        return 0; }
    }
    return 0;
}
static void wait_on(l64proc *p, int fd, short ev)
{
    l64file *f = fd >= 0 ? fget(p, (uint64_t)fd) : NULL;
    int i;
    if (!f) return;
    if (f->kind == F_HOST) io_add(p->cur, f->hfd, ev);
    else if (f->kind == F_TIMER) timer_deadline(p->cur, f->obj);
    else if (f->kind == F_LOOP) { uint64_t at = now_ns(1) + 50000000u; if (!p->cur->deadline || at < p->cur->deadline) p->cur->deadline = at; }
    else if (f->kind == F_SVC) { uint64_t at = now_ns(1) + 20000000u; if (!p->cur->deadline || at < p->cur->deadline) p->cur->deadline = at; }   /* X input: look again */
    else if (f->kind == F_EPOLL) for (i = 0; i < f->obj->n; i++) wait_on(p, f->obj->v[i].fd, (short)(f->obj->v[i].events & 0xFFFF));
}
static uint64_t do_poll(l64proc *p, uint64_t fds, uint64_t n, int64_t timeout_ns)
{
    l64thr *t = p->cur;
    uint64_t i, ready = 0;
    if (n > 4096) return NEG(L_EINVAL);
    for (i = 0; i < n; i++) {
        int fd = (int)x64_rd32(PCPU(p), fds + i * 8);
        short ev = (short)(x64_rd32(PCPU(p), fds + i * 8 + 4) & 0xFFFF), rv = (short)(fd_ready(p, fd, ev) & (ev | POLLERR | POLLHUP | POLLNVAL));
        uint8_t b[2] = { (uint8_t)rv, (uint8_t)((uint16_t)rv >> 8) };
        x64_write_mem(PCPU(p), fds + i * 8 + 6, b, 2);
        if (rv) ready++;
        if (rv && p->o->trace > 1) { l64file *tf = fget(p, (uint64_t)fd);
            fprintf(stderr, "[qrx-x64] poll: fd %d events %x ready %x (kind %d host %d sock %d %s)\n", fd, (unsigned)(uint16_t)ev, (unsigned)(uint16_t)rv,
                    tf ? tf->kind : -1, tf ? tf->hfd : -1, tf ? tf->sock : 0, tf && tf->gpath ? tf->gpath : ""); }
    }
    if (ready || !timeout_ns || timed_out(t)) return ready;
    wait_deadline(t, timeout_ns);
    for (i = 0; i < n; i++) wait_on(p, (int)x64_rd32(PCPU(p), fds + i * 8), (short)(x64_rd32(PCPU(p), fds + i * 8 + 4) & 0xFFFF));
    return block_io(t);
}
static uint64_t do_select(l64proc *p, uint64_t nfds, uint64_t rd, uint64_t wr, uint64_t ex, int64_t timeout_ns)
{
    l64thr *t = p->cur;
    uint8_t in[3][128], out[3][128];
    uint64_t sets[3] = { rd, wr, ex }, bytes, ready = 0, i;
    int k;
    if (nfds > 1024) return NEG(L_EINVAL);
    bytes = (nfds + 63) / 64 * 8;
    memset(in, 0, sizeof in); memset(out, 0, sizeof out);
    for (k = 0; k < 3; k++) if (sets[k]) x64_read_mem(PCPU(p), sets[k], in[k], bytes);
    for (i = 0; i < nfds; i++) {
        uint8_t bit = (uint8_t)(1u << (i & 7));
        short want = (short)(((in[0][i / 8] & bit) ? POLLIN : 0) | ((in[1][i / 8] & bit) ? POLLOUT : 0)), rv;
        if (!want && !(in[2][i / 8] & bit)) continue;
        rv = fd_ready(p, (int)i, want);
        if (rv & POLLNVAL) return NEG(L_EBADF);
        if ((rv & (POLLIN | POLLHUP | POLLERR)) && (in[0][i / 8] & bit)) { out[0][i / 8] |= bit; ready++; }
        if ((rv & (POLLOUT | POLLERR)) && (in[1][i / 8] & bit)) { out[1][i / 8] |= bit; ready++; }
    }
    if (!ready && timeout_ns && !timed_out(t)) {
        wait_deadline(t, timeout_ns);
        for (i = 0; i < nfds; i++) {
            uint8_t bit = (uint8_t)(1u << (i & 7));
            short want = (short)(((in[0][i / 8] & bit) ? POLLIN : 0) | ((in[1][i / 8] & bit) ? POLLOUT : 0));
            if (want) wait_on(p, (int)i, want);
        }
        return block_io(t);
    }
    for (k = 0; k < 3; k++) if (sets[k]) x64_write_mem(PCPU(p), sets[k], out[k], bytes);
    return ready;
}
static uint64_t new_obj_fd(l64proc *p, int kind, uint64_t flags)
{
    int fd = falloc(p, 0);
    l64obj *o;
    if (fd < 0) return NEG(L_EMFILE);
    if (!(o = (l64obj *)calloc(1, sizeof(*o)))) return NEG(L_ENOMEM);
    o->refs = 1;
    p->fd[fd].kind = kind; p->fd[fd].obj = o; p->fd[fd].acc = 2;
    p->fd[fd].nonblock = (flags & 04000) != 0; p->fd[fd].cloexec = (flags & 02000000) != 0;
    return (uint64_t)fd;
}
static uint64_t do_epoll_ctl(l64proc *p, uint64_t epfd, uint64_t op, uint64_t fd, uint64_t ev)
{
    l64file *e = fget(p, epfd);
    l64obj *o;
    int i;
    if (!e || e->kind != F_EPOLL) return NEG(L_EBADF);
    if (!fget(p, fd)) return NEG(L_EBADF);
    o = e->obj;
    for (i = 0; i < o->n; i++) if (o->v[i].fd == (int)fd) break;
    if (op == 2) { if (i == o->n) return NEG(L_ENOENT); o->v[i] = o->v[--o->n]; return 0; }
    if (op == 1 && i < o->n) return NEG(L_EEXIST);
    if (op == 3 && i == o->n) return NEG(L_ENOENT);
    if (i == o->n) {
        if (o->n == o->cap) { l64epi *nv = (l64epi *)realloc(o->v, sizeof(*nv) * (size_t)(o->cap ? o->cap * 2 : 16)); if (!nv) return NEG(L_ENOMEM); o->v = nv; o->cap = o->cap ? o->cap * 2 : 16; }
        o->n++;
    }
    o->v[i].fd = (int)fd;
    o->v[i].seen = fget(p, fd)->kind == F_EVENT ? fget(p, fd)->obj->writes - 1 : 0;   /* ready now: reported once */
    o->v[i].last = 0;                                                  /* ADD and MOD arm EPOLLET again */
    o->v[i].events = x64_rd32(PCPU(p), ev);
    o->v[i].data = x64_rd64(PCPU(p), ev + 4);                     /* struct epoll_event is packed on x86-64 */
    kick_io(p);                                                        /* a thread in epoll_wait looks again (EPOLLET armed again) */
    return 0;
}
/* level-triggered, except EPOLLET on an eventfd: reported once per write (Chromium's wakeup eventfd is
 * edge-triggered and not read until it is drained; level-triggered it spun). EPOLLET on host descriptors is
 * reported like level: programs using it read until EAGAIN anyway. */
static uint64_t do_epoll_wait(l64proc *p, uint64_t epfd, uint64_t evs, uint64_t max, int64_t timeout_ns)
{
    l64thr *t = p->cur;
    l64file *e = fget(p, epfd);
    l64obj *o;
    uint64_t k = 0;
    int i;
    if (!e || e->kind != F_EPOLL) return NEG(L_EBADF);
    if (!max || max > 65536) return NEG(L_EINVAL);
    o = e->obj;
    for (i = 0; i < o->n && k < max; i++) {
        uint32_t want = o->v[i].events;
        short rv;
        if (!want || !fget(p, (uint64_t)o->v[i].fd)) continue;
        rv = fd_ready(p, o->v[i].fd, (short)(want & 0xFFFF));
        rv &= (short)((want & 0xFFFF) | POLLERR | POLLHUP);
        {   l64file *tf = fget(p, (uint64_t)o->v[i].fd);           /* EPOLLET on a host eventfd or a timerfd: rising readiness only */
            int edge = (want & 0x80000000u) && ((tf->kind == F_HOST && tf->gpath && !strcmp(tf->gpath, "anon_inode:[eventfd]")) || tf->kind == F_TIMER);
            if (edge) { short nw = (short)(rv & ~o->v[i].last); o->v[i].last = rv; if (!nw) continue; rv = nw; }
            else if (!rv) continue;
        }
        if (!rv) continue;
        if ((want & 0x80000000u) && fget(p, (uint64_t)o->v[i].fd)->kind == F_EVENT) {   /* EPOLLET on an eventfd: a new write only */
            l64obj *eo = fget(p, (uint64_t)o->v[i].fd)->obj;
            if ((rv & POLLIN) && eo->writes == o->v[i].seen) rv &= (short)~POLLIN;
            if (rv & POLLOUT && o->v[i].seen == eo->writes && !(rv & POLLIN)) rv &= (short)~POLLOUT;   /* writable: an edge only with a write */
            if (!rv) continue;
            o->v[i].seen = eo->writes;
        }
        {   uint8_t b[12]; uint32_t r32 = (uint16_t)rv; int j;
            for (j = 0; j < 4; j++) b[j] = (uint8_t)(r32 >> (8 * j));
            for (j = 0; j < 8; j++) b[4 + j] = (uint8_t)(o->v[i].data >> (8 * j));
            x64_write_mem(PCPU(p), evs + k * 12, b, 12); }
        if (want & (1u << 30)) o->v[i].events = 0;                   /* EPOLLONESHOT */
        k++;
    }
    if (k || !timeout_ns || timed_out(t)) return k;
    wait_deadline(t, timeout_ns);
    for (i = 0; i < o->n; i++) if (o->v[i].events) {
        if ((o->v[i].events & 0x80000000u) && o->v[i].last) continue;    /* EPOLLET, reported and not armed again: wait for epoll_ctl */
        wait_on(p, o->v[i].fd, (short)(o->v[i].events & 0xFFFF));
    }
    return block_io(t);
}
static uint64_t do_memfd(l64proc *p)
{
    char tmpl[64];
    int hf, fd = falloc(p, 0);
    if (fd < 0) return NEG(L_EMFILE);
#ifdef __AROS__
    snprintf(tmpl, sizeof tmpl, "T:qrx-memfd-XXXXXX");
#else
    snprintf(tmpl, sizeof tmpl, "/tmp/qrx-memfd-XXXXXX");
#endif
    hf = mkstemp(tmpl);
    if (hf < 0) return HERR();
    p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hf; p->fd[fd].acc = 2;
#ifdef __AROS__
    p->fd[fd].path = strdup(tmpl); host_unlink(tmpl);
#else
    unlink(tmpl);
#endif
    return (uint64_t)fd;
}

#ifdef QRX_HOST_SOCKETS
/* sockaddr: Linux layout in the guest, the host's own (macOS has sa_len) on the host */
static int sa_in(l64proc *p, uint64_t a, uint64_t len, struct sockaddr_storage *ss, socklen_t *hl)
{
    uint8_t b[128];
    unsigned fam;
    memset(ss, 0, sizeof(*ss));
    if (len < 2 || len > sizeof b) return -L_EINVAL;
    memset(b, 0, sizeof b);
    if (!x64_read_mem(PCPU(p), a, b, len)) return -L_EFAULT;
    fam = b[0] | (b[1] << 8);
    if (fam == 2) {
        struct sockaddr_in *s = (struct sockaddr_in *)ss;
        if (len < 8) return -L_EINVAL;
        s->sin_family = AF_INET; memcpy(&s->sin_port, b + 2, 2); memcpy(&s->sin_addr, b + 4, 4);
        *hl = sizeof(*s);
    } else if (fam == 10) {
        struct sockaddr_in6 *s = (struct sockaddr_in6 *)ss;
        uint32_t scope = b[24] | (b[25] << 8) | (b[26] << 16) | ((uint32_t)b[27] << 24);
        if (len < 24) return -L_EINVAL;
        s->sin6_family = AF_INET6; memcpy(&s->sin6_port, b + 2, 2); memcpy(&s->sin6_flowinfo, b + 4, 4); memcpy(&s->sin6_addr, b + 8, 16);
        s->sin6_scope_id = scope;
        *hl = sizeof(*s);
    } else if (fam == 1) {
        struct sockaddr_un *s = (struct sockaddr_un *)ss;
        char g[110], hp[1600];
        size_t n = len - 2;
        if (n > 107) n = 107;
        memcpy(g, b + 2, n); g[n] = 0;
        s->sun_family = AF_UNIX;
        if (n && !b[2]) {                                      /* abstract name: a file of its own */
            unsigned h = 2166136261u; size_t i;
            for (i = 1; i < n; i++) h = (h ^ b[2 + i]) * 16777619u;
            snprintf(s->sun_path, sizeof s->sun_path, "/tmp/.qrx-abstract-%08x", h);
        } else {
            hostpath(p, g, hp, sizeof hp);
            if (strlen(hp) >= sizeof s->sun_path) {               /* below a deep ROOT the host path is too long: a short one for it */
                unsigned h = 2166136261u; size_t i;
                for (i = 0; hp[i]; i++) h = (h ^ (uint8_t)hp[i]) * 16777619u;
                snprintf(s->sun_path, sizeof s->sun_path, "/tmp/.qrx-unix-%08x", h);
            } else snprintf(s->sun_path, sizeof s->sun_path, "%s", hp);
        }
        *hl = (socklen_t)sizeof(*s);
    } else return -L_EAFNOSUPPORT;
    return 0;
}
static void sa_out(l64proc *p, const struct sockaddr_storage *ss, uint64_t a, uint64_t lenp)
{
    uint8_t b[128];
    uint32_t n = 0, cap;
    if (!a || !lenp) return;
    memset(b, 0, sizeof b);
    cap = x64_rd32(PCPU(p), lenp);
    if (ss->ss_family == AF_INET) {
        const struct sockaddr_in *s = (const struct sockaddr_in *)ss;
        b[0] = 2; memcpy(b + 2, &s->sin_port, 2); memcpy(b + 4, &s->sin_addr, 4); n = 16;
    } else if (ss->ss_family == AF_INET6) {
        const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)ss;
        b[0] = 10; memcpy(b + 2, &s->sin6_port, 2); memcpy(b + 4, &s->sin6_flowinfo, 4); memcpy(b + 8, &s->sin6_addr, 16);
        b[24] = (uint8_t)s->sin6_scope_id; b[25] = (uint8_t)(s->sin6_scope_id >> 8); b[26] = (uint8_t)(s->sin6_scope_id >> 16); b[27] = (uint8_t)(s->sin6_scope_id >> 24);
        n = 28;
    } else if (ss->ss_family == AF_UNIX) {
        b[0] = 1; n = 2;
    }
    x64_write_mem(PCPU(p), a, b, n < cap ? n : cap);
    x64_wr32(PCPU(p), lenp, n);
}
/* Credentials between guest processes: they all share one host process, so the host kernel
 * cannot tell them apart. socketpair ends are paired by host inode, and every send records the
 * guest pid on its end; a receiver with SO_PASSCRED gets the pid of the last sender on the peer. */
typedef struct { uint64_t ino, peer; int pid; } l64cred;
static l64cred g_cred[1024];
static uint64_t sock_ino(int hfd) { struct stat st; return fstat(hfd, &st) ? 0 : (uint64_t)st.st_ino; }
static l64cred *cred_slot(uint64_t ino, int make)
{
    unsigned i, h = (unsigned)(ino * 2654435761u) & 1023u;
    for (i = 0; i < 1024; i++, h = (h + 1) & 1023u) {
        if (g_cred[h].ino == ino) return &g_cred[h];
        if (!g_cred[h].ino) { if (!make) return NULL; g_cred[h].ino = ino; return &g_cred[h]; }
    }
    return NULL;
}
static void cred_sent(l64proc *p, int hfd) { l64cred *c = cred_slot(sock_ino(hfd), 1); if (c) c->pid = p->pid; }
static int cred_peer_pid(int hfd)
{
    l64cred *c = cred_slot(sock_ino(hfd), 0), *q;
    if (!c || !c->peer || !(q = cred_slot(c->peer, 0))) return -1;
    return q->pid;
}
static uint64_t sock_new_fd(l64proc *p, int hfd, uint64_t flags)
{
    int fd = falloc(p, 0);
    if (fd < 0) { close(hfd); return NEG(L_EMFILE); }
    set_host_nonblock(hfd);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(hfd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
    p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hfd; p->fd[fd].sock = 1; p->fd[fd].nbio = 1; p->fd[fd].acc = 2;
    p->fd[fd].nonblock = (flags & 04000) != 0; p->fd[fd].cloexec = (flags & 02000000) != 0;
    return (uint64_t)fd;
}
static int host_domain(uint64_t d) { return d == 1 ? AF_UNIX : d == 2 ? AF_INET : d == 10 ? AF_INET6 : -1; }
static int host_type(uint64_t t) { t &= 0xF; return t == 1 ? SOCK_STREAM : t == 2 ? SOCK_DGRAM : t == 3 ? SOCK_RAW : t == 5 ? SOCK_SEQPACKET : -1; }
static l64file *sockf(l64proc *p, uint64_t fd) { l64file *f = fget(p, fd); return f && f->sock ? f : NULL; }
static int would_block(void)
{
    return errno == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
        || errno == EWOULDBLOCK
#endif
        ;
}
/* socket options: the common ones translated, the rest accepted */
static int sockopt_map(uint64_t level, uint64_t name, int *hl, int *hn)
{
    if (level == 1) {
        *hl = SOL_SOCKET;
        switch (name) {
        case 2: *hn = SO_REUSEADDR; return 1; case 3: *hn = SO_TYPE; return 1; case 4: *hn = SO_ERROR; return 1;
        case 6: *hn = SO_BROADCAST; return 1; case 7: *hn = SO_SNDBUF; return 1; case 8: *hn = SO_RCVBUF; return 1;
        case 9: *hn = SO_KEEPALIVE; return 1;
#ifdef SO_REUSEPORT
        case 15: *hn = SO_REUSEPORT; return 1;
#endif
        default: return 0;
        }
    }
    if (level == 6 && name == 1) { *hl = IPPROTO_TCP; *hn = TCP_NODELAY; return 1; }
    if (level == 41 && name == 26) { *hl = IPPROTO_IPV6; *hn = IPV6_V6ONLY; return 1; }
    return 0;
}
/* ---- behind an HTTP proxy (QRX_NET_PROXY, else HTTPS_PROXY / https_proxy of qrx-x64 itself, never the guest's;
 * QRX_NET_PROXY=0 turns it off): a TCP connect to a public IPv4 address becomes "CONNECT name:port" through the
 * proxy, the name taken from the DNS answers the guest received (its resolver or its own DNS client over UDP).
 * The handshake runs at the connect, the tunnel then replaces the guest's socket. IPv6 is unreachable then, so
 * programs take IPv4. As in qrx-win64's Winsock (net64.inc). QRX64_NETTRACE=1 logs the tunnels. */
static char g_px_host[256]; static int g_px_port = -1;
static int px_on(void)
{
    if (g_px_port < 0) {
        const char *e = getenv("QRX_NET_PROXY");
        g_px_port = 0;
        if (e && !strcmp(e, "0")) return 0;
        if (!e || !*e) e = getenv("HTTPS_PROXY");
        if (!e || !*e) e = getenv("https_proxy");
        if (e && *e) {
            const char *q = strstr(e, "://"), *at, *col;
            char hp[300];
            q = q ? q + 3 : e;
            if ((at = strchr(q, '@'))) q = at + 1;
            snprintf(hp, sizeof hp, "%s", q);
            hp[strcspn(hp, "/")] = 0;
            col = strrchr(hp, ':');
            g_px_port = col ? atoi(col + 1) : 80;
            if (col) hp[col - hp] = 0;
            snprintf(g_px_host, sizeof g_px_host, "%s", hp);
        }
    }
    return g_px_port > 0;
}
#define DNSMAP 2048
static struct { uint32_t ip; char name[200]; } g_dnsmap[DNSMAP];
static int g_ndnsmap, g_dnsnext;
static void dns_note(uint32_t ip, const char *name)
{
    int i;
    for (i = 0; i < g_ndnsmap; i++) if (g_dnsmap[i].ip == ip) { snprintf(g_dnsmap[i].name, sizeof g_dnsmap[i].name, "%s", name); return; }
    i = g_ndnsmap < DNSMAP ? g_ndnsmap++ : (g_dnsnext++ % DNSMAP);
    g_dnsmap[i].ip = ip; snprintf(g_dnsmap[i].name, sizeof g_dnsmap[i].name, "%s", name);
}
static const char *dns_name(uint32_t ip) { int i; for (i = 0; i < g_ndnsmap; i++) if (g_dnsmap[i].ip == ip) return g_dnsmap[i].name; return NULL; }
/* a DNS name at off (labels and pointers) into out; the offset after it in the message, 0 if broken */
static size_t dns_rdname(const uint8_t *m, size_t n, size_t off, char *out, size_t max)
{
    size_t k = 0, end = 0; int jumps = 0;
    out[0] = 0;
    while (off < n) {
        uint8_t L = m[off];
        if (!L) { if (!end) end = off + 1; out[k] = 0; return end; }
        if ((L & 0xC0) == 0xC0) { if (off + 1 >= n || ++jumps > 16) return 0; if (!end) end = off + 2; off = ((size_t)(L & 0x3F) << 8) | m[off + 1]; continue; }
        if (L > 63 || off + 1 + L > n) return 0;
        if (k && k < max - 1) out[k++] = '.';
        if (k + L >= max - 1) return 0;
        memcpy(out + k, m + off + 1, L); k += L; off += 1 + (size_t)L;
    }
    return 0;
}
/* a DNS answer (QR set, one question): its A records stand for the name asked */
static void dns_snoop(const uint8_t *m, size_t n)
{
    char q[200], an[200];
    size_t off;
    unsigned qd, ancount, i;
    if (n < 12 || !(m[2] & 0x80) || (m[2] & 0x78)) return;
    qd = (unsigned)m[4] << 8 | m[5]; ancount = (unsigned)m[6] << 8 | m[7];
    if (qd != 1 || !ancount) return;
    if (!(off = dns_rdname(m, n, 12, q, sizeof q)) || off + 4 > n) return;
    off += 4;
    for (i = 0; i < ancount && off < n; i++) {
        unsigned type, rdlen;
        if (!(off = dns_rdname(m, n, off, an, sizeof an)) || off + 10 > n) return;
        type = (unsigned)m[off] << 8 | m[off + 1]; rdlen = (unsigned)m[off + 8] << 8 | m[off + 9];
        off += 10;
        if (off + rdlen > n) return;
        if (type == 1 && rdlen == 4) dns_note((uint32_t)m[off] << 24 | (uint32_t)m[off + 1] << 16 | (uint32_t)m[off + 2] << 8 | m[off + 3], q);
        off += rdlen;
    }
}
static int sock_type(int hfd) { int t = 0; socklen_t l = sizeof t; return getsockopt(hfd, SOL_SOCKET, SO_TYPE, &t, &l) ? 0 : t; }
/* the tunnel for a connect to ip:port, put in place of hfd; 0 when it stands, else an errno */
static int px_tunnel(int hfd, uint32_t ip, int port)
{
    struct addrinfo h, *r = NULL;
    char ps[16], name[220], req[600], resp[1024];
    const char *nm = dns_name(ip);
    int fd, k = 0, code = 0, fl;
    struct timeval tv = { 20, 0 };
    if (nm) snprintf(name, sizeof name, "%s", nm);
    else snprintf(name, sizeof name, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    memset(&h, 0, sizeof h); h.ai_family = AF_UNSPEC; h.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", g_px_port);
    if (getaddrinfo(g_px_host, ps, &h, &r) || !r) return ENETUNREACH;
    fd = socket(r->ai_family, SOCK_STREAM, 0);
    if (fd < 0) { freeaddrinfo(r); return ENETUNREACH; }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, r->ai_addr, r->ai_addrlen)) { freeaddrinfo(r); close(fd); return ECONNREFUSED; }
    freeaddrinfo(r);
    snprintf(req, sizeof req, "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n", name, port, name, port);
    if (send(fd, req, strlen(req), MSG_NOSIGNAL) != (ssize_t)strlen(req)) { close(fd); return ECONNRESET; }
    while (k < (int)sizeof resp - 1) {                                   /* byte by byte: nothing of the tunnel's data is taken */
        ssize_t got = recv(fd, resp + k, 1, 0);
        if (got <= 0) { close(fd); return ECONNRESET; }
        resp[++k] = 0;
        if (k >= 4 && !strcmp(resp + k - 4, "\r\n\r\n")) break;
    }
    sscanf(resp, "HTTP/%*s %d", &code);
    if (getenv("QRX64_NETTRACE")) fprintf(stderr, "[qrx-x64] net: tunnel to %s:%d: %d\n", name, port, code);
    if (code != 200) { close(fd); return ECONNREFUSED; }
    tv.tv_sec = 0; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    fl = fcntl(hfd, F_GETFL);
    if (dup2(fd, hfd) < 0) { close(fd); return ENETUNREACH; }
    close(fd);
    if (fl >= 0) fcntl(hfd, F_SETFL, fl);
    return 0;
}
static uint64_t do_msg(l64proc *p, uint64_t fd, uint64_t msg, uint64_t flags, int send_)
{
    l64file *f = sockf(p, fd);
    struct sockaddr_storage ss;
    socklen_t hl = 0;
    uint64_t name = x64_rd64(PCPU(p), msg), namelen = x64_rd32(PCPU(p), msg + 8), iov = x64_rd64(PCPU(p), msg + 16), niov = x64_rd64(PCPU(p), msg + 24);
    uint64_t ctl = x64_rd64(PCPU(p), msg + 32), ctllen = x64_rd64(PCPU(p), msg + 40), i, total = 0;
    struct msghdr mh;
    struct iovec hv[64];
    uint8_t *bufs[64];
    union { struct cmsghdr h; uint8_t b[CMSG_SPACE(sizeof(int) * 32)]; } cb;
    ssize_t r;
    int tmpfd[32], ntmp = 0;                                     /* /dev/null opened just for sending */
    int hflags = (flags & 2 ? MSG_PEEK : 0) | (flags & 0x100 ? MSG_WAITALL : 0) | (flags & 0x20 ? MSG_TRUNC : 0);
#ifdef MSG_NOSIGNAL
    hflags |= MSG_NOSIGNAL;
#endif
    if (!f) return fget(p, fd) ? NEG(L_ENOTSOCK) : NEG(L_EBADF);
    if (niov > 64) return NEG(L_EMSGSIZE);
    memset(&mh, 0, sizeof mh);
    for (i = 0; i < niov; i++) {
        uint64_t base = x64_rd64(PCPU(p), iov + i * 16), len = x64_rd64(PCPU(p), iov + i * 16 + 8);
        if (len > (64u << 20)) len = 64u << 20;
        bufs[i] = (uint8_t *)malloc(len ? (size_t)len : 1);
        if (!bufs[i]) { while (i--) free(bufs[i]); return NEG(L_ENOMEM); }
        if (send_) x64_read_mem(PCPU(p), base, bufs[i], len);
        hv[i].iov_base = bufs[i]; hv[i].iov_len = (size_t)len;
    }
    mh.msg_iov = hv; mh.msg_iovlen = (size_t)niov;
    if (send_ && name && namelen) {
        int e = sa_in(p, name, namelen, &ss, &hl);
        if (e) { for (i = 0; i < niov; i++) free(bufs[i]); return NEG(-e); }
        mh.msg_name = &ss; mh.msg_namelen = hl;
    } else if (!send_ && name) { mh.msg_name = &ss; mh.msg_namelen = sizeof ss; }
    memset(&cb, 0, sizeof cb);
    if (send_ && ctl && ctllen >= 16) {                             /* SCM_RIGHTS: guest fds -> host fds */
        uint64_t clen = x64_rd64(PCPU(p), ctl);
        if (x64_rd32(PCPU(p), ctl + 8) == 1 && x64_rd32(PCPU(p), ctl + 12) == 1 && clen > 16) {
            int n = (int)((clen - 16) / 4), k, *hf;
            if (n > 32) n = 32;
            mh.msg_control = cb.b; mh.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
            cb.h.cmsg_level = SOL_SOCKET; cb.h.cmsg_type = SCM_RIGHTS; cb.h.cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
            hf = (int *)CMSG_DATA(&cb.h);
            for (k = 0; k < n; k++) {
                l64file *x = fget(p, x64_rd32(PCPU(p), ctl + 16 + 4 * (uint64_t)k));
                hf[k] = !x ? -1 : x->kind == F_HOST ? x->hfd : x->kind == F_DIR && x->dir ? dirfd(x->dir) : -1;   /* wineserver passes directories */
                if (x && x->kind == F_NULL) tmpfd[ntmp++] = hf[k] = open("/dev/null", x->acc == 1 ? O_WRONLY : x->acc == 2 ? O_RDWR : O_RDONLY);
            }
        }
    } else if (!send_ && ctl && ctllen) { mh.msg_control = cb.b; mh.msg_controllen = sizeof cb.b; }
    r = send_ ? sendmsg(f->hfd, &mh, hflags) : recvmsg(f->hfd, &mh, hflags);
    {   int e = errno; while (ntmp) close(tmpfd[--ntmp]); errno = e; }
    if (send_ && r >= 0) cred_sent(p, f->hfd);
    if (r < 0) {
        int e = errno;
        for (i = 0; i < niov; i++) free(bufs[i]);
        errno = e;
        if (would_block()) {
            if (f->nonblock || (flags & 0x40)) return NEG(L_EAGAIN);
            io_add(p->cur, f->hfd, send_ ? POLLOUT : POLLIN);
            return block_io(p->cur);
        }
        return HERR();
    }
    if (!send_ && r > 12 && niov >= 1 && px_on() && hv[0].iov_len >= (size_t)r && sock_type(f->hfd) == SOCK_DGRAM) dns_snoop(bufs[0], (size_t)r);
    if (!send_) {
        uint64_t left = (uint64_t)r, outctl = 0;
        struct cmsghdr *cm;
        for (i = 0; i < niov && left; i++) {
            uint64_t base = x64_rd64(PCPU(p), iov + i * 16), n = hv[i].iov_len < left ? hv[i].iov_len : left;
            x64_write_mem(PCPU(p), base, bufs[i], n); left -= n;
        }
        if (name) sa_out(p, &ss, name, msg + 8);
        for (cm = mh.msg_controllen ? CMSG_FIRSTHDR(&mh) : NULL; cm; cm = CMSG_NXTHDR(&mh, cm)) {
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {     /* host fds -> new guest fds */
                int n = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int)), k, *hf = (int *)CMSG_DATA(cm);
                if (outctl + 16 + 4 * (uint64_t)n > ctllen) { for (k = 0; k < n; k++) close(hf[k]); continue; }
                x64_wr64(PCPU(p), ctl + outctl, 16 + 4 * (uint64_t)n); x64_wr32(PCPU(p), ctl + outctl + 8, 1); x64_wr32(PCPU(p), ctl + outctl + 12, 1);
                for (k = 0; k < n; k++) {
                    int g = falloc(p, 0);
                    struct stat st;
                    if (g < 0) { close(hf[k]); g = -1; }
                    else {
                        p->fd[g].kind = F_HOST; p->fd[g].hfd = hf[k]; p->fd[g].acc_host = 1;
                        if (!fstat(hf[k], &st) && (S_ISSOCK(st.st_mode) || S_ISFIFO(st.st_mode))) { p->fd[g].sock = S_ISSOCK(st.st_mode); p->fd[g].nbio = 1; set_host_nonblock(hf[k]); }
#ifdef __linux__
                        else if (S_ISDIR(st.st_mode)) {                  /* a directory: the guest's directory kind */
                            char hl[64], hp[1100]; ssize_t L;
                            snprintf(hl, sizeof hl, "/proc/self/fd/%d", hf[k]);
                            if ((L = readlink(hl, hp, sizeof hp - 1)) > 0) {
                                hp[L] = 0;
                                p->fd[g].kind = F_DIR; p->fd[g].hfd = -1; p->fd[g].acc_host = 0;
                                p->fd[g].dir = fdopendir(hf[k]); p->fd[g].path = strdup(hp); p->fd[g].gpath = strdup(hp);
                            }
                        }
#endif
                    }
                    x64_wr32(PCPU(p), ctl + outctl + 16 + 4 * (uint64_t)k, (uint32_t)g);
                }
                outctl += (16 + 4 * (uint64_t)n + 7) & ~7ull;
            }
        }
        if (f->passcred && ctl && outctl + 32 <= ctllen) {             /* SCM_CREDENTIALS {pid, uid, gid} */
            int pid = cred_peer_pid(f->hfd);
            x64_wr64(PCPU(p), ctl + outctl, 28); x64_wr32(PCPU(p), ctl + outctl + 8, 1); x64_wr32(PCPU(p), ctl + outctl + 12, 2);
            x64_wr32(PCPU(p), ctl + outctl + 16, (uint32_t)(pid > 0 ? pid : 0)); x64_wr32(PCPU(p), ctl + outctl + 20, (uint32_t)getuid()); x64_wr32(PCPU(p), ctl + outctl + 24, (uint32_t)getgid());
            outctl += 32;
        }
        x64_wr64(PCPU(p), msg + 40, outctl);
        x64_wr32(PCPU(p), msg + 48, (mh.msg_flags & MSG_TRUNC) ? 0x20u : 0);
    }
    for (i = 0; i < niov; i++) { total += hv[i].iov_len; free(bufs[i]); }
    (void)total;
    return (uint64_t)r;
}
static uint64_t do_sock(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, int *done)
{
    struct sockaddr_storage ss;
    socklen_t hl = sizeof ss;
    l64file *f;
    int e, hfd;
    *done = 1;
    switch (nr) {
    case 41: {                                                   /* socket */
        int d = host_domain(a1), ty = host_type(a2);
        if (d < 0) return NEG(L_EAFNOSUPPORT);
        if (ty < 0) return NEG(L_EINVAL);
        hfd = socket(d, ty, d == AF_UNIX ? 0 : (int)a3);
        if (hfd < 0) return HERR();
        return sock_new_fd(p, hfd, a2); }
    case 53: {                                                   /* socketpair */
        int sv[2], ty = host_type(a2);
        uint64_t x, y;
        if (a1 != 1) return NEG(L_EOPNOTSUPP);
        if (socketpair(AF_UNIX, ty, 0, sv)) return HERR();
        x = sock_new_fd(p, sv[0], a2);
        if ((int64_t)x < 0) { close(sv[1]); return x; }
        y = sock_new_fd(p, sv[1], a2);
        if ((int64_t)y < 0) { fclose_(&p->fd[x]); return y; }
        x64_wr32(PCPU(p), a4, (uint32_t)x); x64_wr32(PCPU(p), a4 + 4, (uint32_t)y);
        {   uint64_t i1 = sock_ino(p->fd[x].hfd), i2 = sock_ino(p->fd[y].hfd);
            l64cred *c1 = cred_slot(i1, 1), *c2 = cred_slot(i2, 1);
            if (c1 && c2) { c1->peer = i2; c2->peer = i1; c1->pid = c2->pid = p->pid; } }
        return 0; }
    case 42:                                                     /* connect */
        if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK);
        if (p->cur->again) {                                     /* the wait for a connect in progress is over */
            int err = 0; socklen_t el = sizeof err;
            if (getsockopt(f->hfd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err) return NEG(lerr(err));
            if (!(host_ready(f->hfd, POLLOUT) & (POLLOUT | POLLERR | POLLHUP)) && !timed_out(p->cur)) { io_add(p->cur, f->hfd, POLLOUT); return block_io(p->cur); }
            return 0;
        }
        if ((e = sa_in(p, a2, a3, &ss, &hl))) return NEG(-e);
        if (px_on() && (ss.ss_family == AF_INET || ss.ss_family == AF_INET6) && sock_type(f->hfd) == SOCK_STREAM) {
            if (ss.ss_family == AF_INET6) {                              /* behind the proxy: IPv4 only, except loopback */
                static const uint8_t lo6[16] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1 };
                if (memcmp(&((struct sockaddr_in6 *)&ss)->sin6_addr, lo6, 16)) return NEG(L_ENETUNREACH);
            } else {
                uint32_t ip = ntohl(((struct sockaddr_in *)&ss)->sin_addr.s_addr);
                int priv = (ip >> 24) == 127 || (ip >> 24) == 10 || (ip >> 16) == 0xC0A8 || (ip >> 20) == 0xAC1 || !ip;
                if (!priv) { int err = px_tunnel(f->hfd, ip, ntohs(((struct sockaddr_in *)&ss)->sin_port)); return err ? NEG(lerr(err)) : 0; }
            }
        }
        if (connect(f->hfd, (struct sockaddr *)&ss, hl) == 0) return 0;
        if (errno == EINPROGRESS && !f->nonblock) { wait_deadline(p->cur, -1); io_add(p->cur, f->hfd, POLLOUT); return block_io(p->cur); }
        return HERR();
    case 49: if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK);   /* bind */
        if ((e = sa_in(p, a2, a3, &ss, &hl))) return NEG(-e);
        if (ss.ss_family == AF_UNIX) unlink(((struct sockaddr_un *)&ss)->sun_path[0] == '/' && strstr(((struct sockaddr_un *)&ss)->sun_path, "/.qrx-abstract-") ? ((struct sockaddr_un *)&ss)->sun_path : "");
        return bind(f->hfd, (struct sockaddr *)&ss, hl) ? HERR() : 0;
    case 50: if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK); return listen(f->hfd, (int)a2) ? HERR() : 0;
    case 43: case 288:                                           /* accept, accept4 */
        if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK);
        hfd = accept(f->hfd, (struct sockaddr *)&ss, &hl);
        if (hfd < 0) {
            if (would_block() && !f->nonblock) { io_add(p->cur, f->hfd, POLLIN); return block_io(p->cur); }
            return HERR();
        }
        sa_out(p, &ss, a2, a3);
        return sock_new_fd(p, hfd, nr == 288 ? a4 : 0);
    case 44: case 45: {                                          /* sendto, recvfrom: through do_msg */
        uint64_t m = PCPU(p)->r[X64_RSP] - 4096, iov = m + 64;   /* scratch below the red zone */
        x64_wr64(PCPU(p), iov, a2); x64_wr64(PCPU(p), iov + 8, a3);
        x64_wr64(PCPU(p), m, a5); x64_wr32(PCPU(p), m + 8, nr == 44 ? (uint32_t)a6 : (a6 ? x64_rd32(PCPU(p), a6) : 0));
        x64_wr64(PCPU(p), m + 16, iov); x64_wr64(PCPU(p), m + 24, 1); x64_wr64(PCPU(p), m + 32, 0); x64_wr64(PCPU(p), m + 40, 0); x64_wr32(PCPU(p), m + 48, 0);
        {   uint64_t r = do_msg(p, a1, m, a4, nr == 44);
            if (nr == 45 && a5 && a6 && (int64_t)r >= 0) x64_wr32(PCPU(p), a6, x64_rd32(PCPU(p), m + 8));
            return r; } }
    case 46: return do_msg(p, a1, a2, a3, 1);
    case 47: return do_msg(p, a1, a2, a3, 0);
    case 48: if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK); return shutdown(f->hfd, a2 == 0 ? SHUT_RD : a2 == 1 ? SHUT_WR : SHUT_RDWR) ? HERR() : 0;
    case 51: case 52:
        if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK);
        if ((nr == 51 ? getsockname(f->hfd, (struct sockaddr *)&ss, &hl) : getpeername(f->hfd, (struct sockaddr *)&ss, &hl))) return HERR();
        sa_out(p, &ss, a2, a3); return 0;
    case 54: case 55: {                                          /* setsockopt, getsockopt */
        int hlv, hn, v = 0;
        socklen_t vl = sizeof v;
        if (!(f = sockf(p, a1))) return NEG(L_ENOTSOCK);
        if (a2 == 1 && a3 == 16) {                               /* SO_PASSCRED: ours */
            if (nr == 54) { f->passcred = x64_rd32(PCPU(p), a4) != 0; return 0; }
            x64_wr32(PCPU(p), a4, (uint32_t)f->passcred); x64_wr32(PCPU(p), a5, 4); return 0;
        }
        if (a2 == 1 && a3 == 17 && nr == 55) {                   /* SO_PEERCRED: the guest pid on the other end */
            uint8_t b[12]; int pid = cred_peer_pid(f->hfd);
            wle(b, 0, (uint64_t)(pid > 0 ? pid : p->pid), 4); wle(b, 4, (uint64_t)getuid(), 4); wle(b, 8, (uint64_t)getgid(), 4);
            x64_write_mem(PCPU(p), a4, b, 12); x64_wr32(PCPU(p), a5, 12); return 0;
        }
        if (!sockopt_map(a2, a3, &hlv, &hn)) {
            if (nr == 55) { if (a4) x64_wr32(PCPU(p), a4, 0); if (a5) x64_wr32(PCPU(p), a5, 4); }
            return 0;
        }
        if (nr == 54) { v = (int)x64_rd32(PCPU(p), a4); return setsockopt(f->hfd, hlv, hn, &v, sizeof v) ? HERR() : 0; }
        if (getsockopt(f->hfd, hlv, hn, &v, &vl)) return HERR();
        if (hn == SO_ERROR && hlv == SOL_SOCKET && v) v = lerr(v);
        if (hn == SO_TYPE && hlv == SOL_SOCKET) v = v == SOCK_STREAM ? 1 : v == SOCK_DGRAM ? 2 : v == SOCK_RAW ? 3 : 5;
        x64_wr32(PCPU(p), a4, (uint32_t)v); x64_wr32(PCPU(p), a5, 4);
        return 0; }
    }
    (void)a6;
    *done = 0;
    return 0;
}
#endif


#ifdef QRX_SYSV_SHM
typedef struct l64shm { uint64_t a, len; void *host; struct l64shm *next; } l64shm;
static l64shm *g_shms;
#endif
static uint64_t sig_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int *done);
static uint64_t misc_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int *done)
{
    char g[1024], g2[1024], hp[1600], hp2[1600];
    uint64_t e;
    l64file *f;
    *done = 1;
    switch (nr) {
    case 28: {                                                   /* madvise */
        /* MADV_DONTNEED/MADV_REMOVE: private pages read back as zero afterwards (glibc's arenas
         * count on it when they shrink and grow again); shared pages keep their contents */
        if (a3 == 4 || a3 == 9) {
            if (a1 & X86_PAGE_MASK) return NEG(L_EINVAL);
            x64_zero_private(PCPU(p), a1, (a2 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK);
        }
        return 0; }
    case 27: {                                                   /* mincore: resident = mapped */
        uint64_t n = (a2 + X86_PAGE_MASK) / X86_PAGE_SIZE, i;
        for (i = 0; i < n; i++) { uint8_t v = x64_is_mapped(PCPU(p), a1 + i * X86_PAGE_SIZE) ? 1 : 0; if (!v) return NEG(L_ENOMEM); if (!x64_write_mem(PCPU(p), a3 + i, &v, 1)) return NEG(L_EFAULT); }
        return 0; }
    case 221: return 0;                                          /* fadvise64 */
    case 191: case 192: case 193: case 197: case 198: case 199: return NEG(61);   /* (l/f)getxattr, removexattr: ENODATA, files have none */
    case 194: case 195: case 196: return 0;                      /* (l/f)listxattr: an empty list */
    case 188: case 189: case 190: return NEG(L_EOPNOTSUPP);      /* (l/f)setxattr */
    case 73: return fget(p, a1) ? 0 : NEG(L_EBADF);              /* flock: one session, no other lockers */
    case 285: {                                                  /* fallocate: grow the file */
        struct stat st;
        if (!(f = fget(p, a1)) || f->kind != F_HOST) return NEG(L_EBADF);
        if (a2 & ~1ull) return NEG(L_EOPNOTSUPP);
        if (fstat(f->hfd, &st)) return HERR();
        if (!(a2 & 1) && (uint64_t)st.st_size < a3 + a4 && ftruncate(f->hfd, (off_t)(a3 + a4))) return HERR();
        return 0; }
    case 128: {                                                  /* rt_sigtimedwait(set, info, timeout) */
        l64thr *t = p->cur;
        uint64_t set = x64_rd64(PCPU(p), a1), d = (t->pending | p->pending) & set;
        if (d) {
            int sig = 1; uint8_t b[128];
            while (!(d & (1ull << (sig - 1)))) sig++;
            if (t->pending & (1ull << (sig - 1))) t->pending &= ~(1ull << (sig - 1)); else p->pending &= ~(1ull << (sig - 1));
            if (a2) { memset(b, 0, sizeof b); wle(b, 0, (uint64_t)sig, 4); x64_write_mem(PCPU(p), a2, b, sizeof b); }
            return (uint64_t)sig;
        }
        if (a3 && !x64_rd64(PCPU(p), a3) && !x64_rd64(PCPU(p), a3 + 8)) return NEG(L_EAGAIN);
        if (timed_out(t)) return NEG(L_EAGAIN);
        wait_deadline(t, a3 ? (int64_t)ts_ns(p, a3) : 50000000);  /* without a timeout: look again every 50 ms */
        t->wait_kind = W_SLEEP;
        return LX_BLOCK; }
    case 297: case 129: {                                        /* rt_tgsigqueueinfo, rt_sigqueueinfo: as tgkill / kill */
        int d; return sig_dispatch(p, nr == 297 ? 234 : 62, a1, nr == 297 ? a2 : a2, nr == 297 ? a3 : 0, 0, 0, &d); }
    case 125: if (a2) { uint8_t z[24]; memset(z, 0, sizeof z); x64_write_mem(PCPU(p), a2, z, sizeof z); } return 0;   /* capget: no capabilities */
    case 126: return 0;                                          /* capset */
    case 143: if (a2) x64_wr32(PCPU(p), a2, 0); return 0;       /* sched_getparam */
    case 145: return 0;                                          /* sched_getscheduler: SCHED_OTHER */
    case 144: case 142: return 0;                                /* sched_setscheduler, sched_setparam */
    case 137: case 138: {                                        /* statfs, fstatfs: struct statfs of x86-64 Linux */
        uint8_t b[120];
        struct statvfs sv;
        uint64_t type = 0xEF53;                                  /* ext4 */
        int r;
        memset(b, 0, sizeof b);
        if (nr == 137) { if ((e = at_path(p, AT_FDCWD_L, a1, g, sizeof g))) return e; hostpath(p, g, hp, sizeof hp); r = statvfs(hp, &sv);
#ifdef __linux__
            { struct statfs sf; if (!statfs(hp, &sf)) type = (uint64_t)sf.f_type; }
#endif
        } else {
            if (!(f = fget(p, a1))) return NEG(L_EBADF);
            if (f->kind != F_HOST) { memset(&sv, 0, sizeof sv); sv.f_bsize = 4096; sv.f_namemax = 255; r = 0; type = 0x01021994; }
            else { r = fstatvfs(f->hfd, &sv);
#ifdef __linux__
                { struct statfs sf; if (!fstatfs(f->hfd, &sf)) type = (uint64_t)sf.f_type; }
#endif
            }
        }
        if (r) return HERR();
        wle(b, 0, type, 8); wle(b, 8, (uint64_t)sv.f_bsize, 8); wle(b, 16, (uint64_t)sv.f_blocks, 8); wle(b, 24, (uint64_t)sv.f_bfree, 8);
        wle(b, 32, (uint64_t)sv.f_bavail, 8); wle(b, 40, (uint64_t)sv.f_files, 8); wle(b, 48, (uint64_t)sv.f_ffree, 8);
        wle(b, 64, (uint64_t)sv.f_namemax, 8); wle(b, 72, (uint64_t)(sv.f_frsize ? sv.f_frsize : sv.f_bsize), 8); wle(b, 80, (uint64_t)sv.f_flag, 8);
        x64_write_mem(PCPU(p), nr == 137 ? a2 : a2, b, sizeof b);
        return 0; }
    case 253: case 294: {                                        /* inotify_init(1): a descriptor that never fires */
        if (nr == 294 && ((uint32_t)a1 & ~(04000u | 02000000u))) return NEG(L_EINVAL);
        uint64_t r = new_obj_fd(p, F_EVENT, nr == 294 ? a1 : 0);
        return r; }
    case 254: return 1;                                          /* inotify_add_watch: a watch number */
    case 255: return 0;                                          /* inotify_rm_watch */
    case 330: case 331: case 329: case 444: case 445: case 446: case 303: case 425: case 426: case 427: return NEG(L_ENOSYS);  /* pkeys, landlock, name_to_handle_at, io_uring */
    case 86: case 88: case 265: case 266: {                      /* link, symlink, linkat, symlinkat */
        int sym = nr == 88 || nr == 266;
        if (nr == 86 || nr == 88) { if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); if ((e = at_path(p, AT_FDCWD_L, a2, g2, sizeof g2))) return e; }
        else if (nr == 265) { if ((e = at_path(p, a1, a2, g, sizeof g)) || (e = at_path(p, a3, a4, g2, sizeof g2))) return e; }
        else { if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); if ((e = at_path(p, a2, a3, g2, sizeof g2))) return e; }
        hostpath(p, g2, hp2, sizeof hp2);
#ifdef __AROS__
        if (sym) return qrx_link_make(g, hp2) ? HERR() : 0;      /* a link file (aros_compat.c) */
#else
        if (sym) return symlink(g, hp2) ? HERR() : 0;            /* the target stays a guest path */
#endif
        hostpath(p, g, hp, sizeof hp);
        return link(hp, hp2) ? HERR() : 0; }
    case 81: {                                                   /* fchdir */
        if (!(f = fget(p, a1))) return NEG(L_EBADF);
        if (f->kind != F_DIR || !f->gpath) return NEG(L_ENOTDIR);
        snprintf(p->cwd, sizeof p->cwd, "%s", f->gpath); return 0; }
    case 91: case 92: case 93: case 94: case 260: case 90: case 268: return 0;   /* fchmod chown fchown lchown fchownat chmod fchmodat */
    case 280: return 0;                                          /* utimensat */
    case 105: case 106: case 113: case 114: case 116: case 117: case 119: case 122: case 123: return 0;   /* set*id, setgroups */
    case 115: return 0;                                          /* getgroups: none */
    case 118: case 120: {                                        /* getresuid, getresgid */
        uint32_t v = (uint32_t)(nr == 118 ? getuid() : getgid());
        x64_wr32(PCPU(p), a1, v); x64_wr32(PCPU(p), a2, v); x64_wr32(PCPU(p), a3, v); return 0; }
    case 102: case 107: return (uint64_t)getuid();
    case 104: case 108: return (uint64_t)getgid();
    case 26: spage_flush(); return 0;                            /* msync */
#ifdef QRX_SYSV_SHM
    case 29: { int id = shmget((key_t)(int32_t)a1, (size_t)a2, (int)(a3 & 0x1FF) | ((a3 & 01000) ? IPC_CREAT : 0) | ((a3 & 02000) ? IPC_EXCL : 0));
        return id < 0 ? HERR() : (uint64_t)id; }
    case 30: {                                                   /* shmat: the host's segment in the guest */
        struct shmid_ds ds;
        void *h;
        uint64_t len, a;
        l64shm *m;
        if (shmctl((int)a1, IPC_STAT, &ds)) return HERR();
        len = ((uint64_t)ds.shm_segsz + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
        if ((h = shmat((int)a1, NULL, (a3 & 010000) ? SHM_RDONLY : 0)) == (void *)-1) return HERR();
        if (((uintptr_t)h & X86_PAGE_MASK) || !(a = a2 ? a2 : find_space(p, len)) || !x64_map_ext(PCPU(p), a, len, (uint8_t *)h, !(a3 & 010000))) { shmdt(h); return NEG(L_ENOMEM); }
        if ((m = (l64shm *)malloc(sizeof *m))) { m->a = a; m->len = len; m->host = h; m->next = g_shms; g_shms = m; }
        return a; }
    case 67: {                                                   /* shmdt */
        l64shm **pp, *m;
        for (pp = &g_shms; (m = *pp); pp = &m->next) if (m->a == a1) {
            x64_unmap(PCPU(p), m->a, m->len);
            *pp = m->next;
            { l64proc *q; int users = 0; for (q = g_procs; q; q = q->next) if (!q->zombie && q != p && x64_host_ptr(&q->threads->cpu, m->a) == (uint8_t *)m->host) users++;
              if (!users) shmdt(m->host); }
            free(m);
            return 0;
        }
        return NEG(L_EINVAL); }
    case 31:                                                     /* shmctl: IPC_RMID, IPC_STAT (size) */
        if ((a2 & 0xFF) == 0) return shmctl((int)a1, IPC_RMID, NULL) ? HERR() : 0;
        if ((a2 & 0xFF) == 2 && a3) { struct shmid_ds ds; uint8_t b[112]; if (shmctl((int)a1, IPC_STAT, &ds)) return HERR();
            memset(b, 0, sizeof b); wle(b, 48, (uint64_t)ds.shm_segsz, 8); wle(b, 88, (uint64_t)ds.shm_nattch, 8); x64_write_mem(PCPU(p), a3, b, sizeof b); return 0; }
        return 0;
#else
    case 29: case 30: case 31: case 67: return NEG(L_ENOSYS);
#endif
    }
    (void)a5;
    *done = 0;
    return 0;
}

/* the calls of threads, waiting and sockets; *done = 0: not one of them */
/* ================================================================ processes and signals */
#define SIGBIT(n) (1ull << ((n) - 1))
#define SIG_UNBLOCKABLE (SIGBIT(9) | SIGBIT(19))         /* SIGKILL, SIGSTOP */

static l64proc *proc_by_pid(int pid) { l64proc *q; for (q = g_procs; q; q = q->next) if (q->pid == pid && !q->zombie) return q; return NULL; }
static l64proc *proc_find(int pid) { l64proc *q; for (q = g_procs; q; q = q->next) if (q->pid == pid && !q->zombie) return q; return NULL; }

/* the end of a process: threads gone, descriptors closed, memory freed; a zombie until waited for */
static void proc_terminate(l64proc *p, int wstatus)
{
    l64thr *t;
    l64proc *q;
    int f;
    if (p->zombie) return;
    if (getenv("QRX64_FAULTS") && p != g_procs) fprintf(stderr, "qrx-x64: pid %d ends, wait status %#x\n", p->pid, wstatus);
    for (t = p->threads; t; t = t->next) {
        if (!t->dead && t->clear_tid && t->cpu.mem) x64_wr32(&t->cpu, t->clear_tid, 0);
        t->dead = 1; t->wait_kind = W_NONE; t->cpu.stop = 1;
    }
    spage_flush();
    for (f = 0; f < LX_MAXFD; f++) if (p->fd[f].kind) fclose_(&p->fd[f]);
    for (t = p->threads; t; t = t->next) if (t->cpu.mem) x64_free(&t->cpu);
    while (p->resv) { l64resv *r = p->resv; p->resv = r->next; free(r); }
    p->exited = 1; p->zombie = 1; p->wstatus = wstatus; p->nthreads = 0;
    if (p->vfork_parent) { p->vfork_parent->vfork_wait = 0; p->vfork_parent->wait_kind = W_NONE; p->vfork_parent = NULL; }
    for (q = g_procs; q; q = q->next) if (q->parent == p) q->parent = NULL;   /* orphans: nobody waits for them */
    if (p->parent && !p->parent->zombie) {
        l64proc *pp = p->parent;
        if (pp->sa[17].handler > 1) pp->pending |= SIGBIT(17);   /* SIGCHLD to a handler; ignored by default */
        for (t = pp->threads; t; t = t->next) if (!t->dead && t->wait_kind == W_CHILD) t->io_ready = 1;
    }
}
static void thread_exit(l64proc *p, l64thr *t)
{
    if (t->clear_tid) { x64_wr32(&t->cpu, t->clear_tid, 0); futex_wake(p, t->clear_tid, 1, ~0u); }
    t->dead = 1;
    t->wait_kind = W_NONE;
    t->cpu.stop = 1;
    if (--p->nthreads <= 0) proc_terminate(p, p->status << 8);
}
static int sig_default_ignored(int sig) { return sig == 17 || sig == 18 || sig == 23 || sig == 28 || (sig >= 19 && sig <= 22) || sig >= 32; }
/* deliver to a process: a thread that does not block it takes it */
static void proc_signal(l64proc *p, int sig)
{
    l64thr *t;
    if (!p || p->zombie || sig < 1 || sig > 64) return;
    if (sig == 9) { proc_terminate(p, 9); return; }
    if (p->sa[sig].handler == 1 || (p->sa[sig].handler == 0 && sig_default_ignored(sig))) return;
    for (t = p->threads; t; t = t->next) if (!t->dead && !(t->sigmask & SIGBIT(sig))) { t->pending |= SIGBIT(sig); return; }
    p->pending |= SIGBIT(sig);
}
static uint64_t deliverable(l64thr *t)
{
    l64proc *p = t->proc;
    uint64_t m = t->have_saved_mask && t->wait_kind == W_SIGSUSPEND ? t->sigmask : t->sigmask;
    return (t->pending | p->pending) & ~(m & ~SIG_UNBLOCKABLE);
}

/* x86-64 rt_sigframe: pretcode, ucontext (304 bytes), siginfo (128), the FXSAVE image apart */
static int signal_frame(l64thr *t, int sig, int code, uint64_t addr_or_pid)
{
    l64proc *p = t->proc;
    x64cpu *c = &t->cpu;
    l64sigact *a = &p->sa[sig];
    uint64_t sp = c->r[X64_RSP], fp, fr, uc, si, oldmask = t->have_saved_mask ? t->saved_mask : t->sigmask;
    uint8_t b[440];
    int i, onstack = 0;
    static const int order[18] = { X64_R8, X64_R9, X64_R10, X64_R11, X64_R12, X64_R13, X64_R14, X64_R15, X64_RDI, X64_RSI, X64_RBP, X64_RBX, X64_RDX, X64_RAX, X64_RCX, X64_RSP, -1, -2 };
    if ((a->flags & 0x08000000) && t->ss_size && !(t->ss_flags & 2) && !(sp >= t->ss_sp && sp < t->ss_sp + t->ss_size)) { sp = t->ss_sp + t->ss_size; onstack = 1; }
    else sp -= 128;                                              /* the red zone */
    fp = (sp - 512) & ~63ull;
    fr = ((fp - 440) & ~15ull) - 8;
    uc = fr + 8; si = uc + 304;
    if (!x64_save_fpu(c, fp)) return 0;
    memset(b, 0, sizeof b);
    wle(b, 0, a->restorer, 8);
    wle(b, 8, 1, 8);                                             /* uc_flags: UC_FP_XSTATE off, just fp */
    wle(b, 8 + 16, t->ss_sp, 8); wle(b, 8 + 24, onstack ? 1 : (t->ss_size ? 0 : 2), 4); wle(b, 8 + 32, t->ss_size, 8);
    for (i = 0; i < 16; i++) wle(b, 8 + 40 + (unsigned)i * 8, c->r[order[i]], 8);
    wle(b, 8 + 40 + 128, c->eip, 8);
    wle(b, 8 + 40 + 136, x64_get_flags(c), 8);
    wle(b, 8 + 40 + 144, 0x33, 2); wle(b, 8 + 40 + 150, 0x2B, 2);
    wle(b, 8 + 40 + 160, code == 1 || code == 2 ? 14 : 0, 8);   /* trapno */
    wle(b, 8 + 40 + 168, oldmask, 8);
    wle(b, 8 + 40 + 176, sig == 11 ? addr_or_pid : 0, 8);       /* cr2 */
    wle(b, 8 + 40 + 184, fp, 8);                                 /* fpstate */
    wle(b, 8 + 296, oldmask, 8);                                 /* uc_sigmask */
    wle(b, 312, (uint64_t)sig, 4);
    wle(b, 312 + 8, (uint64_t)(int64_t)code, 4);
    wle(b, 312 + 16, addr_or_pid, 8);                            /* si_addr, or si_pid + si_uid */
    if (!x64_write_mem(c, fr, b, sizeof b)) return 0;
    c->r[X64_RSP] = fr;
    c->r[X64_RDI] = (uint64_t)sig; c->r[X64_RSI] = si; c->r[X64_RDX] = uc; c->r[X64_RAX] = 0;
    c->eip = a->handler;
    x64_set_flags(c, x64_get_flags(c) & ~(X86_DF | X86_TF));
    t->sigmask |= a->mask | ((a->flags & 0x40000000) ? 0 : SIGBIT(sig));   /* SA_NODEFER */
    t->sigmask &= ~SIG_UNBLOCKABLE;
    t->have_saved_mask = 0;
    if (a->flags & 0x80000000u) { a->handler = 0; a->flags &= ~0x04u; }    /* SA_RESETHAND */
    return 1;
}
static uint64_t do_sigreturn(l64thr *t)
{
    x64cpu *c = &t->cpu;
    uint64_t uc = c->r[X64_RSP];                                 /* the handler's ret popped pretcode */
    uint8_t b[304];
    int i;
    static const int order[16] = { X64_R8, X64_R9, X64_R10, X64_R11, X64_R12, X64_R13, X64_R14, X64_R15, X64_RDI, X64_RSI, X64_RBP, X64_RBX, X64_RDX, X64_RAX, X64_RCX, X64_RSP };
    if (!x64_read_mem(c, uc, b, sizeof b)) { proc_terminate(t->proc, 11); return LX_NORET; }
    for (i = 0; i < 16; i++) c->r[order[i]] = le64(b + 40 + i * 8);
    c->eip = le64(b + 40 + 128);
    x64_set_flags(c, (x64_get_flags(c) & ~0x00244DD5u) | ((uint32_t)le64(b + 40 + 136) & 0x00244DD5u));
    if (le64(b + 40 + 184)) x64_load_fpu(c, le64(b + 40 + 184));
    t->sigmask = le64(b + 296) & ~SIG_UNBLOCKABLE;
    return LX_NORET;
}
/* a thread that waits in a system call gets a signal: EINTR, or SA_RESTART runs the call again */
static void interrupt_wait(l64thr *t, int sig)
{
    x64cpu *c = &t->cpu;
    int restart = (t->proc->sa[sig].flags & 0x10000000) &&
                  (t->wait_nr <= 1 || t->wait_nr == 17 || t->wait_nr == 18 || t->wait_nr == 19 || t->wait_nr == 20 || t->wait_nr == 43 ||
                   t->wait_nr == 288 || t->wait_nr == 61 || t->wait_nr == 247 || (t->wait_nr >= 44 && t->wait_nr <= 47) || t->wait_nr == 42);
    if (!t->in_wait) return;
    if (t->wait_kind == W_SIGSUSPEND || !restart) { c->eip += 2; c->r[X64_RAX] = NEG(L_EINTR); }
    t->in_wait = 0; t->wait_kind = W_NONE; t->fx_addr = 0;
}
/* before a thread runs: signals that are due. Returns 0 when its process ended. */
static int deliver_signals(l64thr *t)
{
    l64proc *p = t->proc;
    uint64_t d;
    while (!p->zombie && (d = deliverable(t))) {
        int sig = 1;
        while (!(d & SIGBIT(sig))) sig++;
        if (t->pending & SIGBIT(sig)) t->pending &= ~SIGBIT(sig); else p->pending &= ~SIGBIT(sig);
        if (p->sa[sig].handler == 1 || (p->sa[sig].handler == 0 && sig_default_ignored(sig))) continue;
        if (p->sa[sig].handler == 0) {
            if (getenv("QRX64_FAULTS")) fprintf(stderr, "qrx-x64: pid %d ends by signal %d (default action)\n", p->pid, sig);
            proc_terminate(p, sig); return 0; }
        interrupt_wait(t, sig);
        if (!signal_frame(t, sig, 0, (uint64_t)p->pid)) { proc_terminate(p, 11); return 0; }
    }
    return !p->zombie;
}

/* fork: a copy of the process with the calling thread only; vfork: the memory shared */
static void fd_copy_all(l64proc *dst, l64proc *src)
{
    int i;
    for (i = 0; i < LX_MAXFD; i++) if (src->fd[i].kind) fd_clone(&dst->fd[i], &src->fd[i]);
}
static uint64_t do_fork(l64proc *p, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid, uint64_t tls, int vfork)
{
    l64thr *t = p->cur, *nt;
    l64proc *np, **pp;
    l64resv *r;
    if (!(np = (l64proc *)calloc(1, sizeof(*np))) || !(nt = (l64thr *)calloc(1, sizeof(*nt)))) { free(np); return NEG(L_ENOMEM); }
    memcpy(&nt->cpu, &t->cpu, sizeof(nt->cpu));
    if (vfork) t->cpu.mem->refs++;
    else if (!(nt->cpu.mem = x64_mem_clone(t->cpu.mem))) { free(nt); free(np); return NEG(L_ENOMEM); }
    x64_tlb_flush(&nt->cpu);
    nt->cpu.jb = NULL; nt->cpu.stop = 0; nt->cpu.fault = 0;
    nt->cpu.r[X64_RAX] = 0;
    if (stack) nt->cpu.r[X64_RSP] = stack;
    if (flags & 0x80000) nt->cpu.fs_base = tls;
    nt->cpu.user = nt;
    nt->proc = np;
    nt->sigmask = t->sigmask;
    nt->ss_sp = t->ss_sp; nt->ss_size = t->ss_size; nt->ss_flags = t->ss_flags;
    np->pid = nt->tid = g_next_pid++;
    np->parent = p;
    np->threads = np->cur = nt; np->nthreads = 1;
    np->o = p->o;
    memcpy(np->cwd, p->cwd, sizeof np->cwd); memcpy(np->exe, p->exe, sizeof np->exe);
    np->brk_base = p->brk_base; np->brk_cur = p->brk_cur; np->mmap_next = p->mmap_next;
    for (r = p->resv; r; r = r->next) resv_add(np, r->a, r->b);
    np->umask_v = p->umask_v;
    memcpy(np->sa, p->sa, sizeof np->sa);
    if (p->cmdline && (np->cmdline = (char *)malloc(p->cmdline_n + 1))) { memcpy(np->cmdline, p->cmdline, p->cmdline_n); np->cmdline_n = p->cmdline_n; }
    if (p->environ_ && (np->environ_ = (char *)malloc(p->environ_n + 1))) { memcpy(np->environ_, p->environ_, p->environ_n); np->environ_n = p->environ_n; }
    if (p->auxv && (np->auxv = (char *)malloc(p->auxv_n + 1))) { memcpy(np->auxv, p->auxv, p->auxv_n); np->auxv_n = p->auxv_n; }
    fd_copy_all(np, p);
    if (flags & 0x100000) x64_wr32(PCPU(p), ptid, (uint32_t)np->pid);     /* CLONE_PARENT_SETTID */
    if (flags & 0x01000000) x64_wr32(&nt->cpu, ctid, (uint32_t)np->pid);  /* CLONE_CHILD_SETTID */
    if (flags & 0x200000) nt->clear_tid = ctid;
    for (pp = &g_procs; *pp; pp = &(*pp)->next) ;
    *pp = np;
    if (vfork) { np->vfork_parent = t; t->vfork_wait = 1; }
    return (uint64_t)np->pid;
}

static int read_strv(l64proc *p, uint64_t a, char ***out)
{
    char **v = NULL, buf[4096];
    int n = 0;
    *out = NULL;
    if (a) for (;; n++) {
        uint64_t s = x64_rd64(PCPU(p), a + (uint64_t)n * 8);
        char **nv;
        if (!s) break;
        if (n > 4096 || !gstr(p, s, buf, sizeof buf)) { while (n--) free(v[n]); free(v); return -1; }
        if (!(nv = (char **)realloc(v, sizeof(char *) * (size_t)(n + 2)))) { while (n--) free(v[n]); free(v); return -1; }
        v = nv; v[n] = strdup(buf);
    }
    if (!v && !(v = (char **)calloc(1, sizeof(char *)))) return -1;
    v[n] = NULL;
    *out = v;
    return n;
}
static void free_strv(char **v) { int i; if (!v) return; for (i = 0; v[i]; i++) free(v[i]); free(v); }

/* execve: checked before the point of no return; "#!" scripts through their interpreter */
static uint64_t do_execve(l64proc *p, uint64_t pa, uint64_t av, uint64_t ev)
{
    l64thr *t = p->cur, *x;
    char g[1024], hp[1600], **argv, **envp, **nargv = NULL;
    uint8_t hdr[256];
    FILE *fh;
    size_t n;
    int argc, i, depth;
    const char *err;
    if (!gstr(p, pa, g, sizeof g)) return NEG(L_EFAULT);
    {   char ab[1536];                                           /* /proc/self/exe: the program itself */
        normalize(ab, sizeof ab, p->cwd, g);
        if (!strcmp(ab, "/proc/self/exe") || !strcmp(ab, "/proc/thread-self/exe")) snprintf(g, sizeof g, "%s", p->exe);
        else { int pid2; char tail[16]; if (sscanf(ab, "/proc/%d/ex%15s", &pid2, tail) == 2 && !strcmp(tail, "e") && proc_by_pid(pid2)) snprintf(g, sizeof g, "%s", proc_by_pid(pid2)->exe); } }
    if ((argc = read_strv(p, av, &argv)) < 0) return NEG(L_EFAULT);
    if (read_strv(p, ev, &envp) < 0) { free_strv(argv); return NEG(L_EFAULT); }
    for (depth = 0;; depth++) {
        hostpath(p, g, hp, sizeof hp);
        if (!(fh = fopen(hp, "rb"))) { int e = errno; free_strv(argv); free_strv(envp); return NEG(lerr(e)); }
        n = fread(hdr, 1, sizeof hdr - 1, fh); fclose(fh); hdr[n] = 0;
        if (n >= 4 && !memcmp(hdr, "\177ELF", 4)) {
            if (n < 20 || hdr[4] != 2 || hdr[18] != 62) { free_strv(argv); free_strv(envp); return NEG(8); }   /* ENOEXEC: not x86-64 */
            break;
        }
        if (n >= 2 && hdr[0] == '#' && hdr[1] == '!' && depth < 4) {
            char *s = (char *)hdr + 2, *e, *interp, *arg = NULL;
            int k = 0, m = 0;
            while (*s == ' ' || *s == '\t') s++;
            e = s; while (*e && *e != '\n' && *e != ' ' && *e != '\t') e++;
            interp = strndup(s, (size_t)(e - s));
            s = e; while (*s == ' ' || *s == '\t') s++;
            e = s; while (*e && *e != '\n') e++;
            while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
            if (e > s) arg = strndup(s, (size_t)(e - s));
            nargv = (char **)calloc((size_t)argc + 4, sizeof(char *));
            nargv[k++] = strdup(interp);
            if (arg) nargv[k++] = arg;
            nargv[k++] = strdup(g);
            for (m = 1; m < argc; m++) nargv[k++] = argv[m];
            free(argv[0]); free(argv);
            argv = nargv; argc = k;
            snprintf(g, sizeof g, "%s", interp);
            free(interp);
            continue;
        }
        free_strv(argv); free_strv(envp);
        return NEG(8);
    }
    if (p->o->trace || getenv("QRX64_FAULTS")) {                 /* which process is which */
        fprintf(stderr, "qrx-x64: pid %d execve %s", p->pid, g);
        for (i = 1; i < argc; i++) fprintf(stderr, " %.200s", argv[i]);
        fputc('\n', stderr);
    }
    /* the point of no return */
    for (x = p->threads; x; x = x->next) if (x != t && !x->dead) { x->dead = 1; if (x->cpu.mem) x64_free(&x->cpu); }
    p->nthreads = 1;
    for (i = 0; i < LX_MAXFD; i++) if (p->fd[i].kind && p->fd[i].cloexec) fclose_(&p->fd[i]);
    for (i = 1; i <= 64; i++) if (p->sa[i].handler > 1) { p->sa[i].handler = 0; p->sa[i].flags = 0; p->sa[i].mask = 0; }
    while (p->resv) { l64resv *r = p->resv; p->resv = r->next; free(r); }
    t->ss_sp = t->ss_size = 0; t->ss_flags = 0; t->clear_tid = 0;
    {   int tid = t->tid; uint64_t mask = t->sigmask, ic = x64_icount(&t->cpu), bud = t->cpu.budget;
        jmp_buf *jb = t->cpu.jb;                                 /* we are inside its run loop */
        x64_free(&t->cpu);
        x64_init(&t->cpu);
        t->cpu.jb = jb; t->cpu.icount = ic; t->cpu.budget = bud;
        t->cpu.user = t; t->tid = tid; t->sigmask = mask; }
    if (p->vfork_parent) { p->vfork_parent->vfork_wait = 0; p->vfork_parent->wait_kind = W_NONE; p->vfork_parent = NULL; }
    err = exec_image(p, g, argc, argv, envp);
    free_strv(argv); free_strv(envp);
    if (err) { fprintf(stderr, "qrx-x64: execve %s: %s\n", g, err); proc_terminate(p, 127 << 8); }
    return LX_NORET;
}

static uint64_t do_wait(l64proc *p, int64_t pid, uint64_t statp, uint64_t opt, uint64_t infop, int waitid_)
{
    l64thr *t = p->cur;
    l64proc *q, **pp;
    int any = 0;
    for (pp = &g_procs; (q = *pp); pp = &q->next) {
        if (q->parent != p || (pid > 0 && q->pid != pid)) continue;
        any = 1;
        if (!q->zombie) continue;
        if (waitid_) {
            uint8_t b[128];
            int st = q->wstatus;
            memset(b, 0, sizeof b);
            wle(b, 0, 17, 4); wle(b, 8, (st & 0x7F) ? 2 : 1, 4);          /* SIGCHLD, CLD_KILLED / CLD_EXITED */
            wle(b, 16, (uint64_t)q->pid, 4); wle(b, 20, 1000, 4); wle(b, 24, (uint64_t)((st & 0x7F) ? (st & 0x7F) : (st >> 8) & 0xFF), 4);
            if (infop) x64_write_mem(PCPU(p), infop, b, sizeof b);
        } else if (statp) x64_wr32(PCPU(p), statp, (uint32_t)q->wstatus);
        {   int r = q->pid;
            if (!(waitid_ && (opt & 0x1000000))) { l64thr *x; *pp = q->next; while (q->threads) { x = q->threads; q->threads = x->next; free(x); } free(q); }
            return (uint64_t)r; }
    }
    if (!any) return NEG(L_ECHILD);
    if (opt & 1) { if (waitid_ && infop) { uint8_t z[128]; memset(z, 0, sizeof z); x64_write_mem(PCPU(p), infop, z, sizeof z); } return 0; }  /* WNOHANG */
    t->wait_kind = W_CHILD; t->io_ready = 0;
    return LX_BLOCK;
}

static uint64_t sig_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int *done)
{
    l64thr *t = p->cur;
    *done = 1;
    switch (nr) {
    case 13: {                                                   /* rt_sigaction */
        uint8_t b[32];
        if (a1 < 1 || a1 > 64 || ((a1 == 9 || a1 == 19) && a2)) return NEG(L_EINVAL);
        if (a3) { memset(b, 0, sizeof b); wle(b, 0, p->sa[a1].handler, 8); wle(b, 8, p->sa[a1].flags, 8); wle(b, 16, p->sa[a1].restorer, 8); wle(b, 24, p->sa[a1].mask, 8); x64_write_mem(PCPU(p), a3, b, sizeof b); }
        if (a2) {
            p->sa[a1].handler = x64_rd64(PCPU(p), a2); p->sa[a1].flags = x64_rd64(PCPU(p), a2 + 8);
            p->sa[a1].restorer = x64_rd64(PCPU(p), a2 + 16); p->sa[a1].mask = x64_rd64(PCPU(p), a2 + 24) & ~SIG_UNBLOCKABLE;
            if (p->sa[a1].handler == 1 || (p->sa[a1].handler == 0 && sig_default_ignored((int)a1))) { l64thr *x; p->pending &= ~SIGBIT(a1); for (x = p->threads; x; x = x->next) x->pending &= ~SIGBIT(a1); }
        }
        return 0; }
    case 14: {                                                   /* rt_sigprocmask */
        uint64_t old = t->sigmask;
        if (a2) {
            uint64_t m = x64_rd64(PCPU(p), a2);
            if (a1 == 0) t->sigmask |= m; else if (a1 == 1) t->sigmask &= ~m; else if (a1 == 2) t->sigmask = m; else return NEG(L_EINVAL);
            t->sigmask &= ~SIG_UNBLOCKABLE;
            if (deliverable(t)) t->cpu.stop = 1;                 /* unblocked and pending: now */
        }
        if (a3) x64_wr64(PCPU(p), a3, old);
        return 0; }
    case 15: return do_sigreturn(t);
    case 127: x64_wr64(PCPU(p), a1, (t->pending | p->pending) & t->sigmask); return 0;
    case 34: case 130:                                           /* pause, rt_sigsuspend */
        if (t->again) { t->wait_kind = W_SIGSUSPEND; return LX_BLOCK; }
        t->saved_mask = t->sigmask; t->have_saved_mask = 1;
        if (nr == 130) t->sigmask = x64_rd64(PCPU(p), a1) & ~SIG_UNBLOCKABLE;
        t->wait_kind = W_SIGSUSPEND;
        return LX_BLOCK;
    case 131: {                                                  /* sigaltstack */
        if (a2) { uint8_t b[24]; memset(b, 0, sizeof b); wle(b, 0, t->ss_sp, 8); wle(b, 8, t->ss_size ? (uint64_t)t->ss_flags : 2, 4); wle(b, 16, t->ss_size, 8); x64_write_mem(PCPU(p), a2, b, sizeof b); }
        if (a1) { t->ss_sp = x64_rd64(PCPU(p), a1); t->ss_flags = (int)x64_rd32(PCPU(p), a1 + 8); t->ss_size = x64_rd64(PCPU(p), a1 + 16); if (t->ss_flags & 2) t->ss_size = 0; }
        return 0; }
    case 62: {                                                   /* kill */
        int64_t pid = (int64_t)a1;
        l64proc *q;
        if (a2 > 64) return NEG(L_EINVAL);
        if (pid > 0) { if (!(q = proc_find((int)pid))) return NEG(3); if (a2) proc_signal(q, (int)a2); }
        else if (a2) proc_signal(p, (int)a2);                    /* the process group: here, this process */
        if (a2) t->cpu.stop = 1;
        return 0; }
    case 200: case 234: {                                        /* tkill, tgkill */
        int tid = (int)(nr == 200 ? a1 : a2), sig = (int)(nr == 200 ? a2 : a3);
        l64proc *q; l64thr *x = NULL;
        for (q = g_procs; q && !x; q = q->next) if (!q->zombie) for (x = q->threads; x; x = x->next) if (x->tid == tid && !x->dead) break;
        if (!x) return NEG(3);
        if (sig < 0 || sig > 64) return NEG(L_EINVAL);
        if (!sig) return 0;
        if (sig == 9) proc_terminate(x->proc, 9);
        else if (x->proc->sa[sig].handler == 1 || (x->proc->sa[sig].handler == 0 && sig_default_ignored(sig))) ;
        else x->pending |= SIGBIT(sig);
        t->cpu.stop = 1;
        return 0; }
    case 37: {                                                   /* alarm */
        uint64_t now = now_ns(1), left = p->alarm_at > now ? (p->alarm_at - now + 999999999u) / 1000000000u : 0;
        p->alarm_at = a1 ? now + a1 * 1000000000ull : 0; p->alarm_every = 0;
        return left; }
    case 38: {                                                   /* setitimer: ITIMER_REAL */
        uint64_t now = now_ns(1);
        if (a1 != 0) return NEG(L_EINVAL);
        if (a3) { uint64_t left = p->alarm_at > now ? p->alarm_at - now : 0;
            x64_wr64(PCPU(p), a3, p->alarm_every / 1000000000u); x64_wr64(PCPU(p), a3 + 8, p->alarm_every % 1000000000u / 1000u);
            x64_wr64(PCPU(p), a3 + 16, left / 1000000000u); x64_wr64(PCPU(p), a3 + 24, left % 1000000000u / 1000u); }
        if (a2) {
            uint64_t iv = x64_rd64(PCPU(p), a2) * 1000000000ull + x64_rd64(PCPU(p), a2 + 8) * 1000u;
            uint64_t v = x64_rd64(PCPU(p), a2 + 16) * 1000000000ull + x64_rd64(PCPU(p), a2 + 24) * 1000u;
            p->alarm_every = iv; p->alarm_at = v ? now + v : 0;
        }
        return 0; }
    case 57: return do_fork(p, 17, 0, 0, 0, 0, 0);               /* fork */
    case 58: return do_fork(p, 17, 0, 0, 0, 0, 1);               /* vfork */
    case 56:                                                     /* clone: thread, or fork/vfork */
        if (a1 & 0x10000) return do_clone(p, a1, a2, a3, a4, a5);  /* CLONE_THREAD */
        return do_fork(p, a1, a2, a3, a4, a5, (a1 & 0x4000) != 0);
    case 59: return do_execve(p, a1, a2, a3);
    case 61: return do_wait(p, (int64_t)(int32_t)a1, a2, a3, 0, 0);
    case 247: return do_wait(p, a1 == 1 ? (int64_t)(int32_t)a2 : -1, 0, a4, a3, 1);
    case 39: return (uint64_t)p->pid;
    case 110: return p->parent && !p->parent->zombie ? (uint64_t)p->parent->pid : 1;
    case 111: case 112: case 121: case 124: return (uint64_t)g_procs->pid;   /* one session, one group */
    case 109: return 0;
    case 60: thread_exit(p, t); if (p->zombie) p->wstatus = (int)(a1 & 0xFF) << 8; return 0;
    case 231: proc_terminate(p, (int)(a1 & 0xFF) << 8); return 0;
    }
    *done = 0;
    return 0;
}

#include "loop.inc"
static int loop_fionread(l64file *f) { return f->loop && f->loop->rx ? (int)f->loop->rx->bytes : 0; }
/* socket calls on service sockets, before (or, without host sockets, instead of) the host's */
static uint64_t svc_msg(l64proc *p, l64file *f, uint64_t msg, int send_)
{
    uint64_t iov = x64_rd64(PCPU(p), msg + 16), niov = x64_rd64(PCPU(p), msg + 24), i, tot = 0;
    for (i = 0; i < niov && i < 1024; i++) {
        uint64_t base = x64_rd64(PCPU(p), iov + i * 16), len = x64_rd64(PCPU(p), iov + i * 16 + 8), r;
        if (!len) continue;
        if (!send_ && tot && svc_ready(f->svc) <= 0) break;            /* what is there; no wait after the first bytes */
        r = svc_rw(p, f, base, len, send_);
        if ((int64_t)r < 0) return tot ? tot : r;
        tot += r;
        if (r < len) break;
    }
    if (!send_) {
        if (x64_rd64(PCPU(p), msg)) x64_wr32(PCPU(p), msg + 8, 0);     /* no peer address */
        x64_wr64(PCPU(p), msg + 40, 0); x64_wr32(PCPU(p), msg + 48, 0);   /* no control data, no flags */
    }
    return tot;
}
static uint64_t svc_sock(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, int *done)
{
    l64file *f;
    *done = 1;
#if 0
    if (nr == 41) {                                              /* (AF_UNIX sockets are loop.inc's on AROS) */
        int fd;
        if (a1 != 1 || (a2 & 0xF) != 1) return NEG(L_EAFNOSUPPORT);
        if ((fd = falloc(p, 0)) < 0) return NEG(L_EMFILE);
        p->fd[fd].kind = F_SVC; p->fd[fd].sock = 1; p->fd[fd].acc = 2; p->fd[fd].hfd = -1;
        p->fd[fd].nonblock = (a2 & 04000) != 0; p->fd[fd].cloexec = (a2 & 02000000) != 0;
        return (uint64_t)fd;
    }
#endif
    if (nr == 41 || nr == 53) { *done = 0; return 0; }
    f = fget(p, a1);
    if (nr == 42 && f && (f->kind == F_SVC || (f->kind == F_HOST && f->sock) || (f->kind == F_LOOP && f->loop && !f->loop->rx && !f->loop->tx))) {
        uint8_t sa[112];
        char path[112];
        int kind;
        l64svc *sv;
        if (f->kind == F_SVC && f->svc) return NEG(106);           /* EISCONN */
        if (a3 < 3 || a3 > sizeof sa) { if (f->kind == F_SVC) return NEG(L_EINVAL); *done = 0; return 0; }
        x64_read_mem(PCPU(p), a2, sa, a3);
        if (sa[0] != 1 || sa[1] != 0) { if (f->kind == F_SVC) return NEG(L_EAFNOSUPPORT); *done = 0; return 0; }
        {   size_t off = sa[2] ? 2 : 3, L = (size_t)a3 - off;       /* pathname, or abstract (leading NUL) */
            memcpy(path, sa + off, L); path[L] = 0; }
        kind = svc_for_path(path);
        if (!kind) { if (f->kind == F_SVC) return NEG(L_ENOENT); *done = 0; return 0; }
        if (f->kind == F_LOOP) { lend_drop(f->loop); f->loop = NULL; }
        if (!(sv = (l64svc *)calloc(1, sizeof *sv))) return NEG(L_ENOMEM);
        sv->refs = 1; sv->kind = kind;
        if (kind == SVC_X11) sv->p = qxs_new(); else { qdb_set_pid(p->pid); sv->p = qdb_new(); }
        if (!sv->p) { free(sv); return NEG(L_ECONNREFUSED); }
        if (f->kind == F_HOST && f->hfd > 2) close(f->hfd);
        f->kind = F_SVC; f->hfd = -1; f->nbio = 0; f->sock = 1; f->svc = sv;
        return 0;
    }
    if (!f || f->kind != F_SVC) { *done = 0; return 0; }
    switch (nr) {
    case 42: return NEG(106);
    case 43: case 288: case 49: case 50: return NEG(L_EINVAL);
    case 44: return svc_rw(p, f, a2, a3, 1);                      /* sendto */
    case 45: { uint64_t r = svc_rw(p, f, a2, a3, 0); if ((int64_t)r >= 0 && a5 && a6) x64_wr32(PCPU(p), a6, 0); return r; }
    case 46: return svc_msg(p, f, a2, 1);
    case 47: return svc_msg(p, f, a2, 0);
    case 48: return 0;                                           /* shutdown */
    case 51: case 52: {                                          /* getsockname, getpeername: AF_UNIX, no path */
        if (a2 && a3 && x64_rd32(PCPU(p), a3) >= 2) { uint8_t b[2] = { 1, 0 }; x64_write_mem(PCPU(p), a2, b, 2); x64_wr32(PCPU(p), a3, 2); }
        return 0; }
    case 54: return 0;                                           /* setsockopt */
    case 55: {                                                   /* getsockopt(fd, level, name, val, len) */
        uint32_t room = a5 ? x64_rd32(PCPU(p), a5) : 0;
        if (a2 == 1 && a3 == 17 && room >= 12) {                 /* SO_PEERCRED: this process */
            x64_wr32(PCPU(p), a4, (uint32_t)p->pid); x64_wr32(PCPU(p), a4 + 4, 0); x64_wr32(PCPU(p), a4 + 8, 0); x64_wr32(PCPU(p), a5, 12); return 0; }
        if (room >= 4) {
            uint32_t v = 0;
            if (a2 == 1 && a3 == 3) v = 1;                       /* SO_TYPE: SOCK_STREAM */
            else if (a2 == 1 && (a3 == 7 || a3 == 8)) v = 212992; /* SO_SNDBUF, SO_RCVBUF */
            x64_wr32(PCPU(p), a4, v); x64_wr32(PCPU(p), a5, 4);
        }
        return 0; }
    }
    *done = 0;
    return 0;
}
static uint64_t ext_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, int *done)
{
    l64thr *t = p->cur;
    l64file *f;
    *done = 1;
    {   int d; uint64_t r = sig_dispatch(p, nr, a1, a2, a3, a4, a5, &d); if (d) return r; }
    {   int d; uint64_t r = misc_dispatch(p, nr, a1, a2, a3, a4, a5, &d); if (d) return r; }
    switch (nr) {
    case 435: return NEG(L_ENOSYS);                              /* clone3: glibc falls back to clone */
    case 202: return do_futex(p, a1, a2, a3, a4, a5, a6);
    case 186: return (uint64_t)t->tid;
    case 218: t->clear_tid = a1; return (uint64_t)t->tid;        /* set_tid_address */
    case 24: t->cpu.stop = 1; return 0;                          /* sched_yield: next thread */
    case 35: case 230: {                                         /* nanosleep, clock_nanosleep */
        uint64_t ts = nr == 35 ? a1 : a3;
        if (!t->again) {
            uint64_t d = ts_ns(p, ts);
            if (nr == 230 && (a2 & 1)) { uint64_t now = now_ns(a1 != 0); d = d > now ? d - now : 0; }
            if (!d) return 0;
            wait_deadline(t, (int64_t)d);
        } else if (timed_out(t)) return 0;
        t->wait_kind = W_SLEEP;
        return LX_BLOCK; }
    case 7: return do_poll(p, a1, a2, (int64_t)a3 < 0 ? -1 : (int64_t)a3 * 1000000);
    case 271: return do_poll(p, a1, a2, a3 ? (int64_t)ts_ns(p, a3) : -1);
    case 23: return do_select(p, a1, a2, a3, a4, a5 ? (int64_t)(x64_rd64(PCPU(p), a5) * 1000000000ull + x64_rd64(PCPU(p), a5 + 8) * 1000u) : -1);
    case 270: return do_select(p, a1, a2, a3, a4, a5 ? (int64_t)ts_ns(p, a5) : -1);
    case 213: case 291:
        if (nr == 291 && ((uint32_t)a1 & ~02000000u)) return NEG(L_EINVAL);
        if (nr == 213 && (int32_t)a1 <= 0) return NEG(L_EINVAL);
        return new_obj_fd(p, F_EPOLL, nr == 291 ? (a1 & 02000000) : 0);
    case 233: return do_epoll_ctl(p, a1, a2, a3, a4);
    case 232: case 281: return do_epoll_wait(p, a1, a2, a3, (int64_t)(int32_t)a4 < 0 ? -1 : (int64_t)(int32_t)a4 * 1000000);
    case 441: return do_epoll_wait(p, a1, a2, a3, a4 ? (int64_t)ts_ns(p, a4) : -1);
    case 283: {                                                  /* timerfd_create(clock, flags) */
        uint64_t fd;
        if ((uint32_t)a1 != 0 && (uint32_t)a1 != 1 && (uint32_t)a1 != 7 && (uint32_t)a1 != 8 && (uint32_t)a1 != 9) return NEG(L_EINVAL);
        fd = new_obj_fd(p, F_TIMER, a2);
        if ((int64_t)fd >= 0) { p->fd[fd].obj->t_mono = (uint32_t)a1 != 0 && (uint32_t)a1 != 8; p->fd[fd].gpath = strdup("anon_inode:[timerfd]"); }
        return fd; }
    case 286: case 287: {                                        /* timerfd_settime(fd, flags, new, old), timerfd_gettime(fd, cur) */
        l64file *f = fget(p, a1);
        l64obj *o;
        uint64_t old = nr == 286 ? a4 : a2, now;
        if (!f) return NEG(L_EBADF);
        if (f->kind != F_TIMER) return NEG(L_EINVAL);
        o = f->obj; now = now_ns(o->t_mono);
        if (old) {                                                   /* struct itimerspec: interval, then value (sec, nsec each) */
            uint64_t left = o->t_next && o->t_next > now ? o->t_next - now : (o->t_next ? 1 : 0);
            x64_wr64(PCPU(p), old, o->t_iv / 1000000000u); x64_wr64(PCPU(p), old + 8, o->t_iv % 1000000000u);
            x64_wr64(PCPU(p), old + 16, left / 1000000000u); x64_wr64(PCPU(p), old + 24, left % 1000000000u);
        }
        if (nr == 286) {
            uint64_t iv = x64_rd64(PCPU(p), a3) * 1000000000u + x64_rd64(PCPU(p), a3 + 8);
            uint64_t val = x64_rd64(PCPU(p), a3 + 16) * 1000000000u + x64_rd64(PCPU(p), a3 + 24);
            o->t_iv = iv;
            o->t_next = !val ? 0 : (a2 & 1) ? val : now + val;          /* TFD_TIMER_ABSTIME */
            kick_io(p);
        }
        return 0; }
    case 284: case 290: {                                        /* eventfd, eventfd2 */
        uint64_t fd;
        if (nr == 290 && ((uint32_t)a2 & ~(1u | 04000u | 02000000u))) return NEG(L_EINVAL);
#if defined(__linux__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        {   /* a real host eventfd: it can go to other guest processes with SCM_RIGHTS (Mojo does)
             * and its 8-byte values are already in guest byte order */
            int g = falloc(p, 0), h;
            if (g < 0) return NEG(L_EMFILE);
            h = eventfd((unsigned)a1, (nr == 290 && (a2 & 1)) ? EFD_SEMAPHORE : 0);
            if (h >= 0) {
                set_host_nonblock(h);
                p->fd[g].kind = F_HOST; p->fd[g].hfd = h; p->fd[g].nbio = 1; p->fd[g].acc = 2;
                p->fd[g].nonblock = nr == 290 && (a2 & 04000); p->fd[g].cloexec = nr == 290 && (a2 & 02000000u);
                p->fd[g].gpath = strdup("anon_inode:[eventfd]");
                return (uint64_t)g;
            }
        }
#endif
        fd = new_obj_fd(p, F_EVENT, nr == 290 ? a2 : 0);
        if ((int64_t)fd < 0) return fd;
        p->fd[fd].obj->count = (uint32_t)a1; p->fd[fd].obj->sema = nr == 290 && (a2 & 1);
        return fd; }
    case 319: {                                                  /* memfd_create: flags as Linux checks them */
        uint64_t r;
        if ((uint32_t)a2 & ~(1u | 2u | 4u | 8u | 0x10u | (0x3Fu << 26))) return NEG(L_EINVAL);
        if (((uint32_t)a2 & 8) && ((uint32_t)a2 & 0x10)) return NEG(L_EINVAL);
        if ((uint32_t)a2 & 4) return NEG(L_EINVAL);              /* no huge pages */
        r = do_memfd(p);
        if ((int64_t)r >= 0) { p->fd[r].cloexec = (a2 & 1) != 0; if (!(a2 & 2)) p->fd[r].seals = 1; }   /* F_SEAL_SEAL without ALLOW_SEALING */
        return r; }
    case 22: case 293: {                                         /* pipe, pipe2: host pipe, waits in the scheduler */
        int h[2], a, b;
        if (nr == 293 && ((uint32_t)a2 & ~(04000u | 02000000u | 040000u | 0200000u))) return NEG(L_EINVAL);
        a = falloc(p, 0); if (a < 0) return NEG(L_EMFILE);
        p->fd[a].kind = F_NULL; b = falloc(p, 0); p->fd[a].kind = F_FREE;
        if (b < 0) return NEG(L_EMFILE);
        if (loop_on()) {                                         /* inside the emulator (loop.inc) */
            lchan *ch = lchan_new(); lend *r = lend_new(0), *w = lend_new(0);
            if (!ch || !r || !w) { free(ch); free(r); free(w); return NEG(L_ENOMEM); }
            r->rx = ch; w->tx = ch;
            loop_install(&p->fd[a], r, 0, nr == 293 ? a2 : 0); loop_install(&p->fd[b], w, 0, nr == 293 ? a2 : 0);
            p->fd[a].acc = 0; p->fd[b].acc = 1;
            x64_wr32(PCPU(p), a1, (uint32_t)a); x64_wr32(PCPU(p), a1 + 4, (uint32_t)b);
            return 0;
        }
        if (pipe(h)) return HERR();
        set_host_nonblock(h[0]); set_host_nonblock(h[1]);
        p->fd[a].kind = p->fd[b].kind = F_HOST; p->fd[a].hfd = h[0]; p->fd[b].hfd = h[1];
        p->fd[a].nbio = p->fd[b].nbio = 1; p->fd[a].acc = 0; p->fd[b].acc = 1;
        p->fd[a].nonblock = p->fd[b].nonblock = nr == 293 && (a2 & 04000);
        p->fd[a].cloexec = p->fd[b].cloexec = nr == 293 && (a2 & 02000000u);
        x64_wr32(PCPU(p), a1, (uint32_t)a); x64_wr32(PCPU(p), a1 + 4, (uint32_t)b);
        return 0; }
    case 72:                                                     /* fcntl: the O_NONBLOCK part */
        if (!(f = fget(p, a1))) return NEG(L_EBADF);
        if (a2 == 3) return getfl(f);
        if (a2 == 4) { f->nonblock = (a3 & 04000) != 0; return 0; }
        break;
    case 16:                                                     /* ioctl FIONBIO / FIONREAD */
        if (!(f = fget(p, a1))) return NEG(L_EBADF);
        if (a2 == 0x5421) { f->nonblock = x64_rd32(PCPU(p), a3) != 0; return 0; }
        if (a2 == 0x541B) {
            int n = 0;
#ifdef FIONREAD
            if (f->kind == F_HOST && ioctl(f->hfd, FIONREAD, &n)) n = 0;
#endif
            if (f->kind == F_EVENT) n = f->obj->count ? 8 : 0;
            if (f->kind == F_SVC && f->svc) n = svc_ready(f->svc) > 0 ? svc_ready(f->svc) : 0;
            if (f->kind == F_LOOP) n = loop_fionread(f);
            x64_wr32(PCPU(p), a3, (uint32_t)n); return 0;
        }
        break;
    case 204: if (a2 >= 8) { x64_wr64(PCPU(p), a3, 1); return 8; } return NEG(L_EINVAL);
    case 203: case 157: case 140: case 141: case 149: case 150: return 0;   /* sched_setaffinity prctl get/setpriority mlock munlock */
    case 324: return NEG(L_ENOSYS);                              /* membarrier */
    default: break;
    }
    if ((nr >= 41 && nr <= 55) || nr == 288) { int d; uint64_t r = svc_sock(p, nr, a1, a2, a3, a4, a5, a6, &d); if (d) return r; }
    if (((nr >= 41 && nr <= 55) || nr == 288) && (loop_on() || (fget(p, a1) && fget(p, a1)->kind == F_LOOP && nr != 41 && nr != 53))) { int d; uint64_t r = loop_sock(p, nr, a1, a2, a3, a4, a5, a6, &d); if (d) return r; }
#ifdef QRX_HOST_SOCKETS
    if ((nr >= 41 && nr <= 55) || nr == 288) { int d; uint64_t r = do_sock(p, nr, a1, a2, a3, a4, a5, a6, &d); if (d) return r; }
#else
    if ((nr >= 41 && nr <= 55) || nr == 288) return NEG(L_EAFNOSUPPORT);
#endif
    *done = 0;
    return 0;
}

static uint64_t syscall_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)
{
    x64cpu *c = PCPU(p);
    char g[1024], hp[1600];
    {   int done; uint64_t r = ext_dispatch(p, nr, a1, a2, a3, a4, a5, a6, &done); if (done) return r; }
    switch (nr) {
    case 0: return do_rw(p, fget(p, a1), a2, a3, 0, -1);
    case 1: return do_rw(p, fget(p, a1), a2, a3, 1, -1);
    case 17: return do_rw(p, fget(p, a1), a2, a3, 0, (int64_t)a4);
    case 18: return do_rw(p, fget(p, a1), a2, a3, 1, (int64_t)a4);
    case 19: case 20: {                                          /* readv / writev */
        uint64_t i, tot = 0;
        for (i = 0; i < a3; i++) {
            uint64_t base = x64_rd64(c, a2 + i * 16), len = x64_rd64(c, a2 + i * 16 + 8), r;
            if (!len) continue;
            r = do_rw(p, fget(p, a1), base, len, nr == 20, -1);
            if ((int64_t)r < 0) return tot ? tot : r;
            tot += r;
            if (r < len) break;
        }
        return tot; }
    case 2: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); return do_open(p, g, a2, a3);
    case 85: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); return do_open(p, g, 01101, a2);   /* creat */
    case 257: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; return do_open(p, g, a3, a4); }
    case 3: { l64file *f = fget(p, a1); if (!f) return NEG(L_EBADF); fclose_(f); return 0; }
    case 4: return do_stat_path(p, a1, a2, 1, 0);
    case 6: return do_stat_path(p, a1, a2, 0, 0);
    case 5: return do_fstat(p, a1, a2, 0);
    case 262: case 332: {                                        /* newfstatat / statx */
        uint64_t fl = nr == 262 ? a4 : a3, buf = nr == 262 ? a3 : a5, e;
        char t[2];
        if ((fl & 0x1000) && gstr(p, a2, t, sizeof t) && !t[0]) {
            if (IS_FDCWD(a1)) return stat_g(p, p->cwd, buf, 1, nr == 332);
            return do_fstat(p, a1, buf, nr == 332);
        }
        if ((e = at_path(p, a1, a2, g, sizeof g))) return e;
        return stat_g(p, g, buf, !(fl & 0x100), nr == 332); }
    case 8: { l64file *f = fget(p, a1); off_t r; if (!f) return NEG(L_EBADF); if (f->kind != F_HOST) return 0;
        r = lseek(f->hfd, (off_t)(int64_t)a2, a3 == 0 ? SEEK_SET : a3 == 1 ? SEEK_CUR : SEEK_END); return r < 0 ? HERR() : (uint64_t)r; }
    case 9: return do_mmap(p, a1, a2, (uint32_t)a3, (uint32_t)a4, (int32_t)a5, a6);   /* prot, flags, fd: C ints, the upper half is ignored */
    case 10: {                                                   /* mprotect */
        uint64_t len = (a2 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK, x;
        if (a3 & 7) {
            for (x = a1; x < a1 + len; x += X86_PAGE_SIZE) if (!x64_is_mapped(c, x)) x64_map(c, x, X86_PAGE_SIZE, 0);
            resv_drop(p, a1, a1 + len);
        }
        x64_protect(c, a1, len, (a3 & 2) != 0);
        return 0; }
    case 11: x64_unmap(c, a1, (a2 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK); resv_drop(p, a1, a1 + a2); return 0;
    case 25: return NEG(L_ENOMEM);                               /* mremap: glibc falls back to malloc+copy */
    case 12:                                                     /* brk */
        if (a1 > p->brk_cur && a1 < p->brk_base + (1ull << 32)) {
            uint64_t from = (p->brk_cur + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK, to = (a1 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
            if (to > from && !x64_map(c, from, to - from, 1)) return p->brk_cur;
            p->brk_cur = a1;
        } else if (a1 >= p->brk_base && a1 <= p->brk_cur) {
            /* as Linux: the whole pages above the new break go away, so that growing again gives
             * zero pages (glibc's calloc counts on it for memory from sbrk) */
            uint64_t from = (a1 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK, to = (p->brk_cur + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
            if (to > from) x64_unmap(c, from, to - from);
            p->brk_cur = a1;
        }
        return p->brk_cur;
    case 13: if (a3) { uint8_t z[32]; memset(z, 0, sizeof z); x64_write_mem(c, a3, z, sizeof z); } return 0;   /* rt_sigaction */
    case 14: if (a3) { uint8_t z[8]; memset(z, 0, 8); x64_write_mem(c, a3, z, 8); } return 0;              /* rt_sigprocmask */
    case 131: return 0;                                          /* sigaltstack */
    case 16: {                                                   /* ioctl */
        l64file *f = fget(p, a1);
        if (!f) return NEG(L_EBADF);
        if (f->kind != F_HOST || !isatty(f->hfd)) return NEG(L_ENOTTY);
        if (a2 == 0x5401) {                                      /* TCGETS: the kernel's struct termios, 36 bytes */
            static const uint8_t cc[] = { 3, 0x1C, 0x7F, 0x15, 4, 0, 1, 0, 0x11, 0x13, 0x1A, 0, 0x12, 0x0F, 0x17, 0x16, 0 };
            uint8_t t[36]; memset(t, 0, sizeof t); wle(t, 0, 0x500, 4); wle(t, 4, 5, 4); wle(t, 8, 0xBF, 4); wle(t, 12, 0x8A3B, 4);
            memcpy(t + 17, cc, sizeof cc);                       /* VINTR VQUIT VERASE VKILL VEOF VTIME VMIN ... */
            return x64_write_mem(c, a3, t, sizeof t) ? 0 : NEG(L_EFAULT); }
        if (a2 >= 0x5402 && a2 <= 0x5404) return 0;              /* TCSETS(W)(F): accepted */
        if (a2 == 0x5413) { uint8_t w[8] = { 24, 0, 80, 0, 0, 0, 0, 0 }; x64_write_mem(c, a3, w, 8); return 0; }
        return NEG(L_EINVAL); }
    case 21: case 269: case 439: {                               /* access / faccessat(2) */
        uint64_t e = nr == 21 ? at_path(p, AT_FDCWD_L, a1, g, sizeof g) : at_path(p, a1, a2, g, sizeof g);
        if (e) return e;
        hostpath(p, g, hp, sizeof hp);
        return access(hp, (int)((nr == 21 ? a2 : a3) & 7)) ? HERR() : 0; }
    case 32: case 33: case 292: {                                /* dup / dup2 / dup3 */
        l64file *f = fget(p, a1);
        int nfd;
        if (!f) return NEG(L_EBADF);
        if (nr == 32) { nfd = falloc(p, 0); if (nfd < 0) return NEG(L_EMFILE); }
        else { if (a2 >= LX_MAXFD) return NEG(L_EBADF); if (a1 == a2) return a2; nfd = (int)a2; if (p->fd[nfd].kind) fclose_(&p->fd[nfd]); }
        fd_clone(&p->fd[nfd], f);
        p->fd[nfd].cloexec = nr == 292 && (a3 & 02000000u);
        return (uint64_t)nfd; }
    case 72: {                                                   /* fcntl */
        l64file *f = fget(p, a1);
        if (!f) return NEG(L_EBADF);
        switch (a2) {
        case 0: case 1030: { int nfd = falloc(p, (int)a3); if (nfd < 0) return NEG(L_EMFILE);
            fd_clone(&p->fd[nfd], f);
            p->fd[nfd].cloexec = a2 == 1030; return (uint64_t)nfd; }
        case 1: return (uint64_t)f->cloexec;
        case 2: f->cloexec = (int)(a3 & 1); return 0;
        case 3: return getfl(f);
        case 1033: if (f->seals & 1) return NEG(L_EPERM); f->seals |= (uint32_t)a3; return 0;   /* F_ADD_SEALS */
        case 1034: return f->seals;                              /* F_GET_SEALS */
        default: return 0;
        } }
    case 78: case 217: return do_getdents64(p, fget(p, a1), a2, a3);  /* getdents (glibc uses 64) */
    case 79: { size_t L = strlen(p->cwd) + 1; if (L > a2) return NEG(L_ERANGE); x64_write_mem(c, a1, p->cwd, L); return L; }
    case 80: { char ab[1024]; struct stat st;
        if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT);
        hostpath(p, g, hp, sizeof hp);
        if (stat(hp, &st) || !S_ISDIR(st.st_mode)) return NEG(L_ENOENT);
        normalize(ab, sizeof ab, p->cwd, g); snprintf(p->cwd, sizeof p->cwd, "%s", ab); return 0; }
    case 89: case 267: {                                         /* readlink(at) */
        uint64_t buf = nr == 89 ? a2 : a3, sz = nr == 89 ? a3 : a4, e;
        if ((e = nr == 89 ? at_path(p, AT_FDCWD_L, a1, g, sizeof g) : at_path(p, a1, a2, g, sizeof g))) return e;
        if (!strcmp(g, "/proc/self/exe")) { size_t L = strlen(p->exe); if (L > sz) L = (size_t)sz; x64_write_mem(c, buf, p->exe, L); return L; }
        if (!strncmp(g, "/proc/self/fd/", 14) || !strncmp(g, "/proc/thread-self/fd/", 21)) {
            l64file *f = fget(p, (uint64_t)atoi(strrchr(g, '/') + 1));
            char out[1100]; size_t L;
            if (!f) return NEG(L_ENOENT);
            out[0] = 0;
            if (f->gpath) snprintf(out, sizeof out, "%s", f->gpath);
            else if (f->kind == F_HOST && f->sock) snprintf(out, sizeof out, "socket:[%d]", f->hfd);
            else if (f->kind == F_HOST && f->nbio) snprintf(out, sizeof out, "pipe:[%d]", f->hfd);
            else if (f->kind == F_EVENT) snprintf(out, sizeof out, "anon_inode:[eventfd]");
            else if (f->kind == F_TIMER) snprintf(out, sizeof out, "anon_inode:[timerfd]");
            else if (f->kind == F_EPOLL) snprintf(out, sizeof out, "anon_inode:[eventpoll]");
            else if (f->kind == F_NULL) snprintf(out, sizeof out, f->zero == 2 ? "/dev/urandom" : f->zero ? "/dev/zero" : "/dev/null");
#ifdef __linux__
            else if (f->kind == F_HOST) { char hl[64]; ssize_t k; snprintf(hl, sizeof hl, "/proc/self/fd/%d", f->hfd); k = readlink(hl, out, sizeof out - 1); out[k > 0 ? k : 0] = 0; }
#endif
            L = strlen(out); if (L > sz) L = (size_t)sz; x64_write_mem(c, buf, out, L); return L;
        }
        {   int pid2; char tail[16], out[1100], hp[1600]; ssize_t k; size_t L;
            if (sscanf(g, "/proc/%d/ex%15s", &pid2, tail) == 2 && !strcmp(tail, "e") && proc_by_pid(pid2)) {
                const char *x = proc_by_pid(pid2)->exe;
                L = strlen(x); if (L > sz) L = (size_t)sz; x64_write_mem(c, buf, x, L); return L; }
            if (sscanf(g, "/proc/%d", &pid2) == 1 && !proc_by_pid(pid2)) return NEG(L_ENOENT);   /* no such process */
            if (!strncmp(g, "/proc/", 6)) return NEG(L_EINVAL);
            hostpath(p, g, hp, sizeof hp);                      /* a real symbolic link */
#ifdef __AROS__
            {   struct stat st;
                if (stat(hp, &st)) return HERR();
                if ((k = link_target(&st, hp, out, sizeof out)) < 0) return NEG(L_EINVAL); }
#else
            if ((k = readlink(hp, out, sizeof out)) < 0) return HERR();
#endif
            L = (size_t)k; if (L > sz) L = (size_t)sz;
            if (!x64_write_mem(c, buf, out, L)) return NEG(L_EFAULT);
            return L; } }
    case 63: {                                                   /* uname */
        const char *f[6] = { "Linux", "qrx", "6.1.0-qrx64", "#1 QRX OS One", "x86_64", "(none)" };
        static char hn[65];
        if (!hn[0] && gethostname(hn, sizeof hn - 1)) strcpy(hn, "qrx");
        f[1] = hn;                                               /* the host's name: lock files (Chromium's SingletonLock) carry it */
        uint8_t b[390]; int i;
        memset(b, 0, sizeof b);
        for (i = 0; i < 6; i++) memcpy(b + i * 65, f[i], strlen(f[i]));
        x64_write_mem(c, a1, b, sizeof b); return 0; }
    case 96: { uint64_t t = now_ns(0); if (a1) { x64_wr64(c, a1, t / 1000000000u); x64_wr64(c, a1 + 8, (t % 1000000000u) / 1000u); } return 0; }
    case 201: { uint64_t t = now_ns(0) / 1000000000u; if (a1) x64_wr64(c, a1, t); return t; }
    case 228: { uint64_t t = now_ns(a1 != 0 && a1 != 5); x64_wr64(c, a2, t / 1000000000u); x64_wr64(c, a2 + 8, t % 1000000000u); return 0; }
    case 229: x64_wr64(c, a2, 0); x64_wr64(c, a2 + 8, 1); return 0;   /* clock_getres */
    case 35: case 230: {                                         /* nanosleep / clock_nanosleep */
        uint64_t ts = nr == 35 ? a1 : a3, s = x64_rd64(c, ts), ns = x64_rd64(c, ts + 8);
        if (nr == 230 && (a2 & 1)) { uint64_t now = now_ns(a1 != 0); uint64_t t = s * 1000000000ull + ns; if (t <= now) return 0; t -= now; s = t / 1000000000u; ns = t % 1000000000u; }
        if (s > 100000) s = 100000;
        { struct timespec q; q.tv_sec = (time_t)s; q.tv_nsec = (long)ns; nanosleep(&q, NULL); }
        return 0; }
    case 97: case 302: {                                         /* getrlimit / prlimit64 */
        uint64_t out = nr == 97 ? a2 : a4, res = nr == 97 ? a1 : a2;
        if (out) { uint8_t b[16]; uint64_t cur = res == 3 ? LX_STACK_SIZE : res == 7 ? (uint64_t)LX_MAXFD : ~0ull; wle(b, 0, cur, 8); wle(b, 8, cur, 8); if (!x64_write_mem(c, out, b, 16)) return NEG(L_EFAULT); }
        return 0; }
    case 98: { uint8_t z[144]; memset(z, 0, sizeof z); x64_write_mem(c, a2, z, sizeof z); return 0; }   /* getrusage */
    case 99: { uint8_t z[112]; memset(z, 0, sizeof z); wle(z, 32, 1ull << 31, 8); wle(z, 104, 1, 4); x64_write_mem(c, a1, z, sizeof z); return 0; }  /* sysinfo */
    case 102: case 104: case 107: case 108: return 1000;
    case 39: case 186: return 4242;
    case 110: return 1;
    case 95: { uint64_t o = p->umask_v; p->umask_v = (uint32_t)(a1 & 0777); return o; }
    case 24: return 0;                                           /* sched_yield */
    case 28: return 0;                                           /* madvise */
    case 204: if (a2 >= 8) { x64_wr64(c, a3, 1); return 8; } return NEG(L_EINVAL);   /* sched_getaffinity: one CPU */
    case 158:                                                    /* arch_prctl */
        if (a1 == 0x1002) { c->fs_base = a2; c->tlb_rtag[0] = c->tlb_rtag[0]; return 0; }
        if (a1 == 0x1001) { c->gs_base = a2; return 0; }
        if (a1 == 0x1003) { x64_wr64(c, a2, c->fs_base); return 0; }
        if (a1 == 0x1004) { x64_wr64(c, a2, c->gs_base); return 0; }
        return NEG(L_EINVAL);
    case 218: p->tid_addr = a1; return 4242;                     /* set_tid_address */
    case 273: return 0;                                          /* set_robust_list */
    case 334: return NEG(L_ENOSYS);                              /* rseq */
    case 202: {                                                  /* futex, one thread */
        unsigned op = (unsigned)a2 & 0x7F;
        if (op == 0 || op == 9) return x64_rd32(c, a1) != (uint32_t)a3 ? NEG(L_EAGAIN) : NEG(L_ETIMEDOUT);
        return 0; }
    case 318: {                                                  /* getrandom */
        uint8_t tmp[4096]; uint64_t done = 0;
        while (done < a2) { size_t k = a2 - done < sizeof tmp ? (size_t)(a2 - done) : sizeof tmp; qrx_random(tmp, k); x64_write_mem(c, a1 + done, tmp, k); done += k; }
        return a2; }
    case 60: case 231:
        p->exited = 1; p->status = (int)(a1 & 0xFF); c->stop = 1; return 0;
    case 56: case 57: case 58: case 435:                         /* clone fork vfork clone3: next step */
        return NEG(L_ENOSYS);
    case 87: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return host_unlink(hp) ? HERR() : 0;
    case 258: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; hostpath(p, g, hp, sizeof hp); return mkdir(hp, (mode_t)(a3 & 0777)) ? HERR() : 0; }
    case 264: case 316: { char g2[1024], hp2[1600]; uint64_t e;
        if ((e = at_path(p, a1, a2, g, sizeof g)) || (e = at_path(p, a3, a4, g2, sizeof g2))) return e;
        hostpath(p, g, hp, sizeof hp); hostpath(p, g2, hp2, sizeof hp2); return rename(hp, hp2) ? HERR() : 0; }
    case 268: case 90: return 0;                                 /* fchmodat / chmod: accepted */
    case 263: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; } hostpath(p, g, hp, sizeof hp); return ((a3 & 0x200) ? rmdir(hp) : host_unlink(hp)) ? HERR() : 0;
    case 83: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return mkdir(hp, (mode_t)(a2 & 0777)) ? HERR() : 0;
    case 84: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return rmdir(hp) ? HERR() : 0;
    case 82: { char g2[1024], hp2[1600];
        if (!gstr(p, a1, g, sizeof g) || !gstr(p, a2, g2, sizeof g2)) return NEG(L_EFAULT);
        hostpath(p, g, hp, sizeof hp); hostpath(p, g2, hp2, sizeof hp2); return rename(hp, hp2) ? HERR() : 0; }
    case 77: { l64file *f = fget(p, a1); l64sfile *sf; if (!f || f->kind != F_HOST) return NEG(L_EBADF);
        if (ftruncate(f->hfd, (off_t)a2)) return HERR();
        if ((sf = sfile_of(f))) sfile_truncated(sf, a2);
        return 0; }
    case 74: case 75: return 0;                                  /* fsync, fdatasync */
    case 22: case 293: {                                         /* pipe / pipe2: a host pipe (self-pipes, one process) */
        int h[2], a, b;
        a = falloc(p, 0); if (a < 0) return NEG(L_EMFILE);
        p->fd[a].kind = F_NULL;                                  /* hold the slot */
        b = falloc(p, 0); p->fd[a].kind = F_FREE;
        if (b < 0) return NEG(L_EMFILE);
        if (pipe(h)) return HERR();
        p->fd[a].kind = F_HOST; p->fd[a].hfd = h[0]; p->fd[b].kind = F_HOST; p->fd[b].hfd = h[1];
        p->fd[a].cloexec = p->fd[b].cloexec = nr == 293 && (a2 & 02000000u);
        x64_wr32(c, a1, (uint32_t)a); x64_wr32(c, a1 + 4, (uint32_t)b);
        return 0; }
    case 7: {                                                    /* poll: everything ready */
        uint64_t i; for (i = 0; i < a2; i++) { uint16_t ev = (uint16_t)x64_rd32(c, a1 + i * 8 + 4); x64_write_mem(c, a1 + i * 8 + 6, &ev, 2); }
        return a2; }
    default:
        if (p->o->trace) fprintf(stderr, "[qrx-x64] unimplemented syscall %llu\n", (unsigned long long)nr);
        return NEG(L_ENOSYS);
    }
}
static int sys_hook(x64cpu *c)
{
    l64thr *t = (l64thr *)c->user;
    l64proc *p = t->proc;
    uint64_t nr = c->r[X64_RAX], r, a3 = c->r[X64_RDX], a4 = c->r[X64_R10];
    p->cur = t;
    t->again = t->in_wait && t->wait_nr == nr;
    t->in_wait = 0;
    t->io_n = 0;
    if (p->o->trace > 2) { fprintf(stderr, "[qrx-x64 %d/%d] -> %llu(%llx, %llx, %llx, %llx)\n", p->pid, t->tid, (unsigned long long)nr,   /* -t -t -t: also before */
                                   (unsigned long long)c->r[X64_RDI], (unsigned long long)c->r[X64_RSI], (unsigned long long)c->r[X64_RDX], (unsigned long long)a4); fflush(stderr); }
    r = syscall_dispatch(p, nr, c->r[X64_RDI], c->r[X64_RSI], c->r[X64_RDX], c->r[X64_R10], c->r[X64_R8], c->r[X64_R9]);
    if (p->zombie || t->dead) {
        if (p->o->trace) fprintf(stderr, "[qrx-x64 %d/%d] syscall %llu(%llx, %llx, %llx): the thread/process ends\n", p->pid, t->tid, (unsigned long long)nr,
                                 (unsigned long long)c->r[X64_RDI], (unsigned long long)c->r[X64_RSI], (unsigned long long)c->r[X64_RDX]);
        c->stop = 1; return 1; }
    {   unsigned k = t->ring_n++ & 15u;
        t->ring[k].nr = nr; t->ring[k].a1 = c->r[X64_RDI]; t->ring[k].a2 = c->r[X64_RSI]; t->ring[k].a3 = c->r[X64_RDX]; t->ring[k].r = r; }
    if (r == LX_BLOCK) {                    /* wait: run this SYSCALL again when the thread resumes */
        t->in_wait = 1; t->wait_nr = nr;
        c->eip -= 2; c->r[X64_RAX] = nr;
        c->stop = 1;
        return 1;
    }
    if (t->have_saved_mask && t->wait_kind != W_SIGSUSPEND) { t->sigmask = t->saved_mask; t->have_saved_mask = 0; }
    t->wait_kind = W_NONE;
    if (p->o->trace) {
        /* file syscalls: the path too (from the argument registers, which hold the guest's values still) */
        char ps[256]; uint64_t pa = 0;
        ps[0] = 0;
        switch (nr) {
        case 2: case 4: case 6: case 21: case 59: case 76: case 80: case 82: case 83: case 84: case 85: case 86: case 87: case 88: case 89:
        case 90: case 92: case 132: case 133: case 137: case 161: case 188: case 191: case 194: case 197: pa = c->r[X64_RDI]; break;
        case 257: case 258: case 259: case 260: case 262: case 263: case 264: case 265: case 266: case 267: case 268: case 269:
        case 280: case 316: case 322: case 332: case 437: case 439: pa = c->r[X64_RSI]; break;
        }
        if (pa && !gstr(p, pa, ps, sizeof ps)) ps[0] = 0;
        fprintf(stderr, "[qrx-x64 %d/%d] syscall %llu(%llx, %llx, %llx, %llx) = %lld%s%s%s\n", p->pid, t->tid, (unsigned long long)nr,
                (unsigned long long)c->r[X64_RDI], (unsigned long long)c->r[X64_RSI], (unsigned long long)c->r[X64_RDX],
                (unsigned long long)c->r[X64_R10], (long long)r,
                ps[0] ? "  \"" : "", ps, ps[0] ? "\"" : "");
    }
    if (r == LX_NORET) { c->stop = 1; return 1; }
    c->r[X64_RAX] = r;
    if (r == NEG(L_EPIPE) && (nr == 1 || nr == 18 || nr == 20 || (nr == 44 && !(a4 & 0x4000)) || (nr == 46 && !(a3 & 0x4000)))) {
        t->pending |= SIGBIT(13); c->stop = 1;                  /* SIGPIPE */
    }
    if (t->vfork_wait) { t->wait_kind = W_VFORK; c->stop = 1; }
    return 1;
}

/* may a waiting thread run again? */
static int thr_runnable(l64thr *t, uint64_t now)
{
    if (t->dead || t->proc->zombie) return 0;
    if (t->wait_kind == W_VFORK) return !t->vfork_wait;
    if (deliverable(t)) return 1;
    switch (t->wait_kind) {
    case W_NONE: return 1;
    case W_FUTEX: return t->fx_woken || (t->deadline && now >= t->deadline);
    case W_SLEEP: return now >= t->deadline;
    case W_SIGSUSPEND: return 0;
    case W_CHILD: return t->io_ready;
    default: return t->io_ready || (t->deadline && now >= t->deadline);
    }
}
#define FOR_THREADS(q, t) for (q = g_procs; q; q = q->next) if (!q->zombie) for (t = q->threads; t; t = t->next) if (!t->dead)
/* one host poll() over what the waiting threads of all processes wait for; timeout_ms -1: forever */
static void io_poll(int timeout_ms)
{
    struct pollfd fds[512];
    int n = 0, i, any;
    l64proc *q; l64thr *t;
    FOR_THREADS(q, t) if (t->wait_kind == W_IO) for (i = 0; i < t->io_n && n < 512; i++) { fds[n].fd = t->io_fd[i]; fds[n].events = t->io_ev[i]; fds[n].revents = 0; n++; }
    if (!n && timeout_ms == 0) return;
    any = poll(fds, (nfds_t)n, timeout_ms);
    if (any <= 0) return;
    n = 0;
    FOR_THREADS(q, t) if (t->wait_kind == W_IO) for (i = 0; i < t->io_n && n < 512; i++, n++) if (fds[n].revents) t->io_ready = 1;
}
/* SIGUSR1 to qrx-x64: a table of every guest thread (instructions, wait state, rip) */
static volatile sig_atomic_t g_dump;
static void on_usr1(int s) { (void)s; g_dump = 1; }
static void dump_threads(void)
{
    l64proc *q; l64thr *t;
    static const char *wk[] = { "run", "futex", "io", "sleep", "child", "vfork", "sigsuspend" };
    fprintf(stderr, "qrx-x64 threads:\n");
    for (q = g_procs; q; q = q->next) if (!q->zombie) for (t = q->threads; t; t = t->next) if (!t->dead)
        fprintf(stderr, "  pid %d tid %d %-10s icount %12llu rip %012llx last syscall %llu  %s\n", q->pid, t->tid, wk[t->wait_kind], (unsigned long long)x64_icount(&t->cpu),
                (unsigned long long)t->cpu.eip, (unsigned long long)t->ring[(t->ring_n - 1) & 15u].nr, q->exe);
    for (q = g_procs; q; q = q->next) if (!q->zombie) for (t = q->threads; t; t = t->next) if (!t->dead && t->wait_kind == W_NONE) {
        unsigned k, n = t->ring_n < 6 ? t->ring_n : 6;
        {   uint8_t ib[12]; int k2; memset(ib, 0, sizeof ib); x64_read_mem(&t->cpu, t->cpu.eip, ib, sizeof ib);
            fprintf(stderr, "  running tid %d at %llx: pauses %llu bytes", t->tid, (unsigned long long)t->cpu.eip, (unsigned long long)t->cpu.pauses);
            for (k2 = 0; k2 < 12; k2++) fprintf(stderr, " %02x", ib[k2]);
            fprintf(stderr, "\n"); }
        fprintf(stderr, "  running tid %d, last calls:", t->tid);
        for (k = t->ring_n - n; k != t->ring_n; k++) { unsigned i = k & 15u;
            fprintf(stderr, " %llu(%llx,%llx,%llx)=%lld", (unsigned long long)t->ring[i].nr, (unsigned long long)t->ring[i].a1, (unsigned long long)t->ring[i].a2, (unsigned long long)t->ring[i].a3, (long long)t->ring[i].r); }
        fprintf(stderr, "\n");
    }
}
static const int fault_sig[] = { 0, 11, 4, 8, 11, 0, 0, 5 };   /* page, #UD, #DE, #GP, budget, host, INT3 */
static int schedule(const char *path)
{
    l64proc *main_p = g_procs, *q;
    l64thr *t = NULL, *rr = NULL;
    unsigned rounds = 0;
    while (!main_p->zombie) {
        uint64_t now = now_ns(1);
        l64thr *pick = NULL, *first = NULL;
        int seen = 0;
        if (!(++rounds & 15)) io_poll(0);
        if (g_dump) { g_dump = 0; dump_threads(); }                  /* sockets and pipes that became ready meanwhile */
        {   static uint64_t every, next;                       /* QRX64_WATCH=seconds (real ones): the thread table that often (AROS has no SIGUSR1) */
            if (!every) { const char *e = getenv("QRX64_WATCH"); every = e && atoi(e) > 0 ? (uint64_t)atoi(e) * 1000000000ull : ~0ull; }
            uint64_t real = host_ns(1);                       /* real time, whatever QRX64_TIME_SCALE says */
            if (every != ~0ull && real >= next) { if (next) dump_threads(); next = real + every; } }
        for (q = g_procs; q; q = q->next)                  /* timers */
            if (!q->zombie && q->alarm_at && now >= q->alarm_at) { proc_signal(q, 14); q->alarm_at = q->alarm_every ? now + q->alarm_every : 0; }
        /* round robin over all threads of all processes, after the last one run */
        FOR_THREADS(q, t) {                                /* two nested loops: leave both with goto */
            l64thr *x = t;
            if (!first && thr_runnable(x, now)) first = x;
            if (seen && thr_runnable(x, now)) { pick = x; goto picked; }
            if (x == rr) seen = 1;
        }
picked:
        if (!pick) pick = first;
        if (!pick) {
            /* everyone waits: sleep in the host until a descriptor or the first deadline */
            uint64_t dl = 0; int fds = 0;
            FOR_THREADS(q, t) if (t->wait_kind != W_NONE) {
                if (t->deadline && (t->wait_kind == W_FUTEX || t->wait_kind == W_IO || t->wait_kind == W_SLEEP) && (!dl || t->deadline < dl)) dl = t->deadline;
                if (t->wait_kind == W_IO) fds += t->io_n;
            }
            for (q = g_procs; q; q = q->next) if (!q->zombie && q->alarm_at && (!dl || q->alarm_at < dl)) dl = q->alarm_at;
            if (!dl && !fds) { fprintf(stderr, "qrx-x64: %s: deadlock, every thread waits\n", path); proc_terminate(main_p, 134 << 8); break; }
            io_poll(dl ? (int)((dl > now ? dl - now : 0) / 1000000u * time_scale()) + 1 : -1);
            continue;
        }
        q = pick->proc;
        q->cur = pick;
        rr = pick;                                         /* the round-robin position */
        if (!deliver_signals(pick)) continue;
        {
            x64cpu *c = &pick->cpu;
            int f;
            x64_sync_mem(c);
            c->stop = 0; c->fault = X86_OK;
            c->budget = x64_icount(c) + (g_procs->next || q->threads->next ? LX_SLICE : 0x7FFFFFFFu);
            if (q->o->budget && c->budget > q->o->budget) c->budget = q->o->budget;
            f = x64_run(c, ~0ull);
            if (f == X86_FAULT_BUDGET) {
                if (q->o->budget && x64_icount(c) >= q->o->budget) { fprintf(stderr, "qrx-x64: %s: instruction budget exhausted\n", path); proc_terminate(q, 139 << 8); }
                c->fault = X86_OK;
            } else if (f) {
                /* a CPU fault: the signal to its handler, or the end of the process */
                int sig = f < (int)(sizeof fault_sig / sizeof fault_sig[0]) ? fault_sig[f] : 11;
                c->eip = c->fault_eip;
                c->fault = X86_OK;
                if (q->o->trace || getenv("QRX64_FAULTS")) {
                    char buf[512];
                    c->fault = f; x64_describe_fault(c, buf, sizeof buf); c->fault = X86_OK;
                    fprintf(stderr, "qrx-x64: pid %d thread %d: %s -> signal %d%s\n", q->pid, pick->tid, buf, sig, q->sa[sig].handler > 1 ? " to its handler" : "");
                    {   unsigned k, n = pick->ring_n < 16 ? pick->ring_n : 16;
                        for (k = pick->ring_n - n; k != pick->ring_n; k++) { unsigned i = k & 15u;
                            fprintf(stderr, "    syscall %llu(%llx, %llx, %llx) = %lld\n", (unsigned long long)pick->ring[i].nr, (unsigned long long)pick->ring[i].a1,
                                    (unsigned long long)pick->ring[i].a2, (unsigned long long)pick->ring[i].a3, (long long)pick->ring[i].r); } }
                }
                if (sig && q->sa[sig].handler > 1 && !(pick->sigmask & SIGBIT(sig))) {
                    if (!signal_frame(pick, sig, f == X86_FAULT_PAGE ? 1 : 0, c->fault_addr)) proc_terminate(q, sig);
                } else {
                    char buf[512];
                    c->fault = f;
                    x64_describe_fault(c, buf, sizeof buf);
                    fprintf(stderr, "qrx-x64: %s: pid %d thread %d: %s\n", path, q->pid, pick->tid, buf);
                    proc_terminate(q, sig ? sig : 11);
                }
            }
            if (!pick->dead && pick->wait_kind == W_IO && pick->io_n == 0) pick->io_ready = 1;   /* an in-process wait (eventfd): look again soon */
        }
    }
    {   int ws = main_p->wstatus;
        return (ws & 0x7F) ? 128 + (ws & 0x7F) : (ws >> 8) & 0xFF; }
}

int lx64_run(const lx64opts *o, const char *path, int argc, char **argv, char **envp)
{
    l64proc *p = (l64proc *)calloc(1, sizeof(*p));
    l64thr *t;
    const char *err;
    int status;
    if (!p) return 127;
    if (!(t = (l64thr *)calloc(1, sizeof(*t)))) { free(p); return 127; }
    {   /* process ids differ from run to run, as on a real system: a lock file a previous run left
         * behind ("host-1000", Chromium's SingletonLock) must not name this run's own process */
        const char *e = getenv("QRX64_PID_BASE");
        g_next_pid = e ? atoi(e) : 1000 + (int)((unsigned)getpid() % 400u) * 10000;
        if (g_next_pid < 2) g_next_pid = 1000;
    }
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
#ifdef SIGUSR1
    signal(SIGUSR1, on_usr1);
#endif
    x64_init(&t->cpu);
    p->pid = t->tid = g_next_pid++;
    t->proc = p;
    p->threads = p->cur = t; p->nthreads = 1;
    g_procs = p;
    p->o = o;
    p->umask_v = 022;
    strcpy(p->cwd, "/");
    {
        char h[1024];
        if (getcwd(h, sizeof h) && !(o->root && o->root[0])) snprintf(p->cwd, sizeof p->cwd, "%s", h);
    }
    p->fd[0].kind = p->fd[1].kind = p->fd[2].kind = F_HOST;
    p->fd[0].hfd = 0; p->fd[1].hfd = 1; p->fd[2].hfd = 2;
    p->fd[0].acc = p->fd[1].acc = p->fd[2].acc = 2;
    if ((err = exec_image(p, path, argc, argv, envp))) { fprintf(stderr, "qrx-x64: %s: %s\n", path, err); x64_free(&t->cpu); free(t); free(p); return 127; }
    t->cpu.user = t;
    status = schedule(path);
    fflush(stdout);
    /* the session ends with its first process: whatever else still runs goes too */
    while (g_procs) {
        l64proc *q = g_procs;
        g_procs = q->next;
        proc_terminate(q, 9);
        while (q->threads) { t = q->threads; q->threads = t->next; free(t); }
        free(q);
    }
    return status;
}
