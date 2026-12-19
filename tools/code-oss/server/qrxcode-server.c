/*
 * qrxcode-server: serves Code - OSS's web workbench to ThunderCat (Gecko) on QRX OS One 64 and
 * gives it what a browser cannot do itself: the file system, file watching, search on all cores
 * and shells. Loopback HTTP/1.1 with keep-alive, one thread per connection.
 *
 *   qrxcode-server [options] [FOLDER]
 *     --web DIR        the built workbench (vscode-web), default PROGDIR:web / ./web
 *     --ext DIR        the qrx-host extension, default PROGDIR:qrx-host / ./qrx-host
 *     --config FILE    workbench configuration template (default <web>/../qrxcode.json)
 *     --port N         port on 127.0.0.1 (default 8338; the next free one is taken)
 *     --browser CMD    start the browser, %u is the URL (default: none)
 *     --browser-log F  the browser's output into file F (default: discarded)
 *     --threads N      search threads (default: number of cores)
 *     --poll MS        watcher interval (default 1500)
 *     --cache MB       memory for static files (default 96)
 *     --token TOKEN    fixed access token (default: random)
 *     --idle-exit S    end S seconds after the last connection closed, once the workbench has
 *                      called the API (before that: 30 minutes; the browser was closed;
 *                      the workbench always keeps a long poll open while it runs)
 *     -v               log requests
 *
 * The API is under /api/<token>/; the token is random per start and reaches the workbench in
 * its page (which needs the token as a cookie or a ?tkn= parameter). Requests whose Host is not
 * the loopback address are refused (DNS rebinding).
 */
#include "qrxcode.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __AROS__
#include <sys/socket.h>
#include <netinet/in.h>
/* With BSDSOCKET_NOLIBDEFINES the plain C socket functions come from libqrxaroscompat (qrxnet.c:
 * sockets over the board's host door). Newer AROS 64 SDKs declare them in <sys/socket.h>; older
 * ones only the bsdsocket.library calls, so they are declared here as well, with the same types. */
int socket(int domain, int type, int protocol);
int bind(int fd, const struct sockaddr *sa, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *sa, socklen_t *len);
int setsockopt(int fd, int level, int name, const void *v, socklen_t len);
ssize_t send(int fd, const void *b, size_t n, int flags);
ssize_t recv(int fd, void *b, size_t n, int flags);
/* poll() of libqrxaroscompat (qrxnet.c: struct qpollfd); the AROS 64 SDK has no <poll.h> */
struct pollfd { int fd; short events, revents; };
#define POLLIN 0x1
int poll(struct pollfd *fds, unsigned int nfds, int timeout);
#else
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* ---------------------------------------------------------------- configuration ----------- */
static char g_web[1024] = "web", g_ext[1024] = "qrx-host", g_cfgfile[1024];
static char g_token[65], g_static[96], g_folder[1024];
static char *g_cfg_template;
static int g_port = 8338, g_threads;
static size_t g_cache_max = 96u << 20;
static int g_idle_exit;                 /* seconds without a connection before the server ends, 0: never */
static volatile int g_conns, g_seen_api;   /* g_seen_api: the workbench is up (it called the API) */
static pthread_mutex_t g_conn_mu = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------- connection -------------- */
typedef struct {
    int fd;
    char in[16384];
    size_t inlen;
    int dead;
} conn_t;

typedef struct {
    char method[8];
    char target[8192];
    char *path, *query;
    char host[256], cookie[1024], ifnone[128];
    long long clen;
    int keepalive;
    char *body;
    size_t bodylen;
} req_t;

static int send_all(conn_t *c, const void *d, size_t n)
{
    const char *p = d;
    while (n && !c->dead) {
        ssize_t r = send(c->fd, p, n, MSG_NOSIGNAL);
        if (r < 0) { if (errno == EINTR) continue; c->dead = 1; return -1; }
        p += r; n -= (size_t)r;
    }
    return c->dead ? -1 : 0;
}

static void respond(conn_t *c, req_t *rq, int code, const char *type, const char *extra, const void *body, size_t n)
{
    const char *txt = code == 200 ? "OK" : code == 204 ? "No Content" : code == 302 ? "Found" : code == 304 ? "Not Modified" :
        code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 405 ? "Method Not Allowed" :
        code == 409 ? "Conflict" : code == 410 ? "Gone" : code == 413 ? "Payload Too Large" : "Internal Server Error";
    char h[1024];
    int l = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Length: %lu\r\nContent-Type: %s\r\nConnection: %s\r\n"
                     "Access-Control-Allow-Origin: *\r\nX-Content-Type-Options: nosniff\r\n%s\r\n",
                     code, txt, (unsigned long)n, type ? type : "text/plain", rq->keepalive ? "keep-alive" : "close",
                     extra ? extra : "");
    if (n && n < 32768) {
        /* one send for small answers: fewer trips through the host door */
        char *all = malloc((size_t)l + n);
        if (all) {
            memcpy(all, h, (size_t)l); memcpy(all + l, body, n);
            send_all(c, all, (size_t)l + n);
            free(all);
            return;
        }
    }
    send_all(c, h, (size_t)l);
    if (n && strcmp(rq->method, "HEAD")) send_all(c, body, n);
}

static void respond_json(conn_t *c, req_t *rq, int code, buf_t *b)
{
    respond(c, rq, code, "application/json; charset=utf-8", "Cache-Control: no-store\r\n", b->p ? b->p : "", b->n);
}

