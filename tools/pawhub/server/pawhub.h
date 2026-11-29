/*
 * pawhub-server: the native half of PawHub (GitHub Desktop 3.7.1 for QRX OS One 64).
 *
 * GitHub Desktop is an Electron program: its window is a web page (React) that runs git through
 * Node.js. QRX OS One has no Node.js and no Electron (V8 has no m68k backend), but it has
 * ThunderCat (Gecko). PawHub runs GitHub Desktop's own interface in ThunderCat and replaces the
 * Node.js/Electron side with this native program:
 *
 *   ThunderCat ── PawHub UI (GitHub Desktop renderer) ──HTTP──► pawhub-server
 *                                                               ├ git      git command lines on libgit2 (gp_git.c)
 *                                                               ├ fs       files (Node's fs, sync and async)
 *                                                               ├ cred     credential store (keytar)
 *                                                               ├ fetch    HTTPS for github.com endpoints without CORS
 *                                                               └ static   the UI, from a RAM cache
 *
 * Builds for m68k64-unknown-aros and, for tests, for Linux. File helpers and platform code
 * (plat_aros.c / plat_posix.c, util.c) are shared with the Code - OSS port (tools/code-oss/server).
 */
#ifndef PAWHUB_H
#define PAWHUB_H

#include "../../code-oss/server/qrxcode.h"     /* buf_t, plat_*, path helpers, LOG */
#include <stdint.h>

#define PAWHUB_VERSION "1.0-qrx1 (GitHub Desktop 3.7.1, libgit2 1.9.7)"

/* ---- HTTP (http.c) ------------------------------------------------------------------------ */
typedef struct {
    int fd;
    char in[16384];
    size_t inlen;
    int dead;
} conn_t;

typedef struct {
    char method[8];
    char target[16384];
    char *path, *query;
    char host[256], cookie[1024], ifnone[128], ctype[128], auth[512], accept[128];
    long long clen;
    int keepalive;
    char *body;
    size_t bodylen;
} req_t;

int http_read_request(conn_t *c, req_t *rq);
int http_send_all(conn_t *c, const void *d, size_t n);
void http_respond(conn_t *c, req_t *rq, int code, const char *type, const char *extra, const void *body, size_t n);
void http_json(conn_t *c, req_t *rq, int code, buf_t *b);
void http_errno(conn_t *c, req_t *rq, int err);
void http_stream_begin(conn_t *c, const char *type);
int http_chunk(conn_t *c, const void *d, size_t n);
void http_stream_end(conn_t *c);
void url_decode(char *s);
char **qparams(const char *query, const char *key);
void qfree(char **v);
int qget(const char *query, const char *key, char *dst, size_t cap);
long qlong(const char *query, const char *key, long def);
const char *ctype_of(const char *p);

/* ---- git (gp_git.c and gp_*.c) ------------------------------------------------------------ */
/* Output of one git command: stdout and stderr go to the sink (streamed to the UI as frames). */
typedef struct gp_out {
    void (*write)(struct gp_out *o, int fd, const char *d, size_t n);   /* fd 1 or 2 */
    void *ctx;
    volatile int *cancel;
} gp_out;

typedef struct {
    const char *cwd;             /* working directory (Unix style: /Work/src/repo) */
    int argc;
    char **argv;                 /* argv[0] is the subcommand (after the global options) */
    const char *in;              /* stdin */
    size_t inlen;
    char **env;                  /* NAME=VALUE, NULL-terminated */
    gp_out *out;
} gp_cmd;

/* runs "git <args>" and returns the exit code */
int gp_git(const char *cwd, int argc, char **argv, const char *in, size_t inlen, char **env, gp_out *out);
void gp_git_init(const char *home, const char *cafile);
void gp_git_shutdown(void);

/* ---- credentials (cred.c) ----------------------------------------------------------------- */
void cred_init(const char *file);
/* keytar: service/account → password */
int cred_get(const char *service, const char *account, buf_t *out);   /* 1 found, 0 not */
int cred_set(const char *service, const char *account, const char *password);
int cred_delete(const char *service, const char *account);
/* for git over https: the token stored by the UI for a host ("GitHub - https://api.github.com") */
int cred_for_host(const char *host, buf_t *user, buf_t *pass);

/* ---- HTTPS client (fetch.c) ---------------------------------------------------------------- */
void fetch_init(const char *cafile);
/* one request; the answer (status line, headers, body) goes to the UI unchanged */
int fetch_https(const char *method, const char *url, const char *headers, const char *body, size_t bodylen,
                int *status, buf_t *rhead, buf_t *rbody);

#endif
