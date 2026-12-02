/*
 * Search for qrxcode-server: globs, the directory walk, text search on all cores (one walker,
 * N worker threads) and file-name search with a cached file list.
 */
#include "qrxcode.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------- globs ------------------- */
/* VS Code's glob subset: ** (any number of path segments), * and ? within a segment, {a,b},
 * [abc] / [!abc] / [^abc]. Matching is case-sensitive on POSIX and case-insensitive on AROS,
 * whose file systems ignore case. */
#ifdef __AROS__
#define FOLD(c) tolower((unsigned char)(c))
#else
#define FOLD(c) ((unsigned char)(c))
#endif

static int gm(const char *g, const char *p);

static int gm_brace(const char *g, const char *p)
{
    /* g points at '{': try each alternative followed by the rest after the matching '}' */
    const char *end = g + 1;
    int depth = 1;
    while (*end && depth) { if (*end == '{') depth++; else if (*end == '}') depth--; if (depth) end++; }
    if (!*end) return *p == '{' && gm(g + 1, p + 1);
    const char *rest = end + 1;
    const char *a = g + 1;
    while (a <= end) {
        const char *b = a;
        int d = 0;
        while (b < end && (d || *b != ',')) { if (*b == '{') d++; else if (*b == '}') d--; b++; }
        char tmp[1024];
        size_t la = (size_t)(b - a), lr = strlen(rest);
        if (la + lr < sizeof tmp) {
            memcpy(tmp, a, la); memcpy(tmp + la, rest, lr + 1);
            if (gm(tmp, p)) return 1;
        }
        a = b + 1;
    }
    return 0;
}

static int gm(const char *g, const char *p)
{
    for (;;) {
        switch (*g) {
        case 0: return *p == 0;
        case '*':
            if (g[1] == '*') {
                /* "**" alone as a segment matches zero or more segments */
                const char *r = g + 2;
                if (*r == '/') {
                    r++;
                    for (const char *q = p;; ) {
                        if (gm(r, q)) return 1;
                        q = strchr(q, '/');
                        if (!q) return 0;
                        q++;
                    }
                }
                for (const char *q = p;; q++) { if (gm(r, q)) return 1; if (!*q) return 0; }
            }
            for (const char *q = p;; q++) {
                if (gm(g + 1, q)) return 1;
                if (!*q || *q == '/') return 0;
            }
        case '?':
            if (!*p || *p == '/') return 0;
            g++; p++; break;
        case '{': return gm_brace(g, p);
        case '[': {
            const char *q = g + 1;
            int neg = *q == '!' || *q == '^';
            if (neg) q++;
            int in = 0;
            if (!*p) return 0;
            while (*q && *q != ']') {
                char lo = *q, hi = lo;
                if (q[1] == '-' && q[2] && q[2] != ']') { hi = q[2]; q += 3; } else q++;
                if (FOLD(*p) >= FOLD(lo) && FOLD(*p) <= FOLD(hi)) in = 1;
            }
            if (*q != ']') { if (*p != '[') return 0; g++; p++; break; }
            if (in == neg || *p == '/') return 0;
            g = q + 1; p++;
            break;
        }
        default:
            if (FOLD(*g) != FOLD(*p)) return 0;
            g++; p++;
        }
    }
}

int glob_match(const char *glob, const char *path)
{
    if (glob[0] == '/') glob++;
    return gm(glob, path);
}

static int any_glob(const char **globs, const char *rel, int is_dir)
{
    if (!globs) return 0;
    for (; *globs; globs++) {
        if (glob_match(*globs, rel)) return 1;
        if (is_dir) {
            /* a glob that ends in a slash and two stars also excludes the directory itself */
            size_t l = strlen(*globs);
            if (l > 3 && !strcmp(*globs + l - 3, "/**")) {
                char tmp[1024];
                if (l - 3 < sizeof tmp) {
                    memcpy(tmp, *globs, l - 3); tmp[l - 3] = 0;
                    if (glob_match(tmp, rel)) return 1;
                }
            }
        }
    }
    return 0;
}