static void respond_err(conn_t *c, req_t *rq, int err)
{
    const char *code = "Unknown";
    int http = 500;
    switch (err) {
    case ENOENT: code = "FileNotFound"; http = 404; break;
    case EEXIST: case ENOTEMPTY: code = "FileExists"; http = 409; break;
    case ENOTDIR: code = "FileNotADirectory"; http = 409; break;
    case EISDIR: code = "FileIsADirectory"; http = 409; break;
    case EACCES: case EPERM: case EROFS: code = "NoPermissions"; http = 403; break;
    case EINVAL: code = "Unknown"; http = 400; break;
    }
    buf_t b; buf_init(&b);
    buf_printf(&b, "{\"code\":\"%s\",\"message\":", code);
    const char *m = strerror(err);
    buf_json_str(&b, m, strlen(m));
    buf_addc(&b, '}');
    respond_json(c, rq, http, &b);
    buf_free(&b);
}

/* chunked streaming for search results */
typedef struct { conn_t *c; volatile int cancel; } stream_t;

static void stream_emit(void *ctx, const char *d, size_t n)
{
    stream_t *s = ctx;
    if (!n || s->c->dead) { if (s->c->dead) s->cancel = 1; return; }
    char h[24];
    int l = snprintf(h, sizeof h, "%lx\r\n", (unsigned long)n);
    if (send_all(s->c, h, (size_t)l) || send_all(s->c, d, n) || send_all(s->c, "\r\n", 2)) s->cancel = 1;
}

static void stream_begin(conn_t *c, const char *type)
{
    char h[512];
    int l = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: %s\r\n"
                     "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: keep-alive\r\n\r\n", type);
    send_all(c, h, (size_t)l);
}

static void stream_end(conn_t *c) { send_all(c, "0\r\n\r\n", 5); }

/* ---------------------------------------------------------------- request parsing --------- */
static int read_more(conn_t *c)
{
    if (c->inlen >= sizeof c->in) return -1;
    ssize_t r = recv(c->fd, c->in + c->inlen, sizeof c->in - c->inlen, 0);
    if (r <= 0) return -1;
    c->inlen += (size_t)r;
    return 0;
}

static char *find_crlf2(char *s, size_t n)
{
    for (size_t i = 0; i + 3 < n; i++) if (s[i] == '\r' && s[i + 1] == '\n' && s[i + 2] == '\r' && s[i + 3] == '\n') return s + i;
    return NULL;
}

static void hdr_copy(char *dst, size_t cap, const char *v)
{
    while (*v == ' ' || *v == '\t') v++;
    size_t l = strcspn(v, "\r\n");
    if (l >= cap) l = cap - 1;
    memcpy(dst, v, l); dst[l] = 0;
}

static int read_request(conn_t *c, req_t *rq)
{
    char *end;
    while (!(end = find_crlf2(c->in, c->inlen))) if (read_more(c)) return -1;
    size_t hl = (size_t)(end - c->in) + 4;
    *end = 0;
    memset(rq, 0, sizeof *rq);
    rq->clen = 0;
    char *line = c->in;
    char *nl = strstr(line, "\r\n");
    if (nl) *nl = 0;
    char ver[16] = "";
    if (sscanf(line, "%7s %8191s %15s", rq->method, rq->target, ver) < 2) return -1;
    rq->keepalive = strcmp(ver, "HTTP/1.0") != 0;
    for (char *h = nl ? nl + 2 : NULL; h && *h; ) {
        char *e = strstr(h, "\r\n");
        if (e) *e = 0;
        char *colon = strchr(h, ':');
        if (colon) {
            *colon = 0;
            const char *v = colon + 1;
            if (!strcasecmp(h, "Host")) hdr_copy(rq->host, sizeof rq->host, v);
            else if (!strcasecmp(h, "Cookie")) hdr_copy(rq->cookie, sizeof rq->cookie, v);
            else if (!strcasecmp(h, "If-None-Match")) hdr_copy(rq->ifnone, sizeof rq->ifnone, v);
            else if (!strcasecmp(h, "Content-Length")) rq->clen = atoll(v);
            else if (!strcasecmp(h, "Connection")) {
                while (*v == ' ') v++;
                if (!strncasecmp(v, "close", 5)) rq->keepalive = 0;
                else if (!strncasecmp(v, "keep-alive", 10)) rq->keepalive = 1;
            } else if (!strcasecmp(h, "Transfer-Encoding")) return -2;   /* not sent by fetch() */
        }
        h = e ? e + 2 : NULL;
    }
    /* the body */
    size_t have = c->inlen - hl;
    if (rq->clen < 0 || rq->clen > (1LL << 31)) return -3;
    if (rq->clen) {
        rq->body = malloc((size_t)rq->clen + 1);
        if (!rq->body) return -3;
        size_t take = have < (size_t)rq->clen ? have : (size_t)rq->clen;
        memcpy(rq->body, c->in + hl, take);
        size_t got = take;
        while (got < (size_t)rq->clen) {
            ssize_t r = recv(c->fd, rq->body + got, (size_t)rq->clen - got, 0);
            if (r <= 0) { free(rq->body); rq->body = NULL; return -1; }
            got += (size_t)r;
        }
        rq->bodylen = got;
        rq->body[got] = 0;
        hl += take;
    }
    memmove(c->in, c->in + hl, c->inlen - hl);
    c->inlen -= hl;
    rq->path = rq->target;
    char *q = strchr(rq->target, '?');
    if (q) { *q = 0; rq->query = q + 1; } else rq->query = "";
    return 0;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char h[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(h, NULL, 16);
            s += 2;
        } else if (*s == '+') *o++ = ' ';
        else *o++ = *s;
    }
    *o = 0;
}

