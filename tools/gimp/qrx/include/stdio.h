/* AROS 64's stdio.h plus getline and getdelim (qrx/posix). */
#include_next <stdio.h>
#ifndef QRX_STDIO_H
#define QRX_STDIO_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
ssize_t getdelim(char **line, size_t *n, int delim, FILE *f);
ssize_t getline(char **line, size_t *n, FILE *f);
#ifdef __cplusplus
}
#endif
#endif
