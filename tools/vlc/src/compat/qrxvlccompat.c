/*
 * libqrxvlccompat: POSIX functions VLC needs and neither AROS's C library nor libqrxaroscompat
 * (tools/armithlon/rust/compat) has, for m68k64-unknown-aros (QRX OS One 64).
 *
 * Copyright (C) 2026 QRX OS One. LGPL-2.1-or-later, like libvlccore.
 *
 * The shared QRX compat library (tools/armithlon/rust/compat) grows: each function here is built only
 * when that library does not define it (build-compat.sh passes -DQRX_HAVE_<name> for those it does).
 */
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <signal.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "qrx_posix.h"

struct iovec { void *iov_base; size_t iov_len; };

/* AROS tasks take no POSIX signals from other threads: a mask has nothing to hold back. VLC
 * blocks SIGPIPE around writes and tests sigismember on the old mask afterwards. */
#ifndef QRX_HAVE_pthread_sigmask   /* not in the shared compat library */
int pthread_sigmask(int how, const sigset_t *set, sigset_t *oset)
{
    (void)how; (void)set;
    if (oset) sigemptyset(oset);
    return 0;
}
#endif

#ifndef QRX_HAVE_sigwait   /* not in the shared compat library */
int sigwait(const sigset_t *set, int *sig)
{
    (void)set; (void)sig;
    return EINVAL;  /* never reached: pthread_sigmask holds nothing back, nothing is pending */
}
#endif

#ifndef QRX_HAVE_if_nametoindex   /* not in the shared compat library */
unsigned int if_nametoindex(const char *name) { (void)name; return 0; }
#endif

/* Numeric only: the board's network service resolves names forward, not back. */
#ifndef QRX_HAVE_getnameinfo   /* not in the shared compat library */
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags)
{
    (void)flags;
    if (sa == NULL || sa->sa_family != AF_INET || salen < sizeof(struct sockaddr_in))
        return EAI_FAMILY;
    const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
    const unsigned char *a = (const unsigned char *)&in->sin_addr;
    if (host && hostlen) {
        if (snprintf(host, hostlen, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]) >= (int)hostlen)
            return EAI_OVERFLOW;
    }
    if (serv && servlen) {
        if (snprintf(serv, servlen, "%u", (unsigned)ntohs(in->sin_port)) >= (int)servlen)
            return EAI_OVERFLOW;
    }
    return 0;
}
#endif

#ifndef QRX_HAVE_gethostbyname   /* not in the shared compat library */
struct hostent *gethostbyname(const char *name) { (void)name; errno = ENOSYS; return NULL; }
#endif
#ifndef QRX_HAVE_getservbyname   /* not in the shared compat library */
struct servent *getservbyname(const char *n, const char *p) { (void)n; (void)p; return NULL; }
#endif
#ifndef QRX_HAVE_h_errno
int h_errno;
#endif

/* There is no sys/uio.h: struct iovec comes from VLC's vlc_fixups.h. One write per piece; a
 * short write ends the call, as writev may. */
#ifndef QRX_HAVE_writev   /* not in the shared compat library */
ssize_t writev(int fd, const struct iovec *iov, int count)
{
    ssize_t total = 0;
    for (int i = 0; i < count; i++) {
        ssize_t n = write(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0) return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].iov_len) break;
    }
    return total;
}
#endif

#ifndef QRX_HAVE_readv   /* not in the shared compat library */
ssize_t readv(int fd, const struct iovec *iov, int count)
{
    ssize_t total = 0;
    for (int i = 0; i < count; i++) {
        ssize_t n = read(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0) return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].iov_len) break;
    }
    return total;
}
#endif

/* sendmsg/recvmsg over sendto/recvfrom: the board's sockets take one buffer, so the pieces are
 * gathered into (or scattered from) one, on the stack up to 64 KiB. No control messages. */
struct qmsghdr {        /* AROS's struct msghdr (sys/socket.h) */
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
};

#ifndef QRX_HAVE_sendmsg   /* not in the shared compat library */
ssize_t sendmsg(int fd, const struct msghdr *m_, int flags)
{
    const struct qmsghdr *m = (const struct qmsghdr *)m_;
    size_t len = 0;
    for (int i = 0; i < m->msg_iovlen; i++) len += m->msg_iov[i].iov_len;
    char stackbuf[len <= 65536 ? (len ? len : 1) : 1];
    char *buf = len <= 65536 ? stackbuf : malloc(len);
    if (!buf) { errno = ENOMEM; return -1; }
    size_t off = 0;
    for (int i = 0; i < m->msg_iovlen; i++) {
        memcpy(buf + off, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len);
        off += m->msg_iov[i].iov_len;
    }
    ssize_t n = m->msg_name ? sendto(fd, buf, len, flags, m->msg_name, m->msg_namelen)
                            : send(fd, buf, len, flags);
    if (buf != stackbuf) free(buf);
    return n;
}
#endif

#ifndef QRX_HAVE_recvmsg   /* not in the shared compat library */
ssize_t recvmsg(int fd, struct msghdr *m_, int flags)
{
    struct qmsghdr *m = (struct qmsghdr *)m_;
    size_t len = 0;
    for (int i = 0; i < m->msg_iovlen; i++) len += m->msg_iov[i].iov_len;
    char stackbuf[len <= 65536 ? (len ? len : 1) : 1];
    char *buf = len <= 65536 ? stackbuf : malloc(len);
    if (!buf) { errno = ENOMEM; return -1; }
    ssize_t n;
    if (m->msg_name) {
        socklen_t sl = m->msg_namelen;
        n = recvfrom(fd, buf, len, flags, m->msg_name, &sl);
        m->msg_namelen = sl;
    } else
        n = recv(fd, buf, len, flags);
    if (n > 0) {
        size_t off = 0;
        for (int i = 0; i < m->msg_iovlen && off < (size_t)n; i++) {
            size_t k = m->msg_iov[i].iov_len;
            if (k > (size_t)n - off) k = (size_t)n - off;
            memcpy(m->msg_iov[i].iov_base, buf + off, k);
            off += k;
        }
    }
    m->msg_controllen = 0;
    m->msg_flags = 0;
    if (buf != stackbuf) free(buf);
    return n;
}
#endif

#ifndef QRX_HAVE_qrx_static_symbols
/* The shared library's dlopen() looks for linked-in modules in qrx_static_symbols through a weak
 * reference; collect-aros refuses a weak reference that nothing defines. VLC's modules are found
 * through vlc_static_modules, not dlopen: an empty table. */
struct qrx_static_symbol { const char *module; const char *symbol; void *address; };
const struct qrx_static_symbol qrx_static_symbols[] = { { 0, 0, 0 } };
#endif
