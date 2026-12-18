/*
 * QRXAROS86 phase 4: bsdsocket.library on the host's sockets.
 *
 * AROS programs use the AmiTCP API: BSD 4.4 socket addresses (sa_len, sa_family), BSD option and
 * errno numbers, fd sets of 32-bit little-endian words, WaitSelect(), which also returns on exec
 * signals. Guest socket numbers are the host's. On Linux the host's socket calls do the work; in
 * QRX OS One 64 the native bsdsocket.library does, through the same calls.
 *
 * Host sockets are always non-blocking, so the GUI keeps running: a call that would block a socket
 * the program left blocking sleeps a few milliseconds, lets the windows run (qa_gui_poll) and tries
 * again.
 */
#include "qrx_aros86.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/socket.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <proto/dos.h>
#undef A
struct Library *SocketBase;
#define usleep(us) Delay(1)          /* a 20 ms tick: the waits here are naps between polls */
#define host_close CloseSocket
#define host_errno() Errno()
#else
#include <unistd.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#define host_close close
#define host_errno() errno
#endif

#define A(i) qa_arg(q, (i))
#define L (q->L)
#define MAXS 1024
#define FAIL (q->is64 ? (uint64_t)-1 : 0xFFFFFFFFu)

static struct {
    uint8_t open[MAXS], nbio[MAXS];
    uint64_t errno_ptr;
    uint32_t errno_size;
    int32_t last;
    uint32_t breakmask;
    uint64_t hostent, ntoa;
    int ready;
} N;

static int32_t bsd_errno(int e)
{
#ifdef __AROS__
    return e;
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
    default: return e;
    }
#endif
}
/* i386 programs (ABI v0) number errno as Linux does (posixc's errno.h there: EINPROGRESS 115,
 * EAGAIN 11), and their bsdsocket calls report that numbering; ABI v1 uses the BSD one */
static int32_t abi0_errno(int32_t e)
{
    static const uint8_t bsd35[] = {   /* BSD 35..66 */
        11, 115, 114, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108,
        109, 110, 111, 40, 36, 112, 113, 39 };
    if (e == 11) return 35;                                  /* EDEADLK */
    if (e >= 35 && e <= 66) return bsd35[e - 35];
    return e;
}
static void set_errno(qa_ctx *q, int32_t e)
{
    if (!q->is64) e = abi0_errno(e);
    N.last = e;
    if (N.errno_ptr) {
        if (N.errno_size == 1) qa_wr8(q, N.errno_ptr, (uint8_t)e);
        else if (N.errno_size == 2) qa_wr16(q, N.errno_ptr, (uint16_t)e);
        else qa_wr32(q, N.errno_ptr, (uint32_t)e);
    }
}
static uint64_t fail(qa_ctx *q) { set_errno(q, bsd_errno(host_errno())); return FAIL; }
static int valid(int fd) { return fd >= 0 && fd < MAXS && N.open[fd]; }
static int would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINPROGRESS || e == EALREADY; }

static int stack_ready(qa_ctx *q)
{
#ifdef __AROS__
    if (!SocketBase) SocketBase = OpenLibrary((CONST_STRPTR)"bsdsocket.library", 4);
    if (!SocketBase) { qa_log(q, "bsdsocket.library: QRX OS One 64 has no TCP/IP stack running"); return 0; }
#else
    (void)q;
#endif
    return 1;
}
static void set_nonblock(int fd)
{
#ifdef __AROS__
    LONG one = 1;
    IoctlSocket(fd, FIONBIO, (char *)&one);
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
#endif
}
/* a blocked call: sleep a little, let the windows run */
static void nap(qa_ctx *q) { usleep(10000); qa_gui_poll(q); }

