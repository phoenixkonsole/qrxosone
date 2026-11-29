/* Minimal <sys/statvfs.h> for building libqrxaroscompat's qrxaroscompat.c against the AROS 64 SDK
 * of the prebuilt toolchains, whose headers predate it (the newer AROS patch has the real one). */
#ifndef QRX_SYS_STATVFS_H
#define QRX_SYS_STATVFS_H
#include <sys/types.h>   /* fsblkcnt_t, fsfilcnt_t */
struct statvfs {
    unsigned long f_bsize, f_frsize;
    fsblkcnt_t f_blocks, f_bfree, f_bavail;
    fsfilcnt_t f_files, f_ffree, f_favail;
    unsigned long f_fsid, f_flag, f_namemax;
};
#define ST_RDONLY 1
#define ST_NOSUID 2
int statvfs(const char *path, struct statvfs *buf);
int fstatvfs(int fd, struct statvfs *buf);
#endif
