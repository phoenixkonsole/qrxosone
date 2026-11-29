#!/usr/bin/env python3
"""Writes POSIX header overrides for the AROS 64 SDK into the staging sysroot (PREFIX/include).

The SDK itself stays unchanged; the m68k64-aros-clang wrapper puts PREFIX/include before it.

- aros/features.h: _FILE_OFFSET_BITS=64 makes stdc/stdio.h declare fopen and posixc/stdio.h then
  define a static fopen (clang refuses it). On LP64 off_t is 64 bits anyway: ignored.
- netdb.h: the SDK's netdb.h includes proto/socket.h, the bsdsocket.library interface, whose
  macros (send, recv, connect, ...) take any identifier of that name apart, and declares no
  getaddrinfo. QRX OS One 64 has its sockets in libqrxaroscompat (board network service): the
  override declares the POSIX functions instead.
- sys/socket.h: the POSIX socket functions of libqrxaroscompat, declared.
usage: sdk-overrides.py SDK-INCLUDE PREFIX-INCLUDE
"""
import os, re, sys
sdk, out = sys.argv[1], sys.argv[2]

def put(rel, text):
    p = os.path.join(out, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="latin-1") as f:
        f.write(text)

def read(rel):
    with open(os.path.join(sdk, rel), encoding="latin-1") as f:
        return f.read()

s = read("aros/features.h")
old = "#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64\n"
assert old in s
put("aros/features.h", s.replace(old, "#if 0 /* QRX: LP64, off_t is 64 bits; see tools/vlc/sdk-overrides.py */\n"))

s = read("netdb.h")
m = re.search(r"#ifndef KERNEL\n\n#include <bsdsocket/socketbasetags.h>.*?#define h_errno .*?\n\n#endif\n", s, re.S)
assert m, "netdb.h: bsdsocket block not found"
s = s[:m.start()] + "extern int h_errno;\n" + s[m.end():]
decl = """
/* QRX OS One 64: POSIX resolver of libqrxaroscompat (tools/armithlon/rust/compat/qrxnet.c) and of
 * tools/vlc/src/compat/qrxvlccompat.c */
#ifdef __cplusplus
extern "C" {
#endif
int getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);
void freeaddrinfo(struct addrinfo *);
const char *gai_strerror(int);
int getnameinfo(const struct sockaddr *, socklen_t, char *, socklen_t, char *, socklen_t, int);
struct hostent *gethostbyname(const char *);
struct servent *getservbyname(const char *, const char *);
#ifdef __cplusplus
}
#endif
#define AI_NUMERICHOST 4
#define AI_NUMERICSERV 8
#define AI_ADDRCONFIG 0
#define AI_V4MAPPED 0
#define AI_IDN 0
#define NI_NUMERICSCOPE 0
#define EAI_OVERFLOW 14
"""
i = s.rindex("#endif /* !NETDB_H */")
put("netdb.h", s[:i] + decl + "\n" + s[i:])

s = read("sys/socket.h")
decl = """
/* QRX OS One 64: the POSIX socket functions of libqrxaroscompat (board network service) */
#ifndef _KERNEL
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
int socket(int, int, int);
int socketpair(int, int, int, int[2]);
int bind(int, const struct sockaddr *, socklen_t);
int connect(int, const struct sockaddr *, socklen_t);
int listen(int, int);
int accept(int, struct sockaddr *, socklen_t *);
int shutdown(int, int);
ssize_t send(int, const void *, size_t, int);
ssize_t recv(int, void *, size_t, int);
ssize_t sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
int getsockopt(int, int, int, void *, socklen_t *);
int setsockopt(int, int, int, const void *, socklen_t);
int getsockname(int, struct sockaddr *, socklen_t *);
int getpeername(int, struct sockaddr *, socklen_t *);
#ifdef __cplusplus
}
#endif
#endif
"""
i = s.rindex("#endif")
put("sys/socket.h", s[:i] + decl + "\n" + s[i:])
# poll.h: the SDK has none; poll() is libqrxaroscompat's (qrxnet.c, same layout and values)
put("poll.h", """#ifndef QRX_POLL_H
#define QRX_POLL_H
/* QRX OS One 64: poll() of libqrxaroscompat (tools/armithlon/rust/compat/qrxnet.c) */
#ifdef __cplusplus
extern "C" {
#endif
struct pollfd { int fd; short events; short revents; };
typedef unsigned int nfds_t;
#define POLLIN     0x0001
#define POLLPRI    0x0002
#define POLLOUT    0x0004
#define POLLERR    0x0008
#define POLLHUP    0x0010
#define POLLNVAL   0x0020
#define POLLRDNORM 0x0040
#define POLLWRNORM POLLOUT
#define POLLRDBAND 0x0080
#define POLLWRBAND 0x0100
int poll(struct pollfd *, nfds_t, int);
#ifdef __cplusplus
}
#endif
#endif
""")
put("sys/poll.h", "#include <poll.h>\n")
print("SDK overrides written to", out)
