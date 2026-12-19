/*
 * QRXMorphOS: bsdsocket.library on the host's sockets.
 *
 * MorphOS programs use the AmiTCP/Roadshow API: socket numbers, BSD 4.4
 * socket addresses (sa_len, sa_family), BSD option and errno numbers, fd
 * sets of 32-bit big-endian words, and WaitSelect(), which also returns on
 * exec signals.  Guest socket numbers are the host's.  On Linux and macOS
 * the host's BSD socket calls do the work; in QRX OS One AROS'
 * bsdsocket.library (QRXHostSocket) does, through the same calls.
 *
 * All guest tasks share one host thread, so no call may block it: host
 * sockets are always non-blocking.  A call that would block a socket the
 * guest left blocking waits like Wait(): the task sleeps for a few
 * milliseconds (or until a signal of WaitSelect's mask arrives) and the call
 * runs again.
 */
#include "qrx_mos.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD8(a) qrx_mos_rd8(m, (a))
#define MEMF_CLEAR (1u << 16)

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/socket.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <bsdsocket/socketbasetags.h>
struct Library *SocketBase;
#define host_close CloseSocket
#define host_errno() Errno()
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define host_close close
#define host_errno() errno
#endif

#define MAX_SOCK 1024
#define POLL_MS 10u          /* how often a blocked call looks again */

/* errno is per opener (each task opens its own bsdsocket.library base: AmiScord's network tasks
 * each set their own errno variable, and one task's EINPROGRESS must not land in another's) */
typedef struct {
    uint32_t owner;                   /* the guest process the slot was set up for */
    uint32_t errno_ptr, errno_size;   /* SetErrnoPtr / SBTC_ERRNO*PTR */
    int32_t last_errno;
    uint32_t herrno;
} sock_task_t;

typedef struct {
    sock_task_t task[QRX_MOS_MAX_TASKS];
    uint8_t guest_nbio[MAX_SOCK];     /* the guest set FIONBIO */
    uint8_t open[MAX_SOCK];
    uint8_t shut[MAX_SOCK];           /* the directions shut down (1 receive, 2 send) */
    uint64_t deadline[QRX_MOS_MAX_TASKS];   /* WaitSelect / blocked calls */
    uint32_t hostent, ntoa;           /* static guest buffers */
    uint32_t breakmask;
    /* the errno variable the program set first: a task that set none of its own shares it, as
     * the tasks sharing a library base do (clib4's threads use the main task's ISocket; Odyssey's
     * network thread lost EWOULDBLOCK and OpenSSL ended the TLS handshake) */
    uint32_t errno_ptr, errno_size;
} sock_t;

static sock_t *st(qrx_mos_t *m)
{
    static qrx_mos_t *owner;
    static sock_t *s;
    if (owner != m) {
        free(s);
        s = (sock_t *)calloc(1, sizeof(*s));
        owner = m;
        if (s)
            s->breakmask = 0x1000u;   /* SIGBREAKF_CTRL_C */
    }
    return s;
}

/* the calling task's errno state (a slot taken over by another process starts afresh) */
static sock_task_t *tk(qrx_mos_t *m)
{
    sock_t *s = st(m);
    sock_task_t *t;
    uint32_t i = (uint32_t)m->cur < QRX_MOS_MAX_TASKS ? (uint32_t)m->cur : 0u;
    if (!s)
        return NULL;
    t = &s->task[i];
    if (t->owner != m->tasks[i].process) {
        memset(t, 0, sizeof(*t));
        t->owner = m->tasks[i].process;
    }
    return t;
}

static int lib_tried;

static int lib_ok(qrx_mos_t *m)
{
#ifdef __AROS__
    if (!lib_tried) {
        lib_tried = 1;
        SocketBase = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
        if (!SocketBase)
            qrx_mos_log(m, "bsdsocket.library is not there (start C:QRXHostSocket): no network");
    }
    return SocketBase != NULL;
#else
    (void)m;
    return 1;
#endif
}

/* host errno -> the BSD numbers MorphOS programs know */
static int32_t bsd_errno(int e)
{
#ifdef __AROS__
    return e;   /* AROS' bsdsocket.library already uses them */
#else
    switch (e) {
    case EAGAIN: return 35;
    case EINPROGRESS: return 36;
    case EALREADY: return 37;
    case ENOTSOCK: return 38;
    case EDESTADDRREQ: return 39;
    case EMSGSIZE: return 40;
    case EPROTOTYPE: return 41;
    case ENOPROTOOPT: return 42;
    case EPROTONOSUPPORT: return 43;
    case EOPNOTSUPP: return 45;
    case EAFNOSUPPORT: return 47;
    case EADDRINUSE: return 48;
    case EADDRNOTAVAIL: return 49;
    case ENETDOWN: return 50;
    case ENETUNREACH: return 51;
    case ECONNABORTED: return 53;
    case ECONNRESET: return 54;
    case ENOBUFS: return 55;
    case EISCONN: return 56;
    case ENOTCONN: return 57;
    case ETIMEDOUT: return 60;
    case ECONNREFUSED: return 61;
    case EHOSTUNREACH: return 65;
    default: return e;   /* 1..34 are the same */
    }
#endif
}

static void shared_errno(qrx_mos_t *m, const sock_task_t *t)
{
    sock_t *s = st(m);
    if (s && !s->errno_ptr && t->errno_ptr) {
        s->errno_ptr = t->errno_ptr;
        s->errno_size = t->errno_size;
    }
}

static void set_errno(qrx_mos_t *m, int32_t e)
{
    sock_task_t *t = tk(m);
    uint32_t ptr, size;
    if (!t)
        return;
    t->last_errno = e;
    ptr = t->errno_ptr ? t->errno_ptr : st(m)->errno_ptr;
    size = t->errno_ptr ? t->errno_size : st(m)->errno_size;
    if (ptr) {
        if (size == 1)
            qrx_mos_wr8(m, ptr, (uint8_t)e);
        else if (size == 2)
            qrx_mos_wr16(m, ptr, (uint16_t)e);
        else
            WR32(ptr, (uint32_t)e);
    }
}

static uint32_t fail(qrx_mos_t *m)
{
    set_errno(m, bsd_errno(host_errno()));
    return 0xFFFFFFFFu;
}

static int would_block(void)
{
    int e = host_errno();
#ifdef __AROS__
    return e == 35;
#else
    return e == EAGAIN || e == EWOULDBLOCK;
#endif
}

/* The call cannot finish yet: let the task wait POLL_MS (or for sigs) and
 * run the call again.  With one task only (or inside a callback) nothing can
 * switch: the host sleeps and the guest's bctrl runs again. */
static void wait_again(qrx_mos_t *m, uint32_t sigs)
{
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG")) {
        static unsigned n;
        if (n++ % 200u == 0)
            qrx_mos_log(m, "socket wait #%u: can_block %d depth %d ntasks %d cur %d lr %08x insn %08x", n,
                        qrx_mos_can_block(m), (int)m->depth, (int)m->ntasks, m->cur, m->ppc.cpu.lr,
                        qrx_mos_rd32(m, m->ppc.cpu.lr - 4u));
    }
    if (qrx_mos_can_block(m)) {
        m->block = QRX_MOS_BLOCK_SIGNALS;
        m->block_arg = sigs;
        m->block_until = qrx_mos_now_ms() + POLL_MS;
        return;
    }
    if (m->idle_pump)
        m->idle_pump(m);   /* --mount: AROS' packets for a handler that waits here (NG-nfs-handler) */
    {
        /* nanosleep: QRXHostSocket's WaitSelect without descriptors does not keep a time-out */
        struct timespec ts = { 0, (long)POLL_MS * 1000000L };
        nanosleep(&ts, NULL);
    }
    if (qrx_mos_rd32(m, m->ppc.cpu.lr - 4u) == 0x4E800421u) {   /* bctrl */
        m->ppc.cpu.pc = m->ppc.cpu.lr - 4u;
        m->jumped = 1;
    }
}

static int valid_fd(qrx_mos_t *m, uint32_t fd)
{
    sock_t *s = st(m);
    return s && fd < MAX_SOCK && s->open[fd];
}

static void host_nbio(int fd)
{
#ifdef __AROS__
    /* LONG: bsdsocket's argument is 32 bits; a long (64 bits on m68k64) put the 1 in the half
     * QRXHostSocket does not read, and every socket stayed blocking */
    /* and the request as bsdsocket.library's (0x8004667E): AROS m68k64's sys/ioctl.h makes
     * FIONBIO of a long, 0x8008667E, which QRXHostSocket refuses */
    LONG one = 1;
    if (qrx_mos_env_on("QRX_MOS_NOHOSTNBIO"))      /* (for comparisons: host sockets blocking) */
        return;
    IoctlSocket(fd, 0x8004667EUL, (char *)&one);
#else
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
#endif
}

