/* QRXDarwin: the network. BSD sockets of the program are host sockets (the descriptors are the host's,
 * as for files), always non-blocking on the host: a call the program made blocking waits by letting
 * the other threads run, so one waiting thread never stops the whole process. Darwin's socket
 * structures differ from Linux's (sin_len, option numbers, errno values) and are translated here.
 * Name lookups (gethostbyname*) use the host resolver. CFSocket and CFRunLoop sources: callbacks
 * fire from the Carbon event loop (qd_net_pump), as they would from the main run loop on the Mac. */
#define _GNU_SOURCE
#include "qd.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define A(i) qd_arg(q, i)
#define P(i) ((void *)qd_ptr(q, A(i)))
#define RET(v) qd_ret(q, (uint32_t)(v))

/* Darwin values */
enum { D_AF_INET = 2, D_AF_INET6 = 30, D_O_NONBLOCK = 4, D_SOL_SOCKET = 0xFFFF,
       D_EAGAIN = 35, D_EINPROGRESS = 36, D_EAFNOSUPPORT = 47, D_ETIMEDOUT = 60 };

static int derr(int e)
{
    switch (e) {
    case EAGAIN: return D_EAGAIN;
    case EINPROGRESS: return D_EINPROGRESS;
    case EALREADY: return 37;
    case ENOTSOCK: return 38;
    case EDESTADDRREQ: return 39;
    case EMSGSIZE: return 40;
    case EPROTOTYPE: return 41;
    case ENOPROTOOPT: return 42;
    case EPROTONOSUPPORT: return 43;
    case EOPNOTSUPP: return 45;
    case EAFNOSUPPORT: return D_EAFNOSUPPORT;
    case EADDRINUSE: return 48;
    case EADDRNOTAVAIL: return 49;
    case ENETDOWN: return 50;
    case ENETUNREACH: return 51;
    case ENETRESET: return 52;
    case ECONNABORTED: return 53;
    case ECONNRESET: return 54;
    case ENOBUFS: return 55;
    case EISCONN: return 56;
    case ENOTCONN: return 57;
    case ESHUTDOWN: return 58;
    case ETIMEDOUT: return D_ETIMEDOUT;
    case ECONNREFUSED: return 61;
    case EHOSTDOWN: return 64;
    case EHOSTUNREACH: return 65;
    default: return e <= 34 ? e : 5;   /* EIO */
    }
}
static void fail(qd_t *q) { qd_set_errno(q, derr(errno)); }

/* per descriptor: a socket of the program, and whether it asked for non-blocking calls */
#define MAX_FD 4096
static uint8_t is_sock[MAX_FD], guest_nb[MAX_FD];
static int sock_fd(int fd) { return fd >= 0 && fd < MAX_FD && is_sock[fd]; }
int qd_net_is_socket(int fd) { return sock_fd(fd); }
void qd_net_closed(int fd) { if (fd >= 0 && fd < MAX_FD) is_sock[fd] = guest_nb[fd] = 0; }
void qd_net_set_nonblock(int fd, int nb) { if (sock_fd(fd)) guest_nb[fd] = nb != 0; }
int qd_net_nonblock(int fd) { return sock_fd(fd) && guest_nb[fd]; }

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
/* wait until fd has one of the events (the other threads run meanwhile); timeout < 0: no limit */
static int wait_fd(qd_t *q, int fd, short ev, double timeout)
{
    double end = timeout < 0 ? 0 : now_s() + timeout;
    for (;;) {
        struct pollfd p = { fd, ev, 0 };
        if (poll(&p, 1, 0) > 0) return 1;
        if (q->exited || (timeout >= 0 && now_s() >= end)) return 0;
        qd_yield(q, 0.002);
    }
}

