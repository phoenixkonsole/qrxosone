/* AROS 64's time.h plus tzset and timegm (qrx/posix). The clock is UTC on QRX OS One 64. */
#include_next <time.h>
#ifndef QRX_TIME_H
#define QRX_TIME_H
#ifdef __cplusplus
extern "C" {
#endif
void tzset(void);
time_t timegm(struct tm *tm);
#ifdef __cplusplus
}
#endif
#endif