/* struct sockaddr: guest BSD (len, family, data) <-> host */
static int sa_in(qa_ctx *q, uint64_t a, uint32_t len, struct sockaddr_storage *ss, socklen_t *sl)
{
    uint8_t b[128];
    int fam;
    if (!a || len < 2) return 0;
    if (len > sizeof(b)) len = sizeof(b);
    qa_read(q, a, b, len);
    fam = b[1];
    memset(ss, 0, sizeof(*ss));
    if (fam == 2 && len >= 8) {
        struct sockaddr_in *s = (struct sockaddr_in *)ss;
        s->sin_family = AF_INET;
        memcpy(&s->sin_port, b + 2, 2);
        memcpy(&s->sin_addr, b + 4, 4);
        *sl = sizeof(*s);
        return 1;
    }
    if (fam == 28 && len >= 24) {                          /* AF_INET6 (BSD 28) */
        struct sockaddr_in6 *s = (struct sockaddr_in6 *)ss;
        s->sin6_family = AF_INET6;
        memcpy(&s->sin6_port, b + 2, 2);
        memcpy(&s->sin6_flowinfo, b + 4, 4);
        memcpy(&s->sin6_addr, b + 8, 16);
        *sl = sizeof(*s);
        return 1;
    }
    return 0;
}
static void sa_out(qa_ctx *q, const struct sockaddr_storage *ss, uint64_t a, uint64_t lenp)
{
    uint8_t b[28];
    uint32_t n = 0, max = lenp ? qa_rd32(q, lenp) : 0;
    memset(b, 0, sizeof(b));
    if (ss->ss_family == AF_INET) {
        const struct sockaddr_in *s = (const struct sockaddr_in *)ss;
        b[0] = 16; b[1] = 2; memcpy(b + 2, &s->sin_port, 2); memcpy(b + 4, &s->sin_addr, 4); n = 16;
    } else if (ss->ss_family == AF_INET6) {
        const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)ss;
        b[0] = 28; b[1] = 28; memcpy(b + 2, &s->sin6_port, 2); memcpy(b + 8, &s->sin6_addr, 16); n = 28;
    }
    if (a && max) qa_write(q, a, b, n < max ? n : max);
    if (lenp) qa_wr32(q, lenp, n);
}

