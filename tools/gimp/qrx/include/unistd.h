/* AROS 64's unistd.h plus the functions libqrxaroscompat adds. */
#include_next <unistd.h>
#ifndef QRX_UNISTD_EXTRA_H
#define QRX_UNISTD_EXTRA_H
#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
int getentropy(void *buf, size_t n);
unsigned int alarm(unsigned int seconds);
/* cores this program's threads can run on (qrx/posix/qrxmisc.c) */
int qrx_usable_cores(void);
extern char **environ;
/* no fork() on AROS: fails with ENOSYS (programs start processes with qrx_spawn) */
pid_t fork(void);
int gethostname(char *name, size_t len);
int lchown(const char *path, uid_t owner, gid_t group);
/* in AROS's C library, but not declared by its unistd.h */
int link(const char *from, const char *to);
ssize_t readlink(const char *path, char *buf, size_t n);
int symlink(const char *from, const char *to);
int pipe2(int fds[2], int flags);
ssize_t pread(int fd, void *buf, size_t n, off_t off);
ssize_t pwrite(int fd, const void *buf, size_t n, off_t off);
/* start a program as an AROS process: in/out/err are descriptors or -1, see qrxaroscompat.c */
pid_t qrx_spawn(const char *path, char *const argv[], char *const envp[], int in, int out, int err,
                const char *cwd, int *exec_errno);
#ifdef __cplusplus
}
#endif
#endif