/* ------------------------------------------------------- addresses */

/* guest sockaddr (BSD 4.4: sa_len, sa_family) -> host */
static socklen_t addr_to_host(qrx_mos_t *m, uint32_t ga, uint32_t glen, struct sockaddr_storage *h)
{
    memset(h, 0, sizeof(*h));
    if (!ga || glen < 2 || glen > sizeof(*h))
        return 0;
#ifdef __AROS__
    qrx_mos_get(m, ga, h, glen);
    ((uint8_t *)h)[0] = (uint8_t)glen;
    return glen;
#else
    {
        uint8_t fam = RD8(ga + 1);
        if (fam == 2) {                  /* AF_INET */
            struct sockaddr_in *in = (struct sockaddr_in *)h;
            in->sin_family = AF_INET;
            qrx_mos_get(m, ga + 2, &in->sin_port, 2);
            qrx_mos_get(m, ga + 4, &in->sin_addr, 4);
            return sizeof(*in);
        }
        if (fam == 28 && glen >= 28) {   /* AF_INET6 (BSD numbering) */
            struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)h;
            in6->sin6_family = AF_INET6;
            qrx_mos_get(m, ga + 2, &in6->sin6_port, 2);
            qrx_mos_get(m, ga + 4, &in6->sin6_flowinfo, 4);
            qrx_mos_get(m, ga + 8, &in6->sin6_addr, 16);
            qrx_mos_get(m, ga + 24, &in6->sin6_scope_id, 4);
            return sizeof(*in6);
        }
        if (fam == 1) {                  /* AF_UNIX: the same path */
            h->ss_family = AF_UNIX;
            qrx_mos_get(m, ga + 2, (uint8_t *)h + 2, glen - 2);
            return glen;
        }
        return 0;
    }
#endif
}

/* host sockaddr -> guest buffer ga with room *glenp (guest int) */
static void addr_to_guest(qrx_mos_t *m, const struct sockaddr_storage *h, socklen_t hl,
                          uint32_t ga, uint32_t glenp)
{
    uint8_t b[32];
    uint32_t n = 0, room;
    if (!ga || !glenp)
        return;
    memset(b, 0, sizeof(b));
#ifdef __AROS__
    n = hl < sizeof(b) ? (uint32_t)hl : (uint32_t)sizeof(b);
    memcpy(b, h, n);
#else
    (void)hl;
    if (h->ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)h;
        n = 16;
        b[0] = 16;
        b[1] = 2;
        memcpy(b + 2, &in->sin_port, 2);
        memcpy(b + 4, &in->sin_addr, 4);
    } else if (h->ss_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)h;
        n = 28;
        b[0] = 28;
        b[1] = 28;
        memcpy(b + 2, &in6->sin6_port, 2);
        memcpy(b + 4, &in6->sin6_flowinfo, 4);
        memcpy(b + 8, &in6->sin6_addr, 16);
        memcpy(b + 24, &in6->sin6_scope_id, 4);
    }
#endif
    room = RD32(glenp);
    if (n > room)
        n = room;
    qrx_mos_put(m, ga, b, n);
    WR32(glenp, n);
}

/* --------------------------------------------------------- the calls */

#define D(n) QRX_D(n)
#define A(n) QRX_A(n)

static uint32_t s_socket(qrx_mos_t *m)
{
    sock_t *s = st(m);
    int dom = (int)D(0), type = (int)D(1), fd;
    if (!lib_ok(m) || !s)
        return set_errno(m, 50), 0xFFFFFFFFu;
#ifndef __AROS__
    if (dom == 28)
        dom = AF_INET6;
#endif
    fd = socket(dom, type, (int)D(2));
    if (fd < 0)
        return fail(m);
    if (fd >= MAX_SOCK) {
        host_close(fd);
        return set_errno(m, 24), 0xFFFFFFFFu;
    }
    host_nbio(fd);
    s->open[fd] = 1;
    s->shut[fd] = 0;
    s->guest_nbio[fd] = 0;
    return (uint32_t)fd;
}

static uint32_t s_bind(qrx_mos_t *m)
{
    struct sockaddr_storage h;
    socklen_t l = addr_to_host(m, A(0), D(1), &h);
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    return bind((int)D(0), (struct sockaddr *)&h, l) < 0 ? fail(m) : 0;
}

static uint32_t s_listen(qrx_mos_t *m)
{
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    return listen((int)D(0), (int)D(1)) < 0 ? fail(m) : 0;
}

static uint32_t s_accept(qrx_mos_t *m)
{
    sock_t *s = st(m);
    struct sockaddr_storage h;
    socklen_t hl = sizeof(h);
    int fd;
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    fd = accept((int)D(0), (struct sockaddr *)&h, &hl);
    if (fd < 0) {
        if (would_block() && !s->guest_nbio[D(0)]) {
            wait_again(m, s->breakmask);
            return 0;
        }
        return fail(m);
    }
    if (fd >= MAX_SOCK) {
        host_close(fd);
        return set_errno(m, 24), 0xFFFFFFFFu;
    }
    host_nbio(fd);
    s->open[fd] = 1;
    s->shut[fd] = 0;
    s->guest_nbio[fd] = 0;
    addr_to_guest(m, &h, hl, A(0), A(1));
    return (uint32_t)fd;
}

/* 1 when the socket can be written now (a connect has finished), 0 when not yet, -1 on error */
static int writable_now(int fd)
{
#ifdef __AROS__
    unsigned long lw[MAX_SOCK / 64];
    struct { struct timeval tv; uint32_t pad[2]; } t0;
    memset(lw, 0, sizeof(lw));
    memset(&t0, 0, sizeof(t0));
    lw[fd / 64] |= 1UL << (fd % 64);
    return WaitSelect(fd + 1, NULL, (fd_set *)lw, NULL, &t0.tv, NULL) > 0 ? 1 : 0;
#else
    fd_set w;
    struct timeval tv = { 0, 0 };
    int n;
    FD_ZERO(&w);
    FD_SET(fd, &w);
    n = select(fd + 1, NULL, &w, NULL, &tv);
    return n < 0 ? -1 : n > 0;
#endif
}

static uint32_t s_connect(qrx_mos_t *m)
{
    sock_t *s = st(m);
    struct sockaddr_storage h;
    socklen_t l = addr_to_host(m, A(0), D(1), &h);
    int fd = (int)D(0), e;
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    if (qrx_mos_env_on("QRX_MOS_NETDEBUG") && A(0))    /* where a program connects to */
        qrx_mos_log(m, "connect(%d, %u.%u.%u.%u:%u)", fd, qrx_mos_rd8(m, A(0) + 4), qrx_mos_rd8(m, A(0) + 5),
                    qrx_mos_rd8(m, A(0) + 6), qrx_mos_rd8(m, A(0) + 7), qrx_mos_rd16(m, A(0) + 2));
    if (connect(fd, (struct sockaddr *)&h, l) == 0)
        return 0;
    e = bsd_errno(host_errno());
    if (qrx_mos_env_on("QRX_MOS_NETDEBUG"))
        qrx_mos_log(m, "connect on %d: errno %d", fd, e);
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "connect on %d: errno %d", fd, e);
    if (e == 56 && !s->guest_nbio[fd])      /* EISCONN: the connect run again found it done */
        return 0;
    if (e != 36 && e != 37)
        return set_errno(m, e), 0xFFFFFFFFu;
    if (s->guest_nbio[fd]) {
        /* A non-blocking connect: until the host's sockets became non-blocking it completed at
         * once, and BlueFox (NSPR) depends on that; it never asks for the socket's writability
         * afterwards (no write set in any WaitSelect).  So wait for a short while, as the
         * blocking host socket did, and only report it in progress when that is not enough. */
        unsigned k;
        for (k = 0; k < 250; k++) {
            int w = writable_now(fd);
            if (w > 0) {
                int err = 0;
                socklen_t el = sizeof(err);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&err, &el);
                if (err)
                    return set_errno(m, bsd_errno(err)), 0xFFFFFFFFu;
                return 0;
            }
            if (w < 0)
                break;
            {
                struct timespec ts = { 0, 2000000L };   /* 2 ms, at most half a second */
                nanosleep(&ts, NULL);
            }
        }
        return set_errno(m, e), 0xFFFFFFFFu;
    }
    /* a blocking connect in progress: wait until the socket is writable */
    {
#ifdef __AROS__
        /* as in s_waitselect: bsdsocket's fd set in words of a long, the time-out zero for
         * 16 bytes (a QRXHostSocket that reads it as two longs waited without end) */
        unsigned long lw[MAX_SOCK / 64];
        struct { struct timeval tv; uint32_t pad[2]; } t0;
        memset(lw, 0, sizeof(lw));
        memset(&t0, 0, sizeof(t0));
        lw[fd / 64] |= 1UL << (fd % 64);
        if (WaitSelect(fd + 1, NULL, (fd_set *)lw, NULL, &t0.tv, NULL) > 0) {
#else
        fd_set w;
        struct timeval tv = { 0, 0 };
        FD_ZERO(&w);
        FD_SET(fd, &w);
        if (select(fd + 1, NULL, &w, NULL, &tv) > 0) {
#endif
            int err = 0;
            socklen_t el = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&err, &el);
            if (err)
                return set_errno(m, bsd_errno(err)), 0xFFFFFFFFu;
            return 0;
        }
    }
    wait_again(m, s->breakmask);
    return 0;
}

