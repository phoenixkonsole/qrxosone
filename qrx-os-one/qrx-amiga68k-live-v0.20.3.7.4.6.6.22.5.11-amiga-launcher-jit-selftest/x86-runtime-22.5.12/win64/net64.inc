/* QRX OS One - qrx-win64: Winsock on the host's sockets, included by qrx_win64.c.
 *
 * Sockets are handles 0x74000000 + 4i over non-blocking host sockets; a blocking guest socket blocks only its
 * guest thread (block_again). WSAEventSelect, overlapped WSARecv/WSASend (event, completion port) and select
 * are driven by net_tick, which the scheduler runs between time slices and while every thread waits.
 *
 * Behind an HTTP proxy (QRX_NET_PROXY, else HTTPS_PROXY / https_proxy; QRX_NET_PROXY=0 turns it off) there
 * is no DNS: a name resolves to an address of 198.18.0.0/15 that stands for it, and a TCP connect to any
 * address that is not loopback opens "CONNECT name:port" through the proxy; the guest sees the tunnel as its
 * connection. UDP goes to the host directly. */
#if !defined(__AROS__)
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#define QRX_NET64 1
#endif

static void guid_bytes(const char *s, uint8_t g[16]);   /* winrt_json.inc */
#define NS_BASE 0x74000000u
#define NS_MAX 1024
#define WSA_IO_PENDING 997u
#define WSAEWOULDBLOCK_ 10035u
enum { FDR = 1, FDW = 2, FDO = 4, FDA = 8, FDC = 16, FDX = 32 };   /* FD_READ, FD_WRITE, FD_OOB, FD_ACCEPT, FD_CONNECT, FD_CLOSE */
enum { PX_NONE, PX_TCP, PX_SENT, PX_OK, PX_FAIL };
enum { K_RECV, K_SEND, K_CONNECT, K_ACCEPT };
typedef struct { uint64_t ov, bufs, flags_p, from, fromlen_p; uint32_t nbuf; int send, kind; uint64_t acc, abuf, bytes_p; uint32_t recvlen, llen, rlen; } nsop;
typedef struct {
    int used, fd, af, type, nb, listening, connecting, connected, peer_closed, bconnect, bound;   /* bconnect: a blocking connect waits */
    uint64_t ev;                    /* WSAEventSelect */
    uint32_t mask, pend, rep;       /* selected, recorded (WSAEnumNetworkEvents), reported and not re-enabled */
    int werr[10], wblocked, closed_rep;
    int px; char host[256]; int port; char pxbuf[600]; int pxn;
    uint8_t peer[28]; int peerlen;
    nsop op[8]; int nop;            /* pending overlapped operations */
    short last_rev;
    int skip;                       /* FILE_SKIP_COMPLETION_PORT_ON_SUCCESS */
    uint64_t tx, rx;                /* bytes (QRX_W64_NETTRACE) */
} nsock;
static nsock *g_ns;
static int g_nns;
static int ns_idx(uint64_t s) { uint64_t i = (s - NS_BASE) / 4u; return g_ns && s >= NS_BASE && !(s & 3) && i < NS_MAX && g_ns[i].used ? (int)i : -1; }
static nsock *ns_of(uint64_t s) { int i = ns_idx(s); return i < 0 ? NULL : &g_ns[i]; }
static int g_net_log = -1;
#define NLOG(...) do { if (g_net_log < 0) g_net_log = getenv("QRX_W64_NETTRACE") != NULL; if (g_net_log || w->trace) qw_log(w, __VA_ARGS__); } while (0)

static void wsa_err(qwin *w, uint32_t e) { w->net_error = e; w->last_error = e; }
#ifdef QRX_NET64
static uint32_t errno_wsa(int e)
{
    switch (e) {
    case EAGAIN: case EINPROGRESS: return 10035;
    case EALREADY: return 10037; case ENOTSOCK: return 10038; case EDESTADDRREQ: return 10039; case EMSGSIZE: return 10040;
    case ENOPROTOOPT: return 10042; case EPROTONOSUPPORT: return 10043; case EOPNOTSUPP: return 10045; case EAFNOSUPPORT: return 10047;
    case EADDRINUSE: return 10048; case EADDRNOTAVAIL: return 10049; case ENETDOWN: return 10050; case ENETUNREACH: return 10051;
    case ECONNABORTED: return 10053; case ECONNRESET: case EPIPE: return 10054; case ENOBUFS: return 10055; case EISCONN: return 10056;
    case ENOTCONN: return 10057; case ETIMEDOUT: return 10060; case ECONNREFUSED: return 10061; case EHOSTUNREACH: return 10065;
    case EBADF: return 10009; case EFAULT: return 10014; default: return 10022;
    }
}

/* ---- the proxy and the names that stand for addresses */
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
            const char *p = strstr(e, "://"), *at, *col;
            char hp[300];
            p = p ? p + 3 : e;
            if ((at = strchr(p, '@'))) p = at + 1;
            snprintf(hp, sizeof hp, "%s", p);
            hp[strcspn(hp, "/")] = 0;
            col = strrchr(hp, ':');
            g_px_port = col ? atoi(col + 1) : 80;
            if (col) hp[col - hp] = 0;
            snprintf(g_px_host, sizeof g_px_host, "%s", hp);
        }
    }
    return g_px_port > 0;
}
#define NNAMES 4096
static char (*g_names)[256]; static int g_nnames;
static uint32_t name_ip(const char *n)                               /* host order 198.18.x.y */
{
    int i;
    if (!g_names) g_names = calloc(NNAMES, 256);
    for (i = 1; i <= g_nnames; i++) if (!strcasecmp(g_names[i], n)) return 0xC6120000u + (uint32_t)i;
    if (g_nnames + 1 >= NNAMES) return 0;
    i = ++g_nnames;
    snprintf(g_names[i], 256, "%s", n);
    return 0xC6120000u + (uint32_t)i;
}
static const char *ip_name(uint32_t ip) { uint32_t i = ip - 0xC6120000u; return (ip & 0xFFFE0000u) == 0xC6120000u && i >= 1 && (int)i <= g_nnames ? g_names[i] : NULL; }
/* a name to IPv4 addresses (host order); 0 found nothing */
static int resolve4(const char *n, uint32_t *ip, int max)
{
    struct in_addr a;
    if (!n || !*n) { ip[0] = 0x7F000001u; return 1; }
    if (inet_pton(AF_INET, n, &a) == 1) { ip[0] = ntohl(a.s_addr); return 1; }
    if (!strcasecmp(n, "localhost") || !strcasecmp(n, "localhost.")) { ip[0] = 0x7F000001u; return 1; }
    if (px_on()) { ip[0] = name_ip(n); return ip[0] != 0; }
    {   struct addrinfo h, *r, *p; int k = 0;
        memset(&h, 0, sizeof h); h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(n, NULL, &h, &r)) return 0;
        for (p = r; p && k < max; p = p->ai_next) ip[k++] = ntohl(((struct sockaddr_in *)p->ai_addr)->sin_addr.s_addr);
        freeaddrinfo(r);
        return k; }
}

/* ---- guest sockaddr (Windows: AF_INET 2, AF_INET6 23) <-> host */
static int sa_from_guest(uint64_t p, int len, struct sockaddr_storage *ss, socklen_t *sl)
{
    uint8_t b[28];
    int fam;
    if (!p || len < 16) return 0;
    x64_read_mem(&g_cur->c, p, b, len < 28 ? (unsigned)len : 28u);
    fam = b[0] | b[1] << 8;
    memset(ss, 0, sizeof *ss);
    if (fam == 2) { struct sockaddr_in *s = (struct sockaddr_in *)ss; s->sin_family = AF_INET; memcpy(&s->sin_port, b + 2, 2); memcpy(&s->sin_addr, b + 4, 4); *sl = sizeof *s; return 1; }
    if (fam == 23 && len >= 28) { struct sockaddr_in6 *s = (struct sockaddr_in6 *)ss; s->sin6_family = AF_INET6; memcpy(&s->sin6_port, b + 2, 2); memcpy(&s->sin6_flowinfo, b + 4, 4); memcpy(&s->sin6_addr, b + 8, 16); memcpy(&s->sin6_scope_id, b + 24, 4); *sl = sizeof *s; return 1; }
    return 0;
}
static int sa_to_bytes(const struct sockaddr *sa, uint8_t *b)
{
    memset(b, 0, 28);
    if (sa->sa_family == AF_INET) { const struct sockaddr_in *s = (const void *)sa; b[0] = 2; memcpy(b + 2, &s->sin_port, 2); memcpy(b + 4, &s->sin_addr, 4); return 16; }
    if (sa->sa_family == AF_INET6) { const struct sockaddr_in6 *s = (const void *)sa; b[0] = 23; memcpy(b + 2, &s->sin6_port, 2); memcpy(b + 4, &s->sin6_flowinfo, 4); memcpy(b + 8, &s->sin6_addr, 16); memcpy(b + 24, &s->sin6_scope_id, 4); return 28; }
    return 0;
}
static int sa_to_guest(const uint8_t *b, int n, uint64_t p, uint64_t lenp)
{
    int room;
    if (!p || !lenp) return 1;
    room = (int)rd32(lenp);
    if (room < n) return 0;
    x64_write_mem(&g_cur->c, p, b, (unsigned)n);
    wr32(lenp, (uint32_t)n);
    return 1;
}

