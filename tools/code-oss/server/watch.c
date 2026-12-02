/*
 * File watching for qrxcode-server.
 *
 * AROS has no inotify; its notification (StartNotify) needs one request per file or directory
 * and is not supported by every handler (the host share among them). The watcher therefore
 * compares snapshots: every interval it walks each watched tree (up to max_entries entries per
 * watch, directories excluded by the watch's globs) and reports what was created, changed or
 * deleted. Changes made through the server itself are reported at once (watch_emit), so the
 * editor never waits for the poll after its own saves.
 *
 * Events are kept in a ring; the browser long-polls /events?since=N.
 */
#include "qrxcode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NWATCH 64
#define NEVENTS 4096

typedef struct { char *rel; int64_t mtime; uint64_t size; int dir; } ent;

typedef struct {
    int used, id, recursive;
    char *uri;                    /* the watched URI path */
    char native[1024];
    char **excludes;
    ent *snap; size_t nsnap;
    int primed;
} watch_t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static watch_t watches[NWATCH];
static int next_id = 1;
static struct { uint64_t seq; int type; char *path; } ring[NEVENTS];
static uint64_t seq_next = 1;
static int interval = 1500, max_ent = 5000;
static volatile int quit;
static pthread_t watcher;
static int watcher_started;

static void push_locked(int type, const char *path)
{
    uint64_t s = seq_next++;
    int i = (int)(s % NEVENTS);
    free(ring[i].path);
    ring[i].seq = s; ring[i].type = type; ring[i].path = strdup(path);
    pthread_cond_broadcast(&cv);
}

void watch_emit(int type, const char *uri_path)
{
    pthread_mutex_lock(&mu);
    push_locked(type, uri_path);
    pthread_mutex_unlock(&mu);
    search_invalidate();
}

static int ent_cmp(const void *a, const void *b) { return strcmp(((const ent *)a)->rel, ((const ent *)b)->rel); }

typedef struct { ent *v; size_t n, cap; size_t max; char **ex; } snapb;

static int glob_any(char **g, const char *rel)
{
    for (; g && *g; g++) if (glob_match(*g, rel)) return 1;
    return 0;
}

static void snap_dir(snapb *b, const char *native, const char *rel, int recursive);

typedef struct { snapb *b; const char *native, *rel; int recursive; } sctx;

static int snap_cb(void *c, const char *name, const fstat_t *st)
{
    sctx *s = c;
    snapb *b = s->b;
    if (b->n >= b->max) return 1;
    char u8[512], r[1024], nat[1024];
    name_to_utf8(name, u8, sizeof u8);
    if (*s->rel) snprintf(r, sizeof r, "%s/%s", s->rel, u8); else snprintf(r, sizeof r, "%s", u8);
    if (glob_any(b->ex, r)) return 0;
    if (b->n == b->cap) {
        size_t c2 = b->cap ? b->cap * 2 : 256;
        ent *v = realloc(b->v, sizeof *v * c2);
        if (!v) return 1;
        b->v = v; b->cap = c2;
    }
    ent *e = &b->v[b->n++];
    e->rel = strdup(r); e->mtime = st->mtime_ms; e->size = st->size; e->dir = (st->type & FT_DIR) != 0;
    if (e->dir && s->recursive && !(st->type & FT_SYMLINK)) {
        path_join(nat, sizeof nat, s->native, name);
        snap_dir(b, nat, r, 1);
    }
    return 0;
}

static void snap_dir(snapb *b, const char *native, const char *rel, int recursive)
{
    sctx c = { b, native, rel, recursive };
    plat_list(native, snap_cb, &c);
}

static void snap_free(ent *v, size_t n) { for (size_t i = 0; i < n; i++) free(v[i].rel); free(v); }

static void report(watch_t *w, int type, const char *rel)
{
    char p[2048];
    size_t l = strlen(w->uri);
    snprintf(p, sizeof p, "%s%s%s", w->uri, l && w->uri[l - 1] == '/' ? "" : "/", rel);
    push_locked(type, p);
}

static void scan(int slot)
{
    pthread_mutex_lock(&mu);
    watch_t *w = &watches[slot];
    if (!w->used) { pthread_mutex_unlock(&mu); return; }
    int id = w->id, rec = w->recursive;
    char native[1024];
    snprintf(native, sizeof native, "%s", w->native);
    snapb b = { NULL, 0, 0, (size_t)max_ent, w->excludes };
    pthread_mutex_unlock(&mu);

    /* a watch on a file: the file itself is the snapshot */
    fstat_t st;
    int is_file = plat_stat(native, &st) == 0 && !(st.type & FT_DIR);
    if (is_file) {
        b.v = malloc(sizeof *b.v);
        if (b.v) { b.v[0].rel = strdup(""); b.v[0].mtime = st.mtime_ms; b.v[0].size = st.size; b.v[0].dir = 0; b.n = 1; }
    } else snap_dir(&b, native, "", rec);
    qsort(b.v, b.n, sizeof *b.v, ent_cmp);

    pthread_mutex_lock(&mu);
    if (!w->used || w->id != id) { pthread_mutex_unlock(&mu); snap_free(b.v, b.n); return; }
    int changed = 0;
    if (w->primed) {
        size_t i = 0, j = 0;
        while (i < w->nsnap || j < b.n) {
            int c = i >= w->nsnap ? 1 : j >= b.n ? -1 : strcmp(w->snap[i].rel, b.v[j].rel);
            if (c < 0) { report(w, FCT_DELETED, w->snap[i].rel); i++; changed = 1; }
            else if (c > 0) { report(w, FCT_CREATED, b.v[j].rel); j++; changed = 1; }
            else {
                if (!b.v[j].dir && (w->snap[i].mtime != b.v[j].mtime || w->snap[i].size != b.v[j].size)) {
                    report(w, FCT_CHANGED, b.v[j].rel);
                    changed = 1;
                }
                i++; j++;
            }
        }
    }
    snap_free(w->snap, w->nsnap);
    w->snap = b.v; w->nsnap = b.n; w->primed = 1;
    pthread_mutex_unlock(&mu);
    if (changed) search_invalidate();
}

