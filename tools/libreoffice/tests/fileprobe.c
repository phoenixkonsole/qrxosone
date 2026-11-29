/* Probes the POSIX file calls LibreOffice's sal uses on a path in the QRX OS One 64 guest (open,
 * fcntl, fstat, stat, lstat, access, realpath, opendir, getcwd). Found that realpath() of AROS's C
 * library returns NULL for existing Unix paths (2026-11-29). Build: m68k64-aros-cc fileprobe.c */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
int main(int argc, char** argv)
{
    const char* p = argc > 1 ? argv[1] : "/QRXSYS/Apps/libreoffice/program/unorc";
    struct stat st; char buf[64]; char rp[1024];
    int fd = open(p, O_RDONLY);
    printf("open %d errno %d\n", fd, fd < 0 ? errno : 0);
    if (fd >= 0) {
        printf("fcntl F_GETFL %d errno %d\n", fcntl(fd, F_GETFL, 0), errno);
        printf("fstat %d size %ld\n", fstat(fd, &st), (long)st.st_size);
        printf("read %ld\n", (long)read(fd, buf, sizeof buf));
        close(fd);
    }
    printf("stat %d errno %d\n", stat(p, &st), errno);
    printf("lstat %d errno %d mode %o\n", lstat(p, &st), errno, (unsigned)st.st_mode);
    printf("access %d errno %d\n", access(p, R_OK), errno);
    printf("realpath %s errno %d\n", realpath(p, rp) ? rp : "(null)", errno);
    DIR* d = opendir("/QRXSYS/Apps/libreoffice/program");
    printf("opendir %p errno %d\n", (void*)d, errno);
    if (d) { int n = 0; while (readdir(d)) n++; printf("entries %d\n", n); closedir(d); }
    char cwd[512]; printf("getcwd %s\n", getcwd(cwd, sizeof cwd) ? cwd : "(null)");
    return 0;
}