/* ---- the CONNECT tunnel */
static void px_start(qwin *w, nsock *s, const char *host, int port)
{
    struct addrinfo h, *r = NULL;
    char ps[16];
    snprintf(s->host, sizeof s->host, "%s", host);
    s->port = port;
    memset(&h, 0, sizeof h); h.ai_family = AF_UNSPEC; h.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", g_px_port);
    s->px = PX_FAIL;
    if (getaddrinfo(g_px_host, ps, &h, &r) || !r) return;
    if (r->ai_family != s->af) {                                       /* the guest socket's family does not matter for the tunnel */
        int fd = socket(r->ai_family, SOCK_STREAM, 0);
        if (fd < 0) { freeaddrinfo(r); return; }
        fcntl(fd, F_SETFL, O_NONBLOCK);
        close(s->fd); s->fd = fd;
    }
    if (connect(s->fd, r->ai_addr, r->ai_addrlen) && errno != EINPROGRESS) { freeaddrinfo(r); return; }
    freeaddrinfo(r);
    s->px = PX_TCP; s->pxn = 0;
    NLOG("net: socket %d: CONNECT %s:%d through the proxy", s->fd, host, port);
}
/* on with the handshake; 1 when it moved */
static int px_step(qwin *w, nsock *s)
{
    if (s->px == PX_TCP) {
        struct pollfd p = { s->fd, POLLOUT, 0 };
        int e = 0; socklen_t l = sizeof e;
        char req[600];
        if (poll(&p, 1, 0) <= 0) return 0;
        getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &e, &l);
        if (e) { s->px = PX_FAIL; return 1; }
        snprintf(req, sizeof req, "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n", s->host, s->port, s->host, s->port);
        if (send(s->fd, req, strlen(req), MSG_NOSIGNAL) != (ssize_t)strlen(req)) { s->px = PX_FAIL; return 1; }
        s->px = PX_SENT;
        return 1;
    }
    if (s->px == PX_SENT) {
        int moved = 0;
        for (;;) {
            char ch;
            ssize_t n = recv(s->fd, &ch, 1, 0);                        /* byte by byte: nothing of the tunnel's data is taken */
            if (n == 0 || (n < 0 && errno != EAGAIN)) { s->px = PX_FAIL; return 1; }
            if (n < 0) return moved;
            moved = 1;
            if (s->pxn < (int)sizeof s->pxbuf - 1) s->pxbuf[s->pxn++] = ch;
            s->pxbuf[s->pxn] = 0;
            if (s->pxn >= 4 && !strcmp(s->pxbuf + s->pxn - 4, "\r\n\r\n")) {
                int code = 0;
                sscanf(s->pxbuf, "HTTP/%*s %d", &code);
                s->px = code == 200 ? PX_OK : PX_FAIL;
                NLOG("net: tunnel to %s:%d: %d", s->host, s->port, code);
                return 1;
            }
        }
    }
    return 0;
}

/* ---- overlapped completion */
static void ov_done_x(qwin *w, nsock *s, uint64_t sock, uint64_t ov, uint32_t err, uint32_t bytes, int now)
{
    uint64_t port, key;
    wr64(ov, err ? (err == 995 ? 0xC0000120ull : 0xC000020Dull) : 0);  /* STATUS_CANCELLED, STATUS_CONNECTION_RESET */
    wr64(ov + 8, bytes);
    if (rd64(ov + 24)) hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)(rd64(ov + 24) & ~1ull));
    if (iocp_of_file(sock, &port, &key) && !(rd64(ov + 24) & 1) && !(now && s && s->skip)) iocp_post_st(port, bytes, key, ov, err);
    g_sig_gen++;
}
static void ov_done(qwin *w, nsock *s, uint64_t sock, uint64_t ov, uint32_t err, uint32_t bytes) { ov_done_x(w, s, sock, ov, err, bytes, 0); }
static int ns_accept_into(qwin *w, nsock *ls, nsock *as, uint64_t buf, uint32_t recvlen, uint32_t llen, uint32_t rlen);
/* one transfer into or out of the WSABUFs ({ u32 len; ptr buf }); -1 would block, else bytes; *err */
static int ns_xfer(qwin *w, nsock *s, uint64_t bufs, uint32_t nbuf, int sending, uint32_t flags, struct sockaddr_storage *to, socklen_t tol, uint8_t *from, int *fromn, uint32_t *err)
{
    static uint8_t tmp[262144];
    uint32_t i, tot = 0, off = 0;
    ssize_t n;
    struct sockaddr_storage fa; socklen_t fl = sizeof fa;
    int fl_host = (flags & 1 ? MSG_OOB : 0) | (flags & 2 ? MSG_PEEK : 0);
    *err = 0;
    for (i = 0; i < nbuf; i++) tot += rd32(bufs + i * 16u);
    if (tot > sizeof tmp) tot = sizeof tmp;
    if (sending) {
        for (i = 0; i < nbuf && off < tot; i++) { uint32_t l = rd32(bufs + i * 16u); if (l > tot - off) l = tot - off; x64_read_mem(&g_cur->c, rd64(bufs + i * 16u + 8), tmp + off, l); off += l; }
        n = to ? sendto(s->fd, tmp, tot, fl_host | MSG_NOSIGNAL, (struct sockaddr *)to, tol) : send(s->fd, tmp, tot, fl_host | MSG_NOSIGNAL);
        if (n < 0) { if (errno == EAGAIN) { s->wblocked = 1; return -1; } *err = errno_wsa(errno); return 0; }
        s->tx += (uint64_t)n;
        return (int)n;
    }
    n = from ? recvfrom(s->fd, tmp, tot, fl_host, (struct sockaddr *)&fa, &fl) : recv(s->fd, tmp, tot, fl_host);
    if (n < 0) { if (errno == EAGAIN) return -1; *err = errno_wsa(errno); return 0; }
    s->rx += (uint64_t)n;
    if (from) *fromn = sa_to_bytes((struct sockaddr *)&fa, from);
    for (i = 0; i < nbuf && off < (uint32_t)n; i++) { uint32_t l = rd32(bufs + i * 16u); if (l > (uint32_t)n - off) l = (uint32_t)n - off; x64_write_mem(&g_cur->c, rd64(bufs + i * 16u + 8), tmp + off, l); off += l; }
    if (n == 0 && s->type == SOCK_STREAM) s->peer_closed = 1;
    s->rep &= ~(uint32_t)FDR;                                          /* FD_READ again when more comes */
    return (int)n;
}
static int ns_ready_rw(nsock *s) { return s->px == PX_NONE || s->px == PX_OK; }

/* ---- the poll between time slices */
static void ns_record(qwin *w, nsock *s, uint32_t bit, int err)
{
    int k;
    for (k = 0; k < 10 && !(bit >> k & 1); k++) ;
    if (s->rep & bit) return;
    s->rep |= bit;
    if (k < 10) s->werr[k] = err;                                       /* also the error a blocking connect returns */
    if (!(s->mask & bit)) return;
    s->pend |= bit;
    if (s->ev) hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)s->ev);
    g_sig_gen++;
}
/* ConnectEx operations end with the connection */
static void ns_conn_ops(qwin *w, nsock *s, uint32_t err)
{
    uint64_t sock = NS_BASE + (uint64_t)(s - g_ns) * 4u;
    int k;
    for (k = 0; k < s->nop; k++) if (s->op[k].kind == K_CONNECT) {
        NLOG("net: ConnectEx on %llx: error %u", (unsigned long long)sock, err);
        ov_done(w, s, sock, s->op[k].ov, err, 0);
        s->op[k] = s->op[--s->nop]; k--;
    }
}
static void ns_tick_one(qwin *w, nsock *s, short rev)
{
    uint64_t sock = NS_BASE + (uint64_t)(s - g_ns) * 4u;
    int k;
    if (s->px == PX_TCP || s->px == PX_SENT) {
        if (px_step(w, s)) g_sig_gen++;
        if (s->px == PX_FAIL && s->connecting) { s->connecting = 0; ns_record(w, s, FDC, 10061); ns_conn_ops(w, s, 10061); }
        if (s->px != PX_OK) return;
    }
    if (s->px == PX_FAIL) { if (s->connecting) { s->connecting = 0; ns_record(w, s, FDC, 10061); ns_conn_ops(w, s, 10061); } return; }
    if (s->connecting) {
        int e = 0; socklen_t l = sizeof e;
        if (s->px == PX_OK) { s->connecting = 0; s->connected = 1; ns_record(w, s, FDC, 0); ns_record(w, s, FDW, 0); ns_conn_ops(w, s, 0); }
        else if (rev & (POLLOUT | POLLERR | POLLHUP)) {
            getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &e, &l);
            s->connecting = 0; s->connected = !e;
            ns_record(w, s, FDC, e ? (int)errno_wsa(e) : 0);
            if (!e) ns_record(w, s, FDW, 0);
            ns_conn_ops(w, s, e ? errno_wsa(e) : 0);
        } else return;
    }
    if (s->listening) {
        if (rev & POLLIN) ns_record(w, s, FDA, 0);
        for (k = 0; k < s->nop && (rev & POLLIN); k++) {                /* AcceptEx */
            nsop *o = &s->op[k];
            nsock *as = ns_of(o->acc);
            int r;
            if (o->kind != K_ACCEPT) continue;
            r = as ? ns_accept_into(w, s, as, o->abuf, o->recvlen, o->llen, o->rlen) : (int)10038;
            if (r < 0) break;                                           /* nobody after all */
            NLOG("net: AcceptEx on %llx: %llx, error %d", (unsigned long long)sock, (unsigned long long)o->acc, r);
            ov_done(w, s, sock, o->ov, (uint32_t)r, 0);
            s->op[k] = s->op[--s->nop]; k--;
        }
        return;
    }
    if ((rev & POLLOUT) && s->wblocked) { s->wblocked = 0; s->rep &= ~(uint32_t)FDW; ns_record(w, s, FDW, 0); }
    if (rev & (POLLIN | POLLHUP | POLLERR)) {
        char ch;
        ssize_t n = s->type == SOCK_STREAM ? recv(s->fd, &ch, 1, MSG_PEEK) : 1;
        if (n > 0) ns_record(w, s, FDR, 0);
        else if (n == 0 || (n < 0 && errno != EAGAIN)) { if (!s->closed_rep) { s->closed_rep = 1; ns_record(w, s, FDX, n == 0 ? 0 : (int)errno_wsa(errno)); } }
    }
    for (k = 0; k < s->nop; k++) {                                     /* overlapped operations that can go on now */
        nsop *o = &s->op[k];
        uint32_t err; uint8_t fb[28]; int fn = 0;
        int n;
        if (o->kind != K_RECV && o->kind != K_SEND) continue;
        if (!(o->send ? (rev & POLLOUT) : (rev & (POLLIN | POLLHUP | POLLERR)))) continue;
        n = ns_xfer(w, s, o->bufs, o->nbuf, o->send, o->flags_p ? rd32(o->flags_p) : 0, NULL, 0, o->from ? fb : NULL, &fn, &err);
        if (n < 0) continue;
        if (o->from && fn) sa_to_guest(fb, fn, o->from, o->fromlen_p);
        if (g_net_log > 0) qw_log(w, "net: overlapped %s on %llx done: %d bytes, error %u", o->send ? "send" : "recv", (unsigned long long)sock, n, err);
        ov_done(w, s, sock, o->ov, err, (uint32_t)n);
        s->op[k] = s->op[--s->nop]; k--;
    }
}
static struct pollfd g_pfd[NS_MAX]; static int g_pidx[NS_MAX];
static int ns_pollset(void)
{
    int i, n = 0;
    for (i = 0; i < g_nns; i++) {
        nsock *s = &g_ns[i];
        if (!s->used || s->fd < 0) continue;
        g_pfd[n].fd = s->fd; g_pfd[n].revents = 0;
        g_pfd[n].events = POLLIN;
        if (s->connecting || s->wblocked || s->px == PX_TCP) g_pfd[n].events |= POLLOUT;
        { int k; for (k = 0; k < s->nop; k++) if (s->op[k].send) g_pfd[n].events |= POLLOUT; }
        g_pidx[n++] = i;
    }
    return n;
}
static void net_tick(qwin *w, int wait_ms)
{
    static uint64_t last;
    int n, i;
    if (!g_nns) { if (wait_ms) { struct timespec ts = { 0, (long)wait_ms * 1000000L }; nanosleep(&ts, NULL); } return; }
    if (!wait_ms && real_ms() == last) return;
    last = real_ms();
    n = ns_pollset();
    if (poll(g_pfd, (nfds_t)n, wait_ms) < 0) return;
    for (i = 0; i < n; i++) {
        nsock *s = &g_ns[g_pidx[i]];
        short rev = g_pfd[i].revents;
        if (!s->used) continue;
        if (rev != s->last_rev) { s->last_rev = rev; g_sig_gen++; }    /* blocked callers on it try again */
        ns_tick_one(w, s, rev);
    }
}
static void ns_tick_sock(qwin *w, nsock *s)
{
    struct pollfd p = { s->fd, POLLIN, 0 };
    if (s->connecting || s->wblocked || s->px == PX_TCP || s->nop) p.events |= POLLOUT;
    if (poll(&p, 1, 0) >= 0) ns_tick_one(w, s, p.revents);
}