static void *watch_thread(void *arg)
{
    (void)arg;
    while (!quit) {
        /* sleep in short steps, so that watch_shutdown does not wait long */
        for (int slept = 0; slept < interval && !quit; slept += 100) {
            struct timespec ts = { 0, 100000000L };
            nanosleep(&ts, NULL);
        }
        for (int i = 0; i < NWATCH && !quit; i++) if (watches[i].used) scan(i);
    }
    return NULL;
}

/* see search_init: explicit initialisation while the program has one thread */
void watch_sync_init(void)
{
    pthread_mutex_init(&mu, NULL);
    pthread_cond_init(&cv, NULL);
}

void watch_init(int interval_ms, int max_entries)
{
    if (interval_ms > 0) interval = interval_ms;
    if (max_entries > 0) max_ent = max_entries;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    watcher_started = pthread_create(&watcher, &at, watch_thread, NULL) == 0;
    pthread_attr_destroy(&at);
}

/* AROS ends a program's other threads badly when main returns while they run: stop the
 * watcher first */
void watch_shutdown(void)
{
    quit = 1;
    if (watcher_started) pthread_join(watcher, NULL);
    watcher_started = 0;
}

int watch_add(const char *uri_path, int recursive, const char **excludes)
{
    char native[1024];
    if (path_to_native(uri_path, native, sizeof native) || !*native) return -1;
    pthread_mutex_lock(&mu);
    /* the same path again (the workbench re-registers after reloads): reuse */
    for (int i = 0; i < NWATCH; i++)
        if (watches[i].used && !strcmp(watches[i].uri, uri_path) && watches[i].recursive == recursive) {
            int id = watches[i].id;
            pthread_mutex_unlock(&mu);
            return id;
        }
    int slot = -1;
    for (int i = 0; i < NWATCH; i++) if (!watches[i].used) { slot = i; break; }
    if (slot < 0) { pthread_mutex_unlock(&mu); return -1; }
    watch_t *w = &watches[slot];
    memset(w, 0, sizeof *w);
    w->used = 1; w->id = next_id++; w->recursive = recursive;
    w->uri = strdup(uri_path);
    snprintf(w->native, sizeof w->native, "%s", native);
    int ne = 0;
    while (excludes && excludes[ne]) ne++;
    w->excludes = calloc((size_t)ne + 1, sizeof *w->excludes);
    for (int i = 0; i < ne && w->excludes; i++) w->excludes[i] = strdup(excludes[i]);
    int id = w->id;
    pthread_mutex_unlock(&mu);
    scan(slot);                   /* the first snapshot, so the next poll can compare */
    return id;
}

void watch_remove(int id)
{
    pthread_mutex_lock(&mu);
    for (int i = 0; i < NWATCH; i++) {
        watch_t *w = &watches[i];
        if (w->used && w->id == id) {
            free(w->uri);
            for (char **e = w->excludes; e && *e; e++) free(*e);
            free(w->excludes);
            snap_free(w->snap, w->nsnap);
            memset(w, 0, sizeof *w);
        }
    }
    pthread_mutex_unlock(&mu);
}

void watch_poll(uint64_t since, int timeout_ms, buf_t *out)
{
    pthread_mutex_lock(&mu);
    if (since == 0 || since > seq_next) since = seq_next;     /* a new client starts now */
    if (seq_next <= since && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        while (seq_next <= since) if (pthread_cond_timedwait(&cv, &mu, &ts)) break;
    }
    if (seq_next > since + NEVENTS) since = seq_next - NEVENTS;
    buf_printf(out, "{\"s\":%llu,\"e\":[", (unsigned long long)seq_next);
    int k = 0;
    for (uint64_t s = since; s < seq_next; s++) {
        int i = (int)(s % NEVENTS);
        if (ring[i].seq != s || !ring[i].path) continue;
        buf_printf(out, "%s[%d,", k++ ? "," : "", ring[i].type);
        buf_json_str(out, ring[i].path, strlen(ring[i].path));
        buf_addc(out, ']');
    }
    buf_adds(out, "]}");
    pthread_mutex_unlock(&mu);
}