/* sockaddr: Darwin { u8 len, u8 family, ... } <-> host */
static socklen_t addr_in(qd_t *q, uint32_t a, uint32_t len, struct sockaddr_storage *h)
{
    memset(h, 0, sizeof *h);
    if (!a || len < 2) return 0;
    const uint8_t *g = qd_ptr(q, a);
    if (g[1] == D_AF_INET) {
        struct sockaddr_in *s = (struct sockaddr_in *)h;
        s->sin_family = AF_INET;
        memcpy(&s->sin_port, g + 2, 2);
        memcpy(&s->sin_addr, g + 4, 4);
        return sizeof *s;
    }
    if (g[1] == D_AF_INET6 && len >= 28) {
        struct sockaddr_in6 *s = (struct sockaddr_in6 *)h;
        s->sin6_family = AF_INET6;
        memcpy(&s->sin6_port, g + 2, 2);
        memcpy(&s->sin6_flowinfo, g + 4, 4);
        memcpy(&s->sin6_addr, g + 8, 16);
        memcpy(&s->sin6_scope_id, g + 24, 4);
        return sizeof *s;
    }
    return 0;
}
/* host -> program's buffer a with room *lenp (a word in the program's memory, updated) */
static void addr_out(qd_t *q, const struct sockaddr_storage *h, uint32_t a, uint32_t lenp)
{
    uint8_t g[28];
    uint32_t n = 0;
    memset(g, 0, sizeof g);
    if (h->ss_family == AF_INET) {
        const struct sockaddr_in *s = (const struct sockaddr_in *)h;
        n = 16; g[0] = 16; g[1] = D_AF_INET;
        memcpy(g + 2, &s->sin_port, 2); memcpy(g + 4, &s->sin_addr, 4);
    } else if (h->ss_family == AF_INET6) {
        const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)h;
        n = 28; g[0] = 28; g[1] = D_AF_INET6;
        memcpy(g + 2, &s->sin6_port, 2); memcpy(g + 4, &s->sin6_flowinfo, 4);
        memcpy(g + 8, &s->sin6_addr, 16); memcpy(g + 24, &s->sin6_scope_id, 4);
    }
    if (!a || !lenp) return;
    uint32_t room = qd_r32(q, lenp);
    memcpy(qd_ptr(q, a), g, room < n ? room : n);
    qd_w32(q, lenp, n);
}