static uint32_t do_send(qrx_mos_t *m, uint32_t fd, uint32_t buf, uint32_t len, uint32_t flags,
                        uint32_t to, uint32_t tolen)
{
    sock_t *s = st(m);
    struct sockaddr_storage h;
    socklen_t l = to ? addr_to_host(m, to, tolen, &h) : 0;
    long r;
    if (!valid_fd(m, fd) || !qrx_mos_valid(m, buf, len))
        return set_errno(m, 9), 0xFFFFFFFFu;
    r = to ? sendto((int)fd, (const char *)m->mem + buf, len, (int)flags, (struct sockaddr *)&h, l)
           : send((int)fd, (const char *)m->mem + buf, len, (int)flags);
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
    {
        char hx[200] = "";
        uint32_t i;
        for (i = 0; i < len && i < 48; i++)
            snprintf(hx + 2 * i, 3, "%02x", m->mem[buf + i]);
        qrx_mos_log(m, "send on %u: %u bytes -> %ld (errno %d) %s", fd, len, r, r < 0 ? (int)host_errno() : 0, hx);
    }
    if (r < 0) {
        if (would_block() && !s->guest_nbio[fd]) {
            wait_again(m, s->breakmask);
            return 0;
        }
        return fail(m);
    }
    return (uint32_t)r;
}

static uint32_t do_recv(qrx_mos_t *m, uint32_t fd, uint32_t buf, uint32_t len, uint32_t flags,
                        uint32_t from, uint32_t fromlen)
{
    sock_t *s = st(m);
    struct sockaddr_storage h;
    socklen_t hl = sizeof(h);
    long r;
    if (!valid_fd(m, fd) || !qrx_mos_valid(m, buf, len))
        return set_errno(m, 9), 0xFFFFFFFFu;
    /* recv without an address: QRXHostSocket's recvfrom (NET_RECVFROM) brought no TCP data */
    r = (from || qrx_mos_env_on("QRX_MOS_RECVFROM"))
        ? recvfrom((int)fd, (char *)m->mem + buf, len, (int)flags, (struct sockaddr *)&h, &hl)
        : recv((int)fd, (char *)m->mem + buf, len, (int)flags);
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG")) {
        static unsigned nr;
        if (r >= 0 || nr++ % 500u == 0)
            qrx_mos_log(m, "recv on %u: %u wanted -> %ld (errno %d) nbio %d", fd, len, r, r < 0 ? (int)host_errno() : 0,
                        s->guest_nbio[fd]);
    }
    if (r < 0) {
        if (would_block() && !s->guest_nbio[fd]) {
            wait_again(m, s->breakmask);
            return 0;
        }
        return fail(m);
    }
    if (from)
        addr_to_guest(m, &h, hl, from, fromlen);
    return (uint32_t)r;
}

/* sendto(s D0, msg A0, len D1, flags D2, to A1, tolen D3) */
static uint32_t s_sendto(qrx_mos_t *m) { return do_send(m, D(0), A(0), D(1), D(2), A(1), D(3)); }
/* send(s D0, msg A0, len D1, flags D2) */
static uint32_t s_send(qrx_mos_t *m) { return do_send(m, D(0), A(0), D(1), D(2), 0, 0); }
/* recvfrom(s D0, buf A0, len D1, flags D2, from A1, fromlen A2) */
static uint32_t s_recvfrom(qrx_mos_t *m) { return do_recv(m, D(0), A(0), D(1), D(2), A(1), A(2)); }
/* recv(s D0, buf A0, len D1, flags D2) */
static uint32_t s_recv(qrx_mos_t *m) { return do_recv(m, D(0), A(0), D(1), D(2), 0, 0); }

/* shutdown(s D0, how D1): a direction shut down once is not shut down again */
static uint32_t s_shutdown(qrx_mos_t *m)
{
    sock_t *s = st(m);
    uint32_t fd = D(0), how = D(1), dirs = how == 0 ? 1u : how == 1 ? 2u : 3u;
    if (!valid_fd(m, fd))
        return set_errno(m, 9), 0xFFFFFFFFu;
    if (how > 2)
        return set_errno(m, 22), 0xFFFFFFFFu;
    if ((s->shut[fd] & dirs) == dirs)
        return 0;
    if (shutdown((int)fd, (int)how) < 0)
        return fail(m);
    s->shut[fd] |= (uint8_t)dirs;
    return 0;
}

/* BSD socket option numbers -> host */
static int opt_to_host(uint32_t level, uint32_t name, int *hl, int *hn)
{
    /* IPPROTO_TCP 3, 4, 5 are TCP_KEEPIDLE/KEEPINTVL/KEEPCNT in AmigaOS 4's (clib4's, Roadshow's)
     * numbering; on BSD stacks 4 is TCP_NOPUSH and on Linux 3 is TCP_CORK, both of which hold
     * sent data back (curl sets them for keep-alive) */
    if (level == 6 && name >= 3 && name <= 5) {
#if defined(TCP_KEEPIDLE) && !defined(__AROS__)
        *hl = IPPROTO_TCP;
        *hn = name == 3 ? TCP_KEEPIDLE : name == 4 ? TCP_KEEPINTVL : TCP_KEEPCNT;
        return 1;
#else
        return 0;           /* keep-alive timing: accepted, the stack's own is used */
#endif
    }
#ifdef __AROS__
    *hl = (int)level;
    *hn = (int)name;
    return 1;
#else
    if (level == 0xFFFF) {
        *hl = SOL_SOCKET;
        switch (name) {
        case 0x0004: *hn = SO_REUSEADDR; return 1;
        case 0x0008: *hn = SO_KEEPALIVE; return 1;
        case 0x0020: *hn = SO_BROADCAST; return 1;
        case 0x0080: *hn = SO_LINGER; return 1;
        case 0x0100: *hn = SO_OOBINLINE; return 1;
        case 0x0200: *hn = SO_REUSEPORT; return 1;
        case 0x1001: *hn = SO_SNDBUF; return 1;
        case 0x1002: *hn = SO_RCVBUF; return 1;
        case 0x1003: *hn = SO_SNDLOWAT; return 1;
        case 0x1004: *hn = SO_RCVLOWAT; return 1;
        case 0x1007: *hn = SO_ERROR; return 1;
        case 0x1008: *hn = SO_TYPE; return 1;
        default: return 0;
        }
    }
    *hl = (int)level;   /* IPPROTO_TCP/IP/IPV6: TCP_NODELAY etc. are the same */
    *hn = (int)name;
    return 1;
#endif
}

/* setsockopt(s D0, level D1, optname D2, optval A0, optlen D3) */
static uint32_t s_setsockopt(qrx_mos_t *m)
{
    int hl, hn, v;
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    if (!opt_to_host(D(1), D(2), &hl, &hn))
        return 0;   /* unknown here: accepted */
    if (D(3) == 4 && A(0)) {
        v = (int)RD32(A(0));
        return setsockopt((int)D(0), hl, hn, (const void *)&v, sizeof(v)) < 0 ? fail(m) : 0;
    }
    if (hl == SOL_SOCKET && hn == SO_LINGER && D(3) >= 8) {
        struct linger lg;
        lg.l_onoff = (int)RD32(A(0));
        lg.l_linger = (int)RD32(A(0) + 4);
        return setsockopt((int)D(0), hl, hn, (const void *)&lg, sizeof(lg)) < 0 ? fail(m) : 0;
    }
    return 0;
}

