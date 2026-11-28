/* AROS 64's string.h plus memmem and strsignal (qrx/posix). */
#include_next <string.h>
#ifndef QRX_STRING_H
#define QRX_STRING_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *memmem(const void *h, size_t hl, const void *n, size_t nl);
char *strsignal(int sig);
#ifdef __cplusplus
}
#endif
#endif
