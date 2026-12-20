/*
 * qrxcode-server: the native half of Code - OSS on QRX OS One 64.
 * Shared declarations of the server's modules (see README.md in tools/code-oss).
 *
 * Builds for m68k64-unknown-aros (QRX OS One 64, AROS 64 on the 68100EC64) and, for tests on
 * the build host, for Linux/POSIX. Platform specifics are in plat_aros.c and plat_posix.c.
 */
#ifndef QRXCODE_H
#define QRXCODE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <pthread.h>

#define QRXCODE_VERSION "1.148.0-qrx1"

/* ---- growable byte buffer ---------------------------------------------------------------- */
typedef struct {
    char *p;
    size_t n, cap;
} buf_t;

void buf_init(buf_t *b);
void buf_free(buf_t *b);
int buf_reserve(buf_t *b, size_t extra);
int buf_add(buf_t *b, const void *d, size_t n);
int buf_adds(buf_t *b, const char *s);
int buf_addc(buf_t *b, char c);
int buf_printf(buf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* a JSON string with quotes; the bytes are taken as UTF-8 (on AROS names are converted first) */
int buf_json_str(buf_t *b, const char *s, size_t n);

/* ---- file system (plat_*.c) --------------------------------------------------------------- */
enum { FT_UNKNOWN = 0, FT_FILE = 1, FT_DIR = 2, FT_SYMLINK = 64 };

typedef struct {
    int type;           /* FT_FILE / FT_DIR, | FT_SYMLINK for links */
    uint64_t size;
    int64_t mtime_ms;
    int64_t ctime_ms;
    int readonly;
} fstat_t;

/* one directory entry for list callbacks; name is in the native encoding */
typedef int (*dir_cb)(void *ctx, const char *name, const fstat_t *st);

/* The workbench addresses files by URI paths ("/Work/src/x.c"). to_native maps them to the
 * platform's path ("Work:src/x.c" on AROS, unchanged on POSIX) and converts the encoding.
 * Returns 0, or -1 for a path that leaves the tree (".." segments). An empty native path is the
 * virtual root (AROS: the list of volumes and assigns). */
int path_to_native(const char *uri_path, char *out, size_t cap);
/* joins a native directory and a native name */
void path_join(char *out, size_t cap, const char *dir, const char *name);
/* native name to UTF-8 (AROS: ISO-8859-1 → UTF-8; POSIX: copy) */
size_t name_to_utf8(const char *name, char *out, size_t cap);

int plat_stat(const char *native, fstat_t *st);            /* 0 or -errno */
int plat_list(const char *native, dir_cb cb, void *ctx);   /* 0 or -errno */
int plat_mkdir(const char *native);
/* whole files: read up to max bytes (0: no limit) into a malloc'd buffer with a NUL after it;
 * write creates or truncates. 0 or -errno. On AROS through dos.library directly. */
int plat_read_file(const char *native, char **data, size_t *len, uint64_t max);
int plat_write_file(const char *native, const char *data, size_t n);
int plat_remove(const char *native, int recursive);
int plat_rename(const char *from, const char *to, int overwrite);
int plat_copy(const char *from, const char *to, int overwrite);
int plat_cpu_count(void);
int plat_random(void *buf, size_t n);
int64_t plat_now_ms(void);
void plat_init(void);
/* starts a program in the background (the browser); returns 0 or -errno */
int plat_launch(const char *cmdline, const char *log);   /* log: file for its output, NULL: none */

/* ---- terminals (plat_*.c) ----------------------------------------------------------------- */
typedef struct term term_t;
/* opens a shell; mode tells the extension whether it gets a tty (raw, "pty") or a pipe that needs
 * local line editing ("line", AROS) */
term_t *term_open(const char *cwd_native, int cols, int rows, const char **mode);
ssize_t term_read(term_t *t, char *buf, size_t n, int timeout_ms);   /* 0 on timeout, -1 at end */
int term_write(term_t *t, const char *buf, size_t n);
int term_resize(term_t *t, int cols, int rows);
int term_interrupt(term_t *t);
void term_close(term_t *t);

/* ---- search (search.c) -------------------------------------------------------------------- */
typedef struct {
    const char *pattern;
    int is_regex, case_sensitive, word;
    size_t max_results;
    uint64_t max_file_size;
    int context;                 /* reserved: lines of context */
    const char **includes;       /* NULL-terminated globs, relative to the root */
    const char **excludes;
    int threads;
} grep_opts_t;

typedef void (*emit_fn)(void *ctx, const char *data, size_t n);
/* text search below native root; emits JSON lines (see protocol in README.md) */
int search_text(const char *root_native, const grep_opts_t *o, emit_fn emit, void *ctx, volatile int *cancel);
/* file search: every file below root (minus excludes) whose relative path contains the
 * pattern's characters in order; results are cached per root for a few seconds */
int search_files(const char *root_native, const char *pattern, const char **includes,
                 const char **excludes, size_t max_results, emit_fn emit, void *ctx);
void search_invalidate(void);
void search_init(void);      /* before any thread starts */

/* ---- regex (regex.c): a backtracking subset of JavaScript regular expressions ------------ */
typedef struct rx rx_t;
rx_t *rx_compile(const char *pattern, int icase, const char **err);
/* first match in s[0..n) at or after start; returns 1 and the match's bounds */
int rx_search(rx_t *r, const char *s, size_t n, size_t start, size_t *mstart, size_t *mend);
void rx_free(rx_t *r);

/* ---- glob (search.c) ---------------------------------------------------------------------- */
int glob_match(const char *glob, const char *path);

/* ---- watches (watch.c) -------------------------------------------------------------------- */
void watch_sync_init(void);  /* before any thread starts */
void watch_init(int interval_ms, int max_entries);
void watch_shutdown(void);
int watch_add(const char *uri_path, int recursive, const char **excludes);  /* id or -1 */
void watch_remove(int id);
/* an event the server caused itself (writes through the API) */
void watch_emit(int type, const char *uri_path);
/* waits up to timeout_ms for events after seq, writes {"s":next,"e":[[type,"path"],...]} */
void watch_poll(uint64_t since, int timeout_ms, buf_t *out);

enum { FCT_CHANGED = 1, FCT_CREATED = 2, FCT_DELETED = 3 };

/* ---- logging ------------------------------------------------------------------------------ */
extern int g_verbose;
void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) do { if (g_verbose) logf_(__VA_ARGS__); } while (0)

#endif
