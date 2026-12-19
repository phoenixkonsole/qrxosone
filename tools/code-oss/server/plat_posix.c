/* qrxcode-server on Linux and other POSIX systems: for tests on the build host. */
#ifndef __AROS__
#define _GNU_SOURCE
#include "qrxcode.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void plat_init(void) { signal(SIGCHLD, SIG_IGN); }

int path_to_native(const char *uri_path, char *out, size_t cap)
{
    if (!uri_path[0]) uri_path = "/";
    if (uri_path[0] != '/') return -1;
    for (const char *p = uri_path; (p = strstr(p, "..")); p += 2)
        if ((p == uri_path || p[-1] == '/') && (p[2] == 0 || p[2] == '/')) return -1;
    if ((size_t)snprintf(out, cap, "%s", uri_path) >= cap) return -1;
    return 0;
}

void path_join(char *out, size_t cap, const char *dir, const char *name)
{
    size_t l = strlen(dir);
    snprintf(out, cap, "%s%s%s", dir, l && dir[l - 1] == '/' ? "" : "/", name);
}

size_t name_to_utf8(const char *name, char *out, size_t cap)
{
    size_t l = strlen(name);
    if (l >= cap) l = cap - 1;
    memcpy(out, name, l); out[l] = 0;
    return l;
}

static void fill(fstat_t *st, const struct stat *s, int link)
{
    st->type = S_ISDIR(s->st_mode) ? FT_DIR : S_ISREG(s->st_mode) ? FT_FILE : FT_UNKNOWN;
    if (link) st->type |= FT_SYMLINK;
    st->size = (uint64_t)s->st_size;
    st->mtime_ms = (int64_t)s->st_mtim.tv_sec * 1000 + s->st_mtim.tv_nsec / 1000000;
    st->ctime_ms = (int64_t)s->st_ctim.tv_sec * 1000 + s->st_ctim.tv_nsec / 1000000;
    st->readonly = access(".", W_OK) != 0 && 0;
}

int plat_stat(const char *native, fstat_t *st)
{
    struct stat s, l;
    if (lstat(native, &l)) return -errno;
    int link = S_ISLNK(l.st_mode);
    if (link) { if (stat(native, &s)) s = l; } else s = l;
    fill(st, &s, link);
    return 0;
}

int plat_list(const char *native, dir_cb cb, void *ctx)
{
    DIR *d = opendir(native);
    if (!d) return -errno;
    int dfd = dirfd(d);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat s, l;
        if (fstatat(dfd, e->d_name, &l, AT_SYMLINK_NOFOLLOW)) continue;
        int link = S_ISLNK(l.st_mode);
        if (link) { if (fstatat(dfd, e->d_name, &s, 0)) s = l; } else s = l;
        fstat_t st;
        fill(&st, &s, link);
        if (cb(ctx, e->d_name, &st)) break;
    }
    closedir(d);
    return 0;
}

int plat_mkdir(const char *native) { return mkdir(native, 0755) ? -errno : 0; }

int plat_read_file(const char *native, char **data, size_t *len, uint64_t max)
{
    int fd = open(native, O_RDONLY);
    if (fd < 0) return -errno;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) { close(fd); return -EISDIR; }
    size_t cap = st.st_size > 0 ? (size_t)st.st_size + 1 : 65536, n = 0;
    char *p = malloc(cap + 1);
    if (!p) { close(fd); return -ENOMEM; }
    for (;;) {
        if (n == cap) { char *q = realloc(p, cap * 2 + 1); if (!q) { free(p); close(fd); return -ENOMEM; } p = q; cap *= 2; }
        ssize_t r = read(fd, p + n, cap - n);
        if (r < 0) { if (errno == EINTR) continue; int e = errno; free(p); close(fd); return -e; }
        if (r == 0) break;
        n += (size_t)r;
        if (max && n > max) { free(p); close(fd); return -EFBIG; }
    }
    close(fd);
    p[n] = 0;
    *data = p; *len = n;
    return 0;
}

int plat_write_file(const char *native, const char *data, size_t n)
{
    int fd = open(native, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, data + done, n - done);
        if (w < 0) { if (errno == EINTR) continue; int e = errno; close(fd); return -e; }
        done += (size_t)w;
    }
    return close(fd) ? -errno : 0;
}