static uint64_t n_socket(qa_ctx *q)
{
    int dom = (int)A(0), type = (int)A(1), fd;
    if (!stack_ready(q)) return set_errno(q, 50), FAIL;
    fd = socket(dom == 28 ? AF_INET6 : dom, type, (int)A(2));
    if (fd < 0) return fail(q);
    if (fd >= MAXS) { host_close(fd); return set_errno(q, 24), FAIL; }
    set_nonblock(fd);
    N.open[fd] = 1; N.nbio[fd] = 0;
    return (uint64_t)fd;
}
static uint64_t n_closesocket(qa_ctx *q)
{
    int fd = (int)A(0);
    if (!valid(fd)) return set_errno(q, 9), FAIL;
    N.open[fd] = 0;
    return host_close(fd) < 0 ? fail(q) : 0;
}
static uint64_t n_bind(qa_ctx *q)
{
    struct sockaddr_storage ss;
    socklen_t sl;
    if (!valid((int)A(0))) return set_errno(q, 9), FAIL;
    if (!sa_in(q, A(1), (uint32_t)A(2), &ss, &sl)) return set_errno(q, 47), FAIL;
    return bind((int)A(0), (struct sockaddr *)&ss, sl) < 0 ? fail(q) : 0;
}
static uint64_t n_listen(qa_ctx *q) { return listen((int)A(0), (int)A(1)) < 0 ? fail(q) : 0; }
static uint64_t n_accept(qa_ctx *q)
{
    int fd = (int)A(0), r;
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (!valid(fd)) return set_errno(q, 9), FAIL;
    for (;;) {
        r = accept(fd, (struct sockaddr *)&ss, &sl);
        if (r >= 0) break;
        if (!would_block(host_errno()) || N.nbio[fd] || q->exited) return fail(q);
        nap(q);
    }
    if (r >= MAXS) { host_close(r); return set_errno(q, 24), FAIL; }
    set_nonblock(r);
    N.open[r] = 1; N.nbio[r] = 0;
    sa_out(q, &ss, A(1), A(2));
    return (uint64_t)r;
}
static int wait_fd(int fd, int wr, int ms)
{
    fd_set s;
    struct timeval tv;
    FD_ZERO(&s);
    FD_SET(fd, &s);
    tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
#ifdef __AROS__
    return WaitSelect(fd + 1, wr ? NULL : &s, wr ? &s : NULL, NULL, &tv, NULL);
#else
    return select(fd + 1, wr ? NULL : &s, wr ? &s : NULL, NULL, &tv);
#endif
}
static uint64_t n_connect(qa_ctx *q)
{
    int fd = (int)A(0);
    struct sockaddr_storage ss;
    socklen_t sl;
    if (!valid(fd)) return set_errno(q, 9), FAIL;
    if (!sa_in(q, A(1), (uint32_t)A(2), &ss, &sl)) return set_errno(q, 47), FAIL;
    if (connect(fd, (struct sockaddr *)&ss, sl) == 0) return 0;
    if (!would_block(host_errno()) || N.nbio[fd]) return fail(q);
    for (;;) {                                         /* a blocking connect: wait for it */
        int err = 0;
        socklen_t el = sizeof(err);
        if (q->exited) return set_errno(q, 4), FAIL;
        if (wait_fd(fd, 1, 10) > 0) {
            getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&err, &el);
            if (err) return set_errno(q, bsd_errno(err)), FAIL;
            return 0;
        }
        qa_gui_poll(q);
    }
}
static int64_t xfer(qa_ctx *q, int fd, uint64_t buf, uint64_t len, int flags, int out, uint64_t to, uint32_t tolen, uint64_t from, uint64_t fromlen)
{
    uint8_t *b;
    int64_t r;
    if (!valid(fd)) { set_errno(q, 9); return -1; }
    if (len > (1u << 24)) len = 1u << 24;
    b = (uint8_t *)malloc(len ? len : 1);
    if (!b) { set_errno(q, 55); return -1; }
    if (out) qa_read(q, buf, b, len);
    for (;;) {
        if (out) {
            struct sockaddr_storage ss;
            socklen_t sl = 0;
            int has = to && sa_in(q, to, tolen, &ss, &sl);
#ifdef MSG_NOSIGNAL
            flags |= MSG_NOSIGNAL;
#endif
            r = has ? sendto(fd, (const char *)b, len, flags, (struct sockaddr *)&ss, sl) : send(fd, (const char *)b, len, flags);
        } else {
            struct sockaddr_storage ss;
            socklen_t sl = sizeof(ss);
            r = from ? recvfrom(fd, (char *)b, len, flags, (struct sockaddr *)&ss, &sl) : recv(fd, (char *)b, len, flags);
            if (r >= 0 && from) sa_out(q, &ss, from, fromlen);
        }
        if (r >= 0) break;
        if (!would_block(host_errno()) || N.nbio[fd] || q->exited) { free(b); fail(q); return -1; }
        wait_fd(fd, out, 10);
        qa_gui_poll(q);
    }
    if (!out && r > 0) qa_write(q, buf, b, (uint64_t)r);
    free(b);
    return r;
}
static uint64_t ret64(qa_ctx *q, int64_t r) { return r < 0 ? FAIL : (uint64_t)r; }
static uint64_t n_send(qa_ctx *q) { return ret64(q, xfer(q, (int)A(0), A(1), A(2) & 0xFFFFFFFFu, (int)A(3), 1, 0, 0, 0, 0)); }
static uint64_t n_recv(qa_ctx *q) { return ret64(q, xfer(q, (int)A(0), A(1), A(2) & 0xFFFFFFFFu, (int)A(3), 0, 0, 0, 0, 0)); }
static uint64_t n_sendto(qa_ctx *q) { return ret64(q, xfer(q, (int)A(0), A(1), A(2) & 0xFFFFFFFFu, (int)A(3), 1, A(4), (uint32_t)A(5), 0, 0)); }
static uint64_t n_recvfrom(qa_ctx *q) { return ret64(q, xfer(q, (int)A(0), A(1), A(2) & 0xFFFFFFFFu, (int)A(3), 0, 0, 0, A(4), A(5))); }
static uint64_t n_shutdown(qa_ctx *q) { return shutdown((int)A(0), (int)A(1)) < 0 ? fail(q) : 0; }

