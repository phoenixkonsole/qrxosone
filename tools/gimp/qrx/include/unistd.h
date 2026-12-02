/* AROS 64's unistd.h plus what libqrxaroscompat and qrx/posix add without a declaration there. */
#include_next <unistd.h>
#ifndef QRX_UNISTD_EXTRA_H
#define QRX_UNISTD_EXTRA_H
#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
int getentropy(void *buf, size_t n);
int lchown(const char *path, uid_t owner, gid_t group);
/* start a program as an AROS process: in/out/err are descriptors or -1 (libqrxaroscompat) */
pid_t qrx_spawn(const char *path, char *const argv[], char *const envp[], int in, int out, int err,
                const char *cwd, int *exec_errno);
/* cores this program's threads can run on (qrx/posix/qrxmisc.c) */
int qrx_usable_cores(void);
/* "PIPE:<name>" of a pipe descriptor, malloc'd, or NULL (qrx/posix) */
char *qrx_fd_pipe_path(int fd);
#ifdef __cplusplus
}
#endif
#endif