/* includes: a file matches when there are none, or one matches; a directory is always walked */
static int included(const char **inc, const char *rel)
{
    if (!inc || !*inc) return 1;
    return any_glob(inc, rel, 0);
}

/* ---------------------------------------------------------------- walk -------------------- */
typedef int (*walk_fn)(void *ctx, const char *native, const char *rel, const fstat_t *st);

typedef struct {
    const char **excludes;
    walk_fn fn;
    void *ctx;
    char native[1024];
    char rel[1024];
    size_t nlen, rlen;
    volatile int *cancel;
    int stop;
    long budget;                  /* entries left; protects against enormous trees */
} walk_t;

static int walk_dir(walk_t *w);

typedef struct { char *names; size_t n, cap; int count; } names_t;

static int collect(void *ctx, const char *name, const fstat_t *st)
{
    names_t *nm = ctx;
    size_t l = strlen(name);
    if (nm->n + l + 2 + sizeof(fstat_t) > nm->cap) {
        size_t c = nm->cap ? nm->cap * 2 : 4096;
        while (c < nm->n + l + 2 + sizeof(fstat_t)) c *= 2;
        char *p = realloc(nm->names, c);
        if (!p) return -1;
        nm->names = p; nm->cap = c;
    }
    nm->names[nm->n++] = (char)(st->type & FT_DIR ? 'd' : 'f');
    memcpy(nm->names + nm->n, st, sizeof *st); nm->n += sizeof *st;
    memcpy(nm->names + nm->n, name, l + 1); nm->n += l + 1;
    nm->count++;
    return 0;
}

static int walk_dir(walk_t *w)
{
    /* read the whole directory first, so that no directory lock stays open while recursing
     * (AROS handlers and the host share keep few of them cheaply) */
    names_t nm = { 0 };
    if (plat_list(w->native, collect, &nm)) { free(nm.names); return 0; }
    size_t off = 0;
    for (int i = 0; i < nm.count && !w->stop; i++) {
        char kind = nm.names[off++];
        fstat_t st;
        memcpy(&st, nm.names + off, sizeof st); off += sizeof st;
        const char *name = nm.names + off; off += strlen(name) + 1;
        if (w->cancel && *w->cancel) { w->stop = 1; break; }
        if (--w->budget < 0) { w->stop = 1; break; }
        size_t on = w->nlen, orl = w->rlen;
        char u8[512];
        size_t ul = name_to_utf8(name, u8, sizeof u8);
        if (w->rlen + ul + 2 >= sizeof w->rel || w->nlen + strlen(name) + 2 >= sizeof w->native) continue;
        if (w->rlen) w->rel[w->rlen++] = '/';
        memcpy(w->rel + w->rlen, u8, ul + 1); w->rlen += ul;
        char tmp[1024];
        path_join(tmp, sizeof tmp, w->native, name);
        strcpy(w->native, tmp); w->nlen = strlen(tmp);
        if (!any_glob(w->excludes, w->rel, kind == 'd')) {
            if (kind == 'd') {
                if (!(st.type & FT_SYMLINK)) walk_dir(w);
            } else if (w->fn(w->ctx, w->native, w->rel, &st)) w->stop = 1;
        }
        w->native[on] = 0; w->nlen = on;
        w->rel[orl] = 0; w->rlen = orl;
    }
    free(nm.names);
    return 0;
}

static void walk(const char *root, const char **excludes, walk_fn fn, void *ctx, volatile int *cancel, long budget)
{
    walk_t *w = calloc(1, sizeof *w);
    if (!w) return;
    w->excludes = excludes; w->fn = fn; w->ctx = ctx; w->cancel = cancel; w->budget = budget;
    snprintf(w->native, sizeof w->native, "%s", root);
    w->nlen = strlen(w->native);
    walk_dir(w);
    free(w);
}

/* ---------------------------------------------------------------- text search ------------- */
typedef struct job { char *native, *rel; uint64_t size; struct job *next; } job;

