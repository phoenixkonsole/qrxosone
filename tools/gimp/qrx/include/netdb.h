/* AROS 64's netdb.h, with h_errno as a plain variable: the sockets are the host door's
 * (libqrxaroscompat), not bsdsocket.library, so there is no SocketBase. */
#ifndef KERNEL      /* KERNEL leaves out bsdsocket.library's prototypes, which clash */
#define KERNEL 1
#define QRX_NETDB_UNDEF_KERNEL
#endif
#include_next <netdb.h>
#ifdef QRX_NETDB_UNDEF_KERNEL
#undef KERNEL
#undef QRX_NETDB_UNDEF_KERNEL
#endif
#undef h_errno
#ifndef AI_NUMERICHOST
#define AI_NUMERICHOST 0x4
#define AI_NUMERICSERV 0x8
#define AI_ALL         0x100
#define AI_ADDRCONFIG  0x400
#define AI_V4MAPPED    0x800
#endif
#ifndef QRX_NETDB_H
#define QRX_NETDB_H
#ifdef __cplusplus
extern "C" {
#endif
extern int h_errno;
#ifdef __cplusplus
}
#endif
#endif
#ifndef QRX_NETDB_FUNCS
#define QRX_NETDB_FUNCS
#ifdef __cplusplus
extern "C" {
#endif
struct sockaddr;
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *ai);
const char *gai_strerror(int e);
struct servent *getservbyname(const char *name, const char *proto);
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen, char *serv,
                socklen_t servlen, int flags);
#ifdef __cplusplus
}
#endif
#endif
