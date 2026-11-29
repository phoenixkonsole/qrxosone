/*
 * POSIX functions libgit2 asks for that AROS 64 does not have:
 *  - getpwuid_r: the home directory of a user (libgit2's fallback when $HOME is unset; PawHub sets
 *    the global configuration's path itself, GIT_OPT_SET_SEARCH_PATH), no user database on AROS
 *  - getsid: only used to tell whether a process is in a session of its own
 * mmap is not needed: libgit2 is built with NO_MMAP (pack windows are read into memory, which is
 * what a mapping on AROS would do anyway, tools/armithlon/rust/compat/qrxmman.c).
 */
#ifdef __AROS__
#include <errno.h>
#include <stddef.h>
#include <sys/types.h>
#include <pwd.h>

int getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t len, struct passwd **result)
{
    (void)uid; (void)pwd; (void)buf; (void)len;
    *result = NULL;
    return ENOENT;
}

pid_t getsid(pid_t pid) { (void)pid; return 1; }
#endif