/* all values of a query parameter, decoded, NULL-terminated; free with free() */
static char **qparams(const char *query, const char *key)
{
    size_t kl = strlen(key), cnt = 0;
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t l = amp ? (size_t)(amp - p) : strlen(p);
        if (l > kl && p[kl] == '=' && !strncmp(p, key, kl)) cnt++;
        p = amp ? amp + 1 : NULL;
    }
    char **v = calloc(cnt + 1, sizeof *v);
    if (!v) return NULL;
    size_t i = 0;
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t l = amp ? (size_t)(amp - p) : strlen(p);
        if (l > kl && p[kl] == '=' && !strncmp(p, key, kl)) {
            v[i] = malloc(l - kl);
            if (v[i]) { memcpy(v[i], p + kl + 1, l - kl - 1); v[i][l - kl - 1] = 0; url_decode(v[i]); i++; }
        }
        p = amp ? amp + 1 : NULL;
    }
    return v;
}

static void qfree(char **v) { for (char **p = v; p && *p; p++) free(*p); free(v); }

/* the first value of a parameter into dst; 0 when it is missing */
static int qget(const char *query, const char *key, char *dst, size_t cap)
{
    char **v = qparams(query, key);
    int ok = v && v[0];
    if (ok) snprintf(dst, cap, "%s", v[0]);
    else if (cap) dst[0] = 0;
    qfree(v);
    return ok;
}

static long qlong(const char *query, const char *key, long def)
{
    char t[32];
    return qget(query, key, t, sizeof t) && *t ? atol(t) : def;
}

static int qpath(const char *query, const char *key, char *native, size_t cap, char *uri, size_t ucap)
{
    char u[4096];
    if (!qget(query, key, u, sizeof u)) return -EINVAL;
    if (uri) snprintf(uri, ucap, "%s", u);
    return path_to_native(u, native, cap) ? -EACCES : 0;
}

/* ---------------------------------------------------------------- static files ------------ */
typedef struct sfile { char *key; char *data; size_t len; char etag[48]; struct sfile *next; } sfile;
static sfile *s_tab[1024];
static size_t s_used;
static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *ctype_of(const char *p)
{
    const char *d = strrchr(p, '.');
    if (!d) return "application/octet-stream";
    d++;
    if (!strcmp(d, "js") || !strcmp(d, "mjs")) return "text/javascript; charset=utf-8";
    if (!strcmp(d, "css")) return "text/css; charset=utf-8";
    if (!strcmp(d, "html")) return "text/html; charset=utf-8";
    if (!strcmp(d, "json") || !strcmp(d, "map")) return "application/json; charset=utf-8";
    if (!strcmp(d, "svg")) return "image/svg+xml";
    if (!strcmp(d, "png")) return "image/png";
    if (!strcmp(d, "jpg") || !strcmp(d, "jpeg")) return "image/jpeg";
    if (!strcmp(d, "gif")) return "image/gif";
    if (!strcmp(d, "ico")) return "image/x-icon";
    if (!strcmp(d, "ttf")) return "font/ttf";
    if (!strcmp(d, "woff")) return "font/woff";
    if (!strcmp(d, "woff2")) return "font/woff2";
    if (!strcmp(d, "wasm")) return "application/wasm";
    if (!strcmp(d, "txt") || !strcmp(d, "md")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

static unsigned hash_str(const char *s) { unsigned h = 2166136261u; while (*s) h = (h ^ (unsigned char)*s++) * 16777619u; return h; }

static int read_file(const char *path, char **data, size_t *len) { return plat_read_file(path, data, len, 0); }

/* a file below root; rel must not climb out */
static int safe_rel(const char *rel)
{
    if (strstr(rel, "..") || strchr(rel, ':') || strchr(rel, '\\')) return 0;
    return 1;
}

static void serve_static(conn_t *c, req_t *rq, const char *root, const char *rel, int immutable)
{
    while (*rel == '/') rel++;
    char path[2048];
    if (!safe_rel(rel)) { respond(c, rq, 403, NULL, NULL, "forbidden", 9); return; }
    path_join(path, sizeof path, root, rel);
    const char *cc = immutable ? "Cache-Control: public, max-age=31536000, immutable\r\n" : "Cache-Control: no-cache\r\n";
    unsigned h = hash_str(path) % 1024;
    pthread_mutex_lock(&s_mu);
    for (sfile *f = s_tab[h]; f; f = f->next) {
        if (!strcmp(f->key, path)) {
            char extra[256];
            snprintf(extra, sizeof extra, "%sETag: %s\r\n", cc, f->etag);
            if (rq->ifnone[0] && !strcmp(rq->ifnone, f->etag)) {
                pthread_mutex_unlock(&s_mu);
                respond(c, rq, 304, ctype_of(path), extra, NULL, 0);
                return;
            }
            /* the data stays valid: cache entries are never freed while the server runs */
            char *d = f->data; size_t l = f->len;
            pthread_mutex_unlock(&s_mu);
            respond(c, rq, 200, ctype_of(path), extra, d, l);
            return;
        }
    }
    pthread_mutex_unlock(&s_mu);
    char *data; size_t len;
    int e = read_file(path, &data, &len);
    if (e) { respond(c, rq, 404, NULL, NULL, "not found", 9); return; }
    fstat_t st;
    char etag[48];
    snprintf(etag, sizeof etag, "\"%lx-%llx\"", (unsigned long)len, plat_stat(path, &st) ? 0ull : (unsigned long long)st.mtime_ms);
    char extra[256];
    snprintf(extra, sizeof extra, "%sETag: %s\r\n", cc, etag);
    respond(c, rq, 200, ctype_of(path), extra, data, len);
    pthread_mutex_lock(&s_mu);
    int dup = 0;
    for (sfile *f = s_tab[h]; f; f = f->next) if (!strcmp(f->key, path)) dup = 1;
    if (!dup && s_used + len <= g_cache_max) {
        sfile *f = malloc(sizeof *f);
        if (f) {
            f->key = strdup(path); f->data = data; f->len = len;
            snprintf(f->etag, sizeof f->etag, "%s", etag);
            f->next = s_tab[h]; s_tab[h] = f;
            s_used += len;
            data = NULL;
        }
    }
    pthread_mutex_unlock(&s_mu);
    free(data);
}

/* ---------------------------------------------------------------- workbench page ---------- */
static void replace_all(buf_t *out, const char *src, const char *const *pairs)
{
    for (const char *p = src; *p; ) {
        int hit = 0;
        for (int i = 0; pairs[i]; i += 2) {
            size_t l = strlen(pairs[i]);
            if (!strncmp(p, pairs[i], l)) { buf_adds(out, pairs[i + 1]); p += l; hit = 1; break; }
        }
        if (!hit) buf_addc(out, *p++);
    }
}

static void html_attr(buf_t *out, const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '"': buf_adds(out, "&quot;"); break;
        case '&': buf_adds(out, "&amp;"); break;
        case '<': buf_adds(out, "&lt;"); break;
        case '>': buf_adds(out, "&gt;"); break;
        default: buf_addc(out, *s);
        }
    }
}