/* getsockopt(s D0, level D1, optname D2, optval A0, optlen A1) */
static uint32_t s_getsockopt(qrx_mos_t *m)
{
    int hl, hn, v = 0;
    socklen_t l = sizeof(v);
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    if (!opt_to_host(D(1), D(2), &hl, &hn))
        return set_errno(m, 42), 0xFFFFFFFFu;
    if (getsockopt((int)D(0), hl, hn, (void *)&v, &l) < 0)
        return fail(m);
    if (hl == SOL_SOCKET && hn == SO_ERROR)
        v = v ? bsd_errno(v) : 0;
    if (A(0))
        WR32(A(0), (uint32_t)v);
    if (A(1))
        WR32(A(1), 4);
    return 0;
}

static uint32_t name_call(qrx_mos_t *m, int peer)
{
    struct sockaddr_storage h;
    socklen_t hl = sizeof(h);
    int r;
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    r = peer ? getpeername((int)D(0), (struct sockaddr *)&h, &hl)
             : getsockname((int)D(0), (struct sockaddr *)&h, &hl);
    if (r < 0)
        return fail(m);
    addr_to_guest(m, &h, hl, A(0), A(1));
    return 0;
}

/* getsockname / getpeername(s D0, name A0, namelen A1) */
static uint32_t s_getsockname(qrx_mos_t *m) { return name_call(m, 0); }
static uint32_t s_getpeername(qrx_mos_t *m) { return name_call(m, 1); }

/* IoctlSocket(s D0, request D1, argp A0) */
static uint32_t s_ioctlsocket(qrx_mos_t *m)
{
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "IoctlSocket(%u, %08x, %08x)", D(0), D(1), A(0) ? RD32(A(0)) : 0);
    sock_t *s = st(m);
    uint32_t fd = D(0), req = D(1);
    if (!valid_fd(m, fd))
        return set_errno(m, 9), 0xFFFFFFFFu;
    if (req == 0x8004667Eu) {          /* FIONBIO */
        s->guest_nbio[fd] = A(0) && RD32(A(0)) != 0;
        return 0;
    }
    if (req == 0x4004667Fu) {          /* FIONREAD */
        int n = 0;
#ifdef __AROS__
        LONG ln = 0;                   /* (32 bits, as FIONBIO's) */
        IoctlSocket((int)fd, 0x4004667FUL, (char *)&ln);   /* FIONREAD of a 32-bit LONG */
        n = (int)ln;
#else
        ioctl((int)fd, FIONREAD, &n);
#endif
        if (A(0))
            WR32(A(0), (uint32_t)n);
        return 0;
    }
    if (req == 0x8004667Du)            /* FIOASYNC: not here */
        return 0;
    return set_errno(m, 22), 0xFFFFFFFFu;
}

static uint32_t s_closesocket(qrx_mos_t *m)
{
    sock_t *s = st(m);
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    s->open[D(0)] = 0;
    return host_close((int)D(0)) < 0 ? fail(m) : 0;
}

/* guest fd_set (32-bit big-endian words) <-> host */
static int set_in(qrx_mos_t *m, uint32_t g, uint32_t nfds, fd_set *h)
{
    uint32_t fd;
    int max = -1;
    FD_ZERO(h);
    if (!g)
        return -1;
    for (fd = 0; fd < nfds && fd < MAX_SOCK; fd++)
        if (RD32(g + (fd / 32u) * 4u) & (1u << (fd % 32u)) && valid_fd(m, fd)) {
            FD_SET((int)fd, h);
            max = (int)fd;
        }
    return max;
}

static void set_out(qrx_mos_t *m, uint32_t g, uint32_t nfds, fd_set *h)
{
    uint32_t fd, w;
    if (!g)
        return;
    for (w = 0; w < (nfds + 31u) / 32u; w++)
        WR32(g + w * 4u, 0);
    for (fd = 0; fd < nfds && fd < MAX_SOCK; fd++)
        if (FD_ISSET((int)fd, h))
            WR32(g + (fd / 32u) * 4u, RD32(g + (fd / 32u) * 4u) | (1u << (fd % 32u)));
}

/* WaitSelect(nfds D0, read A0, write A1, except A2, timeout A3, sigmask D1) */
static uint32_t s_waitselect(qrx_mos_t *m)
{
    sock_t *s = st(m);
    uint32_t nfds = D(0), sp = D(1), sigs = sp ? RD32(sp) : 0, got;
    fd_set r, w, e;
    struct timeval tv = { 0, 0 };
    int max = -1, k, n;
    uint64_t now = qrx_mos_now_ms();
    if (!s)
        return 0;
#ifndef __AROS__
    /* a bsdsocket stack numbers an opener's sockets from 0, the host from 3 on: a program that
     * counts its own (bebbosshd's nfds 1) would leave its socket out; up to AmiTCP's FD_SETSIZE */
    for (k = (int)nfds; k < 64; k++)
        if (s->open[k])
            nfds = (uint32_t)k + 1u;
#endif
    k = set_in(m, A(0), nfds, &r); if (k > max) max = k;
    k = set_in(m, A(1), nfds, &w); if (k > max) max = k;
    k = set_in(m, A(2), nfds, &e); if (k > max) max = k;
    n = 0;
    if (max >= 0 && lib_ok(m)) {
#ifdef __AROS__
        /* zero for 16 bytes: QRX OS One 64's bsdsocket read its timeval as two 64-bit longs
         * before 2026-11-30, the time-out then came from whatever followed tv */
        struct { struct timeval tv; uint32_t pad[2]; } t0;
        /* bsdsocket's fd sets are words of a long (sys/net_types.h, QRXHostSocket); the posixc
         * fd_set this file gets has 32-bit words: on m68k64 they differ */
        unsigned long lr[MAX_SOCK / 64], lw[MAX_SOCK / 64], le[MAX_SOCK / 64];
        int b;
        memset(&t0, 0, sizeof(t0));
        memset(lr, 0, sizeof(lr));
        memset(lw, 0, sizeof(lw));
        memset(le, 0, sizeof(le));
        for (b = 0; b <= max; b++) {
            if (A(0) && FD_ISSET(b, &r)) lr[b / 64] |= 1UL << (b % 64);
            if (A(1) && FD_ISSET(b, &w)) lw[b / 64] |= 1UL << (b % 64);
            if (A(2) && FD_ISSET(b, &e)) le[b / 64] |= 1UL << (b % 64);
        }
        {
            unsigned long r0 = lr[0], w0 = lw[0];
            n = WaitSelect(max + 1, A(0) ? (fd_set *)lr : NULL, A(1) ? (fd_set *)lw : NULL,
                           A(2) ? (fd_set *)le : NULL, &t0.tv, NULL);
            if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG")) {
                static unsigned nw;
                if (nw++ % 200u == 0 || (n > 0 && (r0 | w0) & ~0x6UL))
                    qrx_mos_log(m, "WaitSelect #%u: nfds %d read %lx write %lx sigs %08x -> %d: read %lx write %lx",
                                nw, max + 1, r0, w0, sigs, n, lr[0], lw[0]);
            }
        }
        FD_ZERO(&r);
        FD_ZERO(&w);
        FD_ZERO(&e);
        for (b = 0; n > 0 && b <= max; b++) {
            if (lr[b / 64] & (1UL << (b % 64))) FD_SET(b, &r);
            if (lw[b / 64] & (1UL << (b % 64))) FD_SET(b, &w);
            if (le[b / 64] & (1UL << (b % 64))) FD_SET(b, &e);
        }
        (void)tv;
#else
        n = select(max + 1, A(0) ? &r : NULL, A(1) ? &w : NULL, A(2) ? &e : NULL, &tv);
#endif
        if (n < 0) {
            s->deadline[m->cur] = 0;
            return fail(m);
        }
    }
    got = m->sig_recvd & sigs;
    if (n > 0 || got) {
        s->deadline[m->cur] = 0;
        if (n > 0) {
            set_out(m, A(0), nfds, &r);
            set_out(m, A(1), nfds, &w);
            set_out(m, A(2), nfds, &e);
        } else {
            set_out(m, A(0), nfds, &r);   /* r, w, e are empty after select() */
            set_out(m, A(1), nfds, &r);
            set_out(m, A(2), nfds, &r);
        }
        if (got) {
            m->sig_recvd &= ~got;
            WR32(m->process + 26, m->sig_recvd);
        }
        if (sp)
            WR32(sp, got);
        return (uint32_t)(n > 0 ? n : 0);
    }
    /* nothing yet: the time-out, counted from the first call */
    if (!s->deadline[m->cur]) {
        uint64_t t = 0xFFFFFFFFFFFFFFFFull;
        if (A(3))
            t = now + (uint64_t)RD32(A(3)) * 1000u + RD32(A(3) + 4) / 1000u;
        s->deadline[m->cur] = t;
    }
    if (now >= s->deadline[m->cur]) {
        s->deadline[m->cur] = 0;
        set_out(m, A(0), nfds, &r);
        set_out(m, A(1), nfds, &w);
        set_out(m, A(2), nfds, &e);
        if (sp)
            WR32(sp, 0);
        return 0;
    }
    wait_again(m, sigs);
    return 0;
}

