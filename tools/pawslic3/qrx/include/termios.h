/* QRX OS One 64: AROS 64's termios.h plus cfmakeraw() and tcsendbreak() (qrx/libc/qrxposixextra.c) */
#ifndef QRX_PAWSLIC3_TERMIOS_H
#define QRX_PAWSLIC3_TERMIOS_H
#include_next <termios.h>
#ifdef __cplusplus
extern "C" {
#endif
void cfmakeraw(struct termios *t);
int tcsendbreak(int fd, int duration);
#ifdef __cplusplus
}
#endif
#endif