static int new_socket(int domain, int type, int proto)
{
    int d = domain == D_AF_INET ? AF_INET : domain == D_AF_INET6 ? AF_INET6 : -1;
    int t = type == 1 ? SOCK_STREAM : type == 2 ? SOCK_DGRAM : type == 3 ? SOCK_RAW : -1;
    if (d < 0 || t < 0) { errno = EAFNOSUPPORT; return -1; }
    int fd = socket(d, t | SOCK_NONBLOCK | SOCK_CLOEXEC, proto);
    if (fd < 0) return -1;
    if (fd >= MAX_FD) { close(fd); errno = EMFILE; return -1; }
    is_sock[fd] = 1;
    guest_nb[fd] = 0;
    return fd;
}
static void f_socket(qd_t *q)
{
    int fd = new_socket((int)A(0), (int)A(1), (int)A(2));
    if (fd < 0) fail(q);
    RET(fd);
}
/* connect: a blocking socket waits for the outcome; a non-blocking one reports EINPROGRESS */
static int do_connect(qd_t *q, int fd, const struct sockaddr_storage *h, socklen_t hl, double timeout)
{
    if (connect(fd, (const struct sockaddr *)h, hl) == 0) return 0;
    if (errno != EINPROGRESS) return -1;
    if (guest_nb[fd] && timeout < 0) return -1;
    if (!wait_fd(q, fd, POLLOUT, timeout < 0 ? -1 : timeout)) { errno = ETIMEDOUT; return -1; }
    int e = 0;
    socklen_t el = sizeof e;
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el);
    if (e) { errno = e; return -1; }
    return 0;
}
static void f_connect(qd_t *q)
{
    int fd = (int)A(0);
    struct sockaddr_storage h;
    socklen_t hl = addr_in(q, A(1), A(2), &h);
    if (!sock_fd(fd)) { qd_set_errno(q, 38); RET(-1); return; }
    if (!hl) { qd_set_errno(q, D_EAFNOSUPPORT); RET(-1); return; }
    if (do_connect(q, fd, &h, hl, -1) < 0) { fail(q); RET(-1); return; }
    RET(0);
}
static void f_bind(qd_t *q)
{
    struct sockaddr_storage h;
    socklen_t hl = addr_in(q, A(1), A(2), &h);
    int one = 1;
    setsockopt((int)A(0), SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind((int)A(0), (const struct sockaddr *)&h, hl) < 0) { fail(q); RET(-1); return; }
    RET(0);
}
static void f_listen(qd_t *q) { if (listen((int)A(0), (int)A(1)) < 0) { fail(q); RET(-1); return; } RET(0); }
static void f_accept(qd_t *q)
{
    int fd = (int)A(0);
    struct sockaddr_storage h;
    for (;;) {
        socklen_t hl = sizeof h;
        int c = accept4(fd, (struct sockaddr *)&h, &hl, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (c >= 0) {
            if (c >= MAX_FD) { close(c); qd_set_errno(q, 24); RET(-1); return; }
            is_sock[c] = 1; guest_nb[c] = 0;
            addr_out(q, &h, A(1), A(2));
            RET(c);
            return;
        }
        if (errno != EAGAIN || !sock_fd(fd) || guest_nb[fd]) { fail(q); RET(-1); return; }
        wait_fd(q, fd, POLLIN, -1);
    }
}
static int msg_flags(uint32_t f) { return (f & 1 ? MSG_OOB : 0) | (f & 2 ? MSG_PEEK : 0) | (f & 4 ? MSG_DONTROUTE : 0) | (f & 0x40 ? MSG_WAITALL : 0); }
/* the data calls: retried after a wait while a blocking socket would block */
static void xfer(qd_t *q, int send_, uint32_t buf, uint32_t len, uint32_t flags, uint32_t addr, uint32_t alen)
{
    int fd = (int)A(0);
    int nb = !sock_fd(fd) || guest_nb[fd] || (flags & 0x80);   /* MSG_DONTWAIT */
    int hf = msg_flags(flags) | MSG_DONTWAIT | (send_ ? MSG_NOSIGNAL : 0);
    for (;;) {
        ssize_t r;
        if (send_) {
            struct sockaddr_storage h;
            socklen_t hl = addr ? addr_in(q, addr, alen, &h) : 0;
            r = hl ? sendto(fd, qd_ptr(q, buf), len, hf, (const struct sockaddr *)&h, hl) : send(fd, qd_ptr(q, buf), len, hf);
        } else {
            struct sockaddr_storage h;
            socklen_t hl = sizeof h;
            memset(&h, 0, sizeof h);
            r = recvfrom(fd, qd_ptr(q, buf), len, hf, (struct sockaddr *)&h, &hl);
            if (r >= 0 && addr) addr_out(q, &h, addr, alen);
        }
        if (r >= 0) { RET(r); return; }
        if (errno != EAGAIN || nb) { fail(q); RET(-1); return; }
        wait_fd(q, fd, send_ ? POLLOUT : POLLIN, -1);
    }
}
static void f_send(qd_t *q) { xfer(q, 1, A(1), A(2), A(3), 0, 0); }
static void f_sendto(qd_t *q) { xfer(q, 1, A(1), A(2), A(3), A(4), A(5)); }
static void f_recv(qd_t *q) { xfer(q, 0, A(1), A(2), A(3), 0, 0); }
static void f_recvfrom(qd_t *q) { xfer(q, 0, A(1), A(2), A(3), A(4), A(5)); }
/* read/write on a socket (qd_libsystem.c sends them here) */
void qd_net_read(qd_t *q) { xfer(q, 0, A(1), A(2), 0, 0, 0); }
void qd_net_write(qd_t *q) { xfer(q, 1, A(1), A(2), 0, 0, 0); }
/* ioctl: FIONBIO and FIONREAD on sockets */
static void f_ioctl(qd_t *q)
{
    int fd = (int)A(0);
    uint32_t req = A(1);
    if (req == 0x8004667Eu) { qd_net_set_nonblock(fd, A(2) && qd_r32(q, A(2))); RET(0); return; }
    if (req == 0x4004667Fu) {
        int n = 0;
        if (ioctl(fd, FIONREAD, &n) < 0) { fail(q); RET(-1); return; }
        if (A(2)) qd_w32(q, A(2), (uint32_t)n);
        RET(0);
        return;
    }
    qd_set_errno(q, 25);                                                /* ENOTTY */
    RET(-1);
}
static void f_shutdown(qd_t *q) { if (shutdown((int)A(0), (int)A(1)) < 0) { fail(q); RET(-1); return; } RET(0); }

/* socket options: Darwin numbers -> host */
static int sockopt(uint32_t level, uint32_t name, int *hl, int *hn)
{
    if (level == D_SOL_SOCKET) {
        *hl = SOL_SOCKET;
        switch (name) {
        case 0x0004: *hn = SO_REUSEADDR; return 1;
        case 0x0008: *hn = SO_KEEPALIVE; return 1;
        case 0x0020: *hn = SO_BROADCAST; return 1;
        case 0x0200: *hn = SO_REUSEPORT; return 1;
        case 0x1001: *hn = SO_SNDBUF; return 1;
        case 0x1002: *hn = SO_RCVBUF; return 1;
        case 0x1007: *hn = SO_ERROR; return 1;
        case 0x1008: *hn = SO_TYPE; return 1;
        default: return 0;
        }
    }
    if (level == 6 && name == 1) { *hl = IPPROTO_TCP; *hn = TCP_NODELAY; return 1; }
    return 0;
}
static void f_setsockopt(qd_t *q)
{
    int hl, hn;
    if (!sockopt(A(1), A(2), &hl, &hn) || A(4) < 4) { RET(0); return; }    /* others are accepted */
    int v = (int)qd_r32(q, A(3));
    if (setsockopt((int)A(0), hl, hn, &v, sizeof v) < 0) { fail(q); RET(-1); return; }
    RET(0);
}
static void f_getsockopt(qd_t *q)
{
    int hl, hn, v = 0;
    socklen_t n = sizeof v;
    if (A(1) == D_SOL_SOCKET && A(2) == 0x1022) v = 1;                   /* SO_NOSIGPIPE */
    else if (sockopt(A(1), A(2), &hl, &hn)) {
        if (getsockopt((int)A(0), hl, hn, &v, &n) < 0) { fail(q); RET(-1); return; }
        if (hn == SO_ERROR && hl == SOL_SOCKET) v = v ? derr(v) : 0;
        if (hn == SO_TYPE && hl == SOL_SOCKET) v = v == SOCK_STREAM ? 1 : v == SOCK_DGRAM ? 2 : 3;
    }
    if (A(3)) qd_w32(q, A(3), (uint32_t)v);
    if (A(4)) qd_w32(q, A(4), 4);
    RET(0);
}
static void name_of(qd_t *q, int peer)
{
    struct sockaddr_storage h;
    socklen_t hl = sizeof h;
    memset(&h, 0, sizeof h);
    if ((peer ? getpeername : getsockname)((int)A(0), (struct sockaddr *)&h, &hl) < 0) { fail(q); RET(-1); return; }
    addr_out(q, &h, A(1), A(2));
    RET(0);
}
static void f_getsockname(qd_t *q) { name_of(q, 0); }
static void f_getpeername(qd_t *q) { name_of(q, 1); }

/* select(n, r, w, e, timeval): fd_set is an array of big-endian words, bit fd%32 of word fd/32 */
static void f_select(qd_t *q)
{
    int n = (int)A(0);
    if (n > 1024) n = 1024;
    uint32_t sets[3] = { A(1), A(2), A(3) };
    struct pollfd pf[256];
    int np = 0;
    for (int fd = 0; fd < n && np < 256; fd++) {
        short ev = 0;
        for (int k = 0; k < 3; k++)
            if (sets[k] && (qd_r32(q, sets[k] + 4 * (fd / 32)) >> (fd % 32) & 1))
                ev |= k == 0 ? POLLIN : k == 1 ? POLLOUT : POLLPRI;
        if (ev) { pf[np].fd = fd; pf[np].events = ev; pf[np++].revents = 0; }
    }
    double timeout = -1;
    if (A(4)) timeout = qd_r32(q, A(4)) + qd_r32(q, A(4) + 4) / 1e6;
    double end = now_s() + (timeout > 0 ? timeout : 0);
    int r;
    for (;;) {
        r = np ? poll(pf, (nfds_t)np, 0) : 0;
        if (r < 0) { fail(q); RET(-1); return; }
        if (r > 0 || timeout == 0 || q->exited || (timeout > 0 && now_s() >= end)) break;
        qd_yield(q, 0.002);
    }
    int bytes = (n + 31) / 32 * 4;
    for (int k = 0; k < 3; k++) if (sets[k] && bytes) memset(qd_ptr(q, sets[k]), 0, bytes);
    int count = 0;
    for (int i = 0; i < np; i++) {
        short re = pf[i].revents;
        if (!re) continue;
        int fd = pf[i].fd;
        short got[3] = { (short)(re & (POLLIN | POLLHUP | POLLERR)), (short)(re & (POLLOUT | POLLERR | POLLHUP)), (short)(re & POLLPRI) };
        for (int k = 0; k < 3; k++)
            if (sets[k] && (pf[i].events & (k == 0 ? POLLIN : k == 1 ? POLLOUT : POLLPRI)) && got[k]) {
                uint32_t w = sets[k] + 4 * (fd / 32);
                qd_w32(q, w, qd_r32(q, w) | 1u << (fd % 32));
                count++;
            }
    }
    RET(count);
}
/* poll(fds, n, ms): struct pollfd { int fd; short events, revents } with the same bits */
static void f_poll(qd_t *q)
{
    uint32_t a = A(0), n = A(1);
    int ms = (int)A(2);
    if (n > 256) n = 256;
    struct pollfd pf[256];
    for (uint32_t i = 0; i < n; i++) {
        pf[i].fd = (int)qd_r32(q, a + 8 * i);
        pf[i].events = (short)qd_r16(q, a + 8 * i + 4);
        pf[i].revents = 0;
    }
    double end = now_s() + (ms > 0 ? ms / 1000.0 : 0);
    int r;
    for (;;) {
        r = poll(pf, n, 0);
        if (r != 0 || ms == 0 || q->exited || (ms > 0 && now_s() >= end)) break;
        qd_yield(q, 0.002);
    }
    if (r < 0) { fail(q); RET(-1); return; }
    for (uint32_t i = 0; i < n; i++) qd_w16(q, a + 8 * i + 6, (uint16_t)pf[i].revents);
    RET(r);
}

/* ---- names ---- */
/* struct hostent { char *h_name; char **h_aliases; int h_addrtype; int h_length; char **h_addr_list; } */
static uint32_t hostent_buf;
static void hostent(qd_t *q, const char *name)
{
    struct in_addr addrs[8];
    int n = 0;
    char hn[256];
    if (!name) { RET(0); return; }
    gethostname(hn, sizeof hn);
    if (!strcmp(name, "qrx") || !strcmp(name, "localhost") || !strcmp(name, hn)) {
        addrs[n++].s_addr = htonl(INADDR_LOOPBACK);
    } else if (inet_aton(name, &addrs[0])) {
        n = 1;
    } else {
        struct addrinfo hints, *res = NULL, *r;
        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(name, NULL, &hints, &res) != 0) { RET(0); return; }
        for (r = res; r && n < 8; r = r->ai_next)
            addrs[n++] = ((struct sockaddr_in *)r->ai_addr)->sin_addr;
        freeaddrinfo(res);
        if (!n) { RET(0); return; }
    }
    if (!hostent_buf) hostent_buf = qd_data_alloc(q, 20 + 256 + 4 + 9 * 4 + 8 * 4, 8);
    uint32_t h = hostent_buf, nm = h + 20, al = nm + 256, lst = al + 4, ad = lst + 36;
    snprintf((char *)qd_ptr(q, nm), 256, "%s", name);
    qd_w32(q, al, 0);
    for (int i = 0; i < n; i++) {
        memcpy(qd_ptr(q, ad + 4 * i), &addrs[i], 4);                  /* network order = big-endian */
        qd_w32(q, lst + 4 * i, ad + 4 * i);
    }
    qd_w32(q, lst + 4 * n, 0);
    qd_w32(q, h, nm); qd_w32(q, h + 4, al); qd_w32(q, h + 8, D_AF_INET); qd_w32(q, h + 12, 4); qd_w32(q, h + 16, lst);
    RET(h);
}
static void f_gethostbyname(qd_t *q) { hostent(q, qd_str(q, A(0))); }
static void f_gethostbyname2(qd_t *q) { if (A(1) != D_AF_INET) { RET(0); return; } hostent(q, qd_str(q, A(0))); }
static void f_gethostbyaddr(qd_t *q) { RET(0); }
/* inet_ntoa(struct in_addr): the structure arrives in r3 */
static void f_inet_ntoa(qd_t *q)
{
    static uint32_t buf;
    if (!buf) buf = qd_data_alloc(q, 16, 4);
    uint32_t a = A(0);
    snprintf((char *)qd_ptr(q, buf), 16, "%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255);
    RET(buf);
}
static void f_inet_aton(qd_t *q)
{
    struct in_addr a;
    if (!A(0) || !inet_aton(qd_str(q, A(0)), &a)) { RET(0); return; }
    if (A(1)) memcpy(P(1), &a, 4);
    RET(1);
}
static void f_inet_pton(qd_t *q)
{
    int af = A(0) == D_AF_INET ? AF_INET : A(0) == D_AF_INET6 ? AF_INET6 : -1;
    if (af < 0) { qd_set_errno(q, D_EAFNOSUPPORT); RET(-1); return; }
    RET(inet_pton(af, qd_str(q, A(1)), P(2)));
}
static void f_inet_ntop(qd_t *q)
{
    int af = A(0) == D_AF_INET ? AF_INET : A(0) == D_AF_INET6 ? AF_INET6 : -1;
    char b[64];
    if (af < 0 || !inet_ntop(af, P(1), b, sizeof b)) { qd_set_errno(q, D_EAFNOSUPPORT); RET(0); return; }
    if (strlen(b) + 1 > A(3)) { qd_set_errno(q, 28); RET(0); return; }
    strcpy((char *)P(2), b);
    RET(A(2));
}

/* ---- CFRunLoop sources and CFSocket ---- */
#define RUN_LOOP 0x51524C50u           /* the one run loop (qd_cf.c's CFRunLoopGetCurrent) */
#define MAX_SRC 256
typedef struct {
    uint32_t h;                        /* the program's handle */
    int used, added, signaled, valid;
    uint32_t rl;                       /* the run loop it was added to */
    uint32_t perform, info;            /* version 0: perform(info) */
    int sock;                          /* a CFSocket's source: index + 1 */
} src_t;
static src_t srcs[MAX_SRC];
#define MAX_CFS 256
typedef struct {
    uint32_t h;
    int used, valid, fd, connecting;
    uint32_t types, client, flags, callout, info, src;   /* enabled callbacks; those it was made with */
} cfs_t;
static cfs_t socks[MAX_CFS];

static src_t *find_src(uint32_t h) { for (int i = 0; i < MAX_SRC; i++) if (srcs[i].used && srcs[i].h == h) return &srcs[i]; return NULL; }
static cfs_t *find_cfs(uint32_t h) { for (int i = 0; i < MAX_CFS; i++) if (socks[i].used && socks[i].h == h) return &socks[i]; return NULL; }
static src_t *new_src(qd_t *q)
{
    for (int i = 0; i < MAX_SRC; i++)
        if (!srcs[i].used) {
            memset(&srcs[i], 0, sizeof srcs[i]);
            srcs[i].used = srcs[i].valid = 1;
            srcs[i].h = qd_data_alloc(q, 16, 8);
            return &srcs[i];
        }
    return NULL;
}
/* CFRunLoopSourceCreate(alloc, order, CFRunLoopSourceContext *) - version 0: perform at +36 */
static void f_CFRunLoopSourceCreate(qd_t *q)
{
    src_t *s = new_src(q);
    if (!s) { RET(0); return; }
    if (A(2) && qd_r32(q, A(2)) == 0) { s->info = qd_r32(q, A(2) + 4); s->perform = qd_r32(q, A(2) + 36); }
    RET(s->h);
}
static void f_CFRunLoopSourceSignal(qd_t *q) { src_t *s = find_src(A(0)); if (s) s->signaled = 1; }
static void f_CFRunLoopSourceInvalidate(qd_t *q) { src_t *s = find_src(A(0)); if (s) { s->valid = 0; s->added = 0; } }
static void f_CFRunLoopSourceIsValid(qd_t *q) { src_t *s = find_src(A(0)); RET(s && s->valid); }
/* scheduling a socket's source enables the callbacks it was made with, as CF does (read callbacks
 * still wait for a pending connect) */
static void f_CFRunLoopAddSource(qd_t *q)
{
    src_t *s = find_src(A(1));
    if (!s || !s->valid) return;
    if (!s->added && s->sock) socks[s->sock - 1].types |= socks[s->sock - 1].client;
    s->added = 1;
    s->rl = A(0) ? A(0) : RUN_LOOP;
}
static void f_CFRunLoopRemoveSource(qd_t *q) { src_t *s = find_src(A(1)); if (s) s->added = 0; }
static void f_CFRunLoopContainsSource(qd_t *q) { src_t *s = find_src(A(1)); RET(s && s->added); }
static void f_CFRunLoopWakeUp(qd_t *q) { (void)q; }
static void f_GetCFRunLoopFromEventLoop(qd_t *q) { RET(RUN_LOOP); }

static cfs_t *new_cfs(qd_t *q, int fd, uint32_t types, uint32_t callout, uint32_t ctx)
{
    for (int i = 0; i < MAX_CFS; i++)
        if (!socks[i].used) {
            cfs_t *s = &socks[i];
            memset(s, 0, sizeof *s);
            s->used = s->valid = 1;
            s->h = qd_data_alloc(q, 16, 8);
            s->fd = fd;
            s->types = s->client = types;
            s->flags = 0x83;            /* re-enable read/accept/data callbacks; close on invalidate */
            s->callout = callout;
            s->info = ctx ? qd_r32(q, ctx + 4) : 0;
            if (fd >= 0 && fd < MAX_FD && !is_sock[fd]) { is_sock[fd] = 1; guest_nb[fd] = 1; }
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
            return s;
        }
    return NULL;
}
/* CFSocketCreate(alloc, family, type, protocol, callBackTypes, callout, context) */
static void f_CFSocketCreate(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_NET")) fprintf(stderr, "qrx-darwin: CFSocketCreate family %u type %u types %x callout %x\n", A(1), A(2), A(4), A(5));
    int fd = new_socket(A(1) ? (int)A(1) : D_AF_INET, A(2) ? (int)A(2) : 1, (int)A(3));
    if (fd < 0) { RET(0); return; }
    cfs_t *s = new_cfs(q, fd, A(4), A(5), A(6));
    RET(s ? s->h : 0);
}
/* CFSocketCreateWithNative(alloc, fd, callBackTypes, callout, context) */
static void f_CFSocketCreateWithNative(qd_t *q)
{
    for (int i = 0; i < MAX_CFS; i++)
        if (socks[i].used && socks[i].valid && socks[i].fd == (int)A(1)) { RET(socks[i].h); return; }
    cfs_t *s = new_cfs(q, (int)A(1), A(2), A(3), A(4));
    RET(s ? s->h : 0);
}
static void f_CFSocketGetNative(qd_t *q) { cfs_t *s = find_cfs(A(0)); RET(s ? (uint32_t)s->fd : (uint32_t)-1); }
static void f_CFSocketIsValid(qd_t *q) { cfs_t *s = find_cfs(A(0)); RET(s && s->valid); }
static void f_CFSocketGetSocketFlags(qd_t *q) { cfs_t *s = find_cfs(A(0)); RET(s ? s->flags : 0); }
static void f_CFSocketSetSocketFlags(qd_t *q) { cfs_t *s = find_cfs(A(0)); if (s) s->flags = A(1); }
static void f_CFSocketEnableCallBacks(qd_t *q) { cfs_t *s = find_cfs(A(0)); if (s) s->types |= A(1); }
static void f_CFSocketDisableCallBacks(qd_t *q) { cfs_t *s = find_cfs(A(0)); if (s) s->types &= ~A(1); }
static void f_CFSocketInvalidate(qd_t *q)
{
    cfs_t *s = find_cfs(A(0));
    if (!s || !s->valid) return;
    s->valid = 0;
    if (s->src) { src_t *r = find_src(s->src); if (r) { r->valid = 0; r->added = 0; } }
    if (s->flags & 0x80) { close(s->fd); qd_net_closed(s->fd); }
}
static void f_CFSocketCreateRunLoopSource(qd_t *q)
{
    cfs_t *s = find_cfs(A(1));
    if (!s) { RET(0); return; }
    if (s->src) { RET(s->src); return; }
    src_t *r = new_src(q);
    if (!r) { RET(0); return; }
    r->sock = (int)(s - socks) + 1;
    s->src = r->h;
    RET(r->h);
}
/* CFSocketConnectToAddress(s, CFDataRef address, CFTimeInterval timeout): timeout < 0 does not
 * wait; the connect callback reports the outcome */
static void f_CFSocketConnectToAddress(qd_t *q)
{
    cfs_t *s = find_cfs(A(0));
    double timeout = qd_farg(q, 0);
    uint32_t d = A(1);
    if (!s || !s->valid || !d) { RET((uint32_t)-1); return; }
    uint32_t len = qd_r32(q, d + 8), bytes = qd_r32(q, d + 12);      /* qd_cf.c's CFData */
    struct sockaddr_storage h;
    socklen_t hl = addr_in(q, bytes, len, &h);
    if (!hl) { RET((uint32_t)-1); return; }
    if (connect(s->fd, (const struct sockaddr *)&h, hl) == 0) { if (s->types & 4) s->connecting = 1; RET(0); return; }
    if (errno != EINPROGRESS) { RET((uint32_t)-1); return; }
    if (timeout < 0) { s->connecting = 1; RET(0); return; }
    if (!wait_fd(q, s->fd, POLLOUT, timeout)) { RET((uint32_t)-2); return; }   /* kCFSocketTimeout */
    int e = 0;
    socklen_t el = sizeof e;
    getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &e, &el);
    RET(e ? (uint32_t)-1 : 0);
}
static void f_SCDynamicStoreCopyProxies(qd_t *q) { RET(0); }

