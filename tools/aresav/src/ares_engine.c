/* ARES AV engine layer for QRX OS One 64: libclamav 1.5.4, threads over all EC64 cores,
 * quarantine, preferences, the host's signature downloads. See ares_engine.h and README.md. */
#include <errno.h>
#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <exec/types.h>
#include <dos/dosextens.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <clamav.h>
#include <openssl/crypto.h>
#include "ares_engine.h"

ares_engine_info ares_eng;
ares_job ares_job_state;
static struct cl_engine *engine;
static pthread_mutex_t eng_lock = PTHREAD_MUTEX_INITIALIZER;   /* engine pointer, load/unload */
static struct cl_scan_options scan_opts;

/* ------------------------------------------------------------------ the board, time, paths */
#define QRX_BOARD 0xFFFFFFFF00000000UL
#define QRX_BOARD_MAGIC 0x5152584543363442UL      /* "QRXEC64B" */
static int on_board(void) { return *(volatile uint64_t *)QRX_BOARD == QRX_BOARD_MAGIC; }

/* the cores programs run on: board register $31C, when AROS spreads tasks over the cores ($3C0 = 1,
 * see tools/llama/qrx/compat/qrxllama.c); else every thread shares the core that made it */
int ares_cores(void)
{
    static int n;
    const char *e = getenv("QRX_THREADS");
    if (e && atoi(e) > 0) return atoi(e);
    if (n) return n;
    n = 1;
    if (on_board()) {
        uint32_t cores = *(volatile uint32_t *)(QRX_BOARD + 0x31C);
        uint32_t spread = *(volatile uint32_t *)(QRX_BOARD + 0x3C0);
        if (spread == 1 && cores > 1 && cores <= 64) n = (int)cores;
    }
    return n;
}
/* milliseconds: the board's microsecond clock ($300), one memory read */
unsigned long ares_now_ms(void)
{
    if (on_board()) return (unsigned long)(*(volatile uint64_t *)(QRX_BOARD + 0x300) / 1000u);
    struct timeval tv; gettimeofday(&tv, NULL);
    return (unsigned long)tv.tv_sec * 1000ul + (unsigned long)tv.tv_usec / 1000ul;
}
/* "SYS:Apps/x" -> "/SYS/Apps/x" (AROS's Unix path mode, nixmain.o); relative paths stay */
void ares_to_unix(char *d, int cap, const char *a)
{
    const char *c = strchr(a, ':');
    if (!c) { snprintf(d, cap, "%s", a); return; }
    int n = (int)(c - a);
    if (c[1]) snprintf(d, cap, "/%.*s/%s", n, a, c + 1);
    else snprintf(d, cap, "/%.*s", n, a);
    int l = (int)strlen(d);
    while (l > 1 && d[l - 1] == '/') d[--l] = 0;
}
void ares_to_amiga(char *d, int cap, const char *u)
{
    if (u[0] != '/') { snprintf(d, cap, "%s", u); return; }
    const char *s = strchr(u + 1, '/');
    if (!s) snprintf(d, cap, "%s:", u + 1);
    else snprintf(d, cap, "%.*s:%s", (int)(s - u - 1), u + 1, s + 1);
}
static void U(char *d, int cap, const char *a) { ares_to_unix(d, cap, a); }

void ares_log(const char *fmt, ...)
{
    char p[128], line[700];
    U(p, sizeof p, ARES_LOG_FILE);
    time_t t = time(NULL);
    struct tm tm; localtime_r(&t, &tm);
    int n = (int)strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S  ", &tm);
    va_list ap; va_start(ap, fmt); vsnprintf(line + n, sizeof line - n, fmt, ap); va_end(ap);
    FILE *f = fopen(p, "a");
    if (f) { fprintf(f, "%s\n", line); fclose(f); }
}

