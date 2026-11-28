/* AROS 64's string.h plus memmem, strsignal and strerror_r (qrx/posix, libqrxaroscompat). */
#include_next <string.h>
#ifndef QRX_STRING_H
#define QRX_STRING_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *memmem(const void *h, size_t hl, const void *n, size_t nl);
char *strsignal(int sig);
int strerror_r(int errnum, char *buf, size_t buflen);
#ifdef __cplusplus
}
#endif
#endif