/* the callbacks: called from the event loop (qd_toolbox.c's timers) */
uint32_t qd_cf_data(qd_t *q, const void *bytes, uint32_t n);
void qd_net_pump(qd_t *q)
{
    static uint8_t busy_tab[256];
    static uint32_t errword;
    uint8_t *busy = &busy_tab[((qd_thread_self(q) - 0x8F3FF000u) >> 4) & 0xFF];
    uint32_t rl = qd_cf_current_runloop(q);
    if (*busy) return;
    *busy = 1;
    for (int i = 0; i < MAX_SRC; i++) {
        src_t *r = &srcs[i];
        if (!r->used || !r->valid || !r->added || r->rl != rl) continue;
        if (r->sock) {
            cfs_t *s = &socks[r->sock - 1];
            if (!s->used || !s->valid) continue;
            short ev = 0;
            if (s->connecting) ev |= POLLOUT;
            if (s->types & 3) ev |= POLLIN;                    /* read, accept, data */
            if ((s->types & 8) && !s->connecting) ev |= POLLOUT;
            if (!ev) continue;
            struct pollfd p = { s->fd, ev, 0 };
            if (poll(&p, 1, 0) <= 0) continue;
            uint32_t args[5] = { s->h, 0, 0, 0, s->info };
            if (getenv("QRX_DARWIN_TRACE_NET")) fprintf(stderr, "qrx-darwin: CFSocket %x fd %d ready %x types %x%s\n", s->h, s->fd, p.revents, s->types, s->connecting ? " connecting" : "");
            if (s->connecting && (p.revents & (POLLOUT | POLLERR | POLLHUP))) {
                s->connecting = 0;
                int e = 0;
                socklen_t el = sizeof e;
                getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &e, &el);
                if (s->types & 4) {
                    s->types &= ~4u;
                    if (!errword) errword = qd_data_alloc(q, 4, 4);
                    qd_w32(q, errword, e ? (uint32_t)derr(e) : 0);
                    args[1] = 4; args[3] = e ? errword : 0;
                    qd_call(q, s->callout, 5, args);
                }
                continue;
            }
            if (!s->valid) continue;
            uint32_t t = s->types;
            if ((t & 3) && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
                uint32_t type = (t & 3) == 3 ? 3 : (t & 3) == 2 ? 2 : 1;
                if (!(s->flags & type)) s->types &= ~type;     /* not re-enabled automatically */
                args[1] = type;
                if (type == 3) {                               /* data: read for the program */
                    static uint8_t buf[65536];
                    ssize_t n = recv(s->fd, buf, sizeof buf, MSG_DONTWAIT);
                    args[3] = qd_cf_data(q, buf, n > 0 ? (uint32_t)n : 0);
                } else if (type == 2) {                        /* accept: the new native socket */
                    static uint32_t nat;
                    int c = accept4(s->fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (c < 0) continue;
                    if (c < MAX_FD) { is_sock[c] = 1; guest_nb[c] = 0; }
                    if (!nat) nat = qd_data_alloc(q, 4, 4);
                    qd_w32(q, nat, (uint32_t)c);
                    args[3] = nat;
                }
                qd_call(q, s->callout, 5, args);
            }
            if (s->valid && (s->types & 8) && !s->connecting && (p.revents & (POLLOUT | POLLERR | POLLHUP))) {
                if (!(s->flags & 8)) s->types &= ~8u;
                args[1] = 8;
                qd_call(q, s->callout, 5, args);
            }
        } else if (r->signaled && r->perform) {
            r->signaled = 0;
            uint32_t a[1] = { r->info };
            qd_call(q, r->perform, 1, a);
        }
    }
    *busy = 0;
}

