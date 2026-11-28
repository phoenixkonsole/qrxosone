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