/* ------------------------------------------------------------------ preferences */
void ares_prefs_default(ares_prefs *p)
{
    memset(p, 0, sizeof *p);
    p->threads = 0; p->archives = 1; p->heuristics = 1; p->bytecode = 1; p->pua = 0;
    p->max_file_mb = 100; p->autostart = 0; p->auto_quarantine = 0; p->lang = 1;
}
static struct { const char *key; size_t off; } pkeys[] = {
    { "threads", offsetof(ares_prefs, threads) }, { "archives", offsetof(ares_prefs, archives) },
    { "heuristics", offsetof(ares_prefs, heuristics) }, { "bytecode", offsetof(ares_prefs, bytecode) },
    { "pua", offsetof(ares_prefs, pua) }, { "max_file_mb", offsetof(ares_prefs, max_file_mb) },
    { "auto_quarantine", offsetof(ares_prefs, auto_quarantine) }, { "lang", offsetof(ares_prefs, lang) },
};
void ares_prefs_load(ares_prefs *p)
{
    char path[128], line[128];
    ares_prefs_default(p);
    U(path, sizeof path, ARES_PREFS_FILE);
    FILE *f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            for (size_t i = 0; i < sizeof pkeys / sizeof pkeys[0]; i++)
                if (!strcmp(line, pkeys[i].key)) *(int *)((char *)p + pkeys[i].off) = atoi(eq + 1);
        }
        fclose(f);
    }
    U(path, sizeof path, ARES_AUTOSTART);
    struct stat st;
    p->autostart = stat(path, &st) == 0;
    if (p->max_file_mb < 1) p->max_file_mb = 1;
    if (p->max_file_mb > 2048) p->max_file_mb = 2048;
    if (p->threads < 0 || p->threads > 64) p->threads = 0;
    if (p->lang != 2) p->lang = 1;
}
int ares_prefs_save(const ares_prefs *p)
{
    char path[128];
    U(path, sizeof path, ARES_PREFS_FILE);
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    for (size_t i = 0; i < sizeof pkeys / sizeof pkeys[0]; i++)
        fprintf(f, "%s=%d\n", pkeys[i].key, *(const int *)((const char *)p + pkeys[i].off));
    fclose(f);
    /* the Startup-Sequence starts "ARESAV DAEMON" when this file is there */
    U(path, sizeof path, ARES_AUTOSTART);
    if (p->autostart) { FILE *a = fopen(path, "w"); if (a) { fputs("ARES AV: engine ready from boot\n", a); fclose(a); } }
    else unlink(path);
    return 0;
}

/* ------------------------------------------------------------------ databases on disk */
static int is_db_name(const char *n)
{
    static const char *ext[] = { ".cvd", ".cld", ".cud", ".hdb", ".hsb", ".mdb", ".msb", ".ndb", ".ldb", ".cdb",
                                 ".ign2", ".fp", ".sfp", ".ftm", ".pdb", ".wdb", ".gdb", ".yar", ".yara", ".cbc", ".crb", ".cat" };
    const char *d = strrchr(n, '.');
    if (!d) return 0;
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++) if (!strcasecmp(d, ext[i])) return 1;
    return 0;
}
int ares_db_list(ares_dbfile *out, int max)
{
    char dir[128], p[400];
    U(dir, sizeof dir, ARES_DB_DIR);
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (e->d_name[0] == '.' || !is_db_name(e->d_name)) continue;
        ares_dbfile *f = &out[n];
        memset(f, 0, sizeof *f);
        snprintf(f->name, sizeof f->name, "%s", e->d_name);
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0) f->bytes = st.st_size;
        const char *x = strrchr(e->d_name, '.');
        if (!strcasecmp(x, ".cvd") || !strcasecmp(x, ".cld") || !strcasecmp(x, ".cud")) {
            struct cl_cvd *h = cl_cvdhead(p);
            if (h) {
                f->version = h->version; f->sigs = h->sigs; f->ok = 1;
                time_t t = (time_t)h->stime;
                struct tm tm; localtime_r(&t, &tm);
                strftime(f->date, sizeof f->date, "%d.%m.%Y %H:%M", &tm);
                cl_cvdfree(h);
            }
        } else f->ok = 1;
        n++;
    }
    closedir(d);
    return n;
}

