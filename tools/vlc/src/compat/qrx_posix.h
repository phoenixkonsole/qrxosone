/*
 * qrx_posix.h: declarations of POSIX functions the AROS 64 SDK leaves out (marked NOTIMPL in its
 * headers) and that libqrxvlccompat.a (qrxvlccompat.c, qrxwchar.c) or libqrxaroscompat.a provide.
 * The VLC build includes this file first in every translation unit (-include).
 *
 * Copyright (C) 2026 QRX OS One. LGPL-2.1-or-later, like libvlccore.
 */
#ifndef QRX_POSIX_H
#define QRX_POSIX_H
#ifdef __AROS__
#include <stddef.h>
#include <sys/types.h>
#include <signal.h>
#include <wchar.h>
#ifdef __cplusplus
extern "C" {
#endif
/* signals: AROS has no per-thread signal masks; VLC only blocks SIGPIPE and friends */
int pthread_sigmask(int how, const sigset_t *set, sigset_t *oset);
/* wide characters (tools/armithlon/rust/compat/qrxwchar.c, C locale) */
#ifndef _WCTYPE_T_DEFINED
#define _WCTYPE_T_DEFINED
#endif
wint_t towlower(wint_t);
wint_t towupper(wint_t);
int iswspace(wint_t);
int iswalnum(wint_t);
int iswalpha(wint_t);
int iswdigit(wint_t);
int iswupper(wint_t);
int iswlower(wint_t);
int iswpunct(wint_t);
int iswprint(wint_t);
int iswcntrl(wint_t);
int iswxdigit(wint_t);
/* descriptors: AROS has no exec() to inherit them, close-on-exec is moot */
#include <fcntl.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
int pipe2(int fds[2], int flags);
int sigwait(const sigset_t *set, int *sig);
#ifndef putc_unlocked
#define putc_unlocked(c, f) putc(c, f)
#define getc_unlocked(f) getc(f)
#define fputs_unlocked(s, f) fputs(s, f)
#define fwrite_unlocked(p, s, n, f) fwrite(p, s, n, f)
#endif
struct sockaddr;
struct msghdr;
int accept4(int, struct sockaddr *, unsigned int *, int);
ssize_t sendmsg(int, const struct msghdr *, int);
ssize_t recvmsg(int, struct msghdr *, int);
/* newer shared compat library (qrxposix.c): no advice taken; AROS's fcntl.h marks it NOTIMPL */
int posix_fadvise(int, off_t, off_t, int);
/* the rest of libqrxaroscompat */
ssize_t pread(int, void *, size_t, off_t);
ssize_t pwrite(int, const void *, size_t, off_t);
int strerror_r(int, char *, size_t);
void arc4random_buf(void *, size_t);
int getentropy(void *, size_t);
struct iovec;
ssize_t writev(int, const struct iovec *, int);
ssize_t readv(int, const struct iovec *, int);
unsigned int if_nametoindex(const char *);
#ifdef __cplusplus
}
#endif
#endif
#endif
