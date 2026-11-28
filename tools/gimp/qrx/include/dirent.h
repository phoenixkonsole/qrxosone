/* AROS 64's dirent.h plus fdopendir (fails: AROS has no directory descriptors). */
#include_next <dirent.h>
#ifndef QRX_DIRENT_H
#define QRX_DIRENT_H
#ifdef __cplusplus
extern "C" {
#endif
DIR *fdopendir(int fd);
#ifdef __cplusplus
}
#endif
#endif
