/*
 * pawhub-server: files for the UI's fs shim (Node's fs and fs/promises, sync and async).
 * Paths come in Unix style (/Work/src/repo); on AROS they go to dos.library through the
 * platform code of the Code - OSS port (plat_aros.c: Lock/Examine/ExAll, Open/Read/Write).
 *
 *   fs/stat?p=        {"type":1|2|65|66,"size":N,"mtime":ms,"ctime":ms,"ro":bool}
 *   fs/readdir?p=     [["name",type],...]
 *   fs/read?p=        the bytes
 *   fs/write?p=[&append=1]   body = the bytes
 *   fs/mkdir?p=[&r=1]
 *   fs/rm?p=[&r=1][&force=1]
 *   fs/rename?from=&to=
 *   fs/copy?from=&to=
 *   fs/mkdtemp?prefix=   a new directory below the temporary directory, its path
 *   fs/trash?p=          moves a file to <home>/Trash (Discard changes keeps what it throws away)
 * Errors: {"code":"ENOENT",...} with status 404/409 (http_errno).
 */
#include "pawhub.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int npath(req_t *rq, const char *key, char *native, size_t cap)
{
    char u[4096];
    if (!qget(rq->query, key, u, sizeof u) || u[0] != '/') return -EINVAL;
    return path_to_native(u, native, cap) ? -EACCES : 0;
}

static void ok_json(conn_t *c, req_t *rq, const char *v)
{
    buf_t b; buf_init(&b);
    buf_adds(&b, v);
    http_json(c, rq, 200, &b);
    buf_free(&b);
}

typedef struct { buf_t *b; int first; } ls_ctx;

static int ls_cb(void *ctx, const char *name, const fstat_t *st)
{
    ls_ctx *l = ctx;
    char u8[1024];
    size_t n = name_to_utf8(name, u8, sizeof u8);
    buf_adds(l->b, l->first ? "[" : ",[");
    l->first = 0;
    buf_json_str(l->b, u8, n);
    buf_printf(l->b, ",%d]", st->type);
    return 0;
}

static int append_file(const char *native, const char *d, size_t n)
{
    char *old = NULL; size_t ol = 0;
    int r = plat_read_file(native, &old, &ol, 0);
    if (r && r != -ENOENT) return r;
    buf_t b; buf_init(&b);
    if (old) buf_add(&b, old, ol);
    buf_add(&b, d, n);
    r = plat_write_file(native, b.p ? b.p : "", b.n);
    buf_free(&b);
    free(old);
    return r;
}

char g_fs_trash[1100];       /* <home>/Trash (native), set by main */

int fsapi(conn_t *c, req_t *rq, const char *op)
{
    char p[2048], q[2048];
    int r;
    if (!strcmp(op, "stat")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        fstat_t st;
        if ((r = plat_stat(p, &st))) goto err;
        buf_t b; buf_init(&b);
        buf_printf(&b, "{\"type\":%d,\"size\":%llu,\"mtime\":%lld,\"ctime\":%lld,\"ro\":%s}", st.type,
                   (unsigned long long)st.size, (long long)st.mtime_ms, (long long)st.ctime_ms, st.readonly ? "true" : "false");
        http_json(c, rq, 200, &b);
        buf_free(&b);
        return 0;
    }
    if (!strcmp(op, "readdir")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        buf_t b; buf_init(&b);
        ls_ctx l = { &b, 1 };
        if ((r = plat_list(p, ls_cb, &l))) { buf_free(&b); goto err; }
        buf_adds(&b, l.first ? "[]" : "]");
        http_json(c, rq, 200, &b);
        buf_free(&b);
        return 0;
    }
    if (!strcmp(op, "read")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        char *d; size_t n;
        if ((r = plat_read_file(p, &d, &n, 0))) goto err;
        http_respond(c, rq, 200, "application/octet-stream", "Cache-Control: no-store\r\n", d, n);
        free(d);
        return 0;
    }
    if (!strcmp(op, "write")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        const char *d = rq->body ? rq->body : "";
        r = qlong(rq->query, "append", 0) ? append_file(p, d, rq->bodylen) : plat_write_file(p, d, rq->bodylen);
        if (r) goto err;
        ok_json(c, rq, "true");
        return 0;
    }
    if (!strcmp(op, "mkdir")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        if (qlong(rq->query, "r", 0)) {
            /* each level, like mkdir -p */
            for (char *s = p + 1; *s; s++) {
                if (*s != '/' || s[-1] == ':') continue;
                *s = 0;
                fstat_t st;
                if (plat_stat(p, &st)) plat_mkdir(p);
                *s = '/';
            }
            fstat_t st;
            r = plat_stat(p, &st) ? plat_mkdir(p) : (st.type & FT_DIR ? 0 : -ENOTDIR);
        } else r = plat_mkdir(p);
        if (r) goto err;
        ok_json(c, rq, "true");
        return 0;
    }
    if (!strcmp(op, "rm")) {
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        r = plat_remove(p, (int)qlong(rq->query, "r", 0));
        if (r == -ENOENT && qlong(rq->query, "force", 0)) r = 0;
        if (r) goto err;
        ok_json(c, rq, "true");
        return 0;
    }
    if (!strcmp(op, "rename") || !strcmp(op, "copy")) {
        if ((r = npath(rq, "from", p, sizeof p)) || (r = npath(rq, "to", q, sizeof q))) goto err;
        r = op[0] == 'r' ? plat_rename(p, q, 1) : plat_copy(p, q, 1);
        if (r) goto err;
        ok_json(c, rq, "true");
        return 0;
    }
    if (!strcmp(op, "trash")) {
        /* "move to trash" (Discard changes): AROS has no trash can, PawHub keeps one in its home */
        if ((r = npath(rq, "p", p, sizeof p))) goto err;
        plat_mkdir(g_fs_trash);
        const char *base = strrchr(p, '/');
        if (!base) base = strrchr(p, ':');
        base = base ? base + 1 : p;
        char dst[2048];
        snprintf(q, sizeof q, "%lld-%s", (long long)plat_now_ms(), base);
        path_join(dst, sizeof dst, g_fs_trash, q);
        if ((r = plat_rename(p, dst, 0))) goto err;
        ok_json(c, rq, "true");
        return 0;
    }
    if (!strcmp(op, "mkdtemp")) {
        char prefix[256], dir[512], u[600];
        qget(rq->query, "prefix", prefix, sizeof prefix);
        for (char *s = prefix; *s; s++) if (*s == '/' || *s == ':') *s = '_';
        for (int tries = 0; tries < 20; tries++) {
            unsigned char rnd[4];
            plat_random(rnd, sizeof rnd);
#ifdef __AROS__
            snprintf(u, sizeof u, "/T/%s%02x%02x%02x%02x", prefix, rnd[0], rnd[1], rnd[2], rnd[3]);
#else
            snprintf(u, sizeof u, "/tmp/%s%02x%02x%02x%02x", prefix, rnd[0], rnd[1], rnd[2], rnd[3]);
#endif
            if (path_to_native(u, dir, sizeof dir)) break;
            if (!plat_mkdir(dir)) {
                buf_t b; buf_init(&b);
                buf_json_str(&b, u, strlen(u));
                http_json(c, rq, 200, &b);
                buf_free(&b);
                return 0;
            }
        }
        r = -EIO;
        goto err;
    }
    http_respond(c, rq, 404, NULL, NULL, "no such call", 12);
    return 0;
err:
    http_errno(c, rq, -r);
    return 0;
}