typedef struct {
    const grep_opts_t *o;
    rx_t *rx;
    unsigned char fold[256];
    unsigned char *needle;
    size_t nlen;
    size_t skip[256];
    pthread_mutex_t mu;           /* queue, results, emit */
    pthread_cond_t cv, space;
    job *head, *tail;
    int queued, done_walking;
    size_t results;
    int limit_hit;
    volatile int *cancel;
    emit_fn emit;
    void *ectx;
    long files, bytes;
    pthread_t th[16];             /* workers, started as the queue fills (grep_enqueue) */
    int nt, started;
} grep_t;

static void *grep_worker(void *arg);

/* one more worker; with g->mu held. Starting a thread costs more on AROS than a small search, so
 * a search starts with one and adds one each time the queue holds more than 8 files per worker */
static void grep_spawn(grep_t *g)
{
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&g->th[g->started], &at, grep_worker, g) == 0) g->started++;
    pthread_attr_destroy(&at);
}

static size_t u16_cols(const unsigned char *s, size_t n)
{
    size_t c = 0;
    for (size_t i = 0; i < n; i++) {
        if ((s[i] & 0xc0) != 0x80) c += s[i] >= 0xf0 ? 2 : 1;
    }
    return c;
}

static int is_wordc(unsigned c) { return c >= 128 || isalnum((int)c) || c == '_'; }

/* Horspool search over the whole buffer; returns the next match position or -1 */
static long lit_find(grep_t *g, const unsigned char *s, size_t n, size_t from)
{
    size_t m = g->nlen;
    if (m == 0 || n < m) return -1;
    const unsigned char *nd = g->needle, *f = g->fold;
    size_t i = from;
    unsigned char last = nd[m - 1];
    while (i + m <= n) {
        unsigned char c = f[s[i + m - 1]];
        if (c == last) {
            size_t j = 0;
            while (j + 1 < m && f[s[i + j]] == nd[j]) j++;
            if (j + 1 >= m) return (long)i;
        }
        i += g->skip[c];
    }
    return -1;
}

typedef struct { size_t a, b; } rng;

/* adds one line with its matches to out */
static void add_line(grep_t *g, buf_t *out, int *first, long lineno, const unsigned char *ls, size_t ll,
                     const rng *r, int nr)
{
    (void)g;
    /* the preview: the whole line when short, otherwise a window that starts a little before
     * the first match (VS Code shows about 250 characters anyway) */
    size_t from = 0, to = ll;
    if (ll > 400) {
        from = r[0].a > 60 ? r[0].a - 60 : 0;
        while (from > 0 && (ls[from] & 0xc0) == 0x80) from--;
        to = from + 400 < ll ? from + 400 : ll;
        while (to < ll && (ls[to] & 0xc0) == 0x80) to++;
    }
    size_t off16 = u16_cols(ls, from);
    buf_adds(out, *first ? "[" : ",[");
    *first = 0;
    buf_printf(out, "%ld,", lineno);
    buf_json_str(out, (const char *)ls + from, to - from);
    buf_printf(out, ",%lu,[", (unsigned long)off16);
    for (int i = 0; i < nr; i++) {
        size_t s16 = u16_cols(ls, r[i].a), e16 = s16 + u16_cols(ls + r[i].a, r[i].b - r[i].a);
        buf_printf(out, "%s[%lu,%lu]", i ? "," : "", (unsigned long)s16, (unsigned long)e16);
    }
    buf_adds(out, "]]");
}

static int take_result(grep_t *g)
{
    int ok;
    pthread_mutex_lock(&g->mu);
    ok = g->results < g->o->max_results;
    if (ok) g->results++; else g->limit_hit = 1;
    pthread_mutex_unlock(&g->mu);
    return ok;
}

