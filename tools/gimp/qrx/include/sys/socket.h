/* AROS 64's sys/socket.h (types and constants) with the socket functions declared: on QRX OS
 * One 64 they are plain C functions of libqrxaroscompat (sockets of the host door), not the
 * bsdsocket.library calls AROS's headers expect. sendmsg/recvmsg are in qrx/posix. */
#include_next <sys/socket.h>
#ifndef QRX_SYS_SOCKET_H
#define QRX_SYS_SOCKET_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
int socket(int domain, int type, int protocol);
int socketpair(int domain, int type, int protocol, int sv[2]);
int bind(int fd, const struct sockaddr *sa, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *sa, socklen_t *len);
int accept4(int fd, struct sockaddr *sa, socklen_t *len, int flags);
int connect(int fd, const struct sockaddr *sa, socklen_t len);
int shutdown(int fd, int how);
int getsockname(int fd, struct sockaddr *sa, socklen_t *len);
int getpeername(int fd, struct sockaddr *sa, socklen_t *len);
int setsockopt(int fd, int level, int name, const void *v, socklen_t len);
int getsockopt(int fd, int level, int name, void *v, socklen_t *len);
ssize_t send(int fd, const void *buf, size_t n, int flags);
ssize_t recv(int fd, void *buf, size_t n, int flags);
ssize_t sendto(int fd, const void *buf, size_t n, int flags, const struct sockaddr *to, socklen_t tolen);
ssize_t recvfrom(int fd, void *buf, size_t n, int flags, struct sockaddr *from, socklen_t *fromlen);
ssize_t sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int fd, struct msghdr *msg, int flags);
#ifdef __cplusplus
}
#endif
#endif