/* ------------------------------------------------------------------ the engine */
const char *ares_engine_version(void) { return cl_retver(); }
int ares_engine_init(void)
{
    static int done, rc;
    if (!done) {
        rc = cl_init(CL_INIT_DEFAULT) == CL_SUCCESS ? 0 : -1; done = 1;
        if (getenv("ARES_DEBUG")) cl_debug();      /* libclamav's debug messages on stderr */
    }
    return rc;
}
static cl_error_t load_progress(size_t total, size_t now, void *ctx)
{
    (void)ctx;
    ares_eng.load_total = total; ares_eng.load_done = now;
    return CL_SUCCESS;
}
static cl_error_t compile_progress(size_t total, size_t now, void *ctx)
{
    (void)ctx;
    ares_eng.load_phase = 1; ares_eng.load_total = total; ares_eng.load_done = now;
    return CL_SUCCESS;
}
/* RAM the loaded signatures will take: libclamav's tables come to about 6 times a compressed .cvd/.cld
 * (main.cvd 160 MB -> about 1 GB with daily) and about 3 times a plain database; 64 MB on top for the scans.
 * ARES_NEED_MB overrides the estimate (tests). */
unsigned long ares_db_need_mb(void)
{
    const char *e = getenv("ARES_NEED_MB");
    if (e && atol(e) > 0) return (unsigned long)atol(e);
    ares_dbfile f[24];
    int n = ares_db_list(f, 24);
    unsigned long long need = 64ull << 20;
    for (int i = 0; i < n; i++)
        need += (unsigned long long)f[i].bytes * (f[i].version ? 6 : 3);
    return (unsigned long)(need >> 20);
}
unsigned long ares_free_mb(void) { return (unsigned long)(AvailMem(MEMF_ANY) >> 20); }

int ares_engine_load(const ares_prefs *p)
{
    char db[128], certs[128], tmp[32];
    unsigned long t0 = ares_now_ms();
    ares_eng.state = ARES_ENG_LOADING; ares_eng.load_phase = 0; ares_eng.load_done = ares_eng.load_total = 0;
    ares_eng.error[0] = 0;
    if (ares_engine_init()) { snprintf(ares_eng.error, sizeof ares_eng.error, "cl_init failed"); ares_eng.state = ARES_ENG_FAILED; return -1; }
    /* Not more than the machine has: with its memory used up, AROS 64 stops instead of failing an
     * allocation (a low-memory handler's FreeMem raises an alert under MemListSpinLock, see
     * tools/armithlon/aros-qrx/README.md, "More than 2 GB of RAM"). So check before loading.
     * ARES_MEM_CHECK=0 skips the check. */
    {
        const char *mc = getenv("ARES_MEM_CHECK");
        unsigned long need = ares_db_need_mb(), have = ares_free_mb();
        if (!(mc && *mc == '0') && need > have) {
            snprintf(ares_eng.error, sizeof ares_eng.error,
                     "not enough RAM for the signatures: about %lu MB needed, %lu MB free (more guest RAM: QRX64_RAM)", need, have);
            ares_eng.state = ARES_ENG_FAILED;
            ares_log("engine: %s", ares_eng.error);
            return -1;
        }
    }
    struct cl_engine *e = cl_engine_new();
    if (!e) { snprintf(ares_eng.error, sizeof ares_eng.error, "out of memory"); ares_eng.state = ARES_ENG_FAILED; return -1; }
    U(db, sizeof db, ARES_DB_DIR); U(certs, sizeof certs, ARES_CERTS_DIR); U(tmp, sizeof tmp, "T:");
    cl_engine_set_str(e, CL_ENGINE_TMPDIR, tmp);
    cl_engine_set_str(e, CL_ENGINE_CVDCERTSDIR, certs);
    long long mf = (long long)p->max_file_mb * 1024 * 1024;
    cl_engine_set_num(e, CL_ENGINE_MAX_FILESIZE, mf);
    cl_engine_set_num(e, CL_ENGINE_MAX_SCANSIZE, mf * 4);
    cl_engine_set_num(e, CL_ENGINE_BYTECODE_TIMEOUT, 20000);    /* ms: the bytecode interpreter on the EC64 */
    cl_engine_set_clcb_sigload_progress(e, load_progress, NULL);
    cl_engine_set_clcb_engine_compile_progress(e, compile_progress, NULL);
    unsigned sigs = 0;
    unsigned opts = CL_DB_PHISHING | CL_DB_PHISHING_URLS;
    if (p->bytecode) opts |= CL_DB_BYTECODE;
    if (p->pua) opts |= CL_DB_PUA;
    cl_error_t r = cl_load(db, e, &sigs, opts);
    if (r == CL_SUCCESS) r = cl_engine_compile(e);
    if (r != CL_SUCCESS) {
        snprintf(ares_eng.error, sizeof ares_eng.error, "%s", cl_strerror(r));
        cl_engine_free(e);
        ares_eng.state = ARES_ENG_FAILED;
        ares_log("engine: loading %s failed: %s", ARES_DB_DIR, ares_eng.error);
        return -1;
    }
    memset(&scan_opts, 0, sizeof scan_opts);
    scan_opts.parse = ~0u;
    if (!p->archives) scan_opts.parse &= ~(uint32_t)CL_SCAN_PARSE_ARCHIVE;
    if (p->heuristics) scan_opts.general |= CL_SCAN_GENERAL_HEURISTICS;
    pthread_mutex_lock(&eng_lock);
    struct cl_engine *old = engine;
    engine = e;
    pthread_mutex_unlock(&eng_lock);
    if (old) cl_engine_free(old);
    ares_eng.sigs = sigs;
    ares_eng.db_version = 0; ares_eng.db_time = 0;
    ares_dbfile f[16];
    int n = ares_db_list(f, 16);
    for (int i = 0; i < n; i++) if (f[i].version > ares_eng.db_version && strstr(f[i].name, "daily")) ares_eng.db_version = f[i].version;
    uint32_t dbt = 0;
    int err = 0;
    dbt = (uint32_t)cl_engine_get_num(e, CL_ENGINE_DB_TIME, &err);
    ares_eng.db_time = err ? 0 : dbt;
    ares_eng.load_ms = ares_now_ms() - t0;
    ares_eng.state = ARES_ENG_READY;
    ares_log("engine: %u signatures loaded in %lu ms (ClamAV %s)", sigs, ares_eng.load_ms, cl_retver());
    return 0;
}
struct load_arg { ares_prefs p; void (*done)(void *); void *ud; };
static void *load_thread(void *a)
{
    struct load_arg *la = a;
    ares_engine_load(&la->p);
    if (la->done) la->done(la->ud);
    free(la);
    return NULL;
}
/* threads: detached (the engine loader), or joinable with their handle (the scan job's threads,
 * which ares_job_reap() collects) */
