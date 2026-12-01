/* fontconfig's FcAtomic sequence when it writes a cache file (FcDirCacheWriteDir), step by step:
 * the file system handler (DH0) crashed in the guest while fontconfig wrote its cache to
 * /T/fontconfig. Each step is printed before it is taken.
 * Build: m68k64-aros-cc -O2 atomicprobe.c -o AtomicProbe;  AtomicProbe [dir] (default /T/fontconfig) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define STEP(what, call) do { printf("%s\n", what); fflush(stdout); long r_ = (long)(call); \
    printf("  -> %ld errno %d\n", r_, r_ < 0 ? errno : 0); fflush(stdout); } while (0)
int main(int argc, char **argv)
{
    const char *d = argc > 1 ? argv[1] : "/T/fontconfig";
    char f[512], tmp[600], lck[600], nw[600], tag[600];
    static char buf[16384];
    struct stat st;
    snprintf(f, sizeof f, "%s/db3e304de38b72173ecdc05f55bd956e-be64.cache-9", d);
    snprintf(tmp, sizeof tmp, "%s.TMP-XXXXXX", f);
    snprintf(lck, sizeof lck, "%s.LCK", f);
    snprintf(nw, sizeof nw, "%s.NEW", f);
    snprintf(tag, sizeof tag, "%s/CACHEDIR.TAG", d);
    memset(buf, 'x', sizeof buf);
    STEP("mkdir dir", mkdir(d, 0755));
    STEP("stat dir", stat(d, &st));
    STEP("access dir W_OK", access(d, W_OK));
    int t;
    STEP("open CACHEDIR.TAG", t = open(tag, O_RDWR | O_CREAT | O_TRUNC, 0644));
    if (t >= 0) { STEP("write tag", write(t, buf, 43)); STEP("close tag", close(t)); }
    int fd;
    STEP("mkstemp TMP", fd = mkstemp(tmp));
    if (fd >= 0) STEP("close TMP", close(fd));
    STEP("link TMP LCK", link(tmp, lck));
    STEP("mkdir LCK", mkdir(lck, 0600));
    STEP("unlink TMP", unlink(tmp));
    STEP("open NEW", fd = open(nw, O_RDWR | O_CREAT | O_TRUNC, 0666));
    if (fd >= 0) {
        STEP("write NEW 16 KB", write(fd, buf, sizeof buf));
        STEP("fstat NEW", fstat(fd, &st));
        STEP("lseek NEW 0", lseek(fd, 0, SEEK_SET));
        STEP("close NEW", close(fd));
    }
    STEP("rename NEW -> cache", rename(nw, f));
    STEP("rename again (over the existing file)", (open(nw, O_RDWR | O_CREAT, 0666) >= 0) ? rename(nw, f) : -1);
    STEP("rmdir LCK", rmdir(lck));
    STEP("stat cache", stat(f, &st));
    printf("done\n");
    return 0;
}