static int has_token_cookie(req_t *rq)
{
    char want[96];
    snprintf(want, sizeof want, "qrxtkn=%s", g_token);
    for (const char *p = rq->cookie; (p = strstr(p, want)); p++) {
        if ((p == rq->cookie || p[-1] == ' ' || p[-1] == ';') && (p[strlen(want)] == 0 || p[strlen(want)] == ';')) return 1;
    }
    return 0;
}

static void serve_workbench(conn_t *c, req_t *rq)
{
    char tk[96];
    if (qget(rq->query, "tkn", tk, sizeof tk)) {
        if (strcmp(tk, g_token)) { respond(c, rq, 403, NULL, NULL, "bad token", 9); return; }
        /* the token becomes a cookie and leaves the address bar */
        char extra[512];
        buf_t loc; buf_init(&loc);
        buf_adds(&loc, "/");
        int first = 1;
        for (const char *p = rq->query; p && *p; ) {
            const char *amp = strchr(p, '&');
            size_t l = amp ? (size_t)(amp - p) : strlen(p);
            if (strncmp(p, "tkn=", 4)) { buf_addc(&loc, first ? '?' : '&'); buf_add(&loc, p, l); first = 0; }
            p = amp ? amp + 1 : NULL;
        }
        snprintf(extra, sizeof extra, "Set-Cookie: qrxtkn=%s; Path=/; HttpOnly; SameSite=Strict\r\nLocation: %s\r\n", g_token, loc.p);
        respond(c, rq, 302, NULL, extra, NULL, 0);
        buf_free(&loc);
        return;
    }
    if (!has_token_cookie(rq)) {
        const char *m = "Code - OSS for QRX OS One: start it with QRXCode (the access token is missing).\n";
        respond(c, rq, 403, NULL, NULL, m, strlen(m));
        return;
    }
    char path[1200], *html; size_t hl;
    path_join(path, sizeof path, g_web, "qrx/workbench.html");
    if (read_file(path, &html, &hl)) { respond(c, rq, 500, NULL, NULL, "workbench.html missing", 22); return; }
    /* the configuration from the template, with port, token and folder */
    char port[16], fold[1400];
    snprintf(port, sizeof port, "%d", g_port);
    buf_t fj; buf_init(&fj);
    char qf[1024];
    const char *folder = qget(rq->query, "folder", qf, sizeof qf) ? NULL : (g_folder[0] ? g_folder : NULL);
    if (folder) {
        buf_adds(&fj, "{\"scheme\":\"qrx\",\"authority\":\"\",\"path\":");
        buf_json_str(&fj, folder, strlen(folder));
        buf_addc(&fj, '}');
    } else buf_adds(&fj, "null");
    snprintf(fold, sizeof fold, "%s", fj.p);
    buf_free(&fj);
    const char *cfg_pairs[] = { "${PORT}", port, "${TOKEN}", g_token, "\"${FOLDER_URI}\"", fold, "${VERSION}", QRXCODE_VERSION,
                                "${STATIC}", g_static, NULL };
    buf_t cfg; buf_init(&cfg);
    replace_all(&cfg, g_cfg_template ? g_cfg_template : "{}", cfg_pairs);
    buf_t attr; buf_init(&attr);
    html_attr(&attr, cfg.p);
    char base[128], nls[192];
    snprintf(base, sizeof base, "/static/%s", g_static);
    snprintf(nls, sizeof nls, "/static/%s/out/nls.messages.js", g_static);
    const char *pairs[] = {
        "{{WORKBENCH_WEB_CONFIGURATION}}", attr.p,
        "{{WORKBENCH_WEB_BASE_URL}}", base,
        "{{WORKBENCH_AUTH_SESSION}}", "",
        "{{WORKBENCH_NLS_FALLBACK_URL}}", nls,
        "{{WORKBENCH_NLS_URL}}", nls,
        "{{WORKBENCH_SCRIPT_NONCE}}", "qrx",
        NULL };
    buf_t out; buf_init(&out);
    replace_all(&out, html, pairs);
    respond(c, rq, 200, "text/html; charset=utf-8", "Cache-Control: no-store\r\n", out.p, out.n);
    buf_free(&out); buf_free(&attr); buf_free(&cfg);
    free(html);
}

/* ---------------------------------------------------------------- API: files -------------- */
static void stat_json(buf_t *b, const fstat_t *st)
{
    buf_printf(b, "{\"type\":%d,\"size\":%llu,\"mtime\":%lld,\"ctime\":%lld%s}", st->type, (unsigned long long)st->size,
               (long long)st->mtime_ms, (long long)st->ctime_ms, st->readonly ? ",\"ro\":1" : "");
}