static int spawn_j(void *(*fn)(void *), void *arg, size_t stack, pthread_t *out)
{
    pthread_attr_t at; pthread_t t;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, stack);
    pthread_attr_setdetachstate(&at, out ? PTHREAD_CREATE_JOINABLE : PTHREAD_CREATE_DETACHED);
    int r = pthread_create(out ? out : &t, &at, fn, arg);
    pthread_attr_destroy(&at);
    return r;
}
static int spawn(void *(*fn)(void *), void *arg, size_t stack) { return spawn_j(fn, arg, stack, NULL); }
void ares_engine_load_async(const ares_prefs *p, void (*done)(void *), void *ud)
{
    struct load_arg *la = malloc(sizeof *la);
    if (!la) return;
    la->p = *p; la->done = done; la->ud = ud;
    ares_eng.state = ARES_ENG_LOADING;
    if (spawn(load_thread, la, 2u << 20)) { free(la); ares_eng.state = ARES_ENG_FAILED; snprintf(ares_eng.error, sizeof ares_eng.error, "no thread"); }
}
void ares_engine_unload(void)
{
    pthread_mutex_lock(&eng_lock);
    struct cl_engine *e = engine; engine = NULL;
    pthread_mutex_unlock(&eng_lock);
    if (e) cl_engine_free(e);
    ares_eng.state = ARES_ENG_NONE;
}
/* the engine for one scan; the reference keeps a reload from freeing it underneath */
static struct cl_engine *eng_get(void)
{
    pthread_mutex_lock(&eng_lock);
    struct cl_engine *e = engine;
    if (e) cl_engine_addref(e);
    pthread_mutex_unlock(&eng_lock);
    return e;
}
static int scan_unix(const char *up, char *virus, int vlen, unsigned long *bytes)
{
    struct cl_engine *e = eng_get();
    if (!e) return -1;
    const char *vn = NULL;
    unsigned long scanned = 0;
    struct cl_scan_options o = scan_opts;
    cl_error_t r = cl_scanfile(up, &vn, &scanned, e, &o);
    cl_engine_free(e);           /* drops our reference */
    if (bytes) *bytes = scanned;
    if (r == CL_VIRUS) { if (virus) snprintf(virus, vlen, "%s", vn ? vn : "?"); return 1; }
    return r == CL_CLEAN ? 0 : -1;
}
int ares_scan_one(const char *amiga_path, char *virus, int vlen)
{
    char up[600];
    U(up, sizeof up, amiga_path);
    return scan_unix(up, virus, vlen, NULL);
}