static void grep_buffer(grep_t *g, const char *rel, const unsigned char *s, size_t n, buf_t *out)
{
    int first = 1, any = 0;
    rng r[64];
    if (!g->rx) {
        long lineno = 0;
        size_t lstart = 0, scanned = 0;           /* lines counted up to scanned */
        long p = lit_find(g, s, n, 0);
        long cur_line = -1;
        size_t cur_ls = 0, cur_le = 0;
        int nr = 0;
        while (p >= 0) {
            size_t a = (size_t)p, b = a + g->nlen;
            if (g->o->word && ((a > 0 && is_wordc(s[a - 1]) && is_wordc(g->needle[0])) ||
                               (b < n && is_wordc(s[b]) && is_wordc(g->needle[g->nlen - 1])))) {
                p = lit_find(g, s, n, a + 1);
                continue;
            }
            /* line of a: count newlines from scanned */
            while (scanned < a) {
                const unsigned char *q = memchr(s + scanned, '\n', a - scanned);
                if (!q) { scanned = a; break; }
                lineno++;
                scanned = (size_t)(q - s) + 1;
                lstart = scanned;
            }
            if (lineno != cur_line) {
                if (nr) { if (!any) { any = 1; } add_line(g, out, &first, cur_line, s + cur_ls, cur_le - cur_ls, r, nr); }
                nr = 0;
                if (!take_result(g)) return;
                cur_line = lineno; cur_ls = lstart;
                const unsigned char *e = memchr(s + a, '\n', n - a);
                cur_le = e ? (size_t)(e - s) : n;
                if (cur_le > cur_ls && s[cur_le - 1] == '\r') cur_le--;
            }
            if (b > cur_le) b = cur_le;               /* a needle with a newline: cut at the line */
            if (nr < 64) { r[nr].a = a - cur_ls; r[nr].b = b - cur_ls; nr++; }
            p = lit_find(g, s, n, a + (g->nlen ? g->nlen : 1));
        }
        if (nr) add_line(g, out, &first, cur_line, s + cur_ls, cur_le - cur_ls, r, nr);
    } else {
        size_t ls = 0;
        long lineno = 0;
        while (ls <= n) {
            const unsigned char *e = memchr(s + ls, '\n', n - ls);
            size_t le = e ? (size_t)(e - s) : n, lend = le;
            if (lend > ls && s[lend - 1] == '\r') lend--;
            int nr = 0;
            size_t at = 0, ms, me;
            while (nr < 64 && at <= lend - ls && rx_search(g->rx, (const char *)s + ls, lend - ls, at, &ms, &me)) {
                if (g->o->word && ((ms > 0 && is_wordc(s[ls + ms - 1])) || (me < lend - ls && is_wordc(s[ls + me])))) {
                    at = ms + 1;
                    continue;
                }
                r[nr].a = ms; r[nr].b = me; nr++;
                at = me > ms ? me : me + 1;
            }
            if (nr) {
                if (!take_result(g)) return;
                add_line(g, out, &first, lineno, s + ls, lend - ls, r, nr);
            }
            if (!e) break;
            ls = le + 1;
            lineno++;
            if (g->cancel && *g->cancel) return;
        }
    }
    (void)rel;
}

static void *grep_worker(void *arg)
{
    grep_t *g = arg;
    buf_t out;
    buf_init(&out);
    for (;;) {
        pthread_mutex_lock(&g->mu);
        while (!g->head && !g->done_walking) pthread_cond_wait(&g->cv, &g->mu);
        job *j = g->head;
        if (j) { g->head = j->next; if (!g->head) g->tail = NULL; g->queued--; pthread_cond_signal(&g->space); }
        int stop = g->limit_hit || (g->cancel && *g->cancel);
        pthread_mutex_unlock(&g->mu);
        if (!j) break;
        if (!stop) {
            /* to the end of the file: the size in a directory listing can be behind (AROS) */
            char *data = NULL;
            size_t got = 0;
            if (plat_read_file(j->native, &data, &got, g->o->max_file_size) == 0) {
                /* binary files (a NUL byte near the start) are skipped, as ripgrep does */
                if (got && !memchr(data, 0, got < 8192 ? got : 8192)) {
                    out.n = 0;
                    buf_adds(&out, "{\"f\":");
                    buf_json_str(&out, j->rel, strlen(j->rel));
                    buf_adds(&out, ",\"l\":[");
                    size_t before = out.n;
                    grep_buffer(g, j->rel, (const unsigned char *)data, got, &out);
                    if (out.n > before) {
                        buf_adds(&out, "]}\n");
                        pthread_mutex_lock(&g->mu);
                        g->emit(g->ectx, out.p, out.n);
                        pthread_mutex_unlock(&g->mu);
                    }
                }
                pthread_mutex_lock(&g->mu);
                g->files++; g->bytes += (long)got;
                pthread_mutex_unlock(&g->mu);
                free(data);
            }
        }
        free(j->native); free(j);
    }
    buf_free(&out);
    return NULL;
}

