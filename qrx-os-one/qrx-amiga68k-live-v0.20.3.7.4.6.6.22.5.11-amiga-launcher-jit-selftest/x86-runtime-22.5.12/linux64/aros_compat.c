/* QRX OS One - qrx-x64 on QRX OS One 64 (AROS): the POSIX calls the AROS 64 posixc declares but does not
 * have. Built everywhere, empty elsewhere.
 *   pread/pwrite   through lseek, the file position put back afterwards
 *   statvfs        a large, empty file system (Linux programs ask it before they write)
 *   gethostname    "qrxos64"
 *   poll           every descriptor ready for what it asks (AROS files and pipes do not block the
 *                  caller's other threads here: qrx-x64 schedules its threads itself) */
#ifdef __AROS__
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/statvfs.h>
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
    (void)timeout;
    for (i = 0; i < n; i++) fds[i].revents = fds[i].fd >= 0 ? (short)(fds[i].events & (POLLIN | POLLOUT)) : 0;
    return (int)n;
}
#else
typedef int qrx_aros_compat_empty;
#endif