/* ------------------------------------------------------------------ scan jobs */
#define QLEN 128
static struct {
    pthread_mutex_t m; pthread_cond_t not_empty, not_full;
    char path[QLEN][512];
    long long size[QLEN];
    int head, tail, count, closed;
    int workers_left;
    pthread_t walker_t, workers[64];
    int nworkers, nstarted, walker_started;
    ares_prefs prefs;
    char roots[16][512];
    int nroots;
    void (*done)(void *); void *ud;
} J = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER };

static int skip_dir(const char *up)
{
    /* our own folders: the quarantine (scrambled finds) and the signatures (which contain them) */
    return strstr(up, "/ARES/Quarantine") || strstr(up, "/ARES/Signatures") || !strcmp(up, "/T") || !strcmp(up, "/RAM/T");
}
static void push(const char *up, long long size)
{
    pthread_mutex_lock(&J.m);
    while (J.count == QLEN && !ares_job_state.cancel) pthread_cond_wait(&J.not_full, &J.m);
    if (!ares_job_state.cancel) {
        snprintf(J.path[J.tail], sizeof J.path[0], "%s", up);
        J.size[J.tail] = size;
        J.tail = (J.tail + 1) % QLEN; J.count++;
        ares_job_state.files_seen++;
        pthread_cond_signal(&J.not_empty);
    }
    pthread_mutex_unlock(&J.m);
}
static void walk(char *up, int cap, int depth)
{
    struct stat st;
    if (ares_job_state.cancel) return;
    if (lstat(up, &st)) { ares_job_state.errors++; return; }
    if (S_ISREG(st.st_mode)) {
        if (st.st_size > 0 && st.st_size <= (off_t)J.prefs.max_file_mb * 1024 * 1024) push(up, (long long)st.st_size);
        return;
    }
    if (!S_ISDIR(st.st_mode) || depth > 48 || skip_dir(up)) return;
    DIR *d = opendir(up);
    if (!d) { ares_job_state.errors++; return; }
    int l = (int)strlen(up);
    struct dirent *e;
    while (!ares_job_state.cancel && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (l + 2 + (int)strlen(e->d_name) >= cap) continue;
        snprintf(up + l, cap - l, "%s%s", l > 1 ? "/" : "", e->d_name);
        walk(up, cap, depth + 1);
        up[l] = 0;
    }
    closedir(d);
}
static void *walker(void *a)
{
    (void)a;
    char up[512];
    for (int i = 0; i < J.nroots && !ares_job_state.cancel; i++) {
        ares_to_unix(up, sizeof up, J.roots[i]);
        walk(up, sizeof up, 0);
    }
    pthread_mutex_lock(&J.m);
    J.closed = 1; ares_job_state.walking = 0;
    pthread_cond_broadcast(&J.not_empty);
    pthread_mutex_unlock(&J.m);
    return NULL;
}
static void add_find(const char *up, const char *virus)
{
    char ap[512];
    ares_to_amiga(ap, sizeof ap, up);
    int q = 0;
    if (J.prefs.auto_quarantine) q = ares_quarantine(ap, virus) == 0;
    pthread_mutex_lock(&J.m);
    int i = ares_job_state.nfinds;
    if (i < ARES_MAX_FINDS) {
        snprintf(ares_job_state.finds[i].path, sizeof ares_job_state.finds[i].path, "%s", ap);
        snprintf(ares_job_state.finds[i].virus, sizeof ares_job_state.finds[i].virus, "%s", virus);
        ares_job_state.finds[i].quarantined = q;
        ares_job_state.nfinds = i + 1;
    }
    pthread_mutex_unlock(&J.m);
    ares_log("FOUND %s: %s%s", ap, virus, q ? " (quarantined)" : "");
}
static void finish_job(void)
{
    ares_job *s = &ares_job_state;
    s->end_ms = ares_now_ms();
    char sum[200], p[128];
    snprintf(sum, sizeof sum, "%lu files, %d finds, %lu s%s", s->files_done, s->nfinds,
             (s->end_ms - s->start_ms + 500) / 1000, s->cancel ? ", stopped" : "");
    ares_log("scan finished: %s", sum);
    U(p, sizeof p, "SYS:ARES/LastScan");
    FILE *f = fopen(p, "w");
    if (f) { fprintf(f, "%lld\t%s\n", (long long)time(NULL), sum); fclose(f); }
    s->running = 0;
    if (J.done) J.done(J.ud);
}
static void *worker(void *a)
{
    (void)a;
    char up[512], virus[128];
    for (;;) {
        pthread_mutex_lock(&J.m);
        while (!J.count && !J.closed && !ares_job_state.cancel) pthread_cond_wait(&J.not_empty, &J.m);
        if (ares_job_state.cancel || (!J.count && J.closed)) {
            int last = --J.workers_left == 0;
            pthread_mutex_unlock(&J.m);
            if (last) finish_job();
            OPENSSL_thread_stop();          /* OpenSSL's per-thread state, before the TLS destructors */
            return NULL;
        }
        snprintf(up, sizeof up, "%s", J.path[J.head]);
        long long fsize = J.size[J.head];
        J.head = (J.head + 1) % QLEN; J.count--;
        pthread_cond_signal(&J.not_full);
        pthread_mutex_unlock(&J.m);
        snprintf(ares_job_state.current, sizeof ares_job_state.current, "%s", up);
        int r = scan_unix(up, virus, sizeof virus, NULL);
        if (r == 1) add_find(up, virus);
        pthread_mutex_lock(&J.m);
        ares_job_state.files_done++;
        ares_job_state.bytes_done += (unsigned long long)fsize;   /* the files' sizes (libclamav's count includes unpacked data) */
        if (r < 0) ares_job_state.errors++;
        pthread_mutex_unlock(&J.m);
    }
}
int ares_job_start(const char *const *roots, int nroots, const ares_prefs *p, void (*done)(void *), void *ud)
{
    if (ares_job_state.running || ares_eng.state != ARES_ENG_READY || nroots < 1) return -1;
    ares_job_reap();
    memset(&ares_job_state, 0, sizeof ares_job_state);
    J.head = J.tail = J.count = J.closed = 0;
    J.prefs = *p; J.done = done; J.ud = ud;
    J.nroots = nroots > 16 ? 16 : nroots;
    for (int i = 0; i < J.nroots; i++) snprintf(J.roots[i], sizeof J.roots[i], "%s", roots[i]);
    int n = p->threads > 0 ? p->threads : ares_cores();
    if (n > 64) n = 64;
    J.nworkers = J.workers_left = n;
    ares_job_state.threads = n;
    ares_job_state.running = 1; ares_job_state.walking = 1;
    ares_job_state.start_ms = ares_now_ms();
    ares_log("scan started: %d roots, %d threads", J.nroots, n);
    J.nstarted = 0;
    if (spawn_j(walker, NULL, 1u << 20, &J.walker_t)) { ares_job_state.running = 0; return -1; }
    J.walker_started = 1;
    for (int i = 0; i < n; i++)
        /* libclamav recurses into nested archives and documents: a big stack per scanner */
        if (spawn_j(worker, NULL, 8u << 20, &J.workers[i]) == 0) J.nstarted++;
        else {
            pthread_mutex_lock(&J.m);
            J.workers_left -= n - i;
            pthread_mutex_unlock(&J.m);
            if (i == 0) { ares_job_state.cancel = 1; ares_job_state.running = 0; return -1; }
            break;
        }
    return 0;
}
void ares_job_cancel(void)
{
    pthread_mutex_lock(&J.m);
    ares_job_state.cancel = 1;
    pthread_cond_broadcast(&J.not_empty);
    pthread_cond_broadcast(&J.not_full);
    pthread_mutex_unlock(&J.m);
}
void ares_job_wait(void) { while (ares_job_state.running) usleep(20000); ares_job_reap(); }
/* collects the threads of a finished job (joinable: AROS's pthread library waits for every thread
 * at program exit, collected ones are gone) */
