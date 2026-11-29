/* QRX OS One 64: POSIX functions AROS 64's C library does not have, for PawSlic3 and its libraries
 * (Boost.Asio, the serial port of PrusaSlicer). Declared in qrx/include/unistd.h and termios.h. */
#include <errno.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

/* pause(): wait until a signal arrives. AROS delivers no POSIX signals to a waiting program, so
   this sleeps; Boost.Asio calls it only in its single-threaded null event, which PawSlic3 does not use. */
int pause(void)
{
    for (;;) sleep(3600);
    return -1;
}

/* cfmakeraw(): the termios settings of raw mode, as glibc and the BSDs set them */
void cfmakeraw(struct termios *t)
{
    t->c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t->c_oflag &= ~OPOST;
    t->c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t->c_cflag &= ~(CSIZE | PARENB);
    t->c_cflag |= CS8;
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;
}

/* cfsetspeed(): input and output speed together, as the BSDs and glibc have it */
int cfsetspeed(struct termios *t, speed_t speed)
{
    if (cfsetispeed(t, speed) != 0) return -1;
    return cfsetospeed(t, speed);
}

/* tcsendbreak(): no serial lines to send a break on (QRX OS One 64 has no serial devices yet) */
int tcsendbreak(int fd, int duration)
{
    (void)fd; (void)duration;
    errno = ENOTTY;
    return -1;
}
