/* QRX OS One - qrx-win64: named pipes inside the process (Chromium's Mojo IPC), included by qrx_win64.c.
 *
 * CreateNamedPipeW makes the server end, CreateFileW("\\.\pipe\...") the client end; both are duplex
 * byte streams. Overlapped ReadFile/WriteFile/ConnectNamedPipe complete the Windows way: the
 * OVERLAPPED gets Internal (NTSTATUS) and InternalHigh (bytes), then a packet goes to the I/O
 * completion port the handle is bound to, or its event is set. A read without data stays pending
 * (STATUS_PENDING) until the other end writes, closes, or CancelIo. Handles 0x75000000 + 4i. */
#define W64_PIPE_BASE 0x75000000u
#define W64_PIPE_MAX 256
#define W64_PIPE_RD 16
typedef struct { uint64_t ov, buf; uint32_t n; } piperd;
typedef struct {
    int used, refs, server, peer, peer_gone, skip_ok;
    char name[160];
    uint8_t *buf; size_t len, cap;                       /* what the other end wrote, not read yet */
    piperd rd[W64_PIPE_RD]; int nrd;                    /* reads waiting for data, in order */
    uint64_t connect_ov; int connect_pending, connected;
} pipeend;
static pipeend *g_pipe;
static int pipe_idx(uint64_t h) { uint64_t i = (h - W64_PIPE_BASE) / 4u; return g_pipe && h >= W64_PIPE_BASE && !(h & 3) && i < W64_PIPE_MAX && g_pipe[i].used ? (int)i : -1; }
static uint32_t nt_to_win32(uint32_t st)
{
    switch (st) {
    case 0: return 0;
    case 0xC000014Bu: return 109;                       /* STATUS_PIPE_BROKEN: ERROR_BROKEN_PIPE */
    case 0xC0000120u: return 995;                       /* STATUS_CANCELLED: ERROR_OPERATION_ABORTED */
    case 0x80000005u: return 234;                       /* STATUS_BUFFER_OVERFLOW: ERROR_MORE_DATA */
    default: return 31;
    }
}
/* an overlapped operation is done: status and bytes into the OVERLAPPED, then the port or the event */
static void ov_complete(qwin *w, uint64_t h, uint64_t ov, uint32_t status, uint32_t bytes, int post)
{
    uint64_t port, key, ev;
    if (!ov) return;
    wr64(ov, status); wr64(ov + 8, bytes);
    ev = rd64(ov + 24);
    if (post && !(ev & 1) && iocp_of_file(h, &port, &key)) { iocp_post_st(port, bytes, key, ov, status); return; }
    if (ev & ~1ull) hle_call(w, "kernel32", "SetEvent", 1, (uint32_t)(ev & ~1ull));
}
/* data in the end's buffer to the reads that wait for it */
static void pipe_feed(qwin *w, int i)
{
    pipeend *p = &g_pipe[i];
    uint64_t h = W64_PIPE_BASE + (uint32_t)i * 4u;
    while (p->nrd && (p->len || p->peer_gone)) {
        piperd r = p->rd[0];
        memmove(p->rd, p->rd + 1, sizeof(piperd) * (size_t)(--p->nrd));
        if (!p->len) { ov_complete(w, h, r.ov, 0xC000014Bu, 0, 1); continue; }
        {   uint32_t n = r.n < p->len ? r.n : (uint32_t)p->len;
            x64_write_mem(&g_cur->c, r.buf, p->buf, n);
            memmove(p->buf, p->buf + n, p->len - n); p->len -= n;
            ov_complete(w, h, r.ov, 0, n, 1); }
    }
}
static int pipe_new(qwin *w, const char *name, int server)
{
    int i;
    if (!g_pipe) g_pipe = calloc(W64_PIPE_MAX, sizeof *g_pipe);
    for (i = 0; i < W64_PIPE_MAX && g_pipe[i].used; i++) ;
    if (i == W64_PIPE_MAX) return -1;
    memset(&g_pipe[i], 0, sizeof g_pipe[i]);
    g_pipe[i].used = 1; g_pipe[i].refs = 1; g_pipe[i].server = server; g_pipe[i].peer = -1;
    snprintf(g_pipe[i].name, sizeof g_pipe[i].name, "%s", name);
    return i;
}
static void pipe_name(uint64_t p, char *out, size_t max)
{
    wchar16 t[200]; size_t k;
    rdwstr(p, t, 200); w2a(out, t, (int)max);
    for (k = 0; out[k]; k++) out[k] = (char)tolower((unsigned char)out[k]);
}
static int is_pipe_path(const char *n) { return !strncmp(n, "\\\\.\\pipe\\", 9) || !strncmp(n, "\\\\?\\pipe\\", 9); }