void ares_job_reap(void)
{
    if (ares_job_state.running) return;
    if (J.walker_started) { pthread_join(J.walker_t, NULL); J.walker_started = 0; }
    for (int i = 0; i < J.nstarted; i++) pthread_join(J.workers[i], NULL);
    J.nstarted = 0;
}

int ares_quick_roots(const char **roots, int max)
{
    static const char *cand[] = { "SYS:C", "SYS:Libs", "SYS:Devs", "SYS:L", "SYS:S", "SYS:Apps", "SYS:Home", "SYS:X86", "SYS:Aura" };
    int n = 0;
    for (size_t i = 0; i < sizeof cand / sizeof cand[0] && n < max; i++) {
        BPTR l = Lock((CONST_STRPTR)cand[i], ACCESS_READ);
        if (!l) continue;
        UnLock(l);
        if (!strcmp(cand[i], "SYS:Aura")) continue;     /* models: large, plain data */
        roots[n++] = cand[i];
    }
    return n;
}
int ares_full_roots(char roots[][64], int max)
{
    int n = 0;
    struct DosList *dl = LockDosList(LDF_VOLUMES | LDF_READ);
    while ((dl = NextDosEntry(dl, LDF_VOLUMES)) && n < max) {
        const char *name = (const char *)(STRPTR)AROS_BSTR_ADDR(dl->dol_Name);
        int len = AROS_BSTR_strlen(dl->dol_Name);
        if (len <= 0 || len > 60) continue;
        snprintf(roots[n], 64, "%.*s:", len, name);
        n++;
    }
    UnLockDosList(LDF_VOLUMES | LDF_READ);
    return n;
}
long long ares_last_scan(char *summary, int len)
{
    char p[128], line[256];
    U(p, sizeof p, "SYS:ARES/LastScan");
    if (summary && len) summary[0] = 0;
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    long long t = 0;
    if (fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t');
        t = atoll(line);
        if (tab && summary) { snprintf(summary, len, "%s", tab + 1); char *nl = strchr(summary, '\n'); if (nl) *nl = 0; }
    }
    fclose(f);
    return t;
}

