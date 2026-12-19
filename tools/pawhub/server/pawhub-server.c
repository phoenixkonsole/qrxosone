/*
 * pawhub-server: serves PawHub (GitHub Desktop's interface) to ThunderCat on QRX OS One 64 and does
 * what the Electron main process and Node.js did: git (libgit2), files, credentials, the dialogs.
 * Loopback HTTP/1.1 with keep-alive, one thread per connection.
 *
 *   pawhub-server [options] [REPOSITORY]
 *     --web DIR        the built UI (default PROGDIR:web / ./web)
 *     --home DIR       settings, credentials, logs (default /SYS/Home/PawHub / $HOME/.pawhub)
 *     --ca FILE        CA certificates for https (default <web>/../cacert.pem)
 *     --port N         port on 127.0.0.1 (default 8339; the next free one is taken)
 *     --browser CMD    start the browser, %u is the URL (on AROS also the local variable PawHubURL)
 *     --open CMD       open an address in the user's browser (links, sign-in), %u is the URL
 *                      (on AROS also the local variable PawHubURL)
 *     --cache MB       memory for static files (default 48)
 *     --token TOKEN    fixed access token (default: random)
 *     --idle-exit S    end S seconds after the last connection closed
 *     --oauth-client-id ID   client ID of a PawHub OAuth app: sign-in with the device flow
 *     -v               log requests
 *
 * The API is under /api/<token>/ (see README.md, "Protokoll"). Requests whose Host is not the
 * loopback address are refused (DNS rebinding).
 */
#include "pawhub.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __AROS__
#include <sys/socket.h>
#include <netinet/in.h>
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

int fsapi(conn_t *c, req_t *rq, const char *op);        /* fsapi.c */
int plat_pick_folder(const char *title, const char *start, char *out, size_t cap);   /* dialog_*.c */

static char g_web[1024] = "web", g_home[1024], g_ca[1024];
static char g_token[65], g_static[96], g_repo[1024], g_open[1024], g_oauth[128];
extern char g_fs_trash[1100];
static int g_port = 8339;
static size_t g_cache_max = 48u << 20;
static int g_idle_exit;
static volatile int g_conns, g_seen_request;
static pthread_mutex_t g_conn_mu = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------- static files ------------ */
typedef struct sfile { char *key; char *data; size_t len; char etag[48]; struct sfile *next; } sfile;
static sfile *s_tab[1024];
static size_t s_used;
static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;

static unsigned hash_str(const char *s) { unsigned h = 2166136261u; while (*s) h = (h ^ (unsigned char)*s++) * 16777619u; return h; }

static int safe_rel(const char *rel) { return !strstr(rel, "..") && !strchr(rel, ':') && !strchr(rel, '\\'); }

