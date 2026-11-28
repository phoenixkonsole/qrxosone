/* sendmsg/recvmsg over the host door's sendto/recvfrom (libqrxaroscompat), and getnameinfo
 * for numeric IPv4 addresses. No ancillary data. */
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <netinet/in.h>

ssize_t sendmsg(int fd, const struct msghdr *m, int flags)
{
  size_t n = 0;
  for (int i = 0; i < m->msg_iovlen; i++) n += m->msg_iov[i].iov_len;
  char stackbuf[2048], *b = n <= sizeof stackbuf ? stackbuf : malloc(n);
  if (!b) { errno = ENOMEM; return -1; }
  size_t o = 0;
  for (int i = 0; i < m->msg_iovlen; i++) { memcpy(b + o, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len); o += m->msg_iov[i].iov_len; }
  ssize_t r = m->msg_name ? sendto(fd, b, n, flags, m->msg_name, m->msg_namelen) : send(fd, b, n, flags);
  if (b != stackbuf) { int e = errno; free(b); errno = e; }
  return r;
}

ssize_t recvmsg(int fd, struct msghdr *m, int flags)
{
  size_t n = 0;
  for (int i = 0; i < m->msg_iovlen; i++) n += m->msg_iov[i].iov_len;
  char stackbuf[2048], *b = n <= sizeof stackbuf ? stackbuf : malloc(n);
  if (!b) { errno = ENOMEM; return -1; }
  socklen_t nl = m->msg_namelen;
  ssize_t r = m->msg_name ? recvfrom(fd, b, n, flags, m->msg_name, &nl) : recv(fd, b, n, flags);
  if (r >= 0) {
    size_t o = 0;
    for (int i = 0; i < m->msg_iovlen && o < (size_t)r; i++) {
      size_t k = m->msg_iov[i].iov_len < (size_t)r - o ? m->msg_iov[i].iov_len : (size_t)r - o;
      memcpy(m->msg_iov[i].iov_base, b + o, k); o += k;
    }
    if (m->msg_name) m->msg_namelen = nl;
    m->msg_controllen = 0; m->msg_flags = 0;
  }
  if (b != stackbuf) { int e = errno; free(b); errno = e; }
  return r;
}

int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen, char *serv,
                socklen_t servlen, int flags)
{
  (void)flags;
  if (!sa || sa->sa_family != AF_INET || salen < sizeof(struct sockaddr_in)) return EAI_FAMILY;
  const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
  const unsigned char *a = (const unsigned char *)&in->sin_addr;
  if (host && hostlen) snprintf(host, hostlen, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
  if (serv && servlen) snprintf(serv, servlen, "%u", (unsigned)ntohs(in->sin_port));
  return 0;
}