/* ---- Bonjour (dns_sd): there is no mDNSResponder, but the calls succeed as on a network where
 * nothing is advertised: each DNSServiceRef is a word whose socket (one end of a socketpair that
 * stays quiet) never has a reply to process ---- */
static int dnssd_fd = -1;
static void dnssd_ok(qd_t *q)                  /* (DNSServiceRef *out, ...) */
{
    if (A(0)) qd_w32(q, A(0), qd_data_alloc(q, 16, 4));
    RET(0);
}
static void f_DNSServiceRefSockFD(qd_t *q)
{
    if (dnssd_fd < 0) {
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) { RET((uint32_t)-1); return; }
        dnssd_fd = sv[0];                     /* sv[1] stays open and silent */
        if (dnssd_fd < MAX_FD) { is_sock[dnssd_fd] = 1; guest_nb[dnssd_fd] = 0; }
    }
    RET((uint32_t)dnssd_fd);
}
static void f_DNSServiceProcessResult(qd_t *q) { RET(0); }
static void f_DNSServiceRefDeallocate(qd_t *q) { (void)q; }
/* SystemConfiguration reachability: no target object; callers treat the host as unreachable */
static void f_SCNetworkReachabilityCreateWithName(qd_t *q) { RET(0); }
static void f_SCNetworkReachabilityGetFlags(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(0); }

