/*
 * gitpaw-server: HTTP/1.1 on the loopback interface (keep-alive, chunked answers for git output).
 * The same request handling as qrxcode-server (tools/code-oss/server), as a module.
 */
#include "gitpaw.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#ifdef __AROS__
#include <sys/socket.h>
ssize_t send(int fd, const void *b, size_t n, int flags);
ssize_t recv(int fd, void *b, size_t n, int flags);
#else
#include <sys/socket.h>
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

int http_send_all(conn_t *c, const void *d, size_t n)
{
    const char *p = d;
    while (n && !c->dead) {
        ssize_t r = send(c->fd, p, n, MSG_NOSIGNAL);
        if (r < 0) { if (errno == EINTR) continue; c->dead = 1; return -1; }
        p += r; n -= (size_t)r;
    }
    return c->dead ? -1 : 0;
}

static const char *reason(int code)
{
    switch (code) {
    case 200: return "OK"; case 204: return "No Content"; case 302: return "Found"; case 304: return "Not Modified";
    case 400: return "Bad Request"; case 403: return "Forbidden"; case 404: return "Not Found";
    case 405: return "Method Not Allowed"; case 409: return "Conflict"; case 413: return "Payload Too Large";
    case 502: return "Bad Gateway";
    }
    return "Internal Server Error";
}

void http_respond(conn_t *c, req_t *rq, int code, const char *type, const char *extra, const void *body, size_t n)
{
    char h[1024];
    int l = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Length: %lu\r\nContent-Type: %s\r\nConnection: %s\r\n"
                     "X-Content-Type-Options: nosniff\r\n%s\r\n",
                     code, reason(code), (unsigned long)n, type ? type : "text/plain", rq->keepalive ? "keep-alive" : "close",
                     extra ? extra : "");
    if (l < 0 || l >= (int)sizeof h) l = (int)strlen(h);
    if (n && n < 65536) {
        /* one send for small answers: fewer trips through the host door */
        char *all = malloc((size_t)l + n);
        if (all) {
            memcpy(all, h, (size_t)l); memcpy(all + l, body, n);
            http_send_all(c, all, (size_t)l + n);
            free(all);
            return;
        }
    }
    http_send_all(c, h, (size_t)l);
    if (n && strcmp(rq->method, "HEAD")) http_send_all(c, body, n);
}

void http_json(conn_t *c, req_t *rq, int code, buf_t *b)
{
    http_respond(c, rq, code, "application/json; charset=utf-8", "Cache-Control: no-store\r\n", b->p ? b->p : "", b->n);
}

/* Node's error codes, so that the fs shim can throw errors that look like Node's */
static const char *errno_code(int e)
{
    switch (e) {
    case ENOENT: return "ENOENT"; case EEXIST: return "EEXIST"; case ENOTEMPTY: return "ENOTEMPTY";
    case ENOTDIR: return "ENOTDIR"; case EISDIR: return "EISDIR"; case EACCES: return "EACCES";
    case EPERM: return "EPERM"; case EROFS: return "EROFS"; case EINVAL: return "EINVAL"; case EBUSY: return "EBUSY";
    case EXDEV: return "EXDEV"; case ENOSPC: return "ENOSPC";
    }
    return "EIO";
}

void http_errno(conn_t *c, req_t *rq, int err)
{
    buf_t b; buf_init(&b);
    buf_printf(&b, "{\"code\":\"%s\",\"errno\":%d,\"message\":", errno_code(err), -err);
    const char *m = strerror(err);
    buf_json_str(&b, m, strlen(m));
    buf_addc(&b, '}');
    http_json(c, rq, err == ENOENT ? 404 : 409, &b);
    buf_free(&b);
}

void http_stream_begin(conn_t *c, const char *type)
{
    char h[512];
    int l = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: %s\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: keep-alive\r\n\r\n", type);
    http_send_all(c, h, (size_t)l);
}