/* SetSocketSignals(intr D0, io D1, urg D2) */
static uint32_t s_setsocketsignals(qrx_mos_t *m)
{
    if (qrx_mos_env_on("QRX_MOS_SCHEDDEBUG"))
        qrx_mos_log(m, "SetSocketSignals(%08x, %08x, %08x)", D(0), D(1), D(2));
    sock_t *s = st(m);
    if (s)
        s->breakmask = D(0);
    return 0;
}

static uint32_t s_getdtablesize(qrx_mos_t *m)
{
    (void)m;
    return MAX_SOCK;
}

static uint32_t s_errno(qrx_mos_t *m)
{
    sock_task_t *t = tk(m);
    return t ? (uint32_t)t->last_errno : 0;
}

/* SetErrnoPtr(ptr A0, size D0) */
static uint32_t s_seterrnoptr(qrx_mos_t *m)
{
    sock_task_t *t = tk(m);
    if (!t || (D(0) != 1 && D(0) != 2 && D(0) != 4))
        return 0xFFFFFFFFu;
    t->errno_ptr = A(0);
    t->errno_size = D(0);
    shared_errno(m, t);
    return 0;
}

/* SocketBaseTagList(tags A0): SBTM_* codes */
static uint32_t static_buf(qrx_mos_t *m, uint32_t *slot, uint32_t size);

static uint32_t s_socketbasetaglist(qrx_mos_t *m)
{
    sock_t *s = st(m);
    sock_task_t *t = tk(m);
    uint32_t list = A(0), guard = 0;
    while (s && t && list && guard++ < 64) {
        uint32_t tag = RD32(list), d = RD32(list + 4);
        uint32_t code, setv, ref;
        if (tag == 0)
            break;
        list += 8;
        if (m->trace)
            qrx_mos_log(m, "  SocketBaseTagList tag %08x data %08x", tag, d);
        if (!(tag & 0x80000000u))
            continue;
        code = (tag >> 1) & 0x3FFFu;
        setv = tag & 1u;
        ref = (tag & 0x8000u) != 0;
        switch (code) {
        case 1:   /* SBTC_BREAKMASK */
            if (setv) s->breakmask = d; else WR32(ref ? d : list - 4, s->breakmask);
            break;
        case 6:   /* SBTC_ERRNO */
            if (setv) t->last_errno = (int32_t)d; else WR32(ref ? d : list - 4, (uint32_t)t->last_errno);
            break;
        case 7:   /* SBTC_HERRNO */
            if (!setv) WR32(ref ? d : list - 4, t->herrno);
            break;
        case 8:   /* SBTC_DTABLESIZE */
            if (!setv) WR32(ref ? d : list - 4, MAX_SOCK);
            break;
        case 21: case 22: case 24:   /* SBTC_ERRNO{BYTE,WORD,LONG}PTR */
            if (setv) {
                t->errno_ptr = d;
                t->errno_size = code == 21 ? 1u : code == 22 ? 2u : 4u;
                shared_errno(m, t);
            }
            break;
        case 25:  /* SBTC_HERRNOLONGPTR */
            break;
        case 14: case 15: case 16: case 17: case 18:
            /* SBTC_ERRNOSTRPTR, _HERRNOSTRPTR, _IOERRNOSTRPTR, _S2(W)ERRNOSTRPTR: the error text of
             * the number in ti_Data (GETREF: of the number the pointer points at) */
            if (!setv) {
                static uint32_t txt[5];
                uint32_t g, num = ref ? RD32(d) : d;
                char buf[96];
                if (code == 14)
                    snprintf(buf, sizeof(buf), "%s", strerror((int)num));
                else if (code == 15)
                    snprintf(buf, sizeof(buf), "%s", num == 1 ? "Unknown host" : num == 2 ? "Host name lookup failure" :
                             num == 3 ? "Unknown server error" : num == 4 ? "No address associated with name" : "Resolver error");
                else
                    snprintf(buf, sizeof(buf), "Error %u", num);
                if ((g = static_buf(m, &txt[code - 14], 96))) {
                    qrx_mos_put(m, g, buf, (uint32_t)strlen(buf) + 1u);
                    WR32(ref ? d : list - 4, g);
                }
            }
            break;
        case 29:  /* SBTC_RELEASESTRPTR: the stack's name and version */
            if (!setv) {
                static uint32_t rel_txt;
                uint32_t g = static_buf(m, &rel_txt, 64);
                if (g) {
                    qrx_mos_put(m, g, "QRX bsdsocket 4.0 (host TCP/IP)", 32);
                    WR32(ref ? d : list - 4, g);
                }
            }
            break;
        default:
            /* signal masks, logging, callbacks: a set is accepted, a get answers 0 (it wrote
             * nothing before, and the caller read what happened to be there as a pointer) */
            if (!setv)
                WR32(ref ? d : list - 4, 0);
            break;
        }
    }
    return 0;
}

static uint32_t static_buf(qrx_mos_t *m, uint32_t *slot, uint32_t size)
{
    if (!*slot)
        *slot = qrx_mos_alloc(m, size, MEMF_CLEAR);
    return *slot;
}

/* Inet_NtoA(in D0): a static string */
static uint32_t s_inet_ntoa(qrx_mos_t *m)
{
    sock_t *s = st(m);
    uint32_t a = D(0), g;
    char buf[20];
    if (!s || !(g = static_buf(m, &s->ntoa, 20)))
        return 0;
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", a >> 24, (a >> 16) & 255u, (a >> 8) & 255u, a & 255u);
    qrx_mos_put(m, g, buf, (uint32_t)strlen(buf) + 1u);
    return g;
}