/* ------------------------------------------------------------------ quarantine */
#define QKEY 0xA5
static int xor_copy(const char *from, const char *to, long long *bytes)
{
    FILE *a = fopen(from, "rb");
    if (!a) return -1;
    FILE *b = fopen(to, "wb");
    if (!b) { fclose(a); return -1; }
    static unsigned char buf[65536];
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    size_t n; long long t = 0; int bad = 0;
    while ((n = fread(buf, 1, sizeof buf, a)) > 0) {
        for (size_t i = 0; i < n; i++) buf[i] ^= QKEY;
        if (fwrite(buf, 1, n, b) != n) { bad = 1; break; }
        t += (long long)n;
    }
    pthread_mutex_unlock(&m);
    fclose(a);
    if (fclose(b) || bad) { unlink(to); return -1; }
    if (bytes) *bytes = t;
    return 0;
}
int ares_quarantine(const char *amiga_path, const char *virus)
{
    static unsigned seq;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    char qd[128], up[600], id[40], dst[300];
    U(qd, sizeof qd, ARES_QUAR_DIR);
    mkdir(qd, 0700);
    U(up, sizeof up, amiga_path);
    pthread_mutex_lock(&m);
    snprintf(id, sizeof id, "q%lld-%u", (long long)time(NULL), ++seq);
    pthread_mutex_unlock(&m);
    snprintf(dst, sizeof dst, "%s/%s.qrn", qd, id);
    long long bytes = 0;
    if (xor_copy(up, dst, &bytes)) { ares_log("quarantine: cannot copy %s", amiga_path); return -1; }
    if (unlink(up)) { unlink(dst); ares_log("quarantine: cannot remove %s (%s)", amiga_path, strerror(errno)); return -1; }
    snprintf(dst, sizeof dst, "%s/%s.inf", qd, id);
    FILE *f = fopen(dst, "w");
    if (f) { fprintf(f, "%s\t%s\t%lld\t%lld\n", amiga_path, virus ? virus : "?", (long long)time(NULL), bytes); fclose(f); }
    ares_log("quarantined %s (%s) as %s", amiga_path, virus ? virus : "?", id);
    return 0;
}
int ares_quarantine_list(ares_qentry *out, int max)
{
    char qd[128], p[400], line[800];
    U(qd, sizeof qd, ARES_QUAR_DIR);
    DIR *d = opendir(qd);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".inf")) continue;
        snprintf(p, sizeof p, "%s/%s", qd, e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(line, sizeof line, f)) {
            char *fld[4] = { line, 0, 0, 0 };
            for (int i = 1; i < 4; i++) { char *t = fld[i - 1] ? strchr(fld[i - 1], '\t') : NULL; if (t) { *t = 0; fld[i] = t + 1; } }
            ares_qentry *q = &out[n];
            snprintf(q->id, sizeof q->id, "%.*s", (int)(l - 4), e->d_name);
            snprintf(q->path, sizeof q->path, "%s", fld[0]);
            snprintf(q->virus, sizeof q->virus, "%s", fld[1] ? fld[1] : "?");
            q->when = fld[2] ? atoll(fld[2]) : 0;
            q->bytes = fld[3] ? atoll(fld[3]) : 0;
            n++;
        }
        fclose(f);
    }
    closedir(d);
    /* newest first */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && out[j].when > out[j - 1].when; j--) { ares_qentry t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}