static void serve_static(conn_t *c, req_t *rq, const char *root, const char *rel, int immutable)
{
    while (*rel == '/') rel++;
    char path[2048];
    if (!safe_rel(rel)) { http_respond(c, rq, 403, NULL, NULL, "forbidden", 9); return; }
    path_join(path, sizeof path, root, rel);
    const char *cc = immutable ? "Cache-Control: public, max-age=31536000, immutable\r\n" : "Cache-Control: no-cache\r\n";
    unsigned h = hash_str(path) % 1024;
    char extra[256];
    pthread_mutex_lock(&s_mu);
    for (sfile *f = s_tab[h]; f; f = f->next) {
        if (!strcmp(f->key, path)) {
            snprintf(extra, sizeof extra, "%sETag: %s\r\n", cc, f->etag);
            if (rq->ifnone[0] && !strcmp(rq->ifnone, f->etag)) {
                pthread_mutex_unlock(&s_mu);
                http_respond(c, rq, 304, ctype_of(path), extra, NULL, 0);
                return;
            }
            char *d = f->data; size_t l = f->len;      /* entries live as long as the server */
            pthread_mutex_unlock(&s_mu);
            http_respond(c, rq, 200, ctype_of(path), extra, d, l);
            return;
        }
    }
    pthread_mutex_unlock(&s_mu);
    char *data; size_t len;
    if (plat_read_file(path, &data, &len, 0)) { http_respond(c, rq, 404, NULL, NULL, "not found", 9); return; }
    fstat_t st;
    char etag[48];
    snprintf(etag, sizeof etag, "\"%lx-%llx\"", (unsigned long)len, plat_stat(path, &st) ? 0ull : (unsigned long long)st.mtime_ms);
    snprintf(extra, sizeof extra, "%sETag: %s\r\n", cc, etag);
    http_respond(c, rq, 200, ctype_of(path), extra, data, len);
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

/* ---------------------------------------------------------------- the page ---------------- */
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

static int has_token_cookie(req_t *rq)
{
    char want[96];
    snprintf(want, sizeof want, "pawhubtkn=%s", g_token);
    size_t wl = strlen(want);
    for (const char *p = rq->cookie; (p = strstr(p, want)); p++)
        if ((p == rq->cookie || p[-1] == ' ' || p[-1] == ';') && (p[wl] == 0 || p[wl] == ';')) return 1;
    return 0;
}

static void serve_page(conn_t *c, req_t *rq)
{
    char tk[96];
    if (qget(rq->query, "tkn", tk, sizeof tk)) {
        if (strcmp(tk, g_token)) { http_respond(c, rq, 403, NULL, NULL, "bad token", 9); return; }
        /* the token becomes a cookie and leaves the address bar */
        char extra[512];
        snprintf(extra, sizeof extra, "Set-Cookie: pawhubtkn=%s; Path=/; HttpOnly; SameSite=Strict\r\nLocation: /\r\n", g_token);
        http_respond(c, rq, 302, NULL, extra, NULL, 0);
        return;
    }
    if (!has_token_cookie(rq)) {
        const char *m = "PawHub for QRX OS One: start it with APPS:pawhub/Start (the access token is missing).\n";
        http_respond(c, rq, 403, NULL, NULL, m, strlen(m));
        return;
    }
    char path[1200], *html; size_t hl;
    path_join(path, sizeof path, g_web, "index.html");
    if (plat_read_file(path, &html, &hl, 0)) { http_respond(c, rq, 500, NULL, NULL, "index.html missing", 18); return; }
    buf_t cfg; buf_init(&cfg);
    buf_printf(&cfg, "{\"port\":%d,\"token\":\"%s\",\"static\":\"/static/%s\",\"version\":", g_port, g_token, g_static);
    buf_json_str(&cfg, PAWHUB_VERSION, strlen(PAWHUB_VERSION));
    buf_adds(&cfg, ",\"home\":");
    buf_json_str(&cfg, g_home, strlen(g_home));
    buf_adds(&cfg, ",\"repository\":");
    if (g_repo[0]) buf_json_str(&cfg, g_repo, strlen(g_repo)); else buf_adds(&cfg, "null");
    buf_adds(&cfg, ",\"oauthClientId\":");
    buf_json_str(&cfg, g_oauth, strlen(g_oauth));
    buf_printf(&cfg, ",\"cpus\":%d,\"platform\":\"%s\"}", plat_cpu_count(),
#ifdef __AROS__
               "aros"
#else
               "posix"
#endif
    );
    char base[128];
    snprintf(base, sizeof base, "/static/%s/", g_static);
    const char *pairs[] = { "{{PAWHUB_CONFIG}}", cfg.p, "{{PAWHUB_BASE}}", base, NULL };
    buf_t out; buf_init(&out);
    replace_all(&out, html, pairs);
    http_respond(c, rq, 200, "text/html; charset=utf-8", "Cache-Control: no-store\r\n", out.p, out.n);
    buf_free(&out); buf_free(&cfg);
    free(html);
}

/* ---------------------------------------------------------------- API: git ---------------- */
/* Frames of a git answer: 1 byte kind ('1' stdout, '2' stderr, 'x' exit code as text), 4 bytes
 * big-endian length, the data. Sent as HTTP chunks, so the UI sees progress while git runs. */
typedef struct { gp_out o; conn_t *c; volatile int cancel; buf_t pend; } git_stream;

static void frame(buf_t *b, char kind, const char *d, size_t n)
{
    unsigned char h[5] = { (unsigned char)kind, (unsigned char)(n >> 24), (unsigned char)(n >> 16), (unsigned char)(n >> 8), (unsigned char)n };
    buf_add(b, h, 5);
    buf_add(b, d, n);
}

static void git_flush(git_stream *s)
{
    if (s->pend.n) { if (http_chunk(s->c, s->pend.p, s->pend.n)) s->cancel = 1; s->pend.n = 0; }
}

static void git_write(gp_out *o, int fd, const char *d, size_t n)
{
    git_stream *s = (git_stream *)o;
    if (!n || s->cancel) return;
    frame(&s->pend, fd == 2 ? '2' : '1', d, n);
    /* stdout is gathered (fewer chunks); stderr (progress) goes out at once */
    if (fd == 2 || s->pend.n >= 65536) git_flush(s);
}

/* The request body: "GP1\0" cwd "\0" nargs "\0" args... nenv "\0" env... then stdin (the rest).
 * NUL separated, so that argument lists and messages of any length and content pass unchanged. */
static const char *take(const char **p, const char *end)
{
    const char *s = *p;
    const char *z = memchr(s, 0, (size_t)(end - s));
    if (!z) return NULL;
    *p = z + 1;
    return s;
}

static void api_git(conn_t *c, req_t *rq)
{
    const char *p = rq->body, *end = rq->body ? rq->body + rq->bodylen : NULL;
    const char *magic = p ? take(&p, end) : NULL;
    if (!magic || strcmp(magic, "GP1")) { http_respond(c, rq, 400, NULL, NULL, "body", 4); return; }
    const char *cwd = take(&p, end), *na = cwd ? take(&p, end) : NULL;
    int argc = na ? atoi(na) : -1;
    if (argc < 0 || argc > 100000) { http_respond(c, rq, 400, NULL, NULL, "args", 4); return; }
    char **argv = calloc((size_t)argc + 1, sizeof *argv);
    for (int i = 0; i < argc; i++) if (!(argv[i] = (char *)take(&p, end))) { free(argv); http_respond(c, rq, 400, NULL, NULL, "args", 4); return; }
    const char *ne = take(&p, end);
    int envc = ne ? atoi(ne) : -1;
    if (envc < 0 || envc > 10000) { free(argv); http_respond(c, rq, 400, NULL, NULL, "env", 3); return; }
    char **env = calloc((size_t)envc + 1, sizeof *env);
    for (int i = 0; i < envc; i++) if (!(env[i] = (char *)take(&p, end))) { free(argv); free(env); http_respond(c, rq, 400, NULL, NULL, "env", 3); return; }
    git_stream s;
    memset(&s, 0, sizeof s);
    s.o.write = git_write; s.o.cancel = &s.cancel; s.c = c;
    buf_init(&s.pend);
    http_stream_begin(c, "application/octet-stream");
    int64_t t0 = plat_now_ms();
    int code = gp_git(cwd, argc, argv, p, (size_t)(end - p), env, &s.o);
    if (g_verbose) {
        buf_t l; buf_init(&l);
        for (int i = 0; i < argc; i++) { buf_addc(&l, ' '); buf_adds(&l, argv[i]); }
        LOG("git%s -> %d (%lld ms)", l.p ? l.p : "", code, (long long)(plat_now_ms() - t0));
        buf_free(&l);
    }
    char t[16];
    int tl = snprintf(t, sizeof t, "%d", code);
    frame(&s.pend, 'x', t, (size_t)tl);
    git_flush(&s);
    http_stream_end(c);
    buf_free(&s.pend);
    free(argv); free(env);
}

/* ---------------------------------------------------------------- API: the rest ----------- */
static void api_cred(conn_t *c, req_t *rq, const char *op)
{
    char svc[512], acc[512];
    qget(rq->query, "service", svc, sizeof svc);
    qget(rq->query, "account", acc, sizeof acc);
    buf_t b; buf_init(&b);
    if (!strcmp(op, "get")) {
        buf_t v; buf_init(&v);
        if (cred_get(svc, acc, &v)) buf_json_str(&b, v.p ? v.p : "", v.n); else buf_adds(&b, "null");
        buf_free(&v);
    } else if (!strcmp(op, "set")) {
        buf_adds(&b, cred_set(svc, acc, rq->body ? rq->body : "") ? "false" : "true");
    } else if (!strcmp(op, "delete")) {
        buf_adds(&b, cred_delete(svc, acc) ? "true" : "false");
    } else { http_respond(c, rq, 404, NULL, NULL, "no such call", 12); buf_free(&b); return; }
    http_json(c, rq, 200, &b);
    buf_free(&b);
}

static void api_fetch(conn_t *c, req_t *rq)
{
    char url[4096], method[16];
    if (!qget(rq->query, "url", url, sizeof url)) { http_respond(c, rq, 400, NULL, NULL, "url", 3); return; }
    if (!qget(rq->query, "method", method, sizeof method)) snprintf(method, sizeof method, "GET");
    char **hs = qparams(rq->query, "h");
    buf_t hd; buf_init(&hd);
    for (char **p = hs; p && *p; p++) if (!strpbrk(*p, "\r\n")) { buf_adds(&hd, *p); buf_adds(&hd, "\r\n"); }
    qfree(hs);
    int status = 0;
    buf_t rh, rb; buf_init(&rh); buf_init(&rb);
    int r = fetch_https(method, url, hd.p, rq->body, rq->bodylen, &status, &rh, &rb);
    if (r) http_errno(c, rq, -r);
    else {
        char extra[64];
        snprintf(extra, sizeof extra, "X-PawHub-Status: %d\r\nCache-Control: no-store\r\n", status);
        http_respond(c, rq, 200, "application/octet-stream", extra, rb.p ? rb.p : "", rb.n);
    }
    buf_free(&hd); buf_free(&rh); buf_free(&rb);
}

/* Starts CMD for URL. On AROS through a small script in the home (NAME): it sets the shell's local
 * variable PawHubURL and runs CMD in the same shell, so an Execute'd script there sees it. A script
 * started with Execute from a program (NIL: input) or from the boot shell does not get its .key
 * arguments on AROS (Execute puts them into the input buffer of the shell's standard input), and
 * the system may have no ENV: for global variables. */
static char g_home_native[1100];
static int launch_with_url(const char *cmd, const char *url, const char *name)
{
#ifdef __AROS__
    char f[1200];
    buf_t b; buf_init(&b);
    path_join(f, sizeof f, g_home_native, name);
    buf_adds(&b, "Set PawHubURL ");
    buf_adds(&b, url);
    buf_adds(&b, "\n");
    buf_adds(&b, cmd);
    buf_adds(&b, "\n");
    int r = plat_write_file(f, b.p, b.n);
    buf_free(&b);
    if (r) return r;
    char x[1300];
    snprintf(x, sizeof x, "Execute %s", f);
    return plat_launch(x);
#else
    (void)url; (void)name;
    return plat_launch(cmd);
#endif
}

static void api_open(conn_t *c, req_t *rq)
{
    char url[4096];
    if (!qget(rq->query, "url", url, sizeof url) || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) {
        http_respond(c, rq, 400, NULL, NULL, "url", 3); return;
    }
    if (strpbrk(url, "\"*\n\r ")) { http_respond(c, rq, 400, NULL, NULL, "url", 3); return; }
    int r = -ENOSYS;
    if (g_open[0]) {
        buf_t cmd; buf_init(&cmd);
        const char *pairs[] = { "%u", url, NULL };
        replace_all(&cmd, g_open, pairs);
        r = launch_with_url(cmd.p, url, "Launch-Open");
        buf_free(&cmd);
    }
    buf_t b; buf_init(&b);
    buf_adds(&b, r ? "false" : "true");
    http_json(c, rq, 200, &b);
    buf_free(&b);
}

static void api_pick(conn_t *c, req_t *rq)
{
    char title[256], start[1024], out[1024];
    qget(rq->query, "title", title, sizeof title);
    qget(rq->query, "start", start, sizeof start);
    buf_t b; buf_init(&b);
    if (!plat_pick_folder(title[0] ? title : "Choose a folder", start, out, sizeof out)) buf_json_str(&b, out, strlen(out));
    else buf_adds(&b, "null");
    http_json(c, rq, 200, &b);
    buf_free(&b);
}

static void api(conn_t *c, req_t *rq, const char *op)
{
    if (!strcmp(op, "git")) { api_git(c, rq); return; }
    if (!strncmp(op, "fs/", 3)) { fsapi(c, rq, op + 3); return; }
    if (!strncmp(op, "cred/", 5)) { api_cred(c, rq, op + 5); return; }
    if (!strcmp(op, "fetch")) { api_fetch(c, rq); return; }
    if (!strcmp(op, "open")) { api_open(c, rq); return; }
    if (!strcmp(op, "pick-folder")) { api_pick(c, rq); return; }
    if (!strcmp(op, "ping")) { buf_t b; buf_init(&b); buf_adds(&b, "true"); http_json(c, rq, 200, &b); buf_free(&b); return; }
    http_respond(c, rq, 404, NULL, NULL, "no such call", 12);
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
    if (strncmp(rq->path, "/api/", 5) || strcmp(rq->path + strlen(rq->path) - 3, "git"))
        LOG("%s %s", rq->method, rq->path);
    if (!host_ok(rq->host)) { http_respond(c, rq, 403, NULL, NULL, "bad host", 8); return; }
    char *p = rq->path;
    size_t tl = strlen(g_token);
    if (!strncmp(p, "/api/", 5)) {
        if (strncmp(p + 5, g_token, tl) || p[5 + tl] != '/') { http_respond(c, rq, 403, NULL, NULL, "forbidden", 9); return; }
        api(c, rq, p + 6 + tl);
        return;
    }
    if (strcmp(rq->method, "GET") && strcmp(rq->method, "HEAD")) { http_respond(c, rq, 405, NULL, NULL, "method", 6); return; }
    url_decode(p);
    if (!strcmp(p, "/") || !strcmp(p, "/index.html")) { serve_page(c, rq); return; }
    size_t sl = strlen(g_static);
    if (!strncmp(p, "/static/", 8) && !strncmp(p + 8, g_static, sl) && p[8 + sl] == '/') {
        serve_static(c, rq, g_web, p + 9 + sl, 1);
        return;
    }
    if (!strcmp(p, "/favicon.ico") || !strcmp(p, "/logo.png")) { serve_static(c, rq, g_web, "static/logo-64.png", 0); return; }
    http_respond(c, rq, 404, NULL, NULL, "not found", 9);
}

static void conn_count(int d)
{
    pthread_mutex_lock(&g_conn_mu);
    g_conns += d;
    if (d > 0) g_seen_request = 1;
    pthread_mutex_unlock(&g_conn_mu);
}

static void *conn_thread(void *arg)
{
    conn_t *c = arg;
#ifdef TCP_NODELAY
    int one = 1;
    setsockopt(c->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#endif
    req_t *rq = malloc(sizeof *rq);
    while (rq) {
        int r = http_read_request(c, rq);
        if (r == -1) break;
        if (r < 0) { rq->keepalive = 0; http_respond(c, rq, r == -3 ? 413 : 400, NULL, NULL, "bad request", 11); break; }
        handle(c, rq);
        free(rq->body);
        rq->body = NULL;
        if (!rq->keepalive || c->dead) break;
    }
    free(rq);
    close(c->fd);
    free(c);
    conn_count(-1);
    return NULL;
}

/* ---------------------------------------------------------------- main -------------------- */
static void usage(void)
{
    fprintf(stderr, "usage: pawhub-server [--web DIR] [--home DIR] [--ca FILE] [--port N] [--browser CMD] [--open CMD]\n"
                    "                     [--cache MB] [--token T] [--idle-exit S] [-v] [REPOSITORY]\n");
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

/* "Work:src/repo" → "/Work/src/repo": the UI and libgit2 use Unix style paths (posixc maps them) */
static void to_unix_path(char *p, size_t cap)
{
    char *colon = strchr(p, ':');
    if (!colon || p[0] == '/') return;
    char u[1100];
    snprintf(u, sizeof u, "/%.*s%s%s", (int)(colon - p), p, colon[1] ? "/" : "", colon + 1);
    snprintf(p, cap, "%s", u);
}

/* pawhub-server --git DIR ARGS...: one git command on the console (tests: tests/difftest.py
 * compares it with git itself); stdin is read when PAWHUB_STDIN is set */
static void cli_write(gp_out *o, int fd, const char *d, size_t n) { (void)o; fwrite(d, 1, n, fd == 2 ? stderr : stdout); }

static int cli_git(int argc, char **argv)
{
    char home[1024];
    snprintf(home, sizeof home, "%s", getenv("PAWHUB_HOME") ? getenv("PAWHUB_HOME") : (getenv("HOME") ? getenv("HOME") : "/tmp"));
    gp_git_init(home, getenv("PAWHUB_CA"));
    if (getenv("PAWHUB_VERBOSE")) g_verbose = 1;
    buf_t in; buf_init(&in);
    if (getenv("PAWHUB_STDIN") && *getenv("PAWHUB_STDIN")) {
        char *t = malloc(65536); size_t n;
        while (t && (n = fread(t, 1, 65536, stdin)) > 0) buf_add(&in, t, n);
        free(t);
    }
    extern char **environ;
    gp_out o = { cli_write, NULL, NULL };
    int code = gp_git(argv[0], argc - 1, argv + 1, in.p, in.n, environ, &o);
    fflush(stdout);
    buf_free(&in);
    gp_git_shutdown();
    return code;
}

static int server_main(int argc, char **argv);

/* The work runs in a thread with 1 MB of stack: on AROS a program gets the stack of the shell that
 * starts it (Run without "Stack": 64 KB, too little for libgit2 and mbedTLS: "Stack extends out of
 * range"); this makes pawhub-server independent of it. main waits for the thread (AROS does not
 * take kindly to threads that outlive main). */
struct main_args { int argc; char **argv; int ret; };
static void *main_thread(void *p) { struct main_args *a = p; a->ret = server_main(a->argc, a->argv); return NULL; }

int main(int argc, char **argv)
{
    struct main_args a = { argc, argv, 1 };
    pthread_attr_t at;
    pthread_t t;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1024 * 1024);
    if (pthread_create(&t, &at, main_thread, &a)) return server_main(argc, argv);
    pthread_join(t, NULL);
    pthread_attr_destroy(&at);
    return a.ret;
}

static int server_main(int argc, char **argv)
{
    const char *browser = NULL, *token = NULL;
    if (argc >= 3 && !strcmp(argv[1], "--git")) return cli_git(argc - 2, argv + 2);
    plat_init();
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
#ifdef __AROS__
    snprintf(g_web, sizeof g_web, "PROGDIR:web");
    snprintf(g_home, sizeof g_home, "/SYS/Home/PawHub");
    snprintf(g_ca, sizeof g_ca, "PROGDIR:cacert.pem");
#else
    snprintf(g_home, sizeof g_home, "%s/.pawhub", getenv("HOME") ? getenv("HOME") : "/tmp");
#endif
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "-v")) g_verbose = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) usage();
        else if (a[0] == '-' && a[1] == '-' && !v) usage();
        else if (!strcmp(a, "--web")) { snprintf(g_web, sizeof g_web, "%s", v); i++; }
        else if (!strcmp(a, "--home")) { snprintf(g_home, sizeof g_home, "%s", v); i++; }
        else if (!strcmp(a, "--ca")) { snprintf(g_ca, sizeof g_ca, "%s", v); i++; }
        else if (!strcmp(a, "--port")) { g_port = atoi(v); i++; }
        else if (!strcmp(a, "--browser")) { browser = v; i++; }
        else if (!strcmp(a, "--open")) { snprintf(g_open, sizeof g_open, "%s", v); i++; }
        else if (!strcmp(a, "--cache")) { g_cache_max = (size_t)atoi(v) << 20; i++; }
        else if (!strcmp(a, "--token")) { token = v; i++; }
        else if (!strcmp(a, "--idle-exit")) { g_idle_exit = atoi(v); i++; }
        else if (!strcmp(a, "--oauth-client-id")) { snprintf(g_oauth, sizeof g_oauth, "%s", v); i++; }
        else if (a[0] == '-') usage();
        /* "{REPOSITORY}": the script's argument was not put in (AROS's Execute, see launch_with_url) */
        else if (a[0] == '{' && a[strlen(a) - 1] == '}') LOG("ignoring the unsubstituted argument %s", a);
        else snprintf(g_repo, sizeof g_repo, "%s", a);
    }
