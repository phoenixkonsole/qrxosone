/* AROS 64's pwd.h plus the reentrant calls it lists as NOTIMPL (getpwuid_r: libqrxaroscompat,
 * getpwnam_r: qrx/posix). */
#include_next <pwd.h>
#ifndef QRX_PWD_H
#define QRX_PWD_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int getpwnam_r(const char *name, struct passwd *pwd, char *buf, size_t n, struct passwd **result);
int getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t n, struct passwd **result);
#ifdef __cplusplus
}
#endif
#endif