/* BSD option numbers -> the host's */
static int opt_host(uint32_t level, uint32_t name, int *hl, int *hn)
{
#ifdef __AROS__
    *hl = (int)level; *hn = (int)name;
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
        case 0x1001: *hn = SO_SNDBUF; return 1;
        case 0x1002: *hn = SO_RCVBUF; return 1;
        case 0x1007: *hn = SO_ERROR; return 1;
        case 0x1008: *hn = SO_TYPE; return 1;
        default: return 0;
        }
    }
    *hl = (int)level; *hn = (int)name;
    return 1;
#endif
}
static uint64_t n_setsockopt(qa_ctx *q)
{
    int hl, hn, v;
    if (!valid((int)A(0))) return set_errno(q, 9), FAIL;
    if (!opt_host((uint32_t)A(1), (uint32_t)A(2), &hl, &hn)) return 0;        /* unknown here: accepted */
    if ((uint32_t)A(4) >= 4 && A(3)) {
        v = (int)qa_rd32(q, A(3));
        if (hl == SOL_SOCKET && hn == SO_LINGER) {
            struct linger lg;
            lg.l_onoff = v; lg.l_linger = (int)qa_rd32(q, A(3) + 4);
            return setsockopt((int)A(0), hl, hn, (const void *)&lg, sizeof(lg)) < 0 ? fail(q) : 0;
        }
        return setsockopt((int)A(0), hl, hn, (const void *)&v, sizeof(v)) < 0 ? fail(q) : 0;
    }
    return 0;
}
static uint64_t n_getsockopt(qa_ctx *q)
{
    int hl, hn, v = 0;
    socklen_t vl = sizeof(v);
    if (!valid((int)A(0))) return set_errno(q, 9), FAIL;
    if (!opt_host((uint32_t)A(1), (uint32_t)A(2), &hl, &hn)) return set_errno(q, 42), FAIL;
    if (getsockopt((int)A(0), hl, hn, (void *)&v, &vl) < 0) return fail(q);
    if (hl == SOL_SOCKET && hn == SO_ERROR && v) v = bsd_errno(v);
    if (A(3)) qa_wr32(q, A(3), (uint32_t)v);
    if (A(4)) qa_wr32(q, A(4), 4);
    return 0;
}
static uint64_t n_getname(qa_ctx *q, int peer)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (!valid((int)A(0))) return set_errno(q, 9), FAIL;
    if ((peer ? getpeername((int)A(0), (struct sockaddr *)&ss, &sl) : getsockname((int)A(0), (struct sockaddr *)&ss, &sl)) < 0) return fail(q);
    sa_out(q, &ss, A(1), A(2));
    return 0;
}
static uint64_t n_getsockname(qa_ctx *q) { return n_getname(q, 0); }
static uint64_t n_getpeername(qa_ctx *q) { return n_getname(q, 1); }
/* IoctlSocket(s, request, argp): FIONBIO _IOW('f', 126, long), FIONREAD _IOR('f', 127, long): the size
 * field is 4 or 8 (long on x86_64 and AArch64), so only direction, group and number are compared */