#ifndef __AROS__
    if (!g_ca[0]) snprintf(g_ca, sizeof g_ca, "%.1000s/../cacert.pem", g_web);
#endif
    to_unix_path(g_home, sizeof g_home);
#ifdef __AROS__
    /* mbedTLS and libgit2 open the CA file with fopen(): in Unix path mode (nixmain.o) */
    if (!strncmp(g_ca, "PROGDIR:", 8)) {
        int qrx_program_path(char *buf, size_t n, int unix);
        char prog[1024];
        if (!qrx_program_path(prog, sizeof prog, 1)) {
            char *sl = strrchr(prog, '/');
            if (sl) { *sl = 0; char t[1100]; snprintf(t, sizeof t, "%s/%s", prog, g_ca + 8); snprintf(g_ca, sizeof g_ca, "%s", t); }
        }
    } else to_unix_path(g_ca, sizeof g_ca);
#endif
    to_unix_path(g_repo, sizeof g_repo);
    size_t rl = strlen(g_repo);
    while (rl > 1 && g_repo[rl - 1] == '/') g_repo[--rl] = 0;
    if (token) snprintf(g_token, sizeof g_token, "%s", token);
    else {
        unsigned char r[16];
        plat_random(r, sizeof r);
        for (int i = 0; i < 16; i++) snprintf(g_token + 2 * i, 3, "%02x", r[i]);
    }
    /* the static prefix changes with every build of the UI, so caches never mix builds */
    {
        char p[1200];
        fstat_t st;
        path_join(p, sizeof p, g_web, "renderer.js");
        unsigned long m = plat_stat(p, &st) ? 0 : (unsigned long)(st.mtime_ms / 1000);
        snprintf(g_static, sizeof g_static, "gp1-%lx", m);
        if (!m) fprintf(stderr, "pawhub: warning: no UI in %s\n", g_web);
    }
    /* home: settings, credentials, the git configuration (~/.gitconfig) */
    char hn[1100], f[1200];
    if (path_to_native(g_home, hn, sizeof hn)) { fprintf(stderr, "pawhub: bad home %s\n", g_home); return 1; }
    plat_mkdir(hn);
    snprintf(g_home_native, sizeof g_home_native, "%s", hn);
    path_join(g_fs_trash, sizeof g_fs_trash, hn, "Trash");
    path_join(f, sizeof f, hn, "credentials");
    cred_init(f);
    fetch_init(g_ca);
    gp_git_init(g_home, g_ca);
    int ls = -1;
    for (int k = 0; k < 20 && ls < 0; k++) { ls = listen_on(g_port); if (ls < 0) g_port++; }
    if (ls < 0) { perror("pawhub: listen"); return 1; }
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/?tkn=%s", g_port, g_token);
    printf("PAWHUB READY %s\n", url);
    fflush(stdout);
    if (browser) {
        buf_t cmd; buf_init(&cmd);
        const char *pairs[] = { "%u", url, NULL };
        replace_all(&cmd, browser, pairs);
        if (launch_with_url(cmd.p, url, "Launch-Browser")) fprintf(stderr, "pawhub: could not start the browser: %s\n", cmd.p);
        buf_free(&cmd);
    }
    pthread_attr_t at;
    pthread_attr_init(&at);
    /* libgit2 (pack index, diff) wants more stack than a plain request */
    pthread_attr_setstacksize(&at, 1024 * 1024);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int idle = 0;
    for (;;) {
        struct pollfd pf = { ls, POLLIN, 0 };
        int pr = poll(&pf, 1, 1000);
        if (pr == 0 || (pr > 0 && !(pf.revents & POLLIN))) {
            if (g_idle_exit > 0) {
                pthread_mutex_lock(&g_conn_mu);
                int busy = g_conns > 0 || !g_seen_request;
                pthread_mutex_unlock(&g_conn_mu);
                idle = busy ? 0 : idle + 1;
                if (idle >= g_idle_exit) break;
            }
            continue;
        }
        if (pr < 0) continue;
        int fd = accept(ls, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; perror("pawhub: accept"); continue; }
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
    gp_git_shutdown();
    pthread_attr_destroy(&at);
    return 0;
}