static int grep_enqueue(void *ctx, const char *native, const char *rel, const fstat_t *st)
{
    grep_t *g = ctx;
    if (!included(g->o->includes, rel)) return 0;
    if (g->o->max_file_size && st->size > g->o->max_file_size) return 0;
    size_t ln = strlen(native) + 1, lr = strlen(rel) + 1;
    job *j = malloc(sizeof *j);
    char *mem = malloc(ln + lr);
    if (!j || !mem) { free(j); free(mem); return 0; }
    memcpy(mem, native, ln); memcpy(mem + ln, rel, lr);
    j->native = mem; j->rel = mem + ln; j->size = st->size; j->next = NULL;
    pthread_mutex_lock(&g->mu);
    while (g->queued > 256 && !g->limit_hit) pthread_cond_wait(&g->space, &g->mu);
    int stop = g->limit_hit;
    if (!stop) {
        if (g->tail) g->tail->next = j; else g->head = j;
        g->tail = j; g->queued++;
        if (g->started < g->nt && (g->started == 0 || g->queued > 8 * g->started)) grep_spawn(g);
        pthread_cond_signal(&g->cv);
    }
    pthread_mutex_unlock(&g->mu);
    if (stop) { free(mem); free(j); return 1; }
    return 0;
}

int search_text(const char *root, const grep_opts_t *o, emit_fn emit, void *ctx, volatile int *cancel)
{
    grep_t *g = calloc(1, sizeof *g);
    if (!g) return -ENOMEM;
    g->o = o; g->emit = emit; g->ectx = ctx; g->cancel = cancel;
    pthread_mutex_init(&g->mu, NULL);
    pthread_cond_init(&g->cv, NULL);
    pthread_cond_init(&g->space, NULL);
    if (o->is_regex) {
        const char *err = "bad pattern";
        g->rx = rx_compile(o->pattern, !o->case_sensitive, &err);
        if (!g->rx) {
            buf_t b; buf_init(&b);
            buf_adds(&b, "{\"error\":");
            buf_json_str(&b, err, strlen(err));
            buf_adds(&b, "}\n");
            emit(ctx, b.p, b.n);
            buf_free(&b);
            free(g);
            return -EINVAL;
        }
    } else {
        for (int c = 0; c < 256; c++) g->fold[c] = (unsigned char)(o->case_sensitive || c >= 128 ? c : tolower(c));
        g->nlen = strlen(o->pattern);
        g->needle = malloc(g->nlen + 1);
        for (size_t i = 0; i < g->nlen; i++) g->needle[i] = g->fold[(unsigned char)o->pattern[i]];
        for (int c = 0; c < 256; c++) g->skip[c] = g->nlen ? g->nlen : 1;
        for (size_t i = 0; i + 1 < g->nlen; i++) g->skip[g->needle[i]] = g->nlen - 1 - i;
    }
    int nt = o->threads > 0 ? o->threads : plat_cpu_count();
    if (nt < 1) nt = 1;
    if (nt > 16) nt = 16;
    g->nt = nt;
    walk(root, o->excludes, grep_enqueue, g, cancel, 2000000);
    pthread_mutex_lock(&g->mu);
    g->done_walking = 1;
    int started = g->started;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->mu);
    if (!started) grep_worker(g);         /* no thread could be started: search in this one */
    for (int i = 0; i < started; i++) pthread_join(g->th[i], NULL);
    buf_t b; buf_init(&b);
    buf_printf(&b, "{\"done\":1,\"limitHit\":%s,\"files\":%ld,\"bytes\":%ld}\n", g->limit_hit ? "true" : "false", g->files, g->bytes);
    emit(ctx, b.p, b.n);
    buf_free(&b);
    rx_free(g->rx);
    free(g->needle);
    pthread_mutex_destroy(&g->mu);
    pthread_cond_destroy(&g->cv);
    pthread_cond_destroy(&g->space);
    free(g);
    return 0;
}

