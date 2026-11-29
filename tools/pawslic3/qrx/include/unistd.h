/* QRX OS One 64: AROS 64's unistd.h plus pause() (qrx/libc/qrxposixextra.c) */
#ifndef QRX_PAWSLIC3_UNISTD_H
#define QRX_PAWSLIC3_UNISTD_H
#include_next <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif
int pause(void);
#ifdef __cplusplus
}
#endif
#endif
