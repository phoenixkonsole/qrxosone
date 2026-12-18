/* QRX OS One - qrx-x64: pipes and Unix sockets inside the emulator (F_LOOP), included by qrx64linux.c.
 *
 * On QRX OS One 64 (AROS) there are no Unix sockets and a host pipe can block the whole emulator, yet
 * desktop programs live on them (Chromium's Mojo: socketpair and descriptors passed with SCM_RIGHTS;
 * GLib: wakeup pipes; the process singleton: bind/listen/connect on a path). Here they are buffers
 * between the guest's own descriptors:
 *   pipe/pipe2, socketpair (stream, seqpacket, datagram), socket(AF_UNIX) with bind/listen/connect/
 *   accept on paths (abstract ones too), read/write, sendmsg/recvmsg with SCM_RIGHTS (the descriptors
 *   travel as copies of the guest's files), SO_PASSCRED (recvmsg adds SCM_CREDENTIALS with the sender's
 *   pid: Chromium's zygote learns its children's pids so), shutdown, EOF and EPIPE, poll/epoll,
 *   FIONREAD, SO_PEERCRED.
 * Always on AROS; on other hosts with QRX64_LOOPBACK=1 (to test it). */
typedef struct lrec { uint8_t *data; size_t len, off; int nfd, pid; l64file *fds; struct lrec *next; } lrec;
static int g_loop_from;                                      /* the sender's pid of what loop_recv took last */
typedef struct lchan { lrec *head, *tail; size_t bytes; int readers, writers; } lchan;
typedef struct lend {
    int refs, type, listening, rshut, wshut;                 /* type: 1 stream, 2 dgram, 5 seqpacket, 0 a pipe end */
    lchan *rx, *tx;
    char path[112]; int pathlen;
    struct lend *backlog[64]; int nb;
} lend;
static int lend_is_sock(const struct lend *e) { return e->type != 0; }
static int loop_on(void)
{
#ifdef __AROS__
    return 1;
#else
    static int on = -1;
    if (on < 0) { const char *e = getenv("QRX64_LOOPBACK"); on = e && *e && strcmp(e, "0"); }
    return on;
#endif
}
static lend *g_listen[256]; static int g_nlisten;
static void lchan_free(lchan *c)
{
    while (c->head) { lrec *r = c->head; int i; c->head = r->next; for (i = 0; i < r->nfd; i++) fclose_(&r->fds[i]); free(r->fds); free(r->data); free(r); }
    free(c);
}
static void lchan_drop(lchan *c, int reader)
{
    if (!c) return;
    if (reader) c->readers--; else c->writers--;
    if (c->readers <= 0 && c->writers <= 0) lchan_free(c);
}
static void lend_ref(lend *e) { e->refs++; }
static lend *lend_new(int type) { lend *e = (lend *)calloc(1, sizeof *e); if (e) { e->refs = 1; e->type = type; } return e; }
static void lend_drop(lend *e)
{
    int i;
    if (!e || --e->refs > 0) return;
    if (e->rx && !e->rshut) lchan_drop(e->rx, 1);
    if (e->tx && !e->wshut) lchan_drop(e->tx, 0);
    for (i = 0; i < e->nb; i++) lend_drop(e->backlog[i]);
    for (i = 0; i < g_nlisten; i++) if (g_listen[i] == e) { g_listen[i] = g_listen[--g_nlisten]; break; }
    free(e);
}
static lchan *lchan_new(void) { lchan *c = (lchan *)calloc(1, sizeof *c); if (c) { c->readers = 1; c->writers = 1; } return c; }
/* two connected ends */
static int lend_pair(int type, lend **a, lend **b)
{
    lchan *ab = lchan_new(), *ba = lchan_new();
    *a = lend_new(type); *b = lend_new(type);
    if (!ab || !ba || !*a || !*b) { free(ab); free(ba); free(*a); free(*b); return 0; }
    (*a)->tx = ab; (*b)->rx = ab; (*b)->tx = ba; (*a)->rx = ba;
    return 1;
}
static void loop_install(l64file *f, lend *e, int sock, uint64_t flags)
{
    memset(f, 0, sizeof *f);
    f->kind = F_LOOP; f->loop = e; f->sock = sock; f->hfd = -1; f->acc = 2;
    f->nonblock = (flags & 04000) != 0; f->cloexec = (flags & 02000000) != 0;
}
static short loop_ready(l64file *f, short ev)
{
    lend *e = f->loop; short r = 0;
    if (!e) return POLLNVAL;
    if (e->listening) return e->nb ? (ev & POLLIN) : 0;
    if (e->rx && !e->rshut) { if (e->rx->head) r |= POLLIN; else if (e->rx->writers <= 0) r |= POLLIN | POLLHUP; }
    if (e->tx && !e->wshut) { if (e->tx->readers > 0) r |= POLLOUT; else r |= POLLERR | POLLHUP; }
    if (!e->rx && !e->tx && e->type) r |= POLLOUT;               /* an unconnected socket */
    return (short)(r & (ev | POLLERR | POLLHUP));
}
static uint64_t loop_wait(l64proc *p, l64file *f)
{
    if (f->nonblock) return NEG(L_EAGAIN);
    p->cur->deadline = now_ns(1) + 50000000u;                   /* a writer kicks the waiters; look again anyway */
    return block_io(p->cur);
}
/* send: the bytes of iovecs (guest), and descriptors to pass along */
static uint64_t loop_send(l64proc *p, l64file *f, const uint8_t *data, size_t n, l64file *fds, int nfd)
{
    lend *e = f->loop;
    lrec *r;
    if (!e || !e->tx || e->wshut) { int i; for (i = 0; i < nfd; i++) fclose_(&fds[i]); free(fds); return NEG(e && e->type ? L_ENOTCONN : L_EBADF); }
    if (e->tx->readers <= 0) { int i; for (i = 0; i < nfd; i++) fclose_(&fds[i]); free(fds); return NEG(L_EPIPE); }
    if (!(r = (lrec *)calloc(1, sizeof *r)) || !(r->data = (uint8_t *)malloc(n ? n : 1))) { free(r); return NEG(L_ENOMEM); }
    memcpy(r->data, data, n); r->len = n; r->fds = fds; r->nfd = nfd; r->pid = p->pid;
    if (e->tx->tail) e->tx->tail->next = r; else e->tx->head = r;
    e->tx->tail = r; e->tx->bytes += n;
    kick_io(p);
    return n;
}
/* receive up to n bytes into out; the first record's descriptors into *fds (the caller installs them) */
static uint64_t loop_recv(l64proc *p, l64file *f, uint8_t *out, size_t n, l64file **fds, int *nfd, int peek, int *trunc)
{
    lend *e = f->loop;
    lchan *c;
    size_t got = 0;
    *fds = NULL; *nfd = 0; if (trunc) *trunc = 0;
    if (!e || !e->rx) return NEG(e && e->type ? L_ENOTCONN : L_EBADF);
    c = e->rx;
    if (!c->head) return c->writers <= 0 || e->rshut ? 0 : loop_wait(p, f);
    if (e->type == 2 || e->type == 5) {                          /* one record a read */
        lrec *r = c->head;
        g_loop_from = r->pid;
        size_t k = r->len - r->off < n ? r->len - r->off : n;
        memcpy(out, r->data + r->off, k); got = k;
        if (trunc && k < r->len - r->off) *trunc = 1;
        if (!peek) { *fds = r->fds; *nfd = r->nfd; r->fds = NULL; r->nfd = 0; c->head = r->next; if (!c->head) c->tail = NULL; c->bytes -= r->len - r->off; free(r->data); free(r); }
        kick_io(p);
        return got;
    }
    while (c->head && got < n) {                                 /* a stream: across records, but not into one with descriptors */
        lrec *r = c->head;
        g_loop_from = r->pid;
        size_t k;
        if (r->nfd && got) break;
        if (r->nfd && !peek) { *fds = r->fds; *nfd = r->nfd; r->fds = NULL; r->nfd = 0; }
        k = r->len - r->off < n - got ? r->len - r->off : n - got;
        memcpy(out + got, r->data + r->off, k); got += k;
        if (peek) break;
        r->off += k; c->bytes -= k;
        if (r->off == r->len) { c->head = r->next; if (!c->head) c->tail = NULL; free(r->data); free(r); }
    }
    kick_io(p);
    return got;
}
static uint64_t loop_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr)
{
    uint8_t *tmp;
    uint64_t r;
    if (n > (16u << 20)) n = 16u << 20;
    if (!(tmp = (uint8_t *)malloc(n ? (size_t)n : 1))) return NEG(L_ENOMEM);
    if (wr) { x64_read_mem(PCPU(p), buf, tmp, n); r = loop_send(p, f, tmp, (size_t)n, NULL, 0); }
    else {
        l64file *fds; int nfd, i;
        r = loop_recv(p, f, tmp, (size_t)n, &fds, &nfd, 0, NULL);
        for (i = 0; i < nfd; i++) fclose_(&fds[i]);                 /* read() drops passed descriptors, as Linux does */
        free(fds);
        if ((int64_t)r > 0) x64_write_mem(PCPU(p), buf, tmp, r);
    }
    free(tmp);
    return r;
}
static uint64_t loop_msg(l64proc *p, l64file *f, uint64_t msg, uint64_t flags, int send_)
{
    uint64_t iov = x64_rd64(PCPU(p), msg + 16), niov = x64_rd64(PCPU(p), msg + 24), ctl = x64_rd64(PCPU(p), msg + 32), ctllen = x64_rd64(PCPU(p), msg + 40), i, total = 0;
    uint8_t *buf;
    uint64_t r;
    if (niov > 1024) return NEG(L_EMSGSIZE);
    for (i = 0; i < niov; i++) total += x64_rd64(PCPU(p), iov + i * 16 + 8);
    if (total > (16u << 20)) total = 16u << 20;
    if (!(buf = (uint8_t *)malloc(total ? (size_t)total : 1))) return NEG(L_ENOMEM);
    if (send_) {
        l64file *fds = NULL; int nfd = 0;
        uint64_t at = 0;
        for (i = 0; i < niov && at < total; i++) {
            uint64_t base = x64_rd64(PCPU(p), iov + i * 16), len = x64_rd64(PCPU(p), iov + i * 16 + 8);
            if (len > total - at) len = total - at;
            x64_read_mem(PCPU(p), base, buf + at, len); at += len;
        }
        if (ctl && ctllen >= 16 && x64_rd32(PCPU(p), ctl + 8) == 1 && x64_rd32(PCPU(p), ctl + 12) == 1) {   /* SCM_RIGHTS */
            uint64_t clen = x64_rd64(PCPU(p), ctl);
            int k, n = clen > 16 ? (int)((clen - 16) / 4) : 0;
            if (n > 64) n = 64;
            if (n && (fds = (l64file *)calloc((size_t)n, sizeof *fds))) {
                for (k = 0; k < n; k++) { l64file *x = fget(p, x64_rd32(PCPU(p), ctl + 16 + 4 * (uint64_t)k)); if (x) { fd_clone(&fds[nfd], x); nfd++; } }
            }
        }
        r = loop_send(p, f, buf, (size_t)total, fds, nfd);
    } else {
        l64file *fds; int nfd, trunc, k;
        uint64_t left, outctl = 0;
        r = loop_recv(p, f, buf, (size_t)total, &fds, &nfd, (flags & 2) != 0, &trunc);
        if ((int64_t)r >= 0 && r != LX_BLOCK) {
            left = r;
            for (i = 0; i < niov && left; i++) {
                uint64_t base = x64_rd64(PCPU(p), iov + i * 16), len = x64_rd64(PCPU(p), iov + i * 16 + 8), m = len < left ? len : left;
                x64_write_mem(PCPU(p), base, buf + (r - left), m); left -= m;
            }
            if (nfd && ctl && ctllen >= 16 + 4 * (uint64_t)nfd) {
                x64_wr64(PCPU(p), ctl, 16 + 4 * (uint64_t)nfd); x64_wr32(PCPU(p), ctl + 8, 1); x64_wr32(PCPU(p), ctl + 12, 1);
                for (k = 0; k < nfd; k++) {
                    int g = falloc(p, 0);
                    if (g < 0) { fclose_(&fds[k]); g = -1; }
                    else { p->fd[g] = fds[k]; p->fd[g].cloexec = (flags & 0x40000000) != 0; }   /* MSG_CMSG_CLOEXEC */
                    x64_wr32(PCPU(p), ctl + 16 + 4 * (uint64_t)k, (uint32_t)g);
                }
                outctl = (16 + 4 * (uint64_t)nfd + 7) & ~7ull;
            } else for (k = 0; k < nfd; k++) fclose_(&fds[k]);
            free(fds);
            if (f->passcred && ctl && outctl + 32 <= ctllen) {   /* SCM_CREDENTIALS {pid, uid, gid} */
                x64_wr64(PCPU(p), ctl + outctl, 28); x64_wr32(PCPU(p), ctl + outctl + 8, 1); x64_wr32(PCPU(p), ctl + outctl + 12, 2);
                x64_wr32(PCPU(p), ctl + outctl + 16, (uint32_t)g_loop_from); x64_wr32(PCPU(p), ctl + outctl + 20, 0); x64_wr32(PCPU(p), ctl + outctl + 24, 0);
                outctl += 32;
            }
            x64_wr64(PCPU(p), msg + 40, outctl);
            if (x64_rd64(PCPU(p), msg)) x64_wr32(PCPU(p), msg + 8, 0);   /* no peer address */
            x64_wr32(PCPU(p), msg + 48, trunc ? 0x20 : 0);            /* MSG_TRUNC */
        }
    }
    free(buf);
    return r;
}
/* the socket calls of loop sockets; *done = 0: not one of them */
static uint64_t loop_sock(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, int *done)
{
    l64file *f;
    *done = 1;
    if (nr == 41 && a1 == 1) {                                   /* socket(AF_UNIX, type) */
        int fd, ty = (int)(a2 & 0xF);
        lend *e;
        if (ty != 1 && ty != 2 && ty != 5) return NEG(L_EINVAL);
        if ((fd = falloc(p, 0)) < 0) return NEG(L_EMFILE);
        if (!(e = lend_new(ty))) return NEG(L_ENOMEM);
        loop_install(&p->fd[fd], e, 1, a2);
        return (uint64_t)fd;
    }
    if (nr == 53 && a1 == 1) {                                   /* socketpair */
        int fa, fb, ty = (int)(a2 & 0xF);
        lend *x, *y;
        if (ty != 1 && ty != 2 && ty != 5) return NEG(L_EINVAL);
        if ((fa = falloc(p, 0)) < 0) return NEG(L_EMFILE);
        p->fd[fa].kind = F_NULL;
        fb = falloc(p, 0); p->fd[fa].kind = F_FREE;
        if (fb < 0) return NEG(L_EMFILE);
        if (!lend_pair(ty, &x, &y)) return NEG(L_ENOMEM);
        loop_install(&p->fd[fa], x, 1, a2); loop_install(&p->fd[fb], y, 1, a2);
        x64_wr32(PCPU(p), a4, (uint32_t)fa); x64_wr32(PCPU(p), a4 + 4, (uint32_t)fb);
        return 0;
    }
    if (nr == 41 || nr == 53 || !(f = fget(p, a1)) || f->kind != F_LOOP) { *done = 0; return 0; }
    switch (nr) {
    case 49: {                                                   /* bind */
        uint8_t sa[112];
        if (a3 < 3 || a3 > sizeof sa) return NEG(L_EINVAL);
        x64_read_mem(PCPU(p), a2, sa, a3);
        {   int i; for (i = 0; i < g_nlisten; i++) if (g_listen[i]->pathlen == (int)a3 - 2 && !memcmp(g_listen[i]->path, sa + 2, a3 - 2)) return NEG(98); }   /* EADDRINUSE */
        memcpy(f->loop->path, sa + 2, a3 - 2); f->loop->pathlen = (int)a3 - 2;
        if (g_nlisten < 256) g_listen[g_nlisten++] = f->loop;
        return 0; }
    case 50: f->loop->listening = 1; return 0;                   /* listen */
    case 42: {                                                   /* connect */
        uint8_t sa[112]; int i;
        lend *srv = NULL, *x, *y;
        if (a3 < 3 || a3 > sizeof sa) return NEG(L_EINVAL);
        x64_read_mem(PCPU(p), a2, sa, a3);
        if (f->loop->rx || f->loop->tx) return NEG(106);           /* EISCONN */
        for (i = 0; i < g_nlisten; i++) if (g_listen[i]->pathlen == (int)a3 - 2 && !memcmp(g_listen[i]->path, sa + 2, a3 - 2)) srv = g_listen[i];
        if (!srv || !srv->listening) return NEG(sa[2] ? L_ECONNREFUSED : L_ECONNREFUSED);
        if (srv->nb >= 64) return NEG(L_EAGAIN);
        if (!lend_pair(f->loop->type, &x, &y)) return NEG(L_ENOMEM);
        f->loop->rx = x->rx; f->loop->tx = x->tx; x->rx = x->tx = NULL; lend_drop(x);   /* this socket is the one end */
        srv->backlog[srv->nb++] = y;
        kick_io(p);
        return 0; }
    case 43: case 288: {                                         /* accept, accept4 */
        lend *e = f->loop, *n;
        int fd;
        if (!e->listening) return NEG(L_EINVAL);
        if (!e->nb) return loop_wait(p, f);
        if ((fd = falloc(p, 0)) < 0) return NEG(L_EMFILE);
        n = e->backlog[0]; memmove(e->backlog, e->backlog + 1, sizeof(e->backlog[0]) * (size_t)--e->nb);
        loop_install(&p->fd[fd], n, 1, nr == 288 ? a4 : 0);
        if (a2 && a3 && x64_rd32(PCPU(p), a3) >= 2) { uint8_t b[2] = { 1, 0 }; x64_write_mem(PCPU(p), a2, b, 2); x64_wr32(PCPU(p), a3, 2); }
        return (uint64_t)fd; }
    case 44: return loop_rw(p, f, a2, a3, 1);                    /* sendto (a connected one) */
    case 45: { uint64_t r = loop_rw(p, f, a2, a3, 0); if ((int64_t)r >= 0 && a5 && a6) x64_wr32(PCPU(p), a6, 0); return r; }
    case 46: return loop_msg(p, f, a2, a3, 1);
    case 47: return loop_msg(p, f, a2, a3, 0);
    case 48: {                                                   /* shutdown */
        lend *e = f->loop;
        if ((a2 == 0 || a2 == 2) && e->rx && !e->rshut) { e->rshut = 1; lchan_drop(e->rx, 1); }
        if ((a2 == 1 || a2 == 2) && e->tx && !e->wshut) { e->wshut = 1; lchan_drop(e->tx, 0); }
        kick_io(p);
        return 0; }
    case 51: case 52: {                                          /* getsockname, getpeername */
        uint8_t b[112] = { 1, 0 }; uint32_t n = 2;
        if (nr == 51 && f->loop->pathlen) { memcpy(b + 2, f->loop->path, (size_t)f->loop->pathlen); n = 2 + (uint32_t)f->loop->pathlen; }
        if (a2 && a3) { uint32_t room = x64_rd32(PCPU(p), a3); x64_write_mem(PCPU(p), a2, b, n < room ? n : room); x64_wr32(PCPU(p), a3, n); }
        return 0; }
    case 54:
        if (a2 == 1 && a3 == 16 && a4) f->passcred = x64_rd32(PCPU(p), a4) != 0;   /* SO_PASSCRED */
        return 0;
    case 55: {
        uint32_t room = a5 ? x64_rd32(PCPU(p), a5) : 0;
        if (a2 == 1 && a3 == 17 && room >= 12) { x64_wr32(PCPU(p), a4, (uint32_t)p->pid); x64_wr32(PCPU(p), a4 + 4, 0); x64_wr32(PCPU(p), a4 + 8, 0); x64_wr32(PCPU(p), a5, 12); return 0; }
        if (room >= 4) {
            uint32_t v = 0;
            if (a2 == 1 && a3 == 3) v = (uint32_t)f->loop->type;
            else if (a2 == 1 && (a3 == 7 || a3 == 8)) v = 212992;
            else if (a2 == 1 && a3 == 30) v = (uint32_t)f->loop->listening;   /* SO_ACCEPTCONN */
            else if (a2 == 1 && a3 == 16) v = (uint32_t)f->passcred;
            x64_wr32(PCPU(p), a4, v); x64_wr32(PCPU(p), a5, 4);
        }
        return 0; }
    }
    (void)a6;
    *done = 0;
    return 0;
}
