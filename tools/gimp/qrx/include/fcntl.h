/* AROS 64's fcntl.h plus flags it lacks; they have no effect (no exec(), no symlink following
 * to prevent, no directory descriptors). */
#include_next <fcntl.h>
#ifndef QRX_FCNTL_H
#define QRX_FCNTL_H
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef O_NOCTTY
#define O_NOCTTY 0
#endif
#ifndef F_DUPFD_CLOEXEC
#define F_DUPFD_CLOEXEC F_DUPFD
#endif
#endif