typedef struct { buf_t *b; int n; } lsctx;
static int ls_cb(void *ctx, const char *name, const fstat_t *st)
{
    lsctx *l = ctx;
    char u8[1024];
    size_t n = name_to_utf8(name, u8, sizeof u8);
    buf_adds(l->b, l->n++ ? ",[" : "[");
    buf_json_str(l->b, u8, n);
    buf_printf(l->b, ",%d,%llu,%lld]", st->type, (unsigned long long)st->size, (long long)st->mtime_ms);
    return 0;
}

static int write_file(const char *native, const char *data, size_t n, int create, int overwrite)
{
    fstat_t st;
    int exists = plat_stat(native, &st) == 0;
    if (exists && (st.type & FT_DIR)) return -EISDIR;
    if (!exists && !create) return -ENOENT;
    if (exists && !overwrite) return -EEXIST;
    int r = plat_write_file(native, data, n);
    return r ? r : exists ? 1 : 0;
}

/* ---------------------------------------------------------------- API: terminals ---------- */
#define NTERM 16
static struct { term_t *t; int id; } terms[NTERM];
static pthread_mutex_t t_mu = PTHREAD_MUTEX_INITIALIZER;
static int t_next = 1;

static term_t *term_get(long id)
{
    term_t *t = NULL;
    pthread_mutex_lock(&t_mu);
    for (int i = 0; i < NTERM; i++) if (terms[i].t && terms[i].id == id) t = terms[i].t;
    pthread_mutex_unlock(&t_mu);
    return t;
}