/* inet_addr(cp A0) */
static uint32_t s_inet_addr(qrx_mos_t *m)
{
    char buf[64];
    unsigned a, b, c, d;
    qrx_mos_str(m, A(0), buf, sizeof(buf));
    if (sscanf(buf, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return 0xFFFFFFFFu;
    return (a << 24) | (b << 16) | (c << 8) | d;
}

/* gethostbyname(name A0): a static struct hostent of IPv4 addresses */
static uint32_t s_gethostbyname(qrx_mos_t *m)
{
    sock_t *s = st(m);
    char name[256];
    struct hostent *he;
    uint32_t g, i, n;
    if (!s || !lib_ok(m))
        return 0;
    qrx_mos_str(m, A(0), name, sizeof(name));
    he = gethostbyname(name);
    if (qrx_mos_env_on("QRX_MOS_NETDEBUG"))       /* which hosts a program looks up */
        qrx_mos_log(m, "gethostbyname(\"%s\") -> %s", name, he ? "found" : "not found");
    const char *fallback = getenv("QRX_MOS_RESOLVE");
    unsigned f0, f1, f2, f3;
    int fb_ok = fallback && sscanf(fallback, "%u.%u.%u.%u", &f0, &f1, &f2, &f3) == 4 &&
                f0 < 256 && f1 < 256 && f2 < 256 && f3 < 256;
    if (((!he || he->h_addrtype != AF_INET) &&
         (!strcmp(name, "qrxmorphos") || !strcmp(name, "localhost"))) || fb_ok) {
        /* the machine's own name (gethostname), which no name server knows: the loopback
         * address, as /etc/hosts gives it (GLQuake's NET_Init looks itself up so).
         * QRX_MOS_RESOLVE=<address>: every other name is that address, also one a name server
         * knows (a machine whose only way out is a forwarder there, e.g. to an HTTPS proxy:
         * the real address would not be reachable from it) */
        static char lo_addr[4], *lo_list[2] = { lo_addr, NULL }, *no_alias[1] = { NULL };
        static char lo_name[256];
        static struct hostent lo;
        uint32_t a = (!strcmp(name, "qrxmorphos") || !strcmp(name, "localhost")) ? 0x7f000001u
                                                                                 : (f0 << 24 | f1 << 16 | f2 << 8 | f3);
        lo_addr[0] = (char)(a >> 24); lo_addr[1] = (char)(a >> 16);
        lo_addr[2] = (char)(a >> 8);  lo_addr[3] = (char)a;
        snprintf(lo_name, sizeof(lo_name), "%s", name);
        lo.h_name = lo_name;
        lo.h_aliases = no_alias;
        lo.h_addrtype = AF_INET;
        lo.h_length = 4;
        lo.h_addr_list = lo_list;
        he = &lo;
    }
    if (!he || he->h_addrtype != AF_INET) {
        if (tk(m))
            tk(m)->herrno = 1;   /* HOST_NOT_FOUND */
        return 0;
    }
    if (!(g = static_buf(m, &s->hostent, 1024)))
        return 0;
    memset(m->mem + g, 0, 1024);
    for (n = 0; he->h_addr_list[n] && n < 16; n++)
        ;
    /* hostent at 0 (20 bytes), aliases at 20, address pointers at 24, the
     * addresses at 96, the name at 160 */
    WR32(g + 0, g + 160);
    WR32(g + 4, g + 20);
    WR32(g + 8, 2);
    WR32(g + 12, 4);
    WR32(g + 16, g + 24);
    for (i = 0; i < n; i++) {
        qrx_mos_put(m, g + 96 + i * 4, he->h_addr_list[i], 4);
        WR32(g + 24 + i * 4, g + 96 + i * 4);
    }
    qrx_mos_put(m, g + 160, he->h_name, (uint32_t)strnlen(he->h_name, 800) + 1u);
    return g;
}

/* gethostname(name A0, len D0) */
static uint32_t s_gethostname(qrx_mos_t *m)
{
    char buf[256] = "qrxmorphos";
    uint32_t n;
#ifndef __AROS__
    gethostname(buf, sizeof(buf) - 1);
#endif
    n = (uint32_t)strlen(buf) + 1u;
    if (n > D(0))
        n = D(0);
    if (n && qrx_mos_valid(m, A(0), n)) {
        qrx_mos_put(m, A(0), buf, n);
        qrx_mos_wr8(m, A(0) + n - 1, 0);
    }
    return 0;
}

static uint32_t s_gethostid(qrx_mos_t *m)
{
    (void)m;
    return 0x7F000001u;
}

/* Dup2Socket(old D0, new D1): only -1 for new (a duplicate) is done */
static uint32_t s_dup2socket(qrx_mos_t *m)
{
    sock_t *s = st(m);
    int fd;
    if (!valid_fd(m, D(0)) || (int32_t)D(1) != -1)
        return set_errno(m, 22), 0xFFFFFFFFu;
#ifdef __AROS__
    fd = lib_ok(m) ? Dup2Socket((LONG)D(0), -1) : -1;
#else
    fd = dup((int)D(0));
#endif
    if (fd < 0 || fd >= MAX_SOCK)
        return fail(m);
    s->open[fd] = 1;
    s->shut[fd] = 0;
    s->guest_nbio[fd] = s->guest_nbio[D(0)];
    return (uint32_t)fd;
}

/* ReleaseSocket(fd D0, id D1) / ReleaseCopyOfSocket / ObtainSocket(id D0, domain D1, type D2,
 * protocol D3): a server hands an accepted socket to the process that serves it (binkd, inetd-style
 * servers). One table serves all the program's tasks, so a released socket stays open, is parked
 * under its id and becomes the descriptor ObtainSocket returns. id -1 (UNIQUE_ID): one is made. */
#define REL_MAX 64
static struct { int32_t id; int fd; } rel[REL_MAX];
static int32_t rel_next = 0x10000;

static uint32_t do_release(qrx_mos_t *m, int fd, int32_t id)
{
    sock_t *s = st(m);
    int i, k = -1;
    if (id == -1)
        id = rel_next++;
    for (i = 0; i < REL_MAX; i++) {
        if (rel[i].fd > 0 && rel[i].id == id)
            return set_errno(m, 48), 0xFFFFFFFFu;    /* EADDRINUSE: the id is taken */
        if (k < 0 && rel[i].fd <= 0)
            k = i;
    }
    if (k < 0)
        return set_errno(m, 24), 0xFFFFFFFFu;        /* EMFILE */
    rel[k].id = id;
    rel[k].fd = fd;
    s->open[fd] = 0;                                 /* parked: not the releaser's any more */
    return (uint32_t)id;
}

static uint32_t s_releasesocket(qrx_mos_t *m)
{
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
    return do_release(m, (int)D(0), (int32_t)D(1));
}

static uint32_t s_releasecopyofsocket(qrx_mos_t *m)
{
    sock_t *s = st(m);
    int fd;
    if (!valid_fd(m, D(0)))
        return set_errno(m, 9), 0xFFFFFFFFu;
#ifdef __AROS__
    fd = lib_ok(m) ? Dup2Socket((LONG)D(0), -1) : -1;
#else
    fd = dup((int)D(0));
#endif
    if (fd < 0 || fd >= MAX_SOCK)
        return fail(m);
    s->open[fd] = 1;
    s->shut[fd] = 0;
    s->guest_nbio[fd] = s->guest_nbio[D(0)];
    return do_release(m, fd, (int32_t)D(1));
}

static uint32_t s_obtainsocket(qrx_mos_t *m)
{
    sock_t *s = st(m);
    int i;
    for (i = 0; i < REL_MAX; i++)
        if (rel[i].fd > 0 && rel[i].id == (int32_t)D(0)) {
            int fd = rel[i].fd;
            rel[i].fd = 0;
            s->open[fd] = 1;
            s->shut[fd] = 0;
            return (uint32_t)fd;
        }
    return set_errno(m, 22), 0xFFFFFFFFu;            /* EINVAL: nothing released under it */
}

/* getservbyname(name A0, proto A1), getservbyport(port D0, proto A0): a struct servent (s_name,
 * s_aliases, s_port, s_proto) from the host's services; getprotobyname(name A0) /
 * getprotobynumber(D0): a struct protoent (p_name, p_aliases, p_proto). NULL when unknown. */
static uint32_t put_servent(qrx_mos_t *m, const char *name, uint32_t port, const char *proto)
{
    static uint32_t buf;
    sock_t *s = st(m);
    uint32_t g;
    (void)s;
    if (!(g = static_buf(m, &buf, 256)))
        return 0;
    memset(m->mem + g, 0, 256);
    WR32(g + 0, g + 32);
    WR32(g + 4, g + 16);                             /* no aliases */
    WR32(g + 8, port);
    WR32(g + 12, g + 128);
    qrx_mos_put(m, g + 32, name, (uint32_t)strnlen(name, 90) + 1u);
    qrx_mos_put(m, g + 128, proto, (uint32_t)strnlen(proto, 90) + 1u);
    return g;
}

static uint32_t s_getservbyname(qrx_mos_t *m)
{
    char name[96], proto[16];
    struct servent *se;
    qrx_mos_str(m, A(0), name, sizeof(name));
    proto[0] = 0;
    if (A(1))
        qrx_mos_str(m, A(1), proto, sizeof(proto));
    if (!lib_ok(m) || !(se = getservbyname(name, proto[0] ? proto : NULL)))
        return 0;
    return put_servent(m, se->s_name, (uint32_t)ntohs((uint16_t)se->s_port), se->s_proto);
}

static uint32_t s_getservbyport(qrx_mos_t *m)
{
    char proto[16];
    struct servent *se;
    proto[0] = 0;
    if (A(0))
        qrx_mos_str(m, A(0), proto, sizeof(proto));
    if (!lib_ok(m) || !(se = getservbyport((int)htons((uint16_t)D(0)), proto[0] ? proto : NULL)))
        return 0;
    return put_servent(m, se->s_name, (uint32_t)ntohs((uint16_t)se->s_port), se->s_proto);
}

static uint32_t put_protoent(qrx_mos_t *m, const char *name, uint32_t num)
{
    static uint32_t buf;
    uint32_t g;
    if (!(g = static_buf(m, &buf, 64)))
        return 0;
    memset(m->mem + g, 0, 64);
    WR32(g + 0, g + 16);
    WR32(g + 4, g + 12);
    WR32(g + 8, num);
    qrx_mos_put(m, g + 16, name, (uint32_t)strnlen(name, 40) + 1u);
    return g;
}

/* the protocols programs ask for: no host database needed */
static uint32_t s_getprotobyname(qrx_mos_t *m)
{
    char name[32];
    qrx_mos_str(m, A(0), name, sizeof(name));
    if (!strcasecmp(name, "tcp")) return put_protoent(m, "tcp", 6);
    if (!strcasecmp(name, "udp")) return put_protoent(m, "udp", 17);
    if (!strcasecmp(name, "icmp")) return put_protoent(m, "icmp", 1);
    if (!strcasecmp(name, "ip")) return put_protoent(m, "ip", 0);
    return 0;
}

static uint32_t s_getprotobynumber(qrx_mos_t *m)
{
    switch (D(0)) {
    case 6: return put_protoent(m, "tcp", 6);
    case 17: return put_protoent(m, "udp", 17);
    case 1: return put_protoent(m, "icmp", 1);
    case 0: return put_protoent(m, "ip", 0);
    default: return 0;
    }
}

/* ------------------------------------------- loopback without a TCP stack
 *
 * QRX OS One may run without bsdsocket.library (no TCP/IP stack).  Programs
 * still use sockets inside themselves: NSPR (BlueFox) wakes its threads
 * through a TCP socket pair on 127.0.0.1.  Then these calls work on
 * in-process stream sockets: bind/listen/connect/accept pair them by port,
 * send/recv move bytes between them, WaitSelect sees what is readable.
 * Other addresses get ENETUNREACH.  QRX_MOS_VSOCK=1 forces this on a host. */

#define VS_MAX 64
#define VS_BASE 3            /* first descriptor */
#define VS_BUF 65536u

typedef struct {
    int used, type, listening, peer, peer_gone, nbio, shut_wr;
    uint16_t port;           /* bound port, host order */
    uint32_t addr;           /* bound address, host order */
    int backlog[16], nback;
    uint8_t *buf;            /* received bytes */
    uint32_t head, len;
} vsock_t;

static vsock_t vs[VS_MAX];
static uint16_t vs_next_port = 40000;

static int vmode(qrx_mos_t *m)
{
    static int forced = -1;
    if (forced < 0) {
        const char *e = getenv("QRX_MOS_VSOCK");
        forced = e && *e == '1';
    }
    if (forced)
        return 1;
#ifdef __AROS__
    return !lib_ok(m);
#else
    (void)m;
    return 0;
#endif
}

static vsock_t *vget(qrx_mos_t *m, uint32_t fd)
{
    (void)m;
    if (fd < VS_BASE || fd >= VS_BASE + VS_MAX || !vs[fd - VS_BASE].used)
        return NULL;
    return &vs[fd - VS_BASE];
}

static int vnew(int type)
{
    int i;
    for (i = 0; i < VS_MAX; i++)
        if (!vs[i].used) {
            memset(&vs[i], 0, sizeof(vs[i]));
            vs[i].buf = (uint8_t *)malloc(VS_BUF);
            if (!vs[i].buf)
                return -1;
            vs[i].used = 1;
            vs[i].type = type;
            vs[i].peer = -1;
            return i;
        }
    return -1;
}

static uint32_t verr(qrx_mos_t *m, int32_t e)
{
    set_errno(m, e);
    return 0xFFFFFFFFu;
}

#define VFD(fd) ((uint32_t)((fd) + VS_BASE))

static uint32_t v_socket(qrx_mos_t *m)
{
    int i;
    if (D(0) != 2)                     /* AF_INET only */
        return verr(m, 47);
    i = vnew((int)D(1));
    return i < 0 ? verr(m, 24) : VFD(i);
}

static uint32_t v_bind(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    uint16_t port;
    if (!v)
        return verr(m, 9);
    if (!A(0) || D(1) < 8)
        return verr(m, 22);
    port = qrx_mos_rd16(m, A(0) + 2);
    v->addr = RD32(A(0) + 4);
    if (v->addr && v->addr != 0x7F000001u)
        return verr(m, 49);            /* EADDRNOTAVAIL: only loopback here */
    v->port = port ? port : vs_next_port++;
    return 0;
}

static uint32_t v_listen(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    if (!v)
        return verr(m, 9);
    if (!v->port)
        v->port = vs_next_port++;
    v->listening = 1;
    return 0;
}

static void v_name(qrx_mos_t *m, uint16_t port, uint32_t ga, uint32_t glenp)
{
    uint8_t b[16];
    uint32_t n = 16;
    if (!ga || !glenp)
        return;
    memset(b, 0, sizeof(b));
    b[0] = 16;
    b[1] = 2;
    b[2] = (uint8_t)(port >> 8);
    b[3] = (uint8_t)port;
    b[4] = 127;
    b[7] = 1;
    if (RD32(glenp) < n)
        n = RD32(glenp);
    qrx_mos_put(m, ga, b, n);
    WR32(glenp, n);
}

static uint32_t v_connect(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    uint32_t addr;
    uint16_t port;
    int i, srv;
    if (!v)
        return verr(m, 9);
    if (v->peer >= 0)
        return verr(m, 56);            /* EISCONN */
    if (!A(0) || D(1) < 8)
        return verr(m, 22);
    port = qrx_mos_rd16(m, A(0) + 2);
    addr = RD32(A(0) + 4);
    if (addr != 0x7F000001u && addr != 0)
        return verr(m, 51);            /* ENETUNREACH: no network */
    for (i = 0; i < VS_MAX; i++)
        if (vs[i].used && vs[i].listening && vs[i].port == port)
            break;
    if (i == VS_MAX || vs[i].nback >= 16)
        return verr(m, 61);            /* ECONNREFUSED */
    srv = vnew(v->type);
    if (srv < 0)
        return verr(m, 55);
    vs[srv].port = port;
    vs[srv].peer = (int)(v - vs);
    if (!v->port)
        v->port = vs_next_port++;
    v->peer = srv;
    vs[i].backlog[vs[i].nback++] = srv;
    return 0;
}

static uint32_t v_accept(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    int c, k;
    if (!v)
        return verr(m, 9);
    if (!v->listening)
        return verr(m, 22);
    if (!v->nback) {
        if (v->nbio)
            return verr(m, 35);
        wait_again(m, st(m) ? st(m)->breakmask : 0x1000u);
        return 0;
    }
    c = v->backlog[0];
    for (k = 1; k < v->nback; k++)
        v->backlog[k - 1] = v->backlog[k];
    v->nback--;
    v_name(m, vs[vs[c].peer].port, A(0), A(1));
    return VFD(c);
}

static uint32_t v_send(qrx_mos_t *m, uint32_t fd, uint32_t buf, uint32_t len)
{
    vsock_t *v = vget(m, fd), *p;
    uint32_t room, k;
    if (!v)
        return verr(m, 9);
    if (v->peer < 0 || v->peer_gone || v->shut_wr)
        return verr(m, v->peer_gone ? 32 : 57);   /* EPIPE / ENOTCONN */
    if (!qrx_mos_valid(m, buf, len))
        return verr(m, 14);
    p = &vs[v->peer];
    room = VS_BUF - p->len;
    if (!room) {
        if (v->nbio)
            return verr(m, 35);
        wait_again(m, st(m) ? st(m)->breakmask : 0x1000u);
        return 0;
    }
    if (len > room)
        len = room;
    for (k = 0; k < len; k++)
        p->buf[(p->head + p->len + k) % VS_BUF] = m->mem[buf + k];
    p->len += len;
    return len;
}

static uint32_t v_recv(qrx_mos_t *m, uint32_t fd, uint32_t buf, uint32_t len, uint32_t flags)
{
    vsock_t *v = vget(m, fd);
    uint32_t k;
    if (!v)
        return verr(m, 9);
    if (!qrx_mos_valid(m, buf, len))
        return verr(m, 14);
    if (!v->len) {
        if (v->peer < 0 && !v->peer_gone)
            return verr(m, 57);
        if (v->peer_gone || (v->peer >= 0 && vs[v->peer].shut_wr))
            return 0;                  /* the other end closed */
        if (v->nbio || (flags & 0x80u)) /* MSG_DONTWAIT */
            return verr(m, 35);
        wait_again(m, st(m) ? st(m)->breakmask : 0x1000u);
        return 0;
    }
    if (len > v->len)
        len = v->len;
    for (k = 0; k < len; k++)
        m->mem[buf + k] = v->buf[(v->head + k) % VS_BUF];
    if (!(flags & 0x2u)) {             /* not MSG_PEEK */
        v->head = (v->head + len) % VS_BUF;
        v->len -= len;
    }
    return len;
}

static uint32_t v_s_send(qrx_mos_t *m) { return v_send(m, D(0), A(0), D(1)); }
static uint32_t v_s_sendto(qrx_mos_t *m) { return v_send(m, D(0), A(0), D(1)); }
static uint32_t v_s_recv(qrx_mos_t *m) { return v_recv(m, D(0), A(0), D(1), D(2)); }
static uint32_t v_s_recvfrom(qrx_mos_t *m)
{
    uint32_t r = v_recv(m, D(0), A(0), D(1), D(2));
    vsock_t *v = vget(m, D(0));
    if (r != 0xFFFFFFFFu && A(1) && v && v->peer >= 0)
        v_name(m, vs[v->peer].port, A(1), A(2));
    return r;
}

static uint32_t v_shutdown(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    if (!v)
        return verr(m, 9);
    if (D(1) >= 1)
        v->shut_wr = 1;
    return 0;
}

static uint32_t v_close(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    int k;
    if (!v)
        return verr(m, 9);
    if (v->peer >= 0) {
        vs[v->peer].peer_gone = 1;
        vs[v->peer].peer = -1;
    }
    for (k = 0; k < v->nback; k++) {   /* connections nobody accepted */
        vsock_t *c = &vs[v->backlog[k]];
        if (c->peer >= 0) {
            vs[c->peer].peer_gone = 1;
            vs[c->peer].peer = -1;
        }
        free(c->buf);
        memset(c, 0, sizeof(*c));
    }
    free(v->buf);
    memset(v, 0, sizeof(*v));
    return 0;
}

static uint32_t v_setsockopt(qrx_mos_t *m)
{
    return vget(m, D(0)) ? 0 : verr(m, 9);
}

static uint32_t v_getsockopt(qrx_mos_t *m)
{
    if (!vget(m, D(0)))
        return verr(m, 9);
    if (A(0))
        WR32(A(0), D(2) == 0x1008u ? 1u : 0u);   /* SO_TYPE stream, SO_ERROR 0, ... */
    if (A(1))
        WR32(A(1), 4);
    return 0;
}

static uint32_t v_getsockname(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    if (!v)
        return verr(m, 9);
    v_name(m, v->port, A(0), A(1));
    return 0;
}

static uint32_t v_getpeername(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    if (!v)
        return verr(m, 9);
    if (v->peer < 0)
        return verr(m, 57);
    v_name(m, vs[v->peer].port, A(0), A(1));
    return 0;
}

static uint32_t v_ioctl(qrx_mos_t *m)
{
    vsock_t *v = vget(m, D(0));
    if (!v)
        return verr(m, 9);
    if (D(1) == 0x8004667Eu) {         /* FIONBIO */
        v->nbio = A(0) && RD32(A(0)) != 0;
        return 0;
    }
    if (D(1) == 0x4004667Fu) {         /* FIONREAD */
        if (A(0))
            WR32(A(0), v->len);
        return 0;
    }
    if (D(1) == 0x8004667Du)
        return 0;
    return verr(m, 22);
}

static int v_ready(int i, int what)
{
    vsock_t *v = &vs[i];
    if (!v->used)
        return 0;
    if (what == 0)
        return v->len || v->peer_gone || (v->listening && v->nback) ||
               (v->peer >= 0 && vs[v->peer].shut_wr);
    if (what == 1)
        return v->peer >= 0 && !v->peer_gone && vs[v->peer].len < VS_BUF;
    return 0;
}

/* WaitSelect on the in-process sockets: the same time-out and signal rules */
static uint32_t v_waitselect(qrx_mos_t *m)
{
    sock_t *s = st(m);
    uint32_t nfds = D(0), sp = D(1), sigs = sp ? RD32(sp) : 0, got, set[3], fd;
    uint32_t out[3][VS_MAX / 32 + 2];
    int n = 0, w;
    uint64_t now = qrx_mos_now_ms();
    if (!s)
        return 0;
    set[0] = A(0); set[1] = A(1); set[2] = A(2);
    memset(out, 0, sizeof(out));
    for (w = 0; w < 3; w++) {
        if (!set[w])
            continue;
        for (fd = VS_BASE; fd < nfds && fd < VS_BASE + VS_MAX; fd++)
            if ((RD32(set[w] + (fd / 32u) * 4u) & (1u << (fd % 32u))) &&
                v_ready((int)(fd - VS_BASE), w)) {
                out[w][fd / 32u] |= 1u << (fd % 32u);
                n++;
            }
    }
    got = m->sig_recvd & sigs;
    if (!n && !got) {
        if (!s->deadline[m->cur]) {
            uint64_t t = 0xFFFFFFFFFFFFFFFFull;
            if (A(3))
                t = now + (uint64_t)RD32(A(3)) * 1000u + RD32(A(3) + 4) / 1000u;
            s->deadline[m->cur] = t;
        }
        if (now < s->deadline[m->cur]) {
            wait_again(m, sigs);
            return 0;
        }
    }
    s->deadline[m->cur] = 0;
    for (w = 0; w < 3; w++) {
        uint32_t k;
        if (!set[w])
            continue;
        for (k = 0; k < (nfds + 31u) / 32u; k++)
            WR32(set[w] + k * 4u, k < VS_MAX / 32 + 2 ? out[w][k] : 0);
    }
    if (got) {
        m->sig_recvd &= ~got;
        WR32(m->process + 26, m->sig_recvd);
    }
    if (sp)
        WR32(sp, got);
    return (uint32_t)n;
}

#define VSW(name, vfn) \
    static uint32_t w_##name(qrx_mos_t *m) { return vmode(m) ? vfn(m) : s_##name(m); }
VSW(socket, v_socket)
VSW(bind, v_bind)
VSW(listen, v_listen)
VSW(accept, v_accept)
VSW(connect, v_connect)
VSW(sendto, v_s_sendto)
VSW(send, v_s_send)
VSW(recvfrom, v_s_recvfrom)
VSW(recv, v_s_recv)
VSW(shutdown, v_shutdown)
VSW(setsockopt, v_setsockopt)
VSW(getsockopt, v_getsockopt)
VSW(getsockname, v_getsockname)
VSW(getpeername, v_getpeername)
VSW(ioctlsocket, v_ioctl)
VSW(closesocket, v_close)
VSW(waitselect, v_waitselect)

static const qrx_mos_func_t bsdsocket_funcs[] = {
    { -30, "socket", w_socket, 0 },
    { -36, "bind", w_bind, 0 },
    { -42, "listen", w_listen, 0 },
    { -48, "accept", w_accept, 0 },
    { -54, "connect", w_connect, 0 },
    { -60, "sendto", w_sendto, 0 },
    { -66, "send", w_send, 0 },
    { -72, "recvfrom", w_recvfrom, 0 },
    { -78, "recv", w_recv, 0 },
    { -84, "shutdown", w_shutdown, 0 },
    { -90, "setsockopt", w_setsockopt, 0 },
    { -96, "getsockopt", w_getsockopt, 0 },
    { -102, "getsockname", w_getsockname, 0 },
    { -108, "getpeername", w_getpeername, 0 },
    { -114, "IoctlSocket", w_ioctlsocket, 0 },
    { -120, "CloseSocket", w_closesocket, 0 },
    { -126, "WaitSelect", w_waitselect, 0 },
    { -132, "SetSocketSignals", s_setsocketsignals, 0 },
    { -138, "getdtablesize", s_getdtablesize, 0 },
    { -144, "ObtainSocket", s_obtainsocket, 0 },
    { -150, "ReleaseSocket", s_releasesocket, 0 },
    { -156, "ReleaseCopyOfSocket", s_releasecopyofsocket, 0 },
    { -162, "Errno", s_errno, 0 },
    { -168, "SetErrnoPtr", s_seterrnoptr, 0 },
    { -174, "Inet_NtoA", s_inet_ntoa, 0 },
    { -180, "inet_addr", s_inet_addr, 0 },
    { -210, "gethostbyname", s_gethostbyname, 0 },
    { -234, "getservbyname", s_getservbyname, 0 },
    { -240, "getservbyport", s_getservbyport, 0 },
    { -246, "getprotobyname", s_getprotobyname, 0 },
    { -252, "getprotobynumber", s_getprotobynumber, 0 },
    { -264, "Dup2Socket", s_dup2socket, 0 },
    { -282, "gethostname", s_gethostname, 0 },
    { -288, "gethostid", s_gethostid, 0 },
    { -294, "SocketBaseTagList", s_socketbasetaglist, 0 },
    { -600, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_bsdsocket_lib = {
    "bsdsocket.library", 4, 2, 256, bsdsocket_funcs,
    sizeof(bsdsocket_funcs) / sizeof(bsdsocket_funcs[0])
};

/* the program has ended: its sockets close, as CloseLibrary(bsdsocket.library) closes an opener's
 * sockets on AmigaOS (bebboget leaves its connection to that); on QRX OS One the stack's base too */
void qrx_mos_socket_cleanup(qrx_mos_t *m)
{
    sock_t *s = st(m);
    int fd, i;
    if (!s)
        return;
#ifdef __AROS__
    if (!SocketBase)
        return;
#endif
    for (fd = 0; fd < MAX_SOCK; fd++)
        if (s->open[fd]) {
            s->open[fd] = 0;
            host_close(fd);
        }
    for (i = 0; i < REL_MAX; i++)
        if (rel[i].fd > 0) {
            host_close(rel[i].fd);
            rel[i].fd = 0;
            rel[i].id = 0;
        }
#ifdef __AROS__
    if (SocketBase)
        CloseLibrary(SocketBase);
    SocketBase = NULL;
#endif
    lib_tried = 0;
}