int plat_remove(const char *native, int recursive)
{
    struct stat s;
    if (lstat(native, &s)) return -errno;
    if (!S_ISDIR(s.st_mode)) return unlink(native) ? -errno : 0;
    if (recursive) {
        DIR *d = opendir(native);
        if (!d) return -errno;
        struct dirent *e;
        char p[4096];
        int r = 0;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            path_join(p, sizeof p, native, e->d_name);
            if ((r = plat_remove(p, 1))) break;
        }
        closedir(d);
        if (r) return r;
    }
    return rmdir(native) ? -errno : 0;
}

int plat_rename(const char *from, const char *to, int overwrite)
{
    struct stat s;
    if (!overwrite && !lstat(to, &s)) return -EEXIST;
    if (overwrite && !lstat(to, &s) && S_ISDIR(s.st_mode)) { int r = plat_remove(to, 1); if (r) return r; }
    return rename(from, to) ? -errno : 0;
}

static int copy_file(const char *from, const char *to)
{
    int in = open(from, O_RDONLY);
    if (in < 0) return -errno;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { int e = errno; close(in); return -e; }
    char b[65536];
    ssize_t n;
    int r = 0;
    while ((n = read(in, b, sizeof b)) > 0) if (write(out, b, (size_t)n) != n) { r = -errno; break; }
    if (n < 0) r = -errno;
    close(in);
    if (close(out) && !r) r = -errno;
    return r;
}

int plat_copy(const char *from, const char *to, int overwrite)
{
    struct stat s;
    if (stat(from, &s)) return -errno;
    struct stat t;
    if (!lstat(to, &t)) { if (!overwrite) return -EEXIST; int r = plat_remove(to, 1); if (r) return r; }
    if (!S_ISDIR(s.st_mode)) return copy_file(from, to);
    if (mkdir(to, 0755)) return -errno;
    DIR *d = opendir(from);
    if (!d) return -errno;
    struct dirent *e;
    int r = 0;
    char a[4096], b2[4096];
    while ((e = readdir(d)) && !r) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        path_join(a, sizeof a, from, e->d_name);
        path_join(b2, sizeof b2, to, e->d_name);
        r = plat_copy(a, b2, 0);
    }
    closedir(d);
    return r;
}

int plat_cpu_count(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }
int plat_random(void *buf, size_t n) { return getrandom(buf, n, 0) == (ssize_t)n ? 0 : -1; }
int64_t plat_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int plat_launch(const char *cmdline, const char *log)
{
    pid_t p = fork();
    if (p < 0) return -errno;
    if (p == 0) {
        setsid();
        if (log) {
            int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        }
        execl("/bin/sh", "sh", "-c", cmdline, (char *)NULL);
        _exit(127);
    }
    return 0;
}

/* ---- terminals: a pty with the user's shell ---------------------------------------------- */
struct term { int fd; pid_t pid; };

term_t *term_open(const char *cwd, int cols, int rows, const char **mode)
{
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
    int fd;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if (pid < 0) return NULL;
    if (pid == 0) {
        if (cwd && chdir(cwd)) {}
        const char *sh = getenv("SHELL");
        if (!sh || !*sh) sh = "/bin/sh";
        setenv("TERM", "xterm-256color", 1);
        execl(sh, sh, "-i", (char *)NULL);
        _exit(127);
    }
    term_t *t = calloc(1, sizeof *t);
    if (!t) { close(fd); kill(pid, SIGHUP); return NULL; }
    t->fd = fd; t->pid = pid;
    *mode = "pty";
    return t;
}

ssize_t term_read(term_t *t, char *buf, size_t n, int timeout_ms)
{
    struct pollfd p = { t->fd, POLLIN, 0 };
    int r = poll(&p, 1, timeout_ms);
    if (r == 0) return 0;
    if (r < 0) return errno == EINTR ? 0 : -1;
    ssize_t k = read(t->fd, buf, n);
    return k > 0 ? k : -1;
}

int term_write(term_t *t, const char *buf, size_t n)
{
    while (n) {
        ssize_t w = write(t->fd, buf, n);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        buf += w; n -= (size_t)w;
    }
    return 0;
}

int term_resize(term_t *t, int cols, int rows)
{
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
    return ioctl(t->fd, TIOCSWINSZ, &ws);
}

int term_interrupt(term_t *t) { return term_write(t, "\003", 1); }

void term_close(term_t *t)
{
    kill(t->pid, SIGHUP);
    close(t->fd);
    waitpid(t->pid, NULL, WNOHANG);
    free(t);
}
#endif
