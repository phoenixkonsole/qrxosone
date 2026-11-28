/* poll() for QRX OS One 64: implemented in libqrxaroscompat (tools/armithlon/rust/compat/qrxnet.c)
 * for sockets of the host door, PIPE: descriptors, consoles and files. */
#ifndef QRX_POLL_H
#define QRX_POLL_H
#ifdef __cplusplus
extern "C" {
#endif
struct pollfd { int fd; short events; short revents; };
typedef unsigned int nfds_t;
#define POLLIN     0x1
#define POLLPRI    0x2
#define POLLOUT    0x4
#define POLLERR    0x8
#define POLLHUP    0x10
#define POLLNVAL   0x20
#define POLLRDNORM 0x40
#define POLLRDBAND 0x80
#define POLLWRNORM POLLOUT
#define POLLWRBAND 0x100
int poll(struct pollfd *fds, nfds_t nfds, int timeout);
#ifdef __cplusplus
}
#endif
#endif