/* ---------------------------------------------------------------- file search ------------- */
typedef struct {
    char *key;                    /* root + excludes */
    char *paths;                  /* NUL-separated relative paths */
    size_t n, cap;
    long count;
    int64_t made;
} flist_t;

static pthread_mutex_t fl_mu = PTHREAD_MUTEX_INITIALIZER;
static flist_t fl_cache[4];
static int fl_next;
static volatile int fl_gen;

void search_invalidate(void) { fl_gen++; }

/* AROS 64's libpthread set up statically initialised mutexes on first use without a lock: two
 * threads at once destroyed the semaphore (fixed in aros-qrx 4f568b4, but programs linked with an
 * older SDK keep the old code). Initialised here, while the program has only one thread. */
void search_init(void) { pthread_mutex_init(&fl_mu, NULL); }

static int fl_add(void *ctx, const char *native, const char *rel, const fstat_t *st)
{
    (void)native; (void)st;
    flist_t *f = ctx;
    size_t l = strlen(rel) + 1;
    if (f->n + l > f->cap) {
        size_t c = f->cap ? f->cap * 2 : 65536;
        char *p = realloc(f->paths, c);
        if (!p) return 1;
        f->paths = p; f->cap = c;
    }
    memcpy(f->paths + f->n, rel, l);
    f->n += l;
    f->count++;
    return 0;
}

/* the characters of pattern (minus spaces) in order, case-insensitively */
static int fuzzy(const char *pat, const char *s)
{
    for (; *pat; pat++) {
        if (*pat == ' ') continue;
        int c = tolower((unsigned char)*pat);
        if (c == '\\') c = '/';
        while (*s && tolower((unsigned char)*s) != c) s++;
        if (!*s) return 0;
        s++;
    }
    return 1;
}

int search_files(const char *root, const char *pattern, const char **includes, const char **excludes,
                 size_t max_results, emit_fn emit, void *ctx)
{
    buf_t key; buf_init(&key);
    buf_adds(&key, root);
    for (const char **e = excludes; e && *e; e++) { buf_addc(&key, '\n'); buf_adds(&key, *e); }
    static int fl_seen_gen[4];
    pthread_mutex_lock(&fl_mu);
    flist_t *f = NULL;
    int64_t now = plat_now_ms();
    for (int i = 0; i < 4; i++)
        if (fl_cache[i].key && !strcmp(fl_cache[i].key, key.p) && fl_seen_gen[i] == fl_gen && now - fl_cache[i].made < 30000)
            f = &fl_cache[i];
    if (!f) {
        int i = fl_next; fl_next = (fl_next + 1) % 4;
        f = &fl_cache[i];
        free(f->key); free(f->paths);
        memset(f, 0, sizeof *f);
        f->key = strdup(key.p);
        fl_seen_gen[i] = fl_gen;
        walk(root, excludes, fl_add, f, NULL, 2000000);
        f->made = plat_now_ms();
        LOG("file list %s: %ld files in %ld ms", root, f->count, (long)(f->made - now));
    }
    buf_t out; buf_init(&out);
    size_t hits = 0;
    int limit = 0;
    for (size_t off = 0; off < f->n; ) {
        const char *p = f->paths + off;
        off += strlen(p) + 1;
        if (!fuzzy(pattern, p) || !included(includes, p)) continue;
        if (hits >= max_results) { limit = 1; break; }
        hits++;
        buf_json_str(&out, p, strlen(p));
        buf_addc(&out, '\n');
        if (out.n > 32768) { emit(ctx, out.p, out.n); out.n = 0; }
    }
    pthread_mutex_unlock(&fl_mu);
    buf_printf(&out, "{\"done\":1,\"limitHit\":%s}\n", limit ? "true" : "false");
    emit(ctx, out.p, out.n);
    buf_free(&out);
    buf_free(&key);
    return 0;
}