static uint64_t n_ioctlsocket(qa_ctx *q)
{
    int fd = (int)A(0);
    uint32_t req = (uint32_t)A(1);
    if (!valid(fd)) return set_errno(q, 9), FAIL;
    if ((req & 0xE000FFFFu) == 0x8000667Eu) { N.nbio[fd] = A(2) ? qa_rd32(q, A(2)) != 0 : 0; return 0; }
    if ((req & 0xE000FFFFu) == 0x4000667Fu) {
        int n = 0;
#ifdef __AROS__
        LONG ln = 0;
        IoctlSocket(fd, FIONREAD, (char *)&ln);
        n = (int)ln;
#else
        ioctl(fd, FIONREAD, &n);
#endif
        if (A(2)) { if ((req >> 16 & 0x1FFF) == 8) qa_wr64(q, A(2), (uint64_t)n); else qa_wr32(q, A(2), (uint32_t)n); }
        return 0;
    }
    return 0;
}
/* fd sets: 32-bit words in guest memory */
static void fds_in(qa_ctx *q, uint64_t a, int n, fd_set *s)
{
    int i;
    FD_ZERO(s);
    if (!a) return;
    for (i = 0; i < n && i < MAXS; i++)
        if (qa_rd32(q, a + 4 * (uint64_t)(i / 32)) >> (i % 32) & 1) FD_SET(i, s);
}
static void fds_out(qa_ctx *q, uint64_t a, int n, fd_set *s)
{
    int i;
    if (!a) return;
    for (i = 0; i < n && i < MAXS; i += 32) {
        uint32_t w = 0;
        int k;
        for (k = 0; k < 32 && i + k < n; k++) if (FD_ISSET(i + k, s)) w |= 1u << k;
        qa_wr32(q, a + 4 * (uint64_t)(i / 32), w);
    }
}
/* WaitSelect(nfds, read, write, except, timeval, sigmask*): also returns when a signal of *sigmask
 * (or the break mask) arrives: 0 then, the signals in *sigmask */
