/* The GIMP port's mmap emulation (posix_memalign, read, free in munmap) as soffice.bin uses it:
 * harfbuzz maps each font file (hb_blob_create_from_file) and unmaps it when vcl destroys its font
 * collection; soffice.bin crashed in free() there after writing its PDF (2026-11-30). Each step is
 * printed before it is taken.
 * Build: m68k64-aros-cc -O2 mmapprobe.c <the prefix's libqrxposix.a> -o MmapProbe;  MmapProbe [font] */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
int main(int argc, char **argv)
{
    const char *f = argc > 1 ? argv[1] : "/APPS/libreoffice/share/fonts/truetype/DejaVuSans.ttf";
    void *p = NULL;
    printf("posix_memalign 4096, 100000\n"); fflush(stdout);
    printf("  -> %d %p\n", posix_memalign(&p, 4096, 100000), p); fflush(stdout);
    printf("free\n"); fflush(stdout);
    free(p);
    printf("  -> ok\n"); fflush(stdout);
    int fd = open(f, O_RDONLY);
    struct stat st;
    printf("open %s -> %d, fstat %d size %ld\n", f, fd, fstat(fd, &st), (long)st.st_size); fflush(stdout);
    printf("mmap\n"); fflush(stdout);
    void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    printf("  -> %p errno %d\n", m, m == MAP_FAILED ? errno : 0); fflush(stdout);
    close(fd);
    if (m != MAP_FAILED) {
        printf("munmap\n"); fflush(stdout);
        printf("  -> %d\n", munmap(m, st.st_size)); fflush(stdout);
    }
    printf("done\n");
    return 0;
}