static int qfiles(const char *id, char *qrn, char *inf, int cap)
{
    char qd[128];
    if (strchr(id, '/') || strchr(id, ':') || id[0] != 'q') return -1;
    U(qd, sizeof qd, ARES_QUAR_DIR);
    snprintf(qrn, cap, "%s/%s.qrn", qd, id);
    snprintf(inf, cap, "%s/%s.inf", qd, id);
    return 0;
}
int ares_quarantine_restore(const char *id)
{
    char qrn[300], inf[300], line[800], up[600];
    if (qfiles(id, qrn, inf, sizeof qrn)) return -1;
    FILE *f = fopen(inf, "r");
    if (!f) return -1;
    int ok = fgets(line, sizeof line, f) != NULL;
    fclose(f);
    if (!ok) return -1;
    char *t = strchr(line, '\t'); if (t) *t = 0;
    U(up, sizeof up, line);
    struct stat st;
    if (stat(up, &st) == 0) strncat(up, ".restored", sizeof up - strlen(up) - 1);
    if (xor_copy(qrn, up, NULL)) return -1;
    unlink(qrn); unlink(inf);
    ares_log("restored %s from the quarantine", line);
    return 0;
}
int ares_quarantine_delete(const char *id)
{
    char qrn[300], inf[300];
    if (qfiles(id, qrn, inf, sizeof qrn)) return -1;
    int r = unlink(qrn);
    unlink(inf);
    ares_log("deleted %s from the quarantine", id);
    return r;
}

/* ------------------------------------------------------------------ the host (door service 11) */
/* as Aura's host_ctl (tools/llama/aura/aura_prefs.c): the engine runs /qrx/netctl with the arguments */
static ULONG hq[32] __attribute__((aligned(16)));
static char hargs[512] __attribute__((aligned(16)));
static char hout[8192] __attribute__((aligned(16)));
int ares_host_ctl(const char *a0, const char *a1, char *out, int outlen)
{
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    const char *a[2] = { a0, a1 };
    int n = 0;
    if (!on_board()) return -1;
    pthread_mutex_lock(&m);
    memset(hargs, 0, sizeof hargs);
    for (int i = 0; i < 2 && a[i]; i++) {
        int l = (int)strlen(a[i]);
        if (n + l + 2 > (int)sizeof hargs) { pthread_mutex_unlock(&m); return -1; }
        memcpy(hargs + n, a[i], l);
        n += l + 1;
    }
    hout[0] = 0;
    memset(hq, 0, sizeof hq);
    hq[0] = 11; hq[4] = (ULONG)(IPTR)hargs; hq[5] = (ULONG)(IPTR)hout; hq[6] = sizeof hout - 1;
    *(volatile UQUAD *)(QRX_BOARD + 0x400) = (UQUAD)(IPTR)hq;
    __asm__ volatile("" ::: "memory");
    int rc = -1;
    if (hq[12] != 0xFFFFFFFFUL) {
        hout[hq[12] < sizeof hout ? hq[12] : sizeof hout - 1] = 0;
        if (out && outlen > 0) snprintf(out, outlen, "%s", hout);
        rc = (int)hq[13];
    }
    pthread_mutex_unlock(&m);
    return rc;
}
