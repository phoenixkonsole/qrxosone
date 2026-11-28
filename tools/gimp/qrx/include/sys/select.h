/* AROS 64's sys/select.h plus select() (qrx/posix, over poll()). */
#include_next <sys/select.h>
#ifndef QRX_SYS_SELECT_H
#define QRX_SYS_SELECT_H
#ifdef __cplusplus
extern "C" {
#endif
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *timeout);
#ifdef __cplusplus
}
#endif
#endif
