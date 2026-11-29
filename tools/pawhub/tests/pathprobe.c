/* Path and libc probe for the QRX OS One 64 guest (run-guest-server.sh QRX_PROBE=...): stat and
 * opendir of Unix and AROS forms of the test repository's paths. Link with nixmain.o. */
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
static void t(const char *p) {
    struct stat st; int r = stat(p, &st);
    DIR *d = opendir(p);
    printf("PROBE %-28s stat=%d(%s) mode=%o dir=%s\n", p, r, r ? strerror(errno) : "ok", r ? 0 : (unsigned)st.st_mode, d ? "yes" : "no");
    if (d) closedir(d);
}
int main(void) {
    char cwd[512]; printf("PROBE cwd=%s\n", getcwd(cwd, sizeof cwd) ? cwd : "?");
    t("/Work/proj"); t("/Work/proj/.git"); t("/Work/proj/.git/HEAD"); t("Work:proj/.git"); t("/SYS/Work/proj/.git"); t("/Work"); t("/");
    return 0;
}
