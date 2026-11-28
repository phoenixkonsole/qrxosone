/* AROS 64's stdlib.h plus arc4random_buf (libqrxaroscompat) and qsort_r (qrx/posix). */
#include_next <stdlib.h>
#ifndef QRX_STDLIB_EXTRA_H
#define QRX_STDLIB_EXTRA_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void arc4random_buf(void *buf, size_t n);
void qsort_r(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *, void *), void *arg);
#ifdef __cplusplus
}
#endif
#endif