static void api(conn_t *c, req_t *rq, const char *op)
{
    char nat[1024], nat2[1024], uri[4096], uri2[4096];
    buf_t b; buf_init(&b);
    int e;
    const char *q = rq->query;
    int is_get = !strcmp(rq->method, "GET");

    if (!strcmp(op, "stat")) {
        fstat_t st;
        if ((e = qpath(q, "p", nat, sizeof nat, NULL, 0))) { respond_err(c, rq, -e); goto out; }
        if ((e = plat_stat(nat, &st))) { respond_err(c, rq, -e); goto out; }
        stat_json(&b, &st);
        respond_json(c, rq, 200, &b);
    } else if (!strcmp(op, "ls")) {
        if ((e = qpath(q, "p", nat, sizeof nat, NULL, 0))) { respond_err(c, rq, -e); goto out; }
        buf_addc(&b, '[');
        lsctx l = { &b, 0 };
        if ((e = plat_list(nat, ls_cb, &l))) { respond_err(c, rq, -e); goto out; }
        buf_addc(&b, ']');
        respond_json(c, rq, 200, &b);
    } else if (!strcmp(op, "read")) {
        char *data; size_t len;
        if ((e = qpath(q, "p", nat, sizeof nat, NULL, 0))) { respond_err(c, rq, -e); goto out; }
        fstat_t st;
        if ((e = plat_stat(nat, &st))) { respond_err(c, rq, -e); goto out; }
        if (st.type & FT_DIR) { respond_err(c, rq, EISDIR); goto out; }
        if ((e = read_file(nat, &data, &len))) { respond_err(c, rq, -e); goto out; }
        respond(c, rq, 200, "application/octet-stream", "Cache-Control: no-store\r\n", data, len);
        free(data);
    } else if (!strcmp(op, "write") && !is_get) {
        if ((e = qpath(q, "p", nat, sizeof nat, uri, sizeof uri))) { respond_err(c, rq, -e); goto out; }
        e = write_file(nat, rq->body ? rq->body : "", rq->bodylen, qlong(q, "c", 1) != 0, qlong(q, "o", 1) != 0);
        if (e < 0) { respond_err(c, rq, -e); goto out; }
        watch_emit(e ? FCT_CHANGED : FCT_CREATED, uri);
        respond(c, rq, 204, NULL, NULL, NULL, 0);
    } else if (!strcmp(op, "mkdir") && !is_get) {
        if ((e = qpath(q, "p", nat, sizeof nat, uri, sizeof uri))) { respond_err(c, rq, -e); goto out; }
        if ((e = plat_mkdir(nat))) { respond_err(c, rq, -e); goto out; }
        watch_emit(FCT_CREATED, uri);
        respond(c, rq, 204, NULL, NULL, NULL, 0);
    } else if (!strcmp(op, "rm") && !is_get) {
        if ((e = qpath(q, "p", nat, sizeof nat, uri, sizeof uri))) { respond_err(c, rq, -e); goto out; }
        if ((e = plat_remove(nat, qlong(q, "r", 0) != 0))) { respond_err(c, rq, -e); goto out; }
        watch_emit(FCT_DELETED, uri);
        respond(c, rq, 204, NULL, NULL, NULL, 0);
    } else if ((!strcmp(op, "mv") || !strcmp(op, "cp")) && !is_get) {
        if ((e = qpath(q, "a", nat, sizeof nat, uri, sizeof uri)) || (e = qpath(q, "b", nat2, sizeof nat2, uri2, sizeof uri2))) {
            respond_err(c, rq, -e); goto out;
        }
        int o = qlong(q, "o", 0) != 0;
        e = op[0] == 'm' ? plat_rename(nat, nat2, o) : plat_copy(nat, nat2, o);
        if (e) { respond_err(c, rq, -e); goto out; }
        if (op[0] == 'm') watch_emit(FCT_DELETED, uri);
        watch_emit(FCT_CREATED, uri2);
        respond(c, rq, 204, NULL, NULL, NULL, 0);
    } else if (!strcmp(op, "watch") && !is_get) {
        char u[4096];
        qget(q, "p", u, sizeof u);
        char **ex = qparams(q, "x");
        int id = watch_add(u, qlong(q, "r", 0) != 0, (const char **)ex);
        qfree(ex);
        buf_printf(&b, "{\"id\":%d}", id);
        respond_json(c, rq, 200, &b);
    } else if (!strcmp(op, "unwatch") && !is_get) {
        watch_remove((int)qlong(q, "id", -1));
        respond(c, rq, 204, NULL, NULL, NULL, 0);
    } else if (!strcmp(op, "events")) {
        long t = qlong(q, "t", 25000);
        if (t > 60000) t = 60000;
        watch_poll((uint64_t)qlong(q, "s", 0), (int)t, &b);
        respond_json(c, rq, 200, &b);
    } else if (!strcmp(op, "find") || !strcmp(op, "grep")) {
        if ((e = qpath(q, "p", nat, sizeof nat, NULL, 0))) { respond_err(c, rq, -e); goto out; }
        char pat[4096];
        qget(q, "q", pat, sizeof pat);
        char **inc = qparams(q, "i"), **ex = qparams(q, "x");
        stream_t s = { c, 0 };
        stream_begin(c, "application/x-ndjson");
        if (op[0] == 'f') {
            search_files(nat, pat, (const char **)inc, (const char **)ex, (size_t)qlong(q, "max", 10000), stream_emit, &s);
        } else {
            grep_opts_t o = { 0 };
            o.pattern = pat;
            o.is_regex = qlong(q, "re", 0) != 0;
            o.case_sensitive = qlong(q, "cs", 0) != 0;
            o.word = qlong(q, "w", 0) != 0;
            o.max_results = (size_t)qlong(q, "max", 20000);
            o.max_file_size = (uint64_t)qlong(q, "fs", 16L << 20);
            o.includes = (const char **)inc;
            o.excludes = (const char **)ex;
            o.threads = g_threads;
            int64_t t0 = plat_now_ms();
            search_text(nat, &o, stream_emit, &s, &s.cancel);
            LOG("grep %s in %s: %ld ms", pat, nat, (long)(plat_now_ms() - t0));
        }
        stream_end(c);
        qfree(inc); qfree(ex);
    } else if (!strcmp(op, "term/open") && !is_get) {
        char cwdn[1024] = "";
        if (qpath(q, "cwd", cwdn, sizeof cwdn, NULL, 0)) cwdn[0] = 0;
        const char *mode = "pty";
        term_t *t = term_open(cwdn[0] ? cwdn : NULL, (int)qlong(q, "cols", 80), (int)qlong(q, "rows", 24), &mode);
        if (!t) { respond_err(c, rq, errno ? errno : EIO); goto out; }
        int id = -1;
        pthread_mutex_lock(&t_mu);
        for (int i = 0; i < NTERM; i++) if (!terms[i].t) { terms[i].t = t; terms[i].id = id = t_next++; break; }
        pthread_mutex_unlock(&t_mu);
        if (id < 0) { term_close(t); respond_err(c, rq, EAGAIN); goto out; }
        buf_printf(&b, "{\"id\":%d,\"mode\":\"%s\"}", id, mode);
        respond_json(c, rq, 200, &b);
    } else if (!strncmp(op, "term/", 5)) {
        long id = qlong(q, "id", -1);
        term_t *t = term_get(id);
        if (!t) { respond(c, rq, 410, NULL, NULL, "gone", 4); goto out; }
        if (!strcmp(op, "term/read")) {
            char data[16384];
            long to = qlong(q, "t", 20000);
            ssize_t n = term_read(t, data, sizeof data, (int)(to > 30000 ? 30000 : to));
            if (n < 0) respond(c, rq, 410, NULL, NULL, "eof", 3);
            else respond(c, rq, 200, "application/octet-stream", "Cache-Control: no-store\r\n", data, (size_t)n);
        } else if (!strcmp(op, "term/write") && !is_get) {
            term_write(t, rq->body ? rq->body : "", rq->bodylen);
            respond(c, rq, 204, NULL, NULL, NULL, 0);
        } else if (!strcmp(op, "term/resize") && !is_get) {
            term_resize(t, (int)qlong(q, "cols", 80), (int)qlong(q, "rows", 24));
            respond(c, rq, 204, NULL, NULL, NULL, 0);
        } else if (!strcmp(op, "term/interrupt") && !is_get) {
            term_interrupt(t);
            respond(c, rq, 204, NULL, NULL, NULL, 0);
        } else if (!strcmp(op, "term/close") && !is_get) {
            pthread_mutex_lock(&t_mu);
            for (int i = 0; i < NTERM; i++) if (terms[i].t == t) terms[i].t = NULL;
            pthread_mutex_unlock(&t_mu);
            term_close(t);
            respond(c, rq, 204, NULL, NULL, NULL, 0);
        } else respond(c, rq, 404, NULL, NULL, "no such call", 12);
    } else if (!strcmp(op, "info")) {
        buf_printf(&b, "{\"version\":\"%s\",\"cpus\":%d,\"platform\":\"%s\"}", QRXCODE_VERSION, plat_cpu_count(),
#ifdef __AROS__
                   "aros"
#else
                   "posix"
#endif
        );
        respond_json(c, rq, 200, &b);
    } else respond(c, rq, 404, NULL, NULL, "no such call", 12);
out:
    buf_free(&b);
}

/* ---------------------------------------------------------------- dispatch ---------------- */
static int host_ok(const char *h)
{
    char a[64], b2[64];
    snprintf(a, sizeof a, "127.0.0.1:%d", g_port);
    snprintf(b2, sizeof b2, "localhost:%d", g_port);
    return !strcmp(h, a) || !strcmp(h, b2);
}

