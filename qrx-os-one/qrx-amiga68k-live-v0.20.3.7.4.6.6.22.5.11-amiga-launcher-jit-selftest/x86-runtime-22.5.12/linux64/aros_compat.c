/* QRX OS One - qrx-x64 on QRX OS One 64 (AROS): the POSIX calls the AROS 64 posixc declares but does not
 * have. Built everywhere, empty elsewhere.
 *   pread/pwrite   through lseek, the file position put back afterwards
 *   statvfs        a large, empty file system (Linux programs ask it before they write)
 *   gethostname    "qrxos64"
 *   poll           every descriptor ready for what it asks (AROS files and pipes do not block the
 *                  caller's other threads here: qrx-x64 schedules its threads itself); with none, it
 *                  sleeps a little (at most 40 ms), so that threads waiting for a time do not keep a
 *                  core busy and qrx-x64's loop still runs often
 *   qrx_mkstemp    mkstemp (the AROS 64 C library has only a stub)
 *   qrx_link_*     symbolic links as small files: AROS hostfs has none (Chromium keeps its
 *                  single-instance lock in one) */
#ifdef __AROS__
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <proto/dos.h>
#include <proto/exec.h>
ssize_t pread(int fd, void *buf, size_t n, off_t off)
{
    off_t at = lseek(fd, 0, SEEK_CUR);
    ssize_t r;
    if (at < 0 || lseek(fd, off, SEEK_SET) < 0) return -1;
    r = read(fd, buf, n);
    lseek(fd, at, SEEK_SET);
    return r;
}
ssize_t pwrite(int fd, const void *buf, size_t n, off_t off)
{
    off_t at = lseek(fd, 0, SEEK_CUR);
    ssize_t r;
    if (at < 0 || lseek(fd, off, SEEK_SET) < 0) return -1;
    r = write(fd, buf, n);
    lseek(fd, at, SEEK_SET);
    return r;
}
static void vfs_fill(struct statvfs *b)
{
    memset(b, 0, sizeof *b);
    b->f_bsize = b->f_frsize = 4096;
    b->f_blocks = 1u << 26; b->f_bfree = b->f_bavail = 1u << 25;     /* 256 GB, half free */
    b->f_files = 1u << 20; b->f_ffree = b->f_favail = 1u << 19;
    b->f_namemax = 255;
}
int statvfs(const char *path, struct statvfs *b) { (void)path; vfs_fill(b); return 0; }
int fstatvfs(int fd, struct statvfs *b) { (void)fd; vfs_fill(b); return 0; }
int gethostname(char *name, size_t len)
{
    if (len) { strncpy(name, "qrxos64", len); name[len - 1] = 0; }
    return 0;
}
int poll(struct pollfd *fds, nfds_t n, int timeout)
{
    nfds_t i;
    if (!n && timeout != 0) { Delay(timeout > 0 && timeout < 40 ? 1 : 2); return 0; }   /* at most 40 ms (50 ticks a second): the
                                                    caller looks again, so the X display and its input stay alive */
    for (i = 0; i < n; i++) fds[i].revents = fds[i].fd >= 0 ? (short)(fds[i].events & (POLLIN | POLLOUT)) : 0;
    return (int)n;
}
int qrx_mkstemp(char *tmpl)
{
    static unsigned seq;
    size_t L = strlen(tmpl);
    int tries, fd, i;
    if (L < 6 || strcmp(tmpl + L - 6, "XXXXXX")) { errno = EINVAL; return -1; }
    for (tries = 0; tries < 1000; tries++) {
        unsigned v = (unsigned)(uintptr_t)FindTask(NULL) * 2654435761u + ++seq * 40503u + (unsigned)tries;
        for (i = 0; i < 6; i++) { tmpl[L - 6 + i] = "abcdefghijklmnopqrstuvwxyz0123456789"[v % 36]; v /= 36; }
        if ((fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL, 0600)) >= 0) return fd;
        if (errno != EEXIST) return -1;
    }
    return -1;
}
static const char qlink_magic[] = "!<qrx-symlink>\n";
int qrx_link_make(const char *target, const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0777);
    size_t m = sizeof qlink_magic - 1, t = strlen(target);
    if (fd < 0) return -1;
    if (write(fd, qlink_magic, m) != (ssize_t)m || write(fd, target, t) != (ssize_t)t) { close(fd); unlink(path); errno = EIO; return -1; }
    return close(fd);
}
int qrx_link_read(const char *path, char *out, size_t n)   /* the target's length, or -1: no such link */
{
    char b[1100];
    size_t m = sizeof qlink_magic - 1;
    ssize_t k;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    k = read(fd, b, sizeof b);
    close(fd);
    if (k < (ssize_t)m || memcmp(b, qlink_magic, m)) return -1;
    k -= (ssize_t)m;
    if ((size_t)k > n) k = (ssize_t)n;
    memcpy(out, b + m, (size_t)k);
    return (int)k;
}
#else
typedef int qrx_aros_compat_empty;
#endif