static uint64_t n_waitselect(qa_ctx *q)
{
    int n = (int)A(0);
    uint64_t rd = A(1), wr = A(2), ex = A(3), tv = A(4), sm = A(5);
    uint32_t mask = sm ? qa_rd32(q, sm) : 0;
    uint64_t deadline = 0, now;
    if (n > MAXS) n = MAXS;
    if (tv) deadline = qa_now_us() + (uint64_t)qa_rd32(q, tv) * 1000000u + qa_rd32(q, tv + 4);
    for (;;) {
        fd_set r, w, e;
        struct timeval t;
        int k;
        fds_in(q, rd, n, &r); fds_in(q, wr, n, &w); fds_in(q, ex, n, &e);
        t.tv_sec = 0; t.tv_usec = 10000;
#ifdef __AROS__
        k = n ? WaitSelect(n, rd ? &r : NULL, wr ? &w : NULL, ex ? &e : NULL, &t, NULL) : 0;
#else
        k = n ? select(n, rd ? &r : NULL, wr ? &w : NULL, ex ? &e : NULL, &t) : 0;
#endif
        if (!n) usleep(10000);
        if (k < 0) return fail(q);
        if (k > 0) {
            fds_out(q, rd, n, &r); fds_out(q, wr, n, &w); fds_out(q, ex, n, &e);
            if (sm) qa_wr32(q, sm, 0);
            return (uint64_t)k;
        }
        qa_gui_poll(q);
        qa_dev_due(q);
        if ((mask | N.breakmask) & q->sig_recvd) {
            uint32_t got = q->sig_recvd & (mask | N.breakmask);
            q->sig_recvd &= ~got;
            if (sm) qa_wr32(q, sm, got & mask);
            fd_set z;
            FD_ZERO(&z);
            fds_out(q, rd, n, &z); fds_out(q, wr, n, &z); fds_out(q, ex, n, &z);
            if (got & N.breakmask) return set_errno(q, 4), FAIL;
            return 0;
        }
        now = qa_now_us();
        if (q->exited || (tv && now >= deadline)) {
            fd_set z;
            FD_ZERO(&z);
            fds_out(q, rd, n, &z); fds_out(q, wr, n, &z); fds_out(q, ex, n, &z);
            if (sm) qa_wr32(q, sm, 0);
            return 0;
        }
    }
}
static uint64_t n_zero(qa_ctx *q) { (void)q; return 0; }
static uint64_t n_getdtablesize(qa_ctx *q) { (void)q; return MAXS; }
static uint64_t n_errno(qa_ctx *q) { (void)q; return (uint64_t)(int64_t)N.last; }
static uint64_t n_seterrnoptr(qa_ctx *q) { N.errno_ptr = A(0); N.errno_size = (uint32_t)A(1); return 0; }
static uint64_t n_inet_ntoa(qa_ctx *q)
{
    uint32_t a = (uint32_t)A(0);           /* network order as a host integer: the guest's register */
    char buf[20];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", a & 255, a >> 8 & 255, a >> 16 & 255, a >> 24 & 255);
    if (!N.ntoa) N.ntoa = qa_alloc(q, 20, 1);
    qa_write(q, N.ntoa, buf, strlen(buf) + 1);
    return N.ntoa;
}
static uint64_t n_inet_addr(qa_ctx *q)
{
    char s[64];
    unsigned a, b, c, d;
    qa_str(q, A(0), s, sizeof(s));
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return 0xFFFFFFFFu;
    return (uint64_t)(a | b << 8 | c << 16 | d << 24);   /* in network order in guest memory (little endian) */
}
/* gethostbyname(name): struct hostent { h_name; h_aliases; int h_addrtype; int h_length; h_addr_list } */
static uint64_t n_gethostbyname(qa_ctx *q)
{
    char name[256];
    struct hostent *he;
    uint64_t h, ps = q->psize, addrs, list;
    int i, n = 0;
    if (!stack_ready(q)) return 0;
    qa_str(q, A(0), name, sizeof(name));
    he = gethostbyname(name);
    if (!he || he->h_addrtype != AF_INET) { set_errno(q, 2); return 0; }
    while (he->h_addr_list[n] && n < 8) n++;
    if (!N.hostent) N.hostent = qa_alloc(q, 1024, 1);
    h = N.hostent;
    addrs = h + 64; list = h + 128;
    for (i = 0; i < n; i++) {
        qa_write(q, addrs + 4 * (uint64_t)i, he->h_addr_list[i], 4);
        qa_wrptr(q, list + ps * (uint64_t)i, addrs + 4 * (uint64_t)i);
    }
    qa_wrptr(q, list + ps * (uint64_t)n, 0);
    qa_write(q, h + 256, name, strlen(name) + 1);
    qa_wrptr(q, h + 0, h + 256);
    qa_wrptr(q, h + ps, list + ps * (uint64_t)n);             /* no aliases: an empty list */
    qa_wr32(q, h + 2 * ps, 2);
    qa_wr32(q, h + 2 * ps + 4, 4);
    qa_wrptr(q, h + 2 * ps + 8, list);
    return h;
}
static uint64_t n_gethostname(qa_ctx *q)
{
    char s[128] = "qrxosone";
    size_t n = (size_t)A(1);
    gethostname(s, sizeof(s));
    if (n) { s[n - 1 < sizeof(s) - 1 ? n - 1 : sizeof(s) - 1] = 0; qa_write(q, A(0), s, strlen(s) + 1); }
    return 0;
}
static uint64_t n_gethostid(qa_ctx *q) { (void)q; return 0x0100007Fu; }
/* SocketBaseTagList: TAG_USER | code << 1 | set; SBTF_REF 0x8000 */
static uint64_t n_socketbasetaglist(qa_ctx *q)
{
    uint64_t t = A(0);
    int guard = 0;
    while (t && guard++ < 64) {
        uint32_t tag = (uint32_t)qa_rdptr(q, t + L->TagItem_ti_Tag), code, setv, ref;
        uint64_t d = qa_rdptr(q, t + L->TagItem_ti_Data), dst;
        if (tag == 0) break;
        if (q->trace) qa_log(q, "  SocketBaseTagList tag %08x data %llx", tag, (unsigned long long)d);
        dst = t + L->TagItem_ti_Data;
        t += L->TagItem_SIZE;
        if (!(tag & 0x80000000u)) continue;
        code = (tag >> 1) & 0x3FFFu; setv = tag & 1u; ref = (tag & 0x8000u) != 0;
        if (ref) dst = d;
        switch (code) {
        case 1: if (setv) N.breakmask = (uint32_t)d; else qa_wr32(q, dst, N.breakmask); break;
        case 6: if (setv) N.last = (int32_t)d; else qa_wr32(q, dst, (uint32_t)N.last); break;
        case 7: if (!setv) qa_wr32(q, dst, 0); break;
        case 8: if (!setv) qa_wr32(q, dst, MAXS); break;
        case 21: case 22: case 24:
            if (setv) { N.errno_ptr = d; N.errno_size = code == 21 ? 1u : code == 22 ? 2u : 4u; }
            break;
        case 14: case 15:
            if (!setv) {
                static uint64_t txt[2];
                char buf[96];
                uint32_t num = ref ? qa_rd32(q, d) : (uint32_t)d;
                if (code == 14) snprintf(buf, sizeof(buf), "%s", strerror((int)num));
                else snprintf(buf, sizeof(buf), "%s", num == 1 ? "Unknown host" : "Host name lookup failure");
                if (!txt[code - 14]) txt[code - 14] = qa_alloc(q, 96, 1);
                qa_write(q, txt[code - 14], buf, strlen(buf) + 1);
                qa_wrptr(q, dst, txt[code - 14]);
            }
            break;
        default: break;
        }
    }
    return 0;
}

