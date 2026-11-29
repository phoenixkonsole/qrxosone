/* QRX OS One 64: AROS 64's termios.h plus cfmakeraw(), cfsetspeed() and tcsendbreak()
   (qrx/libc/qrxposixextra.c) and CRTSCTS (hardware flow control: a c_cflag bit AROS does not use) */
#ifndef QRX_PAWSLIC3_TERMIOS_H
#define QRX_PAWSLIC3_TERMIOS_H
#include_next <termios.h>
#ifndef CRTSCTS
#define CRTSCTS 020000000000
#endif
#ifdef __cplusplus
extern "C" {
#endif
void cfmakeraw(struct termios *t);
int cfsetspeed(struct termios *t, speed_t speed);
int tcsendbreak(int fd, int duration);
#ifdef __cplusplus
}
#endif
#endif
