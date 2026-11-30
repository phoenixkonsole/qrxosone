#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
static int port;
static void *server(void *a) {
  int ls = (int)(long)a, c, i; char buf[4096]; long tot = 0;
  for (i = 0; i < 3; i++) {
    c = accept(ls, NULL, NULL);
    for (;;) { ssize_t n = recv(c, buf, sizeof buf, 0); if (n <= 0) break; tot += n; for (ssize_t k = 0; k < n; k++) buf[k] ^= 0x20; send(c, buf, n, 0); }
    close(c);
  }
  return (void *)tot;
}
int main(void) {
  struct sockaddr_in sa; socklen_t sl = sizeof sa; pthread_t th; void *r; int i, one = 1;
  int ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(ls, (void *)&sa, sizeof sa) || listen(ls, 4)) { perror("bind"); return 1; }
  getsockname(ls, (void *)&sa, &sl); port = ntohs(sa.sin_port);
  pthread_create(&th, NULL, server, (void *)(long)ls);
  for (i = 0; i < 3; i++) {                     /* blocking clients, large and small transfers */
    int c = socket(AF_INET, SOCK_STREAM, 0); char out[100000], in[100000]; size_t n = i == 1 ? sizeof out : 13, got = 0;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    if (connect(c, (void *)&sa, sizeof sa)) { perror("connect"); return 1; }
    for (size_t k = 0; k < n; k++) out[k] = 'a' + (k * 7 + i) % 26;
    size_t sent = 0;
    while (sent < n || got < n) {
      if (sent < n) { ssize_t w = send(c, out + sent, n - sent > 8192 ? 8192 : n - sent, 0); if (w > 0) sent += w; }
      ssize_t g = recv(c, in + got, n - got, 0); if (g > 0) got += g; else break;
    }
    int ok = got == n; for (size_t k = 0; ok && k < n; k++) ok = in[k] == (out[k] ^ 0x20);
    printf("tcp client %d: %zu bytes echoed %s\n", i, got, ok ? "ok" : "WRONG");
    close(c);
  }
  pthread_join(th, &r); printf("server saw %ld bytes\n", (long)r);
  /* nonblocking connect + poll */
  int s2 = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0), ls2 = socket(AF_INET, SOCK_STREAM, 0);
  sa.sin_port = 0; bind(ls2, (void *)&sa, sizeof sa); listen(ls2, 1); sl = sizeof sa; getsockname(ls2, (void *)&sa, &sl);
  int cr = connect(s2, (void *)&sa, sizeof sa); struct pollfd pf = { s2, POLLOUT, 0 }; int pr = poll(&pf, 1, 2000);
  int err = -1; socklen_t el = sizeof err; getsockopt(s2, SOL_SOCKET, SO_ERROR, &err, &el);
  printf("nonblocking connect: %s, poll=%d out=%d so_error=%d\n", cr == 0 ? "at once" : errno == EINPROGRESS ? "EINPROGRESS" : "?", pr, !!(pf.revents & POLLOUT), err);
  /* AF_UNIX socketpair, SCM_RIGHTS with a pipe, epoll + eventfd */
  int sv[2], pp[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv); pipe(pp);
  char cbuf[CMSG_SPACE(sizeof(int))]; struct msghdr mh = {0}; struct iovec iv = { "F", 1 }; mh.msg_iov = &iv; mh.msg_iovlen = 1;
  mh.msg_control = cbuf; mh.msg_controllen = sizeof cbuf; struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
  cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(cm), &pp[1], sizeof(int));
  sendmsg(sv[0], &mh, 0);
  char rb[4]; struct msghdr rh = {0}; struct iovec ri = { rb, 4 }; char rc[CMSG_SPACE(sizeof(int))]; rh.msg_iov = &ri; rh.msg_iovlen = 1; rh.msg_control = rc; rh.msg_controllen = sizeof rc;
  ssize_t rn = recvmsg(sv[1], &rh, 0); int passed = -1; struct cmsghdr *rcm = CMSG_FIRSTHDR(&rh); if (rcm && rcm->cmsg_type == SCM_RIGHTS) memcpy(&passed, CMSG_DATA(rcm), sizeof(int));
  write(passed, "via passed fd", 13); char pb[32] = {0}; read(pp[0], pb, sizeof pb - 1);
  printf("scm_rights: got %zd byte '%c', passed fd works: %s\n", rn, rb[0], pb);
  int ep = epoll_create1(EPOLL_CLOEXEC), ev = eventfd(0, EFD_NONBLOCK); struct epoll_event e = { EPOLLIN, { .u64 = 0x1122334455667788ull } }, out[4];
  epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e); e.data.u64 = 42; epoll_ctl(ep, EPOLL_CTL_ADD, sv[1], &e);
  int n0 = epoll_wait(ep, out, 4, 0); uint64_t v = 5; write(ev, &v, 8); write(sv[0], "x", 1);
  int n1 = epoll_wait(ep, out, 4, 1000); uint64_t got = 0; read(ev, &got, 8);
  printf("epoll: before=%d after=%d data0=%llx eventfd=%llu again=%zd\n", n0, n1, (unsigned long long)out[0].data.u64, (unsigned long long)got, read(ev, &got, 8));
  return 0;
}