/* CreateNamedPipeW(name, openMode, pipeMode, instances, outSize, inSize, timeout, security) */
static uint64_t p_CreateNamedPipeW(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[200];
    int i;
    pipe_name(A(0), n, sizeof n);
    if (!is_pipe_path(n) || (i = pipe_new(w, n + 9, 1)) < 0) { w->last_error = 123; return ~0ull; }
    if (w->verbose) qw_log(w, "CreateNamedPipe(%s) = %x", n, W64_PIPE_BASE + (uint32_t)i * 4u);
    w->last_error = 0;
    return W64_PIPE_BASE + (uint32_t)i * 4u;
}
/* the client end of a pipe: CreateFileW on \\.\pipe\name (from k_CreateFileW) */
static uint64_t pipe_open(qwin *w, const char *n)
{
    int s, cl;
    for (s = 0; g_pipe && s < W64_PIPE_MAX; s++) if (g_pipe[s].used && g_pipe[s].server && g_pipe[s].peer < 0 && !strcmp(g_pipe[s].name, n + 9)) break;
    if (!g_pipe || s == W64_PIPE_MAX) { w->last_error = 2; return ~0ull; }
    if ((cl = pipe_new(w, n + 9, 0)) < 0) { w->last_error = 4; return ~0ull; }
    g_pipe[cl].peer = s; g_pipe[s].peer = cl;
    g_pipe[cl].connected = g_pipe[s].connected = 1;
    if (g_pipe[s].connect_pending) { g_pipe[s].connect_pending = 0; ov_complete(w, W64_PIPE_BASE + (uint32_t)s * 4u, g_pipe[s].connect_ov, 0, 0, 1); }
    if (w->verbose) qw_log(w, "CreateFile(pipe %s) = %x, server %x", n, W64_PIPE_BASE + (uint32_t)cl * 4u, W64_PIPE_BASE + (uint32_t)s * 4u);
    w->last_error = 0;
    return W64_PIPE_BASE + (uint32_t)cl * 4u;
}
static uint64_t p_ConnectNamedPipe(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = pipe_idx(A(0));
    if (i < 0) { w->last_error = 6; return 0; }
    if (g_pipe[i].connected) { w->last_error = 535; return 0; }      /* ERROR_PIPE_CONNECTED */
    if (A(1)) { wr64(A(1), 0x103); g_pipe[i].connect_ov = A(1); g_pipe[i].connect_pending = 1; w->last_error = 997; return 0; }
    if (g_depth) { w->last_error = 535; return 0; }
    return block_again(c);
}
static uint64_t p_DisconnectNamedPipe(qwin *w, x64cpu *c, uint64_t *a) { return pipe_idx(A(0)) >= 0; }
static uint64_t p_WaitNamedPipeW(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[200]; int s;
    pipe_name(A(0), n, sizeof n);
    for (s = 0; g_pipe && s < W64_PIPE_MAX; s++) if (g_pipe[s].used && g_pipe[s].server && g_pipe[s].peer < 0 && is_pipe_path(n) && !strcmp(g_pipe[s].name, n + 9)) return 1;
    w->last_error = 2;
    return 0;
}
static uint64_t pipe_write(qwin *w, x64cpu *c, int i, uint64_t buf, uint32_t n, uint64_t written, uint64_t ov)
{
    if (g_iotrace > 0) qw_log(w, "io: write pipe %x %u bytes ov %llx", W64_PIPE_BASE + (uint32_t)i * 4u, n, (unsigned long long)ov);
    pipeend *p = &g_pipe[i];
    uint64_t h = W64_PIPE_BASE + (uint32_t)i * 4u;
    pipeend *q;
    if (p->peer < 0 || p->peer_gone) { w->last_error = p->peer_gone ? 232 : 233; return 0; }   /* ERROR_NO_DATA / PIPE_NOT_CONNECTED */
    q = &g_pipe[p->peer];
    if (q->len + n > q->cap) { q->cap = (q->len + n) * 2 + 4096; q->buf = realloc(q->buf, q->cap); }
    x64_read_mem(c, buf, q->buf + q->len, n);
    q->len += n;
    if (written) wr32(written, n);
    if (ov) ov_complete(w, h, ov, 0, n, !p->skip_ok);
    pipe_feed(w, p->peer);
    return 1;
}
static uint64_t pipe_read(qwin *w, x64cpu *c, int i, uint64_t buf, uint32_t n, uint64_t nread, uint64_t ov)
{
    if (g_iotrace > 0) qw_log(w, "io: read pipe %x up to %u ov %llx (%u there)", W64_PIPE_BASE + (uint32_t)i * 4u, n, (unsigned long long)ov, (unsigned)g_pipe[i].len);
    pipeend *p = &g_pipe[i];
    uint64_t h = W64_PIPE_BASE + (uint32_t)i * 4u;
    if (nread) wr32(nread, 0);
    if (p->len && !p->nrd) {                                           /* data there: at once */
        uint32_t k = n < p->len ? n : (uint32_t)p->len;
        x64_write_mem(c, buf, p->buf, k);
        memmove(p->buf, p->buf + k, p->len - k); p->len -= k;
        if (nread) wr32(nread, k);
        if (ov) ov_complete(w, h, ov, 0, k, !p->skip_ok);
        return 1;
    }
    if (p->peer_gone) { w->last_error = 109; return 0; }             /* ERROR_BROKEN_PIPE */
    if (!ov) { if (g_depth) { w->last_error = 232; return 0; } return block_again(c); }
    if (p->nrd == W64_PIPE_RD) { w->last_error = 8; return 0; }
    wr64(ov, 0x103); wr64(ov + 8, 0);                                 /* STATUS_PENDING */
    p->rd[p->nrd].ov = ov; p->rd[p->nrd].buf = buf; p->rd[p->nrd].n = n; p->nrd++;
    w->last_error = 997;                                               /* ERROR_IO_PENDING */
    return 0;
}
static void pipe_cancel(qwin *w, int i, uint64_t ov)
{
    pipeend *p = &g_pipe[i];
    uint64_t h = W64_PIPE_BASE + (uint32_t)i * 4u;
    int k;
    for (k = 0; k < p->nrd; ) {
        if (ov && p->rd[k].ov != ov) { k++; continue; }
        {   uint64_t o = p->rd[k].ov;
            memmove(p->rd + k, p->rd + k + 1, sizeof(piperd) * (size_t)(p->nrd - k - 1)); p->nrd--;
            ov_complete(w, h, o, 0xC0000120u, 0, 1); }
    }
    if (p->connect_pending && (!ov || ov == p->connect_ov)) { p->connect_pending = 0; ov_complete(w, h, p->connect_ov, 0xC0000120u, 0, 1); }
}
static void pipe_close(qwin *w, int i)
{
    pipeend *p = &g_pipe[i];
    if (g_iotrace > 0) qw_log(w, "io: close pipe %x (refs %d)", W64_PIPE_BASE + (uint32_t)i * 4u, p->refs);
    if (--p->refs > 0) return;
    pipe_cancel(w, i, 0);
    if (p->peer >= 0 && g_pipe[p->peer].used && g_pipe[p->peer].peer == i) { g_pipe[p->peer].peer_gone = 1; pipe_feed(w, p->peer); }
    free(p->buf);
    memset(p, 0, sizeof *p);
}
static int ns_cancel_io(qwin *w, uint64_t h, uint64_t ov);   /* net64.inc: sockets */
static int ns_set_skip(uint64_t h, int on);
static uint64_t p_CancelIo(qwin *w, x64cpu *c, uint64_t *a) { int i = pipe_idx(A(0)); if (i >= 0) pipe_cancel(w, i, 0); else ns_cancel_io(w, A(0), 0); return 1; }
static uint64_t p_CancelIoEx(qwin *w, x64cpu *c, uint64_t *a) { int i = pipe_idx(A(0)); if (i >= 0) pipe_cancel(w, i, A(1)); else ns_cancel_io(w, A(0), A(1)); return 1; }
static uint64_t p_PeekNamedPipe(qwin *w, x64cpu *c, uint64_t *a)
{   /* (h, buf, size, read*, avail*, left*) */
    int i = pipe_idx(A(0));
    uint32_t k;
    if (i < 0) { w->last_error = 6; return 0; }
    k = (uint32_t)A(2) < g_pipe[i].len ? (uint32_t)A(2) : (uint32_t)g_pipe[i].len;
    if (A(1) && k) x64_write_mem(c, A(1), g_pipe[i].buf, k);
    if (A(3)) wr32(A(3), A(1) ? k : 0);
    if (A(4)) wr32(A(4), (uint32_t)g_pipe[i].len);
    if (A(5)) wr32(A(5), 0);
    if (!g_pipe[i].len && g_pipe[i].peer_gone) { w->last_error = 109; return 0; }
    return 1;
}
static uint64_t p_SetFileCompletionNotificationModes(qwin *w, x64cpu *c, uint64_t *a) { int i = pipe_idx(A(0)); if (i >= 0) g_pipe[i].skip_ok = (A(1) & 1) != 0; else ns_set_skip(A(0), (A(1) & 1) != 0); return 1; }
static uint64_t p_GetNamedPipeInfo(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = pipe_idx(A(0));
    if (i < 0) { w->last_error = 6; return 0; }
    if (A(1)) wr32(A(1), g_pipe[i].server ? 1 : 0);                    /* PIPE_SERVER_END */
    if (A(2)) wr32(A(2), 65536); if (A(3)) wr32(A(3), 65536); if (A(4)) wr32(A(4), 255);
    return 1;
}
/* GetOverlappedResult(h, ov, bytes*, wait): from the OVERLAPPED (any handle) */
static uint64_t p_GetOverlappedResult(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t st = (uint32_t)rd64(A(1));
    if (st == 0x103) {
        if (!(uint32_t)A(3) || g_depth) { w->last_error = 996; return 0; }   /* ERROR_IO_INCOMPLETE */
        return block_again(c);
    }
    if (A(2)) wr32(A(2), (uint32_t)rd64(A(1) + 8));
    if (st) { w->last_error = nt_to_win32(st); return 0; }
    return 1;
}
static uint64_t p_GetOverlappedResultEx(qwin *w, x64cpu *c, uint64_t *a)
{   /* (h, ov, bytes*, ms, alertable) */
    uint64_t b[4] = { A(0), A(1), A(2), (uint32_t)A(3) ? 1 : 0 };
    uint32_t st = (uint32_t)rd64(A(1));
    if (st == 0x103 && !(uint32_t)A(3)) { w->last_error = 996; return 0; }
    if (st == 0x103 && (uint32_t)A(3) != 0xFFFFFFFFu) {
        if (!g_cur->wake_ms) g_cur->wake_ms = now_ms() + (uint32_t)A(3);
        else if (now_ms() >= g_cur->wake_ms) { g_cur->wake_ms = 0; w->last_error = 258; return 0; }
        return block_again(c);
    }
    g_cur->wake_ms = 0;
    return p_GetOverlappedResult(w, c, b);
}

