/* Record locking and hard links on AROS 64: fontconfig locks its cache directory with fcntl(F_SETLKW) on a file in
 * it (FcDirCacheLock); right after that the file system handler (DH0) crashed in the guest. Each
 * step is printed before it is taken. Build: m68k64-aros-cc -O2 lockprobe.c -o LockProbe */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
int main(int argc, char **argv)
{
    const char *p = argc > 1 ? argv[1] : "/T/lockprobe";
    int fd;
    struct flock fl;
    printf("open %s\n", p); fflush(stdout);
    fd = open(p, O_RDWR | O_CREAT, 0666);
    printf(" -> %d errno %d\n", fd, fd < 0 ? errno : 0); fflush(stdout);
    if (fd < 0) return 1;
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_WRLCK; fl.l_whence = SEEK_SET;
    printf("fcntl F_SETLK\n"); fflush(stdout);
    printf(" -> %d errno %d\n", fcntl(fd, F_SETLK, &fl), errno); fflush(stdout);
    printf("fcntl F_SETLKW\n"); fflush(stdout);
    printf(" -> %d errno %d\n", fcntl(fd, F_SETLKW, &fl), errno); fflush(stdout);
    fl.l_type = F_UNLCK;
    printf("fcntl F_UNLCK\n"); fflush(stdout);
    printf(" -> %d errno %d\n", fcntl(fd, F_SETLK, &fl), errno); fflush(stdout);
    close(fd);
    /* fontconfig's FcAtomicLock: a hard link to the temporary file as the lock (AROS: MakeLink) */
    char l[256];
    snprintf(l, sizeof l, "%s.lck", p);
    printf("link %s %s\n", p, l); fflush(stdout);
    printf(" -> %d errno %d\n", link(p, l), errno); fflush(stdout);
    printf("unlink %s\n", l); fflush(stdout);
    printf(" -> %d errno %d\n", unlink(l), errno); fflush(stdout);
    printf("done\n");
    return 0;
}