static void handle(conn_t *c, req_t *rq)
{
    LOG("%s %s%s%s", rq->method, rq->path, rq->query[0] ? "?" : "", rq->query[0] && !strstr(rq->query, "tkn=") ? rq->query : "");
    if (!host_ok(rq->host)) { respond(c, rq, 403, NULL, NULL, "bad host", 8); return; }
    if (!strcmp(rq->method, "OPTIONS")) {
        respond(c, rq, 204, NULL, "Access-Control-Allow-Methods: GET, PUT, POST\r\nAccess-Control-Allow-Headers: Content-Type\r\n"
                "Access-Control-Max-Age: 86400\r\n", NULL, 0);
        return;
    }
    char *p = rq->path;
    size_t tl = strlen(g_token);
    if (!strncmp(p, "/api/", 5)) {
        if (strncmp(p + 5, g_token, tl) || p[5 + tl] != '/') { respond(c, rq, 403, NULL, NULL, "forbidden", 9); return; }
        g_seen_api = 1;
        api(c, rq, p + 6 + tl);
        return;
    }
    if (strcmp(rq->method, "GET") && strcmp(rq->method, "HEAD")) { respond(c, rq, 405, NULL, NULL, "method", 6); return; }
    url_decode(p);
    if (!strcmp(p, "/") || !strcmp(p, "/index.html")) { serve_workbench(c, rq); return; }
    /* /t/<token>: the start address handed to the browser. The same as /?tkn=<token>, without "?"
     * and "=": AmigaDOS's argument parsing (Execute's .key) does not take an address with those */
    if (!strncmp(p, "/t/", 3)) {
        if (strcmp(p + 3, g_token)) { respond(c, rq, 403, NULL, NULL, "bad token", 9); return; }
        char extra[256];
        snprintf(extra, sizeof extra, "Set-Cookie: qrxtkn=%s; Path=/; HttpOnly; SameSite=Strict\r\nLocation: /\r\n", g_token);
        respond(c, rq, 302, NULL, extra, NULL, 0);
        return;
    }
    size_t sl = strlen(g_static);
    if (!strncmp(p, "/static/", 8) && !strncmp(p + 8, g_static, sl) && p[8 + sl] == '/') {
        serve_static(c, rq, g_web, p + 9 + sl, 1);
        return;
    }
    if (!strncmp(p, "/ext/", 5)) {
        if (strncmp(p + 5, g_token, tl) || strncmp(p + 5 + tl, "/qrx-host/", 10)) { respond(c, rq, 403, NULL, NULL, "forbidden", 9); return; }
        serve_static(c, rq, g_ext, p + 5 + tl + 10, 0);
        return;
    }
    if (!strcmp(p, "/callback")) { serve_static(c, rq, g_web, "out/vs/code/browser/workbench/callback.html", 0); return; }
    if (!strcmp(p, "/favicon.ico") || !strcmp(p, "/manifest.json")) { serve_static(c, rq, g_web, p + 1, 0); return; }
    respond(c, rq, 404, NULL, NULL, "not found", 9);
}

static void conn_count(int d)
{
    pthread_mutex_lock(&g_conn_mu);
    g_conns += d;
    pthread_mutex_unlock(&g_conn_mu);
}

static void *conn_thread(void *arg)
{
    conn_t *c = arg;
#ifdef TCP_NODELAY
    int one = 1;
    setsockopt(c->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#endif
    for (;;) {
        req_t rq;
        int r = read_request(c, &rq);
        if (r == -1) break;
        if (r < 0) { rq.keepalive = 0; respond(c, &rq, r == -3 ? 413 : 400, NULL, NULL, "bad request", 11); break; }
        handle(c, &rq);
        free(rq.body);
        if (!rq.keepalive || c->dead) break;
    }
    close(c->fd);
    free(c);
    conn_count(-1);
    return NULL;
}

/* ---------------------------------------------------------------- main -------------------- */
static void usage(void)
{
    fprintf(stderr, "usage: qrxcode-server [--web DIR] [--ext DIR] [--config FILE] [--port N] [--browser CMD]\n"
                    "                      [--threads N] [--poll MS] [--cache MB] [--token T] [--idle-exit S] [-v] [FOLDER]\n");
    exit(2);
}

static int listen_on(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 32)) { close(s); return -1; }
    return s;
}

int main(int argc, char **argv)
{
    const char *browser = NULL, *token = NULL, *browser_log = NULL;
    int poll_ms = 0;
    plat_init();
    /* every mutex and condition variable is set up here, before the first thread: AROS 64's
     * libpthread initialised static ones lazily without a lock (a race on 2+ cores, fixed in the
     * SDK of aros-qrx 4f568b4); this way the server is safe with any SDK */
    pthread_mutex_init(&g_conn_mu, NULL);
    pthread_mutex_init(&s_mu, NULL);
    pthread_mutex_init(&t_mu, NULL);
    search_init();
    watch_sync_init();
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
#ifdef __AROS__
    snprintf(g_web, sizeof g_web, "PROGDIR:web");
    snprintf(g_ext, sizeof g_ext, "PROGDIR:qrx-host");
#endif
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-v")) g_verbose = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) usage();
        else if (a[0] == '-' && a[1] == '-' && !v) usage();
        else if (!strcmp(a, "--web")) { snprintf(g_web, sizeof g_web, "%s", v); i++; }
        else if (!strcmp(a, "--ext")) { snprintf(g_ext, sizeof g_ext, "%s", v); i++; }
        else if (!strcmp(a, "--config")) { snprintf(g_cfgfile, sizeof g_cfgfile, "%s", v); i++; }
        else if (!strcmp(a, "--port")) { g_port = atoi(v); i++; }
        else if (!strcmp(a, "--browser")) { browser = v; i++; }
        else if (!strcmp(a, "--browser-log")) { browser_log = v; i++; }
        else if (!strcmp(a, "--threads")) { g_threads = atoi(v); i++; }
        else if (!strcmp(a, "--poll")) { poll_ms = atoi(v); i++; }
        else if (!strcmp(a, "--cache")) { g_cache_max = (size_t)atoi(v) << 20; i++; }
        else if (!strcmp(a, "--token")) { token = v; i++; }
        else if (!strcmp(a, "--idle-exit")) { g_idle_exit = atoi(v); i++; }
        else if (a[0] == '-') usage();
        else snprintf(g_folder, sizeof g_folder, "%s", a);
    }