/* ---- the kernel32 file calls: pipes here, everything else to the HLE (as api_hook would) */
static uint64_t hle_fwd(qwin *w, x64cpu *c, const char *name, uint64_t *a)
{
    const qhle *e = qw_find_hle("kernel32", name);
    uint32_t a32[16], r32, mark = g_win_next;
    int nmark = g_nwin, i;
    if (!e) { w->last_error = 120; return 0; }
    for (i = 0; i < 16; i++) a32[i] = lo32(w, a[i]);
    r32 = e->fn(w, a32);
    win_release(w, mark, nmark);
    after_hle(c);
    return r32 == 0xFFFFFFFFu ? ~0ull : hi64(r32);
}
/* a file read or written with an OVERLAPPED: at its Offset/OffsetHigh (SQLite does all its I/O so) */
static void ov_seek(qwin *w, x64cpu *c, uint64_t h, uint64_t ov)
{
    uint32_t hi = tmp32(w, 4);
    wr32(hi, rd32(ov + 20));
    hle_call(w, "kernel32", "SetFilePointer", 4, (uint32_t)h, rd32(ov + 16), hi, 0);
    tfree(w, hi);
}
static uint64_t p_ReadFile(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = pipe_idx(A(0));
    if (i >= 0) return pipe_read(w, c, i, A(1), (uint32_t)A(2), A(3), A(4));
    if (A(4)) ov_seek(w, c, A(0), A(4));
    {   uint64_t b[16] = { A(0), A(1), A(2), A(3), 0 }, r = hle_fwd(w, c, "ReadFile", b);   /* the 64-bit OVERLAPPED stays here */
        if (r && A(4)) { wr64(A(4), 0); wr64(A(4) + 8, A(3) ? rd32(A(3)) : 0); ov_complete(w, A(0), A(4), 0, A(3) ? rd32(A(3)) : 0, 1); }   /* files finish at once */
        return r; }
}
static uint64_t p_WriteFile(qwin *w, x64cpu *c, uint64_t *a)
{
    int i = pipe_idx(A(0));
    if (i >= 0) return pipe_write(w, c, i, A(1), (uint32_t)A(2), A(3), A(4));
    if (A(4)) ov_seek(w, c, A(0), A(4));
    {   uint64_t b[16] = { A(0), A(1), A(2), A(3), 0 }, r = hle_fwd(w, c, "WriteFile", b);
        if (r && A(4)) ov_complete(w, A(0), A(4), 0, A(3) ? rd32(A(3)) : (uint32_t)A(2), 1);
        return r; }
}
static uint64_t p_CreateFileW(qwin *w, x64cpu *c, uint64_t *a)
{
    char n[200];
    pipe_name(A(0), n, sizeof n);
    if (is_pipe_path(n)) return pipe_open(w, n);
    return hle_fwd(w, c, "CreateFileW", a);
}
static uint64_t p_GetFileType(qwin *w, x64cpu *c, uint64_t *a) { if (pipe_idx(A(0)) >= 0) return 3; return hle_fwd(w, c, "GetFileType", a); }   /* FILE_TYPE_PIPE */
static uint64_t p_FlushFileBuffers(qwin *w, x64cpu *c, uint64_t *a) { if (pipe_idx(A(0)) >= 0) return 1; return hle_fwd(w, c, "FlushFileBuffers", a); }
/* ReadDirectoryChangesW(dir, buf, len, subtree, filter, bytes*, ov, routine): no change notices
   here; an overlapped call stays pending (until CancelIo or the handle closes), a plain one fails */
static uint64_t p_ReadDirectoryChangesW(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!A(6)) { w->last_error = 50; return 0; }                      /* ERROR_NOT_SUPPORTED */
    wr64(A(6), 0x103); wr64(A(6) + 8, 0);
    if (A(5)) wr32(A(5), 0);
    return 1;
}
