/* AROS 64's sys/ioctl.h has the request numbers but no prototype: ioctl (FIONREAD, FIONBIO on
 * sockets and pipes) is in libqrxaroscompat (tools/armithlon/rust/compat/qrxnet.c). */
#include_next <sys/ioctl.h>
#ifndef QRX_SYS_IOCTL_H
#define QRX_SYS_IOCTL_H
#ifdef __cplusplus
extern "C"
#endif
int ioctl(int fd, int request, ...);
#endif
