/* struct iovec, readv and writev for QRX OS One 64. AROS has no sys/uio.h; libqrxaroscompat
 * implements readv, writev, sendmsg and recvmsg with this layout (tools/armithlon/rust/compat/qrxnet.c). */
#ifndef QRX_SYS_UIO_H
#define QRX_SYS_UIO_H
#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifndef QRX_IOVEC_DEFINED
#define QRX_IOVEC_DEFINED
struct iovec { void *iov_base; size_t iov_len; };
#endif
ssize_t readv(int fd, const struct iovec *iov, int cnt);
ssize_t writev(int fd, const struct iovec *iov, int cnt);
#ifdef __cplusplus
}
#endif
#endif
