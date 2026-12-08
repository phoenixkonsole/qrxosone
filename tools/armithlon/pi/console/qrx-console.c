/* qrx-console: the screen's text console back after the engine (KMS) ended, also after a crash.
 * The engine puts its virtual terminal into graphics mode (KD_GRAPHICS); if it dies there, the
 * kernel keeps tty1 in graphics mode and nothing written to it shows: the screen stays black.
 *   qrx-console text [N]   tty N (default 1) back to text mode and shown
 * Built static for the Pi image: aarch64-linux-gnu-gcc -static -Os -o qrx-console qrx-console.c */
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "text")) { fprintf(stderr, "usage: qrx-console text [N]\n"); return 2; }
    int n = argc > 2 ? atoi(argv[2]) : 1;
    if (n < 1 || n > 63) n = 1;
    char path[32];
    snprintf(path, sizeof path, "/dev/tty%d", n);
    int fd = open(path, O_RDWR | O_NOCTTY);
    if (fd < 0) { perror(path); return 1; }
    int rc = 0;
    if (ioctl(fd, KDSETMODE, KD_TEXT)) { perror("KDSETMODE"); rc = 1; }
    struct vt_mode vm = { .mode = VT_AUTO };
    ioctl(fd, VT_SETMODE, &vm);                  /* a dead engine's VT_PROCESS would block switching */
    if (ioctl(fd, VT_ACTIVATE, n) == 0) ioctl(fd, VT_WAITACTIVE, n);
    close(fd);
    return rc;
}
