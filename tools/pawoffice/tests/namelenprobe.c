/* Creating files with long names on AROS 64's FFS (DOS\1, names up to 30 characters): fontconfig's
 * mkstemp("...cache-9.TMP-XXXXXX", 56 characters) crashed the file system handler (DH0) instead of
 * failing. Creates names of 30, 31, 40 and 56 characters in a directory, printing each step first.
 * Build: m68k64-aros-cc -O2 namelenprobe.c -o NameLenProbe;  NameLenProbe [dir] (default /T) */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    const char *d = argc > 1 ? argv[1] : "/T";
    int lens[] = { 30, 31, 40, 56 };
    for (unsigned i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        char name[128], path[256];
        memset(name, 'a' + i, lens[i]); name[lens[i]] = 0;
        snprintf(path, sizeof path, "%s/%s", d, name);
        printf("open O_CREAT, name of %d characters\n", lens[i]); fflush(stdout);
        int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0644);
        printf("  -> %d errno %d\n", fd, fd < 0 ? errno : 0); fflush(stdout);
        if (fd >= 0) { close(fd); unlink(path); }
    }
    printf("done\n");
    return 0;
}