#ifdef __AROS__
    /* an AROS path for the folder ("Work:src") becomes the workbench's URI path ("/Work/src") */
    if (g_folder[0] && strchr(g_folder, ':')) {
        char u[1024];
        char *colon = strchr(g_folder, ':');
        snprintf(u, sizeof u, "/%.*s%s%s", (int)(colon - g_folder), g_folder, colon[1] ? "/" : "", colon + 1);
        snprintf(g_folder, sizeof g_folder, "%s", u);
    }
#else
    if (g_folder[0] && g_folder[0] != '/') {
        char cwd[1024], tmp[2100];
        if (getcwd(cwd, sizeof cwd)) {
            snprintf(tmp, sizeof tmp, "%s/%s", cwd, g_folder);
            snprintf(g_folder, sizeof g_folder, "%s", tmp);
        }
    }
#endif
    size_t fl = strlen(g_folder);
    while (fl > 1 && g_folder[fl - 1] == '/') g_folder[--fl] = 0;
    if (token) snprintf(g_token, sizeof g_token, "%s", token);
    else {
        unsigned char r[16];
        plat_random(r, sizeof r);
        for (int i = 0; i < 16; i++) snprintf(g_token + 2 * i, 3, "%02x", r[i]);
    }
    /* the static prefix changes with every build of the web tree, so caches never mix builds */
    {
        char p[1200];
        fstat_t st;
        path_join(p, sizeof p, g_web, "out/vs/workbench/workbench.web.main.internal.js");
        unsigned long m = plat_stat(p, &st) ? 0 : (unsigned long)(st.mtime_ms / 1000);
        snprintf(g_static, sizeof g_static, "%s-%lx", QRXCODE_VERSION, m);
        if (!m) fprintf(stderr, "qrxcode: warning: no workbench in %s\n", g_web);
    }
#ifdef __AROS__
    if (!g_cfgfile[0]) snprintf(g_cfgfile, sizeof g_cfgfile, "PROGDIR:qrxcode.json");   /* AmigaDOS has no ".." */
#else
    if (!g_cfgfile[0]) snprintf(g_cfgfile, sizeof g_cfgfile, "%.1000s/../qrxcode.json", g_web);
#endif
    size_t cl;
    if (read_file(g_cfgfile, &g_cfg_template, &cl)) {
        fprintf(stderr, "qrxcode: warning: no configuration %s, using defaults\n", g_cfgfile);
        g_cfg_template = NULL;
    }
    int ls = -1;
    for (int k = 0; k < 20 && ls < 0; k++) { ls = listen_on(g_port); if (ls < 0) g_port++; }
    if (ls < 0) { perror("qrxcode: listen"); return 1; }
    watch_init(poll_ms, 0);
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/t/%s", g_port, g_token);
    printf("QRXCODE READY %s\n", url);
    fflush(stdout);
    if (browser) {
        buf_t cmd; buf_init(&cmd);
        const char *pairs[] = { "%u", url, NULL };
        replace_all(&cmd, browser, pairs);
        LOG("starting the browser: %s", cmd.p);
        int lr = plat_launch(cmd.p, browser_log);
        if (lr) fprintf(stderr, "qrxcode: could not start the browser (%d): %s\n", lr, cmd.p);
        else LOG("browser started%s%s", browser_log ? ", output in " : "", browser_log ? browser_log : "");
        buf_free(&cmd);
    }
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 512 * 1024);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    /* accept with a timeout, so that the idle check runs here: the program ends from main, after
     * the watcher thread (AROS does not take kindly to threads that outlive main) */
    int idle = 0;
    for (;;) {
        struct pollfd pf = { ls, POLLIN, 0 };
        int pr = poll(&pf, 1, 1000);
        if (pr == 0 || (pr > 0 && !(pf.revents & POLLIN))) {
            if (g_idle_exit > 0) {
                pthread_mutex_lock(&g_conn_mu);
                int busy = g_conns > 0;
                pthread_mutex_unlock(&g_conn_mu);
                idle = busy ? 0 : idle + 1;
                /* the short limit only once the workbench runs (it called the API): its first
                 * start on the emulated core can leave the server without a connection for a
                 * while (JavaScript being compiled); before that, half an hour */
                if (idle >= (g_seen_api ? g_idle_exit : 1800)) break;
            }
            continue;
        }
        if (pr < 0) continue;
        int fd = accept(ls, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; perror("qrxcode: accept"); continue; }
        idle = 0;
        conn_t *c = calloc(1, sizeof *c);
        if (!c) { close(fd); continue; }
        c->fd = fd;
        pthread_t t;
        conn_count(1);
        if (pthread_create(&t, &at, conn_thread, c)) { close(fd); free(c); conn_count(-1); }
    }
    LOG("no browser for %d s: ending", g_idle_exit);
    close(ls);
    pthread_mutex_lock(&t_mu);
    for (int i = 0; i < NTERM; i++) if (terms[i].t) { term_close(terms[i].t); terms[i].t = NULL; }
    pthread_mutex_unlock(&t_mu);
    watch_shutdown();
    pthread_attr_destroy(&at);
    return 0;
}