/* ---- the calls */
static uint64_t ns_new(qwin *w, int af, int type, int proto)
{
    int i, fd, haf = af == 23 ? AF_INET6 : af == 2 ? AF_INET : -1, ht = type == 1 ? SOCK_STREAM : type == 2 ? SOCK_DGRAM : -1;
    if (af == 0) haf = AF_INET;
    if (haf < 0 || ht < 0) { wsa_err(w, haf < 0 ? 10047 : 10044); return ~0ull; }
    if (!g_ns) g_ns = calloc(NS_MAX, sizeof *g_ns);
    for (i = 0; i < NS_MAX && g_ns[i].used; i++) ;
    if (i == NS_MAX) { wsa_err(w, 10024); return ~0ull; }
    fd = socket(haf, ht, proto == 6 || proto == 17 ? proto : 0);
    if (fd < 0) { wsa_err(w, errno_wsa(errno)); return ~0ull; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    memset(&g_ns[i], 0, sizeof g_ns[i]);
    g_ns[i].used = 1; g_ns[i].fd = fd; g_ns[i].af = haf; g_ns[i].type = ht;
    if (i >= g_nns) g_nns = i + 1;
    NLOG("net: socket(%d, %d, %d) = %llx", af, type, proto, (unsigned long long)(NS_BASE + (uint32_t)i * 4u));
    return NS_BASE + (uint64_t)i * 4u;
}
static uint64_t ws_socket(qwin *w, x64cpu *c, uint64_t *a) { return ns_new(w, (int)A(0), (int)A(1), (int)A(2)); }
static uint64_t ws_WSASocketW(qwin *w, x64cpu *c, uint64_t *a) { return ns_new(w, (int)A(0), (int)A(1), (int)A(2)); }
static uint64_t ws_closesocket(qwin *w, x64cpu *c, uint64_t *a)
{
    if (g_net_log > 0) { nsock *x = ns_of(A(0)); qw_log(w, "net: closesocket(%llx) from %llx: %s%s%s %llu bytes out, %llu in", (unsigned long long)A(0), (unsigned long long)rd64(c->r[X64_RSP]),
        x && x->host[0] ? x->host : "", x && x->host[0] ? ", " : "", x && x->peer_closed ? "peer closed," : "", x ? (unsigned long long)x->tx : 0ull, x ? (unsigned long long)x->rx : 0ull); }
    nsock *s = ns_of(A(0));
    int k;
    if (!s) { wsa_err(w, 10038); return 0xFFFFFFFFull; }
    for (k = 0; k < s->nop; k++) ov_done(w, s, A(0), s->op[k].ov, 995, 0);
    iocp_unbind(A(0));
    close(s->fd);
    s->used = 0;
    NLOG("net: closesocket(%llx)", (unsigned long long)A(0));
    return 0;
}
/* start a connection: 0 connected, 1 under way, -1 failed (the error is set) */
static int ns_connect_start(qwin *w, nsock *s, uint64_t sock, uint64_t addr, int len)
{
    struct sockaddr_storage ss; socklen_t sl;
    if (!sa_from_guest(addr, len, &ss, &sl)) { wsa_err(w, 10014); return -1; }
    s->peerlen = sa_to_bytes((struct sockaddr *)&ss, s->peer);
    s->rep = 0; s->closed_rep = 0;
    if (s->type == SOCK_STREAM && px_on() && ss.ss_family == AF_INET) {
        uint32_t ip = ntohl(((struct sockaddr_in *)&ss)->sin_addr.s_addr);
        int port = ntohs(((struct sockaddr_in *)&ss)->sin_port);
        if ((ip >> 24) != 127) {
            const char *n = ip_name(ip);
            char num[20];
            if (!n) { snprintf(num, sizeof num, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255); n = num; }
            px_start(w, s, n, port);
            if (s->px == PX_FAIL) { wsa_err(w, 10061); return -1; }
            s->connecting = 1;
            NLOG("net: connect(%llx, %s:%d) through the proxy", (unsigned long long)sock, n, port);
            return 1;
        }
    }
    if (ss.ss_family == AF_INET6 && px_on() && s->type == SOCK_STREAM) { wsa_err(w, 10051); return -1; }   /* no IPv6 behind the proxy */
    if (!connect(s->fd, (struct sockaddr *)&ss, sl)) { s->connected = 1; ns_record(w, s, FDC, 0); ns_record(w, s, FDW, 0); return 0; }
    if (errno != EINPROGRESS) { uint32_t e = errno_wsa(errno); NLOG("net: connect(%llx) failed: %u", (unsigned long long)sock, e); wsa_err(w, e); return -1; }
    if (s->type != SOCK_STREAM) { s->connected = 1; return 0; }
    s->connecting = 1;
    return 1;
}
#define SOCK_OR_FAIL nsock *s = ns_of(A(0)); if (!s) { wsa_err(w, 10038); return 0xFFFFFFFFull; }
static uint64_t ws_connect(qwin *w, x64cpu *c, uint64_t *a)
{
    SOCK_OR_FAIL
    if (s->bconnect || (s->nb && s->connecting)) {                       /* a blocking connect that waits, or a repeat */
        ns_tick_sock(w, s);
        if (s->connecting) { if (s->nb || g_depth) { s->bconnect = 0; wsa_err(w, s->nb ? 10037 : 10035); return 0xFFFFFFFFull; } return block_again(c); }
        s->bconnect = 0;
        if (s->px == PX_FAIL || !s->connected) { wsa_err(w, s->werr[4] ? (uint32_t)s->werr[4] : 10061); return 0xFFFFFFFFull; }
        return 0;
    }
    if (s->connected) { wsa_err(w, 10056); return 0xFFFFFFFFull; }
    switch (ns_connect_start(w, s, A(0), A(1), (int)A(2))) {
    case 0: return 0;
    case -1: return 0xFFFFFFFFull;
    }
    if (s->nb || g_depth) { wsa_err(w, 10035); return 0xFFFFFFFFull; }
    s->bconnect = 1;
    return block_again(c);
}
static uint64_t ws_bind(qwin *w, x64cpu *c, uint64_t *a)
{
    struct sockaddr_storage ss; socklen_t sl;
    NLOG("net: bind(%llx)", (unsigned long long)A(0));
    SOCK_OR_FAIL
    if (!sa_from_guest(A(1), (int)A(2), &ss, &sl)) { wsa_err(w, 10014); return 0xFFFFFFFFull; }
    if (ss.ss_family != s->af) { wsa_err(w, 10047); return 0xFFFFFFFFull; }
    if (bind(s->fd, (struct sockaddr *)&ss, sl)) { wsa_err(w, errno_wsa(errno)); return 0xFFFFFFFFull; }
    s->bound = 1;
    return 0;
}
static uint64_t ws_listen(qwin *w, x64cpu *c, uint64_t *a) { SOCK_OR_FAIL if (listen(s->fd, (int)A(1) > 0 ? (int)A(1) : 16)) { wsa_err(w, errno_wsa(errno)); return 0xFFFFFFFFull; } s->listening = 1; s->rep = 0; return 0; }
static uint64_t ws_accept(qwin *w, x64cpu *c, uint64_t *a)
{
    struct sockaddr_storage ss; socklen_t sl = sizeof ss;
    uint8_t b[28];
    int fd, i;
    SOCK_OR_FAIL
    fd = accept(s->fd, (struct sockaddr *)&ss, &sl);
    s->rep &= ~(uint32_t)FDA;
    if (fd < 0) {
        if (errno == EAGAIN && !s->nb && !g_depth) return block_again(c);
        wsa_err(w, errno_wsa(errno)); return ~0ull;
    }
    for (i = 0; i < NS_MAX && g_ns[i].used; i++) ;
    if (i == NS_MAX) { close(fd); wsa_err(w, 10024); return ~0ull; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    memset(&g_ns[i], 0, sizeof g_ns[i]);
    g_ns[i].used = 1; g_ns[i].fd = fd; g_ns[i].af = s->af; g_ns[i].type = SOCK_STREAM; g_ns[i].connected = 1;
    g_ns[i].mask = s->mask; g_ns[i].ev = s->ev; g_ns[i].nb = s->nb;
    if (i >= g_nns) g_nns = i + 1;
    sa_to_guest(b, sa_to_bytes((struct sockaddr *)&ss, b), A(1), A(2));
    return NS_BASE + (uint64_t)i * 4u;
}
/* send/recv family: blocking sockets wait, others say WSAEWOULDBLOCK */
static uint64_t ns_io(qwin *w, x64cpu *c, nsock *s, uint64_t bufs, uint32_t nbuf, int sending, uint32_t flags, uint64_t to, int tolen, uint64_t from, uint64_t fromlen, uint32_t *done)
{
    struct sockaddr_storage ts; socklen_t tl = 0;
    uint8_t fb[28]; int fn = 0;
    uint32_t err;
    int n;
    if (!ns_ready_rw(s)) {
        ns_tick_sock(w, s);
        if (s->px == PX_FAIL) { wsa_err(w, 10057); return 0xFFFFFFFFull; }
        if (!ns_ready_rw(s)) { if (s->nb || g_depth) { wsa_err(w, 10035); return 0xFFFFFFFFull; } return block_again(c); }
    }
    if (to && !sa_from_guest(to, tolen, &ts, &tl)) { wsa_err(w, 10014); return 0xFFFFFFFFull; }
    n = ns_xfer(w, s, bufs, nbuf, sending, flags, to ? &ts : NULL, tl, from ? fb : NULL, &fn, &err);
    if (n < 0) { if (s->nb || g_depth) { wsa_err(w, 10035); return 0xFFFFFFFFull; } return block_again(c); }
    if (err) { wsa_err(w, err); return 0xFFFFFFFFull; }
    if (from && fn) sa_to_guest(fb, fn, from, fromlen);
    *done = (uint32_t)n;
    return 0;
}
static uint64_t one_buf(uint64_t p, uint32_t n) { static uint32_t b; if (!b) b = tmp32(&g_w, 16); wr32(b, n); wr64(b + 8, p); return b; }
static uint64_t ws_send(qwin *w, x64cpu *c, uint64_t *a) { uint32_t d = 0; uint64_t r; SOCK_OR_FAIL r = ns_io(w, c, s, one_buf(A(1), (uint32_t)A(2)), 1, 1, (uint32_t)A(3), 0, 0, 0, 0, &d); return r ? r : d; }
static uint64_t ws_recv(qwin *w, x64cpu *c, uint64_t *a) { uint32_t d = 0; uint64_t r; SOCK_OR_FAIL r = ns_io(w, c, s, one_buf(A(1), (uint32_t)A(2)), 1, 0, (uint32_t)A(3), 0, 0, 0, 0, &d); return r ? r : d; }
static uint64_t ws_sendto(qwin *w, x64cpu *c, uint64_t *a) { uint32_t d = 0; uint64_t r; SOCK_OR_FAIL r = ns_io(w, c, s, one_buf(A(1), (uint32_t)A(2)), 1, 1, (uint32_t)A(3), A(4), (int)A(5), 0, 0, &d); return r ? r : d; }
static uint64_t ws_recvfrom(qwin *w, x64cpu *c, uint64_t *a) { uint32_t d = 0; uint64_t r; SOCK_OR_FAIL r = ns_io(w, c, s, one_buf(A(1), (uint32_t)A(2)), 1, 0, (uint32_t)A(3), 0, 0, A(4), A(5), &d); return r ? r : d; }
/* WSASend(s, bufs, n, *sent, flags, ov, routine), WSARecv(s, bufs, n, *got, *flags, ov, routine),
   WSASendTo(s, bufs, n, *sent, flags, to, tolen, ov, routine), WSARecvFrom(s, bufs, n, *got, *flags, from, *fromlen, ov, routine) */
static uint64_t ns_wsa(qwin *w, x64cpu *c, uint64_t *a, int sending, uint64_t to, int tolen, uint64_t from, uint64_t fromlen, uint64_t ov)
{
    uint32_t d = 0, flags = sending ? (uint32_t)A(4) : (A(4) ? rd32(A(4)) : 0);
    uint64_t r;
    SOCK_OR_FAIL
    if (ov) {                                                          /* overlapped: never blocks */
        int nb = s->nb; s->nb = 1;
        r = ns_io(w, c, s, A(1), (uint32_t)A(2), sending, flags, to, tolen, from, fromlen, &d);
        s->nb = nb;
        if (!r) {
            if (A(3)) wr32(A(3), d);
            if (!sending && A(4)) wr32(A(4), 0);
            ov_done_x(w, s, A(0), ov, 0, d, 1);
            return 0;
        }
        if (w->net_error != 10035 || s->nop >= 8) return r;
        s->op[s->nop++] = (nsop){ ov, A(1), sending ? 0 : A(4), from, fromlen, (uint32_t)A(2), sending, sending ? K_SEND : K_RECV };
        if (sending) s->wblocked = 1;
        wr64(ov, 0x103);                                               /* STATUS_PENDING */
        wsa_err(w, WSA_IO_PENDING);
        return 0xFFFFFFFFull;
    }
    r = ns_io(w, c, s, A(1), (uint32_t)A(2), sending, flags, to, tolen, from, fromlen, &d);
    if (!r) { if (A(3)) wr32(A(3), d); if (!sending && A(4)) wr32(A(4), 0); }
    return r;
}
static uint64_t ws_WSASend(qwin *w, x64cpu *c, uint64_t *a) { return ns_wsa(w, c, a, 1, 0, 0, 0, 0, A(5)); }
static uint64_t ws_WSARecv(qwin *w, x64cpu *c, uint64_t *a) { return ns_wsa(w, c, a, 0, 0, 0, 0, 0, A(5)); }
static uint64_t ws_WSASendTo(qwin *w, x64cpu *c, uint64_t *a) { return ns_wsa(w, c, a, 1, A(5), (int)A(6), 0, 0, A(7)); }
static uint64_t ws_WSARecvFrom(qwin *w, x64cpu *c, uint64_t *a) { return ns_wsa(w, c, a, 0, 0, 0, A(5), A(6), A(7)); }
/* WSAGetOverlappedResult(s, ov, *bytes, wait, *flags) */
static uint64_t ws_WSAGetOverlappedResult(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t st = rd64(A(1));
    if (st == 0x103) {
        nsock *s = ns_of(A(0));
        if (s) ns_tick_sock(w, s);
        st = rd64(A(1));
        if (st == 0x103) { if (A(3) && !g_depth) return block_again(c); wsa_err(w, 996); return 0; }   /* WSA_IO_INCOMPLETE */
    }
    if (A(2)) wr32(A(2), (uint32_t)rd64(A(1) + 8));
    if (A(4)) wr32(A(4), 0);
    if (st) { wsa_err(w, st == 0xC0000120ull ? 995 : 10054); return 0; }
    return 1;
}
static uint64_t ws_shutdown(qwin *w, x64cpu *c, uint64_t *a) { SOCK_OR_FAIL if (shutdown(s->fd, (int)A(1) == 0 ? SHUT_RD : (int)A(1) == 1 ? SHUT_WR : SHUT_RDWR) && errno != ENOTCONN) { wsa_err(w, errno_wsa(errno)); return 0xFFFFFFFFull; } return 0; }
static uint64_t ws_ioctlsocket(qwin *w, x64cpu *c, uint64_t *a)
{
    NLOG("net: ioctlsocket(%llx, %08x)", (unsigned long long)A(0), (unsigned)A(1));
    SOCK_OR_FAIL
    if ((uint32_t)A(1) == 0x8004667Eu) { s->nb = rd32(A(2)) != 0; return 0; }   /* FIONBIO */
    if ((uint32_t)A(1) == 0x4004667Fu) { int n = 0; if (ns_ready_rw(s)) ioctl(s->fd, FIONREAD, &n); wr32(A(2), (uint32_t)n); return 0; }
    if ((uint32_t)A(1) == 0x40047307u) { wr32(A(2), 1); return 0; }   /* SIOCATMARK */
    wsa_err(w, 10045);
    return 0xFFFFFFFFull;
}
/* options: level SOL_SOCKET 0xFFFF; Windows numbers to the host's */
static int opt_map(int level, int name, int *hl, int *hn)
{
    *hl = level; *hn = name;
    if (level == 0xFFFF) {
        *hl = SOL_SOCKET;
        switch (name) {
        case 4: *hn = SO_REUSEADDR; return 1; case 8: *hn = SO_KEEPALIVE; return 1; case 0x20: *hn = SO_BROADCAST; return 1;
        case 0x80: *hn = SO_LINGER; return 1; case 0x1001: *hn = SO_SNDBUF; return 1; case 0x1002: *hn = SO_RCVBUF; return 1;
        case 0x1007: *hn = SO_ERROR; return 1; case 0x1008: *hn = SO_TYPE; return 1; case 0x100: *hn = SO_OOBINLINE; return 1;
        default: return 0;
        }
    }
    if (level == 6) { *hl = IPPROTO_TCP; if (name == 1) { *hn = TCP_NODELAY; return 1; } if (name == 3) { *hn = TCP_KEEPIDLE; return 1; } if (name == 17) { *hn = TCP_KEEPINTVL; return 1; } if (name == 16) { *hn = TCP_KEEPCNT; return 1; } return 0; }
    if (level == 0) { *hl = IPPROTO_IP; if (name == 3) { *hn = IP_TOS; return 1; } if (name == 4) { *hn = IP_TTL; return 1; } if (name == 10) { *hn = IP_MULTICAST_TTL; return 1; } if (name == 11) { *hn = IP_MULTICAST_LOOP; return 1; } return 0; }
    if (level == 41) { *hl = IPPROTO_IPV6; if (name == 27) { *hn = IPV6_V6ONLY; return 1; } return 0; }
    if (level == 17) return 0;
    return 0;
}
static uint64_t ws_setsockopt(qwin *w, x64cpu *c, uint64_t *a)
{
    int hl, hn, v = 0;
    NLOG("net: setsockopt(%llx, %x, %x, len %d)", (unsigned long long)A(0), (unsigned)A(1), (unsigned)A(2), (int)A(4));
    SOCK_OR_FAIL
    if (!opt_map((int)A(1), (int)A(2), &hl, &hn)) return 0;              /* options the host does not have: accepted */
    if (hn == SO_LINGER && (int)A(4) >= 4) { struct linger l; l.l_onoff = (int)(rd32(A(3)) & 0xFFFF); l.l_linger = (int)(rd32(A(3)) >> 16); setsockopt(s->fd, hl, hn, &l, sizeof l); return 0; }
    if (A(3)) v = (int)A(4) >= 4 ? (int)rd32(A(3)) : (int)(rd32(A(3)) & 0xFF);
    if (hn == TCP_KEEPIDLE && hl == IPPROTO_TCP && v <= 0) return 0;
    setsockopt(s->fd, hl, hn, &v, sizeof v);
    return 0;
}
static uint64_t ws_getsockopt(qwin *w, x64cpu *c, uint64_t *a)
{
    int hl, hn, v = 0; socklen_t l = sizeof v;
    NLOG("net: getsockopt(%llx, %x, %x)", (unsigned long long)A(0), (unsigned)A(1), (unsigned)A(2));
    SOCK_OR_FAIL
    if ((int)A(1) == 0xFFFF && (int)A(2) == 0x1008) v = s->type == SOCK_STREAM ? 1 : 2;   /* SO_TYPE */
    else if ((int)A(1) == 0xFFFF && (int)A(2) == 0x1007) { v = s->px == PX_FAIL ? 10061 : 0; if (!v && ns_ready_rw(s)) { getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &v, &l); if (v) v = (int)errno_wsa(v); } }
    else if ((int)A(1) == 0xFFFF && (int)A(2) == 0x700C) v = 0;      /* SO_CONNECT_TIME: seconds, or ~0 */
    else if (opt_map((int)A(1), (int)A(2), &hl, &hn)) getsockopt(s->fd, hl, hn, &v, &l);
    if (A(3)) wr32(A(3), (uint32_t)v);
    if (A(4)) wr32(A(4), 4);
    return 0;
}
static uint64_t ws_getsockname(qwin *w, x64cpu *c, uint64_t *a)
{
    struct sockaddr_storage ss; socklen_t sl = sizeof ss; uint8_t b[28];
    SOCK_OR_FAIL
    if (!s->bound && !s->connected && !s->connecting && s->px == PX_NONE) { wsa_err(w, 10022); return 0xFFFFFFFFull; }   /* Windows: not bound yet */
    if (getsockname(s->fd, (struct sockaddr *)&ss, &sl)) { wsa_err(w, errno_wsa(errno)); return 0xFFFFFFFFull; }
    if (s->px != PX_NONE && ss.ss_family != (s->af)) { memset(b, 0, 28); b[0] = s->af == AF_INET6 ? 23 : 2; if (b[0] == 2) { b[4] = 127; b[7] = 1; } }
    if (s->px != PX_NONE && s->af == AF_INET && ss.ss_family == AF_INET) { sa_to_bytes((struct sockaddr *)&ss, b); }
    else if (s->px == PX_NONE) sa_to_bytes((struct sockaddr *)&ss, b);
    if (!sa_to_guest(b, b[0] == 23 ? 28 : 16, A(1), A(2))) { wsa_err(w, 10014); return 0xFFFFFFFFull; }
    return 0;
}
static uint64_t ws_getpeername(qwin *w, x64cpu *c, uint64_t *a)
{
    SOCK_OR_FAIL
    if (!s->connected || !s->peerlen) { wsa_err(w, 10057); return 0xFFFFFFFFull; }
    if (!sa_to_guest(s->peer, s->peerlen, A(1), A(2))) { wsa_err(w, 10014); return 0xFFFFFFFFull; }
    return 0;
}
/* WSAEventSelect(s, event, mask): the socket becomes non-blocking; what is true now is reported again */
static uint64_t ws_WSAEventSelect(qwin *w, x64cpu *c, uint64_t *a)
{
    SOCK_OR_FAIL
    s->ev = A(1); s->mask = (uint32_t)A(2); s->nb = 1;
    s->pend = 0; s->rep &= ~(uint32_t)(FDR | FDA | FDW);
    if (s->connected && !s->connecting) s->wblocked = 1;
    NLOG("net: WSAEventSelect(%llx, %llx, %x)", (unsigned long long)A(0), (unsigned long long)A(1), (unsigned)A(2));
    ns_tick_sock(w, s);
    return 0;
}
static uint64_t ws_WSAEnumNetworkEvents(qwin *w, x64cpu *c, uint64_t *a)
{
    int i;
    SOCK_OR_FAIL
    ns_tick_sock(w, s);
    if (A(2)) {
        wr32(A(2), s->pend & s->mask);
        for (i = 0; i < 10; i++) wr32(A(2) + 4 + (uint64_t)i * 4u, (s->pend >> i & 1) ? (uint32_t)s->werr[i] : 0);
    }
    s->pend = 0;
    if (A(1)) hle_call(w, "kernel32", "ResetEvent", 1, (uint32_t)A(1));
    return 0;
}
/* select(n, read, write, except, timeout): fd_set = { u32 count; pad; SOCKET s[64] } */
static uint64_t ws_select(qwin *w, x64cpu *c, uint64_t *a)
{
    struct pollfd p[192]; uint64_t sk[192]; int which[192];
    int n = 0, set, i, ready = 0;
    for (set = 0; set < 3; set++) {
        uint64_t fs = A(1 + set);
        uint32_t cnt;
        if (!fs) continue;
        cnt = rd32(fs); if (cnt > 64) cnt = 64;
        for (i = 0; i < (int)cnt; i++) {
            nsock *s = ns_of(rd64(fs + 8 + (uint64_t)i * 8u));
            if (!s) { wsa_err(w, 10038); return 0xFFFFFFFFull; }
            if (s->px == PX_TCP || s->px == PX_SENT) px_step(w, s);
            sk[n] = rd64(fs + 8 + (uint64_t)i * 8u); which[n] = set;
            p[n].fd = s->fd; p[n].revents = 0;
            p[n].events = set == 0 ? POLLIN : set == 1 ? POLLOUT : POLLPRI;
            if (!ns_ready_rw(s) && s->px != PX_FAIL) p[n].fd = -1;      /* the tunnel is not there yet */
            n++;
        }
    }
    poll(p, (nfds_t)n, 0);
    for (i = 0; i < n; i++) {
        nsock *s = ns_of(sk[i]);
        int r = 0;
        if (which[i] == 0) r = (p[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0;
        else if (which[i] == 1) r = (p[i].revents & POLLOUT) != 0 && !(p[i].revents & POLLERR);
        else r = (p[i].revents & POLLPRI) || (s->connecting && (p[i].revents & POLLERR)) || (s->px == PX_FAIL && s->connecting);
        if (which[i] == 2 && s->px == PX_FAIL) r = 1;
        if (r && s->connecting && which[i] == 1) { s->connecting = 0; s->connected = 1; }
        which[i] = r ? which[i] : -1;
        ready += r;
    }
    if (!ready && !g_depth) {
        uint64_t tv = A(4);
        uint32_t ms = tv ? rd32(tv) * 1000u + rd32(tv + 4) / 1000u : 0xFFFFFFFFu;
        if (ms) {
            if (!g_cur->wake_ms) { g_cur->wake_ms = ms == 0xFFFFFFFFu ? ~0ull : now_ms() + ms; return block_again(c); }
            if (g_cur->wake_ms == ~0ull || now_ms() < g_cur->wake_ms) return block_again(c);
        }
    }
    g_cur->wake_ms = 0;
    for (set = 0; set < 3; set++) {                                    /* each set keeps the ready ones */
        uint64_t fs = A(1 + set);
        uint32_t k = 0;
        if (!fs) continue;
        for (i = 0; i < n; i++) if (which[i] == set) wr64(fs + 8 + (uint64_t)k++ * 8u, sk[i]);
        wr32(fs, k);
    }
    return (uint64_t)ready;
}
static uint64_t ws_WSAFDIsSet(qwin *w, x64cpu *c, uint64_t *a) { uint32_t n = rd32(A(1)), i; for (i = 0; i < n && i < 64; i++) if (rd64(A(1) + 8 + (uint64_t)i * 8u) == A(0)) return 1; return 0; }
/* AcceptEx(listen, accept, buf, recvlen, locallen, remotelen, *bytes, ov): the connection goes into the
   accept socket; buf + recvlen holds the local address, then the remote one (GetAcceptExSockaddrs reads them).
   Data that comes with the connection is not waited for (recvlen counts as 0). */
static int ns_accept_into(qwin *w, nsock *ls, nsock *as, uint64_t buf, uint32_t recvlen, uint32_t llen, uint32_t rlen)
{
    struct sockaddr_storage ss, ls_ss; socklen_t sl = sizeof ss, ll = sizeof ls_ss;
    uint8_t b[28];
    int fd = accept(ls->fd, (struct sockaddr *)&ss, &sl), n;
    ls->rep &= ~(uint32_t)FDA;
    if (fd < 0) return errno == EAGAIN ? -1 : (int)errno_wsa(errno);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    close(as->fd);
    as->fd = fd; as->connected = 1; as->connecting = 0; as->px = PX_NONE; as->af = ss.ss_family;
    as->peerlen = sa_to_bytes((struct sockaddr *)&ss, as->peer);
    if (buf) {
        getsockname(fd, (struct sockaddr *)&ls_ss, &ll);
        n = sa_to_bytes((struct sockaddr *)&ls_ss, b); if ((uint32_t)n <= llen) x64_write_mem(&g_cur->c, buf + recvlen, b, (unsigned)n);
        if ((uint32_t)as->peerlen <= rlen) x64_write_mem(&g_cur->c, buf + recvlen + llen, as->peer, (unsigned)as->peerlen);
    }
    return 0;
}
static uint64_t ws_AcceptEx(qwin *w, x64cpu *c, uint64_t *a)
{
    nsock *as = ns_of(A(1));
    uint64_t ov = A(7);
    int r;
    SOCK_OR_FAIL
    if (!as || !ov) { wsa_err(w, as ? 10022 : 10038); return 0; }
    if (A(6)) wr32(A(6), 0);
    r = ns_accept_into(w, s, as, A(2), (uint32_t)A(3), (uint32_t)A(4), (uint32_t)A(5));
    if (r == 0) { ov_done_x(w, s, A(0), ov, 0, 0, 1); return 1; }
    if (r > 0) { wsa_err(w, (uint32_t)r); return 0; }
    if (s->nop >= 8) { wsa_err(w, 10055); return 0; }
    s->op[s->nop++] = (nsop){ ov, 0, 0, 0, 0, 0, 0, K_ACCEPT, A(1), A(2), 0, (uint32_t)A(3), (uint32_t)A(4), (uint32_t)A(5) };
    wr64(ov, 0x103);
    NLOG("net: AcceptEx(%llx, %llx) waits", (unsigned long long)A(0), (unsigned long long)A(1));
    wsa_err(w, WSA_IO_PENDING);
    return 0;
}
/* GetAcceptExSockaddrs(buf, recvlen, locallen, remotelen, **local, *locallen, **remote, *remotelen) */
static uint64_t ws_GetAcceptExSockaddrs(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t l = A(0) + (uint32_t)A(1), r = l + (uint32_t)A(2);
    if (A(4)) wr64(A(4), l);
    if (A(5)) wr32(A(5), (rd32(l) & 0xFFFF) == 23 ? 28 : 16);
    if (A(6)) wr64(A(6), r);
    if (A(7)) wr32(A(7), (rd32(r) & 0xFFFF) == 23 ? 28 : 16);
    return 0;
}
/* ConnectEx(s, addr, len, sendbuf, sendlen, *sent, ov): the socket is bound already */
static uint64_t ws_ConnectEx(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t ov = A(6);
    int r;
    SOCK_OR_FAIL
    if (!ov) { wsa_err(w, 10022); return 0; }
    if (s->connected) { wsa_err(w, 10056); return 0; }
    if (A(5)) wr32(A(5), 0);
    r = ns_connect_start(w, s, A(0), A(1), (int)A(2));
    if (r < 0) return 0;
    if (r == 0 && !A(3)) { ov_done_x(w, s, A(0), ov, 0, 0, 1); return 1; }
    if (s->nop >= 8) { wsa_err(w, 10055); return 0; }
    s->op[s->nop++] = (nsop){ ov, 0, 0, 0, 0, 0, 0, K_CONNECT };
    if (r == 0) ns_conn_ops(w, s, 0);
    else { wr64(ov, 0x103); wsa_err(w, WSA_IO_PENDING); }
    return r == 0;
}
/* DisconnectEx(s, ov, flags, reserved): at once */
static uint64_t ws_DisconnectEx(qwin *w, x64cpu *c, uint64_t *a)
{
    SOCK_OR_FAIL
    shutdown(s->fd, SHUT_RDWR);
    if (A(1)) ov_done_x(w, s, A(0), A(1), 0, 0, 1);
    return 1;
}
/* CancelIo(Ex) on a socket: its overlapped operations end with ERROR_OPERATION_ABORTED */
static int ns_cancel_io(qwin *w, uint64_t h, uint64_t ov)
{
    nsock *s = ns_of(h);
    int k;
    if (!s) return 0;
    for (k = 0; k < s->nop; k++) if (!ov || s->op[k].ov == ov) { ov_done(w, s, h, s->op[k].ov, 995, 0); s->op[k] = s->op[--s->nop]; k--; }
    return 1;
}
static int ns_set_skip(uint64_t h, int on) { nsock *s = ns_of(h); if (!s) return 0; s->skip = on; return 1; }
/* WSAIoctl(s, code, in, inlen, out, outlen, *ret, ov, routine) */
static uint64_t ws_WSAIoctl(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t code = (uint32_t)A(1);
    SOCK_OR_FAIL
    if (A(6)) wr32(A(6), 0);
    if (code == 0x98000004u || code == 0x98000010u || code == 0x9800000Cu) return 0;   /* SIO_KEEPALIVE_VALS, SIO_LOOPBACK_FAST_PATH, SIO_UDP_CONNRESET */
    if (code == 0x4004747Fu) { if (A(4) && A(5) >= 4) wr32(A(4), 65536); if (A(6)) wr32(A(6), 4); return 0; }   /* SIO_IDEAL_SEND_BACKLOG_QUERY */
    if (code == 0xC8000006u && A(2) && (uint32_t)A(3) >= 16 && A(4) && (uint32_t)A(5) >= 8) {   /* SIO_GET_EXTENSION_FUNCTION_POINTER */
        static const struct { const char *guid, *name; w64fn fn; } ext[] = {
            { "25a207b9-ddf3-4660-8ee9-76e58c74063e", "ConnectEx", ws_ConnectEx }, { "b5367df1-cbac-11cf-95ca-00805f48a192", "AcceptEx", ws_AcceptEx },
            { "b5367df2-cbac-11cf-95ca-00805f48a192", "GetAcceptExSockaddrs", ws_GetAcceptExSockaddrs }, { "7fda2e11-8630-436f-a031-f536a6eec157", "DisconnectEx", ws_DisconnectEx } };
        uint8_t g[16], want[16];
        unsigned k;
        x64_read_mem(c, A(2), g, 16);
        for (k = 0; k < sizeof ext / sizeof ext[0]; k++) {
            guid_bytes(ext[k].guid, want);
            if (!memcmp(g, want, 16)) { char n[40]; snprintf(n, sizeof n, "mswsock.%s", ext[k].name); wr64(A(4), stub_fn(w, n, ext[k].fn)); if (A(6)) wr32(A(6), 8); return 0; }
        }
    }
    NLOG("net: WSAIoctl(%llx, %08x) is not supported", (unsigned long long)A(0), code);
    wsa_err(w, 10045);
    return 0xFFFFFFFFull;
}

/* ---- names. addrinfo (x64): flags, family, socktype, protocol (int each), size_t addrlen, char *canonname,
   sockaddr *addr, next at 40; ADDRINFOEXW: ... addr 32, blob 40, bloblen 48, provider 56, next 64 */
static int g_ai_v6;
static uint32_t ai_build(qwin *w, const char *node, const char *svc, uint64_t hints, int ex, int wide, uint64_t *out)
{
    uint32_t ip[16], first = 0, prev = 0;
    int n, i, port = 0, fam = 0, st = 0, pr = 0, flags = 0, sz = ex ? 72 : 48, nxt = ex ? 64 : 40;
    if (hints) { flags = (int)rd32(hints); fam = (int)rd32(hints + 4); st = (int)rd32(hints + 8); pr = (int)rd32(hints + 12); }
    if (svc && *svc) {
        char *e; long v = strtol(svc, &e, 10);
        if (!*e) port = (int)v;
        else if (!strcmp(svc, "http")) port = 80; else if (!strcmp(svc, "https")) port = 443; else if (!strcmp(svc, "ftp")) port = 21;
        else { struct servent *se = getservbyname(svc, NULL); if (!se) return 10109; port = ntohs((uint16_t)se->s_port); }
    }
    if (fam == 23) { (void)g_ai_v6; return 11001; }                    /* WSAHOST_NOT_FOUND: IPv4 only */
    if (fam != 0 && fam != 2) return 10047;
    if ((!node || !*node) && (flags & 1)) { ip[0] = 0; n = 1; }        /* AI_PASSIVE */
    else if (flags & 4) { struct in_addr x; if (!node || inet_pton(AF_INET, node, &x) != 1) return 11001; ip[0] = ntohl(x.s_addr); n = 1; }   /* AI_NUMERICHOST */
    else n = resolve4(node, ip, 16);
    if (n <= 0) return 11001;
    for (i = 0; i < n; i++) {
        int k, types[2] = { st ? st : 1, st ? 0 : 2 };
        for (k = 0; k < 2 && types[k]; k++) {
            uint32_t ai = tmp32(w, (uint32_t)sz + 16), sa = ai + (uint32_t)sz, j;
            for (j = 0; j < (uint32_t)sz + 16; j += 4) wr32(ai + j, 0);
            wr32(ai + 4, 2); wr32(ai + 8, (uint32_t)types[k]); wr32(ai + 12, pr ? (uint32_t)pr : types[k] == 1 ? 6u : 17u);
            wr64(ai + 16, 16); wr64(ai + 32, sa);
            x64_write_mem(&g_cur->c, sa, (const uint8_t[8]){ 2, 0, (uint8_t)(port >> 8), (uint8_t)port, (uint8_t)(ip[i] >> 24), (uint8_t)(ip[i] >> 16), (uint8_t)(ip[i] >> 8), (uint8_t)ip[i] }, 8);
            if (i == 0 && k == 0 && (flags & 2) && node) {                 /* AI_CANONNAME */
                uint32_t L = (uint32_t)strlen(node) + 1, cn = tmp32(w, L * 2u);
                if (wide) { for (j = 0; j < L; j++) x64_write_mem(&g_cur->c, cn + j * 2u, (const uint8_t[2]){ (uint8_t)node[j], 0 }, 2); }
                else x64_write_mem(&g_cur->c, cn, node, L);
                wr64(ai + 24, cn);
            }
            if (prev) wr64(prev + (uint32_t)nxt, ai); else first = ai;
            prev = ai;
        }
    }
    *out = first;
    return 0;
}
static void ai_free(qwin *w, uint64_t p, int ex)
{
    while (p && p < 0x100000000ull) {
        uint64_t nx = rd64(p + (ex ? 64 : 40)), cn = rd64(p + 24);
        if (cn && cn < 0x100000000ull) tfree(w, (uint32_t)cn);
        tfree(w, (uint32_t)p);
        p = nx;
    }
}
static void wnarrow(uint64_t p, char *o, int max) { wchar16 t[300]; int i; if (!p) { o[0] = 0; return; } rdwstr(p, t, 300); for (i = 0; i < max - 1 && t[i]; i++) o[i] = (char)t[i]; o[i] = 0; }
static uint64_t ws_getaddrinfo(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[300], s[64]; uint64_t r = 0; uint32_t e;
    if (A(0)) rdstr(A(0), n, sizeof n); else n[0] = 0;
    if (A(1)) rdstr(A(1), s, sizeof s); else s[0] = 0;
    e = ai_build(w, A(0) ? n : NULL, s, A(2), 0, 0, &r);
    NLOG("net: getaddrinfo(%s, %s) = %u", n, s, e);
    if (A(3)) wr64(A(3), e ? 0 : r);
    wsa_err(w, e);
    return e;
}
static uint64_t ws_GetAddrInfoW(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[300], s[64]; uint64_t r = 0; uint32_t e;
    wnarrow(A(0), n, sizeof n); wnarrow(A(1), s, sizeof s);
    e = ai_build(w, A(0) ? n : NULL, s, A(2), 0, 1, &r);
    NLOG("net: GetAddrInfoW(%s, %s) = %u", n, s, e);
    if (A(3)) wr64(A(3), e ? 0 : r);
    wsa_err(w, e);
    return e;
}
/* GetAddrInfoExW(name, service, namespace, nsid, hints, *result, timeout, ov, routine, *cancel): answered at once */
static uint64_t ws_GetAddrInfoExW(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[300], s[64]; uint64_t r = 0; uint32_t e;
    wnarrow(A(0), n, sizeof n); wnarrow(A(1), s, sizeof s);
    e = ai_build(w, A(0) ? n : NULL, s, A(4), 1, 1, &r);
    NLOG("net: GetAddrInfoExW(%s, %s) = %u%s", n, s, e, A(7) ? " (overlapped)" : "");
    if (A(5)) wr64(A(5), e ? 0 : r);
    if (A(9)) wr64(A(9), 0);
    if (A(7)) {                                                        /* overlapped: done now, the event or routine says so */
        wr64(A(7), e); wr64(A(7) + 8, 0);
        if (rd64(A(7) + 24)) hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)rd64(A(7) + 24));
        if (A(8)) { uint64_t b[3] = { e, 0, A(7) }; call64(w, A(8), 3, b); }
    }
    wsa_err(w, e);
    return e;
}
static uint64_t ws_GetAddrInfoExOverlappedResult(qwin *w, x64cpu *c, uint64_t *a) { return A(0) ? rd64(A(0)) : 87; }
static uint64_t ws_freeaddrinfo(qwin *w, x64cpu *c, uint64_t *a) { ai_free(w, A(0), 0); return 0; }
static uint64_t ws_FreeAddrInfoExW(qwin *w, x64cpu *c, uint64_t *a) { ai_free(w, A(0), 1); return 0; }
/* gethostbyname: hostent (x64) = { char *name; char **aliases; short type, length; char **addrs } */
static uint64_t ws_gethostbyname(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint32_t he;
    char n[300]; uint32_t ip[8]; int k, i;
    rdstr(A(0), n, sizeof n);
    if ((k = resolve4(n, ip, 8)) <= 0) { wsa_err(w, 11001); return 0; }
    if (!he) he = tmp32(w, 32 + 8 * 10 + 4 * 8 + 300);
    {   uint32_t al = he + 32, ad = al + 8, ips = ad + 72, nm = ips + 32;
        wr64(he, nm); wr64(he + 8, al); wr32(he + 16, 2 | 4u << 16); wr64(he + 24, ad);
        wr64(al, 0);
        for (i = 0; i < k; i++) { wr64(ad + (uint32_t)i * 8u, ips + (uint32_t)i * 4u); x64_write_mem(&g_cur->c, ips + (uint32_t)i * 4u, (const uint8_t[4]){ (uint8_t)(ip[i] >> 24), (uint8_t)(ip[i] >> 16), (uint8_t)(ip[i] >> 8), (uint8_t)ip[i] }, 4); }
        wr64(ad + (uint32_t)k * 8u, 0);
        x64_write_mem(&g_cur->c, nm, n, (unsigned)strlen(n) + 1);
    }
    return he;
}
static uint64_t ws_gethostname(qwin *w, x64cpu *c, uint64_t *a) { const char *h = "qrx"; if ((int)A(1) < 4) { wsa_err(w, 10014); return 0xFFFFFFFFull; } x64_write_mem(&g_cur->c, A(0), h, 4); return 0; }
static uint64_t ws_GetHostNameW(qwin *w, x64cpu *c, uint64_t *a) { if ((int)A(1) < 4) { wsa_err(w, 10014); return 0xFFFFFFFFull; } x64_write_mem(&g_cur->c, A(0), (const uint8_t[8]){ 'q', 0, 'r', 0, 'x', 0, 0, 0 }, 8); return 0; }
/* inet_pton(family, string, out), inet_ntop(family, addr, out, size) */
static uint64_t ws_inet_pton(qwin *w, x64cpu *c, uint64_t *a)
{
    char s[64]; uint8_t b[16];
    rdstr(A(1), s, sizeof s);
    if ((int)A(0) == 2) { if (inet_pton(AF_INET, s, b) != 1) return 0; x64_write_mem(&g_cur->c, A(2), b, 4); return 1; }
    if ((int)A(0) == 23) { if (inet_pton(AF_INET6, s, b) != 1) return 0; x64_write_mem(&g_cur->c, A(2), b, 16); return 1; }
    wsa_err(w, 10047); return 0xFFFFFFFFull;
}
static uint64_t ws_InetPtonW(qwin *w, x64cpu *c, uint64_t *a)
{
    char s[64]; uint8_t b[16];
    wnarrow(A(1), s, sizeof s);
    if ((int)A(0) == 2) { if (inet_pton(AF_INET, s, b) != 1) return 0; x64_write_mem(&g_cur->c, A(2), b, 4); return 1; }
    if ((int)A(0) == 23) { if (inet_pton(AF_INET6, s, b) != 1) return 0; x64_write_mem(&g_cur->c, A(2), b, 16); return 1; }
    wsa_err(w, 10047); return 0xFFFFFFFFull;
}
static uint64_t ws_inet_ntop(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t b[16]; char s[64];
    x64_read_mem(&g_cur->c, A(1), b, (int)A(0) == 23 ? 16u : 4u);
    if (!inet_ntop((int)A(0) == 23 ? AF_INET6 : AF_INET, b, s, sizeof s) || strlen(s) + 1 > A(3)) { wsa_err(w, 10022); return 0; }
    x64_write_mem(&g_cur->c, A(2), s, (unsigned)strlen(s) + 1);
    return A(2);
}
static uint64_t ws_InetNtopW(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t b[16]; char s[64]; uint32_t i;
    x64_read_mem(&g_cur->c, A(1), b, (int)A(0) == 23 ? 16u : 4u);
    if (!inet_ntop((int)A(0) == 23 ? AF_INET6 : AF_INET, b, s, sizeof s) || strlen(s) + 1 > A(3)) { wsa_err(w, 10022); return 0; }
    for (i = 0; i <= strlen(s); i++) x64_write_mem(&g_cur->c, A(2) + i * 2u, (const uint8_t[2]){ (uint8_t)s[i], 0 }, 2);
    return A(2);
}
/* WSAAddressToStringW(sockaddr, len, info, out, *outlen) */
static uint64_t ws_WSAAddressToStringW(qwin *w, x64cpu *c, uint64_t *a)
{
    struct sockaddr_storage ss; socklen_t sl; char h[64], s[80]; uint32_t i, L;
    if (!sa_from_guest(A(0), (int)A(1), &ss, &sl)) { wsa_err(w, 10022); return 0xFFFFFFFFull; }
    if (ss.ss_family == AF_INET) { inet_ntop(AF_INET, &((struct sockaddr_in *)&ss)->sin_addr, h, sizeof h); if (((struct sockaddr_in *)&ss)->sin_port) snprintf(s, sizeof s, "%s:%u", h, ntohs(((struct sockaddr_in *)&ss)->sin_port)); else snprintf(s, sizeof s, "%s", h); }
    else { inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&ss)->sin6_addr, h, sizeof h); if (((struct sockaddr_in6 *)&ss)->sin6_port) snprintf(s, sizeof s, "[%s]:%u", h, ntohs(((struct sockaddr_in6 *)&ss)->sin6_port)); else snprintf(s, sizeof s, "%s", h); }
    L = (uint32_t)strlen(s) + 1;
    if (rd32(A(4)) < L) { wr32(A(4), L); wsa_err(w, 10014); return 0xFFFFFFFFull; }
    for (i = 0; i < L; i++) x64_write_mem(&g_cur->c, A(3) + i * 2u, (const uint8_t[2]){ (uint8_t)s[i], 0 }, 2);
    wr32(A(4), L);
    return 0;
}
/* WSAStringToAddressW(string, family, info, sockaddr, *len) */
static uint64_t ws_WSAStringToAddressW(qwin *w, x64cpu *c, uint64_t *a)
{
    char s[80], *col; uint8_t b[16]; int port = 0;
    wnarrow(A(0), s, sizeof s);
    if ((int)A(1) == 2) {
        if ((col = strchr(s, ':'))) { *col = 0; port = atoi(col + 1); }
        if (inet_pton(AF_INET, s, b) != 1 || rd32(A(4)) < 16) { wsa_err(w, 10022); return 0xFFFFFFFFull; }
        x64_write_mem(&g_cur->c, A(3), (const uint8_t[16]){ 2, 0, (uint8_t)(port >> 8), (uint8_t)port, b[0], b[1], b[2], b[3] }, 16);
        wr32(A(4), 16);
        return 0;
    }
    if ((int)A(1) == 23) {
        char *p = s;
        if (*p == '[') { p++; if ((col = strchr(p, ']'))) { *col = 0; if (col[1] == ':') port = atoi(col + 2); } }
        if (inet_pton(AF_INET6, p, b) != 1 || rd32(A(4)) < 28) { wsa_err(w, 10022); return 0xFFFFFFFFull; }
        {   uint8_t o[28] = { 23, 0, (uint8_t)(port >> 8), (uint8_t)port }; memcpy(o + 8, b, 16); x64_write_mem(&g_cur->c, A(3), o, 28); }
        wr32(A(4), 28);
        return 0;
    }
    wsa_err(w, 10047);
    return 0xFFFFFFFFull;
}
static uint64_t ws_WSAStartup(qwin *w, x64cpu *c, uint64_t *a)
{   /* WSADATA (x64): version, highversion, maxsockets, maxudpdg, vendorinfo ptr, description[257], status[129] */
    uint32_t i;
    if (A(1)) {
        for (i = 0; i < 408; i += 4) wr32(A(1) + i, 0);
        wr32(A(1), 0x02020202u); wr32(A(1) + 4, 0); wr64(A(1) + 8, 0);
        x64_write_mem(&g_cur->c, A(1) + 16, "WinSock 2.0", 12);
        x64_write_mem(&g_cur->c, A(1) + 16 + 257, "Running", 8);
    }
    return 0;
}
static uint64_t ws_WSACleanup(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t ws_WSAGetLastError(qwin *w, x64cpu *c, uint64_t *a) { return w->net_error ? w->net_error : w->last_error; }
static uint64_t ws_WSASetLastError(qwin *w, x64cpu *c, uint64_t *a) { wsa_err(w, (uint32_t)A(0)); return 0; }
/* WSALookupServiceBeginW: the network-location query (Chromium's connection type) finds nothing to list,
   which reads as "unknown", not as offline */
static uint64_t ws_WSALookupServiceBeginW(qwin *w, x64cpu *c, uint64_t *a) { wsa_err(w, 10108); return 0xFFFFFFFFull; }
static uint64_t ws_WSALookupServiceNextW(qwin *w, x64cpu *c, uint64_t *a) { wsa_err(w, 10110); return 0xFFFFFFFFull; }
static uint64_t ws_WSALookupServiceEnd(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t ws_ntohs(qwin *w, x64cpu *c, uint64_t *a) { return (A(0) & 0xFF) << 8 | (A(0) >> 8 & 0xFF); }
static uint64_t ws_ntohl(qwin *w, x64cpu *c, uint64_t *a) { uint32_t v = (uint32_t)A(0); return v << 24 | (v & 0xFF00u) << 8 | (v >> 8 & 0xFF00u) | v >> 24; }
/* GetAdaptersAddresses(family, flags, reserved, buffer, *size): one Ethernet adapter that is up, 10.0.2.15/24
 * with gateway 10.0.2.2 and DNS server 10.0.2.3 (the host does the real networking; programs only want to
 * see that there is a network). IPv6 alone: no data.
 * IP_ADAPTER_ADDRESSES (x64, 448 bytes): Length 0, IfIndex 4, Next 8, AdapterName 16, FirstUnicastAddress 24,
 * FirstAnycast 32, FirstMulticast 40, FirstDnsServer 48, DnsSuffix 56, Description 64, FriendlyName 72,
 * PhysicalAddress 80, PhysicalAddressLength 88, Flags 92, Mtu 96, IfType 100, OperStatus 104, Ipv6IfIndex 108,
 * ZoneIndices 112, FirstPrefix 176, TransmitLinkSpeed 184, ReceiveLinkSpeed 192, FirstWinsServer 200,
 * FirstGateway 208, Ipv4Metric 216, Ipv6Metric 220, Luid 224, Dhcpv4Server 232, CompartmentId 248,
 * NetworkGuid 252, ConnectionType 268, TunnelType 272, Dhcpv6Server 280, Dhcpv6ClientDuid 296, ... 448.
 * Unicast entry (64): Length 0, Flags 4, Next 8, Address {sockaddr* 16, length 24}, PrefixOrigin 32,
 * SuffixOrigin 36, DadState 40, ValidLifetime 44, PreferredLifetime 48, LeaseLifetime 52, OnLinkPrefixLength 56.
 * DNS server and gateway entries (32): Length 0, Next 8, Address 16. */
#define GAA_SIZE 1024u
static void gaa_wstr(uint64_t p, const char *s) { for (;; p += 2, s++) { wr32(p, 0); x64_write_mem(&g_cur->c, p, (const uint8_t[2]){ (uint8_t)*s, 0 }, 2); if (!*s) break; } }
static uint64_t ip_GetAdaptersAddresses(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t p = A(3);
    uint32_t i;
    if (!A(4)) return 87;
    if ((uint32_t)A(0) == 23) { wr32(A(4), 0); return 232; }   /* AF_INET6 only: none */
    if (!p || rd32(A(4)) < GAA_SIZE) { wr32(A(4), GAA_SIZE); return 111; }   /* ERROR_BUFFER_OVERFLOW */
    for (i = 0; i < GAA_SIZE; i += 8) wr64(p + i, 0);
    uint64_t uni = p + 448, gw = uni + 64, dns = gw + 32, sa = dns + 32, name = sa + 48, wdesc = name + 48, wfriendly = wdesc + 64, wsuffix = wfriendly + 32;
    static const uint8_t ip[3][4] = { { 10, 0, 2, 15 }, { 10, 0, 2, 2 }, { 10, 0, 2, 3 } };
    for (i = 0; i < 3; i++) x64_write_mem(c, sa + i * 16u, (const uint8_t[8]){ 2, 0, 0, 0, ip[i][0], ip[i][1], ip[i][2], ip[i][3] }, 8);
    x64_write_mem(c, name, "{4D36E972-E325-11CE-BFC1-08002BE10318}", 39);
    gaa_wstr(wdesc, "QRX Ethernet Adapter"); gaa_wstr(wfriendly, "Ethernet"); gaa_wstr(wsuffix, "");
    wr32(p, 448); wr32(p + 4, 1);
    wr64(p + 16, name); wr64(p + 24, uni); wr64(p + 48, dns);
    wr64(p + 56, wsuffix); wr64(p + 64, wdesc); wr64(p + 72, wfriendly);
    x64_write_mem(c, p + 80, (const uint8_t[6]){ 0x02, 0x51, 0x52, 0x58, 0x00, 0x01 }, 6); wr32(p + 88, 6);
    wr32(p + 92, 0x80 | 0x01 | 0x04);                    /* IPV4_ENABLED, DDNS_ENABLED, DHCP_ENABLED */
    wr32(p + 96, 1500); wr32(p + 100, 6); wr32(p + 104, 1);   /* MTU, IF_TYPE_ETHERNET_CSMACD, IfOperStatusUp */
    for (i = 0; i < 16; i++) wr32(p + 112 + i * 4u, 1);
    wr64(p + 184, 1000000000ull); wr64(p + 192, 1000000000ull);
    wr64(p + 208, gw); wr32(p + 216, 25);
    wr64(p + 224, (uint64_t)6 << 48 | 1);                   /* LUID: Ethernet, index 1 */
    wr32(p + 248, 1); wr32(p + 268, 1);                      /* compartment 1, NET_IF_CONNECTION_DEDICATED */
    x64_write_mem(c, p + 252, (const uint8_t[16]){ 0x51, 0x52, 0x58, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, 16);
    wr32(uni, 64); wr64(uni + 16, sa); wr32(uni + 24, 16);
    wr32(uni + 32, 3); wr32(uni + 36, 3); wr32(uni + 40, 4);   /* DHCP, DHCP, IpDadStatePreferred */
    wr32(uni + 44, 0xFFFFFFFFu); wr32(uni + 48, 0xFFFFFFFFu); wr32(uni + 52, 86400); wr32(uni + 56, 24);
    wr32(gw, 32); wr64(gw + 16, sa + 16); wr32(gw + 24, 16);
    wr32(dns, 32); wr64(dns + 16, sa + 32); wr32(dns + 24, 16);
    wr32(A(4), GAA_SIZE);
    return 0;
}
static uint64_t ip_NotifyAddrChange(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) { wr64(A(0), 0); return 997; } return 0; }   /* overlapped: never changes */
#else
static int ns_cancel_io(qwin *w, uint64_t h, uint64_t ov) { return 0; }
static int ns_set_skip(uint64_t h, int on) { return 0; }
#endif /* QRX_NET64 */

/* ---- RegisterWaitForSingleObject(*wait, handle, callback, context, ms, flags): a thread of its own runs the
 * stub "rwait.loop", which waits like WaitForSingleObject and then calls callback(context, timed_out) with
 * the stub as the return address, so the wait starts again (WT_EXECUTEONLYONCE 8: once).
 * A wait handle carries a sequence number besides its slot: Chromium's ObjectWatcher unregisters a fired
 * once-only wait only later, and by then the slot may hold a new wait (of the next read on a socket),
 * which a slot-only handle would cancel - the read is then never watched again and the connection stalls */
#define RW_MAX 256
#define RW_BASE 0x73000000ull
static struct { int used, cancelled, in_cb; uint64_t h, cb, ctx, rsp0, wh; uint32_t ms, flags, tid; uint64_t due; } g_rw[RW_MAX];
static uint64_t g_rw_stub; static uint32_t g_rw_seq, g_rw_next;
static t64 *new_thread(qwin *w, uint64_t start, uint64_t param, uint32_t stack_size, int main_thread);
static uint64_t rw_loop(qwin *w, x64cpu *c, uint64_t *a)
{
    int i, ready;
    for (i = 0; i < RW_MAX && !(g_rw[i].used && g_rw[i].tid == g_cur->tid); i++) ;
    if (i == RW_MAX) return 0;
    if (g_rw[i].in_cb) { g_rw[i].in_cb = 0; c->r[X64_RSP] = g_rw[i].rsp0; if (g_rw[i].flags & 8) g_rw[i].cancelled = 1; }
    else if (!g_rw[i].rsp0) g_rw[i].rsp0 = c->r[X64_RSP];
    if (g_rw[i].cancelled) { g_rw[i].used = 0; return 0; }              /* back to the thread's start: it ends */
    ready = handle_ready(w, g_rw[i].h, 1);
    if (!ready) {
        if (!g_rw[i].due) g_rw[i].due = g_rw[i].ms == 0xFFFFFFFFu ? ~0ull : now_ms() + g_rw[i].ms;
        if (g_rw[i].due == ~0ull || now_ms() < g_rw[i].due) { g_cur->wake_ms = g_rw[i].due; return block_again(c); }
    }
    g_cur->wake_ms = 0;
    g_rw[i].due = 0;
    g_rw[i].in_cb = 1;
    {   uint64_t sp = (g_rw[i].rsp0 - 0x30) & ~15ull;
        sp -= 8; wr64(sp, g_rw_stub);
        c->r[X64_RSP] = sp;
        c->r[X64_RCX] = g_rw[i].ctx; c->r[X64_RDX] = ready ? 0 : 1;
        c->eip = g_rw[i].cb;
    }
    return 0;
}
static uint64_t k_RegisterWaitForSingleObject(qwin *w, x64cpu *c, uint64_t *a)
{
    int i, k;
    t64 *t;
    for (k = 0; k < RW_MAX && g_rw[(g_rw_next + k) % RW_MAX].used; k++) ;   /* round robin: a slot rests a while */
    if (k == RW_MAX) { w->last_error = 8; return 0; }
    i = (int)((g_rw_next + k) % RW_MAX); g_rw_next = (uint32_t)i + 1;
    if (!g_rw_stub) g_rw_stub = stub_fn(w, "rwait.loop", rw_loop);
    memset(&g_rw[i], 0, sizeof g_rw[i]);
    g_rw[i].used = 1; g_rw[i].h = A(1); g_rw[i].cb = A(2); g_rw[i].ctx = A(3); g_rw[i].ms = (uint32_t)A(4); g_rw[i].flags = (uint32_t)A(5);
    t = new_thread(w, g_rw_stub, 0, 256 * 1024, 0);
    if (!t) { g_rw[i].used = 0; w->last_error = 8; return 0; }
    g_rw[i].tid = t->tid;
    g_rw[i].wh = RW_BASE + (((uint64_t)(++g_rw_seq & 0xFFF) * RW_MAX + (uint64_t)i) * 4u);
    wr64(A(0), g_rw[i].wh);
    return 1;
}
static uint64_t k_UnregisterWaitEx(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t i = (A(0) - RW_BASE) / 4u % RW_MAX;
    if (A(0) < RW_BASE || A(0) >= RW_BASE + 0x1000ull * RW_MAX * 4u || (A(0) & 3)) { w->last_error = 6; return 0; }
    if (g_rw[i].used && g_rw[i].wh == A(0)) g_rw[i].cancelled = 1;       /* else: a once-only wait that is over */
    if (A(1) && A(1) != ~0ull) hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)A(1));
    return 1;
}
static uint64_t k_UnregisterWait(qwin *w, x64cpu *c, uint64_t *a) { return k_UnregisterWaitEx(w, c, a); }
