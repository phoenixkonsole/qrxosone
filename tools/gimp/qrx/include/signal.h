/* AROS 64's signal.h plus pthread_sigmask (qrx/posix: no signal masks per thread, returns 0). */
#include_next <signal.h>
#ifndef QRX_SIGNAL_H
#define QRX_SIGNAL_H
#ifndef SIGWINCH
#define SIGWINCH 27
#endif
#ifdef __cplusplus
extern "C" {
#endif
int pthread_sigmask(int how, const sigset_t *set, sigset_t *old);
#ifdef __cplusplus
}
#endif
#endif