static const qa_func bsdsocket_funcs[] = {
    { -30, "socket", n_socket }, { -36, "bind", n_bind }, { -42, "listen", n_listen }, { -48, "accept", n_accept },
    { -54, "connect", n_connect }, { -60, "sendto", n_sendto }, { -66, "send", n_send }, { -72, "recvfrom", n_recvfrom },
    { -78, "recv", n_recv }, { -84, "shutdown", n_shutdown }, { -90, "setsockopt", n_setsockopt },
    { -96, "getsockopt", n_getsockopt }, { -102, "getsockname", n_getsockname }, { -108, "getpeername", n_getpeername },
    { -114, "IoctlSocket", n_ioctlsocket }, { -120, "CloseSocket", n_closesocket }, { -126, "WaitSelect", n_waitselect },
    { -132, "SetSocketSignals", n_zero }, { -138, "getdtablesize", n_getdtablesize }, { -162, "Errno", n_errno },
    { -168, "SetErrnoPtr", n_seterrnoptr }, { -174, "Inet_NtoA", n_inet_ntoa }, { -180, "inet_addr", n_inet_addr },
    { -210, "gethostbyname", n_gethostbyname }, { -234, "getservbyname", n_zero }, { -240, "getservbyport", n_zero },
    { -246, "getprotobyname", n_zero }, { -252, "getprotobynumber", n_zero }, { -282, "gethostname", n_gethostname },
    { -288, "gethostid", n_gethostid }, { -294, "SocketBaseTagList", n_socketbasetaglist },
};
const qa_libdef qa_bsdsocket_lib = { "bsdsocket.library", 4, bsdsocket_funcs, sizeof(bsdsocket_funcs) / sizeof(bsdsocket_funcs[0]), 0, 0, NULL, 0 };

void qa_net_cleanup(qa_ctx *q)
{
    int fd;
    (void)q;
    for (fd = 0; fd < MAXS; fd++) if (N.open[fd]) { N.open[fd] = 0; host_close(fd); }
#ifdef __AROS__
    if (SocketBase) CloseLibrary(SocketBase);
    SocketBase = NULL;
#endif
}