int http_chunk(conn_t *c, const void *d, size_t n)
{
    if (!n) return c->dead ? -1 : 0;
    char h[24];
    int l = snprintf(h, sizeof h, "%lx\r\n", (unsigned long)n);
    if (n < 16384) {
        char tmp[16384 + 32];
        memcpy(tmp, h, (size_t)l); memcpy(tmp + l, d, n); memcpy(tmp + l + n, "\r\n", 2);
        return http_send_all(c, tmp, (size_t)l + n + 2);
    }
    if (http_send_all(c, h, (size_t)l) || http_send_all(c, d, n) || http_send_all(c, "\r\n", 2)) return -1;
    return 0;
}

void http_stream_end(conn_t *c) { http_send_all(c, "0\r\n\r\n", 5); }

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

int http_read_request(conn_t *c, req_t *rq)
{
    char *end;
    while (!(end = find_crlf2(c->in, c->inlen))) if (read_more(c)) return -1;
    size_t hl = (size_t)(end - c->in) + 4;
    *end = 0;
    memset(rq, 0, offsetof(req_t, target));
    rq->target[0] = rq->host[0] = rq->cookie[0] = rq->ifnone[0] = rq->ctype[0] = rq->auth[0] = rq->accept[0] = 0;
    rq->clen = 0; rq->body = NULL; rq->bodylen = 0;
    char *line = c->in;
    char *nl = strstr(line, "\r\n");
    if (nl) *nl = 0;
    char ver[16] = "";
    if (sscanf(line, "%7s %16383s %15s", rq->method, rq->target, ver) < 2) return -1;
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
            else if (!strcasecmp(h, "Content-Type")) hdr_copy(rq->ctype, sizeof rq->ctype, v);
            else if (!strcasecmp(h, "Accept")) hdr_copy(rq->accept, sizeof rq->accept, v);
            else if (!strcasecmp(h, "Content-Length")) rq->clen = atoll(v);
            else if (!strcasecmp(h, "Connection")) {
                while (*v == ' ') v++;
                if (!strncasecmp(v, "close", 5)) rq->keepalive = 0;
                else if (!strncasecmp(v, "keep-alive", 10)) rq->keepalive = 1;
            } else if (!strcasecmp(h, "Transfer-Encoding")) return -2;   /* not sent by fetch()/XHR */
        }
        h = e ? e + 2 : NULL;
    }
    size_t have = c->inlen - hl;
    if (rq->clen < 0 || rq->clen > (1LL << 30)) return -3;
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

void url_decode(char *s)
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

char **qparams(const char *query, const char *key)
{
    size_t kl = strlen(key), cnt = 0;
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t l = amp ? (size_t)(amp - p) : strlen(p);
        if (l >= kl + 1 && p[kl] == '=' && !strncmp(p, key, kl)) cnt++;
        p = amp ? amp + 1 : NULL;
    }
    char **v = calloc(cnt + 1, sizeof *v);
    if (!v) return NULL;
    size_t i = 0;
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t l = amp ? (size_t)(amp - p) : strlen(p);
        if (l >= kl + 1 && p[kl] == '=' && !strncmp(p, key, kl)) {
            v[i] = malloc(l - kl);
            if (v[i]) { memcpy(v[i], p + kl + 1, l - kl - 1); v[i][l - kl - 1] = 0; url_decode(v[i]); i++; }
        }
        p = amp ? amp + 1 : NULL;
    }
    return v;
}

void qfree(char **v) { for (char **p = v; p && *p; p++) free(*p); free(v); }

int qget(const char *query, const char *key, char *dst, size_t cap)
{
    char **v = qparams(query, key);
    int ok = v && v[0];
    if (ok) snprintf(dst, cap, "%s", v[0]);
    else if (cap) dst[0] = 0;
    qfree(v);
    return ok;
}

long qlong(const char *query, const char *key, long def)
{
    char t[32];
    return qget(query, key, t, sizeof t) && *t ? atol(t) : def;
}

const char *ctype_of(const char *p)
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
    if (!strcmp(d, "txt") || !strcmp(d, "md")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}
