/*
 * QRX: <sys/statvfs.h> for building libc++'s std::filesystem on AROS (m68k64-unknown-aros), which
 * has statfs() (aros/posixc/sys/mount.h) but no statvfs(). Used by build-runtimes-loc.sh only, for
 * std::filesystem::space(); not installed.
 */
#ifndef _QRX_SYS_STATVFS_H
#define _QRX_SYS_STATVFS_H

#include <sys/types.h>
#include <sys/mount.h>

/* fsblkcnt_t, fsfilcnt_t: AROS's <sys/types.h> */

struct statvfs {
    unsigned long f_bsize;
    unsigned long f_frsize;
    fsblkcnt_t f_blocks;
    fsblkcnt_t f_bfree;
    fsblkcnt_t f_bavail;
    fsfilcnt_t f_files;
    fsfilcnt_t f_ffree;
    fsfilcnt_t f_favail;
    unsigned long f_fsid;
    unsigned long f_flag;
    unsigned long f_namemax;
};

#define ST_RDONLY 1
#define ST_NOSUID 2

static inline int statvfs(const char *path, struct statvfs *buf)
{
    struct statfs s;
    if (statfs(path, &s) != 0)
        return -1;
    buf->f_bsize = (unsigned long)s.f_bsize;
    buf->f_frsize = (unsigned long)s.f_fsize;
    buf->f_blocks = (fsblkcnt_t)s.f_blocks;
    buf->f_bfree = (fsblkcnt_t)s.f_bfree;
    buf->f_bavail = (fsblkcnt_t)s.f_bavail;
    buf->f_files = (fsfilcnt_t)s.f_files;
    buf->f_ffree = (fsfilcnt_t)s.f_ffree;
    buf->f_favail = (fsfilcnt_t)s.f_ffree;
    buf->f_fsid = 0;
    buf->f_flag = 0;
    buf->f_namemax = 107;
    return 0;
}

#endif