static void loopback6(qd_t *q, uint32_t a) { q->mem[a + 15] = 1; }
#define X(n) { "_" #n, f_##n, 0, NULL }
const qd_export_t qd_net[] = {
    X(socket), X(connect), X(bind), X(listen), X(accept), X(send), X(sendto), X(recv), X(recvfrom), X(shutdown), X(ioctl),
    X(setsockopt), X(getsockopt), X(getsockname), X(getpeername), X(select), X(poll),
    X(gethostbyname), X(gethostbyname2), X(gethostbyaddr), X(inet_ntoa), X(inet_aton), X(inet_pton), X(inet_ntop),
    { "_in6addr_any", NULL, 16, NULL }, { "_in6addr_loopback", NULL, 16, loopback6 },
    X(CFRunLoopSourceCreate), X(CFRunLoopSourceSignal), X(CFRunLoopSourceInvalidate), X(CFRunLoopSourceIsValid),
    X(CFRunLoopAddSource), X(CFRunLoopRemoveSource), X(CFRunLoopContainsSource), X(CFRunLoopWakeUp),
    X(GetCFRunLoopFromEventLoop),
    { "_DNSServiceCreateConnection", dnssd_ok }, { "_DNSServiceBrowse", dnssd_ok }, { "_DNSServiceRegister", dnssd_ok },
    { "_DNSServiceResolve", dnssd_ok }, { "_DNSServiceQueryRecord", dnssd_ok }, { "_DNSServiceGetAddrInfo", dnssd_ok },
    X(DNSServiceRefSockFD), X(DNSServiceProcessResult), X(DNSServiceRefDeallocate),
    X(SCNetworkReachabilityCreateWithName), X(SCNetworkReachabilityGetFlags),
    X(CFSocketCreate), X(CFSocketCreateWithNative), X(CFSocketGetNative), X(CFSocketIsValid), X(CFSocketGetSocketFlags),
    X(CFSocketSetSocketFlags), X(CFSocketEnableCallBacks), X(CFSocketDisableCallBacks), X(CFSocketInvalidate),
    X(CFSocketCreateRunLoopSource), X(CFSocketConnectToAddress), X(SCDynamicStoreCopyProxies),
    { NULL, NULL, 0, NULL }
};
